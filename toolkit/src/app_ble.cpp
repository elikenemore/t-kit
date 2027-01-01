// Bluetooth: everything nearby that speaks Bluetooth LE and what it says in the open, a finder, a watch for
// tracker tags, a look inside one device, and a tester for mice and keyboards.
// ble_decode.h turns bytes into facts, ble_link.h holds the one connection, ble_draw.h has the pictures.
#include <NimBLEDevice.h>
#include <algorithm>
#include "apps.h"
#include "ble_draw.h"
#include "ble_link.h"
#include "far.h"

namespace {
using namespace ble;
constexpr int MAX = 120, RING = 128, PATH = 200, PAD_W = 178, FAKES = 20, FAKE_ROWS = 13;
constexpr uint8_t ALL = KINDS;  // no filter

struct Dev {
  bool used, conn;          // conn = it accepts visitors
  uint8_t addr[6], type, n;
  int8_t now;               // the last strength
  uint16_t id;              // four digits for the commands
  uint8_t raw[62];          // the last thing it said, with its answer to our question behind it
  float rssi, shown, gap, best;  // smoothed, as drawn, ms between two calls, strongest so far
  uint32_t first, last, heard;
  Facts f;
};
struct Heard { uint8_t addr[6], type, n; int8_t rssi; bool conn; uint8_t raw[62]; uint32_t at; };
struct Point { int16_t x, y; uint32_t at; bool down; };
struct Big {  // lives in PSRAM while the app is open. All zero is a good start for each of them
  Dev dev[MAX];
  Heard ring[RING];
  ui::Trace trace, value;
  Point path[PATH];
  Row fake[FAKE_ROWS];
};

// Invented devices for "demo". more = further fields: type and data in hex, a space between two.
struct Fake { const char* name; uint16_t look; int8_t dbm; uint16_t every; bool conn; const char* more; };
const Fake fakes[FAKES] = {
    {"", 0, -52, 250, false, "FF4C00071901142 02B988500000501020304050607080910111213141516"},
    {"Desk mouse", 0x03C2, -47, 120, true, "031218 0A04"},
    {"Desk keyboard", 0x03C1, -56, 150, true, "031218"},
    {"Living room TV", 0x0140, -66, 300, true, "FFC40002340113"},
    {"", 0, -61, 180, true, "FF4C001005571C2A3B4C 0A0C"},
    {"Porch", 0, -79, 900, false, "16D2FC400157025C0803D412"},
    {"Running watch", 0x00C1, -68, 500, true, "030D18"},
    {"", 0, -71, 1500, false, "FF4C001219500102030405060708091011121314151617181920212200"},
    {"", 0, -84, 1500, true, "165AFD15010203040506070809101102"},
    {"Guest laptop", 0, -73, 400, true, "FF0600012F202201020304"},
    {"Kitchen speaker", 0x0841, -76, 600, true, ""},
    {"", 0, -88, 900, false, "FF4C000215AABBCCDD01020304050607080910111200070001C5"},
    {"Hall light", 0x0580, -81, 700, true, ""},
    {"Chest strap", 0x0341, -58, 900, true, "030D180F18"},
    {"Sport buds", 0, -55, 400, true, "162CFE00400102030433504BBC"},
    {"Game pad", 0x03C4, -63, 200, true, "031218"},
    {"", 0, -91, 1100, false, "16AAFE10EE036578616D706C6507"},
    {"", 0, -93, 800, false, ""},
    {"Guest phone", 0x0040, -70, 400, true, ""},
    {"", 0, -86, 1800, false, "16AAFE410102030405"}};

String upTo(float ms) {  // a length of time in words
  const uint32_t s = ms / 1000;
  return s < 60 ? String(s) + " s" : s < 3600 ? String(s / 60) + " min" : String(s / 3600) + " h " + String(s / 60 % 60) + " min";
}
String hex(const uint8_t* d, int n, int most) {
  String o;
  char b[4];
  for (int i = 0; i < n && i < most; i++) { snprintf(b, sizeof b, i ? " %02X" : "%02X", d[i]); o += b; }
  return n > most ? o + " .." : o;
}
float angle(uint16_t id) { return ((uint32_t)id * 2654435761u >> 16) / 65536.0f; }  // where ui::radar puts it, 0..1 clockwise from the top

struct BleApp : App, NimBLEScanCallbacks {
  BleApp() : App("ble", "Bluetooth", "See, find and test devices", Icon::Ble, ACCENT) {}
  enum Page : uint8_t { RADAR, LIST, MENU, FILTER, DEVICE, FINDER, TRACKERS, ADVICE, ASK, INSIDE, VALUE, SEARCH, LIVE, ANSWER };
  Page stack[8] = {RADAR};
  int depth = 0;
  Page page() const { return stack[depth]; }

  Big* big = nullptr;
  std::atomic<uint32_t> head{0}, tail{0};  // the Bluetooth task writes at head, the main loop reads at tail
  std::vector<uint8_t> order, tags, inputs;  // places in big->dev: what the first page shows, tracker tags, mice and keyboards
  int counts[KINDS] = {}, total = 0, missed = 0;
  uint8_t filter = ALL;
  uint16_t pick = 0, open = 0;  // ids: marked on the first page, shown on the device page. 0 = none
  bool touched = false, muted = false, askTest = false;
  uint32_t builtAt = 0, touchedAt = 0, scanAt = 0, sampleAt = 0, beepAt = 0, ledAt = 0;
  int menuSel = 0, filterSel = 0, tagSel = 0, inputSel = 0, valueSel = 0, tab = 0, scroll = 0, card = 0;
  int top[5] = {};  // where each list has scrolled to
  std::vector<std::pair<String, String>> facts;
  float dbm = NAN, quick = NAN, slow = NAN;

  Link link;
  uint8_t want = 0;  // a visit that waits until the last one is over: 1 look inside, 2 test
  Link::State was = Link::IDLE;
  std::vector<Line> values;
  std::vector<uint8_t> valueAt;  // which row of the link each line is
  int seenRev = -1;
  uint32_t valuesAt = 0, valueSeen = 0, stateAt = 0;
  // the tester
  float px = 0, py = 0, turned = 0, speed = 0.12f;
  int points = 0, pathHead = 0, rate = 0, bestRate = 0, lastMedia = 0;
  uint32_t buttons = 0, reports = 0, rateFrom = 0, rateAt = 0, mediaAt = 0, moveAt = 0, keyAt = 0;
  Link::Now keys = {};
  uint8_t lastKey = 0;
  // invented data for the photographs
  int demo = 0;
  Link::State demoState = Link::IDLE;
  uint32_t demoAt[FAKES] = {}, demoStep = 0;
  uint16_t demoId[FAKES] = {};

  // ================================================================ hearing
  void onResult(const NimBLEAdvertisedDevice* a) override {  // in the Bluetooth task: only copy
    const uint32_t at = head;
    if (!big || demo || at - tail >= RING) return;
    Heard& h = big->ring[at % RING];
    const std::vector<uint8_t>& p = a->getPayload();
    memcpy(h.addr, a->getAddress().getVal(), 6);
    h.type = a->getAddress().getType();
    h.rssi = a->getRSSI();
    h.conn = a->isConnectable();
    h.n = std::min(p.size(), sizeof h.raw);
    memcpy(h.raw, p.data(), h.n);
    h.at = millis();
    head = at + 1;
  }
  Dev* byId(uint16_t id) {
    if (id && big) for (Dev& d : big->dev) if (d.used && d.id == id) return &d;
    return nullptr;
  }
  Dev* dev() { return byId(open); }
  Dev* hear(const Heard& h) {
    if (h.rssi >= 20 || !h.rssi) return nullptr;  // "strength unknown"
    Dev *d = nullptr, *spare = nullptr, *oldest = nullptr;
    for (Dev& e : big->dev) {
      if (!e.used) { if (!spare) spare = &e; continue; }
      if (e.type == h.type && !memcmp(e.addr, h.addr, 6)) { d = &e; break; }
      if (e.id != open && (!oldest || e.last < oldest->last)) oldest = &e;
    }
    if (!d) {
      d = spare ? spare : oldest;
      uint32_t mix = 2166136261u;
      for (uint8_t b : h.addr) mix = (mix ^ b) * 16777619u;
      uint16_t id = mix ^ mix >> 16;
      while (!id || byId(id)) id++;
      memset(d, 0, sizeof *d);
      memcpy(d->addr, h.addr, 6);
      d->type = h.type;
      d->id = id;
      d->first = h.at;
      d->rssi = d->best = h.rssi;
      clearFacts(d->f);
      d->used = true;
    } else {
      const float dt = h.at - d->last;
      if (dt < 30000) d->gap = d->heard < 2 ? dt : d->gap * 0.85f + dt * 0.15f;
      d->rssi = d->rssi * 0.7f + h.rssi * 0.3f;
      if (d->rssi > d->best) d->best = d->rssi;
    }
    d->now = h.rssi;
    d->conn = h.conn;
    d->last = h.at;
    d->heard++;
    d->n = h.n;
    memcpy(d->raw, h.raw, h.n);
    learn(h.raw, h.n, d->f);
    return d;
  }
  void ensureScan() {  // the phone link can switch Bluetooth off and on under us, so look once a second
    if (millis() - scanAt < 1000) return;
    scanAt = millis();
    if (demo || !bt::on()) return;
    NimBLEScan* s = NimBLEDevice::getScan();
    if (link.busy()) { if (s->isScanning() && link.state >= Link::PAIRING) s->stop(); return; }  // the visit gets the radio for itself
    if (s->isScanning()) return;
    s->setScanCallbacks(this, true);
    s->setActiveScan(true);
    s->setInterval(100);
    s->setWindow(80);
    s->setMaxResults(0);
    s->start(0);
  }
  static float fresh(const Dev& d) { return 1 - constrain(((int32_t)(millis() - d.last) - 2000) / 20000.0f, 0.0f, 1.0f); }
  // How strong it is, NAN when it has been quiet for longer than usual. Tags speak seldom, so only the finder is strict.
  static float level(const Dev& d, bool strict = false) { return millis() - d.last < (uint32_t)(strict ? constrain(d.gap * 3, 4000.0f, 9000.0f) : constrain(d.gap * 4, 9000.0f, 25000.0f)) ? d.rssi : NAN; }
  static String feet(const Facts& f, float dbm) { return String(dist::words(dist::feet(dbm, dist::ble1m(f.power1m, f.tx), dist::BLE_FADE))); }  // "~15 ft"
  static String away(const Facts& f, float dbm) { const String s = feet(f, dbm); return s[0] == '~' || s[0] == '1' ? s + " away" : s; }
  static String name(const Dev& d) { char b[48]; ble::title(d.f, b, sizeof b); return b; }

