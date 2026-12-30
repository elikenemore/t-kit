#pragma once
#include "Arduino.h"
struct TwoWire {  // nobody is on these wires
  void beginTransmission(int) {}
  size_t write(const uint8_t*, size_t n) { return n; }
  size_t write(int) { return 1; }
  uint8_t endTransmission() { return 2; }
  int requestFrom(int, int) { return 0; }
  int read() { return 0; }
};
extern TwoWire Wire;
