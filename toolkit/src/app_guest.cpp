// Guest Wi-Fi: the screens of the network you make for guests, and of everything they do together. The network and the rules
// of the games are in guest.cpp and guest_engine.cpp and go on when this app is closed. Here is what a room looks at.
#include <esp_timer.h>
#include "apps.h"
#include "create_draw.h"
#include "guest.h"

namespace {
using G = TFT_eSprite;
using guest::Act;
using guest::ABOUT;
using guest::State;
constexpr uint16_t CYAN = rgb(34, 211, 238), ORANGE = rgb(251, 146, 60), PINK = rgb(244, 114, 182), AMBER = rgb(251, 191, 36);
constexpr int64_t SEC = 1000000;
struct Look { Icon icon; uint16_t color; };
const Look LOOKS[guest::ACTS] = {
    {art::FRIENDS, CYAN}, {Icon::Chat, rgb(250, 204, 21)}, {Icon::Star, rgb(248, 113, 113)}, {Icon::Chart, rgb(167, 139, 250)}, {Icon::Tag, rgb(96, 165, 250)}, {art::QUESTION, ORANGE}, {art::MASK, PINK},
    {art::PENCIL, rgb(45, 212, 191)}, {art::ROPE, rgb(163, 230, 53)}, {art::BOLT, rgb(74, 222, 128)}, {art::WAYS, rgb(56, 189, 248)}, {art::CROWN, AMBER}, {Icon::Music, rgb(232, 121, 249)}};
const Act ORDER[] = {guest::QUIZ, guest::DRAW, guest::SPY, guest::TUG, guest::QUICK, guest::BUZZER, guest::RATHER, guest::LIKELY, guest::POLL, guest::PARTY, guest::BOARD, guest::DROP};
constexpr int GAMES = 12, HOST = 6;  // HOST: the color of what the owner writes
const char* const PHASES[] = {"waiting", "ready", "playing", "talking", "voting", "answer", "podium"};
const char* const TEAMS[] = {"Blue", "Orange"};
const char* const READY_ANSWERS[][4] = {{"Yes", "No"}, {"Yes", "No", "Maybe"}, {"Great", "Okay", "Bad"}, {"Now", "Later", "Never"}};
constexpr int PRESETS = 4;

uint16_t hue(uint32_t v) { return rgb(v >> 16, v >> 8, v); }
uint16_t tint(int i) { return hue(guest::COLORS[i & 7]); }
uint16_t team(int k) { return tint(k ? 5 : 0); }  // as on the page
int64_t now() { return esp_timer_get_time(); }
String clean(const String& s, size_t most) { String o; for (char c : ui::ascii(s)) if (c >= ' ' && o.length() < most) o += c; o.trim(); return o; }
String flat(String s) { s.replace('\n', ' '); s.replace('\t', ' '); return ui::ascii(s); }
String lined(const String& s) {  // as ui::ascii, but new lines stay
  String o;
  for (int from = 0, nl;; from = nl + 1) {
    nl = s.indexOf('\n', from);
    o += flat(nl < 0 ? s.substring(from) : s.substring(from, nl));
    if (nl < 0) return o;
    o += '\n';
  }
}
String newPass() {  // easy to read out: no l, 1, o or 0
  static const char SET[] = "abcdefghjkmnpqrstuvwxyz23456789";
  String s;
  for (int i = 0; i < 10; i++) s += SET[esp_random() % (sizeof SET - 1)];
  return s;
}
void sounds(std::initializer_list<std::pair<int, int>> l, float vol = 0.7f) { for (auto& t : l) sfx::tone(t.first, t.second, vol); }
void fanfare() { sounds({{523, 110}, {659, 110}, {784, 110}, {1047, 260}, {784, 110}, {1047, 420}}); }
void partySound(int i) {
  switch (i) {
    case 0: return sounds({{1760, 90}, {1320, 260}});
    case 1: return sounds({{988, 70}, {1319, 260}});
    case 2: return sounds({{2000, 25}, {1700, 25}, {1400, 25}, {1100, 25}, {850, 25}, {600, 30}, {400, 40}});
    case 3: return sounds({{300, 30}, {420, 30}, {560, 30}, {720, 30}, {900, 60}});
    case 4: return sounds({{95, 70}, {0, 50}, {95, 70}, {190, 60}, {95, 120}}, 1);
    case 5: return fanfare();
    case 6: return sounds({{392, 200}, {370, 200}, {349, 200}, {330, 480}});
    case 7: return sounds({{880, 130}, {660, 130}, {880, 130}, {660, 130}, {880, 130}, {660, 130}});
  }
}

// Text in a box: as large as it fits, wrapped at words, in the middle of its height.
void boxed(G& g, const String& s, int x, int y, int w, int h, uint16_t c, ui::Align a = ui::L, int big = 2) {
  static const uint8_t PITCH[] = {10, 17, 20, 28}, TALL[] = {8, 16, 16, 24};
  for (int size = big; size >= 0; size--) {
    std::vector<String> lines;
    bool wide = false;
    String line;
    for (int from = 0, n = s.length(); from < n;) {
      int end = s.indexOf(' ', from);
      if (end < 0) end = n;
      const String word = s.substring(from, end), more = line.length() ? line + " " + word : word;
      if (line.length() && ui::textW(g, more, size) > w) { lines.push_back(line); line = word; } else line = more;
      wide |= ui::textW(g, line, size) > w;
      from = end + 1;
    }
    lines.push_back(line);
    int n = lines.size(), most = (h - TALL[size]) / PITCH[size] + 1;
    if ((n > most || wide) && size) continue;
    n = min(n, max(most, 1));
    y += (h - (n - 1) * PITCH[size] - TALL[size]) / 2;
    for (int i = 0; i < n; i++) ui::text(g, ui::fit(g, lines[i], w, size), a == ui::C ? x + w / 2 : a == ui::R ? x + w : x, y + i * PITCH[size], c, size, a);
    return;
  }
}
void face(G& g, int cx, int cy, int r, const guest::Player& p, bool lit = true, uint16_t back = col::bg) {
  const uint16_t k = lit ? tint(p.color) : ui::blend(back, tint(p.color), 75);
  g.fillSmoothCircle(cx, cy, r, k, back);
  String c = ui::ascii(p.name).substring(0, 1);
  c.toUpperCase();
  const int size = r > 22 ? 3 : r > 11 ? 2 : r > 6 ? 1 : -1;
  if (size > 0) ui::text(g, c, cx + (size < 2), cy - (size == 3 ? 12 : 8), lit ? col::bg : ui::blend(back, col::text, 150), size, ui::C);
}
void check(G& g, int x, int y, uint16_t c) { g.drawWideLine(x - 5, y, x - 1, y + 4, 2.6f, c); g.drawWideLine(x - 1, y + 4, x + 6, y - 5, 2.6f, c); }
void crossed(G& g, int x, int y, uint16_t c) { g.drawWideLine(x - 4, y - 4, x + 4, y + 4, 2.4f, c); g.drawWideLine(x - 4, y + 4, x + 4, y - 4, 2.4f, c); }
void confetti(G& g, uint32_t t) {
  for (int i = 0; i < 34; i++) {
    const uint32_t h = (i + 1) * 2654435761u;
    const int y = ui::TOP + (t / (14 + h % 13) + (h >> 8)) % 124, x = (h >> 16) % 312 + 4 + 5 * sinf(t / 300.0f + i), w = 2 + abs((int)(t / 90 + i) % 6 - 3);
    g.fillRect(x, y, w, 4, ui::blend(col::bg, tint(i), 170));
  }
}
void puller(G& g, float x, int y, int d, uint16_t c) {  // a person at the rope. d: where they lean, y: the ground
  g.drawWideLine(x, y - 12, x - d * 9, y, 3, c, col::bg);
  g.drawWideLine(x, y - 12, x - d * 1, y, 3, c, col::bg);
  g.drawWideLine(x, y - 12, x + d * 6, y - 23, 4, c, col::bg);
  g.drawWideLine(x + d * 5, y - 21, x - d * 7, y - 18, 2.5f, c, col::bg);
  g.fillSmoothCircle(x + d * 9, y - 30, 5, c, col::bg);
}

struct Snap {  // what a frame needs from State, so that the phones wait for a moment only
  Act act; guest::Phase phase; uint8_t round, rounds, team[2], wins[2], wishes[guest::ACTS];
  int64_t began, ends, go;
  guest::Player p[guest::PLAYERS];
  char question[161], options[guest::OPTIONS][41], set[25], word[25], hint[25], mask[60], title[33], hello[201];
  bool armed, caught, gone, lead;
  int8_t right, who, first, won, lightBy, soundBy, sound, order[guest::PLAYERS], rank[guest::PLAYERS];
  uint16_t late[guest::PLAYERS];
  uint8_t count[guest::PLAYERS];
  int buzzN, optionN, rope, guessN, noteN, textN, here, ranked;
  int32_t light;
  uint32_t inkId;
  guest::Guess guesses[guest::GUESSES];
  guest::Note note;
  const char *does, *waits;
};

enum Row : uint8_t { TURNON, SHARE, LEAD, NAME, LOCKED, PASS, NEWPASS, TITLE, HELLO, ZERO, INVITE, GAME, WHO = GAME + 40, SETTING, TURNOFF, ASKED, ANSWERS, ANSWER1, ASKIT = ANSWER1 + 4 };

struct GuestApp : App {
  GuestApp() : App("guests", "Guest Wi-Fi", "Friends join, play and chat", art::FRIENDS, CYAN) {}
  enum Page : uint8_t { HUB, JOIN, ACT, SETTINGS, PEOPLE, READ, NEWPOLL, STOPASK } page = HUB;

  Snap* s = nullptr;
  guest::Setup cfg;
  bool shared = false, fakeOn = false;
  int phoneN = 0, demo = 0;
  uint32_t lookAt = 0, slowAt = 0, ledAt = 0;
  art::SideList side;
  std::vector<uint8_t> rows;
  ui::TextEntry entry;
  int sel = 0, hubSel = 0, step = 0, at = 0, top = 0, textLines = 0;
  String text, textFrom, lastPass;       // READ, and the password from before it was opened
  String pollQ, pollA[4];
  int preset = 0;
  float slideIn = 0, share[4] = {}, rope = 0;
  // what was already shown or heard
  Act seenAct = guest::LOBBY;
  guest::Phase seenPhase = guest::WAIT;
  int seenRound = 0, seenSec = 99;
  bool went = false;
  uint32_t flashAt = 0, phaseAt = 0;
  uint16_t flash = 0;
  // the drawing
  G* paper = nullptr;
  uint32_t paperId = 0;
  int paperN = 0, penX = -1, penY = 0, pen = 6;
  // a preview stands still
  int64_t fakeAge = 0, fakeLeft = 0, fakeGo = 0;

  bool up() const { return demo ? fakeOn : guest::on(); }
  int fps() override { return 30; }
  bool keepAwake() override { return guest::on() || demo; }
  bool busy() override { return guest::on(); }
  static uint16_t paperColor() { return rgb(15, 22, 38); }

  // ------------------------------------------------------------ coming and going
  void enter() override {
    if (!s) s = (Snap*)ps_calloc(1, sizeof(Snap));
    page = HUB;
    demo = sel = hubSel = 0;
    seenRound = 0;
    lookAt = slowAt = 0;
    look();
    if (!s) return;
    if (guest::st()) guest::readQuiz();
    if (guest::quizProblem().length()) ui::toast("Your quiz: " + guest::quizProblem(), col::warn, 5000);
    seenAct = s->act;
    seenPhase = s->phase;
    seenRound = s->round;
    if (up() && s->act) page = ACT;
    fill();
  }
  void exit() override {
    entry = ui::TextEntry();  // else "type" would still reach it after the app is closed
    if (demo) endDemo();
    if (guest::on()) ui::toast("Guest Wi-Fi stays on", CYAN, 2200);
    free(s);
    s = nullptr;
    if (paper) { paper->deleteSprite(); delete paper; paper = nullptr; }
    side = {}; rows = {}; text = textFrom = "";
    leds::off();
  }
  void endDemo() { demo = 0; guest::pretend(false); entry = ui::TextEntry(); page = HUB; sel = 0; slowAt = 0; paperId = 0; look(); if (s) seenAct = s->act; fill(); }
  template <class F> void with(F f, bool keep = false) { guest::Lock l; f(*guest::st()); if (!demo) guest::touched(keep); }

