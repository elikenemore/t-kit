// Flyover: hears planes go by, and works out from their falling pitch where this device is. The work is done in flyover.cpp,
// here are its pages: Listen, The pass, Map and the code for the phone, with the start area and the rest behind a hold.
#include "apps.h"
#include "flyover.h"

namespace {
using namespace flyover;
constexpr uint16_t ACCENT = rgb(255, 150, 84), GOLD = rgb(255, 214, 120), SKY = rgb(125, 211, 252);
constexpr int WALL_W = 308, WALL_H = 100, Y0 = ui::HEAD;  // the picture of the sound: a column every quarter of a second
constexpr float PITCH_LO = 40, PITCH_HI = 600;                     // Hz at its bottom and top

// Colours of the sound and of the likely places. The screen wants its two bytes swapped.
uint16_t swap16(uint16_t c) { return c << 8 | c >> 8; }
struct Stop { uint8_t at, r, g, b; };
void ramp(uint16_t* out, const Stop* s) {
  for (int i = 0; i < 256; i++) {
    while (i > s[1].at) s++;
    float t = (float)(i - s[0].at) / (s[1].at - s[0].at);
    out[i] = swap16(rgb(s[0].r + (s[1].r - s[0].r) * t, s[0].g + (s[1].g - s[0].g) * t, s[0].b + (s[1].b - s[0].b) * t));
  }
}
const Stop SOUND[] = {{0, 6, 6, 16}, {45, 26, 14, 64}, {90, 88, 22, 130}, {135, 196, 40, 120}, {180, 252, 112, 48}, {220, 255, 204, 92}, {255, 255, 252, 236}};
const Stop PLACES[] = {{0, 9, 16, 28}, {30, 24, 24, 62}, {90, 92, 30, 124}, {150, 214, 54, 96}, {205, 255, 150, 60}, {255, 255, 240, 190}};

float hzAt(float y) { return PITCH_LO * powf(PITCH_HI / PITCH_LO, 1 - (y + 0.5f) / WALL_H); }
float rowOf(float hz) { return WALL_H * (1 - logf(hz / PITCH_LO) / logf(PITCH_HI / PITCH_LO)) - 0.5f; }

// One pixel mixed with what is there already
void mix(TFT_eSprite& g, int x, int y, uint16_t c, uint8_t a) {
  if (x < 0 || x >= SCREEN_W || y < Y0 || y >= 152) return;
  uint16_t& p = ((uint16_t*)g.getPointer())[y * SCREEN_W + x];
  p = swap16(ui::blend(swap16(p), c, a));
}
// A bright line one column further, with a soft glow around it
void glow(TFT_eSprite& g, int x, float y, float before, uint16_t c, float a) {
  int lo = lroundf(std::min(y, before)), hi = lroundf(std::max(y, before));
  if (hi - lo > 30) lo = hi = lroundf(y);
  for (int k = lo; k <= hi; k++) mix(g, x, k, c, 255 * a);
  mix(g, x, lo - 1, c, 120 * a); mix(g, x, hi + 1, c, 120 * a);
  mix(g, x, lo - 2, c, 50 * a);  mix(g, x, hi + 2, c, 50 * a);
  mix(g, x, lo - 3, c, 20 * a);  mix(g, x, hi + 3, c, 20 * a);
}

String length(float m) {  // as exact as it deserves
  if (engine().feet()) {
    float ft = m * 3.281f;
    if (ft < 300) return String((int)(ceilf(ft / 10) * 10)) + " ft";
    if (ft < 1525) return String((int)(roundf(ft / 50) * 50)) + " ft";
    return m < 15900 ? String(m / 1609.3f, 1) + " mi" : String((int)roundf(m / 1609.3f)) + " mi";
  }
  if (m < 100) return String((int)(ceilf(m / 10) * 10)) + " m";
  if (m < 975) return String((int)(roundf(m / 50) * 50)) + " m";
  return m < 9950 ? String(m / 1000, 1) + " km" : String((int)roundf(m / 1000)) + " km";
}
String kmText(int km) { return engine().feet() ? String((int)roundf(km / 1.609f)) + " mi" : String(km) + " km"; }
String ago(double s) {
  if (s < 0) s = 0;
  return s < 60 ? String((int)s) + " s ago" : s < 5400 ? String((int)(s / 60 + 0.5)) + " min ago" : String((int)(s / 3600 + 0.5)) + " h ago";
}
String planesText(int n) { return String(n) + (n == 1 ? " plane" : " planes"); }
String typeName(const char* t) {
  static const char* const T[][2] = {
    {"C150", "Cessna 150"}, {"C152", "Cessna 152"}, {"C172", "Cessna 172"}, {"C182", "Cessna 182"}, {"C206", "Cessna 206"}, {"C208", "Cessna Caravan"}, {"C210", "Cessna 210"},
    {"P28A", "Piper Cherokee"}, {"P28R", "Piper Arrow"}, {"PA32", "Piper Saratoga"}, {"PA34", "Piper Seneca"}, {"PA44", "Piper Seminole"}, {"PA46", "Piper Malibu"},
    {"SR20", "Cirrus SR20"}, {"SR22", "Cirrus SR22"}, {"BE33", "Bonanza"}, {"BE35", "Bonanza"}, {"BE36", "Bonanza"}, {"BE58", "Baron"}, {"BE9L", "King Air"}, {"BE20", "King Air"},
    {"B350", "King Air"}, {"PC12", "Pilatus PC-12"}, {"TBM9", "TBM 900"}, {"DA40", "Diamond DA40"}, {"DA42", "Diamond DA42"}, {"DV20", "Diamond Katana"}, {"DH8D", "Dash 8"},
    {"AT72", "ATR 72"}, {"AT75", "ATR 72"}, {"AT76", "ATR 72"}, {"AT45", "ATR 42"}, {"C130", "Hercules"}, {"C30J", "Hercules"}, {"R22", "Robinson R22"}, {"R44", "Robinson R44"},
    {"B407", "Bell 407"}, {"B06", "Bell 206"}, {"H60", "Black Hawk"}, {"EC35", "Airbus H135"}, {"B737", "Boeing 737"}, {"B738", "Boeing 737"}, {"B39M", "Boeing 737"},
    {"A319", "Airbus A319"}, {"A320", "Airbus A320"}, {"A20N", "Airbus A320"}, {"A321", "Airbus A321"}, {"A21N", "Airbus A321"}, {"E75L", "Embraer 175"}, {"CRJ7", "CRJ 700"}, {"CRJ9", "CRJ 900"}};
  for (auto& k : T) if (!strcmp(k[0], t)) return k[1];
  return t;
}

enum Page : uint8_t { LISTEN, PASS, MAP, CODE, PAGES };
enum Sub : uint8_t { NONE, OPTIONS, AREA, TOWNS, AROUND, HOW };
constexpr int PREVIEWS = 12;

// What the pages show instead of the real thing, for pictures of them
struct Fake {
  Show show;
  String status;
  int planes = 12;
  float level = 0.4f, lines = 1;
  double now = 1790000000;
  bool demo = false, area = true;
  double secretLat = 0, secretLon = 0;
  ~Fake() { for (Keep* k : show.kept) delete k; free(show.all.heat); free(show.near.heat); }
};

class FlyoverApp : public App {
 public:
  FlyoverApp() : App("flyover", "Flyover", "Hear a plane, find where you are", Icon::Globe, ACCENT) {}

