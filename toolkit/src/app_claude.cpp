// Claude: ask for things in plain words, by voice, with the knob or from the phone page.
// The thinking happens somewhere else: in the phone page (web/claude.js) or in Claude on your computer (pc/tkit.py).
// They say every few seconds that they are there, take the questions and bring the answers back. The computer goes first.
#include <driver/i2s.h>
#include "apps.h"

namespace {
constexpr int RATE = 16000, TALK_SECS = 20;
constexpr size_t KEEP = 12;  // messages

struct Idea { const char *label, *prompt; };
const Idea IDEAS[] = {
    {"What is around me?", "Look at what this device picks up around me right now (Bluetooth, Wi-Fi, sub-GHz) and tell me in short what is there."},
    {"Make a focus timer", "Make an app: a focus timer. 25 minutes of work, 5 minutes of break, a big ring that empties, matching lights and a soft sound at the end. The knob changes the length."},
    {"Make a small game", "Make a new small game for the knob that is fun for a minute at a time, with a high score. Surprise me."},
    {"Make a weather app", "Make an app that shows the weather where I am, now and for the next hours, with a drawn picture for the sky. Use open-meteo.com and find the place from the internet address."},
    {"Make a yes-or-no ball", "Make an app: a yes-or-no ball. Pressing the knob shakes it with a nice animation, lights and sound, then it shows an answer."},
    {"Improve my last app", "Look at the app you made last, find what could look or work better, and improve it."},
};

struct Msg { bool mine; String text, app; };
struct Line { String s; uint8_t kind; };  // 0 = mine, 1 = Claude's, 2 = a gap

struct Catch : cmd::Client {  // takes the answer of a command that was allowed
  String answer;
  void line(const String& s) override { if (s[0] == '>') answer = s.substring(1); }
  void data(const String&, const uint8_t*, size_t) override {}
};

struct ClaudeApp : App {
  ClaudeApp() : App("claude", "Claude", "Ask for apps and changes, in plain words", Icon::Spark, rgb(217, 119, 87)) {}
  enum Page { CHAT, MENU, TALK, CONFIRM, SCAN } page = CHAT;
  std::vector<Msg> log;
  std::vector<Line> lines;
  bool dirty = true;
  float scroll = 0;
  int goal = 0;             // where the scroll is heading, in pixels
  ui::List menu;
  ui::TextEntry entry;

  int no = 0;               // counts the questions
  bool working = false;
  String doing;
  uint32_t askedAt = 0, newsAt = 0, pcAt = 0, phoneAt = 0;
  bool pcSeen = false, byPhone = false;
  String phone;             // which phone page may answer: a short word it made up
  const char* told = "";    // who the pages think is answering
  String parked;            // asked while nobody was there: goes out as soon as Claude is connected, if this screen is still open
  bool keepParked = false;  // on the way to the Phone app and back

  int16_t* voice = nullptr;
  int voiceN = 0;
  bool micOn = false;
  uint32_t micAt = 0;
  float dcX = 0, dcY = 0, level = 0;

  int confirmNo = 0;
  bool confirming = false;
  String confirmText, confirmCmd;
  uint32_t confirmAt = 0;

  bool pc() const { return pcSeen && millis() - pcAt < 15000; }
  bool relay() const { return pc() || (phone.length() && millis() - phoneAt < 15000); }
  const char* by() const { return pc() ? "pc" : relay() ? "phone" : ""; }

