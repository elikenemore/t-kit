// The games of the guest network. Runs the same on the device and on a computer (tools/guest_host.cpp).
// Whatever comes from a phone is cut to length and checked here before anybody sees it. A phone never gets what its owner must
// not know yet (the right answer, the word, who the spy is), because anyone can read the answers.
#include <ArduinoJson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include "guest_engine.h"

namespace guest {
const About ABOUT[ACTS] = {
  {"lobby", "Lobby", "See who is here and pick a game", 0, false},
  {"board", "Message board", "Leave a note for everyone", 0, false},
  {"buzzer", "Buzzers", "Somebody asks. Who presses first?", 0, false},
  {"poll", "Vote", "One question, everybody votes", 0, false},
  {"drop", "Text drop", "Share links and text with everyone here", 0, false},
  {"quiz", "Quiz", "Ten questions. Fast answers get more points", 1, true},
  {"spy", "Who is the spy?", "Everyone knows the word, except one", 3, true},
  {"draw", "Draw and guess", "One draws, the others guess what it is", 2, true},
  {"tug", "Tug of war", "Two teams. Tap as fast as you can", 2, true},
  {"quick", "Quick tap", "Wait for green, then tap", 1, true},
  {"rather", "Would you rather", "Two choices. Are you with the group?", 2, true},
  {"likely", "Most likely to", "Vote for the person it fits best", 3, true},
  {"party", "Party lights", "Change the lights and play sounds", 0, false},
};
const uint32_t COLORS[8] = {0x38BDF8, 0xFF6B78, 0xFFC93C, 0x4ADE80, 0xA78BFA, 0xFF9445, 0xF1F5FD, 0xF472B6};
const char* const SOUNDS[8] = {"Ding", "Coin", "Laser", "Jump", "Drum", "Fanfare", "Oh no", "Alarm"};

constexpr int64_t SEC = 1000000;
constexpr int64_t AWAY = 15 * SEC, QUIZ_US = 15 * SEC, DRAW_US = 70 * SEC, BREATH = SEC * 7 / 10;  // BREATH: everyone is done, but let the last tap show
constexpr int TUG_LEAD = 30;  // so many taps more per person pull the rope all the way
enum { USED_QUIZ, USED_WORD, USED_RATHER, USED_LIKELY };

static uint32_t anyDice() { static uint32_t x = 2463534242u; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; }
uint32_t (*dice)() = anyDice;
static int rnd(int n) { return n > 0 ? (int)(dice() % (uint32_t)n) : 0; }

// guest_words.cpp
int words();
void wordAt(int i, const char*& word, const char*& kind);
int rathers();
void ratherAt(int i, const char*& a, const char*& b);
int likelies();
const char* likelyAt(int i);

// ---------------------------------------------------------------- text
// One character of UTF-8. Returns its length, 0 = broken
static int glyph(const char* p, uint32_t& c) {
  const uint8_t* u = (const uint8_t*)p;
  if (u[0] < 0x80) { c = u[0]; return 1; }
  int n = u[0] >= 0xF0 && u[0] < 0xF5 ? 4 : u[0] >= 0xE0 && u[0] < 0xF0 ? 3 : u[0] >= 0xC2 && u[0] < 0xE0 ? 2 : 0;
  if (!n) return 0;
  c = u[0] & (0xFF >> (n + 1));
  for (int i = 1; i < n; i++) { if ((u[i] & 0xC0) != 0x80) return 0; c = c << 6 | (u[i] & 0x3F); }
  return n;
}
void copy(char* to, size_t size, const char* from, bool lines) {
  size_t n = 0;
  if (!from) from = "";
  while (*from) {
    uint32_t c;
    int k = glyph(from, c);
    if (!k) { from++; continue; }
    bool space = c < 0x21 || (c >= 0x7F && c <= 0xA0);
    bool hidden = c == '\r' || c == 0xAD || (c >= 0x200B && c <= 0x200F && c != 0x200D) || (c >= 0x2028 && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F) || c == 0xFEFF;  // 0x200D joins emoji
    if (hidden || (space && !n)) { from += k; continue; }
    if (n + (space ? 1 : k) >= size) break;
    if (space) to[n++] = lines && (c == '\n' || c == '\t') ? c : ' ';
    else { memcpy(to + n, from, k); n += k; }
    from += k;
  }
  while (n && (to[n - 1] == ' ' || to[n - 1] == '\n' || to[n - 1] == '\t')) n--;
  to[n] = 0;
}
static bool sameText(const char* a, const char* b) {
  for (; *a && *b; a++, b++) if ((*a >= 'A' && *a <= 'Z' ? *a + 32 : *a) != (*b >= 'A' && *b <= 'Z' ? *b + 32 : *b)) return false;
  return *a == *b;
}
static int plain(char* to, int size, const char* from) {  // "A Polar-bear" -> "polarbear"
  while (*from == ' ') from++;
  for (const char* skip : {"a ", "an ", "the "}) {
    size_t n = strlen(skip), i = 0;
    while (i < n && (from[i] | 32) == (skip[i] | 32)) i++;
    if (i == n) { from += n; break; }
  }
  int n = 0;
  for (; *from && n < size - 1; from++) {
    char c = *from;
    if (c >= 'A' && c <= 'Z') c += 32;
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) to[n++] = c;
  }
  to[n] = 0;
  return n;
}
static int apart(const char* a, int n, const char* b, int m) {  // letters to change, add or remove
  uint8_t row[48];
  if (n > 47 || m > 47) return 99;
  for (int j = 0; j <= m; j++) row[j] = j;
  for (int i = 1; i <= n; i++) {
    int diag = row[0];
    row[0] = i;
    for (int j = 1; j <= m; j++) {
      int up = row[j];
      row[j] = std::min({up + 1, row[j - 1] + 1, diag + (a[i - 1] != b[j - 1])});
      diag = up;
    }
  }
  return row[m];
}
static int judgeGuess(const char* guess, const char* word) {  // 2 right, 1 close, 0 no
  char g[48], w[48];
  int n = plain(g, sizeof g, guess), m = plain(w, sizeof w, word);
  if (!n) return 0;
  if (!strcmp(g, w) || (n == m + 1 && g[m] == 's' && !strncmp(g, w, m)) || (m == n + 1 && w[n] == 's' && !strncmp(g, w, n))) return 2;
  if (n >= 4 && m >= 4 && (strstr(g, w) || strstr(w, g))) return 1;
  return apart(g, n, w, m) <= (m >= 8 ? 2 : m >= 4 ? 1 : 0);
}
void mask(const State& s, char* to, size_t size) {
  size_t n = 0;
  for (int i = 0; s.word[i] && n + 3 < size; i++) {
    if (i) to[n++] = ' ';
    to[n++] = s.word[i] == ' ' ? ' ' : i < s.shown ? s.word[i] : '_';
  }
  to[n] = 0;
}

