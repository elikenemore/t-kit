// Extender: passes the Wi-Fi this device is on along to a phone, a laptop and more, on a Wi-Fi of its own.
// The engine is in extender.cpp and runs on when this app is closed.
#include "apps.h"
#include "create_draw.h"
#include "extender.h"
#include "guest.h"

namespace {
using G = TFT_eSprite;
using extender::Device;
constexpr uint16_t VIOLET = rgb(129, 140, 248), SKY = rgb(56, 189, 248), AMBER = rgb(251, 191, 36);

String rate(uint32_t bytes) {  // in the unit internet plans are sold in
  const float m = bytes * 8 / 1e6f;
  return m < 0.05f ? String("0") : m < 10 ? String(m, 1) : String(lroundf(m));
}
String amount(uint64_t b) {
  const float m = b / 1e6f;
  return m < 1 ? String(lroundf(b / 1e3f)) + " KB" : m < 1000 ? String(m, m < 10 ? 1 : 0) + " MB" : String(m / 1000, 1) + " GB";
}
Icon looks(const String& name) {
  String n = name;
  n.toLowerCase();
  auto has = [&](std::initializer_list<const char*> w) { for (auto x : w) if (n.indexOf(x) >= 0) return true; return false; };
  if (has({"iphone", "phone", "pixel", "galaxy", "android", "ipad", "tab"})) return Icon::Phone;
  if (has({"tv", "roku", "chromecast", "fire", "bravia"})) return Icon::Tv;
  if (has({"watch"})) return Icon::Watch;
  if (has({"switch", "xbox", "playstation", "ps4", "ps5", "steam"})) return Icon::Game;
  if (has({"echo", "sonos", "homepod", "speaker"})) return Icon::Speaker;
  if (has({"laptop", "desktop", "mac", "book", "pc", "think", "win"})) return Icon::Laptop;
  return Icon::Phone;
}

struct ExtenderApp : App {
  ExtenderApp() : App("extend", "Extender", "One Wi-Fi login, all your devices", Icon::Ways, VIOLET) {}
  enum Page : uint8_t { HUB, JOIN, DEVICES, SPEED, FROM, STOPASK } page = HUB;
  enum Row : uint8_t { TURNON, CONNECT, WHO, FAST, SOURCE, NAME, PASS, NEWPASS, TURNOFF };
  std::vector<uint8_t> rows;
  std::vector<String> sources;
  art::SideList side;
  ui::TextEntry entry;
  ui::Trace flow;
  int sel = 0, hubSel = 0, demo = 0;
  uint32_t seenTick = 0, since = 0;
  extender::Net before = extender::NONE;
  float peak = 1;

  // ------------------------------------------------------------ what is shown: the real thing, or made up for a picture
  struct Fake { bool on = false; extender::Net net = extender::GOOD; std::vector<Device> list; uint32_t down = 0, up = 0; uint64_t total = 0; } fake;
  bool up() const { return demo ? fake.on : extender::on(); }
  extender::Net outside() const { return demo ? fake.net : extender::net(); }
  const std::vector<Device>& list() const { return demo ? fake.list : extender::devices(); }
  uint32_t down() const { return demo ? fake.down : extender::down(); }
  uint32_t upload() const { return demo ? fake.up : extender::up(); }
  uint64_t total() const { return demo ? fake.total : extender::total(); }
  extender::Setup cfg() const { return demo ? extender::Setup{"T-Kit Internet", "sunny427tiger"} : extender::setup(); }
  String source() const { return demo ? String(demo == 2 ? "" : "Hotel Guest") : ui::ascii(settings.ssid); }
  String url() const { return demo ? net::joinCode("T-Kit Internet", "sunny427tiger") : extender::joinCode(); }

  void background() override { extender::poll(); }
  bool busy() override { return extender::on(); }
  bool keepAwake() override { return page == JOIN && (list().empty() || outside() == extender::LOGIN) && millis() - since < 300000; }
  void enter() override { page = HUB; sel = hubSel = 0; side.clear(); entry = ui::TextEntry(); restart(); fill(); }
  void exit() override { demo = 0; net::off(); }
  void restart() { flow.clear(); peak = 1; seenTick = extender::ticks(); }

