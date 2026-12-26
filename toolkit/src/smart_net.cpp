// Sockets for the Smart home task. One rule: no wait that cannot be broken off, and the five search sockets are read during every wait,
// because each holds only six packets and a whole home answers at once.
#include <WiFi.h>
#include <esp_random.h>
#include <lwip/sockets.h>
#include <mbedtls/ssl.h>
#include "smart_in.h"

namespace smart {
PsramJson psram;
std::atomic<bool> quit{false}, urgent{false};
bool background = false, answered = false;
Link plainLink, safeLink;
char* page = nullptr;
size_t pageN = 0;
static int asks[ASKS] = {-1, -1, -1, -1, -1};
static uint8_t* packet = nullptr;  // 1500 bytes for one packet, then 1460 for a piece of an answer
constexpr size_t PACKET = 1500, PIECE = 1460;

bool aborted() { return quit || (background && urgent) || !net::connected(); }

// ---------------------------------------------------------------- search sockets
static int udp(uint16_t port) {
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  if (s < 0) return s;
  int on = 1;
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
  setsockopt(s, SOL_SOCKET, SO_BROADCAST, &on, sizeof on);
  uint8_t ttl = 2;
  setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl);
  in_addr me;
  me.s_addr = (uint32_t)WiFi.localIP();
  setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, &me, sizeof me);
  sockaddr_in a = {};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  if (bind(s, (sockaddr*)&a, sizeof a) < 0) { ::close(s); return -1; }
  fcntl(s, F_SETFL, O_NONBLOCK);
  return s;
}
bool netReady() { return asks[0] >= 0; }
bool netOpen() {
  if (!packet) packet = (uint8_t*)heap_caps_malloc(PACKET + PIECE, MALLOC_CAP_SPIRAM);
  if (!page) page = (char*)heap_caps_malloc(PAGE, MALLOC_CAP_SPIRAM);
  if (!packet || !page) return false;
  for (int i = 0; i < ASK_TUYA; i++) asks[i] = udp(i == ASK_GOVEE ? 4002 : 0);
  if (asks[ASK_SSDP] >= 0) return true;
  netClose();
  return false;
}
void listenOn(uint16_t port) {
  int& s = asks[ASK_TUYA];
  if (s >= 0) ::close(s);
  s = netReady() ? udp(port) : -1;
}
void netClose() {
  tuyaDrop();
  plainLink.close();
  safeLink.close();
  for (int& s : asks) { if (s >= 0) ::close(s); s = -1; }
  if (quit) { free(packet); free(page); packet = nullptr; page = nullptr; }
}
void sendTo(uint32_t ip, uint16_t port, const void* p, size_t n, int from) {
  if (asks[from] < 0 || !ip) return;
  sockaddr_in a = {};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = ip;
  sendto(asks[from], p, n, 0, (sockaddr*)&a, sizeof a);
}
static void hear(int which) {
  sockaddr_in a;
  socklen_t al = sizeof a;
  for (int i = 0; i < 6; i++) {
    int n = recvfrom(asks[which], packet, PACKET - 1, MSG_DONTWAIT, (sockaddr*)&a, &al);
    if (n < 0) return;
    if (!n) continue;
    packet[n] = 0;
    uint32_t ip = a.sin_addr.s_addr;
    if (ip == (uint32_t)WiFi.localIP()) continue;
    if (which == ASK_SSDP) ssdpSaid(ip, (const char*)packet, n);
    else if (which == ASK_MDNS) mdnsSaid(ip, packet, n);
    else if (which == ASK_BULBS) bulbSaid(ip, ntohs(a.sin_port), packet, n);
    else if (which == ASK_TUYA) tuyaSaid(ip, packet, n);
    else goveeSaid(ip, packet, n);
  }
}
bool pump(int fd, bool writing, int ms) {
  uint32_t t0 = millis();
  for (;;) {
    if (aborted()) return false;
    int left = ms - (int)(millis() - t0);
    if (left < 0) left = 0;
    fd_set r, w;
    FD_ZERO(&r);
    FD_ZERO(&w);
    int top = fd;
    if (fd >= 0) FD_SET(fd, writing ? &w : &r);
    for (int s : asks) if (s >= 0) { FD_SET(s, &r); if (s > top) top = s; }
    timeval t = {0, (left < 40 ? left : 40) * 1000};
    int n = select(top + 1, &r, &w, nullptr, &t);
    if (n < 0) { vTaskDelay(2); return false; }
    if (n) for (int i = 0; i < ASKS; i++) if (asks[i] >= 0 && FD_ISSET(asks[i], &r)) hear(i);
    if (fd >= 0 && n && FD_ISSET(fd, writing ? &w : &r)) return true;
    if (fd < 0 && answered) return true;
    if (millis() - t0 >= (uint32_t)ms) return false;
  }
}

