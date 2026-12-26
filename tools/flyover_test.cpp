// Tries toolkit/src/flyover_core.h on made-up skies: planes, engines, wind, streets and flight data with all their faults, over many seeds.
// Build and run (Git Bash):
//   ~/.local/bin/uv.exe tool run --from ziglang python-zig c++ -std=c++17 -O2 tools/flyover_test.cpp -o flyover_test.exe
//   ./flyover_test.exe [pass|false|place|demo|all] [seeds]    pass and false leave pass.csv and false.csv in the current folder
// Words after the seeds change "place": near = only flights within 30 km, coarse = the solver as the device runs it, fine = the
// finder as the phone runs it, harsh = wrong temperature, clock and ground height, turns = the planes turn while they are heard,
// baro = the passing planes tell only their pressure height, mlat = their positions are worked out from the ground. With a number:
// outside=5000 m past the circle, moved=500 m before the last plane, off=100 m wrong positions nobody says are wrong,
// wander=3 thousandths the engines hunt by, km=30 the only circle to try. "false" knows roads = fast roads some way off.
//   ./flyover_test.exe job <seed> <file> [x]    writes the block the phone would get and prints the answer, to compare with WebAssembly
#include "../toolkit/src/flyover_core.h"
#include <atomic>
#include <chrono>
#include <math.h>
#include <mutex>
#include <random>
#include <stdio.h>
#include <string>
#include <thread>
#include <vector>

using std::vector;
constexpr double PI2 = 6.283185307179586;

struct Rng {
  std::mt19937_64 g;
  explicit Rng(uint64_t s) : g(s * 0x9E3779B97F4A7C15ull + 77) {}
  double u(double a = 0, double b = 1) { return a + (b - a) * (g() >> 11) * 0x1.0p-53; }
  double n(double m = 0, double s = 1) { return m + s * sqrt(-2 * log(u() + 1e-300)) * cos(PI2 * u()); }
  int i(int a, int b) { return a + (int)(g() % (uint64_t)(b - a + 1)); }
  bool p(double x) { return u() < x; }
};
struct Fast {  // cheap noise for the sample loops
  uint32_t s;
  float operator()() { s = s * 1664525u + 1013904223u; return (int32_t)s * 4.6566e-10f; }  // -1 .. 1
};

// ---------------------------------------------------------------- the sky. East, north, up in metres from the microphone
struct V3 { double x, y, z; };
struct Air {
  double x0, y0, z0, dir, v, climb = 0, turn = 0, turnAt = 1e9, turnEnd = 1e9;  // where at t = 0, course in radians from north, turn in rad/s
  V3 at(double t) const {
    double x = x0, y = y0, d = dir;
    double a = std::min(t, turnAt);
    x += sin(d) * v * a; y += cos(d) * v * a;
    if (t > turnAt) {
      double e = std::min(t, turnEnd) - turnAt, w = turn;
      x += v / w * (cos(d) - cos(d + w * e)); y += v / w * (sin(d + w * e) - sin(d));
      d += w * e;
      if (t > turnEnd) x += sin(d) * v * (t - turnEnd), y += cos(d) * v * (t - turnEnd);
    }
    return {x, y, z0 + climb * t};
  }
  V3 vel(double t) const {
    double d = dir + (t > turnAt ? turn * (std::min(t, turnEnd) - turnAt) : 0);
    return {sin(d) * v, cos(d) * v, climb};
  }
};
static double len(V3 a) { return sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }

enum Engine { PROP, TURBOPROP, HELI, JET };
struct Plane {
  Air air;
  Engine kind = PROP;
  double f0 = 80, level = 76;       // lowest tone, and the loudest tone at 300 m in dB
  double drift = 0, wander = 0.001;
  vector<double> amp;               // of each overtone, dB below the loudest
  double wide = 60;                 // its rushing noise at 300 m, dB per Hz at 100 Hz
  std::string type = "C172", cat = "A1";
  bool inFeed = true;
  uint32_t hex = 0;
};
struct Place {                      // the microphone's surroundings
  double noise = 34;                // dB per Hz at 100 Hz
  double gust = 6, mic = 1.3, tempC = 15, windX = 0, windY = 0;
  bool hum = false, cars = false, talk = false, music = false, mower = false, siren = false, fridge = false, bike = false, road = false;
};

static Plane makePlane(Rng& r, double dist, double tc, int kind = -1) {
  Plane p;
  double k = r.u();
  p.kind = kind >= 0 ? (Engine)kind : k < 0.8 ? PROP : k < 0.95 ? TURBOPROP : HELI;
  double v, blades, rpm;
  if (p.kind == PROP) {
    v = r.u(42, 75); blades = r.p(0.65) ? 2 : r.p(0.8) ? 3 : 4; rpm = r.u(2050, 2700); p.level = r.n(76, 4); p.type = r.p(0.5) ? "C172" : r.p(0.5) ? "P28A" : "SR22";
  } else if (p.kind == TURBOPROP) {
    v = r.u(70, 130); blades = r.i(4, 6); rpm = r.u(1000, 1700); p.level = r.n(77, 4); p.type = r.p(0.5) ? "BE20" : "C208";
  } else if (p.kind == HELI) {
    v = r.u(45, 70); blades = 2; rpm = r.u(2000, 2600); p.level = r.n(75, 4); p.type = "R44"; p.cat = "A7";
  } else {
    v = r.u(75, 130); blades = 1; rpm = r.u(3000, 6000); p.level = r.n(60, 5); p.type = "B738"; p.cat = "A3"; p.wide = r.n(62, 4);
  }
  p.f0 = blades * rpm / 60;
  double roll = p.kind == HELI ? r.u(4, 9) : r.u(2.5, 6);
  for (int h = 0; h < 10; h++) p.amp.push_back(std::min(0.0, -roll * h + r.n(0, 3)) - (h ? 0 : r.p(0.3) ? r.u(3, 10) : 0));
  p.drift = r.n(0, 0.003) / 60;
  p.wander = r.u(0.0003, 0.002);
  p.wide += p.kind == JET ? 0 : -22;
  double top = p.kind == JET ? 0.95 : 0.98, hmin = std::min(dist * 0.6, 250.0), h = r.u(hmin, std::min(dist * top, p.kind == JET ? 3000.0 : 2200.0));
  double flat = sqrt(std::max(dist * dist - h * h, 1.0)) * (r.p(0.5) ? 1 : -1);
  p.air.dir = r.u(0, PI2);
  p.air.v = v;
  p.air.climb = r.p(0.7) ? 0 : r.n(0, 2.5);
  double tClosest = tc - dist / 340;
  p.air.x0 = cos(p.air.dir) * flat - sin(p.air.dir) * v * tClosest;
  p.air.y0 = -sin(p.air.dir) * flat - cos(p.air.dir) * v * tClosest;
  p.air.z0 = h - p.air.climb * tClosest;
  p.hex = 0xA00000 + r.i(0, 0xFFFFF);
  return p;
}