  void rebuild(bool now = false) {  // the lists behind the pages, twice a second
    if (!now && millis() - builtAt < 500) return;
    builtAt = millis();
    std::vector<uint8_t> in;
    tags.clear();
    inputs.clear();
    memset(counts, 0, sizeof counts);
    total = 0;
    for (int i = 0; i < MAX; i++) {
      Dev& d = big->dev[i];
      if (!d.used) continue;
      const uint32_t age = millis() - d.last, most = d.f.tag.make ? 600000 : d.gap > 4000 ? 60000 : 25000;
      if (age > most && d.id != open) { d.used = false; continue; }
      if (d.f.tag.make) tags.push_back(i);
      if (d.f.tag.make && age > 60000) continue;  // tags are remembered longer, but only on their own page
      total++;
      counts[d.f.kind]++;
      if (d.conn && d.f.hid) inputs.push_back(i);
      if (filter == ALL || d.f.kind == filter) in.push_back(i);
    }
    const Dev* v = big->dev;
    auto older = [v](uint8_t a, uint8_t b) { return v[a].first < v[b].first; };
    std::sort(tags.begin(), tags.end(), older);
    std::sort(inputs.begin(), inputs.end(), older);
    if (stack[0] == RADAR) std::sort(in.begin(), in.end(), [v](uint8_t a, uint8_t b) { return angle(v[a].id) < angle(v[b].id); });
    else if (millis() - touchedAt > 4000 || order.empty()) {
      // Strongest first, in steps so that rows do not swap all the time
      std::sort(in.begin(), in.end(), [v](uint8_t a, uint8_t b) {
        const int x = v[a].rssi / 6, y = v[b].rssi / 6;
        if (x != y) return x > y;
        if (!v[a].f.name[0] != !v[b].f.name[0]) return v[a].f.name[0] != 0;
        return v[a].id < v[b].id;
      });
    } else {  // someone is turning the knob: what is gone leaves, what is new goes to the end
      std::vector<uint8_t> kept;
      for (uint8_t i : order) if (std::find(in.begin(), in.end(), i) != in.end()) kept.push_back(i);
      for (uint8_t i : in) if (std::find(kept.begin(), kept.end(), i) == kept.end()) kept.push_back(i);
      in = kept;
    }
    const int at = place();
    order = in;
    const Dev* p = byId(pick);
    if (!p || (filter != ALL && p->f.kind != filter)) pick = order.empty() ? 0 : v[order[constrain(at, 0, (int)order.size() - 1)]].id;
    if (!touched && !order.empty()) {  // until the knob is used, the nearest one is marked: hold a thing close to see what it is
      uint8_t best = order[0];
      for (uint8_t i : order) if (v[i].rssi > v[best].rssi) best = i;
      p = byId(pick);
      if (!p || v[best].rssi > p->rssi + 6 || isnan(level(*p))) pick = v[best].id;
    }
    if (page() == DEVICE) tell();
  }
  int place() {
    for (size_t i = 0; i < order.size(); i++) if (big->dev[order[i]].id == pick) return i;
    return 0;
  }

  // ================================================================ pages
  void go(Page p) {
    if (depth < 7) depth++;
    stack[depth] = p;
    leds::off();
    scroll = 0;
    if (p == FILTER) for (filterSel = 0; filterSel < (int)present().size() - 1 && present()[filterSel] != filter;) filterSel++;
    if (p == TRACKERS) tagSel = 0;
    if (p == SEARCH) inputSel = 0;
    if (p == ANSWER) card = 0;
    if (p == FINDER) quick = slow = NAN;
  }
  void home(bool list) {  // back to the first page
    while (depth) up();
    if (demo) endDemo();
    stack[0] = list ? LIST : RADAR;
    touchedAt = 0;
    order.clear();
    rebuild(true);
  }
  void up() {
    if (page() == VALUE) link.watch = -1;
    if (page() == INSIDE || page() == LIVE) { link.stop(); want = 0; }
    if (!depth) { goHome(); return; }
    depth--;
    leds::off();
    if (demo && !depth) endDemo();
    if (page() <= LIST) open = 0;
  }
  void show(uint16_t id) {
    open = id;
    tab = 0;
    big->trace.clear();
    tell();
    go(DEVICE);
  }
  void visit(bool test) {
    link.stop();
    want = test ? 2 : 1;
    was = Link::IDLE;
    stateAt = millis();
    values.clear();
    valueAt.clear();
    seenRev = -1;
    valueSel = 0;
    if (test) { points = pathHead = rate = bestRate = 0; px = PAD_W / 2; py = 58; buttons = reports = rateFrom = rateAt = moveAt = keyAt = mediaAt = 0; turned = 0; keys = {}; lastKey = 0; }
    if (page() != INSIDE && page() != LIVE) { if (page() == ASK) depth--; go(test ? LIVE : INSIDE); }
  }
  Link::State state() const { return demo ? demoState : want ? Link::CONNECTING : link.state.load(); }

  void step(int& sel, int n, int turn) {
    const int from = sel;
    sel = constrain(sel + turn, 0, max(0, n - 1));
    if (sel != from) sfx::tick();
  }

  void enter() override {
    if (!big) big = (Big*)ps_calloc(1, sizeof(Big));
    head = tail = 0;
    depth = 0;
    pick = open = 0;
    touched = muted = false;
    filter = ALL;
    demo = 0;
    want = 0;
    builtAt = touchedAt = scanAt = 0;
    menuSel = 0;
    bt::share();
    ensureScan();
  }
  void exit() override {
    link.end();
    demo = 0;
    if (bt::on()) NimBLEDevice::getScan()->stop();
    bt::end();
    Big* b = big;
    big = nullptr;  // first, a last message may still come in
    free(b);
    for (auto* v : {&order, &tags, &inputs, &valueAt}) std::vector<uint8_t>().swap(*v);
    std::vector<Line>().swap(values);
    std::vector<std::pair<String, String>>().swap(facts);
    leds::off();
  }
  bool keepAwake() override { const Page p = page(); return p == FINDER || p == TRACKERS || p == SEARCH || p == LIVE || ((p == INSIDE || p == VALUE) && state() == Link::READY); }

  void loop(const Input& in) override {
    if (!big) { if (in.back) goHome(); return; }
    scanAt = scanAt ? scanAt : millis() - 1000;
    ensureScan();
    for (int k = 0; k < 24 && tail != head; k++) { hear(big->ring[tail % RING]); tail = tail + 1; }
    if (demo) perform();
    visits();
    rebuild();
    sample();
    lights();
    if (in.any()) touchedAt = millis();
    if (in.back) { up(); return; }
    Dev* d = dev();
    switch (page()) {
      case RADAR: case LIST: {
        const int n = order.size();
        if (in.turn && n) {
          int at = place();
          if (page() == RADAR) at = ((at + in.turn) % n + n) % n; else at = constrain(at + in.turn, 0, n - 1);
          if (big->dev[order[at]].id != pick) sfx::tick();
          pick = big->dev[order[at]].id;
          touched = true;
        }
        if (in.click && byId(pick)) show(pick);
        if (in.hold) go(MENU);
        break;
      }
      case MENU:
        step(menuSel, 5, in.turn);
        if (in.click) {
          if (menuSel == 0) { home(stack[0] == RADAR); break; }
          if (menuSel == 4) card = 0;
          static const Page to[] = {RADAR, FILTER, TRACKERS, SEARCH, ANSWER};
          go(to[menuSel]);
        }
        break;
      case FILTER: {
        const auto k = present();
        step(filterSel, k.size(), in.turn);
        if (in.click) { filter = k[min(filterSel, (int)k.size() - 1)]; touched = false; pick = 0; home(stack[0] == LIST); }
        break;
      }
      case DEVICE:
        if (!d) { up(); break; }
        step(tab, tabs(), in.turn);
        if (in.click) go(FINDER);
        if (in.hold) {
          if (d->f.tag.make) go(ADVICE);
          else if (d->conn) { askTest = d->f.hid; go(ASK); }
          else ui::toast("It only calls out, no visits", col::warn);
        }
        break;
      case FINDER:
        if (in.click) { muted = !muted; if (muted) sfx::stop(); }
        break;
      case TRACKERS:
        step(tagSel, tags.size(), in.turn);
        if (in.click && tagSel < (int)tags.size()) show(big->dev[tags[tagSel]].id);
        if (in.hold) go(ADVICE);
        break;
      case ADVICE: scroll = constrain(scroll + in.turn, 0, 40); break;  // draw() knows the real end
      case ASK:
        if (!d) { up(); break; }
        if (in.click) visit(askTest);
        if (in.hold && d->f.hid) askTest = !askTest;
        break;
      case INSIDE:
        if (state() == Link::FAILED) { if (in.click && d) visit(false); break; }
        step(valueSel, values.size(), in.turn);
        if (in.click && valueSel < (int)values.size()) { go(VALUE); watch(); }
        break;
      case VALUE: {
        const int from = valueSel;
        step(valueSel, values.size(), in.turn);
        if (from != valueSel) watch();
        break;
      }
      case SEARCH:
        step(inputSel, inputs.size(), in.turn);
        if (in.click && inputSel < (int)inputs.size()) { open = big->dev[inputs[inputSel]].id; askTest = true; go(ASK); }
        break;
      case LIVE:
        if (state() == Link::FAILED || state() == Link::GONE) { if (in.click && d) visit(true); break; }
        if (in.turn) speed = constrain(speed * powf(1.25f, in.turn), 0.02f, 1.0f);
        if (in.click) { points = 0; bestRate = 0; }
        break;
      case ANSWER:
        step(card, CARDS, in.turn);
        if (in.click) { if (card == CARDS - 1) { depth--; go(SEARCH); } else card++; }
        break;
    }
  }

  // ================================================================ strength
  void sample() {  // five times a second while one device is watched
    const Page p = page();
    if ((p != DEVICE && p != FINDER) || millis() - sampleAt < 200) return;
    sampleAt = millis();
    Dev* d = dev();
    if (!d) return;
    if (p == FINDER && millis() - d->last > 6000) if (Dev* e = again(*d)) { open = e->id; d = e; }
    dbm = level(*d, p == FINDER);
    big->trace.push(dbm);
    if (isnan(dbm)) { quick = slow = NAN; return; }
    quick = isnan(quick) ? dbm : quick + (dbm - quick) * 0.35f;
    slow = isnan(slow) ? dbm : slow + (dbm - slow) * 0.05f;
  }
  Dev* again(const Dev& d) {  // phones and earbuds take a new address now and then. Is this the same thing back again?
    for (Dev& e : big->dev) {
      if (!e.used || e.id == d.id || e.f.kind != d.f.kind || millis() - e.last > 3000 || (int32_t)(e.first - d.last) < -3000) continue;
      if (d.f.pods.ok ? e.f.pods.ok && e.f.pods.model == d.f.pods.model && e.f.pods.colour == d.f.pods.colour : d.f.name[0] && !strcmp(d.f.name, e.f.name)) return &e;
    }
    return nullptr;
  }
  int trend() const { return isnan(quick) ? 0 : quick > slow + 1.5f ? 1 : quick < slow - 1.5f ? -1 : 0; }

