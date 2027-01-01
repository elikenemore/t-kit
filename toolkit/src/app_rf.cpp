// RF Scanner: find a remote, look at the spectrum, listen to one frequency, check a key fob, keep simple remotes.
// It never sends by itself, and it neither keeps nor sends codes that change with each press.
#include <algorithm>
#include <memory>
#include "apps.h"
#include "decode.h"
#include "rf.h"
#include "rf_hunt.h"
#include "rf_saved.h"

namespace {
// ================================================================ what lives where (United States)
struct Use { float from, to; const char* what; Icon icon; };
const Use USES[] = {
  {299, 302.5f, "Ceiling fans, older openers", Icon::Radio},
  {302.5f, 304.15f, "Gas fireplaces, ceiling fans", Icon::Flame},
  {304.15f, 309, "Ceiling fans", Icon::Radio},
  {309, 311, "Garage doors and gates", Icon::Door},
  {311, 314.75f, "Car keys", Icon::Car},
  {314.75f, 315.5f, "Car keys, remotes, tire sensors", Icon::Car},
  {317, 318.6f, "Gates and garage doors", Icon::Door},
  {319, 320, "House alarm sensors", Icon::Sensor},
  {344, 346, "House alarm sensors", Icon::Sensor},
  {349, 351, "Gas fireplaces, fans", Icon::Flame},
  {389, 391, "Garage doors", Icon::Door},
  {417, 419, "Older remotes", Icon::Radio},
  {433, 435, "Remotes, sensors, car keys", Icon::Radio},
  {863, 870, "Smart home (Europe)", Icon::Home},
  {902, 904, "Car keys, meters", Icon::Car},
  {908, 909, "Z-Wave smart home", Icon::Home},
  {912, 915.9f, "Weather sensors, meters", Icon::Sensor},
  {915.9f, 916.6f, "Fireplaces, meters", Icon::Flame},
  {917.5f, 918.5f, "Fireplaces, meters", Icon::Flame},
  {902, 928, "Meters, smart home", Icon::Sensor},
};
const Use* useOf(float mhz) {
  for (const Use& u : USES) if (mhz >= u.from && mhz <= u.to) return &u;
  return nullptr;
}
const char* useName(float mhz) { const Use* u = useOf(mhz); return u ? u->what : "Nothing well known"; }

// The columns of Find, in groups with a caption
struct Group { int n; const char* mhz; const char* what; };
const Group GROUPS[] = {{4, "300", "fans"}, {2, "310", "door"}, {5, "315", "cars"}, {2, "318", "gate"}, {3, "345", "home"}, {2, "390", "door"}, {3, "433", "keys"}, {1, "868", "EU"}, {7, "915", "meters"}};

// Known places for the spectrum
const float MARKS[] = {303.9f, 310, 312.1f, 313.85f, 314.35f, 315, 318, 319.5f, 345, 350.2f, 390, 418, 433.92f, 868.35f, 908.42f, 915, 918};

struct Band { const char* name; const char* what; float from, to; Icon icon; };
const Band BANDS[] = {
  {"300 - 348 MHz", "keys, fans, doors", 300, 348, Icon::Key},
  {"430 - 438 MHz", "sensors, remotes", 430, 438, Icon::Sensor},
  {"387 - 464 MHz", "the wide view", 387, 464, Icon::Chart},
  {"902 - 928 MHz", "meters, weather", 902, 928, Icon::Home},
  {"863 - 870 MHz", "Europe", 863, 870, Icon::Tag},
};
constexpr int BINS = 104, BIN_W = 3, SPEC_X = 4;

// ================================================================ words
String mhzText(float mhz, int digits = 2) { return String(mhz, digits); }
String ago(uint32_t at) {
  uint32_t s = (millis() - at) / 1000;
  return s < 2 ? "just now" : s < 100 ? String(s) + " s ago" : String(s / 60) + " min ago";
}
String readingText(const decode::Reading& r) {
  String s;
  auto add = [&](const String& x) { s += (s.length() ? ", " : "") + x; };
  const Units& u = settings.units;
  if (!isnan(r.tempC)) add(String(u.temperature(r.tempC), 0) + (u.celsius() ? " C" : " F"));
  if (!isnan(r.humidity)) add(String((int)r.humidity) + " %");
  if (!isnan(r.kPa)) add(String(u.tire(r.kPa), u.bar() ? 1 : 0) + (u.bar() ? " bar" : " psi"));
  if (!isnan(r.rainMm)) add(String(u.rain(r.rainMm, true), u.mm(true) ? 1 : 2) + (u.mm(true) ? " mm rain" : " in rain"));
  if (!isnan(r.windKmh)) add(String(u.wind(r.windKmh, true), 0) + (u.kmh(true) ? " km/h" : " mph"));
  if (!isnan(r.hPa)) add(String(u.air(r.hPa, true), u.bar(true) ? 0 : 2) + (u.bar(true) ? " hPa" : " inHg"));
  if (r.open >= 0) add(r.kind == decode::Reading::MOTION ? (r.open ? "motion" : "still") : r.open ? "open" : "closed");
  if (r.lowBattery == 1) add("battery low");
  return s.length() ? s : String("heard");
}
float dbm01(float dbm) { return constrain((dbm + 105) / 75, 0.0f, 1.0f); }
uint16_t dbmColor(float dbm) { return dbm > -60 ? col::good : dbm > -80 ? col::warn : col::bad; }

// Codes are made of a few fixed pulse lengths, noise has all of them. This is the share of pulses that are about as long as
// any given one: 0.3 to 0.6 for real codes, 0.1 to 0.25 for noise (tried with 1000 of each on the PC).
float order(const std::vector<int32_t>& us) {
  float worst = 1;
  std::vector<int> v;
  for (int side : {1, -1}) {
    v.clear();
    for (int32_t x : us) if (x * side > 0 && x * side < 6000) v.push_back(x * side);
    std::sort(v.begin(), v.end());
    size_t lo = 0, hi = 0;
    float near = 0;
    for (int x : v) {
      int off = max(15, x * 15 / 100);
      while (v[lo] < x - off) lo++;
      while (hi < v.size() && v[hi] <= x + off) hi++;
      near += hi - lo;
    }
    if (v.size()) worst = min(worst, near / v.size() / v.size());
  }
  return worst;
}

// ================================================================ a caught press, with all that is known about it
struct Caught {
  float mhz = 0, dbm = -120;
  rf::Mod mod = rf::OOK;
  bool modSure = false;
  uint32_t at = 0, ms = 0;
  std::vector<int32_t> us;
  int hops = 0;                 // seen at so many other places shortly after: no remote does that
  int presses = 1, equal = 0;   // equal = how often a later press was the same code
  bool changed = false;         // a later press had another code
  bool framed = false, partial = false;
  bool vague = false;           // came once and its pulses have all lengths: most likely noise, so nothing is claimed
  int bits = 0, repeats = 0, unit = 0;
  uint32_t gap = 0;
  String coding, model, text;   // model and text only if the format is known
  bool sensor = false, rolling = false, known = false;

  void study() {
    std::unique_ptr<decode::Frame> f(new decode::Frame);
    framed = us.size() && decode::frame(us.data(), us.size(), *f);
    model = text = "";
    sensor = rolling = known = partial = vague = false;
    if (framed) {
      bits = f->bits;
      repeats = f->repeats;
      unit = f->unitUs;
      gap = f->gapUs;
      coding = f->coding;
      partial = f->n * f->repeats * 10 < (int)us.size() * 6;  // most of it was something else
      vague = f->repeats < 2 && (f->bits < 8 || order(us) < 0.28f);
      rolling = !vague && decode::looksRolling(*f, mhz);
    }
    if (us.empty()) return;
    decode::Remote r;
    decode::Reading s;
    if (decode::remote(us.data(), us.size(), mhz, r)) {
      known = true;
      vague = false;
      model = r.model;
      text = ui::ascii(r.text.c_str());
      if (!r.fixed) rolling = true;
      if (r.bits) bits = r.bits;
    } else if (mod == rf::OOK ? decode::sensor(us.data(), us.size(), mhz, s) : decode::tyre(us.data(), us.size(), mhz, s)) {
      known = sensor = true;
      rolling = vague = false;
      model = s.model;
      text = readingText(s);
    }
  }
  bool changes() const { return changed || rolling; }
  // One line: what kind of code it is, as far as is known
  String verdict() const {
    if (sensor) return "A sensor, sends by itself";
    if (hops) return "Hops: a meter or smart home";
    if (us.empty()) return "Too short. Press again";
    if (changes()) return "Rolling code: new each time";
    if (equal) return "Fixed code: the same each time";
    if (!framed || vague) return mod == rf::FSK ? "Not read: try Key fob check" : "Not read. Hold it closer.";
    return "Press again: does it change?";
  }
  uint16_t verdictColor() const { return sensor || hops || changes() ? col::good : equal ? col::warn : col::dim; }
  // "" = may be saved. Otherwise the reason in plain words.
  String lock() const {
    if (us.empty()) return "Too short to read. Press again.";
    return "";  // whatever was read can be saved and played back, fixed or rolling
  }
  const char* modName() const { return !modSure ? "?" : mod == rf::OOK ? "ook" : "fsk"; }
};
bool sameCode(const std::vector<int32_t>& a, const std::vector<int32_t>& b, decode::Match& m) {
  std::unique_ptr<decode::Frame[]> f(new decode::Frame[2]);
  if (a.empty() || b.empty() || !decode::frame(a.data(), a.size(), f[0]) || !decode::frame(b.data(), b.size(), f[1])) return false;
  m = decode::compare(f[0], f[1]);
  return true;
}

// ================================================================ the app
enum Page : uint8_t { MENU, FIND, NEXT, BANDLIST, SPECTRUM, PICK, DIAL, LISTEN, WARMER, FOB, SAVE, SAVED, ITEM, WARN };
enum Verdict : uint8_t { NONE, FIXED, ROLLING, SETTING, OTHER, UNSURE };

const char* TIPS[] = {
  "Short presses are fine, weak ones too",
  "Roku voice remotes use Wi-Fi: see Smart home",
  "TV remotes use light: try the Infrared app",
  "Turn the knob to look at one place",
  "Car keys: hold the key at the top edge",
};
struct Shortcut { float mhz; rf::Mod mod; };
const Shortcut PLACES[] = {{433.92f, rf::OOK}, {315, rf::OOK}, {303.9f, rf::OOK}, {390, rf::OOK}, {345, rf::OOK}, {319.5f, rf::OOK}, {318, rf::OOK}, {310, rf::OOK}, {350.2f, rf::OOK}, {418, rf::OOK}, {915, rf::FSK}, {868.35f, rf::FSK}};
const float ZOOMS[] = {0, 8, 20, 50, 120};  // microseconds per pixel, 0 = one whole message

struct RfApp : App {
  Page page = MENU, want = MENU;
  std::vector<Page> trail;
  ui::List list;
  ui::TextEntry entry;
  hunt::Hunter hunter;
  bool alive = false, demo = false;  // alive = the chip answers
  uint32_t touched = 0, ledAt = 0, shownAt = 0;
  // Find
  std::vector<Caught> caught;  // newest first
  int at = 0, cursor = 0;
  uint32_t cursorUntil = 0;
  float shown[hunt::N] = {}, top[hunt::N] = {};
  // Listen, Getting warmer and the dial work on one frequency
  rf::Tuning tune;
  Caught last;                 // the last burst, or the one the menu is about
  std::vector<uint16_t> wave;
  ui::Trace trace;
  float level = -120, best = NAN, warm = NAN;
  uint32_t levelAt = 0, heardAt = 0, tickAt = 0;
  int zoom = 0;
  uint32_t scroll = 0, waveUs = 0;
  bool ticking = false;
  int dialStep = 0;
  uint32_t turnedAt = 0;
  // Spectrum
  struct Air { float now[BINS], peak[BINS], quiet[BINS]; };
  Air* air = nullptr;
  ui::Waterfall fall;
  int band = 0, depth = 0, spot = BINS / 2;
  float from = 300, to = 348;
  // Key fob check and saving
  std::vector<int32_t> press[2];
  std::vector<uint8_t> cells[2];  // 1 = long or on, 2 = differs
  int presses = 0;
  bool unread = false;
  Verdict verdict = NONE;
  Caught fob;
  // Saved
  std::vector<saved::Remote> remotes;
  int item = 0, button = 0;
  bool sure = false, sending = false;

