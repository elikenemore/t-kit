#pragma once
// What Bluetooth LE devices say in the open, turned into facts. No hardware in here, so it can be tested on a PC.
// m = manufacturer data with the two company bytes in front, s = service data without its UUID.
// Everything comes from strangers over the air: every length is checked before a byte is used.
#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>

namespace ble {
constexpr int8_t NONE = -1;
inline uint16_t le16(const uint8_t* p) { return p[0] | p[1] << 8; }
inline uint16_t be16(const uint8_t* p) { return p[0] << 8 | p[1]; }
inline uint32_t le24(const uint8_t* p) { return p[0] | p[1] << 8 | (uint32_t)p[2] << 16; }
inline uint32_t be24(const uint8_t* p) { return (uint32_t)p[0] << 16 | p[1] << 8 | p[2]; }
inline uint32_t le32(const uint8_t* p) { return le24(p) | (uint32_t)p[3] << 24; }
inline uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | be24(p + 1); }
template <size_t N> void put(char (&to)[N], const char* s) { snprintf(to, N, "%s", s); }

// ---------------------------------------------------------------- kinds
enum Kind : uint8_t { PHONE, APPLE, HEADPHONES, SPEAKER, MOUSE, KEYBOARD, WATCH, HEART, TAG, TV, LAPTOP, SENSOR, LIGHT, GAME, CAR, HOME, BEACON, OTHER, KINDS };
inline const char* kindName(Kind k) {
  static const char* const n[] = {"Phone", "Apple device", "Headphones", "Speaker", "Mouse", "Keyboard", "Watch", "Heart sensor", "Tracker tag", "TV", "Computer", "Thermometer", "Light", "Game controller", "Car", "Home gadget", "Beacon", "Other"};
  return n[k < KINDS ? k : OTHER];
}
inline const char* kindId(Kind k) {  // for commands
  static const char* const n[] = {"phone", "apple", "headphones", "speaker", "mouse", "keyboard", "watch", "heart", "tag", "tv", "computer", "thermometer", "light", "game", "car", "home", "beacon", "other"};
  return n[k < KINDS ? k : OTHER];
}

struct Named { uint16_t id; const char* name; Kind kind; };  // kind = a guess, OTHER = no idea
template <size_t N> const Named* lookup(const Named (&t)[N], uint16_t id) {
  for (auto& e : t) if (e.id == id) return &e;
  return nullptr;
}
inline const Named* company(uint16_t id) {
  static const Named t[] = {
      {0x0002, "Intel", LAPTOP}, {0x0006, "Microsoft", OTHER}, {0x0008, "Motorola", PHONE}, {0x000D, "Texas Instruments", OTHER}, {0x001D, "Qualcomm", OTHER},
      {0x0046, "MediaTek", OTHER}, {0x004C, "Apple", OTHER}, {0x0055, "Plantronics", HEADPHONES}, {0x0057, "Harman (JBL)", HEADPHONES}, {0x0059, "Nordic", OTHER},
      {0x0065, "HP", OTHER}, {0x0067, "Jabra", HEADPHONES}, {0x006B, "Polar", HEART}, {0x0075, "Samsung", OTHER}, {0x0078, "Nike", OTHER}, {0x0087, "Garmin", WATCH},
      {0x009E, "Bose", HEADPHONES}, {0x00C4, "LG", TV}, {0x00CC, "Beats", HEADPHONES}, {0x00D2, "Renesas", OTHER}, {0x00E0, "Google", OTHER},
      {0x0103, "Bang & Olufsen", HEADPHONES}, {0x0111, "SteelSeries", GAME}, {0x0118, "Radius", BEACON}, {0x012D, "Sony", OTHER}, {0x0157, "Amazfit", WATCH},
      {0x0171, "Amazon", OTHER}, {0x01A9, "Canon", OTHER}, {0x01AB, "Meta", OTHER}, {0x01B5, "Nest", HOME}, {0x01DA, "Logitech", OTHER}, {0x01DD, "Philips", OTHER},
      {0x01FC, "Wahoo", HEART}, {0x022B, "Tesla", CAR}, {0x027D, "Huawei", OTHER}, {0x02B2, "Oura", WATCH}, {0x02E5, "Espressif", OTHER}, {0x02F2, "GoPro", OTHER},
      {0x038F, "Xiaomi", OTHER}, {0x0397, "LEGO", GAME}, {0x03C1, "Ember", HOME}, {0x03FF, "Withings", WATCH}, {0x0494, "Sennheiser", HEADPHONES}, {0x0499, "Ruuvi", SENSOR},
      {0x04D8, "Fujifilm", OTHER}, {0x0553, "Nintendo", GAME}, {0x055D, "Valve", GAME}, {0x058E, "Meta", OTHER}, {0x05A7, "Sonos", SPEAKER}, {0x0600, "iRobot", HOME},
      {0x060F, "Philips Hue", LIGHT}, {0x067C, "Tile", TAG}, {0x068E, "Razer", GAME}, {0x0768, "Peloton", OTHER}, {0x07A2, "Roku", TV}, {0x07C9, "Skullcandy", HEADPHONES},
      {0x07D0, "Tuya", HOME}, {0x0822, "Adafruit", OTHER}, {0x08C3, "Chipolo", TAG}, {0x0969, "SwitchBot", HOME}, {0x0A12, "Dyson", HOME}, {0x0A82, "Corsair", GAME},
      {0x0BA9, "Shelly", HOME}, {0x0BDE, "Yale", HOME}, {0x0CC2, "Anker", OTHER}, {0x0CCB, "Nothing", OTHER}, {0xEC88, "Govee", SENSOR}, {0x8801, "Govee", SENSOR}};
  return lookup(t, id);
}
// 16-bit numbers that one company bought for itself, or that everyone uses for the same thing.
inline const Named* service(uint16_t id) {
  static const Named t[] = {
      {0x1800, "Name card", OTHER}, {0x1801, "Housekeeping", OTHER}, {0x1802, "Alert", OTHER}, {0x1803, "Link lost alarm", OTHER}, {0x1804, "Sending power", OTHER}, {0x1805, "Clock", OTHER},
      {0x1808, "Glucose meter", OTHER}, {0x1809, "Thermometer", SENSOR}, {0x180A, "About the device", OTHER}, {0x180D, "Heart rate", HEART}, {0x180F, "Battery", OTHER},
      {0x1810, "Blood pressure", OTHER}, {0x1812, "Mouse or keyboard", OTHER}, {0x1814, "Running", OTHER}, {0x1816, "Bike speed", OTHER}, {0x1818, "Bike power", OTHER}, {0x181A, "Weather sensor", SENSOR},
      {0x181B, "Body scale", OTHER}, {0x181D, "Weight scale", OTHER}, {0x1822, "Blood oxygen", OTHER}, {0x1826, "Fitness machine", OTHER}, {0x1844, "Volume", HEADPHONES},
      {0x1846, "Belongs to a set", OTHER}, {0x1848, "Media control", OTHER}, {0x1849, "Music on it", OTHER}, {0x184B, "Phone calls", OTHER}, {0x184C, "Phone calls", OTHER}, {0x184D, "Microphone", OTHER}, {0x184E, "Audio", HEADPHONES},
      {0x184F, "Shared audio", OTHER}, {0x1850, "Audio abilities", OTHER}, {0x1853, "Audio group", HEADPHONES}, {0x1854, "Hearing aid", HEADPHONES}, {0x1855, "Calls and music", OTHER},
      {0xFE2C, "Google Fast Pair", HEADPHONES}, {0xFEAA, "Google beacon", OTHER}, {0xFCF1, "Google", PHONE}, {0xFEF3, "Google", PHONE}, {0xFE9F, "Google", OTHER}, {0xFEA0, "Google Cast", TV},
      {0xFD5A, "Samsung SmartTag", OTHER}, {0xFD50, "Tuya", HOME}, {0xA201, "Tuya", HOME}, {0xFD69, "Samsung", PHONE}, {0xFD59, "Samsung tag", OTHER}, {0xFEED, "Tile", OTHER}, {0xFEEC, "Tile", OTHER}, {0xFD84, "Tile", OTHER},
      {0xFCB2, "Tracker tag", OTHER}, {0xFD6F, "Exposure notice", PHONE}, {0xFE95, "Xiaomi", OTHER}, {0xFCD2, "BTHome sensor", SENSOR}, {0xFD3D, "SwitchBot", HOME}, {0xFE03, "Amazon", OTHER},
      {0xFE07, "Sonos", SPEAKER}, {0xFEB8, "Meta", OTHER}, {0xFD5F, "Meta", OTHER}, {0xFEBE, "Bose", HEADPHONES}, {0xFE61, "Logitech", OTHER}, {0xFEAF, "Nest", HOME}, {0xFE33, "Chipolo", OTHER},
      {0xFEB2, "Microsoft", OTHER}, {0xFEE0, "Amazfit", WATCH}, {0xFE59, "Nordic update", OTHER}, {0xFEBB, "Adafruit", OTHER}, {0xFA25, "PebbleBee", OTHER}};
  return lookup(t, id);
}
inline const Named* look(uint16_t appearance) {  // what the device says it is
  static const Named exact[] = {
      {0x0081, "Desktop computer", LAPTOP}, {0x0083, "Laptop", LAPTOP}, {0x0087, "Tablet", PHONE}, {0x00C1, "Sports watch", WATCH}, {0x00C2, "Smart watch", WATCH}, {0x03C1, "Keyboard", KEYBOARD},
      {0x03C2, "Mouse", MOUSE}, {0x03C3, "Joystick", GAME}, {0x03C4, "Game controller", GAME}, {0x03C9, "Touchpad", MOUSE}, {0x03CA, "Presentation remote", OTHER}, {0x0841, "Speaker", SPEAKER},
      {0x0842, "Soundbar", SPEAKER}, {0x0941, "Earbud", HEADPHONES}, {0x0942, "Headset", HEADPHONES}, {0x0943, "Headphones", HEADPHONES}};
  static const Named group[] = {
      {1, "Phone", PHONE}, {2, "Computer", LAPTOP}, {3, "Watch", WATCH}, {4, "Clock", HOME}, {5, "Display", TV}, {6, "Remote control", OTHER}, {7, "Glasses", OTHER}, {8, "Tag", TAG}, {9, "Key ring", TAG},
      {10, "Media player", TV}, {11, "Barcode scanner", OTHER}, {12, "Thermometer", SENSOR}, {13, "Heart sensor", HEART}, {14, "Blood pressure meter", OTHER}, {15, "Input device", OTHER},
      {16, "Glucose meter", OTHER}, {17, "Running sensor", OTHER}, {18, "Bike sensor", OTHER}, {19, "Control", HOME}, {21, "Sensor", SENSOR}, {22, "Light", LIGHT}, {33, "Audio device", SPEAKER},
      {37, "Wearable audio", HEADPHONES}, {49, "Blood oxygen meter", OTHER}, {50, "Scale", OTHER}, {81, "Outdoor sports", OTHER}};
  const Named* n = lookup(exact, appearance);
  return n ? n : lookup(group, appearance >> 6);
}