  // ------------------------------------------------------------ a copy of what matters
  void look() {
    if (!s || !guest::st()) return;
    if (!slowAt || millis() - slowAt > 700) { slowAt = millis() | 1; cfg = guest::setup(); if (demo) { cfg.name = "T-Kit Guest"; cfg.pass = fakePass; cfg.share = true; } else shared = guest::internet(); }
    phoneN = demo ? 0 : guest::phones();
    guest::Lock l;
    State& g = *guest::st();
    if (demo) {
      const int64_t t = now();
      g.beganUs = t - fakeAge;
      g.endsUs = fakeLeft ? t + fakeLeft : 0;
      g.goUs = t + fakeGo;
      for (auto& p : g.players) if (p.key[0]) p.seen = t;
    }
    s->act = g.act; s->phase = g.phase; s->round = g.round; s->rounds = g.rounds;
    s->began = g.beganUs; s->ends = g.endsUs; s->go = g.goUs;
    memcpy(s->p, g.players, sizeof s->p);
    memcpy(s->question, g.question, sizeof s->question); memcpy(s->options, g.options, sizeof s->options);
    memcpy(s->set, g.set, sizeof s->set); memcpy(s->word, g.word, sizeof s->word); memcpy(s->hint, g.hint, sizeof s->hint);
    memcpy(s->title, g.title, sizeof s->title); memcpy(s->hello, g.hello, sizeof s->hello);
    guest::mask(g, s->mask, sizeof s->mask);
    s->armed = g.armed; s->caught = g.caught; s->gone = g.gone; s->lead = g.guestsLead;
    s->right = g.right; s->who = g.who; s->first = g.first; s->won = g.won; s->lightBy = g.lightBy; s->soundBy = g.soundBy; s->sound = g.soundNow; s->light = g.lightNow;
    memcpy(s->order, g.order, sizeof s->order); memcpy(s->late, g.late, sizeof s->late); memcpy(s->wins, g.wins, 2);
    memcpy(s->guesses, g.guesses, sizeof s->guesses);
    s->buzzN = g.buzzN; s->optionN = g.optionN; s->rope = g.rope; s->guessN = g.guessN; s->noteN = g.noteN; s->textN = g.textN; s->inkId = g.inkId;
    s->here = guest::here(g);
    s->ranked = guest::ranked(g, s->rank);
    for (int i = 0; i < guest::PLAYERS; i++) s->count[i] = guest::votes(g, i);
    memset(s->wishes, 0, sizeof s->wishes);
    for (auto& p : g.players) if (p.key[0] && p.here && p.wish > 0 && p.wish < guest::ACTS) s->wishes[p.wish]++;
    if (page == ACT && g.act == guest::BOARD && g.noteN) { at = constrain(at, 0, g.noteN - 1); s->note = g.notes[at]; }
    s->does = guest::pressDoes(g);
    s->waits = guest::waitsFor(g);
  }
  int64_t left() const { return s->ends ? max<int64_t>(0, s->ends - now()) : 0; }
  int secs() const { return (left() + SEC - 1) / SEC; }
  bool green() const { return s->act == guest::QUICK && s->phase == guest::PLAY && now() >= s->go; }
  const guest::Player* who(int i) const { return i >= 0 && i < guest::PLAYERS && s->p[i].key[0] ? &s->p[i] : nullptr; }
  String named(int i) const { return who(i) ? ui::ascii(s->p[i].name) : String("Someone"); }
  bool ready(const guest::Player& p) const { return s->act == guest::DRAW || s->act == guest::QUICK ? p.ms >= 0 || p.out : p.pick >= 0; }

  // ------------------------------------------------------------ lists
  void fill() {
    const int keep = sel;
    side.rows.clear();
    rows.clear();
    auto add = [&](uint8_t r, const char* t, const String& v, Icon i, uint16_t c, const char* cap = nullptr, int hearts = 0) { rows.push_back(r); side.rows.push_back({t, v, i, c, cap, (uint8_t)hearts}); };
    auto yes = [](bool b) { return String(b ? "Yes" : "No"); };
    if (page == HUB && up()) {
      add(INVITE, "Invite", "", Icon::Phone, CYAN);
      for (int i = 0; i < GAMES; i++) { const Act a = ORDER[i]; add(GAME + a, ABOUT[a].name, s->act == a ? "now" : "", LOOKS[a].icon, LOOKS[a].color, !i ? "GAMES" : a == guest::POLL ? "TOGETHER" : nullptr, s->act == a ? 0 : s->wishes[a]); }
      add(WHO, "Who is here", String(max(s->here, phoneN)), art::FRIENDS, col::good, "NETWORK");
      add(SETTING, "Settings", "", Icon::Gear, col::dim);
      add(TURNOFF, "Turn off", "", Icon::Door, col::bad);
    } else if (page == HUB || page == SETTINGS) {
      if (page == HUB) add(TURNON, "Turn on", "", Icon::Wifi, CYAN);
      add(SHARE, "Share internet", yes(cfg.share), art::GLOBE, col::good);
      add(LEAD, "Guests may pick", yes(cfg.lead), Icon::Dice, ORANGE);
      add(NAME, "Name", cfg.name, Icon::Wifi, CYAN, page == HUB ? "SETTINGS" : nullptr);
      add(LOCKED, "Ask a password", yes(cfg.pass.length()), Icon::Key, AMBER);
      if (cfg.pass.length()) { add(PASS, "The password", "", Icon::Keyboard, AMBER); add(NEWPASS, "New password", "", Icon::Dice, AMBER); }
      add(TITLE, "Welcome", s->title, Icon::Home, PINK);
      add(HELLO, "Text below it", "", Icon::Chat, PINK);
      if (page == SETTINGS) add(ZERO, "Points to zero", "", Icon::Star, col::dim);
    } else if (page == PEOPLE) {
      for (int i = 0; i < guest::PLAYERS; i++) if (s->p[i].key[0] && (s->p[i].here || s->p[i].score)) add(i, "", !s->p[i].here ? "away" : s->p[i].score ? String(s->p[i].score) + (s->p[i].score == 1 ? " point" : " points") : "", Icon::Phone, tint(s->p[i].color)), side.rows.back().title = ui::ascii(s->p[i].name);
    } else if (page == NEWPOLL) {
      add(ASKED, "Question", pollQ, art::QUESTION, LOOKS[guest::POLL].color);
      String a;
      if (preset < PRESETS) for (int i = 0; i < 4 && READY_ANSWERS[preset][i]; i++) a += String(i ? ", " : "") + READY_ANSWERS[preset][i];
      add(ANSWERS, "Answers", preset < PRESETS ? a : String("My own"), Icon::Chart, LOOKS[guest::POLL].color);
      static const char* const N[] = {"Answer 1", "Answer 2", "Answer 3", "Answer 4"};
      if (preset == PRESETS) for (int i = 0; i < 4; i++) add(ANSWER1 + i, N[i], pollA[i].length() ? pollA[i] : String(i < 2 ? "?" : "none"), Icon::Tag, tint(i));
      add(ASKIT, "Ask it", "", Icon::Chat, col::good);
    }
    sel = constrain(keep, 0, max(0, (int)rows.size() - 1));
    if (page == HUB) hubSel = sel;
  }
  void go(Page p) {
    if (page == HUB) hubSel = sel;
    page = p;
    at = top = 0;
    slideIn = 0;
    sel = p == HUB ? hubSel : 0;
    side.scroll = NAN;
    if (p == ACT) { look(); at = max(0, s->noteN - 1); look(); }
    fill();
  }
  void start(Act a) {  // go to this activity on the phones and here
    with([&](State& g) { guest::show(g, a); });
    seenAct = a;
    page = HUB;
    for (size_t i = 0; i < rows.size(); i++) if (rows[i] == GAME + a) sel = i;
    go(a ? ACT : HUB);
  }
  static void move(const Input& in, int& v, int n) {
    const int was = v;
    v = constrain(v + in.turn, 0, max(0, n - 1));
    if (v != was) sfx::tick();
  }

  // ------------------------------------------------------------ loop
  void loop(const Input& in) override {
    if (!s || !guest::st()) { if (in.back) goHome(); return; }
    if (in.any() || millis() - lookAt >= 20) { lookAt = millis(); look(); }
    news();
    glow();
    if (entry.handle(in)) return;
    if (in.any()) noteActivity();
    if (demo && in.back) return endDemo();
    switch (page) {
      case HUB: case SETTINGS: return choose(in);
      case JOIN:
        if (in.back) { sfx::tick(); return go(HUB); }
        if (in.turn) { const int was = step; step = in.turn > 0; if (was != step) sfx::tick(); }
        if (in.click) { sfx::tick(); if (step) go(HUB); else step = 1; }
        return;
      case ACT: return doing(in);
      case PEOPLE:
        if (in.back || in.click) { sfx::tick(); return go(HUB); }
        move(in, sel, rows.size());
        if (in.hold && rows.size()) { const int i = rows[sel]; ui::toast(named(i) + " has to leave", col::warn, 2200); with([&](State& g) { guest::kick(g, i); }); sfx::ok(); look(); }
        return fill();
      case READ:
        if (in.back) { page = ACT; sfx::tick(); return; }
        top = constrain(top + in.turn, 0, max(0, textLines - 7));
        if (in.click) { step = !step; sfx::tick(); }
        return;
      case NEWPOLL: return newPoll(in);
      case STOPASK:
        if (in.click || in.back) { sfx::tick(); return go(HUB); }
        if (in.hold) { if (!demo) guest::close(); sfx::ok(); ui::toast("Guest Wi-Fi is off", col::dim); hubSel = 0; page = PEOPLE; if (demo) endDemo(); return go(HUB); }
        return;
    }
  }
  void choose(const Input& in) {
    fill();
    if (in.back) { if (page == HUB) return goHome(); sfx::tick(); return go(HUB); }
    move(in, sel, rows.size());
    if (in.hold && page == HUB && up() && s->act) { start(guest::LOBBY); ui::toast("Everyone is back in the lobby", CYAN); return; }
    if (!in.click || rows.empty()) return;
    const uint8_t r = rows[sel];
    if (r > GAME && r < GAME + guest::ACTS) { sfx::tick(); if (s->act != r - GAME) start((Act)(r - GAME)); else go(ACT); return; }
    switch (r) {
      case TURNON: turnOn(); return;
      case INVITE: step = 0; sfx::tick(); return go(JOIN);
      case WHO: sfx::tick(); return go(PEOPLE);
      case SETTING: sfx::tick(); return go(SETTINGS);
      case TURNOFF: sfx::tick(); return go(STOPASK);
      case SHARE: if (!settings.ssid.length() && !cfg.share) { ui::toast("Set up your home Wi-Fi first", col::warn, 2600); sfx::err(); return; } cfg.share = !cfg.share; break;
      case LEAD: cfg.lead = !cfg.lead; break;
      case LOCKED: if (cfg.pass.length()) { lastPass = cfg.pass; cfg.pass = ""; } else cfg.pass = lastPass.length() ? lastPass : newPass(); break;
      case NEWPASS: cfg.pass = newPass(); break;
      case ZERO: with([](State& g) { guest::clearScores(g); }); ui::toast("All back to zero"); sfx::ok(); return;
      default: return type(r);
    }
    sfx::tick();
    apply();
  }
  void apply() { if (!demo) guest::setSetup(cfg); slowAt = millis() | 1; fill(); }
  void type(uint8_t r) {
    static const char* const ASK[] = {"Name of the network", "", "Password", "", "Welcome title", "Welcome text"};
    const String was = r == NAME ? cfg.name : r == PASS ? cfg.pass : r == TITLE ? String(s->title) : String(s->hello);
    entry.open(ASK[r - NAME], clean(was, 200), r == NAME ? 31 : r == PASS ? 32 : r == TITLE ? 32 : 200, [this, r](const String& t) {
      const String v = clean(t, 200);
      if (r == NAME) { if (!v.length()) { ui::toast("A name needs a letter", col::bad); return; } cfg.name = v; }
      else if (r == PASS) { if (v.length() < 8) { ui::toast("At least 8 characters", col::bad); sfx::err(); return; } cfg.pass = v; }
      else { with([&](State& g) { r == TITLE ? guest::copy(g.title, sizeof g.title, v.c_str()) : guest::copy(g.hello, sizeof g.hello, v.c_str()); g.version++; }, true); look(); return fill(); }
      apply();
    });
  }
  bool turnOn(String* why = nullptr) {
    if (demo) return false;
    String w;
    if (!guest::open(&w)) { ui::toast(w.length() ? w : String("It did not start. Try again"), col::bad, 3000); sfx::err(); if (why) *why = w; return false; }
    sounds({{523, 80}, {784, 160}});
    slowAt = 0;
    look();
    hubSel = step = 0;
    page = PEOPLE;
    go(JOIN);
    return true;
  }
  void newPoll(const Input& in) {
    fill();
    if (in.back) { sfx::tick(); return go(ACT); }
    move(in, sel, rows.size());
    if (!in.click) return;
    const uint8_t r = rows[sel];
    sfx::tick();
    if (r == ANSWERS) { preset = (preset + 1) % (PRESETS + 1); return fill(); }
    if (r == ASKIT) {
      const char* o[4];
      int n = 0;
      for (int i = 0; i < 4; i++) { const char* t = preset < PRESETS ? READY_ANSWERS[preset][i] : pollA[i].c_str(); if (t && *t) o[n++] = t; }
      if (!pollQ.length() || n < 2) { ui::toast(!pollQ.length() ? "Type a question first" : "It needs two answers", col::warn); sfx::err(); return; }
      with([&](State& g) { guest::ask(g, pollQ.c_str(), o, n); }, true);
      sfx::ok();
      return go(ACT);
    }
    entry.open(r == ASKED ? "What do you want to ask?" : side.rows[sel].title, r == ASKED ? "" : pollA[r - ANSWER1], r == ASKED ? 100 : 40, [this, r](const String& t) {
      (r == ASKED ? pollQ : pollA[r - ANSWER1]) = clean(t, 100);
      if (r != ASKED || preset < PRESETS) sel++;
      if (r == ASKED && preset < PRESETS) sel++;
      fill();
    });
  }

