#pragma once
// Flyover: hears a plane go past, reads its speed and distance from the falling pitch (Doppler), and compares that with live flight
// positions to say where this microphone is. No Arduino in here: the same file runs on the device, in tools/flyover_test.cpp and,
// as WebAssembly, on the phone page. Everything heavy is cut into step() calls, so a low priority task can run it.
//   Ear     microphone samples in, a ring of spectrum columns out
//   Finder  looks for passes in that ring
//   Tracks  what the flight service said about the planes around
//   Solver  passes + tracks in, places with honest odds out
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>

namespace fly {
constexpr int RATE = 16000, SLOW = 2000, DOWN = RATE / SLOW, FFT = 2048, HOP = 500, TAPS = 128;
constexpr float COL_S = (float)HOP / SLOW, DF = (float)SLOW / FFT;         // 0.25 s and 0.977 Hz
constexpr int BIN0 = 40, BINS = 576;                                       // 39 to 600 Hz
constexpr float F0 = BIN0 * DF, F1 = (BIN0 + BINS - 1) * DF;
constexpr int COLS = 960;                                                  // four minutes, 553 KB
constexpr float TAU = 6.2831853f;

// Big tables come from here. On the device point it at ps_malloc before the first begin().
inline void* (*grab)(size_t) = malloc;
// Optional: a little memory that is much faster than that (the chip's own). It may say no, then the search is only slower.
inline void* (*grabFast)(size_t) = nullptr;
template <class T> bool take(T*& p, size_t n) {
  if (!p) p = (T*)grab(n * sizeof(T));
  if (p) memset((void*)p, 0, n * sizeof(T));
  return p != nullptr;
}
template <class T> void drop(T*& p) { free(p); p = nullptr; }

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
inline float soundSpeed(float tempC) { return 331.3f * sqrtf(1 + tempC / 273.15f); }
// Natural logarithm, right to 0.00003, several times faster than logf
inline float fastLog(float x) {
  uint32_t i;
  memcpy(&i, &x, 4);
  int e = (int)(i >> 23) - 127;
  i = (i & 0x7FFFFF) | 0x3F800000;
  float m;
  memcpy(&m, &i, 4);
  if (m > 1.4142135f) m *= 0.5f, e++;
  float s = (m - 1) / (m + 1), q = s * s;
  return e * 0.69314718f + 2 * s * (1 + q * (0.3333333f + q * (0.2f + q * 0.1428571f)));
}

// ---------------------------------------------------------------- the falling pitch
// A straight pass at a steady speed. s = seconds after the moment the true pitch is heard, mach = speed / speed of sound,
// tau = closest distance / speed. Returns ln(heard pitch / true pitch). The sound is late by distance / c, which is in here.
inline float sCurve(float s, float mach, float tau) {
  float b = 1 - mach * mach, t = s + mach * tau;
  float u = (t - mach * sqrtf(t * t + b * tau * tau)) / b;  // when it was sent, from the closest moment on
  return -fastLog(1 + mach * u / sqrtf(tau * tau + u * u));
}
// The same as heard pitch / true pitch, for many moments of one pass: neither a logarithm nor its undoing is needed.
struct Bend {
  float mach, late, part, per, near;
  Bend(float m, float tau) : mach(m), late(m * tau), part((1 - m * m) * tau * tau), per(1 / (1 - m * m)), near(tau * tau) {}
  float operator()(float s) const {
    float t = s + late, u = (t - mach * sqrtf(t * t + part)) * per, r = sqrtf(near + u * u);
    return r / (r + mach * u);
  }
};

// Solves A x = b for a small symmetric positive matrix. A is replaced by its root, b by x. Returns ln det A, or NAN.
template <int N> float solveSmall(float (&A)[N][N], float (&b)[N]) {
  float det = 0;
  for (int i = 0; i < N; i++) {
    for (int j = 0; j <= i; j++) {
      float v = A[i][j];
      for (int k = 0; k < j; k++) v -= A[i][k] * A[j][k];
      if (i == j) {
        if (!(v > 1e-12f)) return NAN;
        det += fastLog(v);
        A[i][i] = sqrtf(v);
      } else A[i][j] = v / A[j][j];
    }
  }
  for (int i = 0; i < N; i++) {
    for (int k = 0; k < i; k++) b[i] -= A[i][k] * b[k];
    b[i] /= A[i][i];
  }
  for (int i = N; i--;) {
    for (int k = i + 1; k < N; k++) b[i] -= A[k][i] * b[k];
    b[i] /= A[i][i];
  }
  return det;
}

// ---------------------------------------------------------------- the ear
// Some columns of levels in time order: a view of the ear's ring, or a copy that was sent to the phone. One level = half a dB.
struct Sound {
  const uint8_t* level = nullptr;
  int cap = 0, first = 0, cols = 0;  // the ring's size, where the oldest column is, and how many there are
  double t0 = 0;                     // when the oldest one was heard
  const uint8_t* row(int i) const { return level + (size_t)((first + i) % cap) * BINS; }
};

class Ear {
 public:
  uint32_t made = 0;         // columns since begin()
  float floor[BINS];         // the usual level of each pitch, follows slowly. For the picture only
  bool begin(int cols = COLS) {
    cap_ = cols;
    if (!take(ring_, (size_t)cols * BINS) || !take(x_, FFT) || !take(re_, FFT) || !take(tw_, FFT) || !take(win_, FFT)) { end(); return false; }
    float sum = 0;
    for (int i = 0; i < TAPS; i++) {  // low-pass at 1 kHz: flat to 650 Hz, 70 dB down from 1350 Hz, where folding would reach us
      float t = i - (TAPS - 1) / 2.0f, a = TAU * i / (TAPS - 1);
      tap_[i] = sinf(TAU * 1000 / RATE * t) / t * (0.42f - 0.5f * cosf(a) + 0.08f * cosf(2 * a));
      sum += tap_[i];
    }
    for (float& t : tap_) t /= sum;
    for (int i = 0; i < FFT; i++) win_[i] = 0.5f - 0.5f * cosf(TAU * (i + 0.5f) / FFT);
    for (int i = 0; i < FFT / 2; i++) tw_[2 * i] = cosf(TAU * i / FFT), tw_[2 * i + 1] = -sinf(TAU * i / FFT);
    memset(hist_, 0, sizeof hist_);
    memset(floor, 0, sizeof floor);
    made = 0;
    at_ = phase_ = fill_ = w_ = 0;
    seen_ = 0;
    base_ = 0;
    return true;
  }
  void end() { drop(ring_); drop(x_); drop(re_); drop(tw_); drop(win_); }
  bool on() const { return ring_; }

  // Samples as they come. now = the time of the last one (seconds, any clock that the flight positions use too).
  // Returns how many columns were finished. One costs about 3 ms on the device.
  int push(const int16_t* s, int n, double now) {
    int got = 0;
    seen_ += (double)n / RATE;
    sync(now);
    for (int i = 0; i < n; i++) {
      hist_[at_] = hist_[at_ + TAPS] = s[i];
      at_ = (at_ + 1) % TAPS;
      if (++phase_ < DOWN) continue;
      phase_ = 0;
      const float* h = hist_ + at_;
      float v = 0;
      for (int k = 0; k < TAPS; k++) v += h[k] * tap_[k];
      got += slow(v);
    }
    return got;
  }
  // The same for samples that are at 2 kHz already (the demo makes those)
  int push2k(const float* s, int n, double now) {
    int got = 0;
    seen_ += (double)n / SLOW;
    sync(now);
    for (int i = 0; i < n; i++) got += slow(s[i]);
    return got;
  }

  int cols() const { return made < (uint32_t)cap_ ? made : cap_; }
  double timeOf(uint32_t col) const { return base_ + (col * HOP + FFT / 2) / (double)SLOW; }  // col counts from begin(); the middle of its second
  const uint8_t* row(uint32_t col) const { return ring_ + (size_t)(col % cap_) * BINS; }
  Sound sound() const {
    Sound s;
    s.level = ring_;
    s.cap = cap_;
    s.cols = cols();
    s.first = made < (uint32_t)cap_ ? 0 : made % cap_;
    s.t0 = timeOf(made - s.cols);
    return s;
  }
  // For the picture: one column as 0 (nothing) to 255 (30 dB above the usual level)
  void shades(uint32_t col, uint8_t* out) const {
    const uint8_t* r = row(col);
    for (int b = 0; b < BINS; b++) out[b] = (uint8_t)clampf((r[b] - floor[b] - 5) * 4.6f, 0, 255);
  }

 private:
  uint8_t* ring_ = nullptr;
  float *x_ = nullptr, *re_ = nullptr, *tw_ = nullptr, *win_ = nullptr;
  float tap_[TAPS], hist_[2 * TAPS];
  int cap_ = 0, at_ = 0, phase_ = 0, fill_ = 0, w_ = 0;
  double seen_ = 0, base_ = 0;  // sound taken in, and when it began by the clock

  // The microphone's own clock and the real one drift apart a little, and "now" jitters with the main loop: follow slowly.
  void sync(double now) {
    double b = now - seen_;
    if (made == 0 || fabs(b - base_) > 1.5) base_ = b;
    else base_ += (b - base_) * (b < base_ ? 0.02 : 0.002);  // a late call is common, an early one can't be
  }
  bool slow(float v) {
    x_[w_] = v;
    w_ = (w_ + 1) % FFT;
    if (++fill_ < FFT) return false;
    fill_ -= HOP;
    column();
    return true;
  }
  void column() {
    // a real transform of FFT points, done as a complex one of half the size
    constexpr int N = FFT / 2;
    float* z = re_;
    for (int i = 0; i < FFT; i++) z[i] = x_[(w_ + i) % FFT] * win_[i];
    for (int i = 1, j = 0; i < N; i++) {
      int bit = N >> 1;
      for (; j & bit; bit >>= 1) j ^= bit;
      j ^= bit;
      if (i < j) { std::swap(z[2 * i], z[2 * j]); std::swap(z[2 * i + 1], z[2 * j + 1]); }
    }
    for (int len = 2; len <= N; len <<= 1)
      for (int k = 0, step = FFT / len; k < len / 2; k++) {
        float wr = tw_[2 * k * step], wi = tw_[2 * k * step + 1];
        for (int p = k; p < N; p += len) {
          int q = p + len / 2;
          float tr = z[2 * q] * wr - z[2 * q + 1] * wi, ti = z[2 * q] * wi + z[2 * q + 1] * wr;
          z[2 * q] = z[2 * p] - tr; z[2 * q + 1] = z[2 * p + 1] - ti;
          z[2 * p] += tr; z[2 * p + 1] += ti;
        }
      }
    uint8_t* out = ring_ + (size_t)(made % cap_) * BINS;
    float up = made < 8 ? 1 : made < 60 ? 0.6f : 0.12f;
    for (int b = 0; b < BINS; b++) {
      int k = b + BIN0, m = N - k;
      float ar = z[2 * k] + z[2 * m], ai = z[2 * k + 1] - z[2 * m + 1], br = z[2 * k] - z[2 * m], bi = z[2 * k + 1] + z[2 * m + 1];
      float wr = tw_[2 * k], wi = tw_[2 * k + 1];
      float cr = bi * wr + br * wi, ci = bi * wi - br * wr;
      float re = 0.5f * (ar + cr), im = 0.5f * (ai + ci);
      float v = 8.6858896f * fastLog(re * re + im * im + 1e-3f) - 20;  // 2 x dB
      out[b] = (uint8_t)clampf(v, 0, 255);
      floor[b] = made < 4 ? (floor[b] * made + out[b]) / (made + 1) : floor[b] + (out[b] > floor[b] ? up : -up);
    }
    made++;
  }
};

// ---------------------------------------------------------------- one pass
struct Knot { float t, y, s; };  // seconds after Pass::tc, ln of the pitch in Hz, and how far that may be off
struct Pass {
  enum Kind : uint8_t { NONE, PLANE, NOT_PLANE };  // NOT_PLANE: too slow or too near, a car most likely
  static constexpr int KNOTS = 64, HARM = 10;
  Kind kind = NONE;
  uint8_t sure = 0;                  // percent: how often something heard like this is a real pass. Above 60 show it, above 80 use it
  double tc = 0;                     // when its true pitch was heard. It was closest far() / c earlier
  float hz = 0, mach = 0, tau = 0;   // true pitch of the lowest tone, speed / speed of sound, distance / speed
  float drift = 0;                   // the engine's own change, ln per minute
  float sTc = 0, sMach = 0, sTau = 0;  // how far these may be off (one sigma; the last two are fractions)
  float from = 0, to = 0;            // the part that was heard, seconds around tc
  float power = 0, cover = 0, bend = 0, rms = 0;  // what "sure" is made of
  float tone[HARM] = {};             // strength of each overtone, 0 to 1. 0 = not heard
  int n = 0;
  Knot k[KNOTS];
  float speed(float c = 340) const { return mach * c; }          // m/s
  float far(float c = 340) const { return mach * tau * c; }      // m, in a straight line through the air
  bool road() const { return kind == PLANE && speed() < 60 && far() < 600; }  // a lorry or a motorbike on a fast road sounds the same. Only a match with a flight settles it
  // The pitch to draw at a time. Overtone h is h times this.
  float at(double t) const { float s = (float)(t - tc); return hz * expf(sCurve(s, mach, tau) + drift * s / 60); }
};

constexpr float DRIFT = 0.004f;      // an engine's own change in a minute, one sigma
constexpr float KNOT_FLOOR = 0.0012f;  // wind and the engine's unrest, on top of what the noise does to a knot

// Fits a straight pass to the knots. v = shift of tc in s, ln mach, ln tau, ln of the true pitch, drift / DRIFT.
struct Curve {
  static float model(const float* v, float t) { return v[3] + v[4] * DRIFT / 60 * t + sCurve(t - v[0], expf(v[1]), expf(v[2])); }
  static float huber(float r) { r = fabsf(r); return r < 2.5f ? r * r : 5 * r - 6.25f; }
  static float miss(const Pass& p, const float* v) {
    float s = v[4] * v[4];
    for (int i = 0; i < p.n; i++) s += huber((p.k[i].y - model(v, p.k[i].t)) / p.k[i].s);
    return s;
  }
  static void normal(const Pass& p, const float* v, float (&A)[5][5], float (&b)[5]) {
    memset(A, 0, sizeof A);
    memset(b, 0, sizeof b);
    static constexpr float H[3] = {0.05f, 0.01f, 0.01f};
    for (int i = 0; i < p.n; i++) {
      float t = p.k[i].t, s = p.k[i].s, y = model(v, t), r = (p.k[i].y - y) / s, g[5], w = fabsf(r) < 2.5f ? 1 : 2.5f / fabsf(r);
      for (int k = 0; k < 3; k++) {
        float u[5];
        memcpy(u, v, sizeof u);
        u[k] += H[k];
        g[k] = (model(u, t) - y) / H[k] / s;
      }
      g[3] = 1 / s;
      g[4] = DRIFT / 60 * t / s;
      for (int j = 0; j < 5; j++) {
        b[j] += w * g[j] * r;
        for (int k = 0; k <= j; k++) A[j][k] += w * g[j] * g[k];
      }
    }
    A[4][4] += 1;
    b[4] -= v[4];
    for (int j = 0; j < 5; j++) for (int k = j + 1; k < 5; k++) A[j][k] = A[k][j];
  }
};

// ---------------------------------------------------------------- finding passes
// Adds up the spectrum along every curve a passing plane could draw ("track before detect"), so a tone far too weak to see in one
// column still shows. On a logarithmic pitch scale the unknown pitch is only a shift and so is every overtone: one sum serves all.
class Finder {
 public:
  static constexpr int MOST = 6;
  Pass pass[MOST];
  int found = 0;