// ---------------------------------------------------------------- one advert is a row of: length, type, data
struct Ad { uint8_t type, n; const uint8_t* d; uint8_t at; };
inline bool nextAd(const uint8_t* raw, size_t n, size_t& pos, Ad& a) {
  while (pos < n && !raw[pos]) pos++;
  if (pos + 1 >= n || pos + 1 + raw[pos] > n) return false;
  a = {raw[pos + 1], (uint8_t)(raw[pos] - 1), raw + pos + 2, (uint8_t)pos};
  pos += 1 + raw[pos];
  return true;
}
inline const char* adName(uint8_t t) {
  switch (t) {
    case 0x01: return "Flags";
    case 0x02: case 0x03: return "Services";
    case 0x06: case 0x07: return "Own service";
    case 0x08: case 0x09: return "Name";
    case 0x0A: return "Sending power";
    case 0x12: return "Preferred pace";
    case 0x16: case 0x20: case 0x21: return "Service data";
    case 0x19: return "What it is";
    case 0x1B: return "Address";
    case 0x24: return "Link";
    case 0xFF: return "Maker's own data";
  }
  return "Other";
}

// ---------------------------------------------------------------- AirPods and Beats
struct Pods {
  bool ok, single;
  uint16_t model;            // as sent: 0x1420 = AirPods Pro 2
  uint8_t colour;
  int8_t left, right, box;   // percent in tens. A single headset uses left
  bool leftCharge, rightCharge, boxCharge, leftEar, rightEar, leftCase, rightCase, lidKnown, lidOpen;
  uint8_t doing;             // 4 idle, 5 music, 6 call, 7 ringing
};
inline const char* podsModel(uint16_t m, bool* single = nullptr) {
  struct M { uint16_t id; const char* name; bool single; };
  static const M t[] = {
      {0x0220, "AirPods", 0}, {0x0F20, "AirPods 2", 0}, {0x1320, "AirPods 3", 0}, {0x1920, "AirPods 4", 0}, {0x1B20, "AirPods 4 ANC", 0}, {0x3620, "AirPods 5", 0}, {0x3020, "AirPods 5", 0},
      {0x0E20, "AirPods Pro", 0}, {0x1420, "AirPods Pro 2", 0}, {0x2420, "AirPods Pro 2", 0}, {0x2720, "AirPods Pro 3", 0}, {0x0A20, "AirPods Max", 1}, {0x1F20, "AirPods Max", 1}, {0x2D20, "AirPods Max 2", 1},
      {0x1120, "Beats Studio Buds", 0}, {0x1620, "Beats Studio Buds+", 0}, {0x1720, "Beats Studio Pro", 1}, {0x0620, "Beats Solo3", 1}, {0x2520, "Beats Solo 4", 1}, {0x0C20, "Beats Solo Pro", 1},
      {0x1220, "Beats Fit Pro", 0}, {0x1020, "Beats Flex", 1}, {0x0520, "BeatsX", 1}, {0x0320, "Powerbeats3", 1}, {0x0D20, "Powerbeats 4", 1}, {0x0B20, "Powerbeats Pro", 0}, {0x1D20, "Powerbeats Pro 2", 0},
      {0x3820, "Beats 360", 1}, {0x2620, "Beats Solo Buds", 0}};
  if (single) *single = false;
  for (auto& e : t) if (e.id == m) { if (single) *single = e.single; return e.name; }
  if (m >> 8 == 0x09) { if (single) *single = true; return "Beats Studio3"; }
  return "Apple headphones";
}
inline Pods pods(const uint8_t* m, size_t n) {
  Pods p = {};
  p.left = p.right = p.box = NONE;
  if (n < 13 || le16(m) != 0x004C || m[2] != 0x07 || m[3] != 0x19 || m[4] != 0x01) return p;
  auto tens = [](uint8_t v) -> int8_t { return v == 15 ? NONE : v > 10 ? 100 : v * 10; };
  const uint8_t st = m[7], fl = m[9] >> 4;
  const bool lf = st & 0x20;  // the left one is in the low half
  p.ok = true;
  p.model = be16(m + 5);
  podsModel(p.model, &p.single);
  p.colour = m[11];
  p.doing = m[12];
  if (p.single) {
    p.left = tens(m[8] & 15);
    p.leftCharge = fl & 1;
    p.leftEar = st & 0x0A;
    return p;
  }
  p.left = tens(lf ? m[8] & 15 : m[8] >> 4);
  p.right = tens(lf ? m[8] >> 4 : m[8] & 15);
  p.box = tens(m[9] & 15);
  p.leftCharge = fl & (lf ? 1 : 2);
  p.rightCharge = fl & (lf ? 2 : 1);
  p.boxCharge = fl & 4;
  const bool flip = !lf != !!(st & 0x40);
  p.leftEar = st & (flip ? 8 : 2);
  p.rightEar = st & (flip ? 2 : 8);
  // The bits say how many are in the case, a charging one is in there for sure.
  const bool both = st & 0x04, one = st & 0x10;
  p.leftCase = both || (one && (p.leftCharge || (p.rightEar && !p.leftEar)));
  p.rightCase = both || (one && (p.rightCharge || (p.leftEar && !p.rightEar)));
  p.lidKnown = st & 0x54;
  p.lidOpen = !(m[10] & 8);
  return p;
}

