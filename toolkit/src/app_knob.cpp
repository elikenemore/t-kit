// A wireless dial for a PC or phone: volume, tracks, scrolling, zoom and more, as a Bluetooth keyboard.
#include <NimBLEDevice.h>
#include <NimBLEHIDDevice.h>
#include "apps.h"

namespace {
// Three devices in one: 1 = keyboard, 2 = media keys, 3 = mouse (wheel only).
// Computers remember this table with the pairing: after a change everybody would have to pair again.
const uint8_t REPORT_MAP[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xC0,
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x02, 0x15, 0x00, 0x26, 0xFF, 0x03, 0x19, 0x00, 0x2A, 0xFF, 0x03, 0x75, 0x10, 0x95, 0x01, 0x81, 0x00, 0xC0,
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x03, 0x09, 0x01, 0xA1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x05, 0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06, 0xC0, 0xC0};

enum Kind : uint8_t { MEDIA, KEY, WHEEL };
enum { CTRL = 1, SHIFT = 2 };
struct Act { Kind kind; uint16_t code; uint8_t mod; };
struct Mode { const char* name; const char* less; const char* more; const char* click; Act right, left, press; };
const Mode MODES[] = {
    {"Volume", "quieter", "louder", "mute", {MEDIA, 0xE9, 0}, {MEDIA, 0xEA, 0}, {MEDIA, 0xE2, 0}},
    {"Music", "song before", "next song", "play, pause", {MEDIA, 0xB5, 0}, {MEDIA, 0xB6, 0}, {MEDIA, 0xCD, 0}},
    {"Scroll", "up", "down", "page down", {WHEEL, 0, 0}, {WHEEL, 1, 0}, {KEY, 0x4E, 0}},
    {"Zoom", "smaller", "bigger", "normal size", {KEY, 0x2E, CTRL}, {KEY, 0x2D, CTRL}, {KEY, 0x27, CTRL}},
    {"Video", "skip back", "skip ahead", "play, pause", {KEY, 0x4F, 0}, {KEY, 0x50, 0}, {KEY, 0x2C, 0}},
    {"Timeline", "frame back", "ahead", "play, pause", {KEY, 0x37, 0}, {KEY, 0x36, 0}, {KEY, 0x2C, 0}},  // . and , step through a paused video
    {"Undo", "undo", "redo", "save", {KEY, 0x1C, CTRL}, {KEY, 0x1D, CTRL}, {KEY, 0x16, CTRL}},
    {"Tabs", "tab before", "next tab", "new tab", {KEY, 0x2B, CTRL}, {KEY, 0x2B, CTRL | SHIFT}, {KEY, 0x17, CTRL}},
    {"Slides", "slide back", "next slide", "black screen", {KEY, 0x4E, 0}, {KEY, 0x4B, 0}, {KEY, 0x05, 0}},
    {"Brightness", "darker", "brighter", "play, pause", {MEDIA, 0x6F, 0}, {MEDIA, 0x70, 0}, {MEDIA, 0xCD, 0}},
};
constexpr int MODE_N = sizeof(MODES) / sizeof(MODES[0]);
const char* const NAME = "T-Embed Knob";

struct KnobApp : App, NimBLEServerCallbacks {
  KnobApp() : App("knob", "PC Knob", "Volume and media dial for a PC", Icon::Knob, rgb(250, 204, 21)) {}
  enum Page { DIAL, PICK, FORGET } page = DIAL;
  ui::List menu;
  int mode = 0, savedMode = 0;
  volatile bool near = false, linked = false, closing = false;
  volatile uint16_t conn = 0;
  bool demo = false;
  NimBLEHIDDevice* hid = nullptr;
  NimBLECharacteristic *keys = nullptr, *media = nullptr, *mouse = nullptr;
  int rssi = 0;
  uint32_t rssiAt = 0, battAt = 0;
  // sending: a key goes down in one message and up in the next, or some computers miss it
  int steps = 0;
  bool press = false, down = false;
  Act held = {};
  uint8_t tries = 0;
  uint32_t sentAt = 0;
  // the dial on screen
  float spin = 0, shown = 0;
  uint32_t turnAt = 0, pressAt = 0;
  int way = 0;

  void onConnect(NimBLEServer*, NimBLEConnInfo&) override { near = true; }
  void onAuthenticationComplete(NimBLEConnInfo& c) override {
    linked = c.isEncrypted();
    conn = c.getConnHandle();
    if (linked) NimBLEDevice::getServer()->updateConnParams(conn, 12, 12, 30, 600);  // answers in 15 ms, and may skip 30 turns when idle
  }
  void onDisconnect(NimBLEServer*, NimBLEConnInfo&, int) override { near = linked = false; if (!closing) NimBLEDevice::startAdvertising(); }