// ---------------------------------------------------------------- players and events
static void event(State& s, Event::What w, int player, const char* text = "") {
  if (s.evLen == 12) { s.evHead = (s.evHead + 1) % 12; s.evLen--; }
  Event& e = s.events[(s.evHead + s.evLen++) % 12];
  e = Event{};
  e.what = w;
  e.player = player;
  if (player >= 0) { e.color = s.players[player].color; copy(e.who, sizeof e.who, s.players[player].name); }
  copy(e.text, sizeof e.text, text);
}
bool nextEvent(State& s, Event& e) {
  if (!s.evLen) return false;
  e = s.events[s.evHead];
  s.evHead = (s.evHead + 1) % 12;
  s.evLen--;
  return true;
}
static bool exists(const State& s, int i) { return i >= 0 && i < PLAYERS && s.players[i].key[0]; }
int here(const State& s) { int n = 0; for (auto& p : s.players) n += p.key[0] && p.here; return n; }
static int around(const State& s, int64_t now) {  // phones go dark while people talk, so this looks further back than here
  int n = 0;
  for (auto& p : s.players) n += p.key[0] && now - p.seen < 90 * SEC;
  return n;
}
int votes(const State& s, int o) { int n = 0; for (auto& p : s.players) n += p.key[0] && p.pick == o; return n; }
int ranked(const State& s, int8_t* to) {
  int n = 0;
  for (int i = 0; i < PLAYERS; i++) if (s.players[i].key[0] && (s.players[i].here || s.players[i].score)) to[n++] = i;
  std::stable_sort(to, to + n, [&](int8_t a, int8_t b) { return s.players[a].score > s.players[b].score; });
  return n;
}
static int place(const State& s, int who) {
  for (int i = 0; i < s.buzzN; i++) if (s.order[i] == who) return i;
  return -1;
}
static int teamSize(const State& s, int team) { int n = 0; for (auto& p : s.players) n += p.key[0] && p.here && p.in && p.team == team; return n; }
static void clearRound(State& s) {
  s.armed = false;
  s.buzzN = 0;
  for (auto& p : s.players) { p.in = p.out = false; p.pick = -1; p.ms = -1; p.gain = 0; p.taps = 0; }
}
static void newInk(State& s) { s.inkN = 0; s.inkId = s.nextId++; }
static void phase(State& s, int64_t now, Phase p, int64_t us) { s.phase = p; s.beganUs = now; s.endsUs = us ? now + us : 0; s.version++; }
static bool running(const State& s) { return s.phase != WAIT && s.phase != OVER; }
// Somebody came in the middle: most games take them right away
static void joinRound(State& s, int i, int64_t now) {
  Player& p = s.players[i];
  if (p.in || !(s.phase == READY || s.phase == PLAY) || s.act == SPY || (s.act == QUICK && s.phase == PLAY)) return;
  if (s.act == TUG) p.team = teamSize(s, 1) < teamSize(s, 0);
  p.in = true;
  p.pick = -1;
  p.ms = -1;
  s.last[i] = now;
}

// ---------------------------------------------------------------- the games
static int fresh(State& s, int kind, int n) {  // a random one that was not used yet
  n = std::min(n, 320);
  if (n < 1) return -1;
  int left = 0;
  for (int i = 0; i < n; i++) left += !(s.used[kind][i / 8] >> (i % 8) & 1);
  if (!left) { memset(s.used[kind], 0, sizeof s.used[kind]); left = n; }
  int k = rnd(left);
  for (int i = 0; i < n; i++) if (!(s.used[kind][i / 8] >> (i % 8) & 1) && !k--) { s.used[kind][i / 8] |= 1 << (i % 8); return i; }
  return 0;
}
static int pickOne(const State& s, int not1 = -1) {  // a random player of this round
  int n = 0, got = -1;
  for (int i = 0; i < PLAYERS; i++) if (exists(s, i) && s.players[i].in && i != not1 && !rnd(++n)) got = i;
  return got;
}
static int turnsEach(const State& s) { return here(s) <= 3 ? 2 : 1; }
static int drawer(const State& s) {  // whoever drew least goes next
  int best = -1, most = turnsEach(s);
  for (int i = 0; i < PLAYERS; i++) if (exists(s, i) && s.players[i].here && s.turns[i] < most && (best < 0 || s.turns[i] < s.turns[best])) best = i;
  return best;
}
static void finish(State& s, int64_t now) {
  int8_t r[PLAYERS];
  s.who = -1;
  phase(s, now, OVER, 120 * SEC);  // then back to the lobby, so nobody waits for the person with the device
  if (ranked(s, r) && s.players[r[0]].score > 0) event(s, Event::WIN, r[0]);
}
static void wait(State& s) { phase(s, 0, WAIT, 0); clearRound(s); s.who = -1; }

static void nextRound(State& s, int64_t now) {
  const int next = s.act == DRAW ? drawer(s) : 0;
  if (s.act == TUG ? s.round >= 3 || s.wins[0] > 1 || s.wins[1] > 1 : s.act == DRAW ? next < 0 : s.round >= s.rounds) return finish(s, now);
  if (around(s, now) < ABOUT[s.act].least) return wait(s);
  clearRound(s);
  s.round++;
  s.gone = s.caught = false;
  s.won = -1;
  for (auto& p : s.players) p.in = p.key[0] && (p.here || (s.act == SPY && now - p.seen < 90 * SEC));
  int64_t ready = 3 * SEC;
  if (s.act == QUIZ) {
    int i = fresh(s, USED_QUIZ, questions(s.set));
    if (i < 0) return wait(s);
    Question q;
    question(s.set, i, q);
    copy(s.question, sizeof s.question, q.text);
    int at[4] = {0, 1, 2, 3};
    for (int k = 3; k; k--) std::swap(at[k], at[rnd(k + 1)]);
    for (int k = 0; k < 4; k++) { copy(s.options[k], sizeof s.options[k], q.options[at[k]]); if (at[k] == q.right) s.right = k; }
    s.optionN = 4;
  } else if (s.act == RATHER) {
    const char *a, *b;
    ratherAt(fresh(s, USED_RATHER, rathers()), a, b);
    copy(s.question, sizeof s.question, "Would you rather...");
    copy(s.options[0], sizeof s.options[0], a);
    copy(s.options[1], sizeof s.options[1], b);
    s.optionN = 2;
  } else if (s.act == LIKELY) {
    snprintf(s.question, sizeof s.question, "Who is most likely to %s?", likelyAt(fresh(s, USED_LIKELY, likelies())));
    s.optionN = 0;
  } else if (s.act == SPY || s.act == DRAW) {
    const char *w, *k;
    wordAt(fresh(s, USED_WORD, words()), w, k);
    copy(s.word, sizeof s.word, w);
    copy(s.hint, sizeof s.hint, k);
    s.shown = 0;
    if (s.act == SPY) { s.who = pickOne(s); s.first = pickOne(s); }
    else {
      s.who = next;
      s.turns[next]++;
      s.guessN = 0;
      newInk(s);
      int left = 0, each = turnsEach(s);
      for (int i = 0; i < PLAYERS; i++) if (exists(s, i) && s.players[i].here) left += std::max(0, each - s.turns[i]);
      s.rounds = s.round + left;
      ready = 5 * SEC;
    }
  } else if (s.act == TUG) {  // the teams stay for all rounds, unless people left
    s.rope = s.pull = 0;
    for (int d = teamSize(s, 0) - teamSize(s, 1); abs(d) > 1; d = teamSize(s, 0) - teamSize(s, 1))
      for (int i = PLAYERS - 1; i >= 0; i--) if (s.players[i].in && s.players[i].team == (d < 0)) { s.players[i].team ^= 1; break; }
  }
  phase(s, now, READY, ready);
  event(s, Event::ROUND, s.who >= 0 && s.act == DRAW ? s.who : -1);
}

