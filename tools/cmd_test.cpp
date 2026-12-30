// The line protocol (toolkit/src/cmd.cpp) on a PC: every command over a pretended USB cable, then some hundred thousand broken lines.
// Each line has to get exactly one answer, and each answer has to be JSON that a browser takes. The apps, the Lua and the files are the
// firmware's own. Wi-Fi, Bluetooth, the phone link and the radio are not tested here, they only have empty stand-ins.
// tools/cmd_test.sh builds and starts it.
#include <Update.h>
#include <WiFi.h>
#include <esp_ota_ops.h>
#include <malloc.h>
#include <mbedtls/base64.h>
#include <sys/time.h>
#include <map>
#include <set>
#include "../toolkit/src/apps.h"
#include "screens/fake_mic.h"
#include "../toolkit/src/battery_core.h"
#include "../toolkit/src/core_internal.h"
#include "../toolkit/src/extender.h"
#include "../toolkit/src/guest.h"

// ================================================================ the rest of the device, pretended
static uint32_t ms = 60000;
static time_t wall = 0;
uint32_t millis() { static int n = 0; if (++n % 8 == 0) ms++; return ms; }  // every look at the clock takes a little
void delay(int n) { ms += n; }
uint64_t esp_clk_rtc_time() { return (uint64_t)ms * 1000; }
extern "C" time_t time(time_t* t) noexcept { const time_t v = wall + ms / 1000; if (t) *t = v; return v; }
extern "C" int settimeofday(const struct timeval* v, const struct timezone*) noexcept { wall = v->tv_sec - ms / 1000; return 0; }
SPIClass SPI;
TwoWire Wire;
Chip ESP;
Wlan WiFi;

// ---- files, with folders as LittleFS has them
Files LittleFS;
static std::map<std::string, std::string> disk;
static size_t space() { return LittleFS.total - LittleFS.used; }
static bool isDir(const std::string& p) { if (p == "/" || p == "/apps") return true; auto i = disk.lower_bound(p + "/"); return i != disk.end() && !i->first.rfind(p + "/", 0); }
static void put(const std::string& p, const std::string& what) { LittleFS.used -= disk[p].size(); disk[p] = what; LittleFS.used += what.size(); }
static void drop(const std::string& p) { if (disk.count(p)) { LittleFS.used -= disk[p].size(); disk.erase(p); } }
void fs::File::State::flush() { if (waiting.empty()) return; const size_t n = std::min(space(), waiting.size()); disk[path].append(waiting, 0, n); LittleFS.used += n; waiting.clear(); }
fs::File::State::~State() { flush(); }
size_t fs::File::size() const { return s->dir || !s->good ? 0 : disk[s->path].size() + s->waiting.size(); }
size_t fs::File::read(uint8_t* b, size_t n) { if (s->dir || !s->good) return 0; auto& f = disk[s->path]; n = s->at < f.size() ? std::min(n, f.size() - s->at) : 0; memcpy(b, f.data() + s->at, n); s->at += n; return n; }
size_t fs::File::write(const uint8_t* b, size_t n) { if (s->dir || !s->good) return 0; s->waiting.append((const char*)b, n); if (s->waiting.size() > 4096) s->flush(); return n; }
void fs::File::close() { s->flush(); s->good = false; }
fs::File fs::File::openNextFile() {
  const std::string in = s->path == "/" ? "/" : s->path + "/";
  std::set<std::string> names;
  for (auto& f : disk) if (!f.first.rfind(in, 0)) names.insert(f.first.substr(0, f.first.find('/', in.size())));
  File r;
  if (s->at >= names.size()) return r;
  r.s->path = *std::next(names.begin(), s->at++), r.s->good = true, r.s->dir = isDir(r.s->path);
  return r;
}
bool Files::begin(bool, const char*, int, const char*) { return true; }
bool Files::exists(const char* p) { return disk.count(p) || isDir(p); }
fs::File Files::open(const char* p, const char* mode) {
  fs::File f;
  f.s->path = p, f.s->dir = isDir(p);
  bool roof = false;  // a file cannot be a folder too
  for (size_t i = 1; (i = f.s->path.find('/', i)) != std::string::npos; i++) roof |= disk.count(f.s->path.substr(0, i));
  f.s->good = f.s->dir || disk.count(p) || (*mode != 'r' && !roof);
  if (f.s->good && !f.s->dir && *mode == 'w') put(p, "");
  if (f.s->good && !f.s->dir && *mode == 'a') disk[p];
  return f;
}
bool Files::remove(const char* p) { if (!disk.count(p)) return false; drop(p); return true; }
bool Files::rename(const char* a, const char* b) { if (!disk.count(a) || isDir(b)) return false; const std::string what = disk[a]; drop(a); put(b, what); return true; }

// ---- USB: the chip has room for 64 bytes, and the computer takes them when it listens
static std::string usbIn, usbOut, fifo;
static bool plugged = true;
static bool off = false;  // it restarted or sleeps, and says nothing more
Port Serial;
int Port::available() { return usbIn.size(); }
int Port::read() { const uint8_t c = usbIn[0]; usbIn.erase(0, 1); return c; }
static void usbTake() { if (plugged) usbOut += fifo, fifo.clear(); }
int usb_serial_jtag_ll_txfifo_writable() { usbTake(); return fifo.size() < 64; }
uint32_t usb_serial_jtag_ll_write_txfifo(const uint8_t* b, uint32_t n) { if (off) return n;  // nobody hears it any more
  n = std::min<size_t>(n, 64 - fifo.size()); fifo.append((const char*)b, n); usbTake(); return n; }

// ---- the main loop, as in main.cpp
Settings settings;
Power power;
TFT_eSPI tft;
TFT_eSprite canvas(&tft);
std::vector<App*> apps;
static App *current = nullptr, *wanted = nullptr;
static bool switching = false;
static char* stackEnd = nullptr;
extern "C" char* pxTaskGetStackStart(void*) { return stackEnd; }
void goHome() { wanted = nullptr; switching = true; }
void openApp(const char* id) { if (App* a = findApp(id)) { wanted = a; switching = true; } }
bool isOpen(const App* a) { return current == a; }
App* currentApp() { return current; }
App* findApp(const String& id) { for (App* a : apps) if (id == a->id) return a; for (App* a : scripts::all()) if (id == a->id) return a; return nullptr; }
float currentFps() { return 29.97f; }
void noteActivity() {}
uint32_t idleMs() { return 5000; }
int chargeLimitMa() { return 512; }
static Input injected;
void injectInput(const Input& in) { injected.turn += in.turn, injected.click |= in.click, injected.hold |= in.hold, injected.back |= in.back; }
static uint32_t sleptFor = 0;
void sleepNow(uint32_t s) { sleptFor = s; off = true; }
void powerOff() { off = true; }
bool switchingOff() { return false; }
static int closed = 0;  // how often it closed the apps, as it does before a restart
void closeApps() { closed++; for (App* a : apps) a->sleeping(); }
void wakeWithin(uint32_t) {}
bool screenDark() { return false; }
static int saves = 0;
void saveSettings() { saves++; }
void setBacklight(uint8_t) {}
static int restarts = 0;
void Chip::restart() { off = true; restarts++; }
struct Enough {};
static int pieces = 0;
int i2s_write(int, const void*, size_t n, size_t* wrote, unsigned) { *wrote = n; if (++pieces > 20) throw Enough(); return ESP_OK; }
int xTaskCreatePinnedToCore(void (*f)(void*), const char*, int, void* p, int, TaskHandle_t*, int) { pieces = 0; try { f(p); } catch (Enough&) {} return pdPASS; }
void attachInterrupt(int, void (*)(), int) {}
void detachInterrupt(int) {}
static uint32_t light = 0;
namespace leds { void set(int i, uint8_t, uint8_t, uint8_t) { if (i < 0 || i >= LED_COUNT) abort(); } void fill(uint8_t r, uint8_t g, uint8_t b) { light = r << 16 | g << 8 | b; } void hsv(int, uint16_t, uint8_t, uint8_t) {} void setLevel(uint8_t) {} void fill565(uint16_t, uint8_t) {} void show() {} void off() {} }
static float toneHz = 0;
static int toneMs = 0;
uint32_t untouchedMs() { return 60000; }
namespace sfx { void takeover(bool) {} bool taken() { return false; } void tick() {} void ok() {} void err() {} void stop() {} bool busy() { return false; } float gain() { return 0.5f; } void tone(float hz, int n, float) { toneHz = hz, toneMs = n; } }

