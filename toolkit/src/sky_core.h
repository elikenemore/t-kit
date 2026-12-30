#pragma once
// The sun and the moon for one place and one day, without the internet and without any hardware: when they rise, how long the day is,
// what the moon looks like and when it is full. The formulas are the short ones from Jean Meeus, "Astronomical Algorithms".
// tools/sky_test.cpp tests it on a PC. All times are seconds since 1970, world time. 0 = it does not happen
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

namespace almanac {
constexpr double RAD = 0.017453292519943295;
constexpr int HALF = 43200, DAY_S = 86400;

// ================================================================ the sun
struct SunAt { float dec, early; };  // how far north it stands, and by how many degrees it is ahead of the clock
inline SunAt sunAt(int64_t t) {
  const double T = (t / 86400.0 - 10957.5) / 36525;  // centuries since the year 2000
  const double L = fmod(280.46646 + T * (36000.76983 + T * 0.0003032), 360), M = (357.52911 + T * (35999.05029 - T * 0.0001537)) * RAD, om = (125.04 - 1934.136 * T) * RAD;
  const double C = (1.914602 - T * 0.004817) * sin(M) + (0.019993 - T * 0.000101) * sin(2 * M) + 0.000289 * sin(3 * M);
  const double lam = (L + C - 0.00569 - 0.00478 * sin(om)) * RAD, eps = (23.439291 - 0.0130042 * T + 0.00256 * cos(om)) * RAD;
  double e = L - 0.0057183 - 0.00478 * sin(om) * cos(eps) - atan2(cos(eps) * sin(lam), cos(lam)) / RAD;
  e -= 360 * round(e / 360);
  return {(float)(asin(sin(eps) * sin(lam)) / RAD), (float)e};
}
inline float altitude(float lat, float dec, float hour) {  // in degrees. hour: 0 = in the south at noon, 180 = midnight
  const float r = RAD, s = sinf(lat * r) * sinf(dec * r) + cosf(lat * r) * cosf(dec * r) * cosf(hour * r);
  return asinf(fminf(fmaxf(s, -1), 1)) / r;
}

enum Kind : uint8_t { USUAL, POLAR_DAY, POLAR_NIGHT };
constexpr float RISES = -0.833f, CIVIL = -6;  // the middle of the sun when its upper edge shows, and when it gets too dark to read outside
struct Sun {
  int64_t noon = 0, rise = 0, set = 0, dawn = 0, dusk = 0;  // dawn to dusk is civil twilight and the day in it
  int32_t light = 0;  // seconds of day between two solar midnights
  Kind kind = USUAL;
  bool bright = false, black = false;  // twilight all night, and not even twilight at noon
};
// The day around the solar noon that is nearest to this time
inline Sun sunDay(int64_t near, float lat, float lon) {
  Sun s;
  const int64_t day = floor((near + lon * 240.0 - HALF) / DAY_S + 0.5), mean = day * DAY_S + HALF - llround(lon * 240.0);
  s.noon = mean - lroundf(sunAt(mean).early * 240);
  const SunAt at[3] = {sunAt(s.noon - HALF), sunAt(s.noon), sunAt(s.noon + HALF)};  // in between it moves evenly enough
  auto alt = [&](float x) {
    const SunAt& o = at[x < 0 ? 0 : 2];
    const float k = fabsf(x) / HALF;
    return altitude(lat, at[1].dec + (o.dec - at[1].dec) * k, x / 240 + (o.early - at[1].early) * k);
  };
  auto cross = [&](int side, float h) -> int64_t {
    float low = side * (float)HALF, high = 0;
    if (alt(low) >= h || alt(high) <= h) return 0;
    for (int i = 0; i < 18; i++) { const float mid = (low + high) / 2; (alt(mid) < h ? low : high) = mid; }
    return s.noon + lroundf(high);
  };
  s.rise = cross(-1, RISES), s.set = cross(1, RISES), s.dawn = cross(-1, CIVIL), s.dusk = cross(1, CIVIL);
  s.black = alt(0) <= CIVIL;
  s.bright = !s.black && !s.dawn && !s.dusk;
  if (!s.rise && !s.set) s.kind = alt(0) > RISES ? POLAR_DAY : POLAR_NIGHT;
  if (s.kind != POLAR_NIGHT) s.light = (s.set ? s.set : s.noon + HALF) - (s.rise ? s.rise : s.noon - HALF);
  return s;
}
// The first day on which the sun sets again after the polar day, or rises again after the polar night: its noon
inline int64_t usualAgain(const Sun& s, float lat, float lon) {
  if (s.kind == USUAL) return s.noon;
  int d = 0;
  while (d < 208 && sunDay(s.noon + (int64_t)d * DAY_S, lat, lon).kind == s.kind) d += 8;
  for (; d > 0; d--) if (sunDay(s.noon + (int64_t)(d - 1) * DAY_S, lat, lon).kind == s.kind) break;
  return s.noon + (int64_t)d * DAY_S;
}
// Which day to show: the one of the calendar here. A place in a far time zone gets the day that it has right now instead,
// or its sun would be up while it is dark there. The clock may change today, so noon is asked for as noon.
inline int64_t dayFor(time_t now, float lon, bool* far = nullptr) {
  struct tm m;
  localtime_r(&now, &m);
  const int y = m.tm_year + 1899;  // the full years before this one
  const int64_t days = (int64_t)(y - 1969) * 365 + y / 4 - y / 100 + y / 400 - 477 + m.tm_yday;  // since 1970, of the date here
  m.tm_hour = 12, m.tm_min = m.tm_sec = 0, m.tm_isdst = -1;
  const int64_t noon = mktime(&m), zone = days * DAY_S + HALF - noon;  // seconds east of world time
  const double off = remainder(zone / 240.0 - lon, 360);
  const bool away = fabs(off) > 60;  // four hours
  if (far) *far = away;
  return away ? (int64_t)now : noon;
}
// The sun to show now. In the far north it can set after midnight: until then it is still the sun of yesterday that is up
inline Sun sunNow(time_t now, float lat, float lon, bool* far = nullptr) {
  const Sun s = sunDay(dayFor(now, lon, far), lat, lon);
  if (llabs(now - s.noon) <= HALF) return s;
  const Sun o = sunDay(now, lat, lon);
  const bool up = o.kind == POLAR_DAY || (o.kind == USUAL && (!o.rise || o.rise <= now) && (!o.set || o.set > now));
  return up ? o : s;
}
// Where the sun is on its way: -1 = midnight before, 0 = rise, 1 = set, 2 = midnight after. Without rise and set it goes evenly from -1 to 2
inline float sunWay(const Sun& s, int64_t now) {
  const float x = fminf(fmaxf(now - s.noon, -HALF), HALF);
  if (s.kind != USUAL) return 0.5f + 1.5f * x / HALF;
  const float r = s.rise ? s.rise - s.noon : -HALF, e = s.set ? s.set - s.noon : HALF;
  return x < r ? (x - r) / (HALF + r) : x > e ? 1 + (x - e) / (HALF - e) : (x - r) / (e - r);
}

// ================================================================ the moon
// The moment of a new moon (k whole) or a full moon (k and a half), counted from January 6, 2000
inline int64_t moonPhase(double k) {
  const double T = k / 1236.85, E = 1 - T * (0.002516 + 0.0000074 * T), full = k - floor(k) > 0.25;
  const double M = (2.5534 + 29.1053567 * k) * RAD, A = (201.5643 + 385.81693528 * k + 0.0107582 * T * T) * RAD, F = (160.7108 + 390.67050284 * k) * RAD, om = (124.7746 - 1.56375588 * k) * RAD;
  double d = 2451550.09766 + 29.530588861 * k + 0.00015437 * T * T;
  d += (full ? -0.40614 : -0.40720) * sin(A) + (full ? 0.17302 : 0.17241) * E * sin(M) + (full ? 0.01614 : 0.01608) * sin(2 * A) + (full ? 0.01043 : 0.01039) * sin(2 * F);
  d += (full ? 0.00734 : 0.00739) * E * sin(A - M) - (full ? 0.00515 : 0.00514) * E * sin(A + M) + 0.00209 * E * E * sin(2 * M) - 0.00111 * sin(A - 2 * F) - 0.00057 * sin(A + 2 * F);
  d += 0.00056 * E * sin(2 * A + M) - 0.00042 * sin(3 * A) + 0.00042 * E * sin(M + 2 * F) + 0.00038 * E * sin(M - 2 * F) - 0.00024 * E * sin(2 * A - M) - 0.00017 * sin(om);
  return llround((d - 2440587.5) * DAY_S) - 70;  // the earth's turning is about 70 seconds behind the clock of the planets these years
}

struct Moon {
  int64_t lastNew = 0, nextNew = 0, nextFull = 0;
  float age = 0, lit = 0;  // days since the new moon, and which part is lit, 0 to 1
  bool waxing = true;
  const char* name = "";
};
inline Moon moonAt(int64_t t) {
  Moon m;
  double k = floor((t - 947182440) / (29.530588861 * DAY_S)) - 1;
  while (moonPhase(k + 1) <= t) k++;
  m.lastNew = moonPhase(k), m.nextNew = moonPhase(k + 1);
  const int64_t full = moonPhase(k + 0.5);
  m.waxing = t < full;
  m.nextFull = m.waxing ? full : moonPhase(k + 1.5);
  m.age = (t - m.lastNew) / (float)DAY_S;
  const double T = (t / 86400.0 - 10957.5) / 36525, D = (297.8501921 + 445267.1114034 * T) * RAD, M = (357.5291092 + 35999.0502909 * T) * RAD, A = (134.9633964 + 477198.8675055 * T) * RAD;
  const double i = 180 - D / RAD - 6.289 * sin(A) + 2.1 * sin(M) - 1.274 * sin(2 * D - A) - 0.658 * sin(2 * D) - 0.214 * sin(2 * A) - 0.11 * sin(D);
  m.lit = (1 + cos(i * RAD)) / 2;
  const int64_t dayS = DAY_S;  // within a day of the moment nobody sees a difference
  if (t - m.lastNew < dayS || m.nextNew - t < dayS) m.name = "New moon";
  else if (llabs(t - full) < dayS) m.name = "Full moon";
  else if (m.lit > 0.42f && m.lit < 0.58f) m.name = m.waxing ? "First quarter" : "Last quarter";
  else if (m.lit < 0.5f) m.name = m.waxing ? "Waxing crescent" : "Waning crescent";
  else m.name = m.waxing ? "Waxing gibbous" : "Waning gibbous";
  return m;
}
// The lit part of one line of the moon, as seen from the north: y from -1 to 1, from and to are left and right. In the south it is the other way round
inline void litLine(const Moon& m, float y, float& from, float& to) {
  const float w = sqrtf(fmaxf(0, 1 - y * y)), edge = (1 - 2 * m.lit) * w;
  from = m.waxing ? edge : -w, to = m.waxing ? w : -edge;
}

// ================================================================ a place, when nobody named a town
// A city in the middle of the time zone, or the one most people there live near. Only for zones where one city says something:
// with others, like UTC, no place is better than a wrong one. What comes after the first comma of a zone is only the rule for summer time.
struct City { const char* zone; const char* name; float lat, lon; };
inline const City* cityOf(const char* tz) {
  static const City C[] = {
      {"HST10", "Honolulu", 21.31f, -157.86f}, {"<-10>10", "Honolulu", 21.31f, -157.86f}, {"AKST9AKDT", "Anchorage", 61.22f, -149.90f}, {"PST8PDT", "San Francisco", 37.77f, -122.42f},
      {"MST7MDT", "Denver", 39.74f, -104.99f}, {"MST7", "Phoenix", 33.45f, -112.07f}, {"CST6CDT", "Kansas City", 39.10f, -94.58f}, {"CST6", "Mexico City", 19.43f, -99.13f},
      {"EST5EDT", "Washington", 38.91f, -77.04f}, {"AST4ADT", "Halifax", 44.65f, -63.58f}, {"NST3:30NDT", "St. John's", 47.56f, -52.71f}, {"LST3:30LDT", "St. John's", 47.56f, -52.71f}, {"<-03>3", "Sao Paulo", -23.55f, -46.63f},
      {"GMT0BST", "London", 51.51f, -0.13f}, {"WET0WEST", "Lisbon", 38.72f, -9.14f}, {"IST-1GMT0", "Dublin", 53.35f, -6.26f}, {"CET-1CEST", "Frankfurt", 50.11f, 8.68f}, {"EET-2EEST", "Kyiv", 50.45f, 30.52f},
      {"SAST-2", "Johannesburg", -26.20f, 28.05f}, {"IST-2IDT", "Jerusalem", 31.77f, 35.21f}, {"MSK-3", "Moscow", 55.76f, 37.62f}, {"IST-5:30", "Nagpur", 21.15f, 79.09f}, {"<+0530>-5:30", "Nagpur", 21.15f, 79.09f},
      {"CST-8", "Shanghai", 31.23f, 121.47f}, {"<+08>-8", "Shanghai", 31.23f, 121.47f}, {"HKT-8", "Hong Kong", 22.32f, 114.17f}, {"AWST-8", "Perth", -31.95f, 115.86f}, {"JST-9", "Osaka", 34.69f, 135.50f}, {"<+09>-9", "Osaka", 34.69f, 135.50f}, {"KST-9", "Seoul", 37.57f, 126.98f},
      {"ACST-9:30ACDT", "Adelaide", -34.93f, 138.60f}, {"ACST-9:30", "Darwin", -12.46f, 130.84f}, {"AEST-10AEDT", "Sydney", -33.87f, 151.21f}, {"AEST-10", "Brisbane", -27.47f, 153.03f},
      {"NZST-12NZDT", "Wellington", -41.29f, 174.78f}, {"<+12>-12", "Wellington", -41.29f, 174.78f}, {"<+13>-13", "Wellington", -41.29f, 174.78f}};
  const size_t n = strcspn(tz, ",");
  for (auto& c : C) if (strlen(c.zone) == n && !strncmp(c.zone, tz, n)) return &c;
  return nullptr;
}
}  // namespace almanac
