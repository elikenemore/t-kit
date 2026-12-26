// Turns radio pulses and packets into readings. See decode.h. No hardware and no Arduino in here: tools/decode_test.cpp runs it on a PC.
//
// How it works: the pulses are first cut into rows of bits (pwm(), ppm()) or runs of half-bits (halves(), for Manchester
// coding), then each known format checks those. A receiver makes marks longer or shorter by a fixed amount, so everything
// here compares a mark with the space next to it, or takes that amount off first.
#include "decode.h"
#include <algorithm>
#include <stdio.h>
#include <string.h>
#include <vector>

namespace decode {
namespace {
// ---- bits
template <int N> struct Bits {
  uint8_t b[(N + 7) / 8] = {};
  int n = 0;
  void clear() { n = 0; }
  bool full() const { return n >= N; }
  void add(bool v) {
    if (n >= N) return;
    if (!(n & 7)) b[n >> 3] = 0;
    if (v) b[n >> 3] |= 0x80 >> (n & 7);
    n++;
  }
  bool at(int i) const { return i >= 0 && i < n && (b[i >> 3] & (0x80 >> (i & 7))); }  // outside = 0
  uint32_t get(int from, int len) const {
    uint32_t v = 0;
    for (int i = 0; i < len; i++) v = v << 1 | at(from + i);
    return v;
  }
  bool operator==(const Bits& o) const { return n == o.n && !memcmp(b, o.b, (n + 7) / 8); }
};
using Halves = Bits<2048>;
using Data = Bits<192>;

int len(int32_t v) {
  int64_t a = v < 0 ? -(int64_t)v : v;
  return a > 1000000 ? 1000000 : (int)a;
}
bool near(int v, int want, int pct) { return v * 100 >= want * (100 - pct) && v * 100 <= want * (100 + pct); }
bool in(float v, float lo, float hi) { return v >= lo && v <= hi; }
float fToC(float f) { return (f - 32) / 1.8f; }
constexpr float PSI = 6.89476f;

// ---- checksums
uint8_t crc8(const uint8_t* b, int n, uint8_t poly, uint8_t crc = 0) {
  while (n--) {
    crc ^= *b++;
    for (int k = 0; k < 8; k++) crc = crc & 0x80 ? crc << 1 ^ poly : crc << 1;
  }
  return crc;
}
uint16_t crc16(const uint8_t* b, int n, uint16_t poly) {
  uint16_t crc = 0;
  while (n--) {
    crc ^= *b++ << 8;
    for (int k = 0; k < 8; k++) crc = crc & 0x8000 ? crc << 1 ^ poly : crc << 1;
  }
  return crc;
}
uint8_t sum(const uint8_t* b, int n) {
  uint8_t s = 0;
  while (n--) s += *b++;
  return s;
}
bool odd(uint32_t v) {  // odd number of ones
  v ^= v >> 16, v ^= v >> 8, v ^= v >> 4;
  return 0x6996 >> (v & 15) & 1;
}
bool blank(const uint8_t* b, int n) {  // all zero: it passes most checksums, and it is never a real message
  while (n--) if (*b++) return false;
  return true;
}
// Two kinds of shift register checksum that cheap sensors use
uint8_t digest(const uint8_t* b, int n, uint8_t gen, uint8_t key, bool back = false) {
  uint8_t s = 0;
  for (int i = 0; i < n; i++)
    for (int k = 7; k >= 0; k--) {
      if (b[back ? n - 1 - i : i] >> k & 1) s ^= key;
      key = key & 1 ? key >> 1 ^ gen : key >> 1;
    }
  return s;
}
uint8_t digestBack(const uint8_t* b, int n, uint8_t gen, uint8_t key) {
  uint8_t s = 0;
  for (int i = n - 1; i >= 0; i--)
    for (int k = 0; k < 8; k++) {
      if (b[i] >> k & 1) s ^= key;
      key = key & 0x80 ? key << 1 ^ gen : key << 1;
    }
  return s;
}

// ---- rows of bits
struct Row {
  Bits<128> b;
  int unit = 0;    // the short length
  int period = 0;  // one bit
  int before = 0;  // silence in front
  int lead = 0;    // mark in front of that silence
  int times = 1;
};
struct Rows {
  Row r[24];
  int n = 0;
  void push(const Row& x) {
    if (x.b.n < 20) return;
    for (int i = 0; i < n; i++) if (r[i].b == x.b) { r[i].times++; return; }
    if (n < 24) r[n++] = x;
  }
  const Row* best(int lo, int hi) const {  // the one that came most often
    const Row* top = nullptr;
    for (int i = 0; i < n; i++) if (r[i].b.n >= lo && r[i].b.n <= hi && (!top || r[i].times > top->times)) top = &r[i];
    return top;
  }
};

// Long mark + short space = 1, short mark + long space = 0. Mark + space is the same for all bits.
// sync: marks from this length on are not bits; they show how much longer the receiver makes a mark.
void pwm(const int32_t* us, size_t n, int periodLo, int periodHi, int sync, Rows& out) {
  Row row;
  int shorts = 0, shortSum = 0, total = 0, skew = 0, before = 0, lead = 0;
  auto end = [&](int gap, int mark) {
    if (row.b.n) {
      row.unit = shorts ? shortSum / shorts : 0;
      out.push(row);
    }
    row = Row();
    shorts = shortSum = total = 0;
    before = gap, lead = mark;
  };
  for (size_t i = 0; i < n; i++) {
    if (us[i] <= 0) continue;
    int m = len(us[i]), s = i + 1 < n && us[i + 1] < 0 ? len(us[i + 1]) : 1000000;
    if (sync && m >= sync && s < 2 * m) {
      end(s, m);
      if (s * 2 > m) skew = std::max(-80, std::min(80, (m - s) / 2));
      continue;
    }
    int m2 = m - skew, s2 = s + skew, p = m + s;
    int period = row.b.n ? total / row.b.n : 0;
    if (period && p * 100 > period * 118) {  // the final bit runs into the silence
      if (m2 * 8 > period && m2 * 8 < period * 7 && !near(m2, period / 2, 8)) row.b.add(m2 * 2 > period);
      row.period = period;
      end(s, m);
      continue;
    }
    if (period && !near(p, period, 18)) {
      end(before, lead);
      period = 0;
    }
    bool good = p >= periodLo && p <= periodHi && m2 * 8 > p && s2 * 8 > p && !near(m2, s2, 16);
    if (!good) { end(s, m); continue; }
    if (!row.b.n) row.before = before, row.lead = lead;
    row.b.add(m2 > s2);
    total += p;
    row.period = total / row.b.n;
    shortSum += std::min(m2, s2), shorts++;
    if (row.b.full()) end(s, m);
  }
  end(0, 0);
}

// The space tells the bit, the mark is always short. A longer space ends the row.
void ppm(const int32_t* us, size_t n, int markLo, int markHi, int zero, int one, Rows& out) {
  Row row;
  for (size_t i = 0; i < n; i++) {
    if (us[i] <= 0) continue;
    int m = len(us[i]), s = i + 1 < n && us[i + 1] < 0 ? len(us[i + 1]) : 1000000;
    if (m < markLo || m > markHi || s * 10 < zero * 7 || s * 10 > one * 13) {
      out.push(row);
      row.b.clear();
      continue;
    }
    row.b.add(s * 2 > zero + one);
    if (row.b.full()) row.b.clear();
  }
  out.push(row);
}

// ---- half-bits
// Finds the next run of pulses that are all 1 to `most` times T long and writes it as half-bits. i moves behind it.
// balance: the coding has as much on as off, so any difference is the receiver's and is taken off.
bool halves(const int32_t* us, size_t n, size_t& i, int T, int most, bool balance, Halves& out) {
  while (i < n) {
    size_t a = i, e = i;
    int64_t diff = 0;
    while (e < n && us[e] && len(us[e]) * 2 >= T && len(us[e]) * 2 <= (2 * most + 1) * T) diff += us[e++];
    i = e + 1;
    if (e - a < 16) continue;
    int skew = balance ? (int)(diff / (int64_t)(e - a)) : 0;
    skew = std::max(-T / 3, std::min(T / 3, skew));
    out.clear();
    for (size_t k = a; k < e; k++) {
      int l = len(us[k]) - (us[k] > 0 ? skew : -skew);
      int c = std::max(1, std::min(most, (l * 2 + T) / (2 * T)));
      while (c--) out.add(us[k] > 0);
      if (out.full()) { i = k; break; }  // the rest comes at the next call
    }
    if (e < n && us[e] > 0 && len(us[e]) * 4 >= T && len(us[e]) < T) out.add(1), e++;  // some senders cut the last mark short
    if (e >= n || us[e] < 0) out.add(0), out.add(0);  // the last bit may end in the silence
    return true;
  }
  return false;
}
void flip(Halves& h) {
  for (int i = 0; i * 8 < h.n; i++) h.b[i] = ~h.b[i];
}
// Where `bits` of `pattern` end, looking from `from`. -1 = not there
int after(const Halves& h, int from, uint32_t pattern, int bits) {
  uint32_t v = 0, mask = bits >= 32 ? ~0u : (1u << bits) - 1;
  for (int i = from; i < h.n; i++) {
    v = v << 1 | h.at(i);
    if (i - from + 1 >= bits && (v & mask) == (pattern & mask)) return i + 1;
  }
  return -1;
}
// Manchester: on-off gives `first`, off-on the other. Stops at the first pair that is neither.
int manchester(const Halves& h, int at, bool first, Data& out, int most) {
  out.clear();
  for (; out.n < most && at + 1 < h.n && h.at(at) != h.at(at + 1); at += 2) out.add(h.at(at) == first);
  return out.n;
}
// Differential Manchester: always a change between bits, no change inside = 1
int manchesterDiff(const Halves& h, int at, Data& out, int most) {
  out.clear();
  for (; out.n < most && at + 1 < h.n && (at < 1 || h.at(at) != h.at(at - 1)); at += 2) out.add(h.at(at) == h.at(at + 1));
  return out.n;
}

// ---- remotes
void say(Remote& r, const char* model, int bits, uint32_t id, const std::string& text, bool fixed = true) {
  r.model = model, r.bits = bits, r.id = id, r.text = text, r.fixed = fixed;
}
std::string hex(const Bits<128>& b, int n) {
  std::string s;
  for (int i = 0; i < n; i += 4) s += "0123456789ABCDEF"[b.get(i, std::min(4, n - i))];
  return s;
}
std::string flameFan(int flame, int fan) {
  char s[40];
  if (fan) snprintf(s, sizeof s, "On, flame %d, fan %d", flame, fan);
  else snprintf(s, sizeof s, "On, flame %d, fan off", flame);
  return s;
}

// SIT Proflame 2: 7 or 10 words of 26 half-bits, each 1110 + 8 data + pad + parity + stop
bool proflame(const int32_t* us, size_t n, Remote& out) {
  size_t i = 0;
  Halves h;
  while (halves(us, n, i, 450, 3, false, h)) {
    for (int from = 0; from < h.n;) {
      int at = after(h, from, 0b1110, 4);
      if (at < 0) break;
      from = at;
      uint8_t b[10];
      int words = 0;
      for (int p = at - 4; words < 10 && h.get(p, 4) == 0b1110; p += 26, words++) {
        Data d;
        if (manchester(h, p + 4, true, d, 11) < 11 || !d.at(10) || odd(d.get(0, 10)) || d.at(8) != (words == 0)) break;
        b[words] = d.get(0, 8);
      }
      if (words != 7 && words != 10) continue;
      if (words == 10) {  // these carry a checksum of their own
        bool good = true;
        for (int w = 0; w < 2; w++) {
          int acc = 0;
          for (int k = w; k < 8; k += 2) {
            int v = acc ^ b[k], hi = v >> 4, lo = v & 15;
            acc = ((hi ^ hi << 1 ^ lo << 1) & 15) << 4 | (hi ^ lo);
          }
          good &= acc == b[8 + w];
        }
        if (!good) continue;
      }
      int flame = b[4] & 7, fan = b[4] >> 4 & 7, light = b[3] >> 4 & 7, mode = (b[3] & 2) | (b[3] & 1);
      char s[80];
      if (!mode) snprintf(s, sizeof s, "Off");
      else {
        const char* what = mode == 1 ? "On" : mode == 2 ? "Thermostat" : "Smart mode";
        int k = flame ? snprintf(s, sizeof s, "%s, flame %d", what, flame) : snprintf(s, sizeof s, "%s, no flame", what);
        if (fan) snprintf(s + k, sizeof s - k, ", fan %d", fan);
        else snprintf(s + k, sizeof s - k, ", fan off");
      }
      if (light) snprintf(s + strlen(s), sizeof s - strlen(s), ", light %d", light);
      say(out, "Proflame 2", words * 13, (uint32_t)b[0] << 16 | b[1] << 8 | b[2], s);
      return true;
    }
  }
  return false;
}

// Honeywell RT8220A (Vermont Castings, Majestic, Monessen)
bool rt8220a(const int32_t* us, size_t n, Remote& out) {
  static const uint32_t OFF = 0b00111001110110101011, ON = 0b00111101010110111001;
  static const uint32_t FLAME[] = {ON, 0b10111101011110111001, 0b00011101010100111001, 0b10011101011100111001,
                                   0b01111101010011111001, 0b11111101011011111001, 0b01011101010001111001};
  static const uint32_t FAN[] = {ON, 0b00111000011110100111, 0b00111100011110110111, 0b00111011011110100011,
                                 0b00111111011110110011, 0b00111010011110101111, 0b00111110011110111111};
  size_t i = 0;
  Halves h;
  while (halves(us, n, i, 208, 2, true, h)) {
    for (int at = 0; (at = after(h, at, 0b110010011011001100100110, 24)) >= 0;) {
      Data d;
      if (manchester(h, at, true, d, 48) < 48) continue;
      uint32_t state = d.get(28, 20);
      std::string text = state == OFF ? "Off" : "";
      for (int f = 0; f < 7 && text.empty(); f++)
        for (int m = 0; m < 7; m++) if (state == (FLAME[f] ^ FAN[m] ^ ON)) { text = flameFan(f, m); break; }
      if (text.empty()) {
        char s[24];
        snprintf(s, sizeof s, "Setting %05X", (unsigned)state);
        text = s;
      }
      say(out, "Honeywell RT8220A", 85, d.get(0, 28), text);
      return true;
    }
  }
  return false;
}

// Heat & Glo IntelliFire RC300: 47 symbols of two lengths each. Which of the two is the mark is not certain, so only lengths count.
bool rc300(const int32_t* us, size_t n, Remote& out) {
  static const char ON[] = "22222231332332302232232", OFF[] = "22222321332333202232223";
  static const int START[] = {425, 375, 425, 900, 425, 400, 1225, 900};
  for (size_t i = 6; i + 95 < n; i++) {
    bool good = true;
    for (int k = 0; k < 8 && good; k++) good = near(len(us[i - 6 + k]), START[k], k > 5 ? 14 : 28);
    if (!good) continue;
    char s[48] = {};
    int k = 0;
    for (size_t p = i + 2; k < 47; k++, p += 2) {
      int a = len(us[p]), b = p + 1 < n ? len(us[p + 1]) : 400;
      if (a < 500 || a > 1750 || b < 250 || (b > 1100 && k < 46)) break;
      s[k] = '0' + (a > 1087 ? 0 : 2) + (b > 650 && b < 1100);
    }
    if (k < 47) continue;
    uint32_t id = 0;
    for (int j = 0; j < 16; j++) id = id << 2 | (s[j] - '0');
    std::string text = !strcmp(s + 24, ON) ? "On" : !strcmp(s + 24, OFF) ? "Off" : std::string("Setting ") + (s + 24);
    say(out, "IntelliFire RC300", 94, id, text);
    return true;
  }
  return false;
}

// Everything with a long and a short mark
bool pwmRemote(const int32_t* us, size_t n, float mhz, Remote& out) {
  Rows rows;
  pwm(us, n, 600, 2600, 0, rows);
  const Row* r = rows.best(64, 69);
  char s[60];
  // KeeLoq: short pulses, 4 ms of silence, then a code that changes every time, and the remote's number
  if (r && r->before > 2 * r->period && r->before < 6 * r->period && r->unit * 5 > r->period) {
    uint32_t serial = 0;
    for (int i = 59; i >= 32; i--) serial = serial << 1 | !r->b.at(i);
    int key = 0;
    for (int i = 63; i >= 60; i--) key = key << 1 | !r->b.at(i);
    snprintf(s, sizeof s, "Rolling code, button %d", key);
    say(out, "KeeLoq remote", r->b.n, serial, s, false);
    return true;
  }
  r = rows.best(32, 33);
  // Skytech: 20 bits of remote, 12 bits of what to do. xx8F on, xx9F with fan, xx88 off
  if (r && in(mhz, 301.5f, 306) && near(r->period, 1490, 14) && r->b.at(24) && !r->b.at(25) && !r->b.at(26) && (r->times > 1 || rows.n == 1)) {
    int c = r->b.get(24, 8), flame = c & 7;
    const char* fan = c & 0x10 ? "fan on" : "fan off";
    if (!flame) snprintf(s, sizeof s, c & 0x10 ? "Off, fan on" : "Off");
    else if (flame == 7) snprintf(s, sizeof s, "On, %s", fan);
    else snprintf(s, sizeof s, "On, flame %d, %s", flame, fan);
    say(out, near(r->lead, 10000, 25) ? "Skytech 1040" : "Skytech 3301", 32, r->b.get(0, 20), s);
    return true;
  }
  // 24 bits and a closing short mark: the common cheap chips (PT2262, EV1527)
  r = rows.best(24, 25);
  if (r && r->unit && r->period * 2 >= r->unit * 7 && (r->times > 1 || rows.n == 1) && (r->b.n == 24 || !r->b.at(24))) {
    uint32_t v = r->b.get(0, 24);
    if (v == 0 || v == 0xFFFFFF) return false;
    // Heatilator gas logs use the same chip the other way round: 20 bits of remote, 11, flame, thermostat
    if (in(mhz, 433, 435) && near(r->period, 1825, 6) && !(v & 12)) {
      snprintf(s, sizeof s, "%s%s", v & 2 ? "Off" : "On", v & 1 ? "" : ", thermostat");
      say(out, "Heatilator style", 24, ~v >> 4 & 0xFFFFF, s);
      return true;
    }
    if (in(mhz, 303, 304.5f) && near(r->unit, 434, 10) && (v & 12) == 0 && (v & 3)) {
      snprintf(s, sizeof s, "%s", (v & 3) == 1 ? "On" : (v & 3) == 3 ? "Off" : "Off, thermostat");
      say(out, "Smart-Stat style", 24, v >> 4, s);
      return true;
    }
    say(out, "24-bit remote", 24, v >> 4, "Code " + hex(r->b, 24));
    return true;
  }
  return false;
}
}  // namespace

bool remote(const int32_t* us, size_t n, float mhz, Remote& out) {
  out = Remote();
  if (!us || n < 30) return false;
  if ((in(mhz, 314, 316) || in(mhz, 433, 435)) && proflame(us, n, out)) return true;
  if (in(mhz, 302.5f, 305) && rt8220a(us, n, out)) return true;
  if (in(mhz, 433, 435) && rc300(us, n, out)) return true;
  return pwmRemote(us, n, mhz, out);
}

// ---- one clean message out of a burst
namespace {
// The different lengths that occur: marks (sign 1) or spaces (sign -1)
struct Levels {
  int us[8] = {}, count[8] = {}, n = 0;
  int main[8] = {}, mains = 0;  // the ones that occur often
};
Levels levels(const int32_t* us, int n, int sign) {
  std::vector<int> v;
  for (int i = 0; i < n; i++) if (us[i] * sign > 0) v.push_back(len(us[i]));
  std::sort(v.begin(), v.end());
  Levels l;
  for (size_t i = 0; i < v.size() && l.n < 8;) {
    size_t e = i + 1;
    int64_t total = v[i];
    while (e < v.size() && (v[e] * 100 <= v[e - 1] * 110 || v[e] - v[e - 1] <= 30 || l.n == 7)) total += v[e++];
    l.us[l.n] = total / (int64_t)(e - i), l.count[l.n++] = e - i;
    i = e;
  }
  for (int i = 0; i < l.n; i++) if (l.count[i] >= 3 && l.count[i] * 12 >= (int)v.size()) l.main[l.mains++] = l.us[i];
  return l;
}
int snap(const Levels& l, int v) {
  int best = v, off = 1 << 30;
  for (int i = 0; i < l.n; i++) if (abs(l.us[i] - v) < off) off = abs(l.us[i] - v), best = l.us[i];
  return best;
}
bool alike(const int32_t* a, const int32_t* b, int n) {
  for (int i = 0; i < n; i++) {
    int x = len(a[i]), y = len(b[i]);
    if ((a[i] > 0) != (b[i] > 0) || abs(x - y) > std::max(40, std::min(x, y) / 4)) return false;
  }
  return true;
}

void classify(Frame& f) {
  Levels m = levels(f.us, f.n, 1), s = levels(f.us, f.n, -1);
  for (int i = 0; i < f.n; i++) f.us[i] = f.us[i] > 0 ? snap(m, len(f.us[i])) : -snap(s, len(f.us[i]));
  int marks = (f.n + 1) / 2, total = 0, pairs = 0, same = 0;
  for (int i = 0; i < f.n; i++) total += len(f.us[i]);
  int um = m.mains ? m.main[0] : m.n ? m.us[0] : 0, us = s.mains ? s.main[0] : s.n ? s.us[0] : um;
  f.unitUs = std::min(um, us) * 16 > std::max(um, us) * 10 ? (um + us) / 2 : std::min(um, us);
  if (f.unitUs < 1) f.unitUs = 1;
  // Is mark + space always the same?
  int period = m.mains == 2 && s.mains == 2 ? (m.main[0] + m.main[1] + s.main[0] + s.main[1]) / 2 : 0;
  for (int i = 0; period && i + 1 < f.n; i += 2) pairs++, same += near(len(f.us[i]) + len(f.us[i + 1]), period, 12);
  bool twos = m.mains == 2 && s.mains == 2 && near(m.main[1] + s.main[1], (m.main[0] + s.main[0]) * 2, 15);
  if (period && same * 100 >= pairs * 88) f.coding = "PWM", f.bits = marks;
  else if (m.mains == 2 && s.mains == 1) f.coding = "PWM", f.bits = marks;
  else if (m.mains == 1 && s.mains == 2) f.coding = "PPM", f.bits = marks - 1;
  else if (twos) f.coding = "Manchester", f.bits = (total + f.unitUs) / (2 * f.unitUs);
  else f.coding = "raw", f.bits = m.mains == 2 && s.mains == 2 ? f.n : (total + f.unitUs / 2) / f.unitUs;
}

// The message as plain bits, for comparing
void toBits(const Frame& f, int unit, Bits<2048>& out) {
  Levels m = levels(f.us, f.n, 1), s = levels(f.us, f.n, -1);
  if (!strcmp(f.coding, "PWM") && m.mains == 2) {
    for (int i = 0; i < f.n; i += 2) out.add(len(f.us[i]) * 2 > m.main[0] + m.main[1]);
  } else if (!strcmp(f.coding, "PPM") && s.mains == 2) {
    for (int i = 1; i < f.n; i += 2) out.add(len(f.us[i]) * 2 > s.main[0] + s.main[1]);
  } else {
    for (int i = 0; i < f.n && unit > 0; i++)
      for (int c = std::max(1, std::min(12, (len(f.us[i]) + unit / 2) / unit)); c--;) out.add(f.us[i] > 0);
  }
}
}  // namespace

bool frame(const int32_t* us, size_t n, Frame& out) {
  out = Frame();
  if (!us || n < 8) return false;
  n = std::min<size_t>(n, 12000);
  // Which silence ends a message? Try every clear step in the lengths of the spaces, and take the one that gives the most
  // equal messages. That works without knowing the format.
  std::vector<int> gaps;
  for (size_t i = 0; i < n; i++) if (us[i] < 0) gaps.push_back(len(us[i]));
  if (gaps.empty()) return false;
  std::sort(gaps.begin(), gaps.end());
  int usual = gaps[gaps.size() / 2], tries[6], count = 0;
  tries[count++] = std::max(2500, usual * 5);  // the plain rule, also for a message that came only once
  for (size_t i = gaps.size() - 1; i > 0 && count < 6; i--)
    if (gaps[i] >= 1200 && gaps[i] * 10 > gaps[i - 1] * 14) tries[count++] = (gaps[i] + gaps[i - 1]) / 2;
  struct Part { int at, n; };
  std::vector<Part> parts, bestParts;
  int score = 0, pick = -1;
  for (int t = 0; t < count; t++) {
    parts.clear();
    for (int i = 0; i < (int)n;) {
      if (us[i] <= 0) { i++; continue; }
      int e = i + 1;
      while (e + 1 < (int)n && us[e] < 0 && us[e + 1] > 0 && len(us[e]) < tries[t]) e += 2;
      if (e - i >= 7) parts.push_back({i, e - i});
      i = e;
    }
    int looks = 0;
    for (size_t a = 0; a < parts.size() && looks < 30; a++) {
      bool seen = false;  // the same as an earlier one: already counted
      for (size_t b = 0; b < a && !seen; b++) seen = parts[b].n == parts[a].n && alike(us + parts[a].at, us + parts[b].at, parts[a].n);
      if (seen) continue;
      looks++;
      int c = 0;
      for (const Part& p : parts) c += p.n == parts[a].n && alike(us + parts[a].at, us + p.at, p.n);
      int v = c > 1 ? 100000 + c * parts[a].n : t ? 0 : parts[a].n;
      if (v > score) score = v, pick = a, out.repeats = c, bestParts = parts;
    }
  }
  if (pick < 0) return false;
  // Average the equal ones: that takes the jitter out
  const Part& ref = bestParts[pick];
  out.n = std::min(ref.n, 599);  // odd: it starts and ends with a mark
  std::vector<int64_t> total(out.n);
  std::vector<int> silence;
  for (const Part& p : bestParts) {
    if (p.n != ref.n || !alike(us + ref.at, us + p.at, p.n)) continue;
    for (int i = 0; i < out.n; i++) total[i] += us[p.at + i];
    if (p.at + p.n + 1 < (int)n) silence.push_back(len(us[p.at + p.n]));
  }
  for (int i = 0; i < out.n; i++) out.us[i] = (int32_t)(total[i] / out.repeats);
  std::sort(silence.begin(), silence.end());
  if (silence.size()) out.gapUs = silence[silence.size() / 2];
  classify(out);
  return true;
}

Match compare(const Frame& a, const Frame& b) {
  if (a.n < 7 || b.n < 7 || a.n > 600 || b.n > 600) return DIFFERENT;
  if (strcmp(a.coding, b.coding) || a.unitUs * 10 > b.unitUs * 14 || b.unitUs * 10 > a.unitUs * 14) return DIFFERENT;
  Bits<2048> x, y;
  toBits(a, a.unitUs, x), toBits(b, a.unitUs, y);  // one unit for both: it is only a guess
  int off = abs(x.n - y.n), n = std::min(x.n, y.n);
  if (n < 7 || off > 3 + n / 20) return DIFFERENT;
  for (int i = 0; i < n; i++) off += x.at(i) != y.at(i);
  if (!off) return SAME;
  // The formats with a checksum change many bits for one step. They are known to be fixed codes.
  Remote p, q;
  for (float mhz : {433.92f, 315.0f, 303.9f}) {
    if (!remote(a.us, a.n, mhz, p) || !remote(b.us, b.n, mhz, q) || strcmp(p.model, q.model)) continue;
    if (!p.fixed) return p.id == q.id ? ROLLING : DIFFERENT;
    return p.id == q.id ? OTHER_SETTING : off < 8 ? OTHER_SETTING : DIFFERENT;
  }
  return off < 8 && off * 4 < n ? OTHER_SETTING : ROLLING;
}

bool looksRolling(const Frame& f, float mhz) {
  if (f.n < 7 || f.n > 600) return false;
  Remote r;
  if (remote(f.us, f.n, mhz, r)) return !r.fixed;
  return f.bits > 60;  // garage and car keys. A known fixed code of that length was found above
}

// ================================================================ sensors
namespace {
// All readings of one burst. The one that came most often is the answer.
struct Hits {
  Reading r[8];
  int n = 0;
  void add(const Reading& x) {
    for (int i = 0; i < n; i++) if (!strcmp(r[i].model, x.model) && r[i].id == x.id) { r[i].times += x.times; return; }
    if (n < 8) r[n++] = x;
  }
  bool best(Reading& out) const {
    int top = 0;
    for (int i = 1; i < n; i++) if (r[i].times > r[top].times) top = i;
    if (n) out = r[top];
    return n > 0;
  }
};
Reading reading(const char* model, Reading::Kind kind, uint32_t id, int times = 1, bool checked = true) {
  Reading r;
  r.model = model, r.kind = kind, r.id = id, r.times = times, r.checked = checked;
  return r;
}
bool weather(Reading& r, int channel, float tempC, int humidity, int low) {  // false = no real weather
  if (!in(tempC, -45, 75) || humidity > 100) return false;
  r.channel = channel, r.tempC = tempC, r.lowBattery = low;
  if (humidity >= 0) r.humidity = humidity;
  return true;
}
int sign12(uint32_t v) { return v & 0x800 ? (int)v - 0x1000 : (int)v; }
bool parityOk(const uint8_t* b, int n) {
  while (n--) if (odd(*b++)) return false;
  return true;
}
uint32_t id4(const uint8_t* b) { return (uint32_t)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]; }

void acurite(const Row& row, Hits& hits) {
  const uint8_t* b = row.b.b;
  static const int CHANNEL[] = {3, 0, 2, 1};  // C, -, B, A
  int ch = CHANNEL[b[0] >> 6], low = !(b[2] & 0x40), type = b[2] & 0x3F;
  if (row.b.n < 60) {
    if (type != 4 || b[6] != sum(b, 6) || !parityOk(b + 2, 4)) return;
    Reading r = reading("Acurite Tower", Reading::WEATHER, (b[0] & 0x3F) << 8 | b[1], row.times);
    if (weather(r, ch, (((b[4] & 0x7F) << 7 | (b[5] & 0x7F)) - 1000) / 10.0f, b[3] & 0x7F, low)) hits.add(r);
    return;
  }
  if (b[7] != sum(b, 7) || !parityOk(b + 2, 5)) return;
  bool five = type == 0x31 || type == 0x38;
  Reading r = reading(five ? "Acurite 5-in-1" : "Acurite 3-in-1", Reading::WEATHER, (five ? b[0] & 15 : b[0] & 0x3F) << 8 | b[1], row.times);
  r.channel = ch, r.lowBattery = low;
  if (five) {
    int wind = (b[3] & 0x1F) << 3 | (b[4] & 0x70) >> 4;
    r.windKmh = wind ? wind * 0.8278f + 1 : 0;
  }
  if (type == 0x31) r.rainMm = ((b[5] & 0x7F) << 7 | (b[6] & 0x7F)) * 0.254f;
  else if (type == 0x38) {
    if (!weather(r, ch, fToC((((b[4] & 15) << 7 | (b[5] & 0x7F)) - 400) / 10.0f), b[6] & 0x7F, low)) return;
  } else if (type == 0x20) {
    if (!weather(r, ch, fToC((((b[4] & 0x1F) << 7 | (b[5] & 0x7F)) - 1480) / 10.0f), b[3] & 0x7F, low)) return;
    r.windKmh = (b[6] & 0x7F) * 1.609f;
  } else return;
  hits.add(r);
}

void lacrosse(const Row& row, Hits& hits) {
  const uint8_t* b = row.b.b;
  int n = row.b.n;
  bool full = n == 40 || n == 41;
  if (full && (blank(b, 5) || digestBack(b, 4, 0x31, 0xF4) != b[4])) return;
  if (!full && ((n != 37 && n != 33 && n != 32) || row.times < 4 || blank(b, 4))) return;  // the ones with no checksum
  Reading r = reading("LaCrosse TX141", Reading::WEATHER, b[0], row.times, full);
  int low = full ? b[1] >> 7 : !(b[1] >> 7);
  if (weather(r, (b[1] >> 4 & 3) + 1, ((int)row.b.get(12, 12) - 500) / 10.0f, full ? b[3] : -1, low)) hits.add(r);
}

void geevon(const Row& row, Hits& hits) {
  const uint8_t* b = row.b.b;
  if (b[5] != 0xAA || b[6] != 0x55 || b[7] != 0xAA) return;
  bool tx16 = crc8(b, 8, 0x31, 0x7B) == b[8];
  if (!tx16 && digest(b, 8, 0x98, 0x25, true) != b[8]) return;
  Reading r = reading(tx16 ? "Geevon TX16" : "Geevon TX19", Reading::WEATHER, b[0], row.times);
  if (weather(r, (b[1] >> 4 & 3) + 1, ((int)row.b.get(16, 12) - 500) / 10.0f, b[4], b[1] >> 7)) hits.add(r);
}

// Nexus and its many relatives: 36 bits, repeated 12 times. Most have no checksum, so equal repeats must stand in for it.
void nexus(const Row& row, Hits& hits) {
  if (row.b.n < 36 || row.b.n > 38 || row.times < 2) return;
  const uint8_t* b = row.b.b;
  int flags = b[1] >> 4, end = row.b.get(24, 4), hum = row.b.get(28, 8);
  if ((flags & 3) == 3 || (end != 15 && end != 5)) return;
  const uint8_t c[] = {b[0], b[1], b[2], (uint8_t)(b[3] & 0xF0), (uint8_t)hum};
  bool crc = end == 15 && crc8(c, 5, 0x31, 0x6C) == 0;
  if (!crc && (row.times < 3 || (end == 5 && hum))) return;
  Reading r = reading(crc ? "Rubicson" : end == 5 ? "TS-808" : "Nexus", Reading::WEATHER, b[0], row.times, crc);
  if (weather(r, (flags & 3) + 1, sign12(row.b.get(12, 12)) / 10.0f, crc || !hum ? -1 : hum, !(flags & 8))) hits.add(r);
}

void acurite606(const Row& row, Hits& hits) {
  const uint8_t* b = row.b.b;
  if (row.times < 2 || blank(b, 4) || digest(b, 3, 0x98, 0xF1) != b[3]) return;
  Reading r = reading("Acurite 606TX", Reading::WEATHER, b[0], row.times);
  if (weather(r, (b[1] >> 4 & 3) + 1, sign12(row.b.get(12, 12)) / 10.0f, -1, !(b[1] >> 7))) hits.add(r);
}

void prologue(const Row& row, Hits& hits) {
  int type = row.b.get(0, 4), hum = row.b.get(28, 8);
  if ((type != 9 && type != 5) || row.times < 4) return;
  Reading r = reading("Prologue", Reading::WEATHER, row.b.get(4, 8), row.times, false);
  if (weather(r, row.b.get(14, 2) + 1, sign12(row.b.get(16, 12)) / 10.0f, hum == 0xCC || !hum ? -1 : hum, -1)) hits.add(r);
}

// Fine Offset WH2: the mark tells the bit (short = 1), the space is always 1 ms
void wh2(const int32_t* us, size_t n, Hits& hits) {
  Bits<128> b;
  auto end = [&]() {
    int ones = 0;
    while (ones < b.n && b.at(ones)) ones++;
    if (ones >= 6 && ones <= 12 && b.n - ones >= 40 && b.n - ones <= 48 && b.get(ones, 4) == 4) {
      uint8_t m[5];
      for (int i = 0; i < 5; i++) m[i] = b.get(ones + i * 8, 8);
      Reading r = reading("Fine Offset WH2", Reading::WEATHER, b.get(ones + 4, 8));
      int t = b.get(ones + 12, 12);
      if (crc8(m, 4, 0x31) == m[4] && weather(r, -1, (t & 0x800 ? -(t & 0x7FF) : t) / 10.0f, m[3] == 255 ? -1 : m[3], -1)) hits.add(r);
    }
    b.clear();
  };
  for (size_t i = 0; i < n; i++) {
    if (us[i] <= 0) continue;
    int m = len(us[i]), s = i + 1 < n && us[i + 1] < 0 ? len(us[i + 1]) : 1000000;
    if (m < 380 || (m > 700 && m < 1300) || m > 1720) { b.clear(); continue; }
    b.add(m < 1000);
    if (s < 780 || s > 1220) end();
  }
  end();
}

// Oregon Scientific: nibbles with the lowest bit first, a type code, then a sum of all nibbles
struct Oregon { uint16_t code; uint8_t check; char what; const char* model; };
const Oregon OREGON[] = {
    {0x1D20, 15, 'h', "Oregon THGR122N"}, {0x1D30, 15, 'h', "Oregon THGR968"},  {0xEC40, 12, 't', "Oregon THN132N"},
    {0x5D60, 19, 'b', "Oregon BTHR918N"}, {0x5D50, 19, 'b', "Oregon BTHR918"},  {0x5D53, 19, 'b', "Oregon BTHGN129"},
    {0x3D00, 17, 'w', "Oregon WGR968"},   {0x2D10, 16, 'r', "Oregon RGR968"},   {0xCC23, 15, 'h', "Oregon THGR328N"},
    {0xDCC3, 15, 'h', "Oregon THGR328N"}, {0xCCC3, 15, 'h', "Oregon THGR328N"}, {0xBCC3, 15, 'h', "Oregon THGR328N"},
    {0xACC3, 15, 'h', "Oregon THGR328N"}, {0x9CC3, 15, 'h', "Oregon THGR328N"}, {0xCC43, 12, 't', "Oregon THN129"},
    {0x0CD3, 12, 't', "Oregon THN318"},   {0xF024, 15, 'h', "Oregon THGR810"},  {0xF224, 15, 'h', "Oregon THGR810"},
    {0xF824, 15, 'h', "Oregon THGR810"},  {0xFA24, 15, 'h', "Oregon THGR810"},  {0xF8B4, 15, 'h', "Oregon THGR810"},
    {0xC844, 12, 't', "Oregon THWR800"},  {0x1984, 17, 'w', "Oregon WGR800"},   {0x1994, 17, 'w', "Oregon WGR800"},
    {0x2914, 18, 'R', "Oregon PCR800"},   {0x2D14, 18, 'R', "Oregon PCR800"},
};
void oregon(const uint8_t* v, int n, Hits& hits) {
  if (n < 14) return;
  uint16_t code = v[0] << 12 | v[1] << 8 | v[2] << 4 | v[3];
  for (const Oregon& o : OREGON) {
    if (o.code != code || n < o.check + 2) continue;
    int s = 0;
    for (int i = 0; i < o.check; i++) s += v[i];
    if ((s & 255) != (v[o.check] | v[o.check + 1] << 4)) return;
    auto ten = [&](int a, int k) {  // k decimal digits, lowest first. -1 = not decimal
      int x = 0;
      for (int i = a + k - 1; i >= a; i--) { if (v[i] > 9) return -1; x = x * 10 + v[i]; }
      return x;
    };
    int ch = v[4] == 4 ? 3 : v[4] >= 1 && v[4] <= 3 ? v[4] : -1, low = v[7] >> 2 & 1;
    Reading r = reading(o.model, o.what == 'r' || o.what == 'R' ? Reading::RAIN : Reading::WEATHER, v[6] << 4 | v[5]);
    r.channel = ch, r.lowBattery = low;
    if (strchr("htb", o.what)) {
      int t = ten(8, 3), hum = o.what == 't' ? -1 : ten(12, 2);
      if (t < 0 || (o.what != 't' && hum < 0) || !weather(r, ch, (v[11] & 8 ? -t : t) / 10.0f, hum, low)) return;
      if (o.what == 'b') {
        int a = v[14] << 4 | v[15], b = v[16] << 4 | v[17], p = (a & 15) | (b & 0xF0);
        r.hPa = code == 0x5D53 ? p * 2 + (b & 1) + 600 : p + (code == 0x5D60 ? 856 : 795);
        r.channel = -1;
      }
    } else if (o.what == 'w') {
      int avg = ten(14, 3);
      if (avg < 0 || avg > 560) return;
      r.windKmh = avg * 0.36f, r.channel = -1;
    } else {
      int total = o.what == 'R' ? ten(12, 6) : ten(11, 5);
      if (total < 0) return;
      r.rainMm = total * (o.what == 'R' ? 0.0254f : 0.1f), r.channel = -1;
    }
    hits.add(r);
    return;
  }
}

// Oregon Scientific 2.1 and 3, and Ambient F007TH: all with half-bits near half a millisecond
void halfMs(const int32_t* us, size_t n, Hits& hits) {
  size_t i = 0;
  Halves h;
  uint8_t v[32];
  while (halves(us, n, i, 490, 2, true, h)) {
    for (int at = 0; (at = after(h, at, 0b011001101001011010010110, 24)) >= 0;) {  // 2.1: every bit is sent twice, once upside down
      int k = 0;
      for (int p = at; k < 32 * 4 && p + 3 < h.n; k++, p += 4) {
        uint32_t q = h.get(p, 4);
        if (q != 0b0110 && q != 0b1001) break;
        v[k >> 2] = (k & 3 ? v[k >> 2] : 0) | (q == 0b0110) << (k & 3);
      }
      oregon(v, k >> 2, hits);
    }
    for (int at = 0; (at = after(h, at, 0b1010101001100110, 16)) >= 0;) {  // ones, then 0101
      Data d;
      manchester(h, at, true, d, 128);
      for (int k = 0; k < d.n; k++) v[k >> 2] = (k & 3 ? v[k >> 2] : 0) | d.at(k) << (k & 3);
      oregon(v, d.n >> 2, hits);
      // Ambient: 01 is the start and the next 4 bits already belong to the message
      manchester(h, at - 4, true, d, 48);
      const uint8_t* b = d.b;
      if (d.n < 48 || b[0] >> 4 != 4 || (digest(b, 5, 0x98, 0x3E) ^ 0x64) != b[5]) continue;
      Reading r = reading("Ambient F007TH", Reading::WEATHER, b[1]);
      if (weather(r, (b[2] >> 4 & 7) + 1, fToC(((int)((b[2] & 15) << 8 | b[3]) - 400) / 10.0f), b[4], b[2] >> 7)) hits.add(r);
    }
  }
}

// Honeywell 5800 and 2GIG: door contacts, and a few motion and glass sensors that look the same
void honeywell(const int32_t* us, size_t n, Hits& hits) {
  size_t i = 0;
  Halves h;
  while (halves(us, n, i, 143, 2, true, h)) {
    for (int at = 0; (at = after(h, at, 0x5556, 16)) >= 0;) {
      Data d;
      if (manchester(h, at, false, d, 48) < 48 || blank(d.b, 4)) continue;
      const uint8_t* b = d.b;
      int ch = b[0] >> 4;
      uint16_t poly = ch == 8 ? 0x8005 : ch == 2 || ch == 4 || ch == 9 || ch == 10 || ch == 12 ? 0x8050 : 0;
      if (!poly || crc16(b, 4, poly) != d.get(32, 16)) continue;
      Reading r = reading(ch == 8 ? "Honeywell 5800" : "2GIG sensor", Reading::DOOR, d.get(4, 20));
      r.open = (b[3] & 0xA0) != 0, r.lowBattery = b[3] >> 3 & 1;
      hits.add(r);
    }
  }
}

// GE / Interlogix / ITI: the space tells the bit, and mark + space does not depend on the receiver
void interlogix(const int32_t* us, size_t n, Hits& hits) {
  Bits<128> b;
  auto end = [&]() {
    // 12 zeros and a one, then 46 bits
    int at = 0;
    while (at < b.n && !b.at(at)) at++;
    if (b.n <= 66 && at >= 9 && at <= 13 && b.n - at - 1 >= 42) {
      uint8_t m[6];
      for (int i = 0; i < 6; i++) m[i] = b.get(at + 1 + i * 8, 8);
      uint32_t id = 0;
      int type = 0;
      for (int i = 19; i >= 0; i--) id = id << 1 | b.at(at + 1 + i);
      for (int i = 23; i >= 20; i--) type = type << 1 | b.at(at + 1 + i);
      uint8_t x = m[0] ^ m[1] ^ m[2] ^ m[3] ^ m[4];
      x = (x ^ x >> 2 ^ x >> 4 ^ x >> 6 ^ m[5] >> 6) & 3;
      static const struct { uint8_t type; Reading::Kind kind; const char* model; } KINDS[] = {
          {0xA, Reading::DOOR, "GE door sensor"},    {4, Reading::MOTION, "GE motion sensor"}, {2, Reading::SMOKE, "GE smoke alarm"},
          {6, Reading::SMOKE, "GE heat alarm"},      {0xF, Reading::OTHER, "GE key fob"},      {3, Reading::OTHER, "GE panic button"},
          {9, Reading::OTHER, "GE glass sensor"},    {0xD, Reading::OTHER, "GE glass sensor"}, {0xE, Reading::OTHER, "GE freeze sensor"}};
      for (const auto& k : KINDS) {
        if (k.type != type || x != 3 || !id) continue;
        Reading r = reading(k.model, k.kind, id);
        if (type != 0xF) r.open = (m[3] & 5) || (m[4] & 0x14), r.lowBattery = m[3] >> 4 & 1;
        hits.add(r);
      }
    }
    b.clear();
  };
  for (size_t i = 0; i < n; i++) {
    if (us[i] <= 0) continue;
    int m = len(us[i]), s = i + 1 < n && us[i + 1] < 0 ? len(us[i + 1]) : 1000000, p = m + s;
    if (m > 210 || m < 50 || p < 190 || p > 440) { end(); continue; }
    b.add(p > 306);
  }
  end();
}

// ================================================================ tyres
Reading tyreReading(const char* model, uint32_t id, float kPa, float tempC, int low = -1) {
  Reading r = reading(model, Reading::TYRE, id);
  r.kPa = kPa, r.tempC = tempC, r.lowBattery = low;
  return r;
}
void addTyre(Hits& hits, const Reading& r) {
  if (r.id && r.id != 0xFFFFFFFF && (isnan(r.kPa) || in(r.kPa, 0, 900)) && (isnan(r.tempC) || in(r.tempC, -45, 120))) hits.add(r);
}

// The ones sent as two tones, with half-bits of 50 us. up = false looks at the tones the other way round.
void tyreFsk(const Halves& h, Hits& hits) {
  Data d;
  const uint8_t* b = d.b;
  auto each = [&](uint32_t pattern, int bits, int off, bool first, int want, auto use) {
    for (int at = 0; (at = after(h, at, pattern, bits)) >= 0;) if (manchester(h, at + off, first, d, want) == want && !blank(b, want / 8)) use();
  };
  each(0x7155, 16, 0, false, 64, [&] {
    if (crc8(b, 7, 7) == b[7]) addTyre(hits, tyreReading("Hyundai/Kia tire", id4(b + 2), b[0] + 60, b[1] - 50, b[6] >> 1 & 1));
  });
  each(0b11011010111000110101010, 23, 0, false, 64, [&] {
    float psi = b[0] * 0.2f;
    if (crc8(b, 7, 7) == b[7] && (!b[0] || psi >= 10)) addTyre(hits, tyreReading("Honda tire", id4(b + 2), psi * PSI, b[1] - 50));
  });
  each(0xED71, 16, 0, false, 69, [&] {
    float psi = d.get(4, 8) / 5.0f;
    if (crc8(b, 8, 7, 0x76) == (b[8] & 0xF8)) addTyre(hits, tyreReading("Kia tire", d.get(20, 32), psi * PSI, (int)d.get(12, 8) - 50));
  });
  each(0x5556, 16, 0, true, 64, [&] {
    bool known = !(b[6] & 0x90) && ((b[6] & 0x4C) == 8 || (b[6] & 0x4C) == 4 || (b[6] & 0x4C) == 0x44);
    if (known && sum(b, 7) == b[7])
      addTyre(hits, tyreReading("Ford tire", id4(b), (b[4] | (b[6] & 0x20) << 3) * 0.25f * PSI, b[5] & 0x80 ? NAN : b[5] - 56));
  });
  each(0x5556, 16, 0, true, 80, [&] {
    if (crc8(b, 9, 7, 0xAA) == b[9]) return addTyre(hits, tyreReading("Hyundai tire", id4(b + 1), b[6] * 1.375f, b[7] - 50));
    uint8_t x = 0;
    for (int i = 1; i < 10; i++) x ^= b[i];
    // Citroen, Peugeot, Fiat, and Jeep with twice the pressure step: nobody can tell from the message
    if (!x && b[6] && b[7]) addTyre(hits, tyreReading("Citroen/Jeep tire", id4(b + 1), NAN, b[7] - 50));
  });
  each(0b101010101010101001, 18, -2, true, 80, [&] {
    if (b[0] >= 0x5C && b[0] <= 0x5E && !crc8(b, 10, 7)) addTyre(hits, tyreReading("Chrysler tire", id4(b + 1), b[6] * 0.4f * PSI, b[7] - 50));
  });
  for (int at = 0; (at = after(h, at, 0b101010011110, 12)) >= 0;)
    for (int off = -1; off < 1; off++) {
      if (manchesterDiff(h, at + off, d, 72) < 72) continue;
      int p = d.get(33, 8), t = d.get(41, 8);
      if (b[7] == (p ^ 255) && crc8(b, 8, 7, 0x80) == b[8]) addTyre(hits, tyreReading("Toyota tire", id4(b), (p / 4.0f - 7) * PSI, t - 40));
    }
}
void tyreToyotaOld(const Halves& h, Hits& hits) {  // PMV-107J, half-bits of 100 us
  for (int at = 0; (at = after(h, at, 0b111110, 6)) >= 0;)
    for (int off = -1; off < 2; off++) {
      Data d;
      if (manchesterDiff(h, at + off, d, 66) < 66) continue;
      uint8_t b[9];
      b[0] = d.get(0, 2);
      for (int i = 0; i < 8; i++) b[i + 1] = d.get(2 + i * 8, 8);
      if (crc8(b, 8, 0x13) != b[8] || b[5] != (uint8_t)~b[6]) continue;
      addTyre(hits, tyreReading("Toyota tire", (uint32_t)b[0] << 26 | b[1] << 18 | b[2] << 10 | b[3] << 2 | b[4] >> 6, (b[5] - 40) * 2.48f, b[7] - 40, b[4] >> 5 & 1));
    }
}
// The ones sent on and off, half-bits of 120 us. A message is the whole run.
void tyreOok(const Halves& h, Hits& hits) {
  Data d;
  const uint8_t* b = d.b;
  uint8_t m[10];
  int n = manchester(h, -1, true, d, 140);
  if ((n == 130 || n == 131) && !d.get(0, 32) && !d.get(32, 16) && !blank(b + 8, 6) && sum(b + 6, 9) == b[15])
    addTyre(hits, tyreReading("GM tire", id4(b + 9), b[13] * 2.75f, b[14] - 60, b[7] >> 5 & 1));
  if (n == 120 || n == 121) {
    for (int i = 0; i < 10; i++) m[i] = d.get(40 + i * 8, 8);
    if (!blank(m, 10) && sum(m, 9) == m[9]) addTyre(hits, tyreReading("GM tire", m[4] << 16 | m[5] << 8 | m[6], m[7] * 2.5f, fToC(m[8])));
  }
  if ((n == 68 || n == 69) && d.get(0, 4) == 7) {
    for (int i = 0; i < 8; i++) m[i] = d.get(4 + i * 8, 8);
    if (crc8(m, 7, 7, 0xF0) == m[7]) addTyre(hits, tyreReading("Schrader tire", id4(m + 1) & 0xFFFFFFF, m[5] * 2.5f, m[6] - 50));
  }
  int at = after(h, 0, 0x555E, 16);
  if (at < 0 || manchester(h, at - 2, true, d, 38) < 38 || !d.at(0)) return;
  int s = 0;
  for (int i = 0; i < 38; i += 2) s += d.get(i, 2);
  // Nissan and Subaru use other steps for the pressure, and the message does not say which
  if ((s & 3) == 1) addTyre(hits, tyreReading("Nissan/Subaru tire", d.get(4, 24), NAN, NAN));
}
}  // namespace

