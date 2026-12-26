// Smart home: finds the Roku, speakers, TVs and lights on the Wi-Fi and makes the knob their remote. The talking happens in smart*.cpp.
#include "apps.h"
#include "smart.h"
#include <WiFi.h>
using namespace smart;

namespace {
constexpr int WHEEL = 117, GX = 82, GY = 88, GR = 58;  // the round thing on the left of the device pages
constexpr uint16_t ACCENT = rgb(167, 139, 250);
enum Page : uint8_t { START, LIGHT, PLUG, SPEAK, REMOTE, APPS, EVERY, PICKS, TINT, PAIR, MORE, AROUND, AROUND1, OURS, OURS1, HELP, LIFE };  // LIGHT to PAIR belong to one device
enum Mode : uint8_t { BRIGHT, COLOUR, STRONG, WHITE, EFFECT, REST, MODES };  // REST: on to all settings of a Smart Life device
enum Role : uint8_t { UPDOWN, SIDEWAYS, VOLUME };
enum { B_UPDOWN, B_SIDE, B_VOLUME, B_MUTE, B_POWER, B_BACK, B_HOME, B_OPTIONS, B_REPLAY, B_APPS, B_REWIND, B_PLAY, B_FORWARD, B_TYPE, B_FIND, BUTTONS };
const char* const BUTTON[BUTTONS] = {"Knob: up and down", "Knob: left and right", "Knob: volume", "Mute", "On / off", "Back", "Home", "Options *", "Replay", "Apps", "Rewind", "Play / pause", "Forward", "Type text", "Find the remote"};
struct Tip { Icon icon; const char *title, *text; };
const Tip TIPS[] = {
    {Icon::Light, "What works", "Lights: Philips Hue, WLED, WiZ, Govee, LIFX, Kasa, Shelly, Tasmota, Smart Life / Tuya. Also Roku, Sonos, Google speakers and many TVs."},
    {Icon::Wifi, "Same Wi-Fi", "T-Kit only sees devices on its own Wi-Fi. A guest Wi-Fi keeps devices apart on purpose."},
    {Icon::Tv, "Roku", "It refuses? Settings, System, Advanced system settings, Control by mobile apps, Network access: Enabled. The Infrared app works anyway."},
    {Icon::Flame, "Smart Life, Tuya", "Lamps, plugs and fireplaces from that app need their key once. Open T-Kit's page on a phone: Remotes, Add Smart Life lights."},
    {Icon::Light, "Govee lights", "In the Govee Home app open the light, then its settings, and switch on LAN Control. Some models don't have it."},
    {Icon::Light, "WiZ lights", "In the WiZ app look in the settings for Allow local (older apps: Allow local communication) and switch it on."},
    {Icon::Door, "Philips Hue", "T-Kit talks to the bridge, not to the lamps. Open the bridge here and press its round button once."},
    {Icon::Speaker, "Speakers and TVs", "Sonos, Google speakers and all that show up as a media player. Many TVs only answer while they are on."},
    {Icon::Key, "Kasa and Tapo", "Older Kasa switches work. Newer ones want the TP-Link password, and T-Kit can't log in there."},
    {Icon::Plus, "Still missing?", "Look in the maker's app or in your router for its address, then choose More, Type an address."},
};
constexpr int TIPS_N = sizeof TIPS / sizeof *TIPS;

struct Ui {  // everything big, only while the app is open
  Device list[MAX_DEVICES], cur;
  Heard heard[MAX_HEARD];
  Channel ch[MAX_CHANNELS];
  Point pts[MAX_POINTS];
  ui::Trace watts;
  uint16_t wheel[WHEEL * WHEEL];
};

String clockText(int s) { char b[16]; snprintf(b, sizeof b, s >= 3600 ? "%d:%02d:%02d" : "%d:%02d", s >= 3600 ? s / 3600 : s / 60, s >= 3600 ? s / 60 % 60 : s % 60, s % 60); return b; }
String ipText(uint32_t ip) { return IPAddress(ip).toString(); }
uint16_t shade(uint16_t c, int percent) { return ui::blend(col::bg, c, percent * 255 / 100); }

struct SmartApp : App {
  SmartApp() : App("smart", "Smart home", "Roku, lights, speakers and TVs on your Wi-Fi", Icon::Tv, ACCENT) {}
  Ui* u = nullptr;
  int n = 0, hn = 0, chn = 0;
  bool chDone = false;
  Page page = START;
  int sel = 0, appSel = 0, tip = 0, tips0 = 0;
  uint8_t mode = BRIGHT, role = UPDOWN, button = B_BACK;
  bool picking = false, song = false, sure = false, chosen = false;  // chosen: the knob was used on the start page
  int demo = 0, wantDemo = 0;
  String appsFor;
  ui::List menu;
  ui::TextEntry entry;
  float scroll = 0, level = 0, roll = 0, budget = 15;
  uint32_t appsAt = 0, freshAt = 0, turnAt = 0, budgetAt = 0, flashAt = 0, songAt = 0, cmdAt = 0, ledAt = 0, wattsAt = 0;
  int flash = 0;  // the arrow that was just sent: 1 up, 2 down, 3 left, 4 right, 5 OK
  uint32_t ledWas = 0;
  // all settings of a Smart Life device
  int pn = 0, row = 0, topRow = 0, tint[3] = {};  // tint: hue, strength, brightness
  uint8_t part = 0;
  bool turning = false, misfit = false;  // turning: the knob changes the number of this row. misfit: its key is wrong
  Page allFrom = START, lifeFrom = START;

  // ------------------------------------------------------------ life
  void enter() override {
    n = hn = chn = 0;
    page = START;
    u = (Ui*)ps_calloc(1, sizeof(Ui));
    if (!u) return;
    for (Device& d : u->list) new (&d) Device();
    new (&u->cur) Device();
    new (&u->watts) ui::Trace();
    makeWheel();
    sel = 0;
    chosen = false;
    scroll = 0;
    demo = 0;
    ledWas = 1;
    if (wantDemo) showDemo(wantDemo);
    else online();
    wantDemo = 0;
  }
  void online() {  // not for the invented pictures: they send nothing and save nothing
    net::connect();
    net::quick(true);
    smart::start();
  }
  void exit() override {
    demo = 0;
    menu.items.clear();
    menu.items.shrink_to_fit();
    entry = ui::TextEntry();
    appsFor = "";
    smart::stop();
    if (remote::mode() != remote::HOME && remote::mode() != remote::HOTSPOT) net::quick(false);
    net::off();
    leds::off();
    free(u);
    u = nullptr;
  }
  int fps() override { return 30; }
  bool keepAwake() override { return page == PAIR || (page == START && looking()) || (page == LIFE && tuyaBusy()); }
  void background() override {
    if (!running()) return;
    smart::saveIfDue();
    tuyaLoop();
    if (tuyaBusy()) cmdAt = millis();
    Note k;
    if (note(k)) {
      Device d;
      bool have = get(k.id, d);
      JsonDocument j;
      j["event"] = "smart";
      if (have) j["name"] = d.name;
      j["ok"] = k.ok;
      j["text"] = k.text;
      cmd::event(j);
      if (isOpen(this) && !demo) {
        if (!k.ok) sfx::err();
        else if (k.asked || have) sfx::ok();
        if (!k.ok || k.asked || (page == PAIR && k.ok)) ui::toast(k.text, k.ok ? col::good : col::warn, 2600);
        if (k.ok && (page == PAIR || (page == LIFE && !have))) go(START);
      }
    }
    if (appsFor.length()) {
      bool done = false;
      Channel* c = (Channel*)ps_malloc(sizeof(Channel) * MAX_CHANNELS);
      int m = c ? channels(c, MAX_CHANNELS, &done) : 0;
      if (done) {
        JsonDocument j;
        j["event"] = "smart";
        j["name"] = appsFor;
        JsonArray a = j["apps"].to<JsonArray>();
        for (int i = 0; i < m; i++) { JsonObject o = a.add<JsonObject>(); o["id"] = c[i].id; o["name"] = c[i].name; if (c[i].input) o["input"] = true; }
        cmd::event(j);
        appsFor = "";
      } else if (millis() - appsAt > 15000) {
        JsonDocument j;
        j["event"] = "smart";
        j["name"] = appsFor;
        j["ok"] = false;
        j["text"] = "Its list of apps didn't come";
        cmd::event(j);
        appsFor = "";
      }
      free(c);
    }
    if (!isOpen(this) && millis() - cmdAt > 40000) { smart::stop(); appsFor = ""; }  // it was only woken by a command
  }
  void refresh() {
    if (demo || millis() - freshAt < 60) return;
    freshAt = millis();
    char keep[sizeof Device::id] = "";  // the list is sorted: what is found later must not slip under the chosen one
    bool last = page == START && chosen && n && sel >= n;
    if (page == START && chosen && sel < n) copy(keep, u->list[sel].id);
    n = snapshot(u->list, MAX_DEVICES, page == OURS || page == OURS1);
    if (*keep) for (int i = 0; i < n; i++) if (!strcmp(u->list[i].id, keep)) sel = i;
    sel = last ? n : min(sel, n);
    if (page == AROUND || page == AROUND1 || page == START) hn = heard(u->heard, MAX_HEARD);
    if (page == APPS) chn = channels(u->ch, MAX_CHANNELS, &chDone);
    if (page >= LIGHT && page <= PAIR && !get(u->cur.id, u->cur)) go(START);
    if (page == OURS1 && !get(u->cur.id, u->cur)) go(OURS);
    if (page == PLUG && u->cur.watts >= 0 && u->cur.polledAt != wattsAt) { wattsAt = u->cur.polledAt; u->watts.push(u->cur.watts); }
  }
  void go(Page p) {
    page = p;
    menu.clear();
    sure = false;
    freshAt = 0;
    if (p < LIGHT || p >= PAIR) focus("");
    if (p == START) { sel = min(sel, n); for (int i = 0; i < n; i++) if (!strcmp(u->list[i].id, u->cur.id)) sel = i; }
  }
  static bool keyless(const Device& d) { return d.kind == TUYA && (d.trouble == NEEDS_KEY || d.trouble == WRONG_KEY); }
  void open(const Device& d) {
    u->cur = d;
    if (keyless(d)) { misfit = d.trouble == WRONG_KEY; lifeFrom = START; go(LIFE); return; }
    page = d.kind == BRIDGE ? PAIR : d.kind == ROKU ? REMOTE : d.sounds ? SPEAK : d.light() ? LIGHT : PLUG;
    mode = d.dims ? BRIGHT : d.colours ? COLOUR : WHITE;
    role = UPDOWN;
    picking = song = false;
    level = max(0, (int)d.level);
    u->watts.clear();
    wattsAt = 0;
    if (demo) return;
    focus(d.id);
    if (page == PAIR) smart::pair(d.id);
    if (page == PLUG && d.kind == TUYA && (!d.switches || (d.watts < 0 && pointsToSet(d) > 1))) openAll(START);  // more than a plug, and no light T-Kit knows
  }
  void act(const std::function<void(Device&, Want&)>& f) {
    Want w;
    f(u->cur, w);
    if (!demo) { want(u->cur.id, f); return; }
    for (int i = 0; i < n; i++) if (!strcmp(u->list[i].id, u->cur.id)) u->list[i] = u->cur;
  }

