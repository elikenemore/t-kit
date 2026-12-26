// Checks every decoder of toolkit/src/decode.cpp on a PC. Build and run (Git Bash):
//   ~/.local/bin/uv.exe tool run --from ziglang python-zig c++ -std=c++17 -O1 -fsanitize=undefined tools/decode_test.cpp toolkit/src/decode.cpp -o decode_test.exe
//   ./decode_test.exe [millions of random bursts]        the whole check
//   ./decode_test.exe pulses.txt 433.92                  what is in recorded pulses, one burst per line
#include "../toolkit/src/decode.h"
#include <algorithm>
#include <chrono>
#include <map>
#include <math.h>
#include <random>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

using namespace decode;
using Pulses = std::vector<int32_t>;
static int passed = 0, failed = 0;
static std::mt19937 rng(7);
static int rnd(int lo, int hi) { return lo + (int)(rng() % (uint32_t)(hi - lo + 1)); }

static void check(const char* name, bool ok, const std::string& got = "") {
  ok ? passed++ : failed++;
  if (!ok) printf("FAIL  %-46s %s\n", name, got.c_str());
}

// ---- building pulses
static void put(Pulses& p, int v) {  // adds a mark (+) or space (-); equal signs join
  if (!v) return;
  if (!p.empty() && (p.back() > 0) == (v > 0)) p.back() += v;
  else p.push_back(v);
}
static std::string bitsOf(const char* hex, int n = 0) {  // "A3 80" -> "1010001110000000"
  std::string s;
  for (; *hex; hex++) {
    int v = *hex >= '0' && *hex <= '9' ? *hex - '0' : *hex >= 'a' && *hex <= 'f' ? *hex - 'a' + 10 : *hex >= 'A' && *hex <= 'F' ? *hex - 'A' + 10 : -1;
    for (int k = 3; v >= 0 && k >= 0; k--) s += '0' + (v >> k & 1);
  }
  return n ? s.substr(0, n) : s;
}
static std::string flipped(std::string s) { for (char& c : s) if (c == '0' || c == '1') c ^= 1; return s; }
static std::string manch(const std::string& s, bool one = true) {  // one: 1 = on-off
  std::string h;
  for (char c : s) h += (c == '1') == one ? "10" : "01";
  return h;
}
static void halfBits(Pulses& p, const std::string& h, int T) { for (char c : h) put(p, c == '1' ? T : -T); }
static void pwmBits(Pulses& p, const std::string& s, int m1, int s1, int m0, int s0) {
  for (char c : s) put(p, c == '1' ? m1 : m0), put(p, c == '1' ? -s1 : -s0);
}
// What a receiver does to it: marks longer by `skew`, jitter, silence cut off the end
static Pulses air(Pulses p, int skew, int jitter) {
  if (!p.empty() && p.back() < 0) p.pop_back();
  for (int32_t& v : p) {
    int w = v + (abs(v) > 3000 ? 0 : skew) + (jitter ? rnd(-jitter, jitter) : 0);  // a mark grows, a space shrinks
    v = v > 0 ? std::max(20, w) : std::min(-20, w);
  }
  return p;
}
static std::string str(const Reading& r) {
  char s[300];
  snprintf(s, sizeof s, "%s id %u (%x) ch %d %.1fC %.0f%% %.1fhPa %.1fkPa rain %.1f wind %.1f open %d low %d %s x%d", r.model, r.id, r.id, r.channel, r.tempC,
           r.humidity, r.hPa, r.kPa, r.rainMm, r.windKmh, r.open, r.lowBattery, r.checked ? "checked" : "unchecked", r.times);
  return s;
}

