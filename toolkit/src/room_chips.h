#pragma once
// Reads the small sensor boards that plug into the I2C socket: finds them by themselves, notices when they are unplugged, and never
// waits. It only needs somebody who moves bytes, so tools/room_test.cpp can plug in made-up ones.
#include "room_core.h"

namespace room {
struct Wires {
  virtual bool write(uint8_t addr, const uint8_t* b, int n) = 0;  // false = nobody answered. n = 0 only asks who is there
  virtual bool read(uint8_t addr, uint8_t* b, int n) = 0;
  virtual void rest(int ms) = 0;                                  // only 1 or 2 ms, while looking for new ones
  // A plug that sits loosely loses a word now and then, so everything is tried three times
  bool cmd(uint8_t a, std::initializer_list<uint8_t> b) { return write(a, b.begin(), b.size()) || write(a, b.begin(), b.size()) || write(a, b.begin(), b.size()); }
  bool reg(uint8_t a, uint8_t r, uint8_t* b, int n) {
    for (int i = 0; i < 3; i++) if (write(a, &r, 1) && read(a, b, n)) return true;
    return false;
  }
  // Some chips forget the question when the wires come to rest before the answer
  virtual bool ask(uint8_t a, uint8_t r, uint8_t* b, int n) { return write(a, &r, 1) && read(a, b, n); }
  bool askSure(uint8_t a, uint8_t r, uint16_t* v) {  // two bytes, the low one first
    uint8_t b[2], c[2];
    for (int i = 0; i < 4; i++) if (ask(a, r, b, 2) && ask(a, r, c, 2) && b[0] == c[0] && b[1] == c[1]) { *v = le16(b); return true; }
    return false;
  }
  // For chips that send no check bytes: only what arrives twice the same is believed. n up to 24
  bool sure(uint8_t a, uint8_t r, uint8_t* b, int n) {
    uint8_t c[24];
    if (!reg(a, r, b, n)) return false;
    for (int i = 0; i < 4; i++) {
      if (!reg(a, r, c, n)) return false;
      if (!memcmp(b, c, n)) return true;
      memcpy(b, c, n);
    }
    return false;
  }
};

enum Kind : uint8_t { NO_CHIP, BME280, BMP280, BMP390, SHT4X, SHT3X, AHT20, SCD4X, BH1750, LPS22, BMP180, BME680, BMP58X, DPS310, SHTC3, SHT2X, TMP117, SCD30, VEML7700, KINDS };
struct About { const char* name; const char* what; uint8_t tempRank, humidRank, pressRank; };  // rank: the best one is believed. 0 = does not measure it
inline const About& about(Kind k) {
  static const About A[] = {
      {"", "", 0, 0, 0},
      {"BME280", "Temperature, humidity, pressure", 9, 4, 3},
      {"BMP280", "Pressure, temperature", 3, 0, 2},
      {"BMP390", "Fine pressure, temperature", 5, 0, 7},
      {"SHT4x", "Temperature, humidity", 14, 9, 0},
      {"SHT3x", "Temperature, humidity", 13, 8, 0},
      {"AHT20", "Temperature, humidity", 10, 5, 0},
      {"SCD4x", "CO2, temperature, humidity", 7, 2, 0},
      {"BH1750", "Light", 0, 0, 0},
      {"LPS22", "Pressure, temperature", 1, 0, 5},
      {"BMP180", "Pressure, temperature", 2, 0, 1},
      {"BME680", "Temperature, humidity, pressure", 8, 3, 4},
      {"BMP58x", "Fine pressure, temperature", 6, 0, 8},
      {"DPS310", "Fine pressure, temperature", 4, 0, 6},
      {"SHTC3", "Temperature, humidity", 12, 7, 0},
      {"HTU21", "Temperature, humidity", 11, 6, 0},
      {"TMP117", "Exact temperature", 15, 0, 0},
      {"SCD30", "CO2, temperature, humidity", 6, 1, 0},
      {"VEML7700", "Light", 0, 0, 0},
  };
  return A[k];
}

struct Chip {
  Kind kind = NO_CHIP;
  uint8_t addr = 0, step = 0, misses = 0, tries = 0;  // misses: errors in a row. tries: how often it was not ready yet
  uint32_t at = 0;           // when the running step may go on
  uint32_t goodAt = 0;       // the last good reading, 0 = none yet
  float v[CHANNELS];
  uint8_t mark[8];           // the start of its calibration: tells whether it is still the same board
  uint16_t told = 0;         // the air pressure a CO2 sensor was told
  uint32_t raw = 0;          // the first half of a measurement that comes in two
  union {
    Bosch280 c280;
    Bosch390 c390;
    Bosch180 c180;
    Bosch680 c680;
    Infineon310 c310;
  };
  Chip() : c390() {}
  void none() { for (float& x : v) x = NAN; }
};

class Chips {
 public:
  static constexpr int MAX = 6;
  Chip chip[MAX];
  bool looked = false;       // went through all addresses once
  uint32_t every = 2000;     // ms between two readings
  bool hurry = false;        // leave out what takes long: the CO2 sensors
  float ambient = NAN;       // hPa. In thin air a CO2 sensor reads too little unless it knows