// Slow wandering value with a memory of tau seconds
struct Wander {
  double v = 0, a, s;
  Wander(double tau, double sigma, double dt, Rng& r) : a(exp(-dt / tau)), s(sigma * sqrt(1 - a * a)) { v = r.n(0, sigma); }
  double next(Rng& r) { return v = v * a + s * r.n(); }
};

constexpr int CTRL = 320;                       // samples between two control points, 20 ms
constexpr double TICK = CTRL / 16000.0;
static double micOf(double db) { return 1036.0 * pow(10, (db - 94) / 20) * 1.41421356; }  // sound level of a tone to its height in the samples

// Adds a moving tone source (plane, car) to the sound
static void addSource(vector<float>& out, const Air& a, double f0, const vector<double>& amp, double level, double drift, double wander, double fade, double wide, const Place& pl, Rng& r) {
  int n = (int)out.size() / CTRL, H = (int)amp.size();
  Wander rpm(6, wander, TICK, r), gust(0.35, 0.0006, TICK, r);
  vector<Wander> f;
  for (int h = 0; h < H; h++) f.emplace_back(0.8, fade, TICK, r);
  double extra = 0, lastTe = -1e9, lastPhase = 0;
  vector<float> A(H, 0), ph(H);
  for (auto& x : ph) x = r.u(0, PI2);
  Fast noise{(uint32_t)r.g()};
  float lp = 0, wideNow = 0;
  for (int i = 0; i <= n; i++) {
    double t = i * TICK, te = t;
    V3 p{};
    double c = 340, d = 1;
    for (int k = 0; k < 6; k++) {
      p = a.at(te);
      d = len(p);
      c = 331.3 + 0.606 * pl.tempC - (p.x * pl.windX + p.y * pl.windY) / d * 0.75;  // wind carries the sound (it comes from p to us)
      te = t - d / c;
    }
    double rate = 1 + drift * te + rpm.next(r);
    if (lastTe < -1e8) lastTe = te - TICK;
    extra += (te - lastTe) * rate;
    lastTe = te;
    double phase = PI2 * f0 * extra + PI2 * f0 * gust.next(r) * 0.3;
    double up = p.z / d, along = (p.x * a.vel(te).x + p.y * a.vel(te).y) / d / a.v;  // -1: coming straight at us
    double ahead = -2.5 * along * along + 1.5 * (-along);  // a propeller is loudest in its own plane and a little ahead of it
    vector<float> B(H);
    for (int h = 0; h < H; h++) {
      double hz = f0 * (h + 1), air = hz < 150 ? 0.4 : hz < 300 ? 1.2 : 2.6;
      double db = level + amp[h] - 20 * log10(std::max(d, 5.0) / 300) - air * d / 1000 + ahead + f[h].next(r);
      double delay = 2 * pl.mic * up / c, R = 0.7;  // the echo from the ground
      double g = sqrt(1 + R * R + 2 * R * cos(PI2 * hz * delay)) / 1.3;
      B[h] = (float)(micOf(db) * g);
    }
    float w1 = (float)(micOf(wide - 20 * log10(std::max(d, 5.0) / 300) - 1.0 * d / 1000 + ahead * 0.5) * 60);
    if (i) {
      int o = (i - 1) * CTRL;
      double dp = (phase - lastPhase) / CTRL;
      for (int h = 0; h < H; h++) {
        if (f0 * (h + 1) > 7000) continue;
        double s0 = lastPhase * (h + 1) + ph[h], st = dp * (h + 1);
        float cr = (float)cos(st), sr = (float)sin(st), x = (float)cos(s0), y = (float)sin(s0), g = A[h], dg = (B[h] - A[h]) / CTRL;
        for (int k = 0; k < CTRL; k++) {
          out[o + k] += y * g;
          g += dg;
          float nx = x * cr - y * sr;
          y = x * sr + y * cr;
          x = nx;
        }
      }
      for (int k = 0; k < CTRL; k++) {
        lp += 0.12f * (noise() - lp);
        out[o + k] += lp * (wideNow + (w1 - wideNow) * k / CTRL);
      }
    }
    wideNow = w1;
    A = B;
    lastPhase = phase;
  }
}

// A tone source that stands still, pitch and loudness given for each tick
template <class F> static void addTone(vector<float>& out, int H, double roll, Rng& r, F f) {
  int n = (int)out.size() / CTRL;
  vector<double> ph(H);
  for (auto& x : ph) x = r.u(0, PI2);
  double lastA = 0;
  for (int i = 0; i < n; i++) {
    double hz = 0, db = -99;
    f(i * TICK, hz, db);
    double A = db > -50 ? micOf(db) : 0;
    for (int h = 0; h < H; h++) {
      double st = PI2 * hz * (h + 1) / 16000, g = pow(10, -roll * h / 20);
      if (hz * (h + 1) > 7000 || (A == 0 && lastA == 0)) { ph[h] += st * CTRL; continue; }
      float cr = (float)cos(st), sr = (float)sin(st), x = (float)cos(ph[h]), y = (float)sin(ph[h]), a = (float)(lastA * g), da = (float)((A - lastA) * g / CTRL);
      for (int k = 0; k < CTRL; k++) {
        out[i * CTRL + k] += y * a;
        a += da;
        float nx = x * cr - y * sr;
        y = x * sr + y * cr;
        x = nx;
      }
      ph[h] = fmod(ph[h] + st * CTRL, PI2);
    }
    lastA = A;
  }
}

