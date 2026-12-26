#pragma once
// Reads and builds what smart home devices say. Plain C++ without Arduino, so tools/mocks/parse_test.cpp can feed it rubbish on a PC.
// Everything here comes from strangers: every length is checked against what really arrived, every text goes through plain().
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

namespace smart {

// ---------------------------------------------------------------- text
// UTF-8 from outside -> the plain letters our fonts have. Accents are dropped, control characters and doubled spaces too.
inline void plain(const char* s, size_t n, char* out, size_t size) {
  static const char LATIN[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";  // U+00C0 .. U+00FF
  static const char MORE[] = "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiJjJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";  // U+0100 .. U+017F
  size_t w = 0;
  for (size_t i = 0; i < n && s[i] && w + 1 < size;) {
    uint8_t c = s[i++];
    uint32_t u = c;
    int more = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
    if (more < 0) continue;
    if (more) u = c & (0x3F >> more);
    bool whole = true;
    for (int k = 0; k < more; k++) {
      if (i >= n || (s[i] & 0xC0) != 0x80) { whole = false; break; }
      u = u << 6 | (s[i++] & 0x3F);
    }
    if (!whole) continue;
    char to = 0;
    if (u >= 32 && u < 127) to = u;
    else if (u < 32 || u == 0xA0 || (u >= 0x2000 && u <= 0x200A)) to = ' ';
    else if (u >= 0xC0 && u <= 0xFF) to = LATIN[u - 0xC0];
    else if (u >= 0x100 && u < 0x100 + sizeof MORE - 1) to = MORE[u - 0x100];
    else if (u >= 0x2010 && u <= 0x2015) to = '-';
    else if (u == 0x2018 || u == 0x2019 || u == 0x2032) to = '\'';
    else if (u >= 0x201C && u <= 0x201F) to = '"';
    else if (u == 0x2026) to = '.';
    else if (u >= 0x300 && u <= 0x36F) continue;                  // an accent on its own
    else if (u >= 0x1F000 || (u >= 0x2190 && u <= 0x2BFF) || u == 0xFE0F || u == 0x200D || u == 0xAE || u == 0x2122 || u == 0xA9) continue;  // pictures and (R)
    else to = '?';                                                // other alphabets
    if (to == ' ' && (!w || out[w - 1] == ' ')) continue;
    out[w++] = to;
  }
  while (w && out[w - 1] == ' ') w--;
  if (size) out[w] = 0;
}
template <size_t N> void plain(char (&out)[N], const char* s) { plain(s ? s : "", s ? strlen(s) : 0, out, N); }
template <size_t N> void copy(char (&out)[N], const char* s) { snprintf(out, N, "%s", s ? s : ""); }

// Only letters, digits and "._-:" may go into an address we call later. false = refused.
inline bool idOk(const char* s) {
  if (!*s) return false;
  for (; *s; s++)
    if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || strchr("._-:", *s))) return false;
  return true;
}
inline void percent(const char* s, char* out, size_t size) {  // for the end of a URL
  size_t w = 0;
  for (; *s && w + 4 < size; s++) {
    uint8_t c = *s;
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') out[w++] = c;
    else w += snprintf(out + w, size - w, "%%%02X", c);
  }
  out[w] = 0;
}
inline int clampInt(long v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : (int)v; }

// "http://192.168.1.5:8060/some/path". Only http to a plain IPv4 address is understood.
struct Url { uint32_t ip = 0; uint16_t port = 80; char path[100] = "/"; };  // ip in network order, as lwip wants it
inline bool parseIp(const char* s, uint32_t& ip, const char** end = nullptr) {
  uint8_t b[4];
  for (int i = 0; i < 4; i++) {
    if (*s < '0' || *s > '9') return false;
    int v = 0, d = 0;
    while (*s >= '0' && *s <= '9' && d++ < 3) v = v * 10 + *s++ - '0';
    if (v > 255 || (i < 3 && *s++ != '.')) return false;
    b[i] = v;
  }
  memcpy(&ip, b, 4);
  if (end) *end = s;
  return true;
}
inline bool parsePort(const char*& s, uint16_t& port) {
  long v = 0;
  int d = 0;
  while (*s >= '0' && *s <= '9' && d++ < 6) v = v * 10 + *s++ - '0';
  if (v < 1 || v > 65535) return false;
  port = v;
  return true;
}
inline bool parseUrl(const char* s, Url& u) {
  if (strncasecmp(s, "http://", 7)) return false;
  if (!parseIp(s + 7, u.ip, &s)) return false;
  if (*s == ':' && !parsePort(++s, u.port)) return false;
  if (*s && *s != '/') return false;
  if (strlen(s) >= sizeof u.path) return false;
  for (const char* p = s; *p; p++) if (*p <= ' ' || *p > '~') return false;
  copy(u.path, *s ? s : "/");
  return true;
}

