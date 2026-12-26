// Internet radio player. See player.h.
#include "player.h"
#include "core_internal.h"
#include <WiFi.h>
#include <driver/i2s.h>
#include <esp_heap_caps.h>
#include <lwip/dns.h>
#include <lwip/sockets.h>
#include <lwip/tcpip.h>
#include <mbedtls/ssl.h>
#include "esp_aac_dec.h"
#include "esp_audio_simple_dec.h"
#include "esp_mp3_dec.h"

namespace player {
namespace {
constexpr size_t RING = 256 * 1024;  // 16 s at 128 kbps, in PSRAM
constexpr int DMA_N = 8, DMA_LEN = 512;
constexpr int HIST = 16384;          // decoded samples kept for the spectrum, in PSRAM
constexpr int FFT = 1024;
constexpr uint32_t STALL_MS = 9000;  // no data for this long: the connection is dead

enum Link : uint8_t { L_CONNECT, L_STREAM, L_RETRY, L_NOWIFI };
enum Codec : uint8_t { C_UNKNOWN, C_MP3, C_AAC };

// ---- shared between the tasks and the main loop
uint8_t* ring = nullptr;
volatile size_t head = 0, tail = 0;  // the network task moves head, the decoder moves tail
volatile int alive = 0;              // tasks running
volatile bool quit = false;          // both tasks should end now
volatile bool failed = false;        // no more sound will come, see why. What is in the buffer still plays
volatile Link link = L_CONNECT;
volatile bool sounding = false, secure = false, ad = false;
volatile Codec hint = C_UNKNOWN;
volatile int icyKbps = 0, kbps = 0, rate = 0, channels = 0, coreRate = 0, coreCh = 0;
volatile uint32_t pushed = 0, eatenN = 0;  // sound bytes that went into the ring and out of it
volatile uint32_t bytes = 0, dropouts = 0, starved = 0, reconnects = 0, worstMs = 0, startMs = 0, playedMs = 0, needBytes = 1;
volatile int stackNet = 0, stackDec = 0;
volatile float load = 0, dim = 1;
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;  // guards the three texts
char rawTitle[160], rawName[80], why[80];

// ---- main loop only
String next;            // the address to play when the tasks are gone
bool speaker = false;   // the speaker is ours
bool wanted = false;    // play() was the last thing asked for
uint32_t askedAt = 0, sleepAt = 0;
char target[512];       // read by the network task while it runs

// ---- for the spectrum
int16_t* hist = nullptr;
float *tables = nullptr, *work = nullptr;  // window, cos and sin; and room for one calculation
volatile uint32_t histW = 0, markPos = 0, markUs = 0;
volatile int histRate = 0;
QueueHandle_t dmaEvents = nullptr;

size_t used() { size_t h = head, t = tail; return h >= t ? h - t : RING - t + h; }
size_t room() { return RING - 1 - used(); }
void push(const uint8_t* p, size_t n) {
  size_t h = head, a = min(n, RING - h);
  memcpy(ring + h, p, a);
  memcpy(ring, p + a, n - a);
  __sync_synchronize();
  head = (h + n) % RING;
  pushed += n;
}
void setText(char* to, size_t size, const char* s) {
  portENTER_CRITICAL(&mux);
  strlcpy(to, s, size);
  portEXIT_CRITICAL(&mux);
}
void setWhy(const char* s) { setText(why, sizeof why, s); }
String getText(const char* from, size_t size) {
  char b[160];
  portENTER_CRITICAL(&mux);
  strlcpy(b, from, min(size, sizeof b));
  portEXIT_CRITICAL(&mux);
  return plain(b);
}
void giveUp(const char* reason) { setWhy(reason); failed = true; }
bool ending() { return quit || failed; }
int bytesPerSecond() { return kbps ? kbps * 125 : icyKbps ? icyKbps * 125 : 16000; }

// ================================================================ network
// Everything waits in short steps, so that a stop never has to wait for a slow server.
struct Dns { char host[128]; volatile uint32_t turn = 0; volatile bool done = false; volatile uint32_t ip = 0; } dns;
void dnsDone(const char*, const ip_addr_t* a, void* turn) {  // runs in the TCP/IP task
  if ((uint32_t)turn != dns.turn) return;                    // an answer to a question that was given up
  dns.ip = a ? ip4_addr_get_u32(ip_2_ip4(a)) : 0;
  dns.done = true;
}
void dnsAsk(void* turn) {
  ip_addr_t a;
  err_t e = dns_gethostbyname_addrtype(dns.host, &a, dnsDone, turn, LWIP_DNS_ADDRTYPE_IPV4);
  if (e == ERR_OK) dnsDone(nullptr, &a, turn);
  else if (e != ERR_INPROGRESS) dnsDone(nullptr, nullptr, turn);
}
uint32_t lookUp(const String& host) {
  dns.turn = dns.turn + 1;
  dns.done = false;
  strlcpy(dns.host, host.c_str(), sizeof dns.host);
  if (tcpip_callback(dnsAsk, (void*)dns.turn) != ERR_OK) return 0;
  for (uint32_t t0 = millis(); !dns.done && !ending() && millis() - t0 < 9000;) delay(10);
  return dns.done ? dns.ip : 0;
}

struct Url { bool tls = false; String host, path; uint16_t port = 80; };
bool parse(const String& u, Url& o) {
  int s = u.indexOf("://");
  if (s < 0 || u.length() > 500) return false;
  for (char c : u) if ((uint8_t)c < 33) return false;  // a line break here could add headers of its own
  o.tls = u.startsWith("https");
  if (!o.tls && !u.startsWith("http:")) return false;
  s += 3;
  int e = s;
  while (e < (int)u.length() && u[e] != '/' && u[e] != '?' && u[e] != '#') e++;
  String hp = u.substring(s, e);
  hp = hp.substring(hp.lastIndexOf('@') + 1);
  o.path = u.substring(e);
  int frag = o.path.indexOf('#');
  if (frag >= 0) o.path = o.path.substring(0, frag);
  if (!o.path.length() || o.path[0] != '/') o.path = "/" + o.path;
  int c = hp.indexOf(':');
  o.port = c < 0 ? (o.tls ? 443 : 80) : hp.substring(c + 1).toInt();
  o.host = c < 0 ? hp : hp.substring(0, c);
  return o.host.length() && o.host.length() < sizeof dns.host && o.port;
}

struct Conn {
  int fd = -1;
  struct Tls { mbedtls_ssl_context ssl; mbedtls_ssl_config conf; }* tls = nullptr;