// ---- remotes
struct RemoteCase { const char* name; float mhz; Pulses p; const char* model; const char* text; bool fixed; int skew; };
static std::vector<RemoteCase> remotes() {
  std::vector<RemoteCase> v;
  auto prof = [](const char* hex) {
    std::string b = bitsOf(hex), h;
    Pulses p;
    for (size_t w = 0; w * 8 < b.size(); w++) {
      std::string d = b.substr(w * 8, 8) + (w ? "0" : "1");
      int ones = std::count(d.begin(), d.end(), '1');
      h += "1110" + manch(d + (ones & 1 ? "1" : "0") + "1");
    }
    for (int k = 0; k < 5; k++) halfBits(p, h, 448), put(p, -4100);
    return p;
  };
  v.push_back({"Proflame 2, 7 words", 315, prof("3b 3f 02 81 06 fe de"), "Proflame 2", "On, flame 6, fan off", true, -27});
  v.push_back({"Proflame 2, 10 words", 315, prof("33 87 05 e1 03 14 c8 00 d5 3c"), "Proflame 2", "On, flame 3, fan off, light 6", true, -27});
  auto rt = [](const char* state) {
    Pulses p;
    for (int k = 0; k < 6; k++) halfBits(p, "110010011011001100100110" + manch("1011001110001111000010101100" + std::string(state) + "1010011100101010011010110"), 208);
    return p;
  };
  v.push_back({"RT8220A off", 303.825f, rt("00111001110110101011"), "Honeywell RT8220A", "Off", true, -45});
  v.push_back({"RT8220A flame 4 fan 2", 303.825f, rt("01111100011011110111"), "Honeywell RT8220A", "On, flame 4, fan 2", true, -45});
  auto sky = [](const char* hex, bool old) {
    Pulses p;
    for (int k = 0; k < 6; k++) {
      if (old) put(p, 10000), put(p, -4000), pwmBits(p, bitsOf(hex), 1010, 505, 505, 1010), put(p, -8000);
      else pwmBits(p, bitsOf(hex), 950, 500, 480, 1000), put(p, -2500);
    }
    return p;
  };
  v.push_back({"Skytech 3301 on", 304.05f, sky("F7FF158F", false), "Skytech 3301", "On, fan off", true, 40});
  v.push_back({"Skytech 3301 off", 304.05f, sky("F7FF1588", false), "Skytech 3301", "Off", true, 40});
  v.push_back({"Skytech 3301 on with fan", 304.05f, sky("F7FF159F", false), "Skytech 3301", "On, fan on", true, 40});
  v.push_back({"Skytech 1040 on", 303.87f, sky("5046768F", true), "Skytech 1040", "On, fan off", true, 40});
  v.push_back({"Skytech 1040 off", 303.87f, sky("50467688", true), "Skytech 1040", "Off", true, 40});
  auto plain = [](const std::string& s, int u) {
    Pulses p;
    for (int k = 0; k < 6; k++) pwmBits(p, s, 3 * u, u, u, 3 * u), put(p, u), put(p, -31 * u);
    return p;
  };
  v.push_back({"Smart-Stat II on", 303.75f, plain("111101111010001110110001", 434), "Smart-Stat style", "On", true, 40});
  v.push_back({"Smart-Stat II off", 303.75f, plain("111101111010001110110011", 434), "Smart-Stat style", "Off", true, 40});
  v.push_back({"24-bit remote", 433.92f, plain(bitsOf("5A3C81"), 350), "24-bit remote", "Code 5A3C81", true, 50});
  v.push_back({"24-bit remote, fast", 315, plain(bitsOf("5A3C81"), 200), "24-bit remote", "Code 5A3C81", true, 40});
  Pulses h;
  for (int k = 0; k < 6; k++) put(h, 380), put(h, -14300), pwmBits(h, bitsOf("0C8D9E"), 380, 1420, 1430, 460);
  put(h, 380);
  v.push_back({"Heatilator", 433.92f, h, "Heatilator style", "On", true, 30});
  auto rc = [](const char* tail) {
    Pulses p;
    static const int pre[] = {800, 425, 375, 425, 900, 425, 400, 1225, 900};
    std::string s = std::string("023113223012321203311202") + tail;
    for (int k = 0; k < 5; k++) {
      int sign = 1;
      for (int x : pre) put(p, sign * x), sign = -sign;
      for (char c : s) {
        put(p, sign * (c < '2' ? 1500 : 675)), sign = -sign;
        put(p, sign * (c & 1 ? 900 : 400)), sign = -sign;
      }
      put(p, -18000);
    }
    return p;
  };
  v.push_back({"RC300 on", 433.92f, rc("22222231332332302232232"), "IntelliFire RC300", "On", true, 40});
  v.push_back({"RC300 off", 433.92f, rc("22222321332333202232223"), "IntelliFire RC300", "Off", true, 40});
  Pulses kl;
  for (int k = 0; k < 4; k++) {
    for (int i = 0; i < 12; i++) put(kl, 400), put(kl, i == 11 ? -4000 : -400);
    pwmBits(kl, bitsOf("9D31C7A25F60B3C1") + "01", 400, 800, 800, 400);
    put(kl, -16000);
  }
  v.push_back({"KeeLoq", 315, kl, "KeeLoq remote", nullptr, false, 40});
  return v;
}