static vector<int16_t> record(const vector<Plane>& planes, const Place& pl, double secs, Rng& r) {
  int n = (int)(secs * 16000) / CTRL * CTRL;
  vector<float> x(n, 0.0f);
  for (auto& p : planes) addSource(x, p.air, p.f0, p.amp, p.level, p.drift, p.wander, 4, p.wide, pl, r);
  if (pl.hum) {
    double lv = pl.noise + r.u(5, 25), f = r.p(0.8) ? 60 : 59.1;
    addTone(x, 8, r.u(1, 5), r, [&](double, double& hz, double& db) { hz = f; db = lv; });
  }
  if (pl.fridge) {  // on and off
    double lv = pl.noise + r.u(5, 22), f = r.u(45, 130), on = r.u(0, secs), off = on + r.u(20, 200);
    Wander w(20, 0.002, TICK, r);
    addTone(x, 6, 4, r, [&](double t, double& hz, double& db) { hz = f * (1 + w.next(r) - 0.03 * exp(-(t - on) / 2)); db = t > on && t < off ? lv : -99; });
  }
  if (pl.mower) {  // a small engine whose speed hunts around
    double lv = pl.noise + r.u(5, 25), f = r.u(45, 110), on = r.u(-60, secs / 2), off = on + r.u(30, 200);
    Wander w(r.u(2, 12), r.u(0.01, 0.06), TICK, r), v(3, 4, TICK, r);
    addTone(x, 8, 3, r, [&](double t, double& hz, double& db) { hz = f * (1 + w.next(r)); db = t > on && t < off ? lv + v.next(r) : -99; });
  }
  if (pl.bike)  // pulls away, changes gear, slows down
    for (double t0 = r.u(5, 60); t0 < secs; t0 += r.u(30, 120)) {
      double lv = pl.noise + r.u(10, 28), f = r.u(60, 150), dur = r.u(5, 14), slow = r.u(1, 5);
      addTone(x, 7, 3, r, [&](double t, double& hz, double& db) {
        double s = t - t0;
        hz = f * (s < dur ? 0.7 + 0.5 * fmod(s, 2.5) / 2.5 : 0.95 * exp(-(s - dur) / 8 / slow));
        db = s > 0 && s < dur + 3 * slow ? lv - 14 * fabs(s - dur) / dur : -99;
      });
    }
  if (pl.cars)
    for (double t0 = r.u(0, 40); t0 < secs; t0 += r.u(8, 60)) {
      Air a{};
      double d = r.u(6, 60), v = r.u(8, 30);
      a.dir = r.u(0, PI2);
      a.v = v;
      a.x0 = cos(a.dir) * d - sin(a.dir) * v * t0;
      a.y0 = -sin(a.dir) * d - cos(a.dir) * v * t0;
      a.z0 = 0.5;
      vector<double> amp;
      for (int h = 0; h < 7; h++) amp.push_back(std::min(0.0, -3.0 * h + r.n(0, 4)));
      addSource(x, a, r.u(45, 110), amp, r.p(0.4) ? r.u(30, 48) : r.u(12, 30), 0, 0.004, 3, r.u(18, 32), pl, r);
    }
  if (pl.road)  // lorries and motorbikes at full speed, some way off
    for (double t0 = r.u(0, 60); t0 < secs; t0 += r.u(40, 150)) {
      Air a{};
      double d = exp(r.u(log(60), log(500))), v = r.u(27, 50);
      a.dir = r.u(0, PI2);
      a.v = v;
      a.x0 = cos(a.dir) * d - sin(a.dir) * v * t0;
      a.y0 = -sin(a.dir) * d - cos(a.dir) * v * t0;
      a.z0 = 0.5;
      vector<double> amp;
      for (int h = 0; h < 8; h++) amp.push_back(std::min(0.0, -3.0 * h + r.n(0, 4)));
      addSource(x, a, r.u(45, 150), amp, r.u(48, 68), 0, r.u(0.0005, 0.003), 3, r.u(20, 35), pl, r);
    }
  if (pl.talk) {
    double f = r.p(0.5) ? r.u(95, 140) : r.u(170, 240), next = 0, end = 0, f1 = f, slope = 0, lv = pl.noise + r.u(8, 24);
    addTone(x, 8, 2.5, r, [&](double t, double& hz, double& db) {
      if (t > next) { end = t + r.u(0.12, 0.5); next = end + (r.p(0.15) ? r.u(0.5, 3) : r.u(0.03, 0.15)); f1 = f * r.u(0.85, 1.25); slope = r.n(-0.15, 0.3); }
      hz = f1 * (1 + slope * (t - end)); db = t < end ? lv : -99;
    });
  }
  if (pl.music)
    for (int v = 0; v < 3; v++) {
      double beat = r.u(0.25, 0.6), next = 0, f = 110, glide = 0, lv = pl.noise + r.u(8, 24), from = 0;
      int base = r.i(30, 55) + 7 * v;
      addTone(x, 5, 5, r, [&](double t, double& hz, double& db) {
        if (t > next) { static const int S[] = {0, 2, 4, 5, 7, 9, 11, 12}; next = t + beat * r.i(1, 4); from = t; f = 440 * pow(2, (base + S[r.i(0, 7)] - 69) / 12.0); glide = r.p(0.15) ? r.n(0, 0.1) : 0; }
        hz = f * exp(glide * (t - from)) * (1 + 0.004 * sin(PI2 * 5.5 * t)); db = lv - 6 * (t - from);
      });
    }
  if (pl.siren) {
    double on = r.u(0, secs), lv = pl.noise + r.u(10, 30), per = r.u(3, 6);
    addTone(x, 4, 8, r, [&](double t, double& hz, double& db) { hz = 1000 + 500 * sin(PI2 * t / per); db = t > on && t < on + 40 ? lv - 0.02 * (t - on - 20) * (t - on - 20) : -99; });
  }
  // the air itself: louder towards the low end, with gusts, and the microphone's own hiss
  Fast a{(uint32_t)r.g()}, b{(uint32_t)r.g()}, m{(uint32_t)r.g()};
  Wander g1(1.5, pl.gust / 2, TICK, r), g2(8, pl.gust / 3, TICK, r);
  double k = 0.5 * micOf(pl.noise) * sqrt(3.0) * sqrt(16000 / 2.0);  // dB per Hz to uniform samples
  float brown = 0, low = 0, hiss = (float)(micOf(-10) * sqrt(8000.0));
  vector<int16_t> out(n);
  double dc = 40;
  float g0 = 1, w0 = 0;
  for (int i = 0; i < n / CTRL; i++) {
    float g = (float)pow(10, (g1.next(r) * 0.3 + g2.next(r) * 0.5) / 20), w = (float)pow(10, (g1.v + g2.v) / 20 * 1.6);
    for (int q = 0; q < CTRL; q++) {
      float f = (float)q / CTRL, gg = g0 + (g - g0) * f, ww = w0 + (w - w0) * f;
      brown += 0.0385f * (a() - brown);  // -3 dB at 100 Hz, falling from there on
      low += 0.006f * (b() - low);       // wind on the microphone, below 20 Hz mostly
      float v = x[i * CTRL + q] + (float)(k * 1.41 * (brown * gg + 0.05f * a() + low * ww * pl.gust * 0.3f)) + hiss * m() + (float)dc;
      out[i * CTRL + q] = (int16_t)lroundf(fly::clampf(v, -32767, 32767));
    }
    g0 = g; w0 = w;
  }
  return out;
}