  void enter() override {
    page = DIAL;
    near = linked = closing = demo = false;
    steps = 0;
    press = down = false;
    rssi = 0;
    battAt = 0;
    JsonDocument d;
    if (store::load("/knob.json", d)) mode = constrain(d["mode"] | 0, 0, MODE_N - 1);
    savedMode = mode;
    bt::begin(NAME);
    NimBLEDevice::setSecurityAuth(true, false, true);
    NimBLEServer* s = NimBLEDevice::createServer();
    s->setCallbacks(this, false);
    hid = new NimBLEHIDDevice(s);
    hid->setManufacturer("LilyGO");
    hid->setPnp(0x02, 0x303A, 0x8001, 0x0100);
    hid->setHidInfo(0x00, 0x01);
    hid->setReportMap((uint8_t*)REPORT_MAP, sizeof REPORT_MAP);
    keys = hid->getInputReport(1);
    media = hid->getInputReport(2);
    mouse = hid->getInputReport(3);
    hid->setBatteryLevel(power.percent);
    s->start();
    NimBLEAdvertising* a = NimBLEDevice::getAdvertising();
    a->setAppearance(0x03C1);
    a->addServiceUUID(hid->getHidService()->getUUID());
    a->enableScanResponse(true);
    a->setName(NAME);
    a->start();
  }
  void exit() override {
    if (linked && down) send(held, false);
    closing = true;
    near = linked = false;
    keys = media = mouse = nullptr;
    bt::end();
    delete hid;
    hid = nullptr;
    if (mode != savedMode) { JsonDocument d; d["mode"] = mode; store::save("/knob.json", d); }
  }
  bool keepAwake() override { return linked; }

  // ---- to the computer
  bool send(const Act& a, bool on, int n = 0) {
    if (!keys) return false;
    if (a.kind == MEDIA) { uint8_t r[2] = {(uint8_t)(on ? a.code : 0), (uint8_t)(on ? a.code >> 8 : 0)}; return media->notify(r, 2); }
    if (a.kind == KEY) { uint8_t r[8] = {(uint8_t)(on ? a.mod : 0), 0, (uint8_t)(on ? a.code : 0)}; return keys->notify(r, 8); }
    uint8_t r[4] = {0, 0, 0, (uint8_t)(int8_t)n};
    return mouse->notify(r, 4);
  }
  void pump() {
    if (!linked) { steps = 0; press = down = false; return; }
    if (millis() - sentAt < 20) return;
    const Mode& m = MODES[mode];
    if (down) {  // let go. If the radio is full, try again: a key must not stick
      if (send(held, false) || ++tries > 50) { down = false; tries = 0; }
    } else if (press) {
      held = m.press;
      press = false;
      down = send(held, true);
    } else if (steps && m.right.kind == WHEEL) {
      if (send(m.right, true, -steps)) steps = 0;  // clockwise scrolls down
    } else if (steps) {
      held = steps > 0 ? m.right : m.left;
      if ((down = send(held, true))) steps -= steps > 0 ? 1 : -1;
    } else return;
    sentAt = millis();
  }
  void turn(int n) {
    steps = constrain(steps + n, -12, 12);  // a dial that runs on after your hand has stopped feels wrong
    spin += n * 0.26f;
    way = n > 0 ? 1 : -1;
    turnAt = millis();
  }
  void click() { press = true; pressAt = millis(); }
  void pick(int m) { mode = m; steps = 0; press = false; page = DIAL; }

  void openPicker() {
    menu.clear();
    for (auto& m : MODES) menu.add(m.name, String(m.less) + ", " + m.more);
    menu.add("Forget paired devices", String(NimBLEDevice::getNumBonds()), col::bad);
    menu.sel = mode;
    page = PICK;
  }

  void loop(const Input& in) override {
    pump();
    if (in.back) { demo = false; if (page == DIAL) goHome(); else page = DIAL; return; }
    if (page == PICK) {
      int c = menu.handle(in);
      if (c >= 0 && c < MODE_N) { pick(c); sfx::tone(1200, 40, 0.5f); }
      if (c == MODE_N) page = FORGET;
    } else if (page == FORGET) {
      if (in.click) { if (!demo) { forget(); ui::toast("Forgotten. Remove it on the PC too"); } demo = false; page = DIAL; }
    } else {
      if (in.hold) { openPicker(); return; }
      if (linked || demo) {
        if (in.turn) turn(in.turn);
        if (in.click) click();
      } else if (in.turn || in.click) ui::toast("Connect a PC or phone first", col::warn);
    }
    if (linked && millis() - battAt > 60000) { battAt = millis(); hid->setBatteryLevel(power.percent, true); }
    if (linked && millis() - rssiAt > 1500) { rssiAt = millis(); int8_t r = 0; if (!ble_gap_conn_rssi(conn, &r)) rssi = r; }
    lights();
  }
  void forget() {
    if (linked) NimBLEDevice::getServer()->disconnect(conn);
    NimBLEDevice::deleteAllBonds();
  }
  void lights() {
    static uint32_t at = 0;
    if (millis() - at < 30) return;
    at = millis();
    bool on = linked || demo, hit = millis() - pressAt < 150;
    int head = ((int)roundf(spin / 0.7854f) % 8 + 8) % 8;
    float t = millis() / 1000.0f;
    for (int i = 0; i < 8; i++) {
      if (!on) { float d = fabsf(sinf(t * 1.6f - i * 0.39f)); leds::set(i, 0, 20 * d, 160 * d * d); }
      else if (i == head || hit) leds::set(i, 255, 200, 20);
      else leds::set(i, 24, 18, 0);
    }
    leds::show();
  }

