#pragma once
// Turns radio pulses and packets into readings. Pure functions with no hardware, so tools/decode_test.cpp can check them on a PC.
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string>

namespace decode {
// What a wireless sensor said. NAN or -1 = it did not say.
struct Reading {
  const char* model = "";   // "Acurite Tower", "Ambient WH31"
  enum Kind : uint8_t { WEATHER, DOOR, MOTION, TYRE, RAIN, SMOKE, OTHER } kind = WEATHER;
  uint32_t id = 0;
  int channel = -1;         // 1, 2, 3 as printed on the sensor (A = 1)
  float tempC = NAN;
  float humidity = NAN;     // %
  float hPa = NAN;          // weather pressure
  float kPa = NAN;          // tyre pressure above air
  float rainMm = NAN;
  int open = -1;            // door or window: 1 open, 0 closed. Motion: 1 seen
  int lowBattery = -1;
  bool checked = false;     // a checksum matched, so it is surely right
  int times = 1;            // how many equal messages were in the burst
  float windKmh = NAN;
};
// What a remote control said, for the ones with a known format.
struct Remote {
  const char* model = "";   // "Skytech 32-bit", "Proflame 2"
  std::string text;         // "On, flame 4, fan off" or the code in hex
  bool fixed = true;        // false = the code changes at each press (rolling), it cannot be used twice
  int bits = 0;
  uint32_t id = 0;          // number of the remote itself, 0 = none
};

// us[] as in rf::Burst: + mark, - space. A burst usually holds the same message several times.
bool sensor(const int32_t* us, size_t n, float mhz, Reading& out);
bool remote(const int32_t* us, size_t n, float mhz, Remote& out);
bool tyre(const int32_t* us, size_t n, float mhz, Reading& out);          // FSK pulses near 315 or 433.92 MHz
bool packet915(const uint8_t* b, size_t n, Reading& out);                // after sync 2D D4, 11 bytes: Ambient, Ecowitt, Fine Offset

// One message cut out of a burst, with noise removed. For showing, comparing and saving.
struct Frame {
  int32_t us[600];
  int n = 0;
  int repeats = 0;          // how often it came in this burst
  int32_t gapUs = 0;        // silence between repeats
  int unitUs = 0;           // shortest pulse length
  int bits = 0;             // best guess
  const char* coding = "";  // "PWM", "PPM", "Manchester", "raw"
};
bool frame(const int32_t* us, size_t n, Frame& out);
enum Match : uint8_t { SAME, OTHER_SETTING, ROLLING, DIFFERENT };        // 0 bits, 1-7 bits, many bits, not the same kind
Match compare(const Frame& a, const Frame& b);
bool looksRolling(const Frame& f, float mhz);                            // KeeLoq or car key shape: locked without a second press
}  // namespace decode
