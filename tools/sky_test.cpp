// Tests toolkit/src/sky_core.h on a PC in two ways: against published times (the United States Naval Observatory's tables, eclipses, the
// worked examples in Meeus' book and in the solar position paper of the NREL), and against a slower and more exact way written only here:
// the earth's path from the biggest terms of the VSOP87 theory and the moon's from 60 terms of the ELP 2000 theory, both good to a few
// seconds of arc, with the rise, the set and the phases found by looking for the moment itself instead of by a formula.
// c++ -std=c++17 -Itoolkit/src tools/sky_test.cpp -o sky_test && ./sky_test
#include <stdio.h>
#include <stdlib.h>
#include <algorithm>
#include <functional>
#include <string>
#include "sky_core.h"
using namespace almanac;

static int bad = 0;
static void check(bool ok, const char* what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; }
static int64_t utc(int y, int m, int d, int h = 0, int mi = 0, int s = 0) {
  struct tm t = {};
  t.tm_year = y - 1900, t.tm_mon = m - 1, t.tm_mday = d, t.tm_hour = h, t.tm_min = mi, t.tm_sec = s;
  return timegm(&t);
}
static void zone(const char* tz) { setenv("TZ", tz, 1); tzset(); }
static time_t here(int y, int m, int d, int h = 12, int mi = 0) {
  struct tm t = {};
  t.tm_year = y - 1900, t.tm_mon = m - 1, t.tm_mday = d, t.tm_hour = h, t.tm_min = mi, t.tm_isdst = -1;
  return mktime(&t);
}
static std::string hm(int64_t t) {
  if (!t) return "none";
  const time_t r = t + 30;
  struct tm m;
  char b[24];
  localtime_r(&r, &m);
  strftime(b, sizeof b, "%m-%d %H:%M", &m);
  return b;
}