// ---- not tested here: only so that it links
struct Quiet : App { using App::App; void loop(const Input&) override {} void draw(TFT_eSprite&) override {} bool command(const String&, const String&) override { cmd::ok(); return true; } };
App* wifiApp() { static Quiet a{"wifi", "Wi-Fi", "", Icon::Wifi, 0}; return &a; }
static Quiet claude{"claude", "Claude", "", Icon::Spark, 0};
namespace net {
bool timeValid() { return wall != 0; }
bool connect() { return false; }
bool connected() { return false; }
void off() {}
void syncTime() {}
void forget() {}
void forgetAll() {}
bool scan(uint8_t, uint16_t) { return true; }
void listReply() { cmd::ok(); }
void loginAs(const String&) {}
bool guestsOn() { return false; }
bool fetch(const Request&, Answer, const void*) { return true; }
void cancel(const void*) {}
}
static int overWifi = -1;
namespace remote { int updating() { return overWifi; } Mode mode() { return OFF; } bool setMode(Mode) { return true; } String url() { return ""; } String host() { return ""; } String code() { return ""; } void newCode() {} String hotName() { return ""; } String hotPass() { return ""; } int guests() { return 0; } int clients() { return 0; } void tryHome(const String&, const String&) {} }
namespace guest { bool on() { return false; } int phones() { return 0; } bool internet() { return false; } }
namespace extender { bool on() { return false; } int count() { return 0; } Net net() { return NONE; } }

// ================================================================ is it JSON?
struct Strict {  // as a browser reads it: no broken letters, nothing below a space
  const uint8_t *p, *end;
  bool is(const char* w) { const size_t n = strlen(w); if (size_t(end - p) < n || memcmp(p, w, n)) return false; p += n; return true; }
  bool digits() { const uint8_t* a = p; while (p < end && isdigit(*p)) p++; return p > a; }
  bool number() {
    if (p < end && *p == '-') p++;
    if (p < end && *p == '0') p++; else if (!digits()) return false;
    if (p < end && *p == '.') { p++; if (!digits()) return false; }
    if (p < end && (*p == 'e' || *p == 'E')) { p++; if (p < end && (*p == '+' || *p == '-')) p++; if (!digits()) return false; }
    return true;
  }
  bool text() {
    if (p >= end || *p++ != '"') return false;
    while (p < end && *p != '"') {
      const uint8_t a = *p++;
      if (a < 32) return false;
      if (a == '\\') {
        if (p >= end || !strchr("\"\\/bfnrtu", *p)) return false;
        if (*p++ == 'u') for (int i = 0; i < 4; i++) if (p >= end || !isxdigit(*p++)) return false;
      } else if (a >= 0x80) {
        const int more = a >= 0xC2 && a < 0xE0 ? 1 : a >= 0xE0 && a < 0xF0 ? 2 : a >= 0xF0 && a < 0xF5 ? 3 : 0;
        if (!more || end - p < more) return false;
        uint32_t c = a & (0x3F >> more);
        for (int i = 0; i < more; i++) { if ((*p & 0xC0) != 0x80) return false; c = c << 6 | (*p++ & 0x3F); }
        if ((more == 2 && c < 0x800) || (more == 3 && c < 0x10000) || (c >= 0xD800 && c < 0xE000) || c > 0x10FFFF) return false;
      }
    }
    return p++ < end;
  }
  bool value(int depth = 0) {
    if (p >= end || depth > 40) return false;
    if (*p == '"') return text();
    if (*p != '{' && *p != '[') return is("true") || is("false") || is("null") || number();
    const uint8_t open = *p++, close = open == '{' ? '}' : ']';
    if (p < end && *p == close) { p++; return true; }
    for (;;) {
      if (open == '{' && (!text() || p >= end || *p++ != ':')) return false;
      if (!value(depth + 1) || p >= end) return false;
      if (*p == close) { p++; return true; }
      if (*p++ != ',') return false;
    }
  }
};
static bool isJson(const std::string& s) { Strict r{(const uint8_t*)s.data(), (const uint8_t*)s.data() + s.size()}; return r.value() && r.p == r.end; }

// ================================================================ asking
static int bad = 0;
static void check(bool ok, const std::string& what) { if (!ok || what[0] != '-') printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str()); bad += !ok; }
static std::string printable(const std::string& s) { std::string o; for (uint8_t c : s.substr(0, 200)) { char b[8]; snprintf(b, sizeof b, c < 32 || c > 126 ? "\\x%02x" : "%c", c); o += b; } return s.size() > 200 ? o + "..." : o; }

static std::string b64(const std::string& s) { std::string o(s.size() / 3 * 4 + 8, 0); size_t n = 0; mbedtls_base64_encode((uint8_t*)&o[0], o.size(), &n, (const uint8_t*)s.data(), s.size()); return o.substr(0, n); }
static std::string bytes(const std::string& answer) {  // of a "#head base64" line
  const size_t sp = answer.rfind(' ');
  std::string o(answer.size(), 0);
  size_t n = 0;
  if (answer.empty() || answer[0] != '#' || mbedtls_base64_decode((uint8_t*)&o[0], o.size(), &n, (const uint8_t*)answer.data() + sp + 1, answer.size() - sp - 1)) return "?";
  return o.substr(0, n);
}

// What came over the cable since the last look: the answers. Events have to be JSON too, and are left out
static std::vector<std::string> answers() {
  std::vector<std::string> l;
  for (size_t a = 0, e; a < usbOut.size(); a = e + 1) {
    e = usbOut.find('\n', a);
    if (e == std::string::npos) { l.push_back("no end: " + usbOut.substr(a)); break; }
    const std::string s = usbOut.substr(a, e - a);
    if (s.empty()) continue;  // the computer skips these
    if (s[0] != '#' && !(strchr(">!", s[0]) && isJson(s.substr(1)))) l.push_back("not JSON: " + s); else if (s[0] != '!') l.push_back(s);
  }
  usbOut.clear();
  return l;
}
static void send(const std::string& s) { usbIn += s; for (int i = 0; i < 10000 && !usbIn.empty(); i++) usbPoll(); }
static std::string ask(const std::string& line) {
  off = false;
  usbOut.clear();
  send(line + "\n");
  auto l = answers();
  off = false;
  if (l.size() == 1 && (l[0][0] == '>' || l[0][0] == '#')) return l[0];
  check(false, "one good answer to: " + printable(line));
  printf("     it got %d:\n", (int)l.size());
  for (auto& s : l) printf("     %s\n", printable(s).c_str());
  return "";
}
static bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }
static std::string expect(const std::string& line, const std::string& want) {  // want: a part of the answer
  const std::string got = ask(line);
  check(has(got, want), printable(line.substr(0, 70)) + "  " + printable(want));
  if (!has(got, want)) printf("     %s\n", printable(got).c_str());
  return got;
}
static const std::string OK = ">{\"ok\":true}", ERR = ">{\"error\":\"";
static void pass(int dt = 33) {
  ms += dt;
  for (App* a : apps) a->background();
  const Input in = injected;
  injected = Input();
  if (current) current->loop(in); else home::loop(in);
  if (switching) {
    switching = false;
    if (wanted != current) { if (current) current->exit(); current = wanted; if (current) current->enter(); else home::enter(); }
  }
  canvas.fillSprite(col::bg);
  if (current) current->draw(canvas); else home::draw(canvas);
  ui::drawToast(canvas);
}

