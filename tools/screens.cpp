// Draws the screens of the Room and Battery apps, the home screen and the start-up on a PC, with the firmware's own drawing code
// (toolkit/src and TFT_eSPI), and presses the knob a few thousand times to see that nothing breaks. The readings are invented.
// tools/screens.sh builds and starts it. out/NAME.ppm are the pictures.
#include <time.h>
#include <map>
#include "../toolkit/src/apps.h"
#include "../toolkit/src/core_internal.h"
#include "../toolkit/src/extender.h"
#include "../toolkit/src/guest.h"
#include "../toolkit/src/room_core.h"

// ================================================================ the rest of the device, pretended
static uint32_t ms = 60000;
static uint32_t rtc0 = 0;
static time_t wall = 0;
uint32_t millis() { return ms; }
uint64_t esp_clk_rtc_time() { return (uint64_t)(ms / 1000 + rtc0) * 1000000; }
SPIClass SPI;
TwoWire Wire;
Files LittleFS;
static std::map<std::string, std::string> disk;
size_t fs::File::size() const { return disk[path].size(); }
size_t fs::File::read(uint8_t* b, size_t n) { auto& f = disk[path]; n = std::min(n, f.size() - at); memcpy(b, f.data() + at, n); at += n; return n; }
static size_t space = 1 << 20;  // what is left for one file
size_t fs::File::write(const uint8_t* b, size_t n) { n = std::min(n, space); disk[path].append((const char*)b, n); return n; }
bool Files::exists(const char* p) { return disk.count(p); }
fs::File Files::open(const char* p, const char* mode) { fs::File f; f.path = p; f.good = *mode == 'w' || disk.count(p); if (*mode == 'w') disk[p] = ""; return f; }
bool Files::remove(const char* p) { return disk.erase(p); }
bool Files::rename(const char* a, const char* b) { disk[b] = disk[a]; disk.erase(a); return true; }

Settings settings;
Power power;
TFT_eSPI tft;
TFT_eSprite canvas(&tft);
std::vector<App*> apps;
static App* current = nullptr;
static std::string answer;
static bool wentHome = false;
void goHome() { wentHome = true; }
void openApp(const char* id) { for (App* a : apps) if (!strcmp(a->id, id)) { if (current && current != a) current->exit(); current = a; a->enter(); } }
bool isOpen(const App* a) { return current == a; }
App* currentApp() { return current; }
App* findApp(const String& id) { for (App* a : apps) if (id == a->id) return a; return nullptr; }
void noteActivity() {}
void sleepNow(uint32_t) { for (App* a : apps) a->sleeping(); }
void powerOff() {}
namespace leds { void fill565(uint16_t, uint8_t) {} void show() {} void off() {} }
namespace sfx { void tick() {} void ok() {} void err() {} void tone(float, int, float) {} }
namespace store {
static std::map<std::string, JsonDocument> docs;
bool load(const char* p, JsonDocument& d) { if (!docs.count(p)) return false; d.n = docs[p].n; return true; }
bool save(const char* p, const JsonDocument& d) { docs[p] = d; return true; }
}
namespace net { bool timeValid() { return wall != 0; } }
extern "C" time_t time(time_t* t) noexcept { const time_t v = wall ? wall + ms / 1000 : ms / 1000; if (t) *t = v; return v; }
namespace cmd {
void reply(const JsonDocument& d) { answer.clear(); d.n->print(answer); }
void event(const JsonDocument& d) { reply(d); }
void error(const String& s) { answer = "error: " + s.s; }
void ok() { answer = "ok"; }
bool listening() { return true; }
}
namespace guest { bool on() { return false; } int phones() { return 0; } }
namespace extender { bool on() { return false; } int count() { return 0; } }
namespace scripts { const std::vector<App*>& all() { static std::vector<App*> none; return none; } }

