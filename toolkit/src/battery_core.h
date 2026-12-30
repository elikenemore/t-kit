#pragma once
// What the battery did over weeks and months: a line for every day, the last charges, and what follows from them.
// Only reckoning, nothing of the device, so that a PC can test it (tools/soak.cpp, tools/screens.cpp).
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>

namespace cell {
constexpr uint8_t NO = 255;       // percent: not known
constexpr int8_t NO_HEAT = -128;  // C: not known

inline uint32_t sumOf(const void* from, const void* to) {
  uint32_t h = 2166136261u;
  for (const uint8_t* p = (const uint8_t*)from; p < (const uint8_t*)to; p++) h = (h ^ *p) * 16777619u;
  return h;
}

// ================================================================ the file
struct Day {
  uint16_t day;               // days since 1970, 0 = nothing here
  uint16_t full;              // mAh that the chip says it holds, 0 = not known
  uint8_t lo, hi;             // percent
  int8_t warm;                // C, the warmest in the case
  uint8_t spare;
  uint16_t cable, fullCable;  // minutes on the cable, and how many of them it was full
  uint16_t used;              // mAh, on battery
  void clear(uint16_t d) { memset(this, 0, sizeof *this); day = d, lo = hi = NO, warm = NO_HEAT; }
};
enum Flag : uint8_t {
  SEEN = 1,     // it saw the cable go in, and all that came after: the minutes are right
  FILLED = 2,   // it got full
  ASLEEP = 4,   // some of it happened while it slept
  FIRST = 8,    // what was between the one before and this one is not known
};
struct Charge {
  uint32_t at, out;           // when the cable went in and came out. Seconds since 1970 in the file, on the clock that goes on in sleep before that. 0 = not known
  uint16_t minutes;           // until it was full or the cable came out. Only with SEEN
  uint8_t from, to;           // percent
  int8_t warm;
  uint8_t flags;
  uint16_t spare;
};
constexpr int LEAST_RISE = 3;   // percent. Less is no charge, only a cable for data
constexpr int LEAST_ASLEEP = 8;  // the same when it never saw a cable: after a rest the chip corrects itself by a few percent too

// A day that is not in the file yet, in the memory that survives sleep
struct Open {
  uint16_t day;               // 0: the clock was not set
  uint16_t full;
  uint8_t lo, hi;
  int8_t warm;
  uint8_t fresh;              // it saw this day begin: whatever the file has for it came from a wrong clock
  uint32_t since;             // on the clock that goes on in sleep
  uint32_t cableS, fullCableS;
  float used;
  void clear(uint16_t d, uint32_t s) { memset(this, 0, sizeof *this); day = d, since = s, lo = hi = NO, warm = NO_HEAT; }
  bool any() const { return lo != NO || used > 0; }
};
struct Nap { uint32_t from, to; float used; };  // seconds since 1970: what it took asleep, over more than one day

struct Book {
  static constexpr int N = 366, CHARGES = 20;
  static constexpr uint32_t MAGIC = 0x43454C31;
  uint32_t magic, size;
  Day days[N];                // each one at its number % N, so a clock that jumps cannot push others out
  Charge charge[CHARGES];     // oldest first
  uint32_t charges;
  uint32_t sum;
  uint32_t check() const { return sumOf(this, &sum); }
  bool whole() const { return magic == MAGIC && size == sizeof(Book) && charges <= CHARGES && sum == check(); }
  void seal() { magic = MAGIC, size = sizeof(Book), sum = check(); }
  void clear() { memset(this, 0, sizeof *this); }
  const Day* at(int32_t day) const { const Day& d = days[(uint32_t)day % N]; return day > 0 && d.day == day ? &d : nullptr; }
  Day& make(uint16_t day) { Day& d = days[day % N]; if (d.day != day) d.clear(day); return d; }
  int32_t newest(int32_t most = 65535) const { int32_t n = 0; for (auto& d : days) if (d.day > n && d.day <= most) n = d.day; return n; }
  int oldest(int32_t today) const { int a = N - 1; while (a >= 0 && !at(today - a)) a--; return a; }  // days ago, -1 = none

