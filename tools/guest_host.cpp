// The guest network's games on a computer: the same engine, words and page as on the device, to try them in a browser.
// Build (Windows, Git Bash):
//   A=toolkit/.pio/libdeps/tkit/ArduinoJson/src; T=$TEMP/guest_host.exe
//   uv tool run --from ziglang python-zig c++ -std=c++17 -O1 -I$A tools/guest_host.cpp toolkit/src/guest_engine.cpp toolkit/src/guest_words.cpp -lws2_32 -o $T
// $T --test        made-up players play everything, with a fast clock
// $T [port]        then open http://127.0.0.2:8080/, http://127.0.0.3:8080/ ... each address is one phone
//   http://127.0.0.1:8080/host?do=press | show&a=5 | stop | lead&on=1 | net&on=0 | skip&ms=5000 | kick&i=0 | right | wrong | set&t=Food | arm | note&t=Hi | reset
#include <winsock2.h>
#include <ArduinoJson.h>
#include <chrono>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>
#include <vector>
#include "../toolkit/src/guest_engine.h"
using namespace guest;
namespace guest { int words(); void wordAt(int, const char*&, const char*&); int rathers(); void ratherAt(int, const char*&, const char*&); int likelies(); const char* likelyAt(int); }

static State* S;
static std::mt19937 gen(1);
static uint32_t roll() { return gen(); }
static int rnd(int n) { return gen() % n; }

// ================================================================ --test
static int64_t now = 1000000;
static int bad = 0, checks = 0;
static size_t biggest = 0;
#define CHECK(c) do { checks++; if (!(c)) { bad++; printf("  FAILED line %d: %s\n", __LINE__, #c); } } while (0)

struct Phone {
  std::string key; uint32_t ip; JsonDocument d; bool on = true; std::string body; int status = 200; long v = -1; uint32_t inkId = 0; std::vector<Dot> ink; int64_t due = 0;
  std::function<void(Phone&)> play;
  int me() { return d["me"].isNull() ? -1 : (int)d["me"]["i"]; }
  int ph() { return d["ph"] | -1; }
  void take(Reply& r) {
    status = r.status; body = r.body;
    biggest = std::max(biggest, body.size());
    JsonDocument n;
    bool json = !deserializeJson(n, body);
    CHECK(json);
    if (!json || status != 200) return;
    if (n["id"].is<const char*>()) { key = n["id"].as<const char*>(); v = -1; return ask(); }
    if (!n["ink"].isNull()) {
      uint32_t k = n["ink"]["k"]; int i = n["ink"]["i"];
      if (k != inkId) { inkId = k; ink.clear(); }
      CHECK(i <= (int)ink.size());
      ink.resize(i);
      std::string b = n["ink"]["d"]; uint32_t val = 0; int bits = 0; std::vector<uint8_t> raw;
      for (char c : b) { const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; const char* p = strchr(A, c); if (c == '=' || !p) break; val = val << 6 | (p - A); if ((bits += 6) >= 8) { bits -= 8; raw.push_back(val >> bits); } }
      for (size_t j = 0; j + 1 < raw.size(); j += 2) ink.push_back({raw[j], raw[j + 1]});
    }
    if (n["v"].isNull()) return;
    // nobody hears what they must not know
    int mine = n["me"].isNull() ? -1 : (int)n["me"]["i"], phase = n["ph"] | -1;
    if (S->act == QUIZ && phase == PLAY) CHECK(n["right"].isNull() && n["c"].isNull());
    if (S->act == RATHER && phase == PLAY) CHECK(n["c"].isNull());
    if (S->act == SPY && (phase == READY || phase == TALK || phase == VOTE)) { CHECK(n["who"].isNull()); if (mine == S->who || phase == READY || mine < 0) CHECK(body.find(S->word) == std::string::npos); }
    if (S->act == DRAW && (phase == READY || phase == PLAY) && mine != S->who && !(mine >= 0 && S->players[mine].ms >= 0)) CHECK(n["word"].isNull());
    d = std::move(n);
    v = d["v"];
  }
  void ask() {
    std::string q = "id=" + key + "&v=" + std::to_string(v) + "&k=" + std::to_string(inkId) + "&i=" + std::to_string(ink.size());
    Reply r; Asked a{"GET", "/s", q.c_str(), "", 0, ip, true};
    handle(*S, now, a, r); take(r);
  }
  int post(const char* path, std::string more) {
    std::string b = "{\"id\":\"" + key + "\",\"v\":" + std::to_string(v) + ",\"k\":" + std::to_string(inkId) + ",\"i\":" + std::to_string(ink.size()) + (more.empty() ? "" : "," + more) + "}";
    Reply r; Asked a{"POST", path, "", b.c_str(), b.size(), ip, true};
    handle(*S, now, a, r); take(r);
    return status;
  }
  void name(const char* n) { post("/name", std::string("\"name\":\"") + n + "\""); }
};
static std::vector<Phone> P;
static void people(int n) {
  P.clear(); reset(*S);
  P.resize(n);
  static const char* N[] = {"Mia", "Leo", "Zoe", "Max", "Ida", "Sam", "Ben", "Eva"};
  for (int i = 0; i < n; i++) { P[i].key = "phone000" + std::string(1, 'a' + i); P[i].ip = 0x0204A8C0 + (i << 24); P[i].name(i < 8 ? N[i] : "Extra"); }
}
static void run(int ms, const std::function<bool()>& until = nullptr) {
  for (int64_t end = now + ms * 1000LL; now < end && !(until && until()); now += 50000) {
    tick(*S, now);
    for (auto& p : P) if (p.on && now >= p.due) { p.due = now + 300000 + rnd(80000); p.ask(); if (p.play) p.play(p); }
  }
}
static bool to(Phase f, int ms = 200000) { run(ms, [&] { return S->phase == f; }); return S->phase == f; }
static int total() { int n = 0; for (auto& p : S->players) n += p.score; return n; }