static void begin(State& s, int64_t now) {  // READY is over
  int64_t us = 20 * SEC;
  if (s.act == QUIZ) us = QUIZ_US;
  if (s.act == DRAW) us = DRAW_US;
  if (s.act == SPY) return phase(s, now, TALK, 120 * SEC);
  if (s.act == QUICK) { int64_t w = 1800000 + rnd(4200) * 1000LL; s.goUs = now + w; us = w + 3 * SEC; }
  for (int i = 0; i < PLAYERS; i++) s.last[i] = now;
  phase(s, now, PLAY, us);
}

static void give(State& s, int i, int points) { s.players[i].gain += points; s.players[i].score += points; }
static void endRound(State& s, int64_t now) {
  int64_t show = 6 * SEC;
  int c[PLAYERS], most = 0;
  for (int i = 0; i < PLAYERS; i++) most = std::max(most, c[i] = votes(s, i));
  if (s.act == QUIZ) {
    int best = -1;
    for (int i = 0; i < PLAYERS; i++) if (exists(s, i) && s.players[i].in && s.players[i].pick == s.right) {
      give(s, i, 1000 - 500LL * std::min<int64_t>(s.players[i].ms, QUIZ_US / 1000) / (QUIZ_US / 1000));
      if (best < 0 || s.players[i].ms < s.players[best].ms) best = i;
    }
    if (best >= 0) event(s, Event::RIGHT, best, s.options[s.right]);
  } else if (s.act == RATHER) {
    show = 7 * SEC;
    if (c[0] != c[1]) for (int i = 0; i < PLAYERS; i++) if (exists(s, i) && s.players[i].pick == (c[1] > c[0])) give(s, i, 1);
  } else if (s.act == LIKELY) {
    show = 7 * SEC;
    for (int i = 0; i < PLAYERS; i++) if (most && exists(s, i) && c[i] == most) give(s, i, 1);
  } else if (s.act == SPY) {
    show = 14 * SEC;
    if (!s.gone) {
      s.caught = c[s.who] == most && most && std::count(c, c + PLAYERS, most) == 1;
      s.gone = !s.caught && now - s.players[s.who].seen > 90 * SEC;
    }
    if (!s.gone) {
      for (int i = 0; i < PLAYERS; i++) if (exists(s, i) && s.players[i].in && i != s.who && s.players[i].pick == s.who) give(s, i, 2);
      if (!s.caught) give(s, s.who, 3);
      else event(s, Event::RIGHT, s.who, s.word);
    }
  } else if (s.act == DRAW) {
    int sum = 0, n = 0;
    for (int i = 0; i < PLAYERS; i++) if (exists(s, i) && s.players[i].in && i != s.who) { n++; sum += s.players[i].gain; }
    if (!s.gone && n) give(s, s.who, sum / n);
    s.shown = 25;
  } else if (s.act == TUG) {
    s.won = s.rope < 0 ? 0 : s.rope > 0 ? 1 : -1;
    if (s.won >= 0) { s.wins[s.won]++; for (int i = 0; i < PLAYERS; i++) if (exists(s, i) && s.players[i].in && s.players[i].team == s.won) give(s, i, 1); }
  } else if (s.act == QUICK) {
    int8_t r[PLAYERS];
    int n = 0;
    for (int i = 0; i < PLAYERS; i++) if (exists(s, i) && s.players[i].in && s.players[i].ms >= 0) r[n++] = i;
    std::stable_sort(r, r + n, [&](int8_t a, int8_t b) { return s.players[a].ms < s.players[b].ms; });
    static const uint8_t P[] = {5, 3, 2};
    for (int i = 0; i < n; i++) give(s, r[i], i < 3 ? P[i] : 1);
    if (n) event(s, Event::RIGHT, r[0], (std::to_string(s.players[r[0]].ms) + " ms").c_str());
  }
  phase(s, now, SHOW, show);
}
static void start(State& s, int64_t now) {
  clearScores(s);
  memset(s.turns, 0, sizeof s.turns);
  s.wins[0] = s.wins[1] = 0;
  s.round = 0;
  s.rounds = s.act == QUIZ ? std::min(10, questions(s.set)) : s.act == QUICK ? 5 : s.act == SPY || s.act == TUG ? 3 : 8;
  if (s.act == QUIZ && strcmp(s.usedSet, s.set)) { copy(s.usedSet, sizeof s.usedSet, s.set); memset(s.used[USED_QUIZ], 0, sizeof s.used[USED_QUIZ]); }
  if (s.act == TUG) {  // random teams
    int n = 0, flip = rnd(2), ids[PLAYERS];
    for (int i = 0; i < PLAYERS; i++) if (exists(s, i) && s.players[i].here) ids[n++] = i;
    for (int i = n - 1; i > 0; i--) std::swap(ids[i], ids[rnd(i + 1)]);
    for (int i = 0; i < n; i++) s.players[ids[i]].team = (i + flip) & 1;
  }
  event(s, Event::START, -1, ABOUT[s.act].name);
  nextRound(s, now);
}
static void go(State& s, int64_t now) {  // this phase is over
  switch (s.phase) {
    case WAIT: if (ABOUT[s.act].game && !*waitsFor(s)) start(s, now); break;
    case READY: begin(s, now); break;
    case PLAY: case VOTE: endRound(s, now); break;
    case TALK: phase(s, now, VOTE, 40 * SEC); break;
    case SHOW: nextRound(s, now); break;
    case OVER: show(s, LOBBY); break;
  }
}
static bool done(const State& s) {  // nobody is left to wait for
  int n = 0;
  for (int i = 0; i < PLAYERS; i++) {
    const Player& p = s.players[i];
    if (!p.key[0] || !p.in || !(p.here || s.act == SPY) || (s.act == DRAW && i == s.who)) continue;
    n++;
    if (s.act == TUG || s.phase == TALK) return s.phase != TALK && abs(s.rope) >= 100;
    if (s.act == DRAW ? p.ms < 0 : s.act == QUICK ? p.ms < 0 && !p.out : p.pick < 0) return false;
  }
  return n;
}
void tick(State& s, int64_t now) {
  s.ticked = now;
  for (auto& p : s.players) if (p.key[0] && p.here && now - p.seen > AWAY) { p.here = false; s.version++; }
  if (s.phase == PLAY || s.phase == TALK || s.phase == VOTE) {
    bool draw = s.act == DRAW;
    if ((draw || s.act == SPY) && (!exists(s, s.who) || (draw && !s.players[s.who].here))) {  // not for a spy with a dark phone: the end would give them away
      s.gone = true;
      return endRound(s, now);
    }
    if (done(s) && s.endsUs > now + BREATH) { s.endsUs = now + BREATH; s.version++; }
    if (draw) {  // help for those who guess: the first letter after half the time, one more near the end
      int n = strlen(s.word), k = now - s.beganUs > DRAW_US * 8 / 10 && n > 4 ? 2 : now - s.beganUs > DRAW_US / 2 && n > 2 ? 1 : 0;
      if (k > s.shown) { s.shown = k; s.version++; }
    }
  } else if (s.phase == READY && s.act == DRAW && !(exists(s, s.who) && s.players[s.who].here)) return nextRound(s, now);
  if (s.endsUs && now >= s.endsUs) go(s, now);
}