static void testRemotes() {
  for (const RemoteCase& c : remotes()) {
    for (int noise = 0; noise < 5; noise++) {
      Remote r;
      Pulses p = air(c.p, noise == 1 ? c.skew : noise == 2 ? c.skew / 2 : 0, noise * 5);
      bool ok = remote(p.data(), p.size(), c.mhz, r) && !strcmp(r.model, c.model) && (!c.text || r.text == c.text) && r.fixed == c.fixed;
      check((std::string(c.name) + ", noise " + std::to_string(noise)).c_str(), ok, std::string(r.model) + " / " + r.text);
      Frame f;
      bool got = frame(p.data(), p.size(), f);
      char s[120];
      snprintf(s, sizeof s, "n %d x%d gap %d unit %d bits %d %s", f.n, f.repeats, f.gapUs, f.unitUs, f.bits, f.coding);
      check((std::string(c.name) + ", frame").c_str(), got && f.repeats >= (strstr(c.name, "RT82") ? 1 : 3), s);
      if (!noise) printf("  %-24s %s | %s\n", c.name, s, r.text.c_str());
      check((std::string(c.name) + ", frame decodes").c_str(), remote(f.us, f.n, c.mhz, r) && !strcmp(r.model, c.model), r.model);
      check((std::string(c.name) + ", rolling").c_str(), looksRolling(f, c.mhz) == !c.fixed, s);
      // the same again with other noise is the same
      Pulses p2 = air(c.p, 10, 12);
      Frame f2;
      frame(p2.data(), p2.size(), f2);
      check((std::string(c.name) + ", same twice").c_str(), compare(f, f2) == SAME, std::to_string(compare(f, f2)));
    }
  }
  auto frameOf = [](const char* name) {
    static Frame f[8]; static int at = 0;
    Frame& x = f[at++ & 7];
    for (const RemoteCase& c : remotes()) if (!strcmp(c.name, name)) { Pulses p = air(c.p, 20, 10); frame(p.data(), p.size(), x); }
    return x;
  };
  check("on and off differ by a setting", compare(frameOf("Skytech 3301 on"), frameOf("Skytech 3301 off")) == OTHER_SETTING);
  check("RT8220A settings", compare(frameOf("RT8220A off"), frameOf("RT8220A flame 4 fan 2")) == OTHER_SETTING);
  check("RC300 settings", compare(frameOf("RC300 on"), frameOf("RC300 off")) == OTHER_SETTING);
  check("other kinds", compare(frameOf("Skytech 3301 on"), frameOf("KeeLoq")) == DIFFERENT);
  check("24-bit and Proflame", compare(frameOf("24-bit remote"), frameOf("Proflame 2, 7 words")) == DIFFERENT);
  Pulses a, b;  // two presses of a remote with an unknown 40-bit code that changes
  for (int k = 0; k < 4; k++) pwmBits(a, bitsOf("9D31C7A25F"), 600, 300, 300, 600), put(a, -9000), pwmBits(b, bitsOf("61B07E4419"), 600, 300, 300, 600), put(b, -9000);
  Frame x, y;
  frame(a.data(), a.size(), x), frame(b.data(), b.size(), y);
  check("a changing code is rolling", compare(x, y) == ROLLING, std::to_string(compare(x, y)) + x.coding + y.coding);
}