  void enter() override {
    wall_ = (uint16_t*)ps_malloc(WALL_W * WALL_H * 2);
    tint_ = (uint16_t*)malloc(256 * 2);
    if (tint_) ramp(tint_, SOUND);
    for (int y = 0; y < WALL_H; y++) {  // the bins that a row stands for
      float a = std::max(hzAt(y + 0.5f) / fly::DF - fly::BIN0, 0.0f), b = hzAt(y - 0.5f) / fly::DF - fly::BIN0;
      from_[y] = std::min(a, fly::BINS - 2.0f);
      to_[y] = std::min(b, fly::BINS - 1.0f);
    }
    wipe();
    page_ = LISTEN;
    sub_ = NONE;
    wide_ = false;
    vm_ = NAN;
    pick_ = -1;
    engine().open();
    if (demoNext_) startDemo();
    demoNext_ = false;
    seenPass_ = engine().newPass;
    seenAnswer_ = engine().newAnswer;
  }
  void exit() override {
    engine().close();
    delete fake_;
    fake_ = nullptr;
    free(wall_);
    free(tint_);
    wall_ = tint_ = nullptr;
    list_.clear();
    leds::off();
  }
  void background() override { engine().poll(); }
  bool keepAwake() override { return engine().mode != OFF; }  // planes come when they come

  // ================================================================ input
  void loop(const Input& in) override {
    Engine& e = engine();
    if (fake_) {
      if (!in.any()) { lights(fake_->level, 34); return; }
      leavePreview();
      return;
    }
    listen();
    news();
    if (e.lookupError.length()) ui::toast(e.lookupError, col::bad, 2500), e.lookupError = "";
    if (millis() - dotsAt_ > 1000) dotsAt_ = millis(), e.refreshDots();
    if (typing_.active()) { typing_.handle(in); return; }
    if (in.any()) auto_ = false, backAt_ = 0;
    if (sub_ != NONE) { menu(in); return; }
    if (in.hold) { open(OPTIONS); return; }
    if (in.back) {
      if (page_ != LISTEN) page_ = LISTEN;
      else if (e.mode == DEMO) endDemo();
      else goHome();
      return;
    }
    if (in.turn) {
      int was = page_;
      page_ = (Page)constrain((int)page_ + in.turn, 0, PAGES - 1);
      if (page_ != was) sfx::tick(), arrive();
    }
    if (!in.click) return;
    if (page_ == LISTEN) {
      if (e.mode == OFF) e.go(LIVE);
      else open(OPTIONS);
    } else if (page_ == PASS) {
      int n = e.show.kept.size();
      if (n > 1) pick_ = (shown(n) + n - 1) % n, sfx::tick();
    } else if (page_ == MAP) wide_ = !wide_, sfx::tick();
    else if (e.show.best().state == fly::Solver::TWO) which_ ^= 1, sfx::tick();
  }

  // ================================================================ drawing
  void draw(TFT_eSprite& g) override {
    if (typing_.active()) { typing_.draw(g, ACCENT); return; }
    if (sub_ != NONE) { drawMenu(g); return; }
    Engine& e = engine();
    ui::header(g, "Flyover", ACCENT);
    for (int i = 0; i < PAGES; i++) {
      if (i == page_) g.fillRoundRect(84 + i * 9 - 1, 9, 9, 5, 2, ACCENT);
      else g.fillCircle(84 + i * 9 + 3 + (i > page_ ? 1 : 0), 11, 1, col::dim);
    }
    if (fake_ ? fake_->demo : e.mode == DEMO) {
      g.fillRoundRect(128, 5, 34, 13, 4, GOLD);
      ui::text(g, "DEMO", 145, 8, col::bg, 0, ui::C);
    }
    const Show& s = fake_ ? fake_->show : e.show;
    Hold hold;
    if (page_ == LISTEN) drawListen(g, s);
    else if (page_ == PASS) drawPass(g, s);
    else if (page_ == MAP) drawMap(g, s);
    else drawCode(g, s);
  }

  // ================================================================ commands
  const char* help() override { return "status | listen | stop | demo | clear | area <town>|<lat> <lon> [km]|auto|off | units ft|m | columns <from> <most> | sky <seconds> | clip | result <json> | preview <1-12>"; }
  bool command(const String& verb, const String& args) override {
    Engine& e = engine();
    if (verb == "listen") {
      if (!isOpen(this)) openApp(id);
      else if (e.mode == DEMO) endDemo();
      else e.go(LIVE);
      cmd::ok();
      return true;
    }
    if (verb == "stop") {
      if (isOpen(this)) e.go(OFF);
      cmd::ok();
      return true;
    }
    if (verb == "demo") {
      if (isOpen(this)) startDemo();
      else demoNext_ = true, openApp(id);
      cmd::ok();
      return true;
    }
    if (verb == "clear") {
      if (isOpen(this)) e.clear();
      cmd::ok();
      return true;
    }
    if (verb == "preview") {
      int n = args.toInt();
      if (!isOpen(this)) cmd::error("open flyover first");
      else if (n < 1 || n > PREVIEWS) cmd::error("preview takes 1 to 12");
      else preview(n), cmd::ok();
      return true;
    }
    return e.command(verb, args);
  }

 private:
  uint16_t *wall_ = nullptr, *tint_ = nullptr;
  float from_[WALL_H], to_[WALL_H];
  float ridge_[WALL_W];        // row of the strongest tone in each column, -1 = none
  uint8_t held_[WALL_W];       // for how many columns it was there
  uint32_t drawn_ = 0, run_ = 0;
  float hue_ = 250, glow_ = 0, tone_ = 0;
  Page page_ = LISTEN;
  Sub sub_ = NONE;
  ui::List list_;
  ui::TextEntry typing_;
  bool wide_ = false, auto_ = false, demoNext_ = false;
  int pick_ = -1, which_ = 0, skip_ = 0, lines_ = 0;  // pick_: the pass to show, -1 = the newest
  uint32_t dotsAt_ = 0, backAt_ = 0, seenPass_ = 0, seenAnswer_ = 0, flashAt_ = 0, ledAt_ = 0;
  float vx_ = 0, vy_ = 0, vm_ = NAN;  // the map as it is on the screen now: gliding to where it should be
  Fake* fake_ = nullptr;

  static bool maybeRoad(const Keep& k) { return k.pass.road() && !(k.match > 0); }  // slow and close: a car on a fast road sounds the same
  int shown(int n) const { return pick_ < 0 || pick_ >= n ? n - 1 : pick_; }
  void arrive() { vm_ = NAN; }
  void startDemo() {
    sub_ = NONE;
    page_ = LISTEN;
    pick_ = -1;
    auto_ = true;
    engine().go(DEMO);
  }
  void endDemo() {
    auto_ = false;
    pick_ = -1;
    engine().go(LIVE);
    ui::toast("Demo ended. Listening again");
  }