  RfApp() : App("rf", "RF Scanner", "Key fobs, remotes, spectrum", Icon::Radio, rgb(90, 170, 255)) {}

  // ================================================================ coming and going
  void enter() override {
    alive = rf::begin();
    demo = false;
    touched = millis();
    air = (Air*)ps_calloc(1, sizeof(Air));
    saved::load(remotes);
    trail.clear();
    show(MENU);
    if (want != MENU) go(want);
    want = MENU;
  }
  void exit() override {
    hunter.end();
    rf::end();
    fall.end();
    free(air);
    air = nullptr;
    entry = ui::TextEntry();
    std::vector<Caught>().swap(caught);
    std::vector<uint16_t>().swap(wave);
    std::vector<saved::Remote>().swap(remotes);
    for (int i : {0, 1}) std::vector<int32_t>().swap(press[i]), std::vector<uint8_t>().swap(cells[i]);
    last = fob = Caught();
    trail.clear();
    list.clear();
    page = MENU;
    demo = sending = false;
  }
  bool live() const { return page == FIND || page == SPECTRUM || page == LISTEN || page == WARMER || page == DIAL || page == FOB || page == SAVE; }
  bool keepAwake() override { return live() && millis() - touched < 600000; }
  int fps() override {
    if (demo || entry.active()) return 25;
    if (page == FIND || page == FOB || page == SAVE) return hunter.still() ? 2 : 12;
    if (page == LISTEN) return rf::hearing() ? 2 : 10;
    return page == SPECTRUM ? 14 : 20;
  }

  // Invented remotes must never mix with real ones.
  void endDemo() {
    if (!demo) return;
    demo = false;
    caught.clear();
    at = 0;
    presses = 0;
    verdict = NONE;
    last = fob = Caught();
    clearWave();
    saved::load(remotes);
  }
  void go(Page p) { trail.push_back(page); show(p); }
  void back() {
    if (demo) { endDemo(); show(MENU); trail.clear(); return; }
    if (trail.empty()) { goHome(); return; }
    Page p = trail.back();
    trail.pop_back();
    show(p);
  }
  void show(Page p) {
    static int kept[WARN + 1] = {};
    kept[page] = list.sel;
    page = p;
    shownAt = millis();
    list.clear();
    leds::off();
    fill();
    list.sel = constrain(kept[p], 0, max(0, (int)list.items.size() - 1));
    if (p == NEXT || p == PICK) list.sel = 0;
    radio();
  }
  // The rows of the pages that are lists
  void fill() {
    auto row = [&](const String& a, const String& b, Icon i) { list.add(a, b); list.setIcon(i); };
    if (page == MENU) {
      row("Find a remote", "start here", Icon::Radio);
      row("Key fob check", "fixed or rolling", Icon::Key);
      row("Spectrum", "see the air", Icon::Chart);
      row("Listen", "one frequency", Icon::Headphones);
      row("Getting warmer", "find a lost one", Icon::Flame);
      row("Saved remotes", remotes.empty() ? String("none yet") : String(remotes.size()), Icon::Star);
    } else if (page == NEXT) {
      if (trail.empty() || trail.back() != LISTEN) row("Listen here", "", Icon::Headphones);
      row("Getting warmer", "find it", Icon::Flame);
      row("Key fob check", "fixed or rolling", Icon::Key);
      String why = last.lock();
      row("Save it", last.changes() ? "rolling code" : why.length() ? "" : last.equal ? "fixed code" : "press again", Icon::Star);
      if (why.length()) { list.items.back().locked = true; list.items.back().color = col::dim; }
      if (trail.size() && trail.back() == LISTEN) row(tune.mod == rf::OOK ? "Switch to FSK" : "Switch to OOK", tune.mod == rf::OOK ? "most car keys" : "simple remotes", Icon::Gear);
    } else if (page == BANDLIST) {
      for (const Band& b : BANDS) row(b.name, b.what, b.icon);
    } else if (page == PICK) {
      if (caught.size()) row(mhzText(caught[0].mhz) + " MHz", "found last", Icon::Star);
      for (const Shortcut& p : PLACES) { const Use* u = useOf(p.mhz); row(mhzText(p.mhz) + " MHz", u ? u->what : "", u ? u->icon : Icon::Radio); }
      row("Another frequency", "", Icon::Knob);
    } else if (page == SAVED) {
      for (auto& r : remotes) row(r.name, mhzText(r.mhz), r.flame() ? Icon::Flame : Icon::Radio);
    }
  }
  // Sets the chip up for the page that is open.
  void radio() {
    if (demo || !alive) return;
    if (page != SPECTRUM) fall.end();
    bool hears = page == FIND || page == LISTEN || page == FOB || page == SAVE;
    if (!hears) rf::capture(false);
    hunter.stage = hunt::Hunter::OFF;
    switch (page) {
      case FIND: hunter.begin(); break;
      case FOB: presses == 1 ? hunter.stay(fob.mhz, fob.mod) : presses ? false : hunter.begin(); break;
      case SAVE: hunter.stay(last.mhz, rf::OOK); break;
      case LISTEN: rf::capture(true); rf::listen(tune); break;
      case WARMER: case DIAL: { rf::Tuning t = tune; t.mod = rf::FSK; rf::listen(t); break; }  // the quickest strength reading, whatever is sent
      case SPECTRUM: zoomTo(); break;
      default: rf::idle();
    }
  }
  void listenTo(float mhz, rf::Mod mod) {
    tune = rf::Tuning();
    tune.mhz = mhz;
    tune.mod = mod;
    if (mod == rf::FSK) tune.kbaud = 20;
    trace.clear();
    level = -120;
    best = warm = NAN;
    heardAt = 0;
  }

  // ================================================================ every pass
  void loop(const Input& in) override {
    if (in.any()) touched = millis();
    if (entry.active()) { entry.handle(in); return; }
    if (sending) { sending = false; if (!demo && item < (int)remotes.size()) transmit(remotes[item]); }
    if (in.back) { back(); return; }
    if (!demo && alive) work();
    switch (page) {
      case FIND: turnFind(in); break;
      case SPECTRUM: turnSpectrum(in); break;
      case LISTEN: turnListen(in); break;
      case DIAL: turnDial(in); break;
      case WARMER: if (in.hold) { ticking = !ticking; ui::toast(ticking ? "Ticking on" : "Ticking off", color); } if (in.click) { best = NAN; trace.clear(); } break;
      case FOB: if (in.click && presses) { presses = 0; verdict = NONE; unread = false; radio(); } break;
      case SAVE: break;
      case ITEM: turnItem(in); break;
      case WARN:
        if (in.click && demo) send();  // only says so: going back would load the real remotes
        else if (in.click) { remotes[item].told = true; keep(); back(); send(); }
        break;
      default: { int k = list.handle(in); if (k >= 0) click(k); }
    }
  }
  void click(int k) {
    switch (page) {
      case MENU:
        if (k == 0) go(FIND);
        else if (k == 1) startFob();
        else if (k == 2) go(BANDLIST);
        else if (k == 3) { warmNext = false; go(PICK); }
        else if (k == 4) { warmNext = true; go(PICK); }
        else go(SAVED);
        break;
      case BANDLIST: band = k; depth = 0; spot = BINS / 2; go(SPECTRUM); break;
      case PICK: {
        if (caught.size() && k-- == 0) { listenTo(caught[0].mhz, caught[0].mod); go(warmNext ? WARMER : LISTEN); break; }
        if (k < (int)(sizeof PLACES / sizeof *PLACES)) { listenTo(PLACES[k].mhz, PLACES[k].mod); clearWave(); go(warmNext ? WARMER : LISTEN); }
        else { listenTo(tune.mhz, tune.mod); go(DIAL); }
        break;
      }
      case NEXT: next(k); break;
      case SAVED: if (k < (int)remotes.size()) { item = k; button = 0; sure = false; go(ITEM); } break;
      default: break;
    }
  }
  bool warmNext = false;
  void next(int k) {
    bool fromListen = trail.size() && trail.back() == LISTEN;
    if (!fromListen && k-- == 0) { listenTo(last.mhz, last.mod); setWave(last.us); go(LISTEN); return; }
    if (k == 0) { listenTo(last.mhz, last.mod); go(WARMER); }
    else if (k == 1) startFob(last.us.size() ? &last : nullptr);
    else if (k == 2) {
      if (last.us.size() < 7) { ui::toast("Press the remote first", col::warn, 2200); sfx::err(); }
      else name();  // save whatever was read: one press, fixed, rolling or raw
    } else if (k == 3) {
      listenTo(tune.mhz, tune.mod == rf::OOK ? rf::FSK : rf::OOK);
      clearWave();
      back();
    }
  }

