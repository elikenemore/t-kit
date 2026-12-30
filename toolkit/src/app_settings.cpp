// Settings: every change shows at once. Screen, lights, sound, sleep, time, about, restart, power off, start afresh.
#include <LittleFS.h>
#include <WiFi.h>
#include <esp_sntp.h>
#include <time.h>
#include <algorithm>
#include "apps.h"
#include "core_internal.h"

namespace {
struct Zone { const char* name; const char* tz; };
const Zone ZONES[] = {{"Hawaii", "HST10"}, {"Alaska", "AKST9AKDT,M3.2.0,M11.1.0"}, {"Pacific", "PST8PDT,M3.2.0,M11.1.0"}, {"Mountain", "MST7MDT,M3.2.0,M11.1.0"}, {"Arizona", "MST7"},
                      {"Central", "CST6CDT,M3.2.0,M11.1.0"}, {"Eastern", "EST5EDT,M3.2.0,M11.1.0"}, {"Atlantic Canada", "AST4ADT,M3.2.0,M11.1.0"}, {"Brazil, Argentina", "<-03>3"}, {"World time, UTC", "UTC0"},
                      {"London", "GMT0BST,M3.5.0/1,M10.5.0"}, {"Central Europe", "CET-1CEST,M3.5.0,M10.5.0/3"}, {"Eastern Europe", "EET-2EEST,M3.5.0/3,M10.5.0/4"}, {"India", "IST-5:30"},
                      {"China, Singapore", "CST-8"}, {"Japan, Korea", "JST-9"}, {"Sydney", "AEST-10AEDT,M10.1.0,M4.1.0/3"}, {"New Zealand", "NZST-12NZDT,M9.5.0,M4.1.0/3"}};
constexpr int ZONE_N = sizeof(ZONES) / sizeof(ZONES[0]);
const uint8_t SLEEPS[] = {1, 2, 5, 10, 30, 0};
constexpr int SLEEP_N = sizeof(SLEEPS);

struct SettingsApp : App {
  SettingsApp() : App("settings", "Settings", "Screen, sound, time, about", Icon::Gear, rgb(148, 163, 184)) {}
  enum Row { G_LOOK, BRIGHT, DIM, FLIP, LEDS, G_SOUND, VOLUME, CLICKS, G_TIME, ZONE, SYNC, SLEEP, G_DEVICE, WIFI, ABOUT, RESTART, OFF, RESET, ROWS };
  enum Page { LIST, EDIT, ABOUT_PAGE, ASK, STORAGE } page = LIST;
  int sel = BRIGHT, ask = RESTART, choice = 0;
  float scroll = 0;
  Settings before, fake;  // fake: for demo pages
  const Settings& S() const { return demo ? fake : settings; }
  bool syncing = false, asked = false, demo = false;
  uint32_t syncAt = 0, shownAt = 0;
  float wave = 0;
  size_t used = 0, total = 0;

  static bool heading(int r) { return r == G_LOOK || r == G_SOUND || r == G_TIME || r == G_DEVICE; }
  static const char* label(int r) {
    static const char* const L[] = {"SCREEN AND LIGHTS", "Screen brightness", "Darker when it is dark", "Turn the screen around", "Ring lights", "SOUND", "Volume", "Clicks when turning", "TIME AND SLEEP", "Time zone", "Set the clock from Wi-Fi", "Go to sleep after", "THIS DEVICE", "Wi-Fi", "About", "Restart", "Power off", "Start afresh"};
    return L[r];
  }
  int zone() const { for (int i = 0; i < ZONE_N; i++) if (S().tz == ZONES[i].tz) return i; return -1; }
  int sleepIndex() const { for (int i = 0; i < SLEEP_N; i++) if (SLEEPS[i] == S().sleepMin) return i; return 2; }
  static String sleepName(int m) { return m ? String(m) + (m == 1 ? " minute" : " minutes") : String("Never"); }

