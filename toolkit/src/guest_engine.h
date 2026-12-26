#pragma once
// What happens on the guest network: who is there, what they are doing together, and the games. Plain C++ without Arduino,
// so tools/guest_host.cpp can run the very same code and page on a computer. The device side is guest.h.
// Times are microseconds since the start (esp_timer_get_time()). ip addresses are in network order, as lwIP and WiFi use them.
#include <stdint.h>
#include <string>

namespace guest {
enum Act : uint8_t { LOBBY, BOARD, BUZZER, POLL, DROP, QUIZ, SPY, DRAW, TUG, QUICK, RATHER, LIKELY, PARTY, ACTS };
constexpr int PLAYERS = 16, NOTES = 24, TEXTS = 8, OPTIONS = 4, TEXT_MAX = 2000, INK = 6000, GUESSES = 6;

struct About { const char *id, *name, *what; uint8_t least; bool game; };  // least: players it needs. game: has rounds and points
extern const About ABOUT[ACTS];

struct Player {                 // key[0] == 0: a free place. The place number stays the same while someone is here
  char key[17], name[17];
  uint32_t ip; int64_t seen;    // here: heard in the last 15 s
  uint8_t color, team; bool here, in, out;   // in: plays this round. out: too early, or already had the turn
  int score, gain;              // points in this game, and what the last round gave
  int8_t pick;                  // the answer, vote or guess of this round, -1 = none yet
  int32_t ms;                   // how fast, in this round. -1 = nothing yet
  uint16_t taps;
  int8_t wish;                  // the Act they would like to play, -1 = none
};
struct Note { uint32_t id; int64_t at; uint8_t color; char name[17], text[201]; };
struct Text { uint32_t id; uint16_t len; char name[17], data[TEXT_MAX + 1]; };
struct Dot { uint8_t x, y; };   // the drawing is 240 wide and 180 high. x == 255: the pen goes up, y is then the next color (0-7). A drawing begins with one of these
struct Guess { int8_t who; char text[25]; };
struct Event {
  enum What : uint8_t { JOIN, NOTE, BUZZ, VOTE, TEXT, START, ROUND, RIGHT, WIN, LIGHT, SOUND } what;
  int8_t player; char who[17], text[41]; uint8_t color;
};

enum Phase : uint8_t {
  WAIT,   // the activity is chosen, nothing runs: press() starts it
  READY,  // three, two, one: endsUs says when it begins
  PLAY,   // answering, guessing, drawing, tapping
  TALK,   // SPY: the round of talking
  VOTE,   // SPY: who is it
  SHOW,   // the answer and who got points
  OVER,   // the podium
};
struct State {
  Act act; Phase phase; uint8_t round, rounds;      // round counts from 1
  int64_t beganUs, endsUs;      // of this phase. endsUs 0 = until someone presses
  Player players[PLAYERS];
  bool guestsLead;              // guests may pick and start things too, so it goes on while the owner uses another app
  // every activity
  char title[33], hello[201];
  Note notes[NOTES]; int noteN;                     // oldest first
  Text texts[TEXTS]; int textN;
  // BUZZER: order holds player numbers, who pressed first comes first, late is ms after the first
  bool armed; int8_t order[PLAYERS]; uint16_t late[PLAYERS]; int buzzN; int64_t firstUs;
  // POLL, QUIZ, RATHER: question and options. LIKELY: question, and people vote for a player number. Votes are in Player::pick
  char question[161], options[OPTIONS][41]; int optionN; int8_t right;
  char set[25];                 // QUIZ: which questions, "" = everything
  // SPY and DRAW
  char word[25], hint[25];      // the secret, and its kind ("Animal")
  int8_t who;                   // the spy, or who draws. -1 = nobody
  int8_t first;                 // SPY: who talks first
  Dot ink[INK]; int inkN; uint32_t inkId;           // inkId changes when the drawing starts over
  // TUG: -100 (team 0 has won) to 100 (team 1 has won)
  int rope;
  // PARTY: what guests did to the lights and the speaker. The device reads and clears them
  int32_t light;                // 0xRRGGBB, -1 = nothing new
  int8_t sound;                 // 0-7, -1 = nothing new
  uint32_t version, nextId;     // version goes up with every change a page has to know
  bool dirty;                   // worth saving
  // more, all of it fine to show on the device
  char pollQ[161], pollO[OPTIONS][41]; int pollN;   // keeps the vote's question while another game uses question and options
  Guess guesses[GUESSES]; int guessN;               // DRAW: wrong guesses, oldest first
  uint8_t shown;                // DRAW: so many letters of the word are given away by now. mask() makes the text
  bool caught, gone;            // SPY: the group found the spy. gone: the spy or the one who draws left, no points
  uint8_t wins[2]; int8_t won;  // TUG: rounds won by each team, and who won this one (-1 = a draw)
  int64_t goUs;                 // QUICK: when it turns green
  int32_t lightNow;             // PARTY: the color now, -1 = none yet
  int8_t lightBy, soundBy, soundNow;
  // only for the engine
  int pull;
  uint8_t turns[PLAYERS];
  int64_t slow[PLAYERS], last[PLAYERS], leadAt, ticked;
  uint32_t job[PLAYERS];        // the last thing each phone sent
  char usedSet[25]; uint8_t used[4][40];
  struct { char key[17]; uint32_t ip; int64_t until; } banned[6]; int banN;
  Event events[12]; uint8_t evHead, evLen;
};

// ---- what the person at the device does. A Lock (guest.h) must be held
void reset(State& s);                                // an empty lobby
void show(State& s, Act a);                          // go to this activity, in WAIT
void press(State& s, int64_t now);                   // the one big button: start, end the round early, next round, again
const char* pressDoes(const State& s);               // what it does now, for the button: "Start", "Show answer", "Next", "Again". "" = nothing
const char* waitsFor(const State& s);                // why it can't start: "Needs 3 players". "" = it can
void stop(State& s);                                 // back to WAIT, points stay
void clearScores(State& s);
void addNote(State& s, int64_t now, const char* name, const char* text, uint8_t color);
void removeNote(State& s, int i);
void removeText(State& s, int i);
void kick(State& s, int player);
void arm(State& s);                                  // BUZZER: ready for the next question
int judge(State& s, bool right);                     // BUZZER: gives the point or passes the turn. The player number, -1 = nobody
void ask(State& s, const char* question, const char* const* options, int n);  // POLL
int votes(const State& s, int option);               // for LIKELY: option is a player number
int here(const State& s);                            // how many players are here
int ranked(const State& s, int8_t* to);              // player numbers by score, best first. How many
void mask(const State& s, char* to, size_t size);    // DRAW: "_ a _ _", what those who guess see
void copy(char* to, size_t size, const char* from, bool lines = false);  // for text from people: no control characters, cut at a whole character

// ---- time and the web
void tick(State& s, int64_t now);                    // from the main loop: ends phases, notices who left
struct Asked { const char *method, *path, *query, *body; size_t bodyLen; uint32_t ip; bool internet; };  // internet: guests get it once they joined
struct Reply { int status = 200; std::string type = "application/json", body, location; bool page = false; };  // page: send the packed guest page
void handle(State& s, int64_t now, const Asked& a, Reply& r);
bool nextEvent(State& s, Event& e);

// ---- words and questions, in guest_words.cpp. Own quiz sets are added by the device
struct Question { const char* text; const char* options[4]; const char* set; uint8_t right; };
int questions(const char* set);                      // how many. set "" = all
void question(const char* set, int i, Question& q);
int quizSets(const char** to, int most);             // the names
void ownQuiz(Question* list, int n);                 // the caller keeps the memory. They come under the set "Mine"
extern uint32_t (*dice)();                           // random numbers: esp_random on the device

extern const uint32_t COLORS[8];                     // 0xRRGGBB, the same on the page and the device
extern const char* const SOUNDS[8];                  // names of the PARTY sounds
}  // namespace guest