// ---------------------------------------------------------------- tracker tags
enum TagMake : uint8_t { NO_TAG, FINDMY, SMARTTAG, GOOGLE_TAG, TILE, CHIPOLO, PEBBLEBEE, DULT };
struct Tag { TagMake make; int8_t away; int8_t battery; bool airtag; };  // away 1 = its owner is not here, 0 = is here, -1 = it does not say. battery 0 empty .. 3 full
inline Tag tagApple(const uint8_t* m, size_t n) {
  Tag t = {NO_TAG, NONE, NONE, false};
  if (n < 5 || m[2] != 0x12) return t;
  const uint8_t what = m[4] >> 4 & 3;
  if (m[3] == 0x19) t.away = 1;
  else if (m[3] == 0x02 && (what == 1 || what == 2)) t.away = 0;  // near its owner only tags are worth a mention, not every iPhone
  else return t;
  if (what == 3 || what == 0) { if (!t.away) return t; }
  t.make = FINDMY;
  t.airtag = what == 1;
  t.battery = 3 - (m[4] >> 6);
  return t;
}
inline Tag tagService(uint16_t uuid, const uint8_t* s, size_t n) {
  Tag t = {NO_TAG, NONE, NONE, false};
  if (uuid == 0xFD5A && n && (s[0] & 0xF8) == 0x10) {
    t.make = SMARTTAG;
    t.away = (s[0] & 7) >= 1 && (s[0] & 7) <= 3;
    if (n >= 13) t.battery = s[12] & 3;
  }
  if (uuid == 0xFEAA && n && (s[0] == 0x40 || s[0] == 0x41)) { t.make = GOOGLE_TAG; t.away = s[0] & 1; }
  if ((uuid == 0xFEED && n > 1 && s[0] == 2 && !s[1]) || uuid == 0xFEEC || uuid == 0xFD84) t.make = TILE;
  if (uuid == 0xFE33) { t.make = CHIPOLO; if (n > 1) t.away = s[1] & 1; }
  if (uuid == 0xFA25) t.make = PEBBLEBEE;
  if (uuid == 0xFCB2) { t.make = DULT; if (n > 1) t.away = !(s[1] & 1); }
  return t;
}
inline const char* tagName(const Tag& t) {
  static const char* const n[] = {"", "Find My tag", "Samsung SmartTag", "Google Find Hub tag", "Tile", "Chipolo", "PebbleBee", "Tracker tag"};
  return t.airtag ? "AirTag" : n[t.make];
}

// ---------------------------------------------------------------- thermometers
struct Climate { bool ok; float c, rh; int8_t battery; int co2, pm; };
inline Climate noClimate() { return {false, NAN, NAN, NONE, -1, -1}; }
inline void goveePack(Climate& o, uint32_t v) {
  o.c = (v & 0x7FFFFF) / 1000 / 10.0f * (v & 0x800000 ? -1 : 1);
  o.rh = (v & 0x7FFFFF) % 1000 / 10.0f;
}
inline Climate govee(const uint8_t* m, size_t n, const char* name) {
  Climate o = noClimate();
  if (n > 27)  // some send an iBeacon in the same field
    for (size_t i = 2; i + 13 <= n; i++) if (!memcmp(m + i, "INTELLI_ROCKS", 13)) { n -= 25; break; }
  const uint16_t id = n >= 2 ? le16(m) : 0;
  const size_t len = n - 2;
  uint8_t bat = 0xFF;  // the top bit means a sensor error
  if (id == 0xEC88 && len == 6) { goveePack(o, be24(m + 3)); bat = m[6]; }
  else if (id == 0xEC88 && (len == 7 || len == 9)) { o.c = (int16_t)le16(m + 3) / 100.0f; o.rh = le16(m + 5) / 100.0f; bat = m[7]; }
  else if (id == 0x8801 && len == 9) { o.c = (int16_t)le16(m + 6) / 100.0f; o.rh = le16(m + 8) / 100.0f; bat = m[10]; }
  else if (id == 0x0001 && (!strncmp(name, "GV", 2) || !strncmp(name, "Govee", 5))) {  // 0001 is not Govee's own number, so the name has to fit too
    if (strstr(name, "5106") && len == 6) {
      const uint32_t v = be32(m + 4), a = v & 0x7FFFFFFF;
      o.c = a / 1000000 / 10.0f * (v >> 31 ? -1 : 1);
      o.rh = a % 1000000 / 1000 / 10.0f;
      o.pm = a % 1000;
      bat = 0;
    } else if (strstr(name, "5140") && len == 8) { goveePack(o, be24(m + 4)); o.co2 = be16(m + 7); bat = m[9] ? 0xFF : 0; }
    else if (len == 9) { goveePack(o, be24(m + 5)); bat = m[8]; }
    else if (len == 6 || len == 8) { goveePack(o, be24(m + 4)); bat = m[7]; if (strstr(name, "5112") && len == 8 && m[9] == 0x82) o.rh = NAN; }
  }
  if (bat & 0x80 || isnan(o.c)) return noClimate();
  o.battery = bat ? bat : NONE;
  o.ok = true;
  return o;
}
inline Climate climateService(uint16_t uuid, const uint8_t* s, size_t n, const uint8_t* m, size_t mn);

// How long each BTHome value is. 0 = not known: stop reading there.
inline uint8_t bthomeLen(uint8_t id) {
  if ((id >= 0x0F && id <= 0x11) || (id >= 0x15 && id <= 0x2F)) return 1;
  switch (id) {
    case 0x00: case 0x01: case 0x09: case 0x3A: case 0x46: case 0x57: case 0x58: case 0x59: case 0x60: case 0x64: case 0x65: case 0x67: return 1;
    case 0x02: case 0x03: case 0x06: case 0x07: case 0x08: case 0x0C: case 0x0D: case 0x0E: case 0x12: case 0x13: case 0x14: case 0x3C: case 0x3D: case 0x3F: case 0x40: case 0x41: case 0x43: case 0x44: case 0x45: case 0x47:
    case 0x48: case 0x49: case 0x4A: case 0x51: case 0x52: case 0x56: case 0x5A: case 0x5D: case 0x5E: case 0x5F: case 0x61: case 0x66: case 0xF0: return 2;
    case 0x04: case 0x05: case 0x0A: case 0x0B: case 0x42: case 0x4B: case 0xF2: return 3;
    case 0x3E: case 0x4C: case 0x4D: case 0x4E: case 0x4F: case 0x50: case 0x55: case 0x5B: case 0x5C: case 0x62: case 0x63: case 0xF1: return 4;
  }
  return 0;
}
inline Climate climateService(uint16_t uuid, const uint8_t* s, size_t n, const uint8_t* m, size_t mn) {
  Climate o = noClimate();
  if (uuid == 0x181A && n == 13) { o.c = (int16_t)be16(s + 6) / 10.0f; o.rh = s[8]; o.battery = s[9]; }
  if (uuid == 0x181A && n == 15) { o.c = (int16_t)le16(s + 6) / 100.0f; o.rh = le16(s + 8) / 100.0f; o.battery = s[12]; }
  if ((uuid == 0xFD3D || uuid == 0x000D) && n >= 3) {  // SwitchBot. The newer ones put the values in the maker's data
    const uint8_t t = s[0] & 0x7F, *v = n >= 6 ? s + 3 : nullptr;
    if (!strchr("TtiIw45", t) || !t) return o;
    if (m && mn >= 13 && le16(m) == 0x0969) v = m + 10;
    if (!v) return o;
    const float c = (v[1] & 0x7F) + (v[0] & 15) / 10.0f;
    if (c == 0 && !(v[2] & 0x7F)) return o;  // no reading yet
    o.c = v[1] & 0x80 ? c : -c;
    o.rh = v[2] & 0x7F;
    o.battery = s[2] & 0x7F;
    if (t == '5' && m && mn >= 17 && be16(m + 15) <= 9999) o.co2 = be16(m + 15);
  }
  if (uuid == 0xFCD2 && n >= 3 && s[0] >> 5 == 2 && !(s[0] & 1)) {
    for (size_t i = 1; i < n;) {
      const uint8_t id = s[i++], len = bthomeLen(id), *v = s + i;
      if (!len || i + len > n) break;
      if (id == 0x01) o.battery = v[0] <= 100 ? v[0] : NONE;
      if (id == 0x02) o.c = (int16_t)le16(v) / 100.0f;
      if (id == 0x45) o.c = (int16_t)le16(v) / 10.0f;
      if (id == 0x57) o.c = (int8_t)v[0];
      if (id == 0x03) o.rh = le16(v) / 100.0f;
      if (id == 0x2E) o.rh = v[0];
      if (id == 0x12) o.co2 = le16(v);
      if (id == 0x0D) o.pm = le16(v);
      i += len;
    }
  }
  if (o.battery > 100) o.battery = NONE;
  o.ok = !isnan(o.c) || !isnan(o.rh) || o.co2 >= 0;
  return o;
}