// ---- sensors
struct SensorCase { const char* name; float mhz; Pulses p; Reading want; int skew = 50; bool tyres = false; };
static Reading want(const char* model, uint32_t id, int ch, float t, float hum, int low, int open = -1, float hPa = NAN, float kPa = NAN) {
  Reading r;
  r.model = model, r.id = id, r.channel = ch, r.tempC = t, r.humidity = hum, r.lowBattery = low, r.open = open, r.hPa = hPa, r.kPa = kPa;
  return r;
}
static bool close(float a, float b, float d) { return isnan(a) == isnan(b) && (isnan(a) || fabsf(a - b) <= d); }
static bool same(const Reading& a, const Reading& b) {
  return !strcmp(a.model, b.model) && a.id == b.id && a.channel == b.channel && close(a.tempC, b.tempC, 0.06f) && close(a.humidity, b.humidity, 0) &&
         a.lowBattery == b.lowBattery && a.open == b.open && close(a.hPa, b.hPa, 0.1f) && close(a.kPa, b.kPa, 0.6f);
}
static std::string lsb(const char* nibbles) {  // Oregon: every hex digit with its lowest bit first
  std::string b = bitsOf(nibbles), o;
  for (size_t i = 0; i + 3 < b.size(); i += 4) o += {b[i + 3], b[i + 2], b[i + 1], b[i]};
  return o;
}
static std::string diffManch(const std::string& s, char last) {  // always a change between bits, none inside = 1
  std::string h;
  for (char c : s) {
    char a = last == '1' ? '0' : '1', b = c == '1' ? a : last;
    h += a, h += b, last = b;
  }
  return h;
}
static std::vector<SensorCase> sensors() {
  std::vector<SensorCase> v;
  auto acu = [](const char* hex, int lead, int m1, int s1, int m0, int s0, int gap, int times, bool inv = false, int n = 0) {
    Pulses p;
    for (int k = 0; k < times; k++) {
      for (int i = 0; i < 4; i++) put(p, lead), put(p, -lead);
      pwmBits(p, inv ? flipped(bitsOf(hex, n)) : bitsOf(hex, n), m1, s1, m0, s0), put(p, -gap);
    }
    return p;
  };
  v.push_back({"Acurite Tower", 433.92f, acu("2F 15 44 CA 09 F3 4E", 608, 404, 208, 212, 400, 2000, 3), want("Acurite Tower", 12053, 3, 26.7f, 74, 0)});
  v.push_back({"LaCrosse TX141TH", 433.92f, acu("E7 11 2C 0A 9E", 833, 417, 208, 208, 417, 200, 12), want("LaCrosse TX141", 231, 2, -20, 10, 0)});
  v.push_back({"LaCrosse TX141TH, one copy", 433.92f, acu("18eed3f56180", 833, 417, 208, 208, 417, 200, 1, true, 41), want("LaCrosse TX141", 231, 2, -20, 10, 0)});
  v.push_back({"Geevon TX16", 433.92f, acu("f4 00 2a c0 39 aa 55 aa 11 80", 728, 500, 250, 250, 500, 300, 4, false, 73), want("Geevon TX16", 244, 1, 18.4f, 57, 0)});
  v.push_back({"Geevon TX19", 433.92f, acu("8a 00 2f 30 51 aa 55 aa b3 80", 728, 500, 250, 250, 500, 300, 4, false, 73), want("Geevon TX19", 138, 1, 25.5f, 81, 0)});
  auto ppm = [](const char* hex, int n, int mark, int zero, int one, int gap, int times) {
    Pulses p;
    std::string b = bitsOf(hex, n);
    for (int k = 0; k < times; k++) {
      for (char c : b) put(p, mark), put(p, c == '1' ? -one : -zero);
      put(p, mark), put(p, -gap);
    }
    return p;
  };
  v.push_back({"Acurite 606TX", 433.92f, ppm("A3 80 65 EA", 32, 470, 1970, 3925, 9128, 6), want("Acurite 606TX", 163, 1, 10.1f, NAN, 0)});
  v.push_back({"Nexus", 433.92f, ppm("B510BEF47", 36, 490, 976, 1955, 3950, 12), want("Nexus", 0xB5, 2, 19, 71, 1)});
  v.back().p = ppm("B51"  "0BEF47", 36, 490, 976, 1955, 3950, 12);
  v.push_back({"TS-808", 433.92f, ppm("DA8F45500", 36, 490, 976, 1955, 3950, 12), want("TS-808", 0xDA, 1, -18.7f, NAN, 0)});
  v.push_back({"Prologue", 433.92f, ppm("95A00D53A", 36, 500, 2000, 4000, 9000, 7), want("Prologue", 0x5A, 1, 21.3f, 58, -1)});
  Pulses w;
  for (char c : bitsOf("FF 4A 50 D5 3A") ) put(w, c == '1' ? 524 : 1500), put(w, -1000);
  {  // its checksum, worked out here
    uint8_t m[4] = {0x4A, 0x50, 0xD5, 0x3A}, c = 0;
    for (uint8_t x : m) { c ^= x; for (int k = 0; k < 8; k++) c = c & 0x80 ? c << 1 ^ 0x31 : c << 1; }
    for (int k = 7; k >= 0; k--) put(w, c >> k & 1 ? 524 : 1500), put(w, -1000);
  }
  v.push_back({"Fine Offset WH2", 433.92f, w, want("Fine Offset WH2", 0xA5, -1, 21.3f, 58, -1)});
  auto ore = [](const char* nib, bool v3) {
    std::string b = std::string(v3 ? 24 : 16, '1') + "0101" + lsb(nib), h;
    for (char c : b) h += v3 ? (c == '1' ? "10" : "01") : (c == '1' ? "0110" : "1001");
    Pulses p;
    for (int k = 0; k < 2; k++) halfBits(p, h, 488), put(p, -9000);
    return p;
  };
  v.push_back({"Oregon THGR122N", 433.92f, ore("1d20 1 8f 0 602 0 85 4 14 0000", false), want("Oregon THGR122N", 248, 1, 20.6f, 58, 0)});
  v.push_back({"Oregon THN132N", 433.92f, ore("ec40 1 d7 0 202 0 73 0000", false), want("Oregon THN132N", 125, 1, 20.2f, NAN, 0)});
  v.push_back({"Oregon THGR810", 433.92f, ore("f824 0 25 4 380 0 16 a 44 0000", true), want("Oregon THGR810", 82, -1, 8.3f, 61, 1)});
  std::string am = std::string(12, '1') + "01" + bitsOf("46 03 34 61 0F 9C");
  Pulses a;
  halfBits(a, manch(am + am + am), 500);
  v.push_back({"Ambient F007TH", 433.92f, a, want("Ambient F007TH", 3, 4, 22.28f, 15, 0), 40});
  Pulses h;
  for (int k = 0; k < 6; k++) halfBits(h, manch("111111111111111" "0" + bitsOf("8A A9 9B C0 D8 82"), false), 143), put(h, -10000);
  v.push_back({"Honeywell 5811", 345, h, want("Honeywell 5800", 698779, -1, NAN, NAN, 0, 1), 25});
  Pulses g;
  for (int k = 0; k < 2; k++) {
    put(g, 1104), put(g, -400);
    for (char c : "0000000000001" + bitsOf("E0 E5 52 81 14 A0", 46)) put(g, 124), put(g, c == '1' ? -244 : -120);
    put(g, 124), put(g, -9000);
  }
  v.push_back({"GE motion sensor", 319.5f, g, want("GE motion sensor", 0xAA707, -1, NAN, NAN, 0, 1), 25});

  auto one = [&](const char* name, float mhz, const std::string& half, int T, const Reading& r, int skew = 8) {
    Pulses p;
    halfBits(p, half, T);
    v.push_back({name, mhz, p, r, skew, true});
  };
  auto T = [](const char* m, uint32_t id, float kPa, float t, int low) { return want(m, id, -1, t, NAN, low, -1, NAN, kPa); };
  one("Elantra 2012 tire", 315, "01010101010101010101010101" "0111000101010101" + manch(bitsOf("02 4C 80 1A 2A 5F C0 0D"), false), 50, T("Hyundai/Kia tire", 0x801a2a5f, 62, 26, 0));
  one("Chrysler tire", 315, manch(std::string(16, '1')) + manch(bitsOf("5c 3e 52 85 2e 62 53 4b 0e 68")), 52, T("Chrysler tire", 0x3e52852e, 228.9f, 25, -1));
  std::string z(48, '0');
  one("GM tire", 315, manch(bitsOf("0000000000004c90007847c1a700575a0", 130)).substr(1), 120, T("GM tire", 0x7847c1a7, 0, 27, 0), 40);
  one("GM tyre, 96 kPa", 433.92f, manch(bitsOf("0000000000004d93007847c1a72358820", 130)).substr(1), 120, T("GM tire", 0x7847c1a7, 96.25f, 28, 0), 40);
  // the rest has no recorded message: these are built from the description of the format
  auto crc = [](std::vector<uint8_t> b, uint8_t poly, uint8_t c) {
    for (uint8_t x : b) { c ^= x; for (int k = 0; k < 8; k++) c = c & 0x80 ? c << 1 ^ poly : c << 1; }
    return c;
  };
  auto bin = [](const std::vector<uint8_t>& b) { std::string s; for (uint8_t x : b) for (int k = 7; k >= 0; k--) s += '0' + (x >> k & 1); return s; };
  std::vector<uint8_t> m = {0x12, 0x34, 0x56, 0x78, 0x80 | 156 >> 1, 0, 61, (uint8_t)~156};
  m[4] = 1 << 7 | 156 >> 1, m[5] = (156 & 1) << 7 | 61 >> 1, m[6] = (61 & 1) << 7 | 5;
  m.push_back(crc(m, 7, 0x80));
  one("Toyota tire", 315, "10101010101010100001111" "00" "1010100111101" + diffManch(bin(m), '1').substr(1), 52, T("Toyota tire", 0x12345678, 220.6f, 21, -1));
  v.back().p.clear();
  halfBits(v.back().p, "0101010101010101010100111" "1" + diffManch(bin(m), '1'), 52);
  std::vector<uint8_t> f = {0x12, 0x34, 0x56, 0x78, 132, 77, 0x08};
  f.push_back(0);
  for (int i = 0; i < 7; i++) f[7] += f[i];
  one("Ford tire", 315, "0101010101010101010101010110" + manch(bin(f)), 52, T("Ford tire", 0x12345678, 227.5f, 21, -1));
  std::vector<uint8_t> y = {0x40, 0x12, 0x34, 0x56, 0x78, 1, 160, 71, 0};
  y.push_back(crc(y, 7, 0xAA));
  one("Hyundai VDO tire", 433.92f, "0101010101010101010101010110" + manch(bin(y)), 52, T("Hyundai tire", 0x12345678, 220, 21, -1));
  std::vector<uint8_t> o = {160, 71, 0x12, 0x34, 0x56, 0x78, 0};
  o.push_back(crc(o, 7, 0));
  one("Honda tire", 433.92f, "010101010101" "11011010111000110101010" + manch(bin(o), false), 50, T("Honda tire", 0x12345678, 220.6f, 21, -1));
  return v;
}

