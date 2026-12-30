// Months in the life of a T-Embed in a few seconds: the Room, Battery and Clock apps of the firmware (toolkit/src) in a made-up world that
// is known for every minute. It runs, sleeps, looks at its sensors asleep, loses its power at any moment, has a full storage or a broken
// file, and somebody sets its clock, wrong ones too. Now and then all it says about the past is compared with what really was.
// Every start is a process of its own (fork), so nothing survives that would not survive on the device. tools/soak.sh builds and starts it.
// "./soak <seed> [days]" is one life. The same seed is the same life. LOG=1 tells what happens in it.
#include <WiFi.h>
#include <driver/i2s.h>
#include <esp_sleep.h>
#include <limits.h>
#include <malloc.h>
#include <stdarg.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <map>
#include "../toolkit/src/apps.h"
#include "../toolkit/src/core_internal.h"
#include "../toolkit/src/extender.h"
#include "../toolkit/src/guest.h"
#include "../toolkit/src/room_core.h"

using room::CHANNELS;
constexpr int64_t START = 1791979200;  // October 14, 2026: 165 days later both changes of the clocks were there
constexpr int SENSORS = 4;             // an SHT41, an LPS22, an SCD41 and a BH1750
enum Boot : int { POWER, RESTART, CRASH, BUTTON, TIMER };
struct AlarmIs { int h, m, days; bool on; };  // as in app_clock.cpp

// ================================================================ all that outlives a start: the world, the device's memory, and what must be true
struct Shared {
  uint64_t rng;
  double t, end;             // seconds since START, really
  double drift;              // how much faster the clock that goes on in sleep is, 0.001 = 0.1 %
  Boot kind;
  // the device
  double rtc, wall;          // its two clocks. wall: small while nobody set it
  uint8_t noinit[8192], data[8192];
  int diskSize;
  char disk[400000];
  long space;
  uint32_t wakeAt, peekS;    // as in core.cpp
  double pressAt, cutAt;     // asleep: when somebody presses the button, when the power goes. Really
  int tz;
  bool plugged[SENSORS];
  double plugAt[SENSORS];    // when that changed
  bool asleepOn;
  uint64_t rng2;             // for what came later, so that the lives before stay the same
  bool listens;              // the option in Room
  double listensAt;          // since then, or not any more
  // what must be true
  int pending;               // so many times the power was gone and the clock is not set since. -1: nobody can know when the older ones were
  double tSave, eSave;       // of the last value from before that, and how wrong the clock was then
  double unknown;            // before that nobody knows the time of anything
  struct File { bool there, epoch; double t, err; int pending; double tSave, eSave, unknown, boot; } file;  // the same, as /room.bin has it
  double boot;               // since when the history goes on without a gap that it does not know
  struct Cut { double save, boot, tol; int gaps; } cut[400];  // tol: how wrong the clock was. gaps: so many steps on top, as each gap is a whole number of them
  int cuts;
  struct Fog { double from, to; } fog[400];  // measured between two power cuts without the time: could be from any time in there
  int fogs;
  AlarmIs alarm[8];
  int alarms;
  double due, snooze;        // on the clock of the device, 0 = none
  bool timerOn, watchOn;
  double timerLeft, timerSet, watchS;
  int checks, starts, peeks, powerCuts, tornWrites, rings, timers, saves;
  int bad;
  // the long record of the battery
  double battSave;           // when its file was written last
  int battSaves;
  double shaky;              // the clock jumped: until then a day may count for another one
  double napAt; int napPercent; bool napCable;  // it fell asleep then
  struct Nap { double from, to, mah; bool sure; } nap[3000];
  int naps;
  double midnight[5][1000];  // worked out once
};
static Shared* S;
static float* world[CHANNELS];     // for every minute
static float *most[CHANNELS], *least[CHANNELS];  // within a quarter of an hour of it
static uint8_t* seen[CHANNELS];    // 0: not measured, 1: measured and has to be remembered, 2: may be
static int32_t* wrong;             // the device's clock minus the real one in that minute, INT32_MIN: not set
static uint8_t* zone;              // the time zones that this minute was put into a day with, one bit for each
static uint8_t* charge;            // percent
static bool* cable;
static uint8_t* felt;              // the battery app was awake in that minute. 1: that has to be in the record, 2: it may be
struct Plug { int in, out, full; };  // minutes. full: the first one at 100 %, or -1
static std::vector<Plug> plugs;    // each time it was charged, really
static int minutes;
static const char* const NAME[] = {"temp", "humidity", "pressure", "co2", "light", "inside", "loud"};
static const char* const ZONES[] = {"MST7MDT,M3.2.0,M11.1.0", "CET-1CEST,M3.5.0,M10.5.0/3", "AEST-10AEDT,M10.1.0,M4.1.0/3", "IST-5:30", "EST5EDT,M3.2.0,M11.1.0"};
static bool hard = false;           // seeds from 101 on: a battery as people really use it, and its record is hit too. The others stay the lives they were
static bool loud = false;
static uint32_t ms = 0, bornMs = 0;

static uint64_t raw() { uint64_t& x = S->rng; x ^= x << 13, x ^= x >> 7, x ^= x << 17; return x; }
static double rnd() { return (raw() >> 11) / 9007199254740992.0; }
static double rnd(double a, double b) { return a + (b - a) * rnd(); }
static int pick(int n) { return raw() % n; }
static bool odds(double p) { return rnd() < p; }
static std::string when(double t) { char b[40]; const time_t s = START + (int64_t)t; struct tm m; gmtime_r(&s, &m); strftime(b, sizeof b, "%b %d %H:%M:%S", &m); return b; }
static void say(const char* f, ...) {
  if (!loud) return;
  va_list a;
  va_start(a, f);
  printf("     %s UTC  ", when(S->t).c_str());
  vprintf(f, a);
  puts("");
  va_end(a);
}
static void fail(const char* f, ...) {
  va_list a;
  va_start(a, f);
  if (S->bad++ < 8) { printf("FAIL %s UTC, day %.2f: ", when(S->t).c_str(), S->t / 86400); vprintf(f, a); puts(""); fflush(stdout); }
  va_end(a);
}

// ================================================================ the rest of the device, pretended
extern "C" time_t time(time_t* t) noexcept { const time_t v = (time_t)floor(S->wall); if (t) *t = v; return v; }
uint32_t millis() { return ms; }
static void pass(double s) { S->t += s, S->wall += s, S->rtc += s * (1 + S->drift); if (S->watchOn) S->watchS += s; if (S->timerOn) S->timerLeft -= s; }
void delay(int n) { ms += n; pass(n / 1000.0); }
uint64_t esp_clk_rtc_time() { return S->rtc * 1e6; }
int esp_sleep_get_wakeup_cause() { return S->kind == TIMER ? ESP_SLEEP_WAKEUP_TIMER : S->kind == BUTTON ? 3 : 0; }
// mktime as the C library of the device does it (newlib): an hour that is there twice is the second one, one that is not there is an hour later
extern "C" time_t mktime(struct tm* m) noexcept {
  struct tm c = *m;
  const time_t as = timegm(&c);
  static long off[2];  // standard time, summer time
  static std::string of;
  if (of != getenv("TZ")) off[0] = LONG_MAX, off[1] = LONG_MIN, of = getenv("TZ");
  if (off[0] == LONG_MAX) for (int k = 0; k < 24; k++) { const time_t t = as + (k - 12) * 86400LL * 20; struct tm l; localtime_r(&t, &l); (l.tm_isdst ? off[1] : off[0]) = l.tm_gmtoff; }
  if (off[1] == LONG_MIN) off[1] = off[0];
  struct tm a, b;
  const time_t summer = as - off[1], winter = as - off[0];
  localtime_r(&summer, &a), localtime_r(&winter, &b);
  const bool isSummer = a.tm_isdst && a.tm_gmtoff == off[1], isWinter = !b.tm_isdst;
  const time_t t = isSummer && !isWinter ? summer : winter;
  c.tm_isdst = isSummer && !isWinter ? 1 : isSummer ? -1 : 0;
  *m = c;
  return t;
}

static std::map<std::string, std::string> disk;
static double told = -1;  // when the timer or the stopwatch was last told something
static int tearAt = -1;  // the power goes at this piece of writing from now on
static void powerGone();
static void savedRoom();
static void unsaved();
[[noreturn]] static void over(Boot next);
static bool tears(const std::string& p) { return tearAt >= 0 && (p == "/room.tmp" || p == "/year.tmp" || (hard && p == "/battery.tmp")) && !tearAt--; }
Files LittleFS;
bool Files::begin(bool, const char*, int, const char*) { return true; }
void fs::File::State::flush() {
  if (waiting.empty()) return;
  auto& f = disk[path];
  if (tears(path)) { f.append(waiting, 0, pick(waiting.size() + 1)); S->tornWrites++; powerGone(); }
  f.append(waiting, 0, S->space > (long)f.size() ? S->space - f.size() : 0);
  waiting.clear();
}
fs::File::State::~State() { flush(); }
size_t fs::File::size() const { return disk[s->path].size() + s->waiting.size(); }
size_t fs::File::read(uint8_t* b, size_t n) { auto& f = disk[s->path]; n = std::min(n, f.size() - s->at); memcpy(b, f.data() + s->at, n); s->at += n; return n; }
size_t fs::File::write(const uint8_t* b, size_t n) { s->waiting.append((const char*)b, n); if (s->waiting.size() > 4096) s->flush(); return n; }
void fs::File::close() { s->flush(); s->good = false; }
fs::File fs::File::openNextFile() { return File(); }
bool Files::exists(const char* p) { return disk.count(p); }
fs::File Files::open(const char* p, const char* mode) { fs::File f; f.s->path = p; f.s->good = *mode == 'w' || disk.count(p); if (*mode == 'w') disk[p] = ""; return f; }
bool Files::remove(const char* p) { return disk.erase(p); }
bool Files::rename(const char* a, const char* b) {
  if (tears(a)) { S->tornWrites++; powerGone(); }
  disk[b] = disk[a];
  disk.erase(a);
  S->saves++;
  if (!strcmp(b, "/room.bin")) savedRoom();
  if (!strcmp(b, "/battery.bin")) S->battSave = S->t, S->battSaves++;
  if (hard && !strcmp(b, "/battery.bin") && S->t - told > 2 && odds(0.05)) { say("it crashes in the middle of that"); unsaved(); pass(3); over(CRASH); }  // the memory still has what is in the file now
  if (tears(a)) { S->tornWrites++; powerGone(); }
  return true;
}