  // Passes and answers since the last look
  void news() {
    Engine& e = engine();
    if (seenPass_ != e.newPass) {
      seenPass_ = e.newPass;
      pick_ = -1;
      flashAt_ = millis();
      sfx::tone(784, 90, 0.6f); sfx::tone(740, 90, 0.6f); sfx::tone(622, 90, 0.6f); sfx::tone(587, 220, 0.6f);  // a small plane going by
      if (auto_) page_ = PASS;
      else if (page_ != PASS && sub_ == NONE) {
        bool road;
        { Hold hold; road = !e.show.kept.empty() && maybeRoad(*e.show.kept.back()); }
        ui::toast(road ? "Heard a plane or a fast car" : "Heard a plane", ACCENT);
      }
    }
    if (seenAnswer_ != e.newAnswer) {
      seenAnswer_ = e.newAnswer;
      wide_ = false;
      which_ = 0;
      auto state = e.show.best().state;
      if (state == fly::Solver::GOOD) sfx::ok(), flashAt_ = millis();
      if (auto_ && state != fly::Solver::NOTHING) {
        page_ = MAP;
        arrive();
        wide_ = state != fly::Solver::GOOD;
        backAt_ = state == fly::Solver::GOOD ? 0 : millis() + 6000;  // the second plane is still to come
      } else if (state == fly::Solver::GOOD && page_ != MAP) ui::toast("Found the place. See the map");
    }
    if (backAt_ && (int32_t)(millis() - backAt_) > 0) {
      backAt_ = 0;
      if (auto_ && page_ == MAP) page_ = LISTEN;
    }
  }

  // ================================================================ the wall of sound
  void wipe() {
    if (wall_ && tint_) for (int i = 0; i < WALL_W * WALL_H; i++) wall_[i] = tint_[0];
    for (int x = 0; x < WALL_W; x++) ridge_[x] = -1, held_[x] = 0;
    drawn_ = 0;
  }
  void listen() {
    Engine& e = engine();
    if (!e.ready() || !wall_ || !tint_) return;
    if (run_ != e.run) run_ = e.run, wipe();
    uint32_t made = e.ear->made;
    if (made < drawn_) wipe();
    if (made - drawn_ > WALL_W) drawn_ = made - WALL_W;
    for (int k = 0; k < 12 && drawn_ < made; k++) {  // a dozen at a time, so turning a page never stalls
      const uint8_t* r = e.ear->row(drawn_);
      const float* floor = e.ear->floor;
      float v[WALL_H];
      for (int y = 0; y < WALL_H; y++) {
        auto at = [&](int i) { return r[i] - floor[i]; };
        int a = (int)from_[y], b = (int)to_[y];
        float w = from_[y] - a, top = at(a) * (1 - w) + at(a + 1) * w;
        for (int i = a + 1; i <= b; i++) top = std::max(top, at(i));  // up high a row stands for many: a thin tone must not get lost
        v[y] = constrain((top - 6 - (b - a) * 0.5f) * 4.8f, 0.0f, 255.0f);
      }
      column(drawn_++, v);
    }
    lights(e.mode == OFF ? 0 : e.level.load(), tone_);
  }
  void column(uint32_t c, const float* v) {
    int x = c % WALL_W, was = (x + WALL_W - 1) % WALL_W;
    float best = 0, at = -1;
    for (int y = 0; y < WALL_H; y++) wall_[y * WALL_W + x] = tint_[(int)v[y]];
    for (int y = 3; y < WALL_H - 3; y++) {  // the clearest tone: a narrow peak, better still where the last one was
      if (v[y] < v[y - 1] || v[y] < v[y + 1]) continue;
      float s = v[y] - (v[y - 3] + v[y + 3]) / 2;
      if (ridge_[was] >= 0) s += std::max(0.0f, 60 - 25 * fabsf(ridge_[was] - y));
      if (s < 75 || s < best) continue;
      best = s;
      float d = v[y - 1] - 2 * v[y] + v[y + 1];
      at = y + (d < 0 ? constrain(0.5f * (v[y - 1] - v[y + 1]) / d, -0.5f, 0.5f) : 0);
    }
    ridge_[x] = at;
    held_[x] = at < 0 ? 0 : ridge_[was] >= 0 && fabsf(ridge_[was] - at) < 3 ? std::min(held_[was] + 1, 250) : 1;
    tone_ = held_[x] > 5 ? hzAt(at) : 0;
  }
  // The ring breathes with the sound. Low is violet, high is gold; a tone that stays makes it bright
  void lights(float level, float hz) {
    if (millis() - ledAt_ < 33) return;
    ledAt_ = millis();
    float want = hz > 0 ? 270 + 130 * constrain(logf(hz / 50) / logf(8), 0.0f, 1.0f) : 255;
    hue_ += (want - hue_) * 0.12f;
    glow_ += (level * (hz > 0 ? 1.0f : 0.45f) - glow_) * (level > glow_ ? 0.3f : 0.06f);
    float flash = flashAt_ ? 1 - (millis() - flashAt_) / 1800.0f : 0;
    for (int i = 0; i < 8; i++) {
      float wave = 0.6f + 0.4f * sinf(millis() / 700.0f + i * TWO_PI / 8), v = 10 + 200 * glow_ * wave;
      if (flash > 0) v = std::max(v, 230 * flash);
      leds::hsv(i, (int)(flash > 0 ? 40 : hue_ + i * 3) % 360, flash > 0 ? 190 : 235, std::min(v, 255.0f));
    }
    leds::show();
  }