// ---------------------------------------------------------------- everything one device has told so far
struct Facts {
  char name[33];        // plain ASCII
  Kind kind;
  bool guess;           // the kind follows from a hint, the device did not say it
  char maker[22];
  uint16_t look, member, svc[6];
  uint8_t svcs;
  bool hid;             // a mouse, keyboard or the like
  int8_t tx;            // sending power, 127 = not said
  Pods pods;
  int8_t buds[3];       // Fast Pair: left, right, case
  uint8_t budsCharge;
  bool pairing;         // it waits to be paired
  Tag tag;
  Climate climate;
  uint8_t apple;        // the last short Apple message, 0 = none
  uint8_t appleDoing;
  uint8_t beacon;       // 1 iBeacon, 2 Eddystone number, 3 Eddystone link, 4 its health
  char says[44];        // the link or number of a beacon
  int8_t power1m;       // what a beacon says it should measure at 1 m, 0 = not said
  int mv;
  float beaconC;
  uint8_t tuya;         // Smart Life device: 1 it is one, 2 set up in the app, 4 and it can't reach the internet now
};
inline void clearFacts(Facts& f) {
  memset(&f, 0, sizeof f);
  f.kind = OTHER;
  f.tx = 127;
  f.pods.left = f.pods.right = f.pods.box = f.buds[0] = f.buds[1] = f.buds[2] = NONE;
  f.tag = {NO_TAG, NONE, NONE, false};
  f.climate = noClimate();
  f.beaconC = NAN;
}

inline bool hasWord(const char* in, const char* w) {  // the words of w in "in", whole at the front, any case
  const size_t n = strlen(w);
  for (const char* p = in; *p; p++) {
    if (p != in && isalnum((uint8_t)p[-1]) && isalnum((uint8_t)*p)) continue;
    if (!strncasecmp(p, w, n)) return true;
  }
  return false;
}
inline Kind kindFromName(const char* s) {
  struct W { const char* w; Kind k; };
  static const W t[] = {
      {"mouse", MOUSE}, {"MX Master", MOUSE}, {"MX Anywhere", MOUSE}, {"MX Vertical", MOUSE}, {"MX Ergo", MOUSE}, {"M720", MOUSE}, {"M585", MOUSE}, {"M650", MOUSE}, {"M750", MOUSE}, {"Pebble M", MOUSE}, {"Trackpad", MOUSE},
      {"keyboard", KEYBOARD}, {"MX Keys", KEYBOARD}, {"MX Mechanical", KEYBOARD}, {"K380", KEYBOARD}, {"K780", KEYBOARD}, {"Keychron", KEYBOARD}, {"NuPhy", KEYBOARD},
      {"controller", GAME}, {"gamepad", GAME}, {"Xbox", GAME}, {"DualSense", GAME}, {"Joy-Con", GAME}, {"8BitDo", GAME}, {"Stadia", GAME},
      {"buds", HEADPHONES}, {"earbuds", HEADPHONES}, {"airpods", HEADPHONES}, {"headphone", HEADPHONES}, {"headset", HEADPHONES}, {"WH-", HEADPHONES}, {"WF-", HEADPHONES}, {"LE_WH-", HEADPHONES}, {"LE_WF-", HEADPHONES},
      {"QuietComfort", HEADPHONES}, {"Bose QC", HEADPHONES}, {"Beats", HEADPHONES}, {"Momentum", HEADPHONES}, {"JBL Tune", HEADPHONES}, {"JBL Live", HEADPHONES}, {"Soundcore", HEADPHONES}, {"Jabra", HEADPHONES}, {"Arctis", HEADPHONES},
      {"speaker", SPEAKER}, {"JBL", SPEAKER}, {"SoundLink", SPEAKER}, {"Sonos", SPEAKER}, {"Echo", SPEAKER}, {"HomePod", SPEAKER}, {"Soundbar", SPEAKER}, {"UE Boom", SPEAKER}, {"Marshall", SPEAKER},
      {"TV", TV}, {"Bravia", TV}, {"Roku", TV}, {"Chromecast", TV}, {"Fire TV", TV}, {"webOS", TV}, {"projector", TV},
      {"watch", WATCH}, {"Fitbit", WATCH}, {"Forerunner", WATCH}, {"Fenix", WATCH}, {"Venu", WATCH}, {"Instinct", WATCH}, {"Mi Band", WATCH}, {"Band", WATCH}, {"Amazfit", WATCH}, {"Oura", WATCH}, {"WHOOP", WATCH}, {"Charge", WATCH}, {"Versa", WATCH},
      {"Polar H", HEART}, {"HRM", HEART}, {"TICKR", HEART}, {"heart", HEART},
      {"iPhone", PHONE}, {"iPad", PHONE}, {"Galaxy", PHONE}, {"Pixel", PHONE}, {"OnePlus", PHONE}, {"phone", PHONE},
      {"MacBook", LAPTOP}, {"iMac", LAPTOP}, {"laptop", LAPTOP}, {"desktop", LAPTOP}, {"ThinkPad", LAPTOP}, {"Surface", LAPTOP}, {"PC", LAPTOP},
      {"GVH5", SENSOR}, {"Govee_H5", SENSOR}, {"thermo", SENSOR}, {"LYWSD03", SENSOR}, {"ATC_", SENSOR}, {"Ruuvi", SENSOR}, {"Inkbird", SENSOR}, {"sps", SENSOR}, {"temp", SENSOR}, {"MEATER", SENSOR},
      {"Hue", LIGHT}, {"bulb", LIGHT}, {"light", LIGHT}, {"lamp", LIGHT}, {"LED", LIGHT}, {"ihoment", LIGHT}, {"Govee_H6", LIGHT}, {"GVH6", LIGHT}, {"ELK-", LIGHT}, {"Triones", LIGHT}, {"LIFX", LIGHT}, {"Nanoleaf", LIGHT},
      {"Tesla", CAR}, {"OBD", CAR}, {"car", CAR}, {"Tile", TAG}, {"SmartTag", TAG}, {"Chipolo", TAG},
      {"lock", HOME}, {"printer", HOME}, {"DeskJet", HOME}, {"OfficeJet", HOME}, {"ENVY", HOME}, {"EPSON", HOME}, {"thermostat", HOME}, {"toothbrush", HOME}, {"Oral-B", HOME}, {"Roomba", HOME}, {"Nest", HOME}, {"plug", HOME}, {"switch", HOME}, {"camera", HOME}, {"scale", HOME}, {"garage", HOME}};
  // Cars from Tesla call themselves S, sixteen hex digits, C
  if (strlen(s) == 18 && s[0] == 'S' && strchr("CDPR", s[17])) {
    int i = 1;
    while (i < 17 && isxdigit((uint8_t)s[i])) i++;
    if (i == 17) return CAR;
  }
  for (auto& e : t) if (hasWord(s, e.w)) return e.k;
  return OTHER;
}