SPIClass SPI;
TwoWire Wire;
Settings settings;
Power power;
TFT_eSPI tft;
TFT_eSprite canvas(&tft);
Chip ESP;
Wlan WiFi;
std::vector<App*> apps;
static App* current = nullptr;
static App* wanted = nullptr;
static bool wentHome = false;
static std::string answer;
static int alarmRang = 0, timerRang = 0;
App* findApp(const String& id) { for (App* a : apps) if (id == a->id) return a; return nullptr; }
void openApp(const char* id) { wanted = findApp(id); }
void goHome() { wentHome = true; }
bool isOpen(const App* a) { return current == a; }
App* currentApp() { return current; }
void noteActivity() {}
bool screenDark() { return false; }
void saveSettings() {}
void setBacklight(uint8_t) {}
void Chip::restart() {}
void attachInterrupt(int, void (*)(), int) {}
void detachInterrupt(int) {}
int xTaskCreatePinnedToCore(void (*)(void*), const char*, int, void*, int, TaskHandle_t*, int) { return 0; }
namespace leds { void set(int, uint8_t, uint8_t, uint8_t) {} void fill(uint8_t, uint8_t, uint8_t) {} void hsv(int, uint16_t, uint8_t, uint8_t) {} void setLevel(uint8_t) {} void fill565(uint16_t, uint8_t) {} void show() {} void off() {} }
uint32_t untouchedMs() { return 60000; }
namespace sfx { void takeover(bool) {} bool taken() { return false; } void tick() {} void ok() {} void err() {} void stop() {} bool busy() { return false; } float gain() { return 0.5f; } void tone(float, int, float) {} }
namespace net {
bool timeValid() { return time(nullptr) > 1760000000; }
bool connect() { return false; }
bool connected() { return false; }
void off() {}
void syncTime() {}
bool fetch(const Request&, Answer, const void*) { return false; }
void cancel(const void*) {}
}
namespace cmd {
void reply(const JsonDocument& d) { answer.clear(); d.n->print(answer); }
void event(const JsonDocument& d) {
  std::string e;
  d.n->print(e);
  alarmRang += e.find("\"ringing\":\"alarm\"") != std::string::npos;
  timerRang += e.find("\"ringing\":\"timer\"") != std::string::npos;
}
void error(const String& s) { answer = "error: " + s.s; }
void ok() { answer = "ok"; }
bool listening() { return true; }
bool byScript() { return false; }
}
namespace scripts { const std::vector<App*>& all() { static std::vector<App*> none; return none; } }
namespace guest { bool on() { return false; } int phones() { return 0; } }
namespace extender { bool on() { return false; } int count() { return 0; } }

// ---------------------------------------------------------------- the sensors
static float now(int c) { return world[c][std::min(minutes - 1, (int)(S->t / 60))]; }
static void wires() {
  static uint8_t reg[128];  // what was asked last
  Wire.onWrite = [](int a, const std::vector<uint8_t>& b) {
    static const int ADDR[] = {0x44, 0x5D, 0x62, 0x23};
    for (int i = 0; i < SENSORS; i++) if (a == ADDR[i]) { if (S->plugged[i] && !b.empty()) reg[a] = b[0]; return S->plugged[i]; }
    return false;
  };
  Wire.onRead = [](int a, int n) {
    std::vector<uint8_t> o;
    auto word = [&](float v) { const int x = lroundf(v); const uint8_t b[2] = {(uint8_t)(x >> 8), (uint8_t)x}; o.insert(o.end(), {b[0], b[1], room::crc8(b, 2)}); };
    if (a == 0x44 && S->plugged[0]) word((now(0) + 45) / 175 * 65535), word((now(1) + 6) / 125 * 65535);
    if (a == 0x5D && S->plugged[1]) {
      const int32_t p = now(2) * 4096, t = now(0) * 100;
      if (reg[a] == 0x0F) o = {0xB1};
      if (reg[a] == 0x27) o = {3};
      if (reg[a] == 0x28) o = {(uint8_t)p, (uint8_t)(p >> 8), (uint8_t)(p >> 16), (uint8_t)t, (uint8_t)(t >> 8)};
    }
    if (a == 0x62 && S->plugged[2]) { if (reg[a] == 0xE4) word(0x8006); else word(now(3)), word((now(0) + 45) / 175 * 65535), word(now(1) / 100 * 65535); }
    if (a == 0x23 && S->plugged[3]) { const int x = lroundf(now(4) * 1.2f); o = {(uint8_t)(x >> 8), (uint8_t)x}; }
    return o;
  };
}
static bool measures(int c, double since, bool peek = false) {  // is a sensor for that plugged in, for so many seconds. The one for CO2 is too slow for a look
  static const uint8_t WHO[] = {0b0111, 0b0101, 0b0010, 0b0100, 0b1000};
  if (c == room::INSIDE) return true;
  if (c == room::LOUD) return !peek && S->listens && S->t - S->listensAt >= since;  // asleep it does not listen
  for (int i = 0; i < SENSORS; i++) if (WHO[c] >> i & 1 && S->plugged[i] && S->t - S->plugAt[i] >= since && !(peek && i == 2)) return true;
  return false;
}
static bool lately(int c) {  // pulled out just now: the last reading counts a little longer
  static const uint8_t WHO[] = {0b0111, 0b0101, 0b0010, 0b0100, 0b1000};
  if (c == room::INSIDE) return true;
  if (c == room::LOUD) return S->listens || S->t - S->listensAt < 90;
  for (int i = 0; i < SENSORS; i++) if (WHO[c] >> i & 1 && (S->plugged[i] || S->t - S->plugAt[i] < 90)) return true;
  return false;
}
// The microphone: a tone as loud as the world is. It gives few samples at once, as months of them take long
static bool micOn = false;
static uint32_t micRead = 0;
int i2s_driver_install(int, const i2s_config_t*, int, void*) { if (micOn) fail("the microphone is started twice"); micOn = true, micRead = 0; return ESP_OK; }
int i2s_driver_uninstall(int) { if (!micOn) fail("the microphone is stopped twice"); micOn = false; return ESP_OK; }
int i2s_read(int, void* to, size_t n, size_t* got, int) {
  static float wave[16];
  if (!wave[1]) for (int i = 0; i < 16; i++) wave[i] = sinf(i * PI / 8);
  if (!micOn) fail("the microphone is read while it is off");
  static uint32_t at = 0;
  if (at != ms) at = ms, micRead = 0;
  const float a = powf(10, (now(room::LOUD) - 10) / 20) / 4 * sqrtf(2);
  const uint32_t k = std::min<uint32_t>(n / 2, 800 - micRead);
  static float left = 0;  // what the rounding took goes into the next one, or a quiet tone of five steps would be 0.6 dB too loud
  for (uint32_t i = 0; i < k; i++) { const float x = a * wave[(micRead + i) % 16] + left; const int16_t r = lroundf(x); left = x - r; ((int16_t*)to)[i] = 300 + r; }
  micRead += k, *got = k * 2;
  return ESP_OK;
}
static int fullAt(int m) { return 1290 - m * 45 / 144000 + (m / 1440 / 9 * 7) % 5 * 3; }  // it ages by half a mAh a day, and the chip is never sure
static void feelPower() {
  const int m = std::min(minutes - 1, (int)(S->t / 60));
  power.ok = true, power.percent = charge[m], power.usb = power.charging = cable[m], power.tempC = now(5);
  power.mv = 3240 + 10 * power.percent, power.full = power.usb && power.percent == 100, power.ma = power.usb ? 500 : -130, power.fullMah = fullAt(m), power.designMah = 1300, power.leftMah = 1236 * power.percent / 100;
}