// ================================================================ the tests
static void plainTests() {
  expect("ping", OK);
  expect("   ping", OK);
  expect("help", "\"file read <path> [offset]\"");
  const std::string info = expect("info", ">{\"name\":\"T-Kit\"");
  for (const char* k : {"\"battery\":{", "\"settings\":{", "\"heapMin\":", "\"slot\":\"app0\"", "\"app\":\"home\""}) check(has(info, k), std::string("info has ") + k);
  expect("apps", "{\"id\":\"room\"");
  expect("open room", OK);
  pass();
  check(has(ask("info"), "\"app\":\"room\""), "Room is open");
  expect("open nothing", ERR + "no app called nothing");
  expect("open", ERR);
  expect("home", OK);
  pass();
  check(!current, "home again");
  expect("key turn 3", OK);
  check(injected.turn == 3, "the knob turned by 3");
  expect("key turn -99999999999999999999", OK);
  check(injected.turn == -47, "never by more than 50");
  expect("key click", OK);
  expect("key hold", OK);
  expect("key back", OK);
  check(injected.click && injected.hold && injected.back, "all keys");
  injected = Input();
  expect("key", ERR);
  expect("key clack", ERR);
  expect("type hello", ERR + "nothing is asking for text");
  expect("say Good morning", OK);
  expect("light #ff8001", OK);
  check(light == 0xff8001, "the color arrived");
  for (const char* l : {"light", "light red", "light #12345", "light #1234567", "light #12345g"}) expect(l, ERR);
  check(light == 0xff8001, "a wrong color changes nothing");
  expect("light off", OK);
  check(light == 0, "the light is off");
  expect("beep 440 300", OK);
  check(toneHz == 440 && toneMs == 300, "440 Hz for 300 ms");
  expect("beep 1e30 99999999999", OK);
  check(toneHz == 8000 && toneMs == 3000, "a tone has limits");
  expect("beep -5 -5", OK);
  check(toneHz == 0 && toneMs == 5, "at the other end too");
  expect("i2c", ">");
  Wire.onWrite = [](int a, const std::vector<uint8_t>&) { return a == 0x55 || a == 0x6b; };
  expect("i2c", ">{\"found\":[\"0x55\",\"0x6b\"]}");
  Wire.onWrite = nullptr;
  expect("nonsense", ERR + "unknown command");
  expect("PING", ERR + "unknown command");
  expect(" ", ERR + "unknown command");
  expect("room listen", ">{\"ok\":true,\"on\":false,\"times\":0,\"startUs\":0}");
  expect("room listen maybe", ERR + "unknown room command");
  expect("room history loud 1", ">{\"what\":\"loud\",\"everyMinutes\":2");
  expect("room history nothing 1", ERR + "history <temp|humidity|pressure|co2|light|inside|loud>");
  expect("room listen on", ">{\"ok\":true,\"on\":true");
  for (int i = 0; i < 100; i++) pass(50);
  expect("room now", "\"loudDb\":");
  expect("room listen off", ">{\"ok\":true,\"on\":false");
  check(!fakeMic.on && !fakeMic.wrong, "off is off");
  const std::string lines = expect("today", "\"lines\":[{\"id\":\"");
  check(ask("today list").substr(0, 200) == lines.substr(0, 200) && has(lines, "\"level\":\""), "Today, with and without list");
  expect("today nonsense", ERR + "unknown today command. It knows: list");
  expect("room nonsense", ERR + "unknown room command");
  expect("room", ERR + "unknown room command");
  usbOut.clear();
  send("restart\n");
  check(off && answers() == std::vector<std::string>{OK}, "restart answers first");
  off = false;
  send("sleep 90\n");
  check(off && sleptFor == 90 && answers() == std::vector<std::string>{OK}, "sleep answers first");
  off = false;
  send("sleep -5\n");
  check(off && sleptFor == 0 && answers() == std::vector<std::string>{OK}, "a negative sleep has no end");
  off = false;
}

static void setTests() {
  const struct { const char *name, *value; int want; } GOOD[] = {{"bright", "9", 9}, {"bright", "0", 1}, {"bright", "99", 16}, {"bright", "99999999999999999999", 16}, {"leds", "0", 0}, {"leds", "256", 255}, {"leds", "4294967297", 255},
      {"volume", "3", 3}, {"volume", "11", 10}, {"sleep", "0", 0}, {"sleep", "61", 60}, {"flip", "on", 1}, {"flip", "off", 0}, {"clicks", "0", 0}, {"clicks", "on", 1}, {"dim", "1", 1}, {"dim", "off", 0}};
  for (auto& g : GOOD) {
    expect(std::string("set ") + g.name + " " + g.value, OK);
    const std::string i = ask("info"), n = std::string("\"") + g.name + "\":";
    check(has(i, n + std::to_string(g.want)) || has(i, n + (g.want ? "true" : "false")), std::string("- ") + g.name + " is " + std::to_string(g.want));
  }
  const int before = saves;
  for (const char* l : {"set", "set bright", "set bright ", "set bright -1", "set bright 1.5", "set bright on", "set bright 5 5", "set leds x", "set nothing 1", "set nothing", "set  5", "set flip maybe", "set tz"}) expect(l, ERR);
  expect("set tz CET-1CEST,M3.5.0,M10.5.0/3", OK);
  check(settings.tz == "CET-1CEST,M3.5.0,M10.5.0/3", "the time zone arrived");
  expect("set tz " + std::string(3000, 'x'), ERR);
  check(settings.tz == "CET-1CEST,M3.5.0,M10.5.0/3", "a time zone of 3000 letters is none");  // it would fill the memory for settings
  check(saves == before + 1, "what is refused is not saved");
}

static void timeTests() {
  for (const char* l : {"time", "time 5", "time x", "time -99999999999999", "time 1759999999"}) expect(l, ERR + "bad time");
  expect("time 1798680600", OK);
  check(labs(time(nullptr) - 1798680600) < 3, "the clock is set");
  expect("time 1798680600 <+01>-1", OK);
  check(settings.tz == "CET-1CEST,M3.5.0,M10.5.0/3", "a zone without a rule does not replace one that shows the same");
  expect("time 1798680600 <+11>-11", OK);
  check(settings.tz == "<+11>-11", "another one does");
  expect("time 1798680600 CET-1CEST,M3.5.0,M10.5.0/3", OK);
  expect("time 1798680600 ", OK);
  check(settings.tz == "CET-1CEST,M3.5.0,M10.5.0/3", "no zone after the space: it stays");
  expect("time 1798680600 " + std::string(3000, '<'), "");
  check(settings.tz.length() < 100, "nor one of 3000 letters");
  expect("time 99999999999999999999", OK);
  expect("time 1798680600", OK);
}