// ---------------------------------------------------------------- HTTP answers, fed as they arrive
struct Http {
  char* out = nullptr;
  size_t cap = 0, n = 0;  // the body, with a 0 after it. More than cap is dropped and cut is set
  int status = 0;
  bool cut = false, close = false;
  bool done() const { return at == DONE; }
  bool bad() const { return at == BAD; }
  void begin(char* buf, size_t size) { *this = Http(); out = buf; cap = size - 1; out[0] = 0; }
  void feed(const char* p, size_t len) {
    while (len && at != DONE && at != BAD) {
      if (at == BODY || at == PIECE) {
        size_t k = left < 0 ? len : (size_t)left < len ? (size_t)left : len;
        size_t keep = k < cap - n ? k : cap - n;
        memcpy(out + n, p, keep);
        n += keep;
        out[n] = 0;
        if (keep < k) { cut = true; if (at == PIECE || left < 0 || left > (long)cap * 2) { at = DONE; close = true; return; } }  // do not sit through an endless one
        p += k;
        len -= k;
        if (left >= 0 && !(left -= k)) at = at == BODY ? DONE : PIECE_END;
        continue;
      }
      char c = *p++;
      len--;
      if (c != '\n') { if (c != '\r' && lineN < sizeof line - 1) line[lineN++] = c; if (++seen > 16384) at = BAD; continue; }
      line[lineN] = 0;
      lineN = 0;
      takeLine();
    }
  }
  void ended() { if (at == BODY && left < 0) at = DONE; else if (at != DONE) at = BAD; }  // the other side hung up

 private:
  enum { STATUS, HEADS, BODY, SIZE, PIECE, PIECE_END, TAIL, DONE, BAD } at = STATUS;
  char line[200];
  size_t lineN = 0, seen = 0;
  long left = -1;
  bool chunked = false;
  void takeLine() {
    char* e;
    switch (at) {
      case STATUS:
        if (strncmp(line, "HTTP/1.", 7) || strlen(line) < 12) { at = BAD; return; }
        status = atoi(line + 9);
        if (line[7] == '0') close = true;
        at = HEADS;
        break;
      case HEADS:
        if (!*line) {
          if (status >= 100 && status < 200) { at = STATUS; break; }
          if (chunked) at = SIZE;
          else if (status == 204 || status == 304 || !left) at = DONE;
          else at = BODY;
          if (left < 0) close |= !chunked;
          break;
        }
        if (!strncasecmp(line, "content-length:", 15)) { left = strtol(line + 15, &e, 10); if (left < 0 || e == line + 15) at = BAD; }
        if (!strncasecmp(line, "transfer-encoding:", 18) && strstr(line + 18, "hunked")) chunked = true;
        if (!strncasecmp(line, "connection:", 11) && strcasestr_(line + 11, "close")) close = true;
        break;
      case SIZE:
        left = strtol(line, &e, 16);
        if (e == line || left < 0) at = BAD;
        else at = left ? PIECE : TAIL;
        break;
      case PIECE_END: at = *line ? BAD : SIZE; break;
      case TAIL: if (!*line) at = DONE; break;
      default: break;
    }
  }
  static bool strcasestr_(const char* s, const char* w) { size_t n = strlen(w); for (; *s; s++) if (!strncasecmp(s, w, n)) return true; return false; }
};