  // Looks for passes whose tc is between from and to (seconds, same clock as the sound). fine: for the phone or a PC.
  // The sound is read during the first steps only. It may be a live ring that is still being written.
  bool begin(const Sound& s, double from = -1e18, double to = 1e18, bool fine = false) {
    found = 0;
    stage_ = IDLE;
    if (s.cols < 60 || s.cols > (capCols_ ? capCols_ : 1 << 20)) {
      if (s.cols < 60) return false;
      release();
    }
    if (!capCols_) capCols_ = std::max(s.cols, COLS);
    if (!take(w_, (size_t)capCols_ * BINS) || !take(pyr_, (size_t)capCols_ * WIDE + 4 * WIDE) || !take(hist_, BINS * 64)) { release(); return false; }
    src_ = s;
    cols_ = s.cols;
    fine_ = fine;
    len_ = cols_ * COL_S;
    lo_ = (float)std::max(from - s.t0, 3.0);
    hi_ = (float)std::min(to - s.t0, (double)len_ - 3);
    nBest_ = 0;
    at_ = 0;
    for (int i = 0; i < 256; i++) lut_[i] = (uint8_t)std::min(240.0f, ONE * powf(10, (i - 128 - 3.2f) / 20));
    for (int j = 0; j <= NB; j++) edge_[j] = (F0 * expf((j - 0.5f) * STEP) - F0) / DF;
    int o = 0;
    for (int l = 0; l < 4; l++) lev_[l] = o, o += (cols_ >> (l + 1));
    machs_ = 0;
    for (float m = 0.06f; m < 0.45f && machs_ < 40; m += fine ? 0.012f : 0.02f) mach_[machs_++] = m;
    tau_ = 2.5f;
    again_ = true;
    stage_ = LOCAL;
    return true;
  }
  void release() { drop(w_); drop(pyr_); drop(hist_); drop(desk_); capCols_ = 0; stage_ = IDLE; }
  float progress() const { return stage_ == IDLE ? 1 : stage_ < SEARCH ? (again_ ? 0.05f : 0.6f) : stage_ == SEARCH ? (again_ ? 0.1f : 0.6f) + 0.35f * clampf(logf(tau_ / 2.5f) / logf(TAU_MAX / 2.5f), 0, 1) : again_ ? 0.55f : 0.95f; }

  // One bite of the work, a few ms on the device. true = finished, look at found and pass[].
  bool step() {
    switch (stage_) {
      case IDLE: return true;
      case LOCAL:
        for (int i = 0; i < 4 && at_ < cols_; i++) local(at_++);
        if (at_ == cols_) steady(), at_ = 0, stage_ = SPREAD;
        return false;
      case SPREAD:
        for (int i = 0; i < 8 && at_ < cols_; i++) spread(at_++);
        if (at_ == cols_) {
          halve();
          stage_ = SEARCH;
          tau_ = 2.5f;
          nextTau(true);
          if (grabFast && !desk_) desk_ = (uint8_t*)grabFast((size_t)DESK * WIDE);
        }
        return false;
      case SEARCH:
        for (int i = 0; i < 2; i++)
          if (!moment()) { at_ = 0; stage_ = REFINE; drop(desk_); break; }
        return false;
      case REFINE:
        if (at_ < nBest_) { refine(best_[at_++]); return false; }
        if (again_ && found) {  // what was found is wiped out, then a weaker one behind it can be seen
          again_ = false;
          for (int i = 0; i < found; i++) wipe(pass[i]);
          at_ = nBest_ = 0;
          stage_ = SPREAD;
          return false;
        }
        finish();
        stage_ = IDLE;
        return true;
    }
    return true;
  }

 private:
  enum Stage : uint8_t { IDLE, LOCAL, SPREAD, SEARCH, REFINE } stage_ = IDLE;
  static constexpr float STEP = 0.01f, ONE = 40, TAU_MAX = 110;  // pitch steps of 1 %, the value of plain noise, longest curve
  static constexpr int NB = 273, PAD = 62, WIDE = NB + 2 * PAD, TOP = 18;
  struct Guess { float score, tc, tau, mach; int j; float z[Pass::HARM]; };
  static constexpr int DESK = 62;  // rows that fit on the desk
  uint8_t *w_ = nullptr, *pyr_ = nullptr, *desk_ = nullptr;
  uint16_t* hist_ = nullptr;
  Sound src_;
  int capCols_ = 0, cols_ = 0, at_ = 0, nBest_ = 0, machs_ = 0, lev_[4], still_[BINS];
  float len_ = 0, lo_ = 0, hi_ = 0, tau_ = 0, tc_ = 0, edge_[NB + 1], mach_[40];
  bool fine_ = false, again_ = false;
  uint8_t lut_[256];
  Guess best_[TOP];
  int dt_ = 0, half_ = 0;          // the level in use, and the curve's half length in its rows
  const uint8_t* rows_ = nullptr;
  int8_t shift_[41][80];

  // How far each pitch stands out from its neighbours: takes out wind, gusts and everything else that is wide.
  void local(int c) {
    const uint8_t* r = src_.row(c);
    int8_t* out = (int8_t*)w_ + (size_t)c * BINS;
    constexpr int H = 14;
    uint8_t cnt[256] = {};
    int med = r[0], below = 0;  // below = how many are smaller than med
    auto put = [&](int v) { cnt[v]++; if (v < med) below++; };
    auto cut = [&](int v) { cnt[v]--; if (v < med) below--; };
    for (int b = -H; b < H; b++) put(r[b < 0 ? -b : b]);
    for (int b = 0; b < BINS; b++) {
      int in = b + H;
      put(r[in < BINS ? in : 2 * BINS - 2 - in]);
      while (below > H) below -= cnt[--med];
      while (below + cnt[med] <= H) below += cnt[med++];
      int d = (int)clampf(r[b] - med, -60, 67);
      out[b] = d;
      hist_[b * 64 + (int)clampf(d, -16, 47) + 16]++;
      int gone = b - H;
      cut(r[gone < 0 ? -gone : gone]);
    }
  }
  // What stands out for most of the time is a hum, not a plane.
  void steady() {
    for (int b = 0; b < BINS; b++) {
      int sum = 0, m = 0;
      while (m < 63 && (sum += hist_[b * 64 + m]) <= cols_ / 2) m++;
      still_[b] = std::max(0, m - 17);
    }
  }
  void spread(int c) {
    uint8_t* w = w_ + (size_t)c * BINS;
    if (again_) for (int b = 0; b < BINS; b++) w[b] = lut_[128 + (int)clampf((int8_t)w[b] - still_[b], -100, 100)];
    if ((c & 1) == 0 || (c >> 1) >= (cols_ >> 1)) return;
    const uint8_t* v = w - BINS;
    uint8_t* p = pyr_ + (size_t)(c >> 1) * WIDE;
    memset(p, (int)ONE, WIDE);
    for (int j = 0; j < NB; j++) {
      float a = edge_[j], b = edge_[j + 1];
      if (b - a < 1) {
        float m = clampf((a + b) / 2, 0, BINS - 1.01f);
        int i = (int)m;
        float f = m - i;
        p[PAD + j] = (uint8_t)(((w[i] + v[i]) * (1 - f) + (w[i + 1] + v[i + 1]) * f) / 2);
      } else {
        int i0 = std::max(0, (int)ceilf(a)), i1 = std::min(BINS - 1, (int)b), sum = 0, n = 0;
        for (int i = i0; i <= i1; i++) sum += w[i] + v[i], n += 2;
        p[PAD + j] = n ? sum / n : (int)ONE;
      }
    }
  }
  void wipe(const Pass& p) {
    for (int c = std::max(0, (int)((p.tc + p.from) / COL_S)); c < cols_ && c * COL_S < p.tc + p.to; c++) {
      float hz = p.at(c * COL_S);
      for (int h = 1; hz * h < F1 && h <= 12; h++) {
        int b = (int)lroundf(hz * h / DF) - BIN0, r = 2 + h / 3;
        for (int i = std::max(0, b - r); i <= std::min(BINS - 1, b + r); i++) w_[(size_t)c * BINS + i] = (uint8_t)ONE;
      }
    }
  }
  void halve() {
    for (int l = 1; l < 4; l++)
      for (int r = 0; r < (cols_ >> (l + 1)); r++) {
        const uint8_t* a = pyr_ + (size_t)(lev_[l - 1] + 2 * r) * WIDE;
        uint8_t* o = pyr_ + (size_t)(lev_[l] + r) * WIDE;
        for (int j = 0; j < WIDE; j++) o[j] = (a[j] + a[j + WIDE] + 1) / 2;
      }
  }