// ================================================================ what must be true
static double offBy() { return S->wall - (START + S->t); }
static void unsaved();
static double far = 0;  // how wrong the clock was in the seconds since it was set
static void placed() {  // with the clock set the old values go where they belong, as well as that clock knows it
  far = std::max(far, fabs(offBy() - S->eSave));
  S->cut[S->cuts++] = {S->tSave, S->boot, far + 1, S->pending > 1 ? 2 * S->pending : 1};
  S->pending = 0;
}
static void savedRoom() { if (S->pending > 0 && net::timeValid()) placed(); S->file = {true, net::timeValid(), S->t, offBy(), S->pending, S->tSave, S->eSave, S->unknown, S->boot}; }
static void forget(double from, uint8_t to = 2) {  // what was measured since then may be gone
  for (int m = std::max(0, (int)(from / 60)); m < minutes && m <= S->t / 60; m++) for (int c = 0; c < CHANNELS; c++) if (seen[c][m]) seen[c][m] = to;
}
// Every second: which minutes are measured, and how wrong the clock is
static void mark(bool peek) {
  const int m = S->t / 60;
  if (m >= minutes) return;
  for (int c = 0; c < CHANNELS; c++) {
    if (seen[c][m] == 1) continue;
    if (peek ? measures(c, 0, true) : ms > 240000 && measures(c, 240)) seen[c][m] = 1;
    else if (!peek && (measures(c, 0) || lately(c))) seen[c][m] = 2;
  }
  if (!peek && felt[m] != 1) felt[m] = S->t < S->shaky || !net::timeValid() || S->space < 100000 ? 2 : 1;
  wrong[m] = net::timeValid() ? (int32_t)lround(offBy()) : INT32_MIN;
  zone[m] |= 1 << S->tz;
}
static void keep() {  // the storage and the memory that survives, for the next start
  extern char __start_rtcmem[], __stop_rtcmem[], __start_rtcdata[], __stop_rtcdata[];
  const size_t a = __stop_rtcmem - __start_rtcmem, b = __stop_rtcdata - __start_rtcdata;
  if (a > sizeof S->noinit || b > sizeof S->data) abort();
  memcpy(S->noinit, __start_rtcmem, a), memcpy(S->data, __start_rtcdata, b);
  std::string all;
  for (auto& f : disk) {
    const uint32_t n[2] = {(uint32_t)f.first.size(), (uint32_t)f.second.size()};
    all.append((const char*)n, 8), all += f.first, all += f.second;
  }
  if (all.size() > sizeof S->disk) { fail("the storage grows: %zu bytes", all.size()); all.clear(); }
  memcpy(S->disk, all.data(), S->diskSize = all.size());
}
static void unpackDisk() {
  for (int i = 0; i < S->diskSize;) {
    uint32_t n[2];
    memcpy(n, S->disk + i, 8);
    disk[std::string(S->disk + i + 8, n[0])] = std::string(S->disk + i + 8 + n[0], n[1]);
    i += 8 + n[0] + n[1];
  }
}
[[noreturn]] static void over(Boot next) {
  if (next == POWER) S->timerOn = S->watchOn = false, S->timerLeft = S->timerSet = 300, S->watchS = 0, S->snooze = 0;
  keep();
  S->kind = next;
  fflush(stdout);
  _exit(0);
}
// What the history knows after this start: only what is in the file, and when that was only as well as the file says
static void adopt() {
  const Shared::File& f = S->file;
  if (f.there && S->kind != POWER && f.boot == S->boot) { S->pending = f.pending, S->tSave = f.tSave, S->eSave = f.eSave, S->unknown = f.unknown; return; }
  if (!f.there) S->pending = 0, forget(0);
  else if (f.epoch) {
    if (f.pending > 0) S->fog[S->fogs++] = {f.tSave - 1800, S->t + 1800}, forget(f.tSave);
    if (f.pending < 0) forget(0), S->unknown = f.boot; else S->unknown = f.unknown;
    S->pending = 1, S->tSave = f.t, S->eSave = f.err;
    if (net::timeValid()) S->cut[S->cuts++] = {f.t, S->t, fabs(offBy() - f.err) + 1, 1}, S->pending = 0;
  } else if (f.pending > 0) S->pending = f.pending + 1, S->tSave = f.tSave, S->eSave = f.eSave, S->fog[S->fogs++] = {f.tSave - 1800, S->t + 1800}, S->unknown = f.unknown, forget(f.tSave);
  else S->pending = -1, S->unknown = S->t + 1800, forget(0);
  S->boot = S->t;
}
static void unsaved() {  // whatever is not in the file by now is lost
  if (!S->file.there) forget(0); else if (S->t - S->file.t > 6) forget(S->file.t);
}
static void doubt(double from) {  // what the battery did since then may be missing in its record
  for (int m = std::max(0, (int)(from / 60) - 1); m < minutes && m <= S->t / 60; m++) if (felt[m]) felt[m] = 2;
  for (int i = 0; i < S->naps; i++) if (S->nap[i].to > from - 60) S->nap[i].sure = false;
}
static void powerGone() {
  unsaved();
  doubt(S->battSave), S->napAt = 0;
  const double k = rnd(), off = k < 0.4 ? rnd(2, 3600) : k < 0.8 ? rnd(3600, 2 * 86400) : k < 0.95 ? rnd(2, 6) * 86400 : rnd(6, 12) * 86400;
  say("no power for %.1f hours", off / 3600);
  S->t += off, S->rtc = 0, S->wall = 0, S->due = 0, S->powerCuts++;
  over(POWER);
}

// ---------------------------------------------------------------- reading the answers
static bool json(const char*& p) {
  auto skip = [&] { while (*p == ' ') p++; };
  auto text = [&] { if (*p != '"') return false; for (p++; *p && *p != '"'; p++) { if ((uint8_t)*p < 32) return false; if (*p == '\\' && !*++p) return false; } return *p++ == '"'; };
  skip();
  if (*p == '{' || *p == '[') {
    const char close = *p == '{' ? '}' : ']';
    p++, skip();
    if (*p == close) { p++; return true; }
    for (;;) {
      if (close == '}') { skip(); if (!text()) return false; skip(); if (*p++ != ':') return false; }
      if (!json(p)) return false;
      skip();
      if (*p == close) { p++; return true; }
      if (*p++ != ',') return false;
    }
  }
  if (*p == '"') return text();
  for (const char* w : {"true", "false", "null"}) if (!strncmp(p, w, strlen(w))) { p += strlen(w); return true; }
  const char* from = p;
  if (*p == '-') p++;
  if (!isdigit(*p)) return false;
  while (isdigit(*p)) p++;
  if (*p == '.') { p++; if (!isdigit(*p)) return false; while (isdigit(*p)) p++; }
  if (*p == 'e') { p++; if (*p == '-' || *p == '+') p++; while (isdigit(*p)) p++; }
  return p > from;
}
static bool ask(App* a, const std::string& line) {  // true: there is an answer, and not an error
  const size_t sp = line.find(' ');
  answer.clear();
  if (!a->command(line.substr(0, sp), sp == std::string::npos ? String() : String(line.substr(sp + 1)))) { fail("%s does not know \"%s\"", a->id, line.c_str()); return false; }
  if (answer == "ok") return true;
  if (!answer.compare(0, 6, "error:")) return false;
  const char* p = answer.c_str();
  if (!json(p) || *p) fail("not JSON, after \"%s\": %s", line.c_str(), answer.substr(0, 200).c_str());
  return true;
}
static std::vector<double> list(const char* name) {
  std::vector<double> v;
  const size_t at = answer.find("\"" + std::string(name) + "\":[");
  if (at == std::string::npos) return v;
  for (const char* p = answer.c_str() + at + strlen(name) + 4; *p && *p != ']';) { v.push_back(*p == 'n' ? NAN : atof(p)); while (*p && *p != ',' && *p != ']') p++; if (*p == ',') p++; }
  return v;
}
static double number(const std::string& name, size_t from = 0) { const size_t at = answer.find("\"" + name + "\":", from); return at == std::string::npos ? NAN : atof(answer.c_str() + at + name.size() + 3); }