  // ------------------------------------------------------------ input
  int faster(int turn, int slow, int fast) {  // a quick spin takes bigger steps
    uint32_t now = millis();
    bool quick = (now - turnAt) / abs(turn) < 55;
    turnAt = now;
    return turn * (quick ? fast : slow);
  }
  int volumeStep(int turn) {  // up never faster than 15 % in a second: nobody wants that by accident
    int s = faster(turn, 1, 3);
    budget = min(15.0f, budget + (millis() - budgetAt) * 0.015f);
    budgetAt = millis();
    if (s > 0) { s = min(s, (int)budget); budget -= s; }
    return s;
  }
  void toggle(Device& d) {  // the obvious switch of any device
    bool sound = d.sounds && d.kind != ROKU, play = d.plays && sound;
    bool to = play ? !d.playing : sound ? !d.muted : !d.on;
    Device keep = u->cur;
    u->cur = d;
    act([=](Device& x, Want& w) {
      if (play) { x.playing = w.play = to; w.what |= Want::PLAY; }
      else if (sound) { x.muted = w.mute = to; w.what |= Want::MUTE; }
      else { x.on = w.on = to; w.what |= Want::ON; }
    });
    d = u->cur;
    if (&d != &u->cur && page == START) u->cur = keep;
    freshAt = 0;
  }
  void press(uint8_t k) {
    act([=](Device&, Want& w) {
      uint8_t last = w.keyN ? w.keys[w.keyN - 1] : 255;
      if (k < 4 && last < 4 && last != k) w.keyN = 0;  // the other way now: what waits is stale
      Want more;
      more.keys[0] = k; more.keyN = 1;
      more.what = Want::KEY;
      w.add(more);
    });
  }
  void typeAddress() {
    String ip = net::connected() ? WiFi.localIP().toString() : String("192.168.1.1");
    entry.open("Address of the device", ip.substring(0, ip.lastIndexOf('.') + 1), 21, [this](const String& s) {
      if (demo) return;
      if (!addAddress(s.c_str())) { sfx::err(); ui::toast("An address looks like 192.168.1.20", col::warn, 2600); }
      else { ui::toast("Asking " + s, color, 1600); go(START); }
    });
  }
  void loop(const Input& in) override {
    if (!u) { if (in.back) goHome(); return; }
    if (entry.active()) { entry.handle(in); refresh(); return; }
    refresh();
    lights();
    Device& d = u->cur;
    if (in.back && demo) { demo = 0; online(); go(START); n = 0; return; }
    switch (page) {
      case START: start(in); break;
      case LIGHT: {
        if (in.back) { go(START); return; }
        if (in.click) { sfx::tick(); if (mode == REST) openAll(LIGHT); else toggle(d); }
        if (in.hold) { for (int i = 0; i < MODES; i++) { mode = (mode + 1) % MODES; if (has(d, mode)) break; } sfx::tick(); roll = d.effect; }
        if (in.turn && mode != REST) turnLight(in.turn);
        break;
      }
      case PLUG:
        if (in.back) { go(START); return; }
        if (in.click) { sfx::tick(); toggle(d); }
        if (in.hold && d.kind == TUYA) { sfx::tick(); openAll(PLUG); }
        break;
      case EVERY: every(in); break;
      case PICKS: picks(in); break;
      case TINT: tints(in); break;
      case SPEAK: {
        if (in.back) { go(START); return; }
        if (in.click) { sfx::tick(); toggle(d); }
        if (in.hold && d.plays) { song = !song; sfx::tick(); }
        if (!in.turn) break;
        if (song && d.plays) {
          if (millis() - songAt < 450) break;
          songAt = millis();
          int8_t way = in.turn > 0 ? 1 : -1;
          sfx::tick();
          act([=](Device&, Want& w) { w.track = way; w.what |= Want::TRACK; });
        } else if (d.trouble != FIXED_VOLUME) {
          int s = volumeStep(in.turn);
          if (d.level < 0 || !s) break;
          int16_t to = clampInt(d.level + s, 0, 100);
          if (to != d.level) sfx::tick();
          bool unmute = d.muted;
          act([=](Device& x, Want& w) { x.level = w.level = to; w.what |= Want::LEVEL; if (unmute) { x.muted = w.mute = false; w.what |= Want::MUTE; } });
        }
        break;
      }
      case REMOTE: roku(in); break;
      case APPS: {
        if (in.back) { page = REMOTE; picking = false; return; }
        if (in.turn && chn) { int was = appSel; appSel = constrain(appSel + in.turn, 0, chn - 1); if (was != appSel) sfx::tick(); }
        if (in.click && appSel < chn) {
          const Channel& c = u->ch[appSel];
          sfx::ok();
          ui::toast(String("Opening ") + c.name, color, 1500);
          act([&](Device& x, Want& w) { copy(w.app, c.id); w.what |= Want::LAUNCH; w.tell = false; x.on = true; copy(x.now, c.name); });
          page = REMOTE;
          role = UPDOWN;
          picking = false;
        }
        break;
      }
      case PAIR:
        if (in.back) { go(START); return; }
        if (in.click && !demo && !pairLeft()) { smart::pair(d.id); sfx::tick(); }
        break;
      default: menus(in);
    }
  }
  bool has(const Device& d, int m) { return m == BRIGHT ? d.dims : m == COLOUR || m == STRONG ? d.colours : m == WHITE ? d.whites : m == EFFECT ? d.effects : d.kind == TUYA; }
  void turnLight(int turn) {
    Device& d = u->cur;
    auto on = [](Device& x, Want& w) { if (!x.on) { x.on = w.on = true; w.what |= Want::ON; } };
    if (mode == BRIGHT) {
      int16_t to = clampInt((d.level < 0 ? 50 : d.level) + faster(turn, 2, 6), 1, 100);
      if (to != d.level) sfx::tick();
      act([=](Device& x, Want& w) { on(x, w); x.level = w.level = to; w.what |= Want::LEVEL; });
    } else if (mode == COLOUR || mode == STRONG) {
      int16_t h = d.hue, s = d.sat;
      if (mode == COLOUR) { h = (h + faster(turn, 4, 14) + 720) % 360; if (s < 10 || d.kelvin) s = 100; }
      else s = clampInt(s + faster(turn, 3, 9), 0, 100);
      sfx::tick();
      act([=](Device& x, Want& w) { on(x, w); x.hue = w.hue = h; x.sat = w.sat = s; x.kelvin = 0; x.effect = 0; w.what = (w.what & ~(Want::WHITE | Want::EFFECT)) | Want::COLOUR; });
    } else if (mode == WHITE) {
      int16_t to = clampInt((d.kelvin ? d.kelvin : 2700) + faster(turn, 100, 300), 2200, 6500);
      if (to != d.kelvin) sfx::tick();
      act([=](Device& x, Want& w) { on(x, w); x.kelvin = w.kelvin = to; x.effect = 0; w.what = (w.what & ~(Want::COLOUR | Want::EFFECT)) | Want::WHITE; });
    } else {
      int m = effectCount(d), e = max(0, (int)d.effect), way = turn > 0 ? 1 : -1;
      for (int i = 0; i < abs(turn); i++) {
        int k = e;
        do k += way; while (k >= 0 && k < m && !strcmp(effectName(d, k), "-"));
        if (k < 0 || k >= m) break;
        e = k;
      }
      if (e == d.effect || !m) return;
      sfx::tick();
      act([=](Device& x, Want& w) { on(x, w); x.effect = w.effect = e; w.what = (w.what & ~(Want::COLOUR | Want::WHITE)) | Want::EFFECT; });
    }
  }
  void start(const Input& in) {
    if (in.back) { goHome(); return; }
    bool ready = demo || net::connected();
    if (!ready && !settings.ssid.length()) { if (in.click) openApp("wifi"); return; }
    if (!n) {  // nothing to show yet: looking, or the short menu
      if (demo == 2 || (!demo && (!ready || looking() || adding()))) return;
      emptyMenu();
      int k = menu.handle(in);
      if (k >= 0) { sfx::tick(); if (k == 0 && !demo) look(); if (k == 1) smartLife(START); if (k == 2) typeAddress(); if (k == 3) go(AROUND); if (k == 4) go(HELP); }
      return;
    }
    if (in.turn || in.click || in.hold) chosen = true;
    if (in.turn) { int was = sel; sel = constrain(sel + in.turn, 0, n); if (was != sel) sfx::tick(); }
    if (in.click) { sfx::tick(); if (sel >= n) go(MORE); else open(u->list[sel]); }
    if (in.hold && sel < n && u->list[sel].kind != BRIDGE && !keyless(u->list[sel])) { sfx::tick(); toggle(u->list[sel]); }
  }
  void emptyMenu() {
    if (menu.items.size() == 5) return;
    menu.clear();
    menu.add("Look again"); menu.setIcon(Icon::Home);
    menu.add("Smart Life lights and fireplaces"); menu.setIcon(Icon::Flame);
    menu.add("Type an address"); menu.setIcon(Icon::Keyboard);
    menu.add("What answers on my Wi-Fi", String(hn)); menu.setIcon(Icon::Wifi);
    menu.add("What works, and what to try"); menu.setIcon(Icon::Chat);
  }