// ---------------------------------------------------------------- what the person at the device does
void reset(State& s) {
  memset(&s, 0, sizeof s);
  s.version = dice() & 0xFFFFF;
  s.nextId = 1;
  s.right = s.who = s.first = s.light = s.sound = s.won = s.lightNow = s.lightBy = s.soundBy = s.soundNow = -1;
  for (auto& p : s.players) p.pick = p.ms = p.wish = -1;
  copy(s.title, sizeof s.title, "Welcome!");
  copy(s.hello, sizeof s.hello, "Nice to have you here. Take a seat, and pick a game.");
  copy(s.pollQ, sizeof s.pollQ, "What shall we eat?");
  copy(s.pollO[0], 41, "Pizza"); copy(s.pollO[1], 41, "Pasta"); copy(s.pollO[2], 41, "Something green");
  s.pollN = 3;
}
void show(State& s, Act a) {
  if (a >= ACTS || (s.act == a && s.phase == WAIT)) return;
  if (s.act == POLL) { memcpy(s.pollQ, s.question, sizeof s.pollQ); memcpy(s.pollO, s.options, sizeof s.pollO); s.pollN = s.optionN; }
  if (a == POLL) { memcpy(s.question, s.pollQ, sizeof s.pollQ); memcpy(s.options, s.pollO, sizeof s.pollO); s.optionN = s.pollN; }
  if (s.act != a) clearScores(s);
  if (a != LOBBY) for (auto& p : s.players) p.wish = -1;
  s.act = a;
  s.lightNow = s.lightBy = s.soundBy = s.soundNow = -1;
  wait(s);
}
void stop(State& s) { if (s.phase != WAIT) wait(s); }
void press(State& s, int64_t now) {
  if (s.act == BUZZER) { if (s.armed && !s.buzzN) { s.armed = false; s.version++; } else arm(s); return; }
  if (s.act == POLL) { for (auto& p : s.players) p.pick = -1; s.version++; return; }
  if (s.phase == READY) return;
  if (s.phase == OVER) { if (*waitsFor(s)) wait(s); else start(s, now); return; }
  go(s, now);
}
const char* pressDoes(const State& s) {
  if (s.act == BUZZER) return s.armed && !s.buzzN ? "Close" : s.buzzN ? "Next question" : "Go";
  if (s.act == POLL) return "New vote";
  if (!ABOUT[s.act].game) return "";
  switch (s.phase) {
    case WAIT: return *waitsFor(s) ? "" : "Start";
    case PLAY: return s.act == QUIZ ? "Show answer" : s.act == RATHER || s.act == LIKELY ? "Show votes" : s.act == DRAW ? "Show the word" : "End round";
    case TALK: return "Vote now";
    case VOTE: return "Who was it?";
    case SHOW: return s.act == TUG ? "Next" : s.round < s.rounds ? "Next" : "Who won?";
    case OVER: return "Again";
    default: return "";
  }
}
const char* waitsFor(const State& s) {
  int n = here(s), need = ABOUT[s.act].least;
  if (s.act == QUIZ && !questions(s.set)) return "No questions yet";
  return n >= need ? "" : need == 3 ? "Needs 3 players" : need == 2 ? "Needs 2 players" : "Nobody is here yet";
}
void clearScores(State& s) { for (auto& p : s.players) p.score = p.gain = 0; s.version++; }
void addNote(State& s, int64_t now, const char* name, const char* text, uint8_t color) {
  if (s.noteN == NOTES) { memmove(s.notes, s.notes + 1, sizeof(Note) * (NOTES - 1)); s.noteN--; }
  Note& n = s.notes[s.noteN++];
  n.id = s.nextId++;
  n.at = now;
  n.color = color & 7;
  copy(n.name, sizeof n.name, name);
  copy(n.text, sizeof n.text, text);
  s.version++;
  s.dirty = true;
}
void removeNote(State& s, int i) {
  if (i < 0 || i >= s.noteN) return;
  memmove(s.notes + i, s.notes + i + 1, sizeof(Note) * (--s.noteN - i));
  s.version++;
  s.dirty = true;
}
void removeText(State& s, int i) {
  if (i < 0 || i >= s.textN) return;
  memmove(s.texts + i, s.texts + i + 1, sizeof(Text) * (--s.textN - i));
  s.version++;
  s.dirty = true;
}
static void unbuzz(State& s, int i) {
  int at = place(s, i);
  if (at < 0) return;
  s.buzzN--;
  memmove(s.order + at, s.order + at + 1, s.buzzN - at);
  memmove(s.late + at, s.late + at + 1, (s.buzzN - at) * 2);
}
void kick(State& s, int i) {
  if (!exists(s, i)) return;
  auto& b = s.banned[s.banN++ % 6];
  copy(b.key, sizeof b.key, s.players[i].key);
  b.ip = s.players[i].ip;
  b.until = std::max(s.players[i].seen, s.ticked) + 600 * SEC;
  unbuzz(s, i);
  for (auto& p : s.players) if ((s.act == LIKELY || s.act == SPY) && p.pick == i) p.pick = -1;
  s.players[i] = Player{};
  s.players[i].pick = s.players[i].ms = s.players[i].wish = -1;
  s.version++;
}
void arm(State& s) { clearRound(s); s.armed = true; s.version++; }
int judge(State& s, bool right) {
  if (!s.buzzN) return -1;
  int i = s.order[0];
  s.version++;
  if (right) { give(s, i, 1); clearRound(s); return i; }
  s.players[i].out = true;  // wrong: the next in line, or open again for the others
  unbuzz(s, i);
  if (s.buzzN) return s.order[0];
  bool left = false;
  for (auto& q : s.players) left |= q.key[0] && q.here && !q.out;
  if (!left) clearRound(s);
  return -1;
}
void ask(State& s, const char* q, const char* const* o, int n) {
  copy(s.pollQ, sizeof s.pollQ, q);
  if (n > 0) for (int i = s.pollN = 0; i < n && s.pollN < OPTIONS; i++) { copy(s.pollO[s.pollN], sizeof s.pollO[0], o[i]); s.pollN += s.pollO[s.pollN][0] != 0; }
  if (s.act == POLL) {
    memcpy(s.question, s.pollQ, sizeof s.pollQ); memcpy(s.options, s.pollO, sizeof s.pollO); s.optionN = s.pollN;
    for (auto& p : s.players) p.pick = -1;
  }
  s.version++;
  s.dirty = true;
}