  void lights() {
    const Page p = page();
    if (p == FINDER && !muted && !isnan(dbm) && millis() - beepAt > (uint32_t)constrain(-dbm * 18 - 500, 90.0f, 1400.0f)) { beepAt = millis(); sfx::tone(700 + (dbm + 100) * 14, 25, 0.35f); }
    if (millis() - ledAt < 60) return;
    ledAt = millis();
    auto each = [](uint16_t c, float v) {  // v of 8 LEDs in colour c
      const int r = c >> 11 << 3, g = (c >> 5 & 63) << 2, b = (c & 31) << 3;
      for (int i = 0; i < LED_COUNT; i++) { const float a = constrain(v - i, 0.0f, 1.0f); leds::set(i, r * a, g * a, b * a); }
      leds::show();
    };
    if (p == RADAR || p == LIST) { const Dev* d = byId(pick); if (d) each(looks(d->f.kind).color, 8 * near01(level(*d))); else leds::off(); }
    if (p == DEVICE) { const Dev* d = dev(); if (d) each(looks(d->f.kind).color, 8 * near01(level(*d))); }
    if (p == FINDER) each(ui::heat(0.25f + 0.75f * near01(dbm)), 8 * near01(dbm));
    if (p == LIVE) {
      for (int i = 0; i < LED_COUNT; i++) { const bool on = i < 4 ? buttons & 1 : buttons & 2; leds::set(i, on ? 60 : 0, on ? 220 : 0, on ? 110 : 0); }
      if (keys.keys || keys.mods) leds::fill(20, 160, 150);
      leds::show();
    }
  }

  // ================================================================ what one device says
  int tabs() const { return 3 + max(1, ((int)facts.size() + 4) / 5); }  // overview, strength, facts, raw
  void tell() {
    facts.clear();
    const Dev* d = dev();
    if (!d) return;
    const Facts& f = d->f;
    auto add = [&](const char* k, const String& v) { facts.push_back({k, v}); };
    add("Name", f.name[0] ? String(f.name) : String("It gives none"));
    add("Kind", String(kindName(f.kind)) + (f.guess ? " (my guess)" : ""));
    if (f.look) if (const Named* l = look(f.look)) if (strcmp(l->name, kindName(f.kind))) add("It says", l->name);
    if (f.maker[0]) add("Maker", f.maker);
    if (f.pods.ok && !f.pods.single) add("Battery", "L " + pct(f.pods.left) + ", R " + pct(f.pods.right) + ", case " + pct(f.pods.box));
    else if (ble::battery(f) >= 0) add("Battery", pct(ble::battery(f)));
    if (const char* s = ble::appleDoing(f.appleDoing)) add("Right now", s);
    if (f.pairing) add("Right now", "Waits to be paired");
    if (f.tuya) add("Smart Life", f.tuya & 4 ? "Set up, but offline now" : f.tuya & 2 ? "Set up in the app" : "Not set up yet");
    if (f.climate.ok && f.climate.co2 >= 0) add("CO2", String(f.climate.co2) + " ppm");
    if (f.climate.ok && f.climate.pm >= 0) add("Fine dust", String(f.climate.pm) + " ug/m3");
    if (f.beacon) add(f.beacon == 3 ? "Link" : "Number", f.says[0] ? String(f.says) : String("Not said"));
    if (f.mv) add("Battery", String(f.mv / 1000.0f, 2) + " V");
    add("Roughly", away(f, d->rssi));
    for (int i = 0; i < f.svcs; i++) { const Named* s = service(f.svc[i]); char b[16]; snprintf(b, sizeof b, "Number %04X", f.svc[i]); add(i ? "" : "Offers", s ? String(s->name) : String(b)); }
    add("Visits", d->conn ? "Accepts them" : "Only calls out");
    if (f.tx != 127) add("Sends with", String(f.tx) + " dBm");
    char b[20];
    snprintf(b, sizeof b, "%02X:%02X:%02X:%02X:%02X:%02X", d->addr[5], d->addr[4], d->addr[3], d->addr[2], d->addr[1], d->addr[0]);
    add("Address", b);
    add("Address is", !d->type ? "always the same" : f.tag.airtag ? "new about once a day" : d->addr[5] >> 6 == 3 ? "new when it restarts" : "changed often, for privacy");
    add("Heard", String(d->heard) + " times in " + upTo(millis() - d->first));
    add("Short id", idText(d->id) + ", for commands");
  }
  static String pct(int v) { return v < 0 ? String("--") : String(v) + "%"; }
  static String idText(uint16_t id) { char b[6]; snprintf(b, sizeof b, "%04x", id); return b; }
  static String pace(const Dev& d) {
    if (d.heard < 3 || d.gap <= 0) return "Just heard";
    if (d.gap < 700) return "Calls " + String((int)lroundf(1000 / d.gap)) + " x a second";
    return "Calls every " + String(d.gap / 1000, d.gap < 9500 ? 1 : 0) + " s";
  }
  static String note(const Dev& d) {  // the short value in lists
    if (d.f.tag.make) return d.f.tag.away == 1 ? "alone" : "";
    if (d.f.climate.ok && !isnan(d.f.climate.c)) return String(settings.units.temperature(d.f.climate.c), 0) + (settings.units.celsius() ? " C" : " F");
    const int b = ble::battery(d.f);
    return b >= 0 ? String(b) + "%" : String();
  }

  // ================================================================ a visit
  void visits() {
    link.kick();
    if (want && !link.busy() && !demo) {
      Dev* d = dev();
      if (d) NimBLEDevice::getScan()->stop();
      const bool on = d && link.start(d->addr, d->type, want == 2);
      want = 0;
      if (!on) { ui::toast(d ? "Not enough memory" : "It is gone", col::bad); up(); return; }
    }
    const Link::State s = state();
    if (s != was && (page() == INSIDE || page() == LIVE || page() == VALUE)) {
      was = s;
      stateAt = millis();
      if (s == Link::READY) sfx::ok();
      if (s == Link::FAILED) sfx::err();
      if (s == Link::GONE && page() != LIVE) ui::toast("It hung up. What it said stays here", col::warn, 3000);
      if (!demo && (s == Link::READY || s == Link::FAILED || s == Link::GONE)) {
        JsonDocument o;
        o["event"] = "ble";
        o[page() == LIVE ? "test" : "look"] = s == Link::READY ? "ready" : s == Link::GONE ? "ended" : "failed";
        if (s == Link::FAILED) o["why"] = reason() + " (" + String(link.why.load()) + ")";
        if (s == Link::READY && page() != LIVE) o["values"] = link.count.load();
        cmd::event(o);
      }
    }
    if (page() == INSIDE || page() == VALUE) readValues();
    if (page() == LIVE) readTest();
  }
  String reason() const {
    const int w = demo ? 13 : link.why.load();
    if (w == -2) return "Paired, but it sends nothing that I understand.";
    if (w >= 0x400 && w < 0x600) return "It did not want to pair. Is it in pairing mode?";
    if (w == 0x213 || w == 0x205 || w == 0x206) return "It said no and hung up.";
    if (w == 13 || w == 0x208 || w == 0x23E) return "No answer. It may be busy with its own phone or PC, or too far away.";
    return "That did not work. Go closer and try again.";
  }
  int rowCount() const { return demo ? FAKE_ROWS : link.count.load(); }
  bool row(int i, Row& r) {
    if (!demo) return link.row(i, r);
    if (i < 0 || i >= FAKE_ROWS) return false;
    r = big->fake[i];
    return true;
  }
  static int rank(const Row& r) {  // what people want to see comes first
    switch (r.id) {
      case 0x2A00: return 0;
      case 0x2A19: case 0x2A37: return 1;
      case 0x2A29: return 2;
      case 0x2A24: return 3;
      case 0x2A05: case 0x2A04: case 0x2AA6: case 0x2B29: case 0x2B2A: case 0x2B3A: return 9;
    }
    const bool known = valueName(r.id);
    return known && !r.rc ? 4 : !r.rc ? 5 : known ? 6 : r.push ? 7 : 8;
  }
  void readValues() {
    if (seenRev == link.rev && !demo) return;
    if (millis() - valuesAt < 250) return;
    valuesAt = millis();
    seenRev = link.rev;
    std::vector<std::pair<int, uint8_t>> at;
    Row r;
    for (int i = 0; i < rowCount(); i++) if (row(i, r)) at.push_back({rank(r), (uint8_t)i});
    std::stable_sort(at.begin(), at.end(), [](const std::pair<int, uint8_t>& a, const std::pair<int, uint8_t>& b) { return a.first < b.first; });
    const uint8_t keep = valueSel < (int)valueAt.size() ? valueAt[valueSel] : 0;
    values.clear();
    valueAt.clear();
    int own = 0;
    for (auto& a : at) {
      if (!row(a.second, r)) continue;
      const char* n = valueName(r.id);
      if (!n && !r.id) own++;
      Line l{Icon::Code, col::dim, n ? String(n) : r.id ? "Value " + String(r.id, HEX) : "Private value " + String(own), said(r)};
      if (r.id == 0x2A19) l.icon = Icon::Battery, l.color = col::good;
      else if (r.id == 0x2A37) l.icon = Icon::Heart, l.color = looks(HEART).color;
      else if (r.id == 0x2A2B) l.icon = Icon::Clock, l.color = looks(PHONE).color;
      else if (r.id == 0x2A6E || r.id == 0x2A6F || r.id == 0x2A6D || r.id == 0x2A1C) l.icon = Icon::Sensor, l.color = looks(SENSOR).color;
      else if (textValue(r.id) || r.id == 0x2A01) l.icon = Icon::Tag, l.color = ACCENT;
      if (locked(r)) l.icon = Icon::Key, l.color = col::warn;
      values.push_back(l);
      if (valueSel == (int)valueAt.size() || a.second == keep) if (a.second == keep) valueSel = valueAt.size();
      valueAt.push_back(a.second);
    }
    if (page() == VALUE && valueSel < (int)valueAt.size() && row(valueAt[valueSel], r) && r.at != valueSeen && !r.rc) {
      valueSeen = r.at;
      const float v = valueNumber(r.id, r.v, r.n);
      if (!isnan(v)) big->value.push(v);
    }
  }
  static bool locked(const Row& r) { return r.rc == 0x105 || r.rc == 0x108 || r.rc == 0x10F; }
  static float displayed(uint16_t id, float v) {
    if (id == 0x2A6E || id == 0x2A1C) return settings.units.temperature(v, true);
    if (id == 0x2A6D) return settings.units.air(v, true);
    return v;
  }
  static const char* displayUnit(uint16_t id) {
    if (id == 0x2A6E || id == 0x2A1C) return settings.units.celsius(true) ? "C" : "F";
    if (id == 0x2A6D) return settings.units.bar(true) ? "hPa" : "inHg";
    return valueUnit(id);
  }
  static bool readingText(const Row& r, char* b, size_t size) {
    if (r.id == 0x2A6E || r.id == 0x2A1C || r.id == 0x2A6D) {
      float v = valueNumber(r.id, r.v, r.n);
      if (!isnan(v)) {
        snprintf(b, size, "%.1f %s", displayed(r.id, v), displayUnit(r.id));
        return true;
      }
    }
    return valueText(r.id, r.v, r.n, b, size);
  }
  static String said(const Row& r) {
    if (locked(r)) return "only when paired";
    if (r.rc > 0) return "not given";
    if (r.rc < 0) return r.push ? "sent on change" : "takes orders";
    char b[72];
    readingText(r, b, sizeof b);
    return b;
  }
  void watch() {
    big->value.clear();
    valueSeen = 0;
    if (valueSel < (int)valueAt.size()) link.watch = valueAt[valueSel];
  }

