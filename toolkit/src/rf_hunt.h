#pragma once
// Finds whatever is sending. It sweeps the usual places, narrows down where the signal is and what kind it is, and records it.
// From the first sign of a button to the recording takes about 0.1 s, and a second press at the same place is recorded at once.
#include <algorithm>
#include <vector>
#include "core.h"
#include "rf.h"

namespace hunt {
// The centres of the sweep. The filter is 325 kHz wide, so the car key places overlap. The first N are looked at in each pass,
// and STEP of the others, which fill the gaps from 300 to 320 MHz and between the car key places: all of them once in 0.12 s.
constexpr float AT[] = {300.0f, 303.0f, 303.9f, 304.3f, 307.5f, 310.0f, 312.1f, 313.66f, 313.97f, 314.28f, 315.0f, 318.0f, 319.5f, 345.0f, 348.0f, 350.2f,
                        390.0f, 418.0f, 433.65f, 433.92f, 434.2f, 868.35f, 902.5f, 903.4f, 908.4f, 915.0f, 916.2f, 918.0f, 925.0f,
                        300.6f, 301.2f, 301.8f, 302.4f, 303.45f, 304.8f, 305.4f, 306.0f, 306.6f, 307.1f, 307.9f, 308.4f, 308.9f, 309.4f, 310.5f, 311.0f,
                        311.5f, 312.6f, 313.1f, 313.35f, 315.4f, 315.9f, 316.5f, 317.1f, 317.6f, 318.5f, 319.0f, 320.0f, 433.35f, 434.6f,
                        314.64f, 330.0f, 902.17f, 902.8f, 903.1f};
constexpr int ALL = sizeof AT / sizeof *AT, N = 29, STEP = 5;

// One press of a button, or one message of a sensor
struct Press {
  float mhz = 0, dbm = -120;
  rf::Mod mod = rf::OOK;
  bool modSure = false;
  std::vector<int32_t> us;  // empty = it was too short to record
  uint32_t at = 0, ms = 0;
  bool more = false;        // the button is still held: this is the same press going on
};

class Hunter {
 public:
  enum Stage : uint8_t { OFF, SWEEP, SURE, PLACE, KIND, RECORD } stage = OFF;
  float level[ALL], floor[ALL];
  float mhz = 0, dbm = -120;  // what is being looked at right now
  uint32_t passes = 0, chases = 0, sweepUs = 0;

  bool begin() {
    if (!rf::begin() || !rf::capture(true)) return false;
    for (int i = 0; i < ALL; i++) level[i] = -120, looks[i] = 0;
    passes = chases = 0;
    staying = false;
    focus = 0;
    startSweep();
    return true;
  }
  void end() { stage = OFF; rf::idle(); }
  // From now on it only listens here: nothing of the next press is lost.
  bool stay(float f, rf::Mod mod) {
    if (!rf::begin() || !rf::capture(true)) return false;
    staying = true;
    mhz = f;
    kind = mod;
    record();
    return true;
  }
  // Every moment counts now: draw later
  bool still() const { return stage == RECORD && staying ? rf::hearing() : stage > SWEEP; }
  bool hearing() const { return stage >= KIND && (!staying || rf::hearing()); }

  // Call it every pass, it takes up to 15 ms. true = a press was caught
  bool loop(Press& out) {
    switch (stage) {
      case SWEEP: pass(); break;
      case SURE: more(); break;
      case PLACE: place(); if (brief) { brief = known = false; return ended(true, &out, false); } break;
      case KIND: return what(out);
      case RECORD: return listen(out);
      default: break;
    }
    return false;
  }

 private:
  static constexpr int PLACES = 9;
  uint8_t looks[ALL];  // how often it was looked at, up to 8: only then the noise there is known
  int rest = 0;        // which part of the others comes next
  float best[ALL], where[PLACES], found[PLACES];
  bool staying = false, got = false, known = false, wide = false;
  rf::Mod kind = rf::OOK;
  float focus = 0, focusDbm = -120;  // where the last press was
  uint32_t focusUntil = 0, since = 0, stageAt = 0, recordAt = 0, lastEnd = 0, lastChase = 0;
  int top = -1, count = 0, hits = 0, moves = 0, sightings = 0, again = 0, loud = 0, drops = 0;
  bool wasLoud = false, brief = false;

