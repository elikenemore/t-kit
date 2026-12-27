// Tests what toolkit/src/ble_decode.h makes of the adverts of Smart Life (Tuya) devices. python-zig c++ -std=c++17 -Itoolkit/src tools/ble_test.cpp -o ble_test && ./ble_test
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <vector>
#include "ble_decode.h"

static int bad = 0;
static void check(bool ok, const char* what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; }
static ble::Facts read(std::vector<std::vector<uint8_t>> adverts) {
  ble::Facts f;
  memset(&f, 0, sizeof f);
  f.climate = ble::Climate();
  for (auto& a : adverts) ble::learn(a.data(), a.size(), f);
  return f;
}
static std::vector<uint8_t> newer(uint8_t control) {  // service data of FD50: control, 0, what kind of number, 16, the number
  std::vector<uint8_t> a = {2, 1, 6, 23, 0x16, 0x50, 0xFD, control, 0, 0, 16};
  for (int i = 0; i < 16; i++) a.push_back(0x61 + i);
  return a;
}
static std::vector<uint8_t> older(uint8_t flags) {
  std::vector<uint8_t> a = {3, 2, 0x01, 0xA2, 14, 0xFF, 0xD0, 0x07, flags, 3, 0, 0, 4, 0, 1, 2, 3, 4, 5};
  return a;
}
int main() {
  check(read({newer(0x4B)}).tuya == 7, "set up, but it can't get out");
  check(read({newer(0x49)}).tuya == 3, "set up and fine");
  check(read({newer(0x43)}).tuya == 1, "not set up, and it asks for somebody: no fault");
  check(read({newer(0x41)}).tuya == 1, "not set up");
  check(!strcmp(read({newer(0x4B)}).maker, "Tuya"), "the maker is known without its other advert");
  check(read({newer(0x4B), newer(0x49)}).tuya == 3, "it came back: the newest counts");
  check(read({older(0x81)}).tuya == 3, "the older kind, set up");
  check(read({older(0x01)}).tuya == 1, "the older kind, not set up");
  check(read({older(0x01), older(0x81)}).tuya == 3, "the older kind, set up just now");
  check(read({{2, 1, 6, 5, 0x16, 0x50, 0xFD, 0x4B, 0}}).tuya == 0, "too short to say anything");
  check(read({{3, 2, 0x01, 0xA2, 5, 0xFF, 0xD0, 0x07, 0x81, 3}}).tuya == 0, "the older kind, too short");
  check(read({{2, 1, 6, 4, 9, 'a', 'b', 'c'}}).tuya == 0, "somebody else");
  printf(bad ? "%d FAILED\n" : "all good\n", bad);
  return bad != 0;
}