  // ================================================================ the mouse tester
  void addPoint(bool down) {
    Point& p = big->path[pathHead];
    p = {(int16_t)px, (int16_t)py, millis(), down};
    pathHead = (pathHead + 1) % PATH;
    if (points < PATH) points++;
  }
  void readTest() {
    if (state() != Link::READY) return;
    if (!demo) {
      const int32_t dx = link.dx.exchange(0), dy = link.dy.exchange(0);
      turned += link.wheel.exchange(0);
      link.pan = 0;
      moved(dx, dy);
      const uint32_t b = link.buttons, click = link.pressed.exchange(0);
      if (click & ~buttons) { moveAt = millis(); addPoint(true); sfx::tick(); }
      buttons = b;
      reports = link.reports;
      if (const int m = link.media.exchange(0)) { lastMedia = m; mediaAt = millis(); }
      const Link::Now n = link.now();
      if (n.keys || n.mods) keyAt = millis();
      if (n.keys) lastKey = n.key[n.keys - 1];
      if (const uint8_t t = link.tapped.exchange(0)) if (!n.keys) { lastKey = t; keyAt = millis(); }  // a tap too quick for the screen
      keys = n;
      if (millis() - keyAt > 400) lastKey = 0;  // shown only while pressed and a blink longer
    }
    if (millis() - rateAt >= 500) {
      rate = (reports - rateFrom) * 1000 / max<uint32_t>(1, millis() - rateAt);
      if (rateAt && rateFrom) bestRate = max(bestRate, rate);
      rateFrom = reports;
      rateAt = millis();
    }
  }
  void moved(int32_t dx, int32_t dy) {
    if (!dx && !dy) return;
    moveAt = millis();
    px = constrain(px + dx * speed, 2.0f, PAD_W - 4.0f);
    py = constrain(py + dy * speed, 2.0f, 114.0f);
    addPoint(buttons);
  }
  bool showKeys() const { return demo ? demo == 25 : link.hasKeys && (!link.hasMouse || keyAt > moveAt || mediaAt > moveAt); }

  // ================================================================ drawing
  void draw(TFT_eSprite& g) override {
    if (!big) { ui::header(g, title, color); ui::message(g, "Not enough memory", "Restart T-Kit and try again.", col::bad); ui::footer(g, "", "", "Home"); return; }
    switch (page()) {
      case RADAR: drawRadar(g); break;
      case LIST: drawList(g); break;
      case MENU: drawMenu(g); break;
      case FILTER: drawFilter(g); break;
      case DEVICE: drawDevice(g); break;
      case FINDER: drawFinder(g); break;
      case TRACKERS: drawTrackers(g); break;
      case ADVICE: drawAdvice(g); break;
      case ASK: drawAsk(g); break;
      case INSIDE: drawInside(g); break;
      case VALUE: drawValue(g); break;
      case SEARCH: drawSearch(g); break;
      case LIVE: drawLive(g); break;
      case ANSWER:
        ui::header(g, "What can be read", color);
        answerCard(g, card);
        ui::footer(g, String(card + 1) + " of " + String(CARDS), card == CARDS - 1 ? "Try it" : "Next");
        break;
    }
  }
  String heading() const { return filter == ALL ? String("Bluetooth nearby") : "Only: " + String(kindName((Kind)filter)); }
  void nobody(TFT_eSprite& g, int x, int w) {
    const int cx = x + w / 2;
    ui::text(g, "Listening", cx, 58, color, 2, ui::C);
    ui::text(g, filter == ALL ? "Things show up as" : "Nothing of this kind", cx, 82, col::dim, 1, ui::C);
    ui::text(g, filter == ALL ? "soon as they speak" : "yet. Hold for more", cx, 99, col::dim, 1, ui::C);
  }

  void drawRadar(TFT_eSprite& g) {
    ui::header(g, heading(), color);
    std::vector<ui::Blip> b;
    b.reserve(order.size());
    for (uint8_t i : order) {
      Dev& d = big->dev[i];
      if (!d.shown) d.shown = near01(d.rssi);
      ui::ease(d.shown, near01(d.rssi), 300);
      b.push_back({d.id, d.shown, looks(d.f.kind).color, d.id == pick, fresh(d)});
    }
    ui::radar(g, 76, 88, 60, b, color);
    const Dev* d = byId(pick);
    if (!d) { nobody(g, 150, 166); ui::footer(g, "", "", "Home", "More"); return; }
    const Look k = looks(d->f.kind);
    const float v = level(*d);
    badge(g, 170, 48, 17, k);
    ui::text(g, ui::fit(g, kindName(d->f.kind), 118), 196, 31, k.color);
    ui::text(g, ui::fit(g, d->f.maker[0] ? String(d->f.maker) : d->f.guess ? String("my guess") : pace(*d), 118), 196, 48, col::dim);
    ui::text(g, ui::fit(g, name(*d), 164, 2), 152, 70, col::text, 2);
    ui::bars(g, 152, 92, v, nearColor(v));
    const int w = ui::text(g, nearWord(v), 188, 93, nearColor(v));
    const String n = note(*d), ft = feet(d->f, v);
    const int left = 314 - (n.length() ? ui::text(g, n, 314, 93, col::text, 1, ui::R) + 8 : 0);
    if (ft[0] != 'r' && !isnan(v) && 196 + w + ui::textW(g, ft) <= left) ui::text(g, ft, 196 + w, 93, col::text);  // "right here" is said already
    ui::text(g, ui::fit(g, nearText(v), 164), 152, 111, col::dim);
    ui::text(g, String(place() + 1) + " of " + String(order.size()), 152, 131, col::dim);
    if (!tags.empty() && filter == ALL) {
      ui::text(g, String(tags.size()), 314, 131, looks(TAG).color, 1, ui::R);
      ui::icon(g, Icon::Tag, 314 - ui::textW(g, String(tags.size())) - 12, 139, 14, looks(TAG).color, col::bg);
    }
    ui::footer(g, "Walk", "Open", "Home", "More");
  }

  Line lineOf(const Dev& d) {
    const Look k = looks(d.f.kind);
    Line l{k.icon, k.color, name(d), note(d), level(d)};
    if (isnan(l.dbm)) l.dbm = -120;  // empty bars
    return l;
  }
  void drawList(TFT_eSprite& g) {
    ui::header(g, heading(), color);
    if (order.empty()) { nobody(g, 0, SCREEN_W); ui::footer(g, "", "", "Home", "More"); return; }
    lines(g, 6, 28, 308, 122, order.size(), place(), top[0], [&](int i) { return lineOf(big->dev[order[i]]); });
    ui::footer(g, String(place() + 1) + " of " + String(order.size()), "Open", "Home", "More");
  }

  void drawMenu(TFT_eSprite& g) {
    ui::header(g, "Bluetooth", color);
    int away = 0;
    for (uint8_t i : tags) away += big->dev[i].f.tag.away == 1;
    const Line l[] = {
        {stack[0] == RADAR ? Icon::Chart : Icon::Radio, color, stack[0] == RADAR ? "Show as a list" : "Show as radar", String(total) + " heard"},
        {Icon::Star, looks(LIGHT).color, "Show one kind only", filter == ALL ? "all" : kindName((Kind)filter)},
        {Icon::Tag, looks(TAG).color, "Trackers around me", tags.empty() ? String("none") : String(tags.size())},
        {Icon::Mouse, looks(MOUSE).color, "Mouse and keyboard tester", ""},
        {Icon::Chat, looks(PHONE).color, "What can be read?", ""}};
    lines(g, 6, 28, 308, 122, 5, menuSel, top[1], [&](int i) { return l[i]; });
    ui::footer(g, "Choose", "Open");
  }

  std::vector<uint8_t> present() const {  // the kinds that are around, the most common first
    std::vector<uint8_t> v{ALL};
    for (uint8_t k = 0; k < KINDS; k++) if (counts[k] || k == filter) v.push_back(k);
    std::stable_sort(v.begin() + 1, v.end(), [this](uint8_t a, uint8_t b) { return counts[a] > counts[b]; });
    return v;
  }
  void drawFilter(TFT_eSprite& g) {
    ui::header(g, "Show one kind only", color);
    const auto k = present();
    filterSel = constrain(filterSel, 0, (int)k.size() - 1);
    std::vector<ui::Slice> s;
    for (size_t i = 1; i < k.size(); i++) s.push_back({"", (float)counts[k[i]], looks((Kind)k[i]).color});
    ui::donut(g, 66, 88, 50, 13, s, filterSel - 1);
    const int n = filterSel ? counts[k[filterSel]] : total;
    ui::text(g, String(n), 66, 72, col::text, 3, ui::C);
    ui::text(g, filterSel ? "of " + String(total) : String("heard"), 66, 96, col::dim, 1, ui::C);
    lines(g, 134, 28, 180, 122, k.size(), filterSel, top[2], [&](int i) {
      if (!i) return Line{Icon::Ble, color, "Everything", String(total)};
      const Look o = looks((Kind)k[i]);
      return Line{o.icon, o.color, kindName((Kind)k[i]), String(counts[k[i]])};
    });
    ui::footer(g, "Choose", "Show");
  }

  void strip(TFT_eSprite& g, const Dev& d, int y) {  // how strong, in words
    const float v = level(d);
    g.fillRoundRect(6, y, 308, 23, 5, col::panel);
    ui::bars(g, 14, y + 3, v, nearColor(v));
    const int w = ui::text(g, nearWord(v), 50, y + 4, nearColor(v));
    const String ft = feet(d.f, v);
    const int tw = ui::text(g, ui::fit(g, nearText(v), 246 - w), 306, y + 4, col::dim, 1, ui::R);
    if (ft[0] != 'r' && !isnan(v) && 58 + w + ui::textW(g, ft) + 8 <= 306 - tw) ui::text(g, ft, 58 + w, y + 4, col::text);
  }
  void drawDevice(TFT_eSprite& g) {
    const Dev* d = dev();
    if (!d) return;
    const Look k = looks(d->f.kind);
    const int n = tabs();
    tab = min(tab, n - 1);
    ui::header(g, name(*d), k.color);
    if (tab == 0) { overview(g, *d); strip(g, *d, 119); }
    else if (tab == 1) strength(g, *d);
    else if (tab == n - 1) rawPage(g, *d);
    else {
      for (int i = 0; i < 5; i++) {
        const size_t at = (tab - 2) * 5 + i;
        if (at >= facts.size()) break;
        const int y = 29 + i * 23;
        if (i % 2 == 0) g.fillRoundRect(6, y - 1, 308, 22, 4, ui::blend(col::bg, col::panel, 150));
        ui::text(g, facts[at].first, 14, y + 2, col::dim);
        ui::text(g, ui::fit(g, facts[at].second, 196), 112, y + 2);
      }
    }
    dots(g, n, tab, k.color);
    ui::footer(g, "More", "Find it", "Back", d->f.tag.make ? "What to do" : !d->conn ? "" : d->f.hid ? "Test it" : "Look inside");
  }

