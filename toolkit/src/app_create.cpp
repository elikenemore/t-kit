// Create: Bluetooth devices this can pretend to be, and a card that lets guests join the home Wi-Fi.
// The sending is in create_ble.cpp, the pictures in create_draw.h. The guest network is an app of its own, app_guest.cpp.
#include "apps.h"
#include "create_ble.h"
#include "create_draw.h"

namespace {
using art::Glyph;
enum Item : int8_t { REMOTE, SLIDES, WHEEL, PAD, MIDI, BUTTON, SENSOR, BEACON, OWN, GUESTS, CARD, ITEMS };  // the first nine are maker::Kind
struct Entry { const char *id, *title; Icon icon; uint16_t color; const char *what, *how; };
const Entry LISTED[ITEMS] = {
    {"remote", "Phone remote", Icon::Phone, rgb(56, 189, 248), "Volume, music and a camera button", "Phone: Bluetooth settings, "},
    {"slides", "Slides clicker", Icon::Tv, rgb(251, 146, 60), "Next slide, and a clock for your talk", "Laptop: Bluetooth settings, "},
    {"wheel", "Windows wheel", Icon::Knob, rgb(96, 165, 250), "A turning knob for a Windows PC", "PC: Bluetooth settings, add "},
    {"gamepad", "Gamepad", Icon::Game, rgb(167, 139, 250), "The knob is your steering wheel", "PC or Android: Bluetooth, "},
    {"midi", "MIDI knob", Icon::Music, rgb(244, 114, 182), "A knob and drum pads for music apps", "Inside your music app, pick "},
    {"button", "Smart button", Icon::Home, rgb(45, 212, 191), "A button for a smart home with Home Assistant", ""},
    {"sensor", "Sensor", Icon::Sensor, rgb(74, 222, 128), "Sends warmth and a count to Home Assistant", ""},
    {"beacon", "Beacon", Icon::Radio, rgb(251, 191, 36), "Tells apps nearby a web link or a place", ""},
    {"own", "Bluetooth name tag", Icon::Tag, rgb(232, 121, 249), "Your name and a message in Bluetooth lists", ""},
    {"guests", "Guest Wi-Fi", art::FRIENDS, rgb(34, 211, 238), "Friends join, play and chat", ""},
    {"card", "Wi-Fi card", Icon::Key, rgb(74, 222, 128), "Guests scan it to join your Wi-Fi", ""}};
const char* const NAMES[] = {"T-Kit Remote", "T-Kit Clicker", "T-Kit Wheel", "T-Kit Gamepad", "T-Kit MIDI", "T-Kit Button", "T-Kit Sensor", "T-Kit Beacon", "T-Kit Tag"};
constexpr char SAVED[] = "/create.json";

struct Mode { const char* name; Icon icon; Glyph glyph; const char *turn, *click; };
const Mode MODES[] = {{"Volume", Icon::Speaker, art::NONE, "Volume", "Play"}, {"Music", Icon::Music, art::NONE, "Skip", "Play"}, {"Camera", Icon::Star, art::SHUTTER, "Timer", "Photo"}, {"Screen", Icon::Light, art::SUN, "Bright", "Lock"}};
struct PadDrum { uint8_t note; const char* name; };
const PadDrum DRUMS[] = {{36, "Kick"}, {38, "Snare"}, {42, "Hat"}, {46, "Open hat"}, {45, "Tom"}, {39, "Clap"}, {49, "Crash"}, {51, "Ride"}};
const char* const STEER[] = {"Steering wheel", "Arrows", "Gas pedal"};
const char* const SAYS[] = {"Nothing", "Its battery", "A number", "A web address", "A message"};
const char* const EVENTS[] = {"Pressed", "Pressed twice", "Pressed 3 times", "Long press"};

// The rows a set-up page can have
enum Row : uint8_t { NAME, PAIRED, TALK, STEERING, CENTRE, CC, CHANNEL, CALLS, URL, MAJOR, MINOR, WITH_BATT, WITH_TEMP, WITH_NUM, LOOK, TELLS, WORDS, NUMBER, CARDNAME, CARDPASS };

struct CreateApp : App {
  CreateApp() : App("create", "Create", "Be a remote, a gamepad or a name tag", Icon::Plus, rgb(45, 212, 191)) {}
  enum Page : uint8_t { MENU, SETUP, LIVE, WCARD } page = MENU;

  // what is saved
  String name[maker::KINDS];
  int talkMin = 10, steer = 0, cc = 1, channel = 1, major = 1, minor = 1, look = 0, tells = 4, ownNumber = 7, counter = 0;
  bool centre = true, beaconWeb = true, withBatt = true, withTemp = true, withNum = true;
  uint8_t uuid[16] = {};
  String url, words, cardName, cardPass;

  // where we are
  int sel = 0, kind = -1, setupFor = 0, demo = 0;
  art::SideList side;
  ui::List list;
  std::vector<uint8_t> rows;
  ui::TextEntry entry;
  bool editing = false, changed = false, dirty = false;
  Page setupBack = MENU;

  // a Bluetooth device at work
  int mode = 0, lastLink = 0, fakeLink = 0, part = 0;
  float turned = 0, shown = 0, swing = 0;    // knob angle, the one on screen, a slide moving in
  Glyph flash = art::NONE;
  uint32_t flashAt = 0, tapAt = 0, ringAt = 0, sentAt = 0, ledAt = 0;
  String said;
  bool down = false;                          // the knob key right now
  uint32_t keyAt = 0, rawAt = 0, fakeUntil = 0;
  int timer = 0, slideNo = 1, steerAt = 0, value = 64, drum = 0, noteOn = -1, taps = 0;
  uint32_t shootAt = 0, talkAt = 0, noteAt = 0, hatAt = 0, turnAt = 0;
  uint8_t hat = 0, packetNo = 0, heard = 0;
  uint32_t heardAt = 0;
  bool actions = false;                       // the little list of the clicker
  int turnSum = 0;
  struct Past { String what; uint32_t at; };
  std::vector<Past> past;
  maker::Packet aired;                        // what was last sent out

  int step = 0, cardOf = 0;                   // the code of the beacon is shown, and whose Wi-Fi is on the card
  bool showPass = false;

  uint16_t tint() const { return page == MENU ? color : LISTED[page == SETUP ? setupFor : page == LIVE ? max(kind, 0) : (int)CARD].color; }
  static const char* heading(int k) { return k == OWN ? "Name tag" : LISTED[k].title; }  // the long name does not fit up there
  int fps() override { return page == LIVE ? 40 : 30; }
  bool keepAwake() override { return maker::running() || demo; }

  // ------------------------------------------------------------ saved choices
  static String clean(const String& s, size_t most) {  // names go into QR codes and packets
    String o;
    for (char c : ui::ascii(s)) if (c >= ' ' && c != ':' && c != ';' && c != '"' && c != '\\' && o.length() < most) o += c;
    o.trim();
    return o;
  }
  static int nameMax(int k) { return k == BUTTON ? 14 : 20; }
  void load() {
    JsonDocument d;
    store::load(SAVED, d);
    for (int i = 0; i < maker::KINDS; i++) { name[i] = clean(d["names"][i] | "", nameMax(i)); if (!name[i].length() || (i == OWN && name[i] == "T-Kit Thing")) name[i] = NAMES[i]; }
    auto num = [&](const char* k, int def, int lo, int hi) { return constrain(d[k] | def, lo, hi); };
    talkMin = num("talk", 10, 1, 180); steer = num("steer", 0, 0, 2); cc = num("cc", 1, 0, 127); channel = num("channel", 1, 1, 16);
    major = num("major", 1, 0, 65535); minor = num("minor", 1, 0, 65535); look = num("look", 0, 0, maker::LOOK_N - 1);
    tells = num("tells", 4, 0, 4); ownNumber = num("own", 7, 0, 65535); counter = num("counter", 0, 0, 65535); sel = num("sel", 0, 0, ITEMS - 1);
    centre = d["centre"] | true; beaconWeb = d["web"] | true;
    withBatt = d["batt"] | true; withTemp = d["temp"] | true; withNum = d["num"] | true;
    url = clean2(d["url"] | "https://example.com", 60);
    words = clean2(d["words"] | "Hello from my desk", 27);
    cardName = clean2(d["card"] | "", 32); cardPass = clean2(d["cardpass"] | "", 63);
    String u = d["uuid"] | "";
    if (u.length() == 32) for (int i = 0; i < 16; i++) uuid[i] = strtol(u.substring(i * 2, i * 2 + 2).c_str(), nullptr, 16);
    else { esp_fill_random(uuid, 16); uuid[6] = (uuid[6] & 0x0F) | 0x40; uuid[8] = (uuid[8] & 0x3F) | 0x80; dirty = true; }
  }
  static String clean2(const String& s, size_t most) {
    String o;
    for (char c : ui::ascii(s)) if (c >= ' ' && o.length() < most) o += c;
    o.trim();
    return o;
  }
  void save() {
    if (!dirty || demo) return;
    dirty = false;
    JsonDocument d;
    for (int i = 0; i < maker::KINDS; i++) d["names"][i] = name[i];
    d["talk"] = talkMin; d["steer"] = steer; d["cc"] = cc; d["channel"] = channel; d["major"] = major; d["minor"] = minor;
    d["look"] = look; d["tells"] = tells; d["own"] = ownNumber; d["counter"] = counter; d["sel"] = sel;
    d["centre"] = centre; d["web"] = beaconWeb; d["batt"] = withBatt; d["temp"] = withTemp; d["num"] = withNum;
    d["url"] = url; d["words"] = words; d["card"] = cardName; d["cardpass"] = cardPass;
    char u[33];
    for (int i = 0; i < 16; i++) snprintf(u + i * 2, 3, "%02x", uuid[i]);
    d["uuid"] = u;
    store::save(SAVED, d);
  }