  explicit Chips(Wires& w) : w(w) {}
  bool hasThermometer() const { for (auto& c : chip) if (about(c.kind).tempRank) return true; return false; }
  int count() const { int n = 0; for (auto& c : chip) n += c.kind != NO_CHIP; return n; }
  void forget() { for (auto& c : chip) c = Chip(); looked = false; next = 0; }

  // One small step for each call: at most one new address and one chip. True when there is a new reading
  bool poll(uint32_t now) {
    if (now - searchAt >= (looked ? 450u : 25u)) { searchAt = now; search(now); }
    for (int i = 0; i < MAX; i++) {
      Chip& c = chip[turn = (turn + 1) % MAX];
      if (c.kind == NO_CHIP || (int32_t)(now - c.at) < 0 || (hurry && slow(c.kind))) continue;
      const uint32_t was = c.goodAt;
      if (!work(c, now)) {
        c.step = c.tries = 0;
        c.at = now + 300;
        if (++c.misses >= 6) c = Chip();  // unplugged
      }
      return c.goodAt != was && c.goodAt;
    }
    return false;
  }
  // The best reading of each thing, NAN = nobody measures it. Older than 20 s does not count
  // from: when that reading came, to tell a new one from one that was seen before
  void best(uint32_t now, float* out, uint32_t* from = nullptr) const {
    uint8_t rank[CHANNELS] = {};
    for (int i = 0; i < CHANNELS; i++) { out[i] = NAN; if (from) from[i] = 0; }
    for (auto& c : chip) {
      if (c.kind == NO_CHIP || !c.goodAt || now - c.goodAt > 20000 + every) continue;
      const About& a = about(c.kind);
      const uint8_t r[CHANNELS] = {a.tempRank, a.humidRank, a.pressRank, 1, 1, 0};
      for (int i = 0; i < CHANNELS; i++) if (!isnan(c.v[i]) && r[i] > rank[i]) {
        rank[i] = r[i], out[i] = c.v[i];
        if (from) from[i] = c.goodAt;
      }
    }
  }
  // Another number when another board answers: one that was plugged in, or one that fell silent
  uint32_t who(uint32_t now) const {
    uint32_t h = 0;
    for (auto& c : chip) if (c.kind != NO_CHIP && c.goodAt && now - c.goodAt <= 20000 + every) h += (c.kind * 256u + c.addr) * 2654435761u;
    return h;
  }
  // Before the T-Embed sleeps: a CO2 sensor would go on measuring and take as much power as all the rest
  void sleep() {
    for (auto& c : chip) {
      if (c.kind == SCD4X) w.cmd(c.addr, {0x3F, 0x86});
      else if (c.kind == SCD30 && told30) w.cmd(c.addr, {0x01, 0x04}), told30 = 0;  // only if it was started here: it writes this to its own memory
      else continue;
      c.step = 0, c.at = 0, c.told = 0;
    }
  }
  static bool slow(Kind k) { return k == SCD4X || k == SCD30; }

 private:
  Wires& w;
  int next = 0, turn = 0;
  uint32_t searchAt = 0;
  uint16_t told30 = 0;       // the air pressure an SCD30 was started with, 0 = it was not. Kept here, as a loose plug makes it come and go

