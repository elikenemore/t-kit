// Tells from the power a plug measures when the machine behind it has finished: a washer, a dishwasher, a 3D printer.
// No Arduino in here, so that it can be tested on a PC.
#pragma once
#include <stdint.h>

namespace done {
constexpr float BUSY = 10;                             // W. A machine that works takes more, one that waits with a lit display less
constexpr uint32_t WARM = 20000, REST = 180000, GAP = 30000;  // ms. It pauses too: to soak, to fill up. So only a long rest counts
enum State : uint8_t { OFF, WAITS, RUNS, RESTS, DONE };

struct Watch {
  State state = OFF;
  float peak = 0;
  uint32_t began = 0, since = 0, last = 0, ended = 0;  // began: to run, since: to rest or to draw power
  bool warm = false;

  void start(uint32_t now) { *this = Watch(); state = WAITS; last = now; }
  void stop() { *this = Watch(); }
  float low() const { const float v = peak * 0.1f; return v < 3 ? 3 : v > 8 ? 8 : v; }
  // Call it with every new reading. True once, when it has finished.
  bool feed(float watts, uint32_t now) {
    if (state == OFF || state == DONE || !(watts >= 0)) return false;
    const uint32_t gap = now - last;
    last = now;
    if (gap > GAP) since += gap;  // nobody knows what happened in between
    if (watts > peak) peak = watts;
    if (state == WAITS) {
      if (watts < BUSY) { warm = false; peak = 0; return false; }
      if (!warm) { warm = true; since = now; }
      if (now - since >= WARM) { state = RUNS; began = since; }
      return false;
    }
    if (watts >= low()) { state = RUNS; return false; }
    if (state == RUNS) { state = RESTS; since = now; }
    if (now - since < REST) return false;
    state = DONE;
    ended = since;
    return true;
  }
};
}  // namespace done
