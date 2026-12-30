// Tests toolkit/src/room_core.h and room_chips.h on a PC, with the examples from the makers' data sheets and made-up sensors on made-up wires.
// c++ -std=c++17 -Itoolkit/src tools/room_test.cpp -o room_test && ./room_test
#include <stdio.h>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <vector>
#include <string>
#include "room_chips.h"
using namespace room;
constexpr float TWO_PI_ = 6.2831853f;

static int bad = 0;
static void check(bool ok, const char* what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; }
static bool near(double a, double b, double by) { return fabs(a - b) <= by; }

// ================================================================ made-up sensors
struct Part {
  bool there = true;
  int broken = 0;  // so many answers get a wrong bit
  std::vector<uint8_t> got;
  virtual ~Part() {}
  virtual bool write(const uint8_t* b, int n) { got.assign(b, b + n); return true; }
  virtual bool read(uint8_t* b, int n) = 0;
  virtual bool ask(uint8_t, uint8_t*, int) { return false; }
};
struct Regs : Part {
  uint8_t r[256] = {};
  bool write(const uint8_t* b, int n) override { got.assign(b, b + n); if (n == 2) r[b[0]] = b[1]; return true; }
  bool read(uint8_t* b, int n) override { for (int i = 0; i < n; i++) b[i] = r[((got.empty() ? 0 : got[0]) + i) & 255]; return true; }
};
struct Talker : Part {  // answers a command with bytes
  std::map<std::vector<uint8_t>, std::vector<uint8_t>> says;
  bool strict = true;
  std::vector<std::vector<uint8_t>> heard;
  bool write(const uint8_t* b, int n) override { Part::write(b, n); if (n) heard.push_back(got); return !n || !strict || says.count(got); }
  bool read(uint8_t* b, int n) override {
    auto it = says.find(got);
    if (it == says.end() || (int)it->second.size() < n) return false;
    for (int i = 0; i < n; i++) b[i] = it->second[i];
    return true;
  }
};
struct Fake : Wires {
  std::map<uint8_t, std::shared_ptr<Part>> parts;
  int asked = 0;
  bool write(uint8_t a, const uint8_t* b, int n) override { asked++; auto p = parts.find(a); return p != parts.end() && p->second->there && p->second->write(b, n); }
  bool read(uint8_t a, uint8_t* b, int n) override {
    auto p = parts.find(a);
    if (p == parts.end() || !p->second->there || !p->second->read(b, n)) return false;
    if (p->second->broken) { p->second->broken--; b[n - 1] ^= 4; }
    return true;
  }
  bool ask(uint8_t a, uint8_t r, uint8_t* b, int n) override { auto p = parts.find(a); return p != parts.end() && p->second->there && p->second->ask(r, b, n); }
  void rest(int) override {}
};
static std::vector<uint8_t> sealed(std::initializer_list<uint16_t> w) {
  std::vector<uint8_t> o;
  for (uint16_t x : w) { const uint8_t b[2] = {(uint8_t)(x >> 8), (uint8_t)x}; o.push_back(b[0]); o.push_back(b[1]); o.push_back(crc8(b, 2)); }
  return o;
}
static void put16(uint8_t* p, int v) { p[0] = v; p[1] = v >> 8; }
static void bosch280(uint8_t* r) {  // the example in the BMP280 data sheet, chapter 3.12
  const int c[] = {27504, 26435, -1000, 36477, -10685, 3024, 2855, 140, -7, 15500, -14600, 6000};
  for (int i = 0; i < 12; i++) put16(r + 0x88 + i * 2, c[i]);
  const uint32_t p = 415148, t = 519888;
  r[0xF7] = p >> 12, r[0xF8] = p >> 4, r[0xF9] = p << 4, r[0xFA] = t >> 12, r[0xFB] = t >> 4, r[0xFC] = t << 4;
}
static const uint8_t CAL390[] = {0x98, 0x6c, 0xa9, 0x4a, 0xf9, 0xe3, 0x1c, 0x61, 0x16, 0x06, 0x01, 0x51, 0x4a, 0xde, 0x5d, 0x03, 0xfa, 0xf9, 0x0e, 0x06, 0xf5};
static const uint8_t RAW390[] = {0xcb, 0xb3, 0x6b, 0xd1, 0xba, 0x82};

struct Cal180 : Regs {  // BMP180: the same place holds the temperature or the pressure, as it was asked
  bool write(const uint8_t* b, int n) override {
    Regs::write(b, n);
    if (n == 2 && b[0] == 0xF4) { const uint32_t x = b[1] == 0x2E ? 27898u << 8 : (23843u << 3) << 5; r[0xF6] = x >> 16, r[0xF7] = x >> 8 & 255, r[0xF8] = x & 255; }
    return true;
  }
};
static void bosch180(uint8_t* r) {  // the example in the BMP180 data sheet
  const int c[] = {408, -72, -14383, 32741, 32757, 23153, 6190, 4, -32768, -8711, 2868};
  for (int i = 0; i < 11; i++) r[0xAA + i * 2] = c[i] >> 8 & 255, r[0xAB + i * 2] = c[i] & 255;
  r[0xD0] = 0x55;
}
struct Dps : Regs {  // measures one thing at a time, and says when it is ready
  int t = 0, p = 0;
  bool write(const uint8_t* b, int n) override {
    Regs::write(b, n);
    if (n == 2 && b[0] == 8) {
      const int x = b[1] == 2 ? t : p, at = b[1] == 2 ? 3 : 0;
      r[at] = x >> 16 & 255, r[at + 1] = x >> 8 & 255, r[at + 2] = x & 255;
      r[8] = 0xC0 | (b[1] == 2 ? 0x20 : 0x10);
    }
    return true;
  }
};
struct Veml : Part {  // forgets the question between two transfers, so only ask() works
  uint16_t r[16] = {};
  double lux = 0;
  bool write(const uint8_t* b, int n) override { if (n == 3) r[b[0] & 15] = b[1] | b[2] << 8; return true; }
  bool read(uint8_t*, int) override { return false; }
  bool ask(uint8_t a, uint8_t* b, int n) override {
    if (a == 4) r[4] = r[0] & 1 ? 0 : fmin(65535, lux / (r[0] == 0x1000 ? 0.5376 : r[0] == 0x0880 ? 0.0084 : 1e9));
    for (int i = 0; i < n; i++) b[i] = r[a & 15] >> i * 8;
    return true;
  }
};
struct Asleep : Talker {  // an SHTC3: deaf until it is woken
  bool awake = false;
  bool write(const uint8_t* b, int n) override {
    if (n == 2 && b[0] == 0x35) { awake = true; return true; }
    if (!awake) return false;
    if (n == 2 && b[0] == 0xB0) { awake = false; return true; }
    return Talker::write(b, n);
  }
};
static uint32_t run(Chips& c, uint32_t from, uint32_t ms) { for (uint32_t i = 0; i < ms; i++) c.poll(from + i); return from + ms; }

