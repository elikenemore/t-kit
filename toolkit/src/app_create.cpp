// Create: Bluetooth devices this can pretend to be, and a Wi-Fi network of its own with a page for guests.
// The sending is in create_ble.cpp, the web page in create_web.cpp and create_page.h, the pictures in create_draw.h.
#include "apps.h"
#include "create_ble.h"
#include "create_draw.h"
#include "create_web.h"

namespace {
using art::Glyph;
enum Item : int8_t { REMOTE, SLIDES, WHEEL, PAD, MIDI, BUTTON, SENSOR, BEACON, OWN, GUEST, BOARD, BUZZER, POLL, DROP, CARD, ITEMS };  // the first nine are maker::Kind
struct Entry { const char *id, *title; Icon icon; uint16_t color; const char *what, *how; };
const Entry LISTED[ITEMS] = {
    {"remote", "Phone remote", Icon::Phone, rgb(56, 189, 248), "Volume, music and a camera button", "Phone: Bluetooth settings, "},
    {"slides", "Slides clicker", Icon::Tv, rgb(251, 146, 60), "Next slide, and a clock for your talk", "Laptop: Bluetooth settings, "},
    {"wheel", "Windows wheel", Icon::Knob, rgb(96, 165, 250), "A turning knob for a Windows PC", "PC: Bluetooth settings, add "},
    {"gamepad", "Gamepad", Icon::Game, rgb(167, 139, 250), "The knob is your steering wheel", "PC or Android: Bluetooth, "},
    {"midi", "MIDI knob", Icon::Music, rgb(244, 114, 182), "A knob and drum pads for music apps", "Inside your music app, pick "},
    {"button", "Smart button", Icon::Home, rgb(45, 212, 191), "Starts things in Home Assistant", ""},
    {"sensor", "Sensor", Icon::Sensor, rgb(74, 222, 128), "Sends battery, warmth and your count", ""},
    {"beacon", "Beacon", Icon::Radio, rgb(251, 191, 36), "Calls out a web address or a place", ""},
    {"own", "Your own device", Icon::Spark, rgb(232, 121, 249), "Your name, look and words", ""},
    {"guest", "Guest network", Icon::Wifi, rgb(34, 211, 238), "Your own little Wi-Fi with a page", ""},
    {"board", "Message board", Icon::Chat, rgb(250, 204, 21), "Guests leave notes on this screen", ""},
    {"buzzer", "Buzzer game", Icon::Star, rgb(248, 113, 113), "Every phone is a buzzer", ""},
    {"poll", "Quick poll", Icon::Chart, rgb(167, 139, 250), "Ask something and phones vote", ""},
    {"drop", "Text drop", Icon::Tag, rgb(96, 165, 250), "Hand links and texts around", ""},
    {"card", "Wi-Fi card", Icon::Key, rgb(74, 222, 128), "Guests scan it to join your Wi-Fi", ""}};
const char* const NAMES[] = {"T-Kit Remote", "T-Kit Clicker", "T-Kit Wheel", "T-Kit Gamepad", "T-Kit MIDI", "T-Kit Button", "T-Kit Sensor", "T-Kit Beacon", "T-Kit Thing"};
constexpr char SAVED[] = "/create.json";

struct Mode { const char* name; Icon icon; Glyph glyph; const char *turn, *click; };
const Mode MODES[] = {{"Volume", Icon::Speaker, art::NONE, "Volume", "Play"}, {"Music", Icon::Music, art::NONE, "Skip", "Play"}, {"Camera", Icon::Star, art::SHUTTER, "Timer", "Photo"}, {"Screen", Icon::Light, art::SUN, "Bright", "Lock"}};
struct PadDrum { uint8_t note; const char* name; };
const PadDrum DRUMS[] = {{36, "Kick"}, {38, "Snare"}, {42, "Hat"}, {46, "Open hat"}, {45, "Tom"}, {39, "Clap"}, {49, "Crash"}, {51, "Ride"}};
const char* const STEER[] = {"Steering wheel", "Arrows", "Gas pedal"};
const char* const SAYS[] = {"Nothing more", "Its battery", "A number", "A web address", "A short text"};
const char* const EVENTS[] = {"Pressed", "Pressed twice", "Pressed 3 times", "Long press"};

// The rows a set-up page can have
enum Row : uint8_t { NAME, PAIRED, TALK, STEERING, CENTRE, CC, CHANNEL, CALLS, URL, MAJOR, MINOR, WITH_BATT, WITH_TEMP, WITH_NUM, LOOK, TELLS, WORDS, NUMBER, NET, PASS, NEWPASS, CARDNAME, CARDPASS, QUESTION, ANSWER1, ANSWER2, ANSWER3, ANSWER4, NEWVOTE, TITLE, HELLO };

struct Side { String title, value; Icon icon; uint16_t color; const char* cap; };  // a row of the lists with a picture beside them

struct CreateApp : App {
  CreateApp() : App("create", "Create", "Make Bluetooth devices and Wi-Fi networks", Icon::Plus, rgb(45, 212, 191)) {}
  enum Page : uint8_t { MENU, SETUP, LIVE, HUB, JOIN, NOTES, GAME, VOTES, TEXTS, READ, PHONES, WELCOME, WCARD } page = MENU;

  // what is saved
  String name[maker::KINDS];
  int talkMin = 10, steer = 0, cc = 1, channel = 1, major = 1, minor = 1, look = 0, tells = 4, ownNumber = 7, counter = 0;
  bool centre = true, beaconWeb = true, withBatt = true, withTemp = true, withNum = true;
  uint8_t uuid[16] = {};
  String url, words, netName, netPass, cardName, cardPass;
  String airName, airPass;  // what the running network uses, a change counts from the next start

  // where we are
  int sel = 0, hubSel = 0, kind = -1, setupFor = 0, demo = 0;
  float scroll = NAN;
  std::vector<Side> side;
  ui::List list;
  std::vector<uint8_t> rows;
  ui::TextEntry entry;
  bool editing = false, changed = false, dirty = false;
  Page setupBack = MENU, afterJoin = HUB;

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

  // the guest network
  int step = 0, at = 0, readTop = 0, readLines = 0, cardOf = 0;
  bool showPass = false, askStop = false;
  float slideIn = 0, share[guest::OPTIONS] = {};
  uint32_t newAt = 0;
  uint16_t newColor = 0;
  std::vector<guest::Phone> crowd;
  uint32_t crowdAt = 0;

  uint16_t tint() const { return page == MENU ? color : page == SETUP ? LISTED[setupFor].color : page == LIVE ? LISTED[max(kind, 0)].color : page == WCARD ? LISTED[CARD].color : page == NOTES ? LISTED[BOARD].color : page == GAME ? LISTED[BUZZER].color : page == VOTES ? LISTED[POLL].color : page == TEXTS || page == READ ? LISTED[DROP].color : LISTED[GUEST].color; }
  int fps() override { return page == LIVE ? 40 : 30; }
  bool keepAwake() override { return maker::running() || guest::on() || demo; }