  void close() {
    if (tls) {
      mbedtls_ssl_free(&tls->ssl);
      mbedtls_ssl_config_free(&tls->conf);
      delete tls;
      tls = nullptr;
    }
    if (fd >= 0) { ::shutdown(fd, SHUT_RDWR); ::close(fd); fd = -1; }
  }
  bool wait(bool write, int ms) {
    fd_set s;
    FD_ZERO(&s);
    FD_SET(fd, &s);
    timeval tv{0, ms * 1000};
    return select(fd + 1, write ? nullptr : &s, write ? &s : nullptr, nullptr, &tv) > 0;
  }
  // 0 = connected, else what to tell the user
  const char* open(const Url& u, uint32_t timeout) {
    uint32_t ip = lookUp(u.host);
    if (!ip) return "The station's address was not found";
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return "Too many connections are open";
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(u.port);
    a.sin_addr.s_addr = ip;
    if (::connect(fd, (sockaddr*)&a, sizeof a) < 0 && errno != EINPROGRESS) return "The station refused the connection";
    uint32_t t0 = millis();
    while (!wait(true, 40)) if (ending() || millis() - t0 > timeout) return "The station does not answer";
    int err = 0;
    socklen_t len = sizeof err;
    getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len);
    if (err) return "The station refused the connection";
    return u.tls ? shake(u.host) : nullptr;
  }
  const char* shake(const String& host) {
    static const char* const BAD = "No secure connection to this station";
    tls = new Tls;
    mbedtls_ssl_init(&tls->ssl);
    mbedtls_ssl_config_init(&tls->conf);
    mbedtls_ssl_config_defaults(&tls->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    // The certificate is not checked: what comes in is public sound and is handled as hostile data either way.
    mbedtls_ssl_conf_authmode(&tls->conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&tls->conf, [](void*, unsigned char* b, size_t n) { esp_fill_random(b, n); return 0; }, nullptr);
    if (mbedtls_ssl_setup(&tls->ssl, &tls->conf) || mbedtls_ssl_set_hostname(&tls->ssl, host.c_str())) return "Not enough memory for this station";
    mbedtls_ssl_set_bio(&tls->ssl, this,
      [](void* c, const unsigned char* b, size_t n) -> int {
        int r = ::send(((Conn*)c)->fd, b, n, 0);
        return r >= 0 ? r : errno == EAGAIN ? MBEDTLS_ERR_SSL_WANT_WRITE : -1;
      },
      [](void* c, unsigned char* b, size_t n) -> int {
        int r = ::recv(((Conn*)c)->fd, b, n, 0);
        return r >= 0 ? r : errno == EAGAIN ? MBEDTLS_ERR_SSL_WANT_READ : -1;
      }, nullptr);
    for (uint32_t t0 = millis();;) {
      int r = mbedtls_ssl_handshake(&tls->ssl);
      if (!r) return nullptr;
      if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) return BAD;
      if (ending() || millis() - t0 > 10000) return BAD;
      wait(r == MBEDTLS_ERR_SSL_WANT_WRITE, 40);
    }
  }
  bool write(const String& s) {
    size_t at = 0;
    for (uint32_t t0 = millis(); at < s.length();) {
      const uint8_t* p = (const uint8_t*)s.c_str() + at;
      int r = tls ? mbedtls_ssl_write(&tls->ssl, p, s.length() - at) : ::send(fd, p, s.length() - at, 0);
      if (r > 0) { at += r; continue; }
      bool later = tls ? r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE : errno == EAGAIN;
      if (!later || ending() || millis() - t0 > 5000) return false;
      wait(true, 40);
    }
    return true;
  }
  // > 0 bytes, 0 = nothing yet (after a short wait), -1 = the other side has gone
  int read(uint8_t* b, size_t n) {
    if (tls) {
      int r = mbedtls_ssl_read(&tls->ssl, b, n);
      if (r > 0) return r;
      if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) return -1;
      wait(false, 40);
      return 0;
    }
    int r = ::recv(fd, b, n, 0);
    if (r > 0) return r;
    if (r == 0 || errno != EAGAIN) return -1;
    wait(false, 40);
    return 0;
  }
};

struct Net {
  Conn c;
  uint8_t buf[2048];
  size_t n = 0, at = 0;     // what is in buf
  uint32_t metaint = 0, left = 0;
  int metaLeft = 0;
  size_t metaN = 0;
  char meta[512];           // a block can have 4080 bytes, the title is at its start
  bool chunked = false;
  uint32_t chunk = 0;
  int8_t chunkStep = 0;     // 0 = in the size line, 1 = in the data, 2 = in the line end after it
  struct Later { uint32_t at; bool ad; char text[160]; } later[3];  // titles of sound that still waits in the ring
  int laterN = 0;

