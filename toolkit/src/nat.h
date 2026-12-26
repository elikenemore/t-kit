#pragma once
// Shares the internet of the home Wi-Fi with devices on our own network. The Wi-Fi library of this build can't,
// so this rewrites the packets itself. Guests reach the internet only, never the other devices at home.
#include <Arduino.h>

namespace nat {
void want(bool on);                  // share while there is something to share
bool wanted();
bool up();                           // guests who are allowed get through right now
bool clash();                        // both Wi-Fis hand out the same addresses, so nothing can be told apart
uint32_t elsewhere();                // everyone() and a clash: the address our own Wi-Fi has to move to, 0 = none. In network order
void allow(uint32_t ip, bool yes);   // nobody gets through until then. ip in network order
bool allowed(uint32_t ip);
void clear();                        // forget everyone who was allowed, and what they used
void everyone(bool on);              // all get through without being allowed one by one, also to devices on the other Wi-Fi
struct Use { uint64_t up, down; int links; };
Use use();
Use use(uint32_t ip);                // of one of them. Counts in 32 bits, so look at the difference every now and then
String nameOf(const uint8_t* mac);   // what it calls itself, "" when it did not say
void page(bool on);                  // our phone page is on: it opens at our home address from the hotspot too
bool toPage(uint32_t ip, uint16_t port);  // this one called us at our home address. ip in network order, port not
void guard(bool on);                 // from net: the hotspot is for guests, so fence it off from everything else
// Tells who shows up on the home Wi-Fi, for lan.cpp. Called in the network task, so it has to be quick. ip in network order.
// name is null, or what a device calls itself while it asks for an address: then there is no ip yet.
using Watch = void (*)(uint32_t ip, const uint8_t* mac, const char* name);
void watch(Watch w);                 // nullptr = no more
void poll();                         // main loop, from net::poll()
}  // namespace nat