// ================================================================ was a window left open? Made-up rooms, with sensors that are slow, noisy and count in steps
struct Air { float t = 21, w = 8, co2 = 900, p = 990, lux = 80; };  // w: grams of water in a cubic metre
static float after(float m, float tau) { return m <= 0 ? 0 : 1 - expf(-m / tau); }  // how far something got after m minutes
static uint32_t dice = 1;
static float noise(float by) {  // like a bell, three times by at most
  float s = 0;
  for (int i = 0; i < 3; i++) { dice = dice * 1664525u + 1013904223u; s += (dice >> 8) / 16777216.0f * 2 - 1; }
  return s * by;
}
// A window is open from minute a to b: the air is replaced within some minutes, the walls keep it from getting as cold as outside, and then all of it cools
static void window(Air& r, float m, float a, float b, float cold, float slow, float outW = 4, float speed = 9) {
  const float in = fminf(m, b) - a, back = m - b, left = back > 0 ? expf(-back / 14) : 1;
  if (in <= 0) return;
  r.t -= (cold * after(in, 6) + slow * in) * left;
  r.w += (outW - r.w) * after(in, speed) * (back > 0 ? expf(-back / 60) : 1);
  r.co2 += (430 - r.co2) * after(in, speed) * (back > 0 ? expf(-back / 90) : 1);
}
struct Kit { bool humid = true, co2 = true, press = true, light = true; float lag = 1.5f; };  // what is plugged in, and how many minutes the board needs to follow
struct Heard { int asked = 0, first = -1; float by = 0; int steps = 0; WasOpen later; };
static Heard live(int minutes, const Kit& k, uint32_t seed, const std::function<Air(float)>& room, const std::function<void(LeftOpen&, float)>& also = nullptr) {
  static LeftOpen door;
  static Day day;
  Heard h;
  dice = seed * 7919 + 1;
  door.begin(1000); day.clear(1000);
  const Air a0 = room(0);
  float board = a0.t, soft[5] = {};
  const float off = noise(0.4f), drift = noise(0.1f);
  for (int i = 0; i < minutes * 12; i++) {
    const float m = i / 12.0f;
    const uint32_t s = 1000 + i * 5;
    const Air a = room(m);
    board = fabsf(a.t - board) > 60 ? a.t : board + (a.t - board) * (1 - expf(-5 / 60.0f / k.lag));
    const float t = board + off + drift * sinf(m / 17), rh = a.w / waterGrams(board, 100) * 100;
    const float x[5] = {roundf((t + noise(0.05f)) * 50) / 50, roundf((rh + noise(0.4f)) * 10) / 10, a.p + noise(0.02f), roundf(a.co2 + noise(12)), a.lux + noise(3)};
    float v[CHANNELS] = {NAN, NAN, NAN, NAN, NAN, 30};
    const bool on[5] = {true, k.humid, k.press, k.co2, k.light};
    for (int c = 0; c < 5; c++) { soft[c] = i ? soft[c] + (x[c] - soft[c]) * 0.34f : x[c]; if (on[c]) v[c] = soft[c]; }
    if (also) also(door, m);
    const Opened o = door.feed(s, v);
    day.add(s, v);
    if (o.steps) { if (!h.asked++) h.first = (int)m, h.by = o.by, h.steps = o.steps; }
  }
  h.later = wasOpen(day);
  return h;
}
static void windows() {
  puts("-- was a window left open?");
  constexpr int TRIES = 60;
  const Kit all, warmth{false, false, false, false}, bme{true, false, true, false}, scd{true, true, false, false};
  auto story = [&](const char* what, bool ask, int minutes, const Kit& k, const std::function<Air(float)>& room, int from = 0, int to = 0, const std::function<void(LeftOpen&, float)>& also = nullptr) {
    int n = 0, more = 0, lo = 9999, hi = 0, told = 0;
    float by = 0;
    for (int i = 0; i < TRIES; i++) { const Heard h = live(minutes, k, i + 1, room, also); n += h.asked > 0; more += h.asked > 1; told += h.later.from > 0; if (h.asked) lo = lo < h.first ? lo : h.first, hi = hi > h.first ? hi : h.first, by += h.by; }
    check(ask ? n == TRIES && !more && lo >= from && hi <= to : !n, what);
    if (n) printf("      %d of %d ask, in minute %d to %d, %.1f C. ", n, TRIES, lo, hi, by / n); else printf("      nobody asks. ");
    printf("Told afterwards: %d\n", told);
  };
  // It is open from minute 100 on
  story("winter, open and forgotten: asks after 11 to 17 minutes", true, 200, all, [](float m) { Air a; window(a, m, 100, 999, 3, 0.05f); return a; }, 111, 117);
  story("the same with only a BME280", true, 200, bme, [](float m) { Air a; window(a, m, 100, 999, 3, 0.05f); return a; }, 111, 117);
  story("the same with only a thermometer: it needs a little longer", true, 200, warmth, [](float m) { Air a; window(a, m, 100, 999, 3, 0.09f); return a; }, 114, 124);
  story("tilted, and only a little colder outside", true, 220, all, [](float m) { Air a; window(a, m, 100, 999, 1.3f, 0.05f, 6, 20); return a; }, 111, 126);
  story("half an hour of it, then closed: one question, none when it gets warm again", true, 400, all, [](float m) { Air a; window(a, m, 100, 135, 3.5f, 0.06f); return a; }, 111, 117);
  story("open twice, 70 minutes apart: only one question", true, 300, all, [](float m) { Air a; window(a, m, 100, 125, 3, 0.05f); window(a, m, 195, 230, 3, 0.05f); return a; }, 111, 117);
  story("a hot afternoon, 35 C outside, the air conditioning runs", true, 200, all, [](float m) { Air a; a.t = 24.2f; a.w = 10; window(a, m, 100, 999, -3, -0.06f, 15); return a; }, 111, 119);
  story("while the heating goes up and down", true, 240, all, [](float m) { Air a; a.t += 0.3f * sinf(m / 4); window(a, m, 100, 999, 3.5f, 0.06f); return a; }, 111, 125);
  // and these are something else
  story("airing on purpose for five minutes", false, 220, all, [](float m) { Air a; window(a, m, 100, 105, 4, 0.05f); return a; });
  story("airing on purpose for ten minutes, very cold outside", false, 220, all, [](float m) { Air a; window(a, m, 100, 110, 6, 0.1f); return a; });
  story("the same with only a thermometer", false, 220, warmth, [](float m) { Air a; window(a, m, 100, 110, 6, 0.1f); return a; });
  for (const Kit& k : {all, bme, warmth}) for (float lag : {0.5f, 2.0f, 4.0f}) {
    Kit slow = k; slow.lag = lag;
    story("carried into a colder room on the same floor", false, 220, slow, [](float m) { Air a; if (m > 100) a.t = 17, a.co2 = 600, a.w = 7.6f; return a; });
  }
  story("carried down a floor into the cellar, which takes the board long", false, 220, Kit{true, true, true, true, 7}, [](float m) { Air a; if (m > 100) a.t = 15, a.co2 = 500, a.w = 6.5f, a.p += 0.36f; return a; });
  story("carried outside", false, 220, all, [](float m) { Air a; if (m > 100) a.t = 4, a.co2 = 430, a.w = 4, a.lux = 5000; return a; });
  story("just plugged in, still warm from the hand", false, 120, all, [](float m) { Air a; a.t = 20 + 6 * expf(-m / 6); return a; });
  story("another sensor plugged in, or it is corrected, while it reads 2 C less", false, 200, bme, [](float m) { Air a; if (m > 100) a.t -= 2 + 0.05f * (m - 100), a.w -= 1.5f; return a; }, 0, 0, [](LeftOpen& d, float m) { if (fabsf(m - 100) < 0.01f || fabsf(m - 112) < 0.01f) d.clear(1000 + (uint32_t)(m * 60)); });
  story("the heating goes off at night", false, 600, all, [](float m) { Air a; a.t = 17 + 4.5f * (m < 100 ? 1 : expf(-(m - 100) / 180)); return a; });
  story("the same in a hut with thin walls and a thermometer only", false, 600, warmth, [](float m) { Air a; a.t = 12 + 9 * (m < 100 ? 1 : expf(-(m - 100) / 150)); return a; });
  story("the heating goes on in the morning", false, 300, all, [](float m) { Air a; a.t = 17 + 8.5f * after(m - 60, 35); return a; });
  for (const Kit& k : {all, bme, warmth}) {
    story("the sun comes onto the sensor, and leaves it", false, 400, k, [](float m) { Air a; a.t += 7 * (after(m - 60, 8) - after(m - 200, 8)); a.lux = m > 60 && m < 200 ? 12000 : 300; return a; });
    story("a shower next door", false, 400, k, [](float m) { Air a; const float s = after(m - 60, 7) - after(m - 80, 12); a.t += 2.5f * s; a.w += 7 * s; return a; });
    story("the air conditioning goes on", false, 300, k, [](float m) { Air a; a.t = 26.5f - 4 * after(m - 100, 14); a.w = 13 - 4 * after(m - 100, 14); return a; });
    story("the heating blows in turns, right at the sensor", false, 500, k, [](float m) { Air a; a.t += 0.9f * sinf(m / 5); return a; });
  }
  story("everybody leaves, and it gets a bit cooler", false, 300, all, [](float m) { Air a; a.co2 = 430 + 900 * expf(-fmaxf(m - 100, 0) / 100); a.t -= 1.2f * after(m - 100, 60); return a; });
  { // asleep for an hour, and it woke in a colder room
    int n = 0;
    for (int i = 0; i < TRIES; i++) {
      static LeftOpen d; d.begin(0); dice = i + 9;
      for (int s = 0; s < 6000; s += 5) { float v[CHANNELS] = {21 + noise(0.05f), 45 + noise(0.4f), NAN, NAN, NAN, 30}; n += d.feed(s, v).steps > 0; }
      for (int s = 9600; s < 12000; s += 5) { const float m = (s - 9600) / 60.0f; float v[CHANNELS] = {18.5f - 1.8f * after(m, 9) + noise(0.05f), 40 - m / 5 + noise(0.4f), NAN, NAN, NAN, 30}; n += d.feed(s, v).steps > 0; }
    }
    check(!n, "asleep for an hour, then colder: quiet"); }
  { // eight weeks of an ordinary winter: warm by day, cool at night, aired three times a day for up to ten minutes, showers, cooking, people, sun
    int asked = 0, told = 0;
    for (int w = 0; w < 56; w++) {
      const float a1 = 60 + 5 * (w % 7), a2 = 540 + 3 * (w % 11), a3 = 900 + 7 * (w % 5), l1 = 4 + w % 7, l2 = 5 + w % 6, l3 = 3 + w % 5, out = 3 + w % 4;
      const Kit k = w % 3 == 0 ? all : w % 3 == 1 ? bme : scd;
      const Heard h = live(1430, k, 500 + w, [&](float m) {  // from 6 AM on
        Air a;
        a.t = 18 + 3.4f * after(m, 90) - 3 * after(m - 960, 200) + 0.35f * sinf(m / 6);
        a.co2 = 800 + 500 * (after(m - 700, 80) - after(m - 860, 60)) - 300 * (after(m - 150, 90) - after(m - 600, 90));
        const float shower = after(m - 40, 6) - after(m - 52, 11), cook = after(m - 760, 12) - after(m - 800, 20), sun = after(m - 330 - w % 40, 10) - after(m - 420 + w % 40, 10);
        a.t += 0.8f * shower + 1.5f * cook + (w % 2 ? 4 : 0) * sun, a.w += 3 * shower + 2.5f * cook, a.lux = 80 + (w % 2 ? 9000 : 300) * sun;
        window(a, m, a1, a1 + l1, out, 0.05f); window(a, m, a2, a2 + l2, out, 0.05f); window(a, m, a3, a3 + l3, out, 0.05f);
        return a;
      });
      if (h.asked || h.later.from) printf("      day %d: asked in minute %d, %.1f C in %d minutes, from %d\n", w, h.first, h.by, h.steps, h.later.from ? 1430 - h.later.from * 2 : 0);
      asked += h.asked, told += h.later.from > 0;
    }
    printf("      asked %d times, told afterwards %d times\n", asked, told);
    check(!asked && !told, "eight weeks of an ordinary winter without a single question"); }
  { // afterwards
    auto when = [](const Heard& h, float a, float b) { return near(h.later.from * 2, a, 5) && near(h.later.to * 2, b, 7); };
    Heard h = live(700, all, 3, [](float m) { Air a; window(a, m, 300, 325, 3, 0.05f); return a; });
    printf("      open from %d to %d minutes ago, %.1f C\n", h.later.from * 2, h.later.to * 2, h.later.by);
    check(when(h, 400, 375) && near(h.later.by, -4.2, 0.6), "afterwards it knows from when to when");
    h = live(700, bme, 4, [](float m) { Air a; window(a, m, 680, 999, 3, 0.05f); return a; });
    check(h.later.from && !h.later.to && near(h.later.from * 2, 20, 5), "and that it is still open");
    h = live(700, warmth, 5, [](float m) { Air a; window(a, m, 300, 340, 4, 0.05f); return a; });
    check(h.asked == 1 && !h.later.from, "a thermometer alone may ask, but says nothing about it afterwards"); }
}

