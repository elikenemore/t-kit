// Room: temperature, humidity, air pressure, CO2 and light right here, from small sensor boards in the I2C socket, with a week of
// history and what it means. Without one it still shows how warm it is inside the case, and it can listen how loud it is, if somebody
// turns that on. It uses no radio at all.
#include <driver/i2s.h>
#include <LittleFS.h>
#include <esp_heap_caps.h>
#include <esp_private/esp_clk.h>
#include <esp_system.h>
#include <time.h>
#include <algorithm>
#include "apps.h"
#include "core_internal.h"
#include "room_chips.h"
#include "today_core.h"

namespace {
using namespace room;

struct I2c : Wires {
  struct Patience {  // an SCD30 stops the wires for up to 30 ms while it thinks
    const bool on;
    explicit Patience(uint8_t a) : on(a == 0x61) { if (on) Wire.setTimeOut(60); }
    ~Patience() { if (on) Wire.setTimeOut(20); }
  };
  bool write(uint8_t a, const uint8_t* b, int n) override {
    const Patience p(a);
    Wire.beginTransmission(a);
    if (n) Wire.write(b, n);
    return Wire.endTransmission() == 0;
  }
  bool read(uint8_t a, uint8_t* b, int n) override {
    const Patience p(a);
    if (Wire.requestFrom((int)a, n) != n) return false;
    for (int i = 0; i < n; i++) b[i] = Wire.read();
    return true;
  }
  bool ask(uint8_t a, uint8_t r, uint8_t* b, int n) override {  // without a rest in between
    Wire.beginTransmission(a);
    Wire.write(&r, 1);
    Wire.endTransmission(false);
    return read(a, b, n);
  }
  void rest(int ms) override { delay(ms); }
};

// ================================================================ the history, in PSRAM and in a file
constexpr uint32_t MAGIC = 0x526F6F31;
RTC_NOINIT_ATTR uint32_t session, sessionNot;  // survives sleep and restarts, not a power cut. That is how to tell whether the clock kept going
uint32_t rtcS() { return esp_clk_rtc_time() / 1000000; }

// What it measured while it slept, until the next real start writes it into the history. The corrections are here too, as the storage
// is not even opened for such a look
struct Peeks {
  static constexpr int N = 96;  // a day
  static constexpr int KINDS = INSIDE + 1;  // not the loudness: it does not listen asleep, and this memory is small
  float tempFix, humidFix, caseFix, metres;
  char tz[64];  // the year has to know where midnight is
  uint16_t n;
  uint32_t s[N];  // on the clock that goes on while it sleeps
  int16_t v[N][KINDS];
};
RTC_DATA_ATTR Peeks peeks = {};
constexpr int PEEK_S = 900;

constexpr uint16_t WATER = rgb(96, 165, 250), SKY = rgb(167, 139, 250), LEAF = rgb(52, 211, 153), SUN = rgb(250, 204, 21), WARM = rgb(251, 146, 120), VOICE = rgb(244, 114, 182);

struct RoomApp : App {
  RoomApp() : App("room", "Room", "Temperature, air and pressure here", Icon::Home, WARM), chips(wire) {}
  enum Page : uint8_t { NOW, GRAPH, DAYS, USUAL, YEAR, NEWS, NIGHT, COMFORT, OUTLOOK, HEIGHT, PLUGS, PAGES, OPTIONS, EDIT, WIPE, LISTEN } page = NOW;
  enum Opt : uint8_t { UNITS, TEMP_FIX, HUMID_FIX, HIGH_UP, FROM_CASE, NUDGE, CLEAR, TOO_WARM, TOO_COLD, TOO_DAMP, ASLEEP, LEFT, EARS };  // editDraw has a list in this order

  I2c wire;
  Chips chips;
  Log* log = nullptr;     // the real one
  Log* fakeLog = nullptr; // invented, for pictures
  Year* year = nullptr;   // in a file of its own, so that a new kind of log leaves it alone
  Year* fakeYear = nullptr;
  LeftOpen* door = nullptr;
  uint32_t doorWho = 0;
  uint32_t yearAt = 0, yearSaved = 0;
  bool yearNew = false;
  int yearSpan = 0;
  bool tried = false;
  float val[CHANNELS] = {NAN, NAN, NAN, NAN, NAN, NAN, NAN};  // smoothed and corrected: what is shown and written down
  Smooth soft[CHANNELS], quick;
  uint32_t fed[CHANNELS] = {};  // the reading that went into soft last
  bool guess = false;           // the temperature is worked out from the warmth in the case
  uint32_t readAt = 0, noteAt = 0, savedAt = 0, streamAt = 0, nudgedAt = 0;
  bool dirty = false, unsaved = false;  // unsaved: the last try did not work
  // It had no power for a time that nobody knows until the clock is set again: since when, and rtcS() when it came back
  int64_t offSince = 0;  // -1: nobody will ever know, because the clock was not set before either
  uint32_t bootS = 0;
  // kept
  bool metric = false, nudge = true, askOpen = true, asleep = false;  // asleep: also measures then
  bool ears = false;      // listens how loud it is. Only when somebody wants that
  float tempFix = 0, humidFix = 0, metres = NAN, caseFix = NAN;
  Watch warm, damp;       // warnings for the temperature and the humidity, kept too
  uint32_t blinkAt = 0;
  // on the screen
  Ch what = TEMP;
  int span = 2;
  float shown = NAN;
  float zero = NAN, lift = NAN;
  ui::Trace steps;
  Weather sky;
  uint32_t skyAt = 0;
  ui::List opts;
  std::vector<uint8_t> optIds;
  Opt editing = UNITS;
  float editV = 0;
  uint32_t editAt = 0;     // the last turn of the knob there
  int stream = 0;         // seconds, 0 = off
  int demo = 0;
  uint32_t demoAt = 0;

  const Log* L() const { return fakeLog ? fakeLog : log; }
  const Year* Y() const { return fakeYear ? fakeYear : year; }
  float lux() const { return demo ? NAN : val[LIGHT]; }
  bool has(Ch c) const { return !isnan(val[c]); }
  bool addOn() const { return demo ? demo != 2 && demo != 9 && demo != 12 && demo != 23 && demo != 25 : chips.count() > 0; }
  bool guessed() const { return guess && has(TEMP); }
  bool measured() const { return has(TEMP) && !guess; }
  void afresh(Ch c) { soft[c].clear(); fed[c] = 0; }
  void corrected() { if (door) door->clear(rtcS()); }  // the old values and the new ones do not go together
  bool searching() const { return demo ? demo == 12 : !chips.looked; }

  // ---------------------------------------------------------------- units and words
  float conv(Ch c, float v) const {
    if (metric) return v;
    return c == TEMP || c == INSIDE ? v * 1.8f + 32 : c == PRESS ? v / 33.8639f : v;
  }
  const char* unit(Ch c) const {
    static const char* const US[] = {"F", "%", "inHg", "ppm", "lux", "F", "dB"}, *const SI[] = {"C", "%", "hPa", "ppm", "lux", "C", "dB"};
    return (metric ? SI : US)[c];
  }
  int digits(Ch c) const { return c == TEMP || c == INSIDE ? 1 : c == PRESS ? metric ? 1 : 2 : 0; }
  String num(Ch c, float v) const {
    if (isnan(v)) return "--";
    String s(conv(c, v), digits(c));
    return s == "-0.0" ? String("0.0") : s;
  }
  static const char* nameOf(Ch c) {
    static const char* const N[] = {"Temperature", "Humidity", "Air pressure", "CO2 in the air", "Light", "Inside the case", "How loud it is"};
    return N[c];
  }
  static const char* idOf(Ch c) {
    static const char* const N[] = {"temp", "humidity", "pressure", "co2", "light", "inside", "loud"};
    return N[c];
  }
  static uint16_t tempColor(float c) {
    static const struct { float c; uint16_t to; } S[] = {{5, rgb(129, 140, 248)}, {15, rgb(56, 189, 248)}, {20, rgb(45, 212, 191)}, {24, rgb(74, 222, 128)}, {28, rgb(250, 204, 21)}, {34, rgb(248, 113, 90)}};
    if (isnan(c)) return col::text;
    int i = 0;
    while (i < 4 && c > S[i + 1].c) i++;
    return ui::blend(S[i].to, S[i + 1].to, 255 * constrain((c - S[i].c) / (S[i + 1].c - S[i].c), 0.0f, 1.0f));
  }
  uint16_t colorOf(Ch c) const {
    switch (c) {
      case TEMP: case INSIDE: return tempColor(val[c]);
      case HUMID: return WATER;
      case PRESS: return SKY;
      case CO2: { const Mood m = freshness(val[CO2]).mood; return m == BAD ? col::bad : m == NOTE ? col::warn : LEAF; }
      case LOUD: return VOICE;
      default: return SUN;
    }
  }
  static uint16_t moodColor(Mood m) { return m == BAD ? col::bad : m == NOTE ? col::warn : col::good; }
  float sea() const { return isnan(metres) ? NAN : seaLevel(val[PRESS], val[TEMP], metres); }

  // ---------------------------------------------------------------- pages
  bool can(Page p) const {
    switch (p) {
      case YEAR: return Y() && Y()->newest;
      case USUAL: return net::timeValid();
      case NIGHT: return net::timeValid() && (measured() || has(HUMID) || has(CO2) || has(LOUD));
      case COMFORT: return measured() && has(HUMID);
      case OUTLOOK: case HEIGHT: return has(PRESS);
      default: return p < PAGES;
    }
  }
  void turnPage(int by) {
    const int dir = by > 0 ? 1 : -1;
    int p = page;
    for (int k = abs(by); k; k--) {
      int q = p + dir;
      while (q >= 0 && q < PAGES && !can((Page)q)) q += dir;
      if (q < 0 || q >= PAGES) break;
      p = q;
    }
    if (p != page) { page = (Page)p; sfx::tick(); }
  }
  void nextChannel() {
    for (int i = 0; i < CHANNELS; i++) {
      what = (Ch)((what + 1) % CHANNELS);
      if (has(what)) return;
    }
  }