  void overview(TFT_eSprite& g, const Dev& d) {
    const Facts& f = d.f;
    const Look k = looks(f.kind);
    if ((f.pods.ok && !f.pods.single) || (!f.pods.ok && (f.buds[0] != NONE || f.buds[1] != NONE))) { earbuds(g, f); return; }
    if (f.climate.ok) {
      const bool warm = !isnan(f.climate.c), damp = !isnan(f.climate.rh);
      if (warm) {
        const Units& u = settings.units;
        String label = u.celsius() ? "C" : "F";
        if (u.choice[Units::Temperature] == Units::App) label += "  " + String(f.climate.c, 1) + " C";
        ui::stat(g, 6, 30, 150, 58, "TEMPERATURE", String(u.temperature(f.climate.c), 1), label, col::text);
      }
      if (damp) {
        ui::stat(g, 162, 30, 152, 58, "HUMIDITY", String(f.climate.rh, 0), "%", col::text);
        ui::bar(g, 224, 66, 82, 7, f.climate.rh / 100, rgb(56, 189, 248));
      }
      int x = 10;
      if (f.climate.battery >= 0) { cell(g, x, 96, f.climate.battery); x += 90; }
      if (f.climate.co2 >= 0) x += ui::text(g, "CO2 " + String(f.climate.co2) + " ppm", x, 96, f.climate.co2 > 1200 ? col::warn : col::good) + 18;
      if (f.climate.pm >= 0) x += ui::text(g, "Dust " + String(f.climate.pm), x, 96, col::dim) + 18;
      if (f.maker[0]) ui::text(g, ui::fit(g, "by " + String(f.maker), 306 - x), 306, 96, col::dim, 1, ui::R);
      return;
    }
    badge(g, 50, 72, 32, k, ble::battery(f));
    int y = 32;
    auto put = [&](const String& s, uint16_t c = col::dim) { if (y < 104) { ui::text(g, ui::fit(g, s, 206), 104, y, c); y += 17; } };
    ui::text(g, kindName(f.kind), 104, y, k.color, 2);
    y += 21;
    if (f.tag.make) {
      static const char* const cells[] = {"Battery almost empty", "Battery low", "Battery all right", "Battery full"};
      put(f.tag.away == 1 ? "Away from its owner" : f.tag.away == 0 ? "Its owner is near" : "Does not say whose it is", f.tag.away == 1 ? col::warn : col::good);
      put("Around you for " + upTo(millis() - d.first), col::text);
      if (f.tag.battery >= 0) put(cells[f.tag.battery & 3], f.tag.battery < 2 ? col::warn : col::dim);
      return;
    }
    if (f.maker[0]) put("by " + String(f.maker), col::text);
    else if (f.guess) put("That is my guess");
    if (f.pairing) put("Waits to be paired", col::warn);
    if (f.tuya) put(f.tuya & 4 ? "Smart Life, but offline now" : f.tuya & 2 ? "Smart Life, set up" : "Smart Life, not set up yet", f.tuya & 4 ? col::warn : col::text);
    if (f.pods.ok) put(f.pods.leftEar ? "On a head right now" : "Not worn right now", f.pods.leftEar ? col::good : col::dim);
    if (ble::battery(f) >= 0) { cell(g, 104, y, ble::battery(f), f.pods.ok && f.pods.leftCharge); y += 17; }
    if (const char* s = ble::appleDoing(f.appleDoing)) put(s, col::text);
    if (f.beacon) put(f.says, col::text);
    if (!isnan(metres(f, d.rssi))) put("It looks " + away(f, d.rssi));
    if (f.hid && d.conn) put("Can be tested live");
    for (int i = 0; i < f.svcs; i++) if (f.svc[i] != 0x1812) if (const Named* s = service(f.svc[i])) if (strcmp(s->name, f.maker)) { put("Offers: " + String(s->name)); break; }
    put(pace(d));
    if (!d.conn) put("Only calls out, no visits");
  }

  void earbuds(TFT_eSprite& g, const Facts& f) {
    struct Part { int x, y, level; bool charge, ear, box, there; };
    const Pods& p = f.pods;
    const bool apple = p.ok;
    const Part l{58, 44, apple ? p.left : f.buds[0], apple ? p.leftCharge : (f.budsCharge & 1) != 0, apple && p.leftEar, apple ? p.leftCase : (f.budsCharge & 1) != 0, (apple ? p.left : f.buds[0]) >= 0};
    const Part r{262, 44, apple ? p.right : f.buds[1], apple ? p.rightCharge : (f.budsCharge & 2) != 0, apple && p.rightEar, apple ? p.rightCase : (f.budsCharge & 2) != 0, (apple ? p.right : f.buds[1]) >= 0};
    const int box = apple ? p.box : f.buds[2];
    bud(g, l.x, l.y, false, l.there, l.ear);
    bud(g, r.x, r.y, true, r.there, r.ear);
    budCase(g, 160, 58, box >= 0, apple && p.lidKnown && p.lidOpen && (p.leftCase || p.rightCase), box);
    centred(g, l.x, 84, l.level, l.charge);
    centred(g, r.x, 84, r.level, r.charge);
    centred(g, 160, 84, box, apple ? p.boxCharge : (f.budsCharge & 4) != 0);
    auto where = [&](const Part& b) { return !b.there ? "not heard" : b.ear ? "in an ear" : b.box ? "in the case" : apple ? "taken out" : "left out"; };
    ui::text(g, !l.there ? "not heard" : apple || l.box ? where(l) : "left", l.x, 100, l.ear ? col::good : col::dim, 1, ui::C);
    ui::text(g, !r.there ? "not heard" : apple || r.box ? where(r) : "right", r.x, 100, r.ear ? col::good : col::dim, 1, ui::C);
    const char* s = !apple ? (box >= 0 ? "case" : "case not heard") : p.doing == 5 ? "playing music" : p.doing == 6 ? "in a call" : p.doing == 7 ? "ringing" : box < 0 ? "case not heard" : p.lidKnown && p.lidOpen ? "case is open" : "case";
    ui::text(g, s, 160, 100, apple && p.doing >= 5 && p.doing <= 7 ? ACCENT : col::dim, 1, ui::C);
  }

  void strength(TFT_eSprite& g, const Dev& d) {
    constexpr int X = 80, Y = 30, W = 234, H = 84, LO = -104, HI = -34;
    static const int edge[] = {HI, -48, -62, -76, -90, LO};
    static const char* const word[] = {"Right here", "Close", "Near", "Far", "Very far"};
    const float v = level(d);
    big->trace.draw(g, X, Y, W, H, LO, HI, looks(d.f.kind).color);
    for (int i = 0; i < 5; i++) {  // the zones beside the line
      const int a = Y + (HI - edge[i]) * H / (HI - LO), b = Y + (HI - edge[i + 1]) * H / (HI - LO);
      const bool on = !isnan(v) && v <= edge[i] && (v > edge[i + 1] || i == 4);
      const uint16_t c = nearColor((edge[i] + edge[i + 1]) / 2.0f);
      g.fillRect(X - 5, a + 1, 3, b - a - 1, on ? c : ui::blend(col::bg, c, 90));
      ui::text(g, word[i], X - 9, (a + b) / 2 - (on ? 8 : 4), on ? c : col::dim, on ? 1 : 0, ui::R);
    }
    const uint16_t c = nearColor(v);
    ui::text(g, isnan(v) ? String("--") : String((int)v), 8, 118, c, 3);
    ui::text(g, "dBm", 62, 124, col::dim);
    ui::text(g, pace(d), 312, 117, col::dim, 1, ui::R);
    ui::text(g, "best " + String((int)d.best) + ", last 30 s shown", 312, 133, col::dim, 0, ui::R);
  }

  void rawPage(TFT_eSprite& g, const Dev& d) {
    static const uint16_t paint[] = {rgb(96, 165, 250), rgb(251, 191, 36), rgb(74, 222, 128), rgb(244, 114, 182), rgb(251, 146, 60), rgb(45, 212, 191), rgb(192, 132, 252), rgb(248, 90, 90)};
    uint16_t c[62];
    for (auto& e : c) e = col::dim;
    Ad a;
    int n = 0;
    int parts = 0;
    for (size_t pos = 0; nextAd(d.raw, d.n, pos, a);) parts++;
    const int lines = (min<int>(d.n, 62) + 19) / 20, y0 = 32 + lines * 12, rows = min(5, (146 - y0) / 17);
    const int wide = parts > rows ? 156 : 304;  // two columns only when one is not enough
    for (size_t pos = 0; nextAd(d.raw, d.n, pos, a); n++) {
      const uint16_t p = paint[n % 8];
      for (size_t i = a.at; i < pos && i < sizeof c / sizeof c[0]; i++) c[i] = p;
      if (n >= rows * 2) continue;
      const int x = 8 + n / rows * 156, y = y0 + n % rows * 17;
      char s[40];
      explain(a, s, sizeof s);
      g.fillRoundRect(x, y + 4, 8, 8, 2, p);
      const int w = ui::text(g, adName(a.type), x + 13, y, p);
      ui::text(g, ui::fit(g, s, wide - 26 - w), x + 19 + w, y, col::text);
    }
    for (int i = 0; i < d.n && i < 62; i++) {
      char b[4];
      snprintf(b, sizeof b, "%02X", d.raw[i]);
      ui::text(g, b, 10 + i % 20 * 15, 29 + i / 20 * 12, c[i], 0);
    }
    if (!d.n) ui::message(g, "It says nothing at all", "Only that it is here.", col::dim);
  }

  void drawFinder(TFT_eSprite& g) {
    const Dev* d = dev();
    if (!d) return;
    ui::header(g, "Find it", looks(d->f.kind).color);
    ui::signal(g, name(*d), "", dbm, big->trace, ui::heat(0.3f + 0.7f * near01(dbm)));
    if (!isnan(quick)) {  // feet say more than the word there
      g.fillRect(SCREEN_W - 110, 53, 102, 17, col::bg);
      ui::text(g, away(d->f, quick), SCREEN_W - 10, 53, nearColor(quick), 1, ui::R);
    }
    const int t = trend();
    const bool lost = isnan(dbm), here = !lost && dbm > -48;
    const uint16_t c = lost ? col::dim : here || t > 0 ? rgb(255, 120, 60) : t < 0 ? rgb(96, 165, 250) : col::warn;
    if (lost) ui::spinner(g, 18, 60, 7, col::dim); else ui::icon(g, Icon::Flame, 18, 60, 16, c, col::bg);
    ui::text(g, lost ? "Quiet for " + upTo(millis() - d->last) + ", keep walking" : String(here ? "It must be right here" : t > 0 ? "Getting warmer" : t < 0 ? "Getting colder" : "Walk around slowly"), 32, 52, c);
    ui::footer(g, "", muted ? "Sound on" : "Sound off");
  }