static fly::Ear* listen(const vector<int16_t>& x, double t0, int cols = fly::COLS) {
  auto* e = new fly::Ear;
  e->begin(cols);
  for (size_t i = 0; i < x.size(); i += 256) {
    int n = (int)std::min<size_t>(256, x.size() - i);
    e->push(&x[i], n, t0 + (double)(i + n) / 16000);
  }
  return e;
}

template <class F> static void parallel(int n, F f) {
  std::atomic<int> next{0};
  vector<std::thread> t;
  int k = std::max(1, (int)std::thread::hardware_concurrency() - 2);
  for (int i = 0; i < k; i++) t.emplace_back([&] { for (int j; (j = next++) < n;) f(j); });
  for (auto& x : t) x.join();
}
static double pct(vector<double> v, double q) {
  if (v.empty()) return NAN;
  std::sort(v.begin(), v.end());
  return v[std::min(v.size() - 1, (size_t)(q * v.size()))];
}
static Place makePlace(Rng& r, bool busy) {
  Place p;
  p.noise = r.u(26, 42);
  p.gust = r.u(2, 9);
  p.tempC = r.n(15, 9);
  double w = fabs(r.n(0, 5)), d = r.u(0, PI2);
  p.windX = w * cos(d); p.windY = w * sin(d);
  p.hum = r.p(0.4);
  p.cars = r.p(busy ? 0.7 : 0.4);
  p.talk = r.p(busy ? 0.35 : 0.15);
  p.music = r.p(busy ? 0.2 : 0.05);
  p.fridge = r.p(0.2);
  p.mower = r.p(busy ? 0.15 : 0.05);
  p.siren = r.p(busy ? 0.1 : 0.03);
  p.bike = r.p(busy ? 0.2 : 0.05);
  return p;
}

static void passes(int seeds) {
  const double band[][2] = {{300, 500}, {500, 1000}, {1000, 2000}, {2000, 3000}, {3000, 4500}, {4500, 6000}};
  printf("%-22s %6s %7s %7s %7s %7s %7s %7s  %s\n", "propeller passes", "seen", "tc s", "speed%", "dist%", "tc p90", "spd p90", "dst p90", "in 1 sigma: tc speed dist");
  std::mutex m;
  FILE* f = fopen("pass.csv", "w");
  for (int k = 0; k < 7; k++) {
    vector<double> et, ev, ed;
    int seen = 0, in[3] = {};
    parallel(seeds, [&](int s) {
      Rng r(1000 * k + s);
      const double* b = k < 6 ? band[k] : band[1];
      double d = r.u(b[0], b[1]) * (k == 6 ? 2 : 1), tc = r.u(100, 140);
      Plane p = makePlane(r, d, tc, k == 6 ? JET : -1);
      Place pl = makePlace(r, false);
      auto x = record({p}, pl, 240, r);
      auto* e = listen(x, 0);
      static thread_local fly::Finder fi;
      fi.begin(e->sound());
      while (!fi.step()) {}
      delete e;
      // the truth: closest moment by looking
      double best = 1e9, te = 0;
      for (double t = tc - 40; t < tc + 20; t += 0.05) { double q = len(p.air.at(t)); if (q < best) best = q, te = t; }
      double c = 331.3 + 0.606 * pl.tempC, v = len(p.air.vel(te));
      std::lock_guard<std::mutex> g(m);
      bool hit = false;
      for (int i = 0; i < fi.found; i++) {
        auto& q = fi.pass[i];
        bool ok = fabs(q.tc - te - best / c) < 4 + 0.1 * best / v && fabs(q.mach * c / v - 1) < 0.4;
        fprintf(f, "%d,%d,%d,%g,%g,%g,%g,%g,%g,%g,%g,%g,%g,%d,%d\n", k, s, ok, best, q.power, q.cover, q.bend, q.rms, q.sTc, q.sMach, q.sTau, q.mach, q.tau, q.n, q.kind);
        if (!ok || hit) continue;
        hit = true;
        double a = q.tc - te - best / c, bb = q.mach * c / v - 1, cc = q.far((float)c) / best - 1;
        et.push_back(fabs(a)); ev.push_back(fabs(bb) * 100); ed.push_back(fabs(cc) * 100);
        in[0] += fabs(a) < q.sTc; in[1] += fabs(bb) < q.sMach; in[2] += fabs(q.tau * v / best - 1) < q.sTau;
      }
      seen += hit;
    });
    char name[40];
    snprintf(name, sizeof name, k < 6 ? "%.1f to %.1f km" : "jets, 1 to 2 km", band[k % 6][0] / 1000, band[k % 6][1] / 1000);
    int h = std::max(1, seen);
    printf("%-22s %5d%% %7.2f %7.1f %7.1f %7.2f %7.1f %7.1f  %d%% %d%% %d%%\n", name, 100 * seen / seeds, pct(et, .5), pct(ev, .5), pct(ed, .5), pct(et, .9), pct(ev, .9), pct(ed, .9), 100 * in[0] / h, 100 * in[1] / h, 100 * in[2] / h);
    fflush(stdout);
  }
  fclose(f);
}

static bool near30 = false, coarse = false, finest = false, harsh = false, turns = false;  // the device's quick setting; clock, weather and heights worse than the solver believes
static bool baroOnly = false, mlat = false, roads = false;
static double outside = 0, moved = 0, wrongBy = 0, wander = 0, onlyKm = 0;

