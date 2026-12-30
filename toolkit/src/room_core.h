#pragma once
// The thinking behind the Room app, without any hardware: what the sensor chips' numbers mean, smoothing, a week of history,
// and what can be concluded from it. tools/room_test.cpp tests it on a PC.
#include <math.h>
#include <stdint.h>
#include <string.h>

namespace room {
// ================================================================ what is measured
// C, %, hPa, ppm, lux, C at the battery, dB. The saved files have them in this order, so a new one goes to the end, and OLD_CHANNELS says how
// many the files of the version before had
enum Ch : uint8_t { TEMP, HUMID, PRESS, CO2, LIGHT, INSIDE, LOUD, CHANNELS };
constexpr int OLD_CHANNELS = 6;
constexpr int16_t NOTHING = INT16_MIN;

struct Limits { float lo, hi; };
inline Limits limits(Ch c) {  // what the sensors can measure. Anything else is a fault on the wire
  static const Limits L[] = {{-45, 90}, {0, 100}, {300, 1110}, {250, 32000}, {0, 100000}, {-30, 90}, {0, 130}};
  return L[c];
}
inline bool sane(Ch c, float v) { return !isnan(v) && v >= limits(c).lo && v <= limits(c).hi; }

// Two bytes for each value in the history: 0.01 C, 0.01 %, 0.02 hPa, 1 ppm, light in steps the eye can tell apart
inline int16_t pack(Ch c, float v) {
  if (isnan(v)) return NOTHING;
  float x = c == PRESS ? (v - 700) * 50 : c == CO2 ? v : c == LIGHT ? log2f(1 + fmaxf(v, 0)) * 1500 : v * 100;
  return (int16_t)lroundf(fminf(fmaxf(x, -32767), 32767));
}
inline float unpack(Ch c, int16_t x) {
  if (x == NOTHING) return NAN;
  return c == PRESS ? x / 50.0f + 700 : c == CO2 ? x : c == LIGHT ? exp2f(x / 1500.0f) - 1 : x / 100.0f;
}

// What stands for several measurements is their mean. For loudness that is the mean of the sound's power, as in every sound level meter,
// not of the dB: 2 minutes of 30 dB with one shout of 80 dB in them are 71 dB then, and not 36, where nobody would notice the shout. The
// quiet is not lost either: the lowest of all the steps is when it was quiet all the time.
inline float toMean(Ch c, float v) { return c == LOUD ? powf(10, v / 10) : v; }  // add these up, and turn the mean of them back
inline float fromMean(Ch c, float v) { return c == LOUD ? 10 * log10f(fmaxf(v, 1)) : v; }

// ================================================================ how loud it is
// Samples of the microphone, 16000 a second, become one number and are forgotten. Low tones count less, as they do for our ears: this is
// the A-weighting of sound level meters, within 1 dB up to 4 kHz and 3 dB above. A tone of 1 kHz reads the same as without it.
struct Ear {
  float was[4], is[4], sum;
  int n;
  void begin() { memset(this, 0, sizeof *this); }
  void add(const int16_t* b, int count, float gain) {
    static const float NEW_IN[] = {0.9959717f, 0.9959717f, 0.9792970f, 0.8726756f}, STAYS[] = {0.9919433f, 0.9919433f, 0.9585940f, 0.7453512f};  // 20.6, 20.6, 107.7 and 737.9 Hz
    const float g = gain * 1.2476674f;
    if (!n && count > 0) was[0] = b[0] * g;  // the samples have an offset of their own, which must not count as a bang at the start
    for (int i = 0; i < count; i++) {
      float x = b[i] * g;
      for (int k = 0; k < 4; k++) {
        const float y = NEW_IN[k] * (x - was[k]) + STAYS[k] * is[k];
        was[k] = x, is[k] = y, x = y;
      }
      sum += x * x;
    }
    n += count;
  }
  float rms() const { return n ? sqrtf(sum / n) : 0; }
};

// ================================================================ from raw numbers to units, as the makers' data sheets say
inline uint16_t le16(const uint8_t* b) { return b[0] | b[1] << 8; }
inline uint16_t be16(const uint8_t* b) { return b[0] << 8 | b[1]; }

struct Bosch280 {  // BMP280 and BME280
  uint16_t T1, P1;
  int16_t T2, T3, P[10], H2, H4, H5;
  uint8_t H1, H3;
  int8_t H6;
  void read(const uint8_t* c) {  // 24 bytes from 0x88
    T1 = le16(c), T2 = le16(c + 2), T3 = le16(c + 4), P1 = le16(c + 6);
    for (int i = 2; i <= 9; i++) P[i] = le16(c + 4 + i * 2);
  }
  void readHumid(uint8_t a1, const uint8_t* e) {  // 0xA1, and 7 bytes from 0xE1
    H1 = a1, H2 = le16(e), H3 = e[2];
    H4 = (int8_t)e[3] * 16 | (e[4] & 15);
    H5 = (int8_t)e[5] * 16 | e[4] >> 4;
    H6 = e[6];
  }
  double fine(int32_t raw) const {
    double a = (raw / 16384.0 - T1 / 1024.0) * T2, b = raw / 131072.0 - T1 / 8192.0;
    return a + b * b * T3;
  }
  float temp(int32_t raw) const { return fine(raw) / 5120.0; }
  float hPa(int32_t raw, double fine) const {
    double a = fine / 2 - 64000, b = a * a * P[6] / 32768;
    b += a * P[5] * 2;
    b = b / 4 + P[4] * 65536.0;
    a = (P[3] * a * a / 524288 + P[2] * a) / 524288;
    a = (1 + a / 32768) * P1;
    if (a == 0) return NAN;
    double p = (1048576.0 - raw - b / 4096) * 6250 / a;
    return (p + (P[9] * p * p / 2147483648.0 + p * P[8] / 32768 + P[7]) / 16) / 100;
  }
  float humid(int32_t raw, double fine) const {
    double h = fine - 76800;
    h = (raw - (H4 * 64.0 + H5 / 16384.0 * h)) * (H2 / 65536.0 * (1 + H6 / 67108864.0 * h * (1 + H3 / 67108864.0 * h)));
    h *= 1 - H1 * h / 524288;
    return fmin(fmax(h, 0), 100);
  }
};

struct Bosch390 {  // BMP388 and BMP390
  double t1, t2, t3, p[12];
  void read(const uint8_t* c) {  // 21 bytes from 0x31
    t1 = le16(c) * 256.0;
    t2 = ldexp(le16(c + 2), -30);
    t3 = ldexp((int8_t)c[4], -48);
    p[1] = ldexp((int16_t)le16(c + 5) - 16384, -20);
    p[2] = ldexp((int16_t)le16(c + 7) - 16384, -29);
    p[3] = ldexp((int8_t)c[9], -32);
    p[4] = ldexp((int8_t)c[10], -37);
    p[5] = le16(c + 11) * 8.0;
    p[6] = le16(c + 13) / 64.0;
    p[7] = (int8_t)c[15] / 256.0;
    p[8] = (int8_t)c[16] / 32768.0;
    p[9] = ldexp((int16_t)le16(c + 17), -48);
    p[10] = ldexp((int8_t)c[19], -48);
    p[11] = ldexp((int8_t)c[20], -65);
  }
  double temp(uint32_t raw) const { double a = raw - t1; return a * t2 + a * a * t3; }
  double hPa(uint32_t raw, double t) const {
    double r = raw, a = p[5] + t * (p[6] + t * (p[7] + t * p[8])), b = r * (p[1] + t * (p[2] + t * (p[3] + t * p[4])));
    return (a + b + r * r * (p[9] + p[10] * t) + r * r * r * p[11]) / 100;
  }
};

struct Bosch180 {  // BMP180 and the older BMP085
  int16_t a1, a2, a3, b1, b2, mc, md;
  uint16_t a4, a5, a6;
  void read(const uint8_t* c) {  // 22 bytes from 0xAA
    a1 = be16(c), a2 = be16(c + 2), a3 = be16(c + 4), a4 = be16(c + 6), a5 = be16(c + 8), a6 = be16(c + 10);
    b1 = be16(c + 12), b2 = be16(c + 14), mc = be16(c + 18), md = be16(c + 20);
  }
  int32_t fine(int32_t raw) const {  // 0 = its numbers make no sense
    const int64_t x = ((int64_t)raw - a6) * a5 >> 15;
    return x + md ? x + mc * 2048 / (x + md) : 0;
  }
  float temp(int32_t fine) const { return (fine + 8) / 160.0f; }
  float hPa(int32_t raw, int32_t fine, int over) const {
    const int64_t f = (int64_t)fine - 4000, sq = f * f >> 12;
    const int64_t c = (((a1 * 4 + (b2 * sq >> 11) + (a2 * f >> 11)) * (1 << over)) + 2) / 4;
    const int64_t d = a4 * ((((a3 * f >> 13) + (b1 * sq >> 16) + 2) >> 2) + 32768) >> 15;
    if (d <= 0) return NAN;
    const int64_t p = (raw - c) * (50000 >> over) * 2 / d;
    if (p < 0 || p > 200000) return NAN;
    return (p + (((p >> 8) * (p >> 8) * 3038 >> 16) + (-7357 * p >> 16) + 3791) / 16.0f) / 100;
  }
};

struct Bosch680 {  // BME680 and BME688, without the gas
  uint16_t T1, P1, H1, H2;
  int16_t T2, P2, P4, P5, P8, P9;
  int8_t T3, P3, P6, P7, H3, H4, H5, H7;
  uint8_t P10, H6;
  void read(const uint8_t* a, const uint8_t* b) {  // 23 bytes from 0x8A, 14 bytes from 0xE1
    T1 = le16(b + 8), T2 = le16(a), T3 = a[2];
    P1 = le16(a + 4), P2 = le16(a + 6), P3 = a[8], P4 = le16(a + 10), P5 = le16(a + 12), P7 = a[14], P6 = a[15], P8 = le16(a + 18), P9 = le16(a + 20), P10 = a[22];
    H2 = b[0] << 4 | b[1] >> 4, H1 = b[2] << 4 | (b[1] & 15);
    H3 = b[3], H4 = b[4], H5 = b[5], H6 = b[6], H7 = b[7];
  }
  double fine(int32_t raw) const {
    const double a = (raw / 16384.0 - T1 / 1024.0) * T2, b = raw / 131072.0 - T1 / 8192.0;
    return a + b * b * T3 * 16;
  }
  float hPa(int32_t raw, double fine) const {
    double a = fine / 2 - 64000, b = a * a * P6 / 131072 + a * P5 * 2;
    b = b / 4 + P4 * 65536.0;
    a = (P3 * a * a / 16384 + P2 * a) / 524288;
    a = (1 + a / 32768) * P1;
    if (a == 0) return NAN;
    const double p = (1048576.0 - raw - b / 4096) * 6250 / a, q = p / 256;
    return (p + (P9 * p * p / 2147483648.0 + p * P8 / 32768 + q * q * q * P10 / 131072 + P7 * 128.0) / 16) / 100;
  }
  float humid(int32_t raw, double fine) const {
    const double t = fine / 5120, a = raw - (H1 * 16.0 + H3 / 2.0 * t), b = a * (H2 / 262144.0 * (1 + H4 / 16384.0 * t + H5 / 1048576.0 * t * t));
    return fmin(fmax(b + (H6 / 16384.0 + H7 / 2097152.0 * t) * b * b, 0), 100);
  }
};

struct Infineon310 {  // DPS310
  int32_t c0, c1, c00, c10, c01, c11, c20, c21, c30;
  static int32_t low(int32_t v, int bits) { return v >> (bits - 1) & 1 ? v - (1 << bits) : v; }
  void read(const uint8_t* c) {  // 18 bytes from 0x10
    c0 = low(c[0] << 4 | c[1] >> 4, 12), c1 = low((c[1] & 15) << 8 | c[2], 12);
    c00 = low(c[3] << 12 | c[4] << 4 | c[5] >> 4, 20), c10 = low((c[5] & 15) << 16 | c[6] << 8 | c[7], 20);
    c01 = (int16_t)be16(c + 8), c11 = (int16_t)be16(c + 10), c20 = (int16_t)be16(c + 12), c21 = (int16_t)be16(c + 14), c30 = (int16_t)be16(c + 16);
  }
  static double part(const uint8_t* b) { return low(b[0] << 16 | b[1] << 8 | b[2], 24) / 253952.0; }  // for the mean of 16
  float temp(double t) const { return c0 / 2.0 + c1 * t; }
  float hPa(double p, double t) const { return (c00 + p * (c10 + p * (c20 + p * c30)) + t * (c01 + p * (c11 + p * c21))) / 100; }
};

inline uint8_t crc8(const uint8_t* b, int n, uint8_t c = 0xFF) {  // Sensirion and Aosong. The older ones start from 0
  while (n--) {
    c ^= *b++;
    for (int i = 0; i < 8; i++) c = c & 0x80 ? c << 1 ^ 0x31 : c << 1;
  }
  return c;
}
inline bool words(const uint8_t* b, int n) {  // n words with a check byte after each
  for (int i = 0; i < n; i++) if (crc8(b + i * 3, 2) != b[i * 3 + 2]) return false;
  return true;
}
inline float shtTemp(uint16_t r) { return -45 + 175 * r / 65535.0f; }  // SHT3x, SHT4x, SCD4x
inline float sht3Humid(uint16_t r) { return 100 * r / 65535.0f; }     // and SCD4x
inline float sht4Humid(uint16_t r) { return fminf(fmaxf(-6 + 125 * r / 65535.0f, 0), 100); }
inline float sht2Temp(uint16_t r) { return -46.85f + 175.72f * r / 65536; }  // HTU21, Si7021, SHT2x
inline float sht2Humid(uint16_t r) { return fminf(fmaxf(-6 + 125.0f * r / 65536, 0), 100); }
// Raw counts of a VEML7700 at the lowest gain and 100 ms. In bright light it reads too little, by a curve from its maker
inline float vemlBright(uint16_t r) { const double l = r * 0.5376; return l < 1000 ? l : (((6.0135e-13 * l - 9.3924e-9) * l + 8.1488e-5) * l + 1.0023) * l; }
inline float ahtHumid(const uint8_t* b) { return ((uint32_t)b[1] << 12 | b[2] << 4 | b[3] >> 4) * 100 / 1048576.0f; }
inline float ahtTemp(const uint8_t* b) { return ((uint32_t)(b[3] & 15) << 16 | b[4] << 8 | b[5]) * 200 / 1048576.0f - 50; }

// ================================================================ smoothing
// The middle one of the last three drops a single wrong value, then a running average calms what is left.
// A jump that stays is real (somebody opened a window), so the second time in a row it follows at once.
struct Smooth {
  float last[3], v = NAN;
  int n = 0;
  uint32_t at = 0;
  void clear() { n = 0; v = NAN; }
  float add(float x, uint32_t ms, float tauS, float jump) {
    if (isnan(x)) return v;
    last[n % 3] = x;
    n = n == 5 ? 3 : n + 1;  // 3 to 5: full
    float a = last[0], b = last[1], c = last[2];
    float mid = n < 3 ? x : fmaxf(fminf(a, b), fminf(fmaxf(a, b), c));
    float dt = (ms - at) / 1000.0f;
    at = ms;
    v = isnan(v) || fabsf(mid - v) > jump ? mid : v + (mid - v) * (1 - expf(-dt / tauS));
    return v;
  }
};

// ================================================================ history
// One value for every step seconds and channel, the newest at the end. It is short enough to be moved along instead of going round.
template <int COUNT, int STEP, int KINDS = CHANNELS>
struct Track {
  static constexpr int N = COUNT, S = STEP;
  int16_t v[KINDS][N];
  float sum[KINDS];
  uint16_t cnt[KINDS];
  uint32_t slot;  // of the newest one
  void clear(uint32_t nowS) {
    for (auto& c : v) for (auto& x : c) x = NOTHING;
    begin(nowS / S);
  }
  void begin(uint32_t s) { slot = s; memset(sum, 0, sizeof sum); memset(cnt, 0, sizeof cnt); }
  void shift(uint32_t k) {
    int m = k > (uint32_t)N ? N : k;
    for (auto& c : v) {
      memmove(c, c + m, (N - m) * sizeof *c);
      for (int i = N - m; i < N; i++) c[i] = NOTHING;
    }
  }
  void advance(uint32_t nowS) {
    uint32_t s = nowS / S;
    if (s > slot) { shift(s - slot); begin(s); }
  }
  void add(uint32_t nowS, const float* x) {
    advance(nowS);
    for (int c = 0; c < KINDS; c++) {
      if (isnan(x[c]) || cnt[c] == UINT16_MAX) continue;
      sum[c] += toMean((Ch)c, x[c]);
      v[c][N - 1] = pack((Ch)c, fromMean((Ch)c, sum[c] / ++cnt[c]));
    }
  }
  template <int FEWER>
  void takeOver(const Track<COUNT, STEP, FEWER>& o) {  // from a version that measured less. What is new was not known then
    static_assert(FEWER < KINDS, "only from an older one");
    clear(0);
    slot = o.slot;
    memcpy(v, o.v, sizeof o.v), memcpy(sum, o.sum, sizeof o.sum), memcpy(cnt, o.cnt, sizeof o.cnt);
  }
  float at(Ch c, int age) const { return age < 0 || age >= N ? NAN : unpack(c, v[c][N - 1 - age]); }  // 0 = now
  void forget(int age) {  // what is older than this many steps
    for (auto& c : v) for (int i = 0; i < N - 1 - age; i++) c[i] = NOTHING;
  }
  // The device was off for longer than it knew: what is older than this many steps moves k steps back
  void openGap(int age, uint32_t k) {
    int old = N - age, m = k > (uint32_t)old ? old : k;
    if (age < 0 || old <= 0) return;
    for (auto& c : v) {
      memmove(c, c + m, (old - m) * sizeof *c);
      for (int i = old - m; i < old; i++) c[i] = NOTHING;
    }
  }
};
using Day = Track<720, 120>;   // 24 hours, every 2 minutes
using Week = Track<672, 900>;  // 7 days, every 15 minutes

// As it is kept, in PSRAM and in /room.bin
template <int KINDS>
struct LogOf {
  uint32_t magic, size, session, rtcS;  // rtcS: seconds on the clock that goes on while it sleeps, when it was written
  int64_t epoch;                        // the real time then, 0 = the clock was not set
  int64_t offSince;                     // see RoomApp
  uint32_t bootS;
  Track<720, 120, KINDS> day;
  Track<672, 900, KINDS> week;
  uint32_t sum;
  uint32_t check() const {
    uint32_t h = 2166136261u;
    for (const uint8_t* p = (const uint8_t*)this; p < (const uint8_t*)&sum; p++) h = (h ^ *p) * 16777619u;
    return h;
  }
  template <int FEWER>
  void takeOver(const LogOf<FEWER>& o) {
    magic = o.magic, session = o.session, rtcS = o.rtcS, epoch = o.epoch, offSince = o.offSince, bootS = o.bootS;
    day.takeOver(o.day), week.takeOver(o.week);
    size = sizeof *this, sum = check();
  }
};
using Log = LogOf<CHANNELS>;
using OldLog = LogOf<OLD_CHANNELS>;

struct Range { float lo = NAN, hi = NAN, mean = NAN; int loAge = 0, hiAge = 0, n = 0; };
template <class T>
Range range(const T& t, Ch c, int slots, int from = 0) {  // from: so many steps ago, 0 = now
  Range r;
  double sum = 0;
  for (int a = from; a < slots && a < T::N; a++) {
    float x = t.at(c, a);
    if (isnan(x)) continue;
    if (isnan(r.lo) || x < r.lo) r.lo = x, r.loAge = a;
    if (isnan(r.hi) || x > r.hi) r.hi = x, r.hiAge = a;
    sum += toMean(c, x);
    r.n++;
  }
  if (r.n) r.mean = fromMean(c, sum / r.n);
  return r;
}

// The steps that belong to the day k days ago, when today is this many seconds old. from up to, not including, to
inline void dayOf(int k, int todayS, int step, int& from, int& to) {
  from = k ? (todayS + (k - 1) * 86400) / step + 1 : 0;
  to = (todayS + k * 86400) / step + 1;
}

// ---------------------------------------------------------------- a year
// Days since 1970 for a date. Not seconds / 86400: a day here begins at midnight where the device is
inline int32_t dayNumber(int y, int m, int d) {  // m: 1 to 12
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
inline void dateOf(int32_t n, int& y, int& m, int& d) {
  n += 719468;
  const int era = (n >= 0 ? n : n - 146096) / 146097, doe = n - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
  d = doy - (153 * mp + 2) / 5 + 1;
  m = mp + (mp < 10 ? 3 : -9);
  y = yoe + era * 400 + (m <= 2);
}

// The lowest, highest and mean of every day, worked out again and again from the week while that still knows the day
template <int KINDS>
struct YearOf {
  static constexpr int N = 366;
  uint32_t magic, size;
  int32_t newest;  // dayNumber of the last column, 0 = empty
  int16_t lo[KINDS][N], hi[KINDS][N], mid[KINDS][N];
  uint8_t n[KINDS][N];  // from so many quarters of an hour
  uint32_t sum;
  uint32_t check() const {
    uint32_t h = 2166136261u;
    for (const uint8_t* p = (const uint8_t*)this; p < (const uint8_t*)&sum; p++) h = (h ^ *p) * 16777619u;
    return h;
  }
  void clear() { memset(this, 0, sizeof *this); }
  template <int FEWER>
  void takeOver(const YearOf<FEWER>& o) {
    static_assert(FEWER < KINDS, "only from an older one");
    clear();
    magic = o.magic, newest = o.newest;
    memcpy(lo, o.lo, sizeof o.lo), memcpy(hi, o.hi, sizeof o.hi), memcpy(mid, o.mid, sizeof o.mid), memcpy(n, o.n, sizeof o.n);
    size = sizeof *this, sum = check();
  }
  template <class T>
  static void slide(T (&v)[N], int by) {  // by: days further, below 0 back
    if (by >= N || by <= -N) { memset(v, 0, sizeof v); return; }
    if (by > 0) { memmove(v, v + by, (N - by) * sizeof(T)); memset(v + N - by, 0, by * sizeof(T)); }
    if (by < 0) { memmove(v - by, v, (N + by) * sizeof(T)); memset(v, 0, -by * sizeof(T)); }
  }
  void today(int32_t day) {
    if (newest && day != newest) for (int c = 0; c < KINDS; c++) { slide(lo[c], day - newest); slide(hi[c], day - newest); slide(mid[c], day - newest); slide(n[c], day - newest); }
    newest = day;
  }
  bool known(Ch c, int ago) const { return ago >= 0 && ago < N && n[c][N - 1 - ago]; }
  Range at(Ch c, int ago) const {
    Range r;
    if (!known(c, ago)) return r;
    const int i = N - 1 - ago;
    r.lo = unpack(c, lo[c][i]), r.hi = unpack(c, hi[c][i]), r.mean = unpack(c, mid[c][i]), r.n = n[c][i];
    return r;
  }
  bool put(Ch c, int ago, const Range& r) {  // true: something is new. What is known from more of the day stays, and can only get wider
    if (!r.n || ago < 0 || ago >= N) return false;
    const int i = N - 1 - ago, k = r.n > 255 ? 255 : r.n;
    const int16_t a = pack(c, r.lo), b = pack(c, r.hi), m = pack(c, r.mean);
    if (k < n[c][i]) {
      if (a >= lo[c][i] && b <= hi[c][i]) return false;
      if (a < lo[c][i]) lo[c][i] = a;
      if (b > hi[c][i]) hi[c][i] = b;
      return true;
    }
    if (k == n[c][i] && a == lo[c][i] && b == hi[c][i] && m == mid[c][i]) return false;
    lo[c][i] = a, hi[c][i] = b, mid[c][i] = m, n[c][i] = k;
    return true;
  }
  int oldest(Ch c) const { int a = N - 1; while (a >= 0 && !known(c, a)) a--; return a; }  // days ago, -1 = nothing
};
using Year = YearOf<CHANNELS>;
using OldYear = YearOf<OLD_CHANNELS>;

// How fast it changes, per hour: the straight line that fits best. NAN when less than a third of the time is known
template <class T>
float slope(const T& t, Ch c, int slots) {
  double sx = 0, sy = 0, sxx = 0, sxy = 0;
  int n = 0, first = 0, last = 0;
  for (int a = 0; a < slots && a < T::N; a++) {
    float y = t.at(c, a);
    if (isnan(y)) continue;
    double x = -a * (T::S / 3600.0);
    if (!n) first = a;
    last = a;
    sx += x, sy += y, sxx += x * x, sxy += x * y;
    n++;
  }
  double d = n * sxx - sx * sx;
  return n < 3 || (last - first) * 3 < slots || n * 4 < slots || d <= 0 ? NAN : (n * sxy - sx * sy) / d;
}

// Air pressure over the last three hours. Carrying the device up one floor changes it as much as hours of weather do,
// but within a minute. Such steps are taken out again, so that only the weather is left.
constexpr float STEP_HPA = 0.25f, FASTEST_HPA = 0.06f;  // more than this between two values, and what the wildest weather adds for every further two minutes
struct Weather {
  float change = NAN;  // hPa in 3 hours
  bool moved = false;
  int minutes = 0;     // how much of the time is known
};
inline Weather weather(const Day& d) {
  constexpr int N = 90;
  Weather w;
  float shift = 0, was = NAN, was2 = NAN;
  int n = 0, wasAge = 0, was2Age = 0, span = 0;
  double sx = 0, sy = 0, sxx = 0, sxy = 0;
  for (int a = 0; a < N; a++) {
    float p = d.at(PRESS, a);
    if (isnan(p)) continue;
    auto step = [&](float from, int age) { return !isnan(from) && fabsf(p - from) > STEP_HPA + FASTEST_HPA * (a - age - 1); };
    if (step(was, wasAge)) { shift += was - p; w.moved = true; was2 = NAN; }
    else if (step(was2, was2Age)) { shift += was - p; w.moved = true; was = NAN; }  // the stairs fell into the middle of a value. Its first half is in already, small enough
    was2 = was, was2Age = wasAge;
    was = p, wasAge = a;
    const double x = -a / 30.0, y = p + shift;  // x in hours
    sx += x, sy += y, sxx += x * x, sxy += x * y;
    n++;
    span = a;
  }
  w.minutes = span * 2;
  double k = n * sxx - sx * sx;
  if (span >= 25 && n >= 15 && k > 0) w.change = (n * sxy - sx * sy) / k * 3;
  return w;
}

// ================================================================ what it means
inline float dewPoint(float t, float h) {
  if (isnan(t) || isnan(h) || h <= 0) return NAN;
  float g = logf(h / 100) + 17.62f * t / (243.12f + t);
  return 243.12f * g / (17.62f - g);
}
inline float humidAt(float h, float from, float to) {  // the same air, warmer or cooler
  auto most = [](float t) { return expf(17.62f * t / (243.12f + t)); };
  return fminf(h * most(from) / most(to), 100);
}
inline float waterGrams(float t, float h) { return isnan(t) || isnan(h) ? NAN : 216.7f * (h / 100 * 6.112f * expf(17.62f * t / (243.12f + t)) / (273.15f + t)); }  // in a cubic metre
inline float feelsLike(float t, float h) {  // the heat index of the US weather service, below 27 C its short form
  if (isnan(t) || isnan(h)) return NAN;
  float f = t * 1.8f + 32, s = 0.5f * (f + 61 + (f - 68) * 1.2f + h * 0.094f), i = (s + f) / 2;
  if (f < 68) return t;
  if (i >= 80) {
    i = -42.379f + 2.04901523f * f + 10.14333127f * h - 0.22475541f * f * h - 0.00683783f * f * f - 0.05481717f * h * h + 0.00122874f * f * f * h + 0.00085282f * f * h * h - 0.00000199f * f * f * h * h;
    if (h < 13 && f <= 112) i -= (13 - h) / 4 * sqrtf((17 - fabsf(f - 95)) / 17);
    else if (h > 85 && f <= 87) i += (h - 85) / 10 * (87 - f) / 5;
  }
  return (i - 32) / 1.8f;
}
inline float seaLevel(float hPa, float t, float metres) {  // what the weather report would say
  if (isnan(hPa)) return NAN;
  if (isnan(t)) t = 15;
  return hPa * powf(1 - 0.0065f * metres / (t + 0.0065f * metres + 273.15f), -5.257f);
}
inline float climbed(float from, float now, float t) {  // metres between two pressures
  if (isnan(from) || isnan(now)) return NAN;
  return 29.271f * ((isnan(t) ? 20 : t) + 273.15f) * logf(from / now);
}

enum Mood : uint8_t { FINE, NOTE, BAD };
struct Say { const char* word; const char* why; Mood mood; };
inline Say comfort(float t, float h) {
  if (isnan(t)) return {"", "", FINE};
  float dew = dewPoint(t, h);
  if (t < 16) return {"Cold", "Heat a little, or wear more", t < 12 ? BAD : NOTE};
  if (t > 30) return {"Hot", "Drink enough, keep the sun out", t > 34 ? BAD : NOTE};
  if (isnan(h)) return t < 19 ? Say{"Cool", "", NOTE} : t > 26.5f ? Say{"Warm", "", NOTE} : Say{"Comfortable", "", FINE};
  if (h > 70) return {"Too damp", "Air it well, or mold can grow", h > 80 ? BAD : NOTE};
  if (dew > 18) return {"Sticky", "There is a lot of water in the air", NOTE};
  if (h < 25) return {"Very dry", "Hard on skin, eyes and nose", BAD};
  if (h < 33) return {"A bit dry", "A plant or a wet towel helps", NOTE};
  if (t < 19) return {"Cool", "Fine for sleeping", FINE};
  if (t > 26.5f) return {"Warm", "Fine if the air moves", NOTE};
  return {"Comfortable", "Warmth and humidity are just right", FINE};
}
inline Say freshness(float ppm) {
  if (isnan(ppm)) return {"", "", FINE};
  if (ppm < 800) return {"Fresh", "Like after airing", FINE};
  if (ppm < 1200) return {"Okay", "Air it when you get up", FINE};
  if (ppm < 1800) return {"Stuffy", "Open a window for ten minutes", NOTE};
  return {"Very stuffy", "Open a window now", BAD};
}
inline const char* brightness(float lux) {
  return isnan(lux) ? "" : lux < 1 ? "Dark" : lux < 30 ? "Dim" : lux < 150 ? "Cozy" : lux < 400 ? "Enough to read" : lux < 1500 ? "Bright" : lux < 15000 ? "Daylight" : "Sunshine";
}
// change: in 3 hours. sea: at sea level, NAN if nobody said how high up this place is
inline Say outlook(float change, float sea) {
  if (isnan(change)) return {"", "", FINE};
  if (change <= -6) return {"Storm likely", "Falling very fast", BAD};
  if (change <= -3.5f) return {"Wind and rain likely", "Falling fast", NOTE};
  if (change <= -1.5f) return {"Rain may come", "Falling", NOTE};
  if (change >= 6) return {"Clearing, but gusty", "Rising very fast", NOTE};
  if (change >= 1.5f) return {"Getting better", "Rising", FINE};
  if (isnan(sea)) return {"No big change", change < -0.5f ? "Falling slowly" : change > 0.5f ? "Rising slowly" : "Steady", FINE};
  if (sea >= 1022) return {"Stays dry and calm", change < -0.5f ? "High, falling slowly" : "High and steady", FINE};
  if (sea < 1003) return {"Stays unsettled", change > 0.5f ? "Low, rising slowly" : "Low and steady", NOTE};
  return {"No big change", change < -0.5f ? "Falling slowly" : change > 0.5f ? "Rising slowly" : "Steady", FINE};
}

// ================================================================ what stands out
// How many of the last steps fit the rule. known: how many were measured at all
template <class T, class F>
int lasting(const T& t, Ch c, int slots, F rule, int* known = nullptr) {
  int n = 0, all = 0;
  for (int a = 0; a < slots && a < T::N; a++) { const float x = t.at(c, a); if (!isnan(x)) all++, n += rule(x); }
  if (known) *known = all;
  return n;
}

// Somebody aired the room: the CO2 falls by a third of what is above fresh air within half an hour, and by 200 at least.
// How fast it falls says how often the air is replaced. from and to: steps ago, of the last time
constexpr float FRESH_PPM = 420;
struct Airing { int n = 0, from = 0, to = 0; float high = NAN, low = NAN, perHour = NAN; };
inline Airing airings(const Day& t) {
  Airing r;
  const int half = 1800 / Day::S, longest = 3 * 3600 / Day::S;
  for (int a = Day::N - 1; a > 0; a--) {
    const float high = t.at(CO2, a);
    if (isnan(high) || high < FRESH_PPM + 200) continue;
    int low = a, first = a;  // first: how far it got after half an hour
    for (int b = a - 1, gap = 0; b >= 0 && a - b < longest; b--) {
      const float x = t.at(CO2, b);
      if (isnan(x)) { if (++gap > 3) break; continue; }
      if (x > high || x > t.at(CO2, low) + 15) break;
      gap = 0;
      if (x < t.at(CO2, low)) { low = b; if (a - b <= half) first = b; }
    }
    const float then = t.at(CO2, first);
    if (first == a || high - then < fmaxf(200, (high - FRESH_PPM) / 3)) continue;
    r.n++;
    r.from = a, r.to = low, r.high = high, r.low = t.at(CO2, low);
    r.perHour = logf((high - FRESH_PPM) / fmaxf(20, then - FRESH_PPM)) / ((a - first) * Day::S / 3600.0f);
    a = low;
  }
  return r;
}

// ================================================================ was a window left open?
// The room gets colder (or hotter) much faster than it does by itself, for a quarter of an hour, and is still at it. Better to miss one
// than to ask for nothing, so everything here has to fit. What else looks like it, and what tells it apart:
//   carried into another room  fast at first, then it settles: too little happens in the last third
//   ten minutes of airing      over before it asks
//   heating off at night       far too slow
//   a shower, the sun, a hand  first up, then down again: no colder than it was before
//   the sun on the sensor      only the thermometer changes, neither the CO2 nor the water in the air
//   air conditioning           starts warm, and the CO2 stays
struct Opened { int steps = 0; float by = 0; };  // steps: since when, 0 = no window. by: C, below 0 = colder
constexpr int LEFT_OPEN_MIN = 13;
// now: so many steps ago is the last one that counts. alone: a thermometer without any other sensor may say it too
template <class T>
Opened opened(const T& t, int now, bool alone) {
  constexpr int S = T::S / 60, HEAD = S > 1 ? 1 : 2;  // minutes in a step, and the steps of the first two minutes
  const float end = t.at(TEMP, now);
  if (isnan(end)) return {};
  for (int len = (LEFT_OPEN_MIN + S - 1) / S; len * S <= 30 && now + len < T::N; len++) {
    const int from = now + len, third = len / 3;
    const float start = t.at(TEMP, from), by = end - start, much = fabsf(by);
    if (!(much >= 1.2f && much <= 8)) continue;  // more than that: it was carried outside
    const bool cold = by < 0;
    if (cold ? start > 24.5f || end > 22 : end < 25) continue;  // cooling a hot room, or heating a cold one, is meant to be
    // From the start to the end without a rest. A sensor that was carried away does most of it at once
    auto part = [&](int a, int b) { return (t.at(TEMP, b) - t.at(TEMP, a)) / by; };
    if (!(part(from, from - HEAD) >= 0.08f && part(from - third, now + third) >= 0.16f && part(now + third, now) >= 0.16f && part(now + HEAD, now) >= 0.04f)) continue;
    if (part(now + third, now) > 0.45f) continue;     // or just now, and only the up and down of the heating was before: wait and see
    if (part(from + 6 / S, from) > 0.2f) continue;  // it began earlier: with the sun gone, or the air conditioning on
    int known = 0;
    for (int a = now; a <= from; a++) known += !isnan(t.at(TEMP, a));
    if (known * 5 < len * 4) continue;
    // Out of what the room did in the hour and a half before. That has to be known for 20 minutes at least
    const Range before = range(t, TEMP, from + 1 + 90 / S, from + 1);
    if (before.n * S < 20 || (cold ? end > before.lo - 0.8f : end < before.hi + 0.8f)) continue;
    bool stairs = false;
    float was = NAN, was2 = NAN;
    for (int a = now; a <= from + 15 / S; a++) {  // see weather()
      const float p = t.at(PRESS, a);
      stairs |= fabsf(p - was) > 0.25f || fabsf(p - was2) > 0.31f;
      was2 = was, was = p;
    }
    if (stairs) continue;
    const float l0 = t.at(LIGHT, from), l1 = t.at(LIGHT, now);
    if (fmaxf(l0, l1) > 2000 && fmaxf(l0, l1) > 3 * fminf(l0, l1)) continue;  // the sun came onto it, or went away
    // The other sensors have to agree. CO2 knows best, unless the air was fresh before
    const float c0 = t.at(CO2, from), c1 = t.at(CO2, now), w0 = waterGrams(start, t.at(HUMID, from)), w1 = waterGrams(end, t.at(HUMID, now));
    if (c0 >= 600 && !isnan(c1)) { if (c0 - c1 < fmaxf(80, (c0 - 420) / 5)) continue; }
    else if (!isnan(w0) && !isnan(w1)) { if (w1 > w0 * (cold ? 0.92f : 0.88f)) continue; }
    else if (!alone || !cold || much < 2 || len * S < 16) continue;
    return {len, by};
  }
  return {};
}
// Asks once, then not again for two hours
struct LeftOpen {
  Track<130, 60> t;  // more than two hours, every minute
  uint32_t last, askedAt;
  bool asked;
  void begin(uint32_t s) { asked = false, askedAt = 0; clear(s); }
  void clear(uint32_t s) { t.clear(s); last = s; }  // another sensor, another correction, or it was away: what was before says nothing now
  Opened feed(uint32_t s, const float* v) {
    if (s < last || s - last > 180) clear(s);
    last = s;
    const uint32_t minute = t.slot;
    t.add(s, v);
    if (t.slot == minute || (asked && s - askedAt < 7200)) return {};
    const Opened o = opened(t, 1, true);  // the last whole minute
    if (o.steps) asked = true, askedAt = s;
    return o;
  }
};
// The same afterwards, from the last 24 hours: the last time that a window was open for long. Only when another sensor agrees,
// and when it got warm again, as it does when somebody closes it. from and to: steps ago. to == 0: it still is
struct WasOpen { int from = 0, to = 0; float by = 0; };
inline WasOpen wasOpen(const Day& t) {
  WasOpen r;
  for (int a = Day::N - 8; a >= 0; a--) {
    const Opened o = opened(t, a, false);
    if (!o.steps) continue;
    const float start = t.at(TEMP, a + o.steps), sign = o.by < 0 ? -1 : 1;
    int far = a, b = a - 1;
    bool back = false;
    for (int gap = 0; b >= 0 && a - b < 3 * 3600 / Day::S && !back; b--) {
      const float x = t.at(TEMP, b), most = t.at(TEMP, far);
      if (isnan(x)) { if (++gap > 5) break; continue; }
      gap = 0;
      if ((x - most) * sign > 0) far = b;
      else back = (most - x) * sign > fmaxf(0.4f, (most - start) * sign / 4);
    }
    if (back || far <= 5) r.from = a + o.steps, r.to = back ? far : 0, r.by = t.at(TEMP, far) - start;
    a = b + 1 < a ? b + 1 : a;
  }
  return r;
}

// The longest time without light, in steps ago. from == to: there was none
struct Spell { int from = 0, to = 0; };
template <class T>
Spell darkest(const T& t, int slots) {
  Spell best;
  int start = -1, last = 0;
  for (int a = (slots < T::N ? slots : T::N) - 1; a >= 0; a--) {
    const float x = t.at(LIGHT, a);
    if (!isnan(x) && x < 2) {
      if (start < 0) start = a;
      last = a;
      if (start - last > best.from - best.to) best.from = start, best.to = last;
    } else if (!isnan(x) || (start >= 0 && last - a > 1200 / T::S)) start = -1;
  }
  return best;
}

// What it is like at this time of the day, from up to six days before: the middle of each day's hour around it
struct Usual { float mean = NAN, spread = NAN; int days = 0; };
inline Usual usual(const Week& t, Ch c) {
  Usual u;
  float d[6];
  for (int k = 1; k <= 6; k++) {
    float sum = 0;
    int n = 0;
    for (int a = -2; a <= 2; a++) { const float x = t.at(c, k * 86400 / Week::S + a); if (!isnan(x)) sum += x, n++; }
    if (n >= 3) d[u.days++] = sum / n;
  }
  if (u.days < 3) return u;
  u.mean = u.spread = 0;
  for (int k = 0; k < u.days; k++) u.mean += d[k] / u.days;
  for (int k = 0; k < u.days; k++) u.spread += (d[k] - u.mean) * (d[k] - u.mean) / u.days;
  u.spread = sqrtf(u.spread);
  return u;
}
// The day from midnight to midnight, in quarters of an hour: today, and what the six days before had at that time
struct UsualDay {
  float today[96];
  Range before[96];
  // when(ago, day, quarter) says to which day (0 = today) and quarter a step belongs. Only the calendar knows: some days have 23 or 25 hours.
  // known: older ones could be from any time
  template <class When>
  void make(const Week& t, Ch c, int known, When when) {
    float sum[96] = {};
    for (int q = 0; q < 96; q++) today[q] = NAN, before[q] = Range();
    for (int a = (known < Week::N ? known : Week::N) - 1; a >= 0; a--) {
      const float x = t.at(c, a);
      if (isnan(x)) continue;
      int day, at;
      when(a, day, at);
      if (at < 0 || at > 95 || day < 0 || day > 6) continue;
      if (!day) { today[at] = x; continue; }
      for (int q = at ? at - 1 : 0; q <= at + 1 && q < 96; q++) {  // for its neighbors too: a calm curve
        Range& r = before[q];
        if (isnan(r.lo) || x < r.lo) r.lo = x;
        if (isnan(r.hi) || x > r.hi) r.hi = x;
        sum[q] += x;
        r.n++;
      }
    }
    for (int q = 0; q < 96; q++) if (before[q].n) before[q].mean = sum[q] / before[q].n;  // for loudness too: one loud day is not what is usual
  }
};
// Is that something to talk about? least: smaller differences never are
inline bool strange(const Usual& u, float now, float least) { return u.days >= 3 && fabsf(now - u.mean) > fmaxf(least, 2 * u.spread); }

// ================================================================ last night
// From the dark hours when there is a light sensor, else from 10 PM to 7 AM. It is about the air, and says nothing about anybody's sleep
struct Night {
  int from = -1, to = -1;    // steps ago
  bool known = false, soFar = false;
  bool air = false;          // something about the air is known. Else it only listened, and there is no score
  int score = 0;             // 100: all of it was good the whole night
  Range r[CHANNELS];
  Mood mood[CHANNELS] = {};
  const char* word[CHANNELS] = {};
  const char* head = "";
  const char* advice = "";
};
// today: seconds since midnight
template <class T>
Night night(const T& t, int today) {
  Night n;
  n.from = (today + 2 * 3600) / T::S, n.to = today > 7 * 3600 ? (today - 7 * 3600) / T::S : 0;
  n.soFar = today < 5 * 3600;
  int start = -1, last = 0, best = 0;
  const int early = (today + 5 * 3600) / T::S, late = today > 11 * 3600 ? (today - 11 * 3600) / T::S : 0;
  for (int a = early < T::N ? early : T::N - 1; a >= late; a--) {  // the longest dark time between 7 PM and 11 AM. A few minutes of light in it do not matter
    const float x = t.at(LIGHT, a);
    if (isnan(x) || x >= 5) { if (start >= 0 && last - a > 900 / T::S) start = -1; continue; }
    if (start < 0) start = a;
    last = a;
    if (start - last > best) best = start - last, n.from = start, n.to = last;
  }
  if (best && best < 3 * 3600 / T::S) n.from = (today + 2 * 3600) / T::S, n.to = today > 7 * 3600 ? (today - 7 * 3600) / T::S : 0;
  if (n.from >= T::N) n.from = T::N - 1;
  if (n.from - n.to < 3600 / T::S) return n;
  struct Zone { float lo, hi, least, most; };  // good from lo to hi, bad below least and above most
  static const Zone Z[] = {{15.5f, 20.5f, 14, 23.5f}, {35, 60, 27, 68}, {0, 0, 0, 0}, {0, 1000, 0, 1500}};
  static const char* const WORD[][5] = {{"Too cold", "A bit cold", "Good", "A bit warm", "Too warm"}, {"Too dry", "A bit dry", "Good", "A bit damp", "Too damp"}, {}, {"", "", "Fresh", "A bit stuffy", "Stuffy"}};
  static const char* const HELP[][2] = {{"A bit warmer is better", "Cooler is better to sleep in"}, {"Wet laundry in there helps", "Air the room before bed"}, {}, {"", "Leave a door or window ajar"}};
  float lost = 0, worst = 4;
  n.advice = "Keep it like that";
  for (Ch c : {TEMP, HUMID, CO2}) {
    n.r[c] = range(t, c, n.from + 1, n.to);
    if (n.r[c].n < 1800 / T::S) continue;
    int part[5] = {};
    for (int a = n.to; a <= n.from; a++) {
      const float x = t.at(c, a);
      if (!isnan(x)) part[x < Z[c].least ? 0 : x < Z[c].lo ? 1 : x <= Z[c].hi ? 2 : x <= Z[c].most ? 3 : 4]++;
    }
    n.known = n.air = true;
    const float all = n.r[c].n, bad = (part[0] + part[4]) / all, note = (part[1] + part[3]) / all, minus = 55 * bad + 25 * note;
    n.mood[c] = bad > 0.25f ? BAD : bad + note > 0.33f ? NOTE : FINE;
    const bool high = part[3] + part[4] > part[0] + part[1];
    n.word[c] = WORD[c][n.mood[c] == FINE ? 2 : n.mood[c] == BAD ? high ? 4 : 0 : high ? 3 : 1];
    lost += minus;
    if (minus > worst) worst = minus, n.advice = HELP[c][high];
  }
  n.r[LIGHT] = range(t, LIGHT, n.from + 1, n.to);
  n.score = lost > 100 ? 0 : (int)(100 - lost + 0.5f);
  n.head = n.score >= 85 ? "Good air" : n.score >= 60 ? "Fair air" : "Poor air";
  // How quiet it was is not a part of the score. The WHO suggests less than about 30 dB in a bedroom, and single noises below 45. This
  // microphone was never compared with a real meter and hisses a little itself, so up to 35 it is quiet here
  n.r[LOUD] = range(t, LOUD, n.from + 1, n.to);
  if (n.r[LOUD].n < 1800 / T::S) return n;
  const float mean = n.r[LOUD].mean;
  n.mood[LOUD] = mean > 45 ? BAD : mean > 35 ? NOTE : FINE;
  n.word[LOUD] = mean > 45 ? "Loud" : mean > 35 ? "Some noise" : "Quiet";
  if (!n.air) n.head = mean > 45 ? "A loud night" : mean > 35 ? "Some noise" : "A quiet night", n.advice = "Best is under about 30 dB";
  else if (n.mood[LOUD] != FINE && worst <= 4) n.advice = "Quieter is better for sleep";
  n.known = true;
  return n;
}

// ================================================================ is it dark here
struct Dusk {
  bool dark = false;
  // lux: NAN without a light sensor, then the hour decides, -1 = that is not known either.
  // Between 5 and 20 lux it stays as it is, or the screen would light itself up and down
  bool feed(float lux, int hour) {
    if (!isnan(lux)) dark = lux < 5 || (dark && lux < 20);
    else dark = hour >= 22 || (hour >= 0 && hour < 7);
    return dark;
  }
};

// ================================================================ the last bit of the battery
// Says when to warn (at 10 and at 5 percent, once each) and when it is empty: the voltage is what counts then, and three times in a row,
// because a short moment of hard work pulls it down too.
struct LastDrop {
  enum Word : uint8_t { NOTHING_NEW, LOW_NOW, VERY_LOW, EMPTY };
  int said = 100, down = 0;
  Word feed(bool ok, bool usb, int percent, int mv) {
    if (!ok) return NOTHING_NEW;
    if (usb || percent > 15) said = 100;
    down = !usb && mv > 2500 && mv < 3300 && percent <= 5 ? down + 1 : 0;
    if (down >= 3) { down = 0; return EMPTY; }
    if (usb) return NOTHING_NEW;
    if (percent <= 5 && said > 5) { said = 5; return VERY_LOW; }
    if (percent <= 10 && said > 10) { said = 10; return LOW_NOW; }
    return NOTHING_NEW;
  }
};

// ================================================================ limits to be warned about
struct Watch {
  float lo = NAN, hi = NAN;
  bool out = false;
  uint32_t saidAt = 0;
  bool set() const { return !isnan(lo) || !isnan(hi); }
  // True when it is time to say something: on leaving the limits, and again every five minutes while it stays outside.
  // back: how far inside again it has to be, or it would chatter right at the limit
  bool feed(float v, float back, uint32_t ms) {
    if (isnan(v) || !set()) { out = false; return false; }
    const float b = out ? back : 0;
    const bool was = out;
    out = (!isnan(lo) && v < lo + b) || (!isnan(hi) && v > hi - b);
    if (!out || (was && ms - saidAt < 300000)) return false;
    saidAt = ms;
    return true;
  }
};

// ================================================================ numbers for the side of a graph
inline float niceStep(float span, int most) {  // 1, 2 or 5 with zeros, so that at most this many fit
  if (!(span > 0) || most < 1) return 1;
  float raw = span / most, mag = powf(10, floorf(log10f(raw)));
  for (float k : {1.0f, 2.0f, 5.0f}) if (raw <= k * mag * 1.0001f) return k * mag;
  return 10 * mag;
}

// ================================================================ the battery
// v: one value every slotS seconds, oldest first. 0..100 percent, +128 on USB, 255 = asleep or off.
// Percent an hour while it is awake on battery, NAN until it has seen half an hour and 2 % go
inline float drain(const uint8_t* v, int n, int slotS) {
  int used = 0, slots = 0;
  for (int i = 1; i < n; i++) {
    if (v[i] == 255 || v[i - 1] == 255 || (v[i] | v[i - 1]) & 128) continue;
    used += (v[i - 1] & 127) - (v[i] & 127);
    slots++;
  }
  float hours = slots * (float)slotS / 3600;
  return hours < 0.5f || used < 2 ? NAN : used / hours;
}
}  // namespace room