static const float NEAR[] = {0.12f, 0.6f, 0.08f, 4, 3, 0.12f, 0.35f};  // the rounding of the answer, of the sensor and what the smoothing is behind
struct Truth { float lo = INFINITY, hi = -INFINITY; int n = 0; };
static Truth truth(int c, double from, double to) {
  Truth r;
  for (int m = std::max(0, (int)floor(from / 60)); m <= to / 60 && m <= S->t / 60 && m < minutes; m++) if (seen[c][m]) {
    for (int k = std::max(0, m - 1); k <= m; k++) r.lo = std::min(r.lo, world[c][k]), r.hi = std::max(r.hi, world[c][k]);
    r.n++;
  }
  return r;
}
static bool foggy(double from, double to) { for (int i = 0; i < S->fogs; i++) if (to > S->fog[i].from && from < S->fog[i].to) return true; return false; }
// When a step of the history was, and how sure that can be. s: the counter then
static double toleranceAt(double from, double age, int step) {
  double tol = 150;  // it writes every five seconds, and the smoothing and the sensors are up to a minute behind
  for (int i = S->cuts - 1; i >= 0; i--) if (from - (i < S->cuts - 1 ? tol : 0) < S->cut[i].boot) tol += 60 + S->cut[i].tol + S->cut[i].gaps * step;
  return S->cuts && from < S->cut[S->cuts - 1].boot ? tol + age * fabs(S->drift) : tol;
}
static void checkHistory(int c, bool wide) {
  if (!ask(roomApp(), std::string("history ") + NAME[c] + (wide ? " 168" : " 24"))) return fail("no history: %s", answer.c_str());
  const auto v = list("values");
  const int step = wide ? 900 : 120, n = v.size();
  const int64_t slot = (int64_t)S->rtc / step;
  if (n != 168 * 4 * wide + 720 * !wide) return fail("a history with %d values", n);
  std::vector<bool> known(n + 6);
  const double unknown = S->pending > 0 ? S->boot + 2 * step : S->unknown;  // it says how long ago, and learns only with the clock how long it was off
  for (int a = 0; a < n; a++) {
    const double x = v[n - 1 - a];
    if (std::isnan(x)) continue;
    known[a] = true;
    const double from = S->t - (S->rtc - (slot - a) * (double)step) / (1 + S->drift), to = from + step, tol = toleranceAt(from, S->t - from, step);
    if (from - tol < unknown || foggy(from - tol, to + tol)) continue;
    const Truth w = truth(c, from - tol, to + tol);
    if (!w.n) fail("%s, %s history: %.2f claimed for %s, when nothing was measured (tolerance %.0f s)", NAME[c], wide ? "week" : "day", x, when(from).c_str(), tol);
    else if (x < w.lo - NEAR[c] * (c == room::LIGHT ? 1 + w.hi / 50 : 1) || x > w.hi + NEAR[c] * (c == room::LIGHT ? 1 + w.hi / 50 : 1)) fail("%s, %s history: %.2f claimed for %s, but it was %.2f to %.2f (tolerance %.0f s)", NAME[c], wide ? "week" : "day", x, when(from).c_str(), w.lo, w.hi, tol);
  }
  // Nothing may be missing either
  for (int m = std::max<int>(0, (S->t - n * step) / 60 + 2); m < (int)(S->t / 60) - 2; m++) {
    if (seen[c][m] != 1) continue;
    const double t = m * 60.0 + 30, tol = toleranceAt(t, S->t - t, step) + 2 * step;
    if (t - tol < unknown || foggy(t - tol, t + tol) || t - tol - 2 * step < S->t - n * (double)step) continue;
    const double age = (S->t - t) * (1 + S->drift) / step;
    bool there = false;
    for (int a = std::max(0.0, age - tol / step); a <= age + tol / step + 1 && a < n; a++) there |= known[a];
    if (!there) { fail("%s, %s history: what was measured at %s is missing", NAME[c], wide ? "week" : "day", when(t).c_str()); break; }
  }
}
static double midnight(int32_t day, int tz) {  // when a day began there, in seconds since START
  double* kept = day > START / 86400 - 10 && day < START / 86400 + 990 ? &S->midnight[tz][day - START / 86400 + 10] : nullptr;
  if (kept && *kept) return *kept;
  setenv("TZ", ZONES[tz], 1), tzset();
  struct tm m = {};
  int y, mo, d;
  room::dateOf(day, y, mo, d);
  m.tm_year = y - 1900, m.tm_mon = mo - 1, m.tm_mday = d, m.tm_isdst = -1;
  const double t = mktime(&m) - START;
  setenv("TZ", ZONES[S->tz], 1), tzset();
  if (kept) *kept = t;
  return t;
}
// The earliest and the latest a day may have begun, by all the clocks and time zones that the device had while it knew that day
static void bounds(int32_t day, double& early, double& late) {
  static std::map<int32_t, std::pair<double, double>> known;  // for all channels of one check
  static double knownAt = 0;
  if (knownAt != S->t) known.clear(), knownAt = S->t;
  auto old = known.find(day);
  if (old != known.end()) { early = old->second.first, late = old->second.second; return; }
  const double about = (day - START / 86400) * 86400.0;
  int lo = INT32_MAX, hi = INT32_MIN, zones = 0;
  for (int m = std::max(0, (int)(about / 60) - 2880); m < minutes && m <= S->t / 60 && m < about / 60 + 9 * 1440; m++) if (wrong[m] != INT32_MIN) lo = std::min(lo, wrong[m]), hi = std::max(hi, wrong[m]), zones |= zone[m];
  if (lo > hi) lo = hi = 0;
  zones |= 1 << S->tz, lo = std::min<double>(lo, offBy()), hi = std::max<double>(hi, offBy());
  early = INFINITY, late = -INFINITY;
  for (int z = 0; z < 5; z++) if (zones >> z & 1) early = std::min(early, midnight(day, z)), late = std::max(late, midnight(day, z));
  early -= hi, late -= lo;
  known[day] = {early, late};
}
static void checkYear(int c) {
  if (S->pending > 0 || !net::timeValid() || wrong[(int)(S->t / 60) - 1] == INT32_MIN) return;
  if (!ask(roomApp(), std::string("year ") + NAME[c])) return fail("no year: %s", answer.c_str());
  int y, mo, d;
  const size_t at = answer.find("\"lastDay\":\"");
  if (at == std::string::npos || sscanf(answer.c_str() + at + 11, "%d-%d-%d", &y, &mo, &d) != 3) return fail("a year without a day");
  const int32_t last = room::dayNumber(y, mo, d);
  const auto lo = list("low"), hi = list("high"), mid = list("mean");
  const int n = lo.size();
  if (n > 366 || hi.size() != n || mid.size() != n) return fail("a year with %d, %zu and %zu days", n, hi.size(), mid.size());
  const double unsure = 900 + 60 + fabs(S->drift) * 7 * 86400;
  for (int k = 0; k < 366; k++) {
    const int32_t day = last - k;
    double from, latest, end, endLatest;
    if ((day - START / 86400) * 86400.0 < -86400) break;
    bounds(day, from, latest), bounds(day + 1, end, endLatest);
    double tol = unsure;
    for (int i = 0; i < S->cuts; i++) if (S->cut[i].save < end + 86400 * 8 && S->cut[i].boot > from - 86400 * 2) tol += S->cut[i].tol + S->cut[i].gaps * 900;
    if (foggy(from - tol, endLatest + tol)) continue;
    const bool there = k < n && !std::isnan(lo[n - 1 - k]);
    if (there) {
      const double l = lo[n - 1 - k], h = hi[n - 1 - k], m = mid[n - 1 - k], near = NEAR[c] * (c == room::LIGHT ? 1 + h / 50 : 1);
      const Truth w = truth(c, from - tol, endLatest + tol);
      if (!w.n) { fail("%s, year: %.2f to %.2f for %d days ago, when nothing was measured", NAME[c], l, h, k); continue; }
      if (l < w.lo - near || h > w.hi + near || m < l - near || m > h + near) fail("%s, year: %.2f to %.2f, mean %.2f for %d days ago, but it was %.2f to %.2f (tolerance %.0f s)", NAME[c], l, h, m, k, w.lo, w.hi, tol);
    }
    // What certainly belongs to that day has to be in it. A value is the mean of a quarter of an hour, so its neighbors calm the extremes
    float low = INFINITY, high = -INFINITY;
    int sure = 0, atLow = 0, atHigh = 0;
    for (int q = std::max(0, (int)((latest + tol) / 60) + 1); q < (end - tol) / 60 && q < S->t / 60 - 12; q++) {
      if (seen[c][q] != 1 || wrong[q] == INT32_MIN) continue;
      const float a = most[c][q], b = least[c][q];
      if (a < low) low = a, atLow = q;
      if (b > high) high = b, atHigh = q;
      sure++;
    }
    if (!sure) continue;
    if (!there) { fail("%s, year: the day %d days ago is missing, with %d minutes measured, like %s", NAME[c], k, sure, when(atLow * 60.0).c_str()); continue; }
    const double l = lo[n - 1 - k], h = hi[n - 1 - k], near = NEAR[c] * (c == room::LIGHT ? 1 + h / 50 : 1);
    if (l > low + near) fail("%s, year: the lowest %d days ago is %.2f, but %s it was %.2f", NAME[c], k, l, when(atLow * 60.0).c_str(), low);
    if (h < high - near) fail("%s, year: the highest %d days ago is %.2f, but %s it was %.2f", NAME[c], k, h, when(atHigh * 60.0).c_str(), high);
  }
}
static void checkDays(int c) {
  if (S->pending > 0 || !net::timeValid() || S->unknown > S->t - 8 * 86400) return;
  if (!ask(roomApp(), std::string("days ") + NAME[c])) return fail("no days");
  const time_t t = time(nullptr);
  struct tm m;
  localtime_r(&t, &m);
  const int32_t today = room::dayNumber(m.tm_year + 1900, m.tm_mon + 1, m.tm_mday);
  size_t at = 0;
  for (int k = 0; k < 7; k++) {
    at = answer.find("\"daysAgo\":" + std::to_string(k), at + 1);
    if (at == std::string::npos) return fail("days without day %d", k);
    const std::string part = answer.substr(at, answer.find('}', at) - at);
    if (part.find("\"low\":") == std::string::npos) continue;
    const double l = atof(part.c_str() + part.find("\"low\":") + 6), h = atof(part.c_str() + part.find("\"high\":") + 7);
    const double err = offBy(), from = midnight(today - k, S->tz) - err, to = midnight(today - k + 1, S->tz) - err, near = NEAR[c] * (c == room::LIGHT ? 1 + h / 50 : 1);
    double tol = 960 + fabs(S->drift) * (S->t - from);
    for (int i = 0; i < S->cuts; i++) if (from < S->cut[i].boot) tol += S->cut[i].tol + S->cut[i].gaps * 900;
    if (foggy(from - tol, to + tol)) continue;
    const Truth w = truth(c, from - tol, to + tol);
    if (!w.n || l < w.lo - near || h > w.hi + near) fail("%s, days: %.2f to %.2f for %d days ago, but it was %.2f to %.2f", NAME[c], l, h, k, w.lo, w.hi);
  }
}
static void checkBattery() {
  if (!ask(batteryApp(), "history 24")) return fail("no battery history");
  const auto v = list("percent");
  const int64_t slot = (int64_t)S->rtc / 240;
  if (v.size() != 360) return fail("%zu values of the battery", v.size());
  for (int a = 0; a < 360; a++) if (!std::isnan(v[359 - a])) {
    const double from = S->t - (S->rtc - (slot - a) * 240.0) / (1 + S->drift);
    int lo = 100, hi = 0;
    for (int m = std::max<int>(0, from / 60 - 2); m <= from / 60 + 6 && m <= S->t / 60; m++) lo = std::min<int>(lo, charge[m]), hi = std::max<int>(hi, charge[m]);
    if (v[359 - a] < lo || v[359 - a] > hi) fail("battery at %s: %.0f %%, but it was %d to %d", when(from).c_str(), v[359 - a], lo, hi);
  }
  ask(batteryApp(), "status"), ask(batteryApp(), "apps");
}
// The long record: every day of it, and the last charges
static void checkBatteryDays() {
  if (!net::timeValid() || !ask(batteryApp(), "days")) return;
  int y, mo, d;
  const size_t at = answer.find("\"lastDay\":\"");
  if (at == std::string::npos || sscanf(answer.c_str() + at + 11, "%d-%d-%d", &y, &mo, &d) != 3) return fail("days of the battery without a day");
  const int32_t last = room::dayNumber(y, mo, d);
  static const char* const COL[] = {"fullMah", "low", "high", "warmC", "cableMinutes", "fullMinutes", "usedMah"};
  std::vector<double> v[7];
  for (int i = 0; i < 7; i++) v[i] = list(COL[i]);
  const int n = v[0].size();
  for (auto& x : v) if (x.size() != n || n > 366) return fail("%zu and %d days of the battery", x.size(), n);
  if (const char* lost = strstr(answer.c_str(), "It lost about ")) {
    double percent = atof(lost + 14), time = atof(strstr(lost, " in ") + 4) * (strstr(lost, " months") ? 30.4 : 1);
    if (fabs(percent - time * 0.45 / 13) > 2) fail("it ages wrongly: %s", std::string(lost, 60).c_str());
  }
  for (int k = 0; k < 366; k++) {
    double from, latest, end, endLatest;
    if ((last - k - START / 86400) * 86400.0 < -86400) break;
    bounds(last - k, from, latest), bounds(last - k + 1, end, endLatest);
    const double tol = 120;
    struct { int lo = 101, hi = -1, n = 0, cable = 0, full = 0, nearly = 0, free = 0, whole = 0; double warm = -99, used = 0; int least = 9999, most = 0; } may, must;
    auto sum = [&](auto& w, double a, double b, bool sure) {
      for (int m = std::max(0, (int)(a / 60)); m < b / 60 && m <= S->t / 60 && m < minutes; m++) {
        if (!felt[m] || (sure && felt[m] != 1)) continue;
        w.n++, w.lo = std::min<int>(w.lo, charge[m]), w.hi = std::max<int>(w.hi, charge[m]), w.warm = std::max<double>(w.warm, world[room::INSIDE][m]);
        if (cable[m]) w.cable++, w.full += charge[m] == 100, w.nearly += charge[m] >= 95; else w.free++, w.whole += m && m + 1 < minutes && felt[m - 1] && felt[m + 1];  // whole: not one of those that it was awake for ten seconds of
        w.least = std::min(w.least, fullAt(m)), w.most = std::max(w.most, fullAt(m));
      }
      w.used = (sure ? w.whole : w.free) * 130 / 60.0;
      for (int i = 0; i < S->naps; i++) if (S->nap[i].sure || !sure) w.used += S->nap[i].mah * std::max(0.0, std::min(b, S->nap[i].to) - std::max(a, S->nap[i].from)) / (S->nap[i].to - S->nap[i].from);
    };
    sum(may, from - tol, endLatest + tol, false);
    sum(must, latest + tol, std::min(end - tol, S->battSave < S->t - 2 * 86400 ? S->battSave : S->t - 60), true);
    auto x = [&](int c) { return k < n ? v[c][n - 1 - k] : NAN; };
    if (!std::isnan(x(1))) {
      if (!may.n) { fail("battery, %d days ago: %.0f to %.0f %%, when it was not on at all", k, x(1), x(2)); continue; }
      if (x(1) < may.lo || x(2) > may.hi || x(3) > lround(may.warm) + 1) fail("battery, %d days ago: %.0f to %.0f %%, %.0f C, but it was %d to %d and %.1f C", k, x(1), x(2), x(3), may.lo, may.hi, may.warm);
      if (x(4) > may.cable + 3 + may.cable * 0.02 || x(5) > may.nearly + 3 + may.nearly * 0.02) fail("battery, %d days ago: %.0f minutes on the cable, %.0f of them full, but it was %d and %d", k, x(4), x(5), may.cable, may.nearly);
      if (x(0) < may.least || x(0) > may.most) fail("battery, %d days ago: holds %.0f mAh, but the chip said %d to %d", k, x(0), may.least, may.most);
    }
    if (!std::isnan(x(6)) && x(6) > may.used * 1.02 + 10) fail("battery, %d days ago: %.0f mAh used, but it was at most %.0f", k, x(6), may.used);
    if (must.n < 2) continue;
    if (std::isnan(x(1))) { fail("battery: the day %d days ago is missing, with %d minutes awake", k, must.n); continue; }
    if (x(1) > must.lo + 1 || x(2) < must.hi - 1 || x(3) < lround(must.warm) - 1) fail("battery, %d days ago: only %.0f to %.0f %%, %.0f C, but it was %d to %d and %.1f C", k, x(1), x(2), x(3), must.lo, must.hi, must.warm);
    if (x(4) < must.cable * 0.98 - 4 || x(5) < must.full * 0.98 - 4) fail("battery, %d days ago: only %.0f minutes on the cable, %.0f of them full, but it was %d and %d", k, x(4), x(5), must.cable, must.full);
    if (x(6) < must.used * 0.98 - 10) fail("battery, %d days ago: only %.0f mAh used, but it was %.0f", k, x(6), must.used);
  }
}
static void checkCharges() {
  if (!ask(batteryApp(), "charges")) return fail("no charges: %s", answer.c_str());
  static std::vector<bool> taken;
  taken.assign(plugs.size(), false);
  double oldest = INFINITY;
  int n = 0;
  const size_t stop = answer.find("\"now\"");
  for (size_t at = answer.find("\"from\":"), was = 0; at != std::string::npos && at < stop; n++) {
    size_t a = answer.rfind('{', at), z = answer.find('}', at);
    const std::string one = answer.substr(a, z - a + 1);
    auto num = [&](const char* k) { const size_t i = one.find(std::string("\"") + k + "\":"); return i == std::string::npos ? NAN : atof(one.c_str() + i + strlen(k) + 3); };
    at = answer.find("\"from\":", z);
    const double in = num("start"), out = num("out"), from = num("from"), to = num("to"), minutes_ = num("minutes"), warm = num("warmC");
    if (to < from + 3 || to > 100) fail("a charge from %.0f to %.0f %%", from, to);
    if (std::isnan(in) && std::isnan(out)) continue;
    const bool asleep = one.find("\"asleep\":") != std::string::npos;  // then it can have been more than one
    // One of the real ones has to be this, with one of the clocks that it had then
    bool found = false;
    for (int i = 0; i < (int)plugs.size() && plugs[i].in * 60.0 < S->t && !found; i++) {
      const Plug& p = plugs[i];
      int lo = lround(offBy()), hi = lo;
      for (int m = p.in; m < minutes && m <= S->t / 60 && m < p.out + 4000; m++) if (wrong[m] != INT32_MIN) lo = std::min(lo, wrong[m]), hi = std::max(hi, wrong[m]);
      const double tol = 130 + fabs(S->drift) * 60 * (p.out - p.in + 1500), b = p.out * 60.0;
      if (taken[i] || (!std::isnan(out) && (out - START < b + lo - tol || out - START > b + hi + tol)) || (!std::isnan(in) && !(asleep && !std::isnan(out)) && (in - START < p.in * 60.0 + lo - tol || in - START > p.in * 60.0 + hi + tol))) continue;
      const int top = charge[std::max(0, p.out - 1)], began = charge[std::max(0, p.in - 1)];
      if (fabs(to - top) > 1 || (!asleep && from < began - 1)) continue;
      found = taken[i] = true;
      oldest = std::min(oldest, b);
      if (asleep) continue;
      double hot = -99;
      for (int m = p.in; m < p.out; m++) if (felt[m]) hot = std::max<double>(hot, world[room::INSIDE][m]);
      if (warm > hot + 1.1) fail("a charge that got %.0f C warm, but it was %.1f", warm, hot);
      if (std::isnan(minutes_)) continue;
      const double real = (p.full >= 0 ? p.full : p.out) - p.in;
      if (from > charge[p.in] + 1 || fabs(minutes_ - real) > 3 + real * 0.01) fail("a charge from %.0f %% in %.0f minutes, but it was from %d in %.0f", from, minutes_, began, real);
      if ((one.find("\"full\":true") != std::string::npos) != (p.full >= 0)) fail("a charge that was %sfull", p.full >= 0 ? "" : "never ");
    }
    if (!found) {
      fail("a charge that never was: %s", one.c_str());
      if (loud) for (const Plug& p : plugs) if (fabs(p.out * 60.0 - (out - START)) < 3 * 86400) say("really: %d to %d %%, %s to %s", charge[std::max(0, p.in - 1)], charge[p.out - 1], when(p.in * 60.0).c_str(), when(p.out * 60.0).c_str());
    }
  }
  if (n > 20) fail("%d charges", n);
  for (int i = 0; i < (int)plugs.size() && plugs[i].out * 60.0 < S->t - 400; i++) {  // and none that it saw is missing
    const Plug& p = plugs[i];
    if (taken[i] || p.in < 3 || charge[p.out - 1] < charge[p.in] + 5 || (n == 20 && p.out * 60.0 < oldest + 86400)) continue;
    bool saw = true;
    for (int m = p.in - 2; m <= p.out + 4 && saw; m++) saw = felt[m] == 1;
    if (saw) fail("the charge at %s is missing, from %d to %d %%", when(p.in * 60.0).c_str(), charge[p.in], charge[p.out - 1]);
  }
}
static void checkClock() {
  ask(clockApp(), "status");
  const size_t t = answer.find("\"timer\""), w = answer.find("\"stopwatch\"");
  if (S->timerOn && fabs(number("left", t) - std::max(0.0, S->timerLeft)) > 1.6) fail("the timer has %.0f s left, it should be %.1f", number("left", t), S->timerLeft);
  if (fabs(number("ms", w) / 1000 - S->watchS) > 0.6 + S->watchS * 2e-6) fail("the stopwatch says %.1f s, it should be %.1f", number("ms", w) / 1000, S->watchS);
  if (S->due && S->wall >= S->due) return;
  size_t at = answer.find("\"alarms\"");  // which ones are still on
  for (int i = 0; i < S->alarms && (at = answer.find("\"on\":", at + 1)) != std::string::npos; i++) if (answer.compare(at + 5, 4, S->alarm[i].on ? "true" : "fals")) fail("alarm %d is %s, but should not be", i + 1, S->alarm[i].on ? "off" : "on");
}
static void watch(const Input& in = Input(), double s = 1);
static void checkAll() {
  while ((int64_t)S->rtc % 120 < 7 || (int64_t)S->rtc % 900 < 7) watch();  // it writes every five seconds. Before that the newest step is not there yet
  S->checks++;
  for (int c = 0; c < CHANNELS; c++) checkHistory(c, false), checkHistory(c, true), checkYear(c), checkDays(c);
  checkBattery();
  checkBatteryDays();
  checkCharges();
  checkClock();
  for (const char* q : {"facts day", "facts week", "night", "now", "sensors"}) ask(roomApp(), q);
  for (auto& f : disk) if (f.first.find(".tmp") != std::string::npos && (f.first != "/year.tmp" || net::timeValid())) fail("%s is left over", f.first.c_str());
  if (disk.size() > 7) fail("%zu files", disk.size());
}