  void fill() {
    rows.clear();
    side.rows.clear();
    auto add = [&](Row r, const String& t, const String& v, Icon i, uint16_t c, const char* cap = nullptr) { rows.push_back(r); side.rows.push_back({t, v, i, c, cap, 0}); };
    const auto s = cfg();
    const String from = source().length() ? source() : String("none");
    if (!up()) {
      add(TURNON, "Turn on", "", Icon::Bolt, VIOLET);
      add(SOURCE, "From", from, Icon::Wifi, SKY);
      add(NAME, "Name", s.name, Icon::Tag, AMBER, "ITS OWN WI-FI");
      add(PASS, "Password", "", Icon::Key, AMBER);
      add(NEWPASS, "New password", "", Icon::Dice, AMBER);
    } else {
      const bool login = outside() == extender::LOGIN;
      add(CONNECT, login ? "Log in with a phone" : "Connect a device", "", login ? Icon::Phone : Icon::Plus, VIOLET);
      add(WHO, "Devices", String(list().size()), Icon::Laptop, col::good);
      add(FAST, "Speed", rate(down() + upload()), Icon::Chart, SKY);
      add(SOURCE, "From", from, Icon::Wifi, SKY);
      add(NAME, "Name", s.name, Icon::Tag, AMBER, "ITS OWN WI-FI");
      add(PASS, "Password", "", Icon::Key, AMBER);
      add(NEWPASS, "New password", "", Icon::Dice, AMBER);
      add(TURNOFF, "Turn off", "", Icon::Door, col::bad);
    }
    sel = constrain(sel, 0, (int)rows.size() - 1);
  }
  void go(Page p) {
    if (page == HUB) hubSel = sel;
    page = p;
    since = millis();
    sel = p == HUB ? hubSel : 0;
    side.scroll = NAN;
    if (p == FROM) {
      sources = demo ? std::vector<String>{"Hotel Guest", "Home", "Cafe"} : net::known();
      if (!demo && settings.ssid.length() && std::find(sources.begin(), sources.end(), settings.ssid) == sources.end()) sources.insert(sources.begin(), settings.ssid);
      for (size_t i = 0; i < sources.size(); i++) if (sources[i] == (demo ? String("Hotel Guest") : settings.ssid)) sel = i;
      if (!demo) net::scan();
    }
    fill_();
  }
  void fill_() { if (page == HUB) fill(); }