  // the knob while an activity is on the screen
  void doing(const Input& in) {
    ui::ease(slideIn, 0, 80);
    if (in.back) { sfx::tick(); return go(HUB); }
    const int64_t t = now();
    switch (s->act) {
      case guest::BOARD: {
        const int was = at;
        move(in, at, s->noteN);
        if (at != was) { slideIn = at > was ? 1 : -1; look(); }
        if (in.click) entry.open("Your note", "", 200, [this](const String& n) { if (n.length()) { with([&](State& g) { guest::addNote(g, now(), "Host", n.c_str(), HOST); at = g.noteN - 1; }, true); slideIn = 1; } });
        if (in.hold && s->noteN) { with([&](State& g) { guest::removeNote(g, at); }, true); at = max(0, at - 1); look(); ui::toast("Note removed", col::dim); }
        return;
      }
      case guest::DROP: {
        move(in, at, s->textN);
        if (!s->textN) return;
        const int i = s->textN - 1 - constrain(at, 0, s->textN - 1);  // newest first
        if (in.hold) { with([&](State& g) { guest::removeText(g, i); }, true); at = max(0, at - 1); ui::toast("Text removed", col::dim); }
        if (in.click) { { guest::Lock l; text = guest::st()->texts[i].data; textFrom = ui::ascii(guest::st()->texts[i].name); } top = step = 0; page = READ; sfx::tick(); }
        return;
      }
      case guest::BUZZER:
        if (in.click && s->buzzN) return judged(true);
        if (in.hold && s->buzzN) return judged(false);
        if (in.hold) { with([](State& g) { guest::clearScores(g); }); ui::toast("All back to zero"); }
        if (in.click) { with([&](State& g) { guest::press(g, t); }); if (s->armed) sfx::tick(); else sfx::tone(1320, 120, 0.7f); }
        return;
      case guest::POLL:
        if (in.click) { with([&](State& g) { guest::press(g, t); }); ui::toast("New vote"); sfx::ok(); }
        if (in.hold) editPoll();
        return;
      case guest::PARTY:  // the knob colors the room too
        if (in.turn) with([&](State& g) { static int h = 0; h = (h + in.turn * 15 + 720) % 360; g.light = g.lightNow = wheel(h); g.lightBy = -1; });
        if (in.click) { static int n = 0; n = (n + 1) % 8; partySound(n); with([&](State& g) { g.soundNow = n; g.soundBy = -1; }); flashAt = millis(); }
        if (in.hold) start(guest::LOBBY);
        return;
      default: break;
    }
    if (in.turn && s->act == guest::QUIZ && s->phase == guest::WAIT) {
      with([&](State& g) {
        const char* names[17] = {""};
        const int n = guest::quizSets(names + 1, 16) + 1;
        int i = 0;
        for (int k = 0; k < n; k++) if (!strcmp(names[k], g.set)) i = k;
        guest::copy(g.set, sizeof g.set, names[((i + in.turn) % n + n) % n]);
        g.version++;
      });
      sfx::tick();
    }
    if (in.click) {
      if (s->phase == guest::WAIT && *s->waits) { ui::toast(s->waits, col::warn); sfx::err(); }
      else if (*s->does) { sfx::tick(); with([&](State& g) { guest::press(g, t); }); }
    }
    if (in.hold) {
      sfx::tick();
      if (s->phase == guest::WAIT) start(guest::LOBBY);
      else with([](State& g) { guest::stop(g); });
    }
  }
  static uint32_t wheel(int h) {  // a full color from its angle
    auto c = [&](int o) { const int x = abs((h + o) % 360 - 180); return constrain((x - 60) * 255 / 60, 0, 255); };
    return c(0) << 16 | c(240) << 8 | c(120);
  }
  void judged(bool right) {
    int i = -1;
    with([&](State& g) { i = guest::judge(g, right); });
    if (right) { sounds({{880, 80}, {1320, 160}}); ui::toast("One point for " + named(i)); }
    else { sfx::err(); ui::toast(i >= 0 ? named(i) + " is next" : String("Open again for the others"), col::warn); }
  }
  void editPoll() {
    pollQ = ui::ascii(s->question);
    for (int i = 0; i < 4; i++) pollA[i] = i < s->optionN ? ui::ascii(s->options[i]) : String();
    for (preset = 0; preset < PRESETS; preset++) {
      bool same = true;
      for (int i = 0; i < 4; i++) same &= pollA[i] == (READY_ANSWERS[preset][i] ? READY_ANSWERS[preset][i] : "");
      if (same) break;
    }
    sfx::tick();
    go(NEWPOLL);
  }

  // ------------------------------------------------------------ moments: sounds, lights, and following what guests start
  void news() {
    if (demo) return;
    if (s->act != seenAct) {
      seenAct = s->act;
      if (!s->act && (page == ACT || page == READ || page == NEWPOLL)) go(HUB);
      else if (s->act && up() && (page == HUB || page == JOIN || page == ACT)) go(ACT);
    }
    if (s->phase != seenPhase || s->round != seenRound) {
      const bool from = seenPhase == guest::READY;
      seenPhase = s->phase;
      seenRound = s->round;
      seenSec = 99;
      went = false;
      phaseAt = millis();
      for (float& v : share) v = 0;
      rope = 0;
      if (s->phase == guest::PLAY && from && s->act != guest::QUICK) sfx::tone(1320, 130, 0.6f);
      if (s->phase == guest::SHOW) sounds({{660, 70}, {880, 120}}, 0.5f);
      if (s->phase == guest::VOTE) sounds({{880, 90}, {0, 60}, {880, 90}}, 0.6f);
      noteActivity();
    }
    if (green() && !went) { went = true; sfx::tone(1760, 280, 1); }
    const int n = s->ends ? secs() : 99;
    if (n != seenSec) {
      if (s->phase == guest::READY && n > 0) sfx::tone(700, 60, 0.5f);
      if ((s->phase == guest::PLAY || s->phase == guest::VOTE) && n > 0 && n <= 5 && s->act != guest::QUICK) sfx::tone(880, 30, 0.35f);
      seenSec = n;
    }
    guest::Event e;
    while (guest::next(e)) happened(e);
  }
  void happened(const guest::Event& e) {
    using E = guest::Event;
    const String name = ui::ascii(e.who), what = ui::ascii(e.text);
    const uint16_t c = tint(e.color);
    const bool calm = page != ACT || s->phase == guest::WAIT || s->phase == guest::OVER;  // a toast would cover the game
    if (e.what != E::VOTE && e.what != E::START && e.what != E::ROUND) { flash = c; flashAt = millis(); noteActivity(); }
    switch (e.what) {
      case E::JOIN: sounds({{660, 60}, {990, 110}}, 0.6f); if (calm) ui::toast(name + " is here", c, 2000); break;
      case E::NOTE: sfx::ok(); if (page == ACT && s->act == guest::BOARD) { at = guest::NOTES; slideIn = 1; look(); } else ui::toast(name + ": " + what, c, 2800); break;
      case E::TEXT: sfx::ok(); if (page != ACT) ui::toast(name + " left a text", c, 2000); else if (at) at++; break;
      case E::BUZZ: sounds({{660, 90}, {990, 180}}, 0.9f); break;
      case E::VOTE: sfx::tone(990, 25, 0.35f); break;
      case E::START: sounds({{523, 80}, {659, 80}, {784, 140}}, 0.6f); break;
      case E::RIGHT: if (s->act == guest::DRAW) sounds({{988, 70}, {1319, 200}}); break;
      case E::WIN: fanfare(); break;
      case E::LIGHT: break;
      case E::SOUND: for (int i = 0; i < 8; i++) if (!strcmp(e.text, guest::SOUNDS[i])) partySound(i); break;
      default: break;
    }
  }
  void glow() {
    const uint32_t t = millis();
    if (demo || t - ledAt < 40) return;
    ledAt = t;
    const uint32_t age = t - flashAt;
    auto count = [&](float f, uint16_t c) { const int n = ceilf(f * LED_COUNT); for (int i = 0; i < LED_COUNT; i++) { const uint16_t k = i < n ? c : 0; leds::set(i, (k >> 11) * 8, (k >> 5 & 63) * 4, (k & 31) * 8); } };
    if (!up()) return leds::off();
    if (s->act == guest::PARTY && s->light >= 0) leds::fill565(hue(s->light), age < 300 ? 120 + age / 3 : 220);
    else if (s->act == guest::QUICK && s->phase == guest::PLAY) green() ? leds::fill(0, 255, 0) : leds::fill(110, 0, 0);
    else if (s->act == guest::BUZZER && s->buzzN && who(s->order[0])) leds::fill565(tint(who(s->order[0])->color), 220);
    else if (s->act == guest::BUZZER && s->armed) { leds::fill(0, 0, 0); leds::set(t / 90 % LED_COUNT, 255, 255, 255); }
    else if (s->phase == guest::OVER && s->act && t - phaseAt < 7000) for (int i = 0; i < LED_COUNT; i++) leds::hsv(i, (t / 5 + i * 45) % 360, 255, 200);
    else if (s->phase == guest::READY) count(min(1.0f, left() / (3.0f * SEC)), col::text);
    else if ((s->phase == guest::PLAY || s->phase == guest::VOTE) && s->ends && secs() <= 5) count(left() / (5.0f * SEC), secs() % 2 ? col::bad : col::warn);
    else leds::fill565(flash, flashAt && age < 800 ? 200 - age / 4 : 0);
    leds::show();
  }

