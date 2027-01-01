// c++ -std=c++17 -Itoolkit/src tools/units_test.cpp -o units_test && ./units_test
#include <stdio.h>
#include "units.h"

static int bad = 0;
static void check(bool ok, const char* what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; }
static bool near(float a, float b) { return fabsf(a - b) < 0.001f; }

int main() {
  Units u;
  u.unpack(0);
  check(u.temperature(10, true) == 10 && u.temperature(10, false) == 50, "existing apps keep different temperature units");
  check(u.kmh(true) && !u.kmh(false) && u.mm(true) && !u.mm(false), "local weather and rain choices survive upgrade");
  check(isnan(u.temperature(NAN)) && isnan(u.tire(NAN)), "missing readings stay missing");

  bool roundTrip = true;
  for (int n = 0; n < 81; n++) {
    int v = n;
    for (auto& c : u.choice) { c = Units::Choice(v % 3); v /= 3; }
    Units saved;
    saved.unpack(u.pack());
    for (int i = 0; i < Units::Count; i++) roundTrip &= saved.choice[i] == u.choice[i];
  }
  check(roundTrip, "all 81 combinations survive the NVS byte round trip");
  u.unpack(0x99);
  check(u.temperature(-5, false) == -5 && near(u.tire(206.844f, true), 30), "Celsius and psi together");
  check(near(u.wind(16.09344f, false), 16.09344f) && near(u.rain(25.4f, true), 1), "km/h and inches together");
  check(near(u.air(1013.25f, true), 29.9213f), "atmospheric pressure in inches of mercury");
  float cold = u.toC(-5, false), flat = u.toKPa(30, true);
  u.unpack(0x66);
  check(near(u.temperature(cold, true), 23) && near(u.tire(flat, false), 2.06844f), "alarm thresholds keep the same physical values");
  check(near(u.toC(23, true), cold) && near(u.toKPa(2.1f, false), 210), "alarm input uses the selected units");
  check(near(u.wind(16.09344f, true), 10) && near(u.rain(25.4f, false), 25.4f), "mph and millimeters together");

  Setpoint a;
  a.temp = 71;
  u.choice[Units::Temperature] = Units::Metric;
  check(!a.showF(u) && a.shown(u) == 22, "an existing Fahrenheit remote shows Celsius");
  u.choice[Units::Temperature] = Units::App;
  check(a.showF(u) && a.shown(u) == 71, "switching back does not turn 71 F into 72 F");
  u.choice[Units::Temperature] = Units::Metric;
  a.set(a.shown(u) + 1, u);
  check(!a.f && a.temp == 23, "the knob sets whole Celsius degrees, not Fahrenheit steps");
  u.choice[Units::Temperature] = Units::App;
  check(a.showF(u) && a.shown(u) == 73, "the remote remembers its local unit after editing in Celsius");
  a.set(59, u);
  check(a.shown(u) == 60, "Fahrenheit minimum");
  a.localF = false;
  check(a.shown(u) == 16, "60 F shown at the Celsius minimum");
  a.set(31, u);
  check(a.shown(u) == 30, "Celsius maximum");
  u.choice[Units::Temperature] = Units::US;
  check(a.shown(u) == 86 && a.showF(u), "global Fahrenheit overrides an existing Celsius remote");
  return bad != 0;
}
