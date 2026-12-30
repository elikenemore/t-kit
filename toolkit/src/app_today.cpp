// Today: one look at what matters now, put together from what Room, Battery, Clock and Settings know anyway. today_core.h chooses the
// lines and has their words. A click opens the page where a line comes from. It uses no radio, and asks nothing from the internet.
#include <LittleFS.h>
#include <time.h>
#include "apps.h"
#include "core_internal.h"
#include "today_core.h"

namespace {
constexpr uint16_t SUN = rgb(255, 224, 120), MOON = rgb(226, 230, 246), CLOUD = rgb(170, 182, 206);

struct TodayApp : App {
  TodayApp() : App("today", "Today", "What matters now", Icon::Star, rgb(125, 170, 255)) {}
  digest::All all;  // in a demo it holds the invented numbers
  digest::List list;
  int sel = 0, top = 0;
  bool moved = false;  // somebody turned the knob: then the chosen line stays chosen when others come and go
  bool demo = false, known = false, complete = false;

  // ---------------------------------------------------------------- asking the others
  // In pieces, one for each round of the main loop, so that the longer ones never add up. at: when it was asked last, 0 = never
  enum Part : uint8_t { CLOCK, CELL, AIR, NIGHT, NEWS, CHARGES, STORAGE, PARTS };
  uint32_t at[PARTS] = {};
  bool counting() const { return all.clock.timer >= 0 || all.clock.focus >= 0 || all.clock.watch >= 0; }
  bool due(int p) const {
    static const uint32_t EVERY[] = {10000, 10000, 10000, 60000, 60000, 600000, 600000};
    return !at[p] || millis() - at[p] >= (p == CLOCK && counting() ? 1000 : EVERY[p]);
  }
  void look(int p) {
    at[p] = max<uint32_t>(1, millis());
    switch (p) {
      case CLOCK: clockToday(all.clock); break;
      case CELL: batteryToday(all.cell, false); break;
      case AIR: roomToday(all.air, 0); break;
      case NIGHT: roomToday(all.air, 1); break;
      case NEWS: roomToday(all.air, 2); break;
      case CHARGES: batteryToday(all.cell, true); at[CELL] = 0; break;  // it needs the new numbers
      case STORAGE: {
        const size_t used = LittleFS.usedBytes(), total = LittleFS.totalBytes();
        all.device.used = total ? (float)used / total : 0, all.device.freeKB = total > used ? (total - used) / 1024 : 0;
      }
    }
  }
  bool lookOne() {  // false: all of it is fresh
    for (int p = 0; p < PARTS; p++) if (due(p)) { look(p); return true; }
    return false;
  }
  static int minuteNow() {
    const time_t t = time(nullptr);
    struct tm m;
    localtime_r(&t, &m);
    return m.tm_hour * 60 + m.tm_min;
  }
  void think() {
    digest::All& a = all;
    if (!demo) {
      if (!known) readVersion();
      a.now = time(nullptr);
      a.minute = net::timeValid() ? minuteNow() : -1;
      a.device.mute = !settings.volume;
    }
    a.when = [](char* to, size_t n, int64_t t) { const time_t s = (time_t)t; struct tm m; localtime_r(&s, &m); strlcpy(to, ui::clockText(m.tm_hour, m.tm_min).c_str(), n); };
    a.weekday = [](int64_t t) { const time_t s = (time_t)t; struct tm m; localtime_r(&s, &m); return (int)m.tm_wday; };
    const char* was = moved && sel < list.n ? list.line[sel].id : nullptr;
    digest::choose(a, list);
    if (was) for (int i = 0; i < list.n; i++) if (!strcmp(list.line[i].id, was)) sel = i;
    sel = constrain(sel, 0, max(0, list.n - 1));
  }