  static uint16_t more(uint16_t was, float by, int most) { return (uint16_t)std::min((float)most, was + by + 0.5f); }
  void take(const Open& o) {
    if (!o.day || (!o.any() && !o.fresh)) return;
    Day& d = make(o.day);
    if (o.fresh) d.clear(o.day);
    if (o.full) d.full = o.full;
    if (o.lo != NO && (d.lo == NO || o.lo < d.lo)) d.lo = o.lo;
    if (o.hi != NO && (d.hi == NO || o.hi > d.hi)) d.hi = o.hi;
    if (o.warm > d.warm) d.warm = o.warm;
    d.cable = more(d.cable, o.cableS / 60.0f, 1500);  // a day can have 25 hours
    d.fullCable = more(d.fullCable, o.fullCableS / 60.0f, 1500);
    d.used = more(d.used, o.used, 60000);
  }
  // What it took asleep belongs to all those days, to each one as much as it slept of it
  void take(const Nap& n, int32_t (*dayAt)(int64_t)) {
    if (n.to <= n.from || !(n.used > 0) || n.to - n.from > N * 86400u) return;
    for (int64_t t = n.from; t < n.to;) {
      const int32_t day = dayAt(t);
      int64_t e = std::min<int64_t>(n.to, t + 90000);  // the first second of the next day
      if (dayAt(e) != day) for (int64_t a = t; e - a > 1;) { const int64_t m = a + (e - a) / 2; if (dayAt(m) == day) a = m; else e = m; }
      if (day > 0 && day < 65536) { Day& d = make(day); d.used = more(d.used, n.used * (e - t) / (n.to - n.from), 60000); }
      t = e;
    }
  }
  void take(const Charge& c) {
    if (charges == CHARGES) memmove(charge, charge + 1, (CHARGES - 1) * sizeof(Charge)), charges--;
    charge[charges++] = c;
  }
};

// ================================================================ what it saw and the file does not have yet
struct Look {
  uint32_t s;                 // the clock that goes on in sleep
  int64_t epoch;              // the real time, 0 = not set
  int percent, ma, fullMah, leftMah;
  float warm;
  bool usb, full;             // full: as the charger or the chip says it
};
struct Live {
  static constexpr uint32_t MAGIC = 0x43454C4C, BLIND = 120, LOOSE = 120;  // so many seconds without a look: it slept. And a cable that is back that soon was only loose
  static constexpr int DAYS = 3, DONE = 3;
  uint32_t magic, lastS;      // lastS: of the last look, 0 = none yet
  uint32_t taken;             // the checksum of the file that has all of this, while it is written
  Open open[DAYS];            // [0] is today, the others are over
  Nap nap;
  Charge done[DONE];
  // the cable that is in now
  uint32_t inS, fullS, outS;  // outS: it came out then, but may be back in a moment
  uint8_t from, to;
  int8_t warm;
  uint8_t flags;
  uint8_t in, dones, alone, lastPercent;  // alone: nothing is known from before
  uint16_t newest, lastLeft;
  uint32_t lastUsb, savedS;   // savedS: when the file was written
  uint32_t sum;
  uint32_t check() const { return sumOf(this, &sum); }
  bool whole() const { return magic == MAGIC && dones <= DONE && sum == check(); }
  void seal() { sum = check(); }
  void begin() { memset(this, 0, sizeof *this); magic = MAGIC, alone = 1; for (auto& o : open) o.clear(0, 0); seal(); }
  bool waiting() const { return dones || nap.used > 0 || open[1].day || open[2].day; }  // something is complete