// ---------------------------------------------------------------- one connection, plain or TLS
// Devices at home make their own certificates, so there is nothing to check them against. The Hue key only works in this home anyway.
struct Tls { mbedtls_ssl_context ssl; mbedtls_ssl_config conf; };
static int tlsSend(void* fd, const unsigned char* p, size_t n) {
  int k = ::send(*(int*)fd, p, n, MSG_DONTWAIT);
  return k >= 0 ? k : errno == EAGAIN || errno == EWOULDBLOCK ? MBEDTLS_ERR_SSL_WANT_WRITE : -1;
}
static int tlsRecv(void* fd, unsigned char* p, size_t n) {
  int k = ::recv(*(int*)fd, p, n, MSG_DONTWAIT);
  return k >= 0 ? k : errno == EAGAIN || errno == EWOULDBLOCK ? MBEDTLS_ERR_SSL_WANT_READ : -1;
}
static int tlsRandom(void*, unsigned char* p, size_t n) { esp_fill_random(p, n); return 0; }

void Link::close() {
  if (tls) {
    mbedtls_ssl_free(&tls->ssl);
    mbedtls_ssl_config_free(&tls->conf);
    free(tls);
    tls = nullptr;
  }
  if (fd >= 0) ::close(fd);
  fd = -1;
}
bool Link::open(uint32_t toIp, uint16_t toPort, bool secure, int ms) {
  if (fd >= 0 && ip == toIp && port == toPort && millis() - usedAt < 20000) {
    char c;
    int k = tls ? 1 : ::recv(fd, &c, 1, MSG_PEEK | MSG_DONTWAIT);  // did they hang up meanwhile, or say something nobody asked for?
    if (tls || (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))) { usedAt = millis(); return true; }
  }
  close();
  fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;
  fcntl(fd, F_SETFL, O_NONBLOCK);
  int on = 1;
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
  sockaddr_in a = {};
  a.sin_family = AF_INET;
  a.sin_port = htons(toPort);
  a.sin_addr.s_addr = toIp;
  int err = 0;
  socklen_t el = sizeof err;
  uint32_t t0 = millis();
  if ((::connect(fd, (sockaddr*)&a, sizeof a) < 0 && errno != EINPROGRESS) || !pump(fd, true, ms) || getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) < 0 || err) { close(); return false; }
  if (secure) {
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < 70000 || heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) < 20000 || !(tls = (Tls*)calloc(1, sizeof(Tls)))) { close(); return false; }
    mbedtls_ssl_init(&tls->ssl);
    mbedtls_ssl_config_init(&tls->conf);
    int r = mbedtls_ssl_config_defaults(&tls->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    mbedtls_ssl_conf_authmode(&tls->conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&tls->conf, tlsRandom, nullptr);
    if (!r) r = mbedtls_ssl_setup(&tls->ssl, &tls->conf);
    mbedtls_ssl_set_bio(&tls->ssl, &fd, tlsSend, tlsRecv, nullptr);
    while (!r && (r = mbedtls_ssl_handshake(&tls->ssl))) {
      if ((r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) || millis() - t0 > 6000) break;
      if (!pump(fd, r == MBEDTLS_ERR_SSL_WANT_WRITE, 3000)) break;
      r = 0;
    }
    if (r) { close(); return false; }
  }
  ip = toIp;
  port = toPort;
  usedAt = millis();
  return true;
}
bool Link::write(const void* p, size_t n, int ms) {
  const uint8_t* b = (const uint8_t*)p;
  uint32_t t0 = millis();
  while (n) {
    if (fd < 0 || millis() - t0 > (uint32_t)ms) return false;
    int k = tls ? mbedtls_ssl_write(&tls->ssl, b, n) : ::send(fd, b, n, MSG_DONTWAIT);
    if (k > 0) { b += k; n -= k; continue; }
    if (tls ? k != MBEDTLS_ERR_SSL_WANT_READ && k != MBEDTLS_ERR_SSL_WANT_WRITE : errno != EAGAIN && errno != EWOULDBLOCK) return false;
    if (!pump(fd, !tls || k == MBEDTLS_ERR_SSL_WANT_WRITE, ms)) return false;
  }
  return true;
}
int Link::read(void* p, size_t n, int ms) {
  uint32_t t0 = millis();
  while (fd >= 0) {
    int k = tls ? mbedtls_ssl_read(&tls->ssl, (uint8_t*)p, n) : ::recv(fd, p, n, MSG_DONTWAIT);
    if (k > 0) { usedAt = millis(); return k; }
    if (!k || (tls ? k != MBEDTLS_ERR_SSL_WANT_READ && k != MBEDTLS_ERR_SSL_WANT_WRITE : errno != EAGAIN && errno != EWOULDBLOCK)) return 0;
    int left = ms - (int)(millis() - t0);
    if (left <= 0 || !pump(fd, false, left)) return -1;
  }
  return 0;
}

