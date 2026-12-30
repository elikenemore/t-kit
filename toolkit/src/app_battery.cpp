// Battery: what is in it, how long it lasts, a day of history, its health, and turning the device off.
#include <esp_sleep.h>
#include <soc/rtc.h>
#include <esp_private/esp_clk.h>
#include <time.h>
#include <algorithm>
#include "apps.h"
#include "core_internal.h"
#include "room_core.h"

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

String span(int min) {
  if (min < 55) return String(min) + " min";
  int h = (min + 5) / 60, m = (min + 5) % 60 / 10 * 10;
  if (min < 600) return m ? String(h) + " h " + String(m) + " min" : String(h) + (h == 1 ? " hour" : " hours");
  return String((min + 30) / 60) + " hours";
}

struct BatteryApp : App {
  BatteryApp() : App("battery", "Battery", "Charge, health, power off", Icon::Battery, rgb(163, 230, 53)) {}
  enum Page { NOW, PAST, APPS, HEALTH, POWER, OFF } page = NOW;
  ui::List acts;
  ui::Trace trace;       // power use, one value every 4 s
  float use = NAN;       // the same, smoothed over about a minute, + is charging
  float level = 0;       // the fill moves softly
  uint32_t at = 0, openedAt = 0;
  bool wasUsb = false;
  room::LastDrop last;
  int range = 1;
  bool demo = false;
  uint32_t pluggedAt = 0;
  Eaten* demoEaten = nullptr;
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
    at = millis() | 1;
    note();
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
    if (power.usb && !pluggedAt) pluggedAt = at;
    if (!power.usb) {
      if (pluggedAt && at - pluggedAt > 600000) memset(eaten.e, 0, sizeof eaten.e);  // charged for more than ten minutes: count from here
      pluggedAt = 0;
      const App* a = currentApp();
      if (power.ma < 0) eat(a ? a->id : "home", -power.ma * dt / 3600, dt);
    }
    if (power.usb != wasUsb) { wasUsb = power.usb; trace.clear(); use = NAN; }
    use = isnan(use) ? power.ma : use + (power.ma - use) * 0.12f;
    trace.push(abs(power.ma));
  }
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
    const App* a = findApp(e.id);
    return a ? a->title : e.id;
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
    if (!demo) page = NOW;
    openedAt = millis();
    level = 0;
    acts.clear();
    acts.add("Sleep", "side button wakes it");
    acts.add("Power off", "only USB wakes it", col::bad);
  }
  void exit() override { endDemo(); acts.clear(); leds::off(); }
  int fps() override { return page == NOW ? 24 : 10; }

  void loop(const Input& in) override {
    if (demo && in.any()) { endDemo(); page = NOW; return; }
    if (page <= HEALTH) {
      if (in.turn) { int was = page; page = (Page)constrain(page + in.turn, NOW, HEALTH); if (page != was) sfx::tick(); }
      if (in.back) { goHome(); return; }
      if (in.click && page == PAST) { range = (range + 1) % 4; sfx::tick(); }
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
  void dots(TFT_eSprite& g) { for (int i = 0; i < 4; i++) g.fillSmoothCircle(142 + i * 12, 146, i == page ? 3 : 2, i == page ? color : col::line, col::bg); }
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
      ui::text(g, "About " + span(m), tx, 53, col::text);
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
  void draw(TFT_eSprite& g) override {
    static const char* const T[] = {"Battery", "Battery history", "What uses it", "Battery health", "Sleep or off", "Power off"};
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
    dots(g);
  }

  // ---------------------------------------------------------------- commands
  const char* help() override { return "status | history [hours] | apps | page <1-4> | off yes (USB must be unplugged, only USB starts it again)"; }
  bool command(const String& verb, const String& args) override {
    if (verb == "demo") return demoPage(args.toInt());
    if (demo) endDemo();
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
        o["mah"] = serialized(String(e[i]->mah, 1));
        o["minutes"] = lroundf(e[i]->s / 60.0f);
        o["ma"] = lroundf(e[i]->mah * 3600 / e[i]->s);
      }
    } else if (verb == "page") {
      int n = args.toInt();
      if (n < 1 || n > 4) { cmd::error("page 1 now, 2 history, 3 apps, 4 health"); return true; }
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
    if (n < 1 || n > 8) { cmd::error("demo 1 to 8"); return true; }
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
    static const Page P[] = {NOW, NOW, PAST, HEALTH, POWER, OFF, OFF, APPS};
    page = P[n - 1];
    if (n == 3) range = 3;
    level = fake.percent;
    openedAt = millis();
    if (!isOpen(this)) openApp(id);
    noteActivity();
    JsonDocument d;
    d["ok"] = true;
    d["pages"] = 8;
    cmd::reply(d);
    return true;
  }
  void endDemo() {
    if (!demo) return;
    demo = false;
    free(demoHist);
    demoHist = nullptr;
    free(demoEaten);
    demoEaten = nullptr;
    trace.clear();
    use = NAN;
    at = 0;
    range = 1;
    page = NOW;
  }
};
}  // namespace
App* batteryApp() { static BatteryApp a; return &a; }