// ================================================================ pictures
static void save(const std::string& name) {
  FILE* f = fopen(("out/" + name + ".ppm").c_str(), "wb");
  if (!f) { puts("make a folder called out first"); exit(1); }
  fprintf(f, "P6 %d %d 255\n", SCREEN_W, SCREEN_H);
  const uint8_t* p = (const uint8_t*)canvas.getPointer();
  for (int i = 0; i < SCREEN_W * SCREEN_H; i++, p += 2) {
    const uint16_t c = p[0] << 8 | p[1];
    const uint8_t rgb[3] = {(uint8_t)((c >> 11) * 255 / 31), (uint8_t)((c >> 5 & 63) * 255 / 63), (uint8_t)((c & 31) * 255 / 31)};
    fwrite(rgb, 1, 3, f);
  }
  fclose(f);
}
static void frame() {
  canvas.fillSprite(col::bg);
  if (current) current->draw(canvas); else home::draw(canvas);
  ui::drawToast(canvas);
}
static void pass(const Input& in, int dt = 33) { ms += dt; for (App* a : apps) a->background(); if (current) current->loop(in); frame(); }

struct Dummy : App { using App::App; void loop(const Input&) override {} void draw(TFT_eSprite&) override {} };

// An SHT41 for temperature and humidity and a BMP390 for pressure, pretended on the wires
static bool plugged = false;
static int loose = 0;  // of a hundred words, so many get lost, and half as many arrive wrong
static float airC = 22, airH = 45;
static uint32_t rawP = 0x6bb3cb;
static void plugIn() {
  static uint8_t reg = 0;
  static uint8_t r[256];
  static const uint8_t CAL[] = {0x98, 0x6c, 0xa9, 0x4a, 0xf9, 0xe3, 0x1c, 0x61, 0x16, 0x06, 0x01, 0x51, 0x4a, 0xde, 0x5d, 0x03, 0xfa, 0xf9, 0x0e, 0x06, 0xf5};
  memcpy(r + 0x31, CAL, sizeof CAL);
  r[0] = 0x60, r[3] = 0x70, r[7] = 0xd1, r[8] = 0xba, r[9] = 0x82;
  Wire.onWrite = [](int a, const std::vector<uint8_t>& b) {
    if (rand() % 100 < loose) return false;
    if (!plugged || (a != 0x44 && a != 0x77)) return false;
    if (!b.empty()) reg = b[0];
    if (a == 0x77 && b.size() == 2) r[b[0]] = b[1];
    return true;
  };
  Wire.onRead = [](int a, int n) {
    std::vector<uint8_t> o;
    if (!plugged || rand() % 100 < loose) return o;
    r[4] = rawP, r[5] = rawP >> 8, r[6] = rawP >> 16;
    if (a == 0x77) for (int i = 0; i < n; i++) o.push_back(r[(reg + i) & 255]);
    if (a == 0x44) for (float v : {(airC + 45) / 175 * 65535, (airH + 6) / 125 * 65535}) {
      const uint8_t b[2] = {(uint8_t)((int)v >> 8), (uint8_t)(int)v};
      o.insert(o.end(), {b[0], b[1], room::crc8(b, 2)});
    }
    if (rand() % 200 < loose && o.size()) o[rand() % o.size()] ^= 1 << rand() % 8;
    return o;
  };
}

static int bad = 0;
static void check(bool ok, const char* what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; }
extern char __start_rtcmem[], __stop_rtcmem[];  // the memory that survives sleep
static void copyOut() {
  FILE* f = fopen("out/room.bin", "wb");
  fwrite(disk["/room.bin"].data(), 1, disk["/room.bin"].size(), f);
  fclose(f);
  f = fopen("out/rtc.bin", "wb");
  fwrite(__start_rtcmem, 1, __stop_rtcmem - __start_rtcmem, f);
  fclose(f);
}