  // ------------------------------------------------------------ loop
  static void move(const Input& in, int& v, int n) {
    const int was = v;
    v = constrain(v + in.turn, 0, max(0, n - 1));
    if (v != was) sfx::tick();
  }
  void loop(const Input& in) override {
    if (!demo && extender::ticks() != seenTick) {
      seenTick = extender::ticks();
      flow.push(extender::down() * 8 / 1e6f);
    }
    if (!demo && before != outside()) {
      before = outside();
      if (before == extender::LOGIN && page != JOIN) ui::toast("This Wi-Fi wants a login page", col::warn, 3000);
      if (before == extender::REFUSED) ui::toast("It refused the user name or password", col::warn, 3000);
    }
    if (entry.handle(in)) return;
    if (demo && in.back) { demo = 0; restart(); return go(HUB); }
    if (!up() && page != HUB && page != FROM) go(HUB);
    switch (page) {
      case HUB: return hub(in);
      case JOIN: if (in.back || in.click) { sfx::tick(); go(HUB); } return;
      case DEVICES:
        if (in.back || in.click) { sfx::tick(); return go(HUB); }
        return move(in, sel, list().size());
      case SPEED: if (in.back || in.click) { sfx::tick(); go(HUB); } return;
      case FROM: return from(in);
      case STOPASK:
        if (in.hold) return turnOff();
        if (in.click || in.back) { sfx::tick(); go(HUB); }
        return;
    }
  }
  void hub(const Input& in) {
    fill();
    if (in.back) return goHome();
    move(in, sel, rows.size());
    if (!in.click) return;
    sfx::tick();
    const uint8_t r = rows[sel];
    switch (r) {
      case TURNON: return turnOn();
      case CONNECT: return go(JOIN);
      case WHO: return go(DEVICES);
      case FAST: return go(SPEED);
      case SOURCE: return go(FROM);
      case NEWPASS: return change({"", net::newPassword()}, "A new password. Join again with it");
      case TURNOFF: if (list().empty()) turnOff(); else go(STOPASK); return;
      case NAME:
        return entry.open("Name of its Wi-Fi", cfg().name, 31, [this](const String& t) {
          String v = ui::ascii(t);
          v.trim();
          if (!v.length()) { ui::toast("A name needs a letter", col::bad); return; }
          if (v == settings.ssid) { ui::toast("That is the other Wi-Fi's name", col::bad, 2400); return; }
          change({v, ""}, "");
        });
      case PASS:
        return entry.open("Password", cfg().pass, 63, [this](const String& t) {
          if (t.length() < 8) { ui::toast("At least 8 characters", col::bad); sfx::err(); return; }
          change({"", t}, "");
        });
    }
  }
  void change(const extender::Setup& s, const char* say) {
    if (!demo) extender::setSetup(s);
    if (*say) ui::toast(say, VIOLET, 2400);
    fill();
  }
  void turnOn() {
    if (demo) return;
    if (!settings.ssid.length()) { ui::toast("First pick the Wi-Fi it gets internet from", col::warn, 2800); return go(FROM); }
    String why;
    if (!extender::open(&why)) { ui::toast(why, col::bad, 2600); sfx::err(); return; }
    sfx::ok();
    restart();
    hubSel = sel = 0;
    go(JOIN);
  }
  void turnOff() {
    if (!demo) extender::close();
    sfx::ok();
    ui::toast("Extender is off", col::dim);
    demo = 0;
    page = HUB;
    hubSel = sel = 0;
    side.scroll = NAN;
    fill();
  }
  void from(const Input& in) {
    if (in.back) { sfx::tick(); return go(HUB); }
    move(in, sel, sources.size() + 1);
    if (!in.click) return;
    sfx::tick();
    if (demo) return;
    if (sel == (int)sources.size()) return openApp("wifi");
    if (sources[sel] == settings.ssid && net::failing()) { ui::toast(net::refused() ? "It refused the user name or password" : "It can't join. Check the password", col::warn, 2600); return openApp("wifi"); }
    if (sources[sel] == settings.ssid) { ui::toast(net::connected() ? "It is on this one already" : extender::on() ? "It is trying this one" : "It will use this one", VIOLET); return go(HUB); }
    net::join(sources[sel], "");
    if (!extender::on()) net::connect();
    ui::toast("Switching to " + ui::ascii(sources[sel]), VIOLET, 2400);
    go(HUB);
  }

  // ------------------------------------------------------------ drawing
  static const char* word(extender::Net n) {
    static const char* const W[] = {"no Wi-Fi picked", "joining", "checking", "log in on a phone", "no internet", "internet on", "changing addresses", "can't join it", "login refused"};
    return W[n];
  }
  static uint16_t tint(extender::Net n) { return n == extender::GOOD ? col::good : n == extender::JOINING || n == extender::CHECKING ? col::dim : col::warn; }