static void fileTests() {
  std::string all;
  for (int i = 0; i < 6000; i++) all += (char)(i * 7 + i / 256);
  for (size_t at = 0; at < all.size(); at += 2400) expect("file write /t/data.bin " + std::to_string(at) + " " + b64(all.substr(at, 2400)), ">{\"size\":" + std::to_string(std::min(all.size(), at + 2400)) + "}");
  check(disk["/t/data.bin"] == all, "three pieces are one file");
  expect("files", "\"/t/data.bin\":6000");
  std::string back;
  while (back.size() < all.size()) {
    const std::string a = expect("file read /t/data.bin " + std::to_string(back.size()), "#file " + std::to_string(back.size()) + " 6000 "), p = bytes(a);
    if (p.empty() || p == "?") break;
    back += p;
  }
  check(back == all, "and come back the same");
  check(bytes(ask("file read /t/data.bin")) == all.substr(0, 2400), "no offset: from the start");
  for (const char* o : {"6000", "6001", "2147483647", "99999999999999999999"}) check(bytes(ask(std::string("file read /t/data.bin ") + o)).empty(), std::string("nothing comes from behind the end: ") + o);
  check(bytes(ask("file read /t/data.bin -7")) == all.substr(0, 2400), "nor from before the start");

  // pieces that do not fit leave everything as it is
  expect("file write /t/data.bin 10 QUJD", ERR + "next piece starts at 6000");
  expect("file write /t/data.bin 6001 QUJD", ERR + "next piece starts at 6000");
  expect("file write /t/data.bin 4294967296 QUJD", ERR);
  expect("file write /t/data.bin -1 QUJD", ERR);
  expect("file write /t/data.bin 0 QUJ*", ERR + "that is not base64");
  expect("file write /t/data.bin 0 QUJDR", ERR + "that is not base64");
  expect("file write /t/data.bin 0 QUI", ERR + "that is not base64");
  expect("file write /t/data.bin 0 QUJD QUJD", ERR + "that is not base64");
  expect("file write /t/data.bin 0 \xff\xfe", ERR + "that is not base64");
  expect("file write /t/data.bin", ERR);
  expect("file write /t/data.bin ", ERR);
  expect("file write /t/data.bin QUJD", ERR);
  expect("file write /t/data.bin  0 QUJD", ERR);
  check(disk["/t/data.bin"] == all, "a piece that is refused changes nothing");
  expect("file write /t/new.bin 5 QUJD", ERR + "next piece starts at 0");
  check(!disk.count("/t/new.bin"), "nor leaves an empty file");
  expect("file write /t/new.bin 0 QUJD", ">{\"size\":3}");
  expect("file write /t/new.bin 3 ", ">{\"size\":3}");
  expect("file write /t/new.bin 3 RA==", ">{\"size\":4}");
  check(disk["/t/new.bin"] == "ABCD", "an empty piece in the middle");
  expect("file write /t/new.bin 0 ", ">{\"size\":0}");
  check(disk.count("/t/new.bin") && disk["/t/new.bin"].empty(), "an empty file");
  expect("file write /t/new.bin 0", ">{\"size\":0}");
  expect("file write /t 0 QUJD", ERR);
  expect("file write /t 0 ", ERR);
  expect("file write /t/data.bin/x 0 QUJD", ERR);
  const std::string most(2988, 'z');  // the longest line there is
  expect("file write /t/l 0 " + b64(most).substr(0, 3980), ">{\"size\":2985}");

  // full: 64 KB stay free
  const size_t used = LittleFS.used;
  LittleFS.used = LittleFS.total - 65536 - 2;
  expect("file write /t/full 0 QUJD", ERR + "the storage is full");
  check(!disk.count("/t/full"), "no file when the storage is full");
  expect("file write /t/data.bin 0 QUJD", ERR + "the storage is full");
  check(disk["/t/data.bin"] == all, "and the old one is still there");
  expect("file write /t/full 0 QUI=", ">{\"size\":2}");
  LittleFS.used = LittleFS.total;
  expect("file write /t/full 2 QUJD", ERR + "the storage is full");
  LittleFS.used = used + 2;

  for (const std::string& p : {std::string("/"), std::string(".."), std::string("/.."), std::string("/../t/data.bin"), std::string("//"), std::string("//t/data.bin"), std::string("/t//data.bin"), std::string("/t/"), std::string("/t/."), std::string("/./t/data.bin"), std::string("/t/./data.bin"), std::string("t/data.bin"), std::string("data.bin"), std::string(""), "/" + std::string(59, 'n'), "/" + std::string(3900, 'n')}) {
    for (const char* what : {"file read ", "file remove "}) expect(what + p, ERR);
    expect("file write " + p + " 0 QUJD", ERR);
  }
  check(disk["/t/data.bin"] == all, "odd names reach no file");
  expect("file write /" + std::string(58, 'n') + " 0 QUJD", ">{\"size\":3}");
  expect("file remove /" + std::string(58, 'n'), OK);
  expect("file", ERR);
  expect("file eat /t/data.bin", ERR);
  expect("file read", ERR);
  expect("file read /t", ERR + "no file");
  expect("file read /none", ERR + "no file");
  expect("file remove /none", ERR + "no file");
  expect("file remove /t", ERR + "no file");
  expect("file remove /t/new.bin", OK);
  check(!disk.count("/t/new.bin"), "removed");

  // keys stay here, whatever the name looks like. The .tmp is what a power cut leaves behind
  for (const char* k : {"/smart.json", "/tuya.json", "/smart.json.tmp", "/tuya.json.tmp"}) {
    put(k, "{\"key\":\"SECRET\"}");
    const std::string n = k;
    for (const std::string& p : {n, n + " 0", n + " 5", "/" + n, "/." + n, "/x/.." + n, n + "/", n + "/.", n + std::string(1, 0), n + std::string(1, 0) + "x", " " + n, n + "\t", "/apps/.." + n, n.substr(1), "/S" + n.substr(2)}) {
      const std::string a = ask("file read " + p);
      check(a[0] == '>' && !has(a, "SECRET"), "- the keys stay here: " + printable(p));
      check(!has(ask("script save thief " + p), "SECRET"), "- also from scripts: " + printable(p));
    }
    check(disk[k] == "{\"key\":\"SECRET\"}", std::string("the keys stay in ") + k);
    drop(k);
  }
  put("/odd \"\\\x01\xff\n", "x");
  put("/caf\xc3\xa9.txt", "x");
  expect("files", "/caf\xc3\xa9.txt");  // ask() looks whether it is JSON
  drop("/odd \"\\\x01\xff\n");
  drop("/caf\xc3\xa9.txt");
}