static Reading readAny(const SensorCase& c, const Pulses& p, bool& ok) {
  Reading r;
  ok = c.tyres ? tyre(p.data(), p.size(), c.mhz, r) : sensor(p.data(), p.size(), c.mhz, r);
  return r;
}
static void testSensors() {
  for (const SensorCase& c : sensors()) {
    bool ok;
    for (int noise = 0; noise < 7; noise++) {
      static const int SKEW[] = {0, 1, -1, 0, 0, 1, -1}, JITTER[] = {0, 0, 0, 1, 2, 1, 1};
      Pulses p = air(c.p, SKEW[noise] * c.skew, JITTER[noise] * (c.tyres ? c.skew > 20 ? 10 : 4 : c.mhz < 400 ? 10 : 16));
      if (noise > 2) {  // noise before and after
        Pulses q;
        for (int k = 0; k < 30; k++) put(q, rnd(20, 900)), put(q, -rnd(20, 3000));
        put(q, -8000);
        q.insert(q.end(), p.begin() + (p[0] < 0), p.end());
        put(q, -7000);
        for (int k = 0; k < 30; k++) put(q, rnd(20, 900)), put(q, -rnd(20, 3000));
        p = q;
      }
      Reading r = readAny(c, p, ok);
      check((std::string(c.name) + ", noise " + std::to_string(noise)).c_str(), ok && same(r, c.want), str(r));
      if (!noise) printf("  %-28s %s\n", c.name, str(r).c_str());
    }
    // cut off anywhere: nothing, or the right thing
    for (size_t n = 0; n <= c.p.size(); n += 3) {
      Pulses p(c.p.begin(), c.p.begin() + n), q(c.p.end() - n, c.p.end());
      Reading r = readAny(c, p, ok);
      check((std::string(c.name) + ", cut at the end").c_str(), !ok || same(r, c.want), str(r));
      r = readAny(c, q, ok);
      check((std::string(c.name) + ", cut at the start").c_str(), !ok || same(r, c.want), str(r));
    }
    // a wrong bit must not give a wrong reading
    int wrong = 0, right = 0;
    for (int k = 0; k < 2000; k++) {
      Pulses p = c.p;
      for (int j = 0; j < 3; j++) p[rng() % p.size()] *= rnd(0, 1) ? 2 : 0.5;
      Reading r = readAny(c, p, ok);
      ok && same(r, c.want) ? right++ : wrong += ok;
    }
    if (wrong) printf("  %-28s 3 broken pulses: %d right, %d wrong of 2000\n", c.name, right, wrong);
    check((std::string(c.name) + ", broken pulses").c_str(), wrong <= (strstr(c.name, "GE ") ? 80 : 8), std::to_string(wrong));
  }
}