  // ---- talking to the computer and the phone page
  JsonDocument news(const char* what, int id) {
    JsonDocument d;
    d["event"] = "claude";
    d["what"] = what;
    d["id"] = id;
    return d;
  }
  void add(bool mine, const String& text, const String& app = "") {
    if (log.size() >= KEEP) log.erase(log.begin());
    log.push_back({mine, text, app});
    dirty = true;
  }
  void tellBy() {
    if (!strcmp(told, by())) return;
    told = by();
    JsonDocument d = news("relay", no);
    d["on"] = relay();
    d["by"] = told;
    cmd::event(d);
  }
  bool ready(String& why) {
    if (!relay()) why = "Claude is not connected. Open Claude on the T-Embed and scan the code there.";
    else if (working) why = "Still busy with the last one";
    return !why.length();
  }
  void begin(const char* first) {
    working = true;
    byPhone = !pc();
    doing = first;
    askedAt = newsAt = millis();
  }
  bool ask(const String& text, String& why) {
    if (!text.length()) why = "ask <text>";
    if (why.length() || !ready(why)) return false;
    no++;
    send(text);
    return true;
  }
  void send(const String& text) {
    add(true, text);
    begin("Thinking");
    JsonDocument d = news("ask", no);
    d["text"] = text;
    cmd::event(d);
  }
  void finish(const char* what, const String& text, const String& app = "") {
    working = false;
    doing = "";
    add(false, text, app);
    JsonDocument d = news(what, no);
    d["text"] = text;
    if (app.length()) d["app"] = app;
    cmd::event(d);
    bool good = !strcmp(what, "answer");
    if (!isOpen(this)) ui::toast(good ? "Claude answered" : "Claude could not do it", good ? color : col::bad, 3000);
    good ? sfx::ok() : sfx::err();
    noteActivity();
  }
  void stop() {
    if (!working) return;
    cmd::event(news("stop", no));
    finish("failed", "Stopped.");
  }
  void clear() {
    if (working) stop();
    log.clear();
    dirty = true;
    cmd::event(news("clear", no));
  }

  // ---- asking for permission: what goes out over the air needs a person
  void decide(bool yes) {
    if (!confirming) return;
    confirming = false;
    if (page == CONFIRM) page = CHAT;
    JsonDocument d = news("confirmed", confirmNo);
    d["ok"] = yes;
    if (yes) {
      Catch c;
      cmd::run(c, confirmCmd);
      JsonDocument r;
      deserializeJson(r, c.answer);
      d["reply"] = r;
      ui::toast(r["error"].is<const char*>() ? "That did not work" : "Done", r["error"].is<const char*>() ? col::bad : col::good);
    }
    cmd::event(d);
  }

  // ---- microphone
  bool mic(bool on) {
    if (on == micOn) return true;
    if (!on) { i2s_driver_uninstall(I2S_NUM_0); micOn = false; return true; }
    i2s_config_t c = {};
    c.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX | I2S_MODE_PDM);
    c.sample_rate = RATE;
    c.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
    c.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
    c.communication_format = I2S_COMM_FORMAT_STAND_PCM_SHORT;
    c.dma_buf_count = 6;
    c.dma_buf_len = 512;
    if (i2s_driver_install(I2S_NUM_0, &c, 0, nullptr) != ESP_OK) return false;
    i2s_pin_config_t p = {};
    p.mck_io_num = p.bck_io_num = p.data_out_num = I2S_PIN_NO_CHANGE;
    p.ws_io_num = PIN_MIC_CLK;
    p.data_in_num = PIN_MIC_DATA;
    if (i2s_set_pin(I2S_NUM_0, &p) != ESP_OK) { i2s_driver_uninstall(I2S_NUM_0); return false; }
    micOn = true;
    micAt = millis();
    dcX = dcY = level = 0;
    return true;
  }
  void scan(const String& ask = "") {  // nobody answers: the code to connect a phone, right here
    parked = ask;
    page = SCAN;
    sfx::tick();
  }
  void talk() {
    String why;
    if (!relay()) { scan(); return; }
    if (!ready(why)) { ui::toast("Still busy", col::warn, 2500); return; }
    if (!pc()) { ui::toast("Talk into the phone, its keyboard has a mic", col::warn, 3000); return; }  // a browser cannot turn speech into text
    if (!voice) voice = (int16_t*)ps_malloc(RATE * TALK_SECS * 2);
    sfx::stop();
    if (!voice || !mic(true)) { ui::toast("The microphone did not start", col::bad); return; }
    voiceN = 0;
    page = TALK;
  }
  void listen() {
    static int16_t b[256];
    size_t got = 0;
    float peak = 0;
    for (int k = 0; k < 8 && i2s_read(I2S_NUM_0, b, sizeof b, &got, 0) == ESP_OK && got; k++) {
      for (size_t i = 0; i < got / 2; i++) {
        dcY = b[i] - dcX + 0.995f * dcY;  // takes the constant offset out
        dcX = b[i];
        float s = constrain(dcY * 4, -32000.0f, 32000.0f);
        peak = max(peak, fabsf(s));
        if (millis() - micAt > 200 && voiceN < RATE * TALK_SECS) voice[voiceN++] = s;
      }
    }
    if (peak > 0) level = max(level * 0.8f, constrain((20 * log10f(peak / 32000 + 1e-5f) + 50) / 45, 0.0f, 1.0f));
  }
  void endTalk(bool use) {
    mic(false);
    page = CHAT;
    if (!use || voiceN < RATE / 2) { if (use) ui::toast("That was too short", col::warn); return; }
    no++;
    begin("Listening to you");
    JsonDocument d = news("voice", no);
    d["ms"] = voiceN / (RATE / 1000);
    cmd::event(d);
  }