// ---------------------------------------------------------------- XML, just enough: the text between <tag> and </tag>, whatever stands before the ':'
struct Span { const char* p = nullptr; size_t n = 0; explicit operator bool() const { return p; } const char* end() const { return p + n; } };
inline Span xml(const char* p, const char* end, const char* tag, Span* attrs = nullptr) {
  size_t tn = strlen(tag);
  if (!p) return {};
  while (p < end && (p = (const char*)memchr(p, '<', end - p))) {
    const char* q = ++p;
    if (q < end && (*q == '/' || *q == '!' || *q == '?')) continue;
    const char* name = q;
    while (q < end && *q != '>' && *q != ' ' && *q != '/' && *q != '\t' && *q != '\n' && *q != '\r') { if (*q == ':') name = q + 1; q++; }
    if ((size_t)(q - name) != tn || memcmp(name, tag, tn)) continue;
    const char* a = q;
    char quote = 0;
    while (q < end && (quote || *q != '>')) { if (quote ? *q == quote : (*q == '"' || *q == '\'')) quote = quote ? 0 : *q; q++; }
    if (q >= end) return {};
    if (attrs) *attrs = {a, (size_t)(q - a)};
    if (q[-1] == '/') return {q, 0};
    const char* body = ++q;
    int deep = 0;
    while (q < end && (q = (const char*)memchr(q, '<', end - q))) {
      const char* from = q++;
      bool shut = q < end && *q == '/';
      if (shut) q++;
      const char* m = q;
      while (q < end && *q != '>' && *q != ' ' && *q != '/' && *q != '\n') { if (*q == ':') m = q + 1; q++; }
      if ((size_t)(q - m) != tn || memcmp(m, tag, tn)) continue;
      if (!shut) { const char* g = (const char*)memchr(q, '>', end - q); if (g && g[-1] != '/') deep++; }
      else if (!deep--) return {body, (size_t)(from - body)};
    }
    return {};
  }
  return {};
}
inline size_t unescape(const char* p, size_t n, char* out, size_t size) {  // out may be p itself
  size_t w = 0;
  for (size_t i = 0; i < n && w + 4 < size;) {
    if (p[i] != '&') { out[w++] = p[i++]; continue; }
    const char* e = (const char*)memchr(p + i, ';', n - i < 10 ? n - i : 10);
    if (!e) { out[w++] = p[i++]; continue; }
    size_t k = e - (p + i) - 1;
    const char* s = p + i + 1;
    uint32_t u = 0;
    if (k == 3 && !memcmp(s, "amp", 3)) u = '&';
    else if (k == 2 && !memcmp(s, "lt", 2)) u = '<';
    else if (k == 2 && !memcmp(s, "gt", 2)) u = '>';
    else if (k == 4 && !memcmp(s, "quot", 4)) u = '"';
    else if (k == 4 && !memcmp(s, "apos", 4)) u = '\'';
    else if (k > 1 && *s == '#') u = s[1] == 'x' || s[1] == 'X' ? strtoul(s + 2, nullptr, 16) : strtoul(s + 1, nullptr, 10);
    i += k + 2;
    if (!u || u > 0x10FFFF) continue;
    if (u < 0x80) out[w++] = u;
    else if (u < 0x800) { out[w++] = 0xC0 | u >> 6; out[w++] = 0x80 | (u & 63); }
    else if (u < 0x10000) { out[w++] = 0xE0 | u >> 12; out[w++] = 0x80 | (u >> 6 & 63); out[w++] = 0x80 | (u & 63); }
    else { out[w++] = 0xF0 | u >> 18; out[w++] = 0x80 | (u >> 12 & 63); out[w++] = 0x80 | (u >> 6 & 63); out[w++] = 0x80 | (u & 63); }
  }
  out[w] = 0;
  return w;
}
// The text of a tag, ready to show. false if it is not there.
inline bool xmlText(const char* p, const char* end, const char* tag, char* out, size_t size) {
  Span s = xml(p, end, tag);
  if (size) out[0] = 0;
  if (!s) return false;
  char tmp[400];
  size_t n = unescape(s.p, s.n, tmp, sizeof tmp);
  plain(tmp, n, out, size);
  return true;
}
inline long xmlNumber(const char* p, const char* end, const char* tag, long none = -1) {
  char t[16];
  if (!xmlText(p, end, tag, t, sizeof t) || !((*t >= '0' && *t <= '9') || *t == '-')) return none;
  return strtol(t, nullptr, 10);
}
inline bool xmlIs(const char* p, const char* end, const char* tag, const char* value) {
  char t[24];
  return xmlText(p, end, tag, t, sizeof t) && !strcasecmp(t, value);
}
inline bool attr(Span a, const char* name, char* out, size_t size) {  // name="value"
  size_t nn = strlen(name);
  out[0] = 0;
  for (const char* p = a.p; p && p + nn + 2 < a.end(); p++) {
    if (memcmp(p, name, nn) || p[nn] != '=' || (p > a.p && p[-1] != ' ' && p[-1] != '\n' && p[-1] != '\t')) continue;
    char q = p[nn + 1];
    if (q != '"' && q != '\'') continue;
    const char* v = p + nn + 2;
    const char* e = (const char*)memchr(v, q, a.end() - v);
    if (!e) return false;
    char tmp[200];
    plain(tmp, unescape(v, e - v, tmp, sizeof tmp), out, size);
    return true;
  }
  return false;
}
inline int clockSeconds(const char* s) {  // "0:03:20", "NOT_IMPLEMENTED" gives -1
  int h, m, sec;
  if (sscanf(s, "%d:%d:%d", &h, &m, &sec) != 3 || h < 0 || h > 99 || m < 0 || m > 59 || sec < 0 || sec > 59) return -1;
  return h * 3600 + m * 60 + sec;
}