  // ------------------------------------------------------------ all settings of a Smart Life device
  void openAll(Page from) { allFrom = from; page = EVERY; row = topRow = 0; turning = false; if (!demo) pn = 0; readPoints(); }
  void readPoints() {  // in every round: their choices stay good no longer
    if (demo || page < EVERY || page > TINT) return;
    uint8_t id = pn ? u->pts[row].id : 0;
    pn = points(u->cur, u->pts, MAX_POINTS);
    for (int i = 0; i < pn && id; i++) if (u->pts[i].id == id) row = i;
    row = constrain(row, 0, max(0, pn - 1));
    if (page != EVERY && (!pn || u->pts[row].id != id)) page = EVERY;
  }
  void setIt(int value, const char* text = nullptr) {
    Point& p = u->pts[row];
    p.value = value;
    p.known = true;
    if (text) copy(p.text, text);
    if (!demo && !setPoint(u->cur, p.id, value, text)) { sfx::err(); ui::toast("It needs its key first", col::warn, 2000); }
  }
  void every(const Input& in) {
    readPoints();
    Point& p = u->pts[row];
    if (in.back) { if (turning) turning = false; else if (allFrom == START) go(START); else page = allFrom; return; }
    if (!pn) return;
    if (turning) {
      if (p.kind != P_NUMBER || in.click || in.hold) { turning = false; sfx::tick(); return; }
      if (!in.turn) return;
      int all = (p.max - p.min) / max(1, p.step);
      int to = clampInt(p.value + faster(in.turn, max(1, all / 120), max(2, all / 25)) * max(1, p.step), p.min, p.max);
      if (to != p.value) { sfx::tick(); setIt(to); }
      return;
    }
    if (in.turn) { int was = row; row = constrain(row + in.turn, 0, pn - 1); if (was != row) sfx::tick(); }
    if (in.hold && u->cur.switches) { sfx::tick(); toggle(u->cur); }
    if (!in.click) return;
    if (!p.writes || p.kind == P_RAW) { ui::toast("It only tells this, it can't be changed", col::dim, 1800); return; }
    sfx::tick();
    if (p.kind == P_SWITCH) setIt(!p.value);
    else if (p.kind == P_NUMBER) turning = true;
    else if (p.kind == P_CHOICE && *pointChoice(p, 0)) {
      page = PICKS;
      menu.clear();
      for (int i = 0; *pointChoice(p, i); i++) if (!strcmp(pointChoice(p, i), p.text)) menu.sel = i;
      fillPicks();
    } else if (p.kind == P_COLOUR) {
      Rgb c;
      page = TINT;
      part = 0;
      if (!pointColour(p, c, &tint[0], &tint[1], &tint[2])) { tint[0] = 30; tint[1] = tint[2] = 100; }
    } else entry.open(p.name, p.text, sizeof p.text - 1, [this](const String& s) { readPoints(); if (pn) setIt(0, s.c_str()); });
  }
  void fillPicks() {
    int keep = menu.sel;
    menu.items.clear();
    const Point& p = u->pts[row];
    Point q = p;
    q.known = true;
    for (int i = 0; *pointChoice(p, i); i++) {
      copy(q.text, pointChoice(p, i));
      bool now = p.known && !strcmp(q.text, p.text);
      menu.add(pointText(q), now ? "Now" : "", now ? color : col::text);
    }
    menu.sel = constrain(keep, 0, max(0, (int)menu.items.size() - 1));
  }
  void picks(const Input& in) {
    readPoints();
    if (in.back || page != PICKS) { page = EVERY; return; }
    fillPicks();
    int k = menu.handle(in);
    if (k < 0) return;
    sfx::ok();
    setIt(0, pointChoice(u->pts[row], k));
  }
  void tints(const Input& in) {
    readPoints();
    if (in.back || page != TINT) { page = EVERY; return; }
    if (in.click || in.hold) { part = (part + 1) % 3; sfx::tick(); }
    if (!in.turn) return;
    if (!part) { tint[0] = (tint[0] + faster(in.turn, 4, 14) + 720) % 360; if (tint[1] < 10) tint[1] = 100; }
    else tint[part] = clampInt(tint[part] + faster(in.turn, 3, 9), part == 2 ? 1 : 0, 100);
    sfx::tick();
    char digits[sizeof Point::text];
    colourDigits(u->pts[row], tint[0], tint[1], tint[2], digits, sizeof digits);
    setIt(0, digits);
  }
  void smartLife(Page from) { misfit = false; lifeFrom = from; go(LIFE); }
  void life(const Input& in) {
    if (in.back) { go(lifeFrom); return; }
    if (!in.click || demo) return;
    if (!tuyaReady()) { openApp("link"); return; }
    if (tuyaBusy()) return;
    if (tuyaFetch()) sfx::tick();
    else { sfx::err(); ui::toast("No Wi-Fi right now", col::warn); }
  }
  void roku(const Input& in) {
    Device& d = u->cur;
    if (in.back) { if (picking) { picking = false; return; } go(START); return; }
    if (d.trouble == BLOCKED) {
      if (in.click && !demo) { again(d.id); d.trouble = FINE; ui::toast("Trying again", color, 1200); }
      if (in.hold) openApp("ir");
      return;
    }
    if (!d.on && !picking) {
      if (in.click) { sfx::ok(); toggle(d); }
      if (in.hold) picking = true;
      return;
    }
    if (in.hold) { picking = !picking; sfx::tick(); return; }
    if (picking) {
      if (in.turn) { button = (button + in.turn % BUTTONS + BUTTONS) % BUTTONS; sfx::tick(); }
      if (in.click) pressButton();
      return;
    }
    if (in.turn && role == VOLUME) {
      int s = constrain(volumeStep(in.turn), -4, 4);
      if (!s) return;
      sfx::tick();
      flash = s > 0 ? 1 : 2;
      flashAt = millis();
      act([=](Device& x, Want& w) { if ((w.step > 0) != (s > 0)) w.step = 0; w.step = constrain(w.step + s, -12, 12); w.what |= Want::STEP; if (x.level >= 0) x.level = clampInt(x.level + s, 0, 100); x.muted = false; });
    } else if (in.turn) {
      bool up = in.turn > 0;
      uint8_t k = role == UPDOWN ? (up ? K_DOWN : K_UP) : up ? K_RIGHT : K_LEFT;  // clockwise goes on in a list
      sfx::tick();
      flash = k + 1;
      flashAt = millis();
      for (int i = 0; i < min(4, abs(in.turn)); i++) press(k);
    }
    if (in.click) {
      sfx::tick();
      if (role == VOLUME) act([](Device& x, Want& w) { x.muted = !x.muted; w.what |= Want::MUTE; });
      else { press(K_OK); flash = 5; flashAt = millis(); }
    }
  }
  void pressButton() {
    static const uint8_t K[BUTTONS] = {0, 0, 0, K_MUTE, 0, K_BACK, K_HOME, K_OPTIONS, K_REPLAY, 0, K_REWIND, K_PLAY, K_FORWARD, 0, K_FIND};
    sfx::tick();
    flash = 0;
    flashAt = millis();
    switch (button) {
      case B_UPDOWN: case B_SIDE: case B_VOLUME: role = button; picking = false; break;
      case B_POWER: toggle(u->cur); break;
      case B_APPS: openApps(); break;
      case B_TYPE:
        entry.open("Type on the TV", "", 70, [this](const String& s) { if (s.length() && !demo) act([&](Device&, Want& w) { Want more; plain(more.text, s.c_str()); more.what = Want::TYPE; more.tell = true; w.add(more); }); });
        break;
      default: press(K[button]);
    }
  }
  void openApps() {
    page = APPS;
    appSel = 0;
    scroll = 0;
    if (demo) return;
    chn = 0;
    chDone = false;
    focus(u->cur.id, true);
  }
  void menus(const Input& in) {
    if (page == LIFE) { life(in); return; }
    if (in.back) { go(page == AROUND1 ? AROUND : page == OURS1 ? OURS : page == MORE ? START : n ? MORE : START); return; }
    if (page == HELP) { if (in.turn) { tip = constrain(tip + in.turn, 0, TIPS_N - 1); sfx::tick(); } return; }
    if (page == AROUND1) return;
    fillMenu();
    int k = menu.handle(in);
    if (page == OURS1 && in.turn) sure = false;
    if (k < 0) return;
    sfx::tick();
    if (page == MORE) {
      if (k == 0) { if (!demo) look(); go(START); }
      if (k == 1) smartLife(MORE);
      if (k == 2) typeAddress();
      if (k > 2) go(k == 3 ? AROUND : k == 4 ? OURS : HELP);
    } else if (page == AROUND && k < hn) { sure = false; around = u->heard[k].ip; page = AROUND1; }
    else if (page == OURS && k < n) { u->cur = u->list[k]; go(OURS1); }
    else if (page == OURS1) {
      Device& d = u->cur;
      if (k == 0) { Device x = d; open(x); }
      if (k == 1) { d.fav = !d.fav; if (!demo) favourite(d.id, d.fav); }
      if (k == 2) entry.open("Name", d.name, 30, [this](const String& s) { if (!demo) smart::rename(u->cur.id, s.c_str()); freshAt = 0; });
      if (k == 3) { if (!sure) sure = true; else { if (!demo) forget(d.id); ui::toast("Forgotten", color); go(OURS); } }
    }
  }
  uint32_t around = 0;
  void fillMenu() {  // keeps the selection, the values change while it is open
    int keep = menu.sel;
    menu.items.clear();
    if (page == MORE) {
      menu.add("Look again", looking() && !demo ? "Looking" : ""); menu.setIcon(Icon::Home);
      menu.add("Smart Life lights and fireplaces"); menu.setIcon(Icon::Flame);
      menu.add("Type an address"); menu.setIcon(Icon::Keyboard);
      menu.add("What answers on my Wi-Fi"); menu.setIcon(Icon::Wifi);
      menu.add("My devices", String(n)); menu.setIcon(Icon::Star);
      menu.add("What works, and what to try"); menu.setIcon(Icon::Chat);
    } else if (page == AROUND) {
      for (int i = 0; i < hn; i++) {
        const Heard& h = u->heard[i];
        menu.add(*h.name ? h.name : *h.what ? h.what : "No name", *h.name && *h.what ? String(h.what) : ipText(h.ip), h.rank >= 9 ? col::text : col::dim);
        menu.setIcon(h.icon);
      }
    } else if (page == OURS) {
      for (int i = 0; i < n; i++) { menu.add(u->list[i].name, u->list[i].fav ? "Favorite" : u->list[i].online ? "" : "Away", u->list[i].online ? col::text : col::dim); menu.setIcon(kindIcon(u->list[i])); }
    } else if (page == OURS1) {
      menu.add("Open"); menu.setIcon(kindIcon(u->cur));
      menu.add("Favorite, comes first", u->cur.fav ? "Yes" : "No"); menu.setIcon(Icon::Star);
      menu.add("Rename"); menu.setIcon(Icon::Keyboard);
      menu.add(sure ? "Click again to forget it" : "Forget it", "", sure ? col::warn : col::text); menu.setIcon(Icon::Door);
    }
    menu.sel = constrain(keep, 0, max(0, (int)menu.items.size() - 1));
  }

  // ------------------------------------------------------------ the ring of LEDs shows the level in the light's own colour
  void lights() {
    if (millis() - ledAt < 60) return;
    ledAt = millis();
    const Device& d = u->cur;
    int lit = 0;
    uint16_t c = 0;
    if ((page == LIGHT || (page >= EVERY && page <= TINT)) && d.on) { lit = d.level < 0 ? 8 : max(1, (d.level * 8 + 50) / 100); c = d.colour(); }
    else if (page == PLUG && d.on) { lit = 8; c = d.colour(); }
    else if (page == SPEAK || (page == REMOTE && role == VOLUME && d.on)) { lit = d.level > 0 && !d.muted ? max(1, (d.level * 8 + 50) / 100) : 0; c = d.colour(); }
    else if (page == REMOTE && millis() - flashAt < 150) { lit = 8; c = shade(ACCENT, 50); }
    int spot = !demo && page == START && (looking() || adding()) ? 1 + millis() / 90 % 8 : 0;
    uint32_t now = (uint32_t)c << 16 | lit << 8 | spot;
    if (now == ledWas) return;
    ledWas = now;
    if (spot) c = ACCENT, lit = 0;
    for (int i = 0; i < 8; i++) {
      bool on = i < lit || i == spot - 1;
      leds::set(i, on ? (c >> 11) << 3 : 0, on ? (c >> 5 & 63) << 2 : 0, on ? (c & 31) << 3 : 0);
    }
    leds::show();
  }

  // ------------------------------------------------------------ drawing: small signs
  static void tri(TFT_eSprite& g, int x, int y, int r, int way, uint16_t c) {  // 0 up, 1 down, 2 left, 3 right
    int h = r * 7 / 8;
    if (way == 0) g.fillTriangle(x, y - h / 2 - 1, x - r, y + h / 2, x + r, y + h / 2, c);
    if (way == 1) g.fillTriangle(x, y + h / 2 + 1, x - r, y - h / 2, x + r, y - h / 2, c);
    if (way == 2) g.fillTriangle(x - h / 2 - 1, y, x + h / 2, y - r, x + h / 2, y + r, c);
    if (way == 3) g.fillTriangle(x + h / 2 + 1, y, x - h / 2, y - r, x - h / 2, y + r, c);
  }
  static void playSign(TFT_eSprite& g, int x, int y, int r, bool playing, uint16_t c) {  // what it does now
    if (playing) tri(g, x + 1, y, r, 3, c);
    else { g.fillRect(x - r * 3 / 4, y - r, r / 2 + 1, r * 2, c); g.fillRect(x + r / 4, y - r, r / 2 + 1, r * 2, c); }
  }
  static void powerSign(TFT_eSprite& g, int x, int y, int r, uint16_t c, uint16_t bg) {
    int th = max(2, r / 5);
    g.drawSmoothArc(x, y, r, r - th, 215, 145, c, bg, true);
    g.fillRoundRect(x - th / 2, y - r - 1, th + 1, r, 1, c);
  }
  static void horn(TFT_eSprite& g, int x, int y, uint16_t c, uint16_t bg, bool mute) {
    g.fillRect(x - 9, y - 3, 5, 7, c);
    g.fillTriangle(x - 7, y, x + 1, y - 8, x + 1, y + 8, c);
    if (mute) { g.drawWideLine(x + 5, y - 4, x + 11, y + 4, 2, c, bg); g.drawWideLine(x + 11, y - 4, x + 5, y + 4, 2, c, bg); }
    else { g.drawArc(x, y, 7, 5, 225, 315, c, bg, false); g.drawArc(x, y, 11, 9, 225, 315, c, bg, false); }
  }
  static void star(TFT_eSprite& g, int x, int y, uint16_t bg) { ui::icon(g, Icon::Star, x, y, 10, col::warn, bg); }
  static void sign(TFT_eSprite& g, int b, int x, int y, uint16_t c, uint16_t bg) {
    switch (b) {
      case B_UPDOWN: tri(g, x, y - 6, 6, 0, c); tri(g, x, y + 6, 6, 1, c); break;
      case B_SIDE: tri(g, x - 7, y, 6, 2, c); tri(g, x + 7, y, 6, 3, c); break;
      case B_VOLUME: horn(g, x - 1, y, c, bg, false); break;
      case B_MUTE: horn(g, x - 1, y, c, bg, true); break;
      case B_POWER: powerSign(g, x, y + 1, 9, c, bg); break;
      case B_BACK: tri(g, x - 7, y, 6, 2, c); g.fillRect(x - 5, y - 1, 14, 3, c); break;
      case B_HOME: ui::icon(g, Icon::Home, x, y, 18, c, bg); break;
      case B_OPTIONS: for (int a = 0; a < 3; a++) { float r = a * 1.0472f + 0.5236f; g.drawWideLine(x - cosf(r) * 7, y - sinf(r) * 7, x + cosf(r) * 7, y + sinf(r) * 7, 3, c, bg); } break;
      case B_REPLAY: g.drawSmoothArc(x, y + 1, 8, 6, 220, 130, c, bg, false); tri(g, x - 5, y - 6, 5, 2, c); break;
      case B_APPS: for (int i = 0; i < 9; i++) g.fillRect(x - 8 + i % 3 * 6, y - 8 + i / 3 * 6, 4, 4, c); break;
      case B_REWIND: tri(g, x - 5, y, 6, 2, c); tri(g, x + 5, y, 6, 2, c); break;
      case B_PLAY: tri(g, x - 5, y, 6, 3, c); g.fillRect(x + 4, y - 6, 3, 13, c); g.fillRect(x + 9, y - 6, 3, 13, c); break;
      case B_FORWARD: tri(g, x - 5, y, 6, 3, c); tri(g, x + 5, y, 6, 3, c); break;
      case B_TYPE: ui::icon(g, Icon::Keyboard, x, y, 20, c, bg); break;
      case B_FIND: g.drawSmoothArc(x - 2, y - 2, 7, 5, 0, 360, c, bg, false); g.drawWideLine(x + 3, y + 3, x + 8, y + 8, 3, c, bg); break;
    }
  }
  static void bounce(TFT_eSprite& g, int x, int y, uint16_t c) {  // three bars that dance while music plays
    for (int i = 0; i < 3; i++) { int h = 3 + abs((int)(sinf(millis() / (150.0f + i * 47) + i) * 9)); g.fillRect(x + i * 4, y - h, 3, h, c); }
  }

