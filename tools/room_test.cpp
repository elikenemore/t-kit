// Tests toolkit/src/room_core.h and room_chips.h on a PC, with the examples from the makers' data sheets and made-up sensors on made-up wires.
// c++ -std=c++17 -Itoolkit/src tools/room_test.cpp -o room_test && ./room_test
#include <stdio.h>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <vector>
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

static uint32_t run(Chips& c, uint32_t from, uint32_t ms) { for (uint32_t i = 0; i < ms; i++) c.poll(from + i); return from + ms; }

int main() {
  puts("-- numbers");
  { Regs r; bosch280(r.r);
    Bosch280 c; c.read(r.r + 0x88);
    check(near(c.temp(519888), 25.08, 0.005) && near(c.hPa(415148, c.fine(519888)), 1006.5327, 0.005), "BMP280: the data sheet's example, 25.08 C and 1006.53 hPa"); }
  { Bosch390 c; c.read(CAL390);
    const double t = c.temp(0x82bad1);
    check(near(t, 25.770746, 0.001) && near(c.hPa(0x6bb3cb, t), 983.7055, 0.01), "BMP390: numbers from a real one, 25.77 C and 983.71 hPa"); }
  { const uint8_t b[] = {0xBE, 0xEF}; check(crc8(b, 2) == 0x92, "check byte: the data sheet's example, BEEF is 92"); }
  check(near(shtTemp(0x6666), 25, 0.01) && near(sht4Humid(0x8000), 56.5, 0.01) && near(sht3Humid(0x8000), 50, 0.01), "SHT3x, SHT4x");
  { const uint8_t b[] = {0x1C, 0x80, 0x00, 0x06, 0x00, 0x00}; check(near(ahtHumid(b), 50, 0.01) && near(ahtTemp(b), 25, 0.01), "AHT20"); }
  for (int c = 0; c < CHANNELS; c++) {
    static const float V[] = {-12.34f, 45.6f, 1013.24f, 812, 214, 31.5f};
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
  { Fake w; Chips c(w); run(c, 1000, 1000); check(c.looked && !c.count(), "nothing plugged in");
    const int n = w.asked; run(c, 2000, 7000); check(w.asked - n <= 11, "and then it hardly asks any more"); }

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

  puts("-- weather");
  auto pressure = [](std::function<float(float)> f, int slots) { static Day d; d.clear(0); for (int a = 0; a < slots; a++) d.v[PRESS][Day::N - 1 - a] = pack(PRESS, f(a / 30.0f)); return weather(d); };
  { Weather w = pressure([](float h) { return 990 + h * 1.2f; }, 200); check(near(w.change, -3.6, 0.05) && !w.moved, "falling 3.6 in three hours");
    check(!strcmp(outlook(w.change, NAN).word, "Wind and rain likely"), "that means wind and rain"); }
  { Weather w = pressure([](float h) { return 990 + h * 0.3f - (h < 1 ? 2.4f : 0); }, 200); check(near(w.change, -0.9, 0.1) && w.moved, "carried upstairs an hour ago: only the weather counts"); }
  { Weather w = pressure([](float h) { return h < 2 / 3.0f ? 845.0f : h < 5 / 3.0f ? NAN : 851.0f; }, 90); check(near(w.change, 0, 0.1) && w.moved, "driven up a hill while it slept: no storm"); }
  { Weather w = pressure([](float h) { return h < 0.98f ? 989.64f : h < 1.02f ? 989.82f : 990.0f; }, 90); check(near(w.change, 0, 0.35) && w.moved, "stairs in the middle of a value"); }
  { Weather w = pressure([](float h) { return 990 - h; }, 20); check(isnan(w.change) && w.minutes == 38, "40 minutes are too little"); }
  { Weather w = pressure([](float h) { return h > 0.5f && h < 1.2f ? NAN : 990 - h * 0.5f; }, 90); check(near(w.change, 1.5, 0.1) && !w.moved, "a gap does no harm"); }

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