// ---------------------------------------------------------------- answers to the page
struct Out {
  std::string& o;
  void key(const char* k) {
    char c = o.back();
    if (c != '{' && c != '[' && c != ':') o += ',';
    if (k) { o += '"'; o += k; o += "\":"; }
  }
  void open(const char* k, char c) { key(k); o += c; }
  void close(char c) { o += c; }
  void n(const char* k, long v) { key(k); o += std::to_string(v); }
  void s(const char* k, const char* v) {
    key(k);
    o += '"';
    for (; *v; v++) {
      if (*v == '"' || *v == '\\') { o += '\\'; o += *v; }
      else if (*v == '\n') o += "\\n";
      else if ((uint8_t)*v < 0x20) o += ' ';
      else o += *v;
    }
    o += '"';
  }
};
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static void b64(std::string& o, const uint8_t* p, size_t n) {
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
    o += B64[v >> 18]; o += B64[v >> 12 & 63]; o += i + 1 < n ? B64[v >> 6 & 63] : '='; o += i + 2 < n ? B64[v & 63] : '=';
  }
}
struct Page { long v = -1; uint32_t ink = 0; int from = 0; };  // what the page already has

static bool inkNew(const State& s, const Page& g) { return s.act == DRAW && s.phase != WAIT && s.phase != OVER && (g.ink != s.inkId || g.from < s.inkN); }
static void writeInk(const State& s, const Page& g, Out& w) {
  constexpr int CHUNK = 1500;  // the page asks again at once for the rest
  int from = g.ink == s.inkId ? std::min(std::max(g.from, 0), s.inkN) : 0, n = std::min(CHUNK, s.inkN - from);
  w.open("ink", '{');
  w.n("k", s.inkId); w.n("i", from); w.n("n", s.inkN);
  w.key("d"); w.o += '"'; b64(w.o, (const uint8_t*)(s.ink + from), n * 2); w.o += '"';
  w.close('}');
}

static void write(const State& s, int64_t now, int me, const Page& g, bool internet, std::string& body) {
  Out w{body};
  if (g.v == (long)s.version) {
    if (me < 0 || !inkNew(s, g)) { body = "{\"same\":1}"; return; }
    body = "{";
    writeInk(s, g, w);
    w.close('}');
    return;
  }
  body.reserve(s.act == BOARD || s.act == DROP ? 7000 : 2500);
  body = "{";
  const bool game = ABOUT[s.act].game, play = s.phase == PLAY, shown = s.phase == SHOW;
  w.n("v", s.version); w.n("a", s.act); w.s("t", s.title); w.n("net", internet); w.n("n", here(s));
  if (me < 0) { w.key("me"); body += "null}"; return; }
  const Player& p = s.players[me];
  const bool drawing = s.act == DRAW && s.who == me;
  w.n("ph", s.phase); w.n("b", s.beganUs / 1000); w.n("r", s.round); w.n("rs", s.rounds); w.n("lead", s.guestsLead);
  if (s.endsUs) { w.n("left", std::max<int64_t>(0, s.endsUs - now) / 1000); w.n("len", (s.endsUs - s.beganUs) / 1000); }
  if (game && s.phase == WAIT) w.s("need", waitsFor(s));
  w.n("poll", s.phase == PLAY || s.phase == READY || s.act == BUZZER || s.act == PARTY ? std::max(250, std::min(400, 30 * here(s))) : game ? 700 : 1000);
  w.open("me", '{');
  w.n("i", me); w.n("s", p.score); w.n("in", p.in); w.n("out", p.out); w.n("team", p.team); w.n("pick", p.pick); w.n("ms", p.ms); w.n("wish", p.wish); w.n("taps", p.taps);
  w.close('}');
  w.open("p", '[');  // number, name, color, points, here, in this round, done, team, points of this round, ms
  for (int i = 0; i < PLAYERS; i++) if (exists(s, i) && (s.players[i].here || s.players[i].score || (s.act == SPY ? s.players[i].in : i == s.who))) {
    const Player& q = s.players[i];
    bool ready = s.act == DRAW || s.act == QUICK ? q.ms >= 0 : q.pick >= 0;
    w.open(nullptr, '[');
    w.n(nullptr, i); w.s(nullptr, q.name); w.n(nullptr, q.color); w.n(nullptr, q.score); w.n(nullptr, q.here); w.n(nullptr, q.in); w.n(nullptr, ready || q.out); w.n(nullptr, q.team);
    w.n(nullptr, shown ? q.gain : 0); w.n(nullptr, s.act == QUICK && shown ? q.ms : -1);
    w.close(']');
  }
  w.close(']');
  auto counts = [&](int n) { w.open("c", '['); for (int i = 0; i < n; i++) w.n(nullptr, votes(s, i)); w.close(']'); };
  auto choices = [&] { w.s("q", s.question); w.open("o", '['); for (int i = 0; i < s.optionN; i++) w.s(nullptr, s.options[i]); w.close(']'); };
  switch (s.act) {
    case LOBBY:
      w.s("w", s.hello);
      w.open("g", '[');
      for (int a = BOARD; a < ACTS; a++) {
        int n = 0;
        for (auto& q : s.players) n += q.key[0] && q.here && q.wish == a;
        w.open(nullptr, '['); w.n(nullptr, a); w.s(nullptr, ABOUT[a].name); w.s(nullptr, ABOUT[a].what); w.n(nullptr, ABOUT[a].least); w.n(nullptr, n); w.close(']');
      }
      w.close(']');
      break;
    case BOARD:
      w.open("notes", '[');
      for (int i = s.noteN - 1; i >= 0; i--) { w.open(nullptr, '['); w.s(nullptr, s.notes[i].name); w.s(nullptr, s.notes[i].text); w.n(nullptr, s.notes[i].color); w.n(nullptr, s.notes[i].id); w.close(']'); }
      w.close(']');
      break;
    case BUZZER:
      w.n("on", s.armed && !s.buzzN); w.n("at", place(s, me) + 1);
      w.open("order", '[');
      for (int i = 0; i < s.buzzN; i++) { w.open(nullptr, '['); w.n(nullptr, s.order[i]); w.n(nullptr, s.late[i]); w.close(']'); }
      w.close(']');
      break;
    case POLL: choices(); counts(s.optionN); break;
    case DROP:
      w.open("d", '[');
      for (int i = s.textN - 1; i >= 0; i--) {
        char start[161];
        copy(start, sizeof start, s.texts[i].data, true);
        w.open(nullptr, '['); w.n(nullptr, s.texts[i].id); w.s(nullptr, s.texts[i].name); w.s(nullptr, start); w.n(nullptr, s.texts[i].len > 160); w.close(']');
      }
      w.close(']');
      break;
    case QUIZ:
      w.s("set", s.set);
      if (s.phase == WAIT) {
        const char* names[16];
        int n = quizSets(names, 16);
        w.open("sets", '['); for (int i = 0; i < n; i++) w.s(nullptr, names[i]); w.close(']');
      }
      if (play || shown) choices();
      if (shown) { w.n("right", s.right); counts(s.optionN); }
      break;
    case RATHER: if (play || shown) choices(); if (shown) counts(s.optionN); break;
    case LIKELY: if (play || shown) w.s("q", s.question); if (shown) counts(PLAYERS); break;
    case SPY:
      if (s.phase == TALK || s.phase == VOTE) {
        w.n("first", s.first);
        if (p.in) { w.n("spy", me == s.who); if (me == s.who) w.s("hint", s.hint); else w.s("word", s.word); }
      }
      if (shown) { w.n("who", s.who); w.s("word", s.word); w.n("caught", s.caught); w.n("gone", s.gone); counts(PLAYERS); }
      break;
    case DRAW: {
      if (s.phase == WAIT || s.phase == OVER) break;
      char m[60];
      mask(s, m, sizeof m);
      w.n("who", s.who); w.n("gone", s.gone);
      if (s.phase != READY || drawing) { w.s("hint", s.hint); if (!drawing) w.s("mask", m); }
      if (drawing || shown || p.ms >= 0) w.s("word", s.word);
      w.open("guess", '[');
      for (int i = 0; i < s.guessN; i++) { w.open(nullptr, '['); w.n(nullptr, s.guesses[i].who); w.s(nullptr, s.guesses[i].text); w.close(']'); }
      w.close(']');
      if (inkNew(s, g)) writeInk(s, g, w);
      break;
    }
    case TUG:
      w.n("rope", s.rope); w.n("won", s.won);
      w.open("wins", '['); w.n(nullptr, s.wins[0]); w.n(nullptr, s.wins[1]); w.close(']');
      break;
    case QUICK: if (play) w.n("go", (s.goUs - now) / 1000); break;
    case PARTY:
      w.open("sounds", '['); for (auto n : SOUNDS) w.s(nullptr, n); w.close(']');
      w.n("light", s.lightNow); w.n("lightBy", s.lightBy); w.n("sound", s.soundNow); w.n("soundBy", s.soundBy);
      break;
    default: break;
  }
  w.close('}');
}