  // Not here: 0x24, 0x55 and 0x6B are inside the T-Embed
  void search(uint32_t now) {
    static const uint8_t ADDR[] = {0x76, 0x77, 0x44, 0x45, 0x38, 0x62, 0x5C, 0x5D, 0x23, 0x40, 0x46, 0x47, 0x48, 0x61, 0x70, 0x10};
    constexpr int N = sizeof ADDR;
    const uint8_t a = ADDR[next];
    next = (next + 1) % N;
    if (!next) looked = true;
    Chip* spare = nullptr;
    for (auto& c : chip) {
      if (c.kind != NO_CHIP && c.addr == a) return;
      if (c.kind == NO_CHIP && !spare) spare = &c;
    }
    if (!spare || !(a == 0x70 ? w.cmd(a, {0x35, 0x17}) : w.write(a, nullptr, 0))) return;  // the SHTC3 at 0x70 sleeps: that wakes it
    Chip c;
    c.none();
    c.addr = a;
    c.at = now;
    c.kind = identify(a, c);
    if (c.kind != NO_CHIP) *spare = c;
  }
  Kind identify(uint8_t a, Chip& c) {
    uint8_t b[24], id = 0;
    switch (a) {
      case 0x76: case 0x77:
        if (w.reg(a, 0xD0, &id, 1) && (id == 0x60 || (id >= 0x56 && id <= 0x58))) {
          if (!w.sure(a, 0x88, b, 24)) return NO_CHIP;
          c.c280.read(b);
          memcpy(c.mark, b, 8);
          if (!c.c280.T1 || !c.c280.P1) return NO_CHIP;
          if (id != 0x60) return BMP280;
          uint8_t h1;
          if (!w.sure(a, 0xA1, &h1, 1) || !w.sure(a, 0xE1, b, 7)) return NO_CHIP;
          c.c280.readHumid(h1, b);
          return BME280;
        }
        if (id == 0x55) {
          if (!w.sure(a, 0xAA, b, 22)) return NO_CHIP;
          c.c180.read(b);
          memcpy(c.mark, b, 8);
          return c.c180.a4 && c.c180.a5 && c.c180.md ? BMP180 : NO_CHIP;
        }
        if (id == 0x61) {
          uint8_t e[14];
          if (!w.sure(a, 0x8A, b, 23) || !w.sure(a, 0xE1, e, 14)) return NO_CHIP;
          c.c680.read(b, e);
          memcpy(c.mark, b, 8);
          return c.c680.T1 && c.c680.P1 ? BME680 : NO_CHIP;
        }
        // Its number is at another place, where a BMP390 may have the same by chance. The calibration cannot be mistaken
        if (w.reg(a, 0x0D, &id, 1) && id == 0x10 && w.reg(a, 0x08, &id, 1) && (id & 0xC0) == 0xC0 && w.sure(a, 0x10, b, 18)) {
          c.c310.read(b);
          memcpy(c.mark, b, 8);
          if (c.c310.c00 > 10000 && c.c310.c10 < 0) return DPS310;
        }
        if (w.reg(a, 0x00, &id, 1) && (id == 0x50 || id == 0x60)) {
          if (!w.sure(a, 0x31, b, 21)) return NO_CHIP;
          c.c390.read(b);
          memcpy(c.mark, b, 8);
          return BMP390;
        }
        return NO_CHIP;
      case 0x46: case 0x47:
        if (w.reg(a, 0x01, &id, 1) && (id == 0x50 || id == 0x51)) return BMP58X;
        // fall through: an SHT4x can be here too
      case 0x44: case 0x45:
        if (w.cmd(a, {0x89})) {  // its number
          w.rest(2);
          if (w.read(a, b, 6) && words(b, 2)) return SHT4X;
        }
        if (w.cmd(a, {0xF3, 0x2D})) {  // its state
          w.rest(1);
          if (w.read(a, b, 3) && words(b, 1)) return SHT3X;
        }
        return NO_CHIP;
      case 0x38: return w.read(a, b, 1) ? AHT20 : NO_CHIP;
      case 0x62: return SCD4X;
      case 0x5C: case 0x5D:
        if (w.reg(a, 0x0F, &id, 1) && (id == 0xB1 || id == 0xB3)) return LPS22;
        return a == 0x5C ? BH1750 : NO_CHIP;
      case 0x23: return BH1750;
      case 0x40: return w.reg(a, 0xE7, &id, 1) && (id & 0x87) == 0x02 ? SHT2X : NO_CHIP;  // how it is set. Each reading has a check byte
      case 0x48: return w.sure(a, 0x0F, b, 2) && (be16(b) & 0xFFF) == 0x117 ? TMP117 : NO_CHIP;
      case 0x61:
        if (!w.cmd(a, {0xD1, 0x00})) return NO_CHIP;  // its version
        w.rest(4);
        return w.read(a, b, 3) && words(b, 1) ? SCD30 : NO_CHIP;
      case 0x70:
        w.rest(1);
        if (!w.cmd(a, {0xEF, 0xC8})) return NO_CHIP;  // its number
        w.rest(1);
        return w.read(a, b, 3) && words(b, 1) && (be16(b) & 0x83F) == 0x807 ? SHTC3 : NO_CHIP;
      case 0x10: {
        uint16_t v;
        if (w.askSure(a, 0x0C, &v) && (v & 255) == 0x26) return NO_CHIP;  // a VEML6075, for ultraviolet
        if (w.askSure(a, 0x07, &v) && (v & 255) == 0x81) return VEML7700;
        return w.cmd(a, {0x00, 0x01, 0x10}) && w.askSure(a, 0x00, &v) && v == 0x1001 ? VEML7700 : NO_CHIP;  // older ones have no number
      }
    }
    return NO_CHIP;
  }