  // ---------------------------------------------------------------- a new version. It counts as new until somebody was here once
  static constexpr const char* PATH = "/today.json";
  bool noted = false;
  void readVersion() {
    known = true;
    digest::Device& d = all.device;
    strlcpy(d.version, FW_VERSION, sizeof d.version);
    strlcpy(d.made, cabled::made(), sizeof d.made);
    JsonDocument j;
    if (!LittleFS.exists(PATH) || !store::load(PATH, j)) return;  // the first time ever: nobody knows what was here before
    noted = true;
    strlcpy(d.before, j["version"] | "", sizeof d.before);
    d.fresh = strcmp(d.before, d.version) || strcmp(j["made"] | "", d.made);
  }
  void seenVersion() {
    if (!known || (noted && !all.device.fresh)) return;
    JsonDocument j;
    j["version"] = all.device.version;
    j["made"] = all.device.made;
    noted = store::save(PATH, j);
    all.device.fresh = false;
  }

  // ---------------------------------------------------------------- the knob
  void enter() override {
    if (demo) return;
    sel = top = 0;
    moved = false;
    for (int p : {CLOCK, CELL, AIR}) look(p);  // the quick ones are there at once. The others follow, one at a time
    complete = false;
    think();
  }
  void exit() override {
    if (demo) endDemo(); else seenVersion();
  }
  int fps() override { return 20; }
  void loop(const Input& in) override {
    if (demo && in.any()) { endDemo(); enter(); return; }
    if (in.back) { goHome(); return; }
    if (in.turn && list.n) {
      const int was = sel;
      sel = constrain(sel + in.turn, 0, list.n - 1);
      moved = true;
      if (sel != was) sfx::tick();
    }
    if (in.click && sel < list.n) { follow(list.line[sel]); return; }
    if (demo) return;
    if (lookOne()) think();  // after the knob, so that a click always means the line that was there to see
    else complete = true;
  }
  void follow(const digest::Line& l) {
    App* a = findApp(l.app);
    if (!a) return;
    sfx::tick();
    a->startAt(l.page);
    openApp(a->id);
  }