  // ------------------------------------------------------------ coming and going
  void enter() override {
    load();
    toMenu();
  }
  void exit() override {
    entry = ui::TextEntry();  // else "type" would still reach it after the app is closed
    stopAll();
    if (demo) endDemo();
    save();
    side = {}; list = {}; rows = {}; past = {}; aired = {};
    leds::off();
  }
  void background() override { maker::poll(); }  // also while something is being typed
  void stopAll() {
    if (noteOn >= 0) endNote();
    maker::stop();
    kind = -1;
    shootAt = 0;
    leds::off();
  }
  void endDemo() {
    demo = 0;
    dirty = false;
    load();
  }
  void toMenu() {
    if (demo) endDemo();
    page = MENU;
    kind = -1;
    side.clear();
    for (int i = 0; i < ITEMS; i++) side.rows.push_back({LISTED[i].title, "", LISTED[i].icon, LISTED[i].color, i == 0 ? "BLUETOOTH" : i == GUESTS ? "WI-FI" : nullptr});
    leds::off();
  }

  // ------------------------------------------------------------ Bluetooth: starting, and what goes out
  maker::Packet packet() {
    if (kind <= MIDI) return maker::forKeys((maker::Kind)kind, name[kind]);
    maker::Packet p;
    int batt = power.ok ? power.percent : -1;
    if (kind == SENSOR) return maker::forSensor(name[SENSOR], withBatt ? batt : -1, withTemp && power.ok ? power.tempC : NAN, withNum ? counter : -1);
    if (kind == BEACON) {
      p.connectable = false;
      p.ms = beaconWeb ? 250 : 100;
      p.advert = beaconWeb ? maker::webBeacon(url) : maker::iBeacon(uuid, major, minor);
      return p;
    }
    if (kind == OWN) return maker::forOwn(name[OWN], maker::LOOKS[look].code, tells == 4 ? words : String(), tells == 1 ? max(batt, 0) : -1, tells == 2 ? ownNumber : -1, tells == 3 ? url : String());
    return p;  // the button only sends when it is pressed
  }
  int link() { return !demo ? maker::link() : fakeLink == 1 && kind > MIDI ? 0 : fakeLink; }  // for those 1 only means: in the air
  void go(int k) {  // opens the page of a device. The beacon and the name tag wait for one more click
    kind = k;
    page = LIVE;
    mode = part = timer = steerAt = turnSum = taps = 0;
    turned = shown = swing = 0;
    slideNo = 1; value = 64; drum = 0; hat = 0; noteOn = -1;
    talkAt = shootAt = flashAt = heardAt = ringAt = 0;
    lastLink = 0;
    actions = down = false;
    said = "";
    past.clear();
    packetNo = esp_random();
    if (k != BEACON && k != OWN) onAir();
  }
  bool onAir() {
    if (demo) return true;
    maker::Packet p = packet();
    if (kind == BEACON && p.advert.empty()) { ui::toast("That address is too long", col::bad); return false; }
    bool ok = maker::start((maker::Kind)kind, name[kind], p);
    if (!ok) ui::toast("Bluetooth did not start", col::bad);
    sentAt = 0;
    aired = {};
    return ok;
  }
  void refresh(uint32_t every) {  // news for the sensor and the name tag
    if (demo || !maker::running() || millis() - sentAt < every) return;
    sentAt = millis();
    maker::Packet p = packet();
    if (p.advert == aired.advert && p.more == aired.more) return;
    if (aired.advert.size()) maker::send(p);
    aired = p;
    if (kind == SENSOR) maker::sensor(withBatt && power.ok ? power.percent : 0, withTemp && power.ok ? power.tempC : NAN, withNum ? counter : 0);
  }
  void show(Glyph g, const String& s) { flash = g; flashAt = millis(); said = s; }
  void remember(const String& s) { past.insert(past.begin(), {s, millis()}); if (past.size() > 4) past.pop_back(); }

  // ------------------------------------------------------------ what each device can do (knob and commands share these)
  bool press(const String& a, int n = 1) {
    static const struct { const char* id; uint16_t code; Glyph g; const char* say; } KEYS[] = {
        {"up", 0xE9, art::PLUS, "Louder"}, {"down", 0xEA, art::MINUS, "Softer"}, {"play", 0xCD, art::PLAY, "Play or pause"}, {"next", 0xB5, art::NEXT, "Next song"},
        {"previous", 0xB6, art::PREV, "Previous song"}, {"mute", 0xE2, art::MINUS, "Mute"}, {"photo", 0xE9, art::SHUTTER, "Click!"}, {"lock", 0x30, art::LOCK, "Lock"},
        {"brighter", 0x6F, art::SUN, "Brighter"}, {"darker", 0x70, art::SHADE, "Darker"}};
    if (kind == REMOTE) {
      for (auto& k : KEYS) if (a == k.id) {
        show(k.g, k.say);
        for (int i = 0; i < min(n, 8); i++) maker::media(k.code);
        return true;
      }
    }
    if (kind == SLIDES) {
      if (a == "next") { slideNo++; swing = 1; if (!talkAt) talkAt = millis(); show(art::NEXT, "Next"); maker::key(0x4E); return true; }
      if (a == "back") { if (slideNo > 1) slideNo--; swing = -1; show(art::PREV, "Back"); maker::key(0x4B); return true; }
      if (a == "start") { slideNo = 1; talkAt = millis(); show(art::PLAY, "Show started"); maker::key(0x3E); return true; }
      if (a == "end") { show(art::STOP, "Show ended"); maker::key(0x29); return true; }
      if (a == "black") { show(art::BLACK, "Black screen"); maker::key(0x37); return true; }
    }
    if (kind == BUTTON) {
      static const char* const IDS[] = {"press", "double", "triple", "long"};
      for (int i = 0; i < 4; i++) if (a == IDS[i]) { announce(i + 1, 0); return true; }
    }
    return false;
  }
  void announce(int event, int steps) {  // the smart button: one short message, sent for a second
    ringAt = millis();
    remember(steps ? "Turned " + String(steps < 0 ? "left " : "right ") + String(abs(steps)) : String(EVENTS[event - 1]));
    sfx::tone(steps ? 700 : 880 + event * 110, 40, 0.5f);
    if (demo) return;
    maker::Packet p;
    p.connectable = false;
    p.ms = 50;
    p.advert = maker::homeButton(name[BUTTON], packetNo++, power.ok ? power.percent : 100, event, constrain(steps, -127, 127));
    maker::send(p, 1000);
  }
  void endNote() { maker::midi(0x80 | (mode ? 9 : channel - 1), noteOn, 0); noteOn = -1; }
  void hit(int note) {
    if (noteOn >= 0) endNote();
    maker::midi(0x90 | (mode ? 9 : channel - 1), note, 100);
    noteOn = note;
    noteAt = ringAt = millis();
  }
  void sendPad() {
    int8_t x = steer == 0 ? steerAt * 127 / 100 : 0, y = steer == 2 ? -steerAt * 127 / 100 : 0;
    maker::pad(down ? 1 : 0, steer == 1 ? hat : 0, x, y);
  }

