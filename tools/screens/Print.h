#pragma once
#include "Arduino.h"
class Print {
 public:
  virtual ~Print() {}
  virtual size_t write(uint8_t) = 0;
  void print(const String& s) { for (char c : s) write(c); }
};