  // ------------------------------------------------------------ saved choices
  static String clean(const String& s, size_t most) {  // names go into QR codes and packets
    String o;
    for (char c : ui::ascii(s)) if (c >= ' ' && c != ':' && c != ';' && c != '"' && c != '\\' && o.length() < most) o += c;
    o.trim();
    return o;
  }
  static String flat(String s) { s.replace('\n', ' '); s.replace('\t', ' '); return ui::ascii(s); }
  static String lined(const String& s) {  // as ui::ascii, but new lines stay
    String o;
    for (int from = 0, nl; ; from = nl + 1) {
      nl = s.indexOf('\n', from);
      o += flat(nl < 0 ? s.substring(from) : s.substring(from, nl));
      if (nl < 0) return o;
      o += '\n';
    }
  }
  static String newPass() {  // easy to read out: no l, 1, o or 0
    static const char SET[] = "abcdefghjkmnpqrstuvwxyz23456789";
    String s;
    for (int i = 0; i < 10; i++) s += SET[esp_random() % (sizeof SET - 1)];
    return s;
  }
  static int nameMax(int k) { return k == BUTTON ? 14 : 20; }
  void load() {
    JsonDocument d;
    store::load(SAVED, d);
    for (int i = 0; i < maker::KINDS; i++) { name[i] = clean(d["names"][i] | "", nameMax(i)); if (!name[i].length()) name[i] = NAMES[i]; }
    auto num = [&](const char* k, int def, int lo, int hi) { return constrain(d[k] | def, lo, hi); };
    talkMin = num("talk", 10, 1, 180); steer = num("steer", 0, 0, 2); cc = num("cc", 1, 0, 127); channel = num("channel", 1, 1, 16);
    major = num("major", 1, 0, 65535); minor = num("minor", 1, 0, 65535); look = num("look", 0, 0, maker::LOOK_N - 1);
    tells = num("tells", 4, 0, 4); ownNumber = num("own", 7, 0, 65535); counter = num("counter", 0, 0, 65535); sel = num("sel", 0, 0, ITEMS - 1);
    centre = d["centre"] | true; beaconWeb = d["web"] | true;
    withBatt = d["batt"] | true; withTemp = d["temp"] | true; withNum = d["num"] | true;
    url = clean2(d["url"] | "https://example.com", 60);
    words = clean2(d["words"] | "Hello from my desk", 27);
    netName = clean(d["net"] | "T-Kit Guest", 31);
    netPass = clean2(d["pass"] | "", 32);
    if (netPass.length() < 8) { netPass = newPass(); dirty = true; }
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
    d["url"] = url; d["words"] = words; d["net"] = netName; d["pass"] = netPass; d["card"] = cardName; d["cardpass"] = cardPass;
    char u[33];
    for (int i = 0; i < 16; i++) snprintf(u + i * 2, 3, "%02x", uuid[i]);
    d["uuid"] = u;
    store::save(SAVED, d);
  }

  // ------------------------------------------------------------ coming and going
  void enter() override {
    load();
    guest::begin();
    toMenu();
  }
  void exit() override {
    entry = ui::TextEntry();  // else "type" would still reach it after the app is closed
    stopAll();
    if (demo) endDemo();
    save();
    guest::end();
    side = {}; list = {}; rows = {}; past = {}; crowd = {}; aired = {};
    leds::off();
  }
  void background() override { maker::poll(); guest::poll(); }  // also while something is being typed
  void stopAll() {
    if (noteOn >= 0) endNote();
    maker::stop();
    if (guest::on()) guest::close();
    kind = -1;
    shootAt = 0;
    leds::off();
  }
  void endDemo() {
    demo = 0;
    dirty = false;
    load();
    guest::end();
    guest::pretend(false);
    guest::begin();
  }
  void toMenu() {
    if (demo) endDemo();
    page = MENU;
    kind = -1;
    scroll = NAN;
    askStop = false;
    side.clear();
    for (int i = 0; i < ITEMS; i++) side.push_back({LISTED[i].title, "", LISTED[i].icon, LISTED[i].color, i == 0 ? "BLUETOOTH" : i == GUEST ? "WI-FI" : nullptr});
    leds::off();
  }
  void toHub() {
    page = HUB;
    scroll = NAN;
    askStop = false;
    side.clear();
    auto add = [&](const char* t, Icon i, uint16_t c) { side.push_back({t, "", i, c, nullptr}); };
    add("Join", Icon::Wifi, LISTED[GUEST].color);
    for (int i = BOARD; i <= DROP; i++) add(LISTED[i].title, LISTED[i].icon, LISTED[i].color);
    add("Welcome page", Icon::Home, rgb(251, 146, 60));
    add("Who is here", Icon::Phone, rgb(74, 222, 128));
    add("Name, password", Icon::Gear, col::dim);
    add("Switch it off", Icon::Door, col::bad);
  }
  bool netUp() { return guest::on() || demo; }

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
  void go(int k) {  // opens the page of a device. Beacons and your own device wait for one more click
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
  void refresh(uint32_t every) {  // news for the sensor and your own device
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
    news();
    switch (page) {
      case MENU: return menu(in);
      case SETUP: return setup(in);
      case LIVE: return live(in);
      default: return network(in);
    }
  }
  void menu(const Input& in) {
    if (in.back) return goHome();
    move(in, sel, ITEMS);
    if (in.turn) dirty = true;
    if (in.hold) {
      if (sel == CARD || sel <= OWN || sel == GUEST || sel == POLL) openSetup(sel, MENU);
      else openSetup(GUEST, MENU);
    }
    if (in.click) startItem(sel);
  }
  void startItem(int i) {
    sel = i;
    sfx::tick();
    if (i <= OWN) go(i);
    else if (i == CARD) { page = WCARD; showPass = false; cardOf = settings.ssid.length() ? 0 : 1; }
    else openNet(i);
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
      default:  // beacon and your own device
        if (in.click) toggle();
        if (in.hold) openSetup(kind, LIVE);
        if (kind == OWN) { int n = maker::explain(packet()).size(); move(in, part, n); refresh(1000); }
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
    if (what == GUEST) add({NET, PASS, NEWPASS, TITLE, HELLO});
    if (what == CARD) add({CARDNAME, CARDPASS});
    if (what == POLL) add({QUESTION, ANSWER1, ANSWER2, ANSWER3, ANSWER4, NEWVOTE});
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
                                        "Tell the battery", "Tell the temperature", "Tell my count", "Looks like", "Also tells", "The text", "The number", "Network name", "Password", "Make a new password", "Network name", "Password",
                                        "Question", "Answer 1", "Answer 2", "Answer 3", "Answer 4", "Start the vote again", "Welcome title", "Welcome text"};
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
      else if (r == NET) v = netName;
      else if (r == PASS) v = netPass;
      else if (r == CARDNAME) v = cardName;
      else if (r == CARDPASS) v = cardPass.length() ? "saved" : "none";
      else if (r >= QUESTION && r <= HELLO && r != NEWVOTE && guest::st()) {
        guest::Lock l;
        guest::State& s = *guest::st();
        v = ui::ascii(r == QUESTION ? s.question : r == TITLE ? s.title : r == HELLO ? s.hello : r - ANSWER1 < s.optionN ? s.options[r - ANSWER1] : "");
      }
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
        if (setupFor == GUEST && guest::on() && (netName != airName || netPass != airPass)) ui::toast("A new name counts from the next start", col::dim, 2600);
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
    if (r == NEWPASS) { netPass = newPass(); changed = dirty = true; sfx::ok(); return values(); }
    if (r == NEWVOTE) { guest::ask(question().c_str(), {}); ui::toast("All votes cleared"); sfx::ok(); return; }
    ask(r);
  }
  String question() { guest::Lock l; return guest::st()->question; }
  void ask(uint8_t r) {
    String was = r == NAME ? name[setupFor] : r == URL ? url : r == WORDS ? words : r == NET ? netName : r == PASS ? netPass : r == CARDNAME ? cardName : r == CARDPASS ? cardPass : list.items[list.sel].value;
    int most = r == NAME ? nameMax(setupFor) : r == URL ? 60 : r == WORDS ? 27 : r == NET ? 31 : r == PASS ? 32 : r == CARDPASS ? 63 : r == QUESTION ? 80 : r == HELLO ? 200 : 32;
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
    else if (r == NET) { s = clean(s, 31); if (!s.length()) return "A name needs a letter"; netName = s; }
    else if (r == PASS) { if (s.length() < 8) return "At least 8 characters"; netPass = s.substring(0, 32); }
    else if (r == CARDNAME) cardName = s.substring(0, 32);
    else if (r == CARDPASS) { if (s.length() && s.length() < 8) return "At least 8 characters"; cardPass = s.substring(0, 63); }
    else if (guest::st()) {
      guest::Lock l;
      guest::State& g = *guest::st();
      if (r == TITLE) guest::copy(g.title, sizeof g.title, s.c_str());
      else if (r == HELLO) guest::copy(g.hello, sizeof g.hello, s.c_str());
      else if (r == QUESTION) guest::copy(g.question, sizeof g.question, s.c_str());
      else {
        int i = r - ANSWER1;
        if (s.length()) { i = min(i, g.optionN); guest::copy(g.options[i], sizeof g.options[i], s.c_str()); if (i == g.optionN) g.optionN++; }
        else if (i < g.optionN && g.optionN > 2) { memmove(g.options[i], g.options[i + 1], sizeof g.options[0] * (g.optionN - i - 1)); g.optionN--; for (auto& p : g.players) p.vote = -1; }
      }
      guest::touched(!demo);
      return "";
    }
    dirty = true;
    return "";
  }

