#pragma once
#include <functional>
#include <vector>
#include "Arduino.h"
struct TwoWire {  // write and read are filled in by tools/screens.cpp, which pretends to be the sensors
  std::function<bool(int, const std::vector<uint8_t>&)> onWrite;
  std::function<std::vector<uint8_t>(int, int)> onRead;
  int to = 0;
  void setTimeOut(int) {}
  std::vector<uint8_t> out, in;
  size_t at = 0;
  void beginTransmission(int a) { to = a; out.clear(); }
  size_t write(const uint8_t* b, size_t n) { out.insert(out.end(), b, b + n); return n; }
  size_t write(int b) { out.push_back(b); return 1; }
  uint8_t endTransmission(bool stop = true) { return onWrite && onWrite(to, out) ? 0 : 2; }
  int requestFrom(int a, int n) { in = onRead ? onRead(a, n) : std::vector<uint8_t>(); at = 0; return in.size(); }
  int read() { return at < in.size() ? in[at++] : -1; }
};
extern TwoWire Wire;