// Slept for this many minutes and woke up: the memory for that and its clock went on. Awake for 10 minutes each time
static int slept(int minutes, int times) {
  const uint32_t was = rtc0;
  for (int k = 0; k < times; k++) check(!system(("./screens woke " + std::to_string(ms / 1000 + rtc0 + (k + 1) * minutes * 60 + k * 600) + (k + 1 == times ? " last" : "")).c_str()), "sleep and wake");
  rtc0 = was;
  return 0;
}
static int woke(uint32_t at, bool last) {
  static char b[65536];
  FILE* f = fopen("out/room.bin", "rb");
  disk["/room.bin"].assign(b, fread(b, 1, sizeof b, f));
  fclose(f);
  f = fopen("out/rtc.bin", "rb");
  if (fread(__start_rtcmem, 1, __stop_rtcmem - __start_rtcmem, f) != size_t(__stop_rtcmem - __start_rtcmem)) return 1;
  fclose(f);
  ms = 0;
  rtc0 = at;
  canvas.setColorDepth(16);
  canvas.createSprite(SCREEN_W, SCREEN_H);
  apps = {roomApp(), batteryApp()};
  power.ok = true;
  power.tempC = 24;
  power.percent = 50;
  for (int i = 0; i < 1200; i++) pass(Input(), 500);
  roomApp()->sleeping();
  copyOut();
  if (!last) return 0;
  // Ten naps of 7 minutes and ten times 10 minutes awake: the curve from before has to begin 170 minutes ago, 85 steps
  roomApp()->command("history", "inside 6");
  std::vector<float> v;
  for (const char* p = strchr(answer.c_str(), '[') + 1; *p && *p != ']'; p = *p == ',' ? p + 1 : p) { v.push_back(*p == 'n' ? NAN : atof(p)); while (*p && *p != ',' && *p != ']') p++; }
  int step = 0;
  while (step < 180 && !(v[179 - step] > 26)) step++;
  printf("the old curve begins %d steps ago\n", step);
  if (step < 84 || step > 86) return 1;
  roomApp()->command("history", "inside 48");
  v.clear();
  for (const char* p = strchr(answer.c_str(), '[') + 1; *p && *p != ']'; p = *p == ',' ? p + 1 : p) { v.push_back(*p == 'n' ? NAN : atof(p)); while (*p && *p != ',' && *p != ']') p++; }
  step = 0;
  while (step < 100 && !(v[v.size() - 1 - step] > 26)) step++;
  printf("and in the week %d steps ago\n", step);
  batteryApp()->command("history", "6");
  int known = 0;
  for (const char* p = strstr(answer.c_str(), "50"); p; p = strstr(p + 2, "50")) known++;
  printf("the battery wrote down %d values\n", known);
  return step < 10 || step > 12 || known < 25;
}

// Started again after a power cut: the clocks begin at zero, and only ten minutes later the real time is known
static int later(bool broken) {
  char b[65536];
  FILE* f = fopen("out/room.bin", "rb");
  disk["/room.bin"].assign(b, fread(b, 1, sizeof b, f));
  fclose(f);
  remove("out/room.bin");
  disk["/room.tmp"] = "half";  // the power went while it was saving
  canvas.setColorDepth(16);
  canvas.createSprite(SCREEN_W, SCREEN_H);
  ms = 1000;
  apps = {roomApp()};
  power.ok = true;
  power.tempC = 24;
  openApp("room");
  auto hours = [&](std::vector<float>& v) {
    v.clear();
    roomApp()->command("history", "inside 6");
    for (const char* p = strchr(answer.c_str(), '[') + 1; *p && *p != ']'; p = *p == ',' ? p + 1 : p) { v.push_back(*p == 'n' ? NAN : atof(p)); while (*p && *p != ',' && *p != ']') p++; }
  };
  std::vector<float> v;
  for (int i = 0; i < 1200; i++) pass(Input(), 500);
  hours(v);
  if (broken) return !(v.size() == 180 && v[179] == 24 && isnan(v[150]) && !disk.count("/room.tmp"));
  check(!disk.count("/room.tmp"), "what a power cut left behind is gone");
  check(v.size() == 180 && v[179] == 24 && v[176] == 24 && v[168] > 26, "after a power cut the old curve is still there, right before the new one");
  wall = 1798680600 + 3600 + 3 * 3600;  // three hours after it was saved
  for (int i = 0; i < 20; i++) pass(Input(), 500);
  hours(v);
  int gap = 0, at = 179;
  while (at > 0 && !isnan(v[at])) at--;
  while (at > 0 && isnan(v[at])) at--, gap++;
  check(gap >= 88 && gap <= 92 && v[at] > 26, "when the clock is set, it moves back by the three hours without power");
  return bad;
}