inline void addService(Facts& f, uint16_t u) {
  for (int i = 0; i < f.svcs; i++) if (f.svc[i] == u) return;
  if (f.svcs < 6) f.svc[f.svcs++] = u;
  if (u == 0x1812) f.hid = true;
  if (u >= 0xFC00 && service(u)) f.member = u;
}
inline void eddystoneLink(const uint8_t* s, size_t n, char* out, size_t cap) {
  static const char* const start[] = {"http://www.", "https://www.", "http://", "https://"};
  static const char* const end[] = {".com/", ".org/", ".edu/", ".net/", ".info/", ".biz/", ".gov/", ".com", ".org", ".edu", ".net", ".info", ".biz", ".gov"};
  size_t at = snprintf(out, cap, "%s", s[0] < 4 ? start[s[0]] : "");
  for (size_t i = 1; i < n && at + 7 < cap; i++) at += s[i] < 14 ? snprintf(out + at, cap - at, "%s", end[s[i]]) : snprintf(out + at, cap - at, "%c", s[i] > 32 && s[i] < 127 ? s[i] : '?');
}

// Reads one advert and adds what is new. Facts from earlier ones stay: devices often take turns with what they say.
inline void learn(const uint8_t* raw, size_t n, Facts& f) {
  Ad a;
  const uint8_t* maker = nullptr;
  size_t makerN = 0;
  uint16_t comp = 0xFFFF;
  for (size_t pos = 0; nextAd(raw, n, pos, a);) {  // the name and the maker first, others lean on them
    if ((a.type == 8 || a.type == 9) && a.n && (a.type == 9 || !f.name[0])) {
      size_t k = 0;
      for (size_t i = 0; i < a.n && k < sizeof f.name - 1; i++) {
        const uint8_t c = a.d[i];
        if ((c & 0xC0) == 0x80) continue;          // the rest of a UTF-8 letter
        f.name[k++] = c >= 32 && c < 127 ? c : '?';
      }
      while (k && f.name[k - 1] == ' ') k--;
      f.name[k] = 0;
    }
    if (a.type == 0xFF && a.n >= 2 && (!maker || le16(maker) == 0x004C)) { maker = a.d; makerN = a.n; comp = le16(a.d); }
  }
  for (size_t pos = 0; nextAd(raw, n, pos, a);) {
    const uint8_t* d = a.d;
    if (a.type == 0x02 || a.type == 0x03) for (int i = 0; i + 1 < a.n; i += 2) addService(f, le16(d + i));
    if (a.type == 0x0A && a.n) f.tx = (int8_t)d[0];
    if (a.type == 0x19 && a.n >= 2) f.look = le16(d);
    if (a.type == 0x16 && a.n >= 2) {
      const uint16_t u = le16(d);
      const uint8_t* s = d + 2;
      const size_t k = a.n - 2;
      addService(f, u);
      const Tag t = tagService(u, s, k);
      if (t.make) f.tag = t;
      const Climate c = climateService(u, s, k, maker, makerN);
      if (c.ok) {
        // A sensor may send temperature and humidity in turns.
        if (!isnan(c.c)) f.climate.c = c.c;
        if (!isnan(c.rh)) f.climate.rh = c.rh;
        if (c.battery != NONE) f.climate.battery = c.battery;
        if (c.co2 >= 0) f.climate.co2 = c.co2;
        if (c.pm >= 0) f.climate.pm = c.pm;
        f.climate.ok = true;
      }
      if (u == 0xFD50 && k >= 4 && s[0] >> 4 == 4) f.tuya = 1 | (s[0] & 8 ? 2 : 0) | ((s[0] & 10) == 10 ? 4 : 0);
      if (u == 0xFE2C) {
        f.pairing = k == 3;
        for (size_t i = 1; k > 3 && i < k; i += 1 + (s[i] >> 4)) {  // fields: length and type in one byte, then the data
          const uint8_t len = s[i] >> 4, type = s[i] & 15;
          if ((type != 3 && type != 4) || len != 3 || i + 3 >= k) continue;
          f.budsCharge = 0;
          for (int b = 0; b < 3; b++) {
            const uint8_t v = s[i + 1 + b];
            f.buds[b] = (v & 0x7F) <= 100 ? v & 0x7F : NONE;
            if (v & 0x80 && f.buds[b] != NONE) f.budsCharge |= 1 << b;
          }
          break;
        }
      }
      if (u == 0xFEAA && k > 1) {
        if (s[0] == 0x00 && k >= 18) {
          f.beacon = 2;
          f.power1m = (int8_t)s[1] - 41;
          snprintf(f.says, sizeof f.says, "%02X%02X%02X%02X%02X%02X", s[12], s[13], s[14], s[15], s[16], s[17]);
        }
        if (s[0] == 0x10 && k > 2) { f.beacon = 3; f.power1m = (int8_t)s[1] - 41; eddystoneLink(s + 2, k - 2, f.says, sizeof f.says); }
        if (s[0] == 0x20 && k >= 14 && !s[1]) { if (!f.beacon) f.beacon = 4; f.mv = be16(s + 2); if (be16(s + 4) != 0x8000) f.beaconC = (int16_t)be16(s + 4) / 256.0f; }
      }
    }
  }
  if (comp == 0x004C) {
    f.apple = f.apple ? f.apple : 1;
    for (size_t i = 2; i + 1 < makerN;) {  // several short messages in a row
      const uint8_t t = maker[i], len = maker[i + 1];
      if (i + 2 + len > makerN) break;
      if (t == 0x02 && len == 21) {
        const uint8_t* b = maker + i + 2;
        if (memcmp(b, "INTELLI_ROCKS", 13)) {  // Govee adds one of these to its thermometers
          f.beacon = 1;
          f.power1m = (int8_t)b[20];
          snprintf(f.says, sizeof f.says, "%02X%02X%02X%02X / %u / %u", b[0], b[1], b[2], b[3], be16(b + 16), be16(b + 18));
        }
      } else if (t == 0x10 && len >= 1) { f.apple = t; f.appleDoing = maker[i + 2] & 15; }
      else if (t != 0x12 && f.apple != 0x10) f.apple = t;
      i += 2 + len;
    }
    const Pods p = pods(maker, makerN);
    if (p.ok) f.pods = p;
    const Tag t = tagApple(maker, makerN);
    if (t.make) f.tag = t;
  }
  if (comp == 0x0006 && makerN >= 3 && maker[2] == 3) f.pairing = true;  // Microsoft Swift Pair
  if (comp == 0x07D0 && makerN >= 8) for (int i = 0; i < f.svcs; i++) if (f.svc[i] == 0xA201) f.tuya = 1 | (maker[2] & 0x80 ? 2 : 0);  // the older kind
  if (maker && comp != 0x004C) { const Climate c = govee(maker, makerN, f.name); if (c.ok) f.climate = c; }

  // Who made it
  const Named *co = comp == 0xFFFF ? nullptr : company(comp), *mem = f.member ? service(f.member) : nullptr;
  if (f.climate.ok && comp == 0x0001) co = company(0xEC88);
  if (f.tag.make) {
    static const char* const by[] = {"", "Apple", "Samsung", "Google", "Tile", "Chipolo", "PebbleBee", ""};
    put(f.maker, f.tag.make == FINDMY && !f.tag.airtag ? "Apple network" : by[f.tag.make]);
  } else if (co && !(f.beacon == 1 && comp == 0x004C)) put(f.maker, co->name);
  else if (mem && !f.maker[0] && (f.member != 0xFEAA && f.member != 0xFE2C && f.member != 0xFCD2 && f.member != 0xFE59 && f.member != 0xFD6F && f.member != 0xFCB2)) put(f.maker, mem->name);

  // What it is: what it says itself comes first, hints last
  const Named* l = f.look ? look(f.look) : nullptr;
  f.guess = false;
  if (f.tag.make) f.kind = TAG;
  else if (f.pods.ok) f.kind = HEADPHONES;
  else if (l && l->kind != OTHER) f.kind = l->kind;
  else if (f.climate.ok) f.kind = SENSOR;
  else {
    f.guess = true;
    f.kind = kindFromName(f.name);
    for (int i = 0; i < f.svcs && f.kind == OTHER; i++) if (const Named* s = service(f.svc[i])) f.kind = s->kind;
    if (f.kind == OTHER && f.beacon) { f.kind = BEACON; f.guess = false; }
    if (f.kind == OTHER && comp == 0x0006 && makerN >= 4 && maker[2] == 1) {  // Microsoft says which kind of machine
      const uint8_t t = maker[3] & 31;
      f.kind = t == 1 ? GAME : t == 6 || t == 7 || t == 8 || t == 11 ? PHONE : LAPTOP;
      f.guess = false;
    }
    if (f.kind == OTHER && comp == 0x004C) {
      f.kind = f.apple == 0x0B ? WATCH : f.apple == 0x06 ? HOME : f.appleDoing == 0x0A ? WATCH : APPLE;
      f.guess = f.kind != APPLE;
    }
    if (f.kind == OTHER && co) f.kind = co->kind;
    if (f.kind == OTHER) f.guess = false;
  }
  if (f.kind == MOUSE || f.kind == KEYBOARD) f.hid = true;
}