// ================================================================ the exact way
namespace exact {
constexpr double DELTA = 69.2 / 86400;  // between the clock of the planets and ours, in days
static double wrap(double d) { return remainder(d, 360); }
struct Term { double a, b, c; };
static double sum(const Term* t, int n, double x) { double s = 0; for (int i = 0; i < n; i++) s += t[i].a * cos(t[i].b + t[i].c * x); return s; }
struct Dir { double lon, ra, dec, eps, nut; };
static Dir sun(double unix) {
  static const Term L0[] = {{175347046, 0, 0}, {3341656, 4.6692568, 6283.07585}, {34894, 4.6261, 12566.1517}, {3497, 2.7441, 5753.3849}, {3418, 2.8289, 3.5231}, {3136, 3.6277, 77713.7715}, {2676, 4.4181, 7860.4194}, {2343, 6.1352, 3930.2097},
                            {1324, 0.7425, 11506.7698}, {1273, 2.0371, 529.691}, {1199, 1.1096, 1577.3435}, {990, 5.233, 5884.927}, {902, 2.045, 26.298}, {857, 3.508, 398.149}, {780, 1.179, 5223.694}, {753, 2.533, 5507.553}, {505, 4.583, 18849.228},
                            {492, 4.205, 775.523}, {357, 2.92, 0.067}, {317, 5.849, 11790.629}, {284, 1.899, 796.298}, {271, 0.315, 10977.079}, {243, 0.345, 5486.778}, {206, 4.806, 2544.314}, {205, 1.869, 5573.143}, {202, 2.458, 6069.777}};
  static const Term L1[] = {{628331966747., 0, 0}, {206059, 2.678235, 6283.07585}, {4303, 2.6351, 12566.1517}, {425, 1.59, 3.523}, {119, 5.796, 26.298}, {109, 2.966, 1577.344}};
  static const Term L2[] = {{52919, 0, 0}, {8720, 1.0721, 6283.0758}, {309, 0.867, 12566.152}};
  const double x = (unix / 86400 - 10957.5 + DELTA) / 365250, T = x * 10;
  const double L = (sum(L0, 26, x) + sum(L1, 6, x) * x + sum(L2, 3, x) * x * x) / 1e8 / RAD + 180;
  const double om = (125.04452 - 1934.136261 * T) * RAD, l = (280.4665 + 36000.7698 * T) * RAD, m = (218.3165 + 481267.8813 * T) * RAD;
  Dir d;
  d.nut = (-17.2 * sin(om) - 1.32 * sin(2 * l) - 0.23 * sin(2 * m) + 0.21 * sin(2 * om)) / 3600;
  d.eps = 23.4392911 - 0.0130042 * T + (9.2 * cos(om) + 0.57 * cos(2 * l) + 0.1 * cos(2 * m) - 0.09 * cos(2 * om)) / 3600;
  d.lon = L + d.nut - 20.4898 / 3600 - 0.09033 / 3600;
  d.ra = atan2(cos(d.eps * RAD) * sin(d.lon * RAD), cos(d.lon * RAD)) / RAD;
  d.dec = asin(sin(d.eps * RAD) * sin(d.lon * RAD)) / RAD;
  return d;
}
static double alt(double unix, double lat, double lon) {
  const Dir s = sun(unix);
  const double j = unix / 86400 - 10957.5, sid = 280.46061837 + 360.98564736629 * j + s.nut * cos(s.eps * RAD), H = (sid + lon - s.ra) * RAD;
  return asin(sin(lat * RAD) * sin(s.dec * RAD) + cos(lat * RAD) * cos(s.dec * RAD) * cos(H)) / RAD;
}
// The first moment between from and to where the sun passes this height. up: rising
static double pass(double from, double to, double lat, double lon, double h, bool up) {
  double was = alt(from, lat, lon) - h;
  for (double t = from + 120; t <= to; t += 120) {
    const double now = alt(t, lat, lon) - h;
    if ((was < 0) != (now < 0) && (now > 0) == up) {
      double a = t - 120, b = t;
      for (int i = 0; i < 20; i++) { const double m = (a + b) / 2; ((alt(m, lat, lon) - h < 0) == (was < 0) ? a : b) = m; }
      return a;
    }
    was = now;
  }
  return 0;
}
struct Ph { signed char d, m, a, f; int c; };
static void moon(double unix, double& lon, double& lat) {
  static const Ph P[] = {{0, 0, 1, 0, 6288774}, {2, 0, -1, 0, 1274027}, {2, 0, 0, 0, 658314}, {0, 0, 2, 0, 213618}, {0, 1, 0, 0, -185116}, {0, 0, 0, 2, -114332}, {2, 0, -2, 0, 58793}, {2, -1, -1, 0, 57066}, {2, 0, 1, 0, 53322}, {2, -1, 0, 0, 45758},
                         {0, 1, -1, 0, -40923}, {1, 0, 0, 0, -34720}, {0, 1, 1, 0, -30383}, {2, 0, 0, -2, 15327}, {0, 0, 1, 2, -12528}, {0, 0, 1, -2, 10980}, {4, 0, -1, 0, 10675}, {0, 0, 3, 0, 10034}, {4, 0, -2, 0, 8548}, {2, 1, -1, 0, -7888},
                         {2, 1, 0, 0, -6766}, {1, 0, -1, 0, -5163}, {1, 1, 0, 0, 4987}, {2, -1, 1, 0, 4036}, {2, 0, 2, 0, 3994}, {4, 0, 0, 0, 3861}, {2, 0, -3, 0, 3665}, {0, 1, -2, 0, -2689}, {2, 0, -1, 2, -2602}, {2, -1, -2, 0, 2390},
                         {1, 0, 1, 0, -2348}, {2, -2, 0, 0, 2236}, {0, 1, 2, 0, -2120}, {0, 2, 0, 0, -2069}, {2, -2, -1, 0, 2048}, {2, 0, 1, -2, -1773}, {2, 0, 0, 2, -1595}, {4, -1, -1, 0, 1215}, {0, 0, 2, 2, -1110}, {3, 0, -1, 0, -892},
                         {2, 1, 1, 0, -810}, {4, -1, -2, 0, 759}, {0, 2, -1, 0, -713}, {2, 2, -1, 0, -700}, {2, 1, -2, 0, 691}, {2, -1, 0, -2, 596}, {4, 0, 1, 0, 549}, {0, 0, 4, 0, 537}, {4, -1, 0, 0, 520}, {1, 0, -2, 0, -487}};
  static const Ph B[] = {{0, 0, 0, 1, 5128122}, {0, 0, 1, 1, 280602}, {0, 0, 1, -1, 277693}, {2, 0, 0, -1, 173237}, {2, 0, -1, 1, 55413}, {2, 0, -1, -1, 46271}, {2, 0, 0, 1, 32573}, {0, 0, 2, 1, 17198}};
  const double T = (unix / 86400 - 10957.5 + DELTA) / 36525, E = 1 - 0.002516 * T;
  const double L = 218.3164477 + 481267.88123421 * T - 0.0015786 * T * T, D = 297.8501921 + 445267.1114034 * T - 0.0018819 * T * T, M = 357.5291092 + 35999.0502909 * T, A = 134.9633964 + 477198.8675055 * T + 0.0087414 * T * T, F = 93.272095 + 483202.0175233 * T - 0.0036539 * T * T;
  auto sum = [&](const Ph* p, int n) { double s = 0; for (int i = 0; i < n; i++) s += p[i].c * pow(E, abs(p[i].m)) * sin((p[i].d * D + p[i].m * M + p[i].a * A + p[i].f * F) * RAD); return s; };
  lon = L + (sum(P, 50) + 3958 * sin((119.75 + 131.849 * T) * RAD) + 1962 * sin((L - F) * RAD) + 318 * sin((53.09 + 479264.29 * T) * RAD)) / 1e6;
  lat = sum(B, 8) / 1e6;
}
static double apart(double unix) { double l, b; moon(unix, l, b); const Dir s = sun(unix); return l + s.nut - s.lon; }  // 0 = new, 180 = full
static double phase(double near, double want) {  // the moment nearest to near where they are that far apart
  double t = near;
  for (int i = 0; i < 30; i++) t -= wrap(apart(t) - want) / 12.19 * 86400;
  return t;
}
static double lit(double unix) {
  double l, b;
  moon(unix, l, b);
  const double psi = acos(cos(b * RAD) * cos((l - sun(unix).lon) * RAD));
  return (1 + cos(atan2(389 * sin(psi), 1 - 389 * cos(psi)))) / 2;  // the sun is about 389 times as far
}
}  // namespace exact