  // ------------------------------------------------------------ loop
  bool readKey(const Input& in) {  // the wheel, the gamepad and the pads need the key itself. true = it changed
    uint32_t t = millis();
    bool raw = !demo && !digitalRead(PIN_KNOB_KEY);
    if (raw) rawAt = t;
    if (!raw && t - rawAt > 900) {  // pressed by a command
      if (in.click) fakeUntil = t + 60;
      if (in.hold) fakeUntil = t + 800;
    }
    raw |= (int32_t)(fakeUntil - t) > 0;
    if (raw == down || t - keyAt < 12) return false;
    down = raw;
    keyAt = t;
    return true;
  }
  void loop(const Input& in) override {
    if (entry.handle(in)) return;
    switch (page) {
      case MENU: return menu(in);
      case SETUP: return setup(in);
      case LIVE: return live(in);
      case WCARD: return card(in);
    }
  }
  void menu(const Input& in) {
    if (in.back) return goHome();
    move(in, sel, ITEMS);
    if (in.turn) dirty = true;
    if (in.click || (in.hold && sel == GUESTS)) return startItem(sel);
    if (in.hold) openSetup(sel, MENU);
  }
  void startItem(int i) {
    sel = i;
    sfx::tick();
    if (i <= OWN) go(i);
    else if (i == CARD) { page = WCARD; showPass = false; cardOf = settings.ssid.length() ? 0 : 1; }
    else { save(); openApp("guests"); }
  }
  static void move(const Input& in, int& v, int n) {
    int was = v;
    v = constrain(v + in.turn, 0, max(0, n - 1));
    if (v != was) sfx::tick();
  }

  void live(const Input& in) {
    uint32_t t = millis();
    int l = link();
    if (l != lastLink) {
      if (l == 2) sfx::ok();
      if (l != 1 && lastLink != l && (l == 2 || lastLink == 2)) tell(l ? "connected" : "gone", name[kind], "");
      lastLink = l;
      noteActivity();
    }
    glow(l);
    if (in.any()) { tapAt = t; noteActivity(); }
    if (actions) return slideActions(in);
    if (in.back) {
      if (kind == REMOTE && shootAt) { shootAt = 0; return; }
      if (noteOn >= 0) endNote();
      maker::stop();
      save();
      return toMenu();
    }
    turned += in.turn * 15;
    switch (kind) {
      case REMOTE: remote_(in); break;
      case SLIDES:
        if (in.click) press("next");
        for (int i = 0; i < min(abs(in.turn), 5); i++) press(in.turn > 0 ? "next" : "back");
        if (in.hold) { actions = true; list.clear(); for (const char* s : {"Start the show (F5)", "End the show (Esc)", "Black screen", "Start the clock again", "How long is the talk"}) list.add(s); sfx::tick(); }
        break;
      case WHEEL:
        turned += in.turn * 3;  // 18 degrees a step
        if (readKey(in)) { maker::wheel(down, 0); if (down) ringAt = t; }
        for (int i = 0; i < min(abs(in.turn), 10); i++) maker::wheel(down, in.turn > 0 ? 180 : -180);
        break;
      case PAD:
        if (readKey(in) && down) ringAt = t;
        if (steer == 1) {
          if (in.turn) { hat = in.turn > 0 ? 3 : 7; hatAt = t; }
          else if (hat && t - hatAt > 70) hat = 0;
        } else {
          if (in.turn) { steerAt = constrain(steerAt + in.turn * 10, -100, 100); turnAt = t; }
          else if (centre && steerAt && (int32_t)(t - turnAt) > 450) { steerAt += steerAt > 0 ? -min(steerAt, 4) : min(-steerAt, 4); }  // lets go by itself
        }
        sendPad();
        break;
      case MIDI: midi(in); break;
      case BUTTON:
        if (in.click) { taps++; ringAt = t; turnAt = t; }
        if (taps && t - turnAt > 400) { announce(min(taps, 3), 0); taps = 0; }
        if (in.hold) announce(4, 0);
        if (in.turn) { turnSum += in.turn; hatAt = t; }
        if (turnSum && t - hatAt > 120) { announce(0, turnSum); turnSum = 0; }
        break;
      case SENSOR:
        if (in.turn || in.click) { counter = constrain(counter + in.turn + in.click, 0, 65535); dirty = true; if (in.click) { ringAt = t; sfx::tick(); } }
        if (in.hold) openSetup(SENSOR, LIVE);
        refresh(250);
        break;
      default:  // the beacon and the name tag
        if (in.click) toggle();
        if (in.hold) openSetup(kind, LIVE);
        if (kind == OWN) { move(in, part, maker::explain(packet()).size() + 1); refresh(1000); }
        else if (in.turn && beaconWeb) { step = !step; sfx::tick(); }
    }
    String s;
    if (maker::takeNote(s)) { remember(s); sfx::ok(); ringAt = t; ui::toast("Someone wrote: " + s, tint(), 4000); tell("written", "", s); }
  }
  bool onNow() { return demo ? fakeLink : maker::running(); }
  void toggle() {
    if (demo) fakeLink = !fakeLink;
    else if (maker::running()) maker::stop();
    else onAir();
    onNow() ? sfx::ok() : sfx::tick();
    leds::off();
  }
  void remote_(const Input& in) {
    uint32_t t = millis();
    if (in.hold) { mode = (mode + 1) % 4; shootAt = 0; flashAt = 0; sfx::tick(); if (mode == 3) ui::toast("Not every phone listens to this", tint(), 2200); }
    int n = abs(in.turn);
    if (mode == 0) { if (n) press(in.turn > 0 ? "up" : "down", n); if (in.click) press("play"); }
    if (mode == 1) { if (n) press(in.turn > 0 ? "next" : "previous"); if (in.click) press("play"); }
    if (mode == 3) { if (n) press(in.turn > 0 ? "brighter" : "darker", n); if (in.click) press("lock"); }
    if (mode != 2) return;
    if (n) { timer = constrain(timer + in.turn, 0, 2); sfx::tick(); }
    if (in.click) {
      if (shootAt) { shootAt = 0; sfx::tick(); return; }
      if (!timer) press("photo");
      else { shootAt = t + (timer == 1 ? 3000 : 10000); turnSum = -1; }
    }
    if (!shootAt) return;
    int left = ((int32_t)(shootAt - t) + 999) / 1000;
    if ((int32_t)(shootAt - t) <= 0) { shootAt = 0; press("photo"); sfx::tone(1600, 90, 0.6f); return; }
    if (left != turnSum) { turnSum = left; sfx::tone(left <= 3 ? 1100 : 800, 35, 0.5f); }
  }
  void slideActions(const Input& in) {
    int i = list.handle(in);
    if (in.back) { actions = false; return; }
    if (i < 0) return;
    actions = false;
    if (i == 0) press("start");
    if (i == 1) press("end");
    if (i == 2) press("black");
    if (i == 3) { talkAt = millis(); slideNo = 1; }
    if (i == 4) openSetup(SLIDES, LIVE);
  }
  void midi(const Input& in) {
    uint32_t t = millis();
    if (in.hold) { if (noteOn >= 0) endNote(); mode = !mode; sfx::tick(); return; }
    if (noteOn >= 0 && t - noteAt > 150) endNote();
    if (mode) {
      if (in.turn) drum = ((drum + in.turn) % 8 + 8) % 8;
      if (readKey(in) && down) hit(DRUMS[drum].note);
    } else {
      int was = value;
      value = constrain(value + in.turn * 2, 0, 127);
      if (in.click) value = 64;
      if (value != was) maker::midi(0xB0 | (channel - 1), cc, value);
    }
    int n = maker::heardNote();
    if (n >= 0) { heard = n; heardAt = t; }
  }
  void glow(int l) {  // the ring breathes while it waits and answers every touch
    uint32_t t = millis();
    if (t - ledAt < 40) return;
    ledAt = t;
    uint16_t c = tint();
    if (kind == REMOTE && shootAt) {
      int lit = constrain((int)((shootAt - t) * LED_COUNT / (timer == 1 ? 3000 : 10000)) + 1, 0, LED_COUNT);
      for (int i = 0; i < LED_COUNT; i++) leds::set(i, i < lit ? 255 : 0, i < lit ? 255 : 0, i < lit ? 255 : 0);
      return leds::show();
    }
    if (kind == SLIDES && talkAt && t - talkAt > talkMin * 60000UL) { leds::fill565(col::bad, (t / 500) % 2 ? 160 : 0); return leds::show(); }
    uint32_t since = min(t - tapAt, t - ringAt);
    int level = since < 260 ? 255 - since * 200 / 260 : l == 2 ? 50 : onNow() ? 30 + 28 * sinf(t / 500.0f) : 0;
    leds::fill565(c, max(level, 0));
    leds::show();
  }

