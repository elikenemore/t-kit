#pragma once
#include "Arduino.h"
struct Address { String toString() { return "192.168.1.42"; } };
struct Wlan { Address localIP() { return {}; } };
extern Wlan WiFi;
