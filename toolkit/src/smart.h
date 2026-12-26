#pragma once
// The network side of the Smart home app: finds devices, keeps their state, sends what the knob wants. One task does all of it.
// The app works on copies (snapshot, get) and leaves wishes (want); nothing here draws, nothing here blocks the main loop.
#include "core.h"
#include "smart_parse.h"

namespace smart {
enum Kind : uint8_t { ROKU, SPEAKER, SONOS, CAST, BRIDGE, HUE, WLED, WIZ, GOVEE, LIFX, KASA, SHELLY, TASMOTA, TUYA, KINDS };
enum Trouble : uint8_t { FINE, BLOCKED, NEEDS_KEY, NEEDS_LOGIN, FIXED_VOLUME, NOT_PAIRED, WRONG_KEY };
constexpr int MAX_DEVICES = 24, MAX_HEARD = 40, MAX_CHANNELS = 64, ICON_W = 64, ICON_H = 48, MAX_POINTS = 40;

// What the owner wants next. Targets overwrite each other, steps add up, so a fast knob never makes a queue.
struct Want {
  enum : uint16_t { ON = 1, LEVEL = 2, COLOUR = 4, WHITE = 8, EFFECT = 16, PLAY = 32, TRACK = 64, MUTE = 128, STEP = 256, KEY = 512, LAUNCH = 1024, TYPE = 2048, POINT = 4096 };
  uint16_t what = 0;
  bool on = false, play = false, mute = false, tell = false;  // tell: say how it went, even when it went well
  bool textFirst = false;           // the text was typed before the buttons that wait
  int16_t level = 0, hue = 0, sat = 0, kelvin = 0, effect = 0;
  int8_t track = 0, step = 0;
  uint8_t keys[10] = {}, keyN = 0;  // Roku buttons waiting, see KEYS
  char app[40] = "";                // Roku app to open
  char text[72] = "";               // Roku text to type
  void add(const Want& more);       // on top of what still waits
};

struct Device {
  char id[44] = "";  // stays the same when the address changes: kind and serial number or MAC
  char name[32] = "", model[32] = "";
  Kind kind = ROKU;
  uint8_t sub = 0;        // a variant of the kind, see smart_talk.cpp
  uint16_t top = 100;     // the number that means full volume
  uint32_t ip = 0;        // network order
  uint16_t port = 0;
  uint8_t mac[6] = {};
  char about[104] = "";   // what identify() needs to ask it again who it is
  char path[100] = "", path2[100] = "", key[64] = "";
  bool fav = false, named = false;  // named: the owner chose the name
  // what it can do
  bool switches = false, dims = false, colours = false, whites = false, effects = false, plays = false, sounds = false, tv = false;
  Trouble trouble = FINE;
  // how it is. online: it said who it is and answers. known: its state was read once. -1 = not known. real: the level it last told us itself
  bool known = false, online = false, on = false, muted = false, playing = false;
  int16_t level = -1, real = -1, hue = 30, sat = 80, kelvin = 0, effect = -1;
  int pos = -1, len = -1;
  float watts = -1;
  char now[64] = "", by[48] = "";
  uint32_t heardAt = 0, polledAt = 0, touchedAt = 0, sentAt = 0;
  uint8_t fails = 0;
  Want want;
  bool light() const { return dims || colours || whites; }
  uint16_t colour() const;  // for the screen: the light's own colour, the kind's colour for the rest
};

// "Smart Life" devices are a list of settings, whatever the maker built in. The usual ones also work like any light, all of them on the page All settings.
enum PointKind : uint8_t { P_SWITCH, P_NUMBER, P_CHOICE, P_COLOUR, P_TEXT, P_RAW };
struct Point {
  uint8_t id;
  PointKind kind;
  bool writes, known, guessed, wanted;  // guessed: nobody described it. wanted: a new value waits to be sent
  char code[32], name[32], unit[8];
  int min, max, step, value;            // as the device counts: 215 with scale 1 is 21.5
  uint8_t scale;
  char text[72];                        // the value of all kinds but switches and numbers
  const char* range;                    // all choices, see pointChoice(). Good until the next fetch or stop(), so read the points again in every loop
  uint32_t touchedAt;
};

struct Channel { char id[40]; char name[28]; bool input; };  // an app or an input of a Roku. id goes back to it, so only safe ones are kept
struct Heard { uint32_t ip; char name[40]; char what[36]; char says[140]; char maker[40]; Icon icon; uint8_t rank; uint32_t at; };  // one address that announced itself
struct Note { char id[44]; bool ok, asked; char text[84]; };  // how something went, for a toast or an event

extern const char* const KEYS[];  // Roku button names
enum Key : uint8_t { K_UP, K_DOWN, K_LEFT, K_RIGHT, K_OK, K_BACK, K_HOME, K_OPTIONS, K_REPLAY, K_REWIND, K_PLAY, K_FORWARD, K_MUTE, K_POWER, K_FIND, K_VOLUP, K_VOLDOWN, K_POWERON, K_POWEROFF, K_ENTER, K_BACKSPACE, K_COUNT };
const char* kindName(Kind k);
Icon kindIcon(const Device& d);
const char* effectName(const Device& d, int i);  // "" past the end. The names of a WLED strip arrive after focus()
int effectCount(const Device& d);

bool start();    // loads the saved ones and starts the task. false = no memory
void stop();     // waits until the task is gone (well under a second)
bool running();
void look();     // search now
bool looking();
int snapshot(Device* out, int max, bool all = false);  // favourites first. all: also the Hue bridges that only stand behind their rooms
bool get(const char* id, Device& out);
bool want(const char* id, const std::function<void(Device&, Want&)>& f);  // changes the shown state at once and wakes the task
void focus(const char* id, bool withChannels = false);  // the page that is open is asked more often. "" = none
void again(const char* id);                         // forget what was wrong with it and ask it now
bool pair(const char* id);                          // Hue: start asking the bridge for a key, 30 s
int pairLeft();                                     // seconds left, 0 = not pairing
bool addAddress(const char* text);                  // "192.168.1.20" or with ":8060". false = no home address
bool adding();
void forget(const char* id);
void rename(const char* id, const char* name);
void favourite(const char* id, bool on);
int heard(Heard* out, int max);
int channels(Channel* out, int max, bool* done = nullptr);  // of the Roku in focus. done: the list has come (or never will)
const uint16_t* logo(int channel);                  // ICON_W x ICON_H, ready for the screen, good until focus() changes; nullptr = none (yet)
bool note(Note& out);                               // the next one, main loop
void saveSoon();
void saveIfDue(bool now = false);                   // main loop: writes /smart.json

// Smart Life (Tuya), see smart_tuya.cpp. All of it main loop only
int points(const Device& d, Point* out, int max);
int pointsToSet(const Device& d);                   // how many of them can be changed
bool setPoint(const Device& d, uint8_t id, int value, const char* text = nullptr);
String setPointText(const Device& d, const String& args);  // "<code or number> <value>". Returns what is wrong with it, "" = on its way
const char* pointChoice(const Point& p, int i);     // "" past the end
String pointText(const Point& p);                   // its value in words
String pointNumber(const Point& p, int v);
bool pointColour(const Point& p, Rgb& c, int* hue = nullptr, int* sat = nullptr, int* val = nullptr);
void colourDigits(const Point& p, int hue, int sat, int val, char* out, size_t size);
void tellPoints(const Device& d, JsonArray to);
void tuyaCommand(const String& args);
void tuyaLoop();
bool tuyaFetch();                                   // start asking for the keys. false = no project or no Wi-Fi
bool tuyaBusy();                                    // asking the maker's cloud for keys
bool tuyaReady();                                   // it has the two texts that takes
String tuyaSays();
}  // namespace smart

namespace net { void quick(bool on); }  // from core_internal.h: answers at once instead of saving power
