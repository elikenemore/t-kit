// Draws the screens of the Today, Room, Battery, Clock, Lights and Settings apps, the home screen and the start-up on a PC, with the firmware's own drawing code
// (toolkit/src and TFT_eSPI), and presses the knob a few thousand times to see that nothing breaks. The readings are invented.
// tools/screens.sh builds and starts it. out/NAME.ppm are the pictures.
#include <Update.h>
#include <WiFi.h>
#include <esp_ota_ops.h>
#include <time.h>
#include <unistd.h>
#include <map>
#include "../toolkit/src/apps.h"
#include "screens/fake_mic.h"
#include "../toolkit/src/battery_core.h"
#include "../toolkit/src/core_internal.h"
#include "../toolkit/src/extender.h"
#include "../toolkit/src/guest.h"
#include "../toolkit/src/room_core.h"
#include "today_days.h"

// ================================================================ the rest of the device, pretended
static uint32_t ms = 60000;
static uint32_t rtc0 = 0;
static time_t wall = 0;
static bool ticking = false;  // while a Lua app runs: every look at the clock takes a little
uint32_t millis() { static int n = 0; if (ticking && ++n % 8 == 0) ms++; return ms; }
void delay(int n) { ms += n; }
uint64_t esp_clk_rtc_time() { return (uint64_t)(ms / 1000 + rtc0) * 1000000; }
SPIClass SPI;
TwoWire Wire;
Files LittleFS;
static std::map<std::string, std::string> disk;
static size_t space = 1 << 20;  // what is left for one file
void fs::File::State::flush() { if (waiting.empty()) return; auto& f = disk[path]; f.append(waiting, 0, space > f.size() ? space - f.size() : 0); waiting.clear(); }
fs::File::State::~State() { flush(); }
size_t fs::File::size() const { return disk[s->path].size() + s->waiting.size(); }
size_t fs::File::read(uint8_t* b, size_t n) { auto& f = disk[s->path]; n = std::min(n, f.size() - s->at); memcpy(b, f.data() + s->at, n); s->at += n; return n; }
size_t fs::File::write(const uint8_t* b, size_t n) { s->waiting.append((const char*)b, n); if (s->waiting.size() > 4096) s->flush(); return n; }
void fs::File::close() { s->flush(); s->good = false; }
fs::File fs::File::openNextFile() {  // folders have no files of their own here: /apps is there when something is in it
  const std::string in = s->path == "/" ? "/" : s->path + "/";
  std::string last;
  size_t n = 0;
  for (auto& f : disk) {
    if (f.first.rfind(in, 0)) continue;
    const size_t slash = f.first.find('/', in.size());
    const std::string name = f.first.substr(0, slash);
    if (name == last || n++ < s->at) { last = name; continue; }
    s->at++;
    File r;
    r.s->path = name, r.s->good = true, r.s->dir = slash != std::string::npos;
    return r;
  }
  return File();
}
bool Files::exists(const char* p) { return disk.count(p); }
fs::File Files::open(const char* p, const char* mode) { fs::File f; f.s->path = p; f.s->dir = !strcmp(p, "/") || !strcmp(p, "/apps"); f.s->good = *mode == 'w' || disk.count(p) || f.s->dir; if (*mode == 'w') disk[p] = ""; return f; }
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
static void go(App* a) { if (current && current != a) current->exit(); current = a; a->enter(); }
static char* stackEnd = nullptr;
extern "C" char* pxTaskGetStackStart(void*) { return stackEnd; }
static bool running = false;  // inside the main loop: then another app opens after it, as on the device
static App* wanted = nullptr;
void openApp(const char* id) { if (App* a = findApp(id)) { if (running) wanted = a; else go(a); } }
bool isOpen(const App* a) { return current == a; }
App* currentApp() { return current; }
App* findApp(const String& id) { for (App* a : apps) if (id == a->id) return a; for (App* a : scripts::all()) if (id == a->id) return a; return nullptr; }
void noteActivity() {}
void sleepNow(uint32_t) { for (App* a : apps) a->sleeping(); }
void powerOff() {}
static bool goingOff = false;
bool switchingOff() { return goingOff; }
void closeApps() { for (App* a : apps) a->sleeping(); }
void wakeWithin(uint32_t) {}
bool screenDark() { return false; }
void saveSettings() {}
void setBacklight(uint8_t) {}
static int restarts = 0;
static void talkAgain();
static bool talking = false;
void Chip::restart() { restarts++; if (talking) talkAgain(); }
Chip ESP;
Wlan WiFi;
// A task runs until it has made this many pieces of sound, then it is left standing, as if it went on beside the main loop
struct Enough {};
static int pieces = 0;
int i2s_write(int, const void* from, size_t n, size_t* wrote, unsigned) { static char to[8192]; memcpy(to, from, std::min(n, sizeof to)); *wrote = n; if (++pieces > 60) throw Enough(); return ESP_OK; }
int xTaskCreatePinnedToCore(void (*f)(void*), const char*, int, void* p, int, TaskHandle_t*, int) { pieces = 0; try { f(p); } catch (Enough&) {} return pdPASS; }
static std::map<int, void (*)()> interrupts;
void attachInterrupt(int pin, void (*f)(), int) { interrupts[pin] = f; }
void detachInterrupt(int pin) { interrupts.erase(pin); }
App* wifiApp() { static struct : App { using App::App; void loop(const Input&) override {} void draw(TFT_eSprite&) override {} } a{"wifi", "Wi-Fi", "", Icon::Wifi, 0}; return &a; }
namespace leds { void set(int i, uint8_t, uint8_t, uint8_t) { if (i < 0 || i >= LED_COUNT) abort(); } void fill(uint8_t, uint8_t, uint8_t) {} void hsv(int, uint16_t, uint8_t, uint8_t) {} void setLevel(uint8_t) {} void fill565(uint16_t, uint8_t) {} void show() {} void off() {} }
static bool sounds = false, speakerTaken = false;
static uint32_t touchedAt = 0;
uint32_t untouchedMs() { return ms - touchedAt; }
namespace sfx { void takeover(bool) {} bool taken() { return speakerTaken; } void tick() {} void ok() {} void err() {} void stop() {} bool busy() { return sounds; } float gain() { return 0.5f; } void tone(float, int, float) {} }
namespace net {
bool timeValid() { return wall != 0; }
static bool joined = false;
static int netStatus = 200;
static String netBody;
static Answer waiting;  // the answer comes a little later
bool connect() { if (!settings.ssid.length()) return false; joined = true; return true; }
bool connected() { return joined; }
void off() { joined = false; }
void syncTime() {}
void forgetAll() { settings.ssid = ""; }
static int asks = 0;
bool fetch(const Request&, Answer done, const void*) { waiting = done; asks++; return true; }
void cancel(const void*) { waiting = nullptr; }
static void answerNow() { if (waiting) { Answer w = waiting; waiting = nullptr; w(netStatus, netBody); } }
}
extern "C" time_t time(time_t* t) noexcept { const time_t v = wall ? wall + ms / 1000 : ms / 1000; if (t) *t = v; return v; }
namespace cmd {
static bool aloud = false;  // the "talk" mode
void reply(const JsonDocument& d) { answer.clear(); d.n->print(answer); if (aloud) printf(">%s\n", answer.c_str()); }
static std::vector<Client*> clients;
static std::string stopped;  // what a Lua app stopped with
static Client* asker = nullptr;
bool byScript() { return asker && asker->script; }
void add(Client* c) { clients.push_back(c); }
void remove(Client* c) { clients.erase(std::remove(clients.begin(), clients.end(), c), clients.end()); }
void event(const JsonDocument& d) {
  answer.clear();
  d.n->print(answer);
  if (aloud) printf("!%s\n", answer.c_str());
  if (answer.find("\"event\":\"script\"") != std::string::npos) stopped = answer;
  for (Client* c : clients) c->line(String("!" + answer));
}
void run(Client& from, const String& line) {  // for cmd("...") in a Lua app
  const int a = line.indexOf(' '), b = a < 0 ? -1 : line.indexOf(' ', a + 1);
  App* app = findApp(a < 0 ? line : line.substring(0, a));
  answer.clear();
  asker = &from;
  if (!app || a < 0 || !app->command(b < 0 ? line.substring(a + 1) : line.substring(a + 1, b), b < 0 ? String() : line.substring(b + 1))) answer = "error: unknown";
  asker = nullptr;
  from.line(String(answer.rfind("error: ", 0) == 0 ? ">{\"error\":\"" + answer.substr(7) + "\"}" : answer == "ok" ? ">{\"ok\":true}" : ">" + answer));
}
void error(const String& s) { answer = "error: " + s.s; if (!aloud) return; JsonDocument d; d["error"] = s; std::string o; d.n->print(o); printf(">%s\n", o.c_str()); }
void ok() { answer = "ok"; if (aloud) puts(">{\"ok\":true}"); }
void data(const String& h, const uint8_t* p, size_t n) { answer = "#" + h.s; uint32_t sum = 0; for (size_t i = 0; i < n; i++) sum += p[i]; if (sum == 0x12345678) puts("?"); }
bool listening() { return true; }
}
namespace remote { int updating() { return -1; } }
namespace guest { bool on() { return false; } int phones() { return 0; } }
namespace extender { bool on() { return false; } int count() { return 0; } }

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
static void pass(const Input& in, int dt = 33) {
  ms += dt;
  if (in.any()) touchedAt = ms;
  running = true;
  if (rand() % 8 == 0) net::answerNow();
  for (App* a : apps) a->background();
  if (current) current->loop(in);
  running = false;
  if (wanted) { App* a = wanted; wanted = nullptr; wentHome = false; go(a); }
  frame();
}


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