  // ---------------------------------------------------------------- keeping it
  void loadOptions() {
    JsonDocument j;
    if (!store::load("/room.json", j)) return;
    metric = j["metric"] | false;
    nudge = j["nudge"] | true;
    askOpen = j["window"] | true;
    asleep = j["asleep"] | false;
    ears = j["loud"] | false;
    tempFix = constrain(j["temp"] | 0.0f, -15.0f, 15.0f);
    humidFix = constrain(j["humidity"] | 0.0f, -30.0f, 30.0f);
    metres = j["metres"] | NAN;
    caseFix = j["case"] | NAN;
    warm.hi = j["tooWarm"] | NAN;
    warm.lo = j["tooCold"] | NAN;
    damp.hi = j["tooDamp"] | NAN;
  }
  void saveOptions() {
    if (demo) return;
    JsonDocument j;
    j["metric"] = metric;
    j["nudge"] = nudge;
    j["window"] = askOpen;
    j["asleep"] = asleep;
    j["loud"] = ears;
    j["temp"] = tempFix;
    j["humidity"] = humidFix;
    if (!isnan(metres)) j["metres"] = metres;
    if (!isnan(caseFix)) j["case"] = caseFix;
    if (!isnan(warm.hi)) j["tooWarm"] = warm.hi;
    if (!isnan(warm.lo)) j["tooCold"] = warm.lo;
    if (!isnan(damp.hi)) j["tooDamp"] = damp.hi;
    if (!store::save("/room.json", j)) ui::toast("Could not save", col::bad);
  }
  // Is this file complete, and from a version that keeps it in the same form? Then it is in *to
  template <class T>
  static bool whole(File& f, T* to, uint32_t magic) {
    return f && f.size() == sizeof(T) && f.read((uint8_t*)to, sizeof(T)) == sizeof(T) && to->magic == magic && to->size == sizeof(T) && to->sum == to->check();
  }
  template <class T>
  static bool wholeFile(const char* path, uint32_t magic) {
    T* t = (T*)heap_caps_malloc(sizeof(T), MALLOC_CAP_SPIRAM);
    File f = t && LittleFS.exists(path) ? LittleFS.open(path, "r") : File();
    const bool good = whole(f, t, magic);
    if (f) f.close();
    free(t);
    return good;
  }
  static bool goodFile(const char* path, bool ofYear) {
    return ofYear ? wholeFile<Year>(path, YEAR_MAGIC) || wholeFile<OldYear>(path, YEAR_MAGIC) : wholeFile<Log>(path, MAGIC) || wholeFile<OldLog>(path, MAGIC);
  }
  // The file, or one from the version before, which measured less. That one goes on with a gap where it knows nothing
  template <class T, class OLD>
  static bool readFile(const char* path, T* to, uint32_t magic) {
    if (!LittleFS.exists(path)) return false;
    File f = LittleFS.open(path, "r");
    bool good = false;
    if (f && f.size() == sizeof(OLD)) {
      OLD* o = (OLD*)heap_caps_malloc(sizeof(OLD), MALLOC_CAP_SPIRAM);
      good = o && whole(f, o, magic);
      if (good) to->takeOver(*o);
      free(o);
    } else good = whole(f, to, magic);
    if (f) f.close();
    return good;
  }
  bool ready() {
    if (log) return true;
    if (tried) return false;
    tried = true;
    loadOptions();
    log = (Log*)heap_caps_malloc(sizeof(Log), MALLOC_CAP_SPIRAM);
    if (!log) return false;
    if (session != ~sessionNot || !session) { session = esp_random() | 1; sessionNot = ~session; }
    const uint32_t now = rtcS();
    bootS = now;
    savedAt = millis();
    door = (LeftOpen*)heap_caps_malloc(sizeof(LeftOpen), MALLOC_CAP_SPIRAM);
    if (door) door->begin(now);
    esp_register_shutdown_handler([] { roomApp()->sleeping(); });  // every restart on purpose comes past here, an update too
    if (LittleFS.exists("/room.tmp")) LittleFS.remove("/room.tmp");  // the power went while it was saving. The one before is whole
    const bool good = readFile<Log, OldLog>("/room.bin", log, MAGIC);
    if (!good) { log->day.clear(now); log->week.clear(now); return true; }
    offSince = log->offSince;
    bootS = log->bootS;
    if (log->epoch) fillYear(log->epoch, log->rtcS);  // before a long time without measuring pushes it out of the week
    const bool slept = log->session == session && now >= log->rtcS;
    if (slept) takePeeks();
    if (yearNew && (!slept || now - log->rtcS > 86400)) saveYear();
    uint32_t gap = 0;
    if (slept) { // it slept, or started again: the clock went on, so everything is still in its place
      log->day.advance(now);
      log->week.advance(now);
      return true;
    }
    if (log->epoch && offSince < 0) {  // the clock was set, but what is from before the start then has no known time. In a new gap that would be forgotten
      log->day.forget((log->rtcS - bootS) / Day::S);
      log->week.forget((log->rtcS - bootS) / Week::S);
    }
    bootS = now;
    offSince = 0;
    if (log->epoch && net::timeValid() && time(nullptr) >= log->epoch) gap = time(nullptr) - log->epoch;
    // it was off twice without knowing the time in between: all of it goes into the last gap
    else offSince = log->epoch ? log->epoch : log->offSince > 0 ? log->offSince + (log->rtcS - log->bootS) : -1;  // it had no power. How long shows as soon as the clock is set
    log->day.shift(max<uint32_t>(1, (gap + Day::S / 2) / Day::S));
    log->week.shift(max<uint32_t>(1, (gap + Week::S / 2) / Week::S));
    log->day.begin(now / Day::S);
    log->week.begin(now / Week::S);
    return true;
  }
  void takePeeks() {
    for (int i = 0; i < peeks.n && i < Peeks::N; i++) {
      if (peeks.s[i] / Day::S <= log->day.slot || peeks.s[i] > rtcS()) continue;
      float x[CHANNELS];
      for (int c = 0; c < CHANNELS; c++) x[c] = c < Peeks::KINDS ? unpack((Ch)c, peeks.v[i][c]) : NAN;
      log->day.add(peeks.s[i], x);
      log->week.add(peeks.s[i], x);
      dirty = true;
    }
    if (peeks.n && peeks.n <= Peeks::N && net::timeValid()) {  // the last one can be long ago, when the battery got low
      const uint32_t s = peeks.s[peeks.n - 1], now = rtcS();
      if (s <= now) fillYear(time(nullptr) - (now - s), s);
    }
    peeks.n = 0;
  }
  // The timer woke it from deep sleep just for this. Two seconds, then it sleeps again
  void peek() {
    tempFix = peeks.tempFix, humidFix = peeks.humidFix, caseFix = peeks.caseFix, metres = peeks.metres;
    auto done = [&] {
      if (!chips.looked) return false;
      for (auto& c : chips.chip) if (c.kind != NO_CHIP && !Chips::slow(c.kind) && !c.goodAt) return false;  // CO2 takes too long and too much
      return true;
    };
    chips.hurry = true;
    for (const uint32_t t = millis(); millis() - t < 3500 && !done(); delay(5)) chips.poll(millis());
    chips.hurry = false;  // a press right now, and it stays on: then the CO2 sensors count again
    chips.sleep();
    read(millis());
    if (peeks.n >= Peeks::N) {  // a whole day asleep: once a day it opens the storage
      if (!LittleFS.begin(false, "/littlefs", 10, "spiffs")) return;
      float x[CHANNELS];
      memcpy(x, val, sizeof x);
      setenv("TZ", peeks.tz, 1);  // ready() brings the year up to date, as the week forgets while it sleeps too
      tzset();
      if (ready()) {
        log->day.add(rtcS(), x);
        log->week.add(rtcS(), x);
        dirty = true;
        save();
      }
      peeks.n = 0;
      LittleFS.end();
      return;
    }
    peeks.s[peeks.n] = rtcS();
    for (int c = 0; c < Peeks::KINDS; c++) peeks.v[peeks.n][c] = pack((Ch)c, val[c]);
    peeks.n++;
  }
  uint32_t peekEvery() const { return asleep && log && !unsaved ? PEEK_S : 0; }
  void peekFailed() {
    if (!ready()) return;
    asleep = false;
    saveOptions();
    ui::toast("Asleep measuring failed. It is off now", col::warn, 6000);
  }
  void placeOld() {  // the clock is set now: what was measured before the power cut moves to where it belongs
    if (offSince <= 0 || !net::timeValid()) return;
    const uint32_t now = rtcS();
    const int64_t off = (int64_t)time(nullptr) - (now - bootS) - offSince;
    offSince = 0;
    if (off <= 0) return;
    auto place = [&](auto& t) {
      const int64_t k = (off - bootS % t.S) / t.S;  // one step more is there since the start
      if (k > 0) t.openGap(t.slot - bootS / t.S + 1, min<int64_t>(k, t.N));
    };
    place(log->day);
    place(log->week);
    dirty = true;
  }
  void save() {
    if (!log || !dirty) return;
    placeOld();  // the file has the time now, so it must not say any more that it does not know it
    dirty = false;
    const bool was = unsaved;
    unsaved = !write();
    if (unsaved && !was) ui::toast("No space left to keep the history", col::warn, 4000);
  }
  bool write() {
    savedAt = millis();
    log->magic = MAGIC;
    log->size = sizeof(Log);
    log->session = session;
    log->rtcS = rtcS();
    log->offSince = offSince;
    log->bootS = bootS;
    log->epoch = net::timeValid() ? time(nullptr) : 0;
    log->sum = log->check();
    File f = LittleFS.open("/room.tmp", "w");
    if (!f) return false;
    const size_t n = f.write((const uint8_t*)log, sizeof(Log));
    f.close();
    if (n != sizeof(Log)) { LittleFS.remove("/room.tmp"); return false; }
    return store::swap("/room.tmp", "/room.bin", sizeof(Log));
  }
  // Writing to the flash stops everything for a moment, which the other apps must not feel
  static bool calm() {
    const App* a = currentApp();
    return !a || !strcmp(a->id, "room") || !strcmp(a->id, "battery") || !strcmp(a->id, "settings") || !strcmp(a->id, "clock") || !strcmp(a->id, "lamp");
  }
  void sleeping() override {
    stopEar();
    chips.sleep();
    peeks.n = 0;
    peeks.tempFix = tempFix, peeks.humidFix = humidFix, peeks.caseFix = caseFix, peeks.metres = metres;
    strlcpy(peeks.tz, settings.tz.c_str(), sizeof peeks.tz);
    save();
    if (yearNew && millis() - yearSaved > 1800000) saveYear();
  }

  // The week gives every day its lowest, highest and mean. As it remembers seven days, nothing is lost when this is not saved for a while
  static constexpr uint32_t YEAR_MAGIC = 0x52594541;
  void loadYear() {
    year = (Year*)heap_caps_malloc(sizeof(Year), MALLOC_CAP_SPIRAM);
    if (!year) return;
    if (LittleFS.exists("/year.tmp")) LittleFS.remove("/year.tmp");
    const bool good = readFile<Year, OldYear>("/year.bin", year, YEAR_MAGIC);
    if (!good) year->clear();
  }
  void saveYear() {
    yearSaved = millis();
    if (!year || demo) return;
    year->magic = YEAR_MAGIC, year->size = sizeof(Year), year->sum = year->check();
    File f = LittleFS.open("/year.tmp", "w");
    if (!f) return;
    const size_t n = f.write((const uint8_t*)year, sizeof(Year));
    f.close();
    if (n != sizeof(Year)) LittleFS.remove("/year.tmp");
    else if (store::swap("/year.tmp", "/year.bin", sizeof(Year))) yearNew = false;
  }
  // Which quarters of an hour belong to the day k days ago. The calendar has to say when it began: twice a year a day has 23 or 25 hours
  static void stepsOf(int k, time_t now, int& from, int& to) {  // now: 0 = the clock is not set
    if (!now) return dayOf(k, 86399, Week::S, from, to);  // the last 24 hours, the 24 before ...
    auto began = [&](int ago) {
      struct tm m;
      localtime_r(&now, &m);
      m.tm_mday -= ago, m.tm_hour = m.tm_min = m.tm_sec = 0, m.tm_isdst = -1;
      return mktime(&m);
    };
    from = k ? (now - began(k - 1)) / Week::S + 1 : 0;
    to = (now - began(k)) / Week::S + 1;
  }
  void fillYear() { if (net::timeValid()) fillYear(time(nullptr), rtcS()); }
  void fillYear(time_t t, uint32_t s) {  // s: the clock that goes on, at that time. The week has to be from then
    if (offSince > 0) return;  // it does not know yet which day that was
    if (!year) loadYear();
    if (!year) return;
    const int sure = offSince < 0 ? (s - bootS) / Week::S : Week::N;  // older ones could be from any day
    if (offSince < 0 && sure >= Week::N) offSince = 0;
    struct tm m;
    localtime_r(&t, &m);
    const int32_t day = dayNumber(m.tm_year + 1900, m.tm_mon + 1, m.tm_mday), was = year->newest;
    const int more = log->epoch == t && day < was ? was - day : 0;  // the file is older than the year
    if (day != was && !more) { year->today(day); yearNew = true; }
    for (int k = 0; k < 7; k++) {
      int from, to;
      stepsOf(k, t, from, to);
      to = min(to, sure + 1);
      for (int c = 0; c < CHANNELS && from < to; c++) yearNew |= year->put((Ch)c, k + more, range(log->week, (Ch)c, to, from));
    }
    if (yearNew && calm() && (day != was || millis() - yearSaved > 6 * 3600000u)) saveYear();
  }

  // ---------------------------------------------------------------- measuring
  void read(uint32_t now) {
    float x[CHANNELS];
    uint32_t from[CHANNELS];
    chips.ambient = isnan(metres) ? NAN : 1013.25f * powf(1 - 2.25577e-5f * metres, 5.2559f);
    chips.best(now, x, from);
    if (!isnan(x[PRESS])) chips.ambient = x[PRESS];
    x[INSIDE] = power.ok ? power.tempC : NAN;
    const bool was = guess;
    guess = !chips.hasThermometer() && chips.looked && !isnan(caseFix) && !isnan(x[INSIDE]) && !power.charging;
    if (guess != was) afresh(TEMP);
    if (guess) { x[TEMP] = x[INSIDE] + caseFix; from[TEMP] = now | 1; }
    else if (!isnan(x[TEMP]) && tempFix) {
      // The same water in the air means another humidity when the real temperature is another one
      if (!isnan(x[HUMID])) x[HUMID] = humidAt(x[HUMID], x[TEMP], x[TEMP] + tempFix);
      x[TEMP] += tempFix;
    }
    if (!isnan(x[HUMID])) x[HUMID] = constrain(x[HUMID] + humidFix, 0.0f, 100.0f);
    static const float TAU[] = {12, 12, 15, 20, 3, 30}, JUMP[] = {1.5f, 6, 1.5f, 250, 60, 3};
    for (int c = 0; c < LOUD; c++) {  // that one comes from listen()
      if (c == INSIDE) from[c] = now | 1;
      if (isnan(x[c])) { val[c] = NAN; afresh((Ch)c); continue; }
      if (from[c] == fed[c]) { val[c] = soft[c].v; continue; }  // another sensor had news, not this one
      if (c == PRESS) quick.add(x[c], now, 1.5f, 0.6f);
      fed[c] = from[c];
      val[c] = soft[c].add(x[c], now, TAU[c], c == LIGHT ? max(JUMP[c], soft[c].v * 0.3f) : JUMP[c]);
    }
    const float p = isnan(x[PRESS]) ? NAN : quick.v;
    if (isnan(p)) {
      for (auto& c : chips.chip) if (about(c.kind).pressRank) return;  // it is only quiet for a moment
      quick.clear(); lift = zero = NAN; steps.clear(); }
    else {
      if (isnan(zero)) zero = p;
      lift = climbed(zero, p, val[TEMP]);
      if (page == HEIGHT && isOpen(this)) steps.push(lift);
    }
  }

  // ---------------------------------------------------------------- how loud it is
  // Every 15 seconds the microphone is on for a good second. It starts with a thump, so the first part does not count. The other 0.4 seconds
  // become one number, piece by piece as the main loop comes by, and nothing of the sound is kept: each piece overwrites the one before.
  // All others go first. It only listens while nothing sounds, no hand is on the T-Embed (it would hear the knob) and a calm app is open,
  // as switching the microphone on and off takes a moment. An app that wants the microphone gets it at once, see mic.cpp.
  static constexpr uint32_t EAR_EVERY = 15000, EAR_WAKES = 700, EAR_PATIENCE = 4000, EAR_HOLDS = 300000;  // ms. The last: so long a level is what it is now
  static constexpr int EAR_FULL = 6400, EAR_LEAST = 1600;  // samples: 0.4 and 0.1 s
  static constexpr uint32_t EAR_HEAP = 60000;  // it takes 3 KB of the inner memory for that second. A secure connection needs what is left when there is less
  Ear ear;
  bool earOn = false, heardNew = false;
  uint32_t earAt = 0, earNext = 0, noisyAt = 0, heardAt = 0;  // on since, next time, the last own sound, the last level
  uint32_t earStarts = 0, earCost = 0;                        // how often, and the longest that switching it on took, in microseconds
  float heard = NAN;
  void stopEar() {
    if (!earOn) return;
    earOn = false;
    mic::giveBack();
  }
  void listen(uint32_t now) {
    const bool noisy = sfx::busy() || sfx::taken();
    if (noisy) noisyAt = now;
    if (now - heardAt >= EAR_HOLDS) heard = NAN;
    if (earOn && !mic::borrowed()) { earOn = false; earNext = now + 3000; }  // an app took it
    const bool may = ears && !demo && !mic::taken() && !noisy && now - noisyAt > 400 && untouchedMs() > 1500 && calm();
    if (!may) {
      if (earOn) { stopEar(); earNext = now + 1000; }
      else if ((int32_t)(now - earNext) > 0) earNext = now;  // or it would be in the future again after 25 days
    } else if (!earOn) {
      if ((int32_t)(now - earNext) < 0) return;
      earNext = now + EAR_EVERY;
      if (ESP.getFreeHeap() < EAR_HEAP) return;
      const uint32_t t = micros();
      earOn = mic::borrow(6, 256);  // 0.1 s, so a slow moment takes only a little away
      earCost = max<uint32_t>(earCost, micros() - t);
      earStarts += earOn;
      earAt = now;
      ear.begin();
    } else {
      int16_t b[256];
      size_t got = 0;
      for (int k = 0; k < 6 && ear.n < EAR_FULL && i2s_read(I2S_NUM_0, b, sizeof b, &got, 0) == ESP_OK && got; k++) if (now - earAt > EAR_WAKES) ear.add(b, got / 2, mic::GAIN);
      const bool enough = ear.n >= EAR_FULL || (ear.n >= EAR_LEAST && now - earAt > 1500);
      if (enough) heard = constrain(mic::db(ear.rms()), limits(LOUD).lo, limits(LOUD).hi), heardAt = now, heardNew = true;
      if (enough || now - earAt > EAR_PATIENCE) stopEar();
    }
  }
  void setEars(bool on) {
    ears = on;
    if (!on) stopEar();
    heard = NAN, heardNew = false;  // no old level when it is turned on again
    earNext = millis();
    val[LOUD] = NAN;
    saveOptions();
  }