  // ---------------------------------------------------------------- drawing
  static void sun(TFT_eSprite& g, int cx, int cy, uint16_t c, uint16_t bg) {
    g.fillSmoothCircle(cx, cy, 4, c, bg);
    for (int k = 0; k < 8; k++) { const float a = k * PI / 4, x = sinf(a), y = cosf(a); g.drawWideLine(cx + x * 7, cy + y * 7, cx + x * 9, cy + y * 9, 1.5f, c, bg); }
  }
  static void moon(TFT_eSprite& g, int cx, int cy, bool full, uint16_t c, uint16_t bg) {
    g.fillSmoothCircle(cx, cy, 8, c, bg);
    if (!full) g.fillSmoothCircle(cx + 4, cy - 3, 7, bg, c);
  }
  static void cloud(TFT_eSprite& g, int cx, int cy, uint16_t c, uint16_t bg) {
    g.fillSmoothCircle(cx - 5, cy + 2, 4, c, bg);
    g.fillSmoothCircle(cx, cy - 1, 6, c, bg);
    g.fillSmoothCircle(cx + 6, cy + 2, 4, c, bg);
    g.fillRect(cx - 5, cy + 2, 11, 5, c);
  }
  uint16_t colorOf(const digest::Line& l) const {
    if (l.level == digest::URGENT) return col::bad;
    if (l.level == digest::LOOK) return col::warn;
    if (l.level == digest::TIP) return col::dim;
    if (!strcmp(l.id, "sun")) return SUN;
    if (!strcmp(l.id, "moon")) return MOON;
    if (!strcmp(l.id, "night")) return col::good;
    if (!strcmp(l.id, "weather")) return CLOUD;
    const App* a = findApp(l.app);
    return a ? a->color : color;
  }
  void sign(TFT_eSprite& g, const digest::Line& l, int cx, int cy, uint16_t c, uint16_t bg) const {
    static const struct { const char* id; Icon icon; } OWN[] = {{"window", Icon::Door}, {"sensor", Icon::Plus}, {"listen", Icon::Sound}, {"unusual", Icon::Chart}};
    if (!strcmp(l.id, "sun")) return sun(g, cx, cy, c, bg);
    if (!strcmp(l.id, "moon")) return moon(g, cx, cy, l.text[0] == 'F', c, bg);
    if (!strcmp(l.id, "night")) return moon(g, cx, cy, false, c, bg);
    if (!strcmp(l.id, "weather")) return cloud(g, cx, cy, c, bg);
    const App* a = findApp(l.app);
    Icon i = a ? a->icon : icon;
    for (auto& o : OWN) if (!strcmp(l.id, o.id)) i = o.icon;
    ui::icon(g, i, cx, cy, 20, c, bg);
  }
  static constexpr int ROW = 31, TEXT_X = 42, TEXT_W = 260;
  void draw(TFT_eSprite& g) override {
    ui::header(g, title, color);
    if (net::timeValid()) {
      const time_t now = time(nullptr);
      struct tm m;
      char day[16];
      localtime_r(&now, &m);
      strftime(day, sizeof day, "%a, %b ", &m);
      ui::text(g, String(day) + String(m.tm_mday), 70, 3, col::dim);
    }
    const bool quiet = !digest::real(list) && (complete || demo);
    int y = ui::TOP;
    if (quiet) {
      ui::text(g, "All quiet, nothing to do", SCREEN_W / 2, 32, col::text, 2, ui::C);
      ui::text(g, list.n ? "This page can know more:" : "Alarms, air and battery show up here.", SCREEN_W / 2, 52, col::dim, 1, ui::C);
      y = 76;
    }
    const int rows = (ui::BOTTOM + 1 - y) / ROW, y0 = y;
    top = constrain(top, max(0, sel - rows + 1), sel);
    top = constrain(top, 0, max(0, list.n - rows));
    const bool more = list.n > rows;
    for (int i = top; i < min(list.n, top + rows); i++, y += ROW) {
      const digest::Line& l = list.line[i];
      const bool on = i == sel;
      const uint16_t c = colorOf(l), bg = on ? ui::blend(col::panel, color, 60) : col::bg;
      if (on) g.fillRoundRect(4, y, SCREEN_W - (more ? 14 : 8), ROW - 1, 5, bg);
      g.fillRoundRect(4, y + 3, 3, ROW - 7, 1, c);
      sign(g, l, 24, y + 15, c, bg);
      const bool two = *l.more;
      ui::text(g, ui::fit(g, l.text, TEXT_W), TEXT_X, y + (two ? 0 : 7), l.level == digest::OKAY || l.level == digest::TIP ? col::text : c);
      if (two) ui::text(g, ui::fit(g, l.more, TEXT_W), TEXT_X, y + 14, col::dim);
    }
    if (more) {
      const int h = rows * ROW - 1, th = max(12, h * rows / list.n);
      g.fillRoundRect(SCREEN_W - 6, y0, 3, h, 1, col::panel);
      g.fillRoundRect(SCREEN_W - 6, y0 + (h - th) * top / (list.n - rows), 3, th, 1, color);
    }
    ui::footer(g, list.n > 1 ? "Choose" : "", list.n ? "Open" : "");
  }

  // ---------------------------------------------------------------- commands
  const char* help() override { return "list (what matters now, the most useful first: alarms, air, night, weather, battery, sun)"; }
  bool command(const String& verb, const String& args) override {
    if (verb == "demo") return demoPage(args.toInt());
    if (verb.length() && verb != "list") return false;
    if (demo) endDemo();
    for (int p = 0; p < PARTS; p++) if (due(p) || p <= AIR) look(p);
    if (at[CELL] == 0) look(CELL);
    think();
    JsonDocument d;
    if (net::timeValid()) d["time"] = (long)time(nullptr);
    JsonArray l = d["lines"].to<JsonArray>();
    for (int i = 0; i < list.n; i++) {
      const digest::Line& x = list.line[i];
      JsonObject o = l.add<JsonObject>();
      o["id"] = x.id;
      o["text"] = String(x.text);
      if (*x.more) o["more"] = String(x.more);
      o["app"] = x.app;
      o["page"] = x.page;
      o["level"] = digest::levelName(x.level);
    }
    cmd::reply(d);
    return true;
  }