  static float reach(float tau) { return clampf(2.5f * tau, 8, 90); }  // seconds of curve that count on each side
  bool nextTau(bool first) {
    if (!first) tau_ *= fine_ ? 1.15f : 1.27f;
    if (tau_ > TAU_MAX) return false;
    dt_ = 0;
    while (dt_ < 3 && 2 * reach(tau_) / (0.5f * (1 << dt_)) > 60) dt_++;
    float dt = 0.5f * (1 << dt_);
    half_ = std::min(39, (int)(reach(tau_) / dt));
    for (int m = 0; m <= machs_; m++)
      for (int i = -half_; i <= half_; i++) shift_[m][i + half_] = m == machs_ ? 0 : (int8_t)lroundf(sCurve(i * dt, mach_[m], tau_) / STEP);
    tc_ = std::max(lo_, 0.6f * std::min(tau_, 30.0f));
    return true;
  }
  // All speeds at one moment and one length of curve. false = that was the last.
  bool moment() {
    float dt = 0.5f * (1 << dt_);
    if (tc_ > std::min(hi_, len_ - std::max(3.0f, 0.6f * std::min(tau_, 40.0f)))) return nextTau(false);
    int rows = cols_ >> (dt_ + 1), mid = (int)(tc_ / dt);
    int a = std::max(0, mid - half_), b = std::min(rows - 1, mid + half_);
    float flat[NB], z[NB], line[NB], own[NB], over[NB], sum[NB];
    // Every speed reads the same rows, so they are fetched once
    rows_ = pyr_ + (size_t)(lev_[dt_] + a) * WIDE;
    if (desk_ && b - a < DESK) rows_ = (const uint8_t*)memcpy(desk_, rows_, (size_t)(b - a + 1) * WIDE);
    Guess g;
    g.tc = (mid + 0.5f) * dt;
    g.tau = tau_;
    for (int m = machs_; m >= 0; m--) {  // the last one is a flat line: a pass has to beat a plain hum
      sums(a, b, m, z, mid);
      parts(z, own, over);
      if (m == machs_) { combs(own, over, 0, NB, line); continue; }
      if (m == machs_ - 1 || m % 4 == 0) highest(line, (int)(mach_[m] / STEP) + 4, flat);
      float top = 0;
      int tj = -1;
      constexpr int J0 = 14, J1 = 185;  // 45 to 250 Hz
      combs(own, over, J0, J1, sum);
      for (int j = J0; j < J1; j++) {
        sum[j] -= 0.7f * flat[j];
        if (sum[j] > top) top = sum[j], tj = j;
      }
      if (tj < 0 || top < 30) continue;
      for (int j = tj + 40; j < J1; j++)  // an octave or so up is as good? Then that is the real tone
        if (sum[j] > 0.93f * top) tj = j;
      g.score = top;
      g.mach = mach_[m];
      g.j = tj;
      keep(g, z);
    }
    tc_ += std::max(dt, tau_ / (fine_ ? 11 : 7));
    return true;
  }
  void sums(int a, int b, int m, float* z, int mid) {
#ifdef CONFIG_IDF_TARGET_ESP32S3
    // The heart of the search. Sixteen bytes at a time: this chip can load them from any address, widen them and add eight sums at once.
    constexpr int VECS = (NB + 15) / 16;
    alignas(16) int16_t acc[16 * VECS] = {};
    const uint8_t* p = rows_ + PAD;
    for (int r = a; r <= b; r++, p += WIDE) {
      const uint8_t* q = p + shift_[m][r - mid + half_];
      int16_t* to = acc;
      int n = VECS;
      asm volatile(
          "ee.ld.128.usar.ip q0, %0, 16\n"
          "1:\n"
          "ee.vld.128.ip q1, %0, 16\n"
          "ee.src.q.qup q2, q0, q1\n"
          "ee.zero.q q3\n"
          "ee.vzip.8 q2, q3\n"
          "ee.vld.128.ip q4, %1, 16\n"
          "ee.vld.128.ip q5, %1, -16\n"
          "ee.vadds.s16 q4, q4, q2\n"
          "ee.vadds.s16 q5, q5, q3\n"
          "ee.vst.128.ip q4, %1, 16\n"
          "ee.vst.128.ip q5, %1, 16\n"
          "addi %2, %2, -1\n"
          "bnez %2, 1b\n" : "+r"(q), "+r"(to), "+r"(n) : : "memory");
    }
#else
    // The heart of the search. Four bytes at a time, as two pairs of 16 bit sums; one set of sums for each way a row can lie across words.
    constexpr int WORDS = NB / 4 + 2;
    uint32_t even[4][WORDS] = {}, odd[4][WORDS] = {};
    const uint8_t* p = rows_ + PAD;
    for (int r = a; r <= b; r++, p += WIDE) {
      const uint8_t* q = p + shift_[m][r - mid + half_];
      int k = (uintptr_t)q & 3;
      const uint8_t* w = (const uint8_t*)__builtin_assume_aligned(q - k, 4);
      uint32_t *e = even[k], *o = odd[k];
      for (int i = 0; i < WORDS; i++) {
        uint32_t v;
        memcpy(&v, w + 4 * i, 4);
        e[i] += v & 0xFF00FF;
        o[i] += v >> 8 & 0xFF00FF;
      }
    }
    int room[4 * WORDS + 3] = {}, *acc = room + 3;
    for (int k = 0; k < 4; k++)
      for (int i = 0; i < WORDS; i++) {
        int* at = acc - k + 4 * i;
        uint32_t e = even[k][i], o = odd[k][i];
        at[0] += e & 0xFFFF; at[1] += o & 0xFFFF; at[2] += e >> 16; at[3] += o >> 16;
      }
#endif
    float mu = 0, sd = 0;
    for (int pass = 0, cut = 65535; pass < 2; pass++) {  // the plane's own tones must not count as noise
      float s = 0, q = 0;
      int n = 0;
      for (int j = 0; j < NB; j++) if (acc[j] <= cut) s += acc[j], q += (float)acc[j] * acc[j], n++;
      mu = s / n;
      sd = sqrtf(std::max(q / n - mu * mu, 1.0f));
      cut = (int)std::min(65535.0f, mu + 2.2f * sd);
    }
    float k = 1 / std::max(sd, 0.12f * ONE * sqrtf((float)(b - a + 1)));
    for (int j = 0; j < NB; j++) z[j] = (acc[j] - mu) * k;
  }
  // The evidence for a tone at step j together with its overtones. The squares are made once, then it is only sums.
  static constexpr int UP[Pass::HARM] = {0, 69, 110, 139, 161, 179, 195, 208, 220, 230};
  static void parts(const float* z, float* own, float* over) {
    auto part = [](float v) { return v > 2 ? v * v - 2 : 0; };
    for (int j = 0; j < NB; j++) own[j] = part(z[j]);
    over[0] = over[NB - 1] = 0;
    for (int j = 1; j < NB - 1; j++) over[j] = std::max(own[j], std::max(own[j - 1], own[j + 1]));
  }
  static void combs(const float* own, const float* over, int from, int to, float* s) {
    for (int j = from; j < to; j++) s[j] = own[j];
    for (int h = 1; h < Pass::HARM; h++) {
      const float* up = over + UP[h];
      for (int j = from, end = std::min(to, NB - 1 - UP[h]); j < end; j++) s[j] += up[j];
    }
  }
  // The highest value within r steps of each one. The queue holds those that can still become it.
  static void highest(const float* v, int r, float* out) {
    int16_t queue[NB];
    int head = 0, tail = 0;
    for (int j = 0, in = 0; j < NB; j++) {
      for (; in < NB && in <= j + r; in++) {
        while (tail > head && v[queue[tail - 1]] <= v[in]) tail--;
        queue[tail++] = in;
      }
      while (queue[head] < j - r) head++;
      out[j] = v[queue[head]];
    }
  }
  static bool street(const Guess& g) { return g.mach * g.tau < 0.5f; }  // nearer than 170 m: a car most likely
  void keep(Guess& g, const float* z) {
    int slot = -1, n = 0, low = -1;
    bool near = street(g);
    for (int i = 0; i < nBest_ && slot < 0; i++) {
      const Guess& o = best_[i];
      if (street(o) != near) continue;
      n++;
      if (low < 0 || o.score < best_[low].score) low = i;
      if (fabsf(o.tc - g.tc) < std::max(2.0f, 0.5f * std::min(o.tau, g.tau)) && abs(o.j - g.j) < 25) slot = i;
    }
    if (slot < 0 && n == (near ? 4 : TOP - 4)) slot = low;  // cars are plenty: they can't push the planes out
    if (slot >= 0 && best_[slot].score >= g.score) return;
    if (slot < 0) slot = nBest_++;
    for (int h = 0; h < Pass::HARM; h++) {
      int i = g.j + UP[h];
      g.z[h] = i >= NB - 1 ? 0 : h ? std::max(z[i], std::max(z[i - 1], z[i + 1])) : z[i];
    }
    best_[slot] = g;
  }

  // ---- making it exact
  struct Fit { float tc, lm, lt, lf; };
  static constexpr int DIRS = 7;
  static float value(const uint8_t* row, float bin) {  // the spectrum between two bins
    float x = bin - BIN0;
    if (x < 0 || x >= BINS - 1) return ONE;
    int i = (int)x;
    return row[i] + (row[i + 1] - row[i]) * (x - i);
  }
  float along(const Fit& f, const float* wt, float* each = nullptr) const {
    float mach = expf(f.lm), tau = expf(f.lt), hz = expf(f.lf), half = std::min(3 * tau + 5, 100.0f);
    int a = std::max(0, (int)((f.tc - half) / COL_S)), b = std::min(cols_ - 1, (int)((f.tc + half) / COL_S)), step = std::max(1, (b - a) / 160), n = 0;
    float sum[Pass::HARM] = {};
    Bend curve(mach, tau);
    hz *= 1 / DF;
    for (int c = a; c <= b; c += step, n++) {
      const uint8_t* row = w_ + (size_t)c * BINS;
      float p = hz * curve(c * COL_S - f.tc);
      for (int h = 0; h < Pass::HARM; h++) if (wt[h] > 0) sum[h] += value(row, p * (h + 1)) - ONE;
    }
    float s = 0;
    for (int h = 0; h < Pass::HARM; h++) {
      sum[h] /= n * ONE;
      if (each) each[h] = sum[h];
      s += wt[h] * sum[h];
    }
    return s * sqrtf((float)n * step);
  }
  void refine(const Guess& g) {
    float wt[Pass::HARM], each[Pass::HARM];
    for (int h = 0; h < Pass::HARM; h++) wt[h] = g.z[h] > 2 ? std::min(g.z[h], 12.0f) : 0;
    Fit f = {g.tc, logf(g.mach), logf(g.tau), logf(F0) + g.j * STEP};
    float top = along(f, wt), d[DIRS] = {std::max(0.5f, g.tau / 6), 0.1f, 0.16f, 0.006f, 0.12f, 0.12f, std::max(0.5f, g.tau / 6)};
    for (int round = 0; round < 7; round++) {
      bool moved = false;
      for (int i = 0; i < DIRS; i++)
        for (int sign = -1; sign <= 1; sign += 2)
          for (int go = 0; go < 4; go++) {
            Fit t = f;
            float e = sign * d[i], m = expf(f.lm);
            if (i < 4) (&t.tc)[i] += e;
            else if (i < 6) t.lm += e, t.lf += (i == 4 ? 1 : -1) * m * e;  // one end of the curve stays where it is
            else t.tc += e, t.lf -= m / expf(f.lt) * e;                      // slides along its own slope
            if (t.lt > logf(TAU_MAX * 1.3f) || t.lt < 0.3f || t.lm > logf(0.55f) || t.lm < logf(0.03f)) break;
            float s = along(t, wt);
            if (s <= top) break;
            top = s;
            f = t;
            moved = true;
          }
      if (!moved || round > 2) for (float& x : d) x *= 0.5f;
    }
    for (int h = 0; h < Pass::HARM; h++) wt[h] = 1;
    along(f, wt, each);
    Pass p;
    if (!trace(f, each, p, 0) || !fit(p)) return;
    // once more, close to that curve: the first time the path may have run off along a car that crossed it
    for (int i = 0; i < 2; i++) {
      Fit g = {(float)p.tc, logf(p.mach), logf(p.tau), logf(p.hz)};
      along(g, wt, each);
      Pass q;
      if (!trace(g, each, q, 0.012f) || !fit(q)) break;
      p = q;
    }
    if (!clean(p)) return;
    judge(p);
    if (p.rms > 0.0045f || p.bend < 60 || p.tau > TAU_MAX * 1.3f) return;  // a real pass is smooth, and bent
    float mine = rank(p);
    for (int i = 0; i < found; i++) {  // pieces of one curve fit many others badly: keep the best where they overlap
      if (!same(pass[i], p)) continue;
      if (rank(pass[i]) >= mine) return;
      pass[i--] = pass[--found];
    }
    if (found == MOST) {
      int low = 0;
      auto worth = [](const Pass& p) { return rank(p) * (p.kind == Pass::PLANE ? 1 : 0.05f); };  // cars make room first
      for (int i = 1; i < MOST; i++) if (worth(pass[i]) < worth(pass[low])) low = i;
      if (worth(pass[low]) >= worth(p)) return;
      pass[low] = p;
    } else pass[found++] = p;
  }
  // Do two curves run through the same tone, or through overtones of it?
  static bool same(const Pass& a, const Pass& b) {
    double t0 = std::max(a.tc + a.from, b.tc + b.from), t1 = std::min(a.tc + a.to, b.tc + b.to);
    if (t1 - t0 < 0.3f * std::min(a.to - a.from, b.to - b.from)) return false;
    static constexpr float R[] = {0, 0.6931f, 0.4055f, 1.0986f, 0.2877f, 0.9163f, 1.3863f};
    int hit = 0;
    for (int i = 0; i < 16; i++) {
      double t = t0 + (t1 - t0) * (i + 0.5) / 16;
      float d = fabsf(fastLog(a.at(t) / b.at(t)));
      for (float x : R) if (fabsf(d - x) < 0.012f) { hit++; break; }
    }
    return hit >= 6;
  }
  static float rank(const Pass& p) { float r = p.rms / 0.0025f; return p.power * p.cover * p.cover / (1 + r * r); }

  // Follows the tone from column to column, near the curve but free to leave it (a plane that turns, an engine that drifts).
  // The cheapest path through a band of +-6 % (dynamic programming), then the middle of the peak along it.
  static constexpr int BAND = 28, STATES = 2 * BAND + 1, MAXC = 800;
  static constexpr float FINE = 0.0022f;
  bool trace(const Fit& f, const float* mean, Pass& p, float keep) {
    float mach = expf(f.lm), tau = expf(f.lt), hz = expf(f.lf), half = clampf(3.2f * tau, 14, 100), wt[Pass::HARM], sharp = 0;
    int a = std::max(0, (int)((f.tc - half) / COL_S)), b = std::min(cols_ - 1, (int)((f.tc + half) / COL_S)), n = std::min(b - a + 1, MAXC);
    int heard = 0;
    for (int h = 0; h < Pass::HARM; h++) {
      wt[h] = mean[h] > 0.1f && hz * (h + 1) < F1 * 0.97f ? mean[h] / (1 + mean[h]) : 0;
      p.tone[h] = wt[h];
      if (wt[h] > 0) heard++, sharp += wt[h] * (h + 1) * (h + 1);
    }
    if (!heard) return false;
    int8_t* from = (int8_t*)grab((size_t)n * STATES);
    float* ev = (float*)grab((size_t)n * STATES * sizeof(float));
    if (!from || !ev) { ::free(from); ::free(ev); return false; }
    float cost[STATES] = {}, next[STATES], bend[STATES];
    for (int q = 0; q < STATES; q++) bend[q] = expf((q - BAND) * FINE);
    Bend curve(mach, tau);
    float e[STATES];
    uint8_t row[BINS];
    for (int c = 0; c < n; c++) {
      float base = hz * (1 / DF) * curve((a + c) * COL_S - f.tc), pull = c ? keep : 0.02f;
      memcpy(row, w_ + (size_t)(a + c) * BINS, BINS);
      memset(e, 0, sizeof e);
      for (int h = 0; h < Pass::HARM; h++) {
        if (wt[h] <= 0) continue;
        float at = base * (h + 1), k = wt[h] * (1 / ONE);
        for (int q = 0; q < STATES; q++) e[q] += k * (value(row, at * bend[q]) - ONE);
      }
      memcpy(ev + c * STATES, e, sizeof e);
      int8_t* way = from + c * STATES;
      for (int q = 0; q < STATES; q++) {
        float top = -1e9f;
        int tq = 0;
        for (int o = std::max(-2, -q), end = std::min(2, STATES - 1 - q); o <= end; o++) {
          float v = cost[q + o] - 0.55f * abs(o);
          if (v > top) top = v, tq = o;
        }
        next[q] = top + e[q] - pull * abs(q - BAND);
        way[q] = tq;
      }
      memcpy(cost, next, sizeof cost);
    }
    int q = 0;
    for (int i = 1; i < STATES; i++) if (cost[i] > cost[q]) q = i;
    // knots of about a second or more, each with the middle of the peak and how well it is known
    int per = std::max(4, (n + Pass::KNOTS - 1) / Pass::KNOTS), on = 0, all = 0;
    p.n = 0;
    float sw = 0, sy = 0, st = 0, se = 0;
    for (int c = n - 1; c >= 0; c--) {
      const float* e = ev + c * STATES;
      float m = 0, y = 0, off = 0;
      for (int i = std::max(0, q - 4); i <= std::min(STATES - 1, q + 4); i++) {
        float v = expf(std::min(e[i], 12.0f)) - 1;
        if (v > 0) m += v, y += v * (i - BAND);
      }
      for (int i = 0; i < STATES; i += 7) off += e[i];
      off /= (STATES + 6) / 7;
      float k = std::max(0.0f, e[q]);
      if (m > 0) sw += k, sy += k * y / m, st += k * c;
      se += k;
      all++;
      if (e[q] > off + 0.35f) on++;
      if (c % per == 0) {
        float hold = se / per;
        if (sw > 0 && p.n < Pass::KNOTS && hold > 0.12f) {
          float t = (a + st / sw) * COL_S - f.tc;
          Knot& o = p.k[p.n++];
          o.t = t;
          o.y = f.lf + sCurve(t, mach, tau) + sy / sw * FINE;
          // one column pins a tone to about half a bin; the overtones do it better by their number, columns overlap by three quarters
          float s = 0.75f / (hz * sqrtf(sharp / heard) * sqrtf(1 + 1.2f * se));
          o.s = sqrtf(s * s + KNOT_FLOOR * KNOT_FLOOR);
        }
        sw = sy = st = se = 0;
      }
      q += from[c * STATES + q];
    }
    ::free(from);
    ::free(ev);
    std::reverse(p.k, p.k + p.n);
    p.cover = (float)on / all;
    p.power = along(f, wt);
    p.tc = f.tc;
    p.mach = mach;
    p.tau = tau;
    p.hz = hz;
    return p.n >= 8;
  }