  // ---- screens
  void enter() override {
    page = confirming ? CONFIRM : parked.length() ? SCAN : CHAT;
    dirty = true;
    goal = 1 << 20;  // the end
    scroll = goal;
  }
  void exit() override {
    mic(false);
    if (!keepParked) parked = "";
    keepParked = false;
    free(voice);
    voice = nullptr;
    leds::off();
  }
  bool keepAwake() override { return working || page == TALK || confirming; }
  bool busy() override { return working; }

  void background() override {
    tellBy();
    if (working && !relay() && millis() - newsAt > 20000) finish("failed", byPhone ? "The phone went away. Keep its page open and ask again." : "The computer went away. Is T-Kit still open there?");
    else if (working && millis() - newsAt > 300000) finish("failed", "No answer came back.");
    if (confirming && millis() - confirmAt > 60000) decide(false);
  }

  bool canTalk = false;
  void openMenu() {
    menu.clear();
    canTalk = pc();
    if (canTalk) { menu.add("Say it"); menu.setIcon(Icon::Sound); }
    menu.add("Type it"); menu.setIcon(Icon::Keyboard);
    for (auto& i : IDEAS) { menu.add(i.label); menu.setIcon(Icon::Spark); }
    menu.add("New conversation"); menu.setIcon(Icon::Plus);
    page = MENU;
    sfx::tick();
  }
  void picked(int i) {
    const int n = sizeof IDEAS / sizeof *IDEAS;
    page = CHAT;
    if (!canTalk) i++;
    if (i == 0) { talk(); return; }
    if (i == 1) { entry.open("Ask Claude", "", 200, [this](const String& s) { say(s); }); return; }
    if (i - 2 < n) { say(IDEAS[i - 2].prompt); return; }
    clear();
  }
  void say(const String& s) {
    String why;
    if (!s.length()) return;
    if (!relay()) { scan(s); return; }
    if (!ask(s, why)) { ui::toast("Still busy", col::warn, 2500); return; }
    goal = 1 << 20;
  }
  const String& lastApp() {
    static const String none;
    return !working && log.size() && !log.back().mine && findable(log.back().app) ? log.back().app : none;
  }
  static bool findable(const String& id) {
    for (App* a : scripts::all()) if (id == a->id) return true;
    return false;
  }

