#pragma once
#include <math.h>
#include <stdint.h>

struct Units {
  enum Kind { Temperature, Pressure, Wind, Rain, Count };
  enum Choice : uint8_t { App, Metric, US };
  Choice choice[Count] = {};

  bool metric(Kind kind, bool local) const {
    return choice[kind] == App ? local : choice[kind] == Metric;
  }
  // Two bits per setting. Zero keeps each app's saved choice on upgrade.
  uint8_t pack() const {
    uint8_t bits = 0;
    for (int i = 0; i < Count; i++) bits |= choice[i] << (2 * i);
    return bits;
  }
  void unpack(uint8_t bits) {
    for (auto& c : choice) {
      const int v = bits & 3;
      c = v <= US ? Choice(v) : App;
      bits >>= 2;
    }
  }

  bool celsius(bool local = false) const { return metric(Temperature, local); }
  bool bar(bool local = false) const { return metric(Pressure, local); }
  bool kmh(bool local = false) const { return metric(Wind, local); }
  bool mm(bool local = false) const { return metric(Rain, local); }
  float temperature(float c, bool local = false) const { return celsius(local) ? c : c * 1.8f + 32; }
  float toC(float v, bool local) const { return celsius(local) ? v : (v - 32) / 1.8f; }
  float tire(float kPa, bool local = false) const { return kPa / (bar(local) ? 100 : 6.8948f); }
  float toKPa(float v, bool local) const { return v * (bar(local) ? 100 : 6.8948f); }
  float air(float hPa, bool local) const { return bar(local) ? hPa : hPa / 33.8639f; }
  float wind(float speed, bool local = false) const { return kmh(local) ? speed : speed / 1.609344f; }
  float rain(float amount, bool local = false) const { return mm(local) ? amount : amount / 25.4f; }
};

// Keep the actual setpoint in the unit it was set in. Changing display units
// must not round it repeatedly or change what a power or fan command sends.
struct Setpoint {
  bool f = true, localF = true;
  int temp = 72;
  static int low(bool fahrenheit) { return fahrenheit ? 60 : 16; }
  static int high(bool fahrenheit) { return fahrenheit ? 86 : 30; }
  bool showF(const Units& units) const { return !units.celsius(!localF); }
  int shown(const Units& units) const {
    if (f == showF(units)) return temp;
    return lroundf(f ? (temp - 32) / 1.8f : temp * 1.8f + 32);
  }
  void set(int value, const Units& units) {
    f = showF(units);
    temp = value < low(f) ? low(f) : value > high(f) ? high(f) : value;
  }
};