  // The Wi-Fi on top, this device in the middle, everyone else below. Dots run where data runs.
  void tree(G& g, int x, int y, int w, int h, bool live) {
    const auto& l = list();
    const int n = live ? min<int>(l.size(), 6) : 2;
    const int cx = x + w / 2, y1 = y + 11, y2 = y + h / 2 + 1, y3 = y + h - 11;
    const auto st = outside();
    const uint16_t back = col::panel, line = ui::blend(back, col::text, 60);
    const bool good = !live || st == extender::GOOD;
    auto wire = [&](int ax, int ay, int bx, int by, uint32_t load, uint16_t c, float shift) {
      g.drawWideLine(ax, ay, bx, by, 2, line, back);
      if (!good) return;
      const int dots = load > 200000 ? 3 : load > 4000 ? 2 : 1;
      const float speed = load > 200000 ? 900.0f : load > 4000 ? 1500.0f : 2600.0f;
      for (int i = 0; i < dots; i++) {
        const float f = fmodf(millis() / speed + shift + i / (float)dots, 1);
        g.fillSmoothCircle(ax + (bx - ax) * f, ay + (by - ay) * f, 2, c, back);
      }
    };
    wire(cx, y1 + 9, cx, y2 - 9, live ? down() : 100000, SKY, 0);
    for (int i = 0; i < n; i++) {
      const int px = n == 1 ? cx : x + 14 + (w - 28) * i / (n - 1);
      wire(cx, y2 + 9, px, y3 - 9, live ? l[i].down + l[i].up : 50000, VIOLET, i * 0.37f);
      ui::icon(g, live ? looks(l[i].name) : i ? Icon::Laptop : Icon::Phone, px, y3, 18, live ? col::text : ui::blend(col::dim, col::text, 160), back);
    }
    ui::icon(g, Icon::Wifi, cx, y1, 18, live ? tint(st) == col::dim ? SKY : tint(st) : SKY, back);
    g.fillRoundRect(cx - 19, y2 - 9, 38, 18, 4, ui::blend(back, VIOLET, 110));
    g.fillRoundRect(cx - 15, y2 - 6, 20, 12, 2, col::bg);
    g.fillSmoothCircle(cx + 12, y2, 4, VIOLET, ui::blend(back, VIOLET, 110));
    if (live && !n) ui::text(g, "nobody yet", cx, y3 - 6, col::dim, 1, ui::C);
  }
  void drawHub(G& g) {
    const bool on = up();
    ui::header(g, title, VIOLET);
    side.draw(g, sel, 168, on ? 131 : ui::BOTTOM);
    const uint8_t r = rows[sel];
    const int h = on ? 104 : 120;
    const auto s = cfg();
    if (r == TURNON) {
      g.fillRoundRect(184, 28, 132, h, 8, col::panel);
      tree(g, 192, 30, 116, 80, false);
      const float f = (sinf(millis() / 350.0f) + 1) / 2;
      g.fillRoundRect(192, 116, 116, 26, 13, ui::blend(ui::blend(col::panel, VIOLET, 190), VIOLET, 255 * f));
      ui::text(g, "Turn on", 250, 121, col::bg, 2, ui::C);
    } else if (r == CONNECT) ui::qr(g, url(), 197, 26, 106);
    else if (r == WHO) { g.fillRoundRect(184, 28, 132, h, 8, col::panel); tree(g, 190, 30, 120, h - 4, true); }
    else if (r == FAST) {
      g.fillRoundRect(184, 28, 132, h, 8, col::panel);
      const int w = ui::text(g, rate(down()), 194, 33, col::text, 3);
      ui::text(g, "Mbit/s", 198 + w, 45, col::dim);
      graph(g, 190, 66, 120, 60);
    } else {
      String t;
      switch (r) {
        case SOURCE: t = !source().length() ? "Pick the Wi-Fi with the internet" : on && outside() == extender::LOGIN ? "It wants a login page. Fill it in on a phone here" : on && outside() == extender::REFUSED ? "It refused the user name or password" : on ? String("The internet comes from here. Click to use another one") : "The internet comes from here. It sees one device"; break;
        case NAME: t = "What your phone sees: " + s.name; break;
        case PASS: t = s.pass + "\nClick to type\nanother one"; break;
        case NEWPASS: t = "A fresh one. Everyone joins again"; break;
        default: t = list().empty() ? "It is on until you turn it off" : "It asks again first";
      }
      art::poster(g, side.rows[sel].icon, side.rows[sel].color, t, false, on ? 3 : 4, h);
    }
    if (on) {
      g.drawFastHLine(6, 133, 308, col::panel2);
      const int n = list().size();
      ui::icon(g, Icon::Laptop, 14, 143, 14, n ? col::good : col::dim, col::bg);
      ui::text(g, n ? String(n) + (n == 1 ? " device" : " devices") : String("nobody yet"), 27, 135, n ? col::text : col::dim);
      const auto st = outside();
      const int w = ui::text(g, word(st), 314, 135, tint(st), 1, ui::R);
      ui::icon(g, art::GLOBE, 314 - w - 11, 143, 13, tint(st), col::bg);
    }
    static const char* const DO[] = {"Turn on", "Show code", "Open", "Open", "Change", "Type", "Type", "Make", "Turn off"};
    ui::footer(g, "Choose", DO[r], "Home");
  }
  void graph(G& g, int x, int y, int w, int h) {
    float top = 1;
    for (int i = 0; i < flow.n; i++) if (!isnan(flow.at(i))) top = max(top, flow.at(i) * 1.15f);
    ui::ease(peak, top, 300);
    flow.draw(g, x, y, w, h, 0, peak, SKY);
  }
  void drawJoin(G& g) {
    const auto s = cfg();
    ui::header(g, "Connect a device", VIOLET);
    ui::qr(g, url(), 8, 28, 120);
    const auto st = outside();
    const int n = list().size();
    if (st == extender::LOGIN) {
      ui::paragraph(g, n ? "Log in on the phone that is on it. No page there? Open neverssl.com" : "This Wi-Fi wants a login page. Join with your phone and log in there, once for all your devices.", 142, 26, 172, 4, col::warn);
      ui::text(g, ui::fit(g, s.name, 172), 142, 98);
      ui::text(g, ui::fit(g, s.pass, 172), 142, 115, VIOLET);
      return people(g, n);
    }
    ui::text(g, "Scan, or join by hand", 142, 28, col::dim);
    ui::text(g, "WI-FI NAME", 142, 50, col::dim, 0);
    ui::text(g, ui::fit(g, s.name, 172, 2), 142, 60, col::text, 2);
    ui::text(g, "PASSWORD", 142, 83, col::dim, 0);
    ui::text(g, ui::fit(g, s.pass, 172, ui::textW(g, s.pass, 2) <= 172 ? 2 : 1), 142, 93, VIOLET, ui::textW(g, s.pass, 2) <= 172 ? 2 : 1);
    ui::icon(g, art::GLOBE, 149, 124, 14, tint(st), col::bg);
    ui::text(g, st == extender::GOOD ? "Internet on" : word(st), 162, 116, st == extender::GOOD ? col::text : tint(st));
    people(g, n);
  }
  void people(G& g, int n) {
    if (n) { ui::icon(g, Icon::Laptop, 149, 142, 14, col::good, col::bg); ui::text(g, String(n) + (n == 1 ? " device on it" : " devices on it"), 162, 134, col::text); }
    else { ui::spinner(g, 149, 142, 5, VIOLET); ui::text(g, "waiting for a device", 162, 134, col::dim); }
    ui::footer(g, "", "Done", "Back");
  }
  void drawDevices(G& g) {
    const auto& l = list();
    ui::header(g, "Devices", col::good);
    if (l.empty()) { ui::message(g, "Nobody is on it", "Choose Connect a device and scan the code\nwith a phone, or join by hand on a laptop.", VIOLET); return ui::footer(g, "", "Done", "Back"); }
    sel = constrain(sel, 0, (int)l.size() - 1);
    const int first = constrain(sel - 1, 0, max(0, (int)l.size() - 3));
    for (int k = 0; k < 3 && first + k < (int)l.size(); k++) {
      const Device& d = l[first + k];
      const int y = 28 + k * 41;
      const bool on = first + k == sel;
      const uint16_t back = on ? ui::blend(col::panel, VIOLET, 70) : col::panel;
      g.fillRoundRect(6, y, 304, 38, 6, back);
      if (on) g.fillRoundRect(6, y, 4, 38, 2, VIOLET);
      ui::icon(g, looks(d.name), 28, y + 19, 22, on ? VIOLET : col::dim, back);
      ui::text(g, ui::fit(g, d.name, 150), 48, y + 3, col::text);
      ui::text(g, amount(d.total) + " used", 48, y + 19, col::dim);
      ui::text(g, rate(d.down), 254, y + 3, d.down > 6000 ? SKY : col::dim, 1, ui::R);
      ui::text(g, rate(d.up), 254, y + 19, d.up > 6000 ? AMBER : col::dim, 1, ui::R);
      g.fillTriangle(260, y + 9, 268, y + 9, 264, y + 15, d.down > 6000 ? SKY : col::panel2);
      g.fillTriangle(260, y + 31, 268, y + 31, 264, y + 25, d.up > 6000 ? AMBER : col::panel2);
      ui::bars(g, 276, y + 11, d.rssi, d.rssi > -70 ? col::good : col::warn);
    }
    if (l.size() > 3) { const int th = 120 * 3 / l.size(); g.fillRoundRect(314, 28 + (120 - th) * first / (l.size() - 3), 3, th, 1, VIOLET); }
    ui::footer(g, l.size() > 1 ? "Look" : "", "Done", "Back");
  }
  void drawSpeed(G& g) {
    ui::header(g, "Speed", SKY);
    const int w = ui::text(g, rate(down()), 8, 27, col::text, 3);
    ui::text(g, "Mbit/s down", 14 + w, 39, col::dim);
    ui::text(g, rate(upload()) + " up", 312, 29, AMBER, 1, ui::R);
    ui::text(g, amount(total()) + " so far", 312, 43, col::dim, 1, ui::R);
    graph(g, 6, 62, 308, 70);
    ui::text(g, "All devices share about 7 Mbit/s", 160, 134, col::dim, 1, ui::C);
    ui::footer(g, "", "Done", "Back");
  }
  void drawFrom(G& g) {
    ui::header(g, "Internet from", SKY);
    const int n = sources.size() + 1, shown = 4, first = constrain(sel - 1, 0, max(0, n - shown));
    for (int k = 0; k < shown && first + k < n; k++) {
      const int i = first + k, y = 28 + k * 26;
      const bool on = i == sel, last = i == n - 1;
      const uint16_t back = on ? ui::blend(col::panel, SKY, 70) : col::bg;
      if (on) { g.fillRoundRect(6, y, 304, 24, 5, back); g.fillRoundRect(6, y, 4, 24, 2, SKY); }
      ui::icon(g, last ? Icon::Plus : Icon::Wifi, 24, y + 12, 16, on ? SKY : col::dim, back);
      ui::text(g, last ? String("Another Wi-Fi") : ui::fit(g, ui::ascii(sources[i]), 170), 42, y + 4, on ? col::text : ui::blend(col::dim, col::text, 120));
      if (last) continue;
      int dbm = demo ? -48 - i * 16 : 0;
      if (!demo) for (auto& e : net::found()) if (e.ssid == sources[i]) { dbm = e.rssi; break; }
      const bool used = sources[i] == (demo ? String("Hotel Guest") : settings.ssid);
      if (used) ui::text(g, "in use", 268, y + 4, col::good, 1, ui::R);
      else if (!dbm) ui::text(g, net::scanning() || !net::foundAt() || net::foundOn() ? "..." : "not in reach", 304, y + 4, col::dim, 1, ui::R);
      if (dbm) ui::bars(g, 276, y + 4, dbm, on ? SKY : col::dim);
    }
    ui::text(g, sources.empty() ? "Join one here first. It is kept for next time" : "These worked before, no typing needed", 160, 134, col::dim, 1, ui::C);
    ui::footer(g, "Choose", sel == n - 1 ? "Look around" : "Use this", "Back");
  }
  void draw(G& g) override {
    if (entry.active()) return entry.draw(g, VIOLET);
    switch (page) {
      case HUB: if (rows.empty()) fill(); return drawHub(g);
      case JOIN: return drawJoin(g);
      case DEVICES: return drawDevices(g);
      case SPEED: return drawSpeed(g);
      case FROM: return drawFrom(g);
      case STOPASK:
        ui::header(g, title, col::bad);
        ui::message(g, "Turn it off?", String(list().size()) + (list().size() == 1 ? " device loses" : " devices lose") + " the internet then.", col::warn);
        return ui::footer(g, "", "Keep it on", "Back", "Turn off");
    }
  }