  // ------------------------------------------------------------ drawing: pages
  String troubleOf(const Device& d) {
    if (keyless(d)) return d.trouble == NEEDS_KEY ? "It needs its key once. Go back and open it again to see how." : "It doesn't take its key. Paired it again? Get the keys once more. Close the Smart Life app too.";
    if (d.trouble == NEEDS_KEY) return "It only obeys its own app. In the WiZ app switch on Allow local, then try again.";
    if (d.trouble == NEEDS_LOGIN) return "It is locked with a password in its app. T-Kit can't open that.";
    if (!d.online) return !demo && looking() ? "Looking for it ..." : "It doesn't answer. Is it plugged in and on this Wi-Fi?";
    return "";
  }
  String stateOf(const Device& d) {
    if (d.kind == BRIDGE) return d.online ? "Click to pair it" : "Away";
    if (!d.online) return !demo && looking() ? "Looking for it" : "Away";
    if (d.trouble == BLOCKED) return "Refuses, see why";
    if (keyless(d)) return d.trouble == NEEDS_KEY ? "Needs its key once" : "Its key is wrong";
    if (d.trouble == NEEDS_KEY || d.trouble == NEEDS_LOGIN) return "Locked, see why";
    if (d.kind == ROKU) return !d.on ? "Off" : *d.now ? d.now : "On";
    if (d.sounds) return d.playing ? (*d.now ? d.now : "Playing") : d.muted ? "Muted" : d.level >= 0 ? "Volume " + String(d.level) : "Quiet";
    if (!d.known) return "Asking";
    if (d.kind == TUYA && !d.switches && !d.light()) return "On";
    if (!d.on) return "Off";
    if (!d.light()) return d.watts >= 0.5f ? "On, " + String(d.watts, d.watts < 10 ? 1 : 0) + " W" : "On";
    if (d.effects && d.effect > 0) { const char* e = effectName(d, d.effect); return *e ? e : "Effect"; }
    return d.level >= 0 ? String(d.level) + "%" : "On";
  }
  static void listArea(TFT_eSprite& g) { g.setViewport(0, ui::HEAD, SCREEN_W, SCREEN_H - ui::HEAD - ui::FOOT, false); }  // nothing is drawn over the header or the footer
  void tile(TFT_eSprite& g, int i, int x, int y) {
    constexpr int W = 154, H = 39;
    bool on = i == sel;
    uint16_t base = on ? ui::blend(col::panel, color, 60) : col::panel;
    g.fillRoundRect(x, y, W, H, 8, base);
    if (i == n) {
      bool busy = !demo && (looking() || adding());
      if (busy) ui::spinner(g, x + 20, y + H / 2, 9, color);
      else ui::icon(g, Icon::Plus, x + 20, y + H / 2, 18, color, base);
      ui::text(g, "More", x + 40, y + 4, col::text);
      ui::text(g, adding() && !demo ? "Asking around" : busy ? "Looking around" : "Look, add, help", x + 40, y + 20, col::dim);
    } else {
      const Device& d = u->list[i];
      bool lit = d.online && (d.kind == ROKU || !d.sounds ? d.on : d.playing);
      uint16_t c = d.colour(), dot = lit ? ui::blend(base, c, 90) : base;
      if (d.online && d.light() && d.on && d.level > 0) {  // the tile is as full as the light is bright
        int a = max(y, (int)ui::HEAD), b = min(y + H, SCREEN_H - ui::FOOT);
        if (b > a) { g.setViewport(x, a, max(6, W * d.level / 100), b - a, false); g.fillRoundRect(x, y, W, H, 8, ui::blend(base, c, 62)); }
        listArea(g);
        if (W * d.level / 100 > 36) dot = ui::blend(base, c, 130);
      }
      g.fillCircle(x + 20, y + H / 2, 15, dot);
      ui::icon(g, kindIcon(d), x + 20, y + H / 2, 18, lit ? ui::blend(c, col::text, 90) : d.online ? col::dim : ui::blend(base, col::dim, 110), dot);
      int right = d.fav ? 14 : 0;
      ui::text(g, ui::fit(g, d.name, W - 46 - right), x + 40, y + 4, d.online ? col::text : col::dim);
      if (d.fav) star(g, x + W - 11, y + 11, base);
      bool music = d.sounds && d.playing && d.online && d.kind != ROKU;
      ui::text(g, ui::fit(g, stateOf(d), W - 46 - (music ? 16 : 0)), x + 40, y + 20, d.trouble && d.trouble != FIXED_VOLUME ? col::warn : lit ? ui::blend(c, col::text, 120) : col::dim);
      if (music) bounce(g, x + W - 18, y + 34, c);
    }
    if (on) { g.drawRoundRect(x, y, W, H, 8, color); g.drawRoundRect(x + 1, y + 1, W - 2, H - 2, 7, color); }
  }
  void drawStart(TFT_eSprite& g) {
    ui::header(g, title, color);
    bool ready = demo ? demo != 20 : net::connected();
    if (!ready) {
      if (demo || !settings.ssid.length()) {
        ui::message(g, "No home Wi-Fi yet", "Your devices talk over Wi-Fi.\nClick and join it once.", color);
        ui::footer(g, "", "Join a Wi-Fi", "Home");
      } else {
        drawHouse(g, false);
        ui::text(g, "Joining your Wi-Fi", 160, 128, col::text, 1, ui::C);
        ui::footer(g, "", "", "Home");
      }
      return;
    }
    if (!n) {
      if (demo == 2 || (!demo && (looking() || adding()))) {
        drawHouse(g, true);
        ui::text(g, hn ? String(hn) + (hn == 1 ? " thing answered so far" : " things answered so far") : String("Looking around your home"), 160, 132, col::text, 1, ui::C);
        ui::footer(g, "", "", "Home");
        return;
      }
      ui::text(g, "Nothing answered yet. T-Kit works with", 160, 26, col::text, 1, ui::C);
      ui::paragraph(g, "Philips Hue, WLED, WiZ, Govee, LIFX, Kasa, Shelly, Tasmota, Smart Life, Roku and Sonos.", 8, 42, 306, 2, col::dim);
      emptyMenu();
      menu.draw(g, color, 78, 75);
      ui::footer(g, "Choose", "Open", "Home");
      return;
    }
    int rows = (n + 2) / 2, row = sel / 2;
    static int top = 0;
    if (row < top) top = row;
    if (row > top + 2) top = row - 2;
    top = constrain(top, 0, max(0, rows - 3));
    ui::ease(scroll, top, 60);
    listArea(g);
    for (int i = 0; i <= n; i++) {
      int y = 27 + lroundf((i / 2 - scroll) * 42);
      if (y > -20 && y < 152) tile(g, i, i % 2 ? 162 : 4, y);
    }
    g.resetViewport();
    if (rows > 3) for (int i = 0; i < rows - 2; i++) g.fillCircle(318, 88 + (i * 2 - rows + 3) * 5, 1, i == top ? col::text : col::line);
    const Device* d = sel < n ? &u->list[sel] : nullptr;
    ui::footer(g, "Choose", "Open", "Home", !d || d->kind == BRIDGE || keyless(*d) ? "" : d->plays && d->kind != ROKU ? "Play / pause" : d->sounds && d->kind != ROKU ? "Mute" : "On / off");
  }
  void drawHouse(TFT_eSprite& g, bool found) {  // rings run out from the house, what answered lights up on them
    const int cx = 160, cy = 78;
    float t = millis() / 1000.0f;
    for (int k = 0; k < 4; k++) {
      float f = fmodf(t * 0.45f + k * 0.25f, 1);
      g.drawEllipse(cx, cy, 24 + f * 130, 14 + f * 44, ui::blend(col::bg, color, (1 - f) * 190));
    }
    g.fillCircle(cx, cy, 24, col::panel);
    ui::icon(g, Icon::Home, cx, cy, 30, color, col::panel);
    int m = found ? min(hn, 10) : 0;
    for (int i = 0; i < m; i++) {
      float a = i * 2.39996f + t * 0.12f, far = i % 2 ? 1.0f : 0.68f;
      int x = cx + cosf(a) * 128 * far, y = cy + sinf(a) * 40 * far;
      if (abs(x - cx) < 34 && abs(y - cy) < 30) x += x < cx ? -30 : 30;
      bool ours = u->heard[i].rank >= 5;
      g.fillCircle(x, y, 12, ours ? ui::blend(col::panel, color, 110) : col::panel2);
      ui::icon(g, u->heard[i].icon, x, y, 14, ours ? col::text : col::dim, ours ? ui::blend(col::panel, color, 110) : col::panel2);
    }
  }
  void makeWheel() {
    float R = WHEEL / 2;
    for (int y = 0; y < WHEEL; y++) for (int x = 0; x < WHEEL; x++) {
      float dx = x - R, dy = R - y, r = sqrtf(dx * dx + dy * dy);
      uint16_t c = col::bg;
      if (r < R + 0.5f) {
        int h = lroundf(atan2f(dy, dx) * 57.29578f);
        Rgb k = hsv((h + 360) % 360, min(100, (int)(r * 100 / R)));
        c = rgb(k.r, k.g, k.b);
        if (r > R - 0.5f) c = ui::blend(c, col::bg, (r - R + 0.5f) * 255);
      }
      u->wheel[y * WHEEL + x] = c << 8 | c >> 8;
    }
  }
  void drawWheel(TFT_eSprite& g, int hue, int sat, bool line) {
    g.pushImage(GX - WHEEL / 2, GY - WHEEL / 2, WHEEL, WHEEL, u->wheel);
    float a = hue / 57.29578f, r = sat * (WHEEL / 2 - 7) / 100.0f;
    int x = GX + lroundf(cosf(a) * r), y = GY - lroundf(sinf(a) * r);
    if (line) g.drawWideLine(GX, GY, GX + cosf(a) * (WHEEL / 2 - 3), GY - sinf(a) * (WHEEL / 2 - 3), 2, col::text);
    g.fillSmoothCircle(x, y, 10, TFT_BLACK);
    g.fillSmoothCircle(x, y, 9, col::text, TFT_BLACK);
    Rgb k = hsv(hue, sat);
    g.fillSmoothCircle(x, y, 7, rgb(k.r, k.g, k.b), col::text);
  }
  static String whiteName(int k) { return k < 2700 ? "Candle" : k < 3300 ? "Warm" : k < 4300 ? "Neutral" : k < 5400 ? "Cool" : "Daylight"; }
  void drawLight(TFT_eSprite& g) {
    const Device& d = u->cur;
    ui::header(g, d.name, color);
    uint16_t c = d.colour();
    ui::ease(level, d.on ? max(0, (int)d.level) : 0, 70);
    if (mode == BRIGHT) {
      int r = 40;
      for (int k = 3; k >= 0; k--) g.fillCircle(GX, GY, r + k * 2, shade(c, (int)(level * 0.42f) * (5 - k) / 5));  // the lamp itself
      uint16_t back = shade(c, (int)(level * 0.42f));
      g.drawSmoothArc(GX, GY, GR, GR - 9, 45, 315, col::panel2, col::bg, true);
      if (level > 0.5f) g.drawSmoothArc(GX, GY, GR, GR - 9, 45, 45 + 2.7f * level, c, col::bg, true);
      if (d.on && d.level >= 0) { ui::text(g, String((int)lroundf(level)), GX, GY - 24, col::text, 4, ui::C); ui::text(g, "%", GX, GY + 22, ui::blend(back, col::text, 200), 1, ui::C); }
      else ui::text(g, d.on ? "On" : "Off", GX, GY - 13, d.on ? col::text : col::dim, 3, ui::C);
    } else if (mode == COLOUR || mode == STRONG) drawWheel(g, d.hue, d.sat, mode == STRONG);
    else if (mode == REST) {
      g.fillSmoothCircle(GX, GY, 50, ui::blend(col::panel, color, 40));
      ui::icon(g, Icon::Gear, GX, GY - 10, 44, color, ui::blend(col::panel, color, 40));
      ui::text(g, "Everything", GX, GY + 16, col::text, 1, ui::C);
    } else if (mode == WHITE) {
      for (int i = 0; i < 54; i++) { Rgb k = kelvinRgb(2200 + i * 4300 / 53); g.drawArc(GX, GY, GR, GR - 12, 45 + i * 5, 51 + i * 5 > 315 ? 315 : 51 + i * 5, rgb(k.r, k.g, k.b), col::bg, false); }
      int k = d.kelvin ? d.kelvin : 2700;
      float a = (45 + (constrain(k, 2200, 6500) - 2200) * 270.0f / 4300) / 57.29578f;
      int x = GX - lroundf(sinf(a) * (GR - 6)), y = GY + lroundf(cosf(a) * (GR - 6));
      Rgb now = kelvinRgb(k);
      g.fillSmoothCircle(GX, GY, 40, shade(rgb(now.r, now.g, now.b), 30));
      g.fillSmoothCircle(x, y, 11, col::bg);
      g.fillSmoothCircle(x, y, 9, col::text, col::bg);
      g.fillSmoothCircle(x, y, 6, rgb(now.r, now.g, now.b), col::text);
      ui::text(g, d.kelvin ? whiteName(k) : String("White"), GX, GY - 10, col::text, 2, ui::C);
      ui::text(g, String(k) + " K", GX, GY + 10, col::dim, 1, ui::C);
    } else {
      int m = effectCount(d);
      if (!m) { ui::spinner(g, GX, GY - 10, 12, color); ui::text(g, "Asking for its effects", GX, GY + 14, col::dim, 1, ui::C); }
      else {
        ui::ease(roll, max(0, (int)d.effect), 70);
        g.fillRoundRect(6, GY - 13, 152, 26, 7, ui::blend(col::panel, color, 70));
        g.setViewport(6, ui::TOP, 152, ui::BOTTOM - ui::TOP, false);
        for (int i = (int)roll - 3; i <= (int)roll + 4; i++) {
          if (i < 0 || i >= m) continue;
          float off = i - roll;
          const char* e = effectName(d, i);
          if (*e == '-') e = "...";
          ui::text(g, ui::fit(g, e, 140), GX, GY - 8 + lroundf(off * 24), ui::blend(col::text, col::bg, min(220, (int)(fabsf(off) * 90))), 1, ui::C);
        }
        g.resetViewport();
      }
    }
    String wrong = troubleOf(d);
    if (wrong.length()) ui::paragraph(g, wrong, 168, 40, 144, 6, d.trouble ? col::warn : col::dim);
    else {
      static const char* const NAME[] = {"Brightness", "Color", "Strength", "White", "Effect", "All settings"};
      int count = 0;
      for (int i = 0; i < MODES; i++) count += has(d, i);
      int high = count > 5 ? 20 : 24, y = GY - count * high / 2, in = (high - 18) / 2;
      for (int i = 0; i < MODES; i++) {
        if (!has(d, i)) continue;
        bool on = i == mode;
        if (on) { g.fillRoundRect(164, y, 150, high - 2, 6, ui::blend(col::panel, color, 70)); g.fillRoundRect(164, y, 4, high - 2, 2, color); }
        ui::text(g, NAME[i], 176, y + in, on ? col::text : col::dim);
        uint16_t vc = on ? col::text : col::dim;
        if (i == BRIGHT) ui::text(g, !d.on ? String("Off") : d.level < 0 ? String("") : String(d.level) + "%", 308, y + in, vc, 1, ui::R);
        if (i == COLOUR) { Rgb k = hsv(d.hue, d.sat); g.fillSmoothCircle(299, y + high / 2 - 1, 7, d.kelvin ? col::panel2 : rgb(k.r, k.g, k.b), on ? ui::blend(col::panel, color, 70) : col::bg); }
        if (i == STRONG) ui::text(g, d.kelvin ? String("-") : String(d.sat) + "%", 308, y + in, vc, 1, ui::R);
        if (i == WHITE) ui::text(g, d.kelvin ? whiteName(d.kelvin) : String("-"), 308, y + in, vc, 1, ui::R);
        if (i == EFFECT && d.effect > 0) ui::text(g, ui::fit(g, effectName(d, d.effect), 70), 308, y + in, vc, 1, ui::R);
        if (i == REST) tri(g, 303, y + high / 2 - 1, 5, 3, vc);
        y += high;
      }
    }
    int modes = 0;
    for (int i = 0; i < MODES; i++) modes += has(d, i);
    ui::footer(g, mode == REST ? "" : mode == EFFECT ? "Choose" : "Change", mode == REST ? "Open" : d.on ? "Off" : "On", "Back", modes > 1 ? "Next setting" : "");
  }
  void drawPlug(TFT_eSprite& g) {
    const Device& d = u->cur;
    ui::header(g, d.name, color);
    uint16_t c = d.on ? d.colour() : col::dim;
    ui::ease(level, d.on ? 100 : 0, 90);
    for (int k = 4; k >= 0; k--) g.fillCircle(GX, GY, 46 + k * 3, shade(d.colour(), (int)(level * 0.22f) * (5 - k) / 5));
    g.fillSmoothCircle(GX, GY, 46, ui::blend(col::panel, d.colour(), level * 0.8f));
    g.drawSmoothCircle(GX, GY, 46, c, col::bg);
    powerSign(g, GX, GY, 21, d.on ? col::text : col::dim, ui::blend(col::panel, d.colour(), level * 0.8f));
    String wrong = troubleOf(d);
    if (wrong.length()) ui::paragraph(g, wrong, 168, 40, 144, 6, d.trouble ? col::warn : col::dim);
    else {
      ui::text(g, d.on ? "On" : "Off", 168, 32, c, 3);
      ui::text(g, ui::fit(g, d.model, 144), 168, 62, col::dim);
      if (d.watts >= 0) {
        float top = 10;
        for (int i = 0; i < u->watts.n; i++) top = max(top, u->watts.at(i) * 1.2f);
        ui::stat(g, 166, 84, 148, 62, "Power it draws", String(d.watts, d.watts < 100 ? 1 : 0), "W", d.colour(), &u->watts, 0, top);
      }
    }
    ui::footer(g, "", d.on ? "Switch off" : "Switch on", "Back", d.kind == TUYA ? "All settings" : "");
  }
  void drawEvery(TFT_eSprite& g) {
    readPoints();
    const Device& d = u->cur;
    ui::header(g, d.name, color);
    String wrong = troubleOf(d);
    if (wrong.length() || !pn) {
      if (wrong.length()) ui::paragraph(g, wrong, 30, 60, 260, 4, d.trouble ? col::warn : col::dim);
      else { ui::spinner(g, 160, 76, 14, color); ui::text(g, "Asking for its settings", 160, 104, col::dim, 1, ui::C); }
      ui::footer(g, "", "");
      return;
    }
    constexpr int H = 25, ROWS = 5;
    if (row < topRow) topRow = row;
    if (row > topRow + ROWS - 1) topRow = row - ROWS + 1;
    topRow = constrain(topRow, 0, max(0, pn - ROWS));
    int w = pn > ROWS ? SCREEN_W - 18 : SCREEN_W - 12, right = w - 4;
    for (int i = topRow; i < min(pn, topRow + ROWS); i++) {
      const Point& p = u->pts[i];
      int y = 26 + (i - topRow) * H, m = y + H / 2 - 1, used = 0;
      bool on = i == row, set = p.writes && p.kind != P_RAW;
      uint16_t back = on ? ui::blend(col::panel, color, turning ? 110 : 70) : col::bg, c = !set ? col::dim : on ? col::text : ui::blend(col::dim, col::text, 120);
      if (on) { g.fillRoundRect(6, y, w, H - 2, 5, back); g.fillRoundRect(6, y, 4, H - 2, 2, color); }
      Rgb k;
      if (p.kind == P_SWITCH && set) {
        uint16_t slot = p.value ? ui::blend(back, col::good, 170) : on ? ui::blend(back, col::text, 60) : col::panel2;
        g.fillRoundRect(right - 28, m - 7, 28, 15, 7, slot);
        g.fillSmoothCircle(p.value ? right - 8 : right - 21, m, 5, p.known ? col::text : col::dim, slot);
        used = 36;
      } else if (p.kind == P_COLOUR && p.known && pointColour(p, k)) { g.fillSmoothCircle(right - 9, m, 8, rgb(k.r, k.g, k.b), back); used = 26; }
      else {
        int x = right;
        if (set && (p.kind == P_CHOICE || (on && turning))) { tri(g, right - 4, m, 5, 3, turning && on ? color : c); x -= 13; }
        used = ui::text(g, ui::fit(g, pointText(p), 140), x, y + 3, set ? turning && on ? color : c : col::dim, 1, ui::R) + right - x + 8;
        if (on && turning) { tri(g, right - used - 1, m, 5, 2, color); used += 10; if (p.max > p.min) g.fillRect(14, y + H - 5, max(2, (int)((right - 14L) * (clampInt(p.value, p.min, p.max) - p.min) / (p.max - p.min))), 2, color); }
      }
      ui::text(g, ui::fit(g, p.name, right - used - 18), 18, y + 3, set ? col::text : col::dim);
    }
    if (pn > ROWS) {
      int all = ROWS * H - 2, t = max(10, all * ROWS / pn);
      g.fillRoundRect(SCREEN_W - 7, 26, 3, all, 1, col::panel);
      g.fillRoundRect(SCREEN_W - 7, 26 + (all - t) * topRow / (pn - ROWS), 3, t, 1, color);
    }
    const Point& p = u->pts[row];
    if (turning) ui::footer(g, "Change", "Done");
    else ui::footer(g, "Choose", !p.writes || p.kind == P_RAW ? "" : p.kind == P_SWITCH ? (p.value ? "Off" : "On") : p.kind == P_NUMBER ? "Change" : "Open", "Back", !d.switches ? "" : d.on ? "All off" : "All on");
  }
  void drawPicks(TFT_eSprite& g) {
    readPoints();
    if (page != PICKS) { drawEvery(g); return; }
    ui::header(g, u->pts[row].name, color);
    fillPicks();
    menu.draw(g, color);
    ui::footer(g, "Choose", "Take it");
  }
  void drawTint(TFT_eSprite& g) {
    static const char* const NAME[] = {"Color", "Strength", "Brightness"};
    ui::header(g, u->pts[row].name, color);
    drawWheel(g, tint[0], tint[1], part == 1);
    Rgb k = hsv(tint[0], tint[1], tint[2]);
    g.fillRoundRect(164, 34, 150, 26, 8, rgb(k.r, k.g, k.b));
    g.drawRoundRect(164, 34, 150, 26, 8, col::line);
    for (int i = 0; i < 3; i++) {
      int y = 70 + i * 25;
      bool on = i == part;
      if (on) { g.fillRoundRect(164, y, 150, 23, 6, ui::blend(col::panel, color, 70)); g.fillRoundRect(164, y, 4, 23, 2, color); }
      ui::text(g, NAME[i], 176, y + 3, on ? col::text : col::dim);
      if (i) ui::text(g, String(tint[i]) + "%", 308, y + 3, on ? col::text : col::dim, 1, ui::R);
      else { Rgb pure = hsv(tint[0], 100); g.fillSmoothCircle(299, y + 11, 7, rgb(pure.r, pure.g, pure.b), on ? ui::blend(col::panel, color, 70) : col::bg); }
    }
    ui::footer(g, "Change", "Next");
  }
  void step(TFT_eSprite& g, int nr, int y, int h, const char* what, uint16_t c = col::text) {
    g.fillRoundRect(16, y, 288, h, 6, col::panel);
    g.fillSmoothCircle(32, y + h / 2, 8, color, col::panel);
    ui::text(g, String(nr), 32, y + h / 2 - 8, col::bg, 1, ui::C);
    ui::text(g, what, 50, y + h / 2 - 8, c);
  }
  void drawLife(TFT_eSprite& g) {
    ui::header(g, "Smart Life lights", color);
    bool ready = !demo && tuyaReady();
    if (!demo && tuyaBusy()) {
      ui::spinner(g, 160, 70, 16, color);
      ui::text(g, ui::fit(g, tuyaSays(), 300), 160, 104, col::text, 1, ui::C);
      ui::footer(g, "", "");
      return;
    }
    String top = misfit ? String(u->cur.name) + " doesn't take its key. Was it paired again? Then get the keys once more, and close the Smart Life app."
                        : String("Lamps, plugs and fireplaces from the Smart Life or Tuya app. T-Kit needs their key once.");
    int lines = ui::paragraph(g, top, 14, 28, 294, 3, misfit ? col::warn : col::dim);
    if (ready) {
      String said = tuyaSays();
      ui::paragraph(g, said.length() ? said : String("Added something new in that app? Get the keys once more."), 14, 38 + lines * 18, 294, 3, col::text);
      ui::footer(g, "", "Get the keys");
      return;
    }
    static const char* const STEP[] = {"Open T-Kit's page on a phone", "Remotes, Add Smart Life lights", "Follow the steps there, 10 minutes"};
    int high = misfit && lines > 2 ? 20 : 25, y = 150 - 3 * high;
    for (int i = 0; i < 3; i++) step(g, i + 1, y + i * high, high - 3, STEP[i]);
    ui::footer(g, "", "Show the page's code");
  }
  void drawSpeaker(TFT_eSprite& g) {
    const Device& d = u->cur;
    ui::header(g, d.name, color);
    uint16_t c = d.muted ? col::dim : d.colour();
    ui::ease(level, max(0, (int)d.level), 70);
    ui::gauge(g, GX, GY, GR, 10, level / 100, c, d.level < 0 ? String("-") : String((int)lroundf(level)), d.trouble == FIXED_VOLUME ? "Fixed" : d.muted ? "Muted" : "Volume");
    String wrong = troubleOf(d);
    if (!wrong.length() && d.trouble == FIXED_VOLUME && !*d.now) wrong = "Its volume is fixed. Use the TV or amplifier it is plugged into.";
    if (wrong.length()) ui::paragraph(g, wrong, 168, 40, 144, 6, d.trouble ? col::warn : col::dim);
    else if (!d.plays && !*d.now) ui::paragraph(g, d.known ? "Nothing is playing." : "Asking it ...", 168, 50, 144, 3, col::dim);
    else {
      const char* what = *d.now ? d.now : d.playing ? "Playing" : "Nothing chosen";
      bool wide = ui::textW(g, what, 2) > 146;  // big when it fits, else on two lines
      if (!wide) ui::text(g, what, 168, 34, col::text, 2);
      int lines = wide ? ui::paragraph(g, what, 168, 28, 146, 2, col::text) : 0;
      ui::text(g, ui::fit(g, d.by, 146), 168, wide ? 30 + lines * 18 : 56, d.colour());
      if (d.len > 0 && d.pos >= 0) {
        int pos = min(d.len, d.pos + (d.playing && !demo ? (int)((millis() - d.polledAt) / 1000) : 0));
        ui::bar(g, 168, 90, 146, 5, (float)pos / d.len, d.colour());
        ui::text(g, clockText(pos), 168, 98, col::dim, 0);
        ui::text(g, clockText(d.len), 314, 98, col::dim, 0, ui::R);
      }
      if (d.plays) for (int i = 0; i < 3; i++) {
        int x = 190 + i * 51, r = i == 1 ? 17 : 14;
        bool on = i != 1 && song;
        uint16_t back = on ? ui::blend(col::panel, color, 90) : i == 1 ? ui::blend(col::panel, d.colour(), 60) : col::panel;
        g.fillSmoothCircle(x, 130, r, back);
        if (on) g.drawSmoothCircle(x, 130, r, color, col::bg);
        uint16_t k = i == 1 || on ? col::text : col::dim;
        if (i == 1) playSign(g, x, 130, 7, !d.playing, k);
        else { tri(g, x + (i ? -2 : 2), 130, 6, i ? 3 : 2, k); g.fillRect(x + (i ? 4 : -6), 124, 3, 13, k); }
      }
    }
    ui::footer(g, song ? "Next, last" : "Volume", d.plays ? (d.playing ? "Pause" : "Play") : d.muted ? "Sound on" : "Mute", "Back", !d.plays ? "" : song ? "Volume" : "Skip songs");
  }
  void drawBlocked(TFT_eSprite& g) {
    static const char* const STEP[] = {"Settings, then System", "Advanced system settings", "Control by mobile apps", "Network access: Enabled"};
    ui::text(g, "This Roku refuses apps. On the TV, open:", 160, 26, col::warn, 1, ui::C);
    for (int i = 0; i < 4; i++) step(g, i + 1, 44 + i * 22, 20, STEP[i], i == 3 ? col::good : col::text);
    ui::text(g, "or Permissive", 298, 117, col::dim, 0, ui::R);
    ui::text(g, "The remote in the Infrared app works anyway.", 160, 133, col::text, 1, ui::C);
    ui::footer(g, "", "Try again", "Back", "Infrared remote");
  }
  void drawRemote(TFT_eSprite& g) {
    const Device& d = u->cur;
    ui::header(g, d.name, color);
    if (d.trouble == BLOCKED) { drawBlocked(g); return; }
    const int cx = 61, cy = 88;
    bool hit = millis() - flashAt < 170;
    if (!d.online || !d.on) {
      g.fillSmoothCircle(cx, cy, 46, col::panel);
      powerSign(g, cx, cy, 20, d.online ? color : col::dim, col::panel);
    } else if (role == VOLUME) {
      ui::ease(level, max(0, (int)d.level), 70);
      if (d.level >= 0) ui::gauge(g, cx, cy, 50, 9, level / 100, d.muted ? col::dim : color, String((int)lroundf(level)), d.muted ? "Muted" : "Volume");
      else {  // it does not tell how loud it is
        g.fillSmoothCircle(cx, cy, 50, col::panel);
        horn(g, cx, cy, d.muted ? col::dim : color, col::panel, d.muted);
        for (int k = 0; k < 2; k++) {
          uint16_t c = hit && flash == 2 - k ? col::text : col::dim;
          int x = k ? cx + 33 : cx - 33;
          g.fillRect(x - 6, cy - 1, 13, 3, c);
          if (k) g.fillRect(x - 1, cy - 6, 3, 13, c);
        }
      }
    } else {
      g.fillSmoothCircle(cx, cy, 51, col::panel);
      for (int k = 0; k < 4; k++) {
        bool axis = (k < 2) == (role == UPDOWN), now = hit && flash == k + 1;
        int dx = k == 2 ? -36 : k == 3 ? 36 : 0, dy = k == 0 ? -36 : k == 1 ? 36 : 0;
        if (now) g.fillSmoothCircle(cx + dx, cy + dy, 13, ui::blend(col::panel, color, 140), col::panel);
        tri(g, cx + dx, cy + dy, now ? 9 : 7, k, now ? col::text : axis ? color : col::line);
      }
      bool ok = hit && flash == 5;
      g.fillSmoothCircle(cx, cy, ok ? 22 : 20, ok ? color : ui::blend(col::panel, color, 90), col::panel);
      ui::text(g, "OK", cx, cy - 8, ok ? col::bg : col::text, 1, ui::C);
    }
    // what is on, or the name of the button that is chosen
    if (!d.online) ui::text(g, !demo && looking() ? "Looking for it" : "It doesn't answer", 124, 30, col::warn);
    else if (picking) ui::text(g, BUTTON[button], 124, 29, color);
    else {
      int x = 124;
      bool media = d.on && d.len > 0;
      if (media) { playSign(g, 130, 37, 5, d.playing, color); x = 144; }
      ui::text(g, ui::fit(g, !d.on ? "Off. Click to switch it on" : *d.now ? d.now : "On", 316 - x), x, 28, col::text);
      if (media && d.pos >= 0) ui::bar(g, 124, 45, 192, 3, (float)min(d.pos, d.len) / d.len, color);
    }
    for (int i = 0; i < BUTTONS; i++) {
      int x = 124 + i % 5 * 39, y = 51 + i / 5 * 33;
      bool on = picking && i == button, now = !picking && i == role && d.on, sent = on && hit;
      uint16_t back = sent ? color : on ? ui::blend(col::panel, color, 90) : now ? ui::blend(col::panel, color, 60) : col::panel;
      g.fillRoundRect(x, y, 36, 30, 7, back);
      if (on) { g.drawRoundRect(x, y, 36, 30, 7, color); g.drawRoundRect(x + 1, y + 1, 34, 28, 6, color); }
      sign(g, i, x + 18, y + 15, sent ? col::bg : i == B_POWER ? col::bad : on || now ? col::text : picking || d.on ? ui::blend(col::dim, col::text, 60) : ui::blend(col::panel, col::dim, 120), back);
    }
    if (picking) ui::footer(g, "Choose", "Press", "Back", "Done");
    else if (!d.on) ui::footer(g, "", "Switch on", "Back", "Buttons");
    else ui::footer(g, role == UPDOWN ? "Up, down" : role == SIDEWAYS ? "Sideways" : "Volume", role == VOLUME ? "Mute" : "OK", "Back", "Buttons");
  }
  void drawApps(TFT_eSprite& g) {
    ui::header(g, u->cur.name, color);
    if (!chn) {
      if (chDone) ui::message(g, "No apps came", "The Roku didn't tell its list.\nGo back and try again.", col::warn);
      else { ui::spinner(g, 160, 76, 14, color); ui::text(g, "Asking the Roku for its apps", 160, 104, col::dim, 1, ui::C); }
      ui::footer(g, "", "");
      return;
    }
    static int top = 0;
    int row = appSel / 4, rows = (chn + 3) / 4;
    if (row < top) top = row;
    if (row > top + 1) top = row - 1;
    top = constrain(top, 0, max(0, rows - 2));
    ui::ease(scroll, top, 60);
    g.setViewport(0, ui::HEAD, SCREEN_W, 108, false);
    for (int i = 0; i < chn; i++) {
      int x = 4 + i % 4 * 78, y = 26 + lroundf((i / 4 - scroll) * 53);
      if (y < -30 || y > 134) continue;
      const Channel& c = u->ch[i];
      bool on = i == appSel;
      const uint16_t* px = demo ? nullptr : logo(i);
      uint32_t h = 5381;
      for (const char* s = c.id; *s; s++) h = h * 33 + *s;
      Rgb k = hsv(h * 137 % 360, 55, 46);
      uint16_t back = px ? col::panel : c.input ? col::panel2 : rgb(k.r, k.g, k.b);
      g.fillRoundRect(x, y, 74, 50, 6, back);
      if (px) g.pushImage(x + 5, y + 1, ICON_W, ICON_H, px);
      else if (c.input) ui::icon(g, Icon::Tv, x + 37, y + 18, 22, color, back);
      else { char t[2] = {c.name[0], 0}; ui::text(g, t, x + 37, y + 6, col::text, 3, ui::C); }
      if (!px) ui::text(g, ui::fit(g, c.name, 70, 0), x + 37, y + 38, col::text, 0, ui::C);
      if (on) for (int b = 0; b < 3; b++) g.drawRoundRect(x + b - 1, y + b - 1, 76 - 2 * b, 52 - 2 * b, 7 - b, b == 2 ? col::bg : color);
    }
    g.resetViewport();
    ui::text(g, ui::fit(g, u->ch[appSel].name, 250), 6, 134, col::text);
    ui::text(g, String(appSel + 1) + " / " + String(chn), 314, 134, col::dim, 1, ui::R);
    ui::footer(g, "Choose", u->ch[appSel].input ? "Switch to it" : "Open on the TV");
  }
  void drawPair(TFT_eSprite& g) {
    ui::header(g, u->cur.name, color);
    int left = demo ? 21 : pairLeft();
    g.fillRoundRect(GX - 50, GY - 50, 100, 100, 22, col::text);  // the bridge from above
    g.drawRoundRect(GX - 50, GY - 50, 100, 100, 22, col::dim);
    for (int i = 0; i < 3; i++) g.fillCircle(GX - 12 + i * 12, GY - 36, 2, rgb(56, 189, 248));
    float beat = left ? (sinf(millis() / 220.0f) + 1) / 2 : 0;
    g.fillSmoothCircle(GX, GY + 4, 27, ui::blend(rgb(214, 218, 228), rgb(56, 189, 248), beat * 160), col::text);
    g.drawSmoothCircle(GX, GY + 4, 27, rgb(150, 160, 182), col::text);
    if (left) {
      ui::text(g, "Press the round", 164, 36, col::text, 2);
      ui::text(g, "button now", 164, 56, col::text, 2);
      ui::paragraph(g, "It is on top of your Hue bridge.", 164, 80, 150, 2, col::dim);
      ui::bar(g, 164, 124, 146, 6, left / 30.0f, color);
      ui::text(g, String(left) + " s", 310, 132, col::dim, 1, ui::R);
    } else ui::paragraph(g, "Go to your Hue bridge, click here, then press its round button.", 164, 40, 150, 5, col::text);
    ui::footer(g, "", left ? "" : "Try again");
  }
  void drawAround1(TFT_eSprite& g) {
    const Heard* h = nullptr;
    for (int i = 0; i < hn; i++) if (u->heard[i].ip == around) h = &u->heard[i];
    ui::header(g, "What answers", color);
    if (!h) { ui::footer(g, "", ""); return; }
    g.fillCircle(36, 56, 26, ui::blend(col::panel, color, h->rank >= 9 ? 110 : 40));
    ui::icon(g, h->icon, 36, 56, 32, h->rank >= 9 ? col::text : color, ui::blend(col::panel, color, h->rank >= 9 ? 110 : 40));
    ui::text(g, ui::fit(g, *h->name ? h->name : "It gives no name", 236, 2), 74, 32, col::text, 2);
    ui::text(g, ui::fit(g, *h->what ? h->what : "Something on your network", 236), 74, 52, color);
    ui::text(g, ipText(h->ip), 74, 70, col::dim);
    int y = 94;
    if (*h->maker) { ui::text(g, "Is a", 12, y, col::dim); ui::text(g, ui::fit(g, h->maker, 236), 74, y, col::text); y += 18; }
    ui::text(g, "Speaks", 12, y, col::dim);
    ui::paragraph(g, *h->says ? h->says : "Nothing T-Kit knows", 74, y, 240, (148 - y) / 18, col::text);
    ui::footer(g, "", "");
  }
  void draw(TFT_eSprite& g) override {
    if (!u) { ui::message(g, title, "Not enough memory right now.\nClose this app and try again.", col::bad); return; }
    if (entry.active()) { entry.draw(g, color); return; }
    switch (page) {
      case START: drawStart(g); break;
      case LIGHT: drawLight(g); break;
      case PLUG: drawPlug(g); break;
      case SPEAK: drawSpeaker(g); break;
      case REMOTE: drawRemote(g); break;
      case APPS: drawApps(g); break;
      case EVERY: drawEvery(g); break;
      case PICKS: drawPicks(g); break;
      case TINT: drawTint(g); break;
      case LIFE: drawLife(g); break;
      case PAIR: drawPair(g); break;
      case AROUND1: drawAround1(g); break;
      case HELP: {
        const Tip& t = TIPS[tip];
        ui::header(g, "What works", color);
        g.fillCircle(40, 76, 27, ui::blend(col::panel, color, 50));
        ui::icon(g, t.icon, 40, 76, 32, color, ui::blend(col::panel, color, 50));
        ui::text(g, t.title, 82, 32, col::text, 2);
        ui::paragraph(g, t.text, 82, 54, 230, 5, col::dim);
        for (int i = 0; i < TIPS_N; i++) g.fillCircle(160 + (i * 2 - TIPS_N + 1) * 5, 146, 2, i == tip ? color : col::line);
        ui::footer(g, "Next tip", "");
        break;
      }
      default:
        ui::header(g, page == MORE ? String(title) : page == OURS ? String("My devices") : page == OURS1 ? String(u->cur.name) : "On my Wi-Fi: " + String(hn), color);
        fillMenu();
        if (menu.items.empty()) { ui::spinner(g, 160, 76, 14, color); ui::text(g, "Nothing has announced itself yet", 160, 104, col::dim, 1, ui::C); }
        menu.draw(g, color);
        ui::footer(g, "Choose", page == AROUND ? "Details" : "Open");
    }
  }