static void lists() {
  int all = questions("");
  const char* names[16];
  int sets = quizSets(names, 16), where[4] = {};
  std::map<std::string, int> seen;
  for (int i = 0; i < all; i++) {
    Question q; question("", i, q);
    CHECK(q.right < 4 && strlen(q.text) <= 160 && strlen(q.text) > 5 && q.set[0]);
    CHECK(!seen[q.text]++);
    where[q.right]++;
    for (int k = 0; k < 4; k++) { CHECK(q.options[k][0] && strlen(q.options[k]) <= 40); for (int j = 0; j < k; j++) CHECK(strcmp(q.options[k], q.options[j])); }
  }
  for (int i = 0; i < words(); i++) { const char *w, *k; wordAt(i, w, k); CHECK(strlen(w) <= 24 && strlen(k) <= 24 && !seen[w]++); if (seen[w] > 1) puts(w); }
  for (int i = 0; i < rathers(); i++) { const char *a, *b; ratherAt(i, a, b); CHECK(strlen(a) <= 40 && strlen(b) <= 40 && !seen[a]++); }
  for (int i = 0; i < likelies(); i++) CHECK(strlen(likelyAt(i)) < 120 && !seen[likelyAt(i)]++);
  printf("lists: %d questions in %d sets (right answer at %d/%d/%d/%d), %d words, %d would you rather, %d most likely\n", all, sets, where[0], where[1], where[2], where[3], words(), rathers(), likelies());
  CHECK(all >= 160 && sets == 8 && words() >= 150 && rathers() >= 80 && likelies() >= 60);
}
static void joining() {
  puts("joining, names, other paths");
  people(2);
  Phone x; x.key = "phone000x"; x.ip = 0x6304A8C0;
  x.ask(); CHECK(x.d["me"].isNull() && x.v >= 0 && x.d["p"].isNull());
  CHECK(x.post("/vote", "\"o\":1") == 409);
  CHECK(x.post("/name", "\"name\":\"  \\n\\u0007 \"") == 400);
  CHECK(x.post("/name", "\"name\":\"mia\"") == 200 && x.me() == 2 && !strcmp(S->players[2].name, "mia 2"));
  x.name("A very very long name it is"); CHECK(strlen(S->players[2].name) == 16);
  x.name("\xF0\x9F\x98\x80\xF0\x9F\x98\x80\xF0\x9F\x98\x80\xF0\x9F\x98\x80\xF0\x9F\x98\x80"); CHECK(strlen(S->players[2].name) == 16);  // only whole characters
  x.name("<b>\\\"x\\\\"); CHECK(!strcmp(S->players[2].name, "<b>\"x\\"));
  Phone y; y.key = "otherbrowser"; y.ip = x.ip; y.ask(); CHECK(y.key == x.key && y.me() == 2);  // the same phone in its normal browser
  auto get = [](const char* path, uint32_t ip) { Reply r; Asked a{"GET", path, "", "", 0, ip, true}; handle(*S, now, a, r); return r; };
  CHECK(get("/generate_204", 1).status == 302 && get("/generate_204", x.ip).status == 204 && get("/hotspot-detect.html", 1).location == "http://192.168.44.1/" && get("/", 1).page);
  CHECK(get("/anything/else", x.ip).status == 302 && get("/favicon.ico", 1).status == 404 && get("/t/99", 1).status == 404);
  kick(*S, 2); x.ask(); CHECK(x.body == "{\"kicked\":1}" && x.post("/name", "\"name\":\"Back\"") == 403);
  now += 601000000; x.ask(); CHECK(x.d["me"].isNull());
  P.clear(); reset(*S);
  for (int i = 0; i < 18; i++) { Phone p; p.key = "crowd000" + std::string(1, 'a' + i); p.ip = 77 + i; int st = p.post("/name", "\"name\":\"Crowd\""); CHECK(st == (i < 16 ? 200 : 503)); }
  now += 16000000; tick(*S, now); CHECK(here(*S) == 0);
  Phone p; p.key = "crowd000z"; p.ip = 200; CHECK(p.post("/name", "\"name\":\"Late\"") == 200);
}
static void little() {
  puts("lobby, board, drop, buzzers, vote, lights");
  people(4);
  P[0].post("/wish", "\"a\":5"); P[1].post("/wish", "\"a\":5"); P[2].post("/wish", "\"a\":99"); P[0].ask();
  CHECK(P[0].d["g"].size() == ACTS - 1 && P[0].d["g"][4][4] == 2 && S->players[2].wish == -1);
  CHECK(P[0].post("/note", "\"t\":\"x\"") == 409);
  P[0].post("/lead", "\"do\":\"pick\",\"a\":1"); CHECK(S->act == LOBBY);  // guests may not lead yet
  S->guestsLead = true;
  P[0].post("/lead", "\"do\":\"pick\",\"a\":1"); P[1].post("/lead", "\"do\":\"pick\",\"a\":2"); CHECK(S->act == BOARD);  // the second press at the same moment does not count
  for (int i = 0; i < 30; i++) { CHECK(P[0].post("/note", "\"t\":\"Note " + std::to_string(i) + "\"") == 200); if (!i) CHECK(P[0].post("/note", "\"t\":\"again\"") == 429); now += 1600000; }
  CHECK(S->noteN == NOTES && !strcmp(S->notes[NOTES - 1].text, "Note 29") && !strcmp(S->notes[0].text, "Note 6"));
  P[1].post("/note", "\"t\":\"" + std::string(900, 'w') + "\""); CHECK(strlen(S->notes[NOTES - 1].text) == 200);
  show(*S, DROP);
  P[2].post("/drop", "\"t\":\"line one\\nline two <script>\\u0001 " + std::string(3000, 'z') + "\"");
  CHECK(S->textN == 1 && S->texts[0].len == TEXT_MAX);
  { std::string path = "/t/" + std::to_string(S->texts[0].id); Reply r; Asked a{"GET", path.c_str(), "", "", 0, 5, true}; handle(*S, now, a, r); CHECK(r.body.size() == TEXT_MAX && r.body.find("line one\nline two") == 0); }
  for (int i = 0; i < 12; i++) { now += 1600000; P[3].post("/drop", "\"t\":\"text\""); }
  CHECK(S->textN == TEXTS);
  show(*S, BUZZER);
  P[0].post("/buzz", ""); CHECK(P[0].body.find("\"early\":1") != std::string::npos && !S->buzzN);
  press(*S, now); P[0].post("/buzz", ""); CHECK(!S->buzzN);  // hammered before it was open
  P[1].post("/buzz", ""); now += 120000; P[2].post("/buzz", ""); P[1].post("/buzz", ""); now += 700000; P[0].post("/buzz", "");
  CHECK(S->buzzN == 3 && S->order[0] == 1 && S->late[1] == 120 && P[2].d["at"] == 2);
  CHECK(judge(*S, false) == 2 && judge(*S, true) == 2 && S->players[2].score == 1 && !S->buzzN);
  show(*S, POLL);
  P[0].post("/vote", "\"o\":1"); P[1].post("/vote", "\"o\":1"); P[1].post("/vote", "\"o\":0"); P[2].post("/vote", "\"o\":9"); P[3].post("/vote", "\"o\":-5");
  CHECK(votes(*S, 1) == 1 && votes(*S, 0) == 1 && P[1].d["me"]["pick"] == 0);
  now += 500000; P[0].post("/lead", "\"do\":\"ask\",\"q\":\"Beach or lake?\",\"o\":[\"Beach\",\"\",\"Lake\",7]"); CHECK(!strcmp(S->question, "Beach or lake?") && S->optionN == 2 && !strcmp(S->options[1], "Lake") && !votes(*S, 0));
  show(*S, RATHER); show(*S, POLL); CHECK(!strcmp(S->question, "Beach or lake?"));
  show(*S, PARTY); Event e; while (nextEvent(*S, e)) {}
  P[0].post("/play", "\"c\":16711680"); P[0].post("/play", "\"c\":255"); P[1].post("/play", "\"s\":3"); P[2].post("/play", "\"s\":8"); P[2].post("/play", "\"c\":-7");
  CHECK(S->light == 0xFF0000 && S->sound == 3); CHECK(nextEvent(*S, e) && e.what == Event::LIGHT && !strcmp(e.text, "#FF0000") && nextEvent(*S, e) && e.what == Event::SOUND && !nextEvent(*S, e));
}
static void quiz() {
  puts("quiz");
  people(5); show(*S, QUIZ); CHECK(!strcmp(pressDoes(*S), "Start"));
  copy(S->set, sizeof S->set, "Science");
  for (auto& p : P) p.play = [](Phone& p) {
    if (p.ph() != PLAY || p.d["me"]["pick"] != -1 || rnd(3)) return;
    int o = rnd(4), slot = p.me(); if (slot == 0) o = S->right;
    p.post("/vote", "\"o\":" + std::to_string(o)); p.post("/vote", "\"o\":" + std::to_string((o + 1) % 4)); CHECK(S->players[slot].pick == o);
  };
  press(*S, now); std::map<std::string, int> seen;
  for (int r = 1; r <= 10; r++) {
    CHECK(S->phase == READY && S->round == r); CHECK(to(PLAY)); CHECK(!seen[S->question]++);
    if (r == 4) { P[4].on = false; }
    if (r == 6) { P[3].play = nullptr; }  // still there, but does not answer: the clock ends the round
    int64_t t = now; CHECK(to(SHOW)); CHECK(now - t <= 15100000);
    bool found = false; for (int i = 0; i < questions("Science"); i++) { Question q; question("Science", i, q); if (!strcmp(q.text, S->question)) { found = true; CHECK(!strcmp(q.options[q.right], S->options[S->right])); } } CHECK(found);
    CHECK(S->players[0].gain >= 500 && S->players[0].gain <= 1000);
    P[0].ask(); CHECK(P[0].d["right"] == S->right && P[0].d["c"].size() == 4);
    run(6500, [&] { return S->phase != SHOW; });
  }
  CHECK(S->phase == OVER && S->players[0].score >= 5000); int8_t rank[16]; CHECK(ranked(*S, rank) == 5 && rank[0] == 0);
  CHECK(!strcmp(pressDoes(*S), "Again")); press(*S, now); CHECK(S->phase == READY && total() == 0);
  stop(*S); press(*S, now); to(PLAY); for (auto& p : P) p.on = false; CHECK(to(WAIT, 400000)); CHECK(here(*S) == 0);  // everybody left: it ends by itself
}
static void spy() {
  puts("who is the spy");
  people(2); show(*S, SPY); CHECK(!strcmp(waitsFor(*S), "Needs 3 players")); press(*S, now); CHECK(S->phase == WAIT);
  int caught = 0, away = 0;
  for (int game = 0; game < 12; game++) {
    people(5); show(*S, SPY); press(*S, now);
    for (auto& p : P) p.play = [game](Phone& p) {
      if (p.ph() == TALK) { bool isSpy = p.me() == S->who; CHECK(p.d["spy"] == (int)isSpy && (isSpy ? p.d["word"].isNull() && p.d["hint"] == S->hint : p.d["word"] == S->word)); }
      if (p.ph() == VOTE && p.d["me"]["pick"] == -1) { p.post("/vote", "\"o\":" + std::to_string(p.me())); CHECK(p.d["me"]["pick"] == -1); p.post("/vote", "\"o\":" + std::to_string(game % 2 && p.me() != S->who ? S->who : (p.me() + 1 + rnd(4)) % 5)); }
    };
    for (int r = 1; r <= 3; r++) {
      CHECK(to(TALK)); if (game % 3) press(*S, now + 1); else { int64_t t = now; CHECK(to(VOTE)); CHECK(now - t > 119000000); }
      CHECK(S->phase == VOTE); CHECK(to(SHOW)); S->caught ? caught++ : away++; if (game % 2) CHECK(S->caught);
      P[1].ask(); CHECK(P[1].d["who"] == S->who && P[1].d["word"] == S->word);
      CHECK(S->players[S->who].gain == (S->caught ? 0 : 3)); if (S->phase == SHOW) press(*S, now);
    }
    CHECK(S->phase == OVER);
  }
  printf("  found the spy %d times, got away %d times\n", caught, away); CHECK(caught && away);
  people(4); show(*S, SPY); press(*S, now); CHECK(to(TALK)); { int k = S->who; P[k].on = false; CHECK(to(SHOW)); CHECK(S->gone && total() == 0); }  // the spy walks away
  people(4); show(*S, SPY); press(*S, now); CHECK(to(TALK)); { int k = S->who; kick(*S, k); tick(*S, now); CHECK(S->phase == SHOW && S->gone); P[(k + 1) % 4].ask(); }
  people(3); show(*S, SPY); press(*S, now); CHECK(to(TALK)); for (auto& p : P) p.on = false; run(80000); CHECK(S->phase == TALK); for (auto& p : P) p.on = true; run(2000); CHECK(S->phase == TALK && here(*S) == 3);  // dark phones while talking are fine
}
static void draw() {
  puts("draw and guess");
  for (int n : {2, 3, 5}) {
    people(n); show(*S, DRAW); press(*S, now); int rounds = 0; std::map<int, int> drew;
    while (S->phase != OVER && rounds < 20) {
      rounds++; CHECK(S->phase == READY); int k = S->who; drew[k]++; P[k].ask(); CHECK(P[k].d["word"] == S->word); int g = (k + 1) % n; P[g].ask(); CHECK(P[g].d["word"].isNull() && P[g].d["mask"].isNull());
      CHECK(to(PLAY)); P[k].ask(); P[g].ask(); CHECK(P[g].d["mask"].as<std::string>().size() >= 3);
      P[k].post("/ink", "\"n\":0,\"d\":\"/wEKChQU\""); CHECK(S->inkN == 3 && S->ink[0].x == 255 && S->ink[0].y == 1 && S->ink[2].x == 20);
      P[k].post("/ink", "\"n\":0,\"d\":\"/wEKChQU\""); CHECK(S->inkN == 3);                       // came twice
      P[k].post("/ink", "\"n\":2,\"d\":\"FBQeHg==\""); CHECK(S->inkN == 4 && S->ink[3].x == 30);  // overlaps
      P[k].post("/ink", "\"n\":9,\"d\":\"FBQeHg==\""); P[k].post("/ink", "\"n\":4,\"d\":\"+vr/CPD/\""); CHECK(S->inkN == 4);  // a gap, and places outside of the paper
      P[g].post("/ink", "\"n\":4,\"d\":\"FBQeHg==\""); CHECK(S->inkN == 4);                       // only who draws may draw
      P[g].ask(); CHECK(P[g].ink.size() == 4);
      P[k].post("/ink", "\"n\":4,\"d\":\"/wIFBQ==\""); P[k].post("/ink", "\"undo\":1"); CHECK(S->inkN == 4); P[g].ask(); CHECK(P[g].ink.size() == 4);
      P[k].post("/ink", "\"clear\":1"); P[g].ask(); CHECK(S->inkN == 0 && P[g].ink.empty());
      for (int i = 0; i < 70; i++) { std::string b; for (int j = 0; j < 33; j++) b += "CgoU" "FB4e"; int at = S->inkN; P[k].post("/ink", "\"n\":" + std::to_string(at) + ",\"d\":\"" + (at ? "" : "/wAA") + "" + b + "\""); }
      CHECK(S->inkN > 1500 || S->inkN == 0);
      for (int i = 0; i < 6; i++) P[g].ask(); CHECK((int)P[g].ink.size() == S->inkN);
      P[k].post("/guess", std::string("\"t\":\"") + S->word + "\""); CHECK(S->players[k].score == S->players[k].score && S->players[k].ms < 0);
      if (rounds == 1) { P[k].on = false; CHECK(to(SHOW)); CHECK(S->gone); P[k].on = true; run(500); }
      else if (rounds == 2) { CHECK(to(SHOW)); CHECK(now - S->beganUs < 1000000 && total() >= 0); P[g].ask(); CHECK(P[g].d["word"] == S->word); }
      else {
        P[g].post("/guess", "\"t\":\"zzzz\""); CHECK(S->guessN == 1); now += 400000;
        std::string w = S->word, typo = w; typo[1] = 'q'; P[g].post("/guess", "\"t\":\"" + typo + "\""); if (w.size() > 4) CHECK(P[g].body.find("\"close\":1") != std::string::npos && S->guessN == 1); now += 400000;
        for (int i = 0; i < n; i++) if (i != k) { P[i].post("/guess", "\"t\":\"  the " + w + "S \""); CHECK(S->players[i].ms >= 0 && S->players[i].gain >= 90); P[i].post("/guess", "\"t\":\"" + w + "\""); CHECK(S->players[i].gain <= 100); }
        CHECK(to(SHOW, 2000)); CHECK(S->players[k].gain >= 90);
      }
      run(7000, [&] { return S->phase != SHOW; });
    }
    printf("  %d players: %d rounds\n", n, rounds); CHECK(S->phase == OVER && rounds >= n && rounds <= 2 * n);
  }
  people(3); show(*S, DRAW); press(*S, now); { int k = S->who; P[k].on = false; run(16000); CHECK(S->gone || S->who != k); }  // leaves before it began
  people(2); show(*S, DRAW); press(*S, now); to(PLAY); P[0].on = P[1].on = false; CHECK(to(WAIT, 200000) || S->phase == OVER);
}
static void tug() {
  puts("tug of war");
  for (int n : {2, 5, 8}) {
    people(n); show(*S, TUG); press(*S, now); int a = 0; for (int i = 0; i < n; i++) a += S->players[i].team; CHECK(abs(n - 2 * a) <= 1);
    for (auto& p : P) p.play = [](Phone& p) { if (p.ph() == PLAY) p.post("/tap", "\"n\":" + std::to_string(S->players[p.me()].team ? 1 : 2 + rnd(2))); };
    while (S->phase != OVER) { CHECK(to(PLAY)); if (S->phase != PLAY) break; CHECK(to(SHOW)); CHECK(S->rope >= -100 && S->rope <= 100); run(7000, [&] { return S->phase != SHOW; }); }
    CHECK(S->wins[0] == 2 && S->wins[1] == 0 && S->round == 2);
  }
  people(4); show(*S, TUG); press(*S, now); to(PLAY); P[0].ask(); P[0].post("/tap", "\"n\":100000"); CHECK(S->players[0].taps < 10);  // nobody taps that fast
  for (int i = 0; i < 4; i++) if (S->players[i].team) P[i].on = false;  // one team walks away
  CHECK(to(SHOW)); run(20000); CHECK(S->phase != SHOW || S->round > 1); if (S->phase == READY || S->phase == PLAY) { int t[2] = {}; for (auto& p : S->players) if (p.in) t[p.team]++; CHECK(t[0] == 1 && t[1] == 1); }
}
static void quick() {
  puts("quick tap");
  people(4); show(*S, QUICK); press(*S, now);
  for (int r = 1; r <= 5; r++) {
    CHECK(to(PLAY)); P[0].ask(); int go = P[0].d["go"]; CHECK(go > 1700 && go < 6100);
    P[1].post("/tap", "\"ms\":-1"); CHECK(S->players[1].out); P[0].post("/tap", "\"ms\":200"); CHECK(S->players[0].ms < 0 && !S->players[0].out);  // not green yet
    run(go + 400); P[0].post("/tap", "\"ms\":310"); P[2].post("/tap", "\"ms\":250"); P[1].post("/tap", "\"ms\":200"); CHECK(S->players[1].ms < 0);
    if (r == 2) P[3].on = false; if (r != 2) P[3].post("/tap", "\"ms\":300");
    CHECK(to(SHOW, 20000)); CHECK(S->players[2].gain == 5 && S->players[0].gain == (r > 1 ? r == 2 ? 3 : 2 : 2)); if (r == 2) P[3].on = true;
    P[0].ask(); CHECK(P[0].d["p"][2][9] == 250); run(7000, [&] { return S->phase != SHOW; });
  }
  CHECK(S->phase == OVER && S->players[2].score == 25); run(125000); CHECK(S->act == LOBBY);
}
static void groups() {
  puts("would you rather, most likely to");
  for (Act a : {RATHER, LIKELY}) {
    people(5); show(*S, a); press(*S, now);
    for (auto& p : P) p.play = [a](Phone& p) { if (p.ph() == PLAY && p.d["me"]["pick"] == -1 && !rnd(3)) p.post("/vote", "\"o\":" + std::to_string(rnd(a == RATHER ? 2 : 5))); };
    for (int r = 1; r <= 8; r++) {
      CHECK(to(PLAY)); if (r == 3) P[4].on = false; if (r == 5 && a == LIKELY) { P[0].post("/vote", "\"o\":4"); kick(*S, 4); }
      CHECK(to(SHOW)); P[0].ask(); CHECK(P[0].d["c"].size() == (a == RATHER ? 2u : 16u)); int most = 0; for (int i = 0; i < 16; i++) most = std::max(most, votes(*S, i));
      for (int i = 0; i < 4; i++) CHECK(S->players[i].gain == (a == RATHER ? votes(*S, 0) != votes(*S, 1) && S->players[i].pick == (votes(*S, 1) > votes(*S, 0)) : most && votes(*S, i) == most));
      run(8000, [&] { return S->phase != SHOW; });
    }
    CHECK(S->phase == OVER);
  }
}
static void leading() {
  puts("guests lead");
  people(3); S->guestsLead = true;
  P[0].post("/lead", "\"do\":\"pick\",\"a\":5"); now += 500000; P[0].post("/lead", "\"do\":\"set\",\"t\":\"Food\""); CHECK(!strcmp(S->set, "Food")); now += 500000; P[0].post("/lead", "\"do\":\"set\",\"t\":\"Nope\""); CHECK(!strcmp(S->set, "Food")); now += 500000;
  P[1].post("/lead", "\"do\":\"go\",\"ph\":0,\"r\":0"); CHECK(S->phase == READY); now += 500000; P[2].post("/lead", "\"do\":\"pick\",\"a\":7"); CHECK(S->act == QUIZ);  // not in the middle of a game
  CHECK(to(PLAY)); P[1].post("/lead", "\"do\":\"go\",\"ph\":1,\"r\":1"); CHECK(S->phase == PLAY); now += 500000;  // what they saw is over already
  P[1].post("/lead", "\"do\":\"go\",\"ph\":2,\"r\":1"); P[2].post("/lead", "\"do\":\"go\",\"ph\":5,\"r\":1"); CHECK(S->phase == SHOW); now += 500000;
  P[2].post("/lead", "\"do\":\"stop\""); CHECK(S->phase == WAIT);
}
static void junk() {
  puts("junk, 200000 times");
  people(6); S->guestsLead = true;
  static const char* WHERE[] = {"/name", "/wish", "/note", "/drop", "/buzz", "/vote", "/guess", "/ink", "/tap", "/play", "/lead", "/s", "/t/1", "/", "/x", "//", "/t/", ""};
  static const char* PARTS[] = {"\"o\":", "\"t\":", "\"a\":", "\"n\":", "\"d\":", "\"k\":", "\"c\":", "\"s\":", "\"ms\":", "\"do\":", "\"name\":", "\"undo\":", "\"clear\":", "\"ph\":", "\"r\":", "\"q\":", "\"v\":", "\"i\":"};
  static const char* VALUES[] = {"1", "-1", "999999999999", "0", "3", "\"pick\"", "\"go\"", "\"stop\"", "\"ask\"", "\"right\"", "\"wrong\"", "null", "[]", "[1,\"a\",\"b\"]", "{}", "\"////////\"", "\"\\u0000\"", "1.5e300", "true", "\"\xC3\"", "\"\xF0\x9F\"", "\"hello\"", "2", "7", "5", "11"};
  for (int i = 0; i < 200000; i++) {
    Phone& p = P[rnd(P.size())]; std::string b = "{\"id\":\"" + p.key + "\"";
    for (int k = rnd(6); k; k--) b += std::string(",") + PARTS[rnd(18)] + VALUES[rnd(26)];
    if (rnd(20)) b += "}"; if (!rnd(15)) b[rnd(b.size())] = (char)rnd(256); if (!rnd(40)) b = b.substr(0, rnd(b.size()));
    Reply r; Asked a{rnd(4) ? "POST" : "GET", WHERE[rnd(18)], b.c_str(), b.c_str(), b.size(), rnd(9) ? p.ip : (uint32_t)rnd(300), true};
    handle(*S, now, a, r); biggest = std::max(biggest, r.body.size());
    if (!r.page && r.status == 200 && r.type == "application/json") { JsonDocument d; if (deserializeJson(d, r.body)) { CHECK(!"broken answer"); puts(r.body.c_str()); return; } }
    now += rnd(300000); tick(*S, now); if (!rnd(9)) press(*S, now); if (!rnd(300)) show(*S, (Act)rnd(ACTS)); if (!rnd(200)) kick(*S, rnd(16)); if (!rnd(200)) for (auto& q : P) { q.key[8] = 'a' + rnd(26); q.name("Someone"); }
    CHECK(S->noteN <= NOTES && S->textN <= TEXTS && S->inkN <= INK && S->guessN <= GUESSES && S->buzzN <= PLAYERS && S->optionN <= OPTIONS); Event e; if (!rnd(3)) nextEvent(*S, e);
    if (bad > 20) return;
  }
}
static int test() {
  lists(); joining(); little(); quiz(); spy(); draw(); tug(); quick(); groups(); leading(); junk();
  printf("%d checks, %d failed. State %u KB, longest answer %u bytes\n", checks, bad, (unsigned)sizeof(State) / 1024, (unsigned)biggest);
  return bad != 0;
}