// ---------------------------------------------------------------- SSDP: header lines in a packet
inline bool header(const char* p, size_t n, const char* name, char* out, size_t size) {
  size_t nn = strlen(name);
  const char* end = p + n;
  out[0] = 0;
  while (p < end) {
    const char* e = (const char*)memchr(p, '\n', end - p);
    if (!e) e = end;
    if ((size_t)(e - p) > nn && p[nn] == ':' && !strncasecmp(p, name, nn)) {
      p += nn + 1;
      while (p < e && *p == ' ') p++;
      while (e > p && (e[-1] == '\r' || e[-1] == ' ')) e--;
      if ((size_t)(e - p) >= size) return false;  // too long to be honest
      memcpy(out, p, e - p);
      out[e - p] = 0;
      return true;
    }
    p = e + 1;
  }
  return false;
}

// ---------------------------------------------------------------- mDNS
constexpr uint16_t DNS_A = 1, DNS_PTR = 12, DNS_TXT = 16, DNS_SRV = 33;
// Reads a name as "part.part.part" and returns the place after it, 0 if it is broken. Dots inside a part become '\1'.
inline size_t dnsName(const uint8_t* m, size_t n, size_t at, char* out, size_t size) {
  size_t after = 0, w = 0;
  for (int hops = 0;;) {
    if (at >= n) return 0;
    uint8_t k = m[at++];
    if (!k) break;
    if (k >= 0xC0) {
      if (at >= n || ++hops > 8) return 0;
      if (!after) after = at + 1;
      at = (k & 0x3F) << 8 | m[at];
      continue;
    }
    if (k > 63 || at + k > n || w + k + 2 > size) return 0;
    if (w) out[w++] = '.';
    for (int i = 0; i < k; i++) out[w++] = m[at + i] == '.' ? 1 : m[at + i] ? m[at + i] : ' ';
    at += k;
  }
  out[w] = 0;
  return after ? after : at;
}
struct DnsRecord { char name[160]; uint16_t type; uint32_t ttl; const uint8_t* data; size_t n, at; };  // at = place of data in the packet
// Calls each(record) for every answer that is whole.
template <class F> void dnsAnswers(const uint8_t* m, size_t n, F each) {
  if (n < 12 || !(m[2] & 0x80)) return;
  auto u16 = [&](size_t i) { return (uint16_t)(m[i] << 8 | m[i + 1]); };
  int questions = u16(4), answers = u16(6) + u16(8) + u16(10);
  size_t at = 12;
  static DnsRecord r;  // only the network task reads mDNS
  for (int i = 0; i < questions; i++) {
    at = dnsName(m, n, at, r.name, sizeof r.name);
    if (!at || (at += 4) > n) return;
  }
  for (int i = 0; i < answers && i < 60; i++) {
    at = dnsName(m, n, at, r.name, sizeof r.name);
    if (!at || at + 10 > n) return;
    r.type = u16(at);
    r.ttl = (uint32_t)u16(at + 4) << 16 | u16(at + 6);
    r.n = u16(at + 8);
    r.at = at + 10;
    if (r.at + r.n > n) return;
    r.data = m + r.at;
    at = r.at + r.n;
    each(r);
  }
}
inline bool txt(const uint8_t* d, size_t n, const char* key, char* out, size_t size) {  // "key=value" pieces
  size_t kn = strlen(key);
  out[0] = 0;
  for (size_t i = 0; i < n;) {
    size_t k = d[i++];
    if (i + k > n) return false;
    if (k > kn && d[i + kn] == '=' && !strncasecmp((const char*)d + i, key, kn)) { plain((const char*)d + i + kn + 1, k - kn - 1, out, size); return true; }
    i += k;
  }
  return false;
}
// One packet asking for several kinds of service at once. unicast: "answer to me alone". Returns its size.
inline size_t dnsQuery(uint8_t* out, size_t size, const char* const* types, int count, bool unicast) {
  size_t w = 12;
  memset(out, 0, 12);
  int asked = 0;
  for (int i = 0; i < count; i++) {
    const char* s = types[i];
    if (w + strlen(s) + 6 > size) break;
    while (*s) {
      const char* dot = strchr(s, '.');
      size_t k = dot ? dot - s : strlen(s);
      if (k > 63) return 0;
      out[w++] = k;
      memcpy(out + w, s, k);
      w += k;
      s += k + (dot ? 1 : 0);
    }
    out[w++] = 0;
    out[w++] = 0; out[w++] = DNS_PTR;
    out[w++] = unicast ? 0x80 : 0; out[w++] = 1;
    asked++;
  }
  out[5] = asked;
  return w;
}