  // Knots that sit on something else (a car, a hum) go, and count against the pass.
  bool clean(Pass& p) {
    float v[5] = {0, logf(p.mach), logf(p.tau), logf(p.hz), p.drift / DRIFT}, e[Pass::KNOTS], o[Pass::KNOTS];
    for (int i = 0; i < p.n; i++) o[i] = e[i] = fabsf(p.k[i].y - Curve::model(v, p.k[i].t));
    std::nth_element(o, o + p.n / 2, o + p.n);
    float most = std::max(5 * o[p.n / 2], 0.004f);
    int n = 0;
    for (int i = 0; i < p.n; i++) if (e[i] <= most) p.k[n++] = p.k[i];
    if (n == p.n) return true;
    p.cover *= (float)n / p.n;
    p.n = n;
    return n >= 8 && fit(p);
  }

  // Least squares: the straight pass that fits the knots best, and how sure each number is.
  bool fit(Pass& p) {
    float v[5] = {0, logf(p.mach), logf(p.tau), logf(p.hz), 0}, lambda = 0.01f, last = Curve::miss(p, v);
    float A[5][5], b[5], keepA[5][5];
    for (int it = 0; it < 25; it++) {
      Curve::normal(p, v, A, b);
      memcpy(keepA, A, sizeof A);
      for (int i = 0; i < 5; i++) A[i][i] *= 1 + lambda;
      if (isnan(solveSmall<5>(A, b))) return false;
      float t[5];
      for (int i = 0; i < 5; i++) t[i] = v[i] + clampf(b[i], -0.5f, 0.5f) * (i ? 1 : 4);
      t[1] = clampf(t[1], logf(0.02f), logf(0.6f));
      t[2] = clampf(t[2], 0, logf(TAU_MAX * 1.6f));
      float now = Curve::miss(p, t);
      if (now < last) {
        bool done = last - now < 0.01f;
        memcpy(v, t, sizeof v);
        last = now;
        lambda *= 0.3f;
        if (done) break;
      } else if ((lambda *= 6) > 1e5f) break;
    }
    Curve::normal(p, v, A, b);
    float C[5];
    for (int i = 0; i < 3; i++) {
      float M[5][5];
      memcpy(M, A, sizeof M);
      for (float& x : C) x = 0;
      C[i] = 1;
      if (isnan(solveSmall<5>(M, C))) return false;
      (i == 0 ? p.sTc : i == 1 ? p.sMach : p.sTau) = sqrtf(std::max(C[i], 0.0f));
    }
    // against a tone that only drifts
    float s0 = 0, s1 = 0, s2 = 0, y0 = 0, y1 = 0, line = 0, ss = 0;
    for (int i = 0; i < p.n; i++) {
      float w = 1 / (p.k[i].s * p.k[i].s), y = p.k[i].y - v[3];
      s0 += w; s1 += w * p.k[i].t; s2 += w * p.k[i].t * p.k[i].t; y0 += w * y; y1 += w * y * p.k[i].t;
    }
    float dd = s0 * s2 - s1 * s1, sl = dd > 0 ? (s0 * y1 - s1 * y0) / dd : 0, a0 = (y0 - sl * s1) / s0;
    for (int i = 0; i < p.n; i++) {
      float r = p.k[i].y - v[3] - a0 - sl * p.k[i].t, e = p.k[i].y - Curve::model(v, p.k[i].t);
      line += Curve::huber(r / p.k[i].s);
      ss += e * e;
    }
    p.bend = line - last;
    p.rms = sqrtf(ss / p.n);
    p.tc += v[0];
    for (int i = 0; i < p.n; i++) p.k[i].t -= v[0];
    p.mach = expf(v[1]);
    p.tau = expf(v[2]);
    p.drift = v[4] * DRIFT;
    p.hz = expf(v[3] + v[0] * p.drift / 60);
    p.from = p.k[0].t;
    p.to = p.k[p.n - 1].t;
    return true;
  }
  void judge(Pass& p) {
    float v = p.speed(), d = p.far();
    // fitted to made-up passes and to 40 made-up hours of streets, voices, music and engines without one (tools/flyover_test.cpp)
    float o = -42.75f + 0.12f * logf(p.power) + 8.14f * p.cover - 4.38f * logf(std::max(p.rms, 0.0004f)) + 0.81f * logf(p.tau) + 0.163f * std::min(p.n, 40);
    p.sure = (uint8_t)(100 * clampf(1 / (1 + expf(-o)), 0, 0.98f));
    p.kind = v < 36 || (d < 150 && v < 55) ? Pass::NOT_PLANE : Pass::PLANE;
  }
  void finish() {
    int n = 0;
    for (int i = 0; i < found; i++) if (pass[i].sure >= 15) pass[n] = pass[i], pass[n++].tc += src_.t0;
    found = n;
    std::sort(pass, pass + found, [](const Pass& a, const Pass& b) { return a.tc < b.tc; });
  }
};

// ---------------------------------------------------------------- where on Earth
// A flat map around one point: x east, y north, in metres. Right to a few parts in 10000 out to 150 km.
struct Map {
  double lat = 0, lon = 0;
  void at(double la, double lo) {
    lat = la; lon = lo;
    sp_ = sin(la * D); cp_ = cos(la * D); sl_ = sin(lo * D); cl_ = cos(lo * D);
    world(la, lo, o_);
  }
  void to(double la, double lo, float& x, float& y) const {
    double p[3];
    world(la, lo, p);
    for (int i = 0; i < 3; i++) p[i] -= o_[i];
    x = (float)(-sl_ * p[0] + cl_ * p[1]);
    y = (float)(-sp_ * cl_ * p[0] - sp_ * sl_ * p[1] + cp_ * p[2]);
  }
  void from(float x, float y, double& la, double& lo) const {
    la = lat; lo = lon;
    for (int i = 0; i < 4; i++) {
      float u, v;
      to(la, lo, u, v);
      la += (y - v) / 111132.0;
      lo += (x - u) / (111320.0 * std::max(0.02, cos(la * D)));
    }
  }
 private:
  static constexpr double D = 0.017453292519943295;
  double sp_ = 0, cp_ = 1, sl_ = 0, cl_ = 1, o_[3] = {};
  static void world(double la, double lo, double* p) {
    double s = sin(la * D), c = cos(la * D), n = 6378137.0 / sqrt(1 - 0.00669437999014 * s * s);
    p[0] = n * c * cos(lo * D); p[1] = n * c * sin(lo * D); p[2] = n * (1 - 0.00669437999014) * s;
  }
};

// Planes report their height above a smooth model of the Earth, maps count from the sea. The gap, good to about 10 m where most
// people of North America and Europe live, 0 elsewhere.
inline float seaGap(double lat, double lon) {
  if (lat > 24 && lat < 50 && lon > -125 && lon < -66) return lon < -115 ? -30 : lon < -100 ? -18 : -29;
  if (lat > 36 && lat < 60 && lon > -11 && lon < 30) return 47;
  return 0;
}

// ---------------------------------------------------------------- writing to and reading from bytes
struct Pack {
  uint8_t* p;
  size_t cap, n = 0;
  bool put(const void* s, size_t k) { if (n + k <= cap && p) memcpy(p + n, s, k); return (n += k) <= cap; }
  template <class T> void add(const T& v) { put(&v, sizeof v); }
};
struct Unpack {
  const uint8_t* p;
  size_t left;
  bool bad = false;
  void get(void* d, size_t k) { if (k > left) { bad = true; memset(d, 0, k); return; } memcpy(d, p, k); p += k; left -= k; }
  template <class T> T get() { T v; get(&v, sizeof v); return v; }
};

// ---------------------------------------------------------------- what the flight service said
struct Fix { float t; int32_t lat, lon; int16_t h, ve, vn, vz; };  // seconds, 1e-7 degrees, half metres above the sea, 1/50 m/s
// The number of fixes of a plane goes into a block together with how good they are: bits 0 to 5 the number, 6 and 7 Plane::high, 8 to 14 Plane::off
struct Count {
  int n, high, off;
  explicit Count(int v) : n(v & 63), high(v >> 6 & 3), off(v >> 8 & 127) {}
  static int of(int n, int high, int off) { return n | high << 6 | off << 8; }
};
class Tracks {
 public:
  static constexpr int PLANES = 200, FIXES = 60;  // five minutes at one answer every 5 s, 250 KB
  struct Plane {
    uint32_t hex;
    char flight[9], type[5];
    uint8_t first, n;
    bool fresh;    // its newest fix still waits for the answer's own clock
    bool baro;     // the newest height is by air pressure only
    uint8_t high;  // 0 = true heights, 1 = by air pressure, set right by its neighbours, 2 = by air pressure alone
    uint8_t off;   // how far its positions may be off, one sigma in 10 m. 0 = as good as usual
    uint8_t hold;  // so many answers until better ones are believed: the old fixes are still in here
    const Fix& at(const Fix* all, int i) const { return all[(first + i) % FIXES]; }
  };
  Plane* plane = nullptr;
  int planes = 0;
  double t0 = 0;          // Fix::t counts from here
  int got = 0;            // planes in the last answer
  float clockGap = 0;     // our clock minus the service's, seconds, travel time included

  bool begin() {
    planes = got = 0;
    t0 = 0;
    gap_ = gapN_ = last_ = 0;
    depth_ = len_ = 0;
    str_ = esc_ = false;
    return take(plane, PLANES) && take(fix_, (size_t)PLANES * FIXES);
  }
  void end() { drop(plane); drop(fix_); planes = 0; }
  const Fix* fixes(int p) const { return fix_ + (size_t)p * FIXES; }

  // One position by hand. time in the sound's clock, height in m above the sea, speed in m/s, course in degrees.
  void add(uint32_t hex, const char* flight, const char* type, double time, double lat, double lon, float h, float speed, float course, float climb) {
    if (t0 == 0) t0 = floor(time) - 3600;
    Plane* p = find(hex);
    if (!p) return;
    copy(p->flight, flight, 9);
    copy(p->type, type, 5);
    float t = (float)(time - t0);
    last_ = std::max(last_, t);
    if (p->n && t < p->at(fixes((int)(p - plane)), p->n - 1).t + 0.4f) return;
    put(*p, t, lat, lon, h, speed, course, climb);
  }