// ---------------------------------------------------------------- alarms
// The next time this alarm has to ring on the clock of the device: once for each date. An hour that is there twice counts the second time,
// one that is left out rings an hour later
static double nextRing(const AlarmIs& a, double wall) {
  if (!a.on) return 0;
  const time_t now = (time_t)floor(wall);
  for (int k = 0; k < 18; k++) {  // half days, as a day can have 23 hours
    time_t hit = 0, late = 0;
    int day = -1, want;
    const time_t noon = now + k * 43200LL;
    struct tm n;
    localtime_r(&noon, &n);
    want = n.tm_yday;
    if (a.days && !(a.days >> n.tm_wday & 1)) continue;
    for (time_t t = (now / 900 + k * 48 - 104) * 900; t < now + k * 43200LL + 26 * 3600; t += 900) {  // the zones differ by quarters of an hour
      struct tm m;
      localtime_r(&t, &m);
      if (m.tm_yday != want) continue;
      if (m.tm_hour == a.h && m.tm_min == a.m / 15 * 15) hit = t + a.m % 15 * 60;
      if (m.tm_hour == a.h + 1 && m.tm_min == a.m / 15 * 15) late = t + a.m % 15 * 60;
    }
    if (!hit) hit = late;
    if (hit > now) return hit;
  }
  return 0;
}
static void plan() {
  S->due = 0;
  if (!net::timeValid()) return;
  S->due = S->snooze > floor(S->wall) ? S->snooze : 0;
  for (int i = 0; i < S->alarms; i++) { const double t = nextRing(S->alarm[i], S->wall); if (t && (!S->due || t < S->due)) S->due = t; }
}
static void rang() {  // or it is too late for it
  if (S->due == S->snooze) S->snooze = 0;
  else for (int i = 0; i < S->alarms; i++) if (!S->alarm[i].days && nextRing(S->alarm[i], S->due - 1) == S->due) S->alarm[i].on = false;
}