  static void note(digest::Note& n, room::Mood mood, const char* text, const char* more) { n.mood = mood; strlcpy(n.text, text, sizeof n.text); strlcpy(n.more, more, sizeof n.more); }
  // Invented numbers for pictures: a morning, a day with things to do, an evening, a new T-Embed, and one where nothing is going on
  bool demoPage(int n) {
    constexpr int DEMOS = 6;
    if (n < 1 || n > DEMOS) { cmd::error("demo 1 to " + String(DEMOS)); return true; }
    demo = true;
    all = digest::All();
    list.n = sel = top = 0;
    moved = false;
    struct tm m = {};
    m.tm_year = 126, m.tm_mon = 11, m.tm_mday = 30, m.tm_isdst = -1;
    m.tm_hour = n == 1 ? 7 : n == 3 || n == 4 ? 21 : 14, m.tm_min = n == 1 ? 12 : 40;
    all.now = mktime(&m);
    all.minute = m.tm_hour * 60 + m.tm_min;
    digest::Clock& c = all.clock;
    digest::Cell& b = all.cell;
    digest::Air& a = all.air;
    c.set = n != 5;
    b.ok = n != 6, b.percent = 72;
    if (n <= 4) {
      c.alarms = 2, c.alarm = all.now + (n == 1 ? 23 * 3600 + 33 * 60 : n == 2 ? 6 * 3600 + 50 * 60 : 9 * 3600 + 5 * 60), c.sun = all.now + (n == 1 ? 25 : n == 2 ? 144 : 596) * 60, c.rises = n != 2;
      strlcpy(c.longer, "31 seconds longer than yesterday", sizeof c.longer);
      a.sensor = true;
      strlcpy(a.temp, "70 F", sizeof a.temp), strlcpy(a.humid, "46%", sizeof a.humid);
      a.sky = room::outlook(n == 1 ? -2.4f : 0.4f, 1012);
      a.night.known = a.night.air = true, a.night.score = 86, a.night.word = "Good air";
      strlcpy(a.night.range, "67 to 70 F, 45 to 51%", sizeof a.night.range);
      b.lastsH = 70;
      strlcpy(b.lasts, "2 days", sizeof b.lasts);
    }
    if (n == 2) {
      b.percent = 12, b.left = 50;
      strlcpy(b.leftText, "50 min", sizeof b.leftText);
      c.timer = 252;
      a.fresh = room::freshness(1432), a.ppm = 1432;
      a.feel = room::comfort(22, 74);
      strlcpy(a.humid, "74%", sizeof a.humid);
      note(a.odd, room::NOTE, "3.4 F warmer than usual", "At this time it mostly is 68 F");
      strlcpy(all.device.version, FW_VERSION, sizeof all.device.version), strlcpy(all.device.before, "2.4.0", sizeof all.device.before);
      all.device.fresh = true;
    }
    if (n == 3) c.fullMoon = all.now - 3600;
    if (n == 4) {
      b.percent = 22;
      strlcpy(b.lasts, "8 hours", sizeof b.lasts), b.lastsH = 36;
      note(a.open, room::NOTE, "A window is open since 8:52 PM", "It got 8 F colder in 48 minutes");
      a.sky = room::outlook(-6.8f, 1001);
      c.newMoon = all.now + 3600;
    }
    if (n == 5) b.percent = 71, b.left = 430, b.habit = false, strlcpy(b.leftText, "7 h 10 min", sizeof b.leftText);
    think();
    if (!isOpen(this)) openApp(id);
    noteActivity();
    JsonDocument d;
    d["ok"] = true;
    d["pages"] = DEMOS;
    cmd::reply(d);
    return true;
  }
  void endDemo() {
    if (!demo) return;
    demo = known = noted = false;
    all = digest::All();
    list.n = sel = top = 0;
    moved = complete = false;
    for (uint32_t& t : at) t = 0;
  }
};
}  // namespace
App* todayApp() { static TodayApp a; return &a; }
