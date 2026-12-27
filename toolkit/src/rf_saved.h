#pragma once
// The remotes that were saved: any signal it caught, fixed, rolling or raw. Also reads what older versions wrote.
#include <vector>
#include "core.h"
#include "rf.h"

namespace saved {
struct Remote {
  String name, what;          // "Living room fan", "24-bit remote, code A5C3F1"
  float mhz = 433.92f;
  std::vector<int32_t> us;    // one message, + on, - off, starts and ends with a +
  uint32_t gapUs = 10000;     // silence before the next one
  int times = 4;              // how often a press sends it
  bool told = false;          // the warning about fires was read
  uint32_t lengthMs() const { uint32_t t = 0; for (int32_t x : us) t += abs(x); return (t * times + gapUs * (times - 1)) / 1000; }
  bool flame() const {
    String s = name + " " + what;
    s.toLowerCase();
    for (const char* w : {"fire", "flame", "hearth", "gas log", "skytech", "proflame", "rt8220", "rc300", "heatilator", "smart-stat", "intelli"}) if (s.indexOf(w) >= 0) return true;
    return false;
  }
  bool fire() const { return flame() || (mhz > 303.6f && mhz < 304.2f); }  // better one warning too many
};
constexpr int MOST = 40;
constexpr const char* PATH = "/radio.json";

// Codes of the first version were numbers of the rc-switch library: a protocol, its pulse length, and the bits.
// Each protocol says how many pulse lengths the parts of the closing silence, a 0 and a 1 take. flip = off comes first.
inline bool fromOld(JsonObjectConst o, Remote& r) {
  struct Kind { uint16_t us; uint8_t sync[2], zero[2], one[2]; bool flip; };
  static const Kind KINDS[] = {{350, {1, 31}, {1, 3}, {3, 1}, false}, {650, {1, 10}, {1, 2}, {2, 1}, false}, {100, {30, 71}, {4, 11}, {9, 6}, false},
    {380, {1, 6}, {1, 3}, {3, 1}, false}, {500, {6, 14}, {1, 2}, {2, 1}, false}, {450, {23, 1}, {1, 2}, {2, 1}, true}, {150, {2, 62}, {1, 6}, {6, 1}, false},
    {200, {3, 130}, {7, 16}, {3, 16}, false}, {200, {130, 7}, {16, 7}, {16, 3}, true}, {365, {18, 1}, {3, 1}, {1, 3}, true}, {270, {36, 1}, {1, 2}, {2, 1}, true},
    {320, {36, 1}, {1, 2}, {2, 1}, true}};
  int proto = o["p"] | 0, bits = o["b"] | 0, d = o["d"] | 0;
  uint32_t code = o["c"] | 0u;
  if (proto < 1 || proto > 12 || bits < 1 || bits > 32) return false;
  const Kind& k = KINDS[proto - 1];
  if (d < 50 || d > 3000) d = k.us;
  auto put = [&](const uint8_t* p) { r.us.push_back((k.flip ? -1 : 1) * p[0] * d); r.us.push_back((k.flip ? 1 : -1) * p[1] * d); };
  for (int i = bits - 1; i >= 0; i--) put(code >> i & 1 ? k.one : k.zero);
  put(k.sync);
  // It is repeated, so a silence at either end is the gap between two.
  r.gapUs = 0;
  if (r.us.front() < 0) { r.gapUs += -r.us.front(); r.us.erase(r.us.begin()); }
  if (r.us.back() < 0) { r.gapUs += -r.us.back(); r.us.pop_back(); }
  r.times = 8;
  char s[48];
  snprintf(s, sizeof s, "%d-bit code %lX", bits, (unsigned long)code);
  r.what = s;
  return true;
}

// At most 24 characters, and only ones that the screen can draw
inline String shortName(const String& s) { return ui::ascii(s).substring(0, 24); }

inline void load(std::vector<Remote>& all) {
  all.clear();
  JsonDocument d;
  if (!store::load(PATH, d)) return;
  for (JsonObjectConst o : d["codes"].as<JsonArrayConst>()) {
    if ((int)all.size() >= MOST) break;
    Remote r;
    r.name = (o["n"] | "Remote");
    r.name = shortName(r.name);
    r.mhz = o["f"] | 433.92f;
    if (o["u"].is<JsonArrayConst>()) {
      for (JsonVariantConst v : o["u"].as<JsonArrayConst>()) if (r.us.size() < 600) r.us.push_back(v.as<int32_t>());
      r.gapUs = o["g"] | 10000u;
      r.times = o["r"] | 4;
      r.what = (o["w"] | "");
      r.told = o["t"] | false;
    } else if (!fromOld(o, r)) continue;
    // Only what the sender will accept: on and off in turns, starting with on
    bool good = r.us.size() >= 7 && r.gapUs < 200000 && r.times >= 1 && r.times <= 20;
    for (size_t i = 0; i < r.us.size() && good; i++) good = (r.us[i] > 0) == (i % 2 == 0) && abs(r.us[i]) < 100000 && r.us[i] != 0;
    if (good) all.push_back(std::move(r));
  }
}
// Not while the radio is recording: writing to flash loses pulses.
inline bool write(const std::vector<Remote>& all) {
  JsonDocument d;
  JsonArray a = d["codes"].to<JsonArray>();
  for (const Remote& r : all) {
    JsonObject o = a.add<JsonObject>();
    o["n"] = r.name;
    o["f"] = r.mhz;
    o["w"] = r.what;
    o["g"] = r.gapUs;
    o["r"] = r.times;
    if (r.told) o["t"] = true;
    JsonArray u = o["u"].to<JsonArray>();
    for (int32_t x : r.us) u.add(x);
  }
  return store::save(PATH, d);
}
}  // namespace saved