  // ------------------------------------------------------------ set-up pages
  void openSetup(int what, Page back) {
    setupFor = what;
    setupBack = back;
    page = SETUP;
    changed = editing = false;
    list.clear();
    rows.clear();
    auto add = [&](std::initializer_list<uint8_t> r) { rows.insert(rows.end(), r); };
    if (what == SLIDES) add({TALK});
    if (what == PAD) add({STEERING, CENTRE});
    if (what == MIDI) add({CC, CHANNEL});
    if (what == BEACON) add({CALLS, beaconWeb ? URL : MAJOR});
    if (what == BEACON && !beaconWeb) add({MINOR});
    if (what == SENSOR) add({WITH_NUM, WITH_BATT, WITH_TEMP});
    if (what <= OWN && what != BEACON) add({NAME});
    if (what == OWN) { add({LOOK, TELLS}); if (tells == 2) add({NUMBER}); if (tells == 3) add({URL}); if (tells == 4) add({WORDS}); }
    if (what <= MIDI) add({PAIRED});
    if (what == CARD) add({CARDNAME, CARDPASS});
    values();
    sfx::tick();
  }
  int* number(uint8_t r, int& lo, int& hi) {  // rows that are changed by turning
    lo = 0;
    switch (r) {
      case TALK: lo = 1; hi = 180; return &talkMin;
      case STEERING: hi = 2; return &steer;
      case CC: hi = 127; return &cc;
      case CHANNEL: lo = 1; hi = 16; return &channel;
      case MAJOR: hi = 65535; return &major;
      case MINOR: hi = 65535; return &minor;
      case NUMBER: hi = 65535; return &ownNumber;
      case LOOK: hi = maker::LOOK_N - 1; return &look;
      case TELLS: hi = 4; return &tells;
    }
    return nullptr;
  }
  bool* yesNo(uint8_t r) { return r == CENTRE ? &centre : r == WITH_BATT ? &withBatt : r == WITH_TEMP ? &withTemp : r == WITH_NUM ? &withNum : nullptr; }
  void values() {
    static const char* const LABEL[] = {"Name", "Forget paired devices", "Length of the talk", "The knob is a", "Lets go by itself", "Knob controls", "Channel", "It calls out", "Web address", "Place number", "Spot number",
                                        "Tell the battery", "Tell the temperature", "Tell my count", "Shown as", "Also says", "Message", "Number", "Network name", "Password"};
    int keep = list.sel;
    list.items.clear();
    for (uint8_t r : rows) {
      String v;
      int lo, hi;
      if (int* n = number(r, lo, hi)) v = r == STEERING ? String(STEER[steer]) : r == LOOK ? String(maker::LOOKS[look].name) : r == TELLS ? String(SAYS[tells]) : r == TALK ? String(talkMin) + " min" : r == CC ? "No. " + String(cc) + (cc == 1 ? " (mod wheel)" : cc == 7 ? " (volume)" : cc == 10 ? " (pan)" : cc == 74 ? " (filter)" : "") : String(*n);
      else if (bool* b = yesNo(r)) v = *b ? "Yes" : "No";
      else if (r == NAME) v = name[setupFor];
      else if (r == PAIRED) { int n = demo ? 1 : maker::bonds((maker::Kind)setupFor); v = n ? String(n) : "none"; }
      else if (r == CALLS) v = beaconWeb ? "A web address" : "A place (iBeacon)";
      else if (r == URL) v = url;
      else if (r == WORDS) v = words;
      else if (r == CARDNAME) v = cardName;
      else if (r == CARDPASS) v = cardPass.length() ? "saved" : "none";
      list.add(LABEL[r], v);
    }
    list.sel = keep;
    if (editing) list.items[list.sel].value = "<  " + list.items[list.sel].value + "  >";
  }
  void setup(const Input& in) {
    if (editing) {
      int lo, hi;
      uint8_t r = rows[list.sel];
      int* n = number(r, lo, hi);
      if (in.turn && n) {
        int big = hi > 1000 && abs(in.turn) > 2 ? 10 : 1;
        *n = constrain(*n + in.turn * big, lo, hi);
        changed = dirty = true;
        sfx::tick();
      }
      if (in.click || in.back || in.hold) { editing = false; sfx::tick(); if (r == TELLS) { int s = list.sel; openSetup(setupFor, setupBack); list.sel = s; changed = true; } }
      return values();
    }
    if (in.back) {
      save();
      sfx::tick();
      if (setupBack != LIVE) {
        if (setupBack == MENU) toMenu(); else page = setupBack;
        return;
      }
      page = LIVE;
      if (changed && onNow() && !demo) onAir();  // a new name or packet needs a fresh start
      return;
    }
    int i = list.handle(in);
    if (i < 0) return;
    uint8_t r = rows[i];
    int lo, hi;
    if (number(r, lo, hi)) { editing = true; sfx::tick(); return values(); }
    if (bool* b = yesNo(r)) { *b = !*b; changed = dirty = true; sfx::tick(); return values(); }
    if (r == CALLS) { beaconWeb = !beaconWeb; dirty = true; openSetup(BEACON, setupBack); changed = true; return; }
    if (r == PAIRED) {
      if (demo) return;
      if (maker::running()) { ui::toast("Go back to the menu first", col::warn); return; }
      maker::forget((maker::Kind)setupFor);
      ui::toast("Forgotten. Remove it on the phone too", col::good, 2600);
      return values();
    }
    ask(r);
  }
  void ask(uint8_t r) {
    String was = r == NAME ? name[setupFor] : r == URL ? url : r == WORDS ? words : r == CARDNAME ? cardName : cardPass;
    int most = r == NAME ? nameMax(setupFor) : r == URL ? 60 : r == WORDS ? 27 : r == CARDPASS ? 63 : 32;
    entry.open(list.items[list.sel].label, was, most, [this, r](const String& s) {
      String why = set(r, s);
      if (why.length()) { ui::toast(why, col::bad, 2600); sfx::err(); }
      else changed = true;
      if (page == SETUP) values();
    });
  }
  String set(uint8_t r, const String& raw) {  // "" = fine
    String s = clean2(raw, 200);
    if (r == NAME) { s = clean(s, nameMax(setupFor)); if (!s.length()) return "A name needs a letter"; name[setupFor] = s; }
    else if (r == URL) {
      if (s.indexOf(' ') >= 0 || s.indexOf('.') < 1) return "That is not a web address";
      if (maker::webBeacon(s).empty()) return "Too long. Use a short link";
      url = s;
    }
    else if (r == WORDS) words = s.substring(0, 27);
    else if (r == CARDNAME) cardName = s.substring(0, 32);
    else if (r == CARDPASS) { if (s.length() && s.length() < 8) return "At least 8 characters"; cardPass = s.substring(0, 63); }
    dirty = true;
    return "";
  }

  void card(const Input& in) {
    if (in.back) return toMenu();
    if (in.turn) { int was = cardOf; cardOf = in.turn > 0; if (was != cardOf) { showPass = false; sfx::tick(); } }
    if (in.hold) return openSetup(CARD, WCARD);
    if (in.click && cardSsid().length()) { showPass = !showPass; sfx::tick(); }
  }