  // The answer of adsb.lol or adsb.fi as it comes in, in pieces of any size. open() first, close() after the last piece.
  void open() { depth_ = len_ = 0; str_ = esc_ = false; got = 0; now_ = 0; }
  void feed(const char* s, int n) {
    for (int i = 0; i < n; i++) {
      char c = s[i];
      if (depth_ >= 1 && len_ < (int)sizeof buf_ - 1) buf_[len_++] = c;
      if (str_) {
        if (esc_) esc_ = false;
        else if (c == '\\') esc_ = true;
        else if (c == '"') str_ = false;
        continue;
      }
      if (c == '"') str_ = true;
      else if (c == '{' || c == '[') {
        if (c == '{' && depth_ == 2) len_ = 0;   // {"ac":[ {
        depth_++;
      } else if (c == '}' || c == ']') {
        depth_--;
        buf_[len_] = 0;
        if (c == '}' && depth_ == 2) one();
        else if (depth_ == 0) { double v; if (num("\"now\":", v)) now_ = v > 1e11 ? v / 1000 : v; }
        if (depth_ <= 2) len_ = 0;
      }
    }
  }
  // now = our clock when the answer came. False when nothing useful was in it.
  bool close(double now) {
    double base = now_ > 1e9 && fabs(now_ - now) < 60 ? now_ : now - 0.3;
    clockGap = (float)(now - base);
    for (int i = 0; i < planes; i++) {
      Plane& p = plane[i];
      if (!p.fresh) continue;
      p.fresh = false;
      Fix& f = fix_[(size_t)i * FIXES + (p.first + p.n - 1) % FIXES];
      if (t0 == 0) t0 = floor(base) - 3600;
      f.t = (float)(base - t0 + f.t);
      last_ = std::max(last_, f.t);
      if (p.baro) f.h = (int16_t)(f.h + 2 * gap_);
      if (p.n > 1) {   // the same position once more, or an older one
        const Fix& o = p.at(fixes(i), p.n - 2);
        if (f.t < o.t + 0.4f) p.n--;
      }
    }
    return got > 0;
  }
  float seaGapM = 0;        // set it to seaGap(lat, lon) of the area before the first answer
  bool unpack(Unpack& in) {
    Plane* p = find(in.get<uint32_t>());
    if (!p) return false;
    in.get(p->flight, 8);
    in.get(p->type, 4);
    Count k(in.get<int32_t>());
    if (k.n > FIXES) return false;
    in.get(fix_ + (size_t)(p - plane) * FIXES, k.n * sizeof(Fix));
    p->n = in.bad ? 0 : k.n;
    p->high = k.high;
    p->off = k.off;
    return !in.bad;
  }
  // Forgets what is older than a time
  void forget(double before) {
    for (int i = 0; i < planes; i++) {
      Plane& p = plane[i];
      while (p.n && t0 + p.at(fixes(i), 0).t < before) p.first = (p.first + 1) % FIXES, p.n--;
      if (p.n) continue;
      plane[i] = plane[--planes];
      if (i < planes) memcpy(fix_ + (size_t)i * FIXES, fix_ + (size_t)planes * FIXES, FIXES * sizeof(Fix));
      i--;
    }
  }

 private:
  Fix* fix_ = nullptr;
  int depth_ = 0, len_ = 0;
  bool str_ = false, esc_ = false;
  float gap_ = 0, gapN_ = 0;  // true height minus pressure height, from the low planes that tell both, and how many of them
  float last_ = 0;            // the newest fix of all
  static constexpr float ALOFT = 5000;  // m: nobody hears the pitch of those fall
  double now_ = 0;
  char buf_[1400];

  static void copy(char* to, const char* s, int n) { if (s && *s) { int i = 0; for (; i < n - 1 && s[i]; i++) to[i] = s[i]; to[i] = 0; } }
  Plane* find(uint32_t hex, float h = 0) {
    for (int i = 0; i < planes; i++) if (plane[i].hex == hex) return plane + i;
    int at = planes;
    if (planes == PLANES) {  // full, as around any large airport: one that has been silent makes room, and any high one for a low one
      float most = h > ALOFT ? 1030 : 30;
      for (int i = 0; i < PLANES; i++) {
        const Plane& o = plane[i];
        float old = 1e6f;
        if (o.n) { const Fix& f = o.at(fixes(i), o.n - 1); old = (o.fresh ? 0 : last_ - f.t) + (f.h > 2 * ALOFT ? 1000 : 0); }
        if (old > most) most = old, at = i;
      }
      if (at == PLANES) return nullptr;
    } else planes++;
    Plane& p = plane[at];
    p = Plane();
    p.hex = hex;
    return &p;
  }
  void put(Plane& p, float t, double lat, double lon, float h, float speed, float course, float climb) {
    float a = course * 0.017453293f;
    if (p.n == FIXES) p.first = (p.first + 1) % FIXES, p.n--;
    Fix& f = fix_[(size_t)(&p - plane) * FIXES + (p.first + p.n++) % FIXES];
    f = {t, (int32_t)lround(lat * 1e7), (int32_t)lround(lon * 1e7), (int16_t)clampf(h * 2, -2000, 32000), (int16_t)clampf(sinf(a) * speed * 50, -32000, 32000), (int16_t)clampf(cosf(a) * speed * 50, -32000, 32000), (int16_t)clampf(climb * 50, -32000, 32000)};
  }
  bool num(const char* key, double& v) const {
    const char* s = strstr(buf_, key);
    if (!s) return false;
    s += strlen(key);
    while (*s == ' ') s++;
    if (*s != '-' && (*s < '0' || *s > '9')) return false;
    bool minus = *s == '-';
    if (minus) s++;
    double w = 0, f = 1;
    for (; *s >= '0' && *s <= '9'; s++) w = w * 10 + (*s - '0');
    if (*s == '.') for (s++; *s >= '0' && *s <= '9'; s++) w += (*s - '0') * (f *= 0.1);
    v = minus ? -w : w;
    return true;
  }
  void text(const char* key, char* out, int n) const {
    const char* s = strstr(buf_, key);
    if (!s) return;
    s += strlen(key);
    while (*s == ' ') s++;
    if (*s++ != '"') return;
    int i = 0;
    for (; *s && *s != '"' && i < n - 1; s++) if (*s > ' ') out[i++] = *s;
    out[i] = 0;
  }
  void one() {
    double lat, lon, gs, trk = 0, seen = 0, geom = 0, baro = 0, rate = 0;
    char hex[10] = "";
    text("\"hex\":", hex, sizeof hex);
    got++;
    if (!hex[0] || !num("\"lat\":", lat) || !num("\"lon\":", lon) || !num("\"gs\":", gs)) return;
    bool g = num("\"alt_geom\":", geom), b = num("\"alt_baro\":", baro);  // on the ground it says "ground": no number, no fix
    if (!b) return;
    num("\"track\":", trk);
    num("\"seen_pos\":", seen);
    if (!num("\"geom_rate\":", rate)) num("\"baro_rate\":", rate);
    if (seen > 20) return;
    float up = (float)baro * 0.3048f;
    if (g && up < 3000) {  // warm or cold air bends pressure heights more the higher they are: the lowest planes know best
      float d = (float)(geom - baro) * 0.3048f - seaGapM, w = 1 / (1 + up * up * 1e-6f);
      gapN_ = std::min(gapN_ + w, 40.0f);
      gap_ += (d - gap_) * w / gapN_;
    }
    // Not every position comes from the plane's own satellite receiver: some are worked out from the ground (mlat, tisb), some receivers say they are poor
    char kind[5] = "";
    double nac = -1;
    text("\"type\":", kind, sizeof kind);
    num("\"nac_p\":", nac);
    if (nac >= 0 && nac < 6) return;
    uint8_t off = !strcmp(kind, "mlat") ? 15 : !strcmp(kind, "tisb") ? 20 : nac >= 9 ? 0 : nac == 7 ? 9 : nac == 6 ? 28 : 4, high = g ? 0 : gapN_ > 2 ? 1 : 2;
    Plane* p = find((uint32_t)strtoul(hex[0] == '~' ? hex + 1 : hex, nullptr, 16), up);
    if (!p || p->fresh) return;
    if (!p->hold || high > p->high || off > p->off) {
      p->high = p->hold ? std::max(p->high, high) : high;
      p->off = p->hold ? std::max(p->off, off) : off;
      p->hold = 12;
    } else p->hold--;
    text("\"flight\":", p->flight, sizeof p->flight);
    text("\"t\":", p->type, sizeof p->type);
    p->baro = !g;
    p->fresh = true;
    put(*p, -(float)seen, lat, lon, g ? (float)geom * 0.3048f - seaGapM : (float)baro * 0.3048f, (float)gs * 0.514444f, (float)trk, (float)rate * 0.00508f);
  }
};

// ---------------------------------------------------------------- a small case for the road
// How far off a plane's speed may be and still be the one
inline float speedSlack(const Pass& p) { return clampf(4.5f * p.sMach + 0.09f, 0.1f, 0.5f); }

// One pass with the planes that could have made it. Keep these, one for each pass: they are all the solver needs, now or an hour
// later, here or on the phone. Usually 5 to 40 KB. Same bytes on the device, a PC and in the browser.
// Returns the size. Larger than cap means: it did not fit, nothing useful was written. cap 0 just measures.
inline size_t packLook(uint8_t* out, size_t cap, const Pass& p, const Tracks& t) {
  Pack o{out, cap};
  o.add(p.tc);
  const float v[] = {p.hz, p.mach, p.tau, p.drift, p.sTc, p.sMach, p.sTau, p.from, p.to, p.rms};
  o.add(v);
  o.add((int16_t)p.n);
  o.add((uint8_t)p.kind);
  o.add(p.sure);
  o.put(p.k, p.n * sizeof(Knot));
  size_t at = o.n;
  int16_t planes = 0;
  o.add(planes);
  float slack = speedSlack(p), late = p.far() / 340 + 12, a = p.speed();
  for (int i = 0; i < t.planes; i++) {
    const Tracks::Plane& q = t.plane[i];
    int first = -1, last = -1;
    float sum = 0;
    for (int k = 0; k < q.n; k++) {
      const Fix& f = q.at(t.fixes(i), k);
      double s = t.t0 + f.t - p.tc;
      if (s < std::max(-110.0f, p.from) - late) continue;
      if (first < 0) first = k;
      last = k;
      sum += sqrtf((float)f.ve * f.ve + (float)f.vn * f.vn) / 50;
      if (s > std::min(100.0f, p.to) + 6) break;
    }
    int n = last - first + 1;
    if (first < 0 || n < 2 || fabsf(logf(std::max(sum / n, 1.0f) / a)) > slack + 0.15f) continue;
    planes++;
    o.add(q.hex);
    o.put(q.flight, 8);
    o.put(q.type, 4);
    o.add((int16_t)Count::of(n, q.high, q.off));
    for (int k = first; k <= last; k++) {
      Fix f = q.at(t.fixes(i), k);
      f.t = (float)(t.t0 + f.t - p.tc);
      o.add(f);
    }
  }
  if (o.n <= cap && out) memcpy(out + at, &planes, 2);
  return o.n;
}

// ---------------------------------------------------------------- the place
struct Area {
  double lat = 0, lon = 0;   // where to look, and how far around it in m
  float radius = 30000;
  float tempC = 15;
  float ground = 0;          // height of the land above the sea in m, when no table is given
  float clock = 0.5f;        // how far our clock and the planes' may be apart, one sigma
  bool rough = false;        // a guess, not something the owner picked: ask for more before believing a place
};
struct Spot {
  double lat = 0, lon = 0;
  float x = 0, y = 0;            // m from the middle of the area
  float weight = 0;              // the chance that this is it, 0 to 1
  float r68 = 0, r95 = 0;        // if it is this one: the circle that holds 68 % and 95 %
  struct Match { uint32_t hex; char flight[9], type[5]; float sure, far; } by[6];  // for each pass: which plane, how sure, and its closest distance
};

class Solver {
 public:
  enum State : uint8_t { NOTHING, UNSURE, TWO, GOOD };  // TWO: one of two places. Only GOOD is worth "you are here"
  static constexpr int LOOKS = 6, SPOTS = 6, POINTS = 200;
  State state = NOTHING;
  Spot spot[SPOTS];
  int spots = 0, looks = 0;
  float unknown = 1;             // the chance that none of the places is right
  float r68 = -1, r95 = -1;      // around spot[0], everything counted. -1: no circle can promise that
  bool outside = false;          // spot[0] lies outside the circle that was asked for
  bool odd = false;              // the newest pass fits no plane from there, though older ones do: moved, or a plane that is on no list
  Map map;

  // fine: 10 m squares and more of them, for the phone. The coarse one uses about 150 KB plus 40 KB a pass, fine 500 KB.
  bool begin(const Area& a, bool fine = false) {
    end();
    a_ = a;
    fine_ = fine;
    c_ = soundSpeed(a.tempC);
    cap_ = fine ? 24000 : 7000;
    map.at(a.lat, a.lon);
    points_ = 0;
    spots = 0;
    state = NOTHING;
    unknown = 1;
    r68 = r95 = -1;
    outside = odd = false;
    reach_ = a.radius + EDGE;
    return take(cell_, cap_);
  }
  void end() {
    drop(cell_);
    for (int i = 0; i < looks; i++) drop(look_[i].path), drop(look_[i].plane);
    looks = n_ = 0;
    stage_ = IDLE;
  }
  // A height of the land that is known (m above the sea). Between the points it is blended.
  void land(double lat, double lon, float h) {
    if (points_ == POINTS) return;
    map.to(lat, lon, pt_[points_][0], pt_[points_][1]);
    pt_[points_++][2] = h;
  }
  float landAt(float x, float y) const {
    if (!points_) return a_.ground;
    float s = 0, w = 0;
    for (int i = 0; i < points_; i++) {
      float dx = x - pt_[i][0], dy = y - pt_[i][1], q = 1 / (dx * dx + dy * dy + 2500);
      q *= q;
      s += q * pt_[i][2];
      w += q;
    }
    return s / w;
  }

  // One pass, as packLook() made it. Not planes and shaky ones are refused.
  bool add(const uint8_t* blob, size_t size) {
    if (looks == LOOKS || !cell_) return false;
    Look& l = look_[looks];
    l = Look();
    Unpack in{blob, size};
    Pass& p = l.p;
    p.tc = in.get<double>();
    float v[10];
    in.get(v, sizeof v);
    p.hz = v[0]; p.mach = v[1]; p.tau = v[2]; p.drift = v[3]; p.sTc = v[4]; p.sMach = v[5]; p.sTau = v[6]; p.from = v[7]; p.to = v[8]; p.rms = v[9];
    p.n = in.get<int16_t>();
    p.kind = (Pass::Kind)in.get<uint8_t>();
    p.sure = in.get<uint8_t>();
    if (in.bad || p.n < 8 || p.n > Pass::KNOTS || p.kind != Pass::PLANE || p.sure < 50) return false;
    in.get(p.k, p.n * sizeof(Knot));
    if (!weigh(l)) return false;
    int n = in.get<int16_t>();
    if (in.bad || n < 0 || n > Tracks::PLANES) return false;
    if (n && !take(l.plane, n)) return false;
    float reach = p.far(c_) / c_;
    l.t0 = p.k[0].t - reach * 2 - 6;
    l.rows = (int)((p.k[p.n - 1].t + 4 - l.t0) / ROW) + 2;
    if (n && !take(l.path, (size_t)n * l.rows)) { drop(l.plane); return false; }
    Fix f[Tracks::FIXES];
    for (int i = 0; i < n; i++) {
      Cand& q = l.plane[l.planes];
      q = Cand();
      q.hex = in.get<uint32_t>();
      in.get(q.flight, 8);
      in.get(q.type, 4);
      Count k(in.get<int16_t>());
      int m = k.n;
      if (in.bad || m < 2 || m > Tracks::FIXES) break;
      static constexpr float UPDOWN[4] = {35, 80, 200, 200};
      q.up = UPDOWN[k.high];
      q.off = 10.0f * k.off;
      in.get(f, m * sizeof(Fix));
      if (ready(l, q, f, m, l.path + (size_t)l.planes * l.rows)) l.planes++;
    }
    looks++;
    return true;
  }