  void background() override {
    const uint32_t now = millis();
    if (stream && !demo && now - streamAt >= stream * 1000u) tell(now);
    if (demo && !isOpen(this) && now - demoAt > 1000) endDemo();  // something else opened instead
    if (demo) { stopEar(); return; }
    if (!ready()) return;
    listen(now);
    val[LOUD] = heard;
    const App* a = currentApp();
    if (a && !strcmp(a->id, "nfc")) return;  // the wires belong to the tag reader for now
    const bool open = a == this;
    chips.every = open ? page == HEIGHT ? 700 : 2000 : 10000;
    const bool fresh = chips.poll(now);
    if (fresh || now - readAt >= (open ? 2000u : 10000u)) { readAt = now; read(now); }
    if (now - noteAt >= 5000) {
      noteAt = now;
      placeOld();
      const uint32_t s = rtcS();
      float x[CHANNELS];
      memcpy(x, val, sizeof x);
      if (!heardNew) x[LOUD] = NAN;  // each level counts once
      heardNew = false;
      log->day.add(s, x);
      log->week.add(s, x);
      dirty = true;
      if (warm.feed(measured() ? val[TEMP] : NAN, 0.3f, now)) warn(TEMP, !isnan(warm.hi) && val[TEMP] > warm.hi - 0.3f ? "Warmer than your limit: " : "Colder than your limit: ");
      if (damp.feed(val[HUMID], 2, now)) warn(HUMID, "Damper than your limit: ");
      if (nudge && has(CO2) && val[CO2] > 1500 && (!nudgedAt || now - nudgedAt > 3600000)) {
        nudgedAt = now | 1;
        ui::toast("Stuffy in here. Open a window?", col::warn, 5000);
      }
      if (door && measured()) {
        if (const uint32_t who = chips.who(now); who != doorWho) { doorWho = who; corrected(); }
        const Opened o = door->feed(s, x);
        if (o.steps && askOpen) ui::toast(colder(o.by) + " in " + String(o.steps) + " min. Is a window open?", col::warn, 8000);
      }
      if (now - savedAt > 1200000 && calm()) save();  // every 20 minutes
      if (!yearAt || now - yearAt > 600000 || (net::timeValid() && (!year || !year->newest))) { yearAt = now | 1; fillYear(); }
    }
  }
  // A warning has to be awake to be given
  bool busy() override { return (warm.set() && measured()) || (damp.set() && has(HUMID)); }
  void warn(Ch c, const char* words) {
    ui::toast(words + num(c, val[c]) + " " + unit(c), col::bad, 6000);
    for (int i = 0; i < 3; i++) { sfx::tone(1175, 130); sfx::tone(0, 70); sfx::tone(880, 170); sfx::tone(0, 200); }
    blinkAt = millis() | 1;
    JsonDocument d;
    d["event"] = id;
    d["warning"] = idOf(c);
    nowJson(d);
    cmd::event(d);
  }
  const Weather& weatherNow() {
    if (!skyAt || millis() - skyAt > 10000) { skyAt = millis() | 1; sky = weather(L()->day); }
    return sky;
  }

  // ---------------------------------------------------------------- the knob
  void enter() override {
    if (demo) return;
    page = first, first = NOW;
    skyAt = 0;
    shown = NAN;
    if (!has(what)) nextChannel();
    for (auto& c : chips.chip) if (c.goodAt && (int32_t)(c.at - millis()) > 2000) c.at = millis();  // a new reading at once
  }
  void exit() override {
    endDemo();
    if (page >= OPTIONS) page = NOW;
    save();
    leds::off();
  }
  Page first = NOW;
  void startAt(const char* p) override {
    static const struct { const char* name; Page page; } P[] = {{"now", NOW}, {"usual", USUAL}, {"facts", NEWS}, {"night", NIGHT}, {"comfort", COMFORT}, {"outlook", OUTLOOK}, {"sensors", PLUGS}, {"listen", LISTEN}};
    for (auto& x : P) if (!strcmp(p, x.name)) first = x.page;
  }
  int fps() override { return page == OPTIONS || page == EDIT || searching() ? 25 : 15; }

  void loop(const Input& in) override {
    if (demo && in.any()) { endDemo(); return; }
    if (page < PAGES) {
      if (in.back) { goHome(); return; }
      if (in.turn) turnPage(in.turn);
      if (!can(page)) page = NOW;  // the sensor was unplugged
      if (in.hold) {
        if (page == GRAPH || page == DAYS || page == USUAL || page == YEAR) { nextChannel(); sfx::tick(); }
        else { openOptions(); sfx::tick(); }
      }
      if (in.click) switch (page) {
        case YEAR: yearSpan = (yearSpan + 1) % 3; sfx::tick(); break;
        case NEWS: newsWeek = !newsWeek; newsAt = 0; sfx::tick(); break;
        case DAYS: case USUAL: case NIGHT: if (page == NIGHT ? !measured() : !*otherUnit()) break;  // fall through
        case NOW: case COMFORT: metric = !metric; shown = NAN; saveOptions(); sfx::tick(); break;
        case GRAPH: span = (span + 1) % 4; sfx::tick(); break;
        case HEIGHT: zero = quick.v; lift = 0; steps.clear(); sfx::ok(); break;
        case PLUGS: openOptions(); sfx::tick(); break;
        default: break;
      }
      ring();
      return;
    }
    if (page == OPTIONS) {
      if (in.back) { page = NOW; return; }
      const int c = opts.handle(in);
      if (c >= 0) choose((Opt)optIds[c]);
      return;
    }
    if (page == WIPE) {
      if (in.back) openOptions();
      else if (in.click) { wipe(); openOptions(); sfx::ok(); ui::toast("The history starts again"); }
      return;
    }
    if (page == LISTEN) {
      if (in.back) openOptions();
      else if (in.click) { setEars(true); openOptions(); sfx::ok(); }
      return;
    }
    // EDIT
    if (in.turn) {
      const bool fast = editing == HIGH_UP && millis() - editAt < 70;  // spin it to climb a mountain
      editAt = millis();
      editV += in.turn * editStep() * (fast ? 5 : 1);
      clampEdit();
      sfx::tick();
    }
    if (in.back) { sfx::tick(); openOptions(); }
    else if (in.hold) { forgetEdit(); sfx::ok(); openOptions(); }
    else if (in.click) { keepEdit(); sfx::ok(); openOptions(); }
  }
  void ring() {  // the lights glow softly in the color of the air
    static uint32_t at = 0;
    static uint16_t was = 0;
    if (blinkAt && millis() - blinkAt < 6000) {
      leds::fill565(col::bad, millis() / 250 % 2 ? 255 : 20);
      leds::show();
      was = 0;
      return;
    }
    if (screenDark()) { was = 0; return; }
    const uint16_t c = has(CO2) && freshness(val[CO2]).mood != FINE ? colorOf(CO2) : has(TEMP) ? tempColor(val[TEMP]) : color;
    if (c == was && millis() - at < 2000) return;
    was = c;
    at = millis();
    leds::fill565(c, 70);
    leds::show();
  }

  // ---------------------------------------------------------------- options
  static String plus(float v, int digits, const char* unit) { return fabsf(v) < 0.05f ? String("exact") : String(v > 0 ? "+" : "") + String(v, digits) + " " + unit; }
  void openOptions() {
    page = OPTIONS;
    const int keep = opts.sel;
    opts.clear();
    optIds.clear();
    auto add = [&](Opt o, const char* label, const String& v) { opts.add(label, v); optIds.push_back(o); };
    add(UNITS, "Units", metric ? "C and hPa" : "F and inches");
    if (measured()) add(TEMP_FIX, "Correct the temperature", plus(metric ? tempFix : tempFix * 1.8f, 1, metric ? "C" : "F"));
    if (has(HUMID)) add(HUMID_FIX, "Correct the humidity", plus(humidFix, 0, "%"));
    if (has(PRESS)) add(HIGH_UP, "Height of this place", isnan(metres) ? String("not set") : tall(metres));
    if (demo ? !addOn() : !chips.hasThermometer()) add(FROM_CASE, "Guess the room", isnan(caseFix) ? "off" : "on");
    if (measured()) {
      add(TOO_WARM, "Warn when it is warmer than", isnan(warm.hi) ? String("off") : num(TEMP, warm.hi) + " " + unit(TEMP));
      add(TOO_COLD, "Warn when it is colder than", isnan(warm.lo) ? String("off") : num(TEMP, warm.lo) + " " + unit(TEMP));
    }
    if (has(HUMID)) add(TOO_DAMP, "Warn when it is damper than", isnan(damp.hi) ? String("off") : num(HUMID, damp.hi) + "%");
    if (has(CO2)) add(NUDGE, "Say when it is stuffy", nudge ? "on" : "off");
    if (measured()) add(LEFT, "Ask when a window stays open", askOpen ? "on" : "off");
    add(ASLEEP, "Measure while it sleeps", asleep ? "on" : "off");
    add(EARS, "Listen how loud it is", ears ? "on" : "off");
    add(CLEAR, "Start the history again", "");
    opts.sel = constrain(keep, 0, (int)optIds.size() - 1);
  }
  String tall(float m) const { return String(lroundf(metric ? m : m * 3.28084f)) + (metric ? " m" : " ft"); }
  void choose(Opt o) {
    sfx::tick();
    if (o == UNITS) { metric = !metric; saveOptions(); openOptions(); return; }
    if (o == NUDGE) { nudge = !nudge; saveOptions(); openOptions(); return; }
    if (o == LEFT) { askOpen = !askOpen; saveOptions(); openOptions(); return; }
    if (o == ASLEEP) { asleep = !asleep; saveOptions(); openOptions(); if (asleep) ui::toast("Every 15 minutes, with a dark screen", color, 3000); return; }
    if (o == EARS) { if (demo) return; if (ears) { setEars(false); openOptions(); } else page = LISTEN; return; }  // first it says what that means
    if (o == CLEAR) { page = WIPE; return; }
    editing = o;
    editV = o == TOO_WARM ? conv(TEMP, isnan(warm.hi) ? val[TEMP] + 3 : warm.hi) : o == TOO_COLD ? conv(TEMP, isnan(warm.lo) ? val[TEMP] - 3 : warm.lo) : o == TOO_DAMP ? isnan(damp.hi) ? 65 : damp.hi
            : o == TEMP_FIX ? conv(TEMP, val[TEMP]) : o == HUMID_FIX ? val[HUMID] : o == HIGH_UP ? isnan(metres) ? 0 : metric ? metres : metres * 3.28084f
            : has(TEMP) ? conv(TEMP, val[TEMP]) : conv(TEMP, 21);
    if (o != HIGH_UP && isnan(editV)) return;
    if (inDegrees(o)) editV = roundf(editV * 2) / 2;
    else editV = roundf(editV);
    page = EDIT;
  }
  static bool inDegrees(Opt o) { return o == TEMP_FIX || o == FROM_CASE || o == TOO_WARM || o == TOO_COLD; }
  float editStep() const { return editing == HIGH_UP ? metric ? 10 : 50 : inDegrees(editing) ? 0.5f : 1; }
  void clampEdit() {
    if (editing == HIGH_UP) editV = constrain(editV, metric ? -400.0f : -1300.0f, metric ? 5000.0f : 16500.0f);
    else if (!inDegrees(editing)) editV = constrain(editV, 0.0f, 100.0f);
    else editV = constrain(editV, conv(TEMP, -30), conv(TEMP, 60));
  }
  float editC() const { return metric ? editV : (editV - 32) / 1.8f; }
  void keepEdit() {
    if (demo) return;
    if (editing == TEMP_FIX && measured()) { tempFix = constrain(tempFix + editC() - val[TEMP], -15.0f, 15.0f); afresh(TEMP); afresh(HUMID); }
    if (editing == HUMID_FIX && has(HUMID)) { humidFix = constrain(humidFix + editV - val[HUMID], -30.0f, 30.0f); afresh(HUMID); }
    if (editing == HIGH_UP) metres = metric ? editV : editV / 3.28084f;
    if (editing == FROM_CASE && has(INSIDE)) { caseFix = constrain(editC() - val[INSIDE], -30.0f, 15.0f); afresh(TEMP); }
    if (editing == TOO_WARM) { warm.hi = editC(); if (warm.lo > warm.hi - 1) warm.lo = NAN; warm.out = false; }
    if (editing == TOO_COLD) { warm.lo = editC(); if (warm.hi < warm.lo + 1) warm.hi = NAN; warm.out = false; }
    if (editing == TOO_DAMP) { damp.hi = editV; damp.out = false; }
    if (editing == TEMP_FIX || editing == HUMID_FIX) corrected();
    saveOptions();
    readAt = 0;
  }
  void forgetEdit() {
    if (demo) return;
    if (editing == TEMP_FIX) tempFix = 0, afresh(TEMP), afresh(HUMID);
    if (editing == HUMID_FIX) humidFix = 0, afresh(HUMID);
    if (editing == HIGH_UP) metres = NAN;
    if (editing == FROM_CASE) caseFix = NAN;
    if (editing == TOO_WARM) warm.hi = NAN;
    if (editing == TOO_COLD) warm.lo = NAN;
    if (editing == TOO_DAMP) damp.hi = NAN;
    if (editing == TEMP_FIX || editing == HUMID_FIX) corrected();
    saveOptions();
    readAt = 0;
  }
  void wipe() {
    if (demo || !log) return;
    log->day.clear(rtcS());
    log->week.clear(rtcS());
    for (const char* f : {"/room.bin", "/year.bin"}) if (LittleFS.exists(f)) LittleFS.remove(f);  // with a full storage the old ones would stay and come back
    if (year) { year->clear(); saveYear(); yearAt = 0; }
    newsAt = 0;
    offSince = 0;
    skyAt = 0;
    dirty = true;
    save();
  }