// ================================================================ in a browser
static int64_t skipped = 0;
static int64_t clockUs() { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() % 1000000000000LL + skipped; }
static std::string arg(const std::string& q, const char* k) {
  size_t p = ("&" + q).find("&" + std::string(k) + "=");
  if (p == std::string::npos) return "";
  std::string v = q.substr(p + strlen(k) + 1), out;
  v = v.substr(0, v.find('&'));
  for (size_t i = 0; i < v.size(); i++) if (v[i] == '%' && i + 2 < v.size()) { out += (char)strtol(v.substr(i + 1, 2).c_str(), nullptr, 16); i += 2; } else out += v[i] == '+' ? ' ' : v[i];
  return out;
}
static bool net = true;
static std::string host(const std::string& q) {
  std::string what = arg(q, "do"), t = arg(q, "t");
  int64_t now = clockUs();
  if (what == "press") press(*S, now);
  if (what == "show") show(*S, (Act)atoi(arg(q, "a").c_str()));
  if (what == "stop") stop(*S);
  if (what == "arm") arm(*S);
  if (what == "right" || what == "wrong") judge(*S, what == "right");
  if (what == "lead") { S->guestsLead = arg(q, "on") != "0"; S->version++; }
  if (what == "net") { net = arg(q, "on") != "0"; S->version++; }
  if (what == "skip") skipped += atoll(arg(q, "ms").c_str()) * 1000;
  if (what == "kick") kick(*S, atoi(arg(q, "i").c_str()));
  if (what == "set") { copy(S->set, sizeof S->set, t.c_str()); S->version++; }
  if (what == "note") addNote(*S, now, "Host", t.c_str(), rnd(8));
  if (what == "reset") { bool l = S->guestsLead; reset(*S); S->guestsLead = l; }
  return "{\"act\":\"" + std::string(ABOUT[S->act].id) + "\",\"phase\":" + std::to_string(S->phase) + ",\"round\":" + std::to_string(S->round) + ",\"who\":" + std::to_string(S->who) + ",\"right\":" + std::to_string(S->right) + ",\"word\":\"" + S->word + "\",\"left\":" + std::to_string(S->endsUs ? (S->endsUs - now) / 1000 : -1) + ",\"here\":" + std::to_string(here(*S)) + "}";
}
static std::mutex lock;
static void serve(SOCKET c, uint32_t ip, std::string file) {  // browsers open connections they do not use yet, so each gets its own thread
  char buf[4096];
  DWORD wait = 1000; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (char*)&wait, sizeof wait);
  std::string in; size_t end = std::string::npos, need = 0;
  while (end == std::string::npos || in.size() < end + 4 + need) {
    int k = recv(c, buf, sizeof buf, 0); if (k <= 0) break; in.append(buf, k);
    if (end == std::string::npos && (end = in.find("\r\n\r\n")) != std::string::npos) { size_t p = in.find("ontent-Length: "); if (p == std::string::npos) p = in.find("ontent-length: "); if (p != std::string::npos && p < end) need = atoi(in.c_str() + p + 15); }
    if (in.size() > 20000) break;
  }
  if (end == std::string::npos) { closesocket(c); return; }
  std::istringstream s(in); std::string method, path, query; s >> method >> path;
  size_t q = path.find('?'); if (q != std::string::npos) { query = path.substr(q + 1); path = path.substr(0, q); }
  std::string body = in.substr(end + 4); Reply r;
  { std::lock_guard<std::mutex> g(lock); if (path == "/host") r.body = host(query); else { Asked k{method.c_str(), path.c_str(), query.c_str(), body.c_str(), body.size(), ip, net}; handle(*S, clockUs(), k, r); } }
  if (r.page) { std::ifstream p(file, std::ios::binary); std::stringstream t; t << p.rdbuf(); r.body = t.str(); }
  std::string out = "HTTP/1.1 " + std::to_string(r.status) + " OK\r\nContent-Type: " + r.type + "\r\nContent-Length: " + std::to_string(r.body.size()) + "\r\nCache-Control: no-store\r\nConnection: close\r\n" + (r.location.empty() ? "" : "Location: /\r\n") + "\r\n" + r.body;
  send(c, out.data(), (int)out.size(), 0); shutdown(c, SD_SEND); while (recv(c, buf, sizeof buf, 0) > 0) {} closesocket(c);
}
int main(int argc, char** argv) {
  dice = roll;
  S = (State*)malloc(sizeof(State));
  reset(*S);
  if (argc > 1 && !strcmp(argv[1], "--test")) return test();
  gen.seed(std::random_device{}());
  int port = argc > 1 ? atoi(argv[1]) : 8080;
  const char* file = argc > 2 ? argv[2] : "web/guest.html";
  WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa);
  SOCKET l[17];  // 127.0.0.1 is the person with the device, 127.0.0.2 to 127.0.0.17 are the phones. Nothing else can connect
  for (int i = 0; i < 17; i++) {
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK + i);
    l[i] = socket(AF_INET, SOCK_STREAM, 0);
    if (bind(l[i], (sockaddr*)&a, sizeof a) || listen(l[i], 16)) { puts("That port is taken"); return 1; }
  }
  printf("http://127.0.0.2:%d/ is the first phone\n", port); fflush(stdout);
  for (;;) {
    fd_set f; FD_ZERO(&f); for (SOCKET k : l) FD_SET(k, &f);
    timeval tv{0, 20000};
    int n = select(0, &f, nullptr, nullptr, &tv);
    { std::lock_guard<std::mutex> g(lock); tick(*S, clockUs()); Event e; while (nextEvent(*S, e)) {} }
    if (n > 0) for (int i = 0; i < 17; i++) if (FD_ISSET(l[i], &f)) std::thread(serve, accept(l[i], nullptr, nullptr), htonl(INADDR_LOOPBACK + i), std::string(file)).detach();
  }
}