  // One byte, -1 = gave up
  int byte(uint32_t until) {
    while (at >= n) {
      if (ending() || (int32_t)(millis() - until) > 0) return -1;
      int r = c.read(buf, sizeof buf);
      if (r < 0) return -1;
      n = r;
      at = 0;
    }
    return buf[at++];
  }
  bool line(char* out, size_t size, uint32_t until) {  // a long line is cut
    size_t k = 0;
    for (;;) {
      int b = byte(until);
      if (b < 0) { out[k] = 0; return false; }
      if (b == '\n') break;
      if (b != '\r' && k < size - 1) out[k++] = b;
    }
    out[k] = 0;
    return true;
  }

  enum Result { OK, AGAIN, NEVER };  // NEVER: trying again would not help
  Result fail(Result r, const char* s) { setWhy(s); return r; }

  Result open(String url) {
    static const char* const NOT_RADIO = "This address is not a radio stream";
    for (int hop = 0; hop < 7; hop++) {
      Url u;
      if (!parse(url, u)) return fail(NEVER, "This station's address is broken");
      c.close();
      secure = u.tls;
      if (const char* e = c.open(u, 7000)) return fail(AGAIN, e);
      // HTTP/1.0, so that servers do not cut the sound in chunks
      String q = "GET " + u.path + " HTTP/1.0\r\nHost: " + u.host;
      if (u.port != (u.tls ? 443 : 80)) q += ":" + String(u.port);
      q += "\r\nUser-Agent: ESP32-Radio/1.0\r\nIcy-MetaData: 1\r\nAccept: */*\r\nConnection: close\r\n\r\n";
      if (!c.write(q)) return fail(AGAIN, "The station hung up");
      n = at = 0;
      metaint = 0;
      chunked = false;
      hint = C_UNKNOWN;
      bool playlist = false, web = false, ogg = false;
      int code = 0;
      String loc;
      char ln[600];
      uint32_t until = millis() + 9000;
      for (int i = 0;; i++) {
        if (i > 100 || !line(ln, sizeof ln, until)) return fail(AGAIN, (int32_t)(millis() - until) > 0 ? "The station does not answer" : "The station hung up");
        if (!ln[0]) break;
        if (!i) { const char* s = strchr(ln, ' '); code = s ? atoi(s + 1) : 0; continue; }  // "HTTP/1.x 200 OK" or "ICY 200 OK"
        char* v = strchr(ln, ':');
        if (!v) continue;
        *v++ = 0;
        while (*v == ' ') v++;
        if (!strcasecmp(ln, "location")) loc = v;
        else if (!strcasecmp(ln, "icy-metaint")) metaint = constrain(atoi(v), 0, 1000000);
        else if (!strcasecmp(ln, "icy-br")) icyKbps = constrain(atoi(v), 0, 512);
        else if (!strcasecmp(ln, "icy-name")) setText(rawName, sizeof rawName, v);
        else if (!strcasecmp(ln, "transfer-encoding")) chunked = strcasestr(v, "chunked");
        else if (!strcasecmp(ln, "content-type")) {
          playlist = strcasestr(v, "mpegurl") || strcasestr(v, "scpls") || strcasestr(v, "xspf");
          web = !strncasecmp(v, "text/", 5);
          ogg = strcasestr(v, "ogg") || strcasestr(v, "opus") || strcasestr(v, "flac");
          hint = strcasestr(v, "aac") ? C_AAC : strcasestr(v, "mpeg") || strcasestr(v, "mp3") ? C_MP3 : C_UNKNOWN;
        }
      }
      if (code == 200) {
        if (ogg) return fail(NEVER, "This station uses a sound format I cannot play");
        if (playlist || web) {  // a small text file with the real address in it
          url = "";
          bool goesOn = true;
          for (int i = 0; i < 40 && goesOn; i++) {
            goesOn = line(ln, sizeof ln, until);  // the last line may have no line end
            if (strstr(ln, "#EXT-X-")) return fail(NEVER, "This station uses a sound format I cannot play");
            char* s = web && !playlist && ln[0] == '<' ? nullptr : strstr(ln, "http");
            if (s) { url = s; url.trim(); break; }
          }
          if (!url.length()) return fail(NEVER, NOT_RADIO);
          continue;
        }
        left = metaint;
        metaLeft = 0;
        chunkStep = 0;
        chunk = 0;
        return OK;
      }
      if (code >= 301 && code <= 308 && loc.length()) {
        if (loc.startsWith("//")) loc = String(u.tls ? "https:" : "http:") + loc;
        else if (!loc.startsWith("http://") && !loc.startsWith("https://")) loc = String(u.tls ? "https://" : "http://") + u.host + ":" + u.port + (loc[0] == '/' ? "" : "/") + loc;
        url = loc;
        continue;
      }
      char t[80];
      if (code == 404 || code == 410) return fail(NEVER, "This station is gone (404)");
      if (code == 401 || code == 403 || code == 451) { snprintf(t, sizeof t, "The station does not let me in (%d)", code); return fail(NEVER, t); }
      if (code == 503) return fail(AGAIN, "The station is full or off the air (503)");
      snprintf(t, sizeof t, code ? "The station answered with error %d" : "The station's answer makes no sense", code);
      return fail(code >= 400 && code < 500 ? NEVER : AGAIN, t);
    }
    return fail(NEVER, "The station sends me around in circles");
  }