  // ================================================================ page: listen
  double newest() const { return fake_ ? fake_->now : engine().ear->timeOf(engine().ear->made - 1); }
  bool sounding() const { return fake_ || (engine().ready() && engine().ear->made); }
  void drawListen(TFT_eSprite& g, const Show& s) {
    Engine& e = engine();
    if (!wall_ || !tint_) { ui::message(g, "Too little free memory", "Restart the device and try again", ACCENT); return; }
    uint16_t* to = (uint16_t*)g.getPointer();
    int x0 = drawn_ % WALL_W;  // the oldest column
    for (int y = 0; y < WALL_H; y++) {
      uint16_t *line = to + (Y0 + y) * SCREEN_W, *from = wall_ + y * WALL_W;
      memcpy(line, from + x0, (WALL_W - x0) * 2);
      memcpy(line + WALL_W - x0, from, x0 * 2);
    }
    for (int hz : {50, 100, 200, 400}) {
      int y = Y0 + lroundf(rowOf(hz));
      for (int x = hz == 400 ? 46 : 26; x < WALL_W; x += 4) mix(g, x, y, col::text, 38);
      ui::text(g, String(hz) + (hz == 400 ? " Hz" : ""), 4, y - 3, ui::blend(col::bg, col::text, 170), 0);
    }
    // the tone that is followed right now
    float before = -1;
    for (int x = 0; x < WALL_W; x++) {
      int c = (x0 + x) % WALL_W;
      if (ridge_[c] < 0 || held_[c] < 2) { before = -1; continue; }
      float y = Y0 + ridge_[c];
      int run = held_[c], ahead = 0;  // a tone that will last is drawn from its first column on
      while (ahead < 10 && x + ahead + 1 < WALL_W && held_[(c + ahead + 1) % WALL_W] > held_[(c + ahead) % WALL_W]) ahead++;
      float a = constrain((run + ahead - 7) / 8.0f, 0.0f, 1.0f);
      if (a > 0) glow(g, x, y, before < 0 ? y : before, rgb(190, 240, 255), a * 0.8f);
      before = y;
    }
    // the curves of the passes that were found
    if (sounding()) {
      double end = newest();
      for (const Keep* k : s.kept) {
        const fly::Pass& p = k->pass;
        int c = WALL_W - 1 - (int)((end - p.tc) / fly::COL_S);
        if (c + p.to * 4 < 0) continue;
        uint16_t ink = p.kind == fly::Pass::PLANE ? GOLD : col::dim;
        before = -1;
        for (int x = std::max(0, c + (int)(p.from * 4)); x < std::min(WALL_W, c + (int)(p.to * 4)); x++) {
          float y = Y0 + rowOf(p.at(p.tc + (x - c) * fly::COL_S) * k->tone);
          if (y >= Y0 && y < Y0 + WALL_H) glow(g, x, y, before < 0 ? y : before, ink, 1);
          before = y;
        }
        if (c > 20 && c < WALL_W - 20) {
          int y = Y0 + rowOf(p.hz * k->tone) - 16;
          g.fillTriangle(c - 3, y, c + 3, y, c, y + 4, ink);
        }
      }
    }
    // how loud it is
    float level = fake_ ? fake_->level : e.level.load();
    for (int i = 0; i < 20; i++) {
      bool on = i < level * 20 + 0.3f;
      g.fillRect(WALL_W + 3, Y0 + WALL_H - 5 - i * 5, 7, 3, on ? swap16(tint_[std::min(255, 70 + i * 9)]) : col::panel);
    }
    // in words
    bool bad = false;
    String line = fake_ ? fake_->status : status(s, bad), sky = (fake_ ? fake_->area : e.mode == DEMO || e.home().set) ? planesText(fake_ ? fake_->planes : e.planes.load()) : String();
    int right = SCREEN_W - 8;
    if (sky.length()) {
      right -= ui::text(g, sky, right, 130, SKY, 1, ui::R) + 6;
      plane(g, right - 6, 138, 0.8f, 0.6f, SKY, 0.8f);
      right -= 20;
    }
    int x = 8;
    if (!fake_ && e.busy != Engine::REST) ui::spinner(g, 15, 138, 6, ACCENT), x = 28;
    ui::text(g, ui::fit(g, line, right - x), x, 130, bad ? col::warn : col::text);
    ui::footer(g, "Pages", e.mode == OFF && !fake_ ? "Listen" : "Options", !fake_ && e.mode == DEMO ? "End demo" : "Back");
  }
  String status(const Show& s, bool& bad) {
    Engine& e = engine();
    if (e.mode == OFF) return "Stopped. Press to listen";
    const Answer& a = s.best();
    if (e.mode == DEMO && e.demoOver) return a.state == fly::Solver::GOOD ? "Demo done. See the map" : "Demo done";
    if (e.busy == Engine::SEARCHING) return "Checking the last minute";
    if (e.busy == Engine::SOLVING) return "Working out the place";
    if (e.micBad) return bad = true, "The microphone did not start";
    if (e.mode == LIVE && !e.home().set) return "Hold the knob to pick a start area";
    String why = e.why();
    if (why.length()) return bad = true, why;
    if (a.state == fly::Solver::GOOD) return "Found the place. See the map";
    int n = 0;
    double last = 0;
    bool road = false;
    for (const Keep* k : s.kept) if (k->pass.kind == fly::Pass::PLANE) n++, last = k->pass.tc, road = maybeRoad(*k);
    if (n) return (road ? "Heard a plane or a car " : "Heard a plane ") + ago(e.now() - last);
    return "Listening for planes";
  }

  // ================================================================ page: the pass
  void drawPass(TFT_eSprite& g, const Show& s) {
    int n = s.kept.size();
    if (!n) {
      ui::message(g, "No plane heard yet", "When one flies by, its falling pitch\nshows up here", ACCENT);
      ui::footer(g, "Pages", "");
      return;
    }
    const Keep& k = *s.kept[shown(n)];
    const fly::Pass& p = k.pass;
    bool isPlane = p.kind == fly::Pass::PLANE;
    uint16_t* to = (uint16_t*)g.getPointer() + Y0 * SCREEN_W;
    if (k.pic && tint_) for (int i = 0; i < PIC_W * PIC_H; i++) to[i] = tint_[k.pic[i]];
    auto row = [&](float hz) { return Y0 + PIC_H * (1 - logf(hz / k.lo) / logf(k.hi / k.lo)) - 0.5f; };
    auto time = [&](float x) { return (x + 0.5f - PIC_W / 2) * (2 * PIC_S / PIC_W); };
    float mid = p.hz * k.tone;
    // the true pitch, and the moment it was heard
    for (int x = 0; x < PIC_W; x += 5) mix(g, x, row(mid), col::text, 70), mix(g, x + 1, row(mid), col::text, 70);
    for (int y = Y0; y < Y0 + PIC_H; y += 5) mix(g, PIC_W / 2, y, col::text, 70), mix(g, PIC_W / 2, y + 1, col::text, 70);
    float before = -1;
    for (int x = 0; x < PIC_W; x++) {
      float t = time(x), y = row(p.at(p.tc + t) * k.tone);
      bool heard = t >= p.from && t <= p.to;
      if (y < Y0 || y >= Y0 + PIC_H - 1) { before = -1; continue; }
      if (heard) glow(g, x, y, before < 0 ? y : before, isPlane ? GOLD : col::text, 1);
      else if (x % 6 < 3) mix(g, x, y, isPlane ? GOLD : col::text, 120);
      before = y;
    }
    float up = p.at(p.tc - 50) * k.tone, down = p.at(p.tc + 50) * k.tone;
    auto tag = [&](float hz, int x, ui::Align a) {
      int y = constrain((int)row(hz) + (a == ui::L ? -13 : 7), Y0 + 2, Y0 + PIC_H - 10);
      ui::text(g, String((int)roundf(hz)) + " Hz", x + 1, y + 1, col::bg, 0, a);
      ui::text(g, String((int)roundf(hz)) + " Hz", x, y, col::text, 0, a);
    };
    tag(up, 5, ui::L);
    tag(down, SCREEN_W - 5, ui::R);
    ui::text(g, "1 min before", 5, Y0 + PIC_H - 9, col::dim, 0);
    ui::text(g, "1 min after", SCREEN_W - 5, Y0 + PIC_H - 9, col::dim, 0, ui::R);
    double now = fake_ ? fake_->now : engine().now();
    String which = (n > 1 ? String(shown(n) + 1) + " of " + n + ", " : String()) + ago(now - p.tc);
    ui::text(g, which, SCREEN_W - 5, Y0 + 4, col::text, 0, ui::R);
    // and in numbers
    auto cell = [&](int x, int w, const char* label, const String& value, const String& more, uint16_t c) {
      ui::text(g, label, x, Y0 + PIC_H + 3, col::dim, 0);
      ui::text(g, ui::fit(g, value, w), x, Y0 + PIC_H + 12, c);
      ui::text(g, ui::fit(g, more, w, 0), x, Y0 + PIC_H + 29, col::dim, 0);
    };
    int y = Y0 + PIC_H + 4;
    for (int x : {80, 156, 216}) g.drawFastVLine(x, y, 32, col::panel2);
    cell(8, 70, "SPEED", String((int)(roundf(p.speed() * (engine().feet() ? 2.237f : 3.6f) / 5) * 5)) + (engine().feet() ? " mph" : " km/h"), "in the air", col::text);
    cell(88, 66, "DISTANCE", length(p.far()), "at closest", col::text);
    cell(164, 50, "PITCH", String((int)roundf(mid)) + " Hz", "fell " + String((int)roundf(up - down)), col::text);
    if (!isPlane) cell(224, 92, "WHAT", "A car, maybe", "not used", col::dim);
    else if (k.match > 0) {
      String kind = typeName(k.type), name = k.flight[0] ? String(k.flight) : kind;
      name.trim();
      cell(224, 92, k.match > 0.85f ? "PLANE" : "PLANE, MAYBE", name.length() ? name : String("No name"), kind.length() ? kind : String("type unknown"), GOLD);
    } else if (maybeRoad(k)) cell(224, 92, "WHAT", "Plane or car", "on no list yet", col::text);
    else cell(224, 92, "PLANE", "Not known", String((int)p.sure) + "% a plane", col::text);
    ui::footer(g, "Pages", n > 1 ? "Next pass" : "", "Back", "Options");
    if (k.match > 0 && k.height > 0 && isPlane) {
      String h = engine().feet() ? String((int)(roundf(k.height * 3.281f / 50) * 50)) + " ft high" : String((int)(roundf(k.height / 10) * 10)) + " m high";
      ui::text(g, h, 5, Y0 + 4, GOLD, 0);
    }
  }

