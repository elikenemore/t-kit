#pragma once
// How strong the devices of the joined Wi-Fi are right here, so they can be found by walking around. It listens to who sends and
// how loud that arrives. Only addresses from our own list count (lan.h), so nobody else's devices, and what they send is not looked at.
// Main loop only, except for the callback of the Wi-Fi driver.
#include "core.h"
#include "lan.h"

namespace air {
constexpr int MAX_HEARD = 128;
struct Level {
  bool heard = false;     // ever
  float quick = 0, slow = 0;  // dBm: over about a second, and over some ten
  int last = 0;
  uint32_t at = 0, count = 0;  // when it was heard last, and how often
  uint8_t ch = 0;
};
bool start();             // the Wi-Fi has to be joined
void stop();
bool running();
void poll();              // in every round of the main loop
void list(const lan::Host* h, int n);  // whom to listen to. Call it when the list changes
void aim(const uint8_t* mac);          // only this one: it is asked all the time, so that it keeps talking. nullptr = everybody in turn
bool level(const uint8_t* mac, Level& out);
bool settled();           // everybody had the chance to be heard
int channels(uint8_t* out, int max);  // where this Wi-Fi is, the own one first
}  // namespace air