// ---------------------------------------------------------------- what the page asks
static bool goodKey(const char* k) {
  size_t n = strlen(k);
  if (n < 8 || n > 16) return false;
  for (; *k; k++) if (!(*k >= 'a' && *k <= 'z') && !(*k >= '0' && *k <= '9')) return false;
  return true;
}
static int find(const State& s, const char* key, uint32_t ip, int64_t now) {
  for (int i = 0; i < PLAYERS; i++) if (key[0] && !strcmp(s.players[i].key, key)) return i;
  // The sign-in window and the browser of one phone keep separate notes, so the same address is the same person. Not forever: it may go to another phone later
  for (int i = 0; i < PLAYERS; i++) if (exists(s, i) && ip && s.players[i].ip == ip && now - s.players[i].seen < 1200 * SEC) return i;
  return -1;
}
static bool isBanned(const State& s, const char* key, uint32_t ip, int64_t now) {
  for (auto& b : s.banned) if (b.key[0] && now < b.until && ((ip && b.ip == ip) || !strcmp(b.key, key))) return true;
  return false;
}
static int newPlayer(State& s, const char* key, int64_t now) {
  int slot = -1;
  for (int i = 0; i < PLAYERS && slot < 0; i++) if (!s.players[i].key[0]) slot = i;
  if (slot < 0) {  // full: whoever has been away longest makes room, unless they are in the middle of a round
    int64_t far = AWAY;
    for (int i = 0; i < PLAYERS; i++) if (!(running(s) && s.players[i].in) && place(s, i) < 0 && now - s.players[i].seen > far) { far = now - s.players[i].seen; slot = i; }
    if (slot < 0) return -1;
  }
  Player& p = s.players[slot];
  p = Player{};
  snprintf(p.key, sizeof p.key, "%s", key);
  p.pick = p.ms = p.wish = -1;
  p.color = slot & 7;
  s.turns[slot] = 0;
  s.slow[slot] = s.last[slot] = s.job[slot] = 0;
  return slot;
}
static void heard(State& s, int i, uint32_t ip, int64_t now) {
  Player& p = s.players[i];
  p.seen = now;
  if (ip) p.ip = ip;
  if (!p.here) { p.here = true; s.version++; }
  joinRound(s, i, now);
}
static void param(const char* q, const char* name, char* to, size_t size) {
  size_t n = strlen(name), k = 0;
  to[0] = 0;
  for (q = q ? q : ""; *q; q++) {
    if (!strncmp(q, name, n) && q[n] == '=') { for (q += n + 1; *q && *q != '&' && k < size - 1; q++) to[k++] = *q; to[k] = 0; return; }
    q = strchr(q, '&');
    if (!q) return;
  }
}
static void no(Reply& r, const char* why, int status = 400) { r.status = status; r.body = "{\"error\":\""; r.body += why; r.body += "\"}"; }