  // true: it was charged since the last look or stretch on battery, so whoever counts from there begins again
  bool look(const Look& n, int32_t (*dayAt)(int64_t)) {
    bool charged = false;
    const bool known = lastS && n.s >= lastS;
    const uint32_t gap = known ? n.s - lastS : 0;
    const bool blind = gap > BLIND;
    float asleep = 0;
    if (blind) {
      if (in && outS) finish(outS, to);
      if (in && !n.usb) { const int last = std::max<int>(to, n.percent); charged = last >= from + LEAST_RISE; flags &= ~SEEN, flags |= ASLEEP; finish(0, last); }
      else if (in) { flags |= ASLEEP; if (!fullS || n.percent + LEAST_RISE < lastPercent) flags &= ~SEEN; }  // full before that: how long it took is known
      else if (n.usb) plug(n, lastPercent, ASLEEP);
      else if (n.percent >= lastPercent + LEAST_ASLEEP) { plug(n, lastPercent, ASLEEP); inS = 0; charged = true; finish(0, n.percent); }
      else if (lastLeft > n.leftMah && n.leftMah > 0) asleep = lastLeft - n.leftMah;
    }
    if (n.usb) {
      if (!in) { if (known) plug(n, std::min<int>(lastPercent, n.percent), lastUsb ? 0 : SEEN); else plug(n, n.percent, 0); }
      outS = 0;
      to = n.percent;
      if (n.full && !fullS) fullS = n.s;
      heat(warm, n.warm);
    } else if (in) {
      if (!outS) { outS = n.s; charged |= n.s - inS > 600 || (!(flags & SEEN) && to >= from + LEAST_RISE); }
      if (n.s - outS >= LOOSE) finish(outS, to);
    }
    date(n, dayAt);
    Open& o = open[0];
    if (known && !blind) {
      if (n.usb && lastUsb) { o.cableS += gap; if (n.full || (fullS && n.percent >= 95)) o.fullCableS += gap; }
      if (!n.usb && !lastUsb && n.ma < 0) o.used += -n.ma * (float)gap / 3600;
    }
    if (asleep > 0) {
      if (o.day && dayAt(n.epoch - gap) != o.day) nap.from = n.epoch - gap, nap.to = n.epoch, nap.used = asleep;
      else if (o.day || lastS >= o.since) o.used += asleep;  // without the time it can be from before all that is counted here
    }
    if (n.fullMah > 0) o.full = n.fullMah;
    if (o.lo == NO || n.percent < o.lo) o.lo = n.percent;
    if (o.hi == NO || n.percent > o.hi) o.hi = n.percent;
    heat(o.warm, n.warm);
    lastS = n.s, lastPercent = n.percent, lastUsb = n.usb, lastLeft = std::max(0, n.leftMah);
    seal();
    return charged;
  }
  // Which day is open[0]? It began a known time ago, so when the clock was wrong, the right one tells to which day it belongs
  void date(const Look& n, int32_t (*dayAt)(int64_t)) {
    Open& o = open[0];
    if (!n.epoch) {
      if (o.day) {  // cannot be: a set clock stays set. If it does, the day is closed as it is
        close();
        o.clear(0, n.s);
      }
      if (!o.since || n.s - o.since > 86400) o.clear(0, n.s);  // nobody will know any more to which day that belongs
      return;
    }
    const int32_t today = dayAt(n.epoch);
    const int64_t from = n.epoch - (n.s - o.since);
    const int64_t sure = 1200 + (n.s - o.since) / 20;  // the two clocks do not run alike: the one that goes on in sleep changes with the warmth of the chip
    const bool right = o.day && (dayAt(from) == o.day || dayAt(from + sure) == o.day || dayAt(from - sure) == o.day);
    if (right && o.day == today) return;
    if (right) close();
    else if (o.since && dayAt(from) == today) { o.day = today, o.fresh = 0, newest = today; return; }
    const bool fresh = right && today > newest;
    o.clear(today, n.s);
    o.fresh = fresh;
    newest = today;
  }
  // All of it, into the file or a copy of it
  void into(Book& b, uint32_t s, int64_t epoch, int32_t (*dayAt)(int64_t)) const {
    for (int i = DAYS - 1; i >= 0; i--) b.take(open[i]);
    b.take(nap, dayAt);
    for (int i = 0; i < dones; i++) {
      Charge c = done[i];
      if (c.at) c.at = epoch ? epoch - (s - c.at) : 0;
      if (c.out) c.out = epoch ? epoch - (s - c.out) : 0;
      b.take(c);
    }
  }
  // Before it sleeps: a cable that came out a moment ago is out
  void rest() { if (in && outS) finish(outS, to), seal(); }
  void saved(uint32_t s) {
    const Open was = open[0];
    for (auto& o : open) o.clear(0, 0);
    open[0].clear(was.day, was.day ? was.since : s);
    if (!was.day) open[0] = was;  // it cannot be in the file before the clock is set
    dones = 0, taken = 0, savedS = s;
    memset(&nap, 0, sizeof nap);
    seal();
  }

