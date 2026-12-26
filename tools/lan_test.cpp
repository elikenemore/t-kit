// Tests toolkit/src/lan_core.h on a computer, from the main folder:
//   zig c++ -std=c++17 -O2 -fsanitize=undefined tools/lan_test.cpp -o lan_test && ./lan_test
#include <cstdio>
#include <random>
#include <string>
#include <vector>
#include "../toolkit/src/lan_core.h"
using namespace lan;

static int checks = 0, bad = 0;
#define CHECK(x) do { checks++; if (!(x)) { bad++; if (bad < 30) printf("line %d: %s\n", __LINE__, #x); } } while (0)
static std::mt19937 rng(7);

static std::string nice(const char* s) { char o[40]; friendly(s, o, sizeof o); return o; }
static std::string what(const char* s) { const Rule* r = byName(s); return r ? r->what : ""; }
static uint32_t ip(int a, int b, int c, int d) { uint8_t x[4] = {(uint8_t)a, (uint8_t)b, (uint8_t)c, (uint8_t)d}; uint32_t v; memcpy(&v, x, 4); return v; }

int main() {
  CHECK(nice("Annas-iPhone.lan") == "Annas iPhone");
  CHECK(nice("DESKTOP-4F2A9C1") == "DESKTOP-4F2A9C1");
  CHECK(nice("ESP-7A21B0.home") == "ESP-7A21B0");
  CHECK(nice("esp32-0a1b.lan") == "esp32-0a1b");
  CHECK(nice("192-168-1-20.lan") == "");
  CHECK(nice("192.168.1.20") == "");
  CHECK(nice("unknown") == "" && nice("") == "" && nice("ip-10-0-0-4") == "");
  const char* const LOOKS[][2] = {{"Annas iPhone", "iPhone"}, {"iPhone15", "iPhone"}, {"iPad", "iPad"}, {"Bens-Apple-Watch", "Watch"}, {"Watch", "Watch"}, {"MacBook-Air", "MacBook"}, {"Mac", "Mac"}, {"Machine", ""}, {"DESKTOP-4F2A9C1", "Windows PC"},
      {"55-Plus-Series-TV", "TV"}, {"Living Room TV", "TV"}, {"Roku-Streaming-Stick", "Roku"}, {"ESP-7A21B0", "Smart gadget"}, {"Samsung-Washer", "Washer"}, {"dishwasher", "Dishwasher"}, {"SonosZP", "Sonos speaker"}, {"Galaxy-S24", "Galaxy phone"},
      {"Galaxy-Tab-S9", "Galaxy tablet"}, {"android-3f2a", "Android phone"}, {"PS5-123", "PlayStation 5"}, {"Pixel-9", "Pixel phone"}, {"BRW1234", "Brother printer"}, {"wlan0", "Smart gadget"}, {"Fireplace", "Fireplace"}, {"FireTV-Cube", "Fire TV"},
      {"Echo-Dot", "Echo speaker"}, {"echoes", ""}, {"spcx", ""}, {"Gaming-PC", "Computer"}, {"Bobs PC", "Computer"}, {"", ""}, {"tvs", ""}, {"HS103", "Kasa switch"}, {"spring-cleaner", ""}, {"bluelight", ""}};
  for (auto& l : LOOKS) { CHECK(what(l[0]) == l[1]); if (what(l[0]) != l[1]) printf("  %s -> '%s', not '%s'\n", l[0], what(l[0]).c_str(), l[1]); }

  // the table of makers
  std::vector<uint8_t> t;
  if (FILE* f = fopen("tools/makers.bin", "rb")) { int c; while ((c = fgetc(f)) != EOF) t.push_back(c); fclose(f); }
  CHECK(t.size() > 100000);
  uint32_t n = t.size() > 4 ? t[0] | t[1] << 8 | t[2] << 16 : 0;
  CHECK(4 + n * 5 < t.size() && t.back() == 0);
  for (uint32_t i = 0; i < n; i++) {
    const uint8_t* e = &t[4 + i * 5];
    CHECK(!i || memcmp(e - 5, e, 3) < 0);
    CHECK(4 + n * 5 + (e[3] | e[4] << 8) < t.size());
    uint8_t mac[6] = {e[0], e[1], e[2], 1, 2, 3};
    CHECK(hidden(mac) || makerOf(t.data(), t.size(), mac) == (const char*)&t[4 + n * 5 + (e[3] | e[4] << 8)]);
    if (!hidden(mac)) CHECK(strlen(makerOf(t.data(), t.size(), mac)) > 1 && strlen(makerOf(t.data(), t.size(), mac)) < 24);
  }
  auto maker = [&](int a, int b, int c) { uint8_t m[6] = {(uint8_t)a, (uint8_t)b, (uint8_t)c}; return std::string(makerOf(t.data(), t.size(), m)); };
  CHECK(maker(0x24, 0x0A, 0xC4) == "Espressif");
  CHECK(maker(0xB8, 0x27, 0xEB) == "Raspberry Pi");
  CHECK(maker(0x00, 0x03, 0x93) == "Apple");
  CHECK(maker(0xDA, 0xA1, 0x19) == "");  // made up by a phone
  for (const Rule& r : MAKERS) {  // a rule for a maker that is not in the table would never work
    bool in = false;
    for (size_t i = 4 + n * 5; i < t.size(); i += strlen((const char*)&t[i]) + 1) in |= !strcmp((const char*)&t[i], r.word);
    CHECK(in);
    if (!in) printf("  no maker %s\n", r.word);
  }

  // questions and answers
  uint8_t q[600];
  size_t k = askName(q, sizeof q, ip(192, 168, 1, 20), false);
  CHECK(k == 12 + 27 + 4 && q[2] == 1 && q[5] == 1);
  std::vector<uint8_t> a(q, q + k);
  a[2] = 0x84; a[7] = 1;
  const uint8_t rest[] = {0xC0, 12, 0, 12, 0, 1, 0, 0, 0, 60, 0, 18, 12, 'A', 'n', 'n', 'a', 's', '-', 'i', 'P', 'h', 'o', 'n', 'e', 3, 'l', 'a', 'n', 0};
  a.insert(a.end(), rest, rest + sizeof rest);
  a[k + 11] = 18;
  uint32_t who = 0;
  char name[40] = "";
  CHECK(readName(a.data(), a.size(), who, name, sizeof name) && who == ip(192, 168, 1, 20) && !strcmp(name, "Annas iPhone"));
  uint8_t w[50];
  CHECK(askWindows(w) == 50);
  std::vector<uint8_t> b(w, w + 46);
  b[2] = 0x84; b[5] = 0; b[7] = 1;
  const uint8_t head[] = {0, 33, 0, 1, 0, 0, 0, 0, 0, 60, 2};
  b.insert(b.end(), head, head + sizeof head);
  auto put = [&](const char* s, uint8_t kind, uint8_t flag) { char x[16]; snprintf(x, sizeof x, "%-15s", s); b.insert(b.end(), x, x + 15); b.push_back(kind); b.push_back(flag); b.push_back(0); };
  put("WORKGROUP", 0, 0x84);
  put("BENSPC", 0, 0x04);
  CHECK(readWindows(b.data(), b.size(), name, sizeof name) && !strcmp(name, "BENSPC"));

  // rubbish: cut short, changed at random, and pure noise. In memory of the exact size, so that reading past the end is noticed
  for (int i = 0; i < 400000; i++) {
    std::vector<uint8_t> x = i % 3 == 0 ? a : i % 3 == 1 ? b : std::vector<uint8_t>(rng() % 90);
    if (i % 3 == 2) for (auto& c : x) c = rng();
    else { for (int j = rng() % 5; j > 0; j--) x[rng() % x.size()] = rng(); if (rng() % 2) x.resize(rng() % (x.size() + 1)); }
    x.shrink_to_fit();
    if (x.size() > 2) x[2] |= 0x80;
    if (readName(x.data(), x.size(), who, name, sizeof name)) CHECK(*name && strlen(name) < sizeof name);
    if (readWindows(x.data(), x.size(), name, sizeof name)) CHECK(*name && strlen(name) < sizeof name);
    std::string s((const char*)x.data(), x.size());
    friendly(s.c_str(), name, sizeof name);
    CHECK(strlen(name) < sizeof name);
    byName(name);
  }
  printf("%d checks, %d bad\n", checks, bad);
  return bad != 0;
}