// Hours of streets, voices, music, engines and hum, and not one plane
static void nothing(int hours) {
  int n = hours * 15, bins[11] = {}, cars = 0, road[11] = {};
  std::mutex m;
  FILE* f = fopen("false.csv", "w");
  parallel(n, [&](int s) {
    Rng r(900000 + s);
    Place pl = makePlace(r, true);
    pl.road = roads;
    auto x = record({}, pl, 240, r);
    auto* e = listen(x, 0);
    static thread_local fly::Finder fi;
    fi.begin(e->sound());
    while (!fi.step()) {}
    delete e;
    std::lock_guard<std::mutex> g(m);
    for (int i = 0; i < fi.found; i++) {
      auto& q = fi.pass[i];
      if (q.kind == fly::Pass::NOT_PLANE) { cars++; continue; }
      (q.road() ? road : bins)[q.sure / 10]++;
      fprintf(f, "%d,%d,0,0,%g,%g,%g,%g,%g,%g,%g,%g,%g,%d,%d%d%d%d%d%d%d%d\n", 9, s, q.power, q.cover, q.bend, q.rms, q.sTc, q.sMach, q.sTau, q.mach, q.tau, q.n, pl.cars, pl.talk, pl.music, pl.mower, pl.siren, pl.bike, pl.fridge, pl.hum);
    }
  });
  fclose(f);
  printf("%d hours without a plane: %d called \"not a plane\". Called a plane by mistake, by how sure:", hours, cars);
  for (int i = 0; i < 11; i++) if (bins[i]) printf("  %d%%: %d", i * 10, bins[i]);
  printf("  \"a plane or a fast vehicle\":");
  for (int i = 0; i < 11; i++) if (road[i]) printf("  %d%%: %d", i * 10, road[i]);
  printf("\n");
}

// ---------------------------------------------------------------- the flight service, with its faults
struct Globe {  // metres around the microphone to degrees, by way of the whole Earth (the core does it differently)
  double la, lo, h0, o[3];
  static void ecef(double la, double lo, double h, double* p) {
    double e = 0.00669437999014, s = sin(la), n = 6378137 / sqrt(1 - e * s * s);
    p[0] = (n + h) * cos(la) * cos(lo); p[1] = (n + h) * cos(la) * sin(lo); p[2] = (n * (1 - e) + h) * s;
  }
  Globe(double lat, double lon, double h) : la(lat * PI2 / 360), lo(lon * PI2 / 360), h0(h) { ecef(la, lo, h, o); }
  void at(V3 v, double& lat, double& lon, double& h) const {
    double sl = sin(la), cl = cos(la), so = sin(lo), co = cos(lo);
    double x = o[0] - so * v.x - sl * co * v.y + cl * co * v.z, y = o[1] + co * v.x - sl * so * v.y + cl * so * v.z, z = o[2] + cl * v.y + sl * v.z, e = 0.00669437999014, p = sqrt(x * x + y * y);
    double f = atan2(z, p * (1 - e));
    for (int i = 0; i < 5; i++) { double n = 6378137 / sqrt(1 - e * sin(f) * sin(f)); h = p / cos(f) - n; f = atan2(z, p * (1 - e * n / (n + h))); }
    lat = f * 360 / PI2; lon = atan2(y, x) * 360 / PI2;
  }
};
struct Told {  // how well one plane is received, and how good what it says is
  double quiet = -1, bias = 0, last = -1e9, ox = 0, oy = 0;
  int nac = 9;
  bool geom = true, mlat = false;
};
static std::string answer(const vector<Plane>& ps, vector<Told>& told, const Globe& g, double t, double epoch, double lag, double gap, double qnh, double warm, Rng& r) {
  std::string s = "{\"ac\":[";
  char b[700];
  bool any = false;
  for (size_t i = 0; i < ps.size(); i++) {
    auto& p = ps[i];
    auto& q = told[i];
    if (!p.inFeed) continue;
    if (t > q.quiet) { if (r.p(0.03)) q.quiet = t + r.u(8, 40); else q.last = t - r.u(0.1, 1) - (r.p(0.2) ? r.u(0, 4) : 0); }
    double at = q.last, lat, lon, h;
    if (t - at > 60) continue;
    V3 v = p.air.at(at), w = p.air.vel(at);
    v.x += r.n(0, 6) + q.ox; v.y += r.n(0, 6) + q.oy;
    g.at(v, lat, lon, h);
    double course = atan2(w.x, w.y) * 360 / PI2, seen = t - at + r.n(0, 0.2) + lag;
    std::string alt;
    if (q.geom) { snprintf(b, sizeof b, "\"alt_geom\":%d,", (int)lround((h + gap + q.bias) / 0.3048 / 25) * 25); alt = b; }
    if (q.nac >= 0) { snprintf(b, sizeof b, "\"nac_p\":%d,", q.nac); alt += b; }
    snprintf(b, sizeof b, "%s{\"hex\":\"%06x\",\"type\":\"%s\",\"flight\":\"N%05d \",\"r\":\"N1\",\"t\":\"%s\",\"alt_baro\":%d,%s\"gs\":%.1f,\"track\":%.2f,\"baro_rate\":%d,\"squawk\":\"1200\",\"category\":\"%s\",\"lat\":%.6f,\"lon\":%.6f,\"nic\":8,\"mlat\":[],\"tisb\":[],\"seen_pos\":%.3f,\"seen\":0.1,\"rssi\":-12.3}",
      any ? ",\n" : "\n", p.hex, q.mlat ? "mlat" : "adsb_icao", p.hex & 0xFFFF, p.type.c_str(), (int)lround((h / (1 + warm) + q.bias + qnh) / 0.3048 / 25) * 25, alt.c_str(), sqrt(w.x * w.x + w.y * w.y) / 0.514444, course < 0 ? course + 360 : course, (int)lround(w.z / 0.00508 / 64) * 64, p.cat.c_str(), lat, lon, std::max(0.0, seen));
    s += b;
    any = true;
  }
  snprintf(b, sizeof b, "\n],\"msg\":\"No error\",\"now\":%.0f,\"total\":%d,\"ctime\":0,\"ptime\":0}", (epoch + t) * 1000, (int)ps.size());
  return s + b;
}