extern "C" size_t __sanitizer_get_current_allocated_bytes();
static size_t taken() {  // memory
#ifdef __SANITIZE_ADDRESS__

  return __sanitizer_get_current_allocated_bytes();
#else
  const auto m = mallinfo2();
  return m.uordblks + m.hblkhd;
#endif
}
static void upload(const std::string& path, const std::string& s) { for (size_t i = 0; i < std::max<size_t>(1, s.size()); i += 2400) ask("file write " + path + " " + std::to_string(i) + " " + b64(s.substr(i, 2400))); }
static void scriptTests() {
  const std::string good = "-- title: Tea \"timer\"\n-- about: Caf\xc3\xa9 \xff\n-- commands: get | add <n>\nn = 0\nfunction command(v, a) if v == 'add' then n = n + (tonumber(a) or 0) return n elseif v == 'odd' then return {a = 0/0, b = '\\1\\255', c = {1, 2}} elseif v == 'fn' then return print elseif v == 'cmd' then return {cmd(a)} elseif v == 'bad' then error('no\\1') end return n end\nfunction draw() end\n";
  upload("/new.lua", good);
  expect("script save tea /new.lua", OK);
  check(disk["/apps/tea.lua"] == good && !disk.count("/new.lua"), "the script is saved and the upload is gone");
  expect("script list", "\"id\":\"tea\"");
  expect("apps", "\"id\":\"tea\"");
  expect("tea add 5", ERR);  // not open
  expect("open tea", OK);
  pass();
  expect("tea add 5", ">{\"result\":5}");
  expect("tea get", ">{\"result\":5}");
  expect("tea odd", ">{\"result\":{");
  expect("tea fn", ERR + "command() returned something");
  expect("tea cmd ping", ">{\"result\":[{\"ok\":true}]}");
  expect("tea cmd tea add 1", "\"result\":");  // itself: refused, and still one answer
  expect("tea cmd file read /none", "\"result\":");
  const size_t before = taken();
  for (int i = 0; i < 40; i++) ask("tea cmd shot");
  const long more = (long)taken() - (long)before;
  check(more < 1000000, "cmd(\"shot\") in a Lua app gives its memory back");
  if (more >= 1000000) printf("     %ld KB are gone\n", more / 1024);
  expect("tea bad", ERR);
  expect("tea add 5", ERR);  // it stopped
  expect("tea restart", OK);
  pass(), pass();
  expect("tea get", ">{\"result\":0}");
  upload("/new.lua", "function command() return 'two' end");
  expect("script save tea /new.lua", OK);
  pass(), pass();
  expect("tea get", ">{\"result\":\"two\"}");
  const std::string two = disk["/apps/tea.lua"];

  upload("/new.lua", "function (");
  expect("script save tea /new.lua", ERR + "tea:1:");
  check(!disk.count("/new.lua"), "a broken upload is gone too");
  upload("/keep.txt", "not Lua at all");
  expect("script save tea /keep.txt", ERR);
  check(disk.count("/keep.txt"), "another file that is not Lua stays");
  put("/new.lua", std::string("\x1bLua\x54\0\x19", 7));
  expect("script save tea /new.lua", ERR);  // bytes that Lua made itself could do anything
  put("/new.lua", "x = '" + std::string(1, 0) + "\xff\x01");
  expect("script save tea /new.lua", ERR);
  expect("script save tea /none", ERR + "no file /none");
  expect("script save tea /apps", ERR);
  expect("script save tea /t", ERR);
  expect("script save tea /../new.lua", ERR + "no file");
  expect("script save tea /", ERR);
  expect("script save tea", ERR);
  expect("script save ", ERR);
  expect("script save  /new.lua", ERR);
  expect("script", ERR);
  expect("script eat", ERR);
  check(disk["/apps/tea.lua"] == two, "nothing of that touched the app");
  put("/keep.txt", "-- fine\n");
  for (const char* id : {"Tea", "1tea", "te/a", "..", "tea.lua", "a234567890123456789012", "t\xc3\xa9", "room", "claude", "\xff"}) expect(std::string("script save ") + id + " /keep.txt", ERR);
  const std::string words = ask("help");  // every word that is a command can't be an app
  for (size_t i = words.find('['); (i = words.find('"', i)) != std::string::npos;) {
    const size_t e = words.find('"', i + 1);
    const std::string line = words.substr(i + 1, e - i - 1), w = line.substr(0, line.find(' '));
    if (w[0] != '<') check(has(ask("script save " + w + " /keep.txt"), ERR), "- no app can be called " + w);
    i = e + 1;
  }
  expect("script save toolong /keep.txt", ERR + "that id is a command");
  check(disk.count("/keep.txt"), "still there");

  put("/new.lua", "-- big\nx = [[" + std::string(1200000, 'a') + "]]\n");
  expect("script save big /new.lua", OK);
  expect("open big", OK);
  pass(), pass();
  check(has(ask("info"), "\"app\":\"big\""), "a script that is too big to run stops by itself");
  put("/new.lua", "x = " + std::string(100000, '(') + "1" + std::string(100000, ')'));
  expect("script save deep /new.lua", ERR);
  LittleFS.used = LittleFS.total - 5;
  put("/new.lua", "x=1  ");
  LittleFS.used = LittleFS.total - 2;
  expect("script save tea /new.lua", ERR + "could not write the file");
  check(disk["/apps/tea.lua"] == two && !disk.count("/apps/tea.lua.new"), "a full storage leaves the old version");
  LittleFS.used = 0;
  for (auto& f : disk) LittleFS.used += f.second.size();

  expect("script save copy /apps/tea.lua", OK);
  check(disk.count("/apps/copy.lua") && disk.count("/apps/tea.lua"), "a copy of an app leaves the app");
  expect("script save copy /apps/copy.lua", OK);
  check(disk.count("/apps/copy.lua"), "saved onto itself");
  for (const char* id : {"tea", "copy", "big"}) expect(std::string("script remove ") + id, OK);
  expect("script remove tea", ERR + "no script called tea");
  expect("script remove", ERR);
  expect("script list", ">{\"scripts\":[]}");
  pass();
  check(!current, "an app that is removed closes");
  drop("/keep.txt"), drop("/new.lua");
}

static uint32_t area(const std::string& p, bool all) { uint32_t n = 0; for (size_t i = 0; i + 2 < p.size(); i += 3) n += p[i] ? (uint8_t)p[i] : (uint8_t)p[i + 1] << 8 | (uint8_t)p[i + 2]; return all && p.size() % 3 ? 0 : n; }
static void shotTests() {
  goHome();
  pass();
  std::string a = expect("shot", "#frame 320 170 ");
  check(area(bytes(a), true) == 320 * 170, "a whole picture");
  expect("shotd", "#same ");
  expect("light #000000", OK);
  ask("open room");
  pass();
  a = expect("shotd", "#patch 320 170 ");
  check(area(bytes(a), true) == 320 * 170, "what changed covers it too");
  uint16_t* px = (uint16_t*)canvas.getPointer();
  for (int i = 0; i < 320 * 170; i++) px[i] = i * 77;  // the most bytes there can be
  a = ask("shotd");
  check(area(bytes(a), true) == 320 * 170, "a picture where every point is another color");
  a = ask("shot");
  check(area(bytes(a), true) == 320 * 170 && bytes(a).size() == 320 * 170 * 3, "also as a whole");
}

struct Talk : cmd::Client {  // a second one, like a page
  std::vector<std::string> got;
  void line(const String& s) override { got.push_back(s.s); }
  void data(const String& h, const uint8_t*, size_t) override { got.push_back("#" + h.s); }
};
static Talk* leaver = nullptr;
struct Goner : Quiet {  // its command throws out whoever asked, and answers then
  using Quiet::Quiet;
  bool command(const String&, const String&) override {
    if (leaver) { cmd::remove(leaver); memset((void*)&leaver->got, 0x55, sizeof leaver->got); operator delete(leaver); leaver = nullptr; }
    cmd::ok();
    return true;
  }
} goner{"goner", "Goner", "", Icon::Star, 0};

static void lineTests() {
  expect(std::string(4000, 'x'), ERR + "unknown command");
  expect(std::string(4001, 'x'), ERR + "that line is too long");
  expect("say " + std::string(500000, 'x'), ERR + "that line is too long");
  expect("ping", OK);
  expect(std::string("pi\0ng", 5), ERR);
  expect(std::string("open \0", 6), ERR);
  expect("open \x01\x02\x1f", ERR);
  expect("open \x80\xff\xc3", ERR);
  expect("open \xed\xa0\x80\xf4\x90\x80\x80\xc0\x80 \xe2\x82\xac", "\xe2\x82\xac");
  expect("open \"\\\t\b", ERR);
  expect("\xff\xfe\xfd", ERR);
  expect("ping\r", OK);
  for (const char* t : {"say \xc3", "say \xf0\x9f\x98", "say \xff\xff\xff", "say "}) { expect(t, OK); pass(); }
  usbOut.clear();
  send("\n\r\n\n");
  check(answers().empty(), "an empty line asks nothing");
  send("ping\nping\nnonsense\nping\n");
  check(answers().size() == 4, "four lines at once, four answers");
  send("key tu");
  Talk page;
  cmd::add(&page);
  cmd::run(page, "open nothing");
  cmd::run(page, "pi");
  send("rn 7\n");
  check(answers() == std::vector<std::string>{OK} && injected.turn == 7 && page.got.size() == 2 && has(page.got[0], "nothing"), "half a line of one, a whole line of another");
  injected = Input();
  cmd::run(page, "shot");
  check(page.got.size() == 3 && answers().empty() && page.seen, "a picture only for who asked");
  JsonDocument d;
  d["event"] = "test";
  cmd::event(d);
  check(page.got.size() == 4 && page.got[3] == "!{\"event\":\"test\"}" && has(usbOut, page.got[3]), "news go to both");
  cmd::remove(&page);
  cmd::event(d);
  check(page.got.size() == 4, "not to one that has left");

  apps.push_back(&goner);
  leaver = new Talk;
  cmd::add(leaver);
  cmd::run(*leaver, "goner now");
  expect("ping", OK);
  check(!leaver, "somebody who leaves before the answer");
  apps.pop_back();

  // the cable is out for a moment: what was cut off must not stick to the next answer
  for (const char* l : {"help\n", "shot\n", "ping\n"}) {
    usbOut.clear();
    plugged = false;
    for (int i = 0; i < 3; i++) send(l);
    plugged = true;
    usbTake();
    send("ping\n");
    const size_t e = usbOut.rfind('\n', usbOut.size() - 2);
    check(usbOut.size() > OK.size() && usbOut.substr(e == std::string::npos ? 0 : e + 1) == OK + "\n", std::string("a whole answer after the cable was out: ") + printable(l));
  }
  usbOut.clear();
}