  void loop(const Input& in) override {
    if (entry.active()) { entry.handle(in); return; }
    if (confirming && page != CONFIRM) { mic(false); page = CONFIRM; }
    switch (page) {
      case CONFIRM:
        if (in.click) decide(true);
        else if (in.back) decide(false);
        return;
      case TALK:
        listen();
        for (int i = 0; i < LED_COUNT; i++) { float v = constrain(level * LED_COUNT - i, 0.0f, 1.0f); leds::set(i, 217 * v, 119 * v, 60 * v); }
        leds::show();
        if (in.click || voiceN >= RATE * TALK_SECS) endTalk(true);
        else if (in.back) endTalk(false);
        if (page != TALK) leds::off();
        return;
      case MENU: {
        if (in.back) { page = CHAT; return; }
        int c = menu.handle(in);
        if (c >= 0) picked(c);
        return;
      }
      case SCAN:
        if (relay()) {
          page = CHAT;
          sfx::ok();
          if (parked.length()) { String s = parked; parked = ""; say(s); }
          else ui::toast("Claude is connected", col::good);
        } else if (in.back) { page = CHAT; parked = ""; }
        else if (in.click) { keepParked = true; openApp("link"); }
        return;
      case CHAT: break;
    }
    if (in.back) { goHome(); return; }
    if (in.turn) goal += in.turn * 24;
    if (working) {
      if (in.hold) stop();
      float at = millis() / 110.0f;
      for (int i = 0; i < LED_COUNT; i++) {  // a light running around
        float d = fmodf(at - i + LED_COUNT * 1000, LED_COUNT), v = d < 4 ? 1 - d / 4 : 0;
        leds::set(i, 217 * v, 119 * v, 60 * v);
      }
      leds::show();
      wasWorking = true;
      return;
    }
    if (wasWorking) { wasWorking = false; leds::off(); }
    if (in.hold) { talk(); return; }
    if (in.click) {
      const String& a = lastApp();
      if (a.length()) openApp(a.c_str());
      else openMenu();
    }
  }
  bool wasWorking = false;

  void layout(TFT_eSprite& g) {  // breaks everything into lines, once per change
    dirty = false;
    lines.clear();
    for (auto& m : log) {
      if (lines.size()) lines.push_back({"", 2});
      String t = ui::ascii(m.text);
      const int w = m.mine ? 284 : 298;
      for (int from = 0; from <= (int)t.length();) {
        int nl = t.indexOf('\n', from);
        String para = t.substring(from, nl < 0 ? t.length() : nl);
        from = nl < 0 ? t.length() + 1 : nl + 1;
        String cur;
        for (int i = 0; i < (int)para.length();) {
          int sp = para.indexOf(' ', i);
          String word = para.substring(i, sp < 0 ? para.length() : sp);
          i = sp < 0 ? para.length() : sp + 1;
          String next = cur.length() ? cur + " " + word : word;
          if (ui::textW(g, next) <= w) { cur = next; continue; }
          if (cur.length()) lines.push_back({cur, (uint8_t)!m.mine});
          while (ui::textW(g, word) > w) {  // a very long word
            int k = word.length() - 1;
            while (k > 1 && ui::textW(g, word.substring(0, k)) > w) k--;
            lines.push_back({word.substring(0, k), (uint8_t)!m.mine});
            word = word.substring(k);
          }
          cur = word;
        }
        lines.push_back({cur, (uint8_t)!m.mine});
      }
    }
    goal = 1 << 20;
  }