int main(int argc, char** argv) {
  if (argc > 2 && !strcmp(argv[1], "woke")) return woke(strtoul(argv[2], nullptr, 10), argc > 3);
  if (argc > 1) return later(argc > 2);
  canvas.setColorDepth(16);
  canvas.createSprite(SCREEN_W, SCREEN_H);
  static Dummy sound("sound", "Sound", "Level, spectrum, tuner, recorder", Icon::Sound, rgb(74, 222, 128)), clock("clock", "Clock", "Alarms, timers, weather", Icon::Clock, rgb(45, 212, 191)), set("settings", "Settings", "Screen, sound, time, about", Icon::Gear, rgb(148, 163, 184));
  apps = {roomApp(), &sound, &clock, batteryApp(), &set};
  for (App* a : apps) a->shelf = TOOLS;
  setenv("TZ", "CST6CDT,M3.2.0,M11.1.0", 1);
  tzset();
  wall = 1798680600 - ms / 1000;  // Dec 30, 2026
  power.ok = true, power.percent = 72, power.tempC = 30.4f, power.fullMah = 1236, power.leftMah = 890, power.designMah = 1300, power.ma = -124, power.mv = 3910;

  home::enter();
  for (int i = 0; i < 40; i++) { ms += 33; frame(); }
  canvas.fillSprite(col::bg);
  ui::splash(canvas, 0.6f);
  save("start");
  for (App* a : {roomApp(), batteryApp()}) {
    openApp(a->id);
    a->command("demo", "1");
    int pages = 0;
    sscanf(answer.c_str(), "{\"ok\":true,\"pages\":%d", &pages);
    for (int n = 1; n <= pages; n++) {
      a->command("demo", String(n));
      timespec t0, t1;
      clock_gettime(CLOCK_MONOTONIC, &t0);
      for (int i = 0; i < 60; i++) { ms += 33; frame(); }
      clock_gettime(CLOCK_MONOTONIC, &t1);
      if (getenv("SPEED")) printf("%s %d: %.2f ms a frame here\n", a->id, n, ((t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6) / 60);
      save(std::string(a->id) + "_" + (n < 10 ? "0" : "") + std::to_string(n));
    }
    Input back;
    back.back = true;
    a->loop(back);
    a->exit();
  }

  // ---------------------------------------------------------------- the real app, without any sensor: an hour of the warmth in the case
  App* room = roomApp();
  openApp("room");
  for (int i = 0; i < 7200; i++) { power.tempC = 30 + 2 * sinf(i / 900.0f); pass(Input(), 500); }
  save("real_now");
  room->command("now", "");
  puts(answer.c_str());
  check(answer.find("\"caseC\":") != std::string::npos && answer.find("tempC") == std::string::npos, "says only what it can know");
  room->command("history", "inside 1");
  check(std::count(answer.begin(), answer.end(), ',') >= 30 && std::count(answer.begin(), answer.end(), 'n') < 8, "an hour is written down");
  room->sleeping();
  check(disk.count("/room.bin") && !disk.count("/room.tmp"), "going to sleep saves it");
  copyOut();
  check(!system((std::string(argv[0]) + " later").c_str()), "a new start reads it");
  copyOut();
  slept(7, 10);
  printf("the file has %d bytes\n", (int)disk["/room.bin"].size());
  check(!room->command("bad", ""), "an unknown command is not answered");
  for (const char* c : {"history", "history x 3", "history temp 900", "correct temp 20", "correct temp", "height 99999", "page 6", "page 99", "zero", "clear", "days", "days x"}) {
    const std::string s = c;
    const size_t sp = s.find(' ');
    answer.clear();
    if (!room->command(s.substr(0, sp), sp == std::string::npos ? String() : String(s.substr(sp + 1)))) continue;  // unknown: the core says so
    if (answer.rfind("error", 0)) { printf("     %s -> %s\n", c, answer.c_str()); check(false, "a bad command gets an error"); }
  }

  // ---------------------------------------------------------------- with sensors on the wires
  plugIn();
  plugged = true;
  for (int i = 0; i < 1200; i++) { airC = 22 + 0.3f * sinf(i / 200.0f); pass(Input(), 200); }
  room->command("now", "");
  puts(answer.c_str());
  check(answer.find("\"tempC\":2") != std::string::npos && answer.find("\"hPa\":983.7") != std::string::npos && answer.find("\"sensors\":2") != std::string::npos, "two sensors are found and read");
  save("real_sensors");
  room->command("warn", "warm 24");
  check(room->busy(), "a warning keeps it awake");
  airC = 26;
  bool warned = false;
  for (int i = 0; i < 100; i++) { pass(Input(), 200); if (answer.find("\"warning\":\"temp\"") != std::string::npos) { warned = true; save("real_warning"); answer.clear(); } }
  check(warned, "26 C with a limit of 24: it warns");
  current->exit();
  current = nullptr;
  home::enter();
  for (int i = 0; i < 250; i++) pass(Input(), 33);
  save("home");
  openApp("room");
  plugged = false;
  for (int i = 0; i < 400; i++) pass(Input(), 200);
  room->command("now", "");
  check(answer.find("tempC") == std::string::npos && answer.find("\"sensors\":0") != std::string::npos, "pulled out: gone within a minute");
  room->command("warn", "warm off");

  // ---------------------------------------------------------------- things that go wrong
  plugged = true;
  airC = 22;
  for (int i = 0; i < 300; i++) pass(Input(), 200);
  srand(3);
  loose = 10;
  int seen = 0, wrong = 0;
  for (int i = 0; i < 20000; i++) {
    pass(Input(), 200);
    if (i % 10) continue;
    room->command("now", "");
    float t = NAN, p = NAN;
    if (const char* q = strstr(answer.c_str(), "\"tempC\":")) t = atof(q + 8);
    if (const char* q = strstr(answer.c_str(), "\"hPa\":")) p = atof(q + 6);
    seen += !isnan(t) && !isnan(p);
    wrong += (!isnan(t) && fabsf(t - 22) > 0.5f) || (!isnan(p) && fabsf(p - 983.7f) > 3);
  }
  printf("loose contact: readings in %d of 2000 looks, %d of them wrong\n", seen, wrong);
  check(seen > 1900 && wrong < 20, "a loose contact hardly shows");
  loose = 0;

  const std::string whole = disk["/room.bin"];
  space = 5000;
  answer.clear();
  current->exit();
  openApp("room");
  frame();
  save("storage_full");
  room->command("now", "");
  check(disk["/room.bin"] == whole && !disk.count("/room.tmp") && answer.find("notSaved") != std::string::npos, "storage full: says so, and the old file stays whole");
  space = 1 << 20;
  pass(Input(), 6000);
  current->exit();
  openApp("room");
  room->command("now", "");
  check(disk["/room.bin"] != whole && answer.find("notSaved") == std::string::npos, "space again: saved");
  for (int kind = 0; kind < 3; kind++) {
    const std::string good = disk["/room.bin"];
    if (kind == 0) disk["/room.bin"].resize(9000);
    if (kind == 1) disk["/room.bin"][7777] ^= 8;
    if (kind == 2) disk["/room.bin"].clear();
    copyOut();
    check(!system((std::string(argv[0]) + " later broken").c_str()), kind == 0 ? "half a file: starts afresh" : kind == 1 ? "one wrong bit: starts afresh" : "an empty file: starts afresh");
    disk["/room.bin"] = good;
  }

  plugged = false;
  for (int i = 0; i < 400; i++) pass(Input(), 200);
  power.usb = power.charging = false;
  power.ma = -180;
  for (int i = 0; i < 200; i++) pass(Input(), 4000);
  openApp("battery");
  power.ma = -90;
  for (int i = 0; i < 100; i++) pass(Input(), 4000);
  batteryApp()->command("apps", "");
  puts(answer.c_str());
  check(answer.find("\"id\":\"room\"") < answer.find("\"id\":\"battery\"") && answer.find("\"ma\":90") != std::string::npos, "it knows which app took how much");
  openApp("room");

  // ---------------------------------------------------------------- a child with the knob
  srand(7);
  for (int i = 0; i < 40000; i++) {
    Input in;
    const int r = rand() % 100;
    if (r < 40) in.turn = rand() % 9 - 4;
    else if (r < 60) in.click = true;
    else if (r < 70) in.hold = true;
    else if (r < 74) in.back = true;
    if (rand() % 400 == 0) room->command("demo", String(1 + rand() % 15));
    if (rand() % 700 == 0) plugged = !plugged;
    if (rand() % 900 == 0) power.ok = !power.ok;
    if (rand() % 900 == 0) power.usb = power.charging = !power.usb;
    if (rand() % 50 == 0) wall = wall ? 0 : 1798680600;
    wentHome = false;
    pass(in, rand() % 60);
    if (wentHome) openApp(rand() % 3 ? "room" : "battery");
  }
  check(true, "40000 random presses");
  printf(bad ? "%d FAILED\n" : "all good\n", bad);
  return bad != 0;
}