  // What the radio heard meanwhile
  void work() {
    hunt::Press p;
    if (page == FIND) {
      if (hunter.loop(p)) add(p);
      glow(hunter.hearing() ? dbm01(hunter.dbm) : 0);
    } else if (page == FOB && presses < 2) {
      if (hunter.loop(p)) fobPress(p);
      glow(hunter.hearing() ? dbm01(hunter.dbm) : 0);
    } else if (page == SAVE) {
      if (hunter.loop(p) && !p.more && p.us.size()) again(p);
    } else if (page == LISTEN) {
      rf::Burst b;
      if (rf::burst(b)) heard(b);
      sample(rf::rssi());
    } else if (page == WARMER || page == DIAL) {
      float v = -120;
      for (int i = 0; i < 40; i++) { v = max(v, rf::rssi()); delayMicroseconds(60); }
      sample(v);
      if (page == WARMER) follow();
    } else if (page == SPECTRUM && air) {
      if (rf::sweepSome(air->now, 12)) row();
    }
  }
  void glow(float v) {
    if (millis() - ledAt < 60) return;
    ledAt = millis();
    static float was = -1;
    if (v == was && v == 0) return;
    was = v;
    int n = lroundf(v * 8);
    for (int i = 0; i < 8; i++) i < n ? leds::hsv(i, 130 - 120 * i / 7, 255, 160) : leds::set(i, 0, 0, 0);
    leds::show();
  }

  // ================================================================ find a remote
  void add(hunt::Press& p) {
    if (p.more && caught.size() && fabsf(caught[0].mhz - p.mhz) < 0.1f) {  // still the same press
      Caught& c = caught[0];
      c.ms = p.at + p.ms - c.at;
      c.dbm = max(c.dbm, p.dbm);
      if (!c.framed && p.us.size()) { c.us.swap(p.us); c.mod = p.mod; c.modSure = true; c.study(); }
      return;
    }
    // Meters and smart home radios jump about between 902 and 928 MHz. All their hops are one entry, and make no sound.
    if (p.mhz > 902 && p.us.empty())
      for (Caught& o : caught) {
        if (o.mhz < 902 || o.us.size() || p.at - o.at > 20000 || (!o.hops && fabsf(o.mhz - p.mhz) < 0.3f)) continue;
        o.hops++;
        o.at = p.at;
        if (p.dbm > o.dbm) o.dbm = p.dbm, o.mhz = p.mhz;
        return;
      }
    Caught c;
    c.mhz = p.mhz; c.dbm = p.dbm; c.mod = p.mod; c.modSure = p.modSure; c.at = p.at; c.ms = p.ms;
    c.us.swap(p.us);
    c.study();
    // A sensor that sends every minute must not push the remote away that somebody is looking at.
    bool minor = (c.sensor || c.dbm < -80) && caught.size() && !caught[at].sensor && !caught[at].hops && caught[at].dbm > c.dbm + 8 && millis() - caught[at].at < 90000;
    // Pressed before: did the code change?
    for (size_t i = 0; i < caught.size(); i++) {
      Caught& o = caught[i];
      if (fabsf(o.mhz - c.mhz) > 0.15f || c.at - o.at > 120000) continue;
      decode::Match m = decode::DIFFERENT;
      bool both = sameCode(o.us, c.us, m), same = both && m == decode::SAME, changed = both && m == decode::ROLLING;
      bool unclear = i == 0 && !c.sensor && !o.sensor && (!o.framed || !c.framed || o.vague || c.vague);  // most likely the same one
      if (!same && !changed && !unclear && !(c.sensor && o.sensor && c.model == o.model)) continue;
      // Two equal messages only prove a fixed code if the button was let go in between.
      bool held = c.at < o.at + o.ms + 400;
      c.presses = o.presses + !held;
      c.equal = same ? o.equal + !held : 0;
      c.changed = o.changed || changed;
      if (c.us.empty() && o.us.size()) {  // the older one said more
        c.us.swap(o.us);
        c.equal = o.equal;
        c.study();
      }
      caught.erase(caught.begin() + i);
      if ((int)i < at) at--;
      else if ((int)i == at) minor = false;
      break;
    }
    caught.insert(caught.begin(), std::move(c));
    if (caught.size() > 6) caught.pop_back();
    at = minor ? min(at + 1, (int)caught.size() - 1) : 0;
    if (!minor) { cursorUntil = 0; sfx::ok(); }
    tell(caught[0]);
  }
  void describe(const Caught& c, JsonObject o) {
    o["mhz"] = serialized(mhzText(c.mhz, 3));
    o["dbm"] = lroundf(c.dbm);
    o["mod"] = c.modName();
    o["use"] = useName(c.mhz);
    o["code"] = c.sensor ? "sensor" : c.hops ? "hopping" : c.changes() ? "rolling" : c.equal ? "fixed" : c.us.empty() ? "too short" : c.framed && !c.vague ? "press again to tell" : "not read";
    if (c.model.length()) o["model"] = c.model;
    if (c.text.length()) o["text"] = c.text;
    if (c.framed) { o["bits"] = c.bits; o["repeats"] = c.repeats; o["coding"] = c.coding; o["unitUs"] = c.unit; }
    o["presses"] = c.presses;
    o["ms"] = c.ms;
    o["agoS"] = (millis() - c.at) / 1000;
  }
  void tell(const Caught& c) {
    if (!cmd::listening()) return;
    JsonDocument d;
    d["event"] = "rf";
    d["what"] = "press";
    describe(c, d.as<JsonObject>());
    cmd::event(d);
  }
  void turnFind(const Input& in) {
    bool have = caught.size() && !peeking();
    if (in.turn && caught.size() > 1) at = constrain(at + in.turn, 0, (int)caught.size() - 1);
    else if (in.turn && caught.empty()) {
      if (peeking()) cursor = constrain(cursor + in.turn, 0, hunt::N - 1);
      cursorUntil = millis() + 8000;
    }
    if (in.click && have) { last = caught[at]; go(NEXT); }
    else if (in.click && peeking()) { listenTo(hunt::AT[cursor], hunt::AT[cursor] > 860 ? rf::FSK : rf::OOK); clearWave(); go(LISTEN); }
    else if (in.click) { cursorUntil = millis() + 8000; }
    if (in.hold && caught.size()) { caught.clear(); at = 0; }
  }
  bool peeking() const { return cursorUntil && (int32_t)(cursorUntil - millis()) > 0; }

  void columns(TFT_eSprite& g, int y, int h, bool captions) {
    static uint32_t was = 0;
    float dt = min<uint32_t>(millis() - was, 300) / 1000.0f;
    was = millis();
    int x = 4, i = 0;
    for (const Group& q : GROUPS) {
      int x0 = x;
      for (int k = 0; k < q.n; k++, i++, x += 10) {
        float v = demo ? demoLevel(i) : hunter.stage ? hunter.level[i] : -120;
        float f = constrain((v + 105) / 75, 0.0f, 1.0f);
        shown[i] = f > shown[i] ? f : max(f, shown[i] - dt * 1.6f);
        top[i] = max(max(top[i] - dt * 0.12f, shown[i]), 0.0f);
        bool on = captions && peeking() && i == cursor;
        g.fillRect(x, y, 8, h, on ? col::panel2 : col::panel);
        int tall = lroundf(shown[i] * h), peak = lroundf(top[i] * h);
        if (tall > 0) g.fillRect(x, y + h - tall, 8, tall, ui::heat(0.25f + 0.75f * shown[i]));
        if (peak > tall + 1) g.drawFastHLine(x, y + h - peak, 8, ui::blend(col::panel, col::text, 130));
        if (on) g.drawRect(x - 1, y - 1, 10, h + 2, col::text);
      }
      if (captions) {
        int cx = (x0 + x - 2) / 2;
        ui::text(g, q.mhz, cx, y + h + 3, col::text, 0, ui::C);
        ui::text(g, q.what, cx, y + h + 12, col::dim, 0, ui::C);
      }
      x += 3;
    }
  }
  void drawFind(TFT_eSprite& g) {
    bool have = caught.size() && !peeking();
    String title = "Find a remote";
    if (have && caught.size() > 1) title += "  " + String(at + 1) + " of " + String(caught.size());
    ui::header(g, title, color);
    if (have) {
      const Caught& c = caught[at];
      ui::gauge(g, 54, 78, 43, 9, dbm01(c.dbm), dbmColor(c.dbm), String((int)lroundf(c.dbm)), "dBm");
      int w = ui::text(g, mhzText(c.mhz), 112, 31, col::text, 4);
      ui::text(g, "MHz", 116 + w, 63, col::dim);
      String line = c.known ? c.model + ": " + c.text : String(useName(c.mhz));
      ui::text(g, ui::fit(g, line, 204), 112, 83, color);
      String kind = c.hops ? "Heard at " + String(c.hops + 1) + " places" : !c.modSure ? String("Short signal") : c.mod == rf::FSK ? String("FSK") : String("OOK");
      if (c.framed && !c.vague) kind += ", " + String(c.bits) + (c.bits == 1 ? " bit" : " bits") + (c.repeats > 1 ? ", " + String(c.repeats) + " times" : "");
      else if (c.modSure) kind += c.mod == rf::FSK ? ", like most car keys" : ", on and off";
      ui::text(g, ui::fit(g, kind, 204), 112, 100, col::dim);
      ui::text(g, ui::fit(g, c.verdict(), 204), 112, 117, c.verdictColor() == col::dim ? col::text : c.verdictColor());
      columns(g, 136, 13, false);
    } else {
      columns(g, 29, 62, true);
      if (peeking()) {
        ui::text(g, mhzText(hunt::AT[cursor]) + " MHz", 8, 117, col::text, 2);
        float v = demo ? demoLevel(cursor) : hunter.level[cursor];
        ui::text(g, String((int)v) + " dBm", 312, 116, dbmColor(v), 1, ui::R);
        ui::text(g, useName(hunt::AT[cursor]), 8, 134, col::dim);
      } else if (hunter.hearing()) {
        ui::text(g, "Hearing " + mhzText(hunter.mhz) + " MHz ...", 160, 117, color, 2, ui::C);
        ui::text(g, "Keep it pressed", 160, 134, col::dim, 1, ui::C);
      } else {
        ui::text(g, "Hold it close and press", 160, 116, col::text, 2, ui::C);
        ui::text(g, TIPS[(millis() - shownAt) / 5000 % 5], 160, 134, col::dim, 1, ui::C);
      }
    }
    if (have) ui::footer(g, caught.size() > 1 ? "Older" : "", "What next", "Back", "Clear");
    else ui::footer(g, "Look", peeking() ? "Listen here" : "", "Back");
  }