static void testPackets() {
  struct { const char* hex; Reading r; float rain; } CASES[] = {
      {"30 C3 81 D5 5C 2A CF", want("Ambient WH31", 0xC3, 1, 6.9f, 92, 0), NAN},
      {"37 06 B2 6F 39 D3 6A", want("Ambient WH31B", 6, 4, 22.3f, 57, 0), NAN},
      {"30 35 C2 2F 3C 0F A1", want("Ambient WH31", 0x35, 5, 15.9f, 60, 0), NAN},
      {"30 C9 A2 1E 40 0C 05", want("Ambient WH31", 0xC9, 3, 14.2f, 64, 0), NAN},
      {"30 2B B2 14 3D 94 F2", want("Ambient WH31", 0x2B, 4, 13.2f, 61, 0), NAN},
      {"30 44 92 13 3E 0E 65", want("Ambient WH31", 0x44, 2, 13.1f, 62, 0), NAN},
      {"E4 52 7A 29 27 39 39", want("Ambient WH32", 69, -1, 23.4f, 41, 0, -1, 1004.1f), NAN},
      {"E5 02 72 28 27 21 C9 BB", want("Ambient WH32", 80, -1, 22.6f, 40, 0, -1, 1001.7f), NAN},
      {"40 00 CD 6F 10 00 00 64 F0", want("Ecowitt WH40", 0xCD6F, -1, NAN, NAN, 0), 0},
      {"24 bf 0a e2 06 4e 08 02 00 4a 00 01 00 00 00 8f 07", want("Ambient WS-2902", 191, -1, 11.8f, 78, 0), 18.8f},
      {"24 50 67 e2 87 41 00 00 00 01 00 02 00 00 00 8c 14", want("Ambient WS-2902", 80, -1, 24.7f, 65, 0), 0.25f},
      {"24 1c 88 01 ca 63 00 00 00 33 00 00 00 00 00 ac d5 01 ff ff ff 00 2f 83 5a", want("Ambient WS-2902", 28, -1, 5.8f, 99, 0), 12.95f},
  };
  for (auto& c : CASES) {
    std::string b = bitsOf(c.hex);
    std::vector<uint8_t> m;
    for (size_t i = 0; i + 7 < b.size(); i += 8) m.push_back(strtol(b.substr(i, 8).c_str(), nullptr, 2));
    Reading r;
    bool ok = packet915(m.data(), m.size(), r);
    printf("  %s\n", str(r).c_str());
    check(c.hex, ok && same(r, c.r) && close(r.rainMm, c.rain, 0.06f), str(r));
    size_t whole = m.size();
    for (int k = 0; k < 14; k++) m.push_back(rng());  // the radio takes more bytes than there are
    check("with a tail", packet915(m.data(), m.size(), r) && same(r, c.r), str(r));
    int bad = 0;
    for (size_t i = 0; i < whole * 8; i++) {
      m[i / 8] ^= 1 << (i & 7);
      if (packet915(m.data(), m.size(), r) && !same(r, c.r)) bad++;
      m[i / 8] ^= 1 << (i & 7);
    }
    check("one wrong bit", !bad, std::to_string(bad) + " " + c.hex);
    for (size_t k = 0; k < whole; k++) check("cut off", !packet915(m.data(), k, r) || same(r, c.r), str(r));
  }
}