 private:
  static void heat(int8_t& most, float c) { if (c > -40 && c < 100 && lroundf(c) > most) most = lroundf(c); }
  void close() { if (open[0].day) open[2] = open[1].day ? open[1] : open[2], open[1] = open[0]; }
  void plug(const Look& n, int percent, uint8_t f) {
    in = 1, inS = n.s, fullS = outS = 0, from = to = percent, warm = NO_HEAT, flags = f;
  }
  void finish(uint32_t s, int last) {
    in = 0;
    if (last < from + LEAST_RISE) return;
    Charge c;
    memset(&c, 0, sizeof c);
    if (fullS) flags |= FILLED;
    if (alone) flags |= FIRST;
    alone = 0;
    c.at = flags & SEEN ? inS : 0, c.out = s;
    if (flags & SEEN) c.minutes = std::min<uint32_t>(65535, ((fullS ? fullS : s) - inS + 30) / 60);
    c.from = from, c.to = last, c.warm = warm, c.flags = flags;
    if (dones == DONE) memmove(done, done + 1, (DONE - 1) * sizeof(Charge)), dones--, done[0].flags |= FIRST;
    done[dones++] = c;
    fullS = outS = 0;
  }
};

// ================================================================ what follows from it
template <class T>
float middle(T* v, int n, float part = 0.5f) { std::nth_element(v, v + (int)((n - 1) * part), v + n); return v[(int)((n - 1) * part)]; }

// How the capacity changes: the straight line that most pairs of days agree on, so that a few odd days do not matter
struct Aging {
  enum Word : uint8_t { NOTHING, EARLY, STEADY, LOSES, GAINS } word = NOTHING;
  int days = 0, known = 0;    // from the first to the last day, and how many of them it knows
  int wait = 0;               // EARLY: so many days more
  float change = 0;           // mAh over these days, below 0 = it lost some
  float usual = 0;            // mAh, how far a day mostly is from that line
};
constexpr int AGING_DAYS = 30, AGING_KNOWN = 20;
inline Aging aging(const Book& b, int32_t today, int designMah) {
  Aging r;
  constexpr int MOST = 46;    // a longer time is taken in steps of up to eight days
  float x[MOST + 1], y[MOST + 1], rest[MOST + 1], group[8];
  int first = -1, last = -1;
  for (int a = Book::N - 1; a >= 0; a--) { const Day* d = b.at(today - a); if (d && d->full) { if (first < 0) first = a; last = a; r.known++; } }
  if (first < 0) return r;
  r.days = first - last;
  r.word = Aging::EARLY;
  r.wait = std::max(AGING_DAYS - r.days, AGING_KNOWN - r.known);
  if (r.wait > 0) return r;
  const int step = r.days / MOST + 1;
  int n = 0;
  for (int a = first; a >= last; a -= step) {
    int k = 0;
    for (int i = a; i > a - step && i >= last; i--) { const Day* d = b.at(today - i); if (d && d->full) group[k++] = d->full; }
    if (k) x[n] = first - a + (step - 1) / 2.0f, y[n++] = middle(group, k);
  }
  float* slope = (float*)malloc((MOST + 1) * MOST / 2 * sizeof(float));
  if (!slope) return r;
  int m = 0;
  for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) slope[m++] = (y[j] - y[i]) / (x[j] - x[i]);
  const float per = m ? middle(slope, m) : 0;
  free(slope);
  for (int i = 0; i < n; i++) rest[i] = y[i] - per * x[i];
  const float base = middle(rest, n);
  for (int i = 0; i < n; i++) rest[i] = fabsf(y[i] - per * x[i] - base);
  r.usual = middle(rest, n, 0.8f);
  r.change = per * r.days;
  const float least = std::max(designMah * 0.01f, 2 * r.usual);
  r.word = r.change <= -least ? Aging::LOSES : r.change >= least ? Aging::GAINS : Aging::STEADY;
  return r;
}

struct Habits {
  float lastsH = 0;           // a full battery, hours. 0 = cannot say
  int fillMin = 0, fillFrom = 0;  // minutes until it is full, from so many percent
  int fullMin = 0, fullDays = 0;  // full and still on the cable: minutes a day, over so many days
  int hot = 0, hotOf = 0, hotMost = 0;  // so many of the last charges were warm
};
constexpr int HOT = 40, LONG_FULL = 240;
inline Habits habits(const Book& b, int32_t today) {
  Habits r;
  float v[Book::CHARGES], from[Book::CHARGES];
  int n = 0;
  for (int i = 1; i < (int)b.charges; i++) {
    const Charge &a = b.charge[i - 1], &c = b.charge[i];
    if (!a.out || !c.at || c.at <= a.out || (c.flags & FIRST) || a.to < c.from + 20) continue;
    v[n++] = (c.at - a.out) / 36.0f / (a.to - c.from);
  }
  if (n >= 3 && middle(v, n, 0.75f) <= 3 * middle(v, n, 0.25f)) r.lastsH = middle(v, n);
  n = 0;
  for (int i = 0; i < (int)b.charges; i++) {
    const Charge& c = b.charge[i];
    if ((c.flags & (SEEN | FILLED)) == (SEEN | FILLED) && c.from <= 50 && c.minutes) v[n] = c.minutes, from[n++] = c.from;
  }
  if (n >= 3 && middle(v, n, 0.75f) <= 2 * middle(v, n, 0.25f)) r.fillMin = middle(v, n), r.fillFrom = middle(from, n);
  int32_t sum = 0;
  for (int a = 0; a < 30; a++) if (const Day* d = b.at(today - a)) if (d->lo != NO) r.fullDays++, sum += d->fullCable;
  if (r.fullDays >= 14 && sum / r.fullDays >= LONG_FULL) r.fullMin = sum / r.fullDays;
  for (int i = std::max(0, (int)b.charges - 10); i < (int)b.charges; i++) {
    const Charge& c = b.charge[i];
    if (c.warm == NO_HEAT) continue;
    r.hotOf++;
    if (c.warm >= HOT) r.hot++, r.hotMost = std::max<int>(r.hotMost, c.warm);
  }
  if (r.hotOf < 5 || r.hot * 2 < r.hotOf) r.hot = 0;
  return r;
}
}  // namespace cell