  // ------------------------------------------------------------ commands
  const char* help() override { return "status | on | off | name <text> | password <8 or more characters> | new (makes a password) | open <join|devices|speed|from> | preview <1-15>. A Wi-Fi that wants a login page: log in on any device that is on the extender, once for all"; }
  void state() {
    JsonDocument d;
    const auto s = extender::setup();
    d["on"] = extender::on();
    d["name"] = s.name;
    d["password"] = s.pass;
    d["from"] = settings.ssid;
    d["internet"] = extender::on() ? word(extender::net()) : "off";
    if (extender::on() && extender::net() == extender::LOGIN) d["note"] = "This Wi-Fi wants a login page. Join " + s.name + " with your phone and log in there, once for all your devices. If no page opens by itself, open neverssl.com";
    if (extender::on() && extender::net() == extender::REFUSED) d["note"] = "It refused the user name or password. The next try is in ten minutes, or at once after joining it again";
    d["down"] = extender::down();
    d["up"] = extender::up();
    d["total"] = extender::total();
    JsonArray a = d["devices"].to<JsonArray>();
    for (auto& k : extender::devices()) {
      JsonObject o = a.add<JsonObject>();
      o["name"] = k.name; o["rssi"] = k.rssi; o["down"] = k.down; o["up"] = k.up; o["total"] = k.total;
    }
    cmd::reply(d);
  }
  bool command(const String& verb, const String& args) override {
    if (verb == "status") { state(); return true; }
    if (verb == "on") {
      if (!settings.ssid.length()) { cmd::error("no Wi-Fi is saved. Join one first, it is the one that gets passed on"); return true; }
      String why;
      if (!extender::open(&why)) { cmd::error(why); return true; }
      restart();
      if (isOpen(this)) go(HUB);
      state();
      return true;
    }
    if (verb == "off") { extender::close(); if (isOpen(this)) { hubSel = sel = 0; page = HUB; fill(); } state(); return true; }
    if (verb == "name") {
      if (!args.length() || args.length() > 31 || ui::ascii(args) != args || args == settings.ssid) { cmd::error("a name of 1 to 31 plain letters, not the one of the other Wi-Fi"); return true; }
      extender::setSetup({args, ""});
      state();
      return true;
    }
    if (verb == "password" || verb == "new") {
      const String p = verb == "new" ? net::newPassword() : args;
      if (p.length() < 8 || p.length() > 63) { cmd::error("a password has 8 to 63 characters"); return true; }
      extender::setSetup({"", p});
      state();
      return true;
    }
    if (verb == "setup") {  // <name><TAB><password>, both at once: the change throws out whoever asked over this Wi-Fi
      const int t = args.indexOf('\t');
      const String n = args.substring(0, max(t, 0)), p = args.substring(t + 1);
      if (t < 1 || n.length() > 31 || ui::ascii(n) != n || n == settings.ssid) { cmd::error("a name of 1 to 31 plain letters, not the one of the other Wi-Fi"); return true; }
      if (p.length() < 8 || p.length() > 63) { cmd::error("a password has 8 to 63 characters"); return true; }
      cmd::ok();
      delay(80);  // let the answer out first
      extender::setSetup({n, p});
      if (isOpen(this)) fill();
      return true;
    }
    if (verb == "open") {
      const Page p = args == "join" ? JOIN : args == "devices" ? DEVICES : args == "speed" ? SPEED : args == "from" ? FROM : HUB;
      if (!isOpen(this)) { cmd::error("open extend first"); return true; }
      if (p != HUB && p != FROM && !up()) { cmd::error("turn it on first"); return true; }
      demo = 0;
      go(p);
      cmd::ok();
      return true;
    }
    if (verb == "preview") {
      const int n = args.toInt();
      if (n < 1 || n > 15) { cmd::error("preview takes 1 to 15"); return true; }
      if (!isOpen(this)) { cmd::error("open extend first"); return true; }
      pretend(n);
      cmd::ok();
      return true;
    }
    return false;
  }
  // 1-3 off (turn on, no Wi-Fi, name), 4-9 on (code, devices, speed, from, turn off), 10 join, 11 devices, 12 speed, 13 from, 14 turn off?, 15 join and log in
  void pretend(int n) {
    demo = n;
    page = HUB;
    sel = hubSel = 0;
    entry = ui::TextEntry();
    fake = Fake();
    fake.on = n > 3 && n != 13;
    fake.net = n == 2 ? extender::NONE : n == 5 || n == 15 ? extender::LOGIN : extender::GOOD;
    static const struct { const char* name; int rssi; uint32_t down, up; uint64_t total; } WHO_[] = {
        {"Mias-iPhone", -46, 96000, 9000, 48200000}, {"LAPTOP-7Q2", -58, 512000, 41000, 1240000000}, {"iPad", -66, 300, 100, 7300000}, {"Nintendo Switch", -74, 0, 0, 640000}};
    if (fake.on && n != 4 && n != 15) for (auto& w : WHO_) {
      if (fake.list.size() >= (n == 5 ? 1u : n == 6 ? 2u : 4u)) break;
      Device d = {};
      d.name = w.name; d.rssi = w.rssi; d.down = w.down; d.up = w.up; d.total = w.total;
      fake.list.push_back(d);
      fake.down += w.down; fake.up += w.up; fake.total += w.total;
    }
    flow.clear();
    for (int i = 0; i < ui::Trace::N; i++) flow.push(max(0.0f, 2.6f + 2.2f * sinf(i / 9.0f) * sinf(i / 23.0f) + 0.8f * sinf(i / 2.7f) + (i > 90 ? 1.6f : 0)));
    peak = 7;
    fill();
    static const uint8_t ROW[] = {0, 0, 2, 0, 0, 1, 1, 2, 3};
    if (n <= 9) { sel = hubSel = min<int>(ROW[n - 1], rows.size() - 1); side.scroll = NAN; return; }
    static const Page TO[] = {JOIN, DEVICES, SPEED, FROM, STOPASK, JOIN};
    go(TO[n - 10]);
  }
};
}  // namespace
App* extenderApp() { static ExtenderApp a; return &a; }
