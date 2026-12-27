#pragma once
// Everything on the Wi-Fi this device is on: phones, computers, TVs, gadgets. Every device has to answer when somebody asks who
// has its address (ARP), so that finds them all. Names come from the router and from the devices, the maker from the address.
// Main loop only, no task of its own.
#include "core.h"
#include "lan_core.h"

namespace lan {
constexpr int MAX_HOSTS = 256;
struct Host {
  uint32_t ip = 0;        // network order
  uint8_t mac[6] = {};
  char name[40] = "";     // what it or the router calls it
  char own[32] = "";      // what the owner calls it
  char maker[24] = "";
  char what[32] = "";     // "iPhone", "Smart gadget"
  Kind kind = UNKNOWN;
  bool fresh = false;     // was never on this Wi-Fi before
  bool quiet = false;     // does not answer any more
  uint32_t seen = 0, first = 0;  // millis()
  char hint[32] = "";     // what it says it is, from smart::heard()
  Kind hintKind = UNKNOWN;
  uint8_t rank = 0, steady = 0, asks = 0, told = 0, hintRank = 0;
  bool noted = false;     // is in what we remember
  uint32_t probed = 0, askAt = 0, countAt = 0;
};
bool start();             // false = no memory
void stop();
bool running();
void poll();              // in every round of the main loop
int progress();           // 0 to 100, of the first look around
int count();              // how many answer now
int snapshot(Host* out, int max);  // sorted by group and name
bool wake(const uint8_t* mac);  // Wake on LAN: the call that some sleeping computers listen for
bool rename(const uint8_t* mac, const char* name);  // "" = its own name again. Also for one that isn't here
void describe(Host& h);   // fills in what, kind and maker
void learn(uint32_t ip, const char* name, const char* what, Icon icon, int rank);  // what Smart home found out about it. rank as in smart::Heard, 10 = sure
void closely(bool on);    // asks more often: tells within some 8 seconds when a thing is switched off
Icon icon(Kind k);
struct News { enum What : uint8_t { JOINED, QUIET, BACK } what; uint32_t ip; uint8_t mac[6]; char name[40]; };
bool news(News& out);     // the next one
}  // namespace lan