static bool named(State& s, int64_t now, int& me, const char* key, const char* want, uint32_t ip, Reply& r) {
  char name[17], base[15];
  copy(name, sizeof name, want);
  copy(base, sizeof base, want);
  if (!name[0]) { no(r, "Type a name first"); return false; }
  if (me < 0 && (me = newPlayer(s, key, now)) < 0) { no(r, "It is full right now. Try again in a moment", 503); return false; }
  for (int k = 2; k < 20; k++) {  // two people with one name get a number
    bool taken = false;
    for (int i = 0; i < PLAYERS; i++) taken |= i != me && exists(s, i) && sameText(s.players[i].name, name);
    if (!taken) break;
    snprintf(name, sizeof name, "%s %d", base, k);
  }
  Player& p = s.players[me];
  const bool first = !p.name[0];
  if (strcmp(p.name, name)) { snprintf(p.name, sizeof p.name, "%s", name); s.version++; }
  if (first) event(s, Event::JOIN, me);
  heard(s, me, ip, now);
  return true;
}
static void lead(State& s, int64_t now, JsonObjectConst d) {
  const char* what = d["do"] | "";
  if (!s.guestsLead || now < s.leadAt) return;  // two people press the same button at once: that is one press
  s.leadAt = now + 400000;
  if (!strcmp(what, "pick")) {
    int a = d["a"] | -1;
    if (!running(s) && a >= 0 && a < ACTS) show(s, (Act)a);
  } else if (!strcmp(what, "go")) {
    if ((d["ph"] | -1) == (int)s.phase && (d["r"] | -1) == (int)s.round) press(s, now);
  } else if (!strcmp(what, "stop")) stop(s);
  else if (!strcmp(what, "set")) {
    const char* names[16];
    const char* t = d["t"] | "";
    int n = quizSets(names, 16);
    if (s.phase == WAIT && !*t) { s.set[0] = 0; s.version++; }
    for (int i = 0; i < n; i++) if (s.phase == WAIT && !strcmp(t, names[i])) { copy(s.set, sizeof s.set, t); s.version++; }
  } else if (!strcmp(what, "right") || !strcmp(what, "wrong")) { if (s.act == BUZZER) judge(s, what[0] == 'r'); }
  else if (!strcmp(what, "ask") && s.act == POLL) {
    const char* o[OPTIONS];
    char q[161];
    int n = 0;
    copy(q, sizeof q, d["q"] | "");
    for (JsonVariantConst v : d["o"].as<JsonArrayConst>()) if (n < OPTIONS && v.is<const char*>()) { char t[41]; copy(t, sizeof t, v.as<const char*>()); if (t[0]) o[n++] = v.as<const char*>(); }
    if (q[0] && n > 1) ask(s, q, o, n);
  }
}
static void drawInk(State& s, JsonObjectConst d) {
  if ((d["k"] | 0u) != s.inkId) return;
  if (d["clear"].is<int>()) return newInk(s);
  if (d["undo"].is<int>()) {
    int i = d["n"] | -1;  // where that line began on the page. It may not be here yet
    if (i < 0) for (i = s.inkN - 1; i > 0 && s.ink[i].x != 255;) i--;
    s.inkN = std::min(s.inkN, std::max(i, 0));
    s.inkId = s.nextId++;
    return;
  }
  const char* c = d["d"] | "";
  int at = d["n"] | -1, skip = s.inkN - at;  // a chunk that came twice is not drawn twice
  if (at < 0 || skip < 0) return;
  uint32_t v = 0;
  int bits = 0, have = -1;
  for (; *c && *c != '='; c++) {
    const char* p = strchr(B64, *c);
    if (!p) return;
    v = v << 6 | (p - B64);
    bits += 6;
    if (bits < 8) continue;
    bits -= 8;
    int b = v >> bits & 255;
    if (have < 0) { have = b; continue; }
    if (skip-- <= 0 && s.inkN < INK && (have == 255 ? b < 8 : have < 240 && b < 180 && s.inkN)) s.ink[s.inkN++] = {(uint8_t)have, (uint8_t)b};
    have = -1;
  }
}
static bool guessed(State& s, int64_t now, int me, const char* text, Reply& r) {  // true: tell them it was close
  Player& p = s.players[me];
  char t[25];
  copy(t, sizeof t, text);
  if (!t[0] || s.phase != PLAY || me == s.who || !p.in || p.ms >= 0 || now < s.slow[me]) return false;
  s.slow[me] = now + 300000;
  int j = judgeGuess(t, s.word);
  if (j == 2) {
    p.ms = (now - s.beganUs) / 1000;
    give(s, me, 100 - 60 * std::min<int64_t>(p.ms, DRAW_US / 1000) / (DRAW_US / 1000));
    event(s, Event::RIGHT, me);
    s.version++;
  } else if (!j) {  // a close one is only told to the person who made it
    if (s.guessN == GUESSES) { memmove(s.guesses, s.guesses + 1, sizeof(Guess) * (GUESSES - 1)); s.guessN--; }
    s.guesses[s.guessN].who = me;
    memcpy(s.guesses[s.guessN++].text, t, sizeof t);
    s.version++;
  }
  return j == 1;
}
static void tapped(State& s, int64_t now, int me, JsonObjectConst d) {
  Player& p = s.players[me];
  if (s.phase != PLAY || !p.in) return;
  if (s.act == TUG) {
    int most = 4 + (now - s.last[me]) * 14 / SEC, n = std::min(std::max(d["n"] | 0, 0), most);  // nobody taps faster than that
    s.last[me] = now;
    if (!n || abs(s.pull) >= 10000) return;
    p.taps += n;
    s.pull += (p.team ? 1 : -1) * n * 10000 / (TUG_LEAD * std::max(1, teamSize(s, p.team)));
    s.pull = std::max(-10000, std::min(10000, s.pull));
    s.rope = s.pull / 100;
    s.version++;
  } else if (s.act == QUICK && !p.out && p.ms < 0) {
    int ms = d["ms"] | -1;
    if (ms < 80) p.out = true;  // before green, or too fast to be real
    else if (now + SEC / 4 >= s.goUs + ms * 1000LL) p.ms = std::min(ms, 5000);
    else return;
    s.version++;
  }
}