  // ------------------------------------------------------------ drawing
  void draw(G& g) override {
    if (entry.active()) return entry.draw(g, CYAN);
    if (!s || !guest::st()) { ui::header(g, title, color); return ui::message(g, title, "Not enough memory", color); }
    switch (page) {
      case HUB: return up() ? drawHub(g) : drawOff(g);
      case SETTINGS: ui::header(g, "Settings", CYAN); drawSettings(g); return ui::footer(g, "Choose", change(), "Back");
      case JOIN: return drawJoin(g);
      case PEOPLE:
        ui::header(g, "Who is here", col::good);
        if (rows.empty()) ui::message(g, "Nobody yet", phoneN ? "A phone is on your Wi-Fi, but\nnobody has typed a name." : "Show them the code under Invite.", col::good);
        else side.draw(g, sel, 300);
        return ui::footer(g, rows.empty() ? "" : "Choose", "OK", "Back", rows.empty() ? "" : "Send away");
      case READ: return drawRead(g);
      case NEWPOLL:
        ui::header(g, "Your question", LOOKS[guest::POLL].color);
        side.draw(g, sel, 300);
        return ui::footer(g, "Choose", rows[sel] == ASKIT ? "Ask" : rows[sel] == ANSWERS ? "Other" : "Type", "Back");
      case STOPASK:
        ui::header(g, cfg.name, col::bad);
        ui::message(g, "Turn it off?", s->here ? String(s->here) + (s->here == 1 ? " person is" : " people are") + " on it right now.\nNotes and texts are kept." : "Notes and texts are kept.", col::warn);
        return ui::footer(g, "", "Keep it on", "Back", "Turn off");
      case ACT: return drawAct(g);
    }
  }
  const char* change() { const uint8_t r = rows[sel]; return r == TURNON ? "Turn on" : r == NAME || r == PASS || r == TITLE || r == HELLO ? "Type" : r == NEWPASS ? "Make" : r == ZERO ? "Clear" : "Change"; }
  void drawOff(G& g) { ui::header(g, title, CYAN); drawSettings(g); ui::footer(g, "Choose", change(), "Home"); }
  bool home() const { return demo || settings.ssid.length(); }
  void drawSettings(G& g) {
    side.draw(g, sel, 168);
    const uint8_t r = rows[sel];
    if (r == TURNON) {
      g.fillRoundRect(184, 28, 132, 120, 8, col::panel);
      ui::text(g, "YOUR NETWORK", 194, 35, CYAN, 0);
      ui::text(g, ui::fit(g, ui::ascii(cfg.name), 114, 2), 194, 47, col::text, 2);
      auto line = [&](Icon i, const String& t, int y, uint16_t c) { ui::icon(g, i, 201, y + 8, 14, c, col::panel); ui::text(g, ui::fit(g, t, 98), 213, y, c == col::dim ? col::dim : col::text); };
      line(Icon::Key, cfg.pass.length() ? cfg.pass : String("Open to all"), 69, cfg.pass.length() ? AMBER : col::warn);
      line(art::GLOBE, cfg.share && home() ? "With internet" : "No internet", 89, cfg.share && home() ? col::good : col::dim);
      const float f = (sinf(millis() / 350.0f) + 1) / 2;
      g.fillRoundRect(192, 114, 116, 26, 13, ui::blend(ui::blend(col::panel, CYAN, 190), CYAN, 255 * f));
      ui::text(g, "Turn on", 250, 119, col::bg, 2, ui::C);
      return;
    }
    String t;
    switch (r) {
      case SHARE: t = home() ? "Guests get the internet, never your other devices" : "First set up your home Wi-Fi, in the Wi-Fi app"; break;
      case LEAD: t = "Guests can start games too, while you do other things"; break;
      case NAME: t = page == SETTINGS ? "What phones see. A new one: everyone has to join again" : "What phones see in their list of Wi-Fi names"; break;
      case LOCKED: t = cfg.pass.length() ? "They type it, or scan the code" : cfg.share ? "Anyone near can join and use your internet" : "Anyone near can join, without a password"; break;
      case PASS: t = cfg.pass + "\nClick to type\nanother one"; break;
      case NEWPASS: t = page == SETTINGS ? "A fresh one. Everyone has to join again" : "A fresh one, easy to read out"; break;
      case TITLE: t = "The first line on their page: " + ui::ascii(s->title); break;
      case HELLO: t = ui::ascii(s->hello); break;
      default: t = "Everyone starts from nothing again";
    }
    art::poster(g, side.rows[sel].icon, side.rows[sel].color, t, false, 4);
  }
  void people(G& g, int x, int y, int w, int r, bool answers = false, uint16_t back = col::bg) {
    int n = 0, i = 0;
    for (auto& p : s->p) n += p.key[0] && (p.here || p.in);
    if (!n) return;
    const int step = min(r * 2 + 4, w / n);
    r = min(r, step / 2);
    for (auto& p : s->p) if (p.key[0] && (p.here || p.in)) face(g, x + r + step * i++, y, r, p, answers ? ready(p) && !p.out : p.here, back);
  }
  void waiting(G& g, int x, int y, uint16_t c) { ui::spinner(g, x + 7, y, 6, c); ui::text(g, phoneN ? "a phone is here, no name yet" : "waiting for a phone", x + 22, y - 8, col::dim); }
  void drawHub(G& g) {
    ui::header(g, ui::ascii(cfg.name), CYAN);
    side.draw(g, sel, 168, 131);
    const uint8_t r = rows[sel];
    if (r == INVITE) ui::qr(g, guest::joinCode(), 197, 26, 106);
    else {
      const int a = r - GAME;
      const bool game = r > GAME && r < GAME + guest::ACTS;
      static String t;
      t = game ? String(ABOUT[a].what) : r == WHO ? String("Names, points, and sending someone away") : r == SETTING ? String("Internet, name, password, welcome") : String("It asks again first");
      art::poster(g, side.rows[sel].icon, side.rows[sel].color, t, game && s->act == a, 3, 104);
      if (game && ABOUT[a].least > 1) ui::text(g, String(ABOUT[a].least) + "+", 310, 34, s->here >= ABOUT[a].least ? col::good : col::dim, 0, ui::R);
      if (game && s->act == a) ui::text(g, "ON NOW", 192, 34, col::good, 0);
    }
    g.drawFastHLine(6, 133, 308, col::panel2);
    if (s->here) people(g, 6, 142, 190, 8); else waiting(g, 6, 142, CYAN);
    const bool net = demo || shared;
    const uint16_t c = net ? col::good : cfg.share ? col::warn : col::dim;
    const int w = ui::text(g, net ? "internet on" : cfg.share ? "internet is off" : "no internet", 314, 135, c, 1, ui::R);
    if (s->here || net) ui::icon(g, art::GLOBE, 314 - w - 11, 143, 13, c, col::bg);
    ui::footer(g, "Choose", r == TURNOFF ? "Turn off" : "Open", "Home", s->act ? "End it" : "");
  }
  void drawJoin(G& g) {
    ui::header(g, ui::ascii(cfg.name), CYAN);
    ui::qr(g, step ? String(guest::URL) : guest::joinCode(), 8, 28, 120);
    for (int i = 0; i < 2; i++) {
      const bool on = i == step;
      g.fillSmoothCircle(150, 36 + i * 19, 8, on ? CYAN : col::panel2, col::bg);
      ui::text(g, String(i + 1), 150, 32 + i * 19, on ? col::bg : col::dim, 0, ui::C);
      ui::text(g, i ? "Open the page" : "Join the Wi-Fi", 164, 28 + i * 19, on ? col::text : col::dim);
    }
    ui::text(g, step ? "IT OFTEN OPENS BY ITSELF" : cfg.pass.length() ? "PASSWORD" : "NO PASSWORD", 142, 70, col::dim, 0);
    const String big = step ? String(guest::URL + 7) : cfg.pass.length() ? cfg.pass : String("Open to all");
    if (ui::textW(g, big, 2) <= 172) ui::text(g, big, 142, 80, col::text, 2);
    else boxed(g, big, 142, 79, 172, 18, col::text);
    const bool net = demo || shared;
    ui::icon(g, art::GLOBE, 149, 109, 14, net ? col::good : cfg.share ? col::warn : col::dim, col::bg);
    ui::text(g, net ? "With internet" : cfg.share ? "No internet right now" : "No internet, just this", 162, 101, net ? col::text : col::dim);
    ui::text(g, "Stays on when you leave", 142, 118, col::dim);
    if (s->here) people(g, 142, 143, 172, 7);
    else { ui::spinner(g, 148, 143, 5, CYAN); ui::text(g, phoneN ? "one is here, no name yet" : "waiting for a phone", 162, 135, col::dim); }
    ui::footer(g, "Step", step ? "Games" : "Next step", "Back");
  }
  void drawRead(G& g) {
    const uint16_t c = LOOKS[guest::DROP].color;
    ui::header(g, "From " + textFrom, c);
    const bool code = step && text.length() <= 180 && ui::qr(g, text, 100, 28, 120);
    if (step && !code) ui::message(g, "Too long for a code", "Phones on this Wi-Fi can copy it\nfrom the page.", c);
    if (!step) {
      textLines = ui::paragraph(g, lined(text), 10, 29, 292, 7, col::text, top);
      if (textLines > 7) { const int th = 120 * 7 / textLines; g.fillRoundRect(SCREEN_W - 7, 28 + (120 - th) * top / (textLines - 7), 3, th, 1, c); }
    }
    ui::footer(g, textLines > 7 && !step ? "Scroll" : "", step ? "Text" : "As a code", "Back");
  }