  // ------------------------------------------------------------ the guest network
  bool openNet(int what) {
    guest::Act a = what == BOARD ? guest::BOARD : what == BUZZER ? guest::BUZZER : what == POLL ? guest::POLL : what == DROP ? guest::DROP : guest::WELCOME;
    if (!guest::st()) { ui::toast("Not enough memory", col::bad); return false; }
    askStop = false;
    guest::show(a);
    afterJoin = what == BOARD ? NOTES : what == BUZZER ? GAME : what == POLL ? VOTES : what == DROP ? TEXTS : HUB;
    if (!guest::on()) { airName = netName; airPass = netPass; }
    if (!demo && !guest::open(netName, netPass)) { ui::toast("The network did not start", col::bad); sfx::err(); return false; }
    maker::stop();
    hubSel = a == guest::WELCOME ? 0 : what - GUEST;
    step = 0;
    page = JOIN;
    crowdAt = 0;
    sfx::ok();
    return true;
  }
  void closeNet() {
    if (!demo) { guest::close(); save(); }
    toMenu();
  }
  void goTo(Page p) {
    page = p;
    at = 0;
    slideIn = 0;
    guest::Lock l;
    if (p == NOTES) at = max(0, guest::st()->noteN - 1);
  }
  void news() {  // what the phones did
    if (demo || !guest::on()) return;
    if (millis() - crowdAt > 1500) {
      size_t was = crowd.size();
      crowd = guest::phones();
      crowdAt = millis();
      if (crowd.size() > was) { sfx::tone(880, 40, 0.5f); noteActivity(); }
    }
    guest::Event e;
    while (guest::nextEvent(e)) {
      static const char* const WHAT[] = {"name", "note", "buzz", "vote", "text"};
      String who = ui::ascii(e.who), text = ui::ascii(e.text);
      tell(WHAT[e.what], who, text);
      noteActivity();
      newAt = millis();
      newColor = guest::COLORS[e.color & 7];
      if (e.what == guest::Event::NAME) ui::toast(who + " is here", newColor);
      if (e.what == guest::Event::NOTE) {
        if (page == NOTES) { guest::Lock l; at = guest::st()->noteN - 1; slideIn = 1; }
        else ui::toast(who + ": " + text, newColor, 2600);
        sfx::ok();
      }
      if (e.what == guest::Event::TEXT) { if (page != TEXTS) ui::toast(who + " left a text", newColor); sfx::ok(); }
      if (e.what == guest::Event::VOTE) sfx::tone(990, 30, 0.4f);
      if (e.what == guest::Event::BUZZ) { sfx::tone(660, 90, 0.8f); sfx::tone(990, 160, 0.8f); if (page != GAME) page = GAME; }
    }
    if (millis() - ledAt < 40) return;
    ledAt = millis();
    uint32_t age = millis() - newAt;
    guest::Round r = guest::st()->round;
    if (r == guest::BUZZED) { guest::Lock l; if (guest::st()->buzzN) leds::fill565(guest::COLORS[guest::st()->players[guest::st()->order[0]].color & 7], 220); }
    else if (r == guest::OPEN) { leds::fill(0, 0, 0); leds::set(millis() / 90 % LED_COUNT, 255, 255, 255); }
    else leds::fill565(newColor, newAt && age < 700 ? 200 - age * 200 / 700 : 0);
    leds::show();
  }
  const String& onName() { return demo || !guest::on() ? netName : airName; }
  const String& onPass() { return demo || !guest::on() ? netPass : airPass; }
  int here() { return demo ? 3 : crowd.size(); }

