// Battery: what is in it, how long it lasts, a day of history, its health over the months, the last charges, and turning the device off.
#include <LittleFS.h>
#include <esp_heap_caps.h>
#include <esp_sleep.h>
#include <soc/rtc.h>
#include <esp_private/esp_clk.h>
#include <time.h>
#include <algorithm>
#include "apps.h"
#include "battery_core.h"
#include "core_internal.h"
#include "room_core.h"
#include "today_core.h"

namespace {
// One value every 4 minutes for 24 hours, kept in memory that survives sleep and restarts.
// 0..100 is percent, +128 = USB was plugged in, 255 = asleep or off.
constexpr int SLOTS = 360, SLOT_S = 240;
struct History { uint32_t magic, last; uint8_t v[SLOTS]; };
RTC_NOINIT_ATTR History hist;
constexpr uint32_t MAGIC = 0xBA77E203;

// What each app took since the cable was pulled. In the same memory
struct Eater { char id[12]; float mah; uint32_t s; };
constexpr int EATERS = 14;
struct Eaten { uint32_t magic; Eater e[EATERS]; };
RTC_NOINIT_ATTR Eaten eaten;
constexpr uint32_t EATEN_MAGIC = 0xEA7E0001;

// The days and charges that are not in the file yet, 180 bytes. The file is written when a day or a charge is over, so about once a day
RTC_NOINIT_ATTR cell::Live live;
constexpr const char *BOOK = "/battery.bin", *BOOK_TMP = "/battery.tmp";
const char* const MON[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
uint32_t rtcNow() { return esp_clk_rtc_time() / 1000000; }
int64_t epochNow() { return net::timeValid() ? (int64_t)time(nullptr) : 0; }
int32_t dayAt(int64_t epoch) {  // the day it is then where this device is
  const time_t t = (time_t)epoch;
  struct tm m;
  localtime_r(&t, &m);
  return room::dayNumber(m.tm_year + 1900, m.tm_mon + 1, m.tm_mday);
}

String span(int min) {
  if (min < 55) return String(min) + " min";
  int h = (min + 5) / 60, m = (min + 5) % 60 / 10 * 10;
  if (min < 600) return m ? String(h) + " h " + String(m) + " min" : String(h) + (h == 1 ? " hour" : " hours");
  return String((min + 30) / 60) + " hours";
}

struct BatteryApp : App {
  BatteryApp() : App("battery", "Battery", "Charge, health, power off", Icon::Battery, rgb(163, 230, 53)) {}
  enum Page { NOW, PAST, APPS, HEALTH, MONTHS, CHARGES, FACTS, POWER, OFF } page = NOW;
  ui::List acts;
  ui::Trace trace;       // power use, one value every 4 s
  float use = NAN;       // the same, smoothed over about a minute, + is charging
  float level = 0;       // the fill moves softly
  uint32_t at = 0, openedAt = 0;
  bool wasUsb = false;
  room::LastDrop last;
  int range = 1;
  bool demo = false;
  uint32_t startedAt = 0, triedAt = 0;  // triedAt: when saving did not work
  bool begun = false;
  Eaten* demoEaten = nullptr;
  cell::Book* demoBook = nullptr;
  cell::Book* book = nullptr;  // a copy to look at, with what is not in the file yet
  uint32_t bookAt = 0;
  cell::Aging age;
  cell::Habits habit;
  int older = 0;               // the list of charges begins with this one
  bool metric = false;         // as chosen in Room
  Power fake;
  History* demoHist = nullptr;
  const History& shown() const { return demoHist ? *demoHist : hist; }
  const Power& p() const { return demo ? fake : power; }

  static uint32_t slotNow() { return esp_clk_rtc_time() / 1000000 / SLOT_S; }
  void note() {
    uint32_t s = slotNow();
    if (hist.magic != MAGIC || hist.last > s) { memset(hist.v, 255, sizeof hist.v); hist.magic = MAGIC; hist.last = s; }
    if (s - hist.last >= SLOTS) memset(hist.v, 255, sizeof hist.v);
    else for (uint32_t k = hist.last + 1; k <= s; k++) hist.v[k % SLOTS] = 255;
    hist.last = s;
    if (power.ok) hist.v[s % SLOTS] = constrain(power.percent, 0, 100) | (power.usb ? 128 : 0);
  }
  void background() override {
    if (at && millis() - at < 4000) return;
    const float dt = at ? min<uint32_t>(millis() - at, 10000) / 1000.0f : 0;
    at = max<uint32_t>(1, millis());  // not one later than now: a second look in the same moment would count ten seconds
    note();
    keep();
    if (demo || !power.ok) return;
    switch (last.feed(power.ok, power.usb, power.percent, power.mv)) {
      case room::LastDrop::LOW_NOW: case room::LastDrop::VERY_LOW:
        ui::toast("Battery at " + String(power.percent) + "%. Plug it in soon", power.percent > 5 ? col::warn : col::bad, 5000);
        sfx::tone(660, 120); sfx::tone(440, 200);
        break;
      case room::LastDrop::EMPTY: sleepNow(); return;  // everything gets saved. Else it would just stop a little later
      default: break;
    }
    if (eaten.magic != EATEN_MAGIC) { memset(&eaten, 0, sizeof eaten); eaten.magic = EATEN_MAGIC; }
    if (!power.usb && dt > 0) {
      const App* a = currentApp();
      if (power.ma < 0) eat(a ? a->id : "home", -power.ma * dt / 3600, dt);
    }
    if (power.usb != wasUsb) { wasUsb = power.usb; trace.clear(); use = NAN; }
    use = isnan(use) ? power.ma : use + (power.ma - use) * 0.12f;
    trace.push(abs(power.ma));
  }
  // ---------------------------------------------------------------- the long record
  void keep() {
    if (!begun) {
      begun = true;
      startedAt = millis();
      if (LittleFS.exists(BOOK_TMP)) LittleFS.remove(BOOK_TMP);  // the power went while it was saving. The one before is whole
      if (!live.whole() || live.lastS > rtcNow()) live.begin();
      if (live.taken) {  // it stopped between the last byte and the word that all is saved
        cell::Book* b = load();
        if (b && b->sum == live.taken) live.saved(rtcNow()); else live.taken = 0, live.seal();
        free(b);
      }
    }
    if (!power.ok) return;
    cell::Look n;
    n.s = rtcNow(), n.epoch = epochNow();
    n.percent = constrain(power.percent, 0, 100), n.ma = power.ma, n.fullMah = power.fullMah, n.leftMah = power.leftMah, n.warm = power.tempC;
    n.usb = power.usb, n.full = power.full || (power.usb && power.percent >= 100);
    if (live.look(n, dayAt)) memset(eaten.e, 0, sizeof eaten.e);  // it was charged: count from here
    if (live.waiting() && calm() && millis() - startedAt > 15000 && (!triedAt || millis() - triedAt > 3600000)) write();
  }
  // Writing to the flash stops everything for a moment, which the other apps must not feel
  static bool calm() {
    const App* a = currentApp();
    if (sfx::busy()) return false;
    for (const char* id : {"battery", "room", "settings", "clock", "lamp"}) if (a && !strcmp(a->id, id)) return true;
    return !a;
  }
  void sleeping() override {
    if (!begun) return;
    live.rest();
    // The memory for sleep keeps the rest, unless there will be no power for it
    const bool last = switchingOff() || (power.ok && !power.usb && power.percent <= 5 && rtcNow() - live.savedS > 3600);
    if (live.waiting() || last) write();
  }
  static bool whole(File& f, cell::Book* b) { return f && f.size() == sizeof(cell::Book) && f.read((uint8_t*)b, sizeof(cell::Book)) == sizeof(cell::Book) && b->whole(); }
  static cell::Book* load(const char* path = BOOK, bool* good = nullptr) {  // an empty one if there is none, or a broken one. nullptr: no memory
    cell::Book* b = (cell::Book*)heap_caps_malloc(sizeof(cell::Book), MALLOC_CAP_SPIRAM);
    if (!b) return nullptr;
    File f = LittleFS.exists(path) ? LittleFS.open(path, "r") : File();
    const bool fine = whole(f, b);
    if (f) f.close();
    if (!fine) b->clear();
    if (good) *good = fine;
    return b;
  }
  bool write() {
    cell::Book* b = load();
    if (!b) return false;
    const uint32_t s = rtcNow();
    live.into(*b, s, epochNow(), dayAt);
    b->seal();
    live.taken = b->sum;
    live.seal();
    File f = LittleFS.open(BOOK_TMP, "w");
    size_t n = 0;
    if (f) { n = f.write((const uint8_t*)b, sizeof(cell::Book)); f.close(); }
    free(b);
    const bool good = n == sizeof(cell::Book) && store::swap(BOOK_TMP, BOOK, n);
    if (good) live.saved(s);
    else { if (LittleFS.exists(BOOK_TMP)) LittleFS.remove(BOOK_TMP); live.taken = 0, live.seal(); }
    triedAt = good ? 0 : max<uint32_t>(1, millis());
    bookAt = 0;
    return good;
  }
  // What the pages and commands show
  int32_t today() const { return demo ? demoBook ? demoBook->newest() : 0 : net::timeValid() ? dayAt(epochNow()) : book ? book->newest() : 0; }
  const cell::Book* look(bool fresh = false) {
    if (demo && demoBook) return demoBook;
    if (demo) return nullptr;
    if (book && bookAt && !fresh && millis() - bookAt < 60000) return book;
    free(book);
    book = load();
    if (!book) return nullptr;
    if (live.whole()) live.into(*book, rtcNow(), epochNow(), dayAt);
    think(*book);
    bookAt = max<uint32_t>(1, millis());
    return book;
  }
  void think(const cell::Book& b) { age = cell::aging(b, today(), p().designMah), habit = cell::habits(b, today()); }
  void forgetBook() { free(book); book = nullptr; bookAt = 0; }

  static void eat(const char* id, float mah, float s) {
    Eater* to = nullptr;
    for (auto& e : eaten.e) if (e.s && !strncmp(e.id, id, sizeof e.id - 1)) to = &e;
    if (!to) {  // a new one takes the place of the one that took least
      to = &eaten.e[0];
      for (auto& e : eaten.e) if (e.mah < to->mah) to = &e;
      memset(to, 0, sizeof *to);
      strlcpy(to->id, id, sizeof to->id);
    }
    to->mah += mah;
    to->s += lroundf(s);
  }
  int hungry(const Eater** out) const {  // the most first
    int n = 0;
    const Eaten& all = demoEaten ? *demoEaten : eaten;
    if (all.magic != EATEN_MAGIC) return 0;
    for (auto& e : all.e) if (e.s >= 20 && e.mah > 0) out[n++] = &e;
    std::sort(out, out + n, [](const Eater* a, const Eater* b) { return a->mah > b->mah; });
    return n;
  }
  static String nameOf(const Eater& e) {
    if (!strcmp(e.id, "home")) return "Home screen";
    if (const App* a = findApp(e.id)) return a->title;
    for (const std::vector<App*>* l : {(const std::vector<App*>*)&apps, &scripts::all()}) for (const App* a : *l) if (!strncmp(a->id, e.id, sizeof e.id - 1)) return a->title;  // only the first letters of a long name are kept
    return e.id;
  }
  void appsDraw(TFT_eSprite& g) {
    const Eater* e[EATERS];
    const int n = hungry(e);
    if (!n) { ui::message(g, "Nothing to compare yet", p().usb ? "It counts while the cable is out." : "Use a few apps, then look again.", color); return; }
    float all = 0;
    for (int i = 0; i < n; i++) all += e[i]->mah;
    ui::text(g, "Since it was charged", 10, 27, col::text);
    ui::text(g, "from full", SCREEN_W - 10, 27, col::dim, 1, ui::R);
    for (int i = 0; i < min(n, 5); i++) {
      const int y = 46 + i * 19, ma = lroundf(e[i]->mah * 3600 / e[i]->s);
      ui::text(g, ui::fit(g, nameOf(*e[i]), 92), 10, y, i ? col::dim : col::text);
      const uint16_t c = ma < 100 ? col::good : ma < 220 ? col::warn : col::bad;
      ui::bar(g, 106, y + 5, 88, 7, e[i]->mah / e[0]->mah, c);
      ui::text(g, String(lroundf(e[i]->mah * 100 / all)) + "%", 230, y, col::text, 1, ui::R);
      if (ma > 0 && p().fullMah) ui::text(g, span(min(p().fullMah * 60 / ma, 6000)), SCREEN_W - 10, y, col::dim, 1, ui::R);
    }
  }
  void enter() override {
    if (!demo) page = first;
    first = NOW;
    openedAt = millis();
    level = 0;
    older = 0;
    bookAt = 0;
    JsonDocument j;
    metric = store::load("/room.json", j) && (j["metric"] | false);
    acts.clear();
    acts.add("Sleep", "side button wakes it");
    acts.add("Power off", "only USB wakes it", col::bad);
  }
  Page first = NOW;
  void startAt(const char* p) override { first = strcmp(p, "facts") ? NOW : FACTS; }
  void exit() override { endDemo(); acts.clear(); forgetBook(); leds::off(); }
  int fps() override { return page == NOW ? 24 : 10; }

  void loop(const Input& in) override {
    if (demo && in.any()) { endDemo(); page = NOW; return; }
    if (page <= FACTS) {
      if (in.turn) { int was = page; page = (Page)constrain(page + in.turn, NOW, lastPage()); older = 0; if (page != was) sfx::tick(); }
      if (in.back) { goHome(); return; }
      if (in.click && page == PAST) { range = (range + 1) % 4; sfx::tick(); }
      else if (in.click && page == CHARGES && moreCharges()) { older = older + ROWS < charges() ? older + ROWS : 0; sfx::tick(); }
      else if (in.click) { page = POWER; acts.sel = 0; sfx::tick(); }
      return;
    }
    if (page == POWER) {
      if (in.back) { page = NOW; return; }
      int c = acts.handle(in);
      if (c == 0) sleepNow();
      if (c == 1) { page = OFF; openedAt = millis(); }
      return;
    }
    if (in.back) page = POWER;
    else if (in.click && millis() - openedAt > 700) {  // a double click must not turn it off
      if (p().usb) sfx::err(); else powerOff();
    }
  }

  // ---------------------------------------------------------------- words
  const char* state() const { return p().full ? "Full" : p().charging ? "Charging" : p().usb ? "On USB power" : "On battery"; }
  // Percent an hour while it is awake on battery, from the hours that are written down. NAN = not enough yet
  float usual(int slots = SLOTS) const {
    uint8_t v[SLOTS];
    const History& h = shown();
    if (h.magic != MAGIC && !demo) return NAN;
    for (int i = 0; i < slots; i++) v[i] = h.last + 1 < (uint32_t)(slots - i) ? 255 : h.v[(h.last + SLOTS * 2 - slots + 1 + i) % SLOTS];
    return room::drain(v, slots, SLOT_S);
  }
  int minutes(bool* byHabit = nullptr) const {  // left, or until full. -1 = cannot say yet
    float ma = demo ? p().ma : use;
    if (!p().usb && (isnan(ma) || ma >= -5 || !p().fullMah)) {  // the chip does not say what it uses now, the last day does
      const float per = usual();
      if (byHabit) *byHabit = true;
      return isnan(per) ? -1 : min(6000.0f, p().percent * 60 / per);
    }
    if (isnan(ma) || !p().fullMah) return -1;
    if (!p().usb) return ma < -5 ? min<int>(p().leftMah * 60 / -ma, 6000) : -1;
    if (!p().charging || p().full || ma < 20) return -1;
    float need = max(0, p().fullMah - p().leftMah), last = p().fullMah * 0.2f;  // the last fifth goes in slower
    return min(6000.0f, (max(0.0f, need - last) + min(need, last) * 1.8f) * 60 / ma);
  }
  const char* pace() const {
    int ma = abs(p().ma);
    return p().usb ? p().charging ? ma > 700 ? "charging fast" : ma > 200 ? "charging" : "charging slowly" : "running on USB" : ma < 80 ? "using little" : ma < 200 ? "normal use" : "working hard";
  }
  static const char* healthWord(int h) { return h >= 90 ? "Like new" : h >= 80 ? "Good" : h >= 60 ? "Getting old" : "Worn out"; }
  int health() const { return p().designMah ? min(100, p().fullMah * 100 / p().designMah) : 0; }
  static const char* heatWord(float t) { return t < 5 ? "cold" : t < 40 ? "comfortable" : t < 50 ? "warm" : "too hot"; }
  static uint16_t tint(int pct) { return pct > 30 ? col::good : pct > 12 ? col::warn : col::bad; }

  // ---------------------------------------------------------------- drawing
  void dots(TFT_eSprite& g) { const int n = lastPage() + 1; for (int i = 0; i < n; i++) g.fillSmoothCircle(SCREEN_W / 2 - 6 * (n - 1) + i * 12, 146, i == page ? 3 : 2, i == page ? color : col::line, col::bg); }
  void nowDraw(TFT_eSprite& g) {
    const int x = 12, y = 34, w = 128, h = 60;
    int pct = constrain(p().percent, 0, 100);
    uint16_t c = p().charging || p().full ? col::good : tint(pct);
    ui::ease(level, pct, 250);
    g.fillSmoothRoundRect(x, y, w, h, 11, col::line, col::bg);
    g.fillSmoothRoundRect(x + 3, y + 3, w - 6, h - 6, 8, col::panel, col::line);
    g.fillSmoothRoundRect(x + w + 1, y + 19, 6, h - 38, 3, col::line, col::bg);
    int full = w - 12, fw = max(4, (int)(full * level / 100));
    uint16_t dark = ui::blend(col::panel, c, 120);
    g.fillSmoothRoundRect(x + 6, y + 6, fw, h - 12, min(6, fw / 2), dark, col::panel);
    if (fw > 16 && fw < full - 5) for (int j = 0; j < h - 12; j++)  // the surface moves a little, like water
      g.drawFastHLine(x + fw - 4, y + 6 + j, 10 + lroundf(2.5f * sinf(j / 8.0f + millis() % 3600000 / 450.0f)), dark);
    if (p().charging && fw < full - 8) for (int k = 0; k < 3; k++) {  // arrows run towards full
      int a = x + 12 + fw + (int)(millis() / 25 + k * 14) % 42;
      if (a < x + w - 14 && (a > x + w / 2 + 27 || a + 6 < x + w / 2 - 27)) {  // not through the number
        g.drawWideLine(a, y + 23, a + 6, y + 30, 2, dark); g.drawWideLine(a + 6, y + 30, a, y + 37, 2, dark); }
    }
    ui::text(g, String(pct) + "%", x + w / 2, y + 19, TFT_WHITE, 3, ui::C);

    const int tx = 164;
    ui::text(g, state(), tx, 32, c, 2);
    bool habit = false;
    int m = minutes(&habit);
    if (m >= 0) {
      ui::text(g, "About " + span(max(1, m)), tx, 53, col::text);
      ui::text(g, p().usb ? "until it is full" : habit ? "left, as on other days" : "left at this pace", tx, 69, col::dim);
    } else {
      ui::text(g, p().full ? "You can unplug it" : p().usb ? "Not charging now" : "Working out how", tx, 53, col::text);
      ui::text(g, p().full ? "any time." : p().usb ? "" : "long it lasts ...", tx, 69, col::dim);
    }
    
    float hi = 150;
    for (int i = 0; i < trace.n; i++) hi = max(hi, trace.at(i) * 1.15f);
    g.fillRoundRect(8, 102, SCREEN_W - 16, 38, 5, col::panel);
    int vw = ui::text(g, String(abs(p().ma)), 16, 106, col::text);
    ui::text(g, "mA", 20 + vw, 106, col::dim);
    ui::text(g, pace(), 16, 125, col::dim, 0);
    trace.draw(g, 116, 115, SCREEN_W - 16 - 116, 22, 0, hi, c);
    ui::text(g, "the last 10 minutes", SCREEN_W - 16, 105, col::dim, 0, ui::R);
    ui::footer(g, "History, health", "Sleep, off");
  }

  void pastDraw(TFT_eSprite& g) {
    static const int H[] = {1, 3, 12, 24};
    const int x = 34, y = 44, w = SCREEN_W - x - 10, h = 82, n = H[range] * 3600 / SLOT_S;
    ui::text(g, "The last " + (H[range] == 1 ? String("hour") : String(H[range]) + " hours"), x, 27, col::text);
    for (int k = 0; k <= 4; k++) {
      int gy = y + h * k / 4;
      g.drawFastHLine(x, gy, w, k == 4 ? col::line : col::panel2);
      if (k % 2 == 0) ui::text(g, String(100 - k * 25), x - 5, gy - 4, col::dim, 0, ui::R);
    }
    ui::timeAxis(g, x, y + h + 5, w, H[range] * 60);
    int px = -1, py = 0, seen = 0, first = -1, lastV = -1;
    bool usb = false, gap = false;
    const History& past = shown();
    for (int i = 0; i < n; i++) {
      uint8_t v = past.v[(past.last + SLOTS * 2 - n + 1 + i) % SLOTS];
      if (past.last + 1 < (uint32_t)(n - i)) v = 255;
      if (v == 255) { gap = true; continue; }
      int pct = min(v & 127, 100), gx = x + (w - 1) * i / (n - 1), gy = y + h - h * pct / 100;
      uint16_t c = v & 128 ? rgb(56, 189, 248) : tint(pct);
      if (first < 0) first = pct;
      lastV = pct;
      seen++;
      usb |= v & 128;
      if (px >= 0 && !gap) {
        for (int q = px; q <= gx; q++) { int qy = gx > px ? py + (gy - py) * (q - px) / (gx - px) : gy; g.drawFastVLine(q, qy, y + h - qy, ui::blend(col::bg, c, 60)); }
        g.drawWideLine(px, py, gx, gy, 2.5f, c);
      } else {
        if (px >= 0) for (int q = px + 3; q < gx - 2; q += 5) g.drawFastHLine(q, py + (gy - py) * (q - px) / (gx - px), 2, col::line);  // asleep
        g.fillSmoothCircle(gx, gy, 2, c);
      }
      px = gx;
      py = gy;
      gap = false;
    }
    if (seen < 2) {
      g.fillRect(x + 20, y + 22, w - 40, 40, col::bg);
      ui::text(g, "Just started writing it down.", x + w / 2, y + 25, col::text, 1, ui::C);
      ui::text(g, "Look again in a while.", x + w / 2, y + 43, col::dim, 1, ui::C);
    }
    else {
      int d = lastV - first;
      const float per = usual(n);
      ui::text(g, !isnan(per) ? String(per, per < 9.5f ? 1 : 0) + "% an hour" : d ? String(d > 0 ? "up " : "down ") + String(abs(d)) + "%" : String("steady"), SCREEN_W - 10, 27, isnan(per) && d > 0 ? rgb(56, 189, 248) : col::dim, 1, ui::R);
      if (px >= 0) g.fillSmoothCircle(px, py, 3, col::text, col::bg);
    }
    ui::footer(g, "Pages", H[range] == 24 ? "Show 1 hour" : "Show " + String(H[range + 1]) + " hours");
  }

  void healthDraw(TFT_eSprite& g) {
    int h = health();
    uint16_t c = h >= 80 ? col::good : h >= 60 ? col::warn : col::bad;
    ui::gauge(g, 74, 88, 52, 9, h / 100.0f, c, String(h), "% health");
    const int x = 146;
    ui::text(g, healthWord(h), x, 31, c, 2);
    ui::text(g, "Holds " + String(p().fullMah) + " of " + String(p().designMah) + " mAh", x, 52, col::text);
    ui::text(g, p().cycles > 0 ? "Filled " + String(p().cycles) + (p().cycles == 1 ? " time so far" : " times so far") : String("The second is when new"), x, 68, col::dim, 1);
    // thermometer
    float t = p().tempC;
    uint16_t tc = t < 5 ? rgb(56, 189, 248) : t < 40 ? col::good : t < 50 ? col::warn : col::bad;
    const int ty = 98, tw = 160;
    for (int i = 0; i < tw; i += 2) { float v = -5 + 65.0f * i / tw; g.fillRect(x + i, ty, 2, 5, ui::blend(col::bg, v < 5 ? rgb(56, 189, 248) : v < 40 ? col::good : v < 50 ? col::warn : col::bad, 110)); }
    g.fillSmoothCircle(x + constrain((int)((t + 5) / 65 * tw), 3, tw - 3), ty + 2, 5, col::text, col::bg);
    g.fillSmoothCircle(x + constrain((int)((t + 5) / 65 * tw), 3, tw - 3), ty + 2, 3, tc, col::text);
    ui::text(g, String(lroundf(t)) + " C, " + String(lroundf(t * 1.8f + 32)) + " F: " + heatWord(t), x, 107, col::text);
    ui::text(g, String(p().mv / 1000.0f, 2) + " V" + (p().usb ? ", USB gives " + String(p().vbusMv / 1000.0f, 1) + " V" : String()), x, 124, col::dim);
    ui::footer(g, "Pages", "Sleep, off");
  }

  // ---------------------------------------------------------------- over the months
  static String percentOf(float part, float all) { const float v = fabsf(part) * 100 / max(1.0f, all); return String(v, v < 2.95f ? 1 : 0) + "%"; }
  static String months(int days) { return days < 60 ? String(days) + " days" : String((int)lroundf(days / 30.4f)) + " months"; }
  static String dateName(int32_t day, bool whole = false) {
    static const char* const LONG[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    int y, m, d;
    room::dateOf(day, y, m, d);
    return String(whole ? LONG[m - 1] : MON[m - 1]) + " " + String(d);
  }
  // How it ages, in two lines
  void ageWords(String& a, String& b) const {
    const float all = p().designMah ? p().designMah : p().fullMah;
    switch (age.word) {
      case cell::Aging::LOSES:
        a = "It lost about " + percentOf(age.change, all) + " in " + months(age.days);
        b = age.days >= 90 ? "At this pace about " + percentOf(age.change * 365 / age.days, all) + " in a year" : String("Too early to say how it goes on");
        break;
      case cell::Aging::GAINS: a = "The chip says " + percentOf(age.change, all) + " more than at first", b = "It is still learning this battery"; break;
      case cell::Aging::STEADY: a = "No loss that shows in " + months(age.days), b = "The chip is never exact, small steps mean nothing"; break;
      case cell::Aging::EARLY: a = "Too early to say how fast it ages", b = "It can tell from " + dateName(today() + age.wait, true) + " on"; break;
      default: a = net::timeValid() || demo ? "Nothing written down yet" : "It does not know the day", b = net::timeValid() || demo ? "Every day adds a point. Look again tomorrow." : "Settings can set the clock from Wi-Fi.";
    }
  }
  void monthsDraw(TFT_eSprite& g) {
    const cell::Book* bk = look();
    if (!bk) { ui::message(g, "No memory left for this", "", col::bad); return; }
    String a, b;
    ageWords(a, b);
    if (age.word == cell::Aging::NOTHING) { ui::message(g, a, b, color); return; }
    const int32_t now = today();
    const int x = 42, y = 47, w = 268, h = 49, fresh = p().designMah;
    int lo = 65535, hi = 0, newest = 0, first = 0, last = 0;
    for (int k = cell::Book::N - 1; k >= 0; k--) {
      const cell::Day* d = bk->at(now - k);
      if (!d || !d->full) continue;
      lo = min<int>(lo, d->full), hi = max<int>(hi, d->full), newest = d->full, last = k;
      first = max(first, k);
    }
    ui::text(g, "It holds " + String(newest) + " mAh", x, 27, col::text);
    if (fresh) ui::text(g, String(min(100, newest * 100 / fresh)) + "% of new", SCREEN_W - 10, 27, col::dim, 1, ui::R);
    const int days = max(30, first), top = max(hi, fresh), least = max(80, top / 8), step = lroundf(room::niceStep(max(least, top - lo) * 1.2f, 3));
    const float up = top + (top - min(lo, top - least)) * 0.32f, down = min(lo, top - least) - (top - min(lo, top - least)) * 0.05f;
    auto px = [&](int ago) { return x + (w - 1) * (days - ago) / days; };
    auto py = [&](float v) { return y + h - 1 - (int)((h - 1) * (v - down) / (up - down)); };
    for (int v = (int)ceilf(down / step) * step; v <= up; v += step) {
      g.drawFastHLine(x, py(v), w, col::panel2);
      ui::text(g, String(v), x - 5, py(v) - 4, col::dim, 0, ui::R);
    }
    g.drawFastHLine(x, y + h, w, col::line);
    if (fresh) {
      for (int q = 0; q < w; q += 7) g.drawFastHLine(x + q, py(fresh), 4, col::dim);
      ui::text(g, "when new", x + w, py(fresh) - 10, col::dim, 0, ui::R);
    }
    int qx = -1, qy = 0;
    for (int k = first; k >= last; k--) {
      const cell::Day* d = bk->at(now - k);
      if (!d || !d->full) continue;
      const int cx = px(k), cy = py(d->full);
      if (qx >= 0) g.drawWideLine(qx, qy, cx, cy, 2.2f, color);
      qx = cx, qy = cy;
    }
    g.fillSmoothCircle(qx, qy, 3, col::text, col::bg);
    for (int k = days - 1, was = -99; k >= 0; k--) {  // the first of a month, and in a short time every tenth day
      int yy, m, d;
      room::dateOf(now - k, yy, m, d);
      if (d != 1 && (days > 70 || d % 10 || d == 30)) continue;
      const int cx = px(k);
      if (cx - was < (days > 70 ? 26 : 40) || cx > SCREEN_W - 22 || cx < x + 10) continue;
      was = cx;
      ui::text(g, days > 70 ? String(MON[m - 1]) : dateName(now - k), cx, y + h + 4, col::dim, 0, ui::C);
    }
    ui::text(g, a, 10, 108, col::text);
    ui::text(g, ui::fit(g, b, SCREEN_W - 20), 10, 124, col::dim);
  }

  // ---------------------------------------------------------------- the last charges
  static constexpr int ROWS = 4;
  bool running() const { return !demo && live.in && power.usb && live.to >= live.from + cell::LEAST_RISE; }
  int charges() { const cell::Book* b = look(); return b ? b->charges + running() : 0; }
  bool moreCharges() { return charges() > ROWS; }
  String warmth(int c) const { return metric ? String(c) + " C" : String((int)lroundf(c * 1.8f + 32)) + " F"; }
  static String whenName(uint32_t t) {  // Dec 29, 9:10 PM
    const time_t at = (time_t)t;
    struct tm m;
    localtime_r(&at, &m);
    return String(MON[m.tm_mon]) + " " + String(m.tm_mday) + ", " + ui::clockText(m.tm_hour, m.tm_min);
  }
  void chargesDraw(TFT_eSprite& g) {
    const cell::Book* b = look();
    const int n = charges();
    if (!b || !n) { ui::message(g, "No charge written down yet", "The next one shows up here\nwhen the cable comes out.", color); return; }
    older = min(older, n - 1);
    for (int i = 0; i < ROWS && older + i < n; i++) {
      const int k = older + i, y = 25 + i * 29;
      const bool now = running() && !k;
      cell::Charge c;
      if (now) {
        memset(&c, 0, sizeof c);
        c.from = live.from, c.to = live.to, c.warm = live.warm, c.flags = live.flags, c.minutes = min<uint32_t>(65535, ((live.fullS ? live.fullS : rtcNow()) - live.inS) / 60);
        if (live.fullS) c.flags |= cell::FILLED;
      } else c = b->charge[b->charges - 1 - k + running()];
      const bool hot = c.warm >= cell::HOT;
      ui::text(g, now ? String(live.fullS ? "Now, full" : "Now, charging") : c.at || c.out ? whenName(c.at ? c.at : c.out) : String(c.flags & cell::ASLEEP ? "While it slept" : "Some time ago"), 10, y, now ? col::good : col::text);
      ui::text(g, String(c.from) + " to " + String(c.to) + "%", SCREEN_W - 10, y, col::text, 1, ui::R);
      String how = c.flags & cell::SEEN ? span(max<int>(1, c.minutes)) + (c.flags & cell::FILLED ? " until it was full" : now ? " so far" : ", then the cable came out") : String(c.flags & cell::ASLEEP ? "it slept, so how long is not known" : "it did not see the start");
      ui::text(g, how, 10, y + 16, col::dim, 0);
      if (c.warm != cell::NO_HEAT) ui::text(g, "up to " + warmth(c.warm), SCREEN_W - 10, y + 16, hot ? col::warn : col::dim, 0, ui::R);
    }
  }

  // ---------------------------------------------------------------- what follows from it
  struct Fact { String head, more; bool look; };
  static constexpr int FACTS_MOST = 2;
  static String lasting(float h) { return h < 36 ? String(max(1, (int)lroundf(h))) + (h < 1.5f ? " hour" : " hours") : h < 72 ? String(lroundf(h / 12) / 2.0f, lroundf(h / 12) % 2 ? 1 : 0) + " days" : String((int)lroundf(h / 24)) + " days"; }
  int facts(Fact* to) {
    int n = 0;
    if (!look()) return 0;
    auto say = [&](const String& head, const String& more, bool look_) { if (n < FACTS_MOST) to[n].head = head, to[n].more = more, to[n++].look = look_; };
    if (habit.fullMin) say("It is often full on the cable", "About " + lasting(habit.fullMin / 60.0f) + " a day. That ages a battery faster. Better take it off when it is full.", true);
    if (habit.hot) say("It gets warm while it charges", "Up to " + String(habit.hotMost) + " C, " + String((int)lroundf(habit.hotMost * 1.8f + 32)) + " F the last times. A cooler place is better for the battery.", true);
    if (habit.lastsH > 0) say("A full battery lasts about " + lasting(habit.lastsH), "The way you use it, worked out from the last charges.", false);
    if (habit.fillMin) say("Filling it takes about " + span(habit.fillMin), "From around " + String(habit.fillFrom) + "% until it is full.", false);
    return n;
  }
  Page lastPage() { return look() && (habit.fullMin || habit.hot || habit.lastsH > 0 || habit.fillMin) ? FACTS : CHARGES; }
  // For the app Today
  void tell(digest::Cell& c, bool charges) {
    if (demo) endDemo();
    if (charges) {
      if (!look()) return;
      c.lastsH = habit.lastsH, c.fullMin = habit.fullMin, c.hot = habit.hot ? habit.hotMost : 0;
      strlcpy(c.fullText, lasting(habit.fullMin / 60.0f).c_str(), sizeof c.fullText);
      if (!isOpen(this)) forgetBook();
      return;
    }
    c.ok = power.ok, c.usb = power.usb, c.charging = power.charging, c.full = power.full, c.percent = power.percent;
    c.habit = false;
    c.left = power.ok ? minutes(&c.habit) : -1;
    c.perHour = usual();
    strlcpy(c.leftText, c.left < 0 ? "" : span(max(1, c.left)).c_str(), sizeof c.leftText);
    strlcpy(c.lasts, c.lastsH > 0 ? lasting(c.lastsH * power.percent / 100).c_str() : "", sizeof c.lasts);
  }
  void factsDraw(TFT_eSprite& g) {
    Fact f[FACTS_MOST];
    const int n = facts(f);
    if (!n) { ui::message(g, "Nothing to say yet", "It needs a few charges for that.", color); return; }
    for (int i = 0; i < n; i++) {
      const int y = 28 + i * 58;
      g.fillRoundRect(8, y + 1, 4, 48, 2, f[i].look ? col::warn : col::good);
      ui::text(g, ui::fit(g, f[i].head, SCREEN_W - 30), 20, y - 1, f[i].look ? col::warn : col::text);
      ui::paragraph(g, f[i].more, 20, y + 16, SCREEN_W - 30, 2, col::dim);
    }
  }

  void draw(TFT_eSprite& g) override {
    static const char* const T[] = {"Battery", "Battery history", "What uses it", "Battery health", "Over the months", "Last charges", "Good to know", "Sleep or off", "Power off"};
    ui::header(g, T[page], page == OFF ? col::bad : color);
    if (page == POWER) { acts.draw(g, color); ui::text(g, "Asleep it uses very little and starts fast.", 12, 96, col::dim); ui::text(g, "Off it uses next to nothing.", 12, 114, col::dim); ui::footer(g, "Choose", "Do it"); return; }
    if (page == OFF) {
      ui::icon(g, Icon::Battery, SCREEN_W / 2, 48, 34, p().usb ? col::warn : col::bad, col::bg);
      ui::text(g, p().usb ? "Unplug the USB cable first" : "Turn it off completely?", SCREEN_W / 2, 74, col::text, 2, ui::C);
      ui::text(g, p().usb ? "With power coming in it cannot turn off." : "The buttons will not wake it.", SCREEN_W / 2, 100, col::dim, 1, ui::C);
      ui::text(g, p().usb ? "This page goes on when it is out." : "Plug in USB to start it again.", SCREEN_W / 2, 118, col::dim, 1, ui::C);
      ui::footer(g, "", p().usb ? "" : "Turn off", "No, go back");
      return;
    }
    if (!p().ok) { ui::message(g, "The battery chip is not answering", "Try Settings, Restart.", col::bad); ui::footer(g, "", "Sleep, off"); return; }
    if (page == NOW) nowDraw(g);
    if (page == PAST) pastDraw(g);
    if (page == APPS) { appsDraw(g); ui::footer(g, "Pages", "Sleep, off"); }
    if (page == HEALTH) healthDraw(g);
    if (page == MONTHS) { monthsDraw(g); ui::footer(g, "Pages", "Sleep, off"); }
    if (page == CHARGES) { chargesDraw(g); ui::footer(g, "Pages", !moreCharges() ? "Sleep, off" : older + ROWS < charges() ? "Older ones" : "Newest"); }
    if (page == FACTS) { factsDraw(g); ui::footer(g, "Pages", "Sleep, off"); }
    dots(g);
  }

  // ---------------------------------------------------------------- commands
  const char* help() override { return "status | history [hours] | apps | days | charges | page <1-7> | off yes (USB must be unplugged, only USB starts it again)"; }
  bool command(const String& verb, const String& args) override {
    if (verb == "demo") return demoPage(args.toInt());
    if (demo) endDemo();
    if (hist.magic != MAGIC) note();  // asked before the first look: what is in there is noise
    JsonDocument d;
    if (verb == "status") {
      if (!power.ok) { cmd::error("the battery chip is not answering, a restart may help"); return true; }
      d["percent"] = power.percent;
      d["state"] = state();
      d["ma"] = power.ma;
      if (!isnan(use)) d["maAverage"] = lroundf(use);
      int m = minutes();
      if (m >= 0) d[power.usb ? "minutesToFull" : "minutesLeft"] = m;
      d["mv"] = power.mv;
      d["tempC"] = serialized(String(power.tempC, 1));
      d["fullMah"] = power.fullMah;
      d["designMah"] = power.designMah;
      d["healthPercent"] = health();
      d["health"] = healthWord(health());
      if (power.cycles >= 0) d["cycles"] = power.cycles;
      const float per = usual();
      if (!isnan(per)) d["percentPerHour"] = serialized(String(per, 1));
    } else if (verb == "history") {
      int hours = args.length() ? args.toInt() : 24, n = hours * 3600 / SLOT_S;
      if (hours < 1 || hours > 24) { cmd::error("history <hours, 1 to 24>"); return true; }
      d["everyMinutes"] = SLOT_S / 60;
      JsonArray a = d["percent"].to<JsonArray>();  // oldest first, null = asleep or off
      for (int i = 0; i < n; i++) { uint8_t v = hist.v[(hist.last + SLOTS * 2 - n + 1 + i) % SLOTS]; if (v == 255) a.add(nullptr); else a.add(v & 127); }
    } else if (verb == "apps") {
      const Eater* e[EATERS];
      const int n = hungry(e);
      JsonArray l = d["apps"].to<JsonArray>();  // since it was charged
      for (int i = 0; i < n; i++) {
        JsonObject o = l.add<JsonObject>();
        o["id"] = String(e[i]->id);
        o["name"] = nameOf(*e[i]);
        o["mah"] = serialized(String(e[i]->mah, 1));
        o["minutes"] = lroundf(e[i]->s / 60.0f);
        o["ma"] = lroundf(e[i]->mah * 3600 / e[i]->s);
      }
    } else if (verb == "days") {
      const cell::Book* b = look(true);
      if (!b) { cmd::error("no memory"); return true; }
      const int32_t last = today();
      const int from = last ? b->oldest(last) : -1;
      if (!last) { cmd::error("the clock is not set yet, so it does not know the days"); return true; }
      int y, m, dd;
      char text[16];
      room::dateOf(last, y, m, dd);
      snprintf(text, sizeof text, "%d-%02d-%02d", y, m, dd);
      d["lastDay"] = String(text);
      d["designMah"] = power.designMah;
      static const char* const NAME[] = {"fullMah", "low", "high", "warmC", "cableMinutes", "fullMinutes", "usedMah"};
      for (int k = 0; k < 7; k++) {  // oldest first, null = not known
        JsonArray v = d[NAME[k]].to<JsonArray>();
        for (int a = from; a >= 0; a--) {
          const cell::Day* q = b->at(last - a);
          if (!q || (k == 0 && !q->full) || (k > 0 && k < 6 && q->lo == cell::NO) || (k == 3 && q->warm == cell::NO_HEAT)) { v.add(nullptr); continue; }
          v.add(k == 0 ? q->full : k == 1 ? q->lo : k == 2 ? q->hi : k == 3 ? q->warm : k == 4 ? q->cable : k == 5 ? q->fullCable : q->used);
        }
      }
      String one, two;
      ageWords(one, two);
      JsonArray w = d["aging"].to<JsonArray>();
      w.add(one), w.add(two);
      if (triedAt) d["notSaved"] = true;
      if (!isOpen(this)) forgetBook();
    } else if (verb == "charges") {
      const cell::Book* b = look(true);
      if (!b) { cmd::error("no memory"); return true; }
      JsonArray l = d["charges"].to<JsonArray>();  // the newest first
      for (int i = (int)b->charges - 1; i >= 0; i--) {
        const cell::Charge& c = b->charge[i];
        JsonObject o = l.add<JsonObject>();
        if (c.at) o["start"] = c.at;  // seconds since 1970
        if (c.out) o["out"] = c.out;
        o["from"] = (int)c.from;
        o["to"] = (int)c.to;
        if (c.flags & cell::SEEN) o["minutes"] = c.minutes;
        o["full"] = (c.flags & cell::FILLED) != 0;
        if (c.flags & cell::ASLEEP) o["asleep"] = true;
        if (c.warm != cell::NO_HEAT) o["warmC"] = (int)c.warm;
      }
      if (running()) {
        JsonObject o = d["now"].to<JsonObject>();
        o["from"] = (int)live.from;
        o["to"] = (int)live.to;
        if (live.flags & cell::SEEN) o["minutes"] = ((live.fullS ? live.fullS : rtcNow()) - live.inS) / 60;
        o["full"] = live.fullS != 0;
      }
      Fact f[FACTS_MOST];
      const int n = facts(f);
      JsonArray w = d["facts"].to<JsonArray>();
      for (int i = 0; i < n; i++) w.add(f[i].head + ". " + f[i].more);
      if (triedAt) d["notSaved"] = true;
      if (!isOpen(this)) forgetBook();
    } else if (verb == "page") {
      int n = args.toInt();
      if (n < 1 || n > 7) { cmd::error("page 1 now, 2 history, 3 apps, 4 health, 5 months, 6 charges, 7 good to know"); return true; }
      if (!isOpen(this)) { cmd::error("open battery first"); return true; }
      page = (Page)(n - 1);
      d["ok"] = true;
    } else if (verb == "off") {
      if (args != "yes") { cmd::error("off yes: turns it off until USB is plugged in"); return true; }
      if (power.usb) { cmd::error("USB is plugged in, it cannot turn off. Try: sleep"); return true; }
      cmd::ok();
      powerOff();
      return true;
    } else return false;
    cmd::reply(d);
    return true;
  }

  // Invented data for pictures. The real history goes on by itself.
  bool demoPage(int n) {
    constexpr int DEMOS = 14;
    if (n < 1 || n > DEMOS) { cmd::error("demo 1 to " + String(DEMOS)); return true; }
    endDemo();
    demoHist = (History*)ps_malloc(sizeof(History));
    if (!demoHist) { cmd::error("no memory"); return true; }
    demo = true;
    fake = Power();
    fake.ok = true;
    fake.percent = n == 2 ? 58 : 72;
    fake.ma = n == 2 ? 640 : -124;
    fake.mv = n == 2 ? 4020 : 3910;
    fake.tempC = 29.4f;
    fake.fullMah = 1236;
    fake.designMah = 1300;
    fake.cycles = 41;
    fake.leftMah = fake.fullMah * fake.percent / 100;
    fake.usb = fake.charging = n == 2 || n == 7;
    fake.vbusMv = 5060;
    trace.clear();
    for (int i = 0; i < 150; i++) trace.push(abs(fake.ma) + 18 * sinf(i / 6.0f) + (i % 41 < 6 ? 60 : 0));
    demoHist->last = SLOTS - 1;
    float v = 73;
    for (int i = 0; i < SLOTS; i++) {
      bool in = i > 60 && i < 100, asleep = i > 150 && i < 255;
      v += in ? 0.9f : asleep ? -0.01f : -0.17f;
      demoHist->v[i] = asleep ? 255 : (uint8_t)constrain(v, 5.0f, 100.0f) | (in ? 128 : 0);
    }
    if (n == 8 && (demoEaten = (Eaten*)calloc(1, sizeof(Eaten)))) {
      static const Eater E[] = {{"sound", 96, 1900}, {"home", 61, 2300}, {"room", 44, 1980}, {"clock", 18, 900}, {"settings", 6, 260}};
      demoEaten->magic = EATEN_MAGIC;
      memcpy(demoEaten->e, E, sizeof E);
    }
    static const Page P[] = {NOW, NOW, PAST, HEALTH, POWER, OFF, OFF, APPS, MONTHS, CHARGES, FACTS, MONTHS, FACTS, CHARGES};
    if ((demoBook = (cell::Book*)heap_caps_malloc(sizeof(cell::Book), MALLOC_CAP_SPIRAM))) inventBook(*demoBook, n), think(*demoBook);
    page = P[n - 1];
    if (n == 3) range = 3;
    level = fake.percent;
    openedAt = millis();
    if (!isOpen(this)) openApp(id);
    noteActivity();
    JsonDocument d;
    d["ok"] = true;
    d["pages"] = DEMOS;
    cmd::reply(d);
    return true;
  }
  // 9: months of a battery that ages, 12: a new one. 11 and 13: what follows from two ways to use it. 14: nothing yet
  void inventBook(cell::Book& b, int n) const {
    b.clear();
    if (n == 14) return;
    const int32_t now = net::timeValid() ? dayAt(epochNow()) : room::dayNumber(2026, 12, 30);
    const int days = n == 12 ? 11 : 262;
    for (int a = days; a >= 0; a--) {
      if (a % 37 == 5 || (a > 140 && a < 151)) continue;  // off for a while
      cell::Day& d = b.make(now - a);
      d.full = 1236 + (n == 12 ? a / 5 : a * 48 / 262 + (a / 9 * 7) % 5 * 3);
      d.lo = 20 + a * 7 % 40, d.hi = 88 + a % 13, d.warm = 31 + a % 6, d.cable = 200, d.fullCable = n == 13 ? 480 + a % 90 : 30, d.used = 420 + a * 13 % 200;
    }
    const uint32_t t = (uint32_t)now * 86400u;
    for (int i = 0; i < (n == 12 ? 0 : 9); i++) {
      cell::Charge c;
      memset(&c, 0, sizeof c);
      c.at = t - (9 - i) * 172800u + i * 5 % 7 * 2400u + 7200;
      c.from = 18 + i * 11 % 23, c.to = i == 5 ? 81 : 100;
      c.minutes = (c.to - c.from) * 2 + 7 * (i % 3), c.out = c.at + c.minutes * 60u + i * 900u;
      c.warm = n == 13 ? 41 + i % 3 : i == 7 ? 41 : 33 + i % 5;
      c.flags = cell::SEEN | (i == 5 ? 0 : cell::FILLED);
      if (i == 6) c.flags = cell::ASLEEP | cell::FILLED, c.at = 0;
      b.take(c);
    }
  }
  void endDemo() {
    if (!demo) return;
    demo = false;
    free(demoHist);
    demoHist = nullptr;
    free(demoEaten);
    demoEaten = nullptr;
    free(demoBook);
    demoBook = nullptr;
    bookAt = 0;
    trace.clear();
    use = NAN;
    at = 0;
    range = 1;
    page = NOW;
  }
};
}  // namespace
static BatteryApp& theBattery() { static BatteryApp a; return a; }
App* batteryApp() { return &theBattery(); }
void batteryToday(digest::Cell& to, bool charges) { theBattery().tell(to, charges); }
bool batteryFileGood(const char* path) {
  bool good = false;
  free(BatteryApp::load(path, &good));
  return good;
}