  // ------------------------------------------------------------ drawing: the activities
  void drawAct(G& g) {
    const uint16_t c = LOOKS[s->act].color;
    const bool game = ABOUT[s->act].game;
    if (game) switch (s->phase) {
      case guest::WAIT: drawWait(g, c); break;
      case guest::READY: drawReady(g, c); break;
      case guest::OVER: drawPodium(g); break;
      default: drawPlay(g, c);
    } else switch (s->act) {
      case guest::BOARD: drawBoard(g, c); break;
      case guest::BUZZER: drawBuzzer(g); break;
      case guest::POLL: drawPoll(g); break;
      case guest::DROP: drawDrop(g, c); break;
      case guest::PARTY: drawParty(g); break;
      default: break;
    }
    String head = ABOUT[s->act].name;
    if (game && s->phase != guest::WAIT && s->phase != guest::OVER && s->round) head = String(s->act == guest::SPY ? "The spy" : s->act == guest::DRAW ? "Drawing" : s->act == guest::RATHER ? "This or that" : s->act == guest::LIKELY ? "Most likely" : head.c_str()) + "  " + String(s->round) + "/" + String(max(s->round, s->rounds));
    ui::header(g, head, c);  // last: rings may run out behind it
    if (!game) return;
    const bool wait = s->phase == guest::WAIT;
    ui::footer(g, wait && s->act == guest::QUIZ ? "Questions" : "", *s->does ? s->does : wait ? "" : s->phase == guest::READY ? "" : "Next", "Menu", wait ? "Lobby" : "Stop");
  }
  void badge(G& g, int x, int y, int r, uint16_t c, bool rings) {
    if (rings) art::ripples(g, x, y, r, r + 24, c);
    g.fillSmoothCircle(x, y, r, ui::blend(col::bg, c, 60), col::bg);
    ui::icon(g, LOOKS[s->act].icon, x, y, r * 4 / 3, c, ui::blend(col::bg, c, 60));
  }
  void ring(G& g, int x, int y, int r, int th, uint16_t c, int digits = 2) {  // the time that is left
    const int n = secs();
    const float all = max<int64_t>(1, s->ends - s->began), f = constrain(left() / all, 0.0f, 1.0f);
    const uint16_t k = n <= 5 && s->phase != guest::READY ? (n % 2 ? col::bad : col::warn) : c;
    g.drawSmoothArc(x, y, r, r - th, 0, 360, col::panel2, col::bg);
    art::arc(g, x, y, r, th, 0, 359 * f, k);
    ui::text(g, n < 100 ? String(n) : String(n / 60) + ":" + (n % 60 < 10 ? "0" : "") + String(n % 60), x, y - (digits == 4 ? 23 : digits == 3 ? 12 : 8), n <= 5 ? k : col::text, digits, ui::C);
  }
  void drawWait(G& g, uint16_t c) {
    const bool ok = !*s->waits;
    badge(g, 62, 77, 36, c, ok);
    boxed(g, ABOUT[s->act].what, 128, 28, 184, 58, col::text);
    if (s->act == guest::QUIZ) {
      g.fillRoundRect(128, 88, 184, 22, 11, col::panel);
      g.fillTriangle(142, 94, 142, 104, 136, 99, c);
      g.fillTriangle(298, 94, 298, 104, 304, 99, c);
      ui::text(g, ui::fit(g, *s->set ? ui::ascii(s->set) : String("All questions"), 140), 220, 91, c, 1, ui::C);
    }
    const float f = (sinf(millis() / 300.0f) + 1) / 2;
    ui::text(g, ok ? "Click to start" : s->waits, 128, s->act == guest::QUIZ ? 113 : 96, ok ? ui::blend(col::text, c, 255 * f) : col::warn, s->act == guest::QUIZ ? 1 : 2);
    if (s->here) people(g, 8, 141, 304, 9); else waiting(g, 8, 141, c);
  }
  void drawReady(G& g, uint16_t c) {
    const int n = min(secs(), 9);
    const float f = 1 - (left() % SEC) / (float)SEC;
    if (s->act == guest::QUICK) boxed(g, "Get your thumb ready. Tap when it turns green!", 20, 116, 280, 34, col::text, ui::C);
    else if (s->act == guest::DRAW && who(s->who)) { const String t = named(s->who) + " draws"; const int w = ui::textW(g, t, 2) + 26; face(g, 160 - w / 2 + 9, 134, 9, *who(s->who)); ui::text(g, t, 160 - w / 2 + 26, 126, col::text, 2); }
    else boxed(g, s->act == guest::TUG ? "Look which team you are in" : s->act == guest::SPY ? "Look at your phone, keep it secret" : "Look at your phone", 10, 120, 300, 28, col::text, ui::C);
    g.drawSmoothArc(160, 72, 42, 36, 0, 360, col::panel2, col::bg);
    art::arc(g, 160, 72, 42, 6, 0, 359 * (1 - f), c);
    ui::text(g, String(max(n, 1)), 160, 50, col::text, 4, ui::C);
  }
  void drawPlay(G& g, uint16_t c) {
    switch (s->act) {
      case guest::QUIZ: return drawQuiz(g, c);
      case guest::SPY: return drawSpy(g, c);
      case guest::DRAW: return drawDraw(g, c);
      case guest::TUG: return drawTug(g, c);
      case guest::QUICK: return drawQuick(g, c);
      case guest::RATHER: return drawRather(g, c);
      default: return drawLikely(g, c);
    }
  }
  int answered(int* of = nullptr) const { int n = 0, all = 0; for (auto& p : s->p) if (p.key[0] && p.in) { all++; n += ready(p); } if (of) *of = all; return n; }
  void corner(G& g, uint16_t c) {  // time, and how many have answered
    int all, n = answered(&all);
    ring(g, 286, 51, 24, 5, c);
    ui::text(g, String(n) + " of " + String(all), 286, 79, n == all ? col::good : col::dim, 0, ui::C);
  }
  void drawQuiz(G& g, uint16_t c) {
    const bool show = s->phase == guest::SHOW;
    boxed(g, ui::ascii(s->question), 8, 27, 244, show ? 40 : 61, col::text);
    int fast = -1, all = 0;
    for (int i = 0; i < guest::PLAYERS; i++) if (who(i) && s->p[i].in) { all++; if (s->p[i].pick == s->right && (fast < 0 || s->p[i].ms < s->p[fast].ms)) fast = i; }
    if (!show) corner(g, c);
    else {
      ui::text(g, String(s->right >= 0 ? s->count[s->right] : 0), 286, 30, col::good, 3, ui::C);
      ui::text(g, "of " + String(all) + " right", 286, 58, col::dim, 0, ui::C);
      if (fast >= 0) { face(g, 17, 78, 8, s->p[fast]); ui::text(g, ui::fit(g, named(fast) + " was fastest, " + String(s->p[fast].ms / 1000.0f, 1) + " s", 270), 31, 70, col::text); }
      else ui::text(g, "Nobody got this one", 8, 70, col::dim);
    }
    for (int i = 0; i < 4; i++) {
      const int x = 6 + i % 2 * 156, y = 90 + i / 2 * 30;
      const bool right = show && i == s->right;
      const uint16_t k = tint(i), back = show ? ui::blend(col::bg, right ? col::good : k, right ? 90 : 26) : ui::blend(col::panel, k, 55);
      g.fillRoundRect(x, y, 152, 28, 6, back);
      if (show) { ui::ease(share[i], all ? s->count[i] / (float)all : 0, 160); const int w = 116 * share[i]; if (w > 3) g.fillRoundRect(x + 29, y + 22, w, 3, 1, right ? col::good : ui::blend(col::bg, k, 150)); }
      if (right) check(g, x + 14, y + 13, col::good); else { g.fillRoundRect(x + 5, y + 5, 18, 18, 5, show ? ui::blend(col::bg, k, 120) : k); ui::text(g, String((char)('A' + i)), x + 15, y + 6, col::bg, 1, ui::C); }
      boxed(g, ui::ascii(s->options[i]), x + 29, y + (show ? 0 : 1), show ? 100 : 119, show ? 22 : 26, show && !right ? col::dim : col::text, ui::L, 1);
      if (show && s->count[i]) ui::text(g, String(s->count[i]), x + 146, y + 4, right ? col::good : col::dim, 1, ui::R);
    }
  }
  void drawSpy(G& g, uint16_t c) {
    if (s->phase != guest::SHOW) {
      const bool talk = s->phase == guest::TALK;
      g.fillSmoothCircle(58, 70, 32, ui::blend(col::bg, c, 60), col::bg);
      ui::icon(g, art::MASK, 58, 70, 44, c, ui::blend(col::bg, c, 60));
      const float all = max<int64_t>(1, s->ends - s->began);
      const int n = secs();
      const uint16_t k = n <= 10 ? col::bad : c;
      g.drawSmoothArc(58, 70, 42, 37, 0, 360, col::panel2, col::bg);
      art::arc(g, 58, 70, 42, 5, 0, 359 * min(1.0f, left() / all), k);
      ui::text(g, String(n / 60) + ":" + (n % 60 < 10 ? "0" : "") + String(n % 60), 270, 101, n <= 10 ? k : col::text, 3, ui::C);
      if (talk) {
        if (who(s->first)) { face(g, 129, 38, 10, s->p[s->first]); ui::text(g, ui::fit(g, named(s->first) + " starts", 168, 2), 146, 30, col::text, 2); }
        ui::paragraph(g, "Everyone says one thing about the word. Who only pretends to know it?", 118, 53, 196, 3, col::dim);
      } else {
        ui::text(g, "Who is the spy?", 118, 30, col::text, 2);
        ui::paragraph(g, "Vote on your phone for the one who does not know the word.", 118, 53, 196, 3, col::dim);
        int of, v = answered(&of);
        ui::text(g, String(v) + " of " + String(of) + " voted", 118, 109, v == of ? col::good : col::text);
      }
      return people(g, 8, 140, 304, 9, !talk);
    }
    const guest::Player* p = who(s->who);
    art::burst(g, 58, 74, 36, 60, millis() - phaseAt, 900, c);
    if (p) face(g, 58, 74, 34, *p); else g.fillSmoothCircle(58, 74, 34, col::panel2, col::bg);
    g.fillSmoothCircle(86, 100, 14, col::bg, col::bg);
    ui::icon(g, art::MASK, 86, 100, 22, c, col::bg);
    boxed(g, p ? named(s->who) : String("The spy"), 118, 27, 196, 28, p ? tint(p->color) : col::text, ui::L, 3);
    ui::text(g, s->gone ? "left, so nobody gets points" : "was the spy", 118, 56, col::dim);
    ui::text(g, "THE WORD", 118, 78, col::dim, 0);
    boxed(g, ui::ascii(s->word), 118, 86, 196, 22, col::text);
    const uint16_t k = s->caught ? col::good : col::warn;
    g.fillRoundRect(6, 126, 308, 23, 6, ui::blend(col::bg, k, 60));
    ui::text(g, s->gone ? "Next round" : s->caught ? "The group found the spy" : "The spy got away: 3 points", 160, 129, k, 1, ui::C);
  }
  void ink() {  // the new dots go into the picture, 240 x 180 made 160 x 120
    if (!paper) {
      paper = new G(nullptr);
      paper->setColorDepth(16);
      if (!paper->createSprite(160, 120)) { delete paper; paper = nullptr; return; }
      paperId = ~s->inkId;
    }
    guest::Dot dots[400];
    for (int go = 0; go < 4; go++) {
      int n;
      {
        guest::Lock l;
        const State& g = *guest::st();
        if (g.inkId != paperId || g.inkN < paperN) { paperId = g.inkId; paperN = 0; penX = -1; pen = HOST; paper->fillSprite(paperColor()); }
        n = min(400, g.inkN - paperN);
        memcpy(dots, g.ink + paperN, n * sizeof *dots);
      }
      paperN += n;
      for (int i = 0; i < n; i++) {
        if (dots[i].x == 255) { pen = dots[i].y; penX = -1; continue; }
        const int x = dots[i].x * 2 / 3, y = dots[i].y * 2 / 3;
        if (penX < 0) paper->fillSmoothCircle(x, y, 1, tint(pen));
        else paper->drawWideLine(penX, penY, x, y, 3, tint(pen));
        penX = x; penY = y;
      }
      if (n < 400) return;
    }
  }
  void drawDraw(G& g, uint16_t c) {
    const bool show = s->phase == guest::SHOW;
    ink();
    g.drawRoundRect(3, 27, 164, 124, 4, show ? col::good : col::line);
    if (paper) paper->pushToSprite(&g, 5, 29);
    if (paper && !paperN) ui::text(g, "the drawing comes here", 85, 81, col::dim, 1, ui::C);
    const guest::Player* p = who(s->who);
    if (p) { face(g, 183, 39, 10, *p); ui::text(g, ui::fit(g, named(s->who), 76), 198, 28, col::text); ui::text(g, "draws", 198, 44, col::dim, 0); }
    if (!show) ring(g, 296, 42, 17, 4, c, 1);
    ui::text(g, *s->hint ? ui::ascii(s->hint) : String(""), 173, 58, c, 0);
    if (show) boxed(g, ui::ascii(s->word), 173, 66, 142, 24, col::good);
    else boxed(g, s->mask, 173, 66, 142, 22, col::text);
    int y = 92;
    for (int pass = 0; pass < 2; pass++) for (int i = pass ? s->guessN - 1 : 0; pass ? i >= 0 : i < guest::PLAYERS; pass ? i-- : i++) {
      if (y > 134) return;
      if (!pass) {
        if (i == s->who || !who(i) || s->p[i].ms < 0) continue;
        face(g, 180, y + 8, 7, s->p[i]);
        ui::text(g, ui::fit(g, named(i), 84), 192, y, col::good);
        if (show) ui::text(g, "+" + String(s->p[i].gain), 314, y, col::good, 1, ui::R); else check(g, 305, y + 8, col::good);
      } else {
        const auto& q = s->guesses[i];
        if (show || !who(q.who)) continue;
        g.fillSmoothCircle(180, y + 8, 3, tint(s->p[q.who].color), col::bg);
        ui::text(g, ui::fit(g, ui::ascii(q.text) + "?", 120), 192, y, col::dim);
      }
      y += 19;
    }
    if (y == 92) ui::paragraph(g, show ? "Nobody knew it this time" : "Type what you see on your phone", 173, y, 142, 2, col::dim);
  }
  void drawTug(G& g, uint16_t c) {
    const bool show = s->phase == guest::SHOW;
    ui::ease(rope, s->rope, 110);
    const float t = millis() / 1000.0f, mid = 160 + rope * 0.55f;
    String names[2];
    int n[2] = {};
    for (auto& p : s->p) if (p.key[0] && p.in) { names[p.team & 1] += (n[p.team & 1]++ ? ", " : "") + ui::ascii(p.name); }
    for (int k = 0; k < 2; k++) {
      const int x = k ? 212 : 6;
      g.fillRoundRect(x, 27, 102, 38, 6, ui::blend(col::bg, team(k), show && s->won == k ? 110 : 45));
      boxed(g, names[k], x + 6, 29, 90, 34, col::text, ui::C, 1);
      const int d = k ? 1 : -1;
      for (int i = 0; i < min(max(n[k], 1), 4); i++) {
        const float hop = show && s->won == k ? fabsf(sinf(t * 6 + i)) * 7 : 0, sway = show ? 0 : sinf(t * 7 + i * 1.3f + k) * 2;
        puller(g, mid + d * (34 + i * 25) + sway, 122 - hop, show && s->won == !k ? -d : d, team(k));
      }
    }
    ui::text(g, String(s->wins[0]) + " : " + String(s->wins[1]), 160, 27, col::text, 3, ui::C);
    g.drawWideLine(max(6.0f, mid - 118), 104, min(314.0f, mid + 118), 104, 3, rgb(214, 170, 110), col::bg);
    g.drawFastHLine(6, 124, 308, col::line);
    for (int x : {105, 160, 215}) g.fillRect(x - 1, 121, 3, 6, x == 160 ? col::dim : team(x > 160));
    g.fillTriangle(mid - 5, 106, mid + 5, 106, mid, 117, c);
    g.fillRoundRect(6, 133, 308, 14, 7, col::panel);
    const int w = fabsf(rope) * 1.52f;
    if (w > 1) g.fillRoundRect(rope < 0 ? 160 - w : 160, 133, w, 14, 5, team(rope > 0));
    g.drawFastVLine(160, 131, 18, col::text);
    if (show) ui::text(g, s->won < 0 ? "Nobody!" : String(TEAMS[s->won]) + " wins!", 160, 67, s->won < 0 ? col::text : team(s->won), 2, ui::C);
    else ui::text(g, String(secs()), 160, 54, secs() <= 5 ? col::bad : col::dim, 2, ui::C);
  }
  void drawQuick(G& g, uint16_t c) {
    int8_t r[guest::PLAYERS];
    int n = 0, early = 0;
    for (int i = 0; i < guest::PLAYERS; i++) if (who(i) && s->p[i].in) { if (s->p[i].ms >= 0) r[n++] = i; early += s->p[i].out; }
    std::sort(r, r + n, [&](int8_t a, int8_t b) { return s->p[a].ms < s->p[b].ms; });
    if (s->phase == guest::PLAY) {
      const bool go = green();
      const uint16_t back = go ? rgb(34, 197, 94) : rgb(120, 22, 30);
      g.fillRect(0, ui::HEAD, SCREEN_W, ui::BOTTOM + 2 - ui::HEAD, back);
      if (go) for (int k = 0; k < 3; k++) { const float f = fmodf(millis() / 700.0f + k / 3.0f, 1); g.setViewport(0, ui::HEAD, SCREEN_W, 128, false); g.drawSmoothArc(160, 74, 30 + 130 * f, 24 + 130 * f, 0, 360, ui::blend(back, col::text, 130 * (1 - f)), back); g.resetViewport(); }
      ui::text(g, go ? "TAP!" : "Wait for green ...", 160, go ? 58 : 62, go ? col::bg : rgb(255, 190, 190), 3, ui::C);
      if (go && n) ui::text(g, named(r[0]) + "  " + String(s->p[r[0]].ms) + " ms", 160, 96, col::bg, 2, ui::C);
      if (!go) ui::text(g, early ? String(early) + " too early" : String("Too early is out"), 160, 94, rgb(255, 150, 150), 1, ui::C);
      return people(g, 8, 138, 304, 9, true, back);
    }
    if (!n) return ui::message(g, "Nobody!", early ? "Everyone was too early." : "Nobody tapped in time.", c);
    for (int i = 0; i < min(n, 5); i++) {
      const int y = 28 + i * 24;
      const auto& p = s->p[r[i]];
      g.fillRoundRect(6, y, 308, 22, 6, i ? col::panel : ui::blend(col::panel, tint(p.color), 90));
      face(g, 20, y + 11, 9, p, true, i ? col::panel : ui::blend(col::panel, tint(p.color), 90));
      ui::text(g, ui::fit(g, named(r[i]), 130), 38, y + 3, col::text);
      ui::text(g, String(p.ms) + " ms", 250, y + 3, i ? col::dim : col::text, 1, ui::R);
      ui::text(g, "+" + String(p.gain), 304, y + 3, col::good, 1, ui::R);
    }
    if (n < 5 && early) ui::text(g, String(early) + (early == 1 ? " was" : " were") + " too early", 12, 31 + n * 24, col::bad);
  }
  void drawRather(G& g, uint16_t c) {
    const bool show = s->phase == guest::SHOW;
    const int all = s->count[0] + s->count[1];
    for (int i = 0; i < 2; i++) {
      const int x = i ? 163 : 6, tx = i ? 187 : 11;
      const uint16_t k = tint(i);
      const bool win = show && s->count[i] > s->count[!i];
      g.fillRoundRect(x, 27, 151, 104, 8, ui::blend(col::bg, k, show && !win ? 30 : 60));
      ui::ease(share[i], show && all ? s->count[i] / (float)all : 0, 220);
      const int h = 104 * share[i];
      if (h > 10) g.fillRoundRect(x, 131 - h, 151, h, 8, ui::blend(col::bg, k, win ? 140 : 80));
      boxed(g, ui::ascii(s->options[i]), tx, 31, 122, show ? 60 : 96, col::text, ui::C);
      if (show) ui::text(g, String(all ? (s->count[i] * 200 + all) / (2 * all) : 0) + "%", tx + 61, 98, col::text, 3, ui::C);
    }
    g.fillSmoothCircle(160, 78, 23, col::bg, col::bg);
    if (show) ui::text(g, "or", 160, 70, col::dim, 1, ui::C); else ring(g, 160, 78, 20, 4, c);
    people(g, 8, 141, 304, 8, !show);
  }
  void drawLikely(G& g, uint16_t c) {
    const bool show = s->phase == guest::SHOW;
    boxed(g, ui::ascii(s->question), 8, 27, show ? 304 : 244, show ? 40 : 61, col::text);
    if (!show) {
      corner(g, c);
      int n = 0, i = 0;
      for (auto& p : s->p) n += p.key[0] && p.here;
      const int per = n > 8 ? 8 : max(n, 1), step = 304 / per;
      for (auto& p : s->p) if (p.key[0] && p.here) {
        const int x = 8 + step / 2 + i % per * step, y = n > 8 ? 101 + i / per * 30 : 106;
        face(g, x, y, n > 8 ? 12 : 16, p, ready(p));
        if (n <= 8) ui::text(g, ui::fit(g, ui::ascii(p.name), step - 4), x, 127, ready(p) ? col::text : col::dim, 1, ui::C);
        i++;
      }
      return;
    }
    int8_t r[guest::PLAYERS];
    int n = 0;
    for (int i = 0; i < guest::PLAYERS; i++) if (who(i) && s->count[i]) r[n++] = i;
    std::stable_sort(r, r + n, [&](int8_t a, int8_t b) { return s->count[a] > s->count[b]; });
    if (!n) return ui::text(g, "Nobody voted", 160, 96, col::dim, 2, ui::C), void();
    for (int i = 0; i < min(n, 3); i++) {
      const int y = 72 + i * 26, most = s->count[r[0]];
      const auto& p = s->p[r[i]];
      const bool top = s->count[r[i]] == most;
      ui::ease(share[i], s->count[r[i]] / (float)most, 200);
      g.fillRoundRect(32, y, 282, 24, 6, col::panel);
      if (share[i] > 0.03f) g.fillRoundRect(32, y, 282 * share[i], 24, 6, ui::blend(col::panel, tint(p.color), top ? 150 : 80));
      face(g, 18, y + 12, 11, p);
      ui::text(g, ui::fit(g, named(r[i]), 150, 2), 42, y + 4, col::text, 2);
      if (top) ui::icon(g, art::CROWN, 268, y + 12, 18, AMBER, ui::blend(col::panel, tint(p.color), 150));
      ui::text(g, String(s->count[r[i]]), 306, y + 4, col::text, 2, ui::R);
    }
  }
  void drawPodium(G& g) {
    const uint32_t t = demo ? 9000 : millis() - phaseAt;
    confetti(g, millis());
    const int n = s->ranked, mid = n > 3 ? 104 : 160;
    static const int DX[] = {0, -66, 66}, H[] = {58, 42, 28};
    static const uint16_t METAL[] = {rgb(250, 204, 21), rgb(203, 213, 225), rgb(217, 140, 80)};
    if (!n) return ui::message(g, "That was it", "Nobody has points.", AMBER);
    for (int i = min(n, 3) - 1; i >= 0; i--) {
      const auto& p = s->p[s->rank[i]];
      const int x = mid + DX[i];
      const float f = constrain(((int)t - (2 - i) * 450) / 420.0f, 0.0f, 1.0f), e = 1 - (1 - f) * (1 - f);
      const int h = H[i] * e, y = 151 - h;
      if (h < 2) continue;
      g.fillRoundRect(x - 31, y, 62, h + 1, 4, ui::blend(col::bg, METAL[i], 200));
      if (f < 1) continue;
      const int bob = i || t > 9500 ? 0 : fabsf(sinf(millis() / 220.0f)) * 4;
      face(g, x, y - 16 - bob, 14, p);
      if (!i && p.score) ui::icon(g, art::CROWN, x, y - 39 - bob, 20, METAL[0], col::bg);
      ui::text(g, ui::fit(g, ui::ascii(p.name), 58), x, y + 3, col::bg, 1, ui::C);
      ui::text(g, String(p.score), x, y + (i == 2 ? 19 : 20), col::bg, i == 2 ? 0 : 1, ui::C);
    }
    for (int i = 3; i < min(n, 8); i++) {
      const auto& p = s->p[s->rank[i]];
      const int y = 28 + (i - 3) * 24;
      g.fillRoundRect(206, y, 108, 22, 6, col::panel);
      ui::text(g, String(i + 1), 219, y + 3, col::dim, 1, ui::R);
      g.fillRoundRect(223, y + 5, 3, 12, 1, tint(p.color));
      const int w = ui::text(g, String(p.score), 308, y + 3, col::dim, 1, ui::R);
      ui::text(g, ui::fit(g, ui::ascii(p.name), 74 - w), 231, y + 3, col::text);
    }
  }
  void drawBoard(G& g, uint16_t c) {
    if (!s->noteN) {
      ui::message(g, "No notes yet", "Notes from the phones show up here.\nClick to write the first one yourself.", c);
      return ui::footer(g, "", "Write", "Menu");
    }
    const auto& n = s->note;
    const uint16_t k = tint(n.color), page_ = ui::blend(col::panel, k, 45);
    const int x = 10 + slideIn * 320;
    g.fillRoundRect(16, 33, 296, 96, 8, col::panel);  // the notes behind it
    g.fillRoundRect(x, 29, 300, 97, 8, page_);
    g.fillRoundRect(x, 29, 5, 97, 2, k);
    ui::text(g, ui::fit(g, ui::ascii(n.name), 190, 2), x + 14, 33, k, 2);
    const uint32_t m = max<int64_t>(0, now() - n.at) / (60 * SEC);
    if (n.at) ui::text(g, m < 1 ? String("just now") : m < 60 ? String(m) + " min ago" : String(m / 60) + " h ago", x + 292, 38, col::dim, 0, ui::R);
    const String t = ui::ascii(n.text);
    if (t.length() < 60) boxed(g, t, x + 14, 53, 278, 70, col::text, ui::L, 3); else ui::paragraph(g, t, x + 14, 53, 278, 4, col::text);
    const int dots = s->noteN, w = min(8, 280 / dots);
    for (int i = 0; i < dots; i++) g.fillRoundRect(160 - dots * w / 2 + i * w, 138, w - 3, 5, 2, i == at ? k : col::panel2);
    ui::footer(g, "Flip", "Write", "Menu", "Remove");
  }
  void drawDrop(G& g, uint16_t c) {
    if (!s->textN) { ui::message(g, "Nothing here yet", "Links and texts from the phones land here.\nEveryone on this Wi-Fi can read them.", c); return ui::footer(g, "", "", "Menu"); }
    at = constrain(at, 0, s->textN - 1);
    const int from = constrain(at - 2, 0, max(0, s->textN - 4));
    for (int k = from; k < min(from + 4, s->textN); k++) {
      char start[90], name[17];
      { guest::Lock l; const auto& t = guest::st()->texts[constrain(s->textN - 1 - k, 0, guest::TEXTS - 1)]; guest::copy(start, sizeof start, t.data); memcpy(name, t.name, sizeof name); }
      const int y = 28 + (k - from) * 30;
      const uint16_t back = k == at ? ui::blend(col::panel, c, 80) : col::panel;
      g.fillRoundRect(6, y, 308, 28, 6, back);
      if (k == at) g.fillRoundRect(6, y, 4, 28, 2, c);
      const int w = ui::text(g, ui::fit(g, ui::ascii(name), 90), 306, y + 6, k == at ? c : col::dim, 1, ui::R);
      ui::text(g, ui::fit(g, ui::ascii(start), 274 - w), 18, y + 6, k == at ? col::text : ui::blend(col::dim, col::text, 120));
    }
    ui::footer(g, "Choose", "Read", "Menu", "Remove");
  }
  void drawBuzzer(G& g) {
    constexpr int X = 74, Y = 84;
    const guest::Player* p = s->buzzN ? who(s->order[0]) : nullptr;
    const bool open = s->armed && !s->buzzN;
    const uint16_t k = p ? tint(p->color) : open ? col::good : col::panel2;
    if (open) art::ripples(g, X, Y, 38, 66, k, 2, 1000);
    if (p) art::burst(g, X, Y, 40, 74, millis() - flashAt, 700, k);
    g.fillSmoothCircle(X, Y + 4, 40, ui::blend(col::bg, k, 90), col::bg);
    g.fillSmoothCircle(X, Y - 1, 40, k, col::bg);
    if (p) ui::icon(g, Icon::Star, X, Y - 1, 40, col::bg, k);
    else ui::text(g, open ? "GO!" : "READY", X, Y - (open ? 13 : 9), open ? col::bg : col::text, open ? 3 : 2, ui::C);
    if (p) {
      ui::text(g, ui::fit(g, named(s->order[0]), 164, 3), 148, 30, k, 3);
      ui::text(g, "was first", 148, 58, col::dim);
      for (int i = 1; i < min(s->buzzN, 4); i++) {
        if (!who(s->order[i])) continue;
        const int y = 82 + (i - 1) * 21;
        g.fillSmoothCircle(156, y + 8, 4, tint(s->p[s->order[i]].color), col::bg);
        ui::text(g, ui::fit(g, named(s->order[i]), 84), 168, y, col::text);
        ui::text(g, "+" + String(s->late[i] / 1000.0f, 2) + " s", 312, y, col::dim, 1, ui::R);
      }
      return ui::footer(g, "", "Right", "Menu", "Wrong");
    }
    if (!s->ranked) ui::paragraph(g, "Nobody is playing yet. When the phones are here, ask your question out loud and open the buzzers.", 148, 30, 164, 6, col::dim);
    else ui::text(g, open ? "WHO IS FIRST?" : "POINTS", 148, 30, col::dim, 0);
    for (int i = 0; i < min(s->ranked, 5); i++) {
      const auto& q = s->p[s->rank[i]];
      const int y = 41 + i * 21;
      g.fillRoundRect(148, y, 166, 19, 5, col::panel);
      g.fillRoundRect(148, y, 4, 19, 2, tint(q.color));
      ui::text(g, ui::fit(g, ui::ascii(q.name), 110), 160, y + 1, q.out ? col::dim : col::text);
      ui::text(g, String(q.score), 306, y + 1, tint(q.color), 1, ui::R);
    }
    ui::footer(g, "", open ? "Close" : "Open buzzers", "Menu", open ? "" : "Zero");
  }
  void drawPoll(G& g) {
    int all = 0, best = 0;
    for (int i = 0; i < s->optionN; i++) { all += s->count[i]; best = max(best, (int)s->count[i]); }
    boxed(g, ui::ascii(s->question), 8, 26, 304, 22, col::text);
    const int h = s->optionN > 3 ? 22 : 26;
    for (int i = 0; i < s->optionN; i++) {
      const int v = s->count[i], y = 50 + i * (h + 2);
      const uint16_t k = tint(i);
      ui::ease(share[i], all ? v / (float)all : 0, 160);
      g.fillRoundRect(8, y, 304, h, 5, col::panel);
      if (share[i] > 0.01f) g.fillRoundRect(8, y, max(8, (int)(304 * share[i])), h, 5, ui::blend(col::panel, k, v == best ? 150 : 90));
      g.fillRoundRect(8, y, 4, h, 2, k);
      ui::text(g, ui::fit(g, ui::ascii(s->options[i]), 230), 20, y + h / 2 - 8);
      ui::text(g, String(v), 304, y + h / 2 - 8, v && v == best ? col::text : col::dim, 1, ui::R);
    }
    if (s->optionN < 4) ui::text(g, all ? String(all) + (all == 1 ? " vote" : " votes") : String("Waiting for the first vote"), 8, 134, col::dim);
    if (s->optionN < 4) people(g, 190, 142, 122, 7, true);
    ui::footer(g, "", "New vote", "Menu", "Edit");
  }
  void drawParty(G& g) {
    const uint32_t t = millis(), age = t - flashAt;
    const uint16_t c = s->light >= 0 ? hue(s->light) : LOOKS[guest::PARTY].color;
    g.setViewport(0, ui::HEAD, SCREEN_W, 108, false);
    for (int i = 5; i; i--) g.fillSmoothCircle(160, 76, 26 + i * 18, ui::blend(col::bg, c, (6 - i) * 14), i == 5 ? col::bg : ui::blend(col::bg, c, (5 - i) * 14));
    g.resetViewport();
    for (int i = 0; i < 8; i++) {
      const int k = 9 + (sinf(t / 260.0f + i * 0.8f) + 1) * 2 + (age < 400 ? (400 - age) / 80 : 0);
      g.fillSmoothCircle(art::px(160, 92, i * 45 + 22), art::py(76, 38, i * 45 + 22), k / 2, c);
    }
    for (int i = 0; i < 9; i++) {
      const int h = 8 + 22 * fabsf(sinf(t / (170.0f + i * 23) + i * 1.7f)) + (age < 500 ? (500 - age) / 40 : 0);
      g.fillRoundRect(125 + i * 8, 76 - h / 2, 5, h, 2, col::text);
    }
    String a = s->light < 0 ? String("Pick a color on your phone") : (s->lightBy >= 0 ? named(s->lightBy) : String("The host")) + " chose this color";
    if (s->sound >= 0) a = (s->soundBy >= 0 ? named(s->soundBy) : String("The host")) + " played " + guest::SOUNDS[s->sound & 7];
    ui::text(g, a, 160, 132, col::text, 1, ui::C);
    ui::footer(g, "Color", "Sound", "Menu", "Lobby");
  }