  // ---------------------------------------------------------------- drawing
  static int large(TFT_eSprite& g, const String& s, int x, int y, uint16_t c) {  // 48 px in the round font, 0-9 . - only
    g.setTextFont(6);
    g.setTextColor(c);
    const int w = g.drawString(s, x, y);
    g.setTextFont(2);
    return w;
  }
  void dots(TFT_eSprite& g) const {
    int n = 0, me = 0;
    for (int p = 0; p < PAGES; p++) if (can((Page)p)) { if (p == page) me = n; n++; }
    for (int i = 0; i < n; i++) g.fillSmoothCircle(SCREEN_W / 2 - (n - 1) * 5 + i * 10, 147, i == me ? 3 : 2, i == me ? color : col::line, col::bg);
  }
  static void arrow(TFT_eSprite& g, int cx, int cy, int s, float up, uint16_t c) {  // up: -1 straight down, 0 level, 1 up
    const float a = constrain(up, -1.0f, 1.0f) * PI / 2.4f, x = cosf(a), y = -sinf(a);
    const float tx = cx + x * s, ty = cy + y * s;
    g.drawWideLine(cx - x * s, cy - y * s, tx, ty, 3, c);
    for (float b : {2.5f, -2.5f}) g.drawWideLine(tx, ty, tx + (x * cosf(b) - y * sinf(b)) * s * 0.8f, ty + (x * sinf(b) + y * cosf(b)) * s * 0.8f, 3, c);
  }
  void spark(TFT_eSprite& g, Ch c, int x, int y, int w, int h, uint16_t color, uint16_t bg) const {  // three hours, small
    constexpr int N = 90;
    const Range r = range(L()->day, c, N);
    if (r.n < 2) return;
    static const float LEAST[] = {1, 4, 1, 100, 50, 1, 20};
    const float pad = max(0.0f, LEAST[c] - (r.hi - r.lo)) / 2, lo = r.lo - pad, hi = r.hi + pad;
    int px = -1, py = 0;
    for (int a = N - 1; a >= 0; a--) {
      const float v = L()->day.at(c, a);
      if (isnan(v)) continue;
      const int cx = x + (w - 1) * (N - 1 - a) / (N - 1), cy = y + h - 1 - (int)((h - 1) * (v - lo) / (hi - lo));
      for (int q = px < 0 ? cx : px + 1; q <= cx; q++) {
        const int qy = px < 0 ? cy : py + (cy - py) * (q - px) / (cx - px);
        g.drawFastVLine(q, qy, y + h - qy, ui::blend(bg, color, 60));
        g.drawFastVLine(q, qy, 2, ui::blend(bg, color, 200));
      }
      px = cx, py = cy;
    }
  }
  void tile(TFT_eSprite& g, int x, int y, int w, int h, Ch c) const {
    const uint16_t k = colorOf(c);
    g.fillRoundRect(x, y, w, h, 6, col::panel);
    static const char* const SHORT[] = {"TEMPERATURE", "HUMIDITY", "PRESSURE", "CO2", "LIGHT", "IN THE CASE", "LOUDNESS"};
    String s = c == PRESS && metric ? String(lroundf(val[c])) : c == LIGHT && val[c] >= 10000 ? String(val[c] / 1000, 0) + "k" : num(c, val[c]);
    const int vw = ui::textW(g, s, 3), uw = ui::textW(g, unit(c), 0);
    const bool beside = 12 + vw + uw < w - 3;  // else the unit goes to the top right
    ui::text(g, s, x + 7, y + 15, col::text, 3);
    ui::text(g, c == PRESS && !beside && w < 90 ? "AIR" : SHORT[c], x + 7, y + 5, col::dim, 0);
    if (beside) ui::text(g, unit(c), x + 10 + vw, y + 28, col::dim, 0);
    else ui::text(g, unit(c), x + w - 5, y + 5, col::dim, 0, ui::R);
    if (h >= 50) spark(g, c, x + 5, y + 40, w - 10, h - 44, k, col::panel);
  }
  // Shows that it listens now and then: a small microphone, brighter in the second when it is on
  void micSign(TFT_eSprite& g, int x) const {
    const uint16_t c = earOn ? VOICE : ui::blend(col::panel, VOICE, 150);
    g.fillRoundRect(x + 2, 4, 5, 9, 2, c);
    g.drawFastVLine(x, 9, 3, c);
    g.drawFastVLine(x + 8, 9, 3, c);
    g.drawFastHLine(x + 1, 12, 2, c), g.drawFastHLine(x + 6, 12, 2, c);
    g.drawFastHLine(x + 2, 14, 5, c);
    g.drawFastVLine(x + 4, 14, 4, c);
    g.drawFastHLine(x + 2, 18, 5, c);
  }
  void nowDraw(TFT_eSprite& g) {
    const Ch main = has(TEMP) ? TEMP : INSIDE;
    const bool alone = !addOn();
    if (!has(main)) {
      if (searching()) return ui::loading(g, "Looking for sensors", "This takes a second", color);
      bool some = false;
      for (int c = 0; c < INSIDE; c++) some |= has((Ch)c);
      if (!some) return chips.count() ? ui::loading(g, "Measuring for the first time", "A CO2 sensor needs ten seconds for it", color) : ui::message(g, "No readings yet", "The battery chip does not answer.\nTurn on for how to plug in a sensor.", col::warn);
    }
    // the big number
    const float v = val[main];
    if (!isnan(v)) {
      if (isnan(shown)) shown = v;
      ui::ease(shown, v, 400);
      const uint16_t c = colorOf(main);
      const int w = large(g, num(main, shown), 10, 34, c);
      g.drawCircle(18 + w, 39, 3, col::dim);
      g.drawCircle(18 + w, 39, 2, col::dim);
      ui::text(g, unit(main), 25 + w, 36, col::dim, 2);
      const float per = slope(L()->day, main, 30);
      if (!isnan(per) && fabsf(per) > 0.4f) arrow(g, 26 + w, 66, 7, per / 3, c);
    }
    const Say s = comfort(measured() ? val[TEMP] : NAN, val[HUMID]);
    if (guessed()) {
      ui::text(g, "About", 10, 84, col::text, 2);
      ui::text(g, "Guessed from the", 10, 104, col::dim);
      ui::text(g, "warmth in the case", 10, 121, col::dim);
    } else if (main == INSIDE && !isnan(v)) {
      ui::text(g, "Inside the case", 10, 84, col::text, 2);
      ui::text(g, "Warmer than the", 10, 104, col::dim);
      ui::text(g, "room around it", 10, 121, col::dim);
    } else if (*s.word) {
      ui::text(g, s.word, 10, 84, moodColor(s.mood), 2);
      ui::paragraph(g, s.why, 10, 104, 142, 2, col::dim);
    }
    // the rest
    const int x = 164, y = 28, w = SCREEN_W - x - 6, h = 112;
    if (alone) {
      if (searching()) {
        g.fillRoundRect(x, y, w, h, 6, col::panel);
        ui::spinner(g, x + w / 2, y + 40, 13, color);
        ui::text(g, "Looking for sensors", x + w / 2, y + 76, col::dim, 1, ui::C);
        return;
      }
      if (ears) {  // the loudness needs nothing plugged in
        if (has(LOUD)) tile(g, x, y, w, 74, LOUD);
        else {
          g.fillRoundRect(x, y, w, 74, 6, col::panel);
          ui::text(g, "LOUDNESS", x + 7, y + 5, col::dim, 0);
          ui::text(g, "Listening", x + w / 2, y + 22, col::text, 1, ui::C);
          ui::text(g, "The first value comes soon", x + w / 2, y + 45, col::dim, 0, ui::C);
        }
        g.fillRoundRect(x, y + 80, w, 32, 6, col::panel);
        ui::text(g, "Plug in a sensor", x + w / 2, y + 85, col::dim, 1, ui::C);
        return;
      }
      g.fillRoundRect(x, y, w, h, 6, col::panel);
      ui::icon(g, Icon::Plus, x + w / 2, y + 22, 22, color, col::panel);
      ui::text(g, "Plug in a sensor", x + w / 2, y + 42, col::text, 1, ui::C);
      ui::text(g, "for humidity, air", x + w / 2, y + 63, col::dim, 1, ui::C);
      ui::text(g, "pressure or CO2", x + w / 2, y + 80, col::dim, 1, ui::C);
      return;
    }
    Ch list[4];
    int n = 0;
    for (Ch c : {HUMID, CO2, PRESS, LOUD, LIGHT, INSIDE}) if (n < 4 && has(c) && c != main) list[n++] = c;
    if (n == 3) n = has(INSIDE) && list[2] == INSIDE ? 2 : 3;  // the case is the least interesting
    const int cols = n > 2 ? 2 : 1, rows = n > 1 ? 2 : 1, cw = (w - (cols - 1) * 6) / cols, ch = (h - (rows - 1) * 6) / rows;
    for (int i = 0; i < n; i++) tile(g, x + i % cols * (cw + 6), y + i / cols * (ch + 6), n == 3 && i == 2 ? w : cw, ch, list[i]);
  }

  static int minutesOf(int s) { static const int M[] = {60, 360, 1440, 10080}; return M[s]; }
  static const char* spanName(int s) { static const char* const N[] = {"1 hour", "6 hours", "24 hours", "7 days"}; return N[s]; }
  void graphDraw(TFT_eSprite& g) {
    if (!has(what)) nextChannel();
    const bool wide = span == 3;
    const int n = wide ? Week::N : minutesOf(span) * 60 / Day::S;
    const Log& l = *L();
    const uint16_t c = colorOf(what);
    const Range r = wide ? range(l.week, what, n) : range(l.day, what, n);
    const int tw = ui::text(g, nameOf(what), 10, 28, col::text, 2);
    ui::text(g, num(what, val[what]) + " " + unit(what), 18 + tw, 29, c);
    if (r.n > 1) {
      const bool brief = what == PRESS && metric;  // 1001 to 1014: with a digit more it runs into the value
      const String lo = brief ? String(lroundf(r.lo)) : num(what, r.lo), hi = brief ? String(lroundf(r.hi)) : num(what, r.hi);
      ui::text(g, lo + " to " + hi, SCREEN_W - 10, 29, col::dim, 1, ui::R);
    }
    static const float LEAST[] = {2, 6, 2, 200, 40, 2, 20}, LEAST_US[] = {3.6f, 6, 0.06f, 200, 40, 3.6f, 20};
    const float least = (metric ? LEAST : LEAST_US)[what];
    const int digits = what == PRESS && !metric ? 2 : least < 4 && r.n && conv(what, r.hi) - conv(what, r.lo) < 4 ? 1 : 0;
    const int x = what == PRESS || what == LIGHT || what == CO2 ? 40 : 32;
    ui::chart(g, x, 50, SCREEN_W - x - 12, 74, n, [&](int i) { const float v = wide ? l.week.at(what, n - 1 - i) : l.day.at(what, n - 1 - i); return isnan(v) ? NAN : conv(what, v); }, c, minutesOf(span), least, digits);
    if (r.n < 2) {
      g.fillRect(x + 20, 66, SCREEN_W - x - 52, 38, col::bg);
      ui::text(g, "Just started writing it down.", x + (SCREEN_W - x - 12) / 2, 68, col::text, 1, ui::C);
      ui::text(g, "The curve grows from here.", x + (SCREEN_W - x - 12) / 2, 86, col::dim, 1, ui::C);
    }
  }

