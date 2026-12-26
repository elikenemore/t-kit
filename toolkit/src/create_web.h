#pragma once
// The guest network of the Create app and the small web page on it. The page runs in the web server's own task,
// so everything in State is only touched while holding a Lock.
#include "core.h"

namespace guest {
enum Act : uint8_t { WELCOME, BOARD, BUZZER, POLL, DROP, ACTS };
constexpr int NOTES = 24, PLAYERS = 16, TEXTS = 8, OPTIONS = 4, TEXT_MAX = 2000;
struct Note { uint32_t id, at; uint8_t color; char name[17], text[201]; };
struct Player { char key[17], name[17]; uint32_t ip, seen, slow, early; int score; int8_t vote; uint8_t color; bool out; };
struct Text { uint32_t id; uint16_t len; char name[17], data[TEXT_MAX + 1]; };
enum Round : uint8_t { CLOSED, OPEN, BUZZED };
struct State {
  Act act;
  char title[33], hello[201];
  Note notes[NOTES]; int noteN;            // oldest first
  Text texts[TEXTS]; int textN;
  Player players[PLAYERS]; int playerN;    // key[0] == 0: free
  Round round; int8_t order[PLAYERS]; uint16_t late[PLAYERS]; int buzzN; int64_t firstUs;  // order: who pressed, late: ms after the first
  char question[81], options[OPTIONS][33]; int optionN;
  uint32_t version, nextId;
};
struct Event { enum What : uint8_t { NAME, NOTE, BUZZ, VOTE, TEXT } what; char who[17], text[41]; uint8_t color; };
struct Phone { uint8_t mac[6]; uint32_t ip; int rssi; };

struct Lock { Lock(); ~Lock(); };
State* st();                     // nullptr before begin()
void begin();                    // makes the state and reads what was saved
void end();                      // closes everything, saves, frees
bool open(const String& name, const String& pass);
void close();
bool on();
void poll();                     // from the main loop
bool nextEvent(Event& e);
std::vector<Phone> phones();     // everyone on the network now
void touched(bool keep = true);  // call with the Lock held after changing State. keep: worth saving
void save();
void pretend(bool on);          // demo: nothing is written to the flash
void copy(char* to, size_t size, const char* from, bool lines = false);  // cuts at a whole character, no control characters

// What the person holding the device does (these take the Lock themselves)
void show(Act a);
void addNote(const char* name, const char* text, uint8_t color);
void removeNote(int i);
void removeText(int i);
void openBuzzers();
String judge(bool right);        // the name of who got the point, or whose turn it is now; "" = nobody
void ask(const char* question, const std::vector<String>& options);  // also clears the votes
int votes(int option);           // Lock held

extern const uint16_t COLORS[8];
}  // namespace guest