  // ------------------------------------------------------------ commands
  const char* help() override {
    return "status | on [name][<TAB>password, or open] | off | share on|off | lead on|off (guests may start games) | open <lobby|board|buzzer|poll|drop|quiz|spy|draw|tug|quick|rather|likely|party> | "
           "press (start, show the answer, next round, open or close the buzzers) | stop | right | wrong (buzzer) | people | notes | text <n> | say <text> | ask <question>|<answer>|<answer>.. | quiz [set] | "
           "quiz save <json> (own questions: [{\"q\":\"\",\"a\":[\"right\",\"wrong\",\"wrong\",\"wrong\"]}]) | kick <n> | clear <notes|texts|points> | preview <n>. All of it works while another app is open, and the network stays on until off";
  }
  void status() {
    const guest::Setup c = guest::setup();
    const bool on = guest::on(), net = guest::internet();
    const int n = guest::phones();
    JsonDocument d;
    d["ok"] = true; d["on"] = on; d["name"] = c.name; d["password"] = c.pass; d["share"] = c.share; d["internet"] = net; d["lead"] = c.lead; d["phones"] = n;
    if (on) d["url"] = guest::URL;
    if (guest::quizProblem().length()) d["quizProblem"] = guest::quizProblem();
    {
      guest::Lock l;
      State& g = *guest::st();  // not const: the reply would keep pointers to const text and read them after the lock
      d["people"].to<JsonArray>();
      for (auto& p : g.players) if (on && p.here) { JsonObject o = d["people"].add<JsonObject>(); o["name"] = p.name; o["score"] = p.score; }
      d["act"] = ABOUT[g.act].id; d["title"] = ABOUT[g.act].name;
      if (ABOUT[g.act].game) { d["phase"] = PHASES[g.phase]; if (g.round) { d["round"] = g.round; d["rounds"] = g.rounds; } }
      if (*guest::pressDoes(g)) d["does"] = guest::pressDoes(g);
      if (*guest::waitsFor(g)) d["needs"] = guest::waitsFor(g);
      if (g.act == guest::QUIZ) { d["set"] = g.set; const char* names[16]; const int k = guest::quizSets(names, 16); for (int i = 0; i < k; i++) d["sets"].add(names[i]); }
      if (g.act == guest::POLL) { d["question"] = g.question; for (int i = 0; i < g.optionN; i++) { JsonObject o = d["answers"].add<JsonObject>(); o["text"] = g.options[i]; o["votes"] = guest::votes(g, i); } }
      if (g.act == guest::BUZZER) { d["buzzers"] = g.armed && !g.buzzN ? "open" : g.buzzN ? "pressed" : "closed"; if (g.buzzN) d["first"] = g.players[g.order[0]].name; }
      d["notes"] = g.noteN; d["texts"] = g.textN;
    }
    cmd::reply(d);
  }
  bool command(const String& verb, const String& args) override {
    static const char* const KNOWN[] = {"status", "on", "off", "share", "lead", "open", "press", "stop", "right", "wrong", "people", "notes", "text", "say", "ask", "quiz", "kick", "clear", "preview"};
    bool known = false;
    for (auto k : KNOWN) known |= verb == k;
    if (!known) return false;
    const bool shown = isOpen(this) && s;
    if (!guest::st()) { cmd::error("not enough memory"); return true; }
    auto no = [](const String& why) { cmd::error(why); return true; };
    if (verb == "preview") return shown ? fake(args.toInt()) : no("open guests first");
    if (demo) endDemo();
    if (verb == "status") { status(); return true; }
    if (verb == "on") {
      guest::Setup c = guest::setup();
      const int t = args.indexOf('\t');
      const String name = clean(t < 0 ? args : args.substring(0, t), 31), pass = t < 0 ? String() : clean(args.substring(t + 1), 63);
      if (t >= 0 && pass.length() && pass != "open" && pass.length() < 8) return no("a password has at least 8 characters. Say open for none");
      if (name.length()) c.name = name;
      if (t >= 0) c.pass = pass == "open" ? String() : pass;
      if (name.length() || t >= 0) guest::setSetup(c);
      String why;
      if (!guest::on() && !(shown ? turnOn(&why) : guest::open(&why))) return no(why.length() ? why : String("it did not start, try again"));
      slowAt = 0;
      status();
      return true;
    }
    if (verb == "off") {
      if (!guest::on()) return no("it is not on");
      guest::close();
      if (shown) { slowAt = 0; look(); hubSel = 0; page = PEOPLE; go(HUB); }
      cmd::ok();
      return true;
    }
    if (verb == "share" || verb == "lead") {
      if (args != "on" && args != "off") return no(verb + " takes on or off");
      guest::Setup c = guest::setup();
      if (verb == "share" && args == "on" && !settings.ssid.length()) return no("set up the home Wi-Fi first");
      (verb == "share" ? c.share : c.lead) = args == "on";
      guest::setSetup(c);
      slowAt = 0;
      cmd::ok();
      return true;
    }
    if (verb == "quiz" && args.startsWith("save")) {
      String why, json = args.substring(4);
      json.trim();
      if (!guest::saveQuiz(json, why)) return no(why.length() ? why : String("those questions could not be read"));
      cmd::ok();
      return true;
    }
    if (verb == "notes" || verb == "people" || verb == "text") {
      JsonDocument d;
      d["ok"] = true;
      const auto phones = verb == "people" ? guest::list() : std::vector<guest::Phone>();
      {
        guest::Lock l;
        State& g = *guest::st();  // not const, see status()
        if (verb == "notes") {
          d["notes"].to<JsonArray>(); d["texts"].to<JsonArray>();
          for (int i = 0; i < g.noteN; i++) { JsonObject o = d["notes"].add<JsonObject>(); o["from"] = g.notes[i].name; o["text"] = g.notes[i].text; }
          for (int i = 0; i < g.textN; i++) { JsonObject o = d["texts"].add<JsonObject>(); o["n"] = i + 1; o["from"] = g.texts[i].name; o["size"] = g.texts[i].len; char t[81]; guest::copy(t, sizeof t, g.texts[i].data); o["start"] = t; }
        } else if (verb == "text") {
          const int i = args.toInt() - 1;
          if (i >= 0 && i < g.textN) { d["from"] = g.texts[i].name; d["text"] = g.texts[i].data; } else d.clear();
        } else {
          d["phones"] = phones.size();
          d["people"].to<JsonArray>();
          for (int i = 0; i < guest::PLAYERS; i++) if (g.players[i].key[0]) {
            auto& p = g.players[i];
            JsonObject o = d["people"].add<JsonObject>();
            o["n"] = i + 1; o["name"] = p.name; o["here"] = p.here; o["score"] = p.score;
            if (p.wish > 0 && p.wish < guest::ACTS) o["wants"] = ABOUT[p.wish].name;
            for (auto& f : phones) if (f.ip == p.ip && p.ip) o["signal"] = f.rssi;
          }
        }
      }
      if (d.isNull()) return no("no text with that number, see guests notes");
      cmd::reply(d);
      return true;
    }
    if (verb == "say") {
      if (!args.length()) return no("use: say <text>");
      with([&](State& g) { guest::addNote(g, now(), "Host", args.c_str(), HOST); at = g.noteN - 1; }, true);
      cmd::ok();
      return true;
    }
    if (verb == "clear") {
      if (args != "notes" && args != "texts" && args != "points") return no("clear takes notes, texts or points");
      with([&](State& g) { if (args == "notes") g.noteN = 0; else if (args == "texts") g.textN = 0; else guest::clearScores(g); g.version++; }, args != "points");
      cmd::ok();
      return true;
    }
    if (verb == "kick") {
      const int i = args.toInt() - 1;
      bool ok = false;
      with([&](State& g) { if (i >= 0 && i < guest::PLAYERS && g.players[i].key[0]) { guest::kick(g, i); ok = true; } });
      if (!ok) return no("nobody with that number, see guests people");
      cmd::ok();
      return true;
    }
    if (!guest::on()) return no("turn it on first: guests on");
    if (verb == "stop") with([](State& g) { guest::stop(g); });
    else if (verb == "right" || verb == "wrong") {
      int i = -1;
      bool ok = false;
      with([&](State& g) { ok = g.act == guest::BUZZER && g.buzzN; if (ok) i = guest::judge(g, verb == "right"); });
      if (!ok) return no("nobody has pressed a buzzer yet");
    } else if (verb == "press") {
      String why;
      with([&](State& g) { if (!*guest::pressDoes(g)) why = *guest::waitsFor(g) ? guest::waitsFor(g) : "nothing to press right now"; else guest::press(g, now()); });
      if (why.length()) return no(why);
    } else if (verb == "open" || verb == "quiz") {
      int a = verb == "quiz" ? guest::QUIZ : -1;
      for (int i = 0; i < guest::ACTS && verb == "open"; i++) if (args == ABOUT[i].id) a = i;
      if (a < 0) return no("open takes: lobby, board, buzzer, poll, drop, quiz, spy, draw, tug, quick, rather, likely or party");
      if (verb == "quiz" && args.length()) {
        bool ok = args == "all";
        with([&](State& g) {
          const char* names[16];
          const int n = guest::quizSets(names, 16);
          const char* set = "";
          for (int i = 0; i < n; i++) if (args == names[i]) { set = names[i]; ok = true; }
          if (ok) { guest::show(g, guest::QUIZ); guest::stop(g); guest::copy(g.set, sizeof g.set, set); g.version++; }
        });
        if (!ok) return no("no set with that name, see sets in guests status while the quiz is open");
      }
      if (shown) { entry = ui::TextEntry(); look(); start((Act)a); } else with([&](State& g) { guest::show(g, (Act)a); });
    } else if (verb == "ask") {
      std::vector<String> p;
      for (int from = 0; from <= (int)args.length();) { int i = args.indexOf('|', from); if (i < 0) i = args.length(); const String t = clean(args.substring(from, i), 160); if (t.length()) p.push_back(t); from = i + 1; }
      if (p.size() == 1) { p.push_back("Yes"); p.push_back("No"); }
      if (p.size() < 3 || p.size() > 5) return no("use: ask <question>|<answer>|<answer>, with 2 to 4 answers");
      const char* o[4];
      for (size_t i = 1; i < p.size(); i++) o[i - 1] = p[i].c_str();
      with([&](State& g) { guest::show(g, guest::POLL); guest::ask(g, p[0].c_str(), o, p.size() - 1); }, true);
      if (shown) { look(); go(ACT); }
    }
    if (shown) look();
    status();
    return true;
  }

