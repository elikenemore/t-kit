#pragma once
// Arduino's Update, pretended: takes and refuses the same as core 2.0.17, and keeps what came in memory
#include <string>
#include "Arduino.h"
inline std::string md5Of(const std::string& in) {
  static const uint32_t ROT[] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
  uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
  std::string m = in + '\x80';
  while (m.size() % 64 != 56) m += '\0';
  for (int i = 0; i < 8; i++) m += (char)((uint64_t)in.size() * 8 >> (8 * i));
  for (size_t at = 0; at < m.size(); at += 64) {
    uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 16; i++) w[i] = (uint8_t)m[at + i * 4] | (uint8_t)m[at + i * 4 + 1] << 8 | (uint8_t)m[at + i * 4 + 2] << 16 | (uint32_t)(uint8_t)m[at + i * 4 + 3] << 24;
    for (int i = 0; i < 64; i++) {
      const int part = i / 16, g = part == 0 ? i : part == 1 ? (5 * i + 1) % 16 : part == 2 ? (3 * i + 5) % 16 : 7 * i % 16;
      const uint32_t f = part == 0 ? (b & c) | (~b & d) : part == 1 ? (d & b) | (~d & c) : part == 2 ? b ^ c ^ d : c ^ (b | ~d);
      const uint32_t x = a + f + (uint32_t)(int64_t)floor(fabs(sin(i + 1.0)) * 4294967296.0) + w[g], r = ROT[part * 4 + i % 4];
      a = d, d = c, c = b, b += x << r | x >> (32 - r);
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d;
  }
  std::string o;
  for (uint32_t v : h) for (int i = 0; i < 4; i++) { char t[3]; snprintf(t, sizeof t, "%02x", v >> (8 * i) & 255); o += t; }
  return o;
}
struct UpdateClass {
  std::string got, want, boot;  // boot: what the next start would take
  size_t size = 0, breaks = SIZE_MAX;  // breaks: the flash can't be written from there on
  const char* why = "No Error";
  int begun = 0;
  bool begin(size_t n) { if (size) return false; got.clear(), want.clear(), why = "No Error", size = n, begun++; return n; }
  bool setMD5(const char* s) { if (strlen(s) != 32) return false; want = s; return true; }
  size_t write(uint8_t* p, size_t n) {
    if (!size) return 0;
    if (n > size - got.size()) return stop("Not Enough Space"), 0;
    if (got.size() + n > breaks) return stop("Flash Write Failed"), 0;
    got.append((const char*)p, n);
    if ((uint8_t)got[0] != 0xE9) return stop("Wrong Magic Byte"), 0;
    return n;
  }
  bool end(bool evenIfRemaining = false) {
    if (!size) return false;
    if (got.size() != size && !evenIfRemaining) return stop("Aborted");
    if (want.size() && md5Of(got) != want) return stop("MD5 Check Failed");
    boot = got;
    size = 0;
    return true;
  }
  void abort() { stop("Aborted"); }
  bool isRunning() { return size; }
  const char* errorString() { return why; }
 private:
  bool stop(const char* s) { size = 0, why = s; return false; }
};
inline UpdateClass Update;