  void enter() override {
    if (!demo) page = LIST;
    if (wantSync) { wantSync = false; sync(); }
    if (!demo && first >= 0) {
      sel = first == STORAGE_ROW ? (int)ABOUT : first;
      if (first != SYNC) open(ABOUT);
      if (first == STORAGE_ROW) readFiles(), page = STORAGE;
    }
    first = -1;
    scroll = max(0, rowY(sel) - 60);
  }
  static constexpr int STORAGE_ROW = ROWS;  // not a row of its own: it is behind About
  int first = -1;
  void startAt(const char* p) override { first = !strcmp(p, "clock") ? SYNC : !strcmp(p, "about") ? ABOUT : !strcmp(p, "storage") ? STORAGE_ROW : -1; }
  void exit() override {
    endDemo();
    if (page == EDIT) undo();
    page = LIST;
    files.clear();
    if (syncing) { syncing = false; net::off(); }
    leds::off();
  }
  bool keepAwake() override { return syncing; }
  bool wantSync = false, answered = false;
  void undo() {  // only what this page changes: the phone or the PC may have saved something else meanwhile
    switch (sel) {
      case BRIGHT: settings.brightness = before.brightness; break;
      case LEDS: settings.ledLevel = before.ledLevel; break;
      case VOLUME: settings.volume = before.volume; break;
      case SLEEP: settings.sleepMin = before.sleepMin; break;
      case ZONE: settings.tz = before.tz; break;
    }
    leds::setLevel(settings.ledLevel); leds::off();
    setenv("TZ", settings.tz.c_str(), 1);
    tzset();
    saveSettings();  // somebody else may have saved the half-turned values meanwhile
    page = LIST;
  }

  void change(int t) {
    switch (sel) {
      case BRIGHT: settings.brightness = constrain(settings.brightness + t, 1, 16); break;
      case LEDS: settings.ledLevel = constrain((settings.ledLevel + 8) / 17 + t, 0, 15) * 17; leds::setLevel(settings.ledLevel); break;
      case VOLUME: settings.volume = constrain(settings.volume + t, 0, 10); sfx::stop(); sfx::tone(660, 70); sfx::tone(880, 110); wave = 1; break;
      case SLEEP: settings.sleepMin = SLEEPS[constrain(sleepIndex() + t, 0, SLEEP_N - 1)]; break;
      case ZONE: settings.tz = ZONES[constrain(zone() < 0 ? 0 : zone() + t, 0, ZONE_N - 1)].tz; setenv("TZ", settings.tz.c_str(), 1); tzset(); break;
    }
    if (sel != VOLUME) sfx::tick();
  }
  void sync() {
    if (!settings.ssid.length()) { ui::toast("Join a network in the Wi-Fi app first", col::warn, 2200); return; }
    if (syncing) return;
    syncing = net::connect();
    asked = answered = false;
    syncAt = millis();
  }
  void syncLoop() {
    if (!syncing) return;
    if (net::connected() && !asked) { sntp_set_sync_status(SNTP_SYNC_STATUS_RESET); net::syncTime(); asked = true; syncAt = millis(); }
    if (asked && sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED) answered = true;
    bool good = answered && millis() - syncAt > 1500;
    if (!good && millis() - syncAt < 20000) return;
    syncing = false;
    net::off();
    good ? sfx::ok() : sfx::err();
    ui::toast(good ? "The clock is set" : asked ? "No answer from the time server" : "Your Wi-Fi is not in reach", good ? col::good : col::bad, 2200);
    JsonDocument d;
    d["event"] = id;
    d["clock"] = good ? "set" : "failed";
    cmd::event(d);
  }