// ---------------------------------------------------------------- HTTP
int http(const Ask& a) {
  char head[640];
  size_t bodyN = a.body ? strlen(a.body) : 0;
  int n = snprintf(head, sizeof head, "%s %s HTTP/1.1\r\nHost: %s:%u\r\nConnection: keep-alive\r\n%s", a.method, a.path, IPAddress(a.ip).toString().c_str(), a.port, a.extra);
  if (n < (int)sizeof head && strcmp(a.method, "GET"))
    n += snprintf(head + n, sizeof head - n, "%s%s%sContent-Length: %u\r\n", bodyN ? "Content-Type: " : "", bodyN ? a.type : "", bodyN ? "\r\n" : "", (unsigned)bodyN);  // also when it is 0: Roku insists
  if (n < (int)sizeof head) n += snprintf(head + n, sizeof head - n, "\r\n");
  if (n >= (int)sizeof head) return 0;
  Link& l = a.secure ? safeLink : plainLink;
  uint8_t* piece = packet + PACKET;
  static Http h;
  for (int go = 0; go < 2; go++) {
    bool old = l.fd >= 0 && l.ip == a.ip && l.port == a.port;
    if (!l.open(a.ip, a.port, a.secure, a.ms < 1500 ? a.ms : 1500)) return 0;
    h.begin(page, PAGE);
    pageN = 0;
    uint32_t t0 = millis();
    bool heard = false;
    if (l.write(head, n) && (!bodyN || l.write(a.body, bodyN)))
      while (!h.done() && !h.bad()) {
        int left = (heard ? a.ms * 2 : a.ms) - (int)(millis() - t0);
        int k = left > 0 ? l.read(piece, PIECE, left) : -1;
        if (k > 0) { heard = true; h.feed((const char*)piece, k); continue; }
        if (!k) h.ended();
        break;
      }
    pageN = h.n;
    if (h.done()) { if (h.close) l.close(); return h.status; }
    l.close();
    if (!old || heard || aborted()) return 0;  // an old connection may have been shut just now: once more with a new one
  }
  return 0;
}
bool jsonPage(JsonDocument& doc, const JsonDocument* filter) {
  auto e = filter ? deserializeJson(doc, (const char*)page, pageN, DeserializationOption::Filter(*filter)) : deserializeJson(doc, (const char*)page, pageN);
  return !e;
}
void pageText(const char*, const char* tag, char* out, size_t size) { xmlText(page, page + pageN, tag, out, size); }
}  // namespace smart