bool sensor(const int32_t* us, size_t n, float mhz, Reading& out) {
  out = Reading();
  if (!us || n < 40) return false;
  Hits hits;
  if (in(mhz, 318, 321)) interlogix(us, n, hits);
  else if (in(mhz, 343.5f, 346.5f)) honeywell(us, n, hits);
  else if (in(mhz, 433, 435)) {
    {
      Rows rows;
      pwm(us, n, 540, 900, 600, rows);
      for (int i = 0; i < rows.n; i++) {
        const Row& r = rows.r[i];
        if ((r.b.n >= 56 && r.b.n <= 58) || (r.b.n >= 64 && r.b.n <= 66)) acurite(r, hits);
        else if (r.b.n >= 32 && r.b.n <= 41) lacrosse(r, hits);
        else if (r.b.n >= 72 && r.b.n <= 74) geevon(r, hits);
      }
    }
    if (!hits.n) {
      Rows rows;
      ppm(us, n, 330, 700, 980, 1950, rows);
      for (int i = 0; i < rows.n; i++) nexus(rows.r[i], hits);
    }
    if (!hits.n) {
      Rows rows;
      ppm(us, n, 330, 700, 1980, 3960, rows);
      for (int i = 0; i < rows.n; i++) {
        if (rows.r[i].b.n == 32) acurite606(rows.r[i], hits);
        else if (rows.r[i].b.n == 36 || rows.r[i].b.n == 37) prologue(rows.r[i], hits);
      }
    }
    if (!hits.n) wh2(us, n, hits);
    if (!hits.n) halfMs(us, n, hits);
  }
  return hits.best(out);
}