  void loop(const Input& in) override {
    syncLoop();
    if (demo && in.any()) { endDemo(); return; }
    switch (page) {
      case LIST:
        if (in.back) { goHome(); return; }
        for (int k = abs(in.turn), dir = in.turn > 0 ? 1 : -1; k; k--) {
          int n = sel + dir;
          if (n < ROWS && n >= 0 && heading(n)) n += dir;
          if (n < 0 || n >= ROWS) break;
          sel = n;
          sfx::tick();
        }
        if (in.click) open(sel);
        break;
      case EDIT:
        if (in.turn) change(in.turn);
        if (in.click) { saveSettings(); page = LIST; leds::off(); sfx::ok(); }
        else if (in.back) { undo(); sfx::tick(); }
        else if (sel == LEDS) { for (int i = 0; i < LED_COUNT; i++) leds::hsv(i, (millis() / 20 + i * 45) % 360, 200, 255); leds::show(); }
        break;
      case ABOUT_PAGE:
        if (in.back) page = LIST;
        else if (in.click) { readFiles(); page = STORAGE; sfx::tick(); }
        break;
      case STORAGE: {
        const int c = files.handle(in);
        if (in.back) { files.clear(); page = ABOUT_PAGE; }
        else if (c >= 0 && c == leftAt) {
          for (auto& p : left) LittleFS.remove(p);
          readFiles();
          sfx::ok();
          ui::toast("Cleaned up");
        }
        break;
      }
      case ASK: {
        int n = ask == RESET ? 3 : 2;
        if (in.turn) { int was = choice; choice = constrain(choice + in.turn, 0, n - 1); if (was != choice) sfx::tick(); }
        if (in.back || (in.click && !choice)) { page = LIST; sfx::tick(); }
        else if (in.click) sure(choice);
        break;
      }
    }
  }
  void open(int r) {
    sfx::tick();
    switch (r) {
      case FLIP: settings.flip = !settings.flip; saveSettings(); break;
      case DIM:
        settings.dim = !settings.dim;
        saveSettings();
        if (settings.dim) ui::toast(isnan(roomLux()) ? "From 10 PM to 7 AM" : "As the light sensor says", color, 2500);
        break;
      case CLICKS: settings.clicks = !settings.clicks; saveSettings(); break;
      case SYNC: sync(); break;
      case WIFI: openApp("wifi"); break;
      case ABOUT: page = ABOUT_PAGE; used = LittleFS.usedBytes(); total = LittleFS.totalBytes(); break;
      case RESTART: case OFF: case RESET: page = ASK; ask = r; choice = 0; break;
      default: before = settings; wave = 0; page = EDIT;
    }
  }
  void sure(int c) {
    if (ask == RESTART) { closeApps(); ESP.restart(); }
    if (ask == OFF) { if (power.usb) ui::toast("Unplug the USB cable first", col::warn, 2200); else powerOff(); }
    if (ask == RESET) { reset(c == 2); page = LIST; sfx::ok(); ui::toast("Brightness, sound, lights and sleep are reset", col::good, 2200); }
  }
  static void reset(bool wifiToo) {  // saved cards, remotes and apps are files and stay
    Settings s;
    s.tz = settings.tz;
    s.ssid = settings.ssid;
    s.pass = settings.pass;
    s.user = settings.user;
    settings = s;
    saveSettings();
    if (wifiToo) net::forgetAll();
  }