  // begin(), land() and add() as often as needed, then start() and step() until it says true.
  bool start() {
    n_ = at_ = 0;
    w_ = 160;
    stage_ = SEED;
    return looks > 0;
  }
  bool step() {
    switch (stage_) {
      case SEED: if (seed()) stage_ = WEIGH, at_ = 0; return false;
      case WEIGH:
        for (int i = 0; i < 12 && at_ < n_; i++, at_++) cell_[at_].e = weight(cell_[at_].x, cell_[at_].y, nullptr);
        if (at_ == n_ && !split()) stage_ = GROUP;
        return false;
      case GROUP: group(); stage_ = IDLE; return true;
      default: return true;
    }
  }
  float progress() const { return stage_ == IDLE ? 1 : stage_ == SEED ? 0 : clampf(1 - logf(w_ / 8) / logf(40) + 0.2f * at_ / (n_ + 1), 0, 0.99f); }

  // Where it may be, as a picture: w x h bytes over a square-pixelled view, top row = north. x, y = its middle, m = metres to a pixel.
  void heat(uint8_t* out, int w, int h, float x, float y, float m) const {
    memset(out, 0, (size_t)w * h);
    float top = -1e9f;
    for (int i = 0; i < n_; i++) top = std::max(top, cell_[i].e);
    for (int i = 0; i < n_; i++) {
      float v = 255 * expf((cell_[i].e - top) * 0.35f), cx = (cell_[i].x + 0.5f) * w_, cy = (cell_[i].y + 0.5f) * w_;  // the root of it: faint places stay visible
      int x0 = (int)floorf((cx - w_ / 2 - x) / m + w * 0.5f), x1 = (int)floorf((cx + w_ / 2 - x) / m + w * 0.5f), y0 = (int)floorf((y - cy - w_ / 2) / m + h * 0.5f), y1 = (int)floorf((y - cy + w_ / 2) / m + h * 0.5f);
      for (int b = std::max(0, y0); b <= std::min(h - 1, y1); b++)
        for (int a = std::max(0, x0); a <= std::min(w - 1, x1); a++) out[b * w + a] = std::max(out[b * w + a], (uint8_t)v);
    }
  }

 private:
  enum Stage : uint8_t { IDLE, SEED, WEIGH, GROUP } stage_ = IDLE;
  static constexpr float ROW = 2;           // seconds between two rows of a plane's path
  static constexpr float SWING = 0.02f;     // wind and air temperature stretch the shift by this much
  static constexpr float EDGE = 12000, BEYOND = 0.1f;  // m past the circle where we may be too, and how likely that is
  static constexpr float LOST = 1e-4f, HEARD = 8e-4f, SPREAD = 0.6f;  // passes a second: of planes no service shows, of planes at all; and how thin they lie over speed and length
  struct Row { float x, y, z, vx, vy, vz; };
  struct Cand {
    uint32_t hex;
    char flight[9], type[5];
    float x, y, h, ux, uy, v, side0, side1, along;  // where it was at the closest moment, its course, and how far off to the side and along we may be
    float up, off;           // how far its height and its positions may be off, in m
  };
  struct Look { Pass p; Cand* plane = nullptr; Row* path = nullptr; int planes = 0, rows = 0; float t0 = 0, none = 0, away = 0; };
  struct Cell { int16_t x, y; float e; };
  Area a_;
  bool fine_ = false;
  float c_ = 340, w_ = 160, reach_ = 0, pt_[POINTS][3];
  float top_ = 0;                // the best square's e. Everything is counted next to it: the numbers are far too large for an exp()
  int points_ = 0, cap_ = 0, n_ = 0, at_ = 0;
  Cell* cell_ = nullptr;
  Look look_[LOOKS];

  // The yardstick: what this pass is worth when no plane on the list made it.
  bool weigh(Look& l) {
    Pass& p = l.p;
    float s = 0;
    for (int i = 0; i < p.n; i++) s += p.k[i].s * p.k[i].s;
    float up = std::max(1.0f, p.rms / sqrtf(s / p.n)) * NOISE;
    for (int i = 0; i < p.n; i++) p.k[i].s *= up;
    float v[5] = {0, logf(p.mach), logf(p.tau), logf(p.hz), p.drift / DRIFT}, A[5][5], b[5];
    Curve::normal(p, v, A, b);
    float det = solveSmall<5>(A, b);
    if (isnan(det)) return false;
    float sure = clampf(p.sure / 100.0f, 0.05f, p.road() ? 0.5f : 0.98f), wrong = HEARD * (1 - sure) / sure;
    l.away = logf((HEARD + wrong) / (LOST + wrong));  // far from here no plane of the list can have made it, and that is no surprise
    l.none = -0.5f * Curve::miss(p, v) - 0.5f * det + 1.5f * 1.837877f + logf(SPREAD * (LOST + wrong));
    return true;
  }
  static constexpr float NOISE = 1.4f;  // neighbouring knots err together (an engine wanders), so each counts for less. Set by trial.

  // Turns the fixes of one plane into a smooth path around the pass. False when it can't be the one.
  bool ready(Look& l, Cand& q, const Fix* f, int m, Row* path) {
    const Pass& p = l.p;
    float at[3][Tracks::FIXES], go[3][Tracks::FIXES];
    for (int i = 0; i < m; i++) {
      map.to(f[i].lat * 1e-7, f[i].lon * 1e-7, at[0][i], at[1][i]);
      at[2][i] = f[i].h / 2.0f;
      go[0][i] = f[i].ve / 50.0f; go[1][i] = f[i].vn / 50.0f; go[2][i] = f[i].vz / 50.0f;
    }
    smooth(f, m, at[0], go[0], at[1], go[1], 30 + q.off, 0.8f, 0.4f);
    smooth(f, m, at[2], go[2], nullptr, nullptr, 8, 0.6f, 0.1f);
    int k = 0;
    for (int r = 0; r < l.rows; r++) {
      float t = l.t0 + r * ROW;
      while (k < m - 2 && f[k + 1].t < t) k++;
      const Fix &a = f[k], &b = f[k + 1];
      float d = std::max(b.t - a.t, 0.1f), s = (t - a.t) / d, o[6];
      for (int i = 0; i < 3; i++) {
        float A = at[i][k], B = at[i][k + 1], va = go[i][k], vb = go[i][k + 1];
        if (s <= 0) o[i] = A + va * (t - a.t), o[i + 3] = va;
        else if (s >= 1) o[i] = B + vb * (t - b.t), o[i + 3] = vb;
        else {
          float D = B - A, e = va * d - D, g = D - vb * d;
          o[i] = A + D * s + s * (1 - s) * (e * (1 - s) + g * s);
          o[i + 3] = (D + (1 - 2 * s) * (e * (1 - s) + g * s) + s * (1 - s) * (g - e)) / d;
        }
      }
      path[r] = {o[0], o[1], o[2], o[3], o[4], o[5]};
    }
    float far = p.far(c_), t = -far / c_, out;
    // nothing known near the closest moment? Then it is only a guess where it was
    float gap = 1e9f;
    for (int i = 0; i < m; i++) gap = std::min(gap, fabsf(f[i].t - t));
    if (gap > 25) return false;
    Row a = where(l, path, t), b = where(l, path, t + 4);
    q.v = sqrtf(a.vx * a.vx + a.vy * a.vy);
    if (q.v < 15) return false;
    float off = fabsf(logf(q.v / p.speed(c_)));
    if (off > speedSlack(p)) return false;
    q.x = a.x; q.y = a.y;
    if (a.x * a.x + a.y * a.y > (reach_ + far * 1.5f) * (reach_ + far * 1.5f)) return false;
    q.h = a.z - landAt(a.x, a.y);
    q.ux = a.vx / q.v; q.uy = a.vy / q.v;
    float sd = std::min(0.45f, 3.5f * sqrtf(p.sTau * p.sTau * 2 + 0.03f * 0.03f)), lo = far * (1 - sd) * std::min(1.0f, q.v / p.speed(c_)), hi = far * (1 + sd) * std::max(1.0f, q.v / p.speed(c_)), h = std::max(q.h, 20.0f);
    if (h - 4 * q.up > hi) return false;
    float turn = fabsf(q.ux * b.vy - q.uy * b.vx) / q.v / 4;
    q.side0 = std::max(sqrtf(std::max(lo * lo - (h + 3 * q.up) * (h + 3 * q.up), 0.0f)) - 2.5f * q.off, 0.0f);
    q.side1 = sqrtf(std::max(hi * hi - std::max(h - 3 * q.up, 0.0f) * std::max(h - 3 * q.up, 0.0f), 0.0f)) + 20 + 2.5f * q.off;
    out = 3.5f * sqrtf(p.sTc * p.sTc * 2 + a_.clock * a_.clock) + far * 0.02f / c_ * 2;
    q.along = out * q.v + 2 * turn * far + 2.5f * q.off;
    return true;
  }
  // Positions come rounded and up to half a second late, so the raw line between two of them bends far too much. Their speeds are good.
  // This makes the most likely smooth flight of both (a Kalman smoother; two axes share the sums).
  static void smooth(const Fix* f, int m, float* x, float* u, float* y, float* w, float errX, float errV, float push) {
    struct P { float a, b, c; } now = {errX * errX, 0, errV * errV}, kept[Tracks::FIXES], next[Tracks::FIXES];
    float fx[2][Tracks::FIXES], fv[2][Tracks::FIXES], *X[2] = {x, y}, *V[2] = {u, w};
    int axes = y ? 2 : 1;
    kept[0] = now;
    for (int k = 0; k < axes; k++) fx[k][0] = X[k][0], fv[k][0] = V[k][0];
    for (int i = 1; i < m; i++) {
      float d = std::max(f[i].t - f[i - 1].t, 0.01f);
      P p = {now.a + 2 * d * now.b + d * d * now.c + push * d * d * d / 3, now.b + d * now.c + push * d * d / 2, now.c + push * d};
      next[i] = p;
      float sa = p.a + errX * errX, sc = p.c + errV * errV, det = sa * sc - p.b * p.b;
      float k00 = (p.a * sc - p.b * p.b) / det, k01 = (p.b * sa - p.a * p.b) / det, k10 = (p.b * sc - p.c * p.b) / det, k11 = (p.c * sa - p.b * p.b) / det;
      for (int k = 0; k < axes; k++) {
        float ex = X[k][i] - (fx[k][i - 1] + d * fv[k][i - 1]), ev = V[k][i] - fv[k][i - 1];
        fx[k][i] = X[k][i] - ex + k00 * ex + k01 * ev;
        fv[k][i] = V[k][i] - ev + k10 * ex + k11 * ev;
      }
      now = kept[i] = {p.a - k00 * p.a - k01 * p.b, p.b - k00 * p.b - k01 * p.c, p.c - k10 * p.b - k11 * p.c};
    }
    for (int k = 0; k < axes; k++) X[k][m - 1] = fx[k][m - 1], V[k][m - 1] = fv[k][m - 1];
    for (int i = m - 1; i--;) {
      float d = std::max(f[i + 1].t - f[i].t, 0.01f);
      const P &a = kept[i], &p = next[i + 1];
      float det = p.a * p.c - p.b * p.b, q0 = a.a + d * a.b, q1 = a.b + d * a.c;  // kept * F'
      float g00 = (q0 * p.c - a.b * p.b) / det, g01 = (a.b * p.a - q0 * p.b) / det, g10 = (q1 * p.c - a.c * p.b) / det, g11 = (a.c * p.a - q1 * p.b) / det;
      for (int k = 0; k < axes; k++) {
        float ex = X[k][i + 1] - (fx[k][i] + d * fv[k][i]), ev = V[k][i + 1] - fv[k][i];
        X[k][i] = fx[k][i] + g00 * ex + g01 * ev;
        V[k][i] = fv[k][i] + g10 * ex + g11 * ev;
      }
    }
  }
  static Row where(const Look& l, const Row* path, float t) {
    float s = (t - l.t0) / ROW;
    int i = (int)clampf(s, 0, l.rows - 2);
    s -= i;
    const Row &a = path[i], &b = path[i + 1];
    float k = s * (1 - s) * ROW / 2;
    return {a.x + (b.x - a.x) * s + (a.vx - b.vx) * k, a.y + (b.y - a.y) * s + (a.vy - b.vy) * k, a.z + (b.z - a.z) * s, a.vx + (b.vx - a.vx) * s, a.vy + (b.vy - a.vy) * s, a.vz + (b.vz - a.vz) * s};
  }