  // ---- drawing
  static void glyph(TFT_eSprite& g, int m, int cx, int cy, uint16_t c, uint16_t bg) {
    static const Icon I[] = {Icon::Speaker, Icon::Music, Icon::Mouse, Icon::COUNT, Icon::Tv, Icon::COUNT, Icon::COUNT, Icon::COUNT, Icon::Chart, Icon::Light};
    if (I[m] != Icon::COUNT) { ui::icon(g, I[m], cx, cy, 34, c, bg); return; }
    if (m == 3) {  // magnifying glass
      g.drawWideLine(cx + 5, cy + 5, cx + 14, cy + 14, 5, c, bg);
      g.fillSmoothCircle(cx - 3, cy - 3, 12, c, bg);
      g.fillSmoothCircle(cx - 3, cy - 3, 9, bg, c);
      g.fillRect(cx - 8, cy - 4, 11, 3, c);
      g.fillRect(cx - 4, cy - 8, 3, 11, c);
    } else if (m == 5) {  // film strip
      g.fillRoundRect(cx - 17, cy - 12, 34, 24, 3, c);
      for (int i = 0; i < 5; i++) { g.fillRect(cx - 14 + i * 6, cy - 10, 3, 3, bg); g.fillRect(cx - 14 + i * 6, cy + 7, 3, 3, bg); }
      g.fillRect(cx - 14, cy - 5, 12, 10, bg);
      g.fillRect(cx + 1, cy - 5, 12, 10, bg);
    } else if (m == 6) {  // an arrow that turns back
      g.drawArc(cx, cy + 2, 14, 10, 60, 270, c, bg);
      g.fillTriangle(cx - 1, cy - 19, cx - 1, cy - 3, cx - 12, cy - 11, c);
    } else {  // tabs
      g.fillRoundRect(cx - 16, cy - 12, 14, 12, 3, c);
      g.fillRoundRect(cx, cy - 12, 14, 8, 3, ui::blend(bg, c, 120));
      g.fillRoundRect(cx - 16, cy - 5, 32, 18, 2, c);
    }
  }
  void drawDial(TFT_eSprite& g) {
    const Mode& m = MODES[mode];
    const int cx = 82, cy = 88;
    float glow = max(0.0f, 1 - (millis() - turnAt) / 350.0f), hit = max(0.0f, 1 - (millis() - pressAt) / 200.0f);
    ui::ease(shown, spin, 45);
    for (int s = -1; s <= 1; s += 2) {  // arrows at the sides light up with the turn
      uint16_t c = ui::blend(col::panel2, color, s == way ? glow * 255 : 0);
      int x = cx + s * 68;
      g.fillTriangle(x, cy - 9, x, cy + 9, x + s * 9, cy, c);
    }
    g.fillSmoothCircle(cx, cy, 58, ui::blend(col::panel2, color, 40 + 60 * glow), col::bg);
    g.fillSmoothCircle(cx, cy, 55, col::panel, col::panel2);
    for (int i = 0; i < 30; i++) {
      float a = shown + i * TWO_PI / 30, s = sinf(a), c = cosf(a);
      g.drawLine(cx + s * 47, cy - c * 47, cx + s * 53, cy - c * 53, col::line);
    }
    g.fillSmoothCircle(cx + sinf(shown) * 49, cy - cosf(shown) * 49, 5, color, col::panel);
    uint16_t cap = ui::blend(col::panel2, color, 60 * hit);
    g.fillSmoothCircle(cx, cy, 36 - 2 * hit, cap, col::panel);
    glyph(g, mode, cx, cy, ui::blend(color, col::text, 120 * hit), cap);
    const int x = 170;
    ui::text(g, m.name, x, 32, col::text, 3);
    const char* k[] = {"Left", "Right", "Press"};
    const char* v[] = {m.less, m.more, m.click};
    for (int i = 0; i < 3; i++) { ui::text(g, k[i], x, 62 + i * 18, col::dim); ui::text(g, v[i], x + 44, 62 + i * 18, col::text); }
    int dbm = demo ? -58 : rssi;
    g.fillRoundRect(x - 4, 122, 148, 26, 5, col::panel);
    if (dbm) ui::bars(g, x + 4, 126, dbm + 5, col::good);
    ui::text(g, "Connected", x + 42, 127, col::good);
    String press = m.click;
    press.setCharAt(0, toupper(press[0]));
    ui::footer(g, m.name, press, "Back", "Modes");
  }
  void drawWait(TFT_eSprite& g) {
    const int y = 58;
    g.fillRoundRect(8, 30, SCREEN_W - 16, 56, 8, col::panel);
    ui::icon(g, Icon::Laptop, 62, y, 36, near ? col::good : col::text, col::panel);
    ui::icon(g, Icon::Knob, SCREEN_W - 62, y, 34, color, col::panel);
    int at = millis() / 110 % 14;
    for (int i = 0; i < 12; i++) {  // dots running from the knob to the computer
      int d = abs(11 - i - at);
      g.fillCircle(98 + i * 11, y, d == 0 ? 4 : d == 1 ? 3 : 2, near ? col::good : ui::blend(color, col::panel2, min(255, d * 90)));
    }
    if (near) { ui::text(g, "Saying hello ..", SCREEN_W / 2, 98, col::text, 2, ui::C); ui::text(g, "If the PC asks, allow the pairing", SCREEN_W / 2, 122, col::dim, 1, ui::C); }
    else {
      ui::text(g, "On the PC or phone: Bluetooth settings,", SCREEN_W / 2, 92, col::text, 1, ui::C);
      ui::text(g, String("add \"") + NAME + "\". No code.", SCREEN_W / 2, 110, col::text, 1, ui::C);
      int n = NimBLEDevice::getNumBonds();
      ui::text(g, n ? "Paired before? Then it joins by itself." : "After that it joins by itself.", SCREEN_W / 2, 131, col::dim, 1, ui::C);
    }
    ui::footer(g, "", "", "Back", "Modes");
  }
  void draw(TFT_eSprite& g) override {
    ui::header(g, page == PICK ? "What the knob does" : title, color);
    if (page == PICK) { menu.draw(g, color); ui::footer(g, "Choose", "Use it"); }
    else if (page == FORGET) {
      ui::message(g, "Forget all paired devices?", "They have to be added again.\nRemove \"" + String(NAME) + "\" on the PC too,\nor it cannot connect.", col::bad);
      ui::footer(g, "", "Forget", "Keep them");
    } else if (linked || demo) drawDial(g);
    else drawWait(g);
  }