  // ================================================================ spectrum
  void zoomTo() {
    if (!air) return;
    const Band& b = BANDS[band];
    if (depth == 0) { from = b.from; to = b.to; }
    float step = (to - from) / (BINS - 1), at[BINS];
    for (int i = 0; i < BINS; i++) { at[i] = from + step * i; air->peak[i] = air->quiet[i] = -120; air->now[i] = -120; }
    rf::sweepBegin(at, BINS, constrain(step * 1000 * 1.2f, 58.0f, 812.0f));
    fall.end();
    fall.begin(BINS * BIN_W, 42);
  }
  float binMhz(int i) const { return from + (to - from) * i / (BINS - 1); }
  void row() {
    float v[BINS];
    for (int i = 0; i < BINS; i++) {
      float x = air->now[i];
      air->peak[i] = max(air->peak[i] - 0.05f, x);
      air->quiet[i] = air->quiet[i] <= -119 ? x : air->quiet[i] + (x - air->quiet[i]) * (x < air->quiet[i] ? 0.1f : 0.01f);
      v[i] = x < -118 ? 0 : constrain((x + 104) / 60, 0.0f, 1.0f);
    }
    fall.push(v, BINS);
  }
  void turnSpectrum(const Input& in) {
    if (in.turn) {
      bool quick = millis() - turnedAt < 90;
      turnedAt = millis();
      spot = constrain(spot + in.turn * (quick ? 4 : 1), 0, BINS - 1);
    }
    if (in.click) {
      float mid = binMhz(peakNear()), span = to - from, half = span > 5 ? 2 : span > 1.5f ? 0.5f : 0;
      if (half == 0) { depth = 0; }
      else { depth++; from = mid - half; to = mid + half; }
      if (depth == 0) { const Band& b = BANDS[band]; spot = constrain((int)lroundf((mid - b.from) / (b.to - b.from) * (BINS - 1)), 0, BINS - 1); }
      else spot = BINS / 2;
      if (demo) { zoomDemo(); return; }
      zoomTo();
    }
    if (in.hold) { float f = binMhz(peakNear()); if (rf::canReceive(f)) { listenTo(f, f > 860 ? rf::FSK : rf::OOK); clearWave(); go(LISTEN); } }
  }
  // The cursor means the strongest place next to it.
  int peakNear() const {
    int p = spot;
    if (!air) return p;
    for (int i = max(0, spot - 2); i <= min(BINS - 1, spot + 2); i++) if (air->peak[i] > air->peak[p] + 6) p = i;
    return p;
  }
  void drawSpectrum(TFT_eSprite& g) {
    ui::header(g, depth ? "Zoom " + mhzText(from, 1) + " - " + mhzText(to, 1) : String(BANDS[band].name), color);
    if (!air) return;
    const int y = 28, h = 60, base = y + h;
    g.fillRect(SPEC_X, y, BINS * BIN_W, h, col::panel);
    for (int k = 1; k < 4; k++) g.drawFastHLine(SPEC_X, y + h * k / 4, BINS * BIN_W, ui::blend(col::panel, col::line, 120));
    auto tall = [&](float dbm) { return (int)lroundf(constrain((dbm + 110) / 80, 0.0f, 1.0f) * h); };
    for (float m : MARKS) {
      if (m < from || m > to) continue;
      int x = SPEC_X + lroundf((m - from) / (to - from) * (BINS - 1)) * BIN_W + 1;
      bool near = abs(x - (SPEC_X + spot * BIN_W + 1)) <= 5;
      for (int i = 0; i < 4; i++) g.drawFastHLine(x - 3 + i, y + i, 7 - 2 * i, near ? col::warn : ui::blend(col::panel, col::warn, 150));
    }
    int px = -1, py = 0;
    for (int i = 0; i < BINS; i++) {
      int x = SPEC_X + i * BIN_W, t = tall(air->now[i]), p = tall(air->peak[i]);
      if (t > 0) g.fillRect(x, base - t, BIN_W, t, ui::heat(0.2f + 0.8f * constrain((air->now[i] + 104) / 60, 0.0f, 1.0f)));
      if (px >= 0) g.drawLine(px, py, x + 1, base - p, ui::blend(col::panel, col::text, 150));
      px = x + 1;
      py = base - p;
    }
    int cx = SPEC_X + spot * BIN_W + 1;
    g.drawFastVLine(cx, y, h, col::text);
    g.fillTriangle(cx - 4, base + 5, cx + 4, base + 5, cx, base, col::text);
    float f = binMhz(spot);
    int w = ui::text(g, mhzText(f, to - from < 10 ? 2 : 1), 6, 92, col::text, 2);
    String what;
    float close = 1e9;
    for (float m : MARKS) if (fabsf(m - f) < max(0.3f, (to - from) / 60) && fabsf(m - f) < close) { close = fabsf(m - f); what = useName(m); }
    ui::text(g, what.length() ? what : String("MHz"), 12 + w, 91, what.length() ? col::warn : col::dim);
    ui::text(g, air->peak[spot] < -118 ? String("...") : String((int)air->peak[spot]) + " dBm", 314, 91, dbmColor(air->peak[spot]), 1, ui::R);
    fall.draw(g, SPEC_X, 109);
    g.drawFastVLine(cx, 109, 42, ui::blend(col::bg, col::text, 110));
    ui::footer(g, "Move", to - from > 1.5f ? "Zoom in" : "Whole band", "Back", "Listen");
  }

  // ================================================================ listen
  void sample(float v) {
    level = max(level, v);
    if (millis() - levelAt < 50) return;
    levelAt = millis();
    trace.push(level);
    if (page != WARMER) shownLevel += (level - shownLevel) * (level > shownLevel ? 1 : 0.25f);
    glow(level > rf::floorDbm() + 8 ? dbm01(level) : 0);
    level = -120;
  }
  float shownLevel = -110;
  void clearWave() { wave.clear(); waveUs = scroll = 0; zoom = 0; last = Caught(); last.mhz = tune.mhz; last.mod = tune.mod; last.modSure = true; }
  void setWave(const std::vector<int32_t>& us) {
    wave.clear();
    waveUs = scroll = 0;
    zoom = 0;
    for (int32_t x : us) { wave.push_back(min<int32_t>(abs(x), 65535)); waveUs += wave.back(); }
  }
  void heard(rf::Burst& b) {
    if (b.us.size() < 8) return;
    Caught c;
    c.mhz = b.mhz; c.dbm = b.dbm; c.mod = b.mod; c.modSure = true; c.at = b.at;
    for (int32_t x : b.us) c.ms += abs(x);
    c.ms /= 1000;
    c.us.swap(b.us);
    c.study();
    if (!c.framed && b.mod == rf::FSK && c.us.size() < 40) return;  // noise
    // At 390 MHz, 15 times its own crystal, the board makes bursts of up to -57 dBm itself. They never repeat.
    bool own = fabsf(c.mhz - 390) < 1.5f && c.repeats < 2 && order(c.us) < 0.4f;
    if ((c.vague || own) && c.dbm < (own ? -50 : rf::floorDbm() + 14)) return;
    decode::Match m;
    if (last.us.size() && c.at - last.at < 120000 && sameCode(last.us, c.us, m) && c.at - last.at > last.ms + 300) {
      if (m == decode::SAME) c.equal = last.equal + 1, c.presses = last.presses + 1;
      if (m == decode::ROLLING) c.changed = true, c.presses = last.presses + 1;
    }
    last = std::move(c);
    setWave(last.us);
    tell(last);
  }
  float perPx() const {
    if (zoom) return ZOOMS[zoom];
    uint32_t one = last.framed && last.repeats > 0 ? waveUs / last.repeats : waveUs;
    return max(1.0f, min<uint32_t>(one, 200000) / 300.0f);
  }
  void turnListen(const Input& in) {
    if (in.turn && wave.size()) {
      int64_t s = (int64_t)scroll + (int64_t)(in.turn * perPx() * 60);
      scroll = constrain(s, (int64_t)0, max<int64_t>(0, (int64_t)waveUs - (int64_t)(perPx() * 200)));
    } else if (in.turn) {  // nothing heard yet: the knob tunes
      float f = tune.mhz + in.turn * 0.025f;
      if (rf::canReceive(f)) { listenTo(f, tune.mod); last.mhz = f; radio(); }
    }
    if (in.click && wave.size()) zoom = (zoom + 1) % (sizeof ZOOMS / sizeof *ZOOMS);
    if (in.hold) { last.mhz = tune.mhz; if (last.us.empty()) last.mod = tune.mod; go(NEXT); }
  }
  void drawListen(TFT_eSprite& g) {
    ui::header(g, mhzText(tune.mhz, 2) + " MHz", color);
    trace.draw(g, 6, 28, 190, 42, -110, -30, dbmColor(shownLevel) == col::bad ? color : dbmColor(shownLevel));
    int w = ui::text(g, String((int)shownLevel), 204, 28, col::text, 3);
    ui::text(g, "dBm", 208 + w, 35, col::dim);
    w = ui::text(g, tune.mod == rf::OOK ? "OOK" : "FSK", 204, 54, color);
    ui::text(g, "quiet " + String(demo ? -102 : (int)rf::floorDbm()), 314, 54, col::dim, 1, ui::R);
    if (wave.empty()) {
      g.fillRoundRect(6, 75, 308, 74, 4, col::panel);
      float p = millis() % 1600 / 1600.0f;
      for (int i = 0; i < 3; i++) g.drawCircle(38, 112, 4 + ((int)(p * 18) + i * 6) % 18, ui::blend(col::panel, color, 200 - ((int)(p * 18) + i * 6) % 18 * 10));
      g.fillCircle(38, 112, 3, color);
      ui::text(g, "Press the button now", 66, 88, col::text, 2);
      ui::text(g, ui::fit(g, useName(tune.mhz), 240), 66, 106, col::dim);
      ui::text(g, "Turn to tune in small steps", 66, 124, col::dim);
      ui::footer(g, "Tune", "", "Back", "More");
      return;
    }
    ui::pulses(g, 6, 74, 308, 38, wave.data(), wave.size(), scroll, perPx(), color);
    float view = perPx() * 304;
    if (view < waveUs) {
      int len = max(12, (int)(308 * view / waveUs));
      g.fillRect(6, 113, 308, 2, col::panel);
      g.fillRect(6 + min(308 - len, (int)(308.0f * scroll / waveUs)), 113, len, 2, color);
    }
    String one, two;
    if (last.known) one = last.model + ": " + last.text;
    else if (last.framed && !last.vague) one = String(last.bits) + " bits, sent " + (last.repeats > 1 ? String(last.repeats) + " times" : String("once"));
    else one = String(last.us.size()) + " pulses in " + String(last.ms) + " ms, no clear pattern";
    two = last.changes() || last.equal ? last.verdict() : last.framed && !last.vague ? last.coding + ", " + String(last.unit) + " us, " + ago(last.at) : "Loudest " + String((int)last.dbm) + " dBm, " + ago(last.at);
    ui::text(g, ui::fit(g, one, 306), 8, 117, last.known ? color : col::text);
    ui::text(g, ui::fit(g, two, 306), 8, 134, last.changes() || last.equal ? last.verdictColor() : col::dim);
    ui::footer(g, "Scroll", zoom ? String((int)(perPx() * 300 / 1000)) + " ms wide" : String("Zoom"), "Back", "More");
  }

