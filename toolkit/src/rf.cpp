// The CC1101 driver: levels, sweeps, pulses, packets and sending. It writes the registers itself,
// because a sweep needs hops of half a millisecond, which radio libraries do not offer.
#include "rf.h"
#include <SPI.h>
#include <algorithm>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <soc/gpio_struct.h>
#include "core.h"

namespace {
using namespace rf;

// Registers and commands, from the datasheet (SWRS061I).
enum : uint8_t {
  IOCFG0 = 0x02, FIFOTHR = 0x03, SYNC1 = 0x04, PKTLEN = 0x06, FSCTRL1 = 0x0B, FREQ2 = 0x0D, MDMCFG4 = 0x10,
  DEVIATN = 0x15, MCSM1 = 0x17, MCSM0 = 0x18, FOCCFG = 0x19, AGCCTRL2 = 0x1B, FREND1 = 0x21, FSCAL3 = 0x23, TEST2 = 0x2C, TEST0 = 0x2E,
  VERSION = 0x31, RSSI = 0x34, MARCSTATE = 0x35, RXBYTES = 0x3B, PATABLE = 0x3E, FIFO = 0x3F,
  SRES = 0x30, SCAL = 0x33, SRX = 0x34, STX = 0x35, SIDLE = 0x36, SPWD = 0x39, SFRX = 0x3A,
  IS_IDLE = 1, IS_RX = 0x0D, IS_TX = 0x13,
};
constexpr uint8_t BURST = 0x40, READ = 0x80;

enum State : uint8_t { OFF, IDLE, LISTEN, SWEEP, PACKETS } state = OFF;
Tuning now;
float quiet = -100;      // the noise level at the tuned frequency
uint8_t packetLen = 0;

// One place in a sweep, with its calibration result so that going there again needs none.
struct Hop { uint8_t freq[3], cal[3], test0; int8_t path; uint32_t clock; };
std::vector<Hop> hops;
int hopAt = 0, recalAt = 0;
uint32_t passes = 0;
int settleUs = 230;

// ================================================================ registers
// The bus itself is a small transmitter: at 5 MHz it covers 315, 345 and 390 MHz with noise. So the clock is chosen for each
// frequency, as the divider of 80 MHz that keeps its harmonics furthest away.
uint32_t clockHz = 5000000;
uint32_t clockFor(float mhz) {
  int best = 16;
  float far = -1;
  for (int n = 14; n <= 22; n++) {
    float step = 80.0f / n, off = fabsf(mhz - step * roundf(mhz / step));
    if (off > far) far = off, best = n;
  }
  return 80000000 / best + 1;
}
// data is sent and replaced by the answer. Returns the chip's status byte.
uint8_t talk(uint8_t head, uint8_t* data = nullptr, int n = 0) {
  SPIClass& s = bus::spi();
  s.beginTransaction(SPISettings(clockHz, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_CC_CS, LOW);
  for (int i = 0; i < 300 && digitalRead(PIN_SPI_MISO); i++) delayMicroseconds(1);  // it answers low once awake
  uint8_t status = s.transfer(head);
  for (int i = 0; i < n; i++) data[i] = s.transfer(data[i]);
  digitalWrite(PIN_CC_CS, HIGH);
  s.endTransaction();
  return status;
}
void set(uint8_t r, uint8_t v) { talk(r, &v, 1); }
void set(uint8_t r, std::initializer_list<uint8_t> v) {
  uint8_t b[12];
  int n = 0;
  for (uint8_t x : v) b[n++] = x;
  talk(r | BURST, b, n);
}
uint8_t get(uint8_t r) {
  uint8_t v = 0;
  talk(r | READ | (r >= VERSION - 1 && r < PATABLE ? BURST : 0), &v, 1);
  return v;
}
bool waitFor(uint8_t want, uint32_t us) {
  uint32_t t = micros();
  do {
    if ((get(MARCSTATE) & 31) == want) return true;
  } while (micros() - t < us);
  return false;
}
float look() { return (int8_t)get(RSSI) / 2.0f - 74; }

// ================================================================ tuning
// The switch picks one of three filters in front of the antenna.
int pathFor(float mhz) { return mhz < 370 ? 0 : mhz < 600 ? 1 : 2; }
void antenna(int path) {  // -1 = none
  digitalWrite(PIN_CC_SW1, path == 0 || path == 1);
  digitalWrite(PIN_CC_SW0, path == 1 || path == 2);
}

// Goes to a frequency and calibrates there. Leaves the chip idle. false = the oscillator did not lock.
bool tune(float mhz, Hop& h) {
  uint32_t f = lroundf(mhz * 65536 / 26);
  h.freq[0] = f >> 16; h.freq[1] = f >> 8; h.freq[2] = f;
  h.path = pathFor(mhz);
  clockHz = h.clock = clockFor(mhz);
  h.test0 = mhz < 322.88f || (mhz > 370 && mhz < 430.5f) || (mhz > 600 && mhz < 861) ? 0x0B : 0x09;
  talk(SIDLE);
  waitFor(IS_IDLE, 1000);
  antenna(h.path);
  set(FREQ2, {h.freq[0], h.freq[1], h.freq[2]});
  set(TEST0, h.test0);
  set(FSCAL3, {0xE9, 0x2A, 0x00, 0x1F});
  talk(SCAL);
  delayMicroseconds(100);
  bool done = waitFor(IS_IDLE, 3000);
  memset(h.cal, 0, 3);
  talk(FSCAL3 | BURST | READ, h.cal, 3);
  return done && h.cal[2] != 0x3F;
}

// The registers of a filter width: its code, and the chip's advice for narrow and wide ones.
float width(float khz) {
  int best = 0;
  float off = 1e9, got = 0;
  for (int k = 0; k < 16; k++) {
    float bw = 26000.0f / (8 * (4 + k % 4) * (1 << k / 4));
    if (fabsf(bw - khz) < off) { off = fabsf(bw - khz); best = k; got = bw; }
  }
  set(MDMCFG4, (get(MDMCFG4) & 0x0F) | best << 4);
  bool wide = got > 326;
  set(FIFOTHR, wide ? 0x07 : 0x47);
  set(TEST2, {(uint8_t)(wide ? 0x88 : 0x81), (uint8_t)(wide ? 0x31 : 0x35)});
  set(FREND1, got > 101 ? 0xB6 : 0x56);
  return got;
}
void speed(float kbaud) {
  float r = constrain(kbaud, 1.0f, 250.0f) * 1000 / 26e6f * (1 << 20);
  int e = constrain((int)floorf(log2f(r)), 0, 15), m = lroundf((r / (1 << e) - 1) * 256);
  if (m > 255) { m = 0; e++; }
  set(MDMCFG4, (get(MDMCFG4) & 0xF0) | e);
  set(MDMCFG4 + 1, m);
}
void deviation(float khz) {
  int best = 0;
  float off = 1e9;
  for (int k = 0; k < 64; k++) {
    float d = 26000.0f / 131072 * (8 + k % 8) * (1 << k / 8);
    if (fabsf(d - khz) < off) { off = fabsf(d - khz); best = k; }
  }
  set(DEVIATN, best / 8 << 4 | best % 8);
}

// What every use has in common: pulses straight to the GDO0 pin, no packet handling, calibration only when asked.
void basics() {
  talk(SIDLE);
  waitFor(IS_IDLE, 1000);
  set(IOCFG0, 0x2F);              // pin low until someone wants the pulses
  set(PKTLEN, {0xFF, 0x04, 0x32});
  set(FSCTRL1, {0x06, 0x00});
  set(MDMCFG4 + 3, {0x02, 0xF8});
  set(0x16, {0x07, 0x3C, 0x08});  // stay in receive after a packet
}
void receiver(const Tuning& t) {
  basics();
  width(t.bwKhz);
  speed(t.kbaud);
  deviation(t.devKhz);
  bool ook = t.mod == OOK;
  set(MDMCFG4 + 2, ook ? 0x30 : 0x00);
  set(FOCCFG, 0x16);
  // For OOK all the gain and a low target: measured on this board, it hears 15 dB deeper than the usual C7 and settles at once.
  // The price is noise pulses in the silences. The recorder leaves those out.
  set(AGCCTRL2, {(uint8_t)(ook ? 0x03 : 0x07), 0x00, 0x91});
}
bool toReceive() {
  talk(SRX);
  return waitFor(IS_RX, 1000);
}

// ================================================================ pulses
// The interrupt notes every edge: time in microseconds, with the new level in the lowest bit.
constexpr uint32_t RING = 16384;
uint32_t* ring = nullptr;
volatile uint32_t head = 0;
uint32_t tail = 0;
void IRAM_ATTR onEdge() {
  uint32_t t = (uint32_t)esp_timer_get_time();
  ring[head & (RING - 1)] = (t & ~1u) | (GPIO.in >> PIN_CC_GDO0 & 1);
  head = head + 1;
}

struct Recorder {
  bool on = false, level = false;
  uint32_t start = 0, edge = 0, loudAt = 0, quietAt = 0, firstLoud = 0;
  bool silent = false;           // quiet since quietAt
  int looks = 0, steady = 0;
  float top = -120, low = 0;
  std::vector<int32_t> us;
} rec;

int32_t spike() { return now.mod == OOK ? constrain(600 / now.kbaud, 20.0f, 60.0f) : constrain(250 / now.kbaud, 8.0f, 25.0f); }

// Adds a stretch of on or off. Shorter than a real pulse can be = noise, and belongs to what was before.
void put(bool level, int32_t us) {
  if (us <= 0) return;
  auto& v = rec.us;
  if (v.empty()) { if (level && us >= spike()) v.push_back(us); return; }
  if (us < spike()) level = v.back() > 0;
  if ((v.back() > 0) == level) v.back() += level ? us : -us;
  else v.push_back(level ? us : -us);
}
// Takes the edges up to a time. mute = they are noise in a silence.
void drain(uint32_t until, bool mute) {
  if (head - tail > RING) tail = head - RING;
  while (tail != head) {
    uint32_t e = ring[tail & (RING - 1)];
    if ((int32_t)((e & ~1u) - until) > 0) break;
    tail++;
    if (mute || (e & 1) == rec.level) continue;
    put(rec.level, (e & ~1u) - rec.edge);
    rec.edge = e & ~1u;
    rec.level = e & 1;
  }
}

void learnQuiet() {
  float v[24];
  delayMicroseconds(400);
  for (float& x : v) { x = look(); delayMicroseconds(40); }
  std::sort(v, v + 24);
  quiet = constrain(v[8], -115.0f, -84.0f);  // louder than that is no noise: someone is sending already
  rec.on = false;
  rec.steady = 0;
  tail = head;
  rec.quietAt = micros();
}

bool finish(Burst& out, uint32_t t) {
  rec.on = false;
  put(rec.level, (rec.level ? rec.loudAt : t) - rec.edge);
  // What came after the last loud moment is noise.
  int32_t extra = t - rec.loudAt - 1000;
  auto& v = rec.us;
  while (!v.empty() && (v.back() < 0 || extra > 0)) { extra -= abs(v.back()); v.pop_back(); }
  // And so are thin pulses before the first real one.
  if (v.size() > 8) {
    std::vector<int32_t> marks;
    for (size_t i = 0; i < v.size(); i += 2) marks.push_back(v[i]);
    std::nth_element(marks.begin(), marks.begin() + marks.size() / 2, marks.end());
    int32_t thin = marks[marks.size() / 2] / 3;
    size_t cut = 0;
    while (cut + 2 < v.size() && v[cut] < thin) cut += 2;
    v.erase(v.begin(), v.begin() + cut);
  }
  bool full = t - rec.start > 1400000;
  rec.steady = full && rec.low > quiet + 6 ? rec.steady + 1 : 0;
  if (rec.steady >= 4) { quiet = rec.low; rec.steady = 0; }  // a carrier that never stops is the new quiet
  if (v.empty() || rec.looks < 4 || rec.loudAt - rec.firstLoud < 1500) return false;
  out.us.swap(v);
  out.mhz = now.mhz;
  out.dbm = rec.top;
  out.at = millis() - (t - rec.start) / 1000;
  out.mod = now.mod;
  return true;
}
}  // namespace

namespace rf {
// ================================================================ on and off
bool begin() {
  if (state != OFF) return true;
  for (int p : {PIN_CC_CS, PIN_CC_SW1, PIN_CC_SW0}) pinMode(p, OUTPUT);
  pinMode(PIN_CC_GDO0, INPUT);
  bus::deselect();
  antenna(-1);
  digitalWrite(PIN_CC_CS, LOW);
  delayMicroseconds(10);
  digitalWrite(PIN_CC_CS, HIGH);
  delayMicroseconds(50);
  talk(SRES);
  delay(1);
  uint8_t v = get(VERSION);
  if (v == 0 || v == 0xFF) return false;
  state = IDLE;
  basics();
  return true;
}
void end() {
  if (state == OFF) return;
  capture(false);
  talk(SIDLE);
  waitFor(IS_IDLE, 1000);
  set(IOCFG0, 0x2F);
  talk(SPWD);
  antenna(-1);
  std::vector<Hop>().swap(hops);
  state = OFF;
}
bool ready() { return state != OFF; }
bool canReceive(float f) { return (f >= 299 && f <= 348.1f) || (f >= 349.5f && f <= 351) || (f >= 387 && f <= 464) || (f >= 779 && f <= 928); }
bool canSend(float f) { return (f >= 300 && f <= 348) || (f >= 387 && f <= 464) || (f >= 779 && f <= 928); }
const Tuning& tuned() { return now; }
uint8_t reg(uint8_t address) { return state == OFF ? 0 : get(address); }

// ================================================================ one frequency
bool listen(const Tuning& t) {
  if (state == OFF || !canReceive(t.mhz)) return false;
  now = t;
  receiver(t);
  Hop h;
  bool locked = tune(t.mhz, h);
  set(IOCFG0, 0x0D);
  if (!locked || !toReceive()) { idle(); return false; }
  state = LISTEN;
  learnQuiet();
  return true;
}
void idle() {
  if (state == OFF) return;
  talk(SIDLE);
  waitFor(IS_IDLE, 1000);
  set(IOCFG0, 0x2F);
  antenna(-1);
  rec.on = false;
  state = IDLE;
}
float rssi() { return state == LISTEN || state == PACKETS ? look() : -120; }

// ================================================================ many frequencies
bool sweepBegin(const float* mhz, int n, float bwKhz) {
  if (state == OFF || n < 1 || n > SWEEP_MAX) return false;
  basics();
  float bw = width(bwKhz);
  speed(bw > 300 ? 100 : bw / 3);
  set(MDMCFG4 + 2, 0x00);
  set(AGCCTRL2, {0x07, 0x00, 0x80});  // the quickest gain control there is
  settleUs = 130 + 26000 / bw;
  hops.assign(n, Hop{});
  for (int i = 0; i < n; i++)
    if (!canReceive(mhz[i]) || !tune(mhz[i], hops[i])) hops[i].path = -1;
  hopAt = recalAt = 0;
  state = SWEEP;
  return true;
}
void sweepPart(float* dbm, int first, int count) {
  if (state != SWEEP) return;
  int path = -2;
  uint8_t test0 = 0;
  for (int i = max(0, first); i < min(first + count, (int)hops.size()); i++) {
    Hop& h = hops[i];
    if (h.path < 0) { dbm[i] = -120; continue; }
    clockHz = h.clock;
    talk(SIDLE);
    if (h.path != path) antenna(h.path);
    if (path == -2 || h.test0 != test0) set(TEST0, h.test0);
    path = h.path;
    test0 = h.test0;
    set(FREQ2, {h.freq[0], h.freq[1], h.freq[2]});
    set(FSCAL3, {h.cal[0], h.cal[1], h.cal[2]});
    talk(SRX);
    delayMicroseconds(settleUs);
    float top = look();
    for (int k = 0; k < 2; k++) { delayMicroseconds(45); top = max(top, look()); }
    dbm[i] = top;
  }
}
bool sweepSome(float* dbm, int count) {
  if (state != SWEEP || hops.empty()) return false;
  if (hopAt == 0 && ++passes % 8 == 0) {  // the oscillator drifts as the board warms up: one place at a time is calibrated again
    recalAt = (recalAt + 1) % hops.size();
    Hop& h = hops[recalAt];
    if (h.path >= 0) tune((h.freq[0] << 16 | h.freq[1] << 8 | h.freq[2]) * 26.0f / 65536, h);
  }
  sweepPart(dbm, hopAt, count);
  hopAt += count;
  if (hopAt < (int)hops.size()) return false;
  hopAt = 0;
  return true;
}
void sweep(float* dbm) {
  hopAt = 0;
  sweepSome(dbm, SWEEP_MAX);
}

// ================================================================ pulses
bool capture(bool on) {
  if (on == (ring != nullptr)) return true;
  if (on) {
    ring = (uint32_t*)heap_caps_malloc(RING * 4, MALLOC_CAP_SPIRAM);
    if (!ring) return false;
    head = tail = 0;
    rec.on = false;
    attachInterrupt(PIN_CC_GDO0, onEdge, CHANGE);
  } else {
    detachInterrupt(PIN_CC_GDO0);
    free(ring);
    ring = nullptr;
    rec.on = false;
    std::vector<int32_t>().swap(rec.us);
  }
  return true;
}

bool burst(Burst& out) {
  if (state != LISTEN || !ring) return false;
  float v = look();
  uint32_t t = micros();
  if (!rec.on) {
    if (v < quiet + 10 || look() < quiet + 10) {
      // Follow the noise, slowly. Edges are kept for as long as a signal could have gone unnoticed.
      float dt = min<uint32_t>(t - rec.quietAt, 10000) / 1000.0f;
      if (v < quiet + 10) quiet += constrain(v - 1 - quiet, -6.0f, 3.0f) * dt * 0.002f;
      rec.quietAt = t;
      while (tail != head && (int32_t)(t - 12000 - (ring[tail & (RING - 1)] & ~1u)) > 0) {
        rec.level = ring[tail & (RING - 1)] & 1;
        tail++;
      }
      return false;
    }
    if (head - tail > RING) tail = head - RING;
    rec.on = true;
    rec.silent = false;
    rec.firstLoud = rec.loudAt = t;
    rec.start = rec.edge = tail != head ? ring[tail & (RING - 1)] & ~1u : t;
    if (t - rec.start > 100000) rec.start = rec.edge = t;
    if (tail != head) rec.level = !(ring[tail & (RING - 1)] & 1);
    rec.looks = 0;
    rec.top = rec.low = v;
    rec.us.clear();
    if (rec.us.capacity() < 2048) rec.us.reserve(2048);
  }
  // While something is on the air, stay with it for a moment: many looks tell pulses from noise in the gaps.
  for (uint32_t from = t;;) {
    rec.top = max(rec.top, v);
    if (v > quiet + 6) {
      rec.loudAt = t;
      rec.looks++;
      rec.silent = false;
      drain(t, false);
    } else if (!rec.silent) {
      rec.silent = true;
      rec.quietAt = t;
    } else if (t - rec.quietAt > 1500) {
      // A real silence. The receiver turns up its gain and hears pulses that are not there.
      drain(rec.quietAt, false);
      if (rec.level) { put(true, rec.quietAt - rec.edge); rec.edge = rec.quietAt; rec.level = false; }
      drain(t - 400, true);
    }
    rec.low = min(rec.low, v);
    if (t - rec.loudAt > 60000 || t - rec.start > 1500000 || rec.us.size() > 12000) return finish(out, t);
    if (t - from > 4000) return false;
    delayMicroseconds(60);
    v = look();
    t = micros();
  }
}
bool hearing() { return rec.on; }
float floorDbm() { return quiet; }

// ================================================================ packets
bool packets(const Tuning& t, uint16_t sync, uint8_t len) {
  if (state == OFF || !canReceive(t.mhz) || !len || len > 60) return false;
  now = t;
  receiver(t);
  Hop h;
  bool locked = tune(t.mhz, h);
  set(SYNC1, {(uint8_t)(sync >> 8), (uint8_t)sync, len, 0x04, 0x00});  // fixed length, strength added at the end
  set(MDMCFG4 + 2, t.mod == OOK ? 0x32 : 0x02);                        // all 16 bits of the sync word must match
  talk(SFRX);
  if (!locked || !toReceive()) { idle(); return false; }
  packetLen = len;
  state = PACKETS;
  learnQuiet();
  return true;
}
bool packet(uint8_t* buf, float& dbm) {
  if (state != PACKETS) return false;
  uint8_t n = get(RXBYTES);
  if (n != get(RXBYTES)) return false;  // it can be misread while it changes
  if (n & 0x80) {                       // overflow: start again
    talk(SIDLE);
    talk(SFRX);
    toReceive();
    return false;
  }
  if (n < packetLen + 2) return false;
  uint8_t b[64] = {};
  talk(FIFO | BURST | READ, b, packetLen + 2);
  memcpy(buf, b, packetLen);
  dbm = (int8_t)b[packetLen] / 2.0f - 74;
  return true;
}

// ================================================================ sending
// The pulses, on the pin that the chip reads while it sends. Deadlines, not delays, so that errors do not add up.
static void IRAM_ATTR play(const int32_t* us, size_t n) {
  int64_t due = esp_timer_get_time();
  for (size_t i = 0; i < n; i++) {
    if (us[i] > 0) GPIO.out_w1ts = 1u << PIN_CC_GDO0;
    else GPIO.out_w1tc = 1u << PIN_CC_GDO0;
    due += abs(us[i]);
    while (esp_timer_get_time() < due) {}
  }
  GPIO.out_w1tc = 1u << PIN_CC_GDO0;
}
static uint8_t playedIn = 0;     // what the chip was doing during the last pulses
static uint32_t length(const int32_t* us, size_t n, int times, uint32_t gapUs) {
  uint64_t sum = 0;
  for (size_t i = 0; i < n; i++) sum += abs(us[i]);
  sum = sum * times + (uint64_t)gapUs * (times - 1);
  return min<uint64_t>(sum, UINT32_MAX);
}
// on = false: everything the same, but the transmitter stays off and its power table is zero.
static bool sendOrCheck(const Tuning& t, const int32_t* us, size_t n, int times, uint32_t gapUs, bool on) {
  if (state == OFF || t.mod != OOK || !canSend(t.mhz) || !n || times < 1 || us[0] <= 0 || length(us, n, times, gapUs) > 1500000) return false;
  idle();
  basics();
  speed(max(t.kbaud, 10.0f));  // the pin is read 8 times per bit
  set(MDMCFG4 + 2, 0x30);
  set(FREND1 + 1, 0x11);
  Hop h;
  if (!tune(t.mhz, h)) { idle(); return false; }
  uint8_t power = t.mhz < 370 ? 0x51 : t.mhz < 600 ? 0x60 : t.mhz < 900 ? 0x50 : 0x8E;  // about 1 mW, like a real remote
  set(PATABLE, {0x00, (uint8_t)(on ? power : 0x00)});
  set(IOCFG0, 0x2E);           // the chip lets go of the pin
  bool caught = ring != nullptr;
  if (on && caught) detachInterrupt(PIN_CC_GDO0);
  digitalWrite(PIN_CC_GDO0, LOW);
  pinMode(PIN_CC_GDO0, OUTPUT);
  UBaseType_t was = uxTaskPriorityGet(nullptr);
  vTaskPrioritySet(nullptr, 20);  // nothing else on this core may stretch a pulse
  bool ok = true;
  for (int k = 0; k < times && ok; k++) {
    if (k) { int64_t due = esp_timer_get_time() + gapUs; while (esp_timer_get_time() < due) {} }
    if (on && k == 0) { talk(STX); ok = waitFor(IS_TX, 1000); }
    if (ok) play(us, n);
    playedIn = get(MARCSTATE) & 31;
  }
  vTaskPrioritySet(nullptr, was);
  talk(SIDLE);
  waitFor(IS_IDLE, 1000);
  pinMode(PIN_CC_GDO0, INPUT);
  if (on) set(PATABLE, {0x00, 0x00});
  if (on && caught) { tail = head; attachInterrupt(PIN_CC_GDO0, onEdge, CHANGE); }
  if (on) idle();
  return ok;
}
bool send(const Tuning& t, const int32_t* us, size_t n, int times, uint32_t gapUs) { return sendOrCheck(t, us, n, times, gapUs, true); }

bool sendCheck(const Tuning& t, const int32_t* us, size_t n, int times, uint32_t gapUs, SendCheck& out) {
  bool had = ring != nullptr;
  if (!capture(true)) return false;
  tail = head;
  out = SendCheck();
  bool ok = sendOrCheck(t, us, n, times, gapUs, false);
  out.state = playedIn;
  uint8_t pa[2] = {};
  talk(PATABLE | BURST | READ, pa, 2);
  out.power = pa[1];
  out.mhz = (get(FREQ2) << 16 | get(FREQ2 + 1) << 8 | get(FREQ2 + 2)) * 26.0 / 65536;
  out.modem = get(MDMCFG4 + 2);
  out.path = digitalRead(PIN_CC_SW1) << 1 | digitalRead(PIN_CC_SW0);
  // Compare the edges on the pin with what was asked for.
  std::vector<int32_t> want;
  bool level = false;
  auto add = [&](bool on, int32_t len) { if (!want.empty() && on == level) want.back() += len; else want.push_back(len); level = on; };
  for (int k = 0; k < times; k++) {
    if (k) add(false, gapUs);
    for (size_t i = 0; i < n; i++) add(us[i] > 0, abs(us[i]));
  }
  if (!level) want.pop_back();
  out.wanted = want.size() + 1;
  out.edges = head - tail;
  for (int i = 0; i + 1 < min(out.edges, out.wanted); i++) {
    int32_t len = (ring[(tail + i + 1) & (RING - 1)] & ~1u) - (ring[(tail + i) & (RING - 1)] & ~1u);
    out.totalUs += len;
    out.worstUs = max<int32_t>(out.worstUs, abs(len - want[i]));
  }
  tail = head;
  if (!had) capture(false);
  idle();
  return ok;
}
}  // namespace rf
