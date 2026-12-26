#pragma once
// The extender: a Wi-Fi of our own that passes the saved Wi-Fi on, with nothing else on it. That Wi-Fi only ever sees this one
// device. It uses the same hotspot as the guest network (guest.h), so only one of the two is on. It stays on in the background,
// and comes back after a restart, until it is turned off.
#include <vector>
#include "core.h"

namespace extender {
struct Setup { String name, pass; };
Setup setup();
void setSetup(const Setup& s);  // saved. A password has 8 to 63 characters. Works at once, which drops everyone
bool open(String* why = nullptr);
void close();
bool on();
int count();                    // devices on it now
// The Wi-Fi behind it. LOGIN: it wants a web page filled in first. CLASH: it uses the addresses of this one, for the moment until these
// have moved. REFUSED: it did not take the user name and password.
enum Net : uint8_t { NONE, JOINING, CHECKING, LOGIN, DEAD, GOOD, CLASH, STUCK, REFUSED };
Net net();
struct Device { uint8_t mac[6]; uint32_t ip; int rssi; String name; uint32_t down, up; uint64_t total; uint32_t lastDown, lastUp; };  // down, up: bytes in the last second
const std::vector<Device>& devices();
uint32_t down();                // all of them together
uint32_t up();
uint64_t total();               // since it was turned on
uint32_t ticks();               // goes up with every new second
String joinCode();
void poll();
}  // namespace extender