// What to call it when it gives no name.
inline bool onlyDigits(const char* s) {  // "0102000000" is a number for machines, not a name
  int n = 0;
  for (; *s; s++, n++) if (!isxdigit((uint8_t)*s)) return false;
  return n >= 8;
}
inline void title(const Facts& f, char* out, size_t cap) {
  if (f.name[0] && !(f.maker[0] && onlyDigits(f.name))) snprintf(out, cap, "%s", f.name);
  else if (f.pods.ok) snprintf(out, cap, "%s", podsModel(f.pods.model));
  else if (f.tag.make) snprintf(out, cap, "%s", tagName(f.tag));
  else if (f.beacon == 1) snprintf(out, cap, "Shop or room beacon");
  else if (f.kind == APPLE) snprintf(out, cap, "Apple device");
  else if (f.kind != OTHER && f.maker[0]) snprintf(out, cap, "%s %s", f.maker, kindName(f.kind));
  else if (f.kind != OTHER) snprintf(out, cap, "%s", kindName(f.kind));
  else if (f.maker[0]) snprintf(out, cap, "%s device", f.maker);
  else snprintf(out, cap, "No name");
}
inline int battery(const Facts& f) {  // the one number for lists, -1 = not said
  if (f.pods.ok) return f.pods.single || f.pods.right == NONE ? f.pods.left : f.pods.left == NONE ? f.pods.right : f.pods.left < f.pods.right ? f.pods.left : f.pods.right;
  if (f.buds[0] != NONE) return f.buds[1] != NONE && f.buds[1] < f.buds[0] ? f.buds[1] : f.buds[0];
  if (f.buds[1] != NONE) return f.buds[1];
  return f.climate.battery;
}
inline const char* appleDoing(uint8_t v) {
  switch (v) {
    case 3: return "Lying idle";
    case 5: return "Playing sound, locked";
    case 7: return "Screen is on";
    case 9: return "Showing a video";
    case 10: return "On a wrist, unlocked";
    case 11: return "Just used";
    case 13: return "Driving";
    case 14: return "In a call";
  }
  return nullptr;
}

// One advert field in plain words, for the raw page.
inline void explain(const Ad& a, char* out, size_t cap) {
  const uint8_t* d = a.d;
  auto name = [&](uint16_t u) -> const char* { const Named* s = service(u); return s ? s->name : nullptr; };
  snprintf(out, cap, "%d bytes", a.n);
  if (a.type == 0x01 && a.n) snprintf(out, cap, d[0] & 4 ? "Low Energy only" : "Also speaks classic");
  if ((a.type == 8 || a.type == 9) && a.n) {
    size_t k = 0;
    for (size_t i = 0; i < a.n && k + 1 < cap; i++) out[k++] = d[i] >= 32 && d[i] < 127 ? d[i] : '?';
    out[k] = 0;
  }
  if (a.type == 0x0A && a.n) snprintf(out, cap, "%d dBm", (int8_t)d[0]);
  if (a.type == 0x19 && a.n >= 2) { const Named* l = look(le16(d)); snprintf(out, cap, "%s", l ? l->name : "Unknown kind"); }
  if ((a.type == 0x02 || a.type == 0x03 || a.type == 0x16) && a.n >= 2) {
    if (const char* s = name(le16(d))) snprintf(out, cap, "%s", s); else snprintf(out, cap, "Number %04X", le16(d));
  }
  if (a.type == 0xFF && a.n >= 2) {
    const Named* c = company(le16(d));
    if (c) snprintf(out, cap, "%s, %d bytes", c->name, a.n - 2); else snprintf(out, cap, "Company %04X, %d bytes", le16(d), a.n - 2);
  }
}