  void dot(TFT_eSprite& g, int x, int y) {
    bool on = relay();
    g.fillCircle(x, y + 8, 4, on ? col::good : col::dim);
    ui::text(g, pc() ? "Your computer answers" : on ? "Your phone answers" : "Nobody answers yet", x + 11, y, on ? col::good : col::dim);
  }
  void drawEmpty(TFT_eSprite& g) {
    float beat = 0.5f + 0.5f * sinf(millis() / 700.0f);
    ui::icon(g, Icon::Spark, 46, 74, 44 + (int)(beat * 8), ui::blend(col::line, color, 160 + beat * 95), col::bg);
    ui::text(g, "What should I make?", 92, 38, col::text, 2);
    ui::paragraph(g, pc() ? "Say it, type it or pick an idea. I can write new apps, change them, and tell you what the sensors see." : "Type it on the phone or pick an idea here. I can write new apps, change them, and tell you what the sensors see.", 92, 62, 220, 4, col::dim);
    dot(g, 98, 131);
  }
  void drawScan(TFT_eSprite& g) {
    const remote::Mode m = remote::mode();
    const String url = m == remote::HOTSPOT ? String() : remote::url();  // its own hotspot has no internet for Claude
    if (!url.length()) {
      const bool joining = m == remote::HOME && settings.ssid.length();
      ui::icon(g, joining ? Icon::Wifi : Icon::Phone, 46, 82, 48, color, col::bg);
      ui::text(g, joining ? "Joining the Wi-Fi" : "Connect a phone first", 92, 46, col::text, 2);
      ui::paragraph(g, joining ? "The code for your phone comes as soon as " + ui::ascii(settings.ssid) + " is there." : String(page == SCAN ? "Claude needs internet. Press the knob and pick Home Wi-Fi." : "Claude needs internet. Open the Phone app and pick Home Wi-Fi."), 92, 70, 220, 4, col::dim);
      return;
    }
    ui::qr(g, url + "-claude", 10, 29, 118);
    const int pages = remote::clients();
    ui::text(g, "Scan to talk", 142, 28, col::text, 2);
    ui::paragraph(g, parked.length() ? "Your question goes out as soon as Claude is connected." : pages ? "A phone is here. Tap Claude there and connect it once." : "It opens right at Claude. Connect it once, then ask here or there.", 142, 50, 172, 4, col::dim);
    ui::text(g, m == remote::HOME ? "PHONE MUST BE ON THIS WI-FI" : "NEEDS CHROME, NOT IPHONE", 142, 104, col::dim, 0);
    ui::text(g, m == remote::HOME ? ui::fit(g, ui::ascii(settings.ssid), 172) : String("Then pick T-Kit"), 142, 113, col::text);
    g.fillCircle(147, 138, 4, pages ? col::good : col::dim);
    ui::text(g, pages ? "Phone page is open" : "Waiting for a phone", 158, 130, pages ? col::good : col::dim);
  }
  void drawChat(TFT_eSprite& g) {
    ui::header(g, page == SCAN ? "Connect Claude" : title, color);
    if (page == SCAN || (log.empty() && !working && !relay())) {
      drawScan(g);
      ui::footer(g, "", page == SCAN ? "Phone" : "Ask", "Back");
      return;
    }
    if (log.empty() && !working) {
      drawEmpty(g);
      ui::footer(g, "", "Ask", "Back", pc() ? "Talk" : "");
      return;
    }
    if (dirty) layout(g);
    const String& a = lastApp();
    int bottom = working || a.length() ? 124 : ui::BOTTOM, room = bottom - ui::TOP, all = 0;
    for (auto& l : lines) all += l.kind == 2 ? 8 : 16;
    goal = constrain(goal, 0, max(0, all - room));
    if (scroll > all) scroll = goal;
    ui::ease(scroll, goal);
    g.setViewport(0, ui::TOP, SCREEN_W, room, false);
    int y = ui::TOP - (int)scroll;
    for (auto& l : lines) {
      int h = l.kind == 2 ? 8 : 16;
      if (y + h > ui::TOP && y < bottom) {
        if (l.kind == 0) {
          g.fillRect(8, y, 304, 16, col::panel);
          g.fillRect(8, y, 3, 16, color);
          ui::text(g, l.s, 18, y, col::dim);
        } else if (l.kind == 1) ui::text(g, l.s, 10, y, col::text);
      }
      y += h;
    }
    g.resetViewport();
    if (all > room) {
      int h = max(12, room * room / all);
      g.fillRoundRect(316, ui::TOP + (room - h) * scroll / max(1, all - room), 3, h, 1, col::line);
    }
    if (working) {
      g.fillRoundRect(6, 126, 308, 24, 6, col::panel);
      ui::spinner(g, 22, 138, 7, color);
      ui::text(g, ui::fit(g, ui::ascii(doing), 220), 38, 130, col::text);
      ui::text(g, String((millis() - askedAt) / 1000) + " s", 306, 130, col::dim, 1, ui::R);
      ui::footer(g, "Scroll", "", "Back", "Stop");
    } else if (a.length()) {
      const char* name = a.c_str();
      for (App* s : scripts::all()) if (a == s->id) name = s->title;
      g.fillRoundRect(6, 126, 308, 24, 6, ui::blend(col::panel, color, 90));
      ui::icon(g, Icon::Code, 22, 138, 14, color, ui::blend(col::panel, color, 90));
      ui::text(g, ui::fit(g, String("Open ") + name, 250), 38, 130, col::text);
      ui::footer(g, "Scroll", "Open", "Back", pc() ? "Talk" : "");
    } else ui::footer(g, "Scroll", "Ask", "Back", pc() ? "Talk" : "");
  }
  void drawTalk(TFT_eSprite& g) {
    ui::header(g, "Talk to Claude", color);
    float t = voiceN / (float)RATE;
    ui::gauge(g, 70, 90, 52, 7, t / TALK_SECS, color, "", "");
    g.fillSmoothCircle(70, 88, 12 + (int)(level * 24), ui::blend(col::panel2, color, 90 + level * 165), col::bg);
    ui::icon(g, Icon::Sound, 70, 88, 20, col::text, ui::blend(col::panel2, color, 90 + level * 165));
    ui::text(g, millis() - micAt < 250 ? "Get ready" : "I am listening", 142, 44, col::text, 2);
    ui::paragraph(g, "Say what you want, for example: make a dice app with two dice.", 142, 70, 170, 4, col::dim);
    ui::text(g, String(t, 1) + " s", 142, 132, color);
    ui::footer(g, "", "Send", "Cancel");
  }
  void drawConfirm(TFT_eSprite& g) {
    ui::header(g, "Allow this?", col::warn);
    ui::text(g, "Claude wants to", 10, 32, col::dim);
    int n = ui::paragraph(g, ui::ascii(confirmText), 10, 50, 300, 3, col::text);
    int y = 56 + 16 * min(n, 3);
    g.fillRoundRect(8, y, 304, 22, 5, col::panel);
    ui::text(g, ui::fit(g, ui::ascii(confirmCmd), 290), 16, y + 3, col::warn);
    ui::bar(g, 10, 138, 300, 4, 1 - (millis() - confirmAt) / 60000.0f, col::warn);
    ui::footer(g, "", "Allow", "No");
  }
  void draw(TFT_eSprite& g) override {
    if (entry.active()) { entry.draw(g, color); return; }
    if (page == CONFIRM) drawConfirm(g);
    else if (page == TALK) drawTalk(g);
    else if (page == MENU) { ui::header(g, "Ask Claude", color); menu.draw(g, color); ui::footer(g, "Choose", "Select"); }
    else drawChat(g);
  }