  // ================================================================ page: map
  // A small plane seen from above. dx, dy: which way it flies on the screen
  static void plane(TFT_eSprite& g, float x, float y, float dx, float dy, uint16_t c, float size = 1) {
    float l = sqrtf(dx * dx + dy * dy);
    if (l < 0.01f) dx = 0, dy = -1, l = 1;
    dx *= size / l;
    dy *= size / l;
    auto px = [&](float along, float side) { return (int)lroundf(x + dx * along - dy * side); };
    auto py = [&](float along, float side) { return (int)lroundf(y + dy * along + dx * side); };
    g.fillTriangle(px(3, 0), py(3, 0), px(-2, 7), py(-2, 7), px(-2, -7), py(-2, -7), c);
    g.fillTriangle(px(-4, 0), py(-4, 0), px(-7, 3), py(-7, 3), px(-7, -3), py(-7, -3), c);
    g.drawLine(px(7, 0), py(7, 0), px(-6, 0), py(-6, 0), c);
    g.drawLine(px(6, 0.7f), py(6, 0.7f), px(-5, 0.7f), py(-5, 0.7f), c);
  }
  static void ring(TFT_eSprite& g, float cx, float cy, float r, uint16_t c, uint8_t a, float dash = 0) {
    if (r < 2) return;
    int n = std::min(720, (int)(TWO_PI * r) + 1);
    for (int i = 0; i < n; i++) {
      float t = TWO_PI * i / n;
      if (dash && fmodf(t * r, dash * 2) > dash) continue;
      mix(g, lroundf(cx + r * cosf(t)), lroundf(cy + r * sinf(t)), c, a);
    }
  }
  void drawMap(TFT_eSprite& g, const Show& s) {
    Engine& e = engine();
    const Answer& a = s.best();
    bool demo = fake_ ? fake_->demo : e.mode == DEMO, area = fake_ ? fake_->area : demo || e.home().set;
    if (!area) {
      ui::message(g, "No start area yet", "Hold the knob, then pick Start area.\nA town near you is enough", ACCENT);
      ui::footer(g, "Pages", "", "Back", "Options");
      return;
    }
    // glide to the wanted view
    const View& close = s.close();
    bool nearView = !wide_ && close.mpp > 0;
    float wx = nearView ? close.x : 0, wy = nearView ? close.y : 0, wm = nearView ? close.mpp : s.radius * 2.1f / MAP_H;
    if (isnan(vm_)) vx_ = wx, vy_ = wy, vm_ = logf(wm);
    ui::ease(vm_, logf(wm), 160);
    ui::ease(vx_, wx, 130);
    ui::ease(vy_, wy, 130);
    const float mpp = expf(vm_), cx = MAP_W / 2, cy = Y0 + MAP_H / 2;
    auto sx = [&](float x) { return cx + (x - vx_) / mpp; };
    auto sy = [&](float y) { return cy - (y - vy_) / mpp; };
    // the likely places, out of whichever picture is sharper
    static uint16_t* glowing = nullptr;
    if (!glowing && (glowing = (uint16_t*)malloc(512))) ramp(glowing, PLACES);
    const View* h = nearView && s.near.heat && s.near.mpp > 0 && &close == &s.near ? &s.near : s.all.heat && s.all.mpp > 0 ? &s.all : nullptr;
    uint16_t* to = (uint16_t*)g.getPointer() + Y0 * SCREEN_W;
    if (glowing) {
      uint16_t none = glowing[0];
      for (int i = 0; i < MAP_W * MAP_H; i++) to[i] = none;
      if (h) {
        int32_t step = (int32_t)(65536 * mpp / h->mpp), x0 = (int32_t)(65536 * (MAP_W / 2 + (vx_ - h->x) / h->mpp)) - step * (MAP_W / 2);
        for (int y = 0; y < MAP_H; y++) {
          int hy = (int)floorf(MAP_H / 2 - (vy_ - h->y) / h->mpp + (y - MAP_H / 2) * mpp / h->mpp);
          if (hy < 0 || hy >= MAP_H) continue;
          const uint8_t* line = h->heat + hy * MAP_W;
          int32_t at = x0;
          for (int x = 0; x < MAP_W; x++, at += step) {
            int hx = at >> 16;
            if (hx >= 0 && hx < MAP_W) to[y * SCREEN_W + x] = glowing[line[hx]];
          }
        }
      }
    }
    // a grid with round steps
    const bool feet = engine().feet();
    static const float FEET[] = {200, 500, 1000, 2640, 5280, 2 * 5280, 5 * 5280, 10 * 5280, 20 * 5280, 50 * 5280, 100 * 5280};
    float grid = feet ? FEET[0] * 0.3048f : 100;
    for (int k = 0; grid / mpp < 38 && k < 10; k++) if (feet) grid = FEET[k + 1] * 0.3048f; else grid *= k % 3 == 1 ? 2.5f : 2;
    for (float x = floorf((vx_ - cx * mpp) / grid) * grid; sx(x) < MAP_W; x += grid) for (int y = Y0; y < Y0 + MAP_H; y++) mix(g, lroundf(sx(x)), y, SKY, 22);
    for (float y = floorf((vy_ - MAP_H / 2 * mpp) / grid) * grid; sy(y) >= Y0; y += grid) for (int x = 0; x < MAP_W; x++) mix(g, x, lroundf(sy(y)), SKY, 22);
    ring(g, sx(0), sy(0), s.radius / mpp, SKY, 120, 4);
    if (mpp > 60) ring(g, sx(0), sy(0), s.radius / 2 / mpp, SKY, 50, 2);
    // everything that is in the air
    for (const Dot& d : s.dots) {
      bool ours = false;
      for (const Keep* k : s.kept) ours |= k->match > 0 && !strcmp(k->flight, d.flight) && d.flight[0];
      uint16_t c = ours ? GOLD : SKY;
      float x = sx(d.x), y = sy(d.y);
      for (int i = 0; i + 1 < d.n; i++) line(g, i ? sx(d.tx[i]) : x, i ? sy(d.ty[i]) : y, sx(d.tx[i + 1]), sy(d.ty[i + 1]), c, 120 - i * 9);
      if (x < -8 || x > MAP_W + 8 || y < Y0 - 8 || y > Y0 + MAP_H + 8) continue;
      plane(g, x, y, d.vx, -d.vy, c, 0.8f);
    }
    // the way of the planes that were heard, and where each was closest
    for (const Keep* k : s.kept) {
      if (!(k->match > 0) || k->n < 2) continue;
      for (int i = 0; i + 1 < k->n; i++) line(g, sx(k->x[i]), sy(k->y[i]), sx(k->x[i + 1]), sy(k->y[i + 1]), GOLD, 150);
      float x = sx(k->x[k->at]), y = sy(k->y[k->at]);
      if (x < 0 || x >= MAP_W || y < Y0 || y >= Y0 + MAP_H) continue;
      if (a.places && nearView) line(g, x, y, sx(a.place[0].x), sy(a.place[0].y), GOLD, 90, 3);
      g.fillCircle(x, y, 2, GOLD);
      if (nearView) label(g, k->flight, x, y, GOLD);
    }
    // the place
    bool good = a.state == fly::Solver::GOOD, two = a.state == fly::Solver::TWO;
    int marks = good ? 1 : two ? std::min(2, a.places) : 0;
    for (int i = marks - 1; i >= 0; i--) {
      const Place& p = a.place[i];
      float x = sx(p.x), y = sy(p.y), r = std::max(good && a.r95 > 0 ? a.r95 : p.r95, 1.0f) / mpp, beat = (millis() % 2400) / 2400.0f;
      if (x < -20 || x > MAP_W + 20 || y < Y0 - 20 || y > Y0 + MAP_H + 20) continue;
      ring(g, x, y, r, col::text, 230);
      ring(g, x, y, r + 1, col::text, 90);
      ring(g, x, y, std::max(r, 10.0f) + 14 * beat, GOLD, 150 * (1 - beat));
      if (y < Y0 + 5 || y > Y0 + MAP_H - 6) continue;
      if (two) {
        g.fillCircle(x, y, 7, GOLD);
        ui::text(g, String((char)('A' + i)), x + 1, y - 3, col::bg, 0, ui::C);
      } else {
        g.fillCircle(x, y, 4, TFT_WHITE);
        g.fillCircle(x, y, 2, rgb(230, 60, 60));
      }
    }
    if (demo && a.state >= fly::Solver::TWO) {  // the demo's hidden place, to compare
      float x, y;
      hidden(a, x, y);
      int px = sx(x), py = sy(y);
      if (px > 4 && px < MAP_W - 5 && py > Y0 + 5 && py < Y0 + MAP_H - 5) {
        for (int k = 0; k < 2; k++) g.drawLine(px - 4, py - 4 + k, px + 4, py + 4 + k, col::good), g.drawLine(px - 4, py + 4 + k, px + 4, py - 4 + k, col::good);
      }
    }
    words(g, s, a, demo);
    // scale
    float bar = grid;
    int w = bar / mpp, x = MAP_W - 10 - w, y = Y0 + MAP_H - 8;
    g.fillRect(x - 5, y - 13, w + 11, 19, col::bg);
    g.drawFastHLine(x, y, w, col::text);
    g.drawFastVLine(x, y - 3, 4, col::text);
    g.drawFastVLine(x + w - 1, y - 3, 4, col::text);
    String size;
    if (feet) size = bar < 700 ? String((int)roundf(bar / 0.3048f)) + " ft" : String(bar / 1609.344f, bar < 1500 ? 1 : 0) + " mi";
    else size = bar < 1000 ? String((int)bar) + " m" : String(bar / 1000, fmodf(bar, 1000) ? 1 : 0) + " km";
    ui::text(g, size, x + w / 2, y - 11, col::text, 0, ui::C);
    ui::footer(g, "Pages", close.mpp > 0 ? wide_ ? "Closer" : "Whole area" : "", "Back", "Options");
  }
  // A thin line that lets the map through. dash > 0: pixels on and off
  static void line(TFT_eSprite& g, float x0, float y0, float x1, float y1, uint16_t c, int a, int dash = 0) {
    float dx = x1 - x0, dy = y1 - y0, n = std::max(fabsf(dx), fabsf(dy));
    if (n < 0.5f || n > 3000 || std::max(x0, x1) < 0 || std::min(x0, x1) > MAP_W || std::max(y0, y1) < Y0 || std::min(y0, y1) > Y0 + MAP_H) return;
    for (int i = 0; i <= (int)n; i++) if (!dash || i / dash % 2 == 0) mix(g, lroundf(x0 + dx * i / n), lroundf(y0 + dy * i / n), c, constrain(a, 0, 255));
  }
  static void label(TFT_eSprite& g, const String& s, int x, int y, uint16_t c) {
    int w = ui::textW(g, s, 0);
    if (!w) return;
    x = constrain(x + 6, 2, MAP_W - w - 4);
    y = constrain(y - 11, Y0 + 40, Y0 + MAP_H - 12);
    g.fillRoundRect(x - 2, y - 2, w + 4, 11, 2, col::bg);
    ui::text(g, s, x, y, c, 0);
  }
  void hidden(const Answer& a, float& x, float& y) {  // metres on the map, told from the first place
    double lat = fake_ ? fake_->secretLat : engine().secretLat, lon = fake_ ? fake_->secretLon : engine().secretLon;
    x = a.place[0].x + (lon - a.place[0].lon) * cos(lat * DEG_TO_RAD) * 111320;
    y = a.place[0].y + (lat - a.place[0].lat) * 111132;
  }
  void words(TFT_eSprite& g, const Show& s, const Answer& a, bool demo) {
    String title, more, low;
    uint16_t c = col::text;
    int heard = 0;
    for (const Keep* k : s.kept) heard += k->pass.kind == fly::Pass::PLANE;
    if (a.state == fly::Solver::GOOD) {
      title = a.odd ? "Best place so far" : "You are here";
      more = a.odd ? String("The last plane does not fit. Did you move?") : a.outside ? String("It is outside the start area")
           : a.r95 > 0 ? "about " + length(a.r95) + " around this spot" : String("Quite sure, but not certain");
      low = String(a.place[0].lat, 5) + ", " + String(a.place[0].lon, 5);
      c = GOLD;
      if (demo) {
        float x, y;
        hidden(a, x, y);
        title = "Found the hidden place";
        more = length(hypotf(x - a.place[0].x, y - a.place[0].y)) + " off. The green cross is the truth";
      }
    } else if (a.state == fly::Solver::TWO) {
      title = "One of these two places";
      more = "One more plane may decide it";
      c = GOLD;
    } else if (a.state == fly::Solver::UNSURE) {
      title = "Not sure yet";
      more = a.outside ? "You may be outside the start area" : a.odd ? "The last plane does not fit. Did you move?" : a.heard > 1 ? "The planes so far fit many places" : "One plane fits many places. Wait for more";
    } else if (heard) {
      title = "No match yet";
      String why = fake_ ? String() : engine().why();
      more = !fake_ && engine().busy == Engine::SOLVING ? String("Working it out") : why.length() ? why : !a.heard ? String("No flights to compare with yet")
           : a.heard > 1 ? String("They fit no plane. Try a wider area") : String("It fits no plane on the list");
    } else {
      title = "Waiting for a plane";
      more = planesText(fake_ ? fake_->planes : engine().planes.load()) + " around now";
    }
    int w = std::max(ui::textW(g, title, 2), ui::textW(g, more, 1)) + 16;
    // see-through, so the map goes on under it
    for (int y = Y0 + 4; y < Y0 + 42; y++) for (int x = 5; x < 5 + w; x++) mix(g, x, y, col::bg, 200);
    g.fillRect(5, Y0 + 4, 3, 38, c);
    ui::text(g, title, 13, Y0 + 6, c, 2);
    ui::text(g, more, 13, Y0 + 24, col::text, 1);
    if (low.length()) {
      int lw = ui::textW(g, low, 1) + 10;
      for (int y = Y0 + MAP_H - 20; y < Y0 + MAP_H - 2; y++) for (int x = 5; x < 5 + lw; x++) mix(g, x, y, col::bg, 200);
      ui::text(g, low, 10, Y0 + MAP_H - 19, col::text, 1);
    }
  }