  void drawTrackers(TFT_eSprite& g) {
    ui::header(g, "Trackers around me", looks(TAG).color);
    if (tags.empty()) {
      ripple(g, 58, 86, 14, 46, looks(TAG).color);
      badge(g, 58, 86, 14, looks(TAG));
      ui::text(g, "No tags heard", 122, 40, col::good, 2);
      ui::paragraph(g, "Listens for AirTag, SmartTag, Tile, Google and others. They speak seldom, so give it a few minutes.", 122, 64, 192, 5, col::dim);
      ui::footer(g, "", "", "Back", "What to do");
      return;
    }
    tagSel = min(tagSel, (int)tags.size() - 1);
    int stays = 0;
    for (uint8_t i : tags) stays += follows(big->dev[i]);
    ui::text(g, stays ? (stays == 1 ? String("One has stayed near you for a while") : String(stays) + " have stayed near you for a while") : "Most tags just belong to someone nearby", 10, 29, stays ? col::warn : col::dim);
    lines(g, 6, 50, 308, 99, tags.size(), tagSel, top[3], [&](int i) {
      const Dev& d = big->dev[tags[i]];
      const uint32_t quiet = millis() - d.last;
      Line l{Icon::Tag, follows(d) ? col::warn : looks(TAG).color, name(d), quiet > 60000 ? "gone " + upTo(quiet) : d.f.tag.away == 0 ? String("with owner") : upTo(millis() - d.first), level(d), follows(d) ? col::warn : col::dim};
      if (isnan(l.dbm)) l.dbm = -120;
      return l;
    });
    ui::footer(g, "Choose", "Look", "Back", "What to do");
  }
  static bool follows(const Dev& d) { return d.f.tag.away != 0 && d.last - d.first > 600000 && millis() - d.last < 60000; }

  void drawAdvice(TFT_eSprite& g) {
    static const char text[] =
        "Tags help people find keys and bags. Most of the ones you see belong to a neighbor or to someone next to you.\n"
        "1. Go somewhere else and look here again. A neighbor's tag stays behind. Only one that comes along with you is worth a search.\n"
        "2. Open it, press Find it and look in pockets, bags and coats, and in the car under seats and in the wheel arches.\n"
        "3. Hold an AirTag to the back of a phone. A web page shows its number and how to switch it off.\n"
        "4. If you feel unsafe, go to a public place and call someone you trust or the police. Keep the tag, it can show who owns it.";
    ui::header(g, "Found a tracker?", looks(TAG).color);
    int n = ui::paragraph(g, text, 10, 30, 296, 7, col::text, scroll);
    if (scroll > max(0, n - 7)) scroll = max(0, n - 7);
    if (n > 7) {
      const int h = 119, th = h * 7 / n;
      g.fillRoundRect(313, 30, 3, h, 1, col::panel);
      g.fillRoundRect(313, 30 + (h - th) * scroll / (n - 7), 3, th, 1, looks(TAG).color);
    }
    ui::footer(g, "Read on", "");
  }

  void drawAsk(TFT_eSprite& g) {
    const Dev* d = dev();
    if (!d) return;
    const Look k = looks(d->f.kind);
    ui::header(g, askTest ? "Test it live?" : "Look inside?", k.color);
    tkit(g, 60, 52);
    hop(g, 94, 226, 52, k.color, false);
    badge(g, 254, 52, 19, k);
    ui::text(g, ui::fit(g, name(*d), 300, 2), 160, 76, col::text, 2, ui::C);
    ui::paragraph(g, askTest ? "Pairs with T-Kit and shows what it sends. It may have to be paired with your PC again later: use a free channel if it has some."
                             : "T-Kit connects for a moment, as a phone would, and reads what is offered. It changes nothing. Only for things of your own.", 10, 98, 302, 3, col::dim);
    ui::footer(g, "", askTest ? "Pair and test" : "Connect", "Back", d->f.hid ? (askTest ? "Only look" : "Test it live") : "");
  }

  bool waiting(TFT_eSprite& g) {  // the pictures before a visit is ready. false = it is
    const Link::State s = state();
    if (s == Link::READY || (s == Link::GONE && page() == INSIDE)) return false;
    const Dev* d = dev();
    const Look k = looks(d ? d->f.kind : OTHER);
    const bool bad = s == Link::FAILED || s == Link::GONE;
    tkit(g, 66, 56);
    if (!bad) hop(g, 100, 220, 56, k.color, false); else cross(g, 160, 56, 9);
    badge(g, 250, 56, 21, k);
    const String who = d ? name(*d) : String("Gone");
    const char* what = s == Link::GONE ? "It hung up" : bad ? "No luck" : s == Link::PAIRING ? "Pairing" : s == Link::READING ? "Reading" : "Connecting";
    ui::text(g, what, 160, 84, bad ? col::bad : k.color, 2, ui::C);
    if (s == Link::FAILED) ui::paragraph(g, reason(), 20, 108, 284, 2, col::dim);
    else if (s == Link::READING && page() == INSIDE) ui::text(g, String(rowCount()) + " values so far", 160, 108, col::dim, 1, ui::C);
    else ui::text(g, ui::fit(g, s == Link::GONE ? "The connection to it ended." : s == Link::PAIRING && millis() - stateAt > 5000 ? String("Some want a code typed, those cannot be tested") : who, 300), 160, 108, col::dim, 1, ui::C);
    if (!bad) ui::text(g, upTo(millis() - stateAt), 160, 126, col::dim, 1, ui::C);
    ui::footer(g, "", bad ? "Try again" : "", bad ? "Back" : "Stop");
    return true;
  }
  void drawInside(TFT_eSprite& g) {
    const Dev* d = dev();
    ui::header(g, d ? name(*d) : String("Look inside"), d ? looks(d->f.kind).color : color);
    if (waiting(g)) return;
    if (values.empty()) { ui::spinner(g, 160, 80, 14, color); ui::footer(g, "", ""); return; }
    lines(g, 6, 28, 308, 122, values.size(), valueSel, top[4], [&](int i) { return values[i]; });
    ui::footer(g, String(valueSel + 1) + " of " + String(values.size()), "Look closer", "Leave");
  }
  // Values come about once a second: wide steps at first, closer together as there are more.
  static void valueLine(TFT_eSprite& g, const ui::Trace& t, float lo, float hi, uint16_t c) {
    g.fillRoundRect(8, 82, 304, 50, 4, col::panel);
    for (int k = 1; k < 4; k++) g.drawFastHLine(10, 82 + 50 * k / 4, 300, ui::blend(col::panel, col::line, 140));
    const float step = constrain(294.0f / max(1, t.n - 1), 2.0f, 12.0f);
    int ox = 0, oy = 0;
    for (int i = max(0, t.n - 1 - (int)(294 / step)); i < t.n; i++) {
      const int x = 306 - (int)((t.n - 1 - i) * step), y = 128 - (int)(42 * constrain((t.at(i) - lo) / (hi - lo), 0.0f, 1.0f));
      if (ox) { g.drawLine(ox, oy, x, y, c); g.drawLine(ox, oy + 1, x, y + 1, c); }
      ox = x;
      oy = y;
    }
    if (ox) g.fillCircle(ox, oy, 2, c);
  }
  void drawValue(TFT_eSprite& g) {
    Row r;
    if (valueSel >= (int)valueAt.size() || !row(valueAt[valueSel], r)) { ui::header(g, "Value", color); ui::footer(g, "", ""); return; }
    const Line& l = values[valueSel];
    ui::header(g, l.label, l.color);
    const float v = r.rc ? NAN : valueNumber(r.id, r.v, r.n);
    const Named* s = service(r.svc);
    char b[72];
    const bool words = !r.rc && valueText(r.id, r.v, r.n, b, sizeof b);
    if (!isnan(v)) {
      badge(g, 34, 54, 20, {l.icon, l.color}, r.id == 0x2A19 ? (int)v : -1);
      const bool fine = r.id == 0x2A6E || r.id == 0x2A6F || r.id == 0x2A6D || r.id == 0x2A1C || r.id == 0x2A9D;
      const int w = ui::text(g, String(displayed(r.id, v), fine ? 1 : 0), 68, 38, col::text, 3);
      String unit = displayUnit(r.id);
      if (unit == "C" && settings.units.choice[Units::Temperature] == Units::App) unit = "C,  " + String(settings.units.temperature(v), 1) + " F";
      ui::text(g, unit, 76 + w, 46, col::dim);
      const ui::Trace& t = big->value;
      float lo = v, hi = v;
      for (int i = 0; i < t.n; i++) { lo = min(lo, t.at(i)); hi = max(hi, t.at(i)); }
      const float room = max(1.0f, (hi - lo) * 0.2f);
      valueLine(g, t, lo - room, hi + room, l.color);
      if (hi > lo) for (int i = 0; i < 2; i++) {  // the scale, on a plate because the line runs under it
        const String s = String(displayed(r.id, i ? lo : hi), fine ? 1 : 0);
        const int w = ui::textW(g, s, 0) + 6, y = i ? 119 : 83;
        g.fillRect(9, y, w, 12, col::panel);
        ui::text(g, s, 12, y + 2, col::dim, 0);
      }
    } else if (locked(r)) {
      ui::icon(g, Icon::Key, 160, 56, 34, col::warn, col::bg);
      ui::paragraph(g, "It tells this only to a device it is paired with. T-Kit does not try to get around that.", 20, 84, 284, 3, col::dim);
    } else if (r.rc) {
      ui::icon(g, r.push ? Icon::Radio : Icon::Code, 160, 56, 34, l.color, col::bg);
      ui::paragraph(g, r.rc > 0 ? "It did not give this value." : r.push ? (valueName(r.id) ? "It sends this by itself when something happens. Nothing has come so far." : "It sends this by itself when something happens. The meaning is known only to its maker.") : "This is for giving it orders. T-Kit only reads, so it leaves this alone.", 20, 84, 284, 3, col::dim);
    } else if (words) {
      g.fillRoundRect(8, 34, 304, 58, 6, col::panel);
      const String t = b;
      if (ui::textW(g, t, 3) < 280) ui::text(g, t, 160, 50, col::text, 3, ui::C); else ui::paragraph(g, t, 18, 40, 284, 3);
      if (textValue(r.id)) ui::text(g, r.id == 0x2A00 ? "The name it gives itself" : "Written into it at the factory", 160, 104, col::dim, 1, ui::C);
    } else {
      g.fillRoundRect(8, 32, 304, 66, 6, col::panel);
      for (int i = 0; i < r.n && i < 64; i++) { snprintf(b, sizeof b, "%02X", r.v[i]); ui::text(g, b, 18 + i % 16 * 18, 38 + i / 16 * 14, l.color, 0); }
      ui::text(g, String(r.full) + (r.full == 1 ? " byte" : " bytes") + (r.id ? ". T-Kit has no words for them" : ". Only its maker knows the meaning"), 160, 104, col::dim, 1, ui::C);
    }
    ui::text(g, ui::fit(g, s ? "Part of: " + String(s->name) : r.svc ? "Part of: group " + String(r.svc, HEX) : "Private group " + String(r.home).substring(0, 8), 200), 10, 134, col::dim);
    if (!r.rc && state() == Link::READY) {
      const bool live = r.live || r.read;
      if (live) { g.fillCircle(306, 142, millis() - r.at < 300 ? 4 : 2, col::good); ui::text(g, r.live ? "live" : "read again", 298, 134, col::good, 1, ui::R); }
    }
    ui::footer(g, String(valueSel + 1) + " of " + String(values.size()), "");
  }

  void drawSearch(TFT_eSprite& g) {
    ui::header(g, "Mouse or keyboard", looks(MOUSE).color);
    if (inputs.empty()) {
      ripple(g, 64, 84, 18, 50, looks(MOUSE).color);
      ui::icon(g, Icon::Mouse, 64, 84, 30, looks(MOUSE).color, col::bg);
      ui::text(g, "Waiting for yours", 128, 34, looks(MOUSE).color, 2);
      ui::paragraph(g, "Put a Bluetooth mouse or keyboard in pairing mode: hold its pairing button until the light blinks fast. It then shows up here.", 128, 58, 188, 5, col::dim);
      ui::footer(g, "", "");
      return;
    }
    inputSel = min(inputSel, (int)inputs.size() - 1);
    ui::text(g, "Pick yours, it is most likely the strongest", 10, 29, col::dim);
    lines(g, 6, 50, 308, 99, inputs.size(), inputSel, top[3], [&](int i) { return lineOf(big->dev[inputs[i]]); });
    ui::footer(g, "Choose", "Test");
  }