  void network(const Input& in) {
    if (demo && in.back) return toMenu();
    guest::State* s = guest::st();
    if (page == WCARD) {
      if (in.back) return toMenu();
      if (in.turn) { int was = cardOf; cardOf = in.turn > 0; if (was != cardOf) { showPass = false; sfx::tick(); } }
      if (in.hold) return openSetup(CARD, WCARD);
      if (in.click && cardSsid().length()) { showPass = !showPass; sfx::tick(); }
      return;
    }
    if (askStop) {  // are you sure?
      if (in.click) return closeNet();
      if (in.back || in.hold) { askStop = false; sfx::tick(); }
      return;
    }
    switch (page) {
      case HUB: {
        move(in, hubSel, side.size());
        if (in.back) { if (here()) { askStop = true; sfx::tick(); return; } return closeNet(); }
        if (!in.click) return;
        sfx::tick();
        if (hubSel == 0) { page = JOIN; step = 0; afterJoin = HUB; }
        if (hubSel >= 1 && hubSel <= 4) { guest::show((guest::Act)hubSel); static const Page TO[] = {NOTES, GAME, VOTES, TEXTS}; goTo(TO[hubSel - 1]); }
        if (hubSel == 5) { guest::show(guest::WELCOME); page = WELCOME; }
        if (hubSel == 6) { page = PHONES; list.clear(); }
        if (hubSel == 7) openSetup(GUEST, HUB);
        if (hubSel == 8) { if (here()) askStop = true; else closeNet(); }
        return;
      }
      case JOIN:
        if (in.back) return toHub();
        if (in.turn) { int was = step; step = in.turn > 0; if (was != step) sfx::tick(); }
        if (in.click) { sfx::tick(); if (!step) step = 1; else if (afterJoin == HUB) toHub(); else goTo(afterJoin); }
        return;
      case NOTES: {
        if (in.back) return toHub();
        int n = s->noteN;
        int was = at;
        move(in, at, n);
        if (at != was) slideIn = at > was ? 1 : -1;
        if (in.click) entry.open("Your note", "", 200, [this](const String& t) { if (t.length()) { guest::addNote("Host", t.c_str(), 6); guest::Lock l; at = guest::st()->noteN - 1; slideIn = 1; } });
        if (in.hold && n) { guest::removeNote(at); at = constrain(at, 0, max(0, n - 2)); ui::toast("Note removed", col::dim); }
        return;
      }
      case GAME: {
        if (in.back) return toHub();
        guest::Round r = s->round;
        if (in.click) {
          if (r == guest::CLOSED) { guest::openBuzzers(); sfx::tone(1320, 120, 0.7f); }
          else if (r == guest::OPEN) { guest::Lock l; s->round = guest::CLOSED; guest::touched(false); sfx::tick(); }
          else point(true);
        }
        if (in.hold) {
          if (r == guest::BUZZED) point(false);
          else if (r == guest::CLOSED) { guest::Lock l; for (auto& p : s->players) p.score = 0; guest::touched(false); ui::toast("All back to zero"); }
        }
        return;
      }
      case VOTES:
        if (in.back) return toHub();
        if (in.click) { guest::ask(question().c_str(), {}); ui::toast("New vote"); sfx::ok(); }
        if (in.hold) openSetup(POLL, VOTES);
        return;
      case TEXTS: {
        if (in.back) return toHub();
        int n = s->textN;
        list.items.clear();
        { guest::Lock l; for (int i = n - 1; i >= 0; i--) list.add(flat(String(s->texts[i].data).substring(0, 60)), ui::ascii(s->texts[i].name)); }
        int i = list.handle(in);
        if (in.hold && n) { guest::removeText(n - 1 - list.sel); ui::toast("Text removed", col::dim); }
        else if (i >= 0) { at = n - 1 - i; readTop = 0; step = 0; page = READ; sfx::tick(); }
        return;
      }
      case READ: {
        if (in.back) { page = TEXTS; return; }
        readTop = constrain(readTop + in.turn, 0, max(0, readLines - 7));
        if (in.click) { step = !step; sfx::tick(); }
        return;
      }
      case PHONES: if (in.back || in.click) toHub(); return;
      case WELCOME:
        if (in.back) return toHub();
        if (in.click || in.hold) { setupFor = GUEST; list.clear(); rows = {(uint8_t)(in.click ? TITLE : HELLO)}; values(); ask(rows[0]); }
        return;
      default: return;
    }
  }
  void point(bool right) {
    String who = ui::ascii(guest::judge(right));
    if (right) { sfx::tone(880, 80, 0.7f); sfx::tone(1320, 160, 0.7f); ui::toast("One point for " + who); }
    else { sfx::err(); if (who.length()) ui::toast(who + " is next", col::warn); }
  }

  // ------------------------------------------------------------ drawing: lists with a picture beside them
  void sideList(TFT_eSprite& g, int at_, int w) {
    constexpr int H = 24, CAP = 17;
    int y = 0, selY = 0, total = 0;
    for (size_t i = 0; i < side.size(); i++) { if (side[i].cap) total += CAP; if ((int)i == at_) selY = total; total += H; }
    int view = ui::BOTTOM - ui::TOP;
    float want = constrain(selY - (view - H) / 2, 0, max(0, total - view));
    ui::ease(scroll, want, 70);
    g.setViewport(0, ui::TOP, w + 10, view, false);  // wide lines go astray in a viewport with its own zero
    y = ui::TOP - lroundf(scroll);
    for (size_t i = 0; i < side.size(); i++) {
      if (side[i].cap) { ui::text(g, side[i].cap, 10, y + 5, col::dim, 0); g.drawFastHLine(14 + ui::textW(g, side[i].cap, 0), y + 8, 60, col::panel2); y += CAP; }
      if (y > ui::TOP - H && y < ui::BOTTOM) {
        bool on = (int)i == at_;
        uint16_t back = on ? ui::blend(col::panel, side[i].color, 80) : col::bg;
        if (on) { g.fillRoundRect(4, y, w, H - 2, 5, back); g.fillRoundRect(4, y, 4, H - 2, 2, side[i].color); }
        ui::icon(g, side[i].icon, 22, y + 11, 16, on ? side[i].color : ui::blend(col::dim, side[i].color, 150), back);
        int vw = side[i].value.length() ? ui::text(g, side[i].value, w - 4, y + 3, on ? col::text : col::dim, 1, ui::R) + 6 : 0;
        ui::text(g, ui::fit(g, side[i].title, w - 44 - vw), 38, y + 3, on ? col::text : ui::blend(col::dim, col::text, 120));
      }
      y += H;
    }
    g.resetViewport();
    int th = max(12, view * view / total);
    if (total > view) g.fillRoundRect(w + 8, ui::TOP + (view - th) * constrain(scroll / (total - view), 0.0f, 1.0f), 3, th, 1, col::panel2);
  }
  void poster(TFT_eSprite& g, Icon i, uint16_t c, const String& s, bool rings = true) {  // the picture on the right
    g.fillRoundRect(184, 28, 132, 120, 8, col::panel);
    g.setViewport(184, 28, 132, 66, false);
    if (rings) for (int k = 0; k < 2; k++) {
      float f = fmodf(millis() / 2600.0f + k / 2.0f, 1);
      int r = 24 + 40 * f;
      g.drawSmoothArc(250, 62, r, r - 2, 0, 360, ui::blend(col::panel, c, 170 * (1 - f)), col::panel);
    }
    g.fillSmoothCircle(250, 62, 24, ui::blend(col::panel, c, 60), col::panel);
    ui::icon(g, i, 250, 62, 32, c, ui::blend(col::panel, c, 60));
    g.resetViewport();
    ui::paragraph(g, s, 192, 95, 118, 3, col::text);
  }

  void draw(TFT_eSprite& g) override {
    if (entry.active()) return entry.draw(g, tint());
    switch (page) {
      case MENU:
        ui::header(g, title, color);
        sideList(g, sel, 168);
        poster(g, LISTED[sel].icon, LISTED[sel].color, LISTED[sel].what);
        return ui::footer(g, "Choose", sel == CARD || sel == BEACON || sel == OWN ? "Open" : "Start", "Home", "Set up");
      case SETUP:
        ui::header(g, setupFor == GUEST ? "Guest network" : LISTED[setupFor].title, tint());
        list.draw(g, tint(), ui::TOP + 2, ui::BOTTOM - ui::TOP);
        return ui::footer(g, editing ? "Change" : "Move", editing ? "Done" : "Change", "Back");
      case LIVE: return drawLive(g);
      case WCARD: return drawCard(g);
      default: return drawNet(g);
    }
  }