  // ---------------------------------------------------------------- the list
  static int rowY(int r) { int y = 0; for (int i = 0; i < r; i++) y += heading(i) ? 19 : 25; return y; }
  static void pill(TFT_eSprite& g, int x, int y, bool on, uint16_t bg) {
    g.fillSmoothRoundRect(x, y, 32, 16, 8, on ? col::good : col::panel2, bg);
    g.fillSmoothCircle(x + (on ? 24 : 7), y + 7, 5, on ? TFT_WHITE : col::dim, on ? col::good : col::panel2);
  }
  void listDraw(TFT_eSprite& g) {
    const int view = ui::BOTTOM - ui::TOP;
    int want = rowY(sel) - view / 2 + 12, end = rowY(ROWS) - view;
    ui::ease(scroll, constrain(want, 0, end), 70);
    const int rx = SCREEN_W - 18;
    for (int r = 0; r < ROWS; r++) {
      int y = ui::TOP + rowY(r) - lroundf(scroll);
      if (y < ui::TOP - 14 || y > ui::BOTTOM) continue;
      if (heading(r)) { int w = ui::text(g, label(r), 12, y + 7, color, 0); g.drawFastHLine(18 + w, y + 10, rx - 18 - w, col::panel2); continue; }
      bool on = r == sel;
      uint16_t bg = on ? ui::blend(col::panel, color, 60) : col::bg;
      if (on) { g.fillRoundRect(6, y, SCREEN_W - 18, 24, 5, bg); g.fillRoundRect(6, y, 3, 24, 1, color); }
      ui::text(g, label(r), 16, y + 4, r == RESET || r == OFF ? col::bad : on ? col::text : ui::blend(col::dim, col::text, 120));
      String v;
      float part = NAN;
      switch (r) {
        case BRIGHT: part = S().brightness / 16.0f; break;
        case LEDS: part = S().ledLevel / 255.0f; break;
        case VOLUME: part = S().volume / 10.0f; break;
        case DIM: pill(g, rx - 32, y + 4, S().dim, bg); break;
        case FLIP: pill(g, rx - 32, y + 4, S().flip, bg); break;
        case CLICKS: pill(g, rx - 32, y + 4, S().clicks, bg); break;
        case SLEEP: v = sleepName(S().sleepMin); break;
        case ZONE: v = zone() < 0 ? "other" : ZONES[zone()].name; break;
        case SYNC: if (syncing) ui::spinner(g, rx - 8, y + 12, 7, color); else v = net::timeValid() ? clock() : String("not set"); break;
        case WIFI: v = S().ssid.length() ? ui::ascii(S().ssid) : String("none saved"); break;
        case ABOUT: v = FW_VERSION; break;
      }
      if (!isnan(part)) {
        if (part <= 0) v = "off";
        else for (int k = 0; k < 10; k++) g.fillRoundRect(rx - 80 + k * 8, y + 8, 6, 8, 1, k < lroundf(part * 10) || !k ? (on ? col::text : color) : on ? ui::blend(bg, col::text, 40) : col::panel2);
      }
      if (v.length()) ui::text(g, ui::fit(g, v, 130), rx, y + 4, on ? col::text : col::dim, 1, ui::R);
    }
    int bh = view * view / rowY(ROWS);
    g.fillRoundRect(SCREEN_W - 5, ui::TOP, 3, view, 1, col::panel);
    g.fillRoundRect(SCREEN_W - 5, ui::TOP + (view - bh) * scroll / end, 3, bh, 1, color);
    // rows that slide under the header and footer are covered again
    ui::header(g, title, color);
    g.fillRect(0, ui::BOTTOM + 1, SCREEN_W, SCREEN_H - ui::BOTTOM - 1, col::bg);
    ui::footer(g, "Choose", sel == FLIP || sel == CLICKS || sel == DIM ? "On or off" : sel == SYNC ? "Do it" : sel == WIFI || sel == ABOUT ? "Open" : sel >= RESTART ? "Open" : "Change");
  }
  static String clock() { time_t t = time(nullptr); struct tm m; localtime_r(&t, &m); return ui::clockText(m.tm_hour, m.tm_min); }