  void drawLive(TFT_eSprite& g) {
    const Dev* d = dev();
    const Look k = looks(showKeys() ? KEYBOARD : MOUSE);
    ui::header(g, d ? name(*d) : String("Tester"), k.color);
    if (waiting(g)) return;
    const int charge = demo ? 85 : link.battery.load();
    if (showKeys()) {
      char b[24] = "";
      if (lastKey) keyName(lastKey, b, sizeof b);
      if (mediaAt >= keyAt && mediaAt && millis() - mediaAt < 700) snprintf(b, sizeof b, "%s", mediaName(lastMedia));
      if (b[0]) ui::text(g, b, 10, 29, k.color, 3); else ui::text(g, "Press a key", 10, 35, col::dim);
      if (charge >= 0) cell(g, 314 - cellW(g, charge), 28, charge);
      ui::text(g, "Nothing is kept", 314, charge >= 0 ? 44 : 35, col::dim, 1, ui::R);
      if (keys.keys) keyboard(g, 9, 65, keys.key, min<int>(keys.keys, 6), keys.mods, k.color);
      else keyboard(g, 9, 65, &lastKey, lastKey ? 1 : 0, keys.mods, k.color);  // a short tap blinks
      ui::footer(g, "", "", "Stop");
      return;
    }
    g.fillRoundRect(6, 28, PAD_W, 118, 6, col::panel);
    for (int i = 1; i < points; i++) {
      const Point &a = big->path[(pathHead - points + i - 1 + PATH) % PATH], &p = big->path[(pathHead - points + i + PATH) % PATH];
      const uint32_t age = millis() - p.at;
      if (age > 4000) continue;
      const uint16_t c = ui::blend(p.down ? col::warn : k.color, col::panel, age * 255 / 4000);
      if (p.at - a.at < 400) { g.drawLine(6 + a.x, 28 + a.y, 6 + p.x, 28 + p.y, c); g.drawLine(6 + a.x, 29 + a.y, 6 + p.x, 29 + p.y, c); }
    }
    g.fillSmoothCircle(6 + px, 28 + py, buttons ? 5 : 3, buttons ? col::warn : col::text, col::panel);
    if (!moveAt) { ui::text(g, "Move the mouse", 6 + PAD_W / 2, 78, col::dim, 1, ui::C); }
    mouse(g, 214, 30, 46, 72, buttons, turned, k.color);
    if (charge >= 0) cell(g, 246, 30, charge);
    static const char* const name[] = {"left", "right", "wheel", "back", "forward"};
    int at = 0;
    while (at < 5 && !(buttons >> at & 1)) at++;
    ui::text(g, at < 5 ? name[at] : buttons ? "other" : "", 246, 52, k.color);
    ui::text(g, ui::fit(g, "wheel " + String((int)turned), 72), 246, 70, col::dim);
    const int w = ui::text(g, String(rate), 192, 106, col::text, 3);
    ui::text(g, "reports", 198 + w, 113, col::dim);
    ui::text(g, "a second, best " + String(bestRate), 192, 132, col::dim);
    ui::footer(g, "Speed", "Wipe", "Stop");
  }

  // ================================================================ commands
  const char* help() override {
    return "list [kind] | show <id or name> | find <id> | look <id>: connect and read | values: what look has read | trackers | test <id>: pair a mouse or keyboard and show it live | state | close: end the visit | view radar|list | filter <kind>|all | answer: what can be read. "
           "Kinds: phone apple headphones speaker mouse keyboard watch heart tag tv computer thermometer light game car home beacon other";
  }
  Dev* named(const String& s) {
    if (!s.length()) { cmd::error("say which one: the id or a part of the name from \"ble list\""); return nullptr; }
    char* e;
    const uint16_t id = strtoul(s.c_str(), &e, 16);
    if (s.length() == 4 && !*e) if (Dev* d = byId(id)) return d;
    String want = s;
    want.toLowerCase();
    Dev* best = nullptr;
    for (Dev& d : big->dev) {
      if (!d.used) continue;
      String n = name(d);
      n.toLowerCase();
      if (n.indexOf(want) >= 0 && (!best || d.rssi > best->rssi)) best = &d;
    }
    if (!best) cmd::error("nothing by that name is around, see \"ble list\"");
    return best;
  }
  void brief(JsonObject o, const Dev& d) {
    o["id"] = idText(d.id);
    o["name"] = name(d);
    o["kind"] = kindId(d.f.kind);
    if (d.f.guess) o["guess"] = true;
    if (d.f.maker[0]) o["maker"] = d.f.maker;
    o["rssi"] = (int)lroundf(d.rssi);
    o["near"] = nearWord(level(d));
    if (ble::battery(d.f) >= 0) o["battery"] = ble::battery(d.f);
    o["seen_s"] = (millis() - d.last) / 1000;
  }
  void full(JsonObject o, const Dev& d) {
    const Facts& f = d.f;
    brief(o, d);
    o["away"] = feet(d.f, d.rssi);
    o["visits"] = d.conn;
    if (d.gap > 0) o["every_ms"] = (int)d.gap;
    if (f.pods.ok || f.buds[0] != NONE || f.buds[1] != NONE) {
      JsonObject b = o["buds"].to<JsonObject>();
      const bool a = f.pods.ok;
      b["left"] = a ? f.pods.left : f.buds[0];
      if (!a || !f.pods.single) { b["right"] = a ? f.pods.right : f.buds[1]; b["case"] = a ? f.pods.box : f.buds[2]; }
      if (a) { b["left_in_ear"] = f.pods.leftEar; if (!f.pods.single) { b["right_in_ear"] = f.pods.rightEar; b["left_in_case"] = f.pods.leftCase; b["right_in_case"] = f.pods.rightCase; } }
    }
    if (f.climate.ok) {
      JsonObject c = o["climate"].to<JsonObject>();
      if (!isnan(f.climate.c)) c["c"] = serialized(String(f.climate.c, 1));
      if (!isnan(f.climate.rh)) c["humidity"] = serialized(String(f.climate.rh, 1));
      if (f.climate.co2 >= 0) c["co2"] = f.climate.co2;
      if (f.climate.pm >= 0) c["pm25"] = f.climate.pm;
    }
    if (f.tag.make) tagJson(o["tag"].to<JsonObject>(), d);
    JsonObject says = o["says"].to<JsonObject>();
    String key;
    for (auto& p : facts) { if (p.first.length()) key = p.first; says[key] = says[key].is<const char*>() ? String(says[key].as<const char*>()) + ", " + p.second : p.second; }
    o["raw"] = hex(d.raw, d.n, 62);
  }
  void tagJson(JsonObject o, const Dev& d) {
    static const char* const cells[] = {"empty", "low", "medium", "full"};
    if (d.f.tag.away >= 0) o["with_owner"] = !d.f.tag.away;
    if (d.f.tag.battery >= 0) o["battery"] = cells[d.f.tag.battery & 3];
    o["minutes_near"] = (d.last - d.first) / 60000;
    o["stays_with_you"] = follows(d);
  }
  static int kindOf(const String& s) {
    for (int k = 0; k < KINDS; k++) if (s == kindId((Kind)k)) return k;
    return -1;
  }

  bool command(const String& verb, const String& args) override {
    static const char* const verbs[] = {"list", "show", "find", "look", "values", "trackers", "test", "state", "close", "view", "filter", "answer", "demo"};
    if (std::none_of(std::begin(verbs), std::end(verbs), [&](const char* v) { return verb == v; })) return false;
    if (!isOpen(this) || !big) { cmd::error("open ble first, it only listens while it is open"); return true; }
    rebuild(true);
    JsonDocument o;
    if (verb == "demo") { startDemo(args.toInt()); return true; }
    if (verb == "list") {
      const int k = args.length() ? kindOf(args) : ALL;
      if (k < 0) { cmd::error("unknown kind, see \"help\""); return true; }
      std::vector<const Dev*> v;
      for (const Dev& d : big->dev) if (d.used && (k == ALL || d.f.kind == k)) v.push_back(&d);
      std::sort(v.begin(), v.end(), [](const Dev* a, const Dev* b) { return a->rssi > b->rssi; });
      o["heard"] = v.size();
      JsonArray a = o["devices"].to<JsonArray>();
      for (size_t i = 0; i < v.size() && i < 30; i++) brief(a.add<JsonObject>(), *v[i]);
      if (v.size() > 30) o["note"] = "only the 30 strongest are listed";
      cmd::reply(o);
    } else if (verb == "trackers") {
      o["note"] = "a tag that stays near while you travel is worth a search, one at home may be a neighbor's";
      JsonArray a = o["tags"].to<JsonArray>();
      for (size_t i = 0; i < tags.size() && i < 25; i++) { JsonObject t = a.add<JsonObject>(); const Dev& d = big->dev[tags[i]]; brief(t, d); tagJson(t, d); }
      if (page() != TRACKERS) { home(stack[0] == LIST); go(TRACKERS); }
      cmd::reply(o);
    } else if (verb == "show" || verb == "find" || verb == "look" || verb == "test") {
      Dev* d = named(args);
      if (!d) return true;
      if ((verb == "look" || verb == "test") && !d->conn) { cmd::error("it only calls out and does not accept a connection"); return true; }
      if (verb == "test" && !d->f.hid) { cmd::error("only a mouse or keyboard can be tested, use look"); return true; }
      if (demo) { cmd::error("this is the demo, send \"ble view radar\" to end it"); return true; }
      const uint16_t id = d->id;
      home(stack[0] == LIST);
      pick = id;
      touched = true;
      show(id);
      if (verb == "show") { full(o.to<JsonObject>(), *d); cmd::reply(o); return true; }
      if (verb == "find") go(FINDER); else visit(verb == "test");
      cmd::ok();
    } else if (verb == "values") {
      const int n = rowCount();
      o["state"] = stateName();
      if (state() == Link::FAILED) o["why"] = reason();
      JsonArray a = o["values"].to<JsonArray>();
      Row r;
      const bool sorted = (int)valueAt.size() == n;  // the best first, as on the screen
      if (n > 40) o["more"] = n - 40;
      for (int i = 0; i < n && i < 40; i++) {
        if (!row(sorted ? valueAt[i] : i, r)) continue;
        JsonObject v = a.add<JsonObject>();
        const char* k = valueName(r.id);
        const Named* s = service(r.svc);
        v["name"] = k ? String(k) : String(r.uuid).substring(0, r.id ? 6 : 13);
        v["of"] = s ? String(s->name) : String(r.home).substring(0, r.svc ? 6 : 13);
        char b[72];
        if (!r.rc && readingText(r, b, sizeof b)) v["value"] = b;
        else if (!r.rc) v["hex"] = hex(r.v, r.n, 16);
        else v["note"] = said(r);
        if (r.live) v["live"] = true;
      }
      cmd::reply(o);
    } else if (verb == "state") {
      static const char* const pages[] = {"radar", "list", "menu", "filter", "device", "find", "trackers", "advice", "ask", "inside", "value", "test search", "test", "answer"};
      o["page"] = pages[page()];
      o["heard"] = total;
      o["trackers"] = tags.size();
      o["filter"] = filter == ALL ? "all" : kindId((Kind)filter);
      JsonObject k = o["kinds"].to<JsonObject>();
      for (int i = 0; i < KINDS; i++) if (counts[i]) k[kindId((Kind)i)] = counts[i];
      if (const Dev* d = dev()) brief(o["device"].to<JsonObject>(), *d);
      if (page() == FINDER) o["trend"] = trend() > 0 ? "warmer" : trend() < 0 ? "colder" : "steady";
      o["visit"] = stateName();
      if (page() == LIVE && state() == Link::READY) {  // never which keys: this is no way to listen in on a keyboard
        JsonObject t = o["test"].to<JsonObject>();
        t["reports"] = reports;
        t["rate"] = rate;
        t["best_rate"] = bestRate;
        t["buttons"] = buttons;
        t["wheel"] = (int)turned;
        if (link.battery >= 0) t["battery"] = link.battery.load();
      }
      cmd::reply(o);
    } else if (verb == "close") {
      while (page() == INSIDE || page() == VALUE || page() == LIVE) up();
      cmd::ok();
    } else if (verb == "view") {
      if (args != "radar" && args != "list") { cmd::error("view radar or view list"); return true; }
      home(args == "list");
      cmd::ok();
    } else if (verb == "filter") {
      const int k = args == "all" ? ALL : kindOf(args);
      if (k < 0) { cmd::error("unknown kind, see \"help\""); return true; }
      filter = k;
      touched = false;
      pick = 0;
      home(stack[0] == LIST);
      cmd::ok();
    } else if (verb == "answer") {
      home(stack[0] == LIST);
      go(ANSWER);
      o["open"] = "name, maker, kind and sometimes the battery of most Bluetooth LE devices around";
      o["connected"] = "what a mouse or headset sends to its own phone or PC is scrambled and cannot be read";
      o["usb_stick_mice"] = "use a private radio that T-Kit cannot hear";
      o["music"] = "mostly older Bluetooth, which this chip cannot hear";
      o["paired"] = "a mouse or keyboard paired with T-Kit shows everything it sends, see test";
      cmd::reply(o);
    }
    return true;
  }
  const char* stateName() const {
    static const char* const n[] = {"none", "connecting", "pairing", "reading", "ready", "failed", "ended"};
    return n[state()];
  }

