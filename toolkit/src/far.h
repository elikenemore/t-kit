// How far away a sender is, guessed from how strong it is heard. Good for "next to me", "next room", "down the street":
// walls and people weaken it too, so everything looks farther than it is. No Arduino in here, so that it can be tested on a PC.
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdio.h>

namespace dist {
// What is heard at 1 m, in dBm, and how fast it fades. 2 is open air, indoors it is more.
constexpr float WIFI_1M = -38, WIFI_FADE = 3, BLE_1M = -59, BLE_FADE = 2.5f;
constexpr float NEAREST = 0.5f, FARTHEST = 999;

inline float feet(float dbm, float at1m, float fade) {  // NAN = not heard
  if (isnan(dbm)) return NAN;
  const float ft = powf(10, (at1m - dbm) / (10 * fade)) * 3.281f;
  return ft < NEAREST ? NEAREST : ft > FARTHEST ? FARTHEST : ft;
}
// The other way round, for setting it up: what must be heard at 1 m if this is what arrives over so many feet?
inline float at1m(float dbm, float ft, float fade) { return dbm + 10 * fade * log10f(ft / 3.281f); }
// Bluetooth: beacons say what to expect at 1 m (0 = not said, and some say nonsense), others at most what they send with (127 = not said).
inline float ble1m(int said, int sends) {
  if (said < -30 && said > -100) return said;
  if (sends == 127) return BLE_1M;
  const float p = BLE_1M + sends;
  return p < -75 ? -75 : p > -47 ? -47 : p;
}

// The key for ui::radar: always the same one for the same device, and never straight down, where the feet are written.
inline uint32_t angle(const uint8_t* mac) {
  uint32_t h = 2166136261u;
  for (int i = 0; i < 6; i++) h = (h ^ mac[i]) * 16777619u;
  while (fabsf((h * 2654435761u >> 16) / 65536.0f - 0.5f) < 0.09f) h = h * 1664525u + 1013904223u;
  return h;
}

struct Text { char s[12]; operator const char*() const { return s; } };
inline Text words(float ft) {  // in steps, the farther the coarser
  static constexpr short STEP[] = {5, 10, 15, 20, 25, 30, 40, 50, 60, 80, 100, 120};
  Text t = {"?"};
  if (isnan(ft)) return t;
  if (ft < 4) snprintf(t.s, sizeof t.s, "right here");
  else if (ft >= 135) snprintf(t.s, sizeof t.s, "150+ ft");
  else {
    int best = STEP[0];
    for (int v : STEP) if (fabsf(v - ft) < fabsf(best - ft)) best = v;
    snprintf(t.s, sizeof t.s, "~%d ft", best);
  }
  return t;
}

// Place on a radar with rings at 10, 40 and 150 feet: 0 = middle, 1 = rim. Even steps would push all that is near into one spot.
constexpr int RING[3] = {10, 40, 150};
inline float ring01(float ft) {
  if (isnan(ft)) return 1;
  const float f = (1 + 2 * log10f(ft / RING[0]) / log10f((float)RING[2] / RING[0])) / 3;
  return f < 0 ? 0 : f > 1 ? 1 : f;
}
}  // namespace dist