int main() {
  puts("-- numbers");
  { Regs r; bosch280(r.r);
    Bosch280 c; c.read(r.r + 0x88);
    check(near(c.temp(519888), 25.08, 0.005) && near(c.hPa(415148, c.fine(519888)), 1006.5327, 0.005), "BMP280: the data sheet's example, 25.08 C and 1006.53 hPa"); }
  { Bosch390 c; c.read(CAL390);
    const double t = c.temp(0x82bad1);
    check(near(t, 25.770746, 0.001) && near(c.hPa(0x6bb3cb, t), 983.7055, 0.01), "BMP390: numbers from a real one, 25.77 C and 983.71 hPa"); }
  { const uint8_t b[] = {0xBE, 0xEF}; check(crc8(b, 2) == 0x92, "check byte: the data sheet's example, BEEF is 92"); }
  for (int over : {0, 3}) {
    Regs r; bosch180(r.r);
    Bosch180 c; c.read(r.r + 0xAA);
    const int32_t f = c.fine(27898);
    check(abs(f - 2399) < 2 && near(c.temp(f), 15.0, 0.06) && near(c.hPa(23843 << over, f, over), 699.64, over ? 0.05 : 0.02), "BMP180: the data sheet's example, 15.0 C and 699.64 hPa"); }
  { const uint8_t b[] = {0x68, 0x3A}; check(crc8(b, 2, 0) == 0x7C && near(sht2Temp(0x683A), 24.7, 0.06), "HTU21: the data sheet's example, 683A has 7C and is 24.7 C"); }
  check(near(vemlBright(1000), 537.6, 0.1) && vemlBright(65535) > 60000, "VEML7700: straight in a room, a curve in the sun");
  check(near(shtTemp(0x6666), 25, 0.01) && near(sht4Humid(0x8000), 56.5, 0.01) && near(sht3Humid(0x8000), 50, 0.01), "SHT3x, SHT4x");
  { const uint8_t b[] = {0x1C, 0x80, 0x00, 0x06, 0x00, 0x00}; check(near(ahtHumid(b), 50, 0.01) && near(ahtTemp(b), 25, 0.01), "AHT20"); }
  for (int c = 0; c < CHANNELS; c++) {
    static const float V[] = {-12.34f, 45.6f, 1013.24f, 812, 214, 31.5f, 47.25f};
    const float back = unpack((Ch)c, pack((Ch)c, V[c]));
    check(near(back, V[c], c == LIGHT ? 1 : 0.02) && pack((Ch)c, NAN) == NOTHING && isnan(unpack((Ch)c, NOTHING)), "two bytes for each value are enough");
  }

  puts("-- sensors on the wires");
  { Fake w;
    auto bme = std::make_shared<Regs>(); bosch280(bme->r); bme->r[0xD0] = 0x60;
    bme->r[0xA1] = 75; put16(bme->r + 0xE1, 355); bme->r[0xE3] = 0; bme->r[0xE4] = 333 >> 4; bme->r[0xE5] = (333 & 15) | (50 & 15) << 4; bme->r[0xE6] = 50 >> 4; bme->r[0xE7] = 30;
    bme->r[0xFD] = 28000 >> 8; bme->r[0xFE] = 28000 & 255;
    auto sht = std::make_shared<Talker>(); sht->says[{0x89}] = sealed({1, 2}); sht->says[{0xFD}] = sealed({0x6000, 0x7000});
    auto scd = std::make_shared<Talker>(); scd->strict = false; scd->says[{0xE4, 0xB8}] = sealed({0x8000}); scd->says[{0xEC, 0x05}] = sealed({762, 0x6800, 0x6000});
    auto lux = std::make_shared<Talker>(); lux->says[{0x01}] = {}; lux->says[{0x20}] = {1, 0};
    w.parts[0x76] = bme; w.parts[0x44] = sht; w.parts[0x62] = scd; w.parts[0x23] = lux;
    Chips c(w);
    float v[CHANNELS];
    uint32_t t = run(c, 1000, 500);
    check(c.looked && c.count() == 4, "finds all four within half a second");
    t = run(c, t, 3000);
    c.best(t, v);
    check(near(v[TEMP], shtTemp(0x6000), 0.01) && near(v[HUMID], sht4Humid(0x7000), 0.01), "believes the SHT4x about temperature and humidity");
    check(near(v[PRESS], 1006.53, 0.01) && near(v[LIGHT], 256 / 1.2, 0.01), "pressure from the BME280, light from the BH1750");
    check(isnan(v[CO2]), "the CO2 sensor has nothing to say yet");
    t = run(c, t, 4000);
    c.best(t, v);
    check(isnan(v[CO2]), "and waits while it says that nothing is new");
    scd->says[{0xE4, 0xB8}] = sealed({0x8006});
    t = run(c, t, 4000);
    c.best(t, v);
    check(v[CO2] == 762, "then the CO2 arrives");
    sht->broken = 2;
    t = run(c, t, 5000);
    check(c.count() == 4, "two garbled answers are forgiven");
    sht->there = false;
    t = run(c, t, 30000);
    c.best(t, v);
    check(c.count() == 3 && v[TEMP] > 24.9 && v[TEMP] < 25.2 && v[HUMID] > 0, "the SHT4x is pulled out: the BME280 takes over");
    sht->there = true;
    t = run(c, t, 12000);
    c.best(t, v);
    check(c.count() == 4 && near(v[TEMP], shtTemp(0x6000), 0.01), "plugged in again: it is back");
    c.ambient = 842.3f;
    scd->heard.clear();
    t = run(c, t, 9000);
    int told = 0;
    for (auto& h : scd->heard) told += h == std::vector<uint8_t>({0xE0, 0x00, 842 >> 8, 842 & 255, crc8(std::vector<uint8_t>{842 >> 8, 842 & 255}.data(), 2)});
    c.best(t, v);
    check(told == 1 && v[CO2] == 762, "the CO2 sensor is told once how thin the air is");
    bme->r[0x88]++;
    t = run(c, t, 9000);
    int fresh = 0;
    for (auto& k : c.chip) fresh += k.kind == BME280 && k.c280.T1 == 27505 && k.goodAt;
    check(fresh == 1, "another BME280 in the same socket: its own calibration is read");
    scd->heard.clear();
    c.sleep();
    check(scd->heard.size() == 1 && scd->heard[0] == std::vector<uint8_t>({0x3F, 0x86}), "going to sleep stops the CO2 sensor"); }
  { Fake w;
    auto p = std::make_shared<Regs>(); p->r[0] = 0x60; memcpy(p->r + 0x31, CAL390, 21); memcpy(p->r + 4, RAW390, 6); p->r[3] = 0x70;
    auto s3 = std::make_shared<Talker>(); s3->says[{0xF3, 0x2D}] = sealed({0}); s3->says[{0x24, 0x00}] = sealed({0x6666, 0x8000});
    auto aht = std::make_shared<Talker>(); std::vector<uint8_t> a = {0x1C, 0x80, 0x00, 0x06, 0x00, 0x00}; a.push_back(crc8(a.data(), 6));
    aht->says[{}] = a; aht->says[{0xAC, 0x33, 0x00}] = a;
    auto lps = std::make_shared<Regs>(); lps->r[0x0F] = 0xB1; lps->r[0x27] = 3; const uint32_t raw = 1000 * 4096; lps->r[0x28] = raw, lps->r[0x29] = raw >> 8, lps->r[0x2A] = raw >> 16; put16(lps->r + 0x2B, 2150);
    w.parts[0x77] = p; w.parts[0x45] = s3; w.parts[0x38] = aht; w.parts[0x5D] = lps;
    Chips c(w);
    float v[CHANNELS];
    uint32_t t = run(c, 0xFFFFFFFFu - 1500, 4000);  // the milliseconds start over in between
    int good = 0;
    for (auto& k : c.chip) good += k.goodAt != 0;
    c.best(t, v);
    check(c.count() == 4 && good == 4, "BMP390, SHT3x, AHT20 and LPS22, while the clock starts over");
    check(near(v[PRESS], 983.71, 0.01) && near(v[TEMP], 25, 0.01) && near(v[HUMID], 50, 0.01), "and the best of each is taken"); }
  { Fake w;
    auto old = std::make_shared<Cal180>(); bosch180(old->r);
    auto htu = std::make_shared<Talker>(); htu->says[{0xE7}] = {0x02};
    for (auto& q : {std::pair<uint8_t, uint16_t>{0xF3, 0x6838}, {0xF5, 0x7C82}}) { const uint8_t x[2] = {(uint8_t)(q.second >> 8), (uint8_t)q.second}; htu->says[{q.first}] = {x[0], x[1], crc8(x, 2, 0)}; }
    auto tmp = std::make_shared<Regs>(); tmp->r[0x0F] = 0x01; tmp->r[0x10] = 0x17;
    auto sun = std::make_shared<Veml>(); sun->lux = 8.4;
    w.parts[0x77] = old; w.parts[0x40] = htu; w.parts[0x10] = sun;
    Chips c(w);
    float v[CHANNELS];
    uint32_t t = run(c, 1000, 3000);
    c.best(t, v);
    check(c.count() == 3 && near(v[PRESS], 699.64, 0.06), "a BMP180 at work");
    check(near(v[TEMP], sht2Temp(0x6838), 0.01) && near(v[HUMID], 54.8, 0.1), "an HTU21: 54.8 %, as in its data sheet");
    check(near(v[LIGHT], 8.4, 0.05), "a VEML7700 looks twice when it is dark");
    sun->lux = 460; t = run(c, t, 5000); c.best(t, v);
    check(near(v[LIGHT], 460, 1), "and once in the light"); }
  { Fake w;  // invented, in the size of real ones
    auto d = std::make_shared<Dps>();
    const int k[] = {205, -258, 81507, -54003, -2230, 1290, -9470, 35, -1160};
    uint8_t* q = d->r + 0x10;
    q[0] = k[0] >> 4, q[1] = (k[0] & 15) << 4 | (k[1] >> 8 & 15), q[2] = k[1] & 255, q[3] = k[2] >> 12 & 255, q[4] = k[2] >> 4 & 255, q[5] = (k[2] & 15) << 4 | (k[3] >> 16 & 15), q[6] = k[3] >> 8 & 255, q[7] = k[3] & 255;
    for (int i = 4; i < 9; i++) q[i * 2] = k[i] >> 8 & 255, q[i * 2 + 1] = k[i] & 255;
    d->r[0x0D] = 0x10; d->r[8] = 0xC0; d->r[0x28] = 0x80; d->t = 76000; d->p = -84000; d->r[0] = 0x60;  // as if it were a BMP390
    auto n = std::make_shared<Regs>(); n->r[1] = 0x50; const int nt = -5.5 * 65536, np = 101325 * 64;
    n->r[0x1D] = nt & 255, n->r[0x1E] = nt >> 8 & 255, n->r[0x1F] = nt >> 16 & 255, n->r[0x20] = np & 255, n->r[0x21] = np >> 8 & 255, n->r[0x22] = np >> 16 & 255; n->r[0x27] = 1;
    auto z = std::make_shared<Asleep>(); z->says[{0xEF, 0xC8}] = sealed({0x0887}); z->says[{0x78, 0x66}] = sealed({0x6666, 0x8000});
    w.parts[0x77] = d; w.parts[0x47] = n; w.parts[0x70] = z;
    Chips c(w);
    float v[CHANNELS];
    uint32_t t = run(c, 1000, 3000);
    c.best(t, v);
    check(c.count() == 3 && near(v[PRESS], 1013.25, 0.01), "a BMP58x: 1013.25 hPa");
    check(near(v[TEMP], 25, 0.01) && near(v[HUMID], 50, 0.01) && !z->awake, "an SHTC3 is woken, and sleeps again after it");
    float dt = NAN, dp = NAN;
    for (auto& k : c.chip) if (k.kind == DPS310) dt = k.v[TEMP], dp = k.v[PRESS];
    const double ts = 76000 / 253952.0, ps = -84000 / 253952.0;
    check(near(dt, 102.5 - 258 * ts, 0.01) && near(dp * 100, 81507 + ps * (-54003 + ps * (-9470 + ps * -1160)) + ts * (-2230 + ps * (1290 + ps * 35)), 1), "a DPS310, which is not taken for a BMP390");
    printf("     %.2f C, %.2f hPa\n", dt, dp);
    check(d->r[0x62] == 2 && !d->r[0x0E] && d->r[7] == 0x84, "and its thermometer is put right first");
    n->there = false; t = run(c, t, 30000); c.best(t, v);
    check(near(v[PRESS], dp, 0.01), "the BMP58x is pulled out: the DPS310 takes over"); }
  { Fake w;
    auto g = std::make_shared<Regs>(); g->r[0xD0] = 0x61;  // invented, in the size of real ones
    const int a[] = {26203, 3, 36295, -10397, 88, 7123, -100, 41, 30, -1300, -2700, 30};
    put16(g->r + 0x8A, a[0]); g->r[0x8C] = a[1]; put16(g->r + 0x8E, a[2]); put16(g->r + 0x90, a[3]); g->r[0x92] = a[4]; put16(g->r + 0x94, a[5]); put16(g->r + 0x96, a[6]); g->r[0x98] = a[7]; g->r[0x99] = a[8]; put16(g->r + 0x9C, a[9]); put16(g->r + 0x9E, a[10]); g->r[0xA0] = a[11];
    const int h1 = 783, h2 = 1020; g->r[0xE1] = h2 >> 4; g->r[0xE2] = (h2 & 15) << 4 | (h1 & 15); g->r[0xE3] = h1 >> 4; g->r[0xE4] = 0; g->r[0xE5] = 45; g->r[0xE6] = 20; g->r[0xE7] = 120; g->r[0xE8] = (uint8_t)-100; put16(g->r + 0xE9, 26015);
    const int p = 370000, t0 = 495000, h = 19500;
    g->r[0x1D] = 0x80; g->r[0x1F] = p >> 12, g->r[0x20] = p >> 4 & 255, g->r[0x21] = p << 4 & 255, g->r[0x22] = t0 >> 12, g->r[0x23] = t0 >> 4 & 255, g->r[0x24] = t0 << 4 & 255, g->r[0x25] = h >> 8, g->r[0x26] = h & 255;
    auto s = std::make_shared<Talker>(); s->strict = false; s->says[{0xD1, 0x00}] = sealed({0x0342}); s->says[{0x02, 0x02}] = sealed({0});
    s->says[{0x03, 0x00}] = sealed({0x43DB, 0x8C2E, 0x41D9, 0xE7FF, 0x4243, 0x3A1B});  // the example in its data sheet: 439 ppm, 27.2 C, 48.8 %
    auto o = std::make_shared<Talker>(); std::vector<uint8_t> y = {0x1C, 0x80, 0x00, 0x06, 0x00, 0x00, 0xFF}; o->says[{}] = y; o->says[{0xAC, 0x33, 0x00}] = y;
    w.parts[0x76] = g; w.parts[0x61] = s;
    Chips c(w);
    float v[CHANNELS];
    uint32_t t = run(c, 1000, 4000);
    c.best(t, v);
    printf("     %.2f C, %.2f %%, %.2f hPa\n", v[TEMP], v[HUMID], v[PRESS]);
    check(isnan(v[CO2]), "the SCD30 waits for its first reading");
    s->says[{0x02, 0x02}] = sealed({1});
    t = run(c, t, 4000); c.best(t, v);
    check(near(v[CO2], 439.09, 0.1), "then says 439 ppm, as in its data sheet");
    for (auto& k : c.chip) if (k.kind == SCD30) check(near(k.v[TEMP], 27.24, 0.01) && near(k.v[HUMID], 48.81, 0.01), "with 27.2 C and 48.8 %");
    int starts = 0; for (auto& q : s->heard) starts += q.size() == 5 && q[1] == 0x10;
    s->broken = 6; t = run(c, t, 20000);
    int later = 0; for (auto& q : s->heard) later += q.size() == 5 && q[1] == 0x10;
    check(starts == 1 && later <= 2, "it is started once, not at every fault: that wears out its memory");
    c.sleep(); check(s->heard.back() == std::vector<uint8_t>({0x01, 0x04}), "and stopped before sleep");
    struct Stubborn : Talker {  // an AHT10 that nods at the wrong command to start, and does not start
      bool on = false;
      bool write(const uint8_t* b, int n) override { if (n && b[0] == 0xE1) on = true; return Talker::write(b, n); }
      bool read(uint8_t* b, int n) override { if (on) return Talker::read(b, n); memset(b, 0, n); return true; }
    };
    auto o2 = std::make_shared<Stubborn>(); o2->strict = false; for (auto& q : {std::vector<uint8_t>{}, {0xAC, 0x33, 0x00}, {0xE1, 0x08, 0x00}}) o2->says[q] = y;
    w.parts[0x38] = o2; t = run(c, t, 16000);
    for (auto& k : c.chip) if (k.kind == AHT20) check(o2->on && near(k.v[TEMP], 25, 0.01), "an AHT10 that takes only its own command to start");
    o2->there = false; t = run(c, t, 30000);
    w.parts[0x38] = o; t = run(c, t, 14000); c.best(t, v);
    int aht = 0; for (auto& k : c.chip) aht += k.kind == AHT20 && k.goodAt && near(k.v[TEMP], 25, 0.01);
    check(aht == 1, "an old AHT10 without a check byte");
    Chips q(w); q.hurry = true; s->heard.clear(); run(q, 1000, 3000); q.sleep();
    bool quiet = true; for (auto& x : s->heard) quiet &= x.size() < 2 || x[0] == 0xD1;
    check(quiet && q.count() == 3, "in a hurry the CO2 sensor is left alone"); }
  { Fake w; auto s = std::make_shared<Regs>(); s->r[0x0F] = 0x01; w.parts[0x48] = s;
    struct Words : Part { std::map<uint8_t, uint16_t> r{{0, 0x0C80}, {15, 0x0117}}; bool read(uint8_t* b, int) override { const uint16_t x = r[got.empty() ? 0 : got[0]]; b[0] = x >> 8, b[1] = x & 255; return true; } };
    w.parts[0x48] = std::make_shared<Words>();
    Chips c(w); float v[CHANNELS]; const uint32_t t = run(c, 1000, 2000); c.best(t, v);
    check(c.count() == 1 && v[TEMP] == 25, "a TMP117: 25 C"); }
  { Fake w; Chips c(w); run(c, 1000, 1000); check(c.looked && !c.count(), "nothing plugged in");
    const int n = w.asked; run(c, 2000, 7000); check(w.asked - n <= 18, "and then it hardly asks any more"); }

  puts("-- smoothing");
  { Smooth s; uint32_t t = 0; float v = 0;
    for (int i = 0; i < 20; i++) v = s.add(21 + (i % 2) * 0.1f, t += 2000, 12, 1.5f);
    check(near(v, 21.05, 0.06), "calm");
    v = s.add(85, t += 2000, 12, 1.5f); check(near(v, 21.05, 0.06), "one wrong value does not show");
    v = s.add(21, t += 2000, 12, 1.5f); v = s.add(26, t += 2000, 12, 1.5f); v = s.add(26, t += 2000, 12, 1.5f);
    check(near(v, 26, 0.01), "a real jump shows at the second reading"); }

  puts("-- history");
  { static Day d; float x[CHANNELS]; for (float& f : x) f = NAN;
    d.clear(100000);
    for (uint32_t s = 100000; s < 100000 + 7200; s += 5) { x[TEMP] = 20 + (s - 100000) / 3600.0f; d.add(s, x); }
    check(near(d.at(TEMP, 0), 22, 0.05) && near(d.at(TEMP, 30), 21, 0.05) && isnan(d.at(TEMP, 70)) && isnan(d.at(HUMID, 0)), "two hours are written down");
    check(near(slope(d, TEMP, 30), 1, 0.02), "it gets 1 C warmer an hour");
    const Range r = range(d, TEMP, 720); check(near(r.lo, 20, 0.05) && near(r.hi, 22, 0.05) && r.hiAge == 0, "lowest and highest");
    d.advance(100000 + 7200 + 3600); check(isnan(d.at(TEMP, 5)) && near(d.at(TEMP, 31), 22, 0.05), "an hour asleep leaves a gap");
    d.add(100000 + 10805, x); d.openGap(3, 60); check(near(d.at(TEMP, 91), 22, 0.05) && isnan(d.at(TEMP, 31)), "and it can be made longer later");
    d.openGap(0, 100000); check(range(d, TEMP, 720).n == 0, "even longer than a day");
    d.shift(5000000); check(isnan(d.at(TEMP, 0)), "off for a year"); }

  { bool good = true;  // every step of a week belongs to exactly one day
    for (int today : {0, 1, 899, 900, 30000, 86399}) {
      int next = 0;
      for (int k = 0; k < 7; k++) {
        int from, to;
        dayOf(k, today, 900, from, to);
        good &= from == next && to > from && (k == 0 || to - from == 96);
        next = to;
      }
    }
    check(good, "days fit together without a gap"); }

  puts("-- how loud it is");
  { // What the norm for sound level meters says about each tone. The offset of the microphone must not matter
    static const float SAYS[][2] = {{31.5f, -39.4f}, {63, -26.2f}, {125, -16.1f}, {250, -8.6f}, {500, -3.2f}, {1000, 0}, {2000, 1.2f}, {4000, 1.0f}, {6300, -0.1f}};
    for (auto& s : SAYS) {
      Ear e; e.begin();
      int16_t b[256];
      for (int k = 0; k < 25; k++) { for (int i = 0; i < 256; i++) b[i] = 900 + lroundf(6000 * sinf((k * 256 + i) * s[0] / 16000 * 6.2831853f)); e.add(b, 256, 4); }
      const float is = 20 * log10f(e.rms() / (6000 * 4 / sqrtf(2)));
      check(e.n == 6400 && near(is, s[1], s[0] > 5000 ? 3 : s[0] < 50 ? 2 : 1), (std::to_string((int)s[0]) + " Hz counts as it should").c_str());
    }
    Ear e; e.begin();
    check(e.rms() == 0, "no samples: nothing"); }
  { auto d = std::make_unique<Day>(); d->clear(0);
    float x[CHANNELS]; for (float& f : x) f = NAN;
    for (int k = 0; k < 8; k++) x[LOUD] = k == 3 ? 80 : 30, x[TEMP] = k == 3 ? 80 : 30, d->add(k * 15, x);
    check(near(d->at(LOUD, 0), 71, 0.1) && near(d->at(TEMP, 0), 36.25, 0.01), "one shout in two minutes shows, where a mean of the dB would hide it");
    for (int k = 0; k < 8; k++) x[LOUD] = 30, d->add(120 + k * 15, x);
    const Range r = range(*d, LOUD, 720);
    check(near(r.lo, 30, 0.01) && near(r.hi, 71, 0.1) && near(r.mean, 68, 0.1) && r.n == 2, "the quiet time and the loud one are both there");
    for (int k = 0; k < 8; k++) x[LOUD] = k % 2 ? 0 : 130, d->add(240 + k * 15, x);
    check(d->at(LOUD, 0) > 126 && d->at(LOUD, 0) < 130, "as loud and as quiet as it gets"); }
  { // Files of the version before, with six channels
    auto o = std::make_unique<OldLog>(); auto n = std::make_unique<Log>(); auto oy = std::make_unique<OldYear>(); auto ny = std::make_unique<Year>();
    check(sizeof(OldLog) == 16824 && sizeof(OldYear) == 15388, "they have the size they always had");
    memset(o.get(), 0, sizeof *o), memset(n.get(), 7, sizeof *n), memset(ny.get(), 7, sizeof *ny);
    o->day.clear(864000), o->week.clear(864000);
    float x[CHANNELS]; for (float& f : x) f = NAN;
    x[TEMP] = 21, x[INSIDE] = 33; o->day.add(864000, x), o->week.add(864000, x);
    x[TEMP] = 23; o->day.add(864005, x), o->week.add(864005, x);
    o->epoch = 1798680600, o->rtcS = 864005, o->session = 5, o->bootS = 9, o->offSince = -1;
    n->takeOver(*o);
    check(n->size == sizeof(Log) && n->sum == n->check() && n->epoch == o->epoch && n->rtcS == 864005 && n->session == 5 && n->bootS == 9 && n->offSince == -1, "what the file says about itself");
    x[TEMP] = 25, x[LOUD] = 40; n->day.add(864010, x), n->week.add(864010, x);
    check(near(n->day.at(TEMP, 0), 23, 0.01) && near(n->week.at(TEMP, 0), 23, 0.01) && near(n->day.at(INSIDE, 0), 33, 0.01) && near(n->day.at(LOUD, 0), 40, 0.01) && range(n->day, LOUD, 720).n == 1 && range(n->week, TEMP, 672).n == 1, "it goes on in the same step");
    oy->clear(); oy->today(20817); Range r; r.lo = 1, r.hi = 9, r.mean = 5, r.n = 96; oy->put(INSIDE, 3, r), oy->put(TEMP, 365, r);
    ny->takeOver(*oy);
    check(ny->newest == 20817 && ny->sum == ny->check() && near(ny->at(INSIDE, 3).hi, 9, 0.01) && ny->at(TEMP, 365).n == 96 && ny->oldest(LOUD) == -1 && ny->oldest(CO2) == -1, "and the year"); }

  puts("-- weather");
  auto pressure = [](std::function<float(float)> f, int slots) { static Day d; d.clear(0); for (int a = 0; a < slots; a++) d.v[PRESS][Day::N - 1 - a] = pack(PRESS, f(a / 30.0f)); return weather(d); };
  { Weather w = pressure([](float h) { return 990 + h * 1.2f; }, 200); check(near(w.change, -3.6, 0.05) && !w.moved, "falling 3.6 in three hours");
    check(!strcmp(outlook(w.change, NAN).word, "Wind and rain likely"), "that means wind and rain"); }
  { Weather w = pressure([](float h) { return 990 + h * 0.3f - (h < 1 ? 2.4f : 0); }, 200); check(near(w.change, -0.9, 0.1) && w.moved, "carried upstairs an hour ago: only the weather counts"); }
  { Weather w = pressure([](float h) { return h < 2 / 3.0f ? 845.0f : h < 5 / 3.0f ? NAN : 851.0f; }, 90); check(near(w.change, 0, 0.1) && w.moved, "driven up a hill while it slept: no storm"); }
  { Weather w = pressure([](float h) { return h < 0.98f ? 989.64f : h < 1.02f ? 989.82f : 990.0f; }, 90); check(near(w.change, 0, 0.35) && w.moved, "stairs in the middle of a value"); }
  { Weather w = pressure([](float h) { return 990 - h; }, 20); check(isnan(w.change) && w.minutes == 38, "40 minutes are too little"); }
  { Weather w = pressure([](float h) { return h > 0.5f && h < 1.2f ? NAN : 990 - h * 0.5f; }, 90); check(near(w.change, 1.5, 0.1) && !w.moved, "a gap does no harm"); }

  { auto w = std::make_unique<Week>(); w->clear(86400 * 30);
    setenv("TZ", "CST6CDT,M3.2.0,M11.1.0", 1); tzset();
    for (const time_t now : {1805056200, 1805167800, 1825773300}) {  // days around both clock changes of 2027
      // A value that only depends on the hour of the day
      auto when = [&](int ago, int& day, int& q) { const time_t s = now - ago * 900; struct tm a, b; localtime_r(&now, &a); localtime_r(&s, &b); day = dayNumber(a.tm_year + 1900, a.tm_mon + 1, a.tm_mday) - dayNumber(b.tm_year + 1900, b.tm_mon + 1, b.tm_mday); q = b.tm_hour * 4 + b.tm_min / 15; };
      for (int a = 0; a < Week::N; a++) { int d, q; when(a, d, q); w->v[TEMP][Week::N - 1 - a] = pack(TEMP, (d ? 0 : 40) + q * 0.1f); }
      UsualDay u;
      u.make(*w, TEMP, Week::N, when);
      int d, q, wrong = 0;
      when(0, d, q);
      for (int i = 0; i < 96; i++) wrong += !u.before[i].n || !near(u.before[i].mean, i * 0.1f, 0.06) || u.before[i].hi - u.before[i].lo > 0.22 || (i <= q && !isnan(u.today[i]) && !near(u.today[i], 40 + i * 0.1f, 0.02)) || (i > q && !isnan(u.today[i]));
      check(!wrong, "a usual day, also when the clocks change");
      u.make(*w, TEMP, 5, when);
      int n = 0;
      for (int i = 0; i < 96; i++) n += u.before[i].n;
      check(!n, "nothing from times that nobody knows"); } }
  puts("-- last night");
  { auto d = std::make_unique<Day>(); const int now = 9 * 3600;  // 9 AM
    auto fill = [&](std::function<void(float, float*)> f) { d->clear(86400 * 3); for (int a = 0; a < Day::N; a++) { float x[CHANNELS]; for (float& v : x) v = NAN; f(fmodf(9 - a * Day::S / 3600.0f + 48, 24), x); for (int c = 0; c < CHANNELS; c++) d->v[c][Day::N - 1 - a] = pack((Ch)c, x[c]); } };
    fill([](float, float* x) { x[TEMP] = 18, x[HUMID] = 50, x[CO2] = 700; });
    Night n = night(*d, now);
    check(n.known && n.score == 100 && !n.soFar && near(n.from * Day::S / 3600.0, 11, 0.05) && near(n.to * Day::S / 3600.0, 2, 0.05) && !strcmp(n.advice, "Keep it like that"), "a good night, from 10 PM to 7 AM");
    fill([](float h, float* x) { x[TEMP] = 18; x[CO2] = h > 12 ? 900 : 900 + h * 200; });
    n = night(*d, now);
    check(n.score < 75 && n.mood[CO2] == BAD && !strcmp(n.advice, "Leave a door or window ajar") && !n.word[HUMID], "it got stuffy after midnight");
    fill([](float h, float* x) { x[TEMP] = h > 3 && h < 12 ? 25 : 19; x[LIGHT] = h >= 23.5f || h < 6 ? (h > 2 && h < 2.1f ? 40 : 0) : 120; });
    n = night(*d, now);
    check(near(n.from * Day::S / 3600.0, 9.5, 0.1) && near(n.to * Day::S / 3600.0, 3, 0.1) && n.mood[TEMP] == BAD && !strcmp(n.word[TEMP], "Too warm"), "with a light sensor: the dark hours, although somebody got up");
    n = night(*d, 1 * 3600);
    check(n.soFar && n.to == 0, "at 1 AM: so far");
    fill([](float h, float* x) { x[LOUD] = h > 7 && h < 22 ? 60 : 29; });
    n = night(*d, now);
    check(n.known && !n.air && !strcmp(n.head, "A quiet night") && near(n.r[LOUD].mean, 29, 0.1) && !strcmp(n.word[LOUD], "Quiet"), "it only listened: a quiet night, and nothing about the air");
    fill([](float h, float* x) { x[TEMP] = 18, x[LOUD] = h > 2 && h < 2.5f ? 62 : 29; });
    n = night(*d, now);
    check(n.air && n.score == 100 && !strcmp(n.head, "Good air") && n.mood[LOUD] == BAD && !strcmp(n.advice, "Quieter is better for sleep"), "half an hour of a party: loud, but the air was good");
    d->clear(86400 * 3);
    check(!night(*d, now).known && !night(*d, 0).known && !night(*d, 86399).known, "nothing measured: nothing to say"); }
  puts("-- what it means");
  check(near(dewPoint(20, 50), 9.26, 0.05) && near(dewPoint(25, 100), 25, 0.05), "dew point");
  check(near(waterGrams(20, 50), 8.65, 0.08), "water in the air");
  check(near(feelsLike(32.2222f, 70), 41, 0.4) && near(feelsLike(21, 50), 20.6, 0.6) && feelsLike(10, 50) == 10, "90 F at 70 % feels like 106 F");
  check(near(seaLevel(954.61f, 11.75f, 500), 1013.25, 0.1), "500 m up, at sea level");
  check(near(climbed(1000, 999.65f, 20), 3.0, 0.1) && climbed(1000, 1001, 20) < -8, "one floor is 0.35 hPa");
  check(near(humidAt(40, 25, 23), 45.1, 0.3), "2 C cooler, the same water: 45 %");
  check(!strcmp(comfort(21, 45).word, "Comfortable") && !strcmp(comfort(21, 20).word, "Very dry") && !strcmp(comfort(27, 65).word, "Sticky") && !strcmp(comfort(10, 45).word, "Cold") && !strcmp(comfort(21, NAN).word, "Comfortable"), "comfort");
  check(freshness(600).mood == FINE && freshness(1300).mood == NOTE && freshness(2500).mood == BAD, "CO2");
  check(near(niceStep(3.2f, 4), 1, 1e-4) && near(niceStep(0.13f, 4), 0.05, 1e-4) && near(niceStep(900, 4), 500, 1e-2) && niceStep(0, 4) == 1 && niceStep(NAN, 4) == 1, "steps on a scale");

  puts("-- a year");
  { bool good = true; int y, m, d;
    for (int32_t n = 0; n < 40000; n++) { dateOf(n, y, m, d); good &= dayNumber(y, m, d) == n && m >= 1 && m <= 12 && d >= 1 && d <= 31; }
    dateOf(20817, y, m, d);
    check(good && dayNumber(1970, 1, 1) == 0 && dayNumber(2026, 12, 30) == 20817 && y == 2026 && m == 12 && d == 30 && dayNumber(2028, 3, 1) - dayNumber(2028, 2, 28) == 2, "dates");
    static Year q; q.clear();
    Range r; r.lo = 18, r.hi = 24, r.mean = 21, r.n = 90;
    q.today(1000); check(q.put(TEMP, 0, r) && !q.put(TEMP, 0, r) && q.oldest(TEMP) == 0 && q.oldest(CO2) == -1, "a day");
    q.today(1010); check(near(q.at(TEMP, 10).hi, 24, 0.01) && !q.known(TEMP, 0) && q.oldest(TEMP) == 10, "ten days later");
    r.n = 40, r.hi = 22; check(!q.put(TEMP, 10, r) && near(q.at(TEMP, 10).hi, 24, 0.01), "half of the day known: the better one stays");
    r.lo = 17; check(q.put(TEMP, 10, r) && near(q.at(TEMP, 10).lo, 17, 0.01) && near(q.at(TEMP, 10).hi, 24, 0.01) && !q.put(TEMP, 10, r), "but a colder hour in it counts");
    q.today(1005); check(q.oldest(TEMP) == 5, "the clock was five days ahead");
    q.today(1005 + 400); check(q.oldest(TEMP) == -1, "after more than a year it is gone"); }

  puts("-- what stands out");
  { static Day d; d.clear(0);
    auto co2 = [](float h) { return h > 5 ? 900.0f : h > 3 ? 900 + (5 - h) * 400 : h > 2 ? 420 + 1280 * expf(-4 * (3 - h)) : 450 + (2 - h) * 100; };  // h: hours ago
    for (int a = 0; a < Day::N; a++) d.v[CO2][Day::N - 1 - a] = pack(CO2, co2(a / 30.0f)), d.v[LIGHT][Day::N - 1 - a] = pack(LIGHT, a > 120 && a < 330 && a != 200 ? 0.4f : a == 200 ? NAN : 300), d.v[HUMID][Day::N - 1 - a] = pack(HUMID, a < 90 ? 66 : 50);
    const Airing r = airings(d);
    check(r.n == 1 && near(r.from, 90, 1.5) && near(r.perHour, 4, 0.3) && near(r.high, 1700, 10) && r.low < 460, "aired once, three hours ago, four times the air an hour");
    d.v[CO2][Day::N - 60] = NOTHING, d.v[CO2][Day::N - 80] = NOTHING;
    check(airings(d).n == 1, "with a hole in it too");
    const Spell s = darkest(d, Day::N);
    check(s.from == 329 && s.to == 121, "dark for seven hours, a hole does not count");
    int known; check(lasting(d, HUMID, Day::N, [](float v) { return v > 60; }, &known) == 90 && known == 720, "damp for three hours");
    d.clear(0); check(!airings(d).n && darkest(d, Day::N).from == darkest(d, Day::N).to, "nothing known, nothing said");
    for (int a = 0; a < Day::N; a++) d.v[CO2][Day::N - 1 - a] = pack(CO2, 1500 - a);  check(!airings(d).n, "slowly up: not aired");
    for (int a = 0; a < Day::N; a++) d.v[CO2][Day::N - 1 - a] = pack(CO2, 600 + a);  check(!airings(d).n, "slowly down: nobody aired, they left"); }
  { static Week w; w.clear(0);
    for (int a = 0; a < Week::N; a++) w.v[TEMP][Week::N - 1 - a] = pack(TEMP, 20 + 2 * sinf(a * TWO_PI_ / 96) + (a < 40 ? 3 : 0.2f * (a / 96 % 2)));
    const Usual u = usual(w, TEMP);
    check(u.days == 6 && near(u.mean, 20.1, 0.1) && strange(u, w.at(TEMP, 0), 1.2f) && !strange(u, 20.6f, 1.2f), "three degrees more than at this time on other days");
    w.openGap(100, 400); check(usual(w, TEMP).days < 3 && !strange(usual(w, TEMP), 30, 1), "two days are too few to know"); }

  windows();

  puts("-- dark, and nearly empty");
  { Dusk d; check(d.feed(NAN, 23) && d.feed(NAN, 3) && !d.feed(NAN, 7) && !d.feed(NAN, -1), "dark by the clock");
    check(!d.feed(12, 23) && d.feed(3, 12) && d.feed(12, 12) && !d.feed(25, 12) && !d.feed(12, 12), "dark by the sensor, without flicker"); }
  { LastDrop b; int low = 0, very = 0;
    for (int p = 30; p > 1; p--) for (int i = 0; i < 5; i++) { auto w = b.feed(true, false, p, 3500); low += w == LastDrop::LOW_NOW; very += w == LastDrop::VERY_LOW; bad += w == LastDrop::EMPTY; }
    check(low == 1 && very == 1, "warns twice");
    check(b.feed(true, false, 2, 3250) != LastDrop::EMPTY && b.feed(true, false, 2, 3400) != LastDrop::EMPTY && b.feed(true, false, 2, 3250) != LastDrop::EMPTY && b.feed(false, false, 0, 0) != LastDrop::EMPTY && b.feed(true, false, 2, 3250) != LastDrop::EMPTY && b.feed(true, false, 2, 3240) == LastDrop::EMPTY, "empty after three low voltages in a row");
    check(b.feed(true, true, 2, 3250) == LastDrop::NOTHING_NEW && b.feed(true, false, 9, 3600) == LastDrop::LOW_NOW, "after charging it warns again");
    check(b.feed(true, false, 0, 0) != LastDrop::EMPTY, "a chip that talks nonsense does not switch it off"); }

  puts("-- warnings");
  { Watch w; w.hi = 25; w.lo = 18; uint32_t t = 1000; int said = 0;
    check(!w.feed(24.9f, 0.3f, t), "inside the limits: quiet");
    check(w.feed(25.1f, 0.3f, t += 5000), "too warm: says so");
    for (int i = 0; i < 50; i++) said += w.feed(i % 2 ? 24.9f : 25.1f, 0.3f, t += 5000);
    check(!said && w.out, "no chatter right at the limit");
    for (int i = 0; i < 20; i++) said += w.feed(26, 0.3f, t += 5000);
    check(said == 1, "again after five minutes");
    check(!w.feed(24, 0.3f, t += 5000) && !w.out && w.feed(17, 0.3f, t += 5000), "fine again, then too cold");
    check(!w.feed(NAN, 0.3f, t += 5000) && !w.out, "unplugged: quiet"); }

  puts("-- battery");
  { uint8_t v[360]; memset(v, 255, sizeof v);
    for (int i = 0; i < 30; i++) v[100 + i] = 80 - i / 3;
    for (int i = 0; i < 40; i++) v[200 + i] = (60 + i) | 128;
    check(near(drain(v, 360, 240), 9 / (29 * 240 / 3600.0), 0.01), "percent an hour, charging and sleep left out");
    check(isnan(drain(v, 105, 240)), "too short to say"); }
  printf(bad ? "%d FAILED\n" : "all good\n", bad);
  return bad != 0;
}