  // ================================================================ invented data, for photographs
  static constexpr int DEMOS = 30;
  static uint8_t digit(char c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; }
  void playFake(int i, uint32_t at, float dbm) {
    const Fake& f = fakes[i];
    Heard h = {};
    for (int k = 0; k < 6; k++) h.addr[k] = 17 * i + 31 * k + 5;
    h.addr[5] |= 0xC0;
    h.type = 1;
    h.rssi = dbm;
    h.conn = f.conn;
    h.at = at;
    auto field = [&](uint8_t type, const uint8_t* d, int n) {
      if (h.n + n + 2 > (int)sizeof h.raw) return;
      h.raw[h.n++] = n + 1;
      h.raw[h.n++] = type;
      memcpy(h.raw + h.n, d, n);
      h.n += n;
    };
    const uint8_t flags = 6, look[2] = {(uint8_t)f.look, (uint8_t)(f.look >> 8)};
    field(1, &flags, 1);
    if (f.look) field(0x19, look, 2);
    uint8_t b[40];
    int n = 0;
    bool half = false;
    for (const char* p = f.more;; p++) {
      const bool end = !*p || (*p == ' ' && !half);
      if (*p == ' ' && half) continue;
      if (end) { if (n) field(b[0], b + 1, n - 1); n = 0; if (!*p) break; continue; }
      if (!half && n < 40) b[n++] = digit(*p) << 4; else if (half) b[n - 1] |= digit(*p);
      half = !half;
    }
    if (f.name[0]) field(9, (const uint8_t*)f.name, strlen(f.name));
    if (Dev* d = hear(h)) demoId[i] = d->id;
  }
  void startDemo(int n) {
    if (n < 1 || n > DEMOS) { cmd::error("demo 1 to 30"); return; }
    link.stop();
    while (depth) { if (page() == INSIDE || page() == LIVE) want = 0; depth--; }
    demo = n;
    memset(big->dev, 0, sizeof big->dev);
    head = tail = 0;
    open = pick = 0;
    filter = ALL;
    was = demoState = Link::READY;
    muted = true;
    if (bt::on()) NimBLEDevice::getScan()->stop();  // a demo sends nothing
    const bool empty = n == 15 || n == 22 || n == 30;
    for (int i = 0; i < FAKES && !empty; i++) {
      for (int k = 6; k >= 0; k--) playFake(i, millis() - k * fakes[i].every - 1, fakes[i].dbm);
      demoAt[i] = millis() + i * 31;
      const uint32_t since[] = {0, 0, 0, 0, 0, 0, 0, 14, 47, 0};
      if (Dev* d = byId(demoId[i])) d->first = millis() - (i == 19 ? 2 : i < 10 ? since[i] : 0) * 60000 - 95000;
    }
    stack[0] = n == 2 ? LIST : RADAR;
    touchedAt = 0;
    touched = true;
    order.clear();
    pick = demoId[1];
    rebuild(true);
    fakeRows();
    auto one = [&](int i, int t = 0) { show(demoId[i]); tab = t; for (int k = 0; k < 150; k++) big->trace.push(fakes[i].dbm + 4 * sinf(k * 0.11f) + 3 * sinf(k * 0.37f)); };
    if (n == 3) { go(MENU); menuSel = 3; }
    if (n == 4) { go(FILTER); filterSel = 2; }
    if (n == 5) one(0);
    if (n == 6) one(14);
    if (n == 7) one(5);
    if (n == 8) one(7);
    if (n == 9) one(1);
    if (n == 10) one(1, 1);
    if (n == 11) one(13, 2);
    if (n == 12) one(1, tabs() - 1), tab = tabs() - 1;
    if (n == 13) { one(0); go(FINDER); }
    if (n == 14 || n == 15) go(TRACKERS);
    if (n == 16) go(ADVICE);
    if (n == 17 || n == 18) { one(n == 17 ? 13 : 1); askTest = n == 18; go(ASK); }
    if (n == 19) { one(13); demoState = Link::CONNECTING; stateAt = millis(); go(INSIDE); }
    if (n == 20 || n == 21) { one(13); go(INSIDE); valuesAt = 0; seenRev = -1; valueSel = 1; readValues(); if (n == 21) { valueSel = 1; go(VALUE); watch(); for (int k = 0; k < 90; k++) big->value.push(74 + (int)(5 * sinf((millis() - (90 - k) * 900.0f) / 5000.0f))); } }
    if (n == 22 || n == 23) go(SEARCH);
    if (n == 24 || n == 25) { one(n == 24 ? 1 : 2); points = pathHead = 0; px = PAD_W / 2; py = 58; turned = 3; bestRate = 133; rateAt = 0; moveAt = 1; lastKey = 0; keys = {}; go(LIVE); }
    if (n == 26) { one(1); demoState = Link::FAILED; go(LIVE); }
    if (n >= 27 && n <= 29) { go(ANSWER); card = n == 27 ? 0 : n == 28 ? 1 : 4; }
    was = demoState;
    demoStep = millis();
    JsonDocument o;
    o["ok"] = true;
    o["pages"] = DEMOS;
    cmd::reply(o);
  }
  void fakeRows() {
    struct F { uint16_t svc, id; const char* v; int8_t rc; bool push; };
    static const F f[FAKE_ROWS] = {{0x1800, 0x2A00, "Chest strap", 0, 0}, {0x1800, 0x2A01, "\x41\x03", 0, 0}, {0x180D, 0x2A37, "\x16\x48", 0, 1}, {0x180D, 0x2A38, "\x01", 0, 0}, {0x180F, 0x2A19, "\x55", 0, 1},
                                   {0x180A, 0x2A29, "Northbeam", 0, 0}, {0x180A, 0x2A24, "Band 2", 0, 0}, {0x180A, 0x2A26, "1.4.2", 0, 0}, {0x181A, 0x2A6E, "\x5C\x08", 0, 1}, {0x181A, 0x2A6F, "\xD4\x12", 0, 1},
                                   {0, 0, "\x03\x1F\xA4\x11", 0, 1}, {0, 0, "", 5, 0}, {0, 0, "", -1, 0}};
    for (int i = 0; i < FAKE_ROWS; i++) {
      Row& r = big->fake[i];
      memset(&r, 0, sizeof r);
      r.svc = f[i].svc;
      r.id = f[i].id;
      r.n = r.full = strlen(f[i].v);
      memcpy(r.v, f[i].v, r.n);
      r.rc = f[i].rc == 5 ? 0x105 : f[i].rc;
      r.push = r.live = f[i].push;
      r.read = !r.rc;
      put(r.uuid, "7d1a0001-0000");
      put(r.home, "7d1a0000-0000");
    }
  }
  void perform() {
    const uint32_t t = millis();
    if (demo != 15 && demo != 22 && demo != 30)
      for (int i = 0; i < FAKES; i++) {
        if ((int32_t)(t - demoAt[i]) < 0) continue;
        demoAt[i] = t + fakes[i].every;
        const bool walk = demo == 13 && !i;  // someone gets nearer and goes away again
        playFake(i, t, fakes[i].dbm + (walk ? -14 + 22 * sinf(t / 3500.0f) : 0) + 3 * sinf(t / 1700.0f + i) + (int)random(-3, 4));
      }
    const float dt = t - demoStep;
    if (dt < 20) return;
    demoStep = t;
    Row& h = big->fake[2];
    if (t - h.at > 900) { h.v[1] = 74 + 5 * sinf(t / 5000.0f); h.at = t; }
    if (demo == 24) {
      buttons = t / 900 % 4 == 0 ? 1 : t / 900 % 4 == 2 ? 2 : 0;
      const float a = t / 520.0f, x = PAD_W / 2 + 66 * sinf(a), y = 58 + 40 * sinf(a * 2 + 0.6f);
      moved((x - px) / speed, (y - py) / speed);
      turned += dt / 400;
      reports += random(2, 4);
      readTest();
    }
    if (demo == 25) {
      static const uint8_t word[] = {0x17, 0x0E, 0x0C, 0x17};
      const int k = t / 700 % 5;
      keys = {};
      lastKey = 0;
      if (k < 4 && t % 700 < 560) { keys.keys = 1; keys.key[0] = lastKey = word[k]; keys.mods = k ? 0 : 2; }
    }
  }
  void endDemo() {
    demo = 0;
    memset(big->dev, 0, sizeof big->dev);
    head = tail = 0;
    pick = open = 0;
    demoState = Link::IDLE;
    touched = muted = false;
    order.clear();
    tags.clear();
    inputs.clear();
    values.clear();
    valueAt.clear();
    builtAt = 0;
  }
};
}  // namespace
App* bleApp() { static BleApp a; return &a; }
