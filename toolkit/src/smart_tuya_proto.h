#pragma once
// What "Smart Life" (Tuya) devices say on the home network, and how their maker's cloud wants its questions signed.
// Plain C++ without Arduino: tools/mocks/tuya_test.cpp runs it on a computer against tinytuya, which it was checked with.
// Every length comes from a stranger and is checked against what really arrived.
#include "smart_parse.h"

namespace smart {
namespace tuya {
// The arithmetic behind it: mbedtls in smart_tuya.cpp, a small one of its own in the test.
void md5(const void* p, size_t n, uint8_t out[16]);
void sha256(const void* p, size_t n, uint8_t out[32]);
void hmac(const void* key, size_t kn, const void* p, size_t n, uint8_t out[32]);
void ecb(const uint8_t key[16], bool encrypt, uint8_t* p, size_t n);  // in place, n = whole blocks of 16
bool gcm(const uint8_t key[16], bool encrypt, const uint8_t iv[12], const void* aad, size_t an, uint8_t* p, size_t n, uint8_t tag[16]);  // false = the tag doesn't fit
void random(void* p, size_t n);

enum Cmd : uint8_t { HELLO = 3, HELLO_BACK = 4, HELLO_DONE = 5, ORDER = 7, STATUS = 8, ALIVE = 9, QUERY = 0x0A, ORDER_NEW = 0x0D, QUERY_NEW = 0x10, REFRESH = 0x12, WHO_IS = 0x25 };
constexpr size_t FRAME = 4096;  // the longest message that is taken seriously
constexpr uint16_t PORT = 6668;

struct Session {
  uint8_t real[16] = {}, key[16] = {}, nonce[16] = {};  // key: the one for this connection (3.4 and later), otherwise the real one
  int version = 33;                                     // 31 .. 35
  uint32_t seq = 0;
  bool old = false;                                     // answers "data unvalid" to the normal question and wants the points named ("device22")
};
struct Frame { uint32_t cmd = 0, ret = 0; char* text = nullptr; size_t n = 0; };

// ---------------------------------------------------------------- small helpers
inline void big32(uint8_t* p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
inline uint32_t big32(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
inline uint32_t crc32(const uint8_t* p, size_t n) {
  uint32_t c = ~0u;
  while (n--) { c ^= *p++; for (int i = 0; i < 8; i++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0); }
  return ~c;
}
inline void hex(const uint8_t* p, size_t n, char* out, bool upper = false) {  // out: 2 n + 1
  const char* d = upper ? "0123456789ABCDEF" : "0123456789abcdef";
  for (size_t i = 0; i < n; i++) { out[2 * i] = d[p[i] >> 4]; out[2 * i + 1] = d[p[i] & 15]; }
  out[2 * n] = 0;
}
inline int hexNumber(const char* p, int digits) {  // -1 = not hex
  int v = 0;
  while (digits--) {
    char c = *p++ | 32;
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return -1;
    v = v * 16 + (c <= '9' ? c - '0' : c - 'a' + 10);
  }
  return v;
}
inline const char* b64() { return "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; }
inline size_t toB64(const uint8_t* p, size_t n, char* out) {  // p may lie at the end of the room for out
  size_t w = 0;
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
    bool two = i + 1 < n, three = i + 2 < n;
    out[w++] = b64()[v >> 18]; out[w++] = b64()[v >> 12 & 63]; out[w++] = two ? b64()[v >> 6 & 63] : '='; out[w++] = three ? b64()[v & 63] : '=';
  }
  return w;
}
inline size_t fromB64(uint8_t* p, size_t n) {  // in place
  size_t w = 0;
  uint32_t v = 0;
  int bits = 0;
  for (size_t i = 0; i < n && p[i] != '='; i++) {
    const char* at = p[i] ? strchr(b64(), p[i]) : nullptr;
    if (!at) return 0;
    v = v << 6 | (uint32_t)(at - b64());
    if ((bits += 6) >= 8) p[w++] = v >> (bits -= 8);
  }
  return w;
}
inline size_t pad(uint8_t* p, size_t n) { uint8_t k = 16 - n % 16; memset(p + n, k, k); return n + k; }
inline bool unlock(const uint8_t key[16], uint8_t* p, size_t& n) {  // false = this is not the key
  if (!n || n % 16) return false;
  ecb(key, false, p, n);
  uint8_t k = p[n - 1];
  if (!k || k > 16) return false;
  for (size_t i = n - k; i < n; i++) if (p[i] != k) return false;
  n -= k;
  return true;
}
inline void searchKey(uint8_t key[16]) { md5("yGAdlopoPVldABfn", 16, key); }  // the same for everybody: only a wrapper around "here I am"

// ---------------------------------------------------------------- messages
inline bool bare(uint32_t cmd) { return cmd == QUERY || cmd == QUERY_NEW || cmd == REFRESH || cmd == ALIVE || cmd == HELLO || cmd == HELLO_BACK || cmd == HELLO_DONE || cmd == WHO_IS; }  // goes without the version in front
inline size_t pack(Session& s, uint32_t cmd, const void* body, size_t n, uint8_t* out, size_t max) {
  if (n * 4 / 3 + 128 > max) return 0;
  bool head = !bare(cmd) && s.version >= 32, gcmFrame = s.version >= 35;
  char ver[4] = {'3', '.', (char)('0' + s.version % 10), 0};
  uint8_t* p = out + (gcmFrame ? 30 : 16);  // where the content starts
  size_t k = 0;
  auto version = [&] { memcpy(p, ver, 3); memset(p + 3, 0, 12); k = 15; };
  if (s.version >= 34) {
    if (head) version();
    memcpy(p + k, body, n);
    k += n;
    if (!gcmFrame) ecb(s.key, true, p, k = pad(p, k));
  } else if (s.version >= 32) {
    if (head) version();
    memcpy(p + k, body, n);
    n = pad(p + k, n);
    ecb(s.key, true, p + k, n);
    k += n;
  } else if (cmd == ORDER) {  // 3.1: "3.1", 16 digits of a checksum, base64
    size_t whole = n + 16 - n % 16, text = (whole + 2) / 3 * 4;
    uint8_t *q = p + 19, *raw = q + text - whole;
    memcpy(raw, body, n);
    pad(raw, n);
    ecb(s.key, true, raw, whole);
    toB64(raw, whole, (char*)q);
    memcpy(q - 5, "data=", 5);
    memcpy(q + text, "||lpv=3.1||", 11);
    memcpy(q + text + 11, s.real, 16);
    uint8_t sum[16];
    char digits[33];
    md5(q - 5, text + 32, sum);
    hex(sum, 16, digits);
    memcpy(p, ver, 3);
    memcpy(p + 3, digits + 8, 16);
    k = 19 + text;
  } else { memcpy(p, body, n); k = n; }
  s.seq++;
  if (gcmFrame) {
    big32(out, 0x6699);
    out[4] = out[5] = 0;
    big32(out + 6, s.seq);
    big32(out + 10, cmd);
    big32(out + 14, 12 + k + 16);
    random(out + 18, 12);
    gcm(s.key, true, out + 18, out + 4, 14, p, k, p + k);
    big32(p + k + 16, 0x9966);
    return 30 + k + 20;
  }
  size_t tail = s.version >= 34 ? 32 : 4;
  big32(out, 0x55AA);
  big32(out + 4, s.seq);
  big32(out + 8, cmd);
  big32(out + 12, k + tail + 4);
  if (tail == 32) hmac(s.key, 16, out, 16 + k, p + k);
  else big32(p + k, crc32(out, 16 + k));
  big32(p + k + tail, 0xAA55);
  return 16 + k + tail + 4;
}
inline int frameSize(const uint8_t* p, size_t n) {  // 0 = more has to come, -1 = rubbish
  if (n < 4) return 0;
  uint32_t mark = big32(p);
  if (mark != 0x55AA && mark != 0x6699) return -1;
  size_t head = mark == 0x55AA ? 16 : 18;
  if (n < head) return 0;
  uint32_t len = big32(p + head - 4);
  if (len > FRAME - 32 || len < (mark == 0x55AA ? 8 : 28)) return -1;
  size_t all = head + len + (mark == 0x55AA ? 0 : 4);
  return n < all ? 0 : (int)all;
}
// Opens one whole message in place. false = it was made with another key, or is damaged. The text gets a 0 behind it.
inline bool unpack(const Session& s, uint8_t* p, size_t n, Frame& f) {
  f = Frame();
  bool gcmFrame = big32(p) == 0x6699;
  uint8_t* b;
  size_t k;
  auto ret = [&] {  // the device's own verdict in front: three zeros and a digit
    if (k < 4 || b[0] || b[1] || b[2] || (f.cmd == HELLO_BACK && gcmFrame && k < 52)) return;
    f.ret = b[3];
    b += 4;
    k -= 4;
  };
  if (gcmFrame) {
    f.cmd = big32(p + 10);
    b = p + 30;
    k = n - 50;
    if (!gcm(s.key, false, p + 18, p + 4, 14, b, k, b + k)) return false;
    ret();
  } else {
    f.cmd = big32(p + 8);
    size_t tail = s.version >= 34 ? 32 : 4;
    if (n < 20 + tail) return false;
    b = p + 16;
    k = n - 16 - tail - 4;
    if (tail == 32) { uint8_t sum[32]; hmac(s.key, 16, p, 16 + k, sum); if (memcmp(sum, b + k, 32)) return false; }
    else if (crc32(p, 16 + k) != big32(b + k)) return false;
    ret();
    if (s.version >= 34 && k && !unlock(s.key, b, k)) return false;
  }
  if (f.cmd != HELLO_BACK && k) {
    bool named = k >= 15 && b[0] == '3' && b[1] == '.' && b[2] >= '1' && b[2] <= '5';
    if (named && b[2] == '1' && s.version < 34) {
      if (k < 19) return false;
      k = fromB64(b += 19, k - 19);
      if (!unlock(s.key, b, k)) return false;
    } else if (s.version >= 32) {
      if (named || (s.version < 34 && k > 15 && k % 16 == 15)) { b += 15; k -= 15; }
      if (s.version < 34 && k) {
        bool words = k % 16;
        for (size_t i = 0; i < k && words; i++) words = b[i] >= ' ' && b[i] <= '~';
        if (!words && !unlock(s.key, b, k)) return false;  // some complain in plain words
      }
    }
  }
  while (k && *b == '{' && !b[k - 1]) k--;
  if (f.cmd != HELLO_BACK) b[k] = 0;  // there is always the checksum behind it
  f.text = (char*)b;
  f.n = k;
  return true;
}
// 3.4 and later agree on a key for each connection first: we send a random number, it proves that it has the real key, we prove it too.
inline size_t hello(Session& s, uint8_t* out, size_t max) {
  memcpy(s.key, s.real, 16);
  random(s.nonce, 16);
  return pack(s, HELLO, s.nonce, 16, out, max);
}
inline size_t helloDone(Session& s, const Frame& f, uint8_t* out, size_t max) {  // 0 = it has another key
  uint8_t sum[32], both[16], tag[16];
  if (f.cmd != HELLO_BACK || f.n < 48) return 0;
  hmac(s.real, 16, s.nonce, 16, sum);
  if (memcmp(sum, f.text + 16, 32)) return 0;
  for (int i = 0; i < 16; i++) both[i] = s.nonce[i] ^ (uint8_t)f.text[i];
  hmac(s.real, 16, f.text, 16, sum);
  size_t n = pack(s, HELLO_DONE, sum, 32, out, max);
  if (s.version >= 35) gcm(s.real, true, s.nonce, nullptr, 0, both, 16, tag);
  else ecb(s.real, true, both, 16);
  memcpy(s.key, both, 16);
  return n;
}
// The words of a question and of a change. dps for a change: {"20":true}, for a question of an old one the points it should tell.
inline size_t question(const Session& s, const char* id, uint32_t now, const char* dps, char* out, size_t size, uint8_t& cmd) {
  int n;
  cmd = s.old ? ORDER_NEW : s.version >= 34 ? QUERY_NEW : QUERY;
  if (s.old) n = snprintf(out, size, "{\"devId\":\"%s\",\"uid\":\"%s\",\"t\":\"%lu\",\"dps\":%s}", id, id, (unsigned long)now, dps);
  else if (s.version >= 34) n = snprintf(out, size, "{}");
  else n = snprintf(out, size, "{\"gwId\":\"%s\",\"devId\":\"%s\",\"uid\":\"%s\",\"t\":\"%lu\"}", id, id, id, (unsigned long)now);
  return n < (int)size ? n : 0;
}
inline size_t change(const Session& s, const char* id, uint32_t now, const char* dps, char* out, size_t size, uint8_t& cmd) {
  int n;
  cmd = s.version >= 34 ? ORDER_NEW : ORDER;
  if (s.version >= 34) n = snprintf(out, size, "{\"protocol\":5,\"t\":%lu,\"data\":{\"dps\":%s}}", (unsigned long)now, dps);
  else n = snprintf(out, size, "{\"devId\":\"%s\",\"uid\":\"%s\",\"t\":\"%lu\",\"dps\":%s}", id, id, (unsigned long)now, dps);
  return n < (int)size ? n : 0;
}

// ---------------------------------------------------------------- finding them
inline char* found(uint8_t* p, size_t n) {  // what a device calls out, as text; nullptr = something else. p has room for one byte more
  uint8_t key[16];
  searchKey(key);
  char* text = nullptr;
  if (frameSize(p, n) == (int)n) {
    Session s;
    Frame f;
    memcpy(s.key, key, 16);
    s.version = 31;  // the content is opened below: some call out in plain words
    if (!unpack(s, p, n, f) || !f.n) return nullptr;
    text = f.text;
    n = f.n;
  } else { if (n < 16) return nullptr; text = (char*)p; }
  if (*text != '{') { if (!unlock(key, (uint8_t*)text, n)) return nullptr; text[n] = 0; }
  return *text == '{' && strstr(text, "\"gwId\"") ? text : nullptr;
}
inline size_t callOut(const char* ip, uint8_t* out, size_t max) {  // to port 7000: only then the newest (3.5) say where they are
  Session s;
  char t[64];
  searchKey(s.key);
  s.version = 35;
  s.seq = ~0u;
  return pack(s, WHO_IS, t, snprintf(t, sizeof t, "{\"from\":\"app\",\"ip\":\"%s\"}", ip), out, max);
}
inline bool field(const char* s, const char* name, char* out, size_t size) {  // "name":"value" of a flat answer
  size_t k = strlen(name);
  *out = 0;
  while ((s = strstr(s, name))) {
    const char* q = s + k;
    if (s[-1] != '"' || *q != '"') { s = q; continue; }
    while (*++q == ' ' || *q == ':') {}
    if (*q != '"') return false;
    const char* e = strchr(++q, '"');
    if (!e || (size_t)(e - q) >= size) return false;
    memcpy(out, q, e - q);
    out[e - q] = 0;
    return true;
  }
  return false;
}

// ---------------------------------------------------------------- colors. The old form is rrggbb hhhh ss vv, the new one hhhh ssss vvvv (0..1000), some take {"h":..}
struct Colour { int hue = 0, sat = 0, val = 0; };  // 0..359, 0..100, 0..100
inline int colourForm(const char* s) {  // 14, 12 or 6 digits, 1 = {"h":...}, 0 = no color
  size_t n = strlen(s);
  if (*s == '{' && strstr(s, "\"h\"") && strstr(s, "\"v\"")) return 1;
  if (n != 14 && n != 12 && n != 6) return 0;
  for (const char* p = s; *p; p++) if (hexNumber(p, 1) < 0) return 0;
  return (int)n;
}
inline bool readColour(const char* s, int max, Colour& c) {  // max: the number for "full" inside {"h":..}, 255 or 1000
  int f = colourForm(s), h, sa, v;
  auto part = [](int n, int all) { return (n * 100 + all / 2) / all; };  // rounded, or reading and writing in turn washes it out
  if (f == 14) { h = hexNumber(s + 6, 4); sa = part(hexNumber(s + 10, 2), 255); v = part(hexNumber(s + 12, 2), 255); }
  else if (f == 12) { h = hexNumber(s, 4); sa = hexNumber(s + 4, 4) / 10; v = hexNumber(s + 8, 4) / 10; }
  else if (f == 6) {
    int r = hexNumber(s, 2), g = hexNumber(s + 2, 2), b = hexNumber(s + 4, 2), top = r > g ? (r > b ? r : b) : g > b ? g : b;
    toHsv(r, g, b, h = 0, sa = 0);
    v = part(top, 255);
  } else if (f == 1) {
    auto get = [&](const char* k) { const char* p = strstr(s, k); p = p ? strchr(p, ':') : nullptr; return p ? atoi(p + 1) : 0; };
    h = get("\"h\""); sa = part(get("\"s\""), max); v = part(get("\"v\""), max);
  } else return false;
  c.hue = clampInt(h, 0, 360) % 360;
  c.sat = clampInt(sa, 0, 100);
  c.val = clampInt(v, 0, 100);
  return true;
}
inline void writeColour(const Colour& c, int form, int max, char* out, size_t size) {
  Rgb x = hsv(c.hue, c.sat, c.val);
  if (form == 14) snprintf(out, size, "%02x%02x%02x%04x%02x%02x", x.r, x.g, x.b, c.hue, (c.sat * 255 + 50) / 100, (c.val * 255 + 50) / 100);
  else if (form == 6) snprintf(out, size, "%02x%02x%02x", x.r, x.g, x.b);
  else if (form == 1) snprintf(out, size, "{\"h\":%d,\"s\":%d,\"v\":%d}", c.hue, (c.sat * max + 50) / 100, (c.val * max + 50) / 100);
  else snprintf(out, size, "%04x%04x%04x", c.hue, c.sat * 10, c.val * 10);
}

// ---------------------------------------------------------------- the maker's cloud
struct Region { const char *code, *host, *name; };
inline const Region* regions(int& n) {
  static const Region R[] = {{"us", "openapi.tuyaus.com", "Western America"}, {"us-e", "openapi-ueaz.tuyaus.com", "Eastern America"}, {"eu", "openapi.tuyaeu.com", "Central Europe"},
                             {"eu-w", "openapi-weaz.tuyaeu.com", "Western Europe"}, {"in", "openapi.tuyain.com", "India"}, {"cn", "openapi.tuyacn.com", "China"}, {"sg", "openapi-sg.iotbing.com", "Singapore"}};
  n = sizeof R / sizeof *R;
  return R;
}
inline const Region* region(const char* code) {
  int n;
  const Region* r = regions(n);
  for (int i = 0; i < n; i++) if (!strcasecmp(r[i].code, code)) return &r[i];
  return nullptr;
}
// The signature of one question. url: from the first "/", what follows "?" sorted by name. token: "" for the first question. headers: "name:value\n" for each signed one.
inline bool sign(const char* id, const char* secret, const char* token, const char* t, const char* nonce, const char* method, const char* headers, const char* url, const char* body, char out[65]) {
  uint8_t sum[32];
  char digits[65], text[900];
  sha256(body, strlen(body), sum);
  hex(sum, 32, digits);
  int n = snprintf(text, sizeof text, "%s%s%s%s%s\n%s\n%s\n%s", id, token, t, nonce, method, digits, headers, url);
  if (n >= (int)sizeof text) return false;
  hmac(secret, strlen(secret), text, n, sum);
  hex(sum, 32, out, true);
  return true;
}

// ---------------------------------------------------------------- words
// "flame_color" -> "Flame color". The usual codes get the word people use.
inline void readable(const char* code, char* out, size_t size) {
  static const char* const USUAL[][2] = {{"switch", "Power"}, {"switch_1", "Power"}, {"switch_led", "Light"}, {"switch_led_1", "Light"}, {"led_switch", "Light"}, {"bright_value", "Brightness"}, {"bright_value_v2", "Brightness"}, {"bright_value_1", "Brightness"},
                                         {"temp_value", "White, warm to cold"}, {"temp_value_v2", "White, warm to cold"}, {"colour_data", "Color"}, {"colour_data_v2", "Color"}, {"work_mode", "Mode"}, {"scene_data", "Scene"}, {"scene_data_v2", "Scene"},
                                         {"countdown", "Timer"}, {"countdown_1", "Timer"}, {"countdown_set", "Timer"}, {"countdown_left", "Time left"}, {"temp_set", "Temperature wanted"}, {"temp_current", "Temperature now"}, {"temp_set_f", "Temperature wanted"}, {"temp_current_f", "Temperature now"}, {"fault", "Faults"}};
  for (auto& u : USUAL) if (!strcmp(u[0], code)) { snprintf(out, size, "%s", u[1]); return; }
  size_t w = 0;
  for (const char* p = code; *p && w + 1 < size; p++) {
    char c = *p;
    bool start = p == code || p[-1] == '_' || p[-1] == ' ';
    if (start && !strncasecmp(p, "colour", 6)) { for (const char* q = "color"; *q && w + 1 < size; q++) out[w++] = *q; p += 5; continue; }
    if (start && !strncmp(p, "led", 3) && (!p[3] || p[3] == '_')) { for (const char* q = "LED"; *q && w + 1 < size; q++) out[w++] = *q; p += 2; continue; }
    if (c == '_' || c == '-') { if (w && out[w - 1] != ' ') out[w++] = ' '; continue; }
    if (c >= 'A' && c <= 'Z' && p > code && p[-1] >= 'a' && p[-1] <= 'z') { out[w++] = ' '; if (w + 1 >= size) break; c |= 32; }
    out[w++] = c;
  }
  while (w && out[w - 1] == ' ') w--;
  if (size) out[w] = 0;
  if (*out >= 'a' && *out <= 'z') *out -= 32;
}
}  // namespace tuya
}  // namespace smart