static void post(State& s, int64_t now, const Asked& a, Reply& r, int& me, Page& page, const char*& extra) {
  JsonDocument doc;
  if (deserializeJson(doc, a.body, a.bodyLen, DeserializationOption::NestingLimit(4)) || !doc.is<JsonObject>()) return no(r, "Please use the page");
  JsonObjectConst d = doc.as<JsonObjectConst>();
  const char* key = d["id"] | "";
  const char* path = a.path;
  if (!goodKey(key)) return no(r, "Please use the page");
  page.v = d["v"] | -1L;
  page.ink = d["k"] | 0u;
  page.from = d["i"] | 0;
  if (isBanned(s, key, a.ip, now)) return no(r, "The host asked you to leave", 403);
  me = find(s, key, a.ip, now);
  if (!strcmp(path, "/name")) { page.v = -1; named(s, now, me, key, d["name"] | "", a.ip, r); return; }
  if (me < 0) return no(r, "Say your name first", 409);
  Player& p = s.players[me];
  heard(s, me, a.ip, now);
  const uint32_t job = d["j"] | 0u;
  if (job && job == s.job[me]) return;  // done already, only the answer got lost
  s.job[me] = job;
  const char* text = d["t"] | "";
  if (!strcmp(path, "/buzz")) {
    if (s.act != BUZZER) return;
    if (!s.armed || now < s.last[me]) { s.last[me] = now + 700000; if (!s.armed) extra = "early"; return; }  // hammering does not help
    if (p.out || place(s, me) >= 0 || s.buzzN >= PLAYERS) return;
    if (!s.buzzN) { s.firstUs = now; event(s, Event::BUZZ, me); }
    s.late[s.buzzN] = std::min<int64_t>((now - s.firstUs) / 1000, 65000);
    s.order[s.buzzN++] = me;
    s.version++;
  } else if (!strcmp(path, "/vote")) {
    const long b = s.beganUs / 1000;
    if ((d["b"] | b) != b) return;  // the page was asleep and still showed the question before
    int o = d["o"] | -1;
    bool person = s.act == LIKELY || s.act == SPY;
    if (s.act == POLL ? o < 0 || o >= s.optionN : (s.phase != (s.act == SPY ? VOTE : PLAY)) || !p.in || (person ? !exists(s, o) || !(s.players[o].in || s.act == LIKELY) || (s.act == SPY && o == me) : (s.act != QUIZ && s.act != RATHER) || o < 0 || o >= s.optionN)) return;
    if (p.pick == o || (s.act == QUIZ && p.pick >= 0)) return;
    if (p.pick < 0) event(s, Event::VOTE, me, s.act == POLL ? s.options[o] : "");
    p.pick = o;
    p.ms = (now - s.beganUs) / 1000;
    s.version++;
  } else if (!strcmp(path, "/guess")) { if (s.act == DRAW && guessed(s, now, me, text, r)) extra = "close"; }
  else if (!strcmp(path, "/ink")) { if (s.act == DRAW && s.phase == PLAY && s.who == me) drawInk(s, d); }
  else if (!strcmp(path, "/tap")) tapped(s, now, me, d);
  else if (!strcmp(path, "/wish")) {
    int w = d["a"] | -1;
    if (s.act == LOBBY && w < ACTS && w != p.wish) { p.wish = w < BOARD ? -1 : w; s.version++; }
  } else if (!strcmp(path, "/play")) {
    if (s.act != PARTY || now < s.slow[me]) return;
    int c = d["c"] | -1, o = d["s"] | -1;
    if (c >= 0 && c <= 0xFFFFFF) { char t[8]; snprintf(t, sizeof t, "#%06X", c); s.light = s.lightNow = c; s.lightBy = me; event(s, Event::LIGHT, me, t); }
    else if (o >= 0 && o < 8) { s.sound = s.soundNow = o; s.soundBy = me; event(s, Event::SOUND, me, SOUNDS[o]); }
    else return;
    s.slow[me] = now + 900000;
    s.version++;
  } else if (!strcmp(path, "/lead")) lead(s, now, d);
  else if (!strcmp(path, "/note") || !strcmp(path, "/drop")) {
    bool note = path[1] == 'n';
    if (s.act != (note ? BOARD : DROP)) return no(r, "That is closed right now", 409);
    if (now < s.slow[me]) return no(r, "One moment, not so fast", 429);
    char line[41];
    copy(line, sizeof line, text);
    if (!line[0]) return no(r, "Write something first");
    s.slow[me] = now + SEC * 3 / 2;
    if (note) addNote(s, now, p.name, text, p.color);
    else {
      if (s.textN == TEXTS) removeText(s, 0);
      Text& t = s.texts[s.textN++];
      t.id = s.nextId++;
      memcpy(t.name, p.name, sizeof t.name);
      copy(t.data, sizeof t.data, text, true);
      t.len = strlen(t.data);
      s.version++;
      s.dirty = true;
    }
    event(s, note ? Event::NOTE : Event::TEXT, me, line);
  } else no(r, "There is nothing here", 404);
}

// How phones test for the internet. After joining they hear "all fine": the sign-in window can close and they stay on this Wi-Fi
static bool probe(const char* path, Reply& r) {
  static const char APPLE[] = "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>";
  static const struct { const char *path, *type, *body; } P[] = {{"/generate_204", "", ""}, {"/gen_204", "", ""}, {"/hotspot-detect.html", "text/html", APPLE}, {"/library/test/success.html", "text/html", APPLE},
    {"/connecttest.txt", "text/plain", "Microsoft Connect Test"}, {"/ncsi.txt", "text/plain", "Microsoft NCSI"}, {"/success.txt", "text/plain", "success\n"}};
  for (auto& p : P) if (!strcmp(path, p.path)) { r.status = p.body[0] ? 200 : 204; r.type = p.type; r.body = p.body; return true; }
  return false;
}

void handle(State& s, int64_t now, const Asked& a, Reply& r) {
  int me = -1;
  Page page;
  const char* extra = nullptr;
  if (!strcmp(a.method, "POST")) {
    post(s, now, a, r, me, page, extra);
    if (r.status != 200) { if (me >= 0) s.job[me] = 0; return; }
  } else if (!strcmp(a.path, "/s")) {
    char key[20], v[16], k[16], i[16];
    param(a.query, "id", key, sizeof key); param(a.query, "v", v, sizeof v); param(a.query, "k", k, sizeof k); param(a.query, "i", i, sizeof i);
    if (!goodKey(key)) key[0] = 0;
    if (isBanned(s, key, a.ip, now)) { r.body = "{\"kicked\":1}"; return; }
    me = find(s, key, a.ip, now);
    if (me >= 0) {
      heard(s, me, a.ip, now);
      if (strcmp(key, s.players[me].key) && key[0]) { r.body = "{\"id\":\""; r.body += s.players[me].key; r.body += "\"}"; return; }  // the page takes this over and asks again
    }
    page.v = v[0] ? strtol(v, nullptr, 10) : -1;
    page.ink = strtoul(k, nullptr, 10);
    page.from = atoi(i);
  } else if (!strncmp(a.path, "/t/", 3)) {
    uint32_t id = strtoul(a.path + 3, nullptr, 10);
    for (int i = 0; i < s.textN; i++) if (s.texts[i].id == id) { r.type = "text/plain; charset=utf-8"; r.body.assign(s.texts[i].data, s.texts[i].len); return; }
    return no(r, "That text is gone", 404);
  } else if (!strcmp(a.path, "/")) { r.page = true; r.type = "text/html; charset=utf-8"; return; }
  else if (!strcmp(a.path, "/favicon.ico")) return no(r, "None", 404);
  else {
    if (find(s, "", a.ip, now) >= 0 && probe(a.path, r)) return;
    r.status = 302;
    r.location = "http://192.168.44.1/";
    return;
  }
  write(s, now, me, page, a.internet, r.body);
  if (extra) { r.body.pop_back(); r.body += ",\""; r.body += extra; r.body += "\":1}"; }
}
}  // namespace guest