  // ================================================================ any frequency
  static constexpr float STEPS[3] = {1, 0.1f, 0.025f};
  void turnDial(const Input& in) {
    if (in.turn) {
      bool quick = millis() - turnedAt < 60;
      turnedAt = millis();
      float step = STEPS[dialStep], f = roundf(tune.mhz / step) * step + in.turn * step * (quick ? 3 : 1);
      if (!rf::canReceive(f)) {  // over the gap, to the next piece the chip can hear
        static const float edge[][2] = {{299, 348}, {349.5f, 351}, {387, 464}, {779, 928}};
        int k = f < 299 ? 3 : f > 928 ? 0 : -1;
        for (int i = 0; i < 3; i++) if (f > edge[i][1] && f < edge[i + 1][0]) k = in.turn > 0 ? i + 1 : i;
        if (k >= 0) f = in.turn > 0 ? edge[k][0] : edge[k][1];
      }
      if (rf::canReceive(f)) { rf::Mod m = tune.mod; listenTo(f, m); radio(); }
    }
    if (in.hold) dialStep = (dialStep + 1) % 3;
    if (in.click) { tune.mod = tune.mhz > 860 ? rf::FSK : rf::OOK; clearWave(); go(warmNext ? WARMER : LISTEN); }
  }
  void drawDial(TFT_eSprite& g) {
    ui::header(g, "Another frequency", color);
    int w = 5 * 32 + 12 + 32;  // 999.999 in the big digits, so that nothing jumps
    int x = (320 - w - 34) / 2;
    ui::text(g, mhzText(tune.mhz, 3).substring(0, 7), x, 34, col::text, 4);
    ui::text(g, "MHz", x + w + 8, 64, col::dim);
    static const int left[] = {0, 3 * 32 + 12, 4 * 32 + 12}, wide[] = {3 * 32, 32, 64};
    g.fillRect(x + left[dialStep], 85, wide[dialStep], 3, color);
    ui::text(g, useName(tune.mhz), 160, 94, color, 1, ui::C);
    ui::text(g, "Now " + String((int)shownLevel) + " dBm", 160, 113, col::dim, 1, ui::C);
    ui::bar(g, 30, 134, 260, 9, dbm01(shownLevel), shownLevel > -80 ? dbmColor(shownLevel) : color);
    static const char* STEP[] = {"Steps: 1", "Steps: 0.1", "Steps: 0.025"};
    ui::footer(g, "Tune", "OK", "Back", STEP[dialStep]);
  }

  // ================================================================ getting warmer
  // Remotes send in pieces, so the strongest moment of the last second counts.
  void follow() {
    static float held = NAN;
    float v = trace.n ? trace.at(trace.n - 1) : -120;
    bool there = v > rf::floorDbm() + 7;
    if (there && (isnan(held) || v > held - 1 || millis() - heardAt > 700)) { held = v; heardAt = millis(); }
    else if (there) held += (v - held) * 0.02f;
    if (millis() - heardAt > 1500) held = NAN;
    warm = held;
    if (!isnan(warm) && (isnan(best) || warm > best)) best = warm;
    if (ticking && !isnan(warm) && millis() - tickAt > 60 + 900 * (1 - dbm01(warm))) { tickAt = millis(); sfx::tone(500 + 900 * dbm01(warm), 18, 0.6f); }
  }
  void drawWarmer(TFT_eSprite& g) {
    ui::header(g, "Getting warmer", color);
    ui::signal(g, mhzText(tune.mhz) + " MHz", isnan(best) ? String("Make it send, then walk") : "Best so far " + String((int)best) + " dBm", warm, trace, color);
    ui::footer(g, "", "Start over", "Back", ticking ? "Ticking off" : "Ticking on");
  }

  // ================================================================ key fob check
  void startFob(const Caught* first = nullptr) {
    presses = 0;
    verdict = NONE;
    unread = false;
    if (first) { fob = *first; press[0] = first->us; presses = 1; if (!first->framed || first->vague) presses = 0; }
    makeCells();
    go(FOB);
  }
  void fobPress(hunt::Press& p) {
    if (p.more) return;
    if (p.us.empty()) { unread = true; if (!p.modSure) sfx::err(); return; }
    Caught c;
    c.mhz = p.mhz; c.dbm = p.dbm; c.mod = p.mod; c.modSure = true; c.at = p.at; c.ms = p.ms;
    c.us = p.us;
    c.study();
    if (!c.framed || c.vague) { unread = true; sfx::err(); return; }
    unread = false;
    press[presses] = std::move(p.us);
    if (presses++ == 0) { fob = std::move(c); makeCells(); sfx::ok(); radio(); return; }
    bool worse = c.partial || c.rolling;
    fob = std::move(c);
    decide(worse);
    rf::capture(false);
    rf::idle();
    glow(0);
    sfx::ok();
    if (cmd::listening()) {
      JsonDocument d;
      d["event"] = "rf";
      d["what"] = "check";
      d["mhz"] = serialized(mhzText(fob.mhz, 3));
      d["result"] = verdictWord();
      cmd::event(d);
    }
  }
  const char* verdictWord() const { static const char* w[] = {"none", "fixed", "rolling", "same remote, other setting", "two different remotes", "not sure"}; return w[verdict]; }
  void decide(bool worse) {
    decode::Match m = decode::DIFFERENT;
    if (!sameCode(press[0], press[1], m)) verdict = UNSURE;
    else if (m == decode::SAME) verdict = worse ? UNSURE : FIXED;
    else verdict = m == decode::ROLLING ? ROLLING : m == decode::OTHER_SETTING ? SETTING : OTHER;
    makeCells();
  }
  // Both messages as rows of cells, so that what changed can be seen
  void makeCells() {
    std::unique_ptr<decode::Frame> f(new decode::Frame);
    for (int k : {0, 1}) {
      cells[k].clear();
      if (k >= presses || !decode::frame(press[k].data(), press[k].size(), *f)) continue;
      bool pairs = !strcmp(f->coding, "PWM") || !strcmp(f->coding, "PPM"), gaps = f->coding[1] == 'P';
      if (pairs) {
        int lo = INT_MAX, hi = 0;
        for (int i = gaps; i < f->n; i += 2) { int x = abs(f->us[i]); lo = min(lo, x); hi = max(hi, x); }
        for (int i = gaps; i < f->n; i += 2) cells[k].push_back(abs(f->us[i]) * 2 > lo + hi);
      } else {
        for (int i = 0; i < f->n && cells[k].size() < 1200; i++)
          for (int c = constrain((abs(f->us[i]) + f->unitUs / 2) / max(1, f->unitUs), 1, 12); c--;) cells[k].push_back(f->us[i] > 0);
      }
    }
    if (presses < 2) return;
    for (size_t i = 0; i < max(cells[0].size(), cells[1].size()); i++) {
      bool differs = i >= cells[0].size() || i >= cells[1].size() || (cells[0][i] & 1) != (cells[1][i] & 1);
      for (int k : {0, 1}) if (differs && i < cells[k].size()) cells[k][i] |= 2;
    }
  }
  void strip(TFT_eSprite& g, int x, int y, int w, int h, const std::vector<uint8_t>& c, size_t of) {
    g.fillRoundRect(x, y, w, h, 3, col::panel);
    if (of == 0) return;
    float cell = (w - 8.0f) / of;
    for (size_t i = 0; i < c.size(); i++) {
      int a = x + 4 + (int)(i * cell), b = x + 4 + (int)((i + 1) * cell), wide = max(1, b - a - (cell >= 3 ? 1 : 0));
      uint16_t k = c[i] & 2 ? col::warn : color;
      int tall = c[i] & 1 ? h - 6 : (h - 6) / 3;
      g.fillRect(a, y + h - 3 - tall, wide, tall, c[i] & 1 ? k : ui::blend(col::panel, k, 170));
    }
  }
  void drawFob(TFT_eSprite& g) {
    ui::header(g, "Key fob check", color);
    if (presses == 0) {
      float p = (sinf(millis() / 350.0f) + 1) / 2;
      g.fillCircle(50, 74, 34, col::panel);
      g.drawCircle(50, 74, 34 + (int)(p * 4), ui::blend(col::bg, color, 60 + 120 * p));
      ui::icon(g, Icon::Key, 50, 74, 32, color, col::panel);
      bool hears = hunter.hearing();
      ui::text(g, hears ? "Hearing it ..." : unread ? "Heard, but not read" : "Press the fob once", 100, 40, hears ? color : unread ? col::warn : col::text, 2);
      ui::paragraph(g, unread ? "Hold it right at the top edge and press a bit longer." : "Hold it close to the top edge. Nothing is saved or sent on this page.", 100, 62, 212, 3, col::dim);
      columns(g, 126, 22, false);
      ui::footer(g, "", "", "Back");
      return;
    }
    size_t of = max(cells[0].size(), cells[1].size());
    ui::text(g, "1st", 8, 32, col::dim);
    strip(g, 36, 29, 276, 21, cells[0], of);
    ui::text(g, "2nd", 8, 56, col::dim);
    if (presses == 1) {
      g.drawRoundRect(36, 53, 276, 21, 3, ui::blend(col::bg, color, 90 + 80 * (sinf(millis() / 300.0f) + 1)));
      ui::text(g, rf::hearing() ? "hearing it ..." : unread ? "that one was not clear" : "waiting", 174, 56, unread ? col::warn : col::dim, 1, ui::C);
      ui::text(g, "Now the same button again", 160, 86, col::text, 2, ui::C);
      ui::text(g, mhzText(fob.mhz) + " MHz, " + (fob.mod == rf::FSK ? "FSK" : "OOK") + ", " + String(fob.bits) + " bits, " + String((int)fob.dbm) + " dBm", 160, 108, color, 1, ui::C);
      ui::text(g, "Wait a second between the two presses", 160, 128, col::dim, 1, ui::C);
      ui::footer(g, "", "Start over", "Back");
      return;
    }
    strip(g, 36, 53, 276, 21, cells[1], of);
    static const char* TITLE[] = {"", "Fixed code", "Rolling code", "Another setting", "Two different remotes", "Not sure"};
    static const char* WHY[] = {"", "Both presses were the same, so this one could be copied. Fine for a lamp or a fan, weak for a door.",
      "Every press sends a new code. A recording is worthless, so nobody can copy it. That is good.",
      "The same remote, but it sent something else. Press the same button twice, with the same setting.",
      "The two do not belong together. Press the same button on the same fob twice.",
      "What could be read was the same twice, but it looks like a key whose code changes. Try once more."};
    uint16_t c = verdict == ROLLING ? col::good : verdict == FIXED ? col::warn : col::text;
    if (verdict == ROLLING) ui::lock(g, 11, 81, c);
    else { g.fillCircle(14, 88, 6, c); ui::text(g, verdict == FIXED ? "!" : "?", 15, 81, col::bg, 1, ui::C); }
    int w = ui::text(g, TITLE[verdict], 26, 81, c, 2);
    int same = 0;
    for (uint8_t x : cells[1]) same += !(x & 2);
    if (verdict == ROLLING || verdict == SETTING) { g.fillRect(312 - ui::textW(g, "changed") - 12, 85, 8, 8, col::warn); ui::text(g, "changed", 312, 81, col::dim, 1, ui::R); }
    (void)w; (void)same;
    ui::paragraph(g, WHY[verdict], 10, 99, 302, 3, col::text);
    ui::footer(g, "", "Check again", "Back");
  }