  // Every plane that fits the pass has two strips of land it could have been heard from, one on each side. Those are the first squares.
  bool seed() {
    n_ = 0;
    for (int i = 0; i < looks; i++)
      for (int j = 0; j < look_[i].planes; j++) {
        const Cand& q = look_[i].plane[j];
        float s = w_ * 0.7f;
        for (int side = -1; side <= 1; side += 2)
          for (float a = -q.along; a <= q.along + s; a += s)
            for (float b = q.side0; b <= q.side1 + s; b += s) {
              float x = q.x + q.ux * a - q.uy * b * side, y = q.y + q.uy * a + q.ux * b * side;
              if (x * x + y * y > reach_ * reach_) continue;
              if (n_ == cap_) { tidy(); if (n_ > cap_ * 3 / 4) { w_ *= 2; return false; } }
              cell_[n_++] = {(int16_t)floorf(x / w_), (int16_t)floorf(y / w_), 0};
            }
      }
    tidy();
    return true;
  }
  static bool before(const Cell& a, const Cell& b) { return a.y != b.y ? a.y < b.y : a.x < b.x; }
  void tidy() {
    std::sort(cell_, cell_ + n_, before);
    n_ = (int)(std::unique(cell_, cell_ + n_, [](const Cell& a, const Cell& b) { return a.x == b.x && a.y == b.y; }) - cell_);
  }

  // The gain in ln odds for one square against "no plane on the list"
  float weight(int cx, int cy, Spot* tell) const {
    float x = (cx + 0.5f) * w_, y = (cy + 0.5f) * w_, z = landAt(x, y) + 1.5f, e = 0;
    for (int i = 0; i < looks; i++) {
      const Look& l = look_[i];
      float sum = 1, best = 0;
      int who = -1;
      for (int j = 0; j < l.planes; j++) {
        const Cand& q = l.plane[j];
        float dx = x - q.x, dy = y - q.y, a = dx * q.ux + dy * q.uy, b = fabsf(dy * q.ux - dx * q.uy), r = 0.71f * w_;
        if (fabsf(a) > q.along + r || b < q.side0 - r || b > q.side1 + r) continue;
        float far = sqrtf(b * b + q.h * q.h), o = expf(std::min(fits(l, q, l.path + (size_t)j * l.rows, x, y, z) - l.none, 60.0f)) * (0.9f * expf(-far * far / 2.0e7f) + 0.01f);
        sum += o;
        if (o > best) best = o, who = j;
      }
      if (tell) {
        Spot::Match& m = tell->by[i];
        m = {};
        if (who >= 0) {
          const Cand& q = l.plane[who];
          float dx = x - q.x, dy = y - q.y, b = dy * q.ux - dx * q.uy;
          m.hex = q.hex;
          memcpy(m.flight, q.flight, 9);
          memcpy(m.type, q.type, 5);
          m.sure = best / sum;
          m.far = sqrtf(b * b + q.h * q.h);
        }
      }
      e += logf(sum);
    }
    return e;
  }

  // ln of how well the pitch that was heard fits this plane from this square, with everything unknown averaged out: the true pitch,
  // the engine's drift, the clocks, wind, the plane's height and where in the square we are.
  float fits(const Look& l, const Cand& c, const Row* path, float x, float y, float z) const {
    constexpr int M = 6;
    const Pass& p = l.p;
    float A[M][M] = {}, g[M] = {}, m[M] = {}, sw = 0, sr = 0, srr = 0, d = p.far(c_), blur = hypotf(w_ * 0.2887f + 2, c.off), base = logf(p.hz);
    for (int i = 0; i < p.n; i++) {
      float t = p.k[i].t, te = t - d / c_, rx = 0, ry = 0, rz = 0;
      Row a{};
      for (int k = 0; k < 3; k++) {
        a = where(l, path, te);
        rx = a.x - x; ry = a.y - y; rz = a.z - z;
        d = sqrtf(rx * rx + ry * ry + rz * rz);
        te = t - d / c_;
      }
      float ux = rx / d, uy = ry / d, uz = rz / d, vr = a.vx * ux + a.vy * uy + a.vz * uz, q = 1 / (c_ + vr), v2 = a.vx * a.vx + a.vy * a.vy + a.vz * a.vz;
      float G = -fastLog(1 + vr / c_), gt = -q * (v2 - vr * vr) / d, back = gt * q;
      float h[M] = {DRIFT / 60 * t, gt * c_ * q * a_.clock, G * SWING, (q * (a.vx - vr * ux) / d + back * ux) * blur, (q * (a.vy - vr * uy) / d + back * uy) * blur, (q * (a.vz - vr * uz) / d + back * uz) * c.up};
      float r = p.k[i].y - base - G, w = 1 / (p.k[i].s * p.k[i].s);
      sw += w; sr += w * r; srr += w * r * r;
      for (int j = 0; j < M; j++) {
        float o = w * h[j];
        m[j] += o;
        g[j] += o * r;
        for (int k = 0; k <= j; k++) A[j][k] += o * h[k];
      }
    }
    for (int j = 0; j < M; j++) {
      g[j] -= m[j] * sr / sw;
      for (int k = 0; k <= j; k++) A[k][j] = A[j][k] -= m[j] * m[k] / sw;
    }
    for (int j = 0; j < M; j++) A[j][j] += 1;
    float b[M];
    memcpy(b, g, sizeof b);
    float det = solveSmall<M>(A, b), chi = srr - sr * sr / sw;
    if (isnan(det)) return -1e9f;
    for (int j = 0; j < M; j++) chi -= g[j] * b[j];
    return -0.5f * (chi + det + fastLog(sw));
  }

  // The chance of a square against "nobody knows", in units of e to the top_
  double mass(const Cell& c) const {
    float x = (c.x + 0.5f) * w_, y = (c.y + 0.5f) * w_, in = a_.radius * a_.radius;
    double share = x * x + y * y < in ? (1 - BEYOND) / in : BEYOND / (reach_ * reach_ - in);
    return (exp((double)c.e - top_) - exp(-(double)top_)) * w_ * w_ / 3.14159265 * share;
  }
  void findTop() { top_ = 0; for (int i = 0; i < n_; i++) top_ = std::max(top_, cell_[i].e); }
  // Keeps the squares that matter and cuts them in four. False when they are small enough.
  bool split() {
    std::sort(cell_, cell_ + n_, [](const Cell& a, const Cell& b) { return a.e > b.e; });
    findTop();
    double all = 0, sum = 0;
    for (int i = 0; i < n_; i++) all += mass(cell_[i]);
    int keep = 0;
    double miss = w_ > 60 ? 1e-4 : 1e-3;
    while (keep < n_ && sum < all * (1 - miss)) sum += mass(cell_[keep++]);
    if (keep < n_ && w_ > 60) while (keep < n_ && keep < 200 && cell_[keep].e > 0.5f) keep++;
    bool more = w_ > (fine_ ? 11 : 21) && keep * 4 <= cap_ && keep;
    n_ = keep;
    if (more) {
      for (int i = n_; i--;) {
        Cell c = cell_[i];
        for (int k = 0; k < 4; k++) cell_[i * 4 + k] = {(int16_t)(c.x * 2 + (k & 1)), (int16_t)(c.y * 2 + (k >> 1)), 0};
      }
      n_ *= 4;
      w_ /= 2;
      at_ = 0;
    }
    return more;
  }

  // Squares that touch are one place.
  void group() {
    spots = 0;
    state = NOTHING;
    r68 = r95 = -1;
    unknown = 1;
    outside = odd = false;
    if (!n_) return;
    std::sort(cell_, cell_ + n_, before);
    int16_t* of = (int16_t*)grab(n_ * 2 * sizeof(int16_t));
    float* far = (float*)grab(n_ * sizeof(float));
    if (!of || !far) { ::free(of); ::free(far); return; }
    int16_t* todo = of + n_;
    for (int i = 0; i < n_; i++) of[i] = -1;
    findTop();
    double all = 0, none = 0;
    for (int i = 0; i < looks; i++) none += look_[i].away;
    none = exp(-(double)top_) * (1 + (a_.rough ? 0.3 : 0.1) * exp(none));  // and we may be further off still
    for (int i = 0; i < n_; i++) all += mass(cell_[i]);
    int groups = 0;
    for (int s = 0; s < n_; s++) {
      if (of[s] >= 0) continue;
      int have = 0;
      Spot p;
      double m = 0, mx = 0, my = 0;
      todo[have++] = s;
      of[s] = groups;
      for (int i = 0; i < have; i++) {
        Cell c = cell_[todo[i]];
        double q = mass(c);
        m += q; mx += q * (c.x + 0.5) * w_; my += q * (c.y + 0.5) * w_;
        for (int dy = -2; dy <= 2; dy++) {
          Cell k = {(int16_t)(c.x - 2), (int16_t)(c.y + dy), 0};
          for (int j = (int)(std::lower_bound(cell_, cell_ + n_, k, before) - cell_); j < n_ && cell_[j].y == k.y && cell_[j].x <= c.x + 2; j++)
            if (of[j] < 0) of[j] = groups, todo[have++] = j;
        }
      }
      p.weight = (float)(m / (all + none));
      p.x = (float)(mx / m); p.y = (float)(my / m);
      p.r68 = (float)groups;  // for a moment: which group it is
      groups++;
      int i = spots < SPOTS ? spots++ : p.weight > spot[SPOTS - 1].weight ? SPOTS - 1 : -1;
      if (i < 0) continue;
      for (; i && spot[i - 1].weight < p.weight; i--) spot[i] = spot[i - 1];
      spot[i] = p;
    }
    unknown = (float)(none / (all + none));
    for (int i = 0; i < spots; i++) {
      Spot& p = spot[i];
      int g = (int)p.r68;
      p.r68 = ring(p, g, of, todo, far, 0.68, p.weight * (all + none));
      p.r95 = ring(p, g, of, todo, far, 0.95, p.weight * (all + none));
      map.from(p.x, p.y, p.lat, p.lon);
      weight((int)floorf(p.x / w_), (int)floorf(p.y / w_), &p);
    }
    r68 = ring(spot[0], -1, of, todo, far, 0.68, all + none);
    r95 = ring(spot[0], -1, of, todo, far, 0.95, all + none);
    ::free(of);
    ::free(far);
    float a = spot[0].weight, b = spots > 1 ? spot[1].weight : 0;
    int by = 0, last = 0;
    auto known = [&](int i) { return spot[0].by[i].hex && spot[0].by[i].sure > 0.5f; };
    for (int i = 0; i < looks; i++) by += known(i), last = look_[i].p.tc > look_[last].p.tc ? i : last;
    outside = spot[0].x * spot[0].x + spot[0].y * spot[0].y > a_.radius * a_.radius;
    odd = by && !known(last);
    bool strict = a_.rough || outside;
    state = a >= (by > 1 && !strict ? 0.9f : 0.97f) && (by > 1 || !strict) ? GOOD : a + b >= 0.8f && b > 0.1f && (by > 1 || !strict) ? TWO : UNSURE;
  }
  // The circle around a place that holds a part of the chance (of group g, or of all of it with g = -1)
  float ring(const Spot& p, int g, const int16_t* of, int16_t* by, float* far, double part, double whole) const {
    int n = 0;
    for (int i = 0; i < n_; i++) {
      if (g >= 0 && of[i] != g) continue;
      far[i] = hypotf((cell_[i].x + 0.5f) * w_ - p.x, (cell_[i].y + 0.5f) * w_ - p.y);
      by[n++] = i;
    }
    std::sort(by, by + n, [&](int16_t a, int16_t b) { return far[a] < far[b]; });
    double sum = 0;
    for (int i = 0; i < n; i++) if ((sum += mass(cell_[by[i]])) >= part * whole) return hypotf(far[by[i]] + 0.4f * w_, part > 0.8 ? 25 : 12);  // no better than the flight data itself
    return -1;
  }
};

// ---------------------------------------------------------------- make-believe
// Two planes past a secret place near a point, with the wind, the street and the flight answers that go with it. For a demo on a
// quiet day, and to show that the numbers are not magic: the app does not know the place until the answer is shown.
class Demo {
 public:
  static constexpr float LENGTH = 240;     // seconds of sound
  double lat = 0, lon = 0;                 // the secret
  void begin(uint32_t seed, double aroundLat, double aroundLon, double start, float ground = 0) {
    s_ = seed * 2654435761u + 12345;
    start_ = start;
    ground_ = ground;
    n_ = 0;
    for (int i = 0; i < 5; i++) rnd();
    Map m;
    m.at(aroundLat, aroundLon);
    m.from((rnd() - 0.5f) * 14000, (rnd() - 0.5f) * 14000, lat, lon);
    map_.at(lat, lon);
    float turn = rnd() * TAU;
    for (int i = 0; i < PLANES; i++) {
      Plane& p = p_[i];
      bool near = i < 2;
      float far = near ? 500 + 900 * rnd() : 0, side = near ? (rnd() < 0.5f ? -1 : 1) * far * 0.75f : (rnd() - 0.5f) * 50000, along = near ? 0 : (rnd() - 0.5f) * 50000;
      p.dir = near ? turn + i * (1.1f + rnd()) : rnd() * TAU;
      p.v = 48 + 28 * rnd();
      p.z = near ? far * 0.66f : 300 + 1500 * rnd();
      p.tc = i == 0 ? 60 + 20 * rnd() : i == 1 ? 165 + 15 * rnd() : 120;
      p.x = cosf(p.dir) * side + sinf(p.dir) * along;
      p.y = -sinf(p.dir) * side + cosf(p.dir) * along;
      p.hz = (rnd() < 0.7f ? 2 : 3) * (2200 + 400 * rnd()) / 60;
      p.age = 3 * rnd();
      for (float& a : p.phase) a = rnd() * TAU;
      for (float& a : p.amp) a = 0;
    }
    low_ = 0;
  }
  // The next n samples at 2 kHz, for Ear::push2k. Returns how many there were left.
  int sound(float* out, int n) {
    int i = 0;
    for (; i < n && n_ < LENGTH * SLOW; i++, n_++) {
      if (n_ % 20 == 0) for (int k = 0; k < 2; k++) aim(p_[k], (float)n_ / SLOW);
      low_ += 0.2f * ((rnd() - 0.5f) * 900 - low_);
      float v = low_;
      for (int k = 0; k < 2; k++)
        for (int h = 0; h < TONES; h++) {
          Plane& p = p_[k];
          p.phase[h] += p.step * (h + 1);
          if (p.phase[h] > TAU / 2) p.phase[h] -= TAU;
          p.amp[h] += (p.want[h] - p.amp[h]) * 0.05f;
          float a = p.phase[h], b = 1.2732395f * a - 0.4052847f * a * fabsf(a);  // a sine good enough for ears
          v += p.amp[h] * (0.775f * b + 0.225f * b * fabsf(b));
        }
      out[i] = v;
    }
    return i;
  }
  // What the flight service would say at a time. Ask every 5 s or so.
  void sky(Tracks& t, double time) {
    for (int i = 0; i < PLANES; i++) {
      Plane& p = p_[i];
      float s = (float)(time - start_) - p.age - p.tc;
      double la, lo;
      map_.from(p.x + sinf(p.dir) * p.v * s, p.y + cosf(p.dir) * p.v * s, la, lo);
      char name[8] = "DEMO00";
      name[4] += (i + 1) / 10;
      name[5] += (i + 1) % 10;
      t.add(0xDE0001 + i, name, i & 1 ? "P28A" : "C172", time - p.age, la, lo, p.z + ground_, p.v, p.dir * 57.29578f, 0);
      p.age = p.age > 2.5f ? 0.4f : p.age + 0.7f;
    }
  }