  // ---------------------------------------------------------------- one setting, large
  void steps(TFT_eSprite& g, int n, int on, uint16_t c) {  // the bar at the bottom of a page
    const int x = 24, w = SCREEN_W - 48, y = 124;
    for (int k = 0; k < n; k++) { int a = x + w * k / n, b = x + w * (k + 1) / n - 3; g.fillRoundRect(a, y, b - a, 12, 3, k < on ? c : col::panel2); }
  }
  void big(TFT_eSprite& g, const String& s, const String& unit, const String& under) {
    int w = ui::text(g, s, 176, 40, col::text, 4);
    ui::text(g, unit, 182 + w, 66, col::dim, 2);
    ui::text(g, under, 176, 96, col::dim);
  }
  void editDraw(TFT_eSprite& g) {
    ui::header(g, label(sel), color);
    if (sel == BRIGHT) {
      float v = S().brightness / 16.0f;
      uint16_t c = ui::blend(rgb(120, 90, 20), rgb(255, 214, 80), v * 255);
      int r = 14 + 8 * v;
      g.fillSmoothCircle(92, 72, r, c, col::bg);
      for (int k = 0; k < 12; k++) { float a = k * PI / 6 + millis() % 3600000 / 5000.0f, l = r + 9 + 12 * v; g.drawWideLine(92 + sinf(a) * (r + 6), 72 - cosf(a) * (r + 6), 92 + sinf(a) * l, 72 - cosf(a) * l, 3, c); }
      big(g, String((int)lroundf(v * 100)), "%", "Less saves battery");
      steps(g, 16, S().brightness, rgb(255, 214, 80));
    } else if (sel == LEDS) {
      float v = S().ledLevel / 255.0f;
      for (int i = 0; i < LED_COUNT; i++) {  // the same colours as on the real ring
        int hue = (millis() / 20 + i * 45) % 360;
        float a = i * TWO_PI / LED_COUNT, h = hue / 60.0f, x = 1 - fabsf(fmodf(h, 2) - 1);
        float R = h < 1 || h >= 5 ? 1 : h < 2 || h >= 4 ? x : 0, G = h < 1 || (h >= 3 && h < 4) ? x : h < 3 ? 1 : 0, B = h < 2 ? 0 : h < 3 || h >= 5 ? x : 1;
        uint16_t c = ui::blend(col::panel2, rgb(R * 255, G * 255, B * 255), v ? 70 + 185 * v : 0);
        g.fillSmoothCircle(92 + sinf(a) * 34, 72 - cosf(a) * 34, 8, c, col::bg);
      }
      if (S().ledLevel) big(g, String((int)lroundf(v * 100)), "%", "Look at the ring");
      else { ui::text(g, "Off", 176, 50, col::text, 3); ui::text(g, "The ring stays dark", 176, 96, col::dim); }
      steps(g, 15, S().ledLevel / 17, color);
    } else if (sel == VOLUME) {
      uint16_t c = S().volume ? rgb(251, 146, 60) : col::dim;
      ui::ease(wave, 0, 500);
      g.fillRect(56, 62, 14, 21, c);
      g.fillTriangle(66, 72, 86, 50, 86, 95, c);
      for (int k = 0; k < 3; k++) if (S().volume > k * 3) g.drawArc(80, 72, 24 + k * 12, 20 + k * 12, 232, 308, ui::blend(ui::blend(col::bg, c, 170), TFT_WHITE, wave * 200), col::bg);
      if (!S().volume) { g.drawWideLine(98, 62, 118, 82, 4, col::bad); g.drawWideLine(118, 62, 98, 82, 4, col::bad); }
      if (S().volume) big(g, String(S().volume), "of 10", "Alarms use this too");
      else { ui::text(g, "Silent", 176, 50, col::text, 3); ui::text(g, "Alarms only blink", 176, 96, col::warn); }
      steps(g, 10, S().volume, rgb(251, 146, 60));
    } else if (sel == SLEEP) {
      ui::text(g, sleepName(S().sleepMin), SCREEN_W / 2, 36, col::text, 3, ui::C);
      for (int k = 0; k < SLEEP_N; k++) {
        int x = 20 + k * 47, on = k == sleepIndex();
        g.fillRoundRect(x, 70, 43, 24, 6, on ? color : col::panel);
        ui::text(g, SLEEPS[k] ? String(SLEEPS[k]) : String("never"), x + 21, 74, on ? col::bg : col::dim, 1, ui::C);
      }
      ui::text(g, S().sleepMin ? "of nobody touching it. The side button wakes it." : "Remember to put it to sleep yourself.", SCREEN_W / 2, 104, col::dim, 1, ui::C);
      ui::text(g, S().sleepMin ? "On USB only the screen goes dark." : "The screen stays on, also on USB.", SCREEN_W / 2, 122, col::dim, 1, ui::C);
    } else if (sel == ZONE) {
      int z = zone();
      for (int k = -2; k <= 2; k++) {
        int i = z + k, y = 76 + k * 22 + (k > 0 ? 6 : k < 0 ? -2 : 0);
        if (z < 0 ? k != 0 : i < 0 || i >= ZONE_N) continue;
        if (!k) { g.fillRoundRect(8, y - 3, SCREEN_W - 16, 30, 6, ui::blend(col::panel, color, 70)); ui::text(g, z < 0 ? "Set by the PC" : ZONES[i].name, 20, y + 3, col::text, 2); if (net::timeValid()) ui::text(g, clock(), SCREEN_W - 20, y + 3, col::good, 2, ui::R); }
        else ui::text(g, ZONES[i].name, 20, y + 2, abs(k) == 1 ? col::dim : ui::blend(col::bg, col::dim, 130));
      }
    }
    ui::footer(g, "Change", "Keep", "Undo");
  }