  // ------------------------------------------------------------ invented data for the pictures
  void showDemo(int k) {
    demo = k;
    menu.clear();
    n = hn = chn = 0;
    for (Device& d : u->list) d = Device();
    auto add = [&](Kind kind, const char* name, bool on, int lv) -> Device& {
      Device& d = u->list[n++];
      snprintf(d.id, sizeof d.id, "demo-%d", n);
      d.kind = kind; copy(d.name, name); d.on = on; d.level = lv; d.online = d.known = true; d.ip = 0x0A01A8C0 + (n << 24);
      return d;
    };
    if (k != 2 && k != 3 && k != 20) {
      Device& tv = add(ROKU, "Living room TV", k != 14, 24); tv.tv = tv.sounds = tv.plays = tv.playing = tv.fav = true; copy(tv.now, "Netflix"); tv.pos = 1830; tv.len = 5400;
      if (k == 13) tv.trouble = BLOCKED;
      Device& s = add(SONOS, "Kitchen", true, 32); s.sounds = s.plays = s.playing = true; copy(s.now, "Blue Lanterns"); copy(s.by, "The Paper Boats"); s.pos = 74; s.len = 200;
      Device& h = add(HUE, "Living room", true, 65); h.switches = h.dims = h.colours = h.whites = true; h.kelvin = 2700;
      Device& w = add(WLED, "Desk strip", true, 80); w.switches = w.dims = w.colours = w.whites = w.effects = true; w.hue = 285; w.sat = 85;
      Device& z = add(WIZ, "Reading lamp", true, 45); z.switches = z.dims = z.colours = z.whites = z.effects = true; z.hue = 20; z.sat = 90; if (k == 7) z.effect = 3;
      Device& p = add(SHELLY, "Coffee maker", true, -1); p.switches = true; p.watts = 842; copy(p.model, "Shelly Plug");
      Device& o = add(WIZ, "Porch", false, 0); o.switches = o.dims = true; o.online = false;
      Device& b = add(BRIDGE, "Hue Bridge", true, -1); b.trouble = NOT_PAIRED;
      Device& f = add(TUYA, "Fireplace", true, 80); f.switches = f.dims = f.colours = f.effects = true; f.hue = 24; f.sat = 100; f.effect = 0; if (k == 29) f.trouble = NEEDS_KEY;
    }
    pn = 0;
    auto can = [&](PointKind kind, const char* name, int v, int lo, int hi, const char* text = "", const char* range = "", bool writes = true) {
      Point& p = u->pts[pn++];
      memset(&p, 0, sizeof p);
      p.id = pn; p.kind = kind; p.known = true; p.writes = writes; p.value = v; p.min = lo; p.max = hi; p.step = 1; p.range = range;
      copy(p.name, name); copy(p.text, text);
    };
    can(P_SWITCH, "Power", 1, 0, 1);
    can(P_CHOICE, "Flame color", 0, 0, 0, "blue_orange", "orange\0blue\0blue_orange\0purple\0green\0red\0white\0rainbow\0");
    can(P_NUMBER, "Flame brightness", 4, 1, 5);
    can(P_COLOUR, "Ember bed color", 0, 0, 1000, "001803e80320");
    can(P_NUMBER, "Flame speed", 60, 0, 100); strcpy(u->pts[4].unit, "%");
    can(P_SWITCH, "Heating", 0, 0, 1);
    can(P_NUMBER, "Set temperature", 72, 62, 82); strcpy(u->pts[6].unit, "F");
    can(P_CHOICE, "Timer", 0, 0, 0, "off", "off\0001h\0002h\0004h\0008h\0");
    can(P_NUMBER, "Temperature now", 69, 0, 99, "", "", false); strcpy(u->pts[8].unit, "F");
    auto hear = [&](const char* name, const char* what, const char* says, const char* maker, Icon ic, int rank) {
      Heard& h = u->heard[hn++];
      h = Heard();
      h.ip = 0x0A01A8C0 + ((uint32_t)hn * 7 << 24); copy(h.name, name); copy(h.what, what); copy(h.says, says); copy(h.maker, maker); h.icon = ic; h.rank = rank;
    };
    hear("Living room TV", "Roku", "Roku, UPnP, AirPlay", "TCL 43S455", Icon::Tv, 9);
    hear("Kitchen", "Sonos speaker", "Works with T-Kit, Sonos, Spotify, AirPlay sound", "Sonos One", Icon::Speaker, 9);
    hear("Desk strip", "LED strip", "WLED, Web page", "WLED, 60 LEDs", Icon::Light, 9);
    hear("Office printer", "Printer", "Printing, Scanning, Web page", "Inkjet 500", Icon::Laptop, 4);
    hear("Guest laptop", "Computer", "File sharing, Remote login", "", Icon::Laptop, 3);
    hear("", "Apple device", "Apple", "", Icon::Phone, 2);
    static const char* const APPS_[][2] = {{"tvinput.hdmi1", "Game console"}, {"tvinput.dtv", "Antenna TV"}, {"12", "Netflix"}, {"13", "Prime Video"}, {"837", "YouTube"}, {"2285", "Hulu"}, {"291097", "Disney Plus"}, {"151908", "The Roku Channel"}, {"22297", "Spotify Music"}, {"551012", "Apple TV"}};
    for (auto& a : APPS_) { copy(u->ch[chn].id, a[0]); copy(u->ch[chn].name, a[1]); u->ch[chn].input = chn < 2; chn++; }
    page = START;
    sel = 0;
    entry = ui::TextEntry();
    auto at = [&](int i, int m = BRIGHT) { open(u->list[i]); if (page == LIGHT) mode = m; };
    Input click;
    click.click = true;
    switch (k) {
      case 4: at(2); break;
      case 5: at(3, COLOUR); break;
      case 6: at(2, WHITE); break;
      case 7: at(4, EFFECT); roll = 3; break;
      case 8: at(5); for (int i = 0; i < 60; i++) u->watts.push(i % 30 < 20 ? 842 + i % 7 * 9 : 60 + i % 5); break;
      case 9: at(1); break;
      case 10: case 13: case 14: at(0); break;
      case 11: at(0); role = VOLUME; break;
      case 12: at(0); page = APPS; appSel = 5; scroll = 0; break;
      case 15: at(7); break;
      case 16: page = AROUND; break;
      case 17: page = AROUND1; around = u->heard[1].ip; break;
      case 18: page = MORE; break;
      case 19: page = HELP; tip = 0; break;
      case 21: at(0); button = B_TYPE; pressButton(); break;
      case 22: page = OURS; break;
      case 23: u->cur = u->list[0]; page = OURS1; break;
      case 24: at(0); picking = true; button = B_APPS; break;
      case 25: at(8, REST); break;
      case 26: at(8); openAll(LIGHT); row = 2; break;
      case 27: at(8); openAll(LIGHT); row = 1; every(click); break;
      case 28: at(8); openAll(LIGHT); row = 3; every(click); break;
      case 29: open(u->list[8]); break;
      default: break;
    }
  }
  static constexpr int DEMOS = 29;