  // ------------------------------------------------------------ preview: made-up people, nothing is sent
  String fakePass = "sunny42day";
  bool fake(int n) {
    static const char* const PAGES[] = {"off", "off: share internet", "off: guests may pick", "off: password", "join 1", "join 2", "join, nobody yet", "hub: invite", "hub: a game", "hub: game on now", "hub: turn off", "turn it off?",
      "who is here", "settings", "board", "board, empty", "buzzer, ready", "buzzer, open", "buzzer, pressed", "vote", "vote, waiting", "vote, new question", "text drop", "text, reading", "text, as a code",
      "quiz, before", "quiz, nobody", "quiz, get ready", "quiz, question", "quiz, long answers", "quiz, answer", "podium, eight", "podium, two", "spy, before", "spy, talk", "spy, vote", "spy, found", "spy, got away",
      "draw, get ready", "draw, drawing", "draw, word", "tug, before", "tug, pulling", "tug, won", "quick, wait", "quick, tap", "quick, times", "rather, choose", "rather, result", "likely, vote", "likely, result", "party", "party, sound"};
    constexpr int N = sizeof PAGES / sizeof *PAGES;
    if (n < 1 || n > N) { cmd::error("preview takes 1 to " + String(N)); return true; }
    if (guest::on()) { cmd::error("turn the guest Wi-Fi off first, a preview uses made-up people"); return true; }
    if (demo) endDemo();
    guest::pretend(true);
    demo = n;
    fakeOn = n > 4;
    fakePass = n == 4 ? "" : "sunny42day";
    fakeAge = fakeLeft = fakeGo = 0;
    entry = ui::TextEntry();
    slowAt = 0;
    page = HUB;
    sel = hubSel = 0;
    step = at = 0;
    int hub = 0, note = 1;  // the row that is chosen, and the note that is shown
    Page to = ACT;
    {
      guest::Lock l;
      State& g = *guest::st();
      guest::reset(g);
      const int64_t t = now();
      const bool alone = n == 7 || n == 27, two = n == 33;
      static const char* const WHO[] = {"Mia", "Sam", "Robin", "Alex", "Kim", "Noa", "Lou", "Jo"};
      static const int SCORE[] = {5400, 6200, 4100, 3900, 2100, 6900, 1500, 800};
      const int people = alone ? 0 : two ? 2 : n == 32 ? 8 : 6;
      for (int i = 0; i < people; i++) {
        auto& p = g.players[i];
        snprintf(p.key, sizeof p.key, "preview%d", i);
        strcpy(p.name, WHO[i]);
        p.color = i; p.here = p.in = true; p.seen = t; p.team = i & 1;
        p.pick = p.ms = p.wish = -1;
      }
      auto phase = [&](Act a, guest::Phase p, int round, int rounds, float age, float left) { guest::show(g, a); g.phase = p; g.round = round; g.rounds = rounds; fakeAge = age * SEC; fakeLeft = left * SEC; for (auto& q : g.players) q.in = q.key[0]; };
      auto picks = [&](std::initializer_list<int> l) { int i = 0; for (int v : l) { g.players[i].pick = v; g.players[i].ms = 1800 + i * 730; i++; } };
      auto gains = [&](std::initializer_list<int> l) { int i = 0; for (int v : l) { g.players[i].gain = v; g.players[i++].score = v; } };
      auto say = [&](const char* q, std::initializer_list<const char*> o) { guest::copy(g.question, sizeof g.question, q); g.optionN = 0; for (auto v : o) guest::copy(g.options[g.optionN++], sizeof g.options[0], v); };
      auto secret = [&](const char* w, const char* h, int who) { strcpy(g.word, w); strcpy(g.hint, h); g.who = who; };
      auto house = [&](int most) {  // a drawing, as a phone would send it
        static const uint8_t P[] = {255, 6, 60, 150, 60, 90, 110, 50, 160, 90, 160, 150, 60, 150, 255, 5, 95, 150, 95, 115, 122, 115, 122, 150, 255, 2, 205, 30, 220, 38, 224, 54, 215, 68, 199, 70, 188, 59, 190, 41, 205, 30, 255, 3, 10, 152, 40, 148, 60, 152, 100, 154, 160, 152, 200, 146, 232, 152, 255, 1, 132, 66, 132, 40, 146, 40, 146, 78};
        for (size_t i = 0; i < sizeof P && g.inkN < most; i += 2) g.ink[g.inkN++] = {P[i], P[i + 1]};
      };
      g.players[0].wish = g.players[3].wish = guest::DRAW; g.players[1].wish = guest::QUIZ;
      guest::addNote(g, t - 300 * SEC, "Robin", "Best pancakes ever. Can I have the recipe? The dog says hello too, and we will bring the blue bowl back on Sunday.", 2);
      guest::addNote(g, t - 20 * SEC, "Mia", "Thank you for having us!", 0);
      static const char* const LEFT[] = {"https://example.com/pancakes", "Pancakes for four\n\n250 g flour, 4 eggs, half a liter of milk, a pinch of salt.\nWhisk it all, let it rest for 20 minutes, then bake them thin in a hot pan with butter.\n\nBest with lemon and sugar, or with apple slices baked into the batter."};
      for (int i = 0; i < 2; i++) { auto& x = g.texts[g.textN++]; strcpy(x.name, WHO[i + 1]); strcpy(x.data, LEFT[1 - i]); x.len = strlen(x.data); }
      switch (n) {
        case 1: case 2: case 3: case 4: to = HUB; hub = n == 4 ? 4 : n - 1; break;
        case 5: case 7: to = JOIN; break;
        case 6: to = JOIN; step = 1; break;
        case 8: to = HUB; break;
        case 9: to = HUB; hub = 2; break;
        case 10: to = HUB; hub = 1; phase(guest::QUIZ, guest::WAIT, 0, 0, 0, 0); break;
        case 11: to = HUB; hub = 99; break;
        case 12: to = STOPASK; break;
        case 13: to = PEOPLE; gains({5, 3, 0, 1, 0, 2}); g.players[4].here = false; g.players[4].score = 2; break;
        case 14: to = SETTINGS; break;
        case 15: guest::show(g, guest::BOARD); break;
        case 16: guest::show(g, guest::BOARD); g.noteN = 0; break;
        case 17: case 18: case 19: guest::show(g, guest::BUZZER); gains({3, 2, 1, 0, 1, 0}); g.armed = n > 17; if (n == 19) { g.buzzN = 3; g.order[0] = 1; g.order[1] = 0; g.order[2] = 2; g.late[1] = 120; g.late[2] = 430; } break;
        case 20: case 21: case 22: guest::show(g, guest::POLL); if (n == 20) picks({0, 0, 1, 0, 2}); if (n == 22) to = NEWPOLL; break;
        case 23: guest::show(g, guest::DROP); break;
        case 24: case 25: guest::show(g, guest::DROP); to = READ; step = n == 25; text = LEFT[n == 24]; textFrom = WHO[n == 24 ? 1 : 2]; top = 0; break;
        case 26: case 27: phase(guest::QUIZ, guest::WAIT, 0, 0, 0, 0); break;
        case 28: phase(guest::QUIZ, guest::READY, 1, 10, 0.4f, 2.6f); break;
        case 29: case 31:
          phase(guest::QUIZ, n == 29 ? guest::PLAY : guest::SHOW, 3, 10, 5, n == 29 ? 9.5f : 5);
          say("Which planet has the most moons that we know of?", {"Mars", "Saturn", "Earth", "Neptune"}); g.right = 1;
          picks({1, 1, 0, 1}); if (n == 31) { g.players[4].pick = 3; g.players[4].ms = 9100; }
          break;
        case 30: phase(guest::QUIZ, guest::PLAY, 4, 10, 11, 3.6f); say("In the story of the three little pigs, what did the second pig use to build the house that the wolf blew down?", {"Straw from the field", "Sticks that he found in the woods", "Bricks", "Mud, leaves and quite a lot of hope"}); picks({1, 0, 1, 1, 2}); break;
        case 32: phase(guest::QUIZ, guest::OVER, 10, 10, 9, 100); for (int i = 0; i < 8; i++) g.players[i].score = SCORE[i]; break;
        case 33: phase(guest::QUICK, guest::OVER, 5, 5, 9, 100); g.players[0].score = 19; g.players[1].score = 21; break;
        case 34: phase(guest::SPY, guest::WAIT, 0, 0, 0, 0); break;
        case 35: phase(guest::SPY, guest::TALK, 1, 3, 48, 72); secret("Lighthouse", "Place", 3); g.first = 2; break;
        case 36: phase(guest::SPY, guest::VOTE, 1, 3, 12, 28); secret("Lighthouse", "Place", 3); picks({3, 3, 1}); break;
        case 37: case 38: phase(guest::SPY, guest::SHOW, 1, 3, 4, 9); secret("Lighthouse", "Place", 3); picks({3, 3, 1, 0, 3, 2}); g.caught = n == 37; break;
        case 39: phase(guest::DRAW, guest::READY, 2, 6, 1, 3.7f); secret("House", "Place", 5); break;
        case 40: case 41:
          phase(guest::DRAW, n == 40 ? guest::PLAY : guest::SHOW, 2, 6, 41, n == 40 ? 29 : 5); secret("House", "Place", 5); g.shown = n == 40 ? 1 : 25; g.inkId = 40; g.inkN = 0; house(99);
          g.players[1].ms = 22000; g.players[1].gain = 81; if (n == 41) { g.players[0].ms = 39000; g.players[0].gain = 66; }
          g.guessN = 2; g.guesses[0].who = 2; strcpy(g.guesses[0].text, "barn"); g.guesses[1].who = 4; strcpy(g.guesses[1].text, "castle");
          break;
        case 42: phase(guest::TUG, guest::WAIT, 0, 0, 0, 0); break;
        case 43: case 44: phase(guest::TUG, n == 43 ? guest::PLAY : guest::SHOW, 2, 3, 8, n == 43 ? 12 : 5); g.rope = n == 43 ? -34 : 100; g.wins[0] = 1; g.wins[1] = n == 44; g.won = 1; break;
        case 45: phase(guest::QUICK, guest::PLAY, 2, 5, 1, 5); fakeGo = 2 * SEC; g.players[2].out = true; break;
        case 46: phase(guest::QUICK, guest::PLAY, 2, 5, 3, 2.6f); fakeGo = -SEC; g.players[1].ms = 231; g.players[4].ms = 262; break;
        case 47: phase(guest::QUICK, guest::SHOW, 2, 5, 2, 4); { static const int MS[] = {318, 231, -1, 402, 262, -1}, P[] = {2, 5, 0, 1, 3, 0}; for (int i = 0; i < 6; i++) { g.players[i].ms = MS[i]; g.players[i].gain = P[i]; } g.players[2].out = true; } break;
        case 48: case 49: phase(guest::RATHER, n == 48 ? guest::PLAY : guest::SHOW, 4, 8, 6, n == 48 ? 14 : 5); say("Would you rather...", {"be able to fly", "breathe under water"}); picks({0, 1, 0, 0}); if (n == 49) picks({0, 1, 0, 0, 1, 0}); break;
        case 50: case 51: phase(guest::LIKELY, n == 50 ? guest::PLAY : guest::SHOW, 2, 8, 7, n == 50 ? 13 : 5); say("Who is most likely to forget their own birthday?", {}); picks({1, 4, 1}); if (n == 51) picks({1, 4, 1, 1, 4, 0}); break;
        case 52: case 53: guest::show(g, guest::PARTY); g.lightNow = n == 52 ? 0xFF3D9A : 0x2F7BFF; g.lightBy = 0; if (n == 53) { g.soundNow = 5; g.soundBy = 1; } break;
      }
    }
    phaseAt = millis() - 9000;
    flashAt = millis() - 5000;
    rope = NAN;
    for (float& v : share) v = NAN;
    paperId = ~40u;
    page = to == NEWPOLL ? ACT : to;
    at = note;
    look();
    seenAct = s->act;
    if (to == NEWPOLL) editPoll();
    fill();
    sel = min(hub, max(0, (int)rows.size() - 1));
    hubSel = sel;
    side.scroll = NAN;
    if (to == STOPASK) page = STOPASK;
    JsonDocument d;
    d["ok"] = true;
    d["pages"] = N;
    d["page"] = PAGES[n - 1];
    cmd::reply(d);
    return true;
  }
};
}  // namespace
App* guestApp() { static GuestApp a; return &a; }
