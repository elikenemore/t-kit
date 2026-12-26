#pragma once
// The small noises of Pranks. Each is worked out sample by sample while it plays, so nothing is stored.
#include <math.h>
#include <stdint.h>

namespace noise {
enum Kind : uint8_t { CRICKET, TAP, MOSQUITO, MEOW, DOOR, PSST, GIGGLE, HIDING, BOING = HIDING, FANFARE, RASPBERRY, SILENT, KINDS };  // the first seven are for hiding
constexpr float RATE = 16000;
inline float wave(float p) {  // sine of p turns, quick and close enough
  const float q = (p - floorf(p)) * 2 - 1, y = -4 * q * (1 - fabsf(q));
  return y + 0.225f * (y * fabsf(y) - y);
}
inline float bump(float t, float a, float b) { return t <= a || t >= b ? 0 : wave((t - a) / (b - a) / 2); }  // 0, up to 1, and 0 again
inline float slide(float t, float a, float b, float x, float y) { return t <= a ? x : t >= b ? y : x + (y - x) * (t - a) / (b - a); }

struct Voice {
  Kind kind = SILENT;
  uint32_t n = 0, len = 0, seed = 1;
  float ph = 0, beat = 0, gap = 1, k = 1, s1 = 0, s2 = 0, r1 = 0, r2 = 0, low = 0;
  bool on() const { return n < len; }
  float rnd() { seed = seed * 1664525u + 1013904223u; return (int32_t)seed / 2147483648.0f; }  // -1 to 1
  void start(Kind what, uint32_t luck) {
    static const float SEC[] = {0.15f, 3.6f, 3.4f, 0.85f, 1.9f, 1.2f, 1.25f, 0.8f, 1.15f, 0.8f, 0};
    *this = Voice();
    kind = what;
    seed = luck | 1;
    k = 1 + 0.08f * rnd();  // never quite the same twice
    len = (kind == TAP ? 3.45f * k - 0.01f : SEC[kind]) * RATE;  // three whole drops
  }
  // A voice: ten overtones, louder around two pitches that the mouth shapes. Never above 1.
  float sing(float hz, float mouth1, float mouth2, float air) {
    ph += hz / RATE;
    if (ph >= 1000) ph -= 1000;
    float y = 0, all = 0;
    for (int h = 1; h <= 10; h++) {
      const float f = hz * h;
      if (f > 7000) break;
      const float a = (f - mouth1) / 420, b = (f - mouth2) / 600, w = 1 / (1 + a * a) + 0.7f / (1 + b * b) + 0.06f;
      y += w * wave(ph * h);
      all += w;
    }
    return (y / all) * (1.0f - air) + rnd() * air;
  }
  float ring(float in, float& a, float& b, float hz, float hold) {  // something that rings when it is hit
    const float w = 6.2831853f * hz / RATE, y = in + 2 * hold * cosf(w) * a - hold * hold * b;
    b = a;
    a = y;
    return y;
  }
  float next() { const float left = (len - n) / 160.0f; return make() * fminf(1, left); }  // no click at the end
  float make() {
    const float t = n++ / RATE;
    switch (kind) {
      case CRICKET: {  // three quick rubs of the wings
        const float u = fmodf(t, 0.036f);
        ph += (4350 * k - 500 * u) / RATE;
        return t < 0.108f ? wave(ph) * bump(u, 0, 0.024f) * (0.7f + 3 * t) * 0.9f : 0;
      }
      case TAP: {  // a drop, and the small one that jumps up after it
        const float u = fmodf(t, 1.15f * k), v = u - 0.11f;
        if (u < 1 / RATE) ph = 0;
        ph += (u < 0.11f ? 820 + 9000 * u : 1300 + 11000 * v) / RATE;
        return u < 0.11f ? wave(ph) * expf(-u * 42) * fminf(1, u * 700) * 0.95f : v < 0.12f ? wave(ph) * expf(-v * 48) * fminf(1, v * 500) * 0.45f : 0;
      }
      case MOSQUITO: {
        const float hz = 640 * k + 45 * wave(t * 0.62f) + 14 * wave(t * 4.7f) + 9 * rnd(), near = bump(t, 0, 3.4f);
        ph += hz / RATE;
        return (wave(ph) + 0.6f * wave(ph * 2) + 0.45f * wave(ph * 3) + 0.25f * wave(ph * 5)) * 0.42f * near * near * (0.8f + 0.2f * wave(t * 3.1f));
      }
      case MEOW: {
        const float hz = k * (t < 0.28f ? slide(t, 0, 0.28f, 470, 720) : slide(t, 0.3f, 0.85f, 720, 410)) + 9 * wave(t * 7);
        const float open = bump(t, 0.02f, 0.72f);
        return sing(hz, 500 + 900 * open, 1500 + 1300 * open, 0.03f) * slide(t, 0, 0.09f, 0, 1) * slide(t, 0.45f, 0.84f, 1, 0) * 0.95f;
      }
      case DOOR: {  // wood that sticks and slips
        const float speed = k * (26 + 62 * bump(t, 0.1f, 1.2f) + 38 * bump(t, 1.15f, 1.9f));
        float hit = 0;
        if ((beat += speed / RATE) >= gap) { beat = 0; gap = 1 + 0.22f * rnd(); hit = 1; }
        const float body = ring(hit, s1, s2, 640 + 420 * bump(t, 0.1f, 1.3f), 0.982f) * 0.42f + ring(hit, r1, r2, 1750 + 300 * wave(t * 0.7f), 0.975f) * 0.3f;
        const float y = body * slide(t, 0, 0.12f, 0, 1) * slide(t, 1.6f, 1.88f, 1, 0) * 1.1f;
        return y / (1 + fabsf(y)) * 1.3f;
      }
      case PSST: {  // twice
        const float u = fmodf(t, 0.62f), w = rnd();
        low += 0.45f * (w - low);
        const float hiss = (w - low) * 0.62f;  // only the sharp part
        return u < 0.022f ? low * 0.9f * (1 - u / 0.022f) : u < 0.36f ? hiss * slide(u, 0.03f, 0.1f, 0, 1) * slide(u, 0.24f, 0.35f, 1, 0.1f) : u > 0.39f && u < 0.42f ? hiss * (1 - (u - 0.39f) / 0.03f) : 0;
      }
      case GIGGLE: {  // hee hee hee, going down
        const float u = fmodf(t, 0.15f);
        const int which = t / 0.15f;
        const float hz = k * (930 - which * 32 + (which & 1 ? 45 : 0)) - 700 * u;
        return sing(hz, 900, 2700, 0.07f) * bump(u, 0, 0.115f) * slide(t, 0.3f, 1.25f, 1, 0.35f) * 0.95f;
      }
      case BOING: {  // a spring
        const float hz = 190 + 420 * sqrtf(t) + (120 - 110 * t) * wave(t * 13);
        ph += hz / RATE;
        return (wave(ph) + 0.55f * wave(ph * 2) + 0.35f * wave(ph * 3)) * 0.52f * fminf(1, t * 300) * expf(-t * 3.2f) * slide(t, 0.6f, 0.8f, 1, 0);
      }
      case FANFARE: {  // ta ta ta taa
        static const float HZ[] = {784, 784, 784, 1047};
        const int i = t < 0.42f ? (int)(t / 0.14f) : 3;
        const float u = t - i * 0.14f;
        ph += HZ[i] * (1 + (i == 3 ? 0.006f * wave(t * 6) : 0)) / RATE;
        return (wave(ph) + 0.6f * wave(ph * 2) + 0.5f * wave(ph * 3) + 0.25f * wave(ph * 4)) * 0.4f * fminf(1, u * 120) * (i < 3 ? slide(u, 0.08f, 0.13f, 1, 0) : slide(u, 0.35f, 0.72f, 1, 0));
      }
      case RASPBERRY: {
        const float speed = 105 - 45 * t + 14 * wave(t * 5) + 10 * rnd();
        float hit = 0;
        if ((beat += speed / RATE) >= gap) { beat = 0; gap = 1 + 0.3f * rnd(); hit = 1; }
        const float y = (ring(hit, s1, s2, 430, 0.95f) * 0.75f + ring(hit, r1, r2, 1150, 0.94f) * 0.45f + rnd() * 0.05f) * slide(t, 0, 0.04f, 0, 1) * slide(t, 0.55f, 0.79f, 1, 0);
        return y / (1 + fabsf(y)) * 1.2f;
      }
      default: return 0;
    }
  }
};
}  // namespace noise