// ================================================================
static bool mins(int64_t t, int h, int m, double by = 1.6) {  // the printed ones are rounded to whole minutes
  const time_t x = t;
  struct tm l;
  localtime_r(&x, &l);
  return t && fabs(l.tm_hour * 60 + l.tm_min + l.tm_sec / 60.0 - (h * 60 + m)) <= by;
}
static void printed(const char* what, const char* tz, float lat, float lon, int y, int mo, int d, int h1, int m1, int h2, int m2) {
  zone(tz);
  const Sun s = sunDay(dayFor(here(y, mo, d, 9), lon), lat, lon);
  char b[160];
  snprintf(b, sizeof b, "%s: %s to %s", what, hm(s.rise).c_str(), hm(s.set).c_str());
  check(mins(s.rise, h1, m1) && mins(s.set, h2, m2), b);
}

int main() {
  // ---------------------------------------------------------------- is the exact way right? The worked examples in the books
  {
    const double t = utc(1992, 4, 12) - exact::DELTA * 86400;  // Meeus, example 47.a
    double l, b;
    exact::moon(t, l, b);
    check(fabs(exact::wrap(l - 133.162655)) < 0.003 && fabs(b + 3.229126) < 0.03, "the exact moon is where Meeus has it on April 12, 1992");
    const exact::Dir s = exact::sun(utc(1992, 10, 13) - exact::DELTA * 86400);  // example 25.b
    check(fabs(exact::wrap(s.lon - 199.906061)) < 0.001 && fabs(s.dec + 7.783817) < 0.001 && fabs(exact::wrap(s.ra - 198.378121)) < 0.001, "the exact sun is where Meeus has it on October 13, 1992");
    // NREL, "Solar position algorithm": October 17, 2003 in Golden, Colorado: noon 11:46:04, sunrise 6:12:43, sunset 17:20:19.
    // They count the day in world time, so that sunset is the one of the evening before: 0:20:19 on the 17th in Greenwich
    const double la = 39.742476, lo = -105.1786, r = exact::pass(utc(2003, 10, 17, 11), utc(2003, 10, 17, 15), la, lo, -0.8333, true), e = exact::pass(utc(2003, 10, 16, 22), utc(2003, 10, 17, 2), la, lo, -0.8333, false);
    printf("      NREL: rise %.1f s, set %.1f s off\n", r - utc(2003, 10, 17, 13, 12, 43), e - utc(2003, 10, 17, 0, 20, 19));
    check(fabs(r - utc(2003, 10, 17, 13, 12, 43)) < 5 && fabs(e - utc(2003, 10, 17, 0, 20, 19)) < 5, "the exact sunrise and sunset are those of the NREL");
    const Sun q = sunDay(utc(2003, 10, 17, 19), la, lo), before = sunDay(utc(2003, 10, 16, 19), la, lo);
    check(llabs(q.noon - utc(2003, 10, 17, 18, 46, 4)) < 10 && llabs(q.rise - utc(2003, 10, 17, 13, 12, 43)) < 15 && llabs(before.set - utc(2003, 10, 17, 0, 20, 19)) < 15, "and the short way is within seconds of them");
  }

  // ---------------------------------------------------------------- printed tables
  printed("New York, longest day of 2024", "EST5EDT,M3.2.0,M11.1.0", 40.71, -74.01, 2024, 6, 20, 5, 25, 20, 31);
  printed("London, shortest day of 2024", "GMT0BST,M3.5.0/1,M10.5.0", 51.51, -0.13, 2024, 12, 21, 8, 4, 15, 53);
  printed("Sydney, longest day of 2024", "AEST-10AEDT,M10.1.0,M4.1.0/3", -33.87, 151.21, 2024, 12, 21, 5, 41, 20, 5);

  // ---------------------------------------------------------------- the sun everywhere, against the exact way
  zone("UTC0");
  double worst = 0, worstFar = 0, worstNoon = 0, worstDawn = 0;
  int n = 0, wrongKind = 0;
  for (int lat = -84; lat <= 84; lat += 6)
    for (int k = 0; k < 90; k++) {
      const double lon = -178 + (k * 47 + lat * 7 + 700) % 357;
      const int64_t near = utc(2024, 1, 1, 12) + (int64_t)k * 47 * 86400 - llround(lon * 240);  // eleven years, every season
      const Sun s = sunDay(near, lat, lon);
      const double a = s.noon - 43200, c = s.noon + 43200, r = exact::pass(a, s.noon, lat, lon, RISES, true), e = exact::pass(s.noon, c, lat, lon, RISES, false), da = exact::pass(a, s.noon, lat, lon, CIVIL, true), du = exact::pass(s.noon, c, lat, lon, CIVIL, false);
      n++;
      if ((r > 0) != (s.rise > 0) || (e > 0) != (s.set > 0)) { wrongKind++; continue; }
      if (r) (abs(lat) <= 60 ? worst : worstFar) = std::max(abs(lat) <= 60 ? worst : worstFar, fabs(r - s.rise));
      if (e) (abs(lat) <= 60 ? worst : worstFar) = std::max(abs(lat) <= 60 ? worst : worstFar, fabs(e - s.set));
      if (da && s.dawn && abs(lat) <= 54) worstDawn = std::max(worstDawn, fabs(da - s.dawn));
      if (du && s.dusk && abs(lat) <= 54) worstDawn = std::max(worstDawn, fabs(du - s.dusk));
      if (abs(lat) < 60) worstNoon = std::max(worstNoon, fabs(exact::alt(s.noon - 600, lat, lon) - exact::alt(s.noon + 600, lat, lon)));  // the same height ten minutes before and after
    }
  printf("      %d days: up to 60 degrees north and south at most %.0f s wrong, beyond that %.0f s, twilight %.0f s, %d days near the start or end of a polar day judged otherwise\n", n, worst, worstFar, worstDawn, wrongKind);
  check(worst < 30, "sunrise and sunset up to 60 degrees: within half a minute");
  check(worstFar < 60 && wrongKind <= 3, "and near the poles within a minute");
  check(worstDawn < 60 && worstNoon < 0.05, "twilight and noon");

  // ---------------------------------------------------------------- polar day and night: Tromso (69.65 north) and a station in Antarctica
  zone("CET-1CEST,M3.5.0,M10.5.0/3");
  auto tromso = [&](int m, int d) { return sunDay(dayFor(here(2026, m, d), 18.96f), 69.65f, 18.96f); };
  Sun s = tromso(6, 21);
  check(s.kind == POLAR_DAY && s.light == 86400 && s.bright && !s.rise && !s.set, "Tromso in June: the sun stays up");
  struct tm t;
  time_t again = usualAgain(s, 69.65f, 18.96f);
  localtime_r(&again, &t);
  check(t.tm_mon == 6 && t.tm_mday >= 25 && t.tm_mday <= 28, "and sets again in the last days of July");
  check(sunDay(again, 69.65f, 18.96f).kind == USUAL && sunDay(again - 86400, 69.65f, 18.96f).kind == POLAR_DAY, "exactly then, not a day earlier");
  s = tromso(12, 21);
  check(s.kind == POLAR_NIGHT && !s.light && s.dawn && s.dusk && !s.black, "in December it stays down, with some twilight");
  again = usualAgain(s, 69.65f, 18.96f);
  localtime_r(&again, &t);
  check(t.tm_year == 127 && t.tm_mon == 0 && t.tm_mday >= 13 && t.tm_mday <= 17, "and comes back in the middle of January, over the year's end");
  s = sunDay(utc(2026, 12, 21, 12), -78, 166);
  check(s.kind == POLAR_DAY, "Antarctica has its polar day in December");
  s = sunDay(utc(2026, 6, 21, 12), -78, 166);
  check(s.kind == POLAR_NIGHT && s.black, "and in June not even twilight");
  s = sunDay(utc(2026, 6, 21, 12), 65, 25.5f);
  check(s.kind == USUAL && s.bright, "Oulu in June: the sun sets, but it does not get dark");
  int odd = 0;
  for (float la : {90.f, -90.f, 89.99f, 66.6f, 67.f, 0.f}) for (int d = 0; d < 366; d++) {
    const Sun q = sunDay(utc(2028, 1, 1, 12) + d * 86400LL, la, 0);
    odd += q.light < 0 || q.light > 86400 || (q.rise && q.rise > q.noon) || (q.set && q.set < q.noon) || !(usualAgain(q, la, 0) >= q.noon);
    for (int h = -12; h <= 12; h++) { const float w = sunWay(q, q.noon + h * 3600); odd += !(w >= -1 && w <= 2); }
  }
  check(!odd, "the poles, the circle and the equator: nothing odd on any day of a leap year");

  // ---------------------------------------------------------------- the shape of the year
  zone("UTC0");
  bool ok = true;
  for (int m : {3, 9}) for (int la = -60; la <= 60; la += 20) { const Sun q = sunDay(utc(2027, m, m == 3 ? 20 : 23, 12), la, 0); ok &= q.light > 43200 && q.light < 43200 + 1300; }
  check(ok, "both equinoxes: twelve hours and a few minutes everywhere");
  const Sun f28 = sunDay(utc(2028, 2, 28, 12), 48, 0), f29 = sunDay(utc(2028, 2, 29, 12), 48, 0), m1 = sunDay(utc(2028, 3, 1, 12), 48, 0);
  check(f29.light - f28.light > 180 && f29.light - f28.light < 230 && m1.light - f29.light > 180 && m1.light - f29.light < 230, "over the leap day the days grow evenly");
  const Sun d31 = sunDay(utc(2026, 12, 31, 12), 48, 0), j1 = sunDay(utc(2027, 1, 1, 12), 48, 0);
  check(j1.light - d31.light > 30 && j1.light - d31.light < 80 && llabs(j1.noon - d31.noon - 86400) < 40, "and over the end of the year");

  // ---------------------------------------------------------------- the right day, in every time zone, at every hour, also when clocks change
  struct Z { const char* tz; float lat, lon; };
  int wrongDay = 0;
  for (const Z& z : {Z{"HST10", 21.3f, -157.9f}, Z{"EST5EDT,M3.2.0,M11.1.0", 40.7f, -74.0f}, Z{"CET-1CEST,M3.5.0,M10.5.0/3", 50.1f, 8.7f}, Z{"IST-5:30", 21.2f, 79.1f}, Z{"NZST-12NZDT,M9.5.0,M4.1.0/3", -41.3f, 174.8f}, Z{"<+14>-14", 1.9f, -157.4f}, Z{"CST-8", 39.5f, 76.0f}}) {
    zone(z.tz);
    for (time_t now = here(2027, 1, 1, 0, 5), end = here(2028, 3, 2, 0); now < end; now += 5 * 3600 + 700) {
      const Sun q = sunDay(dayFor(now, z.lon), z.lat, z.lon);
      const time_t noon = q.noon, rise = q.rise, set = q.set;
      struct tm a, b, c, d;
      localtime_r(&now, &a), localtime_r(&noon, &b), localtime_r(&rise, &c), localtime_r(&set, &d);
      wrongDay += a.tm_yday != b.tm_yday || a.tm_yday != c.tm_yday || a.tm_yday != d.tm_yday || a.tm_year != b.tm_year;
    }
  }
  check(!wrongDay, "sunrise, noon and sunset are of the date that the clock shows, in seven zones for a year and two months");
  zone("EST5EDT,M3.2.0,M11.1.0");
  const Sun sa = sunDay(dayFor(here(2027, 3, 13), -74), 40.7f, -74), su = sunDay(dayFor(here(2027, 3, 14), -74), 40.7f, -74), no = sunDay(dayFor(here(2027, 11, 7), -74), 40.7f, -74), oc = sunDay(dayFor(here(2027, 11, 6), -74), 40.7f, -74);
  check(mins(sa.rise, 6, 13, 2) && mins(su.rise, 7, 11, 2) && su.light - sa.light > 120 && su.light - sa.light < 200, "clocks go forward: an hour later, but the day is only minutes longer");
  check(mins(oc.rise, 7, 31, 2) && mins(no.rise, 6, 32, 2) && oc.light - no.light > 100 && oc.light - no.light < 180, "and back again");
  zone("AKST9AKDT,M3.2.0,M11.1.0");  // Fairbanks and Nome in June, where the sun sets long after midnight on the clock
  int wrongUp = 0, after = 0;
  for (const Z& z : {Z{"", 64.84f, -147.7f}, Z{"", 64.5f, -165.4f}, Z{"", 71.3f, -156.8f}, Z{"", 40, -135}})
    for (time_t now = here(2027, 5, 1, 0), end = here(2027, 8, 20, 0); now < end; now += 1237) {
      const Sun q = sunNow(now, z.lat, z.lon);
      const float w = sunWay(q, now);
      const double al = exact::alt(now, z.lat, z.lon);
      const bool up = q.kind == POLAR_DAY || (q.kind == USUAL && w > 0 && w < 1);
      after += up && localtime(&now)->tm_hour < 2;
      wrongUp += fabs(al - RISES) > 0.05 && up != (al > RISES);
    }
  check(!wrongUp && after > 100, "whether the sun is up right now is right at every moment, also after midnight in Alaska");
  zone("EST5EDT,M3.2.0,M11.1.0");
  const float tokyo = 139.7f;  // looked at from New York: the day that Tokyo has right now
  ok = true;
  for (int h = 0; h < 48; h++) { const time_t now = here(2027, 1, 5, 0) + h * 3600; ok &= llabs(sunDay(dayFor(now, tokyo), 35.7f, tokyo).noon - now) <= 43300; }
  check(ok, "a town on the other side of the world gets the day it has right now");

  // ---------------------------------------------------------------- the moon: moments everybody can look up, most of them eclipses
  struct P { int y, m, d, h, mi; bool full; };
  static const P KNOWN[] = {{2000, 1, 6, 18, 14, false}, {2000, 1, 21, 4, 40, true}, {2017, 8, 21, 18, 30, false}, {2024, 1, 25, 17, 54, true}, {2024, 4, 8, 18, 21, false}, {2025, 3, 14, 6, 55, true}, {2025, 3, 29, 10, 58, false}, {2025, 9, 7, 18, 9, true},
                            {2025, 9, 21, 19, 54, false}, {2026, 1, 3, 10, 3, true}, {2026, 2, 17, 12, 1, false}, {2026, 3, 3, 11, 38, true}, {2026, 8, 12, 17, 37, false}, {2026, 8, 28, 4, 18, true}, {2027, 8, 2, 10, 5, false}, {2028, 12, 31, 16, 48, true}};
  double late = 0;
  ok = true;
  for (const P& p : KNOWN) {
    const int64_t at = utc(p.y, p.m, p.d, p.h, p.mi);
    const Moon m = moonAt(at - 3 * 86400), on = moonAt(at + 600);
    late = std::max(late, fabs(double((p.full ? m.nextFull : m.nextNew) - at)));
    ok &= !strcmp(on.name, p.full ? "Full moon" : "New moon") && (p.full ? on.lit > 0.98f : on.lit < 0.02f);
  }
  printf("      %d printed full and new moons: at most %.0f s off\n", (int)(sizeof KNOWN / sizeof *KNOWN), late);
  check(late < 180 && ok, "known full and new moons are within three minutes");
  double off = 0, offLit = 0;
  int wrongName = 0;
  zone("UTC0");
  for (int k = 0; k < 500; k++) {
    const int64_t now = utc(2024, 1, 1) + (int64_t)k * 1010003 / 2;  // every 5.8 days until 2031
    const Moon m = moonAt(now);
    off = std::max({off, fabs(exact::phase(m.nextNew, 0) - m.nextNew), fabs(exact::phase(m.nextFull, 180) - m.nextFull), fabs(exact::phase(m.lastNew, 0) - m.lastNew)});
    offLit = std::max(offLit, fabs(exact::lit(now) - m.lit));
    const double e = fmod(exact::apart(now) + 36000000, 360);
    const std::string name = m.name;
    if (m.lastNew > now || m.nextNew <= now || m.nextFull <= now || m.waxing != (e < 180) || m.age < 0 || m.age > 29.9f) wrongName++;
    const bool newish = e < 16 || e > 344, fullish = fabs(e - 180) < 16;
    if (e > 20 && e < 70 && name != "Waxing crescent") wrongName++;
    if (e > 87 && e < 93 && name != "First quarter") wrongName++;
    if (e > 110 && e < 160 && name != "Waxing gibbous") wrongName++;
    if (e > 200 && e < 250 && name != "Waning gibbous") wrongName++;
    if (e > 267 && e < 273 && name != "Last quarter") wrongName++;
    if (e > 290 && e < 340 && name != "Waning crescent") wrongName++;
    if ((name == "New moon" && !newish) || (name == "Full moon" && !fullish)) wrongName++;
  }
  printf("      seven years: new and full moons at most %.0f s off, the lit part at most %.1f %%\n", off, offLit * 100);
  check(off < 120 && offLit < 0.01, "against the exact way: two minutes, and one percent of light");
  check(!wrongName, "the names fit where the moon is");
  float a, b;
  Moon m;
  m.lit = 0.25f, m.waxing = true;
  litLine(m, 0, a, b);
  check(fabsf(a - 0.5f) < 1e-5f && b == 1, "a waxing crescent is lit on the right, a quarter of the way in");
  m.lit = 0.75f, m.waxing = false;
  litLine(m, 0, a, b);
  check(a == -1 && fabsf(b - 0.5f) < 1e-5f, "a waning gibbous on the left");
  double area = 0;
  for (int i = -500; i <= 500; i++) { litLine(m, i / 500.0f, a, b); area += (b - a) / 500; }
  check(fabs(area / M_PI - 0.75) < 0.002, "and three quarters of the circle are lit");

  // ---------------------------------------------------------------- places
  static const char* const ZONES[] = {"HST10", "AKST9AKDT,M3.2.0,M11.1.0", "PST8PDT,M3.2.0,M11.1.0", "MST7MDT,M3.2.0,M11.1.0", "MST7", "CST6CDT,M3.2.0,M11.1.0", "EST5EDT,M3.2.0,M11.1.0", "AST4ADT,M3.2.0,M11.1.0", "<-03>3", "GMT0BST,M3.5.0/1,M10.5.0",
                                      "CET-1CEST,M3.5.0,M10.5.0/3", "EET-2EEST,M3.5.0/3,M10.5.0/4", "IST-5:30", "CST-8", "JST-9", "AEST-10AEDT,M10.1.0,M4.1.0/3", "NZST-12NZDT,M9.5.0,M4.1.0/3"};
  ok = true;
  for (const char* z : ZONES) {  // all of Settings but UTC
    const City* c = cityOf(z);
    if (!c) { ok = false; continue; }
    zone(z);
    const Sun q = sunDay(dayFor(here(2027, 1, 15), c->lon), c->lat, c->lon);
    ok &= mins(q.noon, 12, 15, 80) && q.kind == USUAL;  // the sun is highest around noon there, so nothing is mixed up
  }
  check(ok, "every zone in Settings has its city, and there noon is around twelve");
  check(!strcmp(cityOf("MST7")->name, "Phoenix") && !strcmp(cityOf("MST7MDT,M3.2.0,M11.1.0")->name, "Denver"), "Phoenix is not Denver");
  check(!cityOf("UTC0") && !cityOf("") && !cityOf("<+03>-3") && !cityOf("MST7MDTX") && !cityOf(","), "no guess where one would be wrong");

  printf(bad ? "%d FAILED\n" : "all good\n", bad);
  return bad != 0;
}