  // ------------------------------------------------------------ drawing
  void draw(TFT_eSprite& g) override {
    if (entry.active()) return entry.draw(g, tint());
    switch (page) {
      case MENU:
        ui::header(g, title, color);
        side.draw(g, sel, 168);
        art::poster(g, LISTED[sel].icon, LISTED[sel].color, LISTED[sel].what);
        return ui::footer(g, "Choose", sel >= BEACON ? "Open" : "Start", "Home", sel == GUESTS ? "" : "Set up");
      case SETUP:
        ui::header(g, heading(setupFor), tint());
        list.draw(g, tint(), ui::TOP + 2, ui::BOTTOM - ui::TOP - (setupFor == OWN ? 24 : 0));
        if (setupFor == OWN) ui::text(g, "Anyone nearby can read these", 160, 133, col::dim, 1, ui::C);
        return ui::footer(g, editing ? "Change" : "Move", editing ? "Done" : "Change", "Back");
      case LIVE: return drawLive(g);
      case WCARD: return drawCard(g);
    }
  }

  // ------------------------------------------------------------ drawing: Bluetooth devices
  void strip(TFT_eSprite& g) {  // one line at the bottom: is anybody there, and if not, how
    uint16_t c = tint();
    int l = link(), y = 131;
    bool quiet = kind >= BUTTON;
    String s;
    uint16_t dot = l == 2 ? col::good : l == 1 ? col::warn : c;
    if (l == 2) s = kind == SENSOR || kind == OWN ? "Somebody is reading it" : "Connected";
    else if (l == 1) s = "Say yes to pairing on the other side";
    else if (kind == BUTTON) s = maker::sending() || (demo && millis() - ringAt < 1000) ? "Sending ..." : "Home Assistant finds it by itself";
    else if (kind == SENSOR) s = "Home Assistant and scanner apps can see it";
    else if (kind == BEACON || kind == OWN) s = !onNow() ? "Off. Click to start" : "Scanner apps like nRF Connect show it";
    else s = String(LISTED[kind].how) + name[kind];
    if ((kind == BEACON || kind == OWN) && !onNow()) dot = col::dim;
    g.fillRoundRect(6, y, 308, 19, 6, col::panel);
    float f = (sinf(millis() / 300.0f) + 1) / 2;
    bool pulse = l != 2 && dot != col::dim && !(kind == BUTTON && !maker::sending());
    g.fillSmoothCircle(18, y + 9, 4, pulse ? ui::blend(col::panel, dot, 90 + 165 * f) : dot, col::panel);
    int right = 308;
    if (l && (demo || maker::signal())) { ui::bars(g, 280, y + 2, demo ? -58 : maker::signal(), col::good); right = 274; }
    ui::text(g, ui::fit(g, s, right - 30), 30, y + 1, quiet && l != 2 ? col::dim : col::text);
  }
  void drawLive(TFT_eSprite& g) {
    uint16_t c = tint();
    ui::ease(shown, turned, 60);
    if (actions) {
      ui::header(g, heading(kind), c);
      list.draw(g, c, ui::TOP + 2);
      return ui::footer(g, "Move", "Do it", "Close");
    }
    switch (kind) {
      case REMOTE: drawRemote(g, c); break;
      case SLIDES: drawSlides(g, c); break;
      case WHEEL: drawWheel(g, c); break;
      case PAD: drawPad(g, c); break;
      case MIDI: drawMidi(g, c); break;
      case BUTTON: drawButton(g, c); break;
      case SENSOR: drawSensor(g, c); break;
      case BEACON: drawBeacon(g, c); break;
      default: drawOwn(g, c);
    }
    ui::header(g, heading(kind), c);  // last: rings may run out behind it
    if (kind != OWN || part) strip(g);
  }
  void drawRemote(TFT_eSprite& g, uint16_t c) {
    constexpr int X = 88, Y = 78, R = 46;
    uint32_t age = millis() - flashAt;
    art::burst(g, X, Y, R - 2, R + 26, age, 500, c);
    art::dial(g, X, Y, R, shown, c);
    if (shootAt) {
      int ms = max<int32_t>(0, shootAt - millis()), all = timer == 1 ? 3000 : 10000;
      art::arc(g, X, Y, R + 3, 5, 0, 359.0f * ms / all, col::text);
      ui::text(g, String((ms + 999) / 1000), X, Y - 22, col::text, 4, ui::C);
    } else if (flashAt && age < 900) art::glyph(g, flash, X, Y, 36, ui::blend(col::panel2, c, age < 600 ? 255 : 255 - (age - 600) * 255 / 300), col::panel2);
    else if (MODES[mode].glyph) art::glyph(g, MODES[mode].glyph, X, Y, 34, c, col::panel2);
    else ui::icon(g, MODES[mode].icon, X, Y, 34, c, col::panel2);
    for (int i = 0; i < 4; i++) art::pill(g, 184, 28 + i * 25, 130, 23, MODES[i].icon, MODES[i].glyph, i == 2 && mode == 2 ? String(timer == 0 ? "Camera" : timer == 1 ? "Camera, 3 s" : "Camera, 10 s") : String(MODES[i].name), c, i == mode);
    ui::footer(g, MODES[mode].turn, shootAt ? "Cancel" : MODES[mode].click, "Stop", "Next mode");
  }
  void drawSlides(TFT_eSprite& g, uint16_t c) {
    ui::ease(swing, 0, 70);
    int off = swing * 150;
    g.setViewport(12, 28, 152, 98, false);
    g.fillRoundRect(22, 34, 134, 84, 6, col::panel);
    if (off) art::slide(g, 12 + off - (off > 0 ? 160 : -160), 32, 146, 88, max(1, slideNo - (off > 0 ? 1 : -1)), c);
    art::slide(g, 12 + off, 32, 146, 88, slideNo, c);
    g.resetViewport();
    uint32_t s = talkAt ? (millis() - talkAt) / 1000 : 0, all = talkMin * 60;
    float f = s / (float)all;
    uint16_t k = f >= 1 ? col::bad : f > 0.8f ? col::warn : col::good;
    g.drawSmoothArc(242, 78, 48, 41, 0, 360, col::panel2, col::bg);
    art::arc(g, 242, 78, 48, 7, 0, min(f, 1.0f) * 359, k);
    uint32_t left = s <= all ? all - s : s - all;
    char b[12];
    snprintf(b, sizeof b, "%s%u:%02u", s > all ? "+" : "", (unsigned)(left / 60), (unsigned)(left % 60));
    ui::text(g, b, 242, 62, f >= 1 ? col::bad : col::text, left >= 6000 ? 2 : 3, ui::C);
    ui::text(g, !talkAt ? "starts with you" : s > all ? "over time" : "to go", 242, 90, col::dim, 0, ui::C);
    ui::footer(g, "Back, next", "Next", "Stop", "More");
  }
  void drawWheel(TFT_eSprite& g, uint16_t c) {
    art::burst(g, 96, 78, 46, 74, millis() - ringAt, 450, c);
    art::dial(g, 96, 78, down ? 44 : 47, shown, c, down);
    if (down) ui::text(g, "pressed", 96, 70, col::text, 1, ui::C);
    ui::card(g, 184, 30, 130, 42, "TURNED", String((int)turned) + " degrees", c);
    ui::paragraph(g, "Hold it for the Windows wheel menu", 188, 80, 124, 3, col::dim);
    ui::footer(g, "Turn it", "Press it", "Stop");
  }
  void drawPad(TFT_eSprite& g, uint16_t c) {
    static float at_ = 0;
    ui::ease(at_, steerAt, 45);
    if (steer == 0) art::steering(g, 88, 78, 47, at_ * 1.35f, c, down);
    else if (steer == 1) art::cross(g, 88, 78, 44, hat == 3 ? 2 : hat == 7 ? 4 : 0, c);
    else {
      g.fillRoundRect(68, 30, 40, 96, 8, col::panel);
      int h = fabsf(at_) * 44 / 100;
      g.fillRoundRect(72, at_ > 0 ? 78 - h : 78, 32, max(h, 2), 4, at_ >= 0 ? c : col::bad);
      g.drawFastHLine(62, 78, 52, col::dim);
      g.fillRoundRect(62, 73 - at_ * 44 / 100, 52, 10, 4, col::text);
    }
    ui::text(g, STEER[steer], 184, 30, col::text, 1);
    if (steer != 1) {
      g.fillRoundRect(184, 52, 130, 12, 4, col::panel);
      int w = at_ * 63 / 100;
      g.fillRoundRect(w < 0 ? 249 + w : 249, 52, max(abs(w), 1), 12, 3, c);
      g.drawFastVLine(249, 49, 18, col::dim);
      ui::text(g, String(abs(steerAt)) + "%", 249, 68, col::dim, 1, ui::C);
    } else ui::paragraph(g, "Turning presses left and right", 184, 50, 128, 2, col::dim);
    uint16_t b = down ? c : col::panel2;
    art::burst(g, 206, 108, 16, 30, millis() - ringAt, 350, c);
    g.fillSmoothCircle(206, 108, 17, b, col::bg);
    ui::text(g, "A", 206, 100, down ? col::bg : col::text, 2, ui::C);
    ui::text(g, down ? "pressed" : "Click = A", 232, 100, down ? col::text : col::dim);
    ui::footer(g, steer == 0 ? "Steer" : steer == 1 ? "Left, right" : "Gas, brake", "A button", "Stop");
  }
  void drawMidi(TFT_eSprite& g, uint16_t c) {
    uint32_t t = millis();
    if (mode) {
      for (int i = 0; i < 8; i++) {
        int x = 8 + (i % 4) * 77, y = 30 + (i / 4) * 50;
        uint32_t age = i == drum && ringAt ? t - ringAt : 9999;
        uint16_t back = age < 300 ? ui::blend(c, col::panel2, age * 255 / 300) : i == drum ? ui::blend(col::panel, c, 80) : col::panel;
        g.fillRoundRect(x, y, 73, 46, 7, back);
        if (i == drum) g.drawRoundRect(x, y, 73, 46, 7, c);
        ui::text(g, DRUMS[i].name, x + 36, y + 15, i == drum ? col::text : col::dim, 1, ui::C);
      }
    } else {
      static float v = 64;
      ui::ease(v, value, 50);
      ui::gauge(g, 88, 82, 50, 9, v / 127, c, String(value), "");
      ui::card(g, 184, 30, 130, 42, "KNOB CONTROLS", "No. " + String(cc) + (cc == 1 ? ", mod wheel" : cc == 7 ? ", volume" : cc == 10 ? ", pan" : cc == 74 ? ", filter" : ""), c);
      bool now = heardAt && t - heardAt < 1500;
      static const char* const N[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
      ui::card(g, 184, 78, 130, 42, "NOTE FROM THE APP", heardAt ? String(N[heard % 12]) + String(heard / 12 - 1) : "none yet", now ? c : col::dim);
    }
    ui::footer(g, mode ? "Choose" : "Change", mode ? "Hit" : "To middle", "Stop", mode ? "Knob" : "Drum pads");
  }
  void drawButton(TFT_eSprite& g, uint16_t c) {
    uint32_t age = millis() - ringAt;
    constexpr int X = 88, Y = 78;
    if (ringAt) { art::burst(g, X, Y, 36, 78, age, 900, c); if (age > 150) art::burst(g, X, Y, 36, 78, age - 150, 900, c); }
    int in = ringAt && age < 160 ? 3 : 0;
    g.fillSmoothCircle(X, Y + 3, 38, ui::blend(col::bg, c, 90), col::bg);
    g.fillSmoothCircle(X, Y - 2 + in, 38, ui::blend(c, col::bg, in ? 40 : 0), col::bg);
    ui::icon(g, Icon::Home, X, Y - 2 + in, 34, col::bg, c);
    if (past.empty()) {
      ui::paragraph(g, "Click, double click, hold or turn it: each can start something in Home Assistant.", 184, 32, 128, 5, col::dim);
    } else for (size_t i = 0; i < past.size(); i++) {
      int y = 30 + i * 25;
      uint32_t s = (millis() - past[i].at) / 1000;
      g.fillRoundRect(184, y, 130, 22, 5, i ? col::panel : ui::blend(col::panel, c, 80));
      ui::text(g, ui::fit(g, past[i].what, 92), 191, y + 3, i ? col::dim : col::text);
      ui::text(g, s < 100 ? String(s) + "s" : String(s / 60) + "m", 309, y + 7, col::dim, 0, ui::R);
    }
    ui::footer(g, "Dimmer", "Press", "Stop", "Long press");
  }
  void drawSensor(TFT_eSprite& g, uint16_t c) {
    constexpr int X = 84, Y = 78;
    art::burst(g, X, Y, 44, 70, millis() - ringAt, 500, c);
    g.drawSmoothArc(X, Y, 48, 42, 0, 360, col::panel2, col::bg);
    int lap = counter % 100;
    if (withNum) {
      art::arc(g, X, Y, 48, 6, 0, lap * 3.6f, c);
      ui::text(g, String(counter), X, Y - (counter > 999 ? 16 : 28), col::text, counter > 999 ? 3 : 4, ui::C);
      ui::text(g, "my count", X, Y + 24, col::dim, 0, ui::C);
    } else ui::text(g, "count is off", X, Y - 4, col::dim, 0, ui::C);
    bool ok = power.ok || demo;
    ui::stat(g, 178, 29, 136, 47, "BATTERY", !withBatt ? "off" : ok ? String(power.percent) : "?", withBatt && ok ? "%" : "", c);
    ui::stat(g, 178, 80, 136, 47, "WARMTH INSIDE", !withTemp ? "off" : ok ? String(power.tempC, 1) : "?", withTemp && ok ? "C" : "", c);
    ui::footer(g, "Count", "Add 1", "Stop", "Set up");
  }
  void drawBeacon(TFT_eSprite& g, uint16_t c) {
    constexpr int X = 76, Y = 78;
    bool on = onNow(), code = beaconWeb && step;
    if (code) ui::qr(g, url.indexOf("://") > 0 ? url : "https://" + url, 24, 28, 100);
    else {
      if (on) art::ripples(g, X, Y, 24, 86, c);
      g.fillSmoothCircle(X, Y, 25, on ? c : col::panel2, col::bg);
      ui::icon(g, Icon::Radio, X, Y, 30, on ? col::bg : col::dim, on ? c : col::panel2);
    }
    ui::text(g, beaconWeb ? "WEB ADDRESS" : "PLACE (IBEACON)", 164, 32, col::dim, 0);
    if (beaconWeb) {
      ui::paragraph(g, url, 164, 44, 150, 2, col::text);
      ui::paragraph(g, code ? "This code works with every camera" : "Turn for a code that every camera can read", 164, 84, 150, 3, col::dim);
    } else {
      ui::text(g, "Place " + String(major), 164, 44, col::text, 2);
      ui::text(g, "Spot " + String(minor), 164, 64, col::text, 2);
      ui::paragraph(g, "Apps you teach these numbers know they are near", 164, 86, 150, 3, col::dim);
    }
    ui::footer(g, beaconWeb ? "Code" : "", on ? "Stop" : "Start", "Back", "Set up");
  }
  void drawOwn(TFT_eSprite& g, uint16_t c) {
    bool on = onNow();
    int l = link();
    maker::Packet p = packet();
    auto parts = maker::explain(p);
    part = constrain(part, 0, (int)parts.size());
    // the tag: who it is
    g.fillRoundRect(6, 28, 308, 38, 7, col::panel);
    g.fillSmoothCircle(28, 47, 15, ui::blend(col::panel, c, 70), col::panel);
    if (on) art::burst(g, 28, 47, 14, 19, millis() % 900, 900, c);
    ui::icon(g, maker::LOOKS[look].icon, 28, 47, 20, c, ui::blend(col::panel, c, 70));
    ui::text(g, ui::fit(g, name[OWN], 170, 2), 52, 30, col::text, 2);
    ui::text(g, String("shown as ") + maker::LOOKS[look].name, 52, 47, col::dim, 1);
    ui::text(g, l == 2 ? "BEING READ" : on ? "IN THE AIR" : "OFF", 306, 33, on ? col::good : col::dim, 0, ui::R);
    if (part) ui::text(g, String(p.advert.size() + p.more.size()) + " bytes", 306, 48, col::dim, 1, ui::R);
    ui::footer(g, part ? "Look inside" : "What it sends", on ? "Stop" : "Start", "Back", "Change");
    if (!part) {
      g.fillRoundRect(6, 69, 308, 20, 6, ui::blend(col::panel, c, on ? 60 : 25));
      int batt = power.ok || demo ? power.percent : 0;
      String m = tells == 4 ? words : tells == 3 ? url : tells == 2 ? "Number " + String(ownNumber) : tells == 1 ? "Battery " + String(batt) + "%" : String();
      ui::icon(g, Icon::Chat, 20, 79, 14, c, ui::blend(col::panel, c, on ? 60 : 25));
      ui::text(g, ui::fit(g, m.length() ? m : String("No message"), 268), 36, 71, m.length() ? col::text : col::dim);
      if (past.empty()) {
        ui::paragraph(g, !on ? "It is off. Click, and Bluetooth lists nearby show this name and message. It adds nothing to a phone and controls nothing."
                             : "See it with a scanner app on a phone, such as nRF Connect. The phone's own Bluetooth list mostly leaves it out. Others can write back.", 10, 95, 300, 3, col::dim);
        return;
      }
      ui::text(g, "OTHERS WROTE", 10, 94, col::dim, 0);
      for (int i = 0; i < min((int)past.size(), 2); i++) {
        uint32_t s = (millis() - past[i].at) / 1000;
        ui::text(g, ui::fit(g, past[i].what, 262), 10, 105 + i * 19, i ? col::dim : col::text);
        ui::text(g, s < 100 ? String(s) + "s" : String(s / 60) + "m", 310, 109 + i * 19, col::dim, 0, ui::R);
      }
      return;
    }
    const int now_ = part - 1;
    // its bytes: one box each, colored by what they mean
    for (int row = 0; row < 2; row++) {
      const maker::Bytes& b = row ? p.more : p.advert;
      for (size_t i = 0; i < 31; i++) {
        uint16_t k = col::panel;
        bool now = false;
        for (size_t n = 0; n < parts.size(); n++) if (parts[n].more == (bool)row && i >= parts[n].from && i < parts[n].from + parts[n].len) { now = (int)n == now_; k = ui::blend(col::bg, parts[n].color, now ? 255 : 90); }
        g.fillRoundRect(6 + i * 10, 70 + row * 13, 8, 10, 2, i < b.size() ? k : ui::blend(col::bg, col::panel, 130));
      }
    }
    {
      const maker::Part& q = parts[now_];
      const maker::Bytes& b = q.more ? p.more : p.advert;
      ui::text(g, q.title, 8, 98, q.color, 2);
      int x = 16 + ui::textW(g, q.title, 2);
      ui::text(g, ui::fit(g, q.words, 306 - x), x, 98, col::text);
      String hex;
      for (int i = q.from; i < q.from + q.len && hex.length() < 48; i++) { char h[4]; snprintf(h, 4, "%02X ", b[i]); hex += h; }
      ui::text(g, hex, 8, 118, col::dim, 0);
    }
  }

  // ------------------------------------------------------------ drawing: Wi-Fi
  String cardSsid() { return cardOf ? cardName : demo ? String("Home") : settings.ssid; }
  String cardWord() { return cardOf ? cardPass : demo ? String("sunny-kitchen-42") : settings.pass; }
  void drawCard(TFT_eSprite& g) {
    uint16_t c = tint();
    ui::header(g, "Wi-Fi card", c);
    String s = cardSsid(), p = cardWord();
    if (!s.length()) {
      ui::message(g, cardOf ? "No second network yet" : "No home Wi-Fi saved yet", cardOf ? "Hold the knob to type its name and password." : "Join it once in the Wi-Fi app,\nor turn the knob and type one yourself.", c);
      return ui::footer(g, "Other", "", "Back", "Type one");
    }
    if (!cardOf && !demo && settings.user.length()) {
      ui::message(g, "This Wi-Fi has a personal login", "A card would give your own login away.\nThe Extender shares it without that:\nCONNECT, Extender.", c);
      return ui::footer(g, "Other", "", "Back", "Type one");
    }
    ui::qr(g, net::joinCode(s, p), 8, 28, 120);
    ui::text(g, cardOf ? "TYPED IN" : "HOME WI-FI", 142, 31, c, 0);
    ui::text(g, ui::fit(g, ui::ascii(s), 172, 2), 142, 42, col::text, 2);
    ui::text(g, "PASSWORD", 142, 70, col::dim, 0);
    if (showPass) ui::paragraph(g, p.length() ? p : "None, it is open", 142, 81, 172, 2, col::text);
    else {
      for (int i = 0; i < 8; i++) g.fillSmoothCircle(147 + i * 11, 89, 3, col::dim, col::bg);
      ui::text(g, "click to see", 240, 81, col::dim);
    }
    ui::paragraph(g, "Point a phone's camera at it to join.", 142, 116, 172, 2, col::dim);
    ui::footer(g, "Other", showPass ? "Hide" : "Show", "Back", "Type one");
  }

  // ------------------------------------------------------------ commands
  void tell(const char* what, const String& who, const String& text) {
    if (demo || !cmd::listening()) return;
    JsonDocument d;
    d["event"] = id;
    d["what"] = what;
    if (who.length()) d["who"] = who;
    if (text.length()) d["text"] = text;
    cmd::event(d);
  }
  static int itemNamed(const String& s) { for (int i = 0; i < ITEMS; i++) if (s == LISTED[i].id) return i; return -1; }
  static String word(String& rest) {  // takes the first word off
    rest.trim();
    int i = rest.indexOf(' ');
    String w = i < 0 ? rest : rest.substring(0, i);
    rest = i < 0 ? "" : rest.substring(i + 1);
    rest.trim();
    return w;
  }
  const char* help() override {
    return "list | start <remote|slides|wheel|gamepad|midi|button|sensor|beacon|own> (own = a name tag: one device in Bluetooth lists with your name and message, it controls nothing) | stop | status | do <action> [n] (remote: up down play next previous mute photo lock brighter darker, slides: next back start end black, "
           "wheel: turn <n> press, gamepad: steer <-100..100> a, midi: cc <0-127> note <n> pad <1-8>, button: press double triple long turn <n>, sensor: count <n>) | name <kind> <text> | "
           "set <talk|steering|cc|channel|beacon|url|major|minor|looks|tells|text|number|count> <value> | preview (what is sent). start needs: open create. The guest network and its games are an app of their own: help guests";
  }
  void status() {
    JsonDocument d;
    d["ok"] = true;
    d["kind"] = kind >= 0 ? LISTED[kind].id : "none";
    if (kind >= 0) {
      d["name"] = name[kind];
      d["running"] = maker::running();
      d["sending"] = maker::sending();
      static const char* const L[] = {"nobody", "pairing", "connected"};
      d["link"] = L[link()];
      d["signal"] = maker::signal();
      d["address"] = maker::address();
      if (kind == SENSOR) d["count"] = counter;
      if (kind == SLIDES) { d["slide"] = slideNo; d["talk_s"] = talkAt ? (millis() - talkAt) / 1000 : 0; }
    }
    cmd::reply(d);
  }
  bool doIt(String a) {  // true = answered
    String what = word(a);
    int n = a.toInt();
    if (kind < 0 || page != LIVE) { cmd::error("no device is running, start one first: create start remote"); return true; }
    bool ok = press(what, 1);
    if (!ok && kind == WHEEL && what == "turn" && n) { ok = true; turned += 18 * n; for (int i = 0; i < min(abs(n), 20); i++) maker::wheel(false, n > 0 ? 180 : -180); }
    if (!ok && ((kind == WHEEL && what == "press") || (kind == PAD && what == "a"))) { ok = true; fakeUntil = millis() + 60; }
    if (!ok && kind == PAD && what == "steer") { ok = true; steerAt = constrain(n, -100, 100); turnAt = millis() + 1500; }
    if (!ok && kind == MIDI && what == "cc") { ok = true; value = constrain(n, 0, 127); maker::midi(0xB0 | (channel - 1), cc, value); }
    if (!ok && kind == MIDI && what == "note" && n > 0 && n < 128) { ok = true; hit(n); }
    if (!ok && kind == MIDI && what == "pad" && n >= 1 && n <= 8) { ok = true; if (noteOn >= 0) endNote(); mode = 1; drum = n - 1; hit(DRUMS[drum].note); }
    if (!ok && kind == BUTTON && what == "turn" && n) { ok = true; announce(0, n); }
    if (!ok && kind == SENSOR && what == "count") { ok = true; counter = constrain(n, 0, 65535); dirty = true; }
    if (!ok) { cmd::error("this device cannot do that, see help create"); return true; }
    JsonDocument d;
    d["ok"] = true;
    d["connected"] = link() == 2;
    if (kind <= MIDI && link() != 2) d["note"] = "nobody is connected, so nothing was sent";
    cmd::reply(d);
    return true;
  }
  bool setting(String a) {
    String k = word(a);
    int n = a.toInt();
    static const struct { const char* id; uint8_t row; int more; } NUM[] = {{"talk", TALK, 0}, {"steering", STEERING, 0}, {"cc", CC, 0}, {"channel", CHANNEL, 0}, {"major", MAJOR, 0}, {"minor", MINOR, 0}, {"tells", TELLS, 0}, {"number", NUMBER, 0}};
    bool ok = false;
    for (auto& s : NUM) if (k == s.id) {
      int lo, hi, *v = number(s.row, lo, hi);
      if (!a.length() || !isdigit(a[0]) || n < lo || n > hi) { cmd::error(k + " takes a number from " + String(lo) + " to " + String(hi)); return true; }
      *v = n;
      ok = dirty = true;
    }
    if (k == "count") { counter = constrain(n, 0, 65535); ok = dirty = true; }
    if (k == "beacon") { if (a != "web" && a != "place") { cmd::error("beacon takes web or place"); return true; } beaconWeb = a == "web"; ok = dirty = true; }
    if (k == "looks") {
      for (int i = 0; i < maker::LOOK_N; i++) if (String(maker::LOOKS[i].name).endsWith(a) && a.length() > 2) { look = i; ok = dirty = true; }
      if (!ok) { String all; for (int i = 0; i < maker::LOOK_N; i++) all += String(i ? ", " : "") + maker::LOOKS[i].name; cmd::error("looks takes one of: " + all); return true; }
    }
    if (!ok) {
      if (k == "network" || k == "password") { cmd::error("the guest network is an app of its own now: guests on <name><TAB><password>"); return true; }
      int r = k == "url" ? URL : k == "text" ? WORDS : -1;
      if (r < 0) return false;
      String why = set(r, a);
      if (why.length()) { cmd::error(why); return true; }
    }
    save();
    if (page == LIVE && maker::running() && (kind == OWN || kind == BEACON)) onAir();
    if (page == SETUP) values();
    cmd::ok();
    return true;
  }
  bool command(const String& verb, const String& args) override {
    bool open = isOpen(this);
    if (verb == "list") {
      JsonDocument d;
      d["ok"] = true;
      for (int i = 0; i < ITEMS; i++) { JsonObject o = d["items"].add<JsonObject>(); o["id"] = LISTED[i].id; o["title"] = LISTED[i].title; o["what"] = LISTED[i].what; if (open && i <= OWN) o["name"] = name[i]; }
      cmd::reply(d);
      return true;
    }
    if (verb == "status" && !open) { JsonDocument d; d["ok"] = true; d["kind"] = "none"; cmd::reply(d); return true; }
    static const char* const KNOWN[] = {"start", "stop", "status", "do", "name", "set", "preview", "demo"};
    bool known = false;
    for (auto k : KNOWN) known |= verb == k;
    if (!known) return false;
    if (!open) { cmd::error("open create first"); return true; }
    if (verb == "demo") return fakeIt(args.toInt());
    if (demo) toMenu();
    if (verb == "status") { status(); return true; }
    if (verb == "stop") { bool was = maker::running(); stopAll(); save(); toMenu(); if (was) cmd::ok(); else cmd::error("nothing was running"); return true; }
    if (verb == "start") {
      for (const char* g : {"guests", "guest", "board", "buzzer", "poll", "drop"}) if (args == g) { cmd::error("that is an app of its own now: guests on, then guests open " + String(g[0] == 'g' ? "board" : g)); return true; }
      int i = itemNamed(args);
      if (i < 0 || i == CARD) { cmd::error(i == CARD ? "the card is shown on the screen only: key click in the menu" : "start takes a name from create list"); return true; }
      stopAll();
      startItem(i);
      if (!((i < BEACON || onAir()) && maker::running())) { cmd::error("it did not start, try again"); return true; }
      status();
      return true;
    }
    if (verb == "do") return doIt(args);
    if (verb == "name") {
      String a = args;
      int i = itemNamed(word(a));
      if (i < 0 || i > OWN || !a.length()) { cmd::error("use: name <kind> <text>, for example name remote Sofa remote"); return true; }
      int was = setupFor;
      setupFor = i;
      String why = set(NAME, a);
      setupFor = was;
      save();
      if (why.length()) { cmd::error(why); return true; }
      JsonDocument d;
      d["ok"] = true;
      d["name"] = name[i];
      if (kind == i && maker::running()) d["note"] = "used from the next start on";
      cmd::reply(d);
      return true;
    }
    if (verb == "set") return setting(args);
    if (verb == "preview") {
      int was = kind;
      if (kind < 0) kind = OWN;
      maker::Packet p = packet();
      JsonDocument d;
      d["ok"] = true;
      d["kind"] = LISTED[kind].id;
      kind = was;
      for (int r = 0; r < 2; r++) { String h; for (uint8_t b : r ? p.more : p.advert) { char x[3]; snprintf(x, 3, "%02X", b); h += x; } d[r ? "more" : "advert"] = h; }
      for (auto& q : maker::explain(p)) { JsonObject o = d["parts"].add<JsonObject>(); o["what"] = q.title; o["words"] = q.words; o["bytes"] = q.len; }
      cmd::reply(d);
      return true;
    }
    return true;
  }

  // ------------------------------------------------------------ demo: invented data, nothing is sent
  static constexpr int DEMOS = 19;
  bool fakeIt(int n) {
    if (n < 1 || n > DEMOS) { cmd::error("demo takes 1 to " + String(DEMOS)); return true; }
    stopAll();
    save();
    toMenu();
    demo = n;
    fakeLink = 2;
    uint32_t t = millis();
    auto live_ = [&](int k) { go(k); lastLink = fakeLink; turned = shown = 40; };
    switch (n) {
      case 1: sel = OWN; page = MENU; break;
      case 2: live_(REMOTE); show(art::PLUS, ""); break;
      case 3: live_(REMOTE); mode = 2; timer = 2; shootAt = t + 7400; turnSum = 8; break;
      case 4: live_(SLIDES); slideNo = 7; talkAt = t - 6 * 60000UL - 12000; talkMin = 10; break;
      case 5: live_(WHEEL); turned = 126; break;
      case 6: live_(PAD); steer = 0; centre = false; steerAt = -40; break;
      case 7: live_(MIDI); value = 88; cc = 74; heard = 64; heardAt = t; break;
      case 8: live_(MIDI); mode = 1; drum = 2; ringAt = t; break;
      case 9: fakeLink = 0; live_(BUTTON); past = {{"Pressed twice", t - 2000}, {"Turned right 4", t - 31000}, {"Long press", t - 95000}}; ringAt = t; break;
      case 10: fakeLink = 0; live_(SENSOR); counter = 42; break;
      case 11: fakeLink = 1; live_(BEACON); beaconWeb = true; url = "https://example.com"; step = 0; break;
      case 12: fakeLink = 1; live_(OWN); name[OWN] = "Porch lamp"; look = 0; tells = 4; words = "Good evening!"; break;
      case 13: name[OWN] = "Porch lamp"; look = 0; tells = 4; words = "Good evening!"; openSetup(OWN, MENU); break;
      case 14: case 15: page = WCARD; cardOf = 0; showPass = n == 15; break;
      case 16: sel = GUESTS; page = MENU; break;
      case 17: fakeLink = 0; live_(OWN); name[OWN] = "Porch lamp"; look = 0; tells = 4; words = "Good evening!"; break;
      case 18: live_(OWN); name[OWN] = "Porch lamp"; look = 0; tells = 4; words = "Good evening!"; past = {{"Hello neighbor!", t - 4000}, {"Is the porch light on?", t - 190000}}; break;
      case 19: fakeLink = 1; live_(OWN); name[OWN] = "Porch lamp"; look = 0; tells = 4; words = "Good evening!"; part = 2; break;
    }
    JsonDocument d;
    d["ok"] = true;
    d["pages"] = DEMOS;
    cmd::reply(d);
    return true;
  }
};
}  // namespace
App* createApp() { static CreateApp a; return &a; }