// ---------------------------------------------------------------- Kasa: each byte is mixed with the one before it
inline void kasaMix(uint8_t* p, size_t n) { uint8_t k = 171; for (size_t i = 0; i < n; i++) k = p[i] ^= k; }
inline void kasaClear(uint8_t* p, size_t n) { uint8_t k = 171; for (size_t i = 0; i < n; i++) { uint8_t c = p[i]; p[i] = c ^ k; k = c; } }

// ---------------------------------------------------------------- LIFX: 36 bytes of header, low byte first
inline void put16(uint8_t* p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
inline void put32(uint8_t* p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
inline uint16_t get16(const uint8_t* p) { return p[0] | p[1] << 8; }
constexpr uint32_t LIFX_ME = 0x54424B54;
inline size_t lifx(uint8_t* out, uint16_t type, const uint8_t* mac, uint8_t flags, uint8_t seq, const void* body, size_t n) {  // flags: 1 = answer, 2 = confirm
  memset(out, 0, 36);
  put16(out, 36 + n);
  out[3] = mac ? 0x14 : 0x34;
  put32(out + 4, LIFX_ME);
  if (mac) memcpy(out + 8, mac, 6);
  out[22] = flags;
  out[23] = seq;
  put16(out + 32, type);
  if (n) memcpy(out + 36, body, n);
  return 36 + n;
}
inline bool lifxOk(const uint8_t* p, size_t n) { return n >= 36 && get16(p) == n && (p[3] & 0x0F) == 4; }

// ---------------------------------------------------------------- Chromecast: six protobuf fields
inline size_t varint(uint8_t* p, uint32_t v) { size_t n = 0; do { p[n++] = (v & 127) | (v > 127 ? 128 : 0); v >>= 7; } while (v); return n; }
inline size_t castFrame(uint8_t* out, size_t size, const char* to, const char* space, const char* json) {
  if (strlen(to) + strlen(space) + strlen(json) + 48 > size) return 0;
  size_t w = 4;
  auto field = [&](int f, const char* s) {
    size_t k = strlen(s);
    out[w++] = f << 3 | 2;
    w += varint(out + w, k);
    memcpy(out + w, s, k);
    w += k;
  };
  out[w++] = 1 << 3; out[w++] = 0;
  field(2, "sender-0");
  field(3, to);
  field(4, space);
  out[w++] = 5 << 3; out[w++] = 0;
  field(6, json);
  uint32_t n = w - 4;
  out[0] = n >> 24; out[1] = n >> 16; out[2] = n >> 8; out[3] = n;
  return w;
}
inline bool castRead(const uint8_t* p, size_t n, Span& from, Span& space, Span& json) {
  size_t at = 0;
  auto number = [&](uint32_t& v) { v = 0; for (int k = 0; k < 35 && at < n; k += 7) { uint8_t b = p[at++]; v |= (uint32_t)(b & 127) << (k > 28 ? 28 : k); if (b < 128) return true; } return false; };
  while (at < n) {
    uint32_t key, k;
    if (!number(key) || !number(k)) return false;
    if ((key & 7) == 0) continue;
    if ((key & 7) != 2 || k > n - at) return false;
    Span s{(const char*)p + at, k};
    if (key >> 3 == 2) from = s;
    if (key >> 3 == 4) space = s;
    if (key >> 3 == 6) json = s;
    at += k;
  }
  return (bool)json;
}

// ---------------------------------------------------------------- colour
struct Rgb { uint8_t r, g, b; };
inline Rgb hsv(int hue, int sat, int val = 100) {  // 0..359, 0..100, 0..100
  float h = (hue % 360 + 360) % 360 / 60.0f, s = sat / 100.0f, v = val * 2.55f;
  int i = (int)h;
  float f = h - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
  float r = i == 0 || i == 5 ? v : i == 1 ? q : i == 4 ? t : p, g = i == 1 || i == 2 ? v : i == 0 ? t : i == 3 ? q : p, b = i == 3 || i == 4 ? v : i == 2 ? t : i == 5 ? q : p;
  return {(uint8_t)(r + .5f), (uint8_t)(g + .5f), (uint8_t)(b + .5f)};
}
inline void toHsv(int r, int g, int b, int& hue, int& sat) {
  int hi = r > g ? (r > b ? r : b) : (g > b ? g : b), lo = r < g ? (r < b ? r : b) : (g < b ? g : b), d = hi - lo;
  sat = hi ? (d * 100 + hi / 2) / hi : 0;
  if (!d) return;  // grey: keep the hue it had
  float h = hi == r ? (g - b) / (float)d : hi == g ? 2 + (b - r) / (float)d : 4 + (r - g) / (float)d;
  hue = ((int)lroundf(h * 60) + 360) % 360;
}
inline Rgb kelvinRgb(int k) {  // for the screen only: warm orange to cold blue-white
  float t = k / 100.0f;
  auto c = [](float v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); };
  if (t <= 66) return {255, c(99.47f * logf(t) - 161.12f), t <= 19 ? (uint8_t)0 : c(138.52f * logf(t - 10) - 305.04f)};
  return {c(329.7f * powf(t - 60, -0.1332f)), c(288.12f * powf(t - 60, -0.0755f)), 255};
}
inline void toXy(Rgb c, float& x, float& y) {  // what Hue wants
  auto lin = [](uint8_t v) { float f = v / 255.0f; return f > 0.04045f ? powf((f + 0.055f) / 1.055f, 2.4f) : f / 12.92f; };
  float r = lin(c.r), g = lin(c.g), b = lin(c.b), X = r * 0.4124f + g * 0.3576f + b * 0.1805f, Y = r * 0.2126f + g * 0.7152f + b * 0.0722f, Z = r * 0.0193f + g * 0.1192f + b * 0.9505f, s = X + Y + Z;
  x = s > 0 ? X / s : 0.3127f;
  y = s > 0 ? Y / s : 0.3290f;
}

// ---------------------------------------------------------------- PNG head and the rows of an unpacked one
struct Png { int w = 0, h = 0, depth = 0, kind = 0, bpp = 0; size_t stride = 0; };
inline bool pngHead(const uint8_t* p, size_t n, Png& g) {
  if (n < 33 || memcmp(p, "\x89PNG\r\n\x1a\n", 8) || memcmp(p + 12, "IHDR", 4)) return false;
  auto u32 = [&](size_t i) { return (uint32_t)p[i] << 24 | p[i + 1] << 16 | p[i + 2] << 8 | p[i + 3]; };
  uint32_t w = u32(16), h = u32(20);
  if (!w || !h || w > 800 || h > 800 || p[24] != 8 || p[28]) return false;  // 8 bits a channel, not interlaced
  g.w = w;
  g.h = h;
  g.kind = p[25];
  g.bpp = g.kind == 0 || g.kind == 3 ? 1 : g.kind == 2 ? 3 : g.kind == 4 ? 2 : g.kind == 6 ? 4 : 0;
  g.stride = (size_t)w * g.bpp + 1;
  return g.bpp;
}
inline bool pngUnfilter(uint8_t* raw, const Png& g) {  // raw = h rows of stride bytes, in place
  size_t row = g.stride - 1, b = g.bpp;
  for (int y = 0; y < g.h; y++) {
    uint8_t *p = raw + y * g.stride + 1, *up = y ? p - g.stride : nullptr, f = p[-1];
    if (f > 4) return false;
    if (f) for (size_t i = 0; i < row; i++) {
      int a = i >= b ? p[i - b] : 0, u = up ? up[i] : 0, c = up && i >= b ? up[i - b] : 0;
      if (f == 1) p[i] += a;
      else if (f == 2) p[i] += u;
      else if (f == 3) p[i] += (a + u) / 2;
      else { int e = a + u - c, pa = abs(e - a), pu = abs(e - u), pc = abs(e - c); p[i] += pa <= pu && pa <= pc ? a : pu <= pc ? u : c; }
    }
  }
  return true;
}
}  // namespace smart
