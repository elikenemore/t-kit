#pragma once
// The CC1101 sub-GHz radio, shared by the Radio and Sensors apps. One app at a time, main loop only.
#include <Arduino.h>
#include <vector>

namespace rf {
enum Mod : uint8_t { OOK, FSK };
struct Tuning {
  float mhz = 433.92f;
  Mod mod = OOK;
  float bwKhz = 270;  // receive filter
  float kbaud = 10;   // pulse resolution is 1/8 of a bit: 12.5 us at 10 kBaud
  float devKhz = 35;  // FSK only
};

bool begin();        // wakes the chip and takes the bus. false = it does not answer
void end();          // everything off: receiver, interrupt, antenna switch, chip asleep
bool ready();        // begin() worked and end() was not called since
bool canReceive(float mhz);  // 299-348.1, 349.5-351 (weak), 387-464, 779-928
bool canSend(float mhz);     // 300-348, 387-464, 779-928

// ---- one frequency
bool listen(const Tuning& t);  // tunes and receives until idle(), sweep, packets or send
const Tuning& tuned();
void idle();
float rssi();                  // dBm right now, about 60 us

// ---- many frequencies: levels only
constexpr int SWEEP_MAX = 128;
// Calibrates each centre once (about 0.8 ms each), so later passes are fast: about 0.5 ms per centre.
bool sweepBegin(const float* mhz, int n, float bwKhz);
void sweep(float* dbm);        // one full pass, dbm[n]. Loudest of a few looks at each centre
bool sweepSome(float* dbm, int count);  // the same in pieces of count centres. true = the pass is complete

void sweepPart(float* dbm, int first, int count);  // only these centres of the list. dbm still is the whole list

// ---- pulses: for remotes, OOK sensors and tire sensors. Works while listen() is on.
// Edges are caught by an interrupt into RAM. Do not write flash while it is on: edges would be lost.
struct Burst {
  std::vector<int32_t> us;  // + = carrier on (FSK: high tone), - = off. Starts with a +. Spikes are already merged away
  float mhz = 0;
  float dbm = -120;         // loudest
  uint32_t at = 0;          // millis() at its start
  Mod mod = OOK;
};
bool capture(bool on);         // false = no memory
bool burst(Burst& out);        // call it every pass, as often as you can. true = one finished burst (up to 1.5 s long, 60 ms quiet ends it)
bool hearing();                // a burst is being recorded now: put off heavy drawing
float floorDbm();              // the quiet level it measured

// ---- packets: for FSK sensors with a known sync word
bool packets(const Tuning& t, uint16_t sync, uint8_t len);
bool packet(uint8_t* buf, float& dbm);  // true = one packet of len bytes. No checksum is checked here

// ---- sending
// Sends us[] (same signs as Burst) `times` times with gapUs of silence between. Blocks for the whole time, at most 1.5 s.
// Only call it after a person pressed something for exactly this.
// OOK only: nothing with a fixed code that is worth keeping uses anything else.
bool send(const Tuning& t, const int32_t* us, size_t n, int times, uint32_t gapUs);

// ---- for tests
struct SendCheck { int edges = 0, wanted = 0; int32_t worstUs = 0; uint32_t totalUs = 0; float mhz = 0; uint8_t state = 0, power = 0, modem = 0, path = 0; };
// Everything send() does, except that the transmitter is never switched on. Measures the pulses on the pin and reads the registers back.
bool sendCheck(const Tuning& t, const int32_t* us, size_t n, int times, uint32_t gapUs, SendCheck& out);
uint8_t reg(uint8_t address);  // one register of the chip
}  // namespace rf