  void aboutDraw(TFT_eSprite& g) {
    ui::header(g, "About", color);
    ui::icon(g, Icon::Knob, 34, 50, 40, rgb(56, 189, 248), col::bg);
    ui::text(g, String(FW_NAME) + " " + FW_VERSION, 66, 32, col::text, 3);
    ui::text(g, "for the T-Embed CC1101", 66, 56, col::dim, 1);
    auto meter = [&](int y, const char* name, float part, const String& s) {
      ui::text(g, name, 12, y, col::dim);
      ui::bar(g, 82, y + 4, 100, 9, part, part > 0.9f ? col::warn : color);
      ui::text(g, s, SCREEN_W - 12, y, col::text, 1, ui::R);
    };
    if (demo) { used = 412 * 1024; total = 3520 * 1024; }
    uint32_t heap = ESP.getHeapSize(), left = ESP.getFreeHeap();
    meter(78, "Storage", total ? (float)used / total : 0, String(used / 1024) + " of " + String(total / 1024) + " KB");
    meter(96, "Memory", heap ? 1 - (float)left / heap : 0, String(left / 1024) + " KB free");
    uint32_t m = demo ? 197 : millis() / 60000;
    ui::text(g, "On for", 12, 114, col::dim);
    ui::text(g, m < 60 ? String(m) + " min" : m < 1440 ? String(m / 60) + " h " + String(m % 60) + " min" : String(m / 1440) + " d " + String(m / 60 % 24) + " h", 82, 114);
    ui::text(g, "Made " __DATE__, SCREEN_W - 12, 114, col::dim, 1, ui::R);
    ui::text(g, "Address", 12, 132, col::dim);
    ui::text(g, demo ? String("192.168.1.42") : net::connected() ? WiFi.localIP().toString() : String("not on Wi-Fi right now"), 82, 132);
    ui::footer(g, "", "Storage", "Back");
  }
  // ---------------------------------------------------------------- what is in the storage
  ui::List files;
  std::vector<String> left;  // half files from when the power went while something was saved
  int leftAt = -1;
  struct Part { String name; uint32_t size; };
  static String sizeName(uint32_t n) { return n < 1024 ? String(n) + " bytes" : n < 100 * 1024 ? String(n / 1024.0f, 1) + " KB" : String(n / 1024) + " KB"; }
  static String fileName(const String& path) {
    static const char* const KNOWN[][2] = {{"/room.bin", "Room, seven days of values"}, {"/year.bin", "Room, every day of a year"}, {"/battery.bin", "Battery, days and charges"}, {"/light.json", "Lights"}, {"/stations.json", "Radio stations"}, {"/guests.json", "Guest Wi-Fi"}, {"/quiz.json", "Quiz questions"}, {"/nfcme.json", "NFC, about you"}, {"/far.json", "Wi-Fi, places"}};
    for (auto& k : KNOWN) if (path == k[0]) return k[1];
    const int slash = path.lastIndexOf('/'), dot = path.lastIndexOf('.');
    const App* a = findApp(path.substring(slash + 1, dot > slash ? dot : path.length()));
    if (path.startsWith("/apps/")) return (a ? String(a->title) : path.substring(6, dot > 6 ? dot : path.length())) + ", your app";
    return a ? String(a->title) : path.substring(1);
  }
  void lookIn(const char* dir, std::vector<Part>& all) {
    File root = LittleFS.open(dir);
    if (!root) return;
    for (File f = root.openNextFile(); f; f = root.openNextFile()) {
      const String path = f.path();
      if (f.isDirectory()) { if (!strcmp(dir, "/")) lookIn(path.c_str(), all); continue; }
      if (path.endsWith(".tmp") || path.endsWith(".new")) left.push_back(path);
      else all.push_back({fileName(path), (uint32_t)f.size()});
    }
  }
  std::vector<Part> parts() {
    std::vector<Part> all;
    left.clear();
    if (demo) all = {{"Room, seven days of values", 16824}, {"Radio stations", 4211}, {"Snake, your app", 3105}, {"Clock", 402}, {"Battery", 380}, {"Lights", 96}};
    else lookIn("/", all);
    std::sort(all.begin(), all.end(), [](const Part& a, const Part& b) { return a.size > b.size; });
    return all;
  }
  void readFiles() {
    used = LittleFS.usedBytes();
    total = LittleFS.totalBytes();
    files.clear();
    leftAt = -1;
    const auto all = parts();
    if (!left.empty()) { leftAt = 0; files.add("Clean up what a power cut left", String(left.size()), col::warn); }
    for (auto& p : all) files.add(ui::ascii(p.name), sizeName(p.size));
  }
  void storageDraw(TFT_eSprite& g) {
    ui::header(g, "Storage", color);
    const float part = total ? (float)used / total : 0;
    ui::bar(g, 12, 31, 130, 9, part, part > 0.9f ? col::warn : color);
    ui::text(g, String((total - used) / 1024) + " KB free", SCREEN_W - 12, 27, part > 0.9f ? col::warn : col::text, 1, ui::R);
    if (files.items.empty()) ui::text(g, "Nothing is saved yet", SCREEN_W / 2, 86, col::dim, 1, ui::C);
    files.draw(g, color, 48, 102);
    ui::footer(g, "Look", files.sel == leftAt && leftAt >= 0 ? "Clean up" : "", "Back");
  }
  void askDraw(TFT_eSprite& g) {
    static const char* const Q[] = {"Restart now?", "Turn it off completely?", "Start afresh?"};
    static const char* const E[] = {"It takes about three seconds.", "Only plugging in USB starts it again.", "Brightness, sound, lights and sleep go back. Your cards, remotes and apps stay."};
    static const char* const YES[] = {"Yes, restart", "Yes, turn it off", "Yes, but keep my Wi-Fi", "Yes, and forget my Wi-Fi"};
    int k = ask - RESTART, n = ask == RESET ? 3 : 2;
    ui::header(g, label(ask), k ? col::bad : color);
    ui::text(g, Q[k], 14, 29, col::text, 2);
    ui::paragraph(g, k == 1 && power.usb && !demo ? "Not possible while USB is plugged in." : E[k], 14, 48, 294, 2, col::dim);
    for (int i = 0; i < n; i++) {
      int y = (n == 3 ? 84 : 90) + i * 22;
      bool on = i == choice;
      if (on) g.fillRoundRect(8, y, SCREEN_W - 16, 21, 5, ui::blend(col::panel, i ? col::bad : col::good, 90));
      ui::text(g, i ? YES[k + i - 1] : "No, go back", SCREEN_W / 2, y + 2, on ? col::text : col::dim, 1, ui::C);
    }
    ui::footer(g, "Choose", choice ? "Do it" : "Go back");
  }
  void draw(TFT_eSprite& g) override {
    if (page == LIST) listDraw(g);
    if (page == EDIT) editDraw(g);
    if (page == ABOUT_PAGE) aboutDraw(g);
    if (page == ASK) askDraw(g);
    if (page == STORAGE) storageDraw(g);
  }