// ================================================================ one start
static void go(App* a) { if (current) current->exit(); current = a; if (a) a->enter(); }
static bool ringing = false;
static void tick(const Input& in = Input(), double s = 1) {
  ms += lround(s * 1000);
  pass(s);
  feelPower();
  mark(false);
  alarmRang = timerRang = 0;
  for (App* a : apps) a->background();
  if (current) current->loop(in);
  if (wanted) { App* a = wanted; wanted = nullptr; if (a != current) go(a); }
  if (wentHome) { wentHome = false; go(nullptr); }
  if (S->pending > 0 && net::timeValid()) {  // the next note puts the old values where they belong
    static uint32_t since = 0;
    if (!since) since = ms, far = 0;
    far = std::max(far, fabs(offBy() - S->eSave));  // somebody may correct it in those seconds
    if (ms - since > 7000) since = 0, placed();
  }
}
static void answerAlarm() {
  ringing = true;
  S->rings++;
  Input press;
  const int how = pick(10), timers = S->timers;
  for (int i = pick(20); i > 0; i--) watch();
  if (how < 7 || S->timers != timers) press.click = true, watch(press);
  else if (how < 9 || S->timerOn) { press.turn = 1; watch(press); S->snooze = floor(S->wall) + 540; }
  else {  // slept through: it tries again
    for (answer.clear(); answer.find("\"ringing\":\"no\"") == std::string::npos; ask(clockApp(), "status")) watch();
    S->snooze = floor(S->wall) + 540;
  }
  ringing = false;
  plan();
  say("the alarm rang%s", how < 7 || S->timers != timers ? "" : ", again in nine minutes");
}
static void watch(const Input& in, double s) {  // a step, and whether everything rings when it has to
  static int lateBy = 0, timerLate = 0;
  tick(in, s);
  const bool alarm = alarmRang, timer = timerRang;
  if (alarmRang > 1 || timerRang > 1) fail("it rings twice at once");
  if (timer) {
    if (!S->timerOn || S->timerLeft > 1.5) fail("the timer rings with %.1f s left", S->timerLeft);
    S->timerOn = false, S->timerLeft = S->timerSet, S->timers++, timerLate = 0;
    say("the timer rang");
  } else if (S->timerOn && S->timerLeft < -1.5 && ++timerLate > 3) { fail("the timer did not ring, %.0f s ago", -S->timerLeft); S->timerOn = false; }
  if (S->due && net::timeValid() && S->wall >= S->due) {
    if (S->wall - S->due > 600 + 5) {
      if (alarm) fail("the alarm rings %.0f s late", S->wall - S->due);
      if (++lateBy > 2) { lateBy = 0; say("an alarm is over"); rang(); plan(); }
    } else if (alarm) { lateBy = 0; rang(); plan(); if (!ringing) answerAlarm(); }
    else if (++lateBy > 4) { lateBy = 0; fail("the alarm for %s of its clock did not ring", when(S->due - START).c_str()); rang(); plan(); }
  } else if (alarm) fail("an alarm rings too early, the next one is in %.0f s", S->due - S->wall);
  if (timer && !ringing) { ringing = true; Input press; press.click = true; watch(); watch(press); ringing = false; }
}
static uint32_t wakeS = 0;
void wakeWithin(uint32_t s) { wakeS = s; }
void closeApps() { if (current) current->exit(); current = nullptr; for (App* a : apps) a->sleeping(); }

[[noreturn]] static void down() {  // as in core.cpp, and what happens until it wakes
  const uint32_t c = S->rtc;
  uint32_t s = S->wakeAt ? std::max<int32_t>(1, S->wakeAt - c) : 0;
  if (S->peekS && (!s || S->peekS < s)) s = S->peekS;
  const double timer = s ? S->t + s / (1 + S->drift) : INFINITY, next = std::min({timer, S->pressAt, S->cutAt}), slept = next - S->t;
  if (S->watchOn) S->watchS += slept * (1 + S->drift);
  if (S->timerOn) S->timerLeft -= slept * (1 + S->drift);
  S->t = next, S->wall += slept * (1 + S->drift), S->rtc += slept * (1 + S->drift);
  if (next == S->cutAt) powerGone();
  over(next == timer ? TIMER : BUTTON);
}
[[noreturn]] static void sleep(double most, bool sure = false) {  // sure: nothing cuts it short
  closeApps();
  unsaved();
  const double c = floor(S->rtc);
  S->wakeAt = wakeS ? c + wakeS : 0;
  S->peekS = power.percent <= 5 && !power.usb ? 0 : roomPeekEvery();
  if (S->due > S->wall && net::timeValid() && (!wakeS || S->wall + wakeS > S->due + 1)) fail("asleep for %u s, but the alarm rings in %.0f s", wakeS, S->due - S->wall);
  if (S->timerOn && (!wakeS || wakeS > S->timerLeft + 2)) fail("asleep for %u s, but the timer rings in %.0f s", wakeS, S->timerLeft);
  S->napAt = S->t, S->napPercent = power.percent, S->napCable = power.usb;
  S->pressAt = S->t + most;
  S->cutAt = !sure && odds(0.12) ? S->t + rnd(0, most) : INFINITY;
  say("asleep%s, for %.1f hours at most", S->peekS ? " with looks at the sensors" : "", most / 3600);
  down();
}
void sleepNow(uint32_t) {  // the battery is empty
  if (alarmRang && S->due) S->rings++, rang(), plan();  // in the same moment
  if (timerRang) S->timerOn = false, S->timerLeft = S->timerSet;
  sleep(rnd(600, 86400));
}
void powerOff() {}
bool switchingOff() { return false; }