struct Case { fly::Solver::State state; double err, weight, r68, r95; int passes, heard, looks, planes, truthRank; vector<fly::Spot> spots; vector<double> off; double ms, unknown; bool odd, outside; };

// A whole evening: n planes past one place, one after the other, sound and flight data for each
static Case evening(int seed, int n, double d0, double d1, double radius, std::string* job = nullptr) {
  Rng r(seed);
  Case c{};
  Place pl = makePlace(r, false);
  double lat0 = r.u(26, 49), lon0 = r.u(-122, -70), ground = r.u(0, 900), hx = r.u(-0.01, 0.01), hy = r.u(-0.01, 0.01);
  double rr = outside ? radius + outside : radius * sqrt(r.u()) * 0.98, ra = r.u(0, PI2), mx = rr * cos(ra), my = rr * sin(ra), lat, lon, h, gap = fly::seaGap(lat0, lon0) + r.n(0, 6);
  Globe(lat0, lon0, 0).at({mx, my, 0}, lat, lon, h);
  Globe g(lat, lon, ground + 1.5);
  fly::Solver so;
  fly::Area a;
  a.lat = lat0; a.lon = lon0; a.radius = (float)radius; a.ground = (float)ground; a.tempC = (float)(pl.tempC + r.n(0, harsh ? 9 : 3));
  so.begin(a, !coarse);
  for (int i = 0; i < 8; i++)
    for (int k = 0; k < 8; k++) {
      double u = (i - 3.5) / 3.5 * radius, v = (k - 3.5) / 3.5 * radius, la, lo, hh;
      Globe(lat0, lon0, 0).at({u, v, 0}, la, lo, hh);
      so.land(la, lo, (float)(ground + hx * (u - mx) * 0.3 + hy * (v - my) * 0.3 + r.n(0, 8)));
    }
  double off = r.n(0, harsh ? 0.9 : 0.3), qnh = r.n(0, 60), warm = (pl.tempC - 15 + 0.0065 * ground) / 288;
  for (int k = 0; k < n; k++) {
    double epoch = 1.76e9 + 3000 * k, d = r.u(d0, d1), tc = r.u(100, 140);
    if (moved && k == n - 1) {
      double b = r.u(0, PI2);
      mx += moved * sin(b); my += moved * cos(b);
      Globe(lat0, lon0, 0).at({mx, my, 0}, lat, lon, h);
      g = Globe(lat, lon, ground + 1.5);
    }
    vector<Plane> ps{makePlane(r, d, tc)};
    ps[0].inFeed = !r.p(0.12);
    if (turns) { double at = r.u(tc - 60, tc + 40); ps[0].air.turn = r.n(0, 0.03); ps[0].air.turnAt = at; ps[0].air.turnEnd = at + r.u(10, 60); }
    if (wander) ps[0].wander = wander / 1000;
    vector<Plane> loud{ps[0]};
    int more = r.i(20, 150);
    while ((int)ps.size() < more) {
      Plane p = makePlane(r, 1000, 0, r.p(0.5) ? PROP : JET);
      double R = radius + 20000;
      p.air.x0 = r.u(-R, R) - mx; p.air.y0 = r.u(-R, R) - my; p.air.z0 = p.kind == JET ? r.u(1500, 11000) : r.u(200, 2500);
      if (p.kind == JET) p.air.v = r.u(90, 250);
      if (r.p(0.25)) p.air.turn = r.n(0, 0.03), p.air.turnAt = r.u(0, 200), p.air.turnEnd = p.air.turnAt + r.u(10, 60);
      bool near = false;  // that one is heard too
      for (double t = 0; t < 240; t += 4) { V3 v = p.air.at(t); near |= len(v) < 5000; }
      if (near) loud.push_back(p);
      ps.push_back(p);
    }
    auto x = record(loud, pl, 240, r);
    vector<Told> told(ps.size());
    for (size_t i = 0; i < ps.size(); i++) {
      auto& t = told[i];
      t.bias = r.n(0, harsh ? 45 : 15);
      double q = r.u(), b = r.u(0, PI2);
      bool passing = !i;
      t.nac = q < 0.5 ? 10 : q < 0.7 ? 9 : q < 0.85 ? 8 : q < 0.91 ? 7 : q < 0.95 ? 6 : -1;
      if (passing && wrongBy) t.nac = 9;
      t.mlat = passing && mlat;
      t.geom = !(passing ? baroOnly || r.p(0.1) : ps[i].kind != JET && r.p(baroOnly ? 0.9 : 0.1));
      double s = t.mlat ? 150 : t.nac > 8 ? 5 : t.nac == 8 ? 30 : t.nac == 7 ? 70 : t.nac == 6 ? 200 : 25;
      t.ox = passing && wrongBy ? wrongBy * sin(b) : r.n(0, s);
      t.oy = passing && wrongBy ? wrongBy * cos(b) : r.n(0, s);
    }
    fly::Tracks tr;
    tr.begin();
    tr.seaGapM = fly::seaGap(lat0, lon0);
    for (double t = r.u(0, 5); t < 240; t += r.u(4.8, 5.6)) {
      std::string s = answer(ps, told, g, t, epoch, off, gap, qnh, warm, r);
      tr.open();
      for (size_t i = 0; i < s.size(); i += 1460) tr.feed(&s[i], (int)std::min<size_t>(1460, s.size() - i));
      tr.close(epoch + t + r.u(0.1, 0.5));
    }
    auto* e = listen(x, epoch);
    static thread_local fly::Finder fi;
    fi.begin(e->sound(), -1e18, 1e18, finest);
    while (!fi.step()) {}
    bool hit = false;
    for (int i = 0; i < fi.found; i++) {
      auto& q = fi.pass[i];
      if (q.kind != fly::Pass::PLANE || q.sure < 60) continue;
      c.passes++;
      hit |= fabs(q.tc - epoch - tc) < 5 + 0.1 * d / ps[0].air.v;
      size_t z = fly::packLook(nullptr, 0, q, tr);
      vector<uint8_t> b(z);
      fly::packLook(&b[0], z, q, tr);
      if (so.add(&b[0], z)) c.looks++;
      if (job && k == 0) {
        std::string& j = *job;
        auto grow = [&](auto f) { size_t was = j.size(), m = f((uint8_t*)nullptr, (size_t)0); j.resize(was + m); f((uint8_t*)&j[was], m); };
        if (j.empty()) {
          grow([&](uint8_t* p, size_t c) { return fly::packArea(p, c, a); });
          fly::Sound s = e->sound();
          grow([&](uint8_t* p, size_t c) { return fly::packSong(p, c, s, epoch, epoch + 240); });
          for (int i = 0; i < s.cols; i++) j.append((const char*)s.row(i), fly::BINS);
          grow([&](uint8_t* p, size_t c) { return fly::packSky(p, c, tr, 0, 1e18); });
        }
      }
    }
    c.heard += hit;
    c.planes += (int)ps.size();
    delete e;
    tr.end();
  }
  auto t0 = std::chrono::steady_clock::now();
  if (so.start()) while (!so.step()) {}
  c.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  c.state = so.state;
  c.unknown = so.unknown;
  c.odd = so.odd; c.outside = so.outside;
  c.r68 = so.r68; c.r95 = so.r95;
  c.err = -1;
  c.truthRank = -1;
  for (int i = 0; i < so.spots; i++) {
    c.spots.push_back(so.spot[i]);
    double dlat = (so.spot[i].lat - lat) * 111132, dlon = (so.spot[i].lon - lon) * 111320 * cos(lat * PI2 / 360), q = hypot(dlat, dlon);
    c.off.push_back(q);
    if (c.truthRank < 0 && q < std::max(1.5 * so.spot[i].r95, 60.0)) c.truthRank = i;
  }
  if (so.spots) c.err = c.off[0], c.weight = so.spot[0].weight;
  so.end();
  return c;
}