// The clock: alarms, the timer, what survives sleep, and answers from the internet that make no sense
static bool says(const char* what) { return answer.find(what) != std::string::npos; }
static void ask(App* a, const std::string& line) {
  const size_t sp = line.find(' ');
  answer.clear();
  if (!a->command(line.substr(0, sp), sp == std::string::npos ? String() : String(line.substr(sp + 1)))) answer = "unknown";
}
static void wait(int seconds, int step = 500) { for (int i = 0; i < seconds * 1000 / step; i++) pass(Input(), step); }
static void nap(uint32_t seconds) {  // 0: no sleep, it crashes right now
  if (seconds) for (App* a : apps) a->sleeping();
  FILE* f = fopen("out/rtc.bin", "wb");
  fwrite(__start_rtcmem, 1, __stop_rtcmem - __start_rtcmem, f);
  fclose(f);
  check(!system(("./screens clock " + std::to_string(ms / 1000 + rtc0 + seconds) + " " + std::to_string(seconds)).c_str()), seconds ? "the clock after a nap" : "a crash while the timer rings: it does not ring and crash for ever");
}
static int clockWoke(uint32_t at, uint32_t slept) {
  FILE* f = fopen("out/rtc.bin", "rb");
  if (fread(__start_rtcmem, 1, __stop_rtcmem - __start_rtcmem, f) != size_t(__stop_rtcmem - __start_rtcmem)) return 1;
  fclose(f);
  ms = 0;
  rtc0 = at;
  canvas.setColorDepth(16);
  canvas.createSprite(SCREEN_W, SCREEN_H);
  apps = {clockApp()};
  bool rang = false;
  for (int i = 0; i < 20; i++) { answer.clear(); pass(Input(), 100); rang |= says("\"ringing\":\"timer\""); }
  ask(clockApp(), "status");
  printf("     %s\n", answer.c_str());
  if (slept == 60) return !(says("\"left\":239") && says("\"running\":true") && says("[2000,5000]") && says("\"ms\":719") && !rang);
  if (!slept) return rang || !says("\"running\":false,\"left\":2}");
  if (slept > 3600000) return !says("\"stopwatch\":{\"running\":false,\"ms\":3599999999");
  return !(rang && says("\"ms\":3129"));
}
static void listTests() {
  ui::List l;
  for (int i = 0; i < 300; i++) l.add("Song number " + String(i + 1), String(i % 5 + 2) + ":" + String(i % 50 + 10));
  Input in;
  in.turn = 1;
  for (int i = 0; i < 12; i++) { ms += 200; l.handle(in); }
  check(l.sel == 12, "slowly, one click is one row");
  int clicks = 0;
  for (; l.sel < 299 && clicks < 300; clicks++) { ms += 40; l.handle(in); }
  check(clicks > 30 && clicks < 75, "a knob that spins gets through 300 rows quickly");
  printf("     %d clicks\n", clicks);
  in.turn = -1;
  ms += 40;
  l.handle(in);
  check(l.sel == 298, "back by one: exactly one");
  for (int i = 0; i < 20; i++) { ms += 40; l.handle(in); }
  canvas.fillSprite(col::bg);
  ui::header(canvas, "A long list", col::good);
  l.draw(canvas, col::good);
  save("list-spinning");
  ms += 1000;
  const int at = l.sel;
  l.handle(in);
  check(l.sel == at - 1, "after a rest it is slow again");
  ui::List s;
  for (int i = 0; i < 12; i++) s.add("Row");
  in.turn = 1;
  for (int i = 0; i < 9; i++) { ms += 20; s.handle(in); }
  check(s.sel == 9, "a short list never jumps");
}
// Lua apps, with the real Lua: the examples in the repository, and some that do everything wrong
static std::string readFile(const std::string& path) {
  std::string o;
  if (FILE* f = fopen(path.c_str(), "rb")) { char b[4096]; for (size_t n; (n = fread(b, 1, sizeof b, f));) o.append(b, n); fclose(f); }
  return o;
}
static App* install(const char* id, const std::string& source) {
  String why;
  if (!scripts::save(id, String(source), why)) { printf("     %s\n", why.c_str()); return nullptr; }
  return findApp(id);
}
static std::string trying(const char* id, const std::string& source, int passes = 60) {  // what it stopped with, "" = it goes on
  cmd::stopped.clear();
  if (!install(id, source)) return "does not compile";
  openApp(id);
  for (int i = 0; i < passes; i++) pass(Input());
  return cmd::stopped;
}
static void luaTests(const char* repo) {
  ticking = true;
  char here;
  stackEnd = &here - 300000;  // a PC needs more of it for the same work
  scripts::begin();
  srand(5);
  const std::string book = readFile(std::string(repo) + "/docs/SCRIPTING.md"), from = "```lua\n-- title: Tea timer";
  const size_t tea = book.find(from);
  std::map<std::string, std::string> good{{"tea", tea == std::string::npos ? "" : book.substr(tea + 7, book.find("```", tea + 7) - tea - 7)}};
  for (const char* n : {"air", "focus", "barometer", "morning"}) good[n] = readFile(std::string(repo) + "/examples/" + n + ".lua");
  for (auto& g : good) for (int sensor = 0; sensor < 2; sensor++) {
    plugged = sensor;
    openApp("room");
    for (int i = 0; i < 300; i++) pass(Input(), 100);
    std::string why = g.second.empty() ? "no such file" : trying(g.first.c_str(), g.second, 120);
    if (sensor) save("lua-" + g.first);
    for (int i = 0; i < 1500 && why.empty(); i++) {
      Input in;
      const int r = rand() % 100;
      if (r < 30) in.turn = rand() % 9 - 4; else if (r < 45) in.click = true; else if (r < 50) in.hold = true;
      if (rand() % 100 == 0) wall = wall ? 0 : 1798680600;
      pass(in, rand() % 200);
      why = cmd::stopped;
    }
    check(why.empty(), ("the Lua app " + g.first + (sensor ? " with sensors" : " without a sensor")).c_str());
    if (why.size()) printf("     %s\n", why.c_str());
  }
  // the morning after a night with sensors, and with the microphone that the owner turned on
  plugged = true, ticking = false, fakeMic.db = 33;
  wall = 1798680600 + 2 * 3600 - ms / 1000;  // 9:30 PM
  openApp("room");
  ask(roomApp(), "listen on");
  for (int i = 0; i < 10 * 1800; i++) pass(Input(), 2000);
  ask(roomApp(), "listen off");
  ticking = true;
  check(trying("morning", good["morning"], 60).empty(), "Good morning, after a night");
  save("lua-morning");
  ask(findApp("morning"), "report");
  printf("     %s\n", answer.c_str());
  check(says(" of 100. ") && says("\"Quiet, about 3") && says("Sun 7:37 AM to 5:05 PM") && says("Moon: ") && says("72%"), "it knows the air, the noise, the sun and the battery");
  const size_t know = book.find("```lua\nlocal night = cmd");
  check(know != std::string::npos && trying("tea", book.substr(know + 7, book.find("```", know + 7) - know - 7) + "assert(night.score and night.loud and sky.rise and why)\nfunction draw() end", 10).empty(), "what the guide says about the other apps works");
  printf("     %s\n", cmd::stopped.c_str());
  fakeMic.db = NAN;
  auto stops = [&](const char* source, const char* with, const char* what) {
    const std::string why = trying("naughty", source);
    check(why.find(with) != std::string::npos, what);
    if (why.find(with) == std::string::npos) printf("     %s\n", why.c_str());
    pass(Input());
  };
  stops("function loop() while true do end end", "too long", "a Lua app that never ends is stopped");
  save("lua-stopped");
  stops("function loop() while true do pcall(function() while true do end end) end end", "too long", "also when it catches errors");
  stops("function loop() local t = {} for i = 1, 1e9 do t[i] = {i} end end", "", "or eats memory");
  check(cmd::stopped.find("memory") != std::string::npos || cmd::stopped.find("too long") != std::string::npos, "and it says so");
  stops("local function f() return f() + 1 end function loop() f() end", "", "or calls itself for ever");
  stops("function loop() screen.clear() end", "inside draw", "drawing at the wrong moment");
  stops("local s = string.rep('x', 1e9)", "memory", "a text of a billion letters");
  stops("function loop() string.find(string.rep('a', 30000), string.rep('a?', 30000) .. 'b') end", "", "a search that takes for ever");
  stops("x = setmetatable({}, {__gc = function() while true do end end}) function draw() screen.text('fine', 10, 30) end", "", "one that does not want to go");
  // Every function with arguments that make no sense
  const std::string wild = R"(
local seed = 1
local function rnd(n) seed = (seed * 75 + 74) % 65537; return seed % n + 1 end
local VALUES = {0, 1, -1, 5, 40, 170, 320, 1e9, -1e9, 1e300, 0/0, 1/0, -1/0, 3.7, "", "text", "#12zz34", "#ffffff", "bad", "c4 e4", "x:9", "e\u{301}\u{1F600}\n", string.rep("long ", 400), true, false, {}, {1, 2, 3}, {1, "a", {}}, {a = "red", b = 5}, {"ab.", 7, "ba"}, function() end, math.maxinteger, math.mininteger, "100", "5e3"}
local FROM = {screen = screen, led = led, sound = sound, store = store, json = json, http = {get = http.get, post = http.post}, string = string, table = table, utf8 = utf8, math = math}
local LIST = {}
for m, t in pairs(FROM) do for n, f in pairs(t) do if type(f) == "function" and n ~= "rep" then LIST[#LIST + 1] = {m .. "." .. n, f} end end end
table.sort(LIST, function(a, b) return a[1] < b[1] end)
count, good, bad = 0, 0, {}
local function try(some)
  for i = 1, some do
    local f, a = LIST[rnd(#LIST)], {}
    local n = rnd(9) - 1
    for k = 1, n do a[k] = VALUES[rnd(#VALUES)] end
    count = count + 1
    local fine, why = pcall(f[2], table.unpack(a, 1, n))
    if fine then good = good + 1 elseif #bad < 6 then bad[#bad + 1] = f[1] .. ": " .. tostring(why) end
  end
end
function loop() try(40) end
function draw() screen.clear() try(150) end
function command() return {count, good, bad} end
function event(e) last = e end
)";
  std::string why = trying("wild", wild, 1500);
  ask(findApp("wild"), "count");
  printf("     %s %s\n", answer.c_str(), why.substr(0, 300).c_str());
  check(why.empty() || why.find("memory") != std::string::npos || why.find("too long") != std::string::npos, "every function, called with nonsense");
  openApp("room");
  for (const char* id : {"naughty", "wild", "tea", "air", "focus", "barometer", "morning"}) check(scripts::remove(id), "removed");
  check(scripts::all().empty() && !disk.count("/apps/air.lua") && !disk.count("/apps/air.json"), "all of it is gone");
  plugged = false;
  ticking = false;
}
static void clockTests() {
  App* c = clockApp();
  settings.ssid = "Home";
  const time_t base = 1798680600;  // 7:30 PM in the middle of the USA
  auto at = [&](time_t t) { wall = t - ms / 1000; };
  at(base);
  openApp("room");
  ask(c, "alarm 19:32");
  check(says("\"nextIn\":120") || says("\"nextIn\":119"), "an alarm in two minutes");
  bool rang = false;
  for (int i = 0; i < 260 && !rang; i++) { answer.clear(); pass(Input(), 500); rang = says("\"ringing\":\"alarm\""); }
  check(rang && time(nullptr) >= base + 120 && time(nullptr) <= base + 121, "it rings on time");
  pass(Input());
  check(isOpen(c), "and comes to the front");
  save("alarm");
  Input turn;
  turn.turn = 1;
  pass(turn);
  ask(c, "status");
  check(says("\"ringing\":\"no\"") && says("\"nextIn\":540") && says("\"on\":false"), "turning gives nine minutes more, and once is once");
  rang = false;
  for (int i = 0; i < 1100 && !rang; i++) { answer.clear(); pass(Input(), 500); rang = says("\"ringing\":\"alarm\""); }
  check(rang, "then it rings again");
  Input click;
  click.click = true;
  pass(click);
  ask(c, "status");
  check(says("\"ringing\":\"no\"") && !says("nextIn"), "a click ends it");
  ask(c, "alarm remove 1");
  // The night when clocks jump from 2 to 3: March 14, 2027. Then an alarm for 7:00 on the days around it
  at(1804982400);
  ask(c, "alarm 07:00 daily");
  for (int day = 0; day < 4; day++) {
    ask(c, "alarms");
    const char* n = strstr(answer.c_str(), "\"next\":");
    const time_t t = n ? atol(n + 7) : 0;
    struct tm m;
    localtime_r(&t, &m);
    if (!t || m.tm_hour != 7 || m.tm_min) check(false, "7:00 stays 7:00 when summer time begins");
    at(t + 60);
  }
  ask(c, "alarm remove 1");
  at(base);
  ask(c, "stopwatch reset");
  ask(c, "stopwatch start"); wait(2); ask(c, "stopwatch lap"); wait(3); ask(c, "stopwatch lap"); wait(5);
  ask(c, "timer 300");
  nap(60);
  nap(301);
  nap(1001 * 3600);
  ask(c, "timer 2");
  for (answer.clear(); !says("\"ringing\":\"timer\"");) pass(Input(), 500);
  nap(0);
  ask(c, "stop");
  for (const char* cmd : {"timer stop", "stopwatch reset"}) ask(c, cmd);
  // what the weather service might say
  const std::string good = R"({"current":{"temperature_2m":5.2,"apparent_temperature":2,"weather_code":2,"is_day":1,"wind_speed_10m":14},"hourly":{"time":["2026-12-30T19:00"],"temperature_2m":[5,4,3,2],"precipitation_probability":[0,10,90,null]},"daily":{"time":["2026-12-30","2026-12-31"],"weather_code":[61,3],"temperature_2m_max":[9,7],"temperature_2m_min":[-1,2],"precipitation_probability_max":[20,80]}})";
  const std::string town = R"({"results":[{"name":"Köln","latitude":50.9,"longitude":6.9,"country_code":"DE","admin1":"Nordrhein-Westfalen"},{"name":"Cologne","latitude":45.5,"longitude":9.9,"country_code":"IT"}]})";
  net::netBody = town;
  ask(c, "weather Cologne");
  bool got = false;
  for (int i = 0; i < 100; i++) { pass(Input(), 100); if (says("\"town\":")) { got = true; net::netBody = good; } }
  ask(c, "weather");
  check(got && says("\"temp\":5") && says("\"sky\":\"Some clouds\"") && says("\"day\":\"Wed\""), "a town and its weather");
  puts(answer.c_str());
  srand(5);
  for (int i = 0; i < 4000; i++) {
    std::string b = good;
    for (int k = rand() % 6 + 1; k; k--) {
      const size_t p = rand() % b.size();
      switch (rand() % 4) {
        case 0: b.erase(p, rand() % 40); break;
        case 1: b.insert(p, std::to_string(rand() * (rand() % 2 ? 1 : -1))); break;
        case 2: b[p] = "0123456789-[]{},:\"en"[rand() % 20]; break;
        case 3: b.insert(p, b.substr(rand() % b.size(), rand() % 30)); break;
      }
      if (b.empty()) b = "x";
    }
    net::netBody = b;
    net::netStatus = rand() % 20 ? 200 : 503;
    ms += 31 * 60000;  // time to ask again
    for (int j = 0; j < 12; j++) pass(Input(), 100);
  }
  net::netStatus = 200;
  net::netBody = good;
  check(true, "4000 broken weather answers");
  for (int j = 0; j < 100; j++) pass(Input(), 100);  // one of them can still be on its way, and would count as an answer that nobody asked for
  bool fresh = true, once = true;
  for (int t : {11, 12}) {  // seen as a number with a sign, 25 days are in the past at one of these times
    net::netBody = std::string(good).replace(good.find("5.2"), 3, std::to_string(t));
    ms = (ms + 25 * 86400000u) & ~1u;
    net::asks = 0;
    for (int j = 0; j < 100; j++) pass(Input(), 100);
    ask(c, "weather");
    fresh &= says(("\"temp\":" + std::to_string(t)).c_str());
    once &= net::asks == 1;
    openApp("clock");
  }
  check(fresh, "it still asks for the weather after 25 days");
  check(once, "and one answer is enough");
  ms = 0u - 3600000;
  for (int j = 0; j < 100; j++) pass(Input(), 100);
  ms = 0u - 100, net::asks = 0;
  pass(Input(), 50);
  for (int j = 0; j < 500 && net::waiting; j++) { ms = 0u - 100; pass(Input(), 100); }
  check(!ms && !net::waiting, "an answer in the very moment when the milliseconds begin again");
  for (int j = 0; j < 100; j++) pass(Input(), 100);
  check(net::asks == 1, "is enough too");
  net::netBody = good;
  space = 100;
  ask(c, "face 2");
  space = 1 << 20;
  JsonDocument d;
  check(store::load("/clock.json", d) && !disk.count("/clock.json.tmp"), "a full storage keeps the old settings");
  ask(c, "weather off");
}

// The page of the sun and the moon, at places and times where it is hard to draw
static void sunTests() {
  App* c = clockApp();
  const String usual = settings.tz;
  auto at = [&](const char* tz, time_t t) { settings.tz = tz; setenv("TZ", tz, 1); tzset(); wall = t ? t - ms / 1000 : 0; };
  auto town = [&](const char* name, float lat, float lon) {
    net::netStatus = 200;
    net::netBody = std::string(R"({"results":[{"name":")") + name + R"(","latitude":)" + std::to_string(lat) + R"(,"longitude":)" + std::to_string(lon) + R"(,"country_code":"XX"}]})";
    answer.clear();
    ask(c, (std::string("weather ") + name).c_str());
    for (int i = 0; i < 100 && !says("\"town\":"); i++) pass(Input(), 100);
    net::netStatus = 503;
    ask(c, "sun");
  };
  auto shot = [&](const char* name) { for (int i = 0; i < 80; i++) pass(Input(), 50); save(name); };
  auto when = [&](const char* key) { const char* p = strstr(answer.c_str(), key); return p ? atol(p + strlen(key)) : 0L; };
  settings.ssid = "Home";
  Input turn, click, back;
  turn.turn = 1, click.click = back.back = true;
  ask(c, "weather off");
  ask(c, "hours 12");
  at(usual.c_str(), 1798680600);
  if (current) current->exit();
  current = nullptr;
  openApp("clock");
  pass(Input());
  pass(click);  // the grid of tiles
  Input far;
  far.turn = 4;
  pass(far), pass(click), pass(turn);
  shot("sun_reached");
  ask(c, "sun");
  puts(answer.c_str());
  check(says("\"place\":\"Kansas City\"") && says("guessed") && labs(when("\"rise\":") - 1798637880) < 120 && labs(when("\"set\":") - 1798671900) < 200, "the sun over the middle of the USA, without a town");
  const long full = when("\"nextFull\":"), dark = when("\"nextNew\":");
  check(labs(full - 1800620220) < 300 && labs(dark - 1799353440) < 300 && says("\"moon\":\"Last quarter\""), "and the moon");
  at("PST8PDT,M3.2.0,M11.1.0", 1800620000);  // the day of the full moon
  shot("sun_full_moon");
  town("San Pedro de los Milagros del Valle Alto y Bajo", 0.5f, -118);
  check(says("San Pedro") && says("dayMinutes\":7") && !says("guessed"), "a town with a long name on the equator");
  shot("sun_long_name");
  at("<+03>-3", 1799000000);
  town("Sydney", -33.87f, 151.21f);
  shot("sun_far_away");
  at("PST8PDT,M3.2.0,M11.1.0", 1813520000);  // summer time, and a town so far west in the zone that noon is late
  town("Westend", 64, -176);
  shot("sun_late");
  town("Eastend", 65.5f, -140);
  shot("sun_long_day");
  ask(c, "hours 24");
  shot("sun_24");
  for (int d = 0; d < 60; d++) {  // over the start of a polar day, every moment of it
    at("PST8PDT,M3.2.0,M11.1.0", 1810500000 + d * 20000);
    town("Edge", 67.5f, -140);
    if (!says("\"place\":\"Edge\"")) check(false, "the edge of a polar day");
    if (says("\"rise\":null") && !says("polar")) shot("sun_no_rise");
    else if (says("\"set\":null") && !says("polar")) shot("sun_no_set");
    else shot("sun_edge");
  }
  ask(c, "hours 12");
  ask(c, "weather off");
  at("UTC0", 1798680600);
  ask(c, "sun");
  check(says("\"rise\":null") && says("\"place\":null") && says("\"nextFull\":18"), "in world time only the moon is known");
  shot("sun_no_place");
  settings.ssid = "";
  pass(click);
  shot("sun_no_wifi");
  at("UTC0", 0);
  ask(c, "sun");
  check(says("not set"), "without the time it says so");
  for (int i = 0; i < 40; i++) pass(Input(), 100);
  shot("sun_no_clock");
  settings.ssid = "Home";
  net::netStatus = 200;
  pass(turn), pass(turn), pass(back), pass(back), pass(back);
  check(wentHome, "and the way back leads home");
  wentHome = false;
  at(usual.c_str(), 1798680600);
}

// The long record of the battery: first only the reckoning, then the app with its file. tools/soak.cpp plays months of it
static int32_t dayIn(int64_t t) { return t / 86400; }
static void batteryReckoning() {
  using namespace cell;
  constexpr int64_t D0 = 20800, T0 = D0 * 86400;
  auto book = std::make_unique<Book>();
  Live v;
  uint32_t s = 5000;
  int64_t epoch = T0 + 8 * 3600;
  auto go = [&](int seconds, int percent, bool usb, bool full = false, int every = 4, bool set = true, float warm = 25) {
    for (int i = 0; i < seconds; i += every) { s += every, epoch += every; v.look({s, set ? epoch : 0, percent, usb ? 400 : -100, 1200, 12 * percent, warm, usb, full}, dayIn); }
  };
  auto file = [&] { v.into(*book, s, epoch, dayIn); v.saved(s); };
  auto day = [&](int n) { static Day none; none.clear(0); const Day* d = book->at(D0 + n); return d ? *d : none; };
  // a clock that is three days ahead for a while
  v.begin(), book->clear();
  go(3600, 80, false);
  epoch += 3 * 86400;
  go(3600, 70, false);
  file();
  check(day(0).day == 0 && day(3).lo == 70 && day(3).hi == 80, "a clock three days ahead: it goes by what the clock says");
  epoch -= 3 * 86400;
  go(3600, 60, false);
  file();
  check(day(0).lo == 60 && day(0).hi == 60 && day(0).used == 100, "set right again: the day is this one");
  for (int d = 1; d < 4; d++) { go(86400, 50, false, false, 60); file(); }
  check(day(3).lo == 50 && day(3).hi == 50 && day(3).day == D0 + 3, "and when that day really comes, it begins afresh");
  // the clock that goes on in sleep runs 4% too fast, as it was measured when the chip was cold
  v.begin(), book->clear();
  s = 5000, epoch = T0 + 1800;
  for (int i = 0; i < 4 * 1440; i++) {
    epoch += 60, s += i % 5 ? 62 : 64;
    v.look({s, epoch, 100, 0, 1200, 1200, 25, true, true}, dayIn);
    if (v.waiting()) file();
  }
  check(day(1).cable > 1400 && day(2).cable > 1400 && day(3).cable > 1400, "two clocks that do not run alike: no day gets lost");
  // the clock is set later
  v.begin(), book->clear();
  epoch = T0 + 9 * 3600;
  go(7200, 66, false, false, 4, false);
  file();
  check(!day(0).day && v.open[0].lo == 66, "without the time nothing is counted for a day");
  go(8, 65, false);
  file();
  check(day(0).hi == 66 && day(0).used == 200, "set two hours later: they belong to today");
  v.begin(), book->clear();
  epoch = T0 + 23 * 3600;
  go(7200, 66, false, false, 4, false);
  go(8, 40, false);
  file();
  check(!day(0).day && day(1).hi == 40, "over midnight nobody knows: they are left out");
  // asleep from Friday to Monday
  v.begin(), book->clear();
  epoch = T0 + 12 * 3600;
  go(60, 60, false);
  s += 3 * 86400, epoch += 3 * 86400;
  go(60, 54, false);
  file();
  check(abs(day(0).used - 14) < 3 && abs(day(1).used - 24) < 2 && abs(day(2).used - 24) < 2 && day(1).lo == NO && day(3).hi == 54, "what it takes asleep is spread over the days");
  // charges
  v.begin(), book->clear();
  auto charge = [&](int from, int to, int minutes, bool out = true) { for (int i = 0; i <= minutes * 15; i++) go(4, from + (to - from) * i / (minutes * 15), true, i == minutes * 15 && to == 100); if (out) go(200, to, false); };
  go(600, 20, false);
  charge(20, 100, 120, false);
  go(5 * 3600, 100, true);
  go(40, 100, false), go(600, 100, true), go(200, 100, false);  // loose
  check(v.dones == 1 && v.done[0].minutes == 120 && v.done[0].from == 20 && v.done[0].flags == (SEEN | FILLED | FIRST), "a charge until it is full, though the cable stays in and was loose");
  go(3600, 90, false), charge(90, 91, 10);
  check(v.dones == 1, "a cable for data is no charge");
  go(3600, 60, false);
  s += 3600, epoch += 3600;
  check(!v.look({s, epoch, 64, -100, 1200, 768, 25, false, false}, dayIn) && v.dones == 1, "a few percent more after a rest are no charge");
  go(3600, 60, false);
  s += 4 * 3600, epoch += 4 * 3600;
  check(v.look({s, epoch, 97, -100, 1200, 1164, 25, false, false}, dayIn) && v.dones == 2 && v.done[1].from == 60 && v.done[1].to == 97 && v.done[1].flags == ASLEEP && !v.done[1].at, "charged while it slept: seen from what is in it now");
  file();
  check(book->charges == 2 && book->charge[0].at == T0 + 12 * 3600 + 3 * 86400 + 120 + 600 + 4 && !v.waiting(), "and written down with the time");
  for (int i = 0; i < 30; i++) { go(600, 30, false), charge(30, 80, 30); file(); }
  check(book->charges == 20 && book->charge[19].from == 30 && !(book->charge[0].flags & FIRST), "only the last twenty stay");

  // how it ages
  auto years = [&](int days, const std::function<int(int)>& mah) { book->clear(); for (int a = 0; a <= days; a++) if (const int m = mah(a)) book->make(D0 - a).full = m; return aging(*book, D0, 1300); };
  srand(4);
  auto noise = [](int most) { return rand() % (2 * most + 1) - most; };
  check(years(0, [](int) { return 0; }).word == Aging::NOTHING && years(12, [](int) { return 1236; }).wait == 18, "too early after 12 days");
  check(years(40, [](int a) { return a % 4 ? 0 : 1236; }).word == Aging::EARLY, "and with too few days known");
  int cried = 0, missed = 0;
  float worst = 0;
  for (int i = 0; i < 300; i++) {
    const int days = 30 + rand() % 330;
    cried += years(days, [&](int) { return 1236 + noise(12); }).word != Aging::STEADY;
    const Aging r = years(days, [&](int a) { return 1236 + a * 40 / days + noise(6); });
    missed += r.word != Aging::LOSES;
    worst = std::max(worst, fabsf(r.change + 40));
  }
  printf("     300 batteries: %d times a false alarm, %d times nothing seen, at most %.0f mAh off\n", cried, missed, worst);
  check(!cried && !missed && worst < 16, "it tells a battery that ages from one where only the chip is unsure");
  check(years(200, [](int a) { return a % 50 == 7 ? 640 : 1236; }).word == Aging::STEADY, "a few odd days do not matter");
  check(years(100, [](int a) { return 1290 - a; }).word == Aging::GAINS, "a chip that learns says more");
  // habits
  book->clear();
  check(!habits(*book, D0).lastsH && !habits(*book, D0).fillMin && !habits(*book, D0).fullMin && !habits(*book, D0).hot, "a new one: nothing to say");
  auto add = [&](int from, int minutes, int restHours, int warm) { static uint32_t t = 0; if (!book->charges) t = T0; Charge c = {}; c.at = t, c.out = t + minutes * 60, c.minutes = minutes, c.from = from, c.to = 100, c.warm = warm, c.flags = SEEN | FILLED; t = c.out + restHours * 3600; book->take(c); };
  add(20, 150, 40, 34), add(20, 160, 40, 34);
  check(!habits(*book, D0).lastsH && !habits(*book, D0).fillMin, "two charges are too few");
  add(20, 140, 40, 34), add(20, 150, 40, 41), add(20, 150, 40, 34);
  Habits h = habits(*book, D0);
  check(fabsf(h.lastsH - 50) < 0.1f && h.fillMin == 150 && h.fillFrom == 20 && !h.hot, "80% in 40 hours: a full one lasts 50, and once warm is not often");
  book->charge[2].flags |= FIRST, book->charge[4].flags |= FIRST;
  check(!habits(*book, D0).lastsH, "a time that it did not see does not count");
  book->clear();
  for (int m : {30, 150, 400, 60, 300}) add(20, m, m / 4, 42);
  h = habits(*book, D0);
  check(!h.lastsH && !h.fillMin && h.hot == 5 && h.hotMost == 42, "every time another one: it says nothing about how long, but it was warm");
  for (int a = 0; a < 13; a++) { Day& d = book->make(D0 - a); d.lo = 90, d.hi = 100, d.fullCable = 600; }
  check(!habits(*book, D0).fullMin, "13 days are too few for often");
  { Day& d = book->make(D0 - 13); d.lo = 90, d.hi = 100, d.fullCable = 180; }
  check(habits(*book, D0).fullMin == 570, "14 are enough");
  printf("     %d bytes in the memory for sleep, %d in the file\n", (int)sizeof(Live), (int)sizeof(Book));
  check(sizeof(Live) <= 300, "small");
}
static void batteryTests() {
  batteryReckoning();
  App* b = batteryApp();
  const Power was = power;
  auto live = [&](float hours, int from, int to) {  // the other apps rest meanwhile
    const int n = hours * 900;
    for (int i = 1; i <= n; i++) { ms += 4000; power.percent = from + (to - from) * i / n; power.full = power.usb && power.percent == 100; power.leftMah = 12 * power.percent; b->background(); }
  };
  auto cable = [&](bool in) { power.usb = power.charging = in; power.full = false; power.ma = in ? 500 : -90; };
  if (current) current->exit();
  current = nullptr;
  power.ok = true, power.fullMah = 1236, power.designMah = 1300, power.tempC = 31;
  // one look too many in the same moment
  cable(false);
  live(0.5f, 60, 58);
  ms = ms / 2 * 2;
  auto eaten = [&] { ask(b, "apps"); const char* p = strstr(answer.c_str(), "\"id\":\"home\""); p = p ? strstr(p, "\"mah\":") : p; return p ? atof(p + 6) : 0; };
  power.ma = -3600;
  const double before = eaten();
  for (int i = 0; i < 50; i++) { ms += 4000; b->background(), b->background(); }
  check(fabs(eaten() - before - 200) < 1, "two looks in the same moment count once");
  power.ma = -90;
  // a name longer than what is kept of it
  check(install("my-long-timer", "-- title: Long timer\nfunction draw() end"), "a Lua app with a long name");
  openApp("my-long-timer");
  live(0.3f, 58, 57);
  ask(b, "apps");
  check(says("\"name\":\"Long timer\""), "is still found by it");
  current->exit(), current = nullptr;
  // charged while it slept
  rtc0 += 4 * 3600;
  live(0.01f, 95, 95);
  check(eaten() < 1, "charged while it slept: what the apps took counts from there");
  // days and charges
  disk.erase("/battery.bin");
  const int days = 6;
  for (int i = 0; i < days; i++) { live(20, 95, 30); cable(true); live(2, 30, 100); live(1, 100, 100); cable(false); live(1, 100, 96); }
  check(disk["/battery.bin"].size() == sizeof(cell::Book) && !disk.count("/battery.tmp"), "it is written down");
  ask(b, "days");
  puts(answer.c_str());
  check(says("\"cableMinutes\":[") && says("\"usedMah\":[") && says("It can tell from "), "the days");
  ask(b, "charges");
  puts(answer.c_str());
  check(says("\"from\":30,\"to\":100,\"minutes\":120,\"full\":true,\"warmC\":31") && says("A full battery lasts about 30 hours") && says("Filling it takes about 2 h"), "the charges");
  openApp("battery");
  for (const char* p : {"5", "6", "7"}) { ask(b, std::string("page ") + p); pass(Input()); save(std::string("battery_real_") + p); }
  // turning the knob comes to all pages, and a click on the list goes on in it
  Input turn, click;
  turn.turn = 1, click.click = true;
  ask(b, "page 1");
  for (int i = 0; i < 9; i++) pass(turn);
  turn.turn = -1;
  pass(turn);
  const uint16_t* px = (const uint16_t*)canvas.getPointer();
  std::vector<uint16_t> one(px, px + SCREEN_W * SCREEN_H);
  pass(click);
  check(memcmp(one.data(), px, one.size() * 2), "older ones");
  save("battery_real_older");
  current->exit(), current = nullptr;
  // nothing is lost when the storage is full, and it is not tried all the time
  const std::string whole = disk["/battery.bin"];
  space = 2000;
  live(30, 96, 40);
  check(disk["/battery.bin"] == whole && !disk.count("/battery.tmp"), "no space: the old file stays whole");
  ask(b, "days");
  check(says("\"notSaved\":true"), "and it says so");
  space = 1 << 20;
  live(2, 40, 38);
  ask(b, "days");
  check(disk["/battery.bin"] != whole && !says("notSaved"), "space again: saved, with the day from before");
  // only a day or a charge that is over is worth a write
  const std::string then = disk["/battery.bin"];
  live(1, 38, 37);
  b->sleeping();
  check(disk["/battery.bin"] == then, "going to sleep writes nothing when nothing is over");
  goingOff = true;
  b->sleeping();
  goingOff = false;
  check(disk["/battery.bin"] != then, "but it does before it is switched off");
  // a damaged file
  for (int kind = 0; kind < 3; kind++) {
    const std::string good = disk["/battery.bin"];
    if (kind == 0) disk["/battery.bin"].resize(3000); else if (kind == 1) disk["/battery.bin"][4000] ^= 4; else disk["/battery.bin"].clear();
    check(!batteryFileGood("/battery.bin"), "a damaged file is seen");
    ask(b, "charges");
    check(says("\"charges\":[]"), "and left alone");
    disk["/battery.bin"] = good;
    check(batteryFileGood("/battery.bin"), "a good one is good");
  }
  // without the time
  const time_t real = wall;
  wall = 0;
  ask(b, "days");
  check(says("\"lastDay\":\"20"), "without the time it still shows the days up to the last one");
  openApp("battery");
  ask(b, "page 5");
  pass(Input());
  const std::string keepFile = disk["/battery.bin"];
  disk.erase("/battery.bin");
  live(0.1f, 37, 37);
  ask(b, "days");
  check(says("the clock is not set yet"), "a new one without the time says why there is nothing");
  ask(b, "page 5");
  pass(Input());
  save("battery_no_clock");
  current->exit(), current = nullptr;
  disk["/battery.bin"] = keepFile;
  wall = real;
  power = was;
  openApp("room");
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
  printf("     a gap of %d, then %.1f\n", gap, v[at]);
  check(gap >= 85 && gap <= 92 && v[at] > 26, "when the clock is set, it moves back by the three hours without power");
  return bad;
}

// Files from the version before this one, which knew nothing of loudness: made here byte by byte, as that version wrote them
static std::string oldFile(const std::string& now, bool year) {
  std::string o;
  size_t at = 0;
  auto take = [&](size_t n, size_t skip) { o += now.substr(at, n), at += n + skip; };
  if (year) {
    take(12, 0);
    for (int k = 0; k < 3; k++) take(6 * 2 * 366, 2 * 366);  // lowest, highest, mean
    take(6 * 366, 366);
  } else {
    take(36, 0);
    for (int steps : {720, 672}) take(6 * 2 * steps, 2 * steps), take(6 * 4, 4), take(6 * 2, 2 + 2), take(4, 0);  // values, sums, how many, the step
  }
  const uint32_t size = o.size() + 4;
  o.replace(4, 4, (const char*)&size, 4);
  uint32_t h = 2166136261u;
  for (uint8_t c : o) h = (h ^ c) * 16777619u;
  return o.append((const char*)&h, 4);
}
// Started with such files, as it is after an update or when an old backup comes back
static int older(const std::string& roomBin, const std::string& yearBin, uint32_t rtc) {
  canvas.setColorDepth(16);
  canvas.createSprite(SCREEN_W, SCREEN_H);
  ms = 1000, rtc0 = rtc;
  wall = 1798680600;
  apps = {roomApp()};
  power.ok = true, power.tempC = 24;
  // It comes back with "file restore", which looks at it first
  disk["/room.bin.new"] = roomBin, disk["/year.bin.new"] = yearBin;
  check(roomFileGood("/room.bin.new", false) && roomFileGood("/year.bin.new", true), "files of the version before are good");
  std::string half = roomBin;
  half[9000] ^= 4;
  disk["/bad"] = half, disk["/bad2"] = yearBin.substr(0, 9000);
  check(!roomFileGood("/bad", false) && !roomFileGood("/bad2", true) && !roomFileGood("/year.bin.new", false), "but not when they are damaged");
  disk.erase("/bad"), disk.erase("/bad2");
  answer.clear();
  cabled::restore("room.bin year.bin");
  check(answer == "ok" && restarts == 1 && !disk.count("/room.bin"), "the T-Embed takes them and starts again");
  cabled::takeBack();
  check(disk["/room.bin"] == roomBin && disk["/year.bin"] == yearBin, "and there they are");
  for (int i = 0; i < 40; i++) pass(Input(), 500);
  std::vector<float> v;
  auto values = [&](const char* what) {
    ask(roomApp(), what);
    v.clear();
    for (const char* p = strchr(answer.c_str(), '[') + 1; *p && *p != ']'; p = *p == ',' ? p + 1 : p) { v.push_back(*p == 'n' ? NAN : atof(p)); while (*p && *p != ',' && *p != ']') p++; }
    int n = 0;
    for (float x : v) n += !isnan(x);
    return n;
  };
  const int n = values("history inside 24");
  float lo = 99, hi = 0;
  for (float x : v) if (!isnan(x)) lo = min(lo, x), hi = max(hi, x);
  printf("     %d values of the warmth in the case, %.1f to %.1f\n", n, lo, hi);
  check(n > 30 && hi > 30, "the history from before the update is still there");
  check(values("history temp 24") > 5, "of the sensors too");
  check(!values("history loud 24") && !values("history loud 168"), "loudness begins empty");
  ask(roomApp(), "year inside");
  check(says("\"high\":[") && says("41.5"), "the year goes on");
  ask(roomApp(), "listen on");
  fakeMic.db = 50;
  for (int i = 0; i < 3000; i++) pass(Input(), 50);
  check(values("history loud 1") && fabsf(v.back() - 50) < 0.6f, "from now on it knows how loud it is");
  roomApp()->sleeping();
  check(disk["/room.bin"].size() == 19624 && roomFileGood("/room.bin", false), "and saves in its own form");
  return bad;
}

// All pages with invented values
static void demos(App* a) {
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

bool Files::begin(bool, const char*, int, const char*) {
  static char b[65536];
  FILE* f = fopen("out/room.bin", "rb");
  disk["/room.bin"].assign(b, fread(b, 1, sizeof b, f));
  fclose(f);
  return true;
}
// Asleep, and awake for two seconds every 15 minutes to look at the sensors. Each look is a start of its own
static bool rtcFrom(uint32_t at) {
  FILE* f = fopen("out/rtc.bin", "rb");
  const bool ok = fread(__start_rtcmem, 1, __stop_rtcmem - __start_rtcmem, f) == size_t(__stop_rtcmem - __start_rtcmem);
  fclose(f);
  ms = 0, rtc0 = at;
  return ok;
}
static int peekTest(int argc, char** argv) {
  const std::string what = argv[2];
  power.ok = true, power.tempC = 30, power.percent = 60;
  plugIn();
  plugged = true;
  canvas.setColorDepth(16);
  canvas.createSprite(SCREEN_W, SCREEN_H);
  apps = {roomApp()};
  if (what == "first") {
    airC = 22;
    ask(roomApp(), "correct temp off");
    ask(roomApp(), "asleep on");
    for (int i = 0; i < 1800; i++) pass(Input(), 1000);
    if (roomPeekEvery() != 900) return 1;
    roomApp()->sleeping();
    copyOut();
    return 0;
  }
  if (!rtcFrom(atol(argv[3]))) return 1;
  if (what == "look") {
    airC = atof(argv[4]);
    roomPeek();
    if (ms > 3600) return 1;
    if (!disk.count("/room.bin")) LittleFS.begin();
    copyOut();
    return 0;
  }
  if (what == "held") {  // somebody presses the button during such a look, so it stays on. With a CO2 sensor
    auto w = Wire.onWrite;
    auto r = Wire.onRead;
    static uint8_t asked = 0;
    Wire.onWrite = [w](int a, const std::vector<uint8_t>& b) { if (a != 0x62) return w(a, b); if (!b.empty()) asked = b[0]; return true; };
    Wire.onRead = [r](int a, int n) {
      if (a != 0x62) return r(a, n);
      std::vector<uint8_t> o;
      for (int v : asked == 0xE4 ? std::vector<int>{0x8006} : std::vector<int>{900, 25000, 30000}) { const uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v}; o.insert(o.end(), {b[0], b[1], room::crc8(b, 2)}); }
      return o;
    };
    roomPeek();
    LittleFS.begin();
    for (int i = 0; i < 400; i++) pass(Input(), 100);
    ask(roomApp(), "now");
    return !says("\"co2\":900");
  }
  LittleFS.begin();
  airC = 22;
  for (int i = 0; i < 60; i++) pass(Input(), 1000);
  ask(roomApp(), "history temp " + std::string(argv[4]));
  puts(answer.c_str());
  int cold = 0, known = 0;
  for (const char* p = strchr(answer.c_str(), '[') + 1; *p && *p != ']'; p = *p == ',' ? p + 1 : p) { if (*p != 'n') known++, cold += atof(p) < 13; while (*p && *p != ',' && *p != ']') p++; }
  printf("     while it slept: %d values, %d in all\n", cold, known);
  return cold != atoi(argv[5]);
}
static void peeksTest(const char* me, int n) {
  auto run = [&](const std::string& a) { return !system((std::string(me) + " peek " + a).c_str()); };
  bool ok = run("first");
  if (n < 50) check(run("held 2760"), "a press during such a look: the CO2 sensor goes on too");
  uint32_t t = 1860;
  for (int k = 0; k < n; k++) t += 900, ok &= run("look " + std::to_string(t) + " 12");
  ok &= run("last " + std::to_string(t + 300) + (n > 50 ? " 168 " + std::to_string(n - 1) : " 6 " + std::to_string(n)));  // in the week the last one shares its quarter of an hour with being awake
  check(ok, n > 50 ? "a day and more asleep, with a look every 15 minutes" : "asleep for three hours, with a look every 15 minutes");
}

// Every day of a year. first: 30 hours with a clock that was never set. Then the power goes, and nobody knows for how long
static int yearTest(bool first) {
  static char b[65536];
  canvas.setColorDepth(16);
  canvas.createSprite(SCREEN_W, SCREEN_H);
  apps = {roomApp()};
  power.ok = true;
  power.tempC = first ? 27 : 24;
  if (!first) {
    FILE* f = fopen("out/room.bin", "rb");
    disk["/room.bin"].assign(b, fread(b, 1, sizeof b, f));
    fclose(f);
    wall = 1798700000;
  }
  for (int i = 0; i < (first ? 30 : 60) * 720; i++) { ms += 5000; if (!first && i == 20 * 720) power.tempC = 22; roomApp()->background(); }
  roomApp()->sleeping();
  ask(roomApp(), "year inside");
  if (first) { copyOut(); return !says("error"); }
  printf("     %s\n", answer.c_str());
  check(says("\"high\":[24.0,22.0,22.0]") && !says("27.0"), "a year: only days that are certain");
  check(disk["/year.bin"].size() > 15000 && !disk.count("/year.tmp"), "it is saved");
  ask(roomApp(), "clear yes");
  ask(roomApp(), "year inside");
  check(!says("24.0"), "and forgotten with the rest");
  return bad;
}

// Seven weeks after it was switched on, the counter of milliseconds begins at zero again. Nobody should notice
static int wrap() {
  canvas.setColorDepth(16);
  canvas.createSprite(SCREEN_W, SCREEN_H);
  ms = 0u - 120000;
  wall = 1798680600 - ms / 1000;
  apps = {roomApp(), clockApp(), batteryApp(), settingsApp(), lightApp(), soundApp(), gameApp()};
  power.ok = true, power.percent = 72, power.tempC = 31, power.fullMah = 1236, power.leftMah = 890, power.designMah = 1300, power.ma = -100, power.mv = 4020;
  plugIn();
  plugged = true;
  openApp("clock");
  ask(clockApp(), "stopwatch start");
  const uint32_t t0 = ms;
  ask(clockApp(), "timer 240");
  ask(roomApp(), "stream 5");
  int rang = 0, told = 0;
  for (int i = 0; i < 1000; i++) {
    const uint32_t was = ms;
    answer.clear();
    pass(Input(), 300);
    if (ms < was) wall += 4294967;  // the clock of the device goes on
    if (says("\"ringing\":\"timer\"")) rang = i;
    told += says("\"event\":\"room\"") && says("tempC");
    if (i % 100 == 50) openApp(apps[i / 100 % apps.size()]->id);
  }
  check(rang > 780 && rang < 803, "a timer over the end of the counter rings on time");
  check(told > 50, "the sensors go on");
  ask(clockApp(), "stop");
  ask(clockApp(), "status");
  check(says(("\"ms\":" + std::to_string(ms - t0)).c_str()), "the stopwatch too");
  for (int i = 0; i < 1200; i++) pass(Input(), 3600000);
  ask(clockApp(), "status");
  check(says("\"stopwatch\":{\"running\":false,\"ms\":3599999999"), "after 1000 hours it stops, and does not begin again");
  ask(roomApp(), "now");
  check(says("\"tempC\":22") || says("\"tempC\":21.9"), "and so does Room");
  return bad;
}

// "./screens talk": the Room app with two sensors and a day of history, as if it was on the cable. Commands on the input, one a line;
// "wait <ms>" lets time pass. tools/room_page_test.mjs puts pc/room.html in front of it.
// A new version, saved files that come back and the restart are the firmware's own too (cable.cpp).
// The files are the ones in memory, and Lua apps are saved, listed and started by the firmware's own scripts.cpp. The answers have the form of toolkit/src/cmd.cpp.
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static std::string to64(const std::string& s) {
  std::string o;
  for (size_t i = 0; i < s.size(); i += 3) {
    const size_t n = std::min<size_t>(3, s.size() - i);
    uint32_t v = 0;
    for (size_t k = 0; k < 3; k++) v = v << 8 | (k < n ? (uint8_t)s[i + k] : 0);
    for (size_t k = 0; k < 4; k++) o += k <= n ? B64[v >> (18 - 6 * k) & 63] : '=';
  }
  return o;
}
static bool from64(const std::string& s, std::string& o) {
  if (s.size() % 4) return false;
  for (size_t i = 0; i < s.size(); i += 4) {
    uint32_t v = 0;
    int n = 0;
    for (size_t k = 0; k < 4; k++) {
      const char c = s[i + k], *at = c ? strchr(B64, c) : nullptr;
      if (at && n == (int)k) n++; else if (c != '=' || k < 2 || i + 4 < s.size()) return false;
      v = v << 6 | (at ? at - B64 : 0);
    }
    for (int k = 0; k < n - 1; k++) o += (char)(v >> (16 - 8 * k));
  }
  return true;
}
static void talkFile(const std::string& what, const std::string& path, const std::string& rest) {
  if (path.empty() || path[0] != '/') return cmd::error("file read|write|remove </path> ...");
  if (what == "remove") return disk.erase(path) ? cmd::ok() : cmd::error("no file " + path);
  if (what == "read") {
    if (!disk.count(path)) return cmd::error("no file " + path);
    const std::string& f = disk[path];
    const size_t from = std::max(0L, atol(rest.c_str()));
    printf("#file %zu %zu %s\n", from, f.size(), to64(from < f.size() ? f.substr(from, 2400) : "").c_str());
    return;
  }
  if (what != "write") return cmd::error("file read|write|remove </path> ...");
  const size_t at = strtoul(rest.c_str(), nullptr, 10), c = rest.find(' ');
  std::string piece;
  if (!from64(c == std::string::npos ? "" : rest.substr(c + 1), piece) || piece.size() > 3072) return cmd::error("that is not base64");
  std::string& f = disk[path];
  if (!at) f.clear();
  if (f.size() != at) return cmd::error("next piece starts at " + std::to_string(f.size()));
  if (at + piece.size() > space) return cmd::error("the storage is full");
  f += piece;
  JsonDocument d;
  d["size"] = f.size();
  cmd::reply(d);
}
static void talkScript(const std::string& what, const std::string& rest) {
  if (what == "list") {
    JsonDocument d;
    JsonArray l = d["scripts"].to<JsonArray>();
    for (App* a : scripts::all()) {
      char hex[8];
      snprintf(hex, sizeof hex, "#%02x%02x%02x", (a->color >> 11) * 255 / 31, ((a->color >> 5) & 63) * 255 / 63, (a->color & 31) * 255 / 31);
      JsonObject o = l.add<JsonObject>();
      o["id"] = a->id, o["title"] = a->title, o["blurb"] = a->blurb, o["shelf"] = "mine", o["icon"] = (int)a->icon, o["color"] = String(hex);
      if (*a->help()) o["commands"] = a->help();
    }
    return cmd::reply(d);
  }
  if (what == "remove") return scripts::remove(rest) ? cmd::ok() : cmd::error("no script called " + rest);
  const size_t s = rest.find(' ');
  if (what != "save" || s == std::string::npos) return cmd::error("script list, save <id> <path>, remove <id>");
  const std::string name = rest.substr(0, s), path = rest.substr(s + 1);
  if (!disk.count(path)) return cmd::error("no file " + path);
  String why;
  const bool good = scripts::save(name, String(disk[path]), why);
  if (path != "/apps/" + name + ".lua" && (good || path == "/new.lua")) disk.erase(path);
  good ? cmd::ok() : cmd::error(why);
}
static void leaveApp() { wentHome = false; if (current) current->exit(); current = nullptr; }  // what the main loop does after goHome()
// A restart: a new process on the same cable, with the files, the settings and the memory that survives. A new version that was sent runs then
static std::string talkFileName() { return "out/talk." + std::to_string(getpid()); }
static std::string version = FW_VERSION;
struct Rest { uint32_t rtc; time_t wall; bool second; float c, h; Power power; uint8_t set[7]; };
static void talkAgain() {
  fflush(stdout);
  if (Update.boot.size()) {
    const size_t at = Update.boot.find("T-Kit "), to = at == std::string::npos ? at : Update.boot.find(" for the", at);
    version = to == std::string::npos ? "2.0" : Update.boot.substr(at + 6, to - at - 6);
    if (version != "9.9.9") otaSecond = !otaSecond; else version = FW_VERSION;  // that one never starts, so the old one comes back
  }
  const Settings& s = settings;
  Rest r{ms / 1000 + rtc0, wall + ms / 1000, otaSecond, airC, airH, power, {s.brightness, s.ledLevel, s.volume, s.sleepMin, s.flip, s.clicks, s.dim}};
  FILE* f = fopen(talkFileName().c_str(), "wb");
  const auto put = [&](const std::string& x) { const size_t n = x.size(); fwrite(&n, sizeof n, 1, f), fwrite(x.data(), 1, n, f); };
  fwrite(&r, sizeof r, 1, f);
  put(std::string(__start_rtcmem, __stop_rtcmem)), put(version), put(settings.tz.s);
  for (auto& d : disk) put(d.first), put(d.second);
  fclose(f);
  execl("/proc/self/exe", "screens", "talk", "again", (char*)nullptr);
}
static void talkGoOn() {
  FILE* f = fopen(talkFileName().c_str(), "rb");
  Rest r;
  const auto get = [&](std::string& x) { size_t n; if (fread(&n, sizeof n, 1, f) != 1) return false; x.resize(n); return fread(&x[0], 1, n, f) == n; };
  if (!f || fread(&r, sizeof r, 1, f) != 1) exit(1);
  std::string mem, name, tz;
  get(mem), get(version), get(tz);
  memcpy(__start_rtcmem, mem.data(), mem.size());
  while (get(name)) get(disk[name]);
  fclose(f);
  remove(talkFileName().c_str());
  Settings& s = settings;
  ms = 0, rtc0 = r.rtc, wall = r.wall, otaSecond = r.second, airC = r.c, airH = r.h, power = r.power, s.tz = tz;
  s.brightness = r.set[0], s.ledLevel = r.set[1], s.volume = r.set[2], s.sleepMin = r.set[3], s.flip = r.set[4], s.clicks = r.set[5], s.dim = r.set[6];
  cabled::takeBack();
}
static void talkInfo() {
  JsonDocument d;
  d["version"] = version, d["made"] = cabled::made(), d["app"] = current ? current->id : "home", d["uptime"] = ms / 1000, d["time"] = (long)time(nullptr), d["fps"] = current ? current->fps() : 30;
  d["heap"] = 141000, d["heapMin"] = 98000, d["stack"] = 3120, d["fsUsed"] = 421888, d["fsTotal"] = 3604480, d["reset"] = restarts ? 3 : 1, d["slot"] = esp_ota_get_running_partition()->label;
  JsonObject b = d["battery"].to<JsonObject>(), s = d["settings"].to<JsonObject>();
  b["ok"] = true, b["percent"] = 71, b["mv"] = 4020, b["ma"] = 420, b["tempC"] = 31;
  s["bright"] = settings.brightness, s["leds"] = settings.ledLevel, s["volume"] = settings.volume, s["sleep"] = settings.sleepMin, s["flip"] = settings.flip, s["clicks"] = settings.clicks, s["dim"] = settings.dim;
  cmd::reply(d);
}
static bool talkSet(const std::string& k, int v) {
  if (k == "bright") settings.brightness = v; else if (k == "leds") settings.ledLevel = v; else if (k == "volume") settings.volume = v; else if (k == "flip") settings.flip = v; else if (k == "clicks") settings.clicks = v; else if (k == "dim") settings.dim = v; else return false;
  return true;
}
static int talk(bool again) {
  canvas.setColorDepth(16);
  canvas.createSprite(SCREEN_W, SCREEN_H);
  apps = {todayApp(), roomApp(), batteryApp(), clockApp(), settingsApp(), lightApp()};
  power.ok = true, power.percent = 72, power.tempC = 31, power.usb = power.charging = true, power.fullMah = 1236, power.leftMah = 890, power.designMah = 1300, power.ma = 420, power.mv = 4020;
  wall = time(nullptr) ? 1798680600 : 0;
  talking = true;
  fakeMic.db = 43;
  plugIn();
  plugged = true;
  if (again) talkGoOn();
  openApp("room");
  for (int i = 0; i < (again ? 5 : 26 * 3600); i++) {
    if (!again) airC = 21 + 2 * sinf(i / 14000.0f), airH = 48 - 6 * sinf(i / 14000.0f);
    // 20 hours ago somebody opened a window for 40 minutes, and dry cold air came in
    if (!again && i > 22000) { const float open = 1 - expf(-min(i - 22000, 2400) / 1200.0f), k = i > 24400 ? open * expf((24400 - i) / 1500.0f) : open; airC -= 3.2f * k, airH -= 9 * k; }
    ms += 1000; power.percent = 60 + i / 8000; roomApp()->background(); batteryApp()->background(); if (i % 8 == 0) roomApp()->loop(Input());
  }
  cmd::aloud = true;
  char here;
  stackEnd = &here - 300000;  // for Lua, see luaTests()
  scripts::begin();
  if (again) puts("!{\"event\":\"boot\"}"), fflush(stdout);
  static char l[9000];
  while (fgets(l, sizeof l, stdin)) {
    l[strcspn(l, "\r\n")] = 0;
    if (strlen(l) > 4000) strcpy(l, "toolong");
    if (!strncmp(l, "wait ", 5)) { for (int n = atoi(l + 5) / 100; n > 0; n--) { cabled::poll(); if (cabled::updating() < 0) pass(Input(), 100); else ms += 100; } puts("."); }
    else if (!strcmp(l, "ping")) cmd::ok();
    else if (!strcmp(l, "home")) { goHome(); cmd::ok(); }
    else if (!strcmp(l, "toolong")) cmd::error("that line is too long, 4000 characters at most");
    else if (!strncmp(l, "open ", 5)) { if (findApp(l + 5)) { openApp(l + 5); cmd::ok(); } else cmd::error("no app called " + String(l + 5)); }
    else if (!strcmp(l, "info")) talkInfo();
    else {
      const std::string s = l;
      const size_t a = s.find(' '), b = s.find(' ', a + 1);
      const std::string verb = s.substr(0, a), what = a == std::string::npos ? "" : s.substr(a + 1, b == std::string::npos ? b : b - a - 1), rest = b == std::string::npos ? "" : s.substr(b + 1);
      if (verb == "time") { settings.tz = String(rest); setenv("TZ", rest.c_str(), 1); tzset(); wall = atol(what.c_str()) - ms / 1000; cmd::ok(); fflush(stdout); continue; }
      if (verb == "update") { cabled::update(a == std::string::npos ? "" : s.substr(a + 1)); fflush(stdout); continue; }
      if (verb == "file" && what == "restore") { cabled::restore(rest); fflush(stdout); continue; }
      if (verb == "files") { JsonDocument d; JsonObject o = d["files"].to<JsonObject>(); for (auto& f : disk) o[String(f.first)] = f.second.size(); cmd::reply(d); fflush(stdout); continue; }
      if (verb == "set") { talkSet(what, atoi(rest.c_str())) ? cmd::ok() : cmd::error("no setting called " + what); fflush(stdout); continue; }
      if (verb == "file") { const size_t c = rest.find(' '); talkFile(what, rest.substr(0, c), c == std::string::npos ? "" : rest.substr(c + 1)); fflush(stdout); continue; }
      if (verb == "script") { talkScript(what, rest); if (wentHome) leaveApp(); fflush(stdout); continue; }
      App* app = findApp(String(verb));
      if (!app || (a == std::string::npos && verb != "today")) cmd::error("unknown command, try help");
      else if (!app->command(String(what), String(rest))) cmd::error("unknown " + String(app->id) + " command");
    }
    if (wentHome) leaveApp();
    fflush(stdout);
  }
  return 0;
}

// The microphone: off until somebody wants it, and then only when nobody else needs it, the speaker or the T-Embed itself
static void loudTests(const char* me) {
  App* room = roomApp();
  fakeMic.onFor = 0;
  const int before = fakeMic.starts;  // a picture of the dancing lights had it
  wait(120, 100);
  check(fakeMic.starts == before && !fakeMic.on, "from the start Room never listens");
  Input hold, turn, click, back;
  hold.hold = click.click = back.back = true, turn.turn = 1;
  openApp("room");
  ask(room, "page 1");
  pass(hold);
  for (int i = 0; i < 14; i++) pass(turn);
  turn.turn = -1;
  pass(turn);  // the last but one
  for (int i = 0; i < 20; i++) pass(Input());
  save("loud_option");
  pass(click), pass(Input());
  save("loud_ask");
  wait(60, 100);
  check(fakeMic.starts == before, "and it stays off while it explains what that means");
  pass(back), pass(click), pass(back);
  wait(60, 100);
  check(fakeMic.starts == before && disk["/room.json"].find("\"loud\":true") == std::string::npos, "no, go back: off");
  fakeMic.db = 41;
  pass(click), pass(click);
  check(disk["/room.json"].find("\"loud\":true") != std::string::npos, "turned on, and kept");
  pass(back);
  auto level = [&] { ask(room, "now"); const char* p = strstr(answer.c_str(), "\"loudDb\":"); return p ? (float)atof(p + 9) : NAN; };
  auto on = [&] { for (int i = 0; i < 1200 && !fakeMic.on; i++) pass(Input()); return fakeMic.on; };  // waits until it listens
  auto starts = [&](int seconds, int step = 33) { const int was = fakeMic.starts; wait(seconds, step); return fakeMic.starts - was; };

  check(on(), "then it listens");
  wait(1, 100);
  pass(Input());
  save("loud_now");
  const int n = starts(150);
  printf("     %.1f dB for a tone of 41 dB, on %d times in 150 s, for %.2f s at most\n", level(), n, fakeMic.onFor / 1000.0f);
  check(fabsf(level() - 41) < 0.5f && says("\"listening\":true"), "the level is right, without the thump at the start");
  check(n >= 9 && n <= 11 && fakeMic.onFor < 1300, "a good second every 15 seconds");
  for (float db : {30.0f, 62.0f, 85.0f}) { fakeMic.db = db; wait(33, 33); check(fabsf(level() - db) < 0.6f, "quiet and loud"); }
  fakeMic.db = 41;
  for (int step : {5, 120, 400, 900}) { wait(40, step); check(starts(60, step) >= 3 && fabsf(level() - 41) < 0.6f, "in a slow and in a fast main loop"); }

  // Others go first
  struct Case { const char* what; std::function<void()> begin, end; bool atOnce; };
  static uint32_t held = 0;
  const std::vector<Case> cases = {
      {"the Sound app listens", [&] { openApp("sound"); ask(soundApp(), "show level"); }, [&] { openApp("room"); }, true},
      {"the lights dance", [&] { openApp("lamp"); ask(lightApp(), "dance"); }, [&] { openApp("room"); }, true},
      {"a sound plays", [] { sounds = true; }, [] { sounds = false; }, false},
      {"the radio has the speaker", [] { speakerTaken = true; }, [] { speakerTaken = false; }, false},
      {"a game is open", [] { openApp("game"); }, [] { openApp("room"); }, false},
      {"a picture for the guide is shown", [&] { ask(room, "demo 23"); }, [&] { ask(room, "now"); }, false},
      {"it is turned off", [&] { ask(room, "listen off"); }, [&] { ask(room, "listen on"); }, true},
  };
  for (auto& c : cases) {
    if (!on()) check(false, "it listens");
    pass(Input());
    const bool app = !strncmp(c.what, "the ", 4) && c.atOnce;
    c.begin();
    if (c.atOnce) check(fakeMic.on == app, "at once");  // on: that is the app now
    pass(Input());
    check(fakeMic.on == app, (std::string("in the middle of it ") + c.what + ": it stops").c_str());
    const int was = fakeMic.starts;
    wait(120, 50);
    check(fakeMic.starts == was && fakeMic.on == app, "and does not begin again before that is over");
    c.end();
    check(!fakeMic.on || !app, "the app is done with the microphone");
    check(starts(60) >= 3 && fabsf(level() - 41) < 0.6f, "afterwards it goes on");
  }
  on();
  turn.turn = 1;
  pass(turn);
  check(!fakeMic.on, "a hand on the knob: it stops");
  check(!starts(60, 1000) == false, "and goes on when nobody turns it");
  int turned = fakeMic.starts;
  for (int i = 0; i < 100; i++) { turn.turn = i % 2 ? 1 : -1; pass(turn, 300); }
  check(fakeMic.starts == turned, "not while somebody uses it");
  wait(5);
  on();
  room->sleeping();
  check(!fakeMic.on, "asleep it is off");
  openApp("clock");
  check(starts(60) >= 3, "with the clock open it goes on");
  current->exit(), current = nullptr;
  check(starts(60) >= 3, "and on the home screen");
  check(!fakeMic.wrong, "nobody ever started it twice, or read it while it was off");

  // Short noises count, a silence of their own size does not hide them
  openApp("room");
  ask(room, "clear yes");
  const uint32_t from = ms;
  for (int i = 0; i < 2 * 3600 * 10; i++) { const uint32_t s = (ms - from) / 1000; fakeMic.db = s > 3000 && s < 3030 ? 80 : s > 5000 && s < 5600 ? 25 : 38; pass(Input(), 100); }
  ask(room, "facts day");
  printf("     %s\n", answer.c_str());
  check(says("Loudest ") && says(", about 7") && says("Quietest ") && says(", about 25 dB"), "when it was loudest and quietest, in words");
  ask(room, "days loud");
  printf("     %s\n", answer.substr(0, 120).c_str());
  check(says("\"low\":3") && says("\"high\":64"), "a mean of the power: half a minute of 80 dB is seen in a quarter of an hour of 38");
  ask(room, "page 2");
  for (int i = 0; i < 9; i++) { hold.hold = true; pass(hold); frame(); if (i == 3) save("loud_real"); }

  // What was measured outlives the start, and what came from the version before is taken over
  room->sleeping();
  FILE* f = fopen("out/old_room.bin", "wb");
  const std::string o = oldFile(disk["/room.bin"], false), y = [&] {
    static room::Year yy;
    yy.clear();
    yy.today(20817), yy.magic = 0x52594541, yy.size = sizeof yy;
    for (int k = 1; k < 200; k++) { room::Range r; r.lo = 20, r.hi = 41.5f, r.mean = 30, r.n = 90; yy.put(room::INSIDE, k, r); }
    return oldFile(std::string((const char*)&yy, sizeof yy), true);
  }();
  fwrite(o.data(), 1, o.size(), f), fclose(f);
  f = fopen("out/old_year.bin", "wb"), fwrite(y.data(), 1, y.size(), f), fclose(f);
  check(o.size() == 16824 && y.size() == 15388, "the size of the files before");
  check(!system((std::string(me) + " older " + std::to_string(ms / 1000 + rtc0 + 600)).c_str()), "a history from the version before");
  ask(room, "listen off");
  fakeMic.db = NAN;
}

// Today: does every line fit, does a click lead to its page, and how much work is it?
static void todayTests() {
  srand(11);
  int widest = 0;
  std::string which;
  for (int i = 0; i < 20000; i++) {
    static digest::List l;
    digest::All a = days::anyDay();
    a.when = [](char* to, size_t n, int64_t t) { snprintf(to, n, "%d:%02d PM", int(t / 3600 % 3 + 10), int(t / 60 % 60)); };
    digest::choose(a, l);
    for (int k = 0; k < l.n; k++) for (const char* s : {l.line[k].text, l.line[k].more}) if (const int w = ui::textW(canvas, s); w > widest) widest = w, which = s;
  }
  printf("     the widest: %d of 260 pixels, %s\n", widest, which.c_str());
  check(widest <= 260, "every line of Today fits");

  App *today = todayApp(), *room = roomApp();
  auto same = [&](const char* id, const char* page, const std::string& how) {  // the page that a line leads to, and the same page opened by its command
    App* a = findApp(id);
    const size_t n = SCREEN_W * SCREEN_H * 2;
    if (current) current->exit();
    current = nullptr;
    a->startAt(page), openApp(id), pass(Input(), 5000);
    const std::string one((const char*)canvas.getPointer(), n);
    current->exit(), current = nullptr;
    openApp(id), pass(Input(), 0);
    const std::string first((const char*)canvas.getPointer(), n);
    if (how.size()) ask(a, how);
    pass(Input(), 0);
    const std::string two((const char*)canvas.getPointer(), n);
    auto apart = [&](const std::string& a, const std::string& b) { int k = 0; for (size_t i = 0; i < n; i += 2) k += a[i] != b[i] || a[i + 1] != b[i + 1]; return k; };  // a digit or a needle may have moved on
    check(apart(one, two) < 400 && (how.empty() || apart(one, first) > 1000), (std::string("Today opens ") + id + ", " + page).c_str());
  };
  const time_t was = wall;
  plugged = true;
  for (int i = 0; i < 400; i++) pass(Input(), 200);
  struct tm m;
  time_t t = time(nullptr);
  localtime_r(&t, &m);
  auto oClock = [&](int h, int min) { t = time(nullptr); localtime_r(&t, &m); wall += ((h - m.tm_hour) * 60 + min - m.tm_min) * 60; };
  oClock(7, 12);
  ask(clockApp(), "alarm 06:45 daily");
  pass(Input(), 1000);
  for (auto& p : std::vector<std::vector<const char*>>{{"now", ""}, {"facts", "page 6"}, {"usual", "page 4"}, {"night", "page 7"}, {"comfort", "page 8"}, {"outlook", "page 9"}, {"sensors", "page 11"}}) same("room", p[0], p[1]);
  same("battery", "facts", "page 7");
  same("clock", "alarms", "alarms"), same("clock", "sun", "sun");

  // a cold and damp morning
  LittleFS.used = LittleFS.total * 95 / 100;
  airC = 15.4f, airH = 74;
  openApp("today");
  for (int i = 0; i < 100; i++) pass(Input(), 200);
  save("real_today");
  ask(today, "list");
  puts(answer.c_str());
  for (const char* id : {"night", "air", "alarm", "sun", "storage"}) check(says((std::string("{\"id\":\"") + id + "\"").c_str()), (std::string("Today has: ") + id).c_str());
  Input turn, click, back;
  turn.turn = click.click = back.back = true;
  std::vector<std::pair<std::string, std::string>> lines;
  for (size_t p = 0; (p = answer.find("\"app\":\"", p)) != std::string::npos; p += 7) {
    const size_t q = answer.find("\"page\":\"", p) + 8;
    lines.push_back({answer.substr(p + 7, answer.find('"', p + 7) - p - 7), answer.substr(q, answer.find('"', q) - q)});
  }
  bool all = lines.size() > 3;
  for (size_t i = 0; i < lines.size(); i++) {
    openApp("today");
    pass(Input(), 50);
    for (size_t k = 0; k < i; k++) pass(turn, 50);
    pass(click, 50);
    all &= current && lines[i].first == current->id;
    if (lines[i].second == "storage") { pass(Input(), 50); save("real_today_" + lines[i].second); }
  }
  check(all, "a click opens the app of each line");
  LittleFS.used = 412 * 1024;

  // the chosen line stays chosen when a better one comes in
  openApp("today");
  pass(Input(), 50), pass(turn, 50), pass(turn, 50);
  ask(clockApp(), "timer 600");
  for (int i = 0; i < 120; i++) pass(Input(), 100);
  save("real_today_timer");
  pass(back, 50);
  check(wentHome, "the side button leaves");
  wentHome = false;
  ask(clockApp(), "timer stop"), ask(clockApp(), "alarm remove 1");
  check(!today->command("nonsense", ""), "an unknown command is not answered");
  ask(today, ""), check(says("{\"time\":") && says("\"lines\":["), "today alone is a command too");
  for (auto& v : {std::string("night"), std::string("listen")}) { room->startAt(v.c_str()); openApp("room"); pass(Input(), 50); }
  save("real_today_listen");
  pass(back, 50);

  {  // the sun and the moon of a day: it is full on January 22, 2027 at 6:17 AM in Kansas City
    const time_t here = wall;
    digest::Clock c;
    bool right = true;
    for (int day = 1; day <= 31; day++) for (int hour : {0, 5, 7, 12, 23}) {
      tm d = {};
      d.tm_year = 127, d.tm_mday = day, d.tm_hour = hour, d.tm_min = 30, d.tm_isdst = -1;
      wall = mktime(&d) - ms / 1000;
      clockToday(c);
      right &= !!c.fullMoon == (day == 22) && !!c.newMoon == (day == 7) && c.sun > time(nullptr) && c.sun - time(nullptr) < 15 * 3600 && c.rises == (hour < 7 || hour == 23 || (hour == 7 && c.sun - time(nullptr) < 3600)) && *c.longer;
    }
    check(right, "the next sunrise or sunset, and the two days with a full and a new moon");
    wall = here;
    clockToday(c);
  }

  // how much work, in microseconds on this computer
  auto took = [&](const std::function<void()>& f) {
    double best = 1e9;
    for (int i = 0; i < 9; i++) { timespec a, b; clock_gettime(CLOCK_MONOTONIC, &a); f(); clock_gettime(CLOCK_MONOTONIC, &b); best = std::min(best, (b.tv_sec - a.tv_sec) * 1e6 + (b.tv_nsec - a.tv_nsec) / 1e3); }
    return best;
  };
  static digest::All a;
  static digest::List l;
  const char* const NAME[] = {"clock", "battery", "air now", "night", "24 hours", "charges", "choosing", "one picture of Today", "one picture of Room"};
  const std::function<void()> WORK[] = {[] { clockToday(a.clock); }, [] { batteryToday(a.cell, false); }, [] { ms += 10001; roomToday(a.air, 0); }, [] { roomToday(a.air, 1); }, [] { ms += 61000; roomToday(a.air, 2); }, [] { ms += 61000; batteryToday(a.cell, true); }, [] { digest::choose(days::anyDay(), l); },
    [&] { canvas.fillSprite(col::bg); today->draw(canvas); }, [&] { canvas.fillSprite(col::bg); room->draw(canvas); }};
  printf("     microseconds here:");
  for (int i = 0; i < 9; i++) printf(" %s %.0f,", NAME[i], took(WORK[i]));
  puts("");
  wall = was;
  airC = 22, airH = 45;
  plugged = false;
  openApp("room");
  for (int i = 0; i < 400; i++) pass(Input(), 200);
}
// The very first start of a new version
static void newVersion() {
  disk["/today.json"] = "{\"version\":\"2.4.0\",\"made\":\"Nov  1 2026 10:00:00\"}";
  ask(todayApp(), "list");
  check(says("{\"id\":\"update\",\"text\":\"T-Kit " FW_VERSION " is installed\",\"more\":\"Before that it was 2.4.0\",\"app\":\"settings\",\"page\":\"about\""), "a new version says so");
  openApp("today");
  for (int i = 0; i < 30; i++) pass(Input(), 100);
  save("real_today_new");
  check(disk["/today.json"].find("2.4.0") != std::string::npos, "until somebody saw it");
  leaveApp();
  check(disk["/today.json"].find("\"" FW_VERSION "\"") != std::string::npos, "then it is noted");
  ask(todayApp(), "list");
  check(!says("\"update\""), "and no news any more");
}

int main(int argc, char** argv) {
  if (argc > 1 && !strcmp(argv[1], "talk")) return talk(argc > 2);
  if (argc > 1 && !strcmp(argv[1], "wrap")) return wrap();
  if (argc > 2 && !strcmp(argv[1], "peek")) return peekTest(argc, argv);
  if (argc > 2 && !strcmp(argv[1], "older")) return older(readFile("out/old_room.bin"), readFile("out/old_year.bin"), atol(argv[2]));
  if (argc > 1 && !strncmp(argv[1], "year", 4)) return yearTest(argv[1][4] == '1');
  if (argc > 2 && !strcmp(argv[1], "woke")) return woke(strtoul(argv[2], nullptr, 10), argc > 3);
  if (argc > 3 && !strcmp(argv[1], "clock")) return clockWoke(atol(argv[2]), atol(argv[3]));
  if (argc > 1) return later(argc > 2);
  canvas.setColorDepth(16);
  canvas.createSprite(SCREEN_W, SCREEN_H);
  apps = {todayApp(), roomApp(), soundApp(), clockApp(), batteryApp(), settingsApp(), lightApp(), gameApp()};
  for (App* a : apps) a->shelf = TOOLS;
  settings.tz = "CST6CDT,M3.2.0,M11.1.0";
  setenv("TZ", settings.tz.c_str(), 1);
  tzset();
  wall = 1798680600 - ms / 1000;  // Dec 30, 2026
  power.ok = true, power.percent = 72, power.tempC = 30.4f, power.fullMah = 1236, power.leftMah = 890, power.designMah = 1300, power.ma = -124, power.mv = 3910;

  ask(batteryApp(), "history 1");
  check(std::count(answer.begin(), answer.end(), 'n') >= 14, "asked before its first look, the battery knows nothing");
  home::enter();
  for (int i = 0; i < 40; i++) { ms += 33; frame(); }
  canvas.fillSprite(col::bg);
  ui::splash(canvas, 0.6f);
  save("start");
  newVersion();
  for (App* a : {todayApp(), roomApp(), batteryApp(), clockApp(), settingsApp(), lightApp()}) demos(a);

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
  for (const char* c : {"history", "history x 3", "history temp 900", "correct temp 20", "correct temp", "height 99999", "page 8", "page 99", "year x", "zero", "clear", "days", "days x"}) {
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

  // ---------------------------------------------------------------- somebody leaves a window open
  {
    const uint16_t frameOf = col::warn >> 8 | col::warn << 8;
    auto toast = [&] { const uint16_t* p = (const uint16_t*)canvas.getPointer(); int n = 0; for (int x = 40; x < SCREEN_W - 40; x++) n += p[118 * SCREEN_W + x] == frameOf; return n > 60; };  // the upper edge of its box
    float h = 0;
    auto go_ = [&](float minutes, const char* shot, const std::function<void(float)>& air) {
      int n = 0;
      bool was = false;
      for (int i = 0; i < minutes * 30; i++) {
        air(i / 30.0f);
        pass(Input(), 2000);
        const bool on = toast();
        if (on && !was) { n++; h = i / 30.0f; if (shot) save(shot); }
        was = on;
      }
      return n;
    };
    auto fine = [](float) { airC = 21.5f, airH = 45; };
    auto open_ = [](float m) { const float k = 1 - expf(-m / 7); airC = 21.5f - 3 * k - 0.05f * m, airH = 45 - 12 * k; };
    auto closed = [](float m) { const float k = expf(-m / 12); airC = 21.5f - 4.5f * k, airH = 45 - 12 * k; };
    ask(room, "units f");
    openApp("room");
    check(!go_(60, nullptr, fine), "an hour like any other: no question");
    check(go_(30, "window_asks", open_) == 1 && h > 11 && h < 16, "a window stays open: it asks once");
    printf("     after %.1f minutes\n", h);
    check(!go_(100, nullptr, closed), "and says nothing when it is closed");
    ask(room, "facts day");
    check(says("A window was open from "), "but knows it afterwards");
    puts(answer.c_str());
    ask(room, "page 6");
    ms += 9000;
    pass(Input());
    save("window_news");
    Input hold, turn, click;
    hold.hold = click.click = true;
    turn.turn = 1;
    ask(room, "page 1");
    pass(hold);
    for (int i = 0; i < 7; i++) pass(turn);
    for (int i = 0; i < 20; i++) pass(Input());
    save("window_option");
    pass(click);
    check(disk["/room.json"].find("\"window\":false") != std::string::npos, "it can be switched off");
    go_(60, nullptr, fine);
    check(!go_(30, nullptr, open_), "then it does not ask");
    pass(click);
    check(disk["/room.json"].find("\"window\":true") != std::string::npos, "and on again");
    go_(130, nullptr, fine);
    go_(1, nullptr, fine);
    ask(room, "correct temp 23");
    check(!go_(30, nullptr, fine) && !go_(30, nullptr, [](float m) { airC = 21.5f - 3 * (1 - expf(-m / 3)); }), "corrected, then carried into a colder room: nothing to ask");
    ask(room, "correct temp off");
    current->exit();
    openApp("room");
  }

  loudTests(argv[0]);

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
  todayTests();
  openApp("room");

  listTests();
  luaTests(argc > 0 && getenv("REPO") ? getenv("REPO") : ".");
  sunTests();  // before the next one lets seven weeks go by
  clockTests();
  batteryTests();
  peeksTest(argv[0], 12);
  peeksTest(argv[0], 110);
  check(!system((std::string(argv[0]) + " year1").c_str()) && !system((std::string(argv[0]) + " year2").c_str()), "a year");
  check(!system((std::string(argv[0]) + " wrap").c_str()), "seven weeks without a restart");

  disk["/apps/snake.lua"] = std::string(3000, 'x'), disk["/x.json.tmp"] = "{", disk["/apps/a.lua.new"] = "y";
  ask(settingsApp(), "storage");
  puts(answer.c_str());
  check(says("\"Room, seven days of values\":19624") && says("\"snake, your app\":3000") && says("\"leftovers\":2"), "what is in the storage");
  {
    Input click, back;
    click.click = back.back = true;
    openApp("settings");
    settingsApp()->command("demo", "6");
    pass(back), current->loop(back), openApp("settings");
    Input down;
    down.turn = 1;
    for (int i = 0; i < 10; i++) pass(down);
    pass(click), pass(click);
    save("storage");
    pass(click);
    check(!disk.count("/x.json.tmp") && !disk.count("/apps/a.lua.new") && disk.count("/apps/snake.lua") && disk.count("/room.bin"), "cleaning up takes only the leftovers");
  }

  // ---------------------------------------------------------------- letters
  check(ui::ascii("Köln Žižkov Ærø “naïve” – 5 €…") == "Koln Zizkov AEro \"naive\" - 5 EUR...", "letters with dots lose only the dots");
  check(ui::ascii("e\u0301a\u200b \U0001F600!") == "ea ?!" && ui::ascii("a\nb") == "a?b" && ui::ascii("a\nb", true) == "a\nb" && ui::ascii("\xc3") == "?" && ui::ascii("\xf0\x9f") == "?" && ui::ascii("\x80z") == "?z", "pictures, broken bytes and new lines");
  for (int i = 0; i < 20000; i++) { String s; for (int n = rand() % 12; n; n--) s += (char)rand(); for (char c : ui::ascii(s)) if (c < 32 || c > 126) check(false, "only what the fonts have"); }
  {
    ui::TextEntry e;
    String got;
    e.open("Town", "Kö", 5, [&](const String& s) { got = s; });
    Input del;
    del.back = true;
    e.handle(del);
    e.draw(canvas, col::good);
    ui::TextEntry::type("Kabcö");
    check(got == "Kabc", "typing cuts between letters");
  }

  for (App* a : {soundApp(), gameApp()}) demos(a);

  // ---------------------------------------------------------------- a child with the knob
  srand(7);
  const int presses = getenv("PRESSES") ? atoi(getenv("PRESSES")) : 200000;
  for (int i = 0; i < presses; i++) {
    Input in;
    const int r = rand() % 100;
    if (r < 40) in.turn = rand() % 9 - 4;
    else if (r < 60) in.click = true;
    else if (r < 70) in.hold = true;
    else if (r < 74) in.back = true;
    if (rand() % 400 == 0) (rand() % 2 && current ? current : room)->command("demo", String(1 + rand() % 27));
    if (rand() % 300 == 0) ask(clockApp(), std::vector<std::string>{"timer 5", "timer 90", "timer stop", "stopwatch start", "stopwatch lap", "alarm 19:31", "alarm 07:00 mon,sat", "alarm remove 1", "focus 5", "focus skip", "focus start", "weather Rome", "snooze", "stop", "hours 24", "hours 12", "sun", "weather off"}[rand() % 18]);
    if (rand() % 700 == 0) plugged = !plugged;
    if (rand() % 900 == 0) power.ok = !power.ok;
    if (rand() % 900 == 0) power.usb = power.charging = !power.usb;
    if (rand() % 50 == 0) wall = wall ? 0 : 1798680600;
    if (rand() % 50 == 0) for (auto& f : std::map<int, void (*)()>(interrupts)) f.second();
    wentHome = false;
    pass(in, rand() % 60);
    if (wentHome) openApp(std::vector<const char*>{"room", "battery", "clock", "clock", "settings", "lamp", "sound", "sound", "game", "game", "game", "today", "today"}[rand() % 13]);
  }
  printf("ok    %d random presses\n", presses);
  printf(bad ? "%d FAILED\n" : "all good\n", bad);
  return bad != 0;
}