  // ================================================================ page: code for the phone
  void drawCode(TFT_eSprite& g, const Show& s) {
    const Answer& a = s.best();
    if (a.state < fly::Solver::TWO || !a.places) {
      ui::message(g, "No place yet", "Once it is found, a phone can open it\nin its map app from here", ACCENT);
      ui::footer(g, "Pages", "");
      return;
    }
    bool two = a.state == fly::Solver::TWO && a.places > 1;
    const Place& p = a.place[two ? which_ : 0];
    ui::qr(g, "https://maps.google.com/?q=" + String(p.lat, 5) + "," + String(p.lon, 5), 10, 29, 118);
    ui::text(g, two ? which_ ? "Place B" : "Place A" : "On your phone", 142, 34, GOLD, 2);
    ui::paragraph(g, "Point the camera here. The spot opens in the map app.", 142, 58, 170, 3, col::text);
    ui::text(g, String(p.lat, 5) + ", " + String(p.lon, 5), 142, 110, SKY);
    ui::text(g, two ? String("One of two, not sure yet") : a.r95 > 0 ? "About " + length(a.r95) + " around" : String("Quite sure, not certain"), 142, 128, col::dim);
    ui::footer(g, "Pages", two ? which_ ? "Place A" : "Place B" : "", "Back", "Options");
  }