bool tyre(const int32_t* us, size_t n, float mhz, Reading& out) {
  out = Reading();
  if (!us || n < 40 || !(in(mhz, 313.5f, 316.5f) || in(mhz, 433, 435))) return false;
  Hits hits;
  Halves h;
  for (size_t i = 0; halves(us, n, i, 51, 4, true, h);) {
    tyreFsk(h, hits);
    flip(h);  // which of the two tones counts as on depends on the sensor
    tyreFsk(h, hits);
  }
  for (size_t i = 0; !hits.n && halves(us, n, i, 100, 5, false, h);) tyreToyotaOld(h, hits);
  for (size_t i = 0; !hits.n && halves(us, n, i, 121, 2, true, h);) tyreOok(h, hits);
  return hits.best(out);
}

// Ambient, Ecowitt and other Fine Offset sensors: whole packets, the first byte is the type
bool packet915(const uint8_t* b, size_t n, Reading& out) {
  out = Reading();
  if (!b || n < 7 || blank(b, n)) return false;
  auto ok = [&](size_t k) { return n >= k + 2 && crc8(b, k, 0x31) == b[k] && sum(b, k + 1) == b[k + 1]; };
  int type = b[0];
  float t = ((b[1] & 3) << 8 | b[2]) / 10.0f - 40;
  if (type == 0x30 || type == 0x37) {
    out = reading(type == 0x30 ? "Ambient WH31" : "Ambient WH31B", Reading::WEATHER, b[1]);
    if (n >= 7 && ok(5) && weather(out, (b[2] >> 4 & 7) + 1, ((b[2] & 3) << 8 | b[3]) / 10.0f - 40, b[4], b[2] >> 2 & 1)) return true;
  } else if (type == 0x40 && ok(7)) {
    out = reading("Ecowitt WH40", Reading::RAIN, (b[1] & 15) << 16 | b[2] << 8 | b[3]);
    out.rainMm = (b[5] << 8 | b[6]) * 0.1f;
    if (b[4] & 31) out.lowBattery = (b[4] & 31) < 12;  // tenths of a volt, one cell
    return true;
  } else if (type == 0x20 && ok(8)) {
    out = reading("Ecowitt WN20", Reading::RAIN, b[2] << 8 | b[3]);
    out.rainMm = (b[5] << 8 | b[6]) * 0.1f;
    return true;
  } else if (type == 0x51 && ok(12)) {
    out = reading("Ecowitt WH51 soil", Reading::OTHER, b[1] << 16 | b[2] << 8 | b[3]);
    out.lowBattery = (b[4] & 31) < 12;
    if (b[6] <= 100) out.humidity = b[6];
    return true;
  } else if (type == 0x68 && ok(14)) {
    out = reading("Ecowitt WS68", Reading::WEATHER, b[2] << 8 | b[3]);
    out.windKmh = ((b[7] & 0x10) << 4 | b[10]) * 0.36f;
    return true;
  } else if (type == 0x24 && ok(15)) {
    out = reading("Ambient WS-2902", Reading::WEATHER, b[1]);
    int raw = (b[3] & 7) << 8 | b[4];
    if (raw != 0x7FF) out.tempC = raw / 10.0f - 40;
    if (b[5] <= 100) out.humidity = b[5];
    out.lowBattery = b[3] >> 3 & 1;
    int wind = b[6] | (b[3] & 0x10) << 4;
    if (wind != 0x1FF) out.windKmh = wind * 0.125f * 0.51f * 3.6f;
    out.rainMm = (b[8] << 8 | b[9]) * 0.254f;
    return isnan(out.tempC) || in(out.tempC, -45, 75);
  } else if ((type >> 4 == 0xE || type >> 4 == 0xD) && sum(b, 6) == b[6]) {
    // Indoor ones with air pressure. Only a sum, so everything in it has to make sense
    out = reading("Ambient WH32", Reading::WEATHER, (type & 15) << 4 | b[1] >> 4, 1, false);
    float hPa = (b[4] << 8 | b[5]) / 10.0f;
    if (!(b[1] & 4) && b[3] && weather(out, -1, t, b[3], b[1] >> 3 & 1) && in(hPa, 800, 1100)) { out.hPa = hPa; return true; }
  }
  out = Reading();
  return false;
}
}  // namespace decode