// ---------------------------------------------------------------- mouse and keyboard reports
// A report map tells where each value sits in the bytes that follow. This keeps the ones that are of use here.
struct HidField {
  uint8_t id, bits, count;   // report number, bits per value, how many
  bool list, relative, sign; // list = each value is the number of a pressed key
  uint16_t page, usage, bit; // usage of the first value, place of its first bit
  int32_t lo;
};
struct HidMap {
  HidField f[40];
  uint8_t n;
  bool mouse, keyboard, media;
  bool uses(uint8_t id) const { for (int i = 0; i < n; i++) if (f[i].id == id) return true; return false; }
};
inline void hidMap(const uint8_t* d, size_t n, HidMap& m) {
  memset(&m, 0, sizeof m);
  struct G { uint16_t page; int32_t lo, hi; uint8_t size, id; uint16_t count; } g = {}, stack[4];
  int depth = 0, uses = 0;
  uint32_t use[24], uMin = 0, uMax = 0;
  bool range = false;
  uint16_t at[8] = {};        // bits used so far, for each report number met
  uint8_t ids[8] = {}, nids = 0;
  for (size_t i = 0; i < n;) {
    const uint8_t head = d[i++], len = (head & 3) == 3 ? 4 : head & 3;
    if (head == 0xFE) { if (i >= n) break; i += 2 + d[i]; continue; }  // a long item, nobody uses them
    if (i + len > n) break;
    uint32_t v = 0;
    for (int k = 0; k < len; k++) v |= (uint32_t)d[i + k] << 8 * k;
    const int32_t sv = len == 1 ? (int8_t)v : len == 2 ? (int16_t)v : (int32_t)v;
    i += len;
    switch (head & 0xFC) {
      case 0x04: g.page = v; break;
      case 0x14: g.lo = sv; break;
      case 0x24: g.hi = g.lo < 0 ? sv : (int32_t)v; break;
      case 0x74: g.size = v > 32 ? 32 : v; break;
      case 0x84: g.id = v; break;
      case 0x94: g.count = v > 1024 ? 1024 : v; break;
      case 0xA4: if (depth < 4) stack[depth++] = g; break;
      case 0xB4: if (depth) g = stack[--depth]; break;
      case 0x08: if (uses < 24) use[uses++] = len == 4 ? v : (uint32_t)g.page << 16 | v; break;
      case 0x18: uMin = len == 4 ? v : (uint32_t)g.page << 16 | v; range = true; break;
      case 0x28: uMax = len == 4 ? v : (uint32_t)g.page << 16 | v; range = true; break;
      case 0x80: {
        int slot = 0;
        while (slot < nids && ids[slot] != g.id) slot++;
        if (slot == nids) { if (nids == 8) return; ids[nids++] = g.id; }
        const uint16_t from = at[slot];
        at[slot] += g.size * g.count;
        if (v & 1 || !g.size) goto local;  // padding
        const bool list = !(v & 2);
        auto keep = [&](uint32_t u, int first, int count) {
          const uint16_t page = u >> 16, id = u;
          const bool want = page == 9 || page == 7 || page == 0x0C || (page == 1 && (id == 0x30 || id == 0x31 || id == 0x38));
          if (!want || m.n >= 40) return;
          HidField& f = m.f[m.n++];
          f = {g.id, g.size, (uint8_t)(count > 255 ? 255 : count), list, (v & 4) != 0, g.lo < 0, page, id, (uint16_t)(from + first * g.size), g.lo};
          if (page == 1 && id == 0x30 && f.relative) m.mouse = true;
          if (page == 7 && (list || count > 8)) m.keyboard = true;
          if (page == 0x0C && id != 0x238) m.media = true;
        };
        if (list) keep(range ? uMin : uses ? use[0] : (uint32_t)g.page << 16, 0, g.count);
        else if (range) {
          const uint32_t span = uMax >= uMin ? uMax - uMin + 1 : 1;
          keep(uMin, 0, g.count < span ? g.count : span);
        } else for (int k = 0; k < g.count && uses; k++) {  // named one by one
          const int u = k < uses ? k : uses - 1;
          int run = 1;
          while (k + run < g.count && k + run < uses && use[k + run] == use[k] + run && g.size == 1) run++;
          keep(use[u], k, run);
          k += run - 1;
        }
        goto local;
      }
      case 0x90: case 0xB0: case 0xA0: case 0xC0:
      local: uses = 0; uMin = uMax = 0; range = false; break;
    }
  }
}
inline int32_t bitsAt(const uint8_t* r, size_t n, uint32_t bit, int bits, bool sign) {
  if (bit + bits > n * 8 || !bits) return 0;
  uint32_t v = 0;
  for (int k = 0; k < bits; k++) if (r[(bit + k) >> 3] >> ((bit + k) & 7) & 1) v |= 1u << k;
  if (sign && bits < 32 && v >> (bits - 1) & 1) v |= ~0u << bits;
  return (int32_t)v;
}
struct HidNews {
  int32_t dx, dy, wheel, pan;
  bool moved, clicked, typed, mediaKey;  // which of these the report carries
  uint32_t buttons;
  uint8_t mods, key[6], keys;            // mods: bit 0 left Ctrl, Shift, Alt, Win, then the right ones
  uint16_t media;
};
inline HidNews hidRead(const HidMap& m, uint8_t id, const uint8_t* r, size_t n) {
  HidNews o = {};
  for (int i = 0; i < m.n; i++) {
    const HidField& f = m.f[i];
    if (f.id != id) continue;
    if (f.page == 7) o.typed = true;
    if (f.page == 9) o.clicked = true;
    if (f.page == 0x0C && f.usage != 0x238) o.mediaKey = true;
    for (int k = 0; k < f.count; k++) {
      const int32_t v = bitsAt(r, n, f.bit + k * f.bits, f.bits, f.sign);
      if (!v) continue;
      if (f.page == 1 && f.relative) { (f.usage == 0x30 ? o.dx : f.usage == 0x31 ? o.dy : o.wheel) += v; o.moved = true; }
      if (f.page == 0x0C && f.usage == 0x238) o.pan += v;
      const uint32_t u = f.list ? v - f.lo + f.usage : f.usage + k;
      if (f.page == 9 && u >= 1 && u <= 32) o.buttons |= 1u << (u - 1);
      if (f.page == 0x0C && f.usage != 0x238 && !o.media) o.media = u;
      if (f.page == 7) {
        if (u >= 0xE0 && u <= 0xE7) o.mods |= 1 << (u - 0xE0);
        else if (u >= 4 && u < 0xE0 && o.keys < 6) o.key[o.keys++] = u;  // 1 to 3 mean too many at once
      }
    }
  }
  return o;
}
// The key as printed on a US keyboard.
inline void keyName(uint8_t u, char* out, size_t cap) {
  static const char* const low[] = {"Enter", "Esc", "Backspace", "Tab", "Space", "-", "=", "[", "]", "\\", "#", ";", "'", "`", ",", ".", "/", "Caps Lock"};              // 28..39
  static const char* const mid[] = {"Print", "Scroll", "Pause", "Insert", "Home", "Page up", "Delete", "End", "Page down", "Right", "Left", "Down", "Up", "Num Lock", "/", "*", "-", "+", "Enter"};  // 46..58
  if (u >= 0x04 && u <= 0x1D) snprintf(out, cap, "%c", 'A' + u - 4);
  else if (u >= 0x1E && u <= 0x27) snprintf(out, cap, "%d", (u - 0x1D) % 10);
  else if (u >= 0x28 && u <= 0x39) snprintf(out, cap, "%s", low[u - 0x28]);
  else if (u >= 0x3A && u <= 0x45) snprintf(out, cap, "F%d", u - 0x39);
  else if (u >= 0x46 && u <= 0x58) snprintf(out, cap, "%s", mid[u - 0x46]);
  else if (u >= 0x59 && u <= 0x62) snprintf(out, cap, "%d", (u - 0x58) % 10);
  else if (u == 0x63) snprintf(out, cap, ".");
  else if (u == 0x65) snprintf(out, cap, "Menu");
  else if (u >= 0x68 && u <= 0x73) snprintf(out, cap, "F%d", u - 0x5B);
  else snprintf(out, cap, "Key %d", u);
}
inline const char* mediaName(uint16_t u) {
  switch (u) {
    case 0xE9: return "Louder"; case 0xEA: return "Quieter"; case 0xE2: return "Mute"; case 0xCD: return "Play"; case 0xB0: return "Play"; case 0xB1: return "Pause";
    case 0xB5: return "Next song"; case 0xB6: return "Last song"; case 0xB7: return "Stop"; case 0x6F: return "Brighter"; case 0x70: return "Darker"; case 0x192: return "Calculator";
    case 0x18A: return "Mail"; case 0x221: return "Search"; case 0x223: return "Home"; case 0x224: return "Back"; case 0x225: return "Forward"; case 0x30: return "Power"; case 0x29D: return "Language"; case 0x79: return "Keyboard light up"; case 0x7A: return "Keyboard light down";
  }
  return "Special key";
}