  // ------------------------------------------------------------ drawing: Bluetooth devices
  void strip(TFT_eSprite& g) {  // one line at the bottom: is anybody there, and if not, how
    uint16_t c = tint();
    int l = link(), y = 131;
    bool quiet = kind == BUTTON || kind == BEACON || kind == OWN || kind == SENSOR;
    String s;
    uint16_t dot = l == 2 ? col::good : l == 1 ? col::warn : c;
    if (l == 2) s = kind == SENSOR || kind == OWN ? "Somebody is reading it" : "Connected";
    else if (l == 1) s = "Say yes to pairing on the other side";
    else if (kind == BUTTON) s = maker::sending() || (demo && millis() - ringAt < 1000) ? "Sending ..." : "Home Assistant finds it by itself (BTHome)";
    else if (kind == SENSOR) s = "Home Assistant and scanner apps can see it";
    else if (kind == BEACON || kind == OWN) s = !onNow() ? "Not in the air yet. Click to start" : kind == OWN ? "In the air. Scanner apps show it" : "Calling. Scanner apps can show it";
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
      ui::header(g, LISTED[kind].title, c);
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
    ui::header(g, LISTED[kind].title, c);  // last: rings may run out behind it
    strip(g);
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
      ui::paragraph(g, "Click once, twice or three times, hold it or turn it. Each can start something else.", 184, 32, 128, 5, col::dim);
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
    maker::Packet p = packet();
    auto parts = maker::explain(p);
    part = constrain(part, 0, max(0, (int)parts.size() - 1));
    // who it is
    g.fillRoundRect(6, 28, 308, 38, 7, col::panel);
    g.fillSmoothCircle(28, 47, 15, ui::blend(col::panel, c, 70), col::panel);
    if (on) art::burst(g, 28, 47, 14, 19, millis() % 900, 900, c);
    ui::icon(g, maker::LOOKS[look].icon, 28, 47, 20, c, ui::blend(col::panel, c, 70));
    ui::text(g, ui::fit(g, name[OWN], 170, 2), 52, 30, col::text, 2);
    ui::text(g, String("looks like ") + maker::LOOKS[look].name, 52, 47, col::dim, 1);
    ui::text(g, on ? "IN THE AIR" : "PREVIEW", 306, 33, on ? col::good : col::dim, 0, ui::R);
    ui::text(g, String(p.advert.size() + p.more.size()) + " bytes", 306, 48, col::dim, 1, ui::R);
    // its bytes: one box each, colored by what they mean
    for (int row = 0; row < 2; row++) {
      const maker::Bytes& b = row ? p.more : p.advert;
      for (size_t i = 0; i < 31; i++) {
        uint16_t k = col::panel;
        bool now = false;
        for (size_t n = 0; n < parts.size(); n++) if (parts[n].more == (bool)row && i >= parts[n].from && i < parts[n].from + parts[n].len) { now = (int)n == part; k = ui::blend(col::bg, parts[n].color, now ? 255 : 90); }
        g.fillRoundRect(6 + i * 10, 70 + row * 13, 8, 10, 2, i < b.size() ? k : ui::blend(col::bg, col::panel, 130));
      }
    }
    if (parts.size()) {
      const maker::Part& q = parts[part];
      const maker::Bytes& b = q.more ? p.more : p.advert;
      ui::text(g, q.title, 8, 98, q.color, 2);
      int x = 16 + ui::textW(g, q.title, 2);
      ui::text(g, ui::fit(g, q.words, 306 - x), x, 98, col::text);
      String hex;
      for (int i = q.from; i < q.from + q.len && hex.length() < 48; i++) { char h[4]; snprintf(h, 4, "%02X ", b[i]); hex += h; }
      ui::text(g, hex, 8, 118, col::dim, 0);
    }
    ui::footer(g, "Look inside", on ? "Stop" : "Start", "Back", "Change");
  }