static void look() {  // a start only to look at the sensors, as peekBoot() in core.cpp
  S->peeks++;
  feelPower();
  const double t = S->t;
  roomPeek();
  mark(true);
  if (S->t - t > 5) fail("a look takes %.1f s", S->t - t);
  if (S->t - t > 1) { const double keepT = S->t; S->t = t; mark(true); S->t = keepT; }
  if (power.percent <= 5 && !power.usb) S->peekS = 0;
  down();
}
static void setClock(double err) {
  watch();
  if (net::timeValid() && fabs(err - offBy()) > 60) doubt(S->t - 26 * 3600), S->shaky = S->t + 26 * 3600;
  if (!net::timeValid()) say("the clock is set, %.0f s wrong", err); else say("the clock is corrected by %.0f s", err - offBy());
  S->wall = START + S->t + err;
  if (S->due && S->wall >= S->due) return;  // it is time for the alarm, or too late
  S->due = 0;
  watch();
  plan();
}
static void setZone(int z) { if (S->tz != z) doubt(S->t - 26 * 3600), S->shaky = S->t + 26 * 3600; S->tz = z; settings.tz = ZONES[z]; setenv("TZ", ZONES[z], 1); tzset(); }
static void useScreen() {
  go(findApp(std::vector<const char*>{"room", "room", "room", "battery", "clock"}[pick(5)]));
  App* a = current;
  if (a == roomApp() && odds(0.3)) ask(a, odds(0.5) ? "units c" : "units f");
  for (int p = 1; p <= 11 && current == a; p++) {
    if (a == roomApp()) ask(a, "page " + std::to_string(p));
    if (a == batteryApp() && p < (hard ? 8 : 5)) ask(a, "page " + std::to_string(p));
    for (int i = 0; i < 2; i++) watch(Input(), 0.3);
    if (current == a) { canvas.fillSprite(0); a->draw(canvas); }
  }
  if (current == a) go(nullptr);
}
static void addAlarm(int h, int m, int days, const char* word) {
  char b[40];
  snprintf(b, sizeof b, "alarm %02d:%02d %s", h, m, word);
  ask(clockApp(), b);
  S->alarm[S->alarms++] = {h, m, days, true};
  say("%s", b);
  plan();
}
static void removeAlarm(int i) {
  ask(clockApp(), "alarm remove " + std::to_string(i + 1));
  std::copy(S->alarm + i + 1, S->alarm + S->alarms, S->alarm + i), S->alarms--, S->snooze = 0;
  plan();
}
static void listenOrNot() {
  uint64_t& x = S->rng2;
  x ^= x << 13, x ^= x >> 7, x ^= x << 17;
  if (x % 100 >= (S->listens ? 25 : 10)) return;
  const long was = S->space;
  S->space = 1 << 20;  // or the option is another one after the next start
  S->listens = !S->listens, S->listensAt = S->t;
  ask(roomApp(), S->listens ? "listen on" : "listen off");
  S->space = was;
  say("it %s how loud it is", S->listens ? "listens" : "does not listen any more");
}
static void something() {
  listenOrNot();
  const int k = pick(100);
  const bool full = S->space < 100000;
  if (k < 14) { const int i = pick(SENSORS); S->plugged[i] = !S->plugged[i], S->plugAt[i] = S->t; say("sensor %d %s", i, S->plugged[i] ? "plugged in" : "pulled out"); }
  else if (k < 40) useScreen();
  else if (k < 52) {
    if (net::timeValid()) return;
    setClock(odds(0.7) ? 0 : odds(0.6) ? rnd(-900, 900) : rnd(-7, 7) * 3600);
    if (odds(0.2)) { go(roomApp()), go(nullptr); say("and the power goes at once"); powerGone(); }  // leaving the app saves
  }
  else if (k < 60) { if (net::timeValid()) { if (fabs(offBy()) > 1) setClock(0); else if (odds(0.3)) setClock(odds(0.6) ? rnd(-900, 900) : rnd(-7, 7) * 3600); } }
  else if (k < 62) { if (S->due && fabs(S->due - S->wall) < 3) return; setZone(pick(5)); S->due = 0; watch(), watch(); plan(); say("time zone %s", ZONES[S->tz]); }
  else if (k < 65) {
    bool once = false;
    for (int i = 0; i < S->alarms; i++) once |= S->alarm[i].on && !S->alarm[i].days;
    if (!full && !once) S->space = pick(16000), say("the storage is full"); else S->space = 1 << 20;
  } else if (k < 68) { S->asleepOn = !S->asleepOn; if (full) S->space = 1 << 20; ask(roomApp(), S->asleepOn ? "asleep on" : "asleep off"); say("it %s while it sleeps", S->asleepOn ? "measures" : "does not measure"); }
  else if (k < 78) {  // alarms
    if (full) return;
    if (S->alarms > 4 || (S->alarms && odds(0.3))) {
      removeAlarm(pick(S->alarms));
    } else {
      static const char* const DAYS[] = {"once", "daily", "weekdays", "weekends", "daily"};
      static const int BITS[] = {0, 127, 0b0111110, 0b1000001, 127};
      const int d = pick(5), h = odds(0.4) ? pick(4) : pick(24), m = pick(3) * 20 + S->alarms * 3;
      const double left = S->due - S->wall;
      if (left > 0 && left < 7200) for (const double due = S->due; S->due == due && S->due - floor(S->wall) > 1;) watch();  // in the last second before another one
      addAlarm(h, m, BITS[d], DAYS[d]);
    }
  } else if (k < 86) {  // timer and stopwatch
    told = S->t;
    if (odds(0.5)) { const int s = rnd(20, 5000); if (!S->timerOn) ask(clockApp(), "timer " + std::to_string(s)), say("timer %d", s), S->timerOn = true, S->timerLeft = S->timerSet = s; }
    else if (odds(0.3)) ask(clockApp(), "stopwatch reset"), S->watchOn = false, S->watchS = 0;
    else S->watchOn = !S->watchOn, ask(clockApp(), S->watchOn ? "stopwatch start" : "stopwatch stop");
  } else if (k < 87 && odds(0.15)) {
    say("the history is cleared");
    S->file.there = false, S->pending = 0, S->unknown = 0;  // first, as the power can go while it does that
    forget(0, 0);
    const int m = S->t / 60;
    for (int c = 0; c < CHANNELS; c++) for (int q = std::max(0, m - 1); q <= m; q++) seen[c][q] = 2;
    ask(roomApp(), "clear yes");
    S->file.t -= 10;  // there was nothing in it to keep
    for (int i = 0; i < 7; i++) watch();
  } else checkAll();
}
static void start() {
  ms = 0;
  S->starts++;
  extern char __start_rtcmem[], __stop_rtcmem[], __start_rtcdata[], __stop_rtcdata[];
  srand(raw());
  if (S->kind == POWER) {  // noise. As many draws as it always was, or the seeds would be other lives whenever an app keeps more in there
    uint8_t noise[1144];
    for (auto& b : noise) b = raw();
    for (char* p = __start_rtcmem; p < __stop_rtcmem; p++) *p = noise[(p - __start_rtcmem) % sizeof noise] + (p - __start_rtcmem) / sizeof noise;
  }
  else memcpy(__start_rtcmem, S->noinit, __stop_rtcmem - __start_rtcmem);
  if (S->kind >= BUTTON) memcpy(__start_rtcdata, S->data, __stop_rtcdata - __start_rtcdata);
  unpackDisk();
  wires();
  if (S->kind == TIMER && S->peekS && !(S->wakeAt && (int32_t)(S->wakeAt - (uint32_t)S->rtc) < 4)) look();
  static const char* const HOW[] = {"the power is back", "started again", "started again after a crash", "woken with the button", "woken by the timer"};
  say("%s", HOW[S->kind]);
  // A broken file, found at the start
  if (odds(0.02) && (disk.count("/room.bin") || disk.count("/year.bin"))) {
    std::string& f = disk[odds(0.5) && disk.count("/room.bin") ? "/room.bin" : disk.count("/year.bin") ? "/year.bin" : "/room.bin"];
    const bool isRoom = &f == &disk["/room.bin"];
    if (!disk["/year.bin"].size()) disk.erase("/year.bin");
    if (odds(0.5) && f.size()) f[pick(f.size())] ^= 1 << pick(8); else f.resize(pick(f.size() + 1) / 2);
    say("%s is broken", isRoom ? "/room.bin" : "/year.bin");
    forget(isRoom ? S->t - 8 * 86400 : 0);
    if (isRoom) S->file.there = false;
  }
  if (hard && odds(0.01) && disk.count("/battery.bin")) {
    std::string& f = disk["/battery.bin"];
    if (odds(0.5) && f.size()) f[pick(f.size())] ^= 1 << pick(8); else f.resize(pick(f.size() + 1) / 2);
    say("/battery.bin is broken");
    doubt(0);
  }
  if (S->file.there) for (int m = std::max(0.0, S->file.t / 60 - 8 * 1440); m <= S->file.t / 60; m++) zone[m] |= 1 << S->tz;  // before a gap it brings the year up to date from the file
  if (S->space < 100000) doubt(S->battSave);  // the memory for sleep keeps three days
  if (S->space < 100000) forget(std::min(S->t, S->file.t) - 8 * 86400);  // the year may not get into the file then
  if (const bool on = disk.count("/room.json") && disk["/room.json"].find("\"loud\":true") != std::string::npos; on != S->listens) S->listens = on, S->listensAt = S->t;  // the power went while it wrote that down
  adopt();
  setZone(S->tz);
  canvas.setColorDepth(16);
  canvas.createSprite(SCREEN_W, SCREEN_H);
  apps = {roomApp(), clockApp(), batteryApp()};
  pass(1.5), ms = 1500;  // the picture at the start
  feelPower();
  if (S->napAt && S->t - S->napAt > 118 && !power.usb && !S->napCable && power.percent < S->napPercent && S->naps < 3000) S->nap[S->naps++] = {S->napAt, S->t, (S->napPercent - power.percent) * 12.36 + 1, net::timeValid() && S->t > S->shaky && S->space > 100000};
  S->napAt = 0;
  if (S->kind == POWER || !S->due) plan();  // the next alarm outlives sleep and a restart
  const double k = rnd(), last = k < 0.35 ? rnd(5, 600) : k < 0.8 ? rnd(600, 3 * 3600) : k < 0.97 ? rnd(3, 14) * 3600 : rnd(1, 3) * 86400;
  const double until = S->t + last;
  double next = S->t + rnd(2, 1500);
  size_t heap = 0;
  while (S->t < until || (S->kind == TIMER && S->due && S->due - S->wall < 900 && S->due > S->wall)) {
    if (S->t > S->end) { checkAll(); over(RESTART); }
    if (tearAt >= 0 && ms % 60000 == 0) go(roomApp()), go(nullptr);  // coming and going saves
    watch();
    if (S->t < next) continue;
    next = S->t + (odds(0.3) ? rnd(1, 60) : rnd(60, 2400));
    something();
    if (S->timerOn && S->timerLeft < -600) S->timerOn = false, S->timerLeft = S->timerSet;
    if (odds(0.01)) tearAt = pick(16);
    if (current) continue;  // an open app may take some
    const size_t used = mallinfo2().uordblks;
    if (ms > 3600000 && !heap) heap = used;
    if (heap && used > heap + 120000) { fail("the memory grows: %zu bytes, %zu an hour after the start", used, heap); heap = used; }
  }
  if (odds(0.5)) checkAll();
  const double e = rnd();
  if (e < 0.06) { say("the power goes"); powerGone(); }
  if (e < 0.12 && told == S->t) watch();  // the clock keeps that twice a second, so a crash in the same moment may forget it
  if (e < 0.12) { unsaved(); pass(3); over(CRASH); }
  if (e < 0.2) { closeApps(); unsaved(); pass(3); over(RESTART); }
  for (int n = -1; n != S->rings;) n = S->rings, watch();  // not in the same moment as the alarm
  if (odds(0.02) && !S->timerOn) {  // away for two weeks, and it goes on measuring
    S->space = 1 << 20;
    while (S->alarms) removeAlarm(0);
    if (!S->asleepOn) S->asleepOn = true, ask(roomApp(), "asleep on");
    for (int i = 0; i < 3; i++) watch();
    sleep(rnd(9, 14) * 86400, true);
  }
  sleep(odds(0.03) ? rnd(7, 13) * 86400 : odds(0.5) ? rnd(30, 7200) : rnd(2, 20) * 3600);
}