  // ------------------------------------------------------------ commands
  const char* help() override {
    return "list | look | heard | add <ip[:port]> | show <dev> | page <dev> | on|off|toggle <dev> | level <dev> <0-100|+n|-n> | color <dev> <#rrggbb> | white <dev> <kelvin> | effect <dev> <n|next> | "
           "play|pause|next|prev|mute|unmute <dev> | key <dev> <Home|Back|Up|Select|...> | apps <dev> | launch <dev> <app id> | type <dev> <text> | fav <dev> | rename <dev> <name> | forget <dev> | pair <dev> | "
           "tuya status|key|fetch|add|forget (Smart Life devices, see: smart tuya) | set <dev> <setting> <value> (settings are in show). "
           "<dev> = number from list, id, or \"name\"";
  }
  bool awake() {  // the network side also runs for commands while the app is closed
    cmdAt = millis();
    if (demo) online();
    if (running()) return true;
    if (net::connected() && smart::start()) return true;
    cmd::error(settings.ssid.length() ? "Wi-Fi is off. Open the app first: open smart" : "no Wi-Fi is saved, join one in the Wi-Fi app first");
    return false;
  }
  static void tellAbout(JsonObject o, const Device& d, bool all) {
    o["id"] = (const char*)d.id; o["name"] = (const char*)d.name; o["kind"] = kindName(d.kind); o["online"] = d.online;
    if (!d.sounds || d.kind == ROKU) o["on"] = d.on;
    if (d.level >= 0) o["level"] = d.level;
    if (d.plays) o["playing"] = d.playing;
    if (d.muted) o["muted"] = true;
    if (*d.now) o["now"] = (const char*)d.now;  // a const array would only be pointed at, and the list is freed before the answer is written
    if (d.fav) o["fav"] = true;
    static const char* const T[] = {"", "refuses apps: on the TV set Settings > System > Advanced system settings > Control by mobile apps > Network access to Enabled (or Permissive). The infrared remote works anyway", "needs a key: allow local control in the WiZ app", "is locked with a password", "has a fixed volume", "is not paired: use pair", "doesn't take its key: get the keys again, and close the Smart Life app"};
    if (d.trouble) o["trouble"] = d.kind == TUYA && d.trouble == NEEDS_KEY ? "needs its key once: use Add Smart Life lights" : T[d.trouble];
    if (d.kind == ROKU) o["control"] = d.trouble == BLOCKED ? (d.sub == 2 ? "limited" : "refused") : d.sub == 3 ? "enabled" : "unknown";
    if (!all) return;
    o["model"] = (const char*)d.model; o["address"] = ipText(d.ip) + ":" + String(d.port);
    JsonArray can = o["can"].to<JsonArray>();
    if (d.switches || d.kind == ROKU) can.add("on/off");
    if (d.dims || d.sounds) can.add("level");
    if (d.colours) can.add("color");
    if (d.whites) can.add("white");
    if (d.effects) can.add("effect");
    if (d.plays) can.add("play");
    if (d.kind == ROKU) { can.add("key"); can.add("apps"); can.add("type"); }
    if (*d.by) o["by"] = (const char*)d.by;
    if (d.pos >= 0) o["pos"] = d.pos;
    if (d.len > 0) o["len"] = d.len;
    if (d.colours && !d.kelvin) { Rgb k = hsv(d.hue, d.sat); char t[8]; snprintf(t, sizeof t, "#%02x%02x%02x", k.r, k.g, k.b); o["color"] = t; }
    if (d.kelvin) o["white"] = d.kelvin;
    if (d.effects && d.effect >= 0) { o["effect"] = d.effect; if (*effectName(d, d.effect)) o["effectName"] = effectName(d, d.effect); }
    if (d.watts >= 0) o["watts"] = serialized(String(d.watts, 1));
    if (d.kind == TUYA) tellPoints(d, o["settings"].to<JsonArray>());
  }
  static bool pick(const String& args, Device& d, String& rest) {  // number, id or name, with or without quotes
    Device* l = (Device*)ps_malloc(sizeof(Device) * MAX_DEVICES);
    if (!l) return false;
    int m = snapshot(l, MAX_DEVICES), best = -1;
    size_t len = 0;
    bool q = args.startsWith("\"");
    String s = q ? args.substring(1) : args;
    for (int i = 0; i < m; i++) {
      char num[4];
      snprintf(num, sizeof num, "%d", i + 1);
      for (const char* key : {(const char*)l[i].id, (const char*)l[i].name, (const char*)num}) {
        size_t k = strlen(key);
        if (k > len && s.length() >= k && !strncasecmp(s.c_str(), key, k) && (s.length() == k || s[k] == (q ? '"' : ' '))) { best = i; len = k; }
      }
    }
    if (best >= 0) { d = l[best]; rest = s.substring(min(s.length(), len + (q ? 1 : 0))); rest.trim(); }
    free(l);
    return best >= 0;
  }
  bool command(const String& verb, const String& args) override {
    if (verb == "demo") {
      int k = constrain((int)args.toInt(), 1, DEMOS);
      if (isOpen(this) && u) showDemo(k);
      else { wantDemo = k; openApp(id); }
      JsonDocument j;
      j["ok"] = true;
      j["pages"] = DEMOS;
      cmd::reply(j);
      return true;
    }
    static const char* const ALL[] = {"list", "look", "heard", "add", "show", "page", "on", "off", "toggle", "level", "color", "white", "effect", "play", "pause", "next", "prev", "mute", "unmute", "key", "apps", "launch", "type", "fav", "rename", "forget", "pair", "tuya", "set"};
    bool known = false;
    for (const char* v : ALL) known |= verb == v;
    if (!known) return false;
    if (!awake()) return true;
    JsonDocument j;
    j["ok"] = true;
    if (verb == "list" || verb == "heard") {
      j["looking"] = looking();
      if (verb == "list") {
        Device* l = (Device*)ps_malloc(sizeof(Device) * MAX_DEVICES);
        int m = l ? snapshot(l, MAX_DEVICES) : 0;
        JsonArray a = j["devices"].to<JsonArray>();
        for (int i = 0; i < m; i++) { JsonObject o = a.add<JsonObject>(); o["n"] = i + 1; tellAbout(o, l[i], false); }
        free(l);
      } else {
        Heard* h = (Heard*)ps_malloc(sizeof(Heard) * MAX_HEARD);
        int m = h ? smart::heard(h, MAX_HEARD) : 0;
        JsonArray a = j["heard"].to<JsonArray>();
        for (int i = 0; i < m; i++) { JsonObject o = a.add<JsonObject>(); o["address"] = ipText(h[i].ip); o["name"] = h[i].name; o["what"] = h[i].what; o["says"] = h[i].says; }
        free(h);
      }
      cmd::reply(j);
      return true;
    }
    if (verb == "look") { look(); cmd::ok(); return true; }
    if (verb == "tuya") { tuyaCommand(args); return true; }
    if (verb == "add") { if (addAddress(args.c_str())) cmd::reply(j); else cmd::error("give a home address like 192.168.1.20 or 192.168.1.20:8060"); return true; }
    Device d;
    String rest;
    if (!pick(args, d, rest)) { cmd::error("no device with that name or number, see: smart list"); return true; }
    if (demo) { demo = 0; if (u) go(START); }
    if (verb == "show") { tellAbout(j.as<JsonObject>(), d, true); cmd::reply(j); return true; }
    if (verb == "page") { if (isOpen(this) && u) { open(d); cmd::reply(j); } else cmd::error("open the app first: open smart"); return true; }
    if (verb == "fav") { favourite(d.id, !d.fav); j["fav"] = !d.fav; cmd::reply(j); return true; }
    if (verb == "rename") { smart::rename(d.id, rest.c_str()); cmd::reply(j); return true; }
    if (verb == "forget") { forget(d.id); cmd::reply(j); return true; }
    if (verb == "pair") { if (d.kind == BRIDGE && smart::pair(d.id)) { j["press"] = "the round button on the bridge, within 30 seconds"; cmd::reply(j); } else cmd::error("only a Hue bridge needs that"); return true; }
    if (verb == "apps") {
      if (d.kind != ROKU) { cmd::error("only a Roku has apps"); return true; }
      if (isOpen(this) && u) { open(d); openApps(); }
      else focus(d.id, true);
      appsFor = d.name;
      appsAt = millis();
      j["wait"] = "the list follows as an event";
      cmd::reply(j);
      return true;
    }
    if (keyless(d)) { cmd::error(d.trouble == NEEDS_KEY ? "it needs its key once, see: smart tuya status" : "it doesn't take its key. Get the keys again: smart tuya fetch"); return true; }
    if (verb == "set") {
      String wrong = d.kind == TUYA ? setPointText(d, rest) : String("only Smart Life devices have such settings");
      if (wrong.length()) { cmd::error(wrong.c_str()); return true; }
      j["wait"] = "how it went follows as an event";
      cmd::reply(j);
      return true;
    }
    const char* no = nullptr;
    Want w;
    Device x = d;  // how it will look
    if (verb == "on" || verb == "off" || verb == "toggle") {
      if (!d.switches && d.kind != ROKU) no = "it can't be switched. Try play, pause or mute";
      x.on = w.on = verb == "toggle" ? !d.on : verb == "on";
      w.what = Want::ON;
    } else if (verb == "level") {
      if (!rest.length() || (!isdigit((uint8_t)rest[0]) && !((rest[0] == '+' || rest[0] == '-') && isdigit((uint8_t)rest[1])))) no = "give a level: 0 to 100, or +5 or -5";
      else if (!d.dims && !d.sounds) no = "it has no level";
      else if (d.trouble == FIXED_VOLUME) no = "its volume is fixed";
      int v = rest.toInt();
      bool step = rest[0] == '+' || rest[0] == '-';
      if (d.kind == ROKU) {  // a Roku only knows louder and quieter
        if (!step && d.level < 0) no = "this Roku doesn't tell its volume. Use +n or -n";
        w.step = constrain(step ? v : v - d.level, -100, 100);
        if (x.level >= 0) x.level = clampInt(x.level + w.step, 0, 100);
        w.what = w.step ? Want::STEP : 0;
      } else {
        x.level = w.level = clampInt(step ? max(0, (int)d.level) + v : v, d.dims ? 1 : 0, 100);
        w.what = Want::LEVEL;
        if (d.dims && !d.on) { x.on = w.on = true; w.what |= Want::ON; }
      }
    } else if (verb == "color") {
      if (rest.startsWith("#")) rest = rest.substring(1);
      char* e;
      long v = strtol(rest.c_str(), &e, 16);
      if (rest.length() != 6 || *e) no = "give a color like #ff8800";
      else if (!d.colours) no = "it has no colors";
      int h = 0, s = 0;
      toHsv(v >> 16 & 255, v >> 8 & 255, v & 255, h, s);
      x.hue = w.hue = h; x.sat = w.sat = s; x.kelvin = 0; x.effect = 0;
      w.what = Want::COLOUR;
    } else if (verb == "white") {
      int k = rest.toInt();
      if (k < 1500 || k > 9000) no = "give kelvin: 2200 is candle light, 6500 is daylight";
      else if (!d.whites) no = "it has no white tones";
      x.kelvin = w.kelvin = k; x.effect = 0;
      w.what = Want::WHITE;
    } else if (verb == "effect") {
      if (!d.effects) no = "it has no effects";
      int e = rest == "next" ? d.effect + 1 : rest.length() && isdigit((uint8_t)rest[0]) ? rest.toInt() : -1, most = d.kind == WLED ? 255 : effectCount(d) - 1;
      if (!no && (e < 0 || e > most)) no = "give the number of an effect, or next";
      x.effect = w.effect = e;
      w.what = Want::EFFECT;
    } else if (verb == "play" || verb == "pause") {
      if (!d.plays) no = "nothing to play on it";
      x.playing = w.play = verb == "play";
      w.what = d.kind == ROKU && d.playing == w.play ? 0 : Want::PLAY;  // a Roku has one button for both
    } else if (verb == "next" || verb == "prev") {
      if (!d.plays || d.kind == ROKU) no = "it can't skip";
      w.track = verb == "next" ? 1 : -1;
      w.what = Want::TRACK;
    } else if (verb == "mute" || verb == "unmute") {
      if (!d.sounds) no = "it makes no sound";
      x.muted = w.mute = verb == "mute";
      w.what = d.kind == ROKU && d.level >= 0 && d.muted == w.mute ? 0 : Want::MUTE;
    } else if (d.kind != ROKU) no = "only a Roku does that";
    else if (verb == "key") {
      int k = -1;
      for (int i = 0; i < K_COUNT; i++) if (rest.equalsIgnoreCase(KEYS[i])) k = i;
      if (rest.equalsIgnoreCase("ok")) k = K_OK;
      if (k < 0) no = "keys: Up Down Left Right Select Back Home Info InstantReplay Rev Play Fwd VolumeUp VolumeDown VolumeMute Power PowerOn PowerOff FindRemote Enter Backspace";
      w.keys[0] = k; w.keyN = 1;
      w.what = Want::KEY;
    } else if (verb == "launch") {
      if (!idOk(rest.c_str()) || rest.length() >= sizeof w.app) no = "give the app id from: smart apps";
      copy(w.app, rest.c_str());
      w.what = Want::LAUNCH;
    } else {
      if (!rest.length() || rest.length() >= sizeof w.text) no = "give up to 70 letters";
      plain(w.text, rest.c_str());
      w.what = Want::TYPE;
    }
    if (no) { cmd::error(no); return true; }
    if (w.what & (Want::COLOUR | Want::WHITE | Want::EFFECT) && !d.on) { x.on = w.on = true; w.what |= Want::ON; }
    w.tell = true;
    if (w.what) {
      want(d.id, [&](Device& o, Want& q) {
        o.on = x.on; o.level = x.level; o.hue = x.hue; o.sat = x.sat; o.kelvin = x.kelvin; o.effect = x.effect; o.playing = x.playing; o.muted = x.muted;
        q.add(w);
      });
      j["wait"] = "how it went follows as an event";
    }
    cmd::reply(j);
    return true;
  }
};
}  // namespace
App* smartApp() { static SmartApp a; return &a; }