static void places(int seeds, double radius) {
  const double band[][2] = {{500, 1000}, {1000, 2000}, {2000, 3000}, {3000, 4500}, {4500, 6000}};
  printf("\nsomewhere within %.0f km, 20 to 150 planes around, 12 of 100 passing planes not in the flight data\n", radius / 1000);
  printf("%-10s %-14s %5s %5s | %5s %5s %5s %7s %7s %6s | %5s %5s | %6s %6s\n", "passes", "distance", "heard", "used", "good", "wrong", "odd", "err m", "p90 m", "in r95", "two", "right", "unsure", "listed");
  static double wsum[10], whit[10];
  static int wn[10], in68, in95, inAll;
  for (int n = 1; n <= 3; n++)
    for (int k = 0; k < 5; k++) {
      vector<Case> all(seeds);
      parallel(seeds, [&](int s) { all[s] = evening(7000000 + n * 100000 + k * 10000 + s + (int)radius, n, band[k][0], band[k][1], radius); });
      int heard = 0, looks = 0, good = 0, wrong = 0, odd = 0, two = 0, right = 0, unsure = 0, listed = 0, in = 0;
      vector<double> err;
      for (auto& c : all) {
        heard += c.heard; looks += c.looks;
        for (size_t i = 0; i < c.spots.size(); i++) { int b = std::min(9, (int)(c.spots[i].weight * 10)); wn[b]++; wsum[b] += c.spots[i].weight; whit[b] += c.truthRank == (int)i; }
        if (c.truthRank >= 0) { auto& p = c.spots[c.truthRank]; double q = c.off[c.truthRank]; inAll++; in68 += q < p.r68; in95 += q < p.r95; }
        if (c.state == fly::Solver::GOOD) { good++; if (c.truthRank != 0) wrong++, odd += c.odd; else err.push_back(c.err); in += c.off[0] < c.spots[0].r95; }
        else if (c.state == fly::Solver::TWO) { two++; right += c.truthRank == 0 || c.truthRank == 1; }
        else { unsure++; listed += c.truthRank >= 0; }
      }
      printf("%-10d %.1f to %.1f km %4d%% %5.1f | %4d%% %5d %5d %7.0f %7.0f %5d%% | %4d%% %4d%% | %5d%% %5d%%\n", n, band[k][0] / 1000, band[k][1] / 1000, 100 * heard / n / seeds, (double)looks / seeds, 100 * good / seeds, wrong, odd, pct(err, .5), pct(err, .9), 100 * in / std::max(good, 1), 100 * two / seeds, 100 * right / std::max(two, 1), 100 * unsure / seeds, 100 * listed / std::max(unsure, 1));
      fflush(stdout);
    }
  printf("the odds it gives: ");
  for (int b = 0; b < 10; b++) if (wn[b] > 5) printf(" says %.0f%% is %.0f%% (%d)", 100 * wsum[b] / wn[b], 100 * whit[b] / wn[b], wn[b]);
  printf("\nthe circles hold the place: r68 %d%%, r95 %d%% of %d\n", 100 * in68 / std::max(inAll, 1), 100 * in95 / std::max(inAll, 1), inAll);
}

// One made-up pass in detail, with a picture of what was heard
static void one(int k, int s) {
  const double band[][2] = {{300, 500}, {500, 1000}, {1000, 2000}, {2000, 3000}, {3000, 4500}, {4500, 6000}};
  Rng r(1000 * k + s);
  double d = r.u(band[k][0], band[k][1]), tc = r.u(100, 140);
  Plane p = makePlane(r, d, tc);
  Place pl = makePlace(r, false);
  auto x = record({p}, pl, 240, r);
  auto* e = listen(x, 0);
  printf("f0 %.1f speed %.1f dist %.0f tau %.1f tc %.1f noise %.0f gust %.1f level %.0f hum %d cars %d talk %d music %d mower %d fridge %d bike %d\n", p.f0, p.air.v, d, d / p.air.v, tc, pl.noise, pl.gust, p.level, pl.hum, pl.cars, pl.talk, pl.music, pl.mower, pl.fridge, pl.bike);
  fly::Finder fi;
  fi.begin(e->sound());
  while (!fi.step()) {
#ifdef private
    if (fi.stage_ == fly::Finder::REFINE && fi.at_ == 0)
      for (int i = 0; i < fi.nBest_; i++) { auto& g = fi.best_[i]; printf("    guess %.0f tc %.1f tau %.1f v %.0f f %.1f d %.0f\n", g.score, g.tc, g.tau, g.mach * 340, fly::F0 * exp(g.j * .01), g.tau * g.mach * 340); }
#endif
  }
  for (int i = 0; i < fi.found; i++) {
    auto& q = fi.pass[i];
    printf("  tc %.1f+-%.2f f0 %.1f v %.1f+-%.0f%% d %.0f tau %.1f+-%.0f%% power %.1f cover %.2f bend %.0f rms %.4f n %d drift %.4f span %.0f %.0f tones", q.tc, q.sTc, q.hz, q.speed(), q.sMach * 100, q.far(), q.tau, q.sTau * 100, q.power, q.cover, q.bend, q.rms, q.n, q.drift, q.from, q.to);
    for (float t : q.tone) printf(" %.1f", t);
    printf("\n");
  }
  FILE* f = fopen("one.pgm", "wb");
  fprintf(f, "P5 %d %d 255\n", e->cols(), fly::BINS);
  vector<uint8_t> sh(e->cols() * fly::BINS);
  for (int c = 0; c < e->cols(); c++) { vector<uint8_t> v(fly::BINS); e->shades(e->made - e->cols() + c, &v[0]); for (int b = 0; b < fly::BINS; b++) sh[(fly::BINS - 1 - b) * e->cols() + c] = v[b]; }
  fwrite(&sh[0], 1, sh.size(), f);
  fclose(f);
}

