// Tests toolkit/src/done.h on a PC. python-zig c++ -std=c++17 -Itoolkit/src tools/done_test.cpp -o done_test && ./done_test
#include <math.h>
#include <stdio.h>
#include "done.h"

static int bad = 0;
static void check(bool ok, const char* what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; }

// Feeds steps of {watts, seconds}, a reading every 3 s. Gives the second it said "done", or -1
struct Step { float w; int s; };
template <int N> static int run(const Step (&steps)[N], done::Watch& d, uint32_t t0 = 5000, int every = 3) {
  uint32_t t = t0;
  int at = -1;
  d.start(t);
  for (const Step& k : steps) for (int i = 0; i < k.s; i += every, t += every * 1000) if (d.feed(k.w, t)) { if (at >= 0) return -2; at = (t - t0) / 1000; }
  return at;
}

int main() {
  done::Watch d;
  { const Step s[] = {{1.5f, 120}, {8, 30}, {420, 600}, {12, 150}, {150, 900}, {5, 150}, {500, 400}, {2.1f, 600}};
    const int at = run(s, d);
    check(at >= 2350 + 180 && at < 2350 + 190, "a washer with pauses: only the last rest counts");
    check(d.state == done::DONE && (d.ended - d.began) / 60000 == 36, "it ran for 36 minutes"); }
  { const Step s[] = {{2, 7200}}; check(run(s, d) == -1 && d.state == done::WAITS, "never started: says nothing"); }
  { const Step s[] = {{2, 60}, {300, 9}, {2, 600}}; check(run(s, d) == -1 && d.state == done::WAITS, "a short jolt is no start"); }
  { const Step s[] = {{900, 240}, {0, 400}}; const int at = run(s, d); check(at >= 420 && at < 430, "a coffee maker that was running already"); }
  { const Step s[] = {{45, 3600}, {4.6f, 400}}; check(run(s, d) == -1, "4.6 W is not low for something that takes 45 W"); }
  { const Step s[] = {{60, 600}, {1, 400}}; const int at = run(s, d); check(at >= 780 && at < 790, "a small machine"); }
  { const Step s[] = {{400, 600}, {1, 400}}; check(run(s, d, 0xFFFFFFFFu - 650000) >= 780, "the clock starts over in between"); }
  { uint32_t t = 1000; d.start(t);
    for (int i = 0; i < 20; i++) d.feed(400, t += 3000);
    d.feed(1, t += 3000);
    check(!d.feed(1, t += 600000), "a long gap without readings is not a rest");
    bool now = false; for (int i = 0; i < 70 && !now; i++) now = d.feed(1, t += 3000);
    check(now, "after the gap it still notices the end"); }
  { d.start(0); d.stop(); check(!d.feed(900, 1000) && d.state == done::OFF, "switched off"); d.start(0); check(!d.feed(NAN, 1000) && !d.feed(-1, 2000), "no reading"); }
  printf(bad ? "%d FAILED\n" : "all good\n", bad);
  return bad != 0;
}