  void title() {
    meta[metaN] = 0;
    bool isAd = strstr(meta, "adw_ad='true'") || strstr(meta, "adw_ad=\"true\"");
    char* s = strstr(meta, "StreamTitle='");
    if (!s) return;
    s += 13;
    if (char* e = strstr(s, "';")) *e = 0;  // not at the first ' : "Don't Change" is a real title
    else if (size_t k = strlen(s)) { if (s[k - 1] == '\'') s[k - 1] = 0; }
    if (char* t = strstr(s, "text=\"")) {   // iHeart: Artist - text="Song" song_spot="M" ...
      char* e = strchr(t + 6, '"');
      if (e) *e = 0;
      size_t before = t - s;
      memmove(s + before, t + 6, strlen(t + 6) + 1);
    }
    if (laterN == 3) dropFirst();
    Later& l = later[laterN++];
    l.at = pushed;
    l.ad = isAd;
    strlcpy(l.text, s, sizeof l.text);
  }
  void dropFirst() { laterN--; memmove(later, later + 1, laterN * sizeof later[0]); }
  // A title is shown when its sound is heard, not seconds before. The very first one needs no waiting.
  void showTitles() {
    while (laterN && (!playedMs || (int32_t)(eatenN - later[0].at) >= 0)) {
      setText(rawTitle, sizeof rawTitle, later[0].text);
      ad = later[0].ad;
      dropFirst();
    }
  }
  // Takes the titles out of the sound. Works for any split of the data.
  void sound(const uint8_t* p, size_t k) {
    while (k) {
      if (!metaint) { push(p, k); return; }
      if (metaLeft > 0) {
        size_t m = min(k, (size_t)metaLeft), keep = min(m, sizeof meta - 1 - metaN);
        memcpy(meta + metaN, p, keep);
        metaN += keep;
        metaLeft -= m;
        p += m;
        k -= m;
        if (!metaLeft) { title(); left = metaint; }
      } else if (!left) {
        metaLeft = *p++ * 16;
        k--;
        metaN = 0;
        if (!metaLeft) left = metaint;
      } else {
        size_t m = min(k, (size_t)left);
        push(p, m);
        p += m;
        k -= m;
        left -= m;
      }
    }
  }
  bool feed(const uint8_t* p, size_t k) {  // false = the chunks make no sense or have ended
    if (!chunked) { sound(p, k); return true; }
    while (k) {
      if (chunkStep == 1) {
        size_t m = min(k, (size_t)chunk);
        sound(p, m);
        p += m;
        k -= m;
        if (!(chunk -= m)) chunkStep = 2;
        continue;
      }
      char b = *p++;
      k--;
      if (chunkStep == 2) { if (b == '\n') { chunkStep = 0; chunk = 0; } continue; }
      if (b == '\n') { if (!chunk) return false; chunkStep = 1; }
      else if (isxdigit((uint8_t)b) && chunkStep == 0) { if (chunk > 0xFFFFFF) return false; chunk = chunk * 16 + (b <= '9' ? b - '0' : (b | 32) - 'a' + 10); }
      else if (b != '\r') chunkStep = 3;  // ";name=value" after the size
      else continue;
    }
    return true;
  }
};

void netRun() {
  Net* s = new Net;
  int fails = 0;
  bool first = true, plainFails = false;
  const String url = target;
  while (!ending()) {
    if (WiFi.status() != WL_CONNECTED) {  // the main loop is bringing it back
      if (link != L_RETRY || first) link = L_NOWIFI;
      delay(100);
      continue;
    }
    link = first ? L_CONNECT : L_RETRY;
    // Plain http saves 40 KB of memory, and most stations with an https address answer it too.
    bool swap = url.startsWith("https://") && !plainFails && url.indexOf(':', 8) < 0;
    Net::Result r = s->open(swap ? "http://" + url.substring(8) : url);
    if (r != Net::OK && swap && !ending()) { plainFails = true; r = s->open(url); }
    if (ending()) break;
    uint32_t got = 0;
    if (r == Net::OK) {
      link = L_STREAM;
      setWhy("");
      if (!first) reconnects++;
      first = false;
      uint32_t last = millis();
      s->n -= s->at;
      memmove(s->buf, s->buf + s->at, s->n);  // sound that came with the headers
      while (!ending()) {
        s->showTitles();
        if (room() < sizeof s->buf) { delay(10); last = millis(); continue; }  // full: the server waits for us
        if (!s->n) {
          int k = s->c.read(s->buf, sizeof s->buf);
          if (k < 0 || (!k && millis() - last > STALL_MS)) break;
          if (!k) continue;
          s->n = k;
          last = millis();
        }
        if (!s->feed(s->buf, s->n)) break;
        bytes += s->n;
        got += s->n;
        s->n = 0;
        stackNet = uxTaskGetStackHighWaterMark(nullptr);
      }
      if (!ending()) setWhy("The station hung up");
    }
    s->c.close();
    if (ending()) break;
    fails = got > 64 * 1024 ? 0 : fails + 1;  // a station that only says hello and hangs up is a failure too
    // One that has played gets a few minutes to come back. Else nobody wants to wait long.
    if (playedMs ? fails >= 15 : r == Net::NEVER || fails >= 3) { failed = true; break; }
    link = L_RETRY;
    first = false;
    for (int i = 0; i < min(fails, 8) * 15 && !ending(); i++) { delay(50); s->showTitles(); }
  }
  s->c.close();
  delete s;
}
void netTask(void*) {
  netRun();  // on its own, because vTaskDelete() does not come back to free the strings in there
  __sync_fetch_and_sub(&alive, 1);
  vTaskDelete(nullptr);
}