  // ================================================================ saving and saved remotes
  // The second press of the same button proves that the code is fixed.
  void again(hunt::Press& p) {
    decode::Match m;
    if (!sameCode(last.us, p.us, m)) { ui::toast("Not clear. Press it once more", col::warn); return; }
    if (m == decode::SAME) { last.equal++; last.presses++; sfx::ok(); back(); name(); return; }
    sfx::err();
    if (m == decode::ROLLING) {
      last.changed = true;
      if (caught.size() && at < (int)caught.size() && fabsf(caught[at].mhz - last.mhz) < 0.01f) caught[at].changed = true;
      back();
      ui::toast("The code changed: it cannot be copied", col::warn, 3000);
    } else ui::toast(m == decode::OTHER_SETTING ? "Another setting. Same button, please" : "That was another button", col::warn, 2200);
  }
  void drawSave(TFT_eSprite& g) {
    ui::header(g, "Save this remote", color);
    float p = millis() % 1500 / 1500.0f;
    for (int i = 0; i < 2; i++) { float q = fmodf(p + i * 0.5f, 1); g.drawCircle(50, 84, 14 + q * 22, ui::blend(color, col::bg, 255 * q)); }
    ui::icon(g, Icon::Star, 50, 84, 24, color, col::bg);
    ui::text(g, rf::hearing() ? "Hearing it ..." : "Press it once more", 100, 48, col::text, 2);
    ui::paragraph(g, "A second press catches the repeats, so it plays back more like the real remote.", 100, 70, 212, 3, col::dim);
    ui::text(g, mhzText(last.mhz) + " MHz, " + String(last.bits) + " bits", 100, 126, color);
    ui::footer(g, "", "", "Back");
  }
  // Asks for a name and saves the last code. The radio rests meanwhile: writing flash would lose pulses anyway.
  void name() {
    if ((int)remotes.size() >= saved::MOST) { ui::toast("All 40 places are used", col::warn); return; }
    rf::capture(false);
    rf::idle();
    String hint = last.text.length() && last.known && last.mhz < 304.2f && last.mhz > 303 ? "Fireplace" : "Remote " + String(remotes.size() + 1);
    entry.open("Name of this remote", hint, 20, [this](const String& s) {
      String why = saveAs(s);
      if (why.length()) ui::toast(why, col::bad);
      else { ui::toast("Saved: " + ui::ascii(remotes.back().name)); sfx::ok(); }
      radio();
    });
  }
  // "" = saved. Everything that must never be saved stops here, whoever asks.
  String saveAs(String title) {
    if (last.us.size() < 7) return "Too short to save. Press it again, closer.";
    if ((int)remotes.size() >= saved::MOST) return "All 40 places are used.";
    std::unique_ptr<decode::Frame> f(new decode::Frame);
    bool framed = decode::frame(last.us.data(), last.us.size(), *f);
    saved::Remote r;
    title.trim();
    r.name = title.length() ? saved::shortName(title) : String("Remote");
    r.mhz = last.mhz;
    if (framed) {  // a clean frame: store it tidily and repeat it like the remote did
      r.us.assign(f->us, f->us + f->n);
      r.gapUs = constrain(f->gapUs ? f->gapUs : 10000, 2000, 100000);
      r.what = last.known ? last.model + ": " + last.text : last.changes() ? String("rolling: plays, won't unlock") : String(f->bits) + "-bit code";
      uint32_t one = r.gapUs;
      for (int32_t x : r.us) one += abs(x);
      r.times = constrain((int)min<uint32_t>(max(3, f->repeats), 900000 / one), 1, 12);
    } else {  // did not decode: keep the raw capture and play it back as it came
      r.us = last.us;
      r.gapUs = 10000;
      r.what = "raw capture";
      r.times = 4;
    }
    // The sender and the reloader want on/off in turns, each under 100 ms, starting and ending with on
    while (r.us.size() && r.us.front() < 0) r.us.erase(r.us.begin());
    while (r.us.size() && r.us.back() < 0) r.us.pop_back();
    for (int32_t& x : r.us) x = constrain(x, -99000, 99000);
    if (r.us.size() < 7) return "Too short to save. Press it again, closer.";
    remotes.push_back(r);
    if (!keep()) { remotes.pop_back(); return "The storage is full."; }
    return "";
  }
  bool keep() {
    if (demo) return true;
    if (isOpen(this) && page != LISTEN) rf::capture(false);  // while this app is closed, another one may be using the radio
    return saved::write(remotes);
  }

  void turnItem(const Input& in) {
    if (in.turn) { button = constrain(button + in.turn, 0, 2); sure = false; }
    if (!in.click) return;
    if (button == 0) {
      if (remotes[item].fire() && !remotes[item].told) go(WARN);
      else send();
    } else if (button == 1) {
      entry.open("New name", remotes[item].name, 20, [this](const String& s) { String n = s; n.trim(); if (n.length() && item < (int)remotes.size()) { remotes[item].name = saved::shortName(n); keep(); } });
    } else if (!sure) sure = true;
    else {
      if (!demo) { remotes.erase(remotes.begin() + item); keep(); ui::toast("Deleted"); }
      back();
    }
  }
  void send() { if (demo) { ui::toast("Only a demo, nothing sent"); return; } sending = true; }
  // The one place that sends. It only runs after a click on Send, or the send command.
  bool transmit(const saved::Remote& r) {
    rf::Tuning t;
    t.mhz = r.mhz;
    t.kbaud = 20;
    bool ok = rf::send(t, r.us.data(), r.us.size(), r.times, r.gapUs);
    ui::toast(ok ? "Sent: " + ui::ascii(r.name) : String("Not sent: can't transmit on this band"), ok ? col::good : col::bad);
    ok ? sfx::ok() : sfx::err();
    return ok;
  }
  void drawItem(TFT_eSprite& g) {
    const saved::Remote& r = remotes[item];
    ui::header(g, "Saved remote", color);
    ui::icon(g, r.flame() ? Icon::Flame : Icon::Radio, 24, 44, 24, color, col::bg);
    ui::text(g, ui::fit(g, ui::ascii(r.name), 260, 2), 46, 31, col::text, 2);
    ui::text(g, ui::fit(g, mhzText(r.mhz) + " MHz, " + ui::ascii(r.what), 262), 46, 49, col::dim);
    static std::vector<uint16_t> w;
    w.clear();
    uint32_t sum = 0;
    for (int32_t x : r.us) { w.push_back(min<int32_t>(abs(x), 65535)); sum += w.back(); }
    ui::pulses(g, 6, 70, 308, 36, w.data(), w.size(), 0, max(1.0f, sum / 300.0f), color);
    static const char* NAME[] = {"Send", "Rename", "Delete"};
    for (int i = 0; i < 3; i++) {
      bool on = i == button;
      uint16_t c = i == 2 ? col::bad : i == 0 ? col::good : color;
      int x = 6 + i * 104;
      g.fillRoundRect(x, 114, 100, 32, 6, on ? ui::blend(col::panel, c, 110) : col::panel);
      if (on) g.drawRoundRect(x, 114, 100, 32, 6, c);
      String s = sending && i == 0 ? "Sending" : i == 2 && sure ? "Really?" : NAME[i];
      ui::text(g, s, x + 50, 122, on ? col::text : col::dim, 1, ui::C);
    }
    ui::footer(g, "Choose", button == 2 && sure ? "Delete it" : NAME[button]);
  }