  // ---- commands. The first line is for people and the phone page, the others are for whoever answers.
  const char* help() override { return "ask <text> | log | stop | clear | yes <n> | no <n>"; }
  static int number(const String& args, String& rest) {
    int s = args.indexOf(' ');
    rest = s < 0 ? String() : args.substring(s + 1);
    return args.toInt();
  }
  bool command(const String& verb, const String& args) override {
    String rest;
    if (verb == "ask") {
      String why;
      if (!ask(args, why)) { cmd::error(why); return true; }
      JsonDocument d;
      d["ok"] = true;
      d["id"] = no;
      cmd::reply(d);
      return true;
    }
    if (verb == "log") {
      JsonDocument d;
      d["connected"] = relay();
      d["by"] = by();
      d["working"] = working;
      d["doing"] = doing;
      d["id"] = no;
      if (confirming) { d["confirm"]["id"] = confirmNo; d["confirm"]["text"] = confirmText; d["confirm"]["cmd"] = confirmCmd; }
      JsonArray l = d["messages"].to<JsonArray>();
      for (auto& m : log) { JsonObject o = l.add<JsonObject>(); o["mine"] = m.mine; o["text"] = m.text; if (m.app.length()) o["app"] = m.app; }
      cmd::reply(d);
      return true;
    }
    if (verb == "stop") { stop(); cmd::ok(); return true; }
    if (verb == "clear") { clear(); cmd::ok(); return true; }
    if (verb == "yes" || verb == "no") {
      if (!confirming || args.toInt() != confirmNo) { cmd::error("nothing to allow"); return true; }
      cmd::ok();
      decide(verb == "yes");
      return true;
    }
    if (verb == "relay") {  // sent every few seconds. The computer: relay [off]. A phone page: relay phone <its word> [off]
      bool yours = true;
      if (args.startsWith("phone ")) {
        String who = args.substring(6);
        const bool off = who.endsWith(" off");
        if (off) who.remove(who.length() - 4);
        yours = phone == who || !phone.length() || millis() - phoneAt >= 15000;  // the first phone keeps it
        if (yours) { phone = off ? "" : who.substring(0, 12); phoneAt = millis(); }
        yours = yours && !off && !pc();
      } else {
        pcSeen = args != "off";
        pcAt = millis();
      }
      tellBy();
      JsonDocument d;
      d["ok"] = true;
      d["id"] = no;
      d["working"] = working;
      d["by"] = by();
      d["yours"] = yours;
      cmd::reply(d);
      return true;
    }
    if (verb == "doing") {
      if (number(args, rest) != no || !working) { cmd::error("that question is over"); return true; }
      doing = rest;
      newsAt = millis();
      JsonDocument d = news("doing", no);
      d["text"] = doing;
      cmd::event(d);
      cmd::ok();
      return true;
    }
    if (verb == "voice") {
      if (!voice || !voiceN) cmd::error("nothing was said");
      else cmd::data("pcm " + String(RATE) + " " + String(voiceN), (const uint8_t*)voice, voiceN * 2);
      return true;
    }
    if (verb == "heard") {
      if (number(args, rest) != no || !working) { cmd::error("that question is over"); return true; }
      cmd::ok();
      if (!page) goal = 1 << 20;
      send(rest);
      return true;
    }
    if (verb == "answer" || verb == "failed") {
      if (number(args, rest) != no || !working) { cmd::error("that question is over"); return true; }
      JsonDocument d;
      if (deserializeJson(d, rest)) { cmd::error("answer <n> {\"text\":\"...\",\"app\":\"...\"}"); return true; }
      cmd::ok();
      finish(verb.c_str(), d["text"] | "", d["app"] | "");
      return true;
    }
    if (verb == "confirm") {
      JsonDocument d;
      if (confirming) { cmd::error("one question at a time"); return true; }
      if (deserializeJson(d, args) || !d["cmd"].is<const char*>()) { cmd::error("confirm {\"text\":\"...\",\"cmd\":\"...\"}"); return true; }
      confirmText = d["text"] | "";
      confirmCmd = d["cmd"] | "";
      confirming = true;
      confirmAt = millis();
      confirmNo++;
      sfx::tone(880, 90);
      sfx::tone(1175, 120);
      openApp(id);
      noteActivity();
      JsonDocument r;
      r["ok"] = true;
      r["id"] = confirmNo;
      cmd::reply(r);
      JsonDocument e = news("confirm", confirmNo);
      e["text"] = confirmText;
      e["cmd"] = confirmCmd;
      cmd::event(e);
      return true;
    }
    return false;
  }
};
}  // namespace
App* claudeApp() { static ClaudeApp a; return &a; }
