#pragma once
// The Bluetooth devices the Create app can be. One at a time. Everything here is called from the main loop.
#include "core.h"

namespace maker {
enum Kind : uint8_t { REMOTE, SLIDES, WHEEL, PAD, MIDI, BUTTON, SENSOR, BEACON, OWN, KINDS };
using Bytes = std::vector<uint8_t>;
// The air carries two packets of at most 31 bytes: the advert, and more for whoever asks.
struct Packet { Bytes advert, more; bool connectable = true; uint16_t ms = 100; };

bool start(Kind k, const String& name, const Packet& p);
void stop();
bool running();
int link();                      // 0 nobody, 1 connected but not paired yet, 2 ready to use
int signal();                    // dBm of whoever is connected, 0 = nobody
String address();                // of this device, differs for every kind
void poll();
void forget(Kind k);             // its paired phones and computers
int bonds(Kind k);               // how many it knows

void media(uint16_t usage);      // press and release a media key
void key(uint8_t code, uint8_t mod = 0);
void wheel(bool down, int tenths);            // tenths of a degree
void pad(uint16_t buttons, uint8_t hat, int8_t x, int8_t y);  // hat: 0 = middle, 1 = up, 3 = right, 7 = left
void midi(uint8_t status, uint8_t d1, uint8_t d2);
int heardNote();                 // a MIDI note the other side played since the last call, -1 = none
void sensor(int battery, float temp, int number);  // for whoever is connected
void send(const Packet& p, uint32_t forMs = 0);    // change what is in the air. forMs: go silent after that
bool sending();
bool takeNote(String& out);      // text that somebody wrote to your own device

// The joke device of Pranks: a name in the Bluetooth lists and nothing behind it. It has no keys, keeps no pairings and hangs up
// by itself. running() stays false and stop() leaves it alone, so Create can be opened and closed next to it; start() ends it.
bool startJoke(const String& name);
void renameJoke(const String& name);
void stopJoke();
bool joking();
bool jokeCaught();               // true once for everybody who taps it

// Building the packets
bool put(Bytes& b, uint8_t type, const void* d, size_t n);  // false = no room
Packet forKeys(Kind k, const String& name);                 // remote, slides, wheel, gamepad, MIDI
Bytes iBeacon(const uint8_t uuid[16], uint16_t major, uint16_t minor);
Bytes webBeacon(const String& url);                         // empty = too long
Bytes homeButton(const String& name, uint8_t count, uint8_t battery, uint8_t event, int8_t steps);
Packet forSensor(const String& name, int battery, float temp, int number);  // -1 or NAN leaves one out
Packet forOwn(const String& name, uint16_t looks, const String& text, int battery, int number, const String& url);

// The same bytes in plain words
struct Part { uint8_t from, len; bool more; uint16_t color; String title, words; };
std::vector<Part> explain(const Packet& p);
struct Look { const char* name; uint16_t code; Icon icon; };  // what a device says it looks like
extern const Look LOOKS[];
extern const int LOOK_N;
}  // namespace maker