  void daysDraw(TFT_eSprite& g) {  // one row for each day: the lowest, the highest and where they lie between those of the week
    if (!has(what)) nextChannel();
    const Week& t = L()->week;
    struct tm m = {};
    const bool clock = net::timeValid();
    if (clock) { const time_t now = time(nullptr); localtime_r(&now, &m); }
    const Range all = range(t, what, Week::N);
    static const char* const DAY[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const float LEAST[] = {1, 4, 1, 100, 50, 1, 20};
    const float least = max(all.hi - all.lo, LEAST[what]);
    const int x = 100, w = 154;
    auto at = [&](float v) { return x + (int)((w - 6) * (v - all.lo) / least); };
    const int decimals = what == PRESS ? digits(PRESS) : 0;
    auto brief = [&](float v) { return what == LIGHT && v >= 10000 ? String(v / 1000, 0) + "k" : String(conv(what, v), decimals); };
    for (int k = 0; k < 7; k++) {
      const int y = 28 + k * 16;
      int from, to;
      stepsOf(k, net::timeValid() ? time(nullptr) : 0, from, to);
      const Range r = range(t, what, to, from);
      const String name = k == 0 ? clock ? String("Today") : String("24 h") : clock ? String(DAY[(m.tm_wday + 7 - k) % 7]) : "-" + String(k) + " d";
      ui::text(g, name, 10, y, k ? col::dim : col::text);
      if (!r.n) { ui::text(g, "not measured", x + w / 2, y + 4, col::dim, 0, ui::C); continue; }
      g.fillRoundRect(x, y + 5, w, 6, 3, col::panel);
      ui::text(g, brief(r.lo), x - 7, y, col::dim, 1, ui::R);
      ui::text(g, brief(r.hi), x + w + 7, y, col::text);
      const int a = at(r.lo), b = at(r.hi) + 6;
      for (int q = a; q < b; q++) {
        const float v = all.lo + least * (q - x) / (w - 6);
        const int edge = q == a || q == b - 1 ? 1 : 0;
        g.drawFastVLine(q, y + 5 + edge, 6 - 2 * edge, what == TEMP || what == INSIDE ? tempColor(v) : what == CO2 ? freshness(v).mood == BAD ? col::bad : freshness(v).mood == NOTE ? col::warn : LEAF : colorOf(what));
      }
      if (!k) { const int q = constrain(at(val[what]) + 3, x + 3, x + w - 3); g.fillSmoothCircle(q, y + 7, 4, col::bg); g.fillSmoothCircle(q, y + 7, 3, col::text); }
    }
  }

  void comfortDraw(TFT_eSprite& g) {
    // Every temperature with every humidity: green is where people feel well
    constexpr int X = 30, Y = 30, W = 152, H = 96, CELL = 4;
    constexpr float T0 = 12, T1 = 34;
    static uint8_t mood[W / CELL * (H / CELL)];
    static bool made = false;
    if (!made) {
      made = true;
      for (int j = 0; j < H / CELL; j++) for (int i = 0; i < W / CELL; i++) {
        const Say s = comfort(T0 + (T1 - T0) * (i + 0.5f) * CELL / W, 100 - 100.0f * (j + 0.5f) * CELL / H);
        mood[j * (W / CELL) + i] = !strcmp(s.word, "Comfortable") ? 3 : s.mood;
      }
    }
    static const uint16_t SHADE[] = {ui::blend(col::bg, col::good, 45), ui::blend(col::bg, col::warn, 40), ui::blend(col::bg, col::bad, 45), ui::blend(col::bg, col::good, 110)};
    for (int j = 0; j < H / CELL; j++) for (int i = 0; i < W / CELL;) {  // whole runs at once
      int k = i;
      const uint8_t m = mood[j * (W / CELL) + i];
      while (k < W / CELL && mood[j * (W / CELL) + k] == m) k++;
      g.fillRect(X + i * CELL, Y + j * CELL, (k - i) * CELL, CELL, SHADE[m]);
      i = k;
    }
    g.drawRect(X - 1, Y - 1, W + 2, H + 2, col::line);
    for (int h : {20, 50, 80}) ui::text(g, String(h) + "%", X - 4, Y + H - H * h / 100 - 4, col::dim, 0, ui::R);
    for (int t : {15, 20, 25, 30}) ui::text(g, String(lroundf(conv(TEMP, t))), X + (int)(W * (t - T0) / (T1 - T0)), Y + H + 5, col::dim, 0, ui::C);
    auto spot = [&](float t, float h, int& x, int& y) {
      x = X + constrain((int)(W * (t - T0) / (T1 - T0)), 3, W - 4);
      y = Y + H - constrain((int)(H * h / 100), 3, H - 4);
    };
    int x, y;
    for (int a = 180; a > 0; a -= 6) {  // where it came from: six hours
      const float t = L()->day.at(TEMP, a), h = L()->day.at(HUMID, a);
      if (isnan(t) || isnan(h)) continue;
      spot(t, h, x, y);
      g.fillCircle(x, y, 1, ui::blend(col::panel2, col::text, 220 - a));
    }
    spot(val[TEMP], val[HUMID], x, y);
    g.fillSmoothCircle(x, y, 5, col::bg);
    g.fillSmoothCircle(x, y, 4, col::text);

    const Say s = comfort(val[TEMP], val[HUMID]);
    const int tx = 194;
    ui::text(g, s.word, tx, 30, moodColor(s.mood), 2);
    auto row = [&](int y, const char* k, const String& v) { ui::text(g, k, tx, y, col::dim); ui::text(g, v, SCREEN_W - 10, y, col::text, 1, ui::R); };
    row(51, "Feels like", num(TEMP, feelsLike(val[TEMP], val[HUMID])) + " " + unit(TEMP));
    row(68, "Dew point", num(TEMP, dewPoint(val[TEMP], val[HUMID])) + " " + unit(TEMP));
    row(85, "Water", String(waterGrams(val[TEMP], val[HUMID]), 1) + " g/m3");
    if (has(CO2)) {
      const Say f = freshness(val[CO2]);
      row(102, "Humidity", num(HUMID, val[HUMID]) + "%");
      ui::text(g, "Air", tx, 119, col::dim);
      ui::text(g, f.word, SCREEN_W - 10, 119, f.mood == FINE ? col::good : moodColor(f.mood), 1, ui::R);
    } else {
      const Range r = range(L()->day, HUMID, Day::N);
      row(102, "Humidity", num(HUMID, val[HUMID]) + "%");
      if (r.n > 60) row(119, "24 hours", String(lroundf(r.lo)) + " to " + String(lroundf(r.hi)) + "%");
    }
  }

  // The day from midnight to midnight: what the last six days had as a band, their mean, and today over it
  void usualDraw(TFT_eSprite& g) {
    if (!has(what)) nextChannel();
    const Week& t = L()->week;
    const time_t now = time(nullptr);
    struct tm m;
    localtime_r(&now, &m);
    const int at = m.tm_hour * 4 + m.tm_min / 15, x = 42, w = 270, y = 46, h = 80;
    static UsualDay u;
    static uint32_t madeAt = 0;
    static int madeOf = -1;
    if (madeOf != what || madeAt != millis() / 5000) {  // 700 looks into the calendar are too many for every picture
      madeOf = what, madeAt = millis() / 5000;
      const int32_t today = dayNumber(m.tm_year + 1900, m.tm_mon + 1, m.tm_mday);
      u.make(t, what, demo || offSince >= 0 ? Week::N : (rtcS() - bootS) / Week::S, [&](int ago, int& day, int& q) {
        const time_t s = now - (time_t)ago * Week::S;
        struct tm d;
        localtime_r(&s, &d);
        day = today - dayNumber(d.tm_year + 1900, d.tm_mon + 1, d.tm_mday), q = d.tm_hour * 4 + d.tm_min / 15;
      });
    }
    const Range* band = u.before;
    float* line = u.today;
    if (has(what) && what != LOUD) line[at] = val[what];  // a level of half a second says little about the quarter of an hour
    float lo = NAN, hi = NAN;
    int known = 0;
    auto wider = [&](float v) { if (isnan(v)) return; if (isnan(lo) || v < lo) lo = v; if (isnan(hi) || v > hi) hi = v; };
    for (int q = 0; q < 96; q++) {
      known += band[q].n > 0;
      wider(band[q].lo), wider(band[q].hi), wider(line[q]);
    }
    ui::text(g, "Today", x, 27, col::text);
    if (isnan(lo)) { ui::text(g, "Nothing measured", x + w / 2, y + 28, col::dim, 1, ui::C); return; }
    const float is = line[at];
    if (band[at].n && has(what) && !isnan(is)) {
      const float d = conv(what, is) - conv(what, band[at].mean);
      static const float SAME[] = {0.5f, 2, 1, 60, 20, 0.5f, 5};
      const String s = fabsf(is - band[at].mean) < SAME[what] ? String("as usual") : String(fabsf(d), digits(what)) + " " + unit(what) + (d > 0 ? " more than usual" : " less than usual");
      ui::text(g, s, SCREEN_W - 8, 27, col::dim, 1, ui::R);
    }
    static const float LEAST[] = {2, 8, 4, 200, 50, 2, 20};
    float a = conv(what, lo), b = conv(what, hi);
    const float least = fabsf(conv(what, LEAST[what]) - conv(what, 0));
    if (b - a < least) { const float c = (a + b) / 2; a = c - least / 2, b = c + least / 2; }
    const float pad = (b - a) * 0.06f, step = niceStep(b - a + 2 * pad, 4);
    a -= pad, b += pad;
    auto py = [&](float v) { return y + h - 1 - (int)((h - 1) * (conv(what, v) - a) / (b - a)); };
    auto px = [&](int q) { return x + w * q / 96; };
    const uint16_t c = what == TEMP || what == INSIDE || what == CO2 ? color : colorOf(what);
    for (int q = 0; q < 96; q++) if (band[q].n) g.fillRect(px(q), py(band[q].hi), px(q + 1) - px(q), py(band[q].lo) - py(band[q].hi) + 1, ui::blend(col::bg, c, 60));
    const int dg = step < 0.1f ? 2 : step < 1 ? 1 : 0;
    for (float f = ceilf(a / step) * step; f <= b; f += step) {
      const int gy = y + h - 1 - (int)((h - 1) * (f - a) / (b - a));
      for (int i = x; i < x + w; i += 4) g.drawPixel(i, gy, col::line);
      ui::text(g, what == LIGHT && f >= 10000 ? String(f / 1000, 0) + "k" : String(fabsf(f) < step / 100 ? 0.0f : f, dg), x - 5, gy - 4, col::dim, 0, ui::R);
    }
    g.drawFastHLine(x, y + h, w, col::line);
    static const char* const H[] = {"12 AM", "6 AM", "12 PM", "6 PM"};
    for (int i = 0; i < 4; i++) {
      g.drawFastVLine(px(i * 24), y + h, 3, col::line);
      ui::text(g, ui::hours24 ? String(i * 6) + ":00" : String(H[i]), i ? px(i * 24) : x - 4, y + h + 5, col::dim, 0, i ? ui::C : ui::L);
    }
    for (int q = 1; q < 96; q++) {
      if (band[q].n && band[q - 1].n) g.drawLine(px(q - 1), py(band[q - 1].mean), px(q), py(band[q].mean), ui::blend(col::bg, c, 170));
      if (!isnan(line[q]) && !isnan(line[q - 1])) { const int y0 = py(line[q - 1]), y1 = py(line[q]); g.drawLine(px(q - 1), y0, px(q), y1, col::text); g.drawLine(px(q - 1), y0 + 1, px(q), y1 + 1, col::text); }
    }
    if (!isnan(line[at])) { g.fillSmoothCircle(px(at), py(line[at]), 5, col::bg); g.fillSmoothCircle(px(at), py(line[at]), 3, col::text); }
    if (!known) ui::text(g, "Tomorrow it shows what is usual", x + w / 2, y + 4, col::dim, 1, ui::C);
  }

  const char* otherUnit() const { return what == TEMP || what == INSIDE ? metric ? "Show F" : "Show C" : what == PRESS ? metric ? "Show inHg" : "Show hPa" : ""; }
  static const char* yearName(int s) { static const char* const N[] = {"30 days", "90 days", "1 year"}; return N[s]; }
  // One column for each day, from the lowest to the highest. A year has more days than columns, so there some share one
  void yearDraw(TFT_eSprite& g) {
    const Year& t = *Y();
    if (!has(what) && t.oldest(what) < 0) nextChannel();
    static const int DAYS_[] = {30, 90, Year::N};
    const int days = DAYS_[yearSpan], x = 42, w = 270, y = 46, h = 80;
    float lo = NAN, hi = NAN, sum = 0;
    int n = 0;
    for (int a = 0; a < days; a++) {
      const Range r = t.at(what, a);
      if (!r.n) continue;
      if (isnan(lo) || r.lo < lo) lo = r.lo;
      if (isnan(hi) || r.hi > hi) hi = r.hi;
      sum += r.mean;
      n++;
    }
    ui::text(g, yearName(yearSpan), x, 27, col::text);
    if (!n) { ui::text(g, "Nothing measured", x + w / 2, y + 28, col::dim, 1, ui::C); return; }
    ui::text(g, num(what, lo) + " to " + num(what, hi) + " " + unit(what), SCREEN_W - 8, 27, col::dim, 1, ui::R);
    static const float LEAST[] = {2, 8, 4, 200, 50, 2, 20};
    float a = conv(what, lo), b = conv(what, hi);
    const float least = fabsf(conv(what, LEAST[what]) - conv(what, 0));
    if (b - a < least) { const float m = (a + b) / 2; a = m - least / 2, b = m + least / 2; }
    const float pad = (b - a) * 0.06f, step = niceStep(b - a + 2 * pad, 4);
    a -= pad, b += pad;
    auto py = [&](float shownV) { return y + h - 1 - (int)((h - 1) * (shownV - a) / (b - a)); };
    const int dg = step < 0.1f ? 2 : step < 1 ? 1 : 0;
    for (float f = ceilf(a / step) * step; f <= b; f += step) {
      g.drawFastHLine(x, py(f), w, col::panel2);
      ui::text(g, what == LIGHT && f >= 10000 ? String(f / 1000, 0) + "k" : String(fabsf(f) < step / 100 ? 0.0f : f, dg), x - 5, py(f) - 4, col::dim, 0, ui::R);
    }
    g.drawFastHLine(x, y + h, w, col::line);
    int px = -1, qy = 0;
    for (int k = 0; k < days; k++) {
      const Range r = t.at(what, days - 1 - k);
      const int from = x + w * k / days, to = max(from + 1, x + w * (k + 1) / days - (yearSpan < 2));
      if (!r.n) { px = -1; continue; }
      const int top = py(conv(what, r.hi)), low = py(conv(what, r.lo)), mid = py(conv(what, r.mean));
      for (int q = top; q <= low; q++) {
        const float v = r.hi + (r.lo - r.hi) * (low > top ? (float)(q - top) / (low - top) : 0);
        const uint16_t c = what == TEMP || what == INSIDE ? tempColor(v) : what == CO2 ? freshness(v).mood == BAD ? col::bad : freshness(v).mood == NOTE ? col::warn : LEAF : colorOf(what);
        g.drawFastHLine(from, q, to - from, ui::blend(col::bg, c, yearSpan ? 150 : 200));
      }
      const int cx = (from + to) / 2;
      if (px >= 0) g.drawLine(px, qy, cx, mid, col::text);
      else g.drawPixel(cx, mid, col::text);
      px = cx, qy = mid;
    }
    static const char* const MON[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    for (int k = 0, last = -99; k < days; k++) {  // the first of a month, and for 30 days every tenth day
      int yy, m, d;
      dateOf(t.newest - (days - 1 - k), yy, m, d);
      if (d != 1 && (yearSpan || d % 10 || d == 30)) continue;
      const int cx = x + w * k / days + w / days / 2;
      if (cx - last < 26 || cx > SCREEN_W - 18) continue;
      last = cx;
      ui::text(g, yearSpan ? String(MON[m - 1]) : String(MON[m - 1]) + " " + String(d), cx, y + h + 5, col::dim, 0, ui::C);
    }
  }
  // ---------------------------------------------------------------- what stands out, in words
  struct News { Ch about; Mood mood; String head, more; const char* id; };  // id: for Today, which only looks at some of them
  std::vector<News> news;
  uint32_t newsAt = 0;
  bool newsWeek = false;
  static String clockTime(int stepsAgo, int step) {  // 6:10 AM, Tue 6 AM, or how long ago
    if (!net::timeValid()) { const int m = stepsAgo * step / 60; return m < 100 ? String(m) + " min ago" : String((m + 30) / 60) + " h ago"; }
    const time_t now = time(nullptr), t = now - stepsAgo * step;
    struct tm m;
    localtime_r(&t, &m);
    static const char* const DAY[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    if (now - t <= 22 * 3600) return ui::clockText(m.tm_hour, m.tm_min);
    return String(DAY[m.tm_wday]) + " " + (ui::hours24 ? ui::clockText(m.tm_hour, 0) : String(m.tm_hour % 12 ? m.tm_hour % 12 : 12) + (m.tm_hour < 12 ? " AM" : " PM"));
  }
  static String length(int steps, int step) { const int m = steps * step / 60; return m < 90 ? String(m) + " minutes" : String((m + 30) / 60) + " hours"; }
  String colder(float by) const { return (metric ? String(fabsf(by), 1) + " C" : String(lroundf(fabsf(by) * 1.8f)) + " F") + (by < 0 ? " colder" : " warmer"); }
  String warmth(float v) const { return String(conv(TEMP, v), 0); }
  template <class T>
  void readNews(const T& t) {
    news.clear();
    const int S = T::S, enough = 7200 / S;
    auto say = [&](Ch c, Mood m, const String& head, const String& more, const char* id = "") { news.push_back({c, m, head, more, id}); };
    int known;
    if (measured()) {
      const Usual u = usual(L()->week, TEMP);
      if (strange(u, val[TEMP], 1.2f)) say(TEMP, NOTE, String(fabsf(val[TEMP] - u.mean) * (metric ? 1 : 1.8f), 1) + " " + unit(TEMP) + (val[TEMP] > u.mean ? " warmer than usual" : " colder than usual"), "At this time it mostly is " + warmth(u.mean) + " " + unit(TEMP), "odd");
    }
    if (const WasOpen w = newsWeek || !measured() ? WasOpen() : wasOpen(L()->day); w.from) {
      String a = clockTime(w.from, Day::S);
      const String b = clockTime(w.to, Day::S), head = !w.to ? "A window is open since " + a : !net::timeValid() ? "A window was open " + a : "";
      const int m = (w.from - w.to) * Day::S / 60;
      if (a.length() > 3 && a.substring(a.length() - 3) == b.substring(b.length() - 3) && a.endsWith("M")) a = a.substring(0, a.length() - 3);
      say(TEMP, m >= 30 ? NOTE : FINE, head.length() ? head : "A window was open from " + a + " to " + b, "It got " + colder(w.by) + " in " + length(w.from - w.to, Day::S), w.to ? "" : "open");
    }
    if (has(CO2)) {
      const int bad = lasting(t, CO2, T::N, [](float v) { return v > 1200; }, &known);
      const Airing a = airings(L()->day);
      if (known >= enough) {
        const String aired = a.n ? (newsWeek || a.n == 1 ? String("Aired") : a.n == 2 ? String("Aired twice, last") : "Aired " + String(a.n) + " times, last") + (net::timeValid() ? " at " : " ") + clockTime(a.from, Day::S) + (a.perHour > 1.5f ? ", quickly" : ", slowly") : lasting(L()->day, CO2, Day::N, [](float) { return true; }) > 600 ? String("No window was open in the last 24 hours") : String("No fresh air came in so far");
        if (bad * 8 > known) say(CO2, bad * 3 > known ? BAD : NOTE, "Stuffy for " + length(bad, S) + " of " + String((known * S + 1800) / 3600), aired, "co2");
        else say(CO2, FINE, "Mostly fresh air", aired);
      }
    }
    if (has(HUMID)) {
      const int wet = lasting(t, HUMID, T::N, [](float v) { return v > 60; }, &known), dry = lasting(t, HUMID, T::N, [](float v) { return v < 30; });
      if (known >= enough) {
        if (wet * 5 > known) say(HUMID, wet * 2 > known ? BAD : NOTE, "Damp for " + length(wet, S) + " of " + String((known * S + 1800) / 3600), "Over 60%. Air more, or heat a little", "humidity");
        else if (dry * 5 > known) say(HUMID, NOTE, "Dry for " + length(dry, S) + " of " + String((known * S + 1800) / 3600), "Under 30%. Hard on skin and throat", "humidity");
        else say(HUMID, FINE, "The humidity was fine", "Between 30 and 60% nearly all the time");
      }
      if (measured()) {
        const float now = waterGrams(val[TEMP], val[HUMID]), was = waterGrams(L()->day.at(TEMP, 60), L()->day.at(HUMID, 60));
        if (now - was > 1) say(HUMID, NOTE, String(100 * (now / was - 1), 0) + "% more water in the air", "Than two hours ago: cooking, a shower?");
        else if (was - now > 1) say(HUMID, FINE, String(100 * (1 - now / was), 0) + "% less water in the air", "Than two hours ago: drier air came in");
      }
    }
    const Ch warm = measured() ? TEMP : INSIDE;
    const Range r = range(t, warm, T::N);
    if (r.n >= enough) say(warm, FINE, warmth(r.lo) + " to " + warmth(r.hi) + " " + unit(warm) + (warm == TEMP ? "" : " inside the case"), "Low " + clockTime(r.loAge, S) + ", high " + clockTime(r.hiAge, S));
    if (has(LIGHT) && !newsWeek) {
      const Spell s = darkest(L()->day, Day::N);
      if (s.from - s.to > 60) say(LIGHT, FINE, "Dark for " + length(s.from - s.to, Day::S), "From " + clockTime(s.from, Day::S) + " to " + clockTime(s.to, Day::S));
    }
    if (has(LOUD)) {
      const Range l = range(t, LOUD, T::N);
      if (l.n >= enough) say(LOUD, FINE, "Loudest " + clockTime(l.hiAge, S) + ", about " + num(LOUD, l.hi) + " dB", "Quietest " + clockTime(l.loAge, S) + ", about " + num(LOUD, l.lo) + " dB");
    }
    if (has(PRESS)) {
      const Range p = range(t, PRESS, T::N);
      if (p.n >= enough && p.hi - p.lo > 3) say(PRESS, FINE, "Pressure " + num(PRESS, p.lo) + " to " + num(PRESS, p.hi) + " " + unit(PRESS), p.loAge < p.hiAge ? "Lower now than " + clockTime(p.hiAge, S) : "Higher now than " + clockTime(p.loAge, S));
    }
    std::stable_sort(news.begin(), news.end(), [](const News& a, const News& b) { return a.mood > b.mood; });
  }
  const std::vector<News>& newsNow() {
    if (!newsAt || millis() - newsAt > 60000) { newsAt = millis() | 1; if (newsWeek) readNews(L()->week); else readNews(L()->day); }
    return news;
  }
  void newsDraw(TFT_eSprite& g) {
    const auto& l = newsNow();
    if (l.empty()) { ui::message(g, "Too early to say", "After two hours it tells\nwhat was special.", color); return; }
    const int n = min<int>(l.size(), 4), h = n == 4 ? 29 : 36;
    for (int i = 0; i < n; i++) {
      const News& x = l[i];
      const int y = 26 + i * h;
      const uint16_t c = x.mood == FINE ? colorOf(x.about) : moodColor(x.mood);
      g.fillRoundRect(8, y + 2, 4, h - 6, 2, c);
      ui::text(g, ui::fit(g, x.head, SCREEN_W - 30), 20, y - 1, x.mood == FINE ? col::text : c);
      ui::text(g, ui::fit(g, x.more, SCREEN_W - 30), 20, y + 13, col::dim);
    }
  }
  static int secondsToday() {
    const time_t now = time(nullptr);
    struct tm m;
    localtime_r(&now, &m);
    return m.tm_hour * 3600 + m.tm_min * 60 + m.tm_sec;
  }
  void nightDraw(TFT_eSprite& g) {
    static Night n;
    static uint32_t at = 0;
    if (at != (millis() / 3000 | 1) + demo * 1000000u) { at = (millis() / 3000 | 1) + demo * 1000000u; n = night(L()->day, secondsToday()); }
    if (!n.known) { ui::message(g, "Nothing to say yet", "Leave it on beside your bed.\nIt says how the air was.", color); return; }
    const Range& loud = n.r[LOUD];
    const uint16_t c = !n.air ? moodColor(n.mood[LOUD]) : n.score >= 85 ? col::good : n.score >= 60 ? col::warn : col::bad;
    if (n.air) ui::gauge(g, 58, 86, 48, 8, n.score / 100.0f, c, String(n.score), "of 100");
    else ui::gauge(g, 58, 86, 48, 8, constrain((loud.mean - 20) / 60, 0.02f, 1.0f), c, String(lroundf(loud.mean)), "dB");
    const int x = 120;
    ui::text(g, n.head, x, 28, c, 2);
    ui::text(g, n.soFar ? "so far" : clockTime(n.to, Day::S), SCREEN_W - 10, 29, col::dim, 1, ui::R);
    if (!n.soFar) ui::text(g, "until", SCREEN_W - 14 - ui::textW(g, clockTime(n.to, Day::S)), 29, col::dim, 1, ui::R);
    if (!n.air) {  // it only listened
      static const char* const WHAT[] = {"Average", "Quietest", "Loudest"};
      const String v[] = {"about " + String(lroundf(loud.mean)) + " dB", String(lroundf(loud.lo)) + " dB, " + clockTime(loud.loAge, Day::S), String(lroundf(loud.hi)) + " dB, " + clockTime(loud.hiAge, Day::S)};
      for (int i = 0; i < 3; i++) {
        ui::text(g, WHAT[i], x, 51 + i * 20, col::dim);
        ui::text(g, v[i], SCREEN_W - 10, 51 + i * 20, col::text, 1, ui::R);
      }
      ui::text(g, n.advice, x, 118, col::dim);
      return;
    }
    const int step = n.word[TEMP] && n.word[HUMID] && n.word[CO2] && n.word[LOUD] ? 17 : 20;
    int y = step < 20 ? 48 : 50;
    for (Ch k : {TEMP, HUMID, CO2, LOUD}) {
      if (!n.word[k]) continue;
      const Range& r = n.r[k];
      auto brief = [&](float v) { return String(lroundf(conv(k, v))); };
      ui::text(g, k == CO2 ? "up to " + brief(r.hi) + " ppm" : k == LOUD ? "about " + brief(r.lo) + " to " + brief(r.hi) + " dB" : brief(r.lo) + " to " + brief(r.hi) + (k == HUMID ? "%" : " " + String(unit(k))), x, y, col::text);
      ui::text(g, n.word[k], SCREEN_W - 10, y, n.mood[k] == FINE ? col::good : moodColor(n.mood[k]), 1, ui::R);
      y += step;
    }
    ui::text(g, n.advice, x, 118, col::dim);
  }
  // For the app Today: the same as the pages say, in pieces, as the last two take a while
  void tell(digest::Air& a, int part) {
    if (demo) endDemo();
    if (!ready()) return;
    if (part == 0) {
      a.sensor = chips.count() > 0, a.looking = searching(), a.ears = ears;
      a.feel = comfort(measured() ? val[TEMP] : NAN, val[HUMID]);
      a.fresh = freshness(val[CO2]);
      a.sky = has(PRESS) ? outlook(weatherNow().change, sea()) : Say{"", "", FINE};
      a.ppm = has(CO2) ? lroundf(val[CO2]) : 0;
      strlcpy(a.temp, has(TEMP) ? (warmth(val[TEMP]) + " " + unit(TEMP)).c_str() : "", sizeof a.temp);
      strlcpy(a.humid, has(HUMID) ? (num(HUMID, val[HUMID]) + "%").c_str() : "", sizeof a.humid);
    } else if (part == 1) {
      digest::Night& to = a.night;
      to = digest::Night();
      if (!net::timeValid()) return;
      const Night n = night(L()->day, secondsToday());
      const Range &t = n.r[TEMP], &h = n.r[HUMID], &l = n.r[LOUD];
      to.known = n.known, to.soFar = n.soFar, to.air = n.air, to.score = n.score, to.advice = n.advice;
      to.word = n.head, to.noiseWord = n.word[LOUD] ? n.word[LOUD] : "", to.noise = n.mood[LOUD];
      to.mood = n.score >= 85 ? FINE : n.score >= 60 ? NOTE : BAD;  // as the page paints it
      if (n.word[LOUD]) to.dB = lroundf(l.mean), strlcpy(to.loud, ("Loudest " + clockTime(l.hiAge, Day::S) + ", about " + num(LOUD, l.hi) + " dB").c_str(), sizeof to.loud);
      auto both = [](const String& a, const String& b) { return a == b ? a : a + " to " + b; };
      if (n.word[TEMP] && n.word[HUMID]) strlcpy(to.range, (both(warmth(t.lo), warmth(t.hi)) + " " + unit(TEMP) + ", " + both(num(HUMID, h.lo), num(HUMID, h.hi)) + "%").c_str(), sizeof to.range);
    } else {
      a.open = a.odd = a.co2 = a.humidity = digest::Note();
      const bool was = newsWeek;
      if (was) newsWeek = false, newsAt = 0;
      for (auto& x : newsNow()) {
        digest::Note* to = !strcmp(x.id, "open") ? &a.open : !strcmp(x.id, "odd") ? &a.odd : !strcmp(x.id, "co2") ? &a.co2 : !strcmp(x.id, "humidity") ? &a.humidity : nullptr;
        if (!to) continue;
        to->mood = x.mood;
        strlcpy(to->text, x.head.c_str(), sizeof to->text), strlcpy(to->more, x.more.c_str(), sizeof to->more);
      }
      if (was) newsWeek = true, newsAt = 0;
    }
  }
  void outlookDraw(TFT_eSprite& g) {
    const Weather& w = weatherNow();
    const float level = sea(), p = isnan(level) ? val[PRESS] : level;
    const Say s = outlook(w.change, level);
    // the dial. Without the height of this place it is centred on what is measured
    const float mid = isnan(level) ? roundf(val[PRESS] / 5) * 5 : 1013, part = constrain((p - mid) / 60 + 0.5f, 0.0f, 1.0f);
    const int cx = 66, cy = 84, r = 50;
    for (int k = 0; k < 27; k++) {
      const int from = 45 + k * 10;
      const float f = k / 26.0f;
      g.drawArc(cx, cy, r, r - 8, from, from + 8, f <= part ? ui::blend(rgb(96, 165, 250), rgb(250, 204, 21), 255 * f) : col::panel2, col::bg);
    }
    const float a = (45 + 270 * part) * DEG_TO_RAD;
    g.drawWideLine(cx - sinf(a) * 28, cy + cosf(a) * 28, cx - sinf(a) * 40, cy + cosf(a) * 40, 4, col::text);
    ui::text(g, metric ? String(lroundf(p)) : num(PRESS, p), cx, cy - 13, col::text, 3, ui::C);
    ui::text(g, unit(PRESS), cx, cy + 10, col::dim, 1, ui::C);
    ui::text(g, isnan(level) ? "measured here" : "at sea level", cx, cy + 40, col::dim, 0, ui::C);
    const int tx = 132;
    if (isnan(w.change)) {
      ui::text(g, "Still watching the air", tx, 34, col::text, 2);
      ui::text(g, "The outlook needs about an", tx, 56, col::dim);
      ui::text(g, "hour of air pressure.", tx, 73, col::dim);
      ui::bar(g, tx, 98, SCREEN_W - tx - 12, 8, w.minutes / 50.0f, color);
      ui::text(g, String(min(w.minutes, 50)) + " of 50 minutes", tx, 112, col::dim);
      return;
    }
    ui::text(g, ui::fit(g, s.word, SCREEN_W - tx - 6, 2), tx, 30, moodColor(s.mood), 2);
    arrow(g, tx + 10, 62, 9, w.change / 5, SKY);
    ui::text(g, s.why, tx + 28, 49, col::text);
    const float ch = metric ? w.change : w.change / 33.8639f;
    ui::text(g, String(ch > 0 ? "+" : "") + String(ch, metric ? 1 : 2) + " " + unit(PRESS) + " in 3 hours", tx + 28, 66, col::dim);
    // the last 24 hours, one bar for each
    const int bx = tx, bw = SCREEN_W - tx - 12, by = 90, bh = 36;
    const Range all = range(L()->day, PRESS, Day::N);
    const float lo = all.lo - 0.5f, hi = max(all.hi, all.lo + 3) + 0.3f;
    for (int k = 0; k < 24; k++) {
      float sum = 0;
      int n = 0;
      for (int i = 0; i < 30; i++) { const float v = L()->day.at(PRESS, (23 - k) * 30 + i); if (!isnan(v)) sum += v, n++; }
      const int x = bx + bw * k / 24, h = n ? max(2, (int)(bh * (sum / n - lo) / (hi - lo))) : 1;
      g.fillRect(x, by + bh - h, bw / 24 - 1, h, n ? ui::blend(ui::blend(col::bg, SKY, 90), SKY, k * 255 / 23) : col::panel2);
    }
    ui::text(g, w.moved ? "24 hours, stairs left out" : "the last 24 hours", bx, by + bh + 4, col::dim, 0);
  }

  void heightDraw(TFT_eSprite& g) {
    const float m = isnan(lift) ? 0 : lift;
    ui::ease(shown, m, 250);
    const float v = metric ? shown : shown * 3.28084f;
    // a wall with a storey every three metres slides past
    const int wx = 14, wy = 30, ww = 78, wh = 110;
    g.fillRoundRect(wx, wy, ww, wh, 6, col::panel);
    const float px = 9;  // pixels for one metre
    for (int f = floorf((shown - 7) / 3); f <= ceilf((shown + 7) / 3); f++) {
      const int y = wy + wh / 2 + 12 + lroundf((shown - f * 3) * px);
      if (y > wy + 2 && y < wy + wh - 3) g.fillRect(wx + 1, y, ww - 2, 2, f ? col::line : color);
      for (int k = 0; k < 2; k++) {
        const int a = max(y - 21, wy + 3), b = min(y - 8, wy + wh - 4);
        if (b > a) g.fillRect(wx + 12 + k * 40, a, 14, b - a, ui::blend(col::panel, SUN, (f * 7 + k * 5) % 3 ? 40 : 110));
      }
    }
    g.fillSmoothCircle(wx + ww / 2, wy + wh / 2 - 6, 4, col::text, col::panel);
    g.fillSmoothRoundRect(wx + ww / 2 - 4, wy + wh / 2, 9, 12, 3, col::text, col::panel);
    const int tx = 106;
    const String s = (v > 0.05f ? "+" : "") + String(v, metric ? 1 : 0);
    ui::text(g, s == "-0" || s == "-0.0" ? "0" : s, tx, 32, col::text, 3);
    ui::text(g, metric ? "m" : "ft", tx + 4 + ui::textW(g, s, 3), 39, col::dim);
    const int floors = lroundf(m / 3);
    ui::text(g, fabsf(m) < 1.2f ? String("Where you set zero") : floors ? String(abs(floors)) + (abs(floors) == 1 ? " floor " : " floors ") + (floors > 0 ? "up" : "down") : String(m > 0 ? "A little higher" : "A little lower"), SCREEN_W - 12, 39, color, 1, ui::R);
    float lo = -1.5f, hi = 1.5f;
    for (int i = 0; i < steps.n; i++) lo = min(lo, steps.at(i) - 0.5f), hi = max(hi, steps.at(i) + 0.5f);
    steps.draw(g, tx, 64, SCREEN_W - tx - 10, 56, lo, hi, color);
    ui::text(g, String(metric ? hi : hi * 3.28084f, 0) + (metric ? " m" : " ft"), tx + 2, 66, col::dim, 0);
    ui::text(g, "From the air pressure. The weather", tx, 126, col::dim, 0);
    ui::text(g, "shifts it slowly: set zero again.", tx, 136, col::dim, 0);
  }

  struct Row { const char* name; const char* what; String now; bool ok; };
  void plugsDraw(TFT_eSprite& g) {
    std::vector<Row> rows;
    if (demo && addOn()) {
      rows.push_back({"SCD4x", about(SCD4X).what, "762 ppm", true});
      rows.push_back({"BME280", about(BME280).what, metric ? "1009.3 hPa" : "29.80 inHg", true});
      rows.push_back({"BH1750", about(BH1750).what, "214 lux", true});
    } else if (!demo) for (auto& c : chips.chip) {
      if (c.kind == NO_CHIP) continue;
      String s = "waking up";
      if (c.goodAt) for (Ch k : {CO2, PRESS, TEMP, LIGHT}) if (!isnan(c.v[k])) { s = num(k, c.v[k]) + " " + unit(k); break; }
      rows.push_back({about(c.kind).name, about(c.kind).what, s, c.goodAt && !c.misses});
    }
    if (rows.empty()) {
      ui::text(g, "How to plug in a sensor", 12, 29, col::text, 2);
      static const char* const T[] = {"Get a small sensor board with a Qwiic or", "STEMMA QT socket, and its cable.", "Plug it into the side, nearer to the knob.", "It shows up here by itself."};
      static const uint8_t N[] = {1, 0, 2, 3};
      for (int i = 0; i < 4; i++) {
        const int y = 50 + i * 17;
        if (N[i]) { g.fillSmoothCircle(19, y + 8, 7, ui::blend(col::panel, color, 90), col::bg); ui::text(g, String(N[i]), 20, y + 4, col::text, 0, ui::C); }
        ui::text(g, T[i], 34, y, col::text);
      }
      ui::text(g, "Good ones: BME280, SHT41, BMP390, SCD41", 34, 121, color);
      return;
    }
    for (size_t i = 0; i < rows.size() && i < 3; i++) {
      const int y = 28 + i * 38;
      g.fillRoundRect(8, y, SCREEN_W - 16, 35, 6, col::panel);
      g.fillSmoothCircle(22, y + 17, 4, rows[i].ok ? col::good : col::warn, col::panel);
      ui::text(g, rows[i].name, 36, y + 3, col::text, 2);
      ui::text(g, rows[i].what, 36, y + 19, col::dim, 1);
      ui::text(g, rows[i].now, SCREEN_W - 18, y + 3, rows[i].ok ? color : col::dim, 1, ui::R);
    }
    if (rows.size() > 3) ui::text(g, "and " + String((int)rows.size() - 3) + " more", SCREEN_W - 12, 142, col::dim, 0, ui::R);
  }

  void editDraw(TFT_eSprite& g) {
    static const char* const Q[] = {"", "What is the real temperature?", "What is the real humidity?", "How high up is this place?", "How warm is it in the room now?", "", "", "Warn above this temperature", "Warn below this temperature", "Warn above this humidity"};
    const char* why = editing >= TOO_WARM ? "It beeps and says so. It stays awake for this, so keep it on USB." : editing == HIGH_UP ? "Then the pressure reads like in the weather report. A map app knows it." : editing == FROM_CASE ? "It learns how much warmer the case is. Wait until it was on for 30 minutes." : "Put a good thermometer next to the sensor and wait a while.";
    ui::text(g, Q[editing], SCREEN_W / 2, 30, col::text, 2, ui::C);
    const String s = String(editV, inDegrees(editing) ? 1 : 0), u = editing == HIGH_UP ? metric ? "m" : "ft" : !inDegrees(editing) ? "%" : metric ? "C" : "F";
    g.setTextFont(6);
    const int w = g.textWidth(s), x = (SCREEN_W - w - 8 - ui::textW(g, u, 2)) / 2;
    large(g, s, x, 53, color);
    ui::text(g, u, x + w + 8, 80, col::dim, 2);
    ui::paragraph(g, editing == HUMID_FIX ? "Put a good hygrometer next to the sensor and wait a while." : why, 24, 107, SCREEN_W - 48, 2, col::dim);
  }

  void draw(TFT_eSprite& g) override {
    static const char* const T[] = {"Room", "Room history", "Day by day", "", "", "What stands out", "Last night", "Comfort", "Weather outlook", "Height", "Sensors plugged in", "", "Adjust", "Adjust", "Start again", "How loud it is"};
    const String title = page == DAYS || page == USUAL ? String(nameOf(what)) + ", " + unit(what) : String(page == YEAR ? nameOf(what) : page == NEWS ? newsWeek ? "The last 7 days" : "The last 24 hours" : T[page]);
    ui::header(g, title, color);
    if (ears && page < PAGES) micSign(g, 14 + ui::textW(g, title, 2));
    if (!L()) { ui::message(g, "Not enough memory", "Try Settings, Restart.", col::bad); ui::footer(g, "", ""); return; }
    const char* units = metric ? "Show F" : "Show C";
    switch (page) {
      case NOW: nowDraw(g); ui::footer(g, "Pages", units, "Back", "Adjust"); break;
      case GRAPH: {
        graphDraw(g);
        int k = 0;
        for (int c = 0; c < CHANNELS; c++) k += has((Ch)c);
        ui::footer(g, "Pages", spanName((span + 1) % 4), "Back", k > 1 ? "Next one" : "");
        break;
      }
      case DAYS: daysDraw(g); ui::footer(g, "Pages", otherUnit(), "Back", "Next one"); break;
      case USUAL: usualDraw(g); ui::footer(g, "Pages", otherUnit(), "Back", "Next one"); break;
      case YEAR: yearDraw(g); ui::footer(g, "Pages", yearName((yearSpan + 1) % 3), "Back", "Next one"); break;
      case NEWS: newsDraw(g); ui::footer(g, "Pages", newsWeek ? "24 hours" : "7 days", "Back", "Adjust"); break;
      case NIGHT: nightDraw(g); ui::footer(g, "Pages", measured() ? units : "", "Back", "Adjust"); break;
      case COMFORT: comfortDraw(g); ui::footer(g, "Pages", units, "Back", "Adjust"); break;
      case OUTLOOK: outlookDraw(g); ui::footer(g, "Pages", "", "Back", "Adjust"); break;
      case HEIGHT: heightDraw(g); ui::footer(g, "Pages", "Zero here", "Back", "Adjust"); break;
      case PLUGS: plugsDraw(g); ui::footer(g, "Pages", "Adjust"); break;
      case OPTIONS: opts.draw(g, color); ui::footer(g, "Choose", "Change"); return;
      case EDIT: editDraw(g); ui::footer(g, "Change", "Keep", "Undo", editing >= TOO_WARM ? "Off" : "Forget"); return;
      case WIPE: ui::message(g, "Forget the whole history?", "Seven days of curves are gone then.\nCorrections and units stay.", col::bad); ui::footer(g, "", "Forget it", "No, go back"); return;
      case LISTEN:
        ui::message(g, "Listen how loud it is?", "Every 15 seconds it listens for a second.\nOnly one number stays: about how loud it was.\nIt never records or keeps any sound.", VOICE);
        ui::footer(g, "", "Turn it on", "No, go back");
        return;
      default: return;
    }
    if (page != HEIGHT) dots(g);
  }

  // ---------------------------------------------------------------- commands
  const char* help() override {
    return "now | history <temp|humidity|pressure|co2|light|inside|loud> <hours, 1 to 168> | sensors | units <c|f> | correct <temp|humidity> <real value now, in C or %, or off> | height <metres above the sea|off> | warn <warm|cold|damp> <C, or %, or off> | asleep <on|off> | listen <on|off> | zero | stream <seconds|off> | days <what> | page <1-11> | night | facts <day|week> | year <what> | clear yes";
  }
  static void put(JsonDocument& d, const char* k, float v, int digits) { if (!isnan(v)) d[k] = serialized(String(v, digits)); }
  void nowJson(JsonDocument& d) {  // always in C, %, hPa, ppm and lux. What nobody measures is left out
    if (net::timeValid()) d["time"] = (long)time(nullptr);
    put(d, "tempC", val[TEMP], 2);
    if (guessed()) d["tempGuessed"] = true;
    put(d, "humidity", val[HUMID], 1);
    put(d, "hPa", val[PRESS], 2);
    put(d, "seaHpa", sea(), 1);
    put(d, "co2", val[CO2], 0);
    put(d, "lux", val[LIGHT], val[LIGHT] < 10 ? 1 : 0);
    put(d, "caseC", val[INSIDE], 1);
    put(d, "loudDb", val[LOUD], 1);
    if (has(TEMP) && has(HUMID)) {
      put(d, "dewC", dewPoint(val[TEMP], val[HUMID]), 1);
      put(d, "feelsC", feelsLike(val[TEMP], val[HUMID]), 1);
    }
    if (measured()) d["comfort"] = comfort(val[TEMP], val[HUMID]).word;
    if (has(CO2)) d["air"] = freshness(val[CO2]).word;
    if (has(PRESS)) {
      const Weather& w = weatherNow();
      put(d, "hPaIn3h", w.change, 1);
      if (!isnan(w.change)) d["outlook"] = outlook(w.change, sea()).word;
      put(d, "climbedM", lift, 1);
    }
  }
  void tell(uint32_t now) {
    streamAt = now;
    if (!cmd::listening()) { stream = 0; return; }
    if (!L()) return;
    JsonDocument d;
    d["event"] = id;
    nowJson(d);
    cmd::event(d);
  }
  bool command(const String& verb, const String& args) override {
    if (verb == "demo") return demoPage(args.toInt());
    if (demo) endDemo();
    if (!ready()) { cmd::error("no memory for the history"); return true; }
    JsonDocument d;
    const int sp = args.indexOf(' ');
    const String a = sp < 0 ? args : args.substring(0, sp), b = sp < 0 ? String() : args.substring(sp + 1);
    if (verb == "now") {
      nowJson(d);
      if (searching()) d["searching"] = true;
      if (unsaved) d["notSaved"] = true;
      if (ears) d["listening"] = true;
      d["sensors"] = chips.count();
    } else if (verb == "history") {
      int c = 0;
      while (c < CHANNELS && a != idOf((Ch)c)) c++;
      const int hours = b.length() ? b.toInt() : 24;
      if (c == CHANNELS || hours < 1 || hours > 168) { cmd::error("history <temp|humidity|pressure|co2|light|inside|loud> <hours, 1 to 168>"); return true; }
      const bool wide = hours > 24;
      const int s = wide ? Week::S : Day::S, n = hours * 3600 / s;
      d["what"] = idOf((Ch)c);
      d["everyMinutes"] = s / 60;
      if (net::timeValid()) d["until"] = (long)time(nullptr);
      JsonArray v = d["values"].to<JsonArray>();  // oldest first, null = not known
      for (int i = n - 1; i >= 0; i--) {
        const float x = wide ? log->week.at((Ch)c, i) : log->day.at((Ch)c, i);
        if (isnan(x)) v.add(nullptr); else v.add(serialized(String(x, c == PRESS ? 2 : c == CO2 || c == LIGHT ? 0 : 1)));
      }
    } else if (verb == "year") {
      int c = 0;
      while (c < CHANNELS && args != idOf((Ch)c)) c++;
      if (c == CHANNELS) { cmd::error("year <temp|humidity|pressure|co2|light|inside|loud>"); return true; }
      if (!year || !year->newest) { cmd::error("the clock is not set yet, so it does not know the days"); return true; }
      const int from = year->oldest((Ch)c), dg = c == PRESS ? 2 : c == CO2 || c == LIGHT ? 0 : 1;
      int y, m, dd;
      dateOf(year->newest, y, m, dd);
      char b[16];
      snprintf(b, sizeof b, "%d-%02d-%02d", y, m, dd);
      d["what"] = idOf((Ch)c);
      d["lastDay"] = String(b);
      for (int k = 0; k < 3; k++) {  // oldest first, null = not known
        JsonArray v = d[k == 0 ? "low" : k == 1 ? "high" : "mean"].to<JsonArray>();
        for (int a = from; a >= 0; a--) {
          const Range r = year->at((Ch)c, a);
          if (!r.n) v.add(nullptr); else v.add(serialized(String(k == 0 ? r.lo : k == 1 ? r.hi : r.mean, dg)));
        }
      }
    } else if (verb == "facts" && (a == "" || a == "day" || a == "week")) {
      const bool was = newsWeek;
      newsWeek = a == "week";
      newsAt = 0;
      d["over"] = newsWeek ? "week" : "day";
      JsonArray v = d["facts"].to<JsonArray>();
      for (auto& x : newsNow()) {
        JsonObject o = v.add<JsonObject>();
        o["about"] = idOf(x.about);
        o["how"] = x.mood == BAD ? "bad" : x.mood == NOTE ? "look" : "fine";
        o["what"] = x.head;
        o["more"] = x.more;
      }
      newsWeek = was;
      newsAt = 0;
    } else if (verb == "days") {
      int c = 0;
      while (c < CHANNELS && args != idOf((Ch)c)) c++;
      if (c == CHANNELS) { cmd::error("days <temp|humidity|pressure|co2|light|inside|loud>"); return true; }
      d["what"] = idOf((Ch)c);
      JsonArray l = d["days"].to<JsonArray>();  // today first. Without the time: the last 24 hours, the 24 before ...
      for (int k = 0; k < 7; k++) {
        int from, to;
        stepsOf(k, net::timeValid() ? time(nullptr) : 0, from, to);
        const Range r = range(log->week, (Ch)c, to, from);
        JsonObject o = l.add<JsonObject>();
        o["daysAgo"] = k;
        if (!r.n) continue;
        const int dg = c == PRESS ? 2 : c == CO2 || c == LIGHT ? 0 : 1;
        o["low"] = serialized(String(r.lo, dg));
        o["high"] = serialized(String(r.hi, dg));
        o["mean"] = serialized(String(r.mean, dg));
        o["hours"] = serialized(String(r.n / 4.0f, 1));
      }
    } else if (verb == "sensors") {
      JsonArray l = d["sensors"].to<JsonArray>();
      for (auto& c : chips.chip) {
        if (c.kind == NO_CHIP) continue;
        JsonObject o = l.add<JsonObject>();
        o["name"] = about(c.kind).name;
        o["measures"] = about(c.kind).what;
        o["address"] = String("0x") + String(c.addr, HEX);
        if (c.goodAt) o["secondsAgo"] = (millis() - c.goodAt) / 1000; else o["waking"] = true;
        for (int k = 0; k < INSIDE; k++) if (!isnan(c.v[k])) o["raw"][idOf((Ch)k)] = serialized(String(c.v[k], 2));
      }
      if (searching()) d["searching"] = true;
    } else if (verb == "units" && (a == "c" || a == "f")) {
      metric = a == "c";
      shown = NAN;
      saveOptions();
      d["ok"] = true;
    } else if (verb == "correct" && (a == "temp" || a == "humidity") && b.length()) {
      const bool t = a == "temp", off = b == "off";
      const float to = b.toFloat();
      if (!off && !(t ? measured() : has(HUMID))) { cmd::error("no sensor measures that right now"); return true; }
      if (!off && !(t ? to > -40 && to < 60 : to >= 0 && to <= 100)) { cmd::error("that can't be right"); return true; }
      if (t) { tempFix = off ? 0 : constrain(tempFix + to - val[TEMP], -15.0f, 15.0f); afresh(TEMP); }
      else humidFix = off ? 0 : constrain(humidFix + to - val[HUMID], -30.0f, 30.0f);
      afresh(HUMID);
      corrected();
      readAt = 0;
      saveOptions();
      d["ok"] = true;
      d["added"] = serialized(String(t ? tempFix : humidFix, 1));
    } else if (verb == "asleep" && (args == "on" || args == "off")) {
      asleep = args == "on";
      saveOptions();
      d["ok"] = true;
    } else if (verb == "listen" && (args == "" || args == "on" || args == "off")) {
      if (args == "on" && !ears && cmd::byScript()) { cmd::error("an app cannot turn this on. You can: Room, hold the knob, Listen how loud it is"); return true; }
      if (args.length() && (args == "on") != ears) {
        setEars(!ears);
        if (page == OPTIONS) openOptions();
        if (ears) ui::toast("Room listens how loud it is", color, 3000);  // whoever is here should know, when it comes from far away
      }
      d["ok"] = true;
      d["on"] = ears;
      d["times"] = earStarts;
      d["startUs"] = earCost;
    } else if (verb == "height" && args.length()) {
      if (args != "off" && (args.toFloat() < -430 || args.toFloat() > 8900)) { cmd::error("height <metres above the sea>, or off"); return true; }
      metres = args == "off" ? NAN : args.toFloat();
      saveOptions();
      d["ok"] = true;
    } else if (verb == "warn" && (a == "warm" || a == "cold" || a == "damp") && b.length()) {
      const float to = b == "off" ? NAN : b.toFloat();
      if (a == "damp" ? to < 1 || to > 100 : to < -40 || to > 80) { cmd::error("that can't be right"); return true; }
      (a == "warm" ? warm.hi : a == "cold" ? warm.lo : damp.hi) = to;
      if (warm.lo > warm.hi - 1) (a == "warm" ? warm.lo : warm.hi) = NAN;
      warm.out = damp.out = false;
      saveOptions();
      d["ok"] = true;
      put(d, "warmerThanC", warm.hi, 1);
      put(d, "colderThanC", warm.lo, 1);
      put(d, "damperThan", damp.hi, 0);
    } else if (verb == "zero") {
      if (!has(PRESS)) { cmd::error("no pressure sensor is plugged in"); return true; }
      zero = quick.v;
      lift = 0;
      steps.clear();
      d["ok"] = true;
    } else if (verb == "stream") {
      stream = args == "off" ? 0 : constrain(args.toInt(), 1L, 3600L);
      streamAt = millis();
      d["ok"] = true;
      d["every"] = stream;
    } else if (verb == "page") {
      const int n = args.toInt();
      if (n < 1 || n > PAGES) { cmd::error("page 1 now, 2 history, 3 days, 4 a usual day, 5 year, 6 what stands out, 7 last night, 8 comfort, 9 outlook, 10 height, 11 sensors"); return true; }
      if (!isOpen(this)) { cmd::error("open room first"); return true; }
      if (!can((Page)(n - 1))) { cmd::error("no sensor for that page is plugged in, or the clock is not set"); return true; }
      page = (Page)(n - 1);
      d["ok"] = true;
    } else if (verb == "night") {
      if (!net::timeValid()) { cmd::error("the clock is not set yet"); return true; }
      const Night n = night(log->day, secondsToday());
      if (!n.known) { cmd::error("nothing was measured last night"); return true; }
      if (n.air) d["score"] = n.score;
      d["what"] = n.head;
      d["advice"] = n.advice;
      d["from"] = (long)(time(nullptr) - n.from * Day::S);
      d["to"] = (long)(time(nullptr) - n.to * Day::S);
      if (n.soFar) d["soFar"] = true;
      for (Ch k : {TEMP, HUMID, CO2, LOUD}) {
        if (!n.word[k]) continue;
        JsonObject o = d[idOf(k)].to<JsonObject>();
        o["low"] = serialized(String(n.r[k].lo, 1)), o["high"] = serialized(String(n.r[k].hi, 1)), o["mean"] = serialized(String(n.r[k].mean, 1));
        o["what"] = n.word[k];
      }
    } else if (verb == "clear") {
      if (args != "yes") { cmd::error("clear yes: forgets the whole history"); return true; }
      wipe();
      d["ok"] = true;
    } else return false;
    cmd::reply(d);
    return true;
  }

  // ---------------------------------------------------------------- invented data for pictures. The real history goes on afterwards
  struct Kept { float val[CHANNELS], shown, zero, lift, metres, humidFix, tempFix; bool metric, guess, ears; Ch what; int span; } kept;
  bool demoPage(int n) {
    constexpr int MAX = 27;
    if (n < 1 || n > MAX) { cmd::error("demo 1 to " + String(MAX)); return true; }
    if (demo) endDemo();
    fakeLog = (Log*)heap_caps_malloc(sizeof(Log), MALLOC_CAP_SPIRAM);
    if (!fakeLog) { cmd::error("no memory"); return true; }
    memcpy(kept.val, val, sizeof val);
    kept.shown = shown, kept.zero = zero, kept.lift = lift, kept.metres = metres, kept.humidFix = humidFix, kept.tempFix = tempFix, kept.metric = metric, kept.what = what, kept.span = span, kept.guess = guess, kept.ears = ears;
    demo = n;
    demoAt = millis();
    guess = false;
    ears = n > 22;
    metric = false;
    metres = 270;
    tempFix = -0.8f;
    humidFix = 0;
    fakeLog->day.clear(0);
    fakeLog->week.clear(0);
    const bool alone = !addOn();
    auto at = [&](float ago, float* x) {  // hours ago. A flat with a heater, two people and a front coming in
      const float hour = fmodf(19.5f - ago + 240, 24), sun = max(0.0f, sinf((hour - 7) / 10 * PI)) * (hour > 7 && hour < 17), home = hour > 17 || hour < 8 ? 1 : 0.25f;
      x[TEMP] = 20.4f + 1.9f * sinf((hour - 10) / 24 * TWO_PI) + 0.6f * sun + 0.12f * sinf(ago * 9) + 1.7f * sinf(ago / 26) * (1 + ago / 200);
      x[HUMID] = 43 + 5 * home - 4 * sun + 2.2f * sinf(ago * 0.7f) + 0.5f * sinf(ago * 11);
      x[PRESS] = 981.2f + (ago < 9 ? ago * 0.62f : 5.6f + 1.5f * sinf((ago - 9) / 11)) + 0.05f * sinf(ago * 17);
      x[CO2] = 520 + 620 * home * (0.7f + 0.2f * sinf(ago * 1.9f)) - (hour > 18.6f ? 200 : 0);
      x[LIGHT] = sun * 1800 + (hour > 17 && hour < 23 ? 214 : 0.3f);
      x[INSIDE] = 30.5f + 1.8f * sinf((hour - 10) / 24 * TWO_PI) + (hour > 18 ? 1.2f : 0);
      const float noise = 0.5f + 0.3f * sinf(ago * 47) + 0.2f * sinf(ago * 101);  // asleep, away, and a film in the evening
      x[LOUD] = !ears ? NAN : (hour < 7 || hour >= 23 ? 27 + 9 * noise * noise : hour < 8.5f || hour > 17 ? 44 + 15 * noise : 33 + 11 * noise) + (hour > 20 && hour < 22 ? 7 : 0) + (hour > 3.2f && hour < 3.25f ? 21 : 0);
      if (alone) for (int c = 0; c < INSIDE; c++) x[c] = NAN;
    };
    float x[CHANNELS];
    for (int a = Week::N - 1; a >= 0; a--) if (a < 300 || a > 340) {
      at(a / 4.0f, x);
      for (int c = 0; c < CHANNELS; c++) fakeLog->week.v[c][Week::N - 1 - a] = pack((Ch)c, x[c]);
    }
    const int from = n == 13 ? 14 : Day::N;
    for (int a = from - 1; a >= 0; a--) if (a < 330 || a > 390) {
      at(a / 30.0f, x);
      for (int c = 0; c < CHANNELS; c++) fakeLog->day.v[c][Day::N - 1 - a] = pack((Ch)c, x[c]);
    }
    at(0, val);
    if (n == 12) for (float& v : val) v = NAN;
    shown = NAN;
    skyAt = 0;
    what = n == 4 ? PRESS : n == 2 ? INSIDE : n == 21 ? CO2 : n > 22 ? LOUD : TEMP;
    span = n == 4 ? 3 : 2;
    steps.clear();
    lift = zero = NAN;
    static const Page P[] = {NOW, NOW, GRAPH, GRAPH, COMFORT, OUTLOOK, HEIGHT, PLUGS, PLUGS, OPTIONS, EDIT, NOW, OUTLOOK, EDIT, DAYS, NEWS, NEWS, YEAR, YEAR, USUAL, USUAL, NIGHT, NOW, GRAPH, NIGHT, NIGHT, LISTEN};
    page = P[n - 1];
    newsAt = 0;
    newsWeek = n == 17;
    if (page == YEAR || page == NOW) {
      yearSpan = n == 19 ? 2 : 0;
      if ((fakeYear = (Year*)heap_caps_malloc(sizeof(Year), MALLOC_CAP_SPIRAM))) {
        fakeYear->clear();
        const time_t t = net::timeValid() ? time(nullptr) : 1798680600;
        struct tm m;
        localtime_r(&t, &m);
        fakeYear->today(dayNumber(m.tm_year + 1900, m.tm_mon + 1, m.tm_mday));
        for (int a = 0; a < Year::N; a++) {
          if (a > 200 && a < 214) continue;
          const float mid = 22 + 3.6f * cosf((a - 160) / 365.0f * TWO_PI) + 1.1f * sinf(a * 0.41f) + 0.6f * sinf(a * 1.7f), w = 2.1f + 0.7f * sinf(a * 0.9f);
          Range r;
          r.lo = mid - w, r.hi = mid + w, r.mean = mid, r.n = 96;
          fakeYear->put(TEMP, a, r);
        }
      }
    }
    if (page == HEIGHT) {
      for (int i = 0; i < 150; i++) steps.push(i < 40 ? 0.1f * sinf(i) : i < 62 ? (i - 40) * 0.14f : i < 95 ? 3.05f + 0.1f * sinf(i) : i < 118 ? 3 + (i - 95) * 0.14f : 6.1f + 0.1f * sinf(i));
      shown = lift = steps.at(149);
    }
    if (page == OPTIONS) openOptions();
    if (page == EDIT) { editing = n == 14 ? TOO_WARM : TEMP_FIX; editV = n == 14 ? 78.5f : 70.5f; }
    if (!isOpen(this)) openApp(id);
    noteActivity();
    JsonDocument d;
    d["ok"] = true;
    d["pages"] = MAX;
    cmd::reply(d);
    return true;
  }
  void endDemo() {
    if (!demo) return;
    demo = 0;
    free(fakeLog);
    fakeLog = nullptr;
    free(fakeYear);
    fakeYear = nullptr;
    newsAt = 0;
    newsWeek = false;
    memcpy(val, kept.val, sizeof val);
    shown = kept.shown, zero = kept.zero, lift = kept.lift, metres = kept.metres, humidFix = kept.humidFix, tempFix = kept.tempFix, metric = kept.metric, what = kept.what, span = kept.span, guess = kept.guess, ears = kept.ears;
    for (float& v : val) v = NAN;  // from before the pictures: the next reading fills them
    readAt = 0;
    steps.clear();
    skyAt = 0;
    page = NOW;
  }
};
}  // namespace
static RoomApp& theRoom() { static RoomApp a; return a; }
App* roomApp() { return &theRoom(); }
String roomGlance(bool brief) {
  const RoomApp& a = theRoom();
  if (a.demo || !a.measured()) return "";
  return String(lroundf(a.conv(TEMP, a.val[TEMP]))) + " " + a.unit(TEMP) + (!brief && a.has(HUMID) ? "  " + String(lroundf(a.val[HUMID])) + "%" : String());
}
uint32_t roomPeekEvery() { return theRoom().peekEvery(); }
void roomPeek() { theRoom().peek(); }
void roomPeekFailed() { theRoom().peekFailed(); }
bool roomFileGood(const char* path, bool year) { return RoomApp::goodFile(path, year); }
void roomToday(digest::Air& to, int part) { theRoom().tell(to, part); }
float roomLux() { return theRoom().lux(); }