// A new version, piece by piece
static std::string image(size_t n, int seed = 1) {
  std::string s(n, 0);
  for (size_t i = 0; i < n; i++) s[i] = (char)((i * 2654435761u + seed) >> 13);
  memcpy(&s[0], "\xE9\x06\x02\x4F", 4), memcpy(&s[12], "\x09\0", 2), memcpy(&s[32], "\x32\x54\xCD\xAB", 4);
  return s;
}
static std::string beginLine(const std::string& s) { return "update begin " + std::to_string(s.size()) + " " + md5Of(s); }
static std::string pieceLine(const std::string& s, size_t at, size_t n = 2880) { return "update " + std::to_string(at) + " " + b64(s.substr(at, n)); }
static std::string sizeIs(size_t n) { return ">{\"size\":" + std::to_string(n) + "}"; }
static bool sendAll(const std::string& s, size_t from = 0, size_t to = SIZE_MAX) {
  for (size_t at = from; at < std::min(to, s.size()); at += 2880) if (ask(pieceLine(s, at)) != sizeIs(std::min(s.size(), at + 2880))) return false;
  return true;
}
static void updateTests() {
  const std::string s = image(900001), t = image(300000, 5);
  power.ok = power.usb = true, power.percent = 80;
  const auto idle = [] { return cabled::updating() == -1 && !Update.isRunning(); };
  // who may, and when
  Talk page;
  cmd::add(&page);
  for (const std::string& l : {beginLine(s), pieceLine(s, 0), std::string("update end"), std::string("update stop"), std::string("file restore room.bin"), std::string("  update stop")}) { page.got.clear(); cmd::run(page, l); check(page.got.size() == 1 && has(page.got[0], "only works over the USB cable"), "- not from the phone: " + printable(l.substr(0, 30))); }
  cmd::remove(&page);
  upload("/new.lua", "function command(v, a) return {cmd(a)} end");
  ask("script save sly /new.lua"), ask("open sly"), pass(), pass();
  expect("sly x " + beginLine(s), "only works over the USB cable");
  check(idle(), "neither the phone nor a script can begin one");
  // nor can a script turn the microphone on, in any way: that is for whoever owns it
  const std::string sneaky = "{\"loud\":true}", kept = disk["/room.json"];
  expect("sly x room listen on", "an app cannot turn this on");
  for (const char* p : {"/room.json", "/room.json.new", "/room.json.back", "/room.json.tmp"}) expect("sly x file write " + std::string(p) + " 0 " + b64(sneaky), "apps cannot change the settings of Room");
  check(disk["/room.json"] == kept && !disk.count("/room.json.new") && !disk.count("/room.json.back"), "not with its settings either");
  expect("sly x room listen", "\"on\":false");
  expect("room listen on", "\"on\":true");
  expect("sly x room listen on", "\"on\":true");
  expect("sly x room listen off", "\"on\":false");
  for (const char* l : {"update", "update begin", "update begin 900001", "update begin x 0123456789abcdef0123456789abcdef", "update begin 900001 0123456789abcdef0123456789abcde", "update begin 900001 0123456789abcdef0123456789abcdeg", "update begin 900001  0123456789abcdef0123456789abcdef", "update begin -900001 0123456789abcdef0123456789abcdef", "update begin 4295867297 0123456789abcdef0123456789abcdef", "update now", "update 0"}) expect(l, ERR);
  expect("update 0 QUJD", ERR + "no update is running");
  expect("update end", ERR + "no update is running");
  expect("update stop", OK);
  expect("update begin 199999 " + md5Of(s), ERR + "that is not a firmware file");
  expect("update begin 6553601 " + md5Of(s), ERR + "that file is too big");
  overWifi = 40;
  expect(beginLine(s), ERR + "another update is running");
  overWifi = -1;
  Update.begin(500000);
  expect(beginLine(s), ERR + "another update is running");
  ask("update stop");
  check(Update.isRunning(), "one from somewhere else is not stopped from here");
  Update.abort();
  power.usb = false, power.percent = 19;
  expect(beginLine(s), ERR + "the battery is too low");
  power.percent = 20;
  expect(beginLine(s), ">{\"size\":0,\"runs\":\"T-Kit " FW_VERSION " for the T-Embed CC1101, made " + std::string(cabled::made()) + "\"}");
  ask("update stop");
  power.usb = true, power.percent = 3;
  expect(beginLine(s), ">{\"size\":0");
  ask("update stop");
  power.percent = 80, otaTrial = true;
  expect(beginLine(s), ERR + "it started a moment ago");
  otaTrial = false;
  ask("home"), ask("room listen on");
  for (int i = 0; i < 400 && !fakeMic.on; i++) pass(50);
  check(fakeMic.on && mic::borrowed(), "Room listens right now");
  expect(beginLine(s), ">{\"size\":0");
  check(!fakeMic.on, "- and the microphone does not stay on while a new version comes");
  ask("update stop"), pass(50);
  ask("room listen off");
  check(!fakeMic.on && !fakeMic.wrong, "nobody switches it off twice");

  // files that are something else
  for (int kind = 0; kind < 5; kind++) {
    std::string w = s;
    if (kind == 0) w[0] = 0x50;
    if (kind == 1) w[12] = 5;  // for an ESP32-C3
    if (kind == 2) w[32] = 0;  // tkit-full.bin begins with another program
    if (kind == 3) w[13] = 1;
    ask(beginLine(w));
    expect(kind == 4 ? pieceLine(w, 0, 63) : pieceLine(w, 0), ERR + "that is not a firmware file for this device");
    check(idle() && Update.boot.empty(), "- and it is over");
  }

  // one that goes well, with everything that can happen on the way
  const int before = restarts, shut = closed;
  expect(beginLine(s), ">{\"size\":0");
  check(cabled::updating() == 0, "0 percent");
  expect(pieceLine(s, 2880), ERR + "next piece starts at 0");
  expect(pieceLine(s, 0), sizeIs(2880));
  expect(pieceLine(s, 0), sizeIs(2880));  // the answer got lost
  expect(pieceLine(s, 0, 100), ERR + "next piece starts at 2880");
  expect(pieceLine(s, 5760), ERR + "next piece starts at 2880");
  expect(pieceLine(s, 2880).substr(0, 3001), ERR + "that is not base64");
  expect("update 2880 ", ERR);
  expect("update 2880", ERR);
  expect("update 4294970176 QUJD", ERR);
  expect("update -1 QUJD", ERR);
  expect("file restore room.bin", ERR + "an update is running");
  expect("update end", ERR + "next piece starts at 2880");
  check(sendAll(s, 2880, 450000), "half of it arrived");
  check(cabled::updating() == 50, "50 percent, it says " + std::to_string(cabled::updating()));
  expect("ping", OK);
  ms += 29000;
  expect("info", ">{");
  check(cabled::updating() == 50, "29 seconds of silence are not too long");
  check(sendAll(s, 452160), "the rest");
  expect(pieceLine(s, 900001 - 900001 % 2880), sizeIs(900001));
  expect("update 900001 QUJD", ERR + "that is more than");
  check(cabled::updating() == 100 && Update.boot.empty(), "100 percent, and the old version is still the one that would start");
  usbOut.clear();
  send("update end\n");
  check(off && answers() == std::vector<std::string>{OK} && restarts == before + 1 && closed == shut + 1, "at the end it answers, closes the apps and restarts");
  off = false;
  check(Update.boot == s && idle(), "the next start takes exactly what was sent");
  Update.boot.clear();

  // ones that go wrong
  expect(beginLine(s), ">{\"size\":0");
  std::string flipped = s;
  flipped[500000] ^= 4;
  check(sendAll(flipped), "one letter is wrong on the way");
  expect("update end", ERR + "it did not arrive whole, so the old version stays: MD5");
  check(Update.boot.empty() && idle() && restarts == before + 1, "it does not start that");
  std::string loud = beginLine(t);
  for (char& c : loud) if (loud.find(c) != std::string::npos && &c > &loud[20]) c = toupper(c);
  expect(loud, ">{\"size\":0");
  sendAll(t, 0, 100000);
  expect(beginLine(s), ">{\"size\":0");  // the page was opened again
  check(cabled::updating() == 0, "a new one begins at 0");
  check(sendAll(s, 0, 30000), "and goes on");
  ms += 30100;
  usbPoll();
  check(idle(), "after 30 seconds without a piece it gives up");
  expect(pieceLine(s, 31680), ERR + "no update is running");
  ask(beginLine(s));
  Update.breaks = 100000;
  std::string got;
  for (size_t at = 0; at < s.size() && !has(got, ERR); at += 2880) got = ask(pieceLine(s, at));
  check(has(got, "it could not be written: Flash Write Failed") && idle(), "a flash that fails: " + got);
  Update.breaks = SIZE_MAX;
  ask(beginLine(s));
  sendAll(s, 0, 9000);
  expect("update stop", OK);
  check(idle() && Update.boot.empty(), "stopped by hand");
  // small and odd pieces
  ask(beginLine(t));
  bool fine = has(ask(pieceLine(t, 0, 64)), "64}");
  for (size_t at = 64, n = 1; at < t.size(); at += n, n = n * 7 % 2801 + 97) { fine &= ask(pieceLine(t, at, n)) == sizeIs(std::min(t.size(), at + n)); if (n % 5 == 0) fine &= ask(pieceLine(t, at, n)) == sizeIs(std::min(t.size(), at + n)); }
  usbOut.clear();
  send("update end\n");
  off = false;
  check(fine && Update.boot == t, "pieces of any size, some of them twice");
  Update.boot.clear();
  usbOut.clear();
  ask("script remove sly");
  pass();
}