// The demo the firmware shows, run the way the app runs it: one ear, one list of planes, both passes from one listen
static void demo(int seeds) {
  std::atomic<int> state[4] = {}, right{0}, passes{0};
  std::mutex m;
  vector<double> err;
  parallel(seeds, [&](int s) {
    fly::Demo d;
    d.begin(s + 1, 32.9, -97.04, 1.76e9);
    fly::Ear e;
    e.begin();
    fly::Tracks t;
    t.begin();
    float x[200];
    for (int i = 0; int n = d.sound(x, 200); i++) {
      e.push2k(x, n, 1.76e9 + (i * 200 + n) / 2000.0);
      if (i % 50 == 0) d.sky(t, 1.76e9 + i * 0.1);
    }
    fly::Finder f;
    f.begin(e.sound());
    while (!f.step()) {}
    fly::Solver so;
    fly::Area a;
    a.lat = 32.9; a.lon = -97.04;
    so.begin(a);
    vector<uint8_t> b(60000);
    for (int i = 0; i < f.found; i++) passes += so.add(&b[0], fly::packLook(&b[0], b.size(), f.pass[i], t));
    so.start();
    while (!so.step()) {}
    state[so.state]++;
    if (so.state == fly::Solver::GOOD) {
      double q = hypot((so.spot[0].lat - d.lat) * 111132, (so.spot[0].lon - d.lon) * 111320 * cos(d.lat * PI2 / 360));
      std::lock_guard<std::mutex> g(m);
      err.push_back(q);
      right += q < 150;
    }
    e.end(); t.end(); f.release(); so.end();
  });
  printf("\ndemo: %d runs, %.1f passes each, good %d, two %d, unsure %d, nothing %d. Good ones right %d, off by %.0f m, 90 of 100 within %.0f m\n", seeds, (double)passes / seeds, (int)state[3], (int)state[2], (int)state[1], (int)state[0], (int)right, pct(err, .5), pct(err, .9));
}

// One evening's block for the phone, to a file, and the answer this build gives to it. tools/ has no page: node does the same with the .wasm
static void job(int seed, const char* name, bool fine) {
  std::string b;
  evening(seed, 1, 600, 1500, 30000, &b);
  FILE* f = fopen(name, "wb");
  fwrite(&b[0], 1, b.size(), f);
  fclose(f);
  static fly::Job j;
  if (!j.begin((const uint8_t*)&b[0], b.size(), fine)) { printf("bad block\n"); return; }
  while (!j.step()) {}
  char s[6000];
  fly::Tell::answer(s, sizeof s, j.finder.pass, j.finder.found, j.solver);
  printf("%s\n", s);
}

int main(int n, char** a) {
  std::string mode = n > 1 ? a[1] : "all";
  int seeds = n > 2 ? atoi(a[2]) : 100;
  auto t0 = std::chrono::steady_clock::now();
  auto number = [&](const char* s, const char* name, double& v) { size_t k = strlen(name); if (!strncmp(s, name, k) && s[k] == '=') v = atof(s + k + 1); };
  for (int i = 3; i < n; i++) number(a[i], "outside", outside), number(a[i], "moved", moved), number(a[i], "off", wrongBy), number(a[i], "wander", wander), number(a[i], "km", onlyKm);
  for (int i = 3; i < n; i++) baroOnly |= !strcmp(a[i], "baro"), mlat |= !strcmp(a[i], "mlat"), roads |= !strcmp(a[i], "roads");
  for (int i = 3; i < n; i++) near30 |= !strcmp(a[i], "near"), coarse |= !strcmp(a[i], "coarse"), finest |= !strcmp(a[i], "fine"), harsh |= !strcmp(a[i], "harsh"), turns |= !strcmp(a[i], "turns");
  if (mode == "pass" || mode == "all") passes(seeds);
  if (mode == "false" || mode == "all") nothing(seeds);
  if (mode == "place" && onlyKm) places(seeds, onlyKm * 1000);
  else if (mode == "place" || mode == "all") { places(seeds, 30000); if (!near30) places(seeds, 100000); }
  if (mode == "night") {
    Case c = evening(atoi(a[2]), atoi(a[3]), atof(a[4]), atof(a[5]), atof(a[6]));
    printf("state %d heard %d passes %d looks %d unknown %.3f r68 %.0f r95 %.0f ms %.1f\n", c.state, c.heard, c.passes, c.looks, c.unknown, c.r68, c.r95, c.ms);
    for (size_t i = 0; i < c.spots.size(); i++) { auto& p = c.spots[i]; printf("  weight %.3f off %.0f r68 %.0f r95 %.0f", p.weight, c.off[i], p.r68, p.r95); for (int k = 0; k < c.looks; k++) printf("  %s %s %.2f %.0f m", p.by[k].flight, p.by[k].type, p.by[k].sure, p.by[k].far); printf("\n"); }
  }
  if (mode == "demo" || mode == "all") demo(seeds);
  if (mode == "job") { job(atoi(a[2]), a[3], n > 4); return 0; }
  if (mode == "one") one(atoi(a[2]), atoi(a[3]));
  printf("%.1f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
}