// Noise. Nothing may crash, and noise must not become a sensor.
static void testNoise(double millions) {
  static const float MHZ[] = {433.92f, 315, 345, 319.5f, 303.875f};
  static const int UNITS[] = {208, 612, 490, 50, 120, 143, 350, 1000, 250};
  std::map<std::string, int> seen[3];
  long total = (long)(millions * 1e6);
  double worst = 0;
  for (long k = 0; k < total; k++) {
    Pulses p;
    int kind = k % 3, n = kind == 2 ? rnd(40, 400) : rnd(0, 300), unit = UNITS[rng() % 9];
    float mhz = MHZ[rng() % 5];
    p.reserve(n);
    if (kind == 0) {  // any lengths: what a noisy channel gives
      for (int i = 0; i < n; i++) { int v = exp(rnd(300, 900) / 100.0); p.push_back(i & 1 ? -v : v); }
      if (n && k % 999 == 0) p[rng() % n] = rng(), p[rng() % n] = INT32_MIN, p[rng() % n] = 0, p[rng() % n] = INT32_MAX;
    } else if (kind == 1) {  // random multiples of one length
      for (int i = 0; i < n; i++) { int v = unit * rnd(1, 3) + rnd(-20, 20); p.push_back(i & 1 ? -v : v); }
    } else {  // the timing of a real format with random bits, sent once
      std::string b;
      for (int i = 0; i < n / 2; i++) b += '0' + (rng() & 1);
      switch (rng() % 4) {
        case 0: pwmBits(p, b, 2 * unit, unit, unit, 2 * unit); break;
        case 1: for (char c : b) put(p, 490), put(p, c == '1' ? -1950 : -976); break;
        case 2: for (char c : b) put(p, 490), put(p, c == '1' ? -3950 : -1976); break;
        default: halfBits(p, "101010101010101010101010" + manch(b), unit);
      }
    }
    Reading r;
    Remote m;
    if (sensor(p.data(), p.size(), mhz, r)) seen[kind][std::string("sensor ") + r.model]++;
    if (tyre(p.data(), p.size(), mhz, r)) seen[kind][std::string("tyre ") + r.model]++;
    if (remote(p.data(), p.size(), mhz, m)) seen[kind][std::string("remote ") + m.model]++;
    if (k % 16 == 0) {
      static Frame f, g;
      auto t = std::chrono::steady_clock::now();
      if (frame(p.data(), p.size(), f)) looksRolling(f, mhz), compare(f, g), g = f;
      worst = std::max(worst, std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count());
    }
    uint8_t b[32];
    for (uint8_t& x : b) x = rng();
    static const uint8_t TYPES[] = {0x30, 0x37, 0x40, 0x20, 0x51, 0x68, 0x24, 0xE4, 0xD1};
    if (k % 2) b[0] = TYPES[rng() % 9];
    if (packet915(b, rng() % 33, r)) seen[k % 2 ? 2 : 0][std::string("packet ") + r.model]++;
  }
  static const char* NAME[] = {"random lengths", "random multiples of one length", "right timing, random bits"};
  for (int kind = 0; kind < 3; kind++) {
    printf("  %.1f million bursts, %s:", millions / 3, NAME[kind]);
    int sensors = 0;
    for (auto& x : seen[kind]) printf(" %s %d,", x.first.c_str(), x.second), sensors += x.first[0] == 's' || x.first[0] == 't' ? x.second : 0;
    printf("\n");
    if (kind == 0) check("noise is no sensor", !sensors, std::to_string(sensors));
  }
  Reading r;
  Remote m;
  Frame f;
  check("nothing", !sensor(nullptr, 0, 433.92f, r) && !remote(nullptr, 5, 315, m) && !tyre(nullptr, 9, 315, r) && !packet915(nullptr, 9, r) && !frame(nullptr, 9, f));
}