  // ================================================================ drawing
  void draw(TFT_eSprite& g) override {
    if (entry.active()) { entry.draw(g, color); return; }
    if (!alive && !demo && page != MENU && page != SAVED && page != ITEM) {
      ui::header(g, title, color);
      ui::message(g, "The radio does not answer", "Switch the T-Embed off and on again.\nIf it stays like this, the chip is loose.", col::warn);
      ui::footer(g, "", "");
      return;
    }
    switch (page) {
      case FIND: drawFind(g); break;
      case SPECTRUM: drawSpectrum(g); break;
      case LISTEN: drawListen(g); break;
      case DIAL: drawDial(g); break;
      case WARMER: drawWarmer(g); break;
      case FOB: drawFob(g); break;
      case SAVE: drawSave(g); break;
      case ITEM: drawItem(g); break;
      case WARN:
        ui::header(g, "Before the first time", color);
        ui::icon(g, Icon::Flame, 42, 82, 40, col::warn, col::bg);
        ui::text(g, "This controls a fire", 84, 46, col::text, 2);
        ui::paragraph(g, "Only light it with someone in the room. Check first that nothing lies in front of it.", 84, 68, 228, 4, col::text);
        ui::footer(g, "", "I am here: send", "Back");
        break;
      default: {
        static const char* TITLE[] = {"RF Scanner", "", "", "Spectrum: which part?", "", "Which frequency?"};
        ui::header(g, page == NEXT ? mhzText(last.mhz) + " MHz" : page == SAVED ? String("Saved remotes") : page == PICK && warmNext ? String("Getting warmer: which?") : String(TITLE[page]), color);
        if (page == SAVED && remotes.empty()) {
          ui::message(g, "Nothing saved yet", "Find a simple remote first, then\nclick it and choose Save it.", color);
          ui::footer(g, "", "");
          break;
        }
        list.draw(g, color, ui::TOP, 125);
        ui::footer(g, "Choose", "Open", page == MENU ? "Home" : "Back");
      }
    }
  }

  // ================================================================ invented data, to look at the pages
  static float hash(int n) { uint32_t x = n * 2654435761u; x ^= x >> 13; x *= 1597334677u; return (x >> 16 & 1023) / 1023.0f; }
  int demoPage = 0;
  float demoLevel(int i) {
    float v = -96 + 7 * hash(i * 31 + millis() / 90);
    if (i == 18 || i == 19 || i == 20) v = (i == 19 ? -46 : -58) - 5 * hash(millis() / 60 + i);
    if (i == 25 && millis() / 700 % 3 == 0) v = -78;
    return v;
  }
  void zoomDemo() {
    if (!air) return;
    for (int i = 0; i < BINS; i++) { air->peak[i] = -120; air->quiet[i] = -100; }
    fall.end();
    fall.begin(BINS * BIN_W, 42);
    for (int k = 0; k < 22; k++) demoRow(k);
  }
  void demoRow(int k) {
    for (int i = 0; i < BINS; i++) {
      float f = binMhz(i), v = -101 + 6 * hash(i * 7 + k * 131);
      auto carrier = [&](float at, float dbm, float wide) { float d = (f - at) / wide; v = max(v, dbm - 9 * d * d); };
      if (k % 9 < 5) carrier(315.02f, -48, 0.3f);
      if (k % 13 == 3) carrier(303.88f, -66, 0.3f);
      carrier(319.5f, -84, 0.25f);
      if (k % 7 == 1) carrier(345, -72, 0.3f);
      air->now[i] = v;
    }
    row();
  }
  static std::vector<int32_t> demoCode(uint32_t code, int bits, int unit, int times, bool longCode = false, uint32_t tail = 0) {
    std::vector<int32_t> us;
    for (int k = 0; k < times; k++) {
      if (us.size()) us.push_back(-31 * unit);
      for (int i = bits - 1; i >= 0; i--) {
        bool one = i >= 32 ? tail >> (i - 32) & 1 : code >> i & 1;
        us.push_back((one ? 3 : 1) * unit + (int)(20 * hash(i + k * 40)) - 10);
        us.push_back(-(one ? 1 : 3) * unit);
      }
      us.push_back(unit);
    }
    return us;
  }
  void demoTo(int n) {
    entry = ui::TextEntry();
    sending = false;
    rf::capture(false);
    if (rf::ready()) rf::idle();
    hunter.stage = hunt::Hunter::OFF;
    fall.end();
    demo = true;
    trail = {MENU};
    list.clear();
    cursorUntil = 0;
    Caught c;
    c.mhz = 433.92f; c.dbm = -46; c.modSure = true; c.at = millis() - 3000; c.ms = 420;
    c.us = demoCode(0xA5C3F1, 24, 350, 8);
    c.study();
    Caught key;
    key.mhz = 314.95f; key.dbm = -58; key.mod = rf::FSK; key.modSure = true; key.at = millis() - 60000; key.ms = 310;
    key.us = {120, -120, 240};
    auto fobs = [&](uint32_t a, uint32_t b, int bits, Verdict v) {
      press[0] = demoCode(a, bits, 400, 3, true, 0x2F31A);
      press[1] = demoCode(b, bits, 400, 3, true, 0x2F31A);
      presses = v == NONE ? 1 : 2;
      verdict = v;
      fob = c;
      fob.mhz = 315.03f;
      fob.bits = bits;
      makeCells();
    };
    switch (n) {
      case 1: caught.clear(); page = FIND; break;
      case 2: c.equal = 1; c.presses = 2; caught = {c, key}; at = 0; page = FIND; break;
      case 3: caught = {c, key}; at = 1; page = FIND; break;
      case 4: caught = {c}; last = c; page = NEXT; trail = {MENU, FIND}; break;
      case 5: band = 0; depth = 0; from = 300; to = 348; spot = 33; page = SPECTRUM; zoomDemo(); break;
      case 6:
      case 7: listenTo(433.92f, rf::OOK); page = LISTEN; clearWave(); trace.clear();
        for (int i = 0; i < 150; i++) trace.push(i % 60 > 40 && i < 130 && n == 6 ? -46 - 8 * hash(i) : -102 + 4 * hash(i));
        shownLevel = -101;
        if (n == 6) { last = c; setWave(last.us); }
        break;
      case 8: fobs(0x5A17C3E9, 0, 50, NONE); page = FOB; break;
      case 9: fobs(0x5A17C3E9, 0xC9E25B64, 50, ROLLING); page = FOB; break;
      case 10: fobs(0xA5C3F1, 0xA5C3F1, 24, FIXED); page = FOB; break;
      case 11: listenTo(433.92f, rf::OOK); page = WARMER; trace.clear();
        for (int i = 0; i < 150; i++) trace.push(-88 + i * 0.27f + 5 * sinf(i / 7.0f) + 3 * hash(i));
        warm = -48; best = -44;
        break;
      case 12: case 13: case 14: {
        remotes.clear();
        for (auto& q : {std::pair<const char*, float>{"Porch light", 433.92f}, {"Living room fan", 304.25f}, {"Fireplace on", 303.88f}, {"Gate at the back", 318.0f}}) {
          saved::Remote r;
          r.name = q.first; r.mhz = q.second; r.what = q.second == 303.88f ? "Skytech 3301: On, flame 4, fan off" : "24-bit code"; r.us = demoCode(0x5C31A5, 24, 350, 1); r.gapUs = 10850; r.times = 8;
          remotes.push_back(r);
        }
        item = 2; button = 0; sure = false;
        page = n == 12 ? SAVED : n == 13 ? ITEM : WARN;
        trail = {MENU};
        break;
      }
      case 15: caught = {c}; last = c; page = SAVE; break;
      case 16: listenTo(433.92f, rf::OOK); page = DIAL; shownLevel = -88; break;
      default: endDemo(); trail.clear(); show(MENU);
    }
    fill();
  }