// Saved files that come back
static void restoreTests() {
  const std::string room = disk["/room.bin"], clock = "{\"face\":1,\"h24\":true,\"focus\":30,\"alarms\":[{\"h\":6,\"m\":45,\"days\":31,\"on\":true}]}";
  check(room.size() > 10000 && !disk.count("/room.bin.new"), "Room saved its history: " + std::to_string(room.size()));
  const auto left = [] { for (auto& f : disk) if (f.first.size() > 5 && (!f.first.compare(f.first.size() - 4, 4, ".new") || !f.first.compare(f.first.size() - 5, 5, ".back"))) return true; return false; };
  const int before = restarts;
  put("/clock.json", "{\"face\":0}");
  put("/light.json", "{\"fx\":3}");
  for (const char* l : {"file restore", "file restore ", "file restore  ", "file restore wifi.json", "file restore /room.bin", "file restore ../room.bin", "file restore room.bin tuya.json", "file restore room.bin,year.bin", "file restore ROOM.BIN"}) expect(l, ERR);
  expect("file restore room.bin", ERR + "room.bin is damaged");
  upload("/clock.json.new", clock);
  std::string broken = room;
  broken[3000] ^= 1;
  upload("/room.bin.new", broken);
  expect("file restore clock.json room.bin", ERR + "room.bin is damaged");
  check(!left() && disk["/clock.json"] == "{\"face\":0}" && restarts == before, "one broken file, and nothing changes");
  for (const std::string& w : {std::string(""), std::string("[1]"), std::string("{\"face\":"), std::string("null"), "{\"x\":\"" + std::string(17000, 'x') + "\"}"}) { upload("/clock.json.new", w); expect("file restore clock.json", ERR + "clock.json is damaged"); }
  upload("/year.bin.new", room);
  expect("file restore year.bin", ERR + "year.bin is damaged");
  upload("/battery.bin.new", std::string(5460, 'x'));
  expect("file restore battery.bin", ERR + "battery.bin is damaged");
  upload("/battery.bin.new", room);
  upload("/clock.json.new", clock);
  expect("file restore clock.json battery.bin", ERR + "battery.bin is damaged");
  {
    cell::Book* b = (cell::Book*)calloc(1, sizeof(cell::Book));
    b->make(20817).full = 1230, b->seal();
    const std::string good((const char*)b, sizeof *b);
    free(b);
    upload("/battery.bin.new", good);
    expect("file restore battery.bin", OK);
    off = false;
    check(disk["/battery.bin.back"] == good, "the record of the battery waits for the next start");
    cabled::takeBack();
    check(disk["/battery.bin"] == good && !left(), "and is there then");
    expect("battery days", ">{");
    drop("/battery.bin");
    restarts--;
  }
  upload("/clock.json.new", clock);
  otaTrial = true;
  expect("file restore clock.json", ERR + "it started a moment ago");
  check(restarts == before, "no restart while a new version is on trial: the old one would come back");
  otaTrial = false;
  upload("/room.bin.new", room);
  usbOut.clear();
  send("file restore room.bin clock.json room.bin\n");
  check(off && answers() == std::vector<std::string>{OK} && restarts == before + 1, "it answers and restarts");
  off = false;
  check(disk["/clock.json"] == "{\"face\":0}" && disk["/clock.json.back"] == clock, "until the restart the old file stays");
  put("/room.bin", "what the app saved while it closed");
  upload("/light.json.new", "{\"fx\":7}");  // never asked for
  cabled::takeBack();
  check(disk["/clock.json"] == clock && disk["/room.bin"] == room && disk["/light.json"] == "{\"fx\":3}" && !left(), "the next start takes them");
  put("/clock.json.back", "{\"face\":");
  put("/room.bin.back", broken);
  cabled::takeBack();
  check(disk["/clock.json"] == clock && disk["/room.bin"] == room && !left(), "and looks at them once more");
  drop("/clock.json"), drop("/light.json");
}