static int fromFile(const char* path, float mhz) {
  FILE* f = fopen(path, "r");
  if (!f) return printf("cannot open %s\n", path), 1;
  std::string line;
  int c;
  auto look = [&]() {
    Pulses p;
    for (const char* s = line.c_str(); *s;) {
      char* e;
      long v = strtol(s, &e, 10);
      if (e == s) break;
      if (v) p.push_back((int32_t)v);
      s = e;
    }
    line.clear();
    if (p.size() < 8) return;
    Reading r;
    Remote m;
    Frame x;
    bool any = false;
    if (frame(p.data(), p.size(), x)) printf("  frame: n %d x%d gap %d unit %d bits %d %s rolling %d\n", x.n, x.repeats, x.gapUs, x.unitUs, x.bits, x.coding, looksRolling(x, mhz));
    if (remote(p.data(), p.size(), mhz, m)) printf("  remote: %s id %u: %s\n", m.model, m.id, m.text.c_str()), any = true;
    if (sensor(p.data(), p.size(), mhz, r)) printf("  sensor: %s\n", str(r).c_str()), any = true;
    if (tyre(p.data(), p.size(), mhz, r)) printf("  tyre: %s\n", str(r).c_str()), any = true;
    if (!any) printf("  nothing known (%d pulses)\n", (int)p.size());
  };
  while ((c = fgetc(f)) != EOF) c == '\n' ? look() : (void)(line += (char)c);
  look();
  fclose(f);
  return 0;
}

int main(int argc, char** argv) {
  if (argc > 2) return fromFile(argv[1], atof(argv[2]));
  testRemotes();
  testSensors();
  testPackets();
  testNoise(argc > 1 ? atof(argv[1]) : 0.3);
  printf("%d passed, %d failed\n", passed, failed);
  return failed != 0;
}