// ================================================================ the world
// The battery: hours or days without the cable, then one or two hours with it, mostly until it is full, and often it stays in much longer.
// Now and then only for a minute, for data, or it is loose
static void batteryLife(int seed) {
  plugs.clear();
  uint64_t x = 1234567891234567ull ^ (uint64_t)seed * 7777777;
  auto r = [&] { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (x >> 11) / 9007199254740992.0; };
  for (int i = 0; i < 20; i++) r();
  double level = 70;
  for (int m = 0; m < minutes;) {
    const double low = std::max(1.0, std::min(level - 7, r() < 0.1 ? 1 : 8 + 50 * r())), per = (level - low) / (60 * (4 + 40 * r()));
    const int data = r() < 0.3 ? 60 + 400 * r() : 0;
    for (int k = 0; m < minutes && level > low; m++, k++) level -= per, charge[m] = std::max(1.0, level), cable[m] = data && k >= data && k < data + 2;
    const double to = r() < 0.7 ? 100 : level + 2 + (98 - level) * r(), gain = 0.5 + 0.8 * r();
    const int stay = to < 100 ? 0 : r() < 0.4 ? 600 * r() : 20 * r(), loose = r() < 0.3 ? 10 + 30 * r() : 0, from = m;
    plugs.push_back({m, 0, -1});
    for (int k = 0; m < minutes && (level < to || m - from < stay + (to - low) / gain); m++, k++) {
      level = std::min(to, level + gain), charge[m] = level, cable[m] = !(loose && k == loose);
      if (level >= 100 && plugs.back().full < 0) plugs.back().full = m;
    }
    plugs.back().out = m;
  }
}
static void make(int seed) {
  std::vector<double> knot;
  auto noise = [&](double hours, int salt) {  // soft hills between -1 and 1, one every so many hours
    std::vector<float> v(minutes);
    uint64_t x = 88172645463325252ull ^ (uint64_t)seed * 1000003 ^ (uint64_t)salt << 40;
    auto r = [&] { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (x >> 11) / 4503599627370496.0 - 1; };
    for (int i = 0; i < 20; i++) r();
    double a = r(), b = r();
    int cell = 0;
    for (int m = 0; m < minutes; m++) {
      const double p = m / (hours * 60);
      if ((int)p != cell) cell = p, a = b, b = r();
      v[m] = a + (b - a) * (1 - cos((p - cell) * PI)) / 2;
    }
    return v;
  };
  const auto a = noise(9, 1), b = noise(70, 2), c = noise(11, 3), d = noise(40, 4), e = noise(5, 5), f = noise(26, 6), g = noise(31, 7), h = noise(6, 8);
  for (int m = 0; m < minutes; m++) {
    const double hour = fmod(m / 60.0 + 17, 24);
    world[room::TEMP][m] = 19 + 4 * a[m] + 7 * b[m] + 1.5 * sin(hour / 12 * PI);
    world[room::HUMID][m] = 45 + 14 * c[m] + 14 * b[m];
    world[room::PRESS][m] = 985 + 22 * d[m];
    world[room::CO2][m] = 1100 + 600 * e[m];
    world[room::LIGHT][m] = hour > 7 && hour < 22.4 ? 420 + 350 * f[m] : 0;
    world[room::INSIDE][m] = world[room::TEMP][m] + 7 + 2 * c[m];
    world[room::LOUD][m] = 52 + 20 * h[m];
    charge[m] = std::max(1.0, std::min(100.0, 53.0 + 58 * g[m]));
    cable[m] = m && g[m] > g[m - 1];
    if (cable[m] && !cable[m - 1]) plugs.push_back({m, minutes, -1});
    if (cable[m] && charge[m] == 100 && plugs.back().full < 0) plugs.back().full = m;
    if (!cable[m] && m && cable[m - 1]) plugs.back().out = m;
  }
  if (hard) batteryLife(seed);
  for (int c = 0; c < CHANNELS; c++) for (int m = 0; m < minutes; m++) {
    const float *from = world[c] + std::max(0, m - 16), *to = world[c] + std::min(minutes, m + 17);
    most[c][m] = *std::max_element(from, to), least[c][m] = *std::min_element(from, to);
  }
}
int main(int argc, char** argv) {
  const int seed = argc > 1 ? atoi(argv[1]) : 1;
  hard = seed > 100;
  loud = getenv("LOG");
  setvbuf(stdout, nullptr, _IOLBF, 1 << 16);
  auto shared = [](size_t n) { void* p = mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0); if (p == MAP_FAILED) { perror("mmap"); exit(2); } return p; };
  S = (Shared*)shared(sizeof(Shared));
  const int days = argc > 2 ? atoi(argv[2]) : 165;
  minutes = (days + 30) * 1440;
  for (auto& w : world) w = (float*)shared(minutes * sizeof(float));
  for (int c = 0; c < CHANNELS; c++) most[c] = (float*)shared(minutes * sizeof(float)), least[c] = (float*)shared(minutes * sizeof(float));
  for (auto& w : seen) w = (uint8_t*)shared(minutes);
  wrong = (int32_t*)shared(minutes * 4), zone = (uint8_t*)shared(minutes), charge = (uint8_t*)shared(minutes), cable = (bool*)shared(minutes), felt = (uint8_t*)shared(minutes);
  for (int m = 0; m < minutes; m++) wrong[m] = INT32_MIN;
  make(seed);
  S->rng = 0x9E3779B97F4A7C15ull * (seed + 1);
  for (int i = 0; i < 9; i++) raw();
  S->rng2 = S->rng * 3 | 1;
  S->end = days * 86400.0, S->t = 100, S->space = 1 << 20, S->tz = pick(5), S->timerLeft = S->timerSet = 300, S->boot = S->t;
  S->drift = seed % 3 == 1 ? 0 : rnd(-0.005, 0.005);  // without it the days have to be exact
  while (S->t < S->end && S->bad < 8) {
    const double was = S->t;
    fflush(stdout);
    const pid_t p = fork();
    if (!p) start();
    int how = 0;
    waitpid(p, &how, 0);
    if (how) { fail("the program stopped, %s %d", WIFSIGNALED(how) ? "signal" : "code", WIFSIGNALED(how) ? WTERMSIG(how) : WEXITSTATUS(how)); break; }
    if (S->t <= was) { fail("time stands still"); break; }
  }
  if (S->battSaves > S->t / 86400 * 1.5 + plugs.size() * S->t / 60 / minutes + 5) fail("the record of the battery was written %d times", S->battSaves);
  printf("%s  seed %d: %.0f days, %d starts and %d looks asleep, %d power cuts (%d while writing), %d alarms, %d timers, %d files written, %d of the battery, %d checks\n", S->bad ? "FAIL" : "ok  ", seed, S->t / 86400, S->starts - S->peeks, S->peeks, S->powerCuts, S->tornWrites, S->rings, S->timers, S->saves, S->battSaves, S->checks);
  return S->bad != 0;
}