  bool command(const String& verb, const String& args) override {
    if (verb == "status") {
      JsonDocument d;
      d["open"] = isOpen(this); d["linked"] = (bool)linked; d["mode"] = MODES[mode].name;
      if (isOpen(this)) { d["paired"] = NimBLEDevice::getNumBonds(); if (linked && rssi) d["dbm"] = rssi; }
      for (auto& m : MODES) d["modes"].add(m.name);
      cmd::reply(d);
      return true;
    }
    if (verb == "demo") {
      if (!isOpen(this)) { cmd::error("open knob first"); return true; }
      int n = args.toInt();
      demo = n >= 1 && n <= 3;
      page = DIAL;
      if (demo) { static const uint8_t M[] = {0, 3, 6}; pick(M[n - 1]); mode = M[n - 1]; savedMode = mode; turn(3); steps = 0; }
      if (n == 4) openPicker();
      if (n == 5) { page = FORGET; demo = true; }
      JsonDocument d;
      d["ok"] = true; d["pages"] = 5;
      cmd::reply(d);
      return true;
    }
    if (verb != "mode" && verb != "turn" && verb != "click" && verb != "unpair") return false;
    if (!isOpen(this)) { cmd::error("open knob first"); return true; }
    if (verb == "unpair") { forget(); cmd::ok(); return true; }
    if (verb == "mode") {
      for (int i = 0; i < MODE_N; i++) if (args.equalsIgnoreCase(MODES[i].name)) { pick(i); cmd::ok(); return true; }
      cmd::error("no such mode, knob status lists them");
      return true;
    }
    if (!linked) { cmd::error("no PC or phone is connected to the knob"); return true; }
    if (verb == "turn") turn(constrain((int)args.toInt(), -12, 12)); else click();
    cmd::ok();
    return true;
  }
  const char* help() override { return "status | mode <name> | turn <-12..12> | click | unpair (turn and click act on the connected PC)"; }
};
}  // namespace
App* knobApp() { static KnobApp a; return &a; }