 private:
  static constexpr int PLANES = 9, TONES = 4;
  struct Plane { float x, y, z, dir, v, tc, hz, age, step, phase[TONES], amp[TONES], want[TONES]; } p_[PLANES];
  Map map_;
  uint32_t s_ = 1;
  double start_ = 0;
  int n_ = 0;
  float low_ = 0, ground_ = 0;
  float rnd() { s_ = s_ * 1664525u + 1013904223u; return (s_ >> 8) * 5.9604645e-8f; }
  void aim(Plane& p, float t) {
    float far = sqrtf(p.x * p.x + p.y * p.y + p.z * p.z), tau = far / p.v, m = p.v / 340, s = t - p.tc - m * tau;
    float u = s + m * tau, b = 1 - m * m;
    u = (u - m * sqrtf(u * u + b * tau * tau)) / b;
    p.step = TAU * p.hz * expf(sCurve(s, m, tau)) / SLOW;
    float d = sqrtf(far * far + p.v * p.v * u * u);
    static constexpr float LEVEL[TONES] = {1, 0.8f, 0.45f, 0.3f};
    for (int h = 0; h < TONES; h++) p.want[h] = p.step * (h + 1) < 2.2f ? 150 * LEVEL[h] * 700 / d : 0;
  }
};

// ---------------------------------------------------------------- the whole job in one block of bytes
// For the phone: the device sends one block, the page hands it to fly_open() (WebAssembly, at the end of this file) and gets the answer.
// A block is a row of parts, each with a 32 bit name, a 32 bit length and that many bytes. Any order, but AREA first.
//   AREA  packArea()     where to look
//   LAND  packLand()     one height of the land, as often as wanted
//   LOOK  packLook()     a pass that was found already, with its planes
//   SONG  packSong()     the columns, for the phone to search again and finer. The rows of the ring follow in time order
//   SKY   packSky()      all planes. Needed with SONG
enum Part : uint32_t { AREA = 0x41455241, LAND = 0x444E414C, LOOK = 0x4B4F4F4C, SONG = 0x474E4F53, SKY = 0x20594B53 };
inline size_t packPart(uint8_t* out, size_t cap, Part name, size_t size) { Pack o{out, cap}; o.add((uint32_t)name); o.add((uint32_t)size); return o.n; }
inline size_t packArea(uint8_t* out, size_t cap, const Area& a) {
  Pack o{out, cap};
  o.add((uint32_t)AREA); o.add((uint32_t)36);
  o.add(a.lat); o.add(a.lon); o.add(a.radius); o.add(a.tempC); o.add(a.ground); o.add(a.clock); o.add((int32_t)a.rough);
  return o.n;
}
inline size_t packLand(uint8_t* out, size_t cap, double lat, double lon, float h) {
  Pack o{out, cap};
  o.add((uint32_t)LAND); o.add((uint32_t)20);
  o.add(lat); o.add(lon); o.add(h);
  return o.n;
}
// The head only (36 bytes). s.cols rows of BINS bytes have to follow: s.row(0), s.row(1) ...
inline size_t packSong(uint8_t* out, size_t cap, const Sound& s, double from, double to) {
  Pack o{out, cap};
  o.add((uint32_t)SONG); o.add((uint32_t)(28 + (size_t)s.cols * BINS));
  o.add(s.t0); o.add(from); o.add(to); o.add((int32_t)s.cols);
  return o.n;
}
inline size_t packSky(uint8_t* out, size_t cap, const Tracks& t, double from, double to) {
  Pack o{out, cap};
  o.add((uint32_t)SKY); o.add((uint32_t)0);
  o.add(t.t0);
  for (int i = 0; i < t.planes; i++) {
    const Tracks::Plane& p = t.plane[i];
    int a = 0, b = p.n;
    while (a < b && t.t0 + p.at(t.fixes(i), a).t < from) a++;
    while (b > a && t.t0 + p.at(t.fixes(i), b - 1).t > to) b--;
    if (b - a < 2) continue;
    o.add(p.hex); o.put(p.flight, 8); o.put(p.type, 4); o.add((int32_t)Count::of(b - a, p.high, p.off));
    for (int k = a; k < b; k++) o.add(p.at(t.fixes(i), k));
  }
  uint32_t size = (uint32_t)(o.n - 8);
  if (o.n <= cap && out) memcpy(out + 4, &size, 4);
  return o.n;
}

// Does everything a block asks for. The answer is in finder (when there was a SONG) and solver.
class Job {
 public:
  Finder finder;
  Solver solver;
  bool begin(const uint8_t* block, size_t size, bool fine) {
    end();
    bool song = false;
    double from = 0, to = 0;
    Sound s;
    for (size_t at = 0; at + 8 <= size;) {
      uint32_t name, n;
      memcpy(&name, block + at, 4);
      memcpy(&n, block + at + 4, 4);
      at += 8;
      if (n > size - at) return false;
      Unpack in{block + at, n};
      if (name == AREA) {
        Area a;
        a.lat = in.get<double>(); a.lon = in.get<double>(); a.radius = in.get<float>(); a.tempC = in.get<float>(); a.ground = in.get<float>(); a.clock = in.get<float>(); a.rough = in.get<int32_t>();
        if (in.bad || !solver.begin(a, fine)) return false;
      } else if (name == LAND) {
        double la = in.get<double>(), lo = in.get<double>();
        solver.land(la, lo, in.get<float>());
      } else if (name == LOOK) solver.add(block + at, n);
      else if (name == SONG) {
        s.t0 = in.get<double>(); from = in.get<double>(); to = in.get<double>(); s.cols = in.get<int32_t>();
        if (in.bad || s.cols < 1 || in.left < (size_t)s.cols * BINS) return false;
        s.level = in.p;
        s.cap = s.cols;
        song = true;
      } else if (name == SKY) {
        if (!tracks_.begin()) return false;
        tracks_.t0 = in.get<double>();
        while (in.left >= 20 && tracks_.unpack(in)) {}
      }
      at += n;
    }
    listen_ = song && finder.begin(s, from, to, fine);
    if (!listen_) solver.start();
    return true;
  }
  bool step() {
    if (!listen_) return solver.step();
    if (!finder.step()) return false;
    listen_ = false;
    for (int i = 0; i < finder.found; i++) {
      const Pass& p = finder.pass[i];
      if (p.kind != Pass::PLANE || p.sure < 60) continue;
      size_t n = packLook(nullptr, 0, p, tracks_);
      uint8_t* b = (uint8_t*)grab(n);
      if (b) packLook(b, n, p, tracks_), solver.add(b, n);
      ::free(b);
    }
    finder.release();
    solver.start();
    return false;
  }
  float progress() const { return listen_ ? 0.9f * finder.progress() : 0.9f + 0.1f * solver.progress(); }
  void end() { finder.release(); finder.found = 0; solver.end(); tracks_.end(); listen_ = false; }

 private:
  Tracks tracks_;
  bool listen_ = false;
};

// The answer as JSON, the same from the device and from the phone's own sums. Returns the length, 0 when it did not fit (3 KB is plenty).
class Tell {
 public:
  static int answer(char* out, int cap, const Pass* pass, int found, const Solver& s) {
    Tell t{out, cap};
    static const char* const STATE[] = {"nothing", "unsure", "two", "good"};
    t.text("{\"state\":\""); t.text(STATE[s.state]);
    t.num("\",\"unknown\":", s.unknown, 3); t.num(",\"r68\":", s.r68, 0); t.num(",\"r95\":", s.r95, 0);
    if (s.outside) t.text(",\"outside\":true");
    if (s.odd) t.text(",\"odd\":true");
    t.text(",\"passes\":[");
    for (int i = 0; i < found; i++) {
      const Pass& p = pass[i];
      t.num(i ? ",{\"tc\":" : "{\"tc\":", p.tc, 2);
      t.text(p.kind == Pass::PLANE ? ",\"plane\":true" : ",\"plane\":false");
      if (p.road()) t.text(",\"road\":true");
      t.num(",\"sure\":", p.sure, 0); t.num(",\"hz\":", p.hz, 2); t.num(",\"speed\":", p.speed(), 1); t.num(",\"far\":", p.far(), 0);
      t.num(",\"mach\":", p.mach, 5); t.num(",\"tau\":", p.tau, 3); t.num(",\"drift\":", p.drift, 5); t.num(",\"from\":", p.from, 1); t.num(",\"to\":", p.to, 1);
      for (int h = 0; h < Pass::HARM; h++) t.num(h ? "," : ",\"tone\":[", p.tone[h], 2);
      t.text("]}");
    }
    t.text("],\"spots\":[");
    for (int i = 0; i < s.spots; i++) {
      const Spot& p = s.spot[i];
      t.num(i ? ",{\"lat\":" : "{\"lat\":", p.lat, 6); t.num(",\"lon\":", p.lon, 6); t.num(",\"x\":", p.x, 0); t.num(",\"y\":", p.y, 0);
      t.num(",\"weight\":", p.weight, 3); t.num(",\"r68\":", p.r68, 0); t.num(",\"r95\":", p.r95, 0);
      t.text(",\"by\":[");
      for (int k = 0; k < s.looks; k++) {
        t.text(k ? ",{\"flight\":\"" : "{\"flight\":\""); t.clean(p.by[k].flight);
        t.text("\",\"type\":\""); t.clean(p.by[k].type);
        t.num("\",\"hex\":", p.by[k].hex, 0); t.num(",\"sure\":", p.by[k].sure, 2); t.num(",\"far\":", p.by[k].far, 0);
        t.text("}");
      }
      t.text("]}");
    }
    t.text("]}");
    if (t.n_ >= cap) return 0;
    out[t.n_] = 0;
    return t.n_;
  }

 private:
  char* out_;
  int cap_, n_ = 0;
  Tell(char* o, int c) : out_(o), cap_(c) {}
  void put(char c) { if (n_ < cap_) out_[n_] = c; n_++; }
  void text(const char* s) { while (*s) put(*s++); }
  void clean(const char* s) { for (; *s; s++) if (*s > ' ' && *s < 127 && *s != '"' && *s != '\\') put(*s); }
  void num(const char* key, double v, int digits) {
    text(key);
    if (!(fabs(v) < 1e15)) v = 0;
    if (v < 0) put('-'), v = -v;
    double unit = 1;
    for (int i = 0; i < digits; i++) unit *= 10;
    uint64_t u = (uint64_t)(v * unit + 0.5);
    char b[24];
    int k = 0;
    while (u || k < digits + (digits ? 2 : 1)) { if (k == digits && digits) b[k++] = '.'; else b[k++] = '0' + u % 10, u /= 10; if (k > 22) break; }
    while (k) put(b[--k]);
  }
};
}  // namespace fly

// ---------------------------------------------------------------- WebAssembly for the phone page
// Build it from a one line file that includes this one (131 KB, needs nothing from the page, call _initialize() first):
//   python-zig c++ -target wasm32-wasi -mexec-model=reactor -std=c++17 -O3 -msimd128 -fno-exceptions -DFLY_WASM -s w.cpp -o fly.wasm
#ifdef FLY_WASM
#define FLY_OUT(name) extern "C" __attribute__((export_name(#name)))
namespace { fly::Job job; char words[6000]; uint8_t* picture; }
FLY_OUT(fly_alloc) void* fly_alloc(int n) { return malloc(n); }
FLY_OUT(fly_free) void fly_free(void* p) { free(p); }
FLY_OUT(fly_open) int fly_open(const uint8_t* block, int size, int fine) { return job.begin(block, size, fine); }   // keep the block until the end
FLY_OUT(fly_step) int fly_step(int bites) { while (bites-- > 0) if (job.step()) return 1; return 0; }              // 1 = finished
FLY_OUT(fly_progress) float fly_progress() { return job.progress(); }
FLY_OUT(fly_answer) const char* fly_answer() { fly::Tell::answer(words, sizeof words, job.finder.pass, job.finder.found, job.solver); return words; }  // JSON, ends with 0
FLY_OUT(fly_heat) const uint8_t* fly_heat(int w, int h, float x, float y, float m) {
  free(picture);
  if ((picture = (uint8_t*)malloc(w * h))) job.solver.heat(picture, w, h, x, y, m);
  return picture;
}
#endif