  // ---------------------------------------------------------------- commands
  const char* help() override {
    return "show | set <brightness 1-16|lights 0-100|volume 0-10|sleep 0,1,2,5,10,30|flip on,off|clicks on,off|dim on,off|zone name> | zones | clock (set it from Wi-Fi) | about | storage | restart yes | off yes | reset yes [forget] | wifi <command for the Wi-Fi app>";
  }
  void showJson(JsonDocument& d) {
    d["brightness"] = settings.brightness;
    d["lights"] = lroundf(settings.ledLevel / 2.55f);
    d["volume"] = settings.volume;
    d["sleep"] = settings.sleepMin;
    d["flip"] = settings.flip;
    d["clicks"] = settings.clicks;
    d["dim"] = settings.dim;
    d["zone"] = zone() < 0 ? settings.tz.c_str() : ZONES[zone()].name;
    d["wifi"] = ui::ascii(settings.ssid);
  }
  bool setting(const String& name, const String& v) {  // false = bad value
    char* rest;
    long n = strtol(v.c_str(), &rest, 10);
    bool number = v.length() && !*rest, on = v == "on", yes = on || v == "off";
    auto in = [&](long lo, long hi) { return number && n >= lo && n <= hi; };
    if (name == "brightness" && in(1, 16)) settings.brightness = n;
    else if (name == "lights" && in(0, 100)) settings.ledLevel = lroundf(n * 2.55f);
    else if (name == "volume" && in(0, 10)) settings.volume = n;
    else if (name == "sleep" && in(0, 240)) settings.sleepMin = n;
    else if (name == "flip" && yes) settings.flip = on;
    else if (name == "clicks" && yes) settings.clicks = on;
    else if (name == "dim" && yes) settings.dim = on;
    else if (name == "zone") {
      int z = 0;
      while (z < ZONE_N && !v.equalsIgnoreCase(ZONES[z].name)) z++;
      if (z == ZONE_N) return false;
      settings.tz = ZONES[z].tz;
    } else return false;
    return true;
  }
  bool command(const String& verb, const String& args) override {
    // "wifi <verb>" is taken by a command of the core with the same name, so the Wi-Fi app is reached through here too.
    if (verb == "wifi") { int s = args.indexOf(' '); return wifiApp()->command(s < 0 ? args : args.substring(0, s), s < 0 ? String() : args.substring(s + 1)); }
    if (verb == "demo") return demoPage(args.toInt());
    if (demo) endDemo();
    JsonDocument d;
    if (verb == "show") showJson(d);
    else if (verb == "set") {
      int s = args.indexOf(' ');
      if (page == EDIT) undo();
      if (s < 0 || !setting(args.substring(0, s), args.substring(s + 1))) { cmd::error("set <brightness 1-16 | lights 0-100 | volume 0-10 | sleep minutes, 0 = never | flip on/off | clicks on/off | dim on/off | zone name from zones>"); return true; }
      saveSettings();
      d["ok"] = true;
      showJson(d);
    } else if (verb == "zones") for (auto& z : ZONES) d["zones"].add(z.name);
    else if (verb == "clock") {
      if (!settings.ssid.length()) { cmd::error("no Wi-Fi is saved, join one first"); return true; }
      if (page == EDIT) undo();
      page = LIST;
      sel = SYNC;
      if (isOpen(this)) sync();
      else { wantSync = true; openApp(id); }  // the app that is open now switches Wi-Fi off when it closes
      d["ok"] = true;
    } else if (verb == "about") {
      d["version"] = FW_VERSION;
      d["built"] = __DATE__;
      d["storageUsedKB"] = LittleFS.usedBytes() / 1024;
      d["storageKB"] = LittleFS.totalBytes() / 1024;
      d["memoryFreeKB"] = ESP.getFreeHeap() / 1024;
      d["bigMemoryFreeKB"] = ESP.getFreePsram() / 1024;
      d["onForSeconds"] = millis() / 1000;
      if (net::connected()) d["address"] = WiFi.localIP().toString();
    } else if (verb == "storage") {
      d["usedKB"] = LittleFS.usedBytes() / 1024;
      d["totalKB"] = LittleFS.totalBytes() / 1024;
      JsonObject o = d["files"].to<JsonObject>();
      for (auto& p : parts()) o[p.name] = p.size;
      if (!left.empty()) d["leftovers"] = left.size();
    } else if (verb == "restart" || verb == "off" || verb == "reset") {
      if (!args.startsWith("yes")) { cmd::error(verb + " yes, to be sure"); return true; }
      if (verb == "off" && power.usb) { cmd::error("USB is plugged in, it cannot turn off. Try: sleep"); return true; }
      if (verb == "reset") { if (page == EDIT) page = LIST; reset(args == "yes forget"); }
      cmd::ok();
      if (verb == "restart") { closeApps(); delay(100); ESP.restart(); }  // the answer must get out first
      if (verb == "off") powerOff();
      return true;
    } else return false;
    cmd::reply(d);
    return true;
  }
  bool demoPage(int n) {
    static const uint8_t WHAT[] = {BRIGHT, LEDS, VOLUME, SLEEP, ZONE, ABOUT, RESTART, OFF, RESET, BRIGHT, CLICKS, OFF, ABOUT};
    if (n < 1 || n > 13) { cmd::error("demo 1 to 13"); return true; }
    endDemo();  // first, or it would undo to settings that were never kept
    if (page == EDIT) undo();
    demo = true;
    fake = Settings();
    fake.ledLevel = 170;
    fake.volume = 6;
    fake.ssid = "Home";
    sel = WHAT[n - 1];
    page = n <= 5 ? EDIT : n == 6 ? ABOUT_PAGE : n <= 9 ? ASK : n == 13 ? STORAGE : LIST;
    if (n == 13) { readFiles(); used = 412 * 1024; total = 3520 * 1024; }
    ask = sel;
    choice = n == 9 ? 1 : 0;
    scroll = max(0, rowY(sel) - 60);
    if (!isOpen(this)) openApp(id);
    noteActivity();
    JsonDocument d;
    d["ok"] = true;
    d["pages"] = 13;
    cmd::reply(d);
    return true;
  }
  void endDemo() {
    if (!demo) return;
    demo = false;
    page = LIST;
    leds::off();
    sel = BRIGHT;
  }
};
}  // namespace
App* settingsApp() { static SettingsApp a; return &a; }