  // Another board of the same kind in the same socket has another calibration. With the old one its numbers would look right and be wrong
  bool same(Chip& c, uint8_t reg) {
    uint8_t b[8];
    if (!w.sure(c.addr, reg, b, 8)) return false;
    if (!memcmp(b, c.mark, 8)) return true;
    c.misses = 100;  // forget it, the search finds the new one
    return false;
  }
  bool wait(Chip& c, uint32_t now, uint32_t ms) { c.step++; c.at = now + ms; return true; }
  bool again(Chip& c, uint32_t now) {  // not ready: a little later, but not for ever
    c.at = now + 10;
    return ++c.tries < 6;
  }
  bool done(Chip& c, uint32_t now, float t, float h, float p, float co2 = NAN, float lux = NAN, uint8_t step = 0) {
    const float x[CHANNELS] = {t, h, p, co2, lux, NAN, NAN};
    bool any = false;
    for (int i = 0; i < CHANNELS; i++) { c.v[i] = sane((Ch)i, x[i]) ? x[i] : NAN; any |= !isnan(c.v[i]); }
    if (!any) return false;
    c.goodAt = now ? now : 1;
    c.misses = c.tries = 0;
    c.step = step;
    c.at = now + every;
    return true;
  }

  // One step: ask for a measurement, or fetch it. False = that went wrong, so it starts from the beginning
  bool work(Chip& c, uint32_t now) {
    uint8_t b[18];
    const uint8_t a = c.addr;
    switch (c.kind) {
      case BME280: case BMP280:
        if (c.step == 0) return same(c, 0x88) && (c.kind == BMP280 || w.cmd(a, {0xF2, 1})) && w.cmd(a, {0xF5, 0}) && w.cmd(a, {0xF4, 2 << 5 | 5 << 2 | 1}) && wait(c, now, 50);
        {
          uint8_t s;
          if (!w.reg(a, 0xF3, &s, 1)) return false;
          if (s & 8) return again(c, now);
          if (!w.sure(a, 0xF7, b, c.kind == BME280 ? 8 : 6)) return false;
          const int32_t p = (int32_t)b[0] << 12 | b[1] << 4 | b[2] >> 4, t = (int32_t)b[3] << 12 | b[4] << 4 | b[5] >> 4;
          if (t == 0x80000) return false;  // it has not measured at all
          const double f = c.c280.fine(t);
          return done(c, now, f / 5120, c.kind == BME280 ? c.c280.humid(be16(b + 6), f) : NAN, p == 0x80000 ? NAN : c.c280.hPa(p, f));
        }
      case BMP390:
        if (c.step == 0) return same(c, 0x31) && w.cmd(a, {0x1C, 3}) && w.cmd(a, {0x1B, 0x13}) && wait(c, now, 30);
        {
          uint8_t s;
          if (!w.reg(a, 0x03, &s, 1)) return false;
          if ((s & 0x60) != 0x60) return again(c, now);
          if (!w.sure(a, 0x04, b, 6)) return false;
          const double t = c.c390.temp((uint32_t)b[5] << 16 | b[4] << 8 | b[3]);
          return done(c, now, t, NAN, c.c390.hPa((uint32_t)b[2] << 16 | b[1] << 8 | b[0], t));
        }
      case SHT4X:
        if (c.step == 0) return w.cmd(a, {0xFD}) && wait(c, now, 12);
        return w.read(a, b, 6) && words(b, 2) && done(c, now, shtTemp(be16(b)), sht4Humid(be16(b + 3)), NAN);
      case SHT3X:
        if (c.step == 0) return w.cmd(a, {0x24, 0x00}) && wait(c, now, 18);
        return w.read(a, b, 6) && words(b, 2) && done(c, now, shtTemp(be16(b)), sht3Humid(be16(b + 3)), NAN);
      case AHT20:
        if (c.step == 0) {
          if (!w.read(a, b, 1)) return false;
          if (!(b[0] & 8)) return w.cmd(a, {(uint8_t)(c.misses & 1 ? 0xE1 : 0xBE), 0x08, 0x00}) && wait(c, now, 15);  // the older AHT10 wants the other one
          c.step = 1;
        }
        if (c.step == 1) return w.cmd(a, {0xAC, 0x33, 0x00}) && wait(c, now, 85);
        if (!w.read(a, b, 7)) return false;
        if (b[0] & 0x80) return again(c, now);
        if (!(b[0] & 8)) return false;  // it did not take the command to start, the next try sends the other one
        if (crc8(b, 6) != b[6] && !(b[6] == 0xFF && w.read(a, b + 7, 7) && !memcmp(b, b + 7, 7))) return false;  // an AHT10 has no check byte: twice the same
        return done(c, now, ahtTemp(b), ahtHumid(b), NAN, NAN, NAN, 1);
      case SCD4X:
        if (c.step == 0) { c.told = 0; w.cmd(a, {0x3F, 0x86}); return wait(c, now, 520); }      // it may still be running from before: stop
        if (c.step == 1) return w.cmd(a, {0x21, 0xB1}) && wait(c, now, 5200);        // measure every 5 s
        if (c.step == 2 && ambient >= 700 && ambient <= 1200 && fabsf(ambient - c.told) > 2) {
          c.told = lroundf(ambient);
          const uint8_t p[2] = {(uint8_t)(c.told >> 8), (uint8_t)c.told};
          w.cmd(a, {0xE0, 0x00, p[0], p[1], crc8(p, 2)});
          c.at = now + 3;
          return true;
        }
        if (c.step == 2) return w.cmd(a, {0xE4, 0xB8}) && wait(c, now, 2);           // anything new?
        if (c.step == 3) {
          if (!w.read(a, b, 3) || !words(b, 1)) return false;
          if (!(be16(b) & 0x7FF)) {
            c.step = 2;
            c.at = now + 500;
            return ++c.tries < 40;
          }
          return w.cmd(a, {0xEC, 0x05}) && wait(c, now, 2);
        }
        if (!w.read(a, b, 9) || !words(b, 3)) return false;
        if (!be16(b)) { c.step = 2; c.at = now + 1000; return true; }                // warming up
        return done(c, now, shtTemp(be16(b + 3)), sht3Humid(be16(b + 6)), NAN, be16(b), NAN, 2);
      case BH1750:
        // Started again for each reading: after a loose contact it would be off and say 0 lux for ever
        if (c.step == 0) return w.cmd(a, {0x01}) && w.cmd(a, {0x20}) && wait(c, now, 185);
        if (!w.read(a, b, 2) || !w.read(a, b + 2, 2) || memcmp(b, b + 2, 2)) return false;  // no check byte: twice the same
        return done(c, now, NAN, NAN, NAN, NAN, be16(b) / 1.2f);
      case LPS22:
        if (c.step == 0) return w.cmd(a, {0x10, 0x00}) && w.cmd(a, {0x11, 0x11}) && wait(c, now, 100);  // one measurement
        {
          uint8_t s;
          if (!w.reg(a, 0x27, &s, 1)) return false;
          if ((s & 3) != 3) return again(c, now);
          if (!w.sure(a, 0x28, b, 5)) return false;
          const int32_t p = (int32_t)b[2] << 16 | b[1] << 8 | b[0];
          return p && done(c, now, (int16_t)le16(b + 3) / 100.0f, NAN, p / 4096.0f);
        }
      case BMP180:
        if (c.step == 0) return same(c, 0xAA) && w.cmd(a, {0xF4, 0x2E}) && wait(c, now, 10);
        if (c.step == 1) {
          if (!w.sure(a, 0xF6, b, 2)) return false;
          c.raw = be16(b);
          return w.cmd(a, {0xF4, 0x34 | 3 << 6}) && wait(c, now, 32);
        }
        {
          if (!w.sure(a, 0xF6, b, 3)) return false;
          const int32_t f = c.c180.fine(c.raw);
          return f && done(c, now, c.c180.temp(f), NAN, c.c180.hPa(((int32_t)b[0] << 16 | b[1] << 8 | b[2]) >> 5, f, 3));
        }
      case BME680:  // the gas sensor stays off: it would warm the thermometer beside it
        if (c.step == 0) return same(c, 0x8A) && w.cmd(a, {0x71, 0}) && w.cmd(a, {0x72, 1}) && w.cmd(a, {0x74, 2 << 5 | 5 << 2 | 1}) && wait(c, now, 60);
        {
          uint8_t s;
          if (!w.reg(a, 0x1D, &s, 1)) return false;
          if (!(s & 0x80)) return again(c, now);
          if (!w.sure(a, 0x1F, b, 8)) return false;
          const int32_t p = (int32_t)b[0] << 12 | b[1] << 4 | b[2] >> 4, t = (int32_t)b[3] << 12 | b[4] << 4 | b[5] >> 4;
          if (t == 0x80000) return false;
          const double f = c.c680.fine(t);
          return done(c, now, f / 5120, c.c680.humid(be16(b + 6), f), p == 0x80000 ? NAN : c.c680.hPa(p, f));
        }
      case BMP58X:
        if (c.step == 0) return w.cmd(a, {0x15, 1}) && w.cmd(a, {0x36, 0x40 | 4 << 3 | 1}) && w.cmd(a, {0x37, 0x80 | 0x1C << 2 | 2}) && wait(c, now, 45);
        {
          uint8_t s;
          if (!w.reg(a, 0x27, &s, 1)) return false;
          if (!(s & 1)) return again(c, now);
          if (!w.sure(a, 0x1D, b, 6)) return false;
          return done(c, now, Infineon310::low((int32_t)b[2] << 16 | b[1] << 8 | b[0], 24) / 65536.0f, NAN, ((int32_t)b[5] << 16 | b[4] << 8 | b[3]) / 6400.0f);
        }
      case DPS310:
        if (c.step == 0) {
          uint8_t s, from;
          if (!same(c, 0x10) || !w.reg(a, 0x32, &s, 1) || !w.sure(a, 0x28, &from, 1)) return false;
          static const uint8_t FIX[][2] = {{0x0E, 0xA5}, {0x0F, 0x96}, {0x62, 0x02}, {0x0E, 0}, {0x0F, 0}};  // some say 60 C at 20 C without this
          if (!(s & 2)) for (auto& x : FIX) if (!w.cmd(a, {x[0], x[1]})) return false;
          return w.cmd(a, {0x06, 4}) && w.cmd(a, {0x07, (uint8_t)((from & 0x80) | 4)}) && w.cmd(a, {0x09, 0x0C}) && w.cmd(a, {0x08, 2}) && wait(c, now, 35);
        }
        {
          uint8_t s;
          if (!w.reg(a, 0x08, &s, 1)) return false;
          if (!(s & (c.step == 1 ? 0x20 : 0x10))) return again(c, now);
          if (!w.sure(a, c.step == 1 ? 3 : 0, b, 3)) return false;
          if (c.step == 1) {
            c.raw = (uint32_t)b[0] << 16 | b[1] << 8 | b[2];
            return w.cmd(a, {0x08, 1}) && wait(c, now, 35);
          }
          const uint8_t r[3] = {(uint8_t)(c.raw >> 16), (uint8_t)(c.raw >> 8), (uint8_t)c.raw};
          const double t = Infineon310::part(r);
          return done(c, now, c.c310.temp(t), NAN, c.c310.hPa(Infineon310::part(b), t));
        }
      case SHTC3:
        if (c.step == 0) return w.cmd(a, {0x35, 0x17}) && wait(c, now, 2);
        if (c.step == 1) return w.cmd(a, {0x78, 0x66}) && wait(c, now, 16);
        if (!w.read(a, b, 6) || !words(b, 2)) return false;
        w.cmd(a, {0xB0, 0x98});  // sleep
        return done(c, now, shtTemp(be16(b)), sht3Humid(be16(b + 3)), NAN);
      case SHT2X:
        if (c.step == 0) return w.cmd(a, {0xF3}) && wait(c, now, 90);
        if (!w.read(a, b, 3) || crc8(b, 2, 0) != b[2]) return false;
        if (c.step == 1) {
          c.raw = be16(b) & 0xFFFC;
          return w.cmd(a, {0xF5}) && wait(c, now, 32);
        }
        return done(c, now, sht2Temp(c.raw), sht2Humid(be16(b) & 0xFFFC), NAN);
      case TMP117:  // measures by itself, once a second
        return w.sure(a, 0x00, b, 2) && done(c, now, (int16_t)be16(b) / 128.0f, NAN, NAN);
      case SCD30: {
        const uint16_t p = ambient >= 700 && ambient <= 1200 ? lroundf(ambient) : 0;
        if (c.step == 0) {
          // It writes this to its own memory, so not more often than needed
          if (!told30 || (p && abs(p - told30) > 10)) {
            const uint8_t q[2] = {(uint8_t)(p >> 8), (uint8_t)p};
            if (!w.cmd(a, {0x00, 0x10, q[0], q[1], crc8(q, 2)})) return false;
            told30 = p ? p : 1;
          }
          return wait(c, now, 100);
        }
        if (c.step == 1) return w.cmd(a, {0x02, 0x02}) && wait(c, now, 6);  // anything new?
        if (c.step == 2) {
          if (!w.read(a, b, 3) || !words(b, 1)) return false;
          if (!be16(b)) {
            c.step = 1;
            c.at = now + 500;
            if (++c.tries < 40) return true;
            told30 = 0;  // perhaps it lost its power: start it again
            return false;
          }
          return w.cmd(a, {0x03, 0x00}) && wait(c, now, 6);
        }
        if (!w.read(a, b, 18) || !words(b, 6)) return false;
        float x[3];
        for (int i = 0; i < 3; i++) {
          const uint32_t u = (uint32_t)be16(b + i * 6) << 16 | be16(b + i * 6 + 3);
          memcpy(&x[i], &u, 4);
        }
        return done(c, now, x[1], x[2], NAN, x[0]);
      }
      case VEML7700: {  // first as if the sun shone, then again for the dark
        const uint8_t dark = c.step > 1, lo = dark ? 0x80 : 0, hi = dark ? 0x08 : 0x10;
        uint16_t set, raw;
        if (c.step == 0) return w.cmd(a, {0x00, 1, hi}) && w.cmd(a, {0x00, 0, hi}) && wait(c, now, 135);
        if (!w.askSure(a, 0x00, &set) || set != (hi << 8 | lo) || !w.askSure(a, 0x04, &raw)) return false;
        if (!dark && raw <= 100) return w.cmd(a, {0x00, 1, 0x08}) && w.cmd(a, {0x00, 0x80, 0x08}) && wait(c, now, 500);
        w.cmd(a, {0x00, 1, 0x10});  // off
        return done(c, now, NAN, NAN, NAN, NAN, dark ? raw * 0.0084f : fminf(vemlBright(raw), 100000));
      }
      default: return false;
    }
  }
};
}  // namespace room