  // ================================================================ options
  void open(Sub s) {
    Engine& e = engine();
    sub_ = s;
    list_.clear();
    const Home& h = e.home();
    if (s == OPTIONS) {
      list_.add("Start area", h.set ? h.name : String("Not set"));
      list_.setIcon(Icon::Globe);
      list_.add(e.mode == DEMO ? "End the demo" : "Play a demo");
      list_.setIcon(Icon::Star);
      list_.add("I moved, start over");
      list_.setIcon(Icon::Ways);
      list_.add("Units", e.feet() ? "Feet, miles" : "Meters, km");
      list_.setIcon(Icon::Gear);
      list_.add("How it works");
      list_.setIcon(Icon::Question);
    } else if (s == AREA) {
      list_.add("Type a town", h.set && !h.automatic ? h.name : String());
      list_.add("Use the internet address", h.set && h.automatic ? h.name : String("rough"));
      list_.add("How far around", kmText(h.km));
      list_.add("Turn it off", h.set ? "" : "it is off");
    } else if (s == TOWNS) {
      for (auto& t : e.towns) list_.add(ui::ascii(t.name), ui::ascii(t.where));
    } else if (s == AROUND) {
      for (int km : {10, 20, 30, 50}) {
        if (km == h.km) list_.sel = list_.items.size();
        list_.add(kmText(km), km == h.km ? "now" : "");
      }
    } else skip_ = 0;
  }
  void menu(const Input& in) {
    Engine& e = engine();
    if (e.looking()) {
      waiting_ = true;
      if (in.back) sub_ = OPTIONS, open(OPTIONS);
      return;
    }
    if (waiting_) {  // the search has ended
      waiting_ = false;
      if (sub_ == AREA && !e.towns.empty()) { open(TOWNS); return; }
      if (sub_ == AREA && e.home().set && e.home().automatic) { settled(); return; }
    }
    if (in.back || in.hold) {
      if (sub_ == TOWNS || sub_ == AROUND) open(AREA);
      else if (sub_ == OPTIONS) sub_ = NONE;
      else open(OPTIONS);
      return;
    }
    if (sub_ == HOW) {
      int was = skip_;
      skip_ = constrain(skip_ + in.turn, 0, std::max(0, lines_ - 7));
      if (was != skip_) sfx::tick();
      return;
    }
    int k = list_.handle(in);
    if (k < 0) return;
    if (sub_ == OPTIONS) {
      if (k == 0) open(AREA);
      else if (k == 1) {
        if (e.mode == DEMO) sub_ = NONE, page_ = LISTEN, endDemo();
        else startDemo();
      } else if (k == 2) {
        e.clear();
        sub_ = NONE;
        page_ = LISTEN;
        pick_ = -1;
        ui::toast("Forgot the last place. Listening");
      } else if (k == 3) {
        e.setFeet(!e.feet());
        open(OPTIONS);
        list_.sel = 3;
      } else open(HOW);
    } else if (sub_ == AREA) {
      if (k < 2 && !settings.ssid.length()) ui::toast("Set up Wi-Fi first", col::warn, 2500);
      else if (k == 0) typing_.open("Town near you", "", 40, [this](const String& s) { if (s.length()) engine().findTown(s, false); });
      else if (k == 1) e.findMe();
      else if (k == 2) open(AROUND);
      else e.areaOff(), ui::toast("Start area is off"), open(AREA), list_.sel = 3;
    } else if (sub_ == TOWNS) {
      if (k >= (int)e.towns.size()) return;
      Engine::Town t = e.towns[k];
      e.setArea(t.lat, t.lon, e.home().km, t.name, false);
      e.towns.clear();
      settled();
    } else if (sub_ == AROUND) {
      static const int KM[] = {10, 20, 30, 50};
      e.setRadius(KM[k]);
      open(AREA);
      list_.sel = 2;
    }
  }
  bool waiting_ = false;
  void settled() {
    ui::toast("Start area: " + ui::ascii(engine().home().name));
    sub_ = NONE;
    page_ = LISTEN;
    vm_ = NAN;
  }
  void drawMenu(TFT_eSprite& g) {
    static const char* const NAMES[] = {"", "Flyover options", "Start area", "Which one?", "How far around", "How it works"};
    ui::header(g, NAMES[sub_], ACCENT);
    if (sub_ == HOW) {
      lines_ = ui::paragraph(g, "A plane sounds higher while it comes and lower once it leaves. How fast the pitch falls tells how far away it was, and how fast it flew. "
        "A public list says which planes are in the air and where. The place where it all fits is where this device is. "
        "One plane mostly leaves two places or more, the next one often settles it. "
        "Best outside in a quiet spot, with small propeller planes. Jets are mostly too far away and have no clear tone. "
        "The sound stays on this device and its phone page. Only the rough start area goes out: to the flight list of adsb.fi or adsb.lol, and to open-meteo.com for the weather and the height of the land. It keeps the screen on while it listens.",
        10, 30, 300, 7, col::text, skip_);
      ui::footer(g, lines_ > 7 ? "Read on" : "", "");
      return;
    }
    if (engine().looking() && !fake_) {
      ui::spinner(g, SCREEN_W / 2, 74, 14, ACCENT);
      ui::text(g, "Looking it up", SCREEN_W / 2, 100, col::dim, 1, ui::C);
      ui::footer(g, "", "");
      return;
    }
    bool note = sub_ == AREA;
    list_.draw(g, ACCENT, ui::TOP, note ? 101 : ui::BOTTOM - ui::TOP);
    if (note) {
      static const char* const SAY[] = {"Goes to adsb.fi for flights and open-meteo.com", "Asks ipwho.is, then adsb.fi and open-meteo.com", "Goes to adsb.fi for flights and open-meteo.com", "When off, nothing is sent and no place is found"};
      ui::text(g, SAY[constrain(list_.sel, 0, 3)], SCREEN_W / 2, 132, col::dim, 1, ui::C);
    }
    ui::footer(g, "Choose", "Open");
  }