// ================================================================ lines that nobody would send
static bool leaveOut(const std::string& line) {  // what is not tested here
  const std::string s = line.substr(std::min(line.find_first_not_of(' '), line.size()));
  for (const char* w : {"wifi", "link", "ask", "claude", "settings wifi"}) if (!s.rfind(w, 0)) return true;
  return false;
}
static void randomTests(int count) {
  std::vector<std::string> good = {"ping", "help", "info", "apps", "home", "open room", "open fuzz", "open fuzz", "fuzz x", "fuzz add 5", "fuzz cmd files", "key turn 5", "key click", "key hold", "key back", "type hello", "shotd", "say hello", "light #102030", "light off", "beep 440 200",
      "time 1798680600 CET-1CEST,M3.5.0,M10.5.0/3", "set bright 5", "set leds 99", "set volume 3", "set sleep 5", "set flip on", "set clicks off", "set dim 1", "set tz UTC0", "files", "file read /a.txt 0", "file read /apps/fuzz.lua 10", "file write /a.txt 0 QUJD", "file write /a.txt 3 QUJD",
      "file write /b/c 0 " + b64(std::string(600, 'q')), "file write /new.lua 0 " + b64("function command(v, a) return {v, a, cmd(a)} end"), "file remove /a.txt", "script list", "script save fuzz /new.lua", "script save fuzz2 /a.txt", "script remove fuzz2", "i2c", "restart", "sleep 5", "update begin 300000 0123456789abcdef0123456789abcdef", "update 0 QUJD", "update end", "update stop", "file restore room.bin", "file restore clock.json light.json", "file read /smart.json", "script save x /smart.json"};
  const size_t own = good.size();
  for (App* a : apps) if (a != &claude) {  // what each app says it knows: "face <1-3> | alarm <07:30> [weekdays|once]"
    const std::string h = a->help();
    std::vector<std::string> parts(1);
    int inside = 0;
    for (char c : h) { inside += (c == '<' || c == '[') - (c == '>' || c == ']'); if (c == '|' && !inside) parts.push_back(""); else parts.back() += c; }
    for (std::string& w : parts) {
      w.erase(0, std::min(w.find_first_not_of(' '), w.size()));
      const size_t gap = w.find_first_of("<[(");
      std::string stem = w.substr(0, gap), more = gap == std::string::npos ? "" : w.substr(gap);
      while (stem.size() && stem.back() == ' ') stem.pop_back();
      if (stem.empty()) continue;
      good.push_back(std::string(a->id) + " " + stem);
      for (char& c : more) if (strchr("<>[]|,()", c)) c = '\n';
      for (size_t i = 0, e; i < more.size(); i = e + 1) { e = std::min(more.find('\n', i), more.size()); if (e > i) { good.push_back(std::string(a->id) + " " + stem + " " + more.substr(i, e - i)); good.push_back(std::string(a->id) + " " + stem + " " + more.substr(i, more.find(' ', i) - i)); } }
      for (const char* v : {"1", "5", "-1", "on", "0.5", "99999999999", "07:30", "temp 24", "yes"}) good.push_back(std::string(a->id) + " " + stem + " " + v);
    }
    good.push_back(std::string("open ") + a->id);
  }
  std::vector<std::string> words;
  for (auto& g : good) for (size_t i = 0, e; i < g.size(); i = e + 1) { e = std::min(g.find(' ', i), g.size()); words.push_back(g.substr(i, e - i)); }
  const std::vector<std::string> odd = {"-1", "0", "2147483647", "2147483648", "-2147483648", "4294967295", "99999999999999999999", "nan", "inf", "1e39", "0x10", "/", "..", "//", "/a.txt", "/apps", "/apps/fuzz.lua", "\"", "\\", "\t", std::string(1, 0), "\xff", "\xc3\xa9", "\x01", "%s%n", "", " ", "null", "{}", std::string(300, '9'), std::string(1500, 'A')};
  put("/smart.json", "{\"key\":\"SECRET\"}");
  upload("/new.lua", "n = 0\nfunction command(v, a) n = n + 1 if v == 'cmd' then return {cmd(a)} end return {n, v, a, 1 / 0} end\nfunction event(e) n = 0 end");
  expect("script save fuzz /new.lua", OK);
  auto any = [](auto& l) -> const std::string& { return l[rand() % l.size()]; };
  auto one = [&]() -> const std::string& { return rand() % 2 ? good[rand() % own] : any(good); };
  std::map<std::string, int> kinds;
  int asked = 0, wrong = 0;
  for (int i = 0; i < count && wrong < 10; i++) {
    std::string l;
    const int how = rand() % 10;
    if (how < 4) l = one();
    else if (how < 5) for (int k = rand() % 5 + 1; k--;) l += (l.empty() ? "" : " ") + (rand() % 3 ? any(words) : any(odd));
    else if (how < 9) {
      l = one();
      for (int k = rand() % 3 + 1; k--;) {
        const size_t at = rand() % (l.size() + 1), n = rand() % 4;
        switch (rand() % 6) {
          case 0: l.insert(at, any(odd)); break;
          case 1: l.erase(at, n); break;
          case 2: if (at < l.size()) l[at] = rand(); break;
          case 3: l.insert(at, 1, rand()); break;
          case 4: l = l.substr(0, at) + any(words) + l.substr(std::min(l.size(), at + n)); break;
          case 5: { const size_t sp = l.rfind(' '); if (sp != std::string::npos) l = l.substr(0, sp + 1) + any(odd); }
        }
      }
    } else for (int k = rand() % 40 + 1; k--;) l += (char)rand();
    for (char& c : l) if (c == '\n' || c == '\r') c = ' ';
    if (l.empty() || leaveOut(l)) continue;
    asked++;
    off = false;
    usbOut.clear();
    send(l + "\n");
    const auto a = answers();
    off = false;
    if (getenv("SHOW")) printf("%s  =>  %s\n", printable(l).c_str(), a.empty() ? "" : printable(a[0]).c_str());
    const bool fine = a.size() == 1 && (a[0][0] == '>' || a[0][0] == '#') && !has(a[0], "SECRET") && !has(a[0], "U0VDUkVU");
    kinds[a.empty() ? "" : has(a[0], "{\"error\"") ? "refused" : a[0][0] == '#' ? "data" : "answered"]++;
    if (!fine) {
      wrong++;
      printf("FAIL  %s\n", printable(l).c_str());
      for (auto& s : a) printf("     %s\n", printable(s).c_str());
      if (a.empty()) puts("     no answer");
    }
    if (settings.brightness < 1 || settings.brightness > 16 || settings.volume > 10 || settings.sleepMin > 60 || settings.tz.length() > 64) { wrong++; printf("FAIL  a setting out of range after %s\n", printable(l).c_str()); settings = Settings(); }
    if (rand() % 12 == 0) pass(rand() % 300);
    if (disk.size() > 60 || LittleFS.used > LittleFS.total - 300000) { for (auto f = disk.begin(); f != disk.end();) f = f->first == "/smart.json" || f->first == "/apps/fuzz.lua" ? std::next(f) : disk.erase(f); LittleFS.used = 412 * 1024; }
    if (Wire.onWrite) Wire.onWrite = nullptr;
  }
  bad += wrong;
  check(!wrong, std::to_string(asked) + " broken lines, one answer each: " + std::to_string(kinds["answered"]) + " answered, " + std::to_string(kinds["data"]) + " with data, " + std::to_string(kinds["refused"]) + " refused");
  drop("/smart.json");
}

int main() {
  char here;
  stackEnd = &here - 300000;  // a PC needs more of it for the same work
  setenv("TZ", "UTC0", 1);
  setvbuf(stdout, nullptr, _IOLBF, 0);
  canvas.setColorDepth(16);
  canvas.createSprite(SCREEN_W, SCREEN_H);
  apps = {todayApp(), roomApp(), batteryApp(), clockApp(), settingsApp(), lightApp(), soundApp(), gameApp(), &claude};
  scripts::begin();
  home::enter();
  plainTests();
  setTests();
  timeTests();
  fileTests();
  scriptTests();
  shotTests();
  lineTests();
  updateTests();
  restoreTests();
  const char *n = getenv("TRIES"), *seed = getenv("SEED");
  srand(seed ? atoi(seed) : 1);
  randomTests(n ? atoi(n) : 100000);
  puts(bad ? "SOMETHING IS WRONG" : "all good");
  return bad != 0;
}