  void startSweep() {
    rf::sweepBegin(AT, ALL, 325);
    stage = SWEEP;
  }
  // The chip's own crystal is heard at 312 and 390 MHz (12 and 15 times 26), so more is asked for there.
  static float need(int i) { return AT[i] == 390 ? 13 : fabsf(AT[i] - 312) < 0.7f ? 11 : 9; }
  bool rises(int i) const { return looks[i] > 7 && level[i] > floor[i] + need(i); }

  // A switch or a motor is heard everywhere at once. A remote is not.
  bool crackle() const {
    int n = 0;
    for (int i = 0; i < ALL; i++) n += rises(i) && fabsf(AT[i] - AT[top]) > 3 && level[i] > best[top] - 12;
    return n > 2;
  }
  void sweepOnce(int also = -1) {
    uint32_t t = micros();
    if (also >= N) rest = (also - N) / STEP * STEP;
    int part = N + rest;
    for (int i = N; i < ALL; i++) level[i] = -120;
    rf::sweepPart(level, 0, N);
    rf::sweepPart(level, part, STEP);
    rest = part + STEP < ALL ? rest + STEP : 0;
    sweepUs = micros() - t;
    passes++;
  }
  void pass() {
    sweepOnce();
    top = -1;
    for (int i = 0; i < ALL; i++) {
      float v = level[i], cap = AT[i] > 500 ? -96 : AT[i] == 390 ? -78 : -84;
      if (v < -119) continue;
      if (looks[i] < 8) { floor[i] = looks[i]++ ? min(floor[i] + (v - floor[i]) * 0.3f, cap) : min(v, cap); continue; }
      if (v < floor[i] + 6) floor[i] += (v - floor[i]) * (i < N ? 0.02f : 0.1f);
      if (rises(i) && (top < 0 || v > level[top])) top = i;
    }
    if (top < 0) return;
    best[top] = level[top];
    if (crackle()) return;
    since = millis();
    chases++;
    memcpy(best, level, sizeof best);
    if (focus && (int32_t)(focusUntil - since) > 0 && fabsf(AT[top] - focus) < 0.35f) {  // the same button again
      mhz = focus;
      dbm = max(level[top], focusDbm);
      if (known) record();
      else startKind();
      return;
    }
    // A clear signal needs less proof, and time is short.
    count = level[top] > floor[top] + 25 ? 1 : 2;
    sightings = 1;
    stage = SURE;
  }
  // Remotes switch the carrier on and off, so one pass may have met the wrong moment. Two more show where it is loudest.
  void more() {
    sweepOnce(top);
    if (crackle()) { startSweep(); return; }
    bool seen = false;
    for (int i = 0; i < ALL; i++) { best[i] = max(best[i], level[i]); seen |= rises(i) && fabsf(AT[i] - AT[top]) < 1; }
    sightings += seen;
    if (--count > 0) return;
    for (int i = 0; i < ALL; i++) if (looks[i] > 7 && best[i] > floor[i] + need(i) && best[i] > best[top]) top = i;
    level[top] = best[top];
    moves = 0;
    startPlace(AT[top], false);
  }
  // Narrow = to the exact place. Wide = the signal is further away from the usual places: a strong one is heard next to it, too.
  void startPlace(float centre, bool far) {
    wide = far;
    for (int i = 0; i < PLACES; i++) {
      where[i] = centre + (i - PLACES / 2) * (wide ? 0.3f : 0.075f);
      if (!rf::canReceive(where[i])) where[i] = centre;
      found[i] = -120;
    }
    rf::sweepBegin(where, PLACES, wide ? 325 : 135);
    count = hits = 0;
    stage = PLACE;
  }
  void place() {
    float v[PLACES];
    for (int k = 0; k < 2; k++, count++) {
      rf::sweep(v);
      float loudest = -120;
      for (int i = 0; i < PLACES; i++) found[i] = max(found[i], v[i]), loudest = max(loudest, v[i]);
      hits += loudest > floor[top] + need(top) - 2;
    }
    int p = 0;
    for (int i = 1; i < PLACES; i++) if (found[i] > found[p]) p = i;
    if (count < (found[p] > floor[top] + 25 ? 4 : 6)) return;
    if (hits < 2) { gone(); return; }
    if (wide) { startPlace(where[p], false); return; }
    if ((p == 0 || p == PLACES - 1) && moves++ == 0) { startPlace(where[p], true); return; }
    float sum = 0, at = 0;
    for (int i = 0; i < PLACES; i++) {
      if (found[i] < found[p] - 9) continue;
      float w = powf(10, (found[i] - found[p]) / 10);
      sum += w;
      at += w * where[i];
    }
    mhz = at / sum;
    dbm = found[p];
    level[top] = max(level[top], dbm);
    startKind();
  }
  // On and off = drops in the strength. A steady strength = the frequency is what changes.
  void startKind() {
    rf::Tuning t;
    t.mhz = mhz;
    t.mod = rf::FSK;
    rf::listen(t);
    loud = drops = 0;
    wasLoud = false;
    stageAt = millis();
    stage = KIND;
  }
  // It stopped before its exact place was found. Seen clearly in two passes it was a very short press, else a crackle.
  void gone() {
    mhz = AT[top];
    dbm = best[top];
    brief = sightings > 1 && dbm > floor[top] + 14;
    if (!brief) ended(false);
  }
  bool what(Press& out) {
    float limit = max(top >= 0 ? floor[top] + 6 : -90.0f, dbm - 12);
    for (uint32_t from = micros(); micros() - from < 6000; delayMicroseconds(50)) {
      bool now = rf::rssi() > limit;
      loud += now;
      drops += wasLoud && !now;
      wasLoud = now;
    }
    bool late = millis() - stageAt > 60;
    if (loud > 20 && drops > 2) kind = rf::OOK;
    else if (loud > 120 || (late && loud > 20)) kind = drops > 1 ? rf::OOK : rf::FSK;
    else if (late) { known = false; return ended(true, &out); }
    else return false;
    known = true;
    record();
    return false;
  }
  void record() {
    rf::Tuning t;
    t.mhz = mhz;
    t.mod = kind;
    t.kbaud = kind == rf::OOK ? 10 : 20;
    rf::listen(t);
    got = false;
    recordAt = stageAt = millis();
    stage = RECORD;
  }
  bool listen(Press& out) {
    rf::Burst b;
    if (rf::burst(b)) {
      uint32_t now = millis();
      out = Press();
      out.mhz = mhz;
      out.dbm = dbm = b.dbm;
      out.mod = kind;
      out.modSure = true;
      out.at = b.at;
      out.ms = now - 60 - b.at;
      out.more = lastEnd && b.at - lastEnd < 150;
      if (!out.more) recordAt = b.at;
      out.us.swap(b.us);
      if (out.us.size() < 8) { out.us.clear(); if (!staying) known = false; }  // no pulses in it: perhaps it is the other kind
      got = true;
      lastEnd = stageAt = now;
      remember();
      if (!staying && now - recordAt > 5000) { again = 99; ended(false); }  // no finger does that: it never stops
      return worth(out);
    }
    if (staying || rf::hearing() || millis() - stageAt < 200) return false;
    return ended(!got, &out);
  }
  void remember() { focus = mhz; focusDbm = dbm - 15; focusUntil = millis() + 10000; }
  // Back to the sweep. heard = there was something, but it stopped before it could be recorded.
  // exact = its place is known, so that the next press can be recorded there at once.
  bool ended(bool heard, Press* out = nullptr, bool exact = true) {
    uint32_t now = millis();
    // Something that never stops is soon taken for normal, so that it does not hide the rest.
    again = again == 99 || now - lastChase < 1500 ? again + 1 : 0;
    lastChase = now;
    if (again > 6 && top >= 0) {
      for (int i = 0; i < ALL; i++) if (looks[i] > 7 && best[i] > floor[i] + need(i)) floor[i] = best[i];
      focus = again = 0;
    }
    startSweep();
    if (!heard || !out) return false;
    *out = Press();
    out->mhz = mhz;
    out->dbm = dbm;
    out->mod = kind;
    out->modSure = known;
    out->at = since;
    out->ms = now - since;
    out->more = again > 0;
    if (exact) remember();
    return worth(*out);
  }
  // Power meters and other machines send very short, weak messages around 915 MHz all day long. They only show in the columns.
  static bool worth(const Press& p) {
    if (p.mhz > 860) return p.dbm > -70 || (p.us.size() && p.ms > 150);
    return p.us.size() || p.dbm > -85;
  }
};
}  // namespace hunt