  // ================================================================ previews: every page with invented data
  void leavePreview() {
    delete fake_;
    fake_ = nullptr;
    page_ = LISTEN;
    sub_ = NONE;
    vm_ = NAN;
    wipe();
  }
  static float noise() { return (esp_random() & 1023) / 1023.0f; }
  // How bright the pitch hz is at a time, for a pass with overtones in some noise
  static float bright(const fly::Pass& p, float t, float hz, float wide, float strong) {
    float v = 10 + 45 * noise() * noise() * 2, f = p.at(p.tc + t);
    float near = expf(-t * t / 900) * strong;
    static const float AMP[] = {0.75f, 1, 0.7f, 0.8f, 0.4f, 0.3f};
    for (int h = 1; h <= 6; h++) {
      float d = logf(hz / (f * h)) / wide;
      if (fabsf(d) < 3) v += 230 * near * AMP[h - 1] * expf(-d * d);
    }
    return std::min(v, 255.0f);
  }
  static Keep* invent(double tc, float hz, float mach, float tau, const char* flight, const char* type, float height) {
    Keep* k = new Keep;
    fly::Pass& p = k->pass;
    p.kind = fly::Pass::PLANE;
    p.sure = 93;
    p.tc = tc;
    p.hz = hz;
    p.mach = mach;
    p.tau = tau;
    p.from = -38;
    p.to = 34;
    k->tone = 2;
    k->hi = hz * 2 * 1.7f;
    k->lo = k->hi / 2.9f;
    k->match = 0.93f;
    strlcpy(k->flight, flight, sizeof k->flight);
    strlcpy(k->type, type, sizeof k->type);
    k->height = height;
    k->pic = (uint8_t*)ps_malloc(PIC_W * PIC_H);
    if (k->pic)
      for (int y = 0; y < PIC_H; y++) {
        float f = k->lo * powf(k->hi / k->lo, 1 - (y + 0.5f) / PIC_H);
        for (int x = 0; x < PIC_W; x++) k->pic[y * PIC_W + x] = bright(p, (x - PIC_W / 2) * 2 * PIC_S / PIC_W, f, 0.014f, 0.9f);
      }
    return k;
  }
  static void path(Keep* k, float x, float y, float dx, float dy) {
    k->n = PATH;
    k->at = PATH / 2;
    for (int i = 0; i < PATH; i++) k->x[i] = x + dx * (i - PATH / 2), k->y[i] = y + dy * (i - PATH / 2);
  }
  // Two arcs of places that fit, brightest where they cross
  static void warm(View& v, const Answer& a) {
    if (!(v.heat = (uint8_t*)ps_malloc(MAP_W * MAP_H))) return;
    for (int i = 0; i < MAP_W * MAP_H; i++) {
      float x = v.x + (i % MAP_W - MAP_W / 2) * v.mpp, y = v.y - (i / MAP_W - MAP_H / 2) * v.mpp, h = 0;
      for (int k = 0; k < a.places; k++) {
        float dx = x - a.place[k].x, dy = y - a.place[k].y, r = a.place[k].r95 * 0.7f + v.mpp * 1.2f;
        h += (k ? 0.75f : 1) * expf(-(dx * dx + dy * dy) / r / r);
        float along = dx * 0.86f + dy * 0.5f, off = -dx * 0.5f + dy * 0.86f + along * along / 26000, w = 250 + v.mpp;
        h += 0.33f * expf(-off * off / w / w - along * along / 4e7f);
      }
      v.heat[i] = 255 * std::min(h, 1.0f);
    }
  }
  void preview(int n) {
    delete fake_;
    Fake& f = *(fake_ = new Fake);
    sub_ = NONE;
    typing_ = ui::TextEntry();
    vm_ = NAN;
    wide_ = false;
    pick_ = -1;
    which_ = 0;
    f.show.radius = 30000;
    const double lat = 32.85, lon = -97.1;  // near Dallas airport
    Keep* one = invent(f.now - 24, 78, 0.19f, 9.5f, "N4172K", "C172", 640);
    // the wall: a quiet sky, or a plane that just went by
    wipe();
    for (int c = 0; c < WALL_W && wall_ && tint_; c++) {
      float v[WALL_H], t = (c - WALL_W + 1) * fly::COL_S + 24;
      for (int y = 0; y < WALL_H; y++) v[y] = bright(one->pass, t, hzAt(y), 0.02f, n == 1 ? 0 : 0.85f);
      column(c, v);
    }
    drawn_ = WALL_W;
    f.status = n == 1 ? "Listening for planes" : "Heard a plane 24 s ago";
    f.level = n == 1 ? 0.18f : 0.55f;
    path(one, 1200, -3100, 240, 330);
    if (n == 1) delete one;
    else f.show.kept.push_back(one);
    static const int8_t AT[][4] = {{-60, 30, 5, 3}, {-20, -48, -3, 5}, {35, 40, -6, 1}, {58, -20, 2, -6}, {75, 25, -5, -4}, {-80, -25, 6, 0}, {10, 14, 3, 6}, {-38, 8, 4, -5}, {22, -34, -6, 2}};
    int i = 0;
    for (auto& d : AT) {
      Dot o = {};
      o.x = d[0] * 500.0f; o.y = d[1] * 500.0f; o.vx = d[2] * 14; o.vy = d[3] * 14;
      snprintf(o.flight, sizeof o.flight, "T%d", ++i);
      o.n = 12;
      for (int k = 0; k < 12; k++) o.tx[k] = o.x - o.vx * k * 9, o.ty[k] = o.y - o.vy * k * 9;
      f.show.dots.push_back(o);
    }
    Answer& a = f.show.own;
    auto place = [&](float x, float y, float weight, float r95) {
      a.place[a.places++] = {lat + y / 111132, lon + x / (111320 * cos(lat * DEG_TO_RAD)), x, y, weight, r95 / 2, r95};
    };
    Page page = LISTEN;
    if (n == 3) page = PASS;
    if (n == 4 || n == 5 || n == 8 || n == 11) {
      page = n == 8 ? CODE : MAP;
      a.state = fly::Solver::GOOD;
      a.heard = 2;
      place(2100, -3900, 0.96f, 310);
      a.r95 = 310;
      Keep* two = invent(f.now - 130, 84, 0.16f, 12, "N88SR", "SR22", 820);
      path(two, 2900, -4500, -330, 120);
      f.show.kept.insert(f.show.kept.begin(), two);
      wide_ = n == 5;
    }
    if (n == 6) {
      page = MAP;
      a.state = fly::Solver::TWO;
      a.heard = 1;
      place(2100, -3900, 0.55f, 520);
      place(300, -2300, 0.38f, 560);
    }
    if (n == 7) page = MAP, a.heard = 1, a.state = fly::Solver::UNSURE, place(2100, -3900, 0.2f, 2500), place(-8000, 6000, 0.1f, 4000), one->match = 0;
    if (n == 11) f.demo = true, f.secretLat = a.place[0].lat + 0.0011, f.secretLon = a.place[0].lon - 0.0009;
    if (a.places) {
      f.show.near = around(a, 30000);
      if (n == 7) f.show.near.mpp = 0;
      f.show.all.mpp = 30000 * 2.1f / MAP_H;
      warm(f.show.all, a);
      if (f.show.near.mpp > 0) warm(f.show.near, a);
    }
    if (n == 9 || n == 10) {
      open(n == 9 ? OPTIONS : AREA);
      list_.items[0].value = "Dallas";
      if (n == 10) list_.items[3].value = "";
    }
    if (n == 12) open(HOW);
    page_ = page;
  }
};
}  // namespace

App* flyoverApp() {
  static FlyoverApp a;
  return &a;
}