  // ------------------------------------------------------------ drawing: Wi-Fi
  static String wifiCode(const String& ssid, const String& pass) {
    auto esc = [](const String& s) { String o; for (char c : s) { if (strchr("\\;,:\"", c)) o += '\\'; o += c; } return o; };
    return pass.length() ? "WIFI:T:WPA;S:" + esc(ssid) + ";P:" + esc(pass) + ";;" : "WIFI:T:nopass;S:" + esc(ssid) + ";;";
  }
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
    ui::qr(g, wifiCode(s, p), 8, 28, 120);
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
  void people(TFT_eSprite& g, int x, int y) {  // small phones, one for each guest
    for (int i = 0; i < min(here(), 8); i++) {
      g.fillRoundRect(x - 5 + i * 16, y - 9, 11, 18, 2, guest::COLORS[i]);
      g.fillRect(x - 3 + i * 16, y - 6, 7, 11, col::bg);
    }
  }
  void drawNet(TFT_eSprite& g) {
    uint16_t c = tint();
    guest::State* s = guest::st();
    if (!s) return ui::message(g, title, "Not enough memory", c);
    if (askStop) {
      ui::header(g, "Guest network", c);
      ui::message(g, "Switch it off?", String(here()) + (here() == 1 ? " phone is" : " phones are") + " on it right now.\nNotes and texts are kept.", col::warn);
      return ui::footer(g, "", "Switch off", "Keep it");
    }
    guest::Lock l;  // the phones wait these few milliseconds
    switch (page) {
      case HUB: {
        ui::header(g, onName(), c);
        side[1].value = s->noteN ? String(s->noteN) : "";
        side[4].value = s->textN ? String(s->textN) : "";
        side[6].value = String(here());
        sideList(g, hubSel, 168);
        if (hubSel == 0) ui::qr(g, wifiCode(onName(), onPass()), 188, 28, 122);
        else {
          static const char* const WHAT[] = {"", "", "", "", "", "What people see first", "Phones on your network now", "Change them, or make new ones", "Everyone is sent away, notes stay"};
          bool live = hubSel <= 4 ? s->act == hubSel : hubSel == 5 && s->act == guest::WELCOME;
          poster(g, side[hubSel].icon, side[hubSel].color, hubSel <= 4 ? LISTED[GUEST + hubSel].what : WHAT[hubSel], live);
          if (live) { g.fillRoundRect(190, 33, 50, 13, 4, ui::blend(col::panel, col::good, 80)); ui::text(g, "ON NOW", 215, 36, col::good, 0, ui::C); }
        }
        return ui::footer(g, "Choose", "Open", "Switch off");
      }
      case JOIN: {
        ui::header(g, onName(), c);
        ui::qr(g, step ? String("http://192.168.4.1") : wifiCode(onName(), onPass()), 8, 28, 120);
        for (int i = 0; i < 2; i++) {
          bool on = i == step;
          g.fillSmoothCircle(150, 38 + i * 20, 8, on ? c : col::panel2, col::bg);
          ui::text(g, String(i + 1), 150, 34 + i * 20, on ? col::bg : col::dim, 0, ui::C);
          ui::text(g, i ? "Open the page" : "Join the Wi-Fi", 164, 30 + i * 20, on ? col::text : col::dim);
        }
        if (step) {
          ui::text(g, "ADDRESS", 142, 74, col::dim, 0);
          ui::text(g, "192.168.4.1", 142, 84, col::text, 2);
          ui::paragraph(g, "It often opens by itself.", 142, 106, 172, 1, col::dim);
        } else {
          ui::text(g, "PASSWORD", 142, 74, col::dim, 0);
          if (ui::textW(g, onPass(), 2) <= 172) {
            ui::text(g, onPass(), 142, 84, col::text, 2);
            ui::text(g, "No internet behind it", 142, 106, col::dim);
          } else ui::paragraph(g, onPass(), 142, 85, 172, 2, col::text);  // all of it, somebody has to type it
        }
        if (here()) people(g, 150, 137);
        else { ui::spinner(g, 150, 137, 6, c); ui::text(g, "waiting for a phone", 164, 129, col::dim); }
        return ui::footer(g, "Step", step ? "Go on" : "Next step", "Menu");
      }
      case NOTES: {
        ui::header(g, "Message board", c);
        if (!s->noteN) {
          ui::message(g, "No notes yet", "Notes from the phones show up here.\nClick to write the first one yourself.", c);
          return ui::footer(g, "", "Write", "Menu");
        }
        at = constrain(at, 0, s->noteN - 1);
        ui::ease(slideIn, 0, 80);
        const guest::Note& n = s->notes[at];
        uint16_t k = guest::COLORS[n.color & 7], paper = ui::blend(col::panel, k, 45);
        int x = 10 + slideIn * 320;
        g.fillRoundRect(x + 6, 33, 296, 96, 8, col::panel);  // the notes behind it
        g.fillRoundRect(x, 29, 300, 97, 8, paper);
        g.fillRoundRect(x, 29, 5, 97, 2, k);
        ui::text(g, ui::fit(g, ui::ascii(n.name), 190, 2), x + 14, 33, k, 2);
        uint32_t m = (millis() - n.at) / 60000;
        ui::text(g, m < 1 ? "just now" : m < 60 ? String(m) + " min ago" : String(m / 60) + " h ago", x + 292, 38, col::dim, 0, ui::R);
        ui::paragraph(g, ui::ascii(n.text), x + 14, 53, 278, 4, col::text);
        int dots = s->noteN, w = min(8, 280 / dots);
        for (int i = 0; i < dots; i++) g.fillRoundRect(160 - dots * w / 2 + i * w, 138, w - 3, 5, 2, i == at ? k : col::panel2);
        return ui::footer(g, "Flip", "Write", "Menu", "Remove");
      }
      case GAME: return drawGame(g, *s, c);
      case VOTES: {
        ui::header(g, "Quick poll", c);
        int all = 0, best = 0;
        for (int i = 0; i < s->optionN; i++) { int v = guest::votes(i); all += v; best = max(best, v); }
        ui::text(g, ui::fit(g, ui::ascii(s->question), 304, 2), 8, 28, col::text, 2);
        int h = s->optionN > 3 ? 22 : 26;
        for (int i = 0; i < s->optionN; i++) {
          int v = guest::votes(i), y = 50 + i * (h + 2);
          uint16_t k = guest::COLORS[i];
          ui::ease(share[i], all ? v / (float)all : 0, 160);
          g.fillRoundRect(8, y, 304, h, 5, col::panel);
          if (share[i] > 0.01f) g.fillRoundRect(8, y, max(8, (int)(304 * share[i])), h, 5, ui::blend(col::panel, k, v == best ? 150 : 90));
          g.fillRoundRect(8, y, 4, h, 2, k);
          ui::text(g, ui::fit(g, ui::ascii(s->options[i]), 220), 20, y + h / 2 - 8);
          ui::text(g, String(v), 304, y + h / 2 - 8, v && v == best ? col::text : col::dim, 1, ui::R);
        }
        if (s->optionN < 4) ui::text(g, all ? String(all) + (all == 1 ? " vote" : " votes") : String("Waiting for the first vote"), 8, 134, col::dim);
        return ui::footer(g, "", "New vote", "Menu", "Edit");
      }
      case TEXTS:
        ui::header(g, "Text drop", c);
        if (!s->textN) { ui::message(g, "Nothing here yet", "Links and texts from the phones land here.\nEveryone on this Wi-Fi can read them.", c); return ui::footer(g, "", "", "Menu"); }
        list.draw(g, c, ui::TOP + 2);
        return ui::footer(g, "Move", "Read", "Menu", "Remove");
      case READ: {
        at = constrain(at, 0, max(0, s->textN - 1));
        const guest::Text& t = s->texts[at];
        ui::header(g, "From " + ui::ascii(t.name), c);
        bool code = step && t.len <= 180 && ui::qr(g, t.data, 100, 28, 120);
        if (step && !code) ui::message(g, "Too long for a code", "Phones on this Wi-Fi can copy it\nfrom the page.", c);
        if (!step) {
          readLines = ui::paragraph(g, lined(t.data), 10, 29, 292, 7, col::text, readTop);
          if (readLines > 7) { int th = 120 * 7 / readLines; g.fillRoundRect(SCREEN_W - 7, 28 + (120 - th) * readTop / (readLines - 7), 3, th, 1, c); }
        }
        return ui::footer(g, readLines > 7 && !step ? "Scroll" : "", step ? "Text" : "As a code", "Back");
      }
      case PHONES: {
        ui::header(g, "Who is here", c);
        list.items.clear();
        static const char* const FAKE[] = {"Mia", "Sam", "Robin"};
        if (demo) for (int i = 0; i < 3; i++) { list.addSignal(FAKE[i], i ? "" : "3 points", -44 - i * 13); list.setIcon(Icon::Phone); }
        else for (auto& p : crowd) {
          String who = "A phone", score;
          for (auto& q : s->players) if (q.key[0] && q.ip == p.ip && p.ip) { who = ui::ascii(q.name); if (q.score) score = String(q.score) + (q.score == 1 ? " point" : " points"); }
          list.addSignal(who, score.length() ? score : who == "A phone" ? "has no name yet" : "", p.rssi);
          list.setIcon(Icon::Phone);
        }
        if (list.items.empty()) ui::message(g, "Nobody yet", "Show them the code under Join.", c);
        else list.draw(g, c, ui::TOP + 2);
        return ui::footer(g, "", "OK", "Menu");
      }
      case WELCOME:
        ui::header(g, "Welcome page", rgb(251, 146, 60));
        g.fillRoundRect(92, 28, 136, 120, 10, col::panel2);  // how it looks on a phone
        g.fillRoundRect(97, 34, 126, 108, 5, col::bg);
        g.fillRoundRect(97, 34, 126, 13, 4, col::panel);
        g.fillRoundRect(192, 37, 26, 7, 3, guest::COLORS[0]);
        ui::text(g, ui::fit(g, ui::ascii(s->title), 112, 2), 104, 51, col::text, 2);
        ui::paragraph(g, ui::ascii(s->hello), 104, 72, 114, 4, col::dim);
        return ui::footer(g, "", "Title", "Menu", "Text");
      default: return;
    }
  }
  void drawGame(TFT_eSprite& g, guest::State& s, uint16_t c) {
    ui::header(g, "Buzzer game", c);
    constexpr int X = 74, Y = 84;
    int first = s.buzzN ? s.order[0] : 0;
    uint16_t k = s.round == guest::BUZZED ? guest::COLORS[s.players[first].color & 7] : s.round == guest::OPEN ? col::good : col::panel2;
    if (s.round == guest::OPEN) art::ripples(g, X, Y, 38, 66, k, 2, 1000);
    if (s.round == guest::BUZZED) art::burst(g, X, Y, 40, 74, millis() - newAt, 700, k);
    g.fillSmoothCircle(X, Y + 4, 40, ui::blend(col::bg, k, 90), col::bg);
    g.fillSmoothCircle(X, Y - 1, 40, k, col::bg);
    if (s.round == guest::BUZZED) ui::icon(g, Icon::Star, X, Y - 1, 40, col::bg, k);
    else ui::text(g, s.round == guest::OPEN ? "GO!" : "READY?", X, Y - (s.round == guest::OPEN ? 13 : 9), s.round == guest::OPEN ? col::bg : col::text, s.round == guest::OPEN ? 3 : 2, ui::C);
    int y = 30;
    if (s.round == guest::BUZZED) {
      ui::text(g, ui::fit(g, ui::ascii(s.players[first].name), 164, 3), 148, y, k, 3);
      ui::text(g, "was first", 148, y + 28, col::dim);
      for (int i = 1; i < min(s.buzzN, 4); i++) {
        const guest::Player& p = s.players[s.order[i]];
        int ry = 82 + (i - 1) * 21;
        g.fillSmoothCircle(156, ry + 8, 4, guest::COLORS[p.color & 7], col::bg);
        ui::text(g, ui::fit(g, ui::ascii(p.name), 84), 168, ry, col::text);
        ui::text(g, "+" + String(s.late[i] / 1000.0f, 2) + " s", 312, ry, col::dim, 1, ui::R);
      }
      return ui::footer(g, "", "Right", "Menu", "Wrong");
    }
    int ids[guest::PLAYERS], n = 0;
    for (int i = 0; i < guest::PLAYERS; i++) if (s.players[i].key[0]) ids[n++] = i;
    std::sort(ids, ids + n, [&](int a, int b) { return s.players[a].score > s.players[b].score; });
    if (!n) ui::paragraph(g, "Nobody is playing yet. Let the phones join and open the page, then ask your question.", 148, 32, 164, 5, col::dim);
    else ui::text(g, s.round == guest::OPEN ? "WHO IS FIRST?" : "POINTS", 148, y, col::dim, 0);
    for (int i = 0; i < min(n, 5); i++) {
      const guest::Player& p = s.players[ids[i]];
      int ry = 41 + i * 21;
      g.fillRoundRect(148, ry, 166, 19, 5, col::panel);
      g.fillRoundRect(148, ry, 4, 19, 2, guest::COLORS[p.color & 7]);
      ui::text(g, ui::fit(g, ui::ascii(p.name), 110), 160, ry + 1, p.out ? col::dim : col::text);
      ui::text(g, String(p.score), 306, ry + 1, guest::COLORS[p.color & 7], 1, ui::R);
    }
    ui::footer(g, "", s.round == guest::OPEN ? "Close" : "Open buzzers", "Menu", s.round == guest::OPEN ? "" : "Zero");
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
  static std::vector<String> split(const String& s) {  // at |
    std::vector<String> out;
    for (int from = 0; from <= (int)s.length();) {
      int i = s.indexOf('|', from);
      if (i < 0) i = s.length();
      String p = s.substring(from, i);
      p.trim();
      out.push_back(p);
      from = i + 1;
    }
    return out;
  }
  const char* help() override {
    return "list | start <remote|slides|wheel|gamepad|midi|button|sensor|beacon|own|guest|board|buzzer|poll|drop> | stop | status | do <action> [n] (remote: up down play next previous mute photo lock brighter darker, slides: next back start end black, "
           "wheel: turn <n> press, gamepad: steer <-100..100> a, midi: cc <0-127> note <n> pad <1-8>, button: press double triple long turn <n>, sensor: count <n>) | name <kind> <text> | "
           "set <talk|steering|cc|channel|beacon|url|major|minor|looks|tells|text|number|count|network|password> <value> | preview | notes | note <text> | texts | text <n> | clear <notes|texts|scores|votes> | "
           "ask <question>|<a>|<b> | buzz <open|close|right|wrong> | people | welcome <title>|<text>. start needs: open create";
  }
  void status() {
    JsonDocument d;
    d["ok"] = true;
    d["kind"] = kind >= 0 ? LISTED[kind].id : guest::on() ? "guest" : "none";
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
    if (guest::on()) {
      static const char* const A[] = {"welcome", "board", "buzzer", "poll", "drop"};
      d["network"] = onName();
      d["password"] = onPass();
      d["page"] = "http://192.168.4.1";
      d["phones"] = here();
      guest::Lock l;
      d["shows"] = A[guest::st()->act];
      d["notes"] = guest::st()->noteN;
      d["texts"] = guest::st()->textN;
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
      int r = k == "url" ? URL : k == "text" ? WORDS : k == "network" ? NET : k == "password" ? PASS : -1;
      if (r < 0) return false;
      String why = set(r, a);
      if (why.length()) { cmd::error(why); return true; }
      if (guest::on() && (r == NET || r == PASS)) { save(); JsonDocument d; d["ok"] = true; d["note"] = "used from the next start on"; cmd::reply(d); return true; }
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
    static const char* const KNOWN[] = {"start", "stop", "status", "do", "name", "set", "preview", "notes", "note", "texts", "text", "clear", "ask", "buzz", "people", "welcome", "demo"};
    bool known = false;
    for (auto k : KNOWN) known |= verb == k;
    if (!known) return false;
    if (!open) { cmd::error("open create first"); return true; }
    guest::State* s = guest::st();
    if (verb == "demo") return fakeIt(args.toInt());
    if (demo) toMenu();
    if (verb == "status") { status(); return true; }
    if (verb == "stop") { bool was = maker::running() || guest::on(); stopAll(); save(); toMenu(); if (was) cmd::ok(); else cmd::error("nothing was running"); return true; }
    if (verb == "start") {
      int i = itemNamed(args);
      if (i < 0 || i == CARD) { cmd::error(i == CARD ? "the card is shown on the screen only: key click in the menu" : "start takes a name from create list"); return true; }
      if (i <= OWN || !guest::on()) stopAll();  // the phones stay on when only the page changes
      startItem(i);
      bool ok = i <= OWN ? (i < BEACON || onAir()) && maker::running() : guest::on();
      if (!ok) { cmd::error("it did not start, try again"); return true; }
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
    if (!s) { cmd::error("not enough memory for the guest page"); return true; }
    if (verb == "note") { if (!args.length()) { cmd::error("use: note <text>"); return true; } guest::addNote("Host", args.c_str(), 6); if (page == NOTES) goTo(NOTES); cmd::ok(); return true; }
    if (verb == "ask") {
      auto p = split(args);
      if (p.size() < 3 || p.size() > 5) { cmd::error("use: ask <question>|<answer>|<answer>, with 2 to 4 answers"); return true; }
      String q = p[0];
      p.erase(p.begin());
      guest::ask(q.c_str(), p);
      cmd::ok();
      return true;
    }
    if (verb == "welcome") {
      auto p = split(args);
      if (args.length() && p.size() <= 2) { set(TITLE, p[0]); if (p.size() == 2) set(HELLO, p[1]); cmd::ok(); }
      else cmd::error("use: welcome <title>|<text>");
      return true;
    }
    if (verb == "buzz") {
      if (!guest::on() || s->act != guest::BUZZER) { cmd::error("the buzzer game is not running: create start buzzer"); return true; }
      if (args == "open") { guest::openBuzzers(); cmd::ok(); }
      else if (args == "close") { { guest::Lock l; s->round = guest::CLOSED; guest::touched(false); } cmd::ok(); }
      else if (args == "right" || args == "wrong") {
        if (s->round != guest::BUZZED) { cmd::error("nobody has pressed yet"); return true; }
        JsonDocument d;
        d["ok"] = true;
        String w = ui::ascii(guest::judge(args == "right"));
        d[args == "right" ? "point_for" : "next"] = w;
        cmd::reply(d);
      } else cmd::error("use: buzz open, close, right or wrong");
      return true;
    }
    if (verb == "clear") {
      guest::Lock l;
      if (args == "notes") s->noteN = 0;
      else if (args == "texts") s->textN = 0;
      else if (args == "scores") for (auto& p : s->players) p.score = 0;
      else if (args == "votes") for (auto& p : s->players) p.vote = -1;
      else { cmd::error("clear takes notes, texts, scores or votes"); return true; }
      guest::touched();
      cmd::ok();
      return true;
    }
    JsonDocument d;
    d["ok"] = true;
    {
      guest::Lock l;
      if (verb == "notes") { d["notes"].to<JsonArray>(); for (int i = 0; i < s->noteN; i++) { JsonObject o = d["notes"].add<JsonObject>(); o["from"] = ui::ascii(s->notes[i].name); o["text"] = ui::ascii(s->notes[i].text); } }
      if (verb == "texts") { d["texts"].to<JsonArray>(); for (int i = 0; i < s->textN; i++) { JsonObject o = d["texts"].add<JsonObject>(); o["n"] = i + 1; o["from"] = ui::ascii(s->texts[i].name); o["size"] = s->texts[i].len; o["start"] = flat(String(s->texts[i].data).substring(0, 60)); } }
      if (verb == "text") {
        int i = args.toInt() - 1;
        if (i < 0 || i >= s->textN) { cmd::error("no text with that number, see create texts"); return true; }
        d["from"] = ui::ascii(s->texts[i].name);
        d["text"] = lined(s->texts[i].data);
      }
      if (verb == "people") {
        d["phones"] = here();
        d["people"].to<JsonArray>();
        for (auto& p : s->players) if (p.key[0]) { JsonObject o = d["people"].add<JsonObject>(); o["name"] = ui::ascii(p.name); o["score"] = p.score; if (p.vote >= 0) o["vote"] = ui::ascii(s->options[p.vote]); }
      }
    }
    cmd::reply(d);
    return true;
  }

  // ------------------------------------------------------------ demo: invented data, nothing is sent
  static constexpr int DEMOS = 26;
  bool fakeIt(int n) {
    if (n < 1 || n > DEMOS) { cmd::error("demo takes 1 to " + String(DEMOS)); return true; }
    stopAll();
    save();
    toMenu();
    guest::save();
    guest::pretend(true);
    demo = n;
    fakeLink = 2;
    uint32_t t = millis();
    auto live_ = [&](int k) { go(k); lastLink = fakeLink; turned = shown = 40; };
    if (n >= 14 && n <= 23) crowdFake();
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
      case 12: fakeLink = 1; live_(OWN); name[OWN] = "Porch lamp"; look = 0; tells = 4; words = "Good evening!"; part = 2; break;
      case 13: name[OWN] = "Porch lamp"; look = 0; tells = 4; words = "Good evening!"; openSetup(OWN, MENU); break;
      case 14: hubSel = 1; toHub(); break;
      case 15: page = JOIN; step = 0; break;
      case 16: goTo(NOTES); break;
      case 17: page = GAME; guest::st()->round = guest::OPEN; break;
      case 18: page = GAME; newAt = t; { auto& s = *guest::st(); s.round = guest::BUZZED; s.buzzN = 3; s.order[0] = 1; s.order[1] = 0; s.order[2] = 2; s.late[1] = 120; s.late[2] = 430; } break;
      case 19: page = VOTES; break;
      case 20: page = TEXTS; list.clear(); break;
      case 21: page = READ; at = 1; step = readTop = 0; break;
      case 22: page = PHONES; list.clear(); break;
      case 23: page = WELCOME; break;
      case 24: case 25: page = WCARD; cardOf = 0; showPass = n == 25; break;
      case 26: sel = BUZZER; page = MENU; break;
    }
    netFake();
    JsonDocument d;
    d["ok"] = true;
    d["pages"] = DEMOS;
    cmd::reply(d);
    return true;
  }
  void netFake() { if (demo >= 14 && demo <= 23) { netName = "T-Kit Guest"; netPass = "sunny42day"; } }
  void crowdFake() {
    guest::State& s = *guest::st();
    s.noteN = s.textN = 0;
    s.act = guest::BOARD;
    guest::addNote("Robin", "Best pancakes ever. Can I have the recipe?", 2);
    guest::addNote("Mia", "Thank you for having us! The dog says hello too.", 0);
    guest::Lock l;
    static const char* const WHO[] = {"Mia", "Sam", "Robin"};
    static const char* const LEFT[] = {"https://example.com/pancakes", "Pancakes for four\n\n250 g flour, 4 eggs, half a liter of milk, a pinch of salt.\nWhisk it all, let it rest for 20 minutes, then bake them thin in a hot pan with butter.\n\nBest with lemon and sugar, or with apple slices baked into the batter."};
    for (int i = 0; i < 3; i++) {
      guest::Player& p = s.players[i];
      strcpy(p.key, "demo");
      strcpy(p.name, WHO[i]);
      p.color = i;
      p.score = 3 - i;
      p.vote = i == 2 ? 1 : 0;
      if (i < 2) { guest::Text& x = s.texts[s.textN++]; strcpy(x.name, WHO[i + 1]); strcpy(x.data, LEFT[i]); x.len = strlen(x.data); }
    }
    strcpy(s.question, "What shall we eat?");
    s.optionN = 3;
    strcpy(s.options[0], "Pizza"); strcpy(s.options[1], "Pasta"); strcpy(s.options[2], "Something green");
  }
};
}  // namespace
App* createApp() { static CreateApp a; return &a; }