  // ================================================================ commands
  // Lends the radio to a command. It works while the app is closed, but not while another app is using the radio.
  struct Loan {
    RfApp& a;
    bool ok, opened = false;
    Loan(RfApp& app) : a(app) {
      if (isOpen(&a)) ok = a.alive && !a.demo;
      else if (rf::ready()) ok = false;
      else ok = opened = rf::begin();
      if (!ok) cmd::error(isOpen(&a) ? a.demo ? "This is the demo. Leave the page first." : "The radio chip does not answer. Switch the T-Embed off and on." : rf::ready() ? "Another app is using the radio. Close it first, with: home" : "The radio chip does not answer. Switch the T-Embed off and on.");
      if (ok && !opened) rf::capture(false);
    }
    ~Loan() { if (opened) rf::end(); else if (ok) a.radio(); }
  };
  int which(const String& s) {  // a number from the list, or a name
    int n = s.toInt();
    if (n >= 1 && n <= (int)remotes.size() && String(n) == s) return n - 1;
    for (size_t i = 0; i < remotes.size(); i++) if (remotes[i].name.equalsIgnoreCase(s)) return i;
    cmd::error(remotes.empty() ? "No remote is saved yet. Find one first, with: rf find" : "No saved remote has that name or number. See: rf saved");
    return -1;
  }
  void visit(Page p) {
    if (!isOpen(this)) { want = p; openApp(id); return; }
    endDemo();
    entry = ui::TextEntry();
    sending = false;
    trail.clear();
    page = MENU;
    if (p == MENU) show(MENU);
    else go(p);
  }
  bool command(const String& verb, const String& raw) override {
    String args = raw;
    args.trim();
    bool open = isOpen(this);
    if (!open) saved::load(remotes);
    bool done = run(verb, args, open);
    if (!open) std::vector<saved::Remote>().swap(remotes);
    return done;
  }
  bool run(const String& verb, const String& args, bool open) {
    JsonDocument d;
    if (verb == "demo") {
      if (!open) { cmd::error("open rf first"); return true; }
      demoTo(args.toInt());
      d["ok"] = true;
      d["pages"] = 16;
      cmd::reply(d);
      return true;
    }
    if (verb == "find" || verb == "check") {
      if (verb == "check" && open) startFobAt();
      else { presses = 0; verdict = NONE; unread = false; visit(verb == "find" ? FIND : FOB); }
      d["ok"] = true;
      d["next"] = verb == "find" ? "press the remote close to the T-Embed; each press comes as an event, and in: rf list" : "press the fob twice; the result comes as an event";
      cmd::reply(d);
      return true;
    }
    if (verb == "status") {
      static const char* PAGE[] = {"menu", "find", "next", "bands", "spectrum", "pick", "dial", "listen", "warmer", "check", "save", "saved", "remote", "warning"};
      d["open"] = open;
      if (open) {
        d["page"] = PAGE[page];
        d["radio"] = alive;
        d["mhz"] = serialized(mhzText(page == LISTEN || page == WARMER || page == DIAL ? tune.mhz : hunter.mhz, 3));
        if (page == FIND) { d["passes"] = hunter.passes; d["passMs"] = serialized(String(hunter.sweepUs / 1000.0f, 1)); d["looks"] = hunter.chases; }
        if (page == LISTEN || page == WARMER) { d["dbm"] = (int)(page == LISTEN ? shownLevel : isnan(warm) ? rf::floorDbm() : warm); d["quiet"] = (int)rf::floorDbm(); }
        if (page == FOB) { d["presses"] = presses; d["result"] = verdictWord(); }
        d["caught"] = caught.size();
      }
      d["saved"] = remotes.size();
      cmd::reply(d);
      return true;
    }
    if (verb == "list") {
      JsonArray a = d["caught"].to<JsonArray>();
      for (auto& c : caught) describe(c, a.add<JsonObject>());
      cmd::reply(d);
      return true;
    }
    if (verb == "listen" || verb == "warmer") {
      float f = args.toFloat();
      if (!rf::canReceive(f)) { cmd::error("That frequency is out of reach. It hears 299 to 348, 349.5 to 351, 387 to 464 and 779 to 928 MHz, e.g.: rf listen 433.92 ook"); return true; }
      listenTo(f, args.endsWith("fsk") ? rf::FSK : rf::OOK);
      clearWave();
      visit(verb == "listen" ? LISTEN : WARMER);
      cmd::ok();
      return true;
    }
    if (verb == "pulses") {
      const Caught* c = open && page == LISTEN && last.us.size() ? &last : caught.size() ? &caught[0] : nullptr;
      if (!c) { cmd::error("Nothing was heard yet. Open rf find and press a remote."); return true; }
      describe(*c, d.to<JsonObject>());
      d["pulses"] = c->us.size();
      JsonArray u = d["us"].to<JsonArray>();
      for (size_t i = 0; i < min<size_t>(c->us.size(), 500); i++) u.add(c->us[i]);
      cmd::reply(d);
      return true;
    }
    if (verb == "level") {
      float f = args.toFloat();
      if (!rf::canReceive(f)) { cmd::error("That frequency is out of reach, e.g.: rf level 433.92"); return true; }
      Loan loan(*this);
      if (!loan.ok) return true;
      rf::Tuning t;
      t.mhz = f;
      t.mod = rf::FSK;
      bool on = rf::listen(t);
      std::vector<float> v;
      for (uint32_t from = millis(); on && millis() - from < 300;) { v.push_back(rf::rssi()); delayMicroseconds(100); }
      if (v.empty()) { cmd::error("The radio did not settle there. Try again."); return true; }
      std::sort(v.begin(), v.end());
      d["mhz"] = serialized(mhzText(f, 3));
      d["dbm"] = v[v.size() / 2];
      d["loudest"] = v.back();
      cmd::reply(d);
      return true;
    }
    if (verb == "spectrum") {
      float a = 0, b = 0;
      int n = 100;
      sscanf(args.c_str(), "%f %f %d", &a, &b, &n);
      n = constrain(n, 2, 120);
      if (a >= b || !rf::canReceive(a) || !rf::canReceive(b)) { cmd::error("Say from and to in MHz, inside 299-348, 387-464 or 779-928, e.g.: rf spectrum 430 438"); return true; }
      Loan loan(*this);
      if (!loan.ok) return true;
      std::vector<float> at(n), v(n), sum(n), top(n, -120);
      for (int i = 0; i < n; i++) at[i] = a + (b - a) * i / (n - 1);
      float bw = constrain((b - a) / (n - 1) * 1200, 58.0f, 812.0f);
      rf::sweepBegin(at.data(), n, bw);
      int passes = 0;
      for (uint32_t from = millis(); millis() - from < 600; passes++) { rf::sweep(v.data()); for (int i = 0; i < n; i++) sum[i] += v[i], top[i] = max(top[i], v[i]); }
      d["from"] = a;
      d["to"] = b;
      d["filterKhz"] = (int)bw;
      JsonArray m = d["dbm"].to<JsonArray>(), p = d["loudest"].to<JsonArray>();
      for (int i = 0; i < n; i++) { m.add(lroundf(sum[i] / passes)); p.add(lroundf(top[i])); }
      cmd::reply(d);
      return true;
    }
    if (verb == "saved") {
      JsonArray a = d["saved"].to<JsonArray>();
      for (size_t i = 0; i < remotes.size(); i++) {
        JsonObject o = a.add<JsonObject>();
        o["n"] = i + 1;
        o["name"] = remotes[i].name;
        o["mhz"] = serialized(mhzText(remotes[i].mhz, 3));
        o["what"] = remotes[i].what;
        o["times"] = remotes[i].times;
        o["ms"] = remotes[i].lengthMs();
      }
      cmd::reply(d);
      return true;
    }
    if (verb == "save") {  // the last press in Find
      if (!open || demo || caught.empty()) { cmd::error("Nothing to save. Use rf find, press the remote twice, then: rf save <name>"); return true; }
      last = caught[at];
      String why = saveAs(args);
      if (why.length()) cmd::error(why);
      else { d["ok"] = true; d["n"] = remotes.size(); cmd::reply(d); }
      radio();
      return true;
    }
    if (verb == "send") {
      String who = args;
      bool ok = who.endsWith(" sure");
      if (ok) { who = who.substring(0, who.length() - 5); who.trim(); }
      if (demo) { cmd::error("This is the demo. Leave the page first."); return true; }
      int n = which(who);
      if (n < 0) return true;
      if (remotes[n].fire() && !remotes[n].told && !ok) { cmd::error("Only light a fire with someone in the room. If someone is there, send it with: rf send " + String(n + 1) + " sure"); return true; }
      Loan loan(*this);
      if (!loan.ok) return true;
      if (remotes[n].fire() && !remotes[n].told) { remotes[n].told = true; saved::write(remotes); }
      if (!transmit(remotes[n])) { cmd::error("The radio did not send it. Try again, or save the remote anew."); return true; }
      d["ok"] = true;
      d["sent"] = remotes[n].name;
      d["ms"] = remotes[n].lengthMs();
      cmd::reply(d);
      return true;
    }
    if (verb == "rename" || verb == "delete") {
      int cut = args.indexOf(' ');
      if (demo) { cmd::error("This is the demo. Leave the page first."); return true; }
      if (verb == "rename" && cut < 1) { cmd::error("Say the number and the new name, e.g.: rf rename 2 Porch light"); return true; }
      int n = which(verb == "rename" ? args.substring(0, cut) : args);
      if (n < 0) return true;
      if (verb == "rename") { String s = args.substring(cut + 1); s.trim(); if (s.length()) remotes[n].name = saved::shortName(s); }
      else remotes.erase(remotes.begin() + n);
      bool ok = keep();
      if (open) { if (page == ITEM || page == WARN) visit(SAVED); else show(page); }
      if (ok) cmd::ok();
      else cmd::error("It could not be written. The storage may be full.");
      return true;
    }
    if (verb == "test") { selfTest(args, d); return true; }
    return false;
  }
  void startFobAt() { endDemo(); entry = ui::TextEntry(); sending = false; trail.clear(); page = MENU; startFob(); }

  // Can every part be tuned, and would sending be right? The transmitter stays off, and nothing leaves the antenna.
  void selfTest(const String& args, JsonDocument& d) {
    Loan loan(*this);
    if (!loan.ok) return;
    d["chip"] = rf::reg(0x31);
    JsonObject t = d["tunes"].to<JsonObject>();
    bool all = true;
    for (float f : {300.0f, 303.9f, 315.0f, 330.0f, 345.0f, 348.0f, 350.2f, 387.0f, 390.0f, 418.0f, 433.92f, 464.0f, 779.0f, 868.35f, 902.6f, 915.0f, 928.0f}) {
      rf::Tuning u;
      u.mhz = f;
      bool ok = rf::listen(u);
      int path = digitalRead(PIN_CC_SW1) * 10 + digitalRead(PIN_CC_SW0), right = f < 370 ? 10 : f < 600 ? 11 : 1;
      all &= ok && path == right;
      t[mhzText(f)] = !ok ? String("no lock") : path != right ? String("wrong filter") : String((int)rf::floorDbm());
    }
    d["ok"] = all;
    std::vector<int32_t> us = demoCode(0xA5C3F1, 24, 350, 1);
    JsonObject s = d["sendWithTransmitterOff"].to<JsonObject>();
    for (float f : {303.9f, 433.92f, 915.0f}) {
      rf::Tuning u;
      u.mhz = f;
      u.kbaud = 20;
      rf::SendCheck c;
      JsonObject o = s[mhzText(f)].to<JsonObject>();
      o["ok"] = rf::sendCheck(u, us.data(), us.size(), 8, 10850, c) && c.edges == c.wanted;
      o["mhz"] = serialized(String(c.mhz, 3));
      o["edges"] = c.edges;
      o["worstUs"] = c.worstUs;
      o["ms"] = c.totalUs / 1000;
      o["power"] = c.power;
      o["transmitting"] = c.state == 0x13;
    }
    cmd::reply(d);
  }
  const char* help() override {
    return "find | list | check | listen <mhz> [ook|fsk] | warmer <mhz> | pulses | level <mhz> | spectrum <from> <to> [places] | saved | save <name> (after two equal presses in find) | send <n or name> | rename <n> <name> | delete <n or name> | status | test";
  }
};
constexpr float RfApp::STEPS[3];
}  // namespace

App* rfApp() { static RfApp a; return &a; }