// ================================================================ sound
void i2sInstall(int hz, int count, int len, QueueHandle_t* events) {
  i2s_driver_uninstall(I2S_NUM_1);  // stops both clocks together, as the amplifier wants it
  i2s_config_t c = {};
  c.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  c.sample_rate = hz;
  c.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  c.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
  c.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  c.dma_buf_count = count;
  c.dma_buf_len = len;
  c.tx_desc_auto_clear = true;
  i2s_driver_install(I2S_NUM_1, &c, events ? 24 : 0, events);
  i2s_pin_config_t p = {};
  p.mck_io_num = I2S_PIN_NO_CHANGE;
  p.bck_io_num = PIN_SPK_BCLK;
  p.ws_io_num = PIN_SPK_LRCLK;
  p.data_out_num = PIN_SPK_DIN;
  p.data_in_num = I2S_PIN_NO_CHANGE;
  i2s_set_pin(I2S_NUM_1, &p);
  i2s_zero_dma_buffer(I2S_NUM_1);
}

// Looks for two frames in a row, because servers name the wrong format now and then.
Codec sniff(const uint8_t* b, size_t n) {
  static const uint16_t BR1[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
  static const uint16_t BR2[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
  static const uint16_t SR[4] = {44100, 48000, 32000, 0};
  static const uint32_t AACR[16] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350, 0, 0, 0};
  for (size_t i = 0; i + 8 < n; i++) {
    if (b[i] != 0xFF) continue;
    if ((b[i + 1] & 0xF6) == 0xF0) {  // AAC with ADTS headers
      size_t len = (b[i + 3] & 3) << 11 | b[i + 4] << 3 | b[i + 5] >> 5;
      if (len > 7 && i + len + 1 < n && b[i + len] == 0xFF && (b[i + len + 1] & 0xF6) == 0xF0) {
        coreRate = AACR[b[i + 2] >> 2 & 15];
        coreCh = (b[i + 2] & 1) << 2 | b[i + 3] >> 6;
        return C_AAC;
      }
    } else if ((b[i + 1] & 0xE6) == 0xE2) {  // MPEG layer 3
      int ver = b[i + 1] >> 3 & 3, sr = SR[b[i + 2] >> 2 & 3] >> (ver == 3 ? 0 : ver == 2 ? 1 : 2);
      int br = (ver == 3 ? BR1 : BR2)[b[i + 2] >> 4];
      if (ver == 1 || !sr || !br) continue;
      size_t len = (ver == 3 ? 144000 : 72000) * br / sr + (b[i + 2] >> 1 & 1);
      if (i + len + 1 < n && b[i + len] == 0xFF && (b[i + len + 1] & 0xFE) == (b[i + 1] & 0xFE)) return C_MP3;
    }
  }
  return C_UNKNOWN;
}

struct Speaker {
  int hz = 0, up = 1;       // up: samples sent for each one decoded
  float gain = 0;
  int prev = 0;
  int64_t wroteAt = 0;
  int16_t out[512];

  void tune(int r) {
    // The amplifier only follows 8, 16, 32, 44.1, 48, 88.2 and 96 kHz, so 22.05 and 24 kHz are sent twice as fast.
    up = r == 22050 || r == 24000 ? 2 : r == 11025 || r == 12000 ? 4 : 1;
    hz = r;
    i2s_zero_dma_buffer(I2S_NUM_1);
    i2s_set_sample_rates(I2S_NUM_1, r * up);
    wroteAt = 0;
  }
  void write(int n) {
    int64_t t = esp_timer_get_time();
    if (wroteAt) { uint32_t gap = (t - wroteAt) / 1000; if (gap > worstMs) worstMs = gap; }
    size_t w;
    i2s_write(I2S_NUM_1, out, n * 2, &w, portMAX_DELAY);
    wroteAt = esp_timer_get_time();
  }
  // Mixes to mono, applies the volume and sends it. Waits until there is room, which sets the pace of the task.
  void play(const int16_t* s, int frames, int ch, bool fadeOut) {
    float want = fadeOut ? 0 : sfx::gain() * dim, k = fadeOut ? 0.006f : 0.0006f;
    int m = 0;
    uint32_t w = histW;
    for (int i = 0; i < frames; i++) {
      int v = ch == 2 ? (s[2 * i] + s[2 * i + 1]) / 2 : s[i];
      hist[w++ % HIST] = v;
      gain += (want - gain) * k;  // no jumps, so no clicks
      int y = v * gain;
      for (int j = 1; j <= up; j++) out[m++] = prev + (y - prev) * j / up;
      prev = y;
      if (m > 508) { write(m); m = 0; }
    }
    if (m) write(m);
    histW = w;
    markPos = w - DMA_N * DMA_LEN / up;  // about what the speaker plays at this moment
    markUs = micros();
    histRate = hz;
  }
};

void decTask(void*) {
  static bool registered = false;
  if (!registered) { registered = true; esp_aac_dec_register(); esp_mp3_dec_register(); }
  esp_audio_simple_dec_handle_t dec = nullptr;
  Codec codec = C_UNKNOWN;
  size_t cap = 8192, silent = 0;
  uint8_t* pcm = (uint8_t*)heap_caps_malloc(cap, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!pcm) pcm = (uint8_t*)ps_malloc(cap);
  Speaker* spk = new Speaker;
  uint32_t busyUs = 0, soundUs = 0, restUs = 0, waitFrom = millis();
  uint32_t rateBytes = 0, rateMs = 0;  // to measure the real bit rate
  bool again = false, ended = false;  // again: it ran dry before, so start with more in the buffer

  while (!ended) {
    ended = quit;  // one more round, to fade out
    size_t u = used();
    if (!sounding) {
      if (ended) break;
      // Start with 2 s of sound, 4 s after a dropout. A slow server gets less after 6 s.
      uint32_t need = constrain(bytesPerSecond() * (again ? 4 : 2), 16 * 1024, 160 * 1024);
      needBytes = need;
      bool late = millis() - waitFrom > 6000 && u > (size_t)bytesPerSecond();
      if (u < need && !late) {
        if (failed) break;
        delay(15);
        continue;
      }
      if (!dec) {
        codec = sniff(ring + tail, min(min(u, RING - tail), (size_t)8192));
        if (codec == C_UNKNOWN) codec = hint;
        if (codec == C_UNKNOWN) { giveUp("This is not sound I can play"); break; }
        esp_aac_dec_cfg_t ac = ESP_AAC_DEC_CONFIG_DEFAULT();
        ac.aac_plus_enable = true;
        esp_audio_simple_dec_cfg_t cfg = {};
        cfg.dec_type = codec == C_AAC ? ESP_AUDIO_SIMPLE_DEC_TYPE_AAC : ESP_AUDIO_SIMPLE_DEC_TYPE_MP3;
        if (codec == C_AAC) { cfg.dec_cfg = &ac; cfg.cfg_size = sizeof ac; }
        if (esp_audio_simple_dec_open(&cfg, &dec)) { dec = nullptr; giveUp("Not enough memory to play this"); break; }
        hint = codec;
      }
      spk->gain = 0;
      spk->wroteAt = 0;
      xQueueReset(dmaEvents);
      sounding = true;
    }
    if (u < 1024 && !ended) {
      sounding = false;
      waitFrom = millis();
      spk->gain = 0;
      spk->prev = 0;
      if (failed) break;
      dropouts++;
      again = true;
      continue;
    }
    size_t t = tail;
    esp_audio_simple_dec_raw_t raw = {};
    raw.buffer = ring + t;
    raw.len = min(min(u, RING - t), (size_t)2048);
    esp_audio_simple_dec_out_t o = {};
    o.buffer = pcm;
    o.len = cap;
    if (!raw.len) break;
    int64_t t0 = esp_timer_get_time();
    int e = esp_audio_simple_dec_process(dec, &raw, &o);
    busyUs += esp_timer_get_time() - t0;
    if (e == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH && o.needed_size > cap && o.needed_size < 65536) {
      free(pcm);
      cap = o.needed_size;
      pcm = (uint8_t*)ps_malloc(cap);
      if (!pcm) { giveUp("Not enough memory to play this"); break; }
      ended = false;
      continue;
    }
    size_t eaten = min<size_t>(raw.consumed, raw.len);
    if (e < 0 && !eaten) eaten = 1;  // broken data: step over it
    tail = (t + eaten) % RING;
    eatenN += eaten;
    rateBytes += eaten;
    if (e < 0 || !o.decoded_size) {
      silent += eaten ? eaten : 64;  // a picture at the start of a stream can be big
      if (silent > 200 * 1024) { giveUp("This is not sound I can play"); break; }
      if (!eaten) delay(1);
      ended = ended && silent > 8192;  // a frame may need more than one round
      continue;
    }
    silent -= min(silent, (size_t)2048);  // more than any frame has. Noise looks like a frame now and then, but not that often
    esp_audio_simple_dec_info_t di = {};
    esp_audio_simple_dec_get_info(dec, &di);
    if (di.sample_rate < 8000 || di.sample_rate > 48000 || di.channel < 1 || di.channel > 2 || di.bits_per_sample != 16) { giveUp("This is not sound I can play"); break; }
    if ((int)di.sample_rate != spk->hz) spk->tune(di.sample_rate);
    rate = di.sample_rate;
    channels = di.channel;
    int frames = o.decoded_size / 2 / di.channel;
    if (!playedMs) startMs = millis() - askedAt;
    spk->play((int16_t*)pcm, frames, di.channel, ended);
    uint32_t us = frames * 1000000LL / di.sample_rate;
    soundUs += us;
    restUs += us;
    playedMs += restUs / 1000;
    restUs %= 1000;
    rateMs += us / 1000;
    if (rateMs > 4000) { kbps = rateBytes * 8 / rateMs; rateBytes = rateMs = 0; }
    if (soundUs > 1000000) { load = (float)busyUs / soundUs; busyUs = soundUs = 0; stackDec = uxTaskGetStackHighWaterMark(nullptr); }
    i2s_event_t ev;
    while (xQueueReceive(dmaEvents, &ev, 0) == pdTRUE) if (ev.type == I2S_EVENT_TX_Q_OVF && playedMs > 300 && !ended) starved++;
  }
  sounding = false;
  if (playedMs) delay(DMA_N * DMA_LEN * 1000 / 44100);  // let the end of the fade reach the speaker
  histW = 0;
  if (dec) esp_audio_simple_dec_close(dec);
  free(pcm);
  delete spk;
  quit = true;  // nobody listens any more, so the network task can go too
  __sync_fetch_and_sub(&alive, 1);
  vTaskDelete(nullptr);
}

// ================================================================ main loop side
bool allocate() {
  if (!ring) ring = (uint8_t*)ps_malloc(RING);
  if (!hist) hist = (int16_t*)ps_calloc(HIST, 2);
  if (!tables && (tables = (float*)malloc((FFT + FFT) * sizeof(float)))) {
    for (int i = 0; i < FFT; i++) tables[i] = 0.5f - 0.5f * cosf(TWO_PI * i / FFT);
    for (int i = 0; i < FFT / 2; i++) { tables[FFT + i] = cosf(TWO_PI * i / FFT); tables[FFT + FFT / 2 + i] = sinf(TWO_PI * i / FFT); }
  }
  if (!work) work = (float*)heap_caps_malloc(2 * FFT * sizeof(float), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  return ring && hist && tables && work;
}

void launch() {
  strlcpy(target, next.c_str(), sizeof target);
  next = "";
  head = tail = 0;
  pushed = eatenN = 0;
  quit = failed = sounding = ad = secure = false;
  link = WiFi.status() == WL_CONNECTED ? L_CONNECT : L_NOWIFI;
  hint = C_UNKNOWN;
  icyKbps = kbps = rate = channels = coreRate = coreCh = 0;
  bytes = dropouts = starved = reconnects = worstMs = startMs = playedMs = 0;
  histW = 0;
  load = 0;
  setText(rawTitle, sizeof rawTitle, "");
  setText(rawName, sizeof rawName, "");
  setWhy("");
  if (!allocate()) { giveUp("Not enough memory to play this"); return; }
  if (!speaker) {
    speaker = true;
    sfx::takeover(true);
    i2sInstall(44100, DMA_N, DMA_LEN, &dmaEvents);
  }
  alive = 2;
  if (xTaskCreatePinnedToCore(decTask, "raddec", 10240, nullptr, 6, nullptr, 1) != pdPASS) { alive = 0; giveUp("Not enough memory to play this"); return; }
  if (xTaskCreatePinnedToCore(netTask, "radnet", 7168, nullptr, 4, nullptr, 0) != pdPASS) { giveUp("Not enough memory to play this"); quit = true; __sync_fetch_and_sub(&alive, 1); }
}

void release() {
  if (!speaker) return;
  speaker = false;
  i2sInstall(sfx::RATE, 6, 128, nullptr);  // exactly what core.cpp set up
  dmaEvents = nullptr;
  sfx::takeover(false);
  if (WiFi.getMode() != WIFI_OFF) net::sleepMode();
}
}  // namespace

void play(const String& url) {
  next = url;
  wanted = true;
  askedAt = millis();
  if (alive) quit = true;
  else poll();
}
void stop() {
  next = "";
  wanted = false;
  if (alive) quit = true;
  else failed = false;
}
void poll() {
  if (alive) {
    // Full speed Wi-Fi while playing, but never together with Bluetooth: that crashes.
    if (millis() - sleepAt > 1000 && !quit) {
      sleepAt = millis();
      if (!bt::on() && WiFi.getSleep() != WIFI_PS_NONE) WiFi.setSleep(WIFI_PS_NONE);
    }
    return;
  }
  if (next.length()) launch();
  else release();
}
void end() {
  stop();
  while (alive) delay(5);  // every wait in the tasks is short
  delay(10);               // the idle tasks free their stacks
  poll();
  free(ring);
  free(hist);
  free(tables);
  free(work);
  ring = nullptr;
  hist = nullptr;
  tables = work = nullptr;
}
void level(float v01) { dim = constrain(v01, 0.0f, 1.0f); }
bool active() { return wanted && (next.length() || !failed || sounding); }
State state() {
  if (!wanted) return OFF;
  if (next.length()) return CONNECTING;
  if (sounding) return PLAYING;
  if (failed) return FAILED;
  switch (link) {
    case L_CONNECT: return CONNECTING;
    case L_STREAM: return BUFFERING;
    case L_RETRY: return RETRYING;
    default: return NO_WIFI;
  }
}
Info info() {
  Info i;
  i.state = state();
  if (next.length()) return i;
  i.title = getText(rawTitle, sizeof rawTitle);
  if (i.title.length() < 3) i.title = "";  // "-" and the like
  i.name = getText(rawName, sizeof rawName);
  i.error = getText(why, sizeof why);
  i.kbps = icyKbps;
  if (int k0 = icyKbps ? icyKbps : kbps) {  // show the usual number next to it
    i.kbps = 0;
    static const uint16_t USUAL[] = {16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
    for (int k : USUAL) if (abs(k - k0) <= abs(i.kbps - k0)) i.kbps = k;
  }
  i.rate = rate;
  i.channels = channels;
  bool sbr = coreRate && rate == 2 * coreRate;
  if (rate) i.codec = hint == C_MP3 ? "MP3" : !sbr ? "AAC" : coreCh == 1 && channels == 2 ? "AAC+ v2" : "AAC+";
  i.secure = secure;
  i.ad = ad;
  size_t u = alive && !quit ? used() : 0;
  i.ahead = (float)u / bytesPerSecond();
  i.ready01 = min(1.0f, (float)u / needBytes);
  i.bytes = bytes;
  i.played = playedMs / 1000;
  i.dropouts = dropouts;
  i.starved = starved;
  i.reconnects = reconnects;
  i.startMs = startMs;
  i.worstMs = worstMs;
  i.load = load;
  i.stackNet = stackNet;
  i.stackDec = stackDec;
  return i;
}

bool spectrum(float* out, int bands) {
  uint32_t w = histW;
  int r = histRate;
  if (!sounding || w < FFT + DMA_N * DMA_LEN || !r || !tables) { for (int i = 0; i < bands; i++) out[i] = 0; return false; }
  uint32_t endPos = markPos + (uint32_t)((uint64_t)(uint32_t)(micros() - markUs) * r / 1000000);
  if ((int32_t)(w - endPos) < 0) endPos = w;
  float *re = work, *wi = work + FFT;
  const float *win = tables, *co = tables + FFT, *si = tables + FFT + FFT / 2;
  for (int i = 0, j = 0; i < FFT; i++) {  // straight into bit-reversed order
    re[j] = hist[(endPos - FFT + i) % HIST] * win[i] / 32768;
    wi[j] = 0;
    int bit = FFT >> 1;
    while (j & bit) { j ^= bit; bit >>= 1; }
    j |= bit;
  }
  for (int len = 2; len <= FFT; len <<= 1) {
    int half = len / 2, step = FFT / len;
    for (int k = 0; k < half; k++) {
      float c = co[k * step], s = -si[k * step];
      for (int i = k; i < FFT; i += len) {
        float tr = re[i + half] * c - wi[i + half] * s, ti = re[i + half] * s + wi[i + half] * c;
        re[i + half] = re[i] - tr;
        wi[i + half] = wi[i] - ti;
        re[i] += tr;
        wi[i] += ti;
      }
    }
  }
  float lo = 70, hi = min(13000, r * 45 / 100), hz = (float)r / FFT;
  for (int b = 0; b < bands; b++) {
    float f0 = lo * powf(hi / lo, (float)b / bands), f1 = lo * powf(hi / lo, (float)(b + 1) / bands);
    int a = max(1, (int)lroundf(f0 / hz)), z = max(a, (int)lroundf(f1 / hz) - 1);
    float m = 0;
    for (int k = a; k <= z && k < FFT / 2; k++) m = max(m, re[k] * re[k] + wi[k] * wi[k]);
    float db = 10 * log10f(m / (FFT * FFT / 16.0f) + 1e-9f) + 14.0f * b / bands;  // music has less of the high notes, so lift them
    out[b] = constrain((db + 52) / 46, 0.0f, 1.0f);
  }
  return true;
}

String plain(const char* s) {
  static const char* const CYRILLIC[] = {"a", "b", "v", "g", "d", "e", "zh", "z", "i", "y", "k", "l", "m", "n", "o", "p", "r", "s", "t", "u", "f", "kh", "ts", "ch", "sh", "shch", "", "y", "", "e", "yu", "ya"};
  static const char* const GREEK[] = {"a", "v", "g", "d", "e", "z", "i", "th", "i", "k", "l", "m", "n", "x", "o", "p", "r", "s", "s", "t", "y", "f", "ch", "ps", "o"};
  auto add = [](String& to, const char* sound, bool big) { if (*sound) { to += big ? (char)toupper(*sound) : *sound; to += sound + 1; } };
  // U+00C0 to U+017F without their accents
  static const char LATIN[] =
    "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty"
    "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
  String o;
  for (const uint8_t* p = (const uint8_t*)s; *p;) {
    uint32_t c = *p;
    int n = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
    bool utf = n > 1;
    for (int i = 1; i < n; i++) if ((p[i] & 0xC0) != 0x80) { utf = false; break; }
    if (utf) { c &= 0xFF >> (n + 1); for (int i = 1; i < n; i++) c = c << 6 | (p[i] & 0x3F); }
    else n = 1;  // old servers send Latin-1, whose codes are the same numbers
    p += n;
    if (c == '&') {
      static const struct { const char* from; char to; } NAMES[] = {{"amp;", '&'}, {"quot;", '"'}, {"apos;", '\''}, {"#39;", '\''}, {"#039;", '\''}, {"lt;", '<'}, {"gt;", '>'}, {"nbsp;", ' '}};
      for (auto& e : NAMES) if (!strncmp((const char*)p, e.from, strlen(e.from))) { c = e.to; p += strlen(e.from); break; }
      o += (char)c;
    } else if (c == '`') o += '\'';
    else if (c < 32) o += ' ';
    else if (c < 127) o += (char)c;
    else if (c >= 0xC0 && c < 0x180) o += LATIN[c - 0xC0];
    else if (c >= 0x410 && c < 0x450) add(o, CYRILLIC[c % 32 ^ 16], c < 0x430);
    else if (c >= 0x450 && c < 0x460) add(o, c == 0x451 ? "yo" : c == 0x454 ? "ye" : c == 0x457 ? "yi" : "i", false);
    else if (c >= 0x400 && c < 0x410) add(o, c == 0x401 ? "yo" : c == 0x404 ? "ye" : c == 0x407 ? "yi" : "i", true);
    else if ((c >= 0x391 && c < 0x3AA) || (c >= 0x3B1 && c < 0x3CA)) add(o, GREEK[(c - 0x391) % 32], c < 0x3B1);
    else if (c >= 0x386 && c < 0x3CF) add(o, strchr("\x86\xAC", c & 0xFF) ? "a" : strchr("\x88\xAD", c & 0xFF) ? "e" : strchr("\x8C\x8F\xCC\xCE", c & 0xFF) ? "o" : strchr("\x8E\xAB\xCB\xCD", c & 0xFF) ? "y" : "i", c < 0x3AC);
    else if (c == 0xA0) o += ' ';
    else if (c == 0x2018 || c == 0x2019 || c == 0xB4) o += '\'';
    else if (c == 0x201C || c == 0x201D || c == 0xAB || c == 0xBB) o += '"';
    else if (c >= 0x2010 && c <= 0x2015) o += '-';
    else if (c == 0x2026) o += "...";
    else if (c == 0x2022 || c == 0xB7) o += '-';
    else if (c >= 0x300 && c < 0x370) continue;  // an accent of its own
    else if (c >= 0xA0 && c < 0x1F000 && c != 0xFEFF && c != 0xFFFD && !(c >= 0x2000 && c < 0x2E00)) o += '?';  // symbols and smileys vanish
  }
  o.trim();
  return o;
}
}  // namespace player
