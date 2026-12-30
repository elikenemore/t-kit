#pragma once
// Takes and refuses the same as the real one, also a last group of four that is not complete: that one is dropped without a word
#include <stdint.h>
#include <string.h>
static const char BASE64_[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
inline int mbedtls_base64_encode(unsigned char* to, size_t room, size_t* got, const unsigned char* p, size_t n) {
  *got = (n + 2) / 3 * 4;
  if (room < *got + 1) return -0x2A;
  for (size_t i = 0; i < n; i += 3) {
    const uint32_t v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
    *to++ = BASE64_[v >> 18], *to++ = BASE64_[v >> 12 & 63], *to++ = i + 1 < n ? BASE64_[v >> 6 & 63] : '=', *to++ = i + 2 < n ? BASE64_[v & 63] : '=';
  }
  *to = 0;
  return 0;
}
inline int mbedtls_base64_decode(unsigned char* to, size_t room, size_t* got, const unsigned char* p, size_t len) {
  size_t n = 0, ends = 0;
  *got = 0;
  for (size_t i = 0; i < len; i++) {
    size_t spaces = 0;
    while (i < len && p[i] == ' ') i++, spaces++;
    if (i == len) break;
    if (p[i] == '\n' || (p[i] == '\r' && i + 1 < len && p[i + 1] == '\n')) continue;
    if (spaces) return -0x2C;
    if (p[i] == '=') { if (++ends > 2) return -0x2C; }
    else if (!p[i] || !strchr(BASE64_, p[i]) || ends) return -0x2C;
    n++;
  }
  if (!n) return 0;
  n = 6 * (n >> 3) + ((6 * (n & 7) + 7) >> 3) - ends;
  if (room < n) { *got = n; return -0x2A; }
  uint32_t v = 0;
  unsigned char* o = to;
  int k = 0, keep = 3;
  for (size_t i = 0; i < len; i++) {
    if (strchr("\r\n ", p[i])) continue;
    v = v << 6 | (p[i] == '=' ? 0 : strchr(BASE64_, p[i]) - BASE64_);
    if (p[i] == '=') keep--;
    if (++k < 4) continue;
    k = 0;
    if (keep > 0) *o++ = v >> 16;
    if (keep > 1) *o++ = v >> 8;
    if (keep > 2) *o++ = v;
  }
  *got = o - to;
  return 0;
}