// ---------------------------------------------------------------- values read after connecting
struct GattName { uint16_t id; const char* name; };
inline const char* valueName(uint16_t u) {
  static const GattName t[] = {
      {0x2A00, "Name"}, {0x2A01, "Kind of device"}, {0x2A04, "Preferred pace"}, {0x2A05, "List has changed"}, {0x2A07, "Sending power"}, {0x2A0F, "Time zone"}, {0x2A19, "Battery"}, {0x2A1C, "Body temperature"},
      {0x2A24, "Model"}, {0x2A25, "Serial number"}, {0x2A26, "Firmware"}, {0x2A27, "Hardware"}, {0x2A28, "Software"}, {0x2A29, "Maker"}, {0x2A2B, "Its clock"}, {0x2A35, "Blood pressure"}, {0x2A37, "Heart rate"},
      {0x2A38, "Worn at"}, {0x2A3F, "Alert"}, {0x2A4A, "Input info"}, {0x2A4B, "Report map"}, {0x2A4D, "Input report"}, {0x2A4E, "Input mode"}, {0x2A50, "Product number"}, {0x2A53, "Running"}, {0x2A5B, "Bike speed"},
      {0x2A5E, "Blood oxygen"}, {0x2A5F, "Blood oxygen"}, {0x2A63, "Bike power"}, {0x2A6D, "Air pressure"}, {0x2A6E, "Temperature"}, {0x2A6F, "Humidity"}, {0x2A76, "UV index"}, {0x2A98, "Weight"}, {0x2A9D, "Weight"},
      {0x2AA6, "Finds new addresses"}, {0x2ACD, "Treadmill"}, {0x2AD2, "Indoor bike"}, {0x2B29, "What the visitor can"}, {0x2B2A, "Version of this list"}, {0x2B3A, "What it can"},
      // every Windows PC and many new headphones offer these
      {0x2B51, "Its part in calls"}, {0x2B7D, "Volume"}, {0x2B7E, "Volume control"}, {0x2B7F, "Volume notes"}, {0x2B93, "Player"}, {0x2B96, "Song has changed"}, {0x2B97, "Song"}, {0x2B98, "Length of the song"},
      {0x2B99, "Place in the song"}, {0x2B9A, "Playing speed"}, {0x2BA1, "Playing order"}, {0x2BA2, "Playing orders"}, {0x2BA3, "Playing or paused"}, {0x2BA4, "Play and pause"}, {0x2BA5, "Player buttons"},
      {0x2BB3, "Phone company"}, {0x2BB4, "Call service"}, {0x2BB5, "Kind of network"}, {0x2BB6, "Kinds of calls"}, {0x2BB9, "Calls now"}, {0x2BBA, "Sound number"}, {0x2BBB, "Call notes"}, {0x2BBD, "State of the call"},
      {0x2BBE, "Answer and hang up"}, {0x2BBF, "Call buttons"}, {0x2BC0, "Why a call ended"}, {0x2BC1, "Incoming call"}, {0x2BC2, "Who is calling"}, {0x2BC3, "Microphone off"}, {0x2BC4, "Sound to it"},
      {0x2BC5, "Sound from it"}, {0x2BC6, "Sound control"}, {0x2BC9, "What it can play"}, {0x2BCA, "Left or right"}, {0x2BCB, "What it can record"}, {0x2BCC, "Where it records"}, {0x2BCD, "Sounds possible now"}, {0x2BCE, "Sounds possible"}};
  for (auto& e : t) if (e.id == u) return e.name;
  return nullptr;
}
inline float medFloat(const uint8_t* v) {  // 24-bit number, 8-bit power of ten
  int32_t m = le24(v);
  if (m & 0x800000) m -= 0x1000000;
  return m * powf(10, (int8_t)v[3]);
}
// The value as a number for the graph. NAN = it is not one.
inline float valueNumber(uint16_t u, const uint8_t* v, size_t n) {
  switch (u) {
    case 0x2A19: return n && v[0] <= 100 ? v[0] : NAN;
    case 0x2A07: return n ? (int8_t)v[0] : NAN;
    case 0x2A37: return n < 2 || (v[0] & 1 && n < 3) ? NAN : v[0] & 1 ? le16(v + 1) : v[1];
    case 0x2A6E: return n < 2 || le16(v) == 0x8000 ? NAN : (int16_t)le16(v) / 100.0f;
    case 0x2A6F: return n < 2 || le16(v) == 0xFFFF ? NAN : le16(v) / 100.0f;
    case 0x2A6D: return n < 4 ? NAN : le32(v) / 1000.0f;
    case 0x2A1C: return n < 5 ? NAN : v[0] & 1 ? (medFloat(v + 1) - 32) / 1.8f : medFloat(v + 1);
    case 0x2A9D: return n < 3 ? NAN : v[0] & 1 ? le16(v + 1) * 0.0045359f : le16(v + 1) * 0.005f;
    case 0x2A63: return n < 4 ? NAN : (int16_t)le16(v + 2);
    case 0x2A76: return n ? v[0] : NAN;
  }
  return NAN;
}
inline const char* valueUnit(uint16_t u) {
  switch (u) {
    case 0x2A19: case 0x2A6F: return "%";
    case 0x2A37: return "beats / min";
    case 0x2A6E: case 0x2A1C: return "C";
    case 0x2A6D: return "hPa";
    case 0x2A9D: return "kg";
    case 0x2A63: return "W";
    case 0x2A07: return "dBm";
  }
  return "";
}
inline bool textValue(uint16_t u) { return u == 0x2A00 || (u >= 0x2A24 && u <= 0x2A29); }
// In plain words. Returns false when all that can be shown is the bytes.
inline bool valueText(uint16_t u, const uint8_t* v, size_t n, char* out, size_t cap) {
  static const char* const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  static const char* const worn[] = {"Elsewhere", "Chest", "Wrist", "Finger", "Hand", "Ear", "Foot"};
  out[0] = 0;
  if (!n) { snprintf(out, cap, "Empty"); return true; }
  if (u == 0x2A37 && n >= 2 && (v[0] & 6) == 4) { snprintf(out, cap, "No skin contact"); return true; }
  const float num = valueNumber(u, v, n);
  if (!isnan(num)) {
    const char* unit = u == 0x2A37 ? "bpm" : valueUnit(u);
    snprintf(out, cap, u == 0x2A6E || u == 0x2A6F || u == 0x2A6D || u == 0x2A9D || u == 0x2A1C ? "%.1f %s" : "%.0f %s", num, unit);
    return true;
  }
  if (u == 0x2A01 && n >= 2) { const Named* l = look(le16(v)); snprintf(out, cap, "%s", l ? l->name : "Not said"); return true; }
  if (u == 0x2A38 && v[0] < 7) { snprintf(out, cap, "%s", worn[v[0]]); return true; }
  if (u == 0x2A2B && n >= 7 && v[2] >= 1 && v[2] <= 12) { snprintf(out, cap, "%s %d, %u, %02d:%02d", months[v[2] - 1], v[3], le16(v), v[4], v[5]); return true; }
  if (u == 0x2A50 && n >= 7) { snprintf(out, cap, "%s %04X:%04X", v[0] == 2 ? "USB" : "No.", le16(v + 1), le16(v + 3)); return true; }
  if (u == 0x2AA6) { snprintf(out, cap, v[0] ? "Yes" : "No"); return true; }
  if (u == 0x2A04 && n >= 8) { snprintf(out, cap, "%d to %d ms", le16(v) * 5 / 4, le16(v + 2) * 5 / 4); return true; }
  size_t good = 0;
  for (size_t i = 0; i < n; i++) good += v[i] >= 32 && v[i] < 127;
  if (textValue(u) || (n >= 3 && good * 10 >= n * 9)) {
    size_t k = 0;
    for (size_t i = 0; i < n && v[i] && k + 1 < cap; i++) {
      if ((v[i] & 0xC0) == 0x80) continue;
      out[k++] = v[i] >= 32 && v[i] < 127 ? v[i] : '?';
    }
    out[k] = 0;
    if (!k) snprintf(out, cap, "Empty");
    return true;
  }
  size_t k = 0;
  for (size_t i = 0; i < n && k + 6 < cap; i++) k += snprintf(out + k, cap - k, "%s%02X", i ? " " : "", v[i]);
  return false;
}

// ---------------------------------------------------------------- distance in words
inline float near01(float dbm) { return isnan(dbm) ? 0 : fminf(1, fmaxf(0, (dbm + 100) / 65)); }
inline const char* nearWord(float dbm) { return isnan(dbm) ? "Lost" : dbm > -48 ? "Right here" : dbm > -62 ? "Close" : dbm > -76 ? "Near" : dbm > -90 ? "Far" : "Very far"; }
inline const char* nearText(float dbm) {
  return isnan(dbm) ? "Not heard for a while" : dbm > -48 ? "within arm's reach" : dbm > -62 ? "a few steps away" : dbm > -76 ? "in this room or the next" : dbm > -90 ? "some rooms or walls away" : "at the edge of what I hear";
}
// Only beacons say how loud they are, and walls and people change it a lot.
inline float metres(const Facts& f, float dbm) { return !f.power1m || isnan(dbm) ? NAN : powf(10, (f.power1m - dbm) / 22); }
}  // namespace ble
