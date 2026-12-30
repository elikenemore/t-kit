// Tests toolkit/src/today_core.h on a PC: what the app Today says, when, and in which order.
// c++ -std=c++17 -Itoolkit/src tools/today_test.cpp -o today_test && ./today_test
#include <string>
#include <vector>
#include "today_days.h"
using namespace days;

static int bad = 0;
static void check(bool ok, const char* what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; }
static List l;
static void show() { for (int i = 0; i < l.n; i++) printf("      %3d %-4s %-9s %s | %s\n", l.line[i].rank, levelName(l.line[i].level), l.line[i].id, l.line[i].text, l.line[i].more); }
static int place(const char* id) { for (int i = 0; i < l.n; i++) if (!strcmp(l.line[i].id, id)) return i; return -1; }
static bool says(const char* id, const char* text, const char* more = nullptr) { const Line* x = l.find(id); return x && !strcmp(x->text, text) && (!more || !strcmp(x->more, more)); }

int main() {
  puts("-- nothing");
  { All a; choose(a, l); show();
    check(place("clock") == 0 && says("clock", "The clock is not set") && !strcmp(l.line[0].page, "clock") && place("sensor") == 1 && place("listen") == 2 && l.n == 3 && real(l) == 1, "a new T-Embed: the clock, and what could be added"); }
  { All a = at(12); choose(a, l); show();
    check(!real(l) && l.n == 3 && place("sensor") == 0 && place("noalarm") == 2, "all quiet: only what could be added");
    a.air.sensor = a.air.ears = true, a.clock.alarms = 1; choose(a, l);
    check(!l.n, "and nothing at all when it has everything already");
    a.air.sensor = false, a.air.looking = true; choose(a, l);
    check(!l.n, "it does not ask for a sensor while it still looks for one"); }

  puts("-- the alarm and the battery");
  { All a = at(21, 40);
    a.clock.alarms = 1, a.clock.alarm = DAY + 86400 + 6 * 3600 + 45 * 60;
    battery(a, 72, 70); choose(a, l); show();
    check(place("alarm") == 0 && says("alarm", "Alarm at 06:45", "In 9 h 5 min, and the battery lasts"), "in the evening the alarm comes first");
    check(says("battery", "The battery lasts about 50 hours", "72% now, used as usual"), "and the battery as it is used");
    battery(a, 20, 40); choose(a, l); show();
    check(says("alarm", "Alarm at 06:45: plug it in", "The battery may be empty before that") && l.line[0].level == LOOK && says("battery", "The battery lasts about 8 hours"), "8 hours of battery for 9 of night: plug it in");
    a.cell.usb = a.cell.charging = true; choose(a, l);
    check(says("alarm", "Alarm at 06:45", "In 9 h 5 min"), "not on the cable");
    battery(a, 20, 0), a.cell.usb = a.cell.charging = false; choose(a, l);
    check(says("alarm", "Alarm at 06:45", "In 9 h 5 min") && l.find("battery"), "awake it would not last, asleep perhaps: it does not claim anything");
    battery(a, 100, 0), a.cell.perHour = 6; choose(a, l);
    check(says("alarm", "Alarm at 06:45", "In 9 h 5 min, and the battery lasts"), "it even lasts awake");
    a.device.mute = true; choose(a, l);
    check(says("alarm", "Alarm at 06:45, but silent"), "with the volume at 0 it says so");
    battery(a, 12, 70), a.device.mute = false; choose(a, l); show();
    check(says("battery", "Battery at 12%") && says("alarm", "Alarm at 06:45: plug it in"), "nearly empty: the alarm says to plug it in, the battery does not say it again");
    a.clock.alarm = 0; choose(a, l);
    check(says("battery", "Battery at 12%, plug it in", "About 72 min left"), "without an alarm the battery does");
    battery(a, 4); choose(a, l);
    check(l.line[0].level == URGENT && place("battery") == 0, "at 4% it is urgent");
    battery(a, 60, 15); choose(a, l);
    check(says("battery", "The battery may not last the night"), "nine hours left in the evening");
    a.now = DAY + 10 * 3600, a.minute = 600; choose(a, l);
    check(says("battery", "The battery lasts about 9 hours"), "in the morning that is nothing to worry about"); }
  { All a = at(9);
    a.clock.alarms = 1, a.clock.alarm = DAY + 3 * 86400 + 25200; choose(a, l);
    check(says("alarm", "Next alarm Saturday, 07:00", "In 3 days"), "one in three days has its day");
    a.clock.alarm = a.now + 540, a.clock.snoozed = true, a.clock.timer = 3725, a.clock.watch = 65; choose(a, l); show();
    check(place("snooze") == 0 && says("snooze", "Snoozed until 09:09", "It rings again in 9 min") && place("timer") == 1 && says("timer", "Timer: 1:02:05 left", "It rings at 10:02") && says("stopwatch", "The stopwatch runs: 1:05"), "snoozed, a timer and a stopwatch");
    a.clock.set = false, a.minute = -1, a.clock.alarm = 0; choose(a, l); show();
    check(says("timer", "Timer: 1:02:05 left", "") && says("clock", "The clock is not set", "So no alarm can ring") && l.line[1].rank == 93, "the timer needs no clock, the alarm does");
    All b = at(9);
    b.clock.focus = 60, b.clock.resting = true; choose(b, l);
    check(says("focus", "Break: 1:00 left"), "a break"); }

  puts("-- charging");
  { All a = at(12);
    battery(a, 80), a.cell.usb = a.cell.charging = true; choose(a, l);
    check(says("battery", "Full in about 480 min", "The battery is at 80%"), "until it is full");
    a.cell.hot = 43; choose(a, l);
    check(says("warm", "It gets warm while it charges", "43 C, 109 F. A cooler place is better") && l.find("warm")->level == LOOK, "often too warm");
    a.cell.full = true, a.cell.charging = false, a.cell.hot = 0; choose(a, l);
    check(says("battery", "The battery is full", "You can unplug it any time"), "full");
    a.cell.fullMin = 500, snprintf(a.cell.fullText, sizeof a.cell.fullText, "8 hours"); choose(a, l); show();
    check(says("battery", "It is full, take it off the cable", "Full for 8 hours a day, that ages it") && !l.find("cable"), "too often full, and full now: the advice, once");
    a.cell.usb = a.cell.full = false; choose(a, l);
    check(l.find("cable") && l.find("cable")->level == OKAY && place("cable") > place("battery"), "else it can wait"); }

  puts("-- the air");
  { All a = at(14);
    auto& r = a.air;
    r.sensor = r.ears = true, snprintf(r.temp, sizeof r.temp, "70 F"), snprintf(r.humid, sizeof r.humid, "74%%");
    r.feel = room::comfort(21, 45), r.fresh = room::freshness(700), r.ppm = 700; choose(a, l);
    check(!l.n || !real(l), "good air is not worth a word");
    r.feel = room::comfort(21, 74), r.fresh = room::freshness(1432), r.ppm = 1432;
    r.co2 = {room::NOTE, "Stuffy for 4 hours of 24", "Aired at 6:10 AM, quickly"}, r.humidity = {room::BAD, "Damp for 14 hours of 24", "Over 60%"}; choose(a, l); show();
    check(says("stuffy", "The air is stuffy, 1432 ppm", "Open a window for ten minutes") && says("air", "It is too damp in here, 74%", "Air it well, or mold can grow") && !l.find("co2") && !l.find("humidity"), "stuffy and damp now: the rest of the day is not said too");
    r.feel = room::comfort(21, 45), r.fresh = room::freshness(700); choose(a, l);
    check(says("co2", "Stuffy for 4 hours of 24") && l.find("humidity"), "good again: then the day is");
    r.feel = room::comfort(15, 45), r.odd = {room::NOTE, "9 F colder than usual", "x"}; choose(a, l);
    check(says("air", "It is cold in here, 70 F") && !l.find("unusual"), "cold, and so also colder than usual: once");
    r.open = {room::NOTE, "A window is open since 1:20 PM", "It got 9 F colder in 40 minutes"}, r.fresh = room::freshness(1500); choose(a, l); show();
    check(place("window") == 0 && !l.find("air") && !l.find("unusual") && !l.find("stuffy"), "an open window explains all of it");
    r.open = {}, r.fresh = {"", "", room::FINE}, r.feel = room::comfort(NAN, NAN); choose(a, l);
    check(says("unusual", "9 F colder than usual") && !l.find("air") && !l.find("stuffy"), "what nobody measures is not said"); 
    bool good = true;
    for (float t = 5; t < 40; t += 0.5f) for (float h = 5; h < 100; h += 2.5f) { r.feel = room::comfort(t, h); choose(a, l); const Line* x = l.find("air"); good &= !x == (r.feel.mood == room::FINE) && (!x || !strstr(x->text, "%") == (r.feel.why && !strstr("Air it well, or mold can grow|There is a lot of water in the air|Hard on skin, eyes and nose|A plant or a wet towel helps", r.feel.why))); }
    check(good, "with the number that it is about, for all kinds of air"); }

  puts("-- the night and the weather");
  { All a = at(7, 12);
    night(a, 86), battery(a, 72, 70);
    a.air.sky = room::outlook(-2.4f, NAN), a.clock.sun = a.now + 1500, a.clock.rises = true, snprintf(a.clock.longer, sizeof a.clock.longer, "31 seconds longer than yesterday");
    choose(a, l); show();
    check(place("night") == 0 && says("night", "Last night: good air, 86 of 100", "67 to 70 F, 45 to 51%") && place("weather") == 1 && says("weather", "Weather: rain may come", "Air pressure: falling") && place("sun") == 2 && says("sun", "Sunrise at 07:37", "Day: 31 seconds longer than yesterday"), "the morning: the night, the weather, the sun");
    night(a, 55); choose(a, l);
    check(says("night", "Last night: poor air, 55 of 100", "Air the room before bed") && l.line[0].level == URGENT, "a bad one says what helps");
    a.air.night.soFar = true; choose(a, l); check(!l.find("night"), "not before it is over");
    a.air.night.soFar = false, a.minute = 19 * 60; choose(a, l); check(!l.find("night"), "nor in the next evening");
    a.minute = 8 * 60, a.air.night.air = false, a.air.night.dB = 44, a.air.night.noiseWord = "Some noise", a.air.night.noise = room::NOTE, snprintf(a.air.night.loud, sizeof a.air.night.loud, "Loudest 10:20 PM, about 58 dB"); choose(a, l);
    check(says("night", "Last night: some noise, about 44 dB", "Loudest 10:20 PM, about 58 dB"), "when it only listened");
    night(a, 92), a.air.night.dB = 48, a.air.night.noiseWord = "Loud", a.air.night.noise = room::BAD; choose(a, l);
    check(says("night", "Last night: good air, 92 of 100", "But loud, about 48 dB") && l.find("night")->level == URGENT, "good air, but loud");
    a.air.sky = room::outlook(0.1f, NAN); choose(a, l); check(says("weather", "Weather: no big change", "Air pressure: steady"), "nothing new: in the morning");
    a.minute = 15 * 60; choose(a, l); check(!l.find("weather"), "but not in the afternoon");
    a.air.sky = room::outlook(-7, NAN); choose(a, l); check(place("weather") == 0 && l.line[0].level == URGENT, "a storm at any time");
    a.air.sky = room::outlook(NAN, NAN); choose(a, l); check(!l.find("weather"), "too early to say: nothing");
    a.clock.fullMoon = a.now; a.minute = 20 * 60; choose(a, l); check(says("moon", "Full moon today"), "full moon"); }

  puts("-- itself");
  { All a = at(12);
    snprintf(a.device.version, sizeof a.device.version, "2.6.0"), snprintf(a.device.before, sizeof a.device.before, "2.5.1"), snprintf(a.device.made, sizeof a.device.made, "Jan  2 2027 10:00:00");
    a.device.fresh = true, a.device.used = 0.93f, a.device.freeKB = 212; choose(a, l); show();
    check(says("update", "T-Kit 2.6.0 is installed", "Before that it was 2.5.1") && says("storage", "The storage is nearly full", "212 KB left. See what takes the most"), "a new version and a full storage");
    snprintf(a.device.before, sizeof a.device.before, "2.6.0"); choose(a, l);
    check(says("update", "T-Kit 2.6.0 is installed", "Made Jan  2 2027 10:00:00"), "the same number built again"); }

  puts("-- anything at all");
  { srand(5);
    bool good = true;
    size_t text = 0, more = 0;
    for (int i = 0; i < 300000; i++) {
      All a = anyDay();
      choose(a, l);
      good &= l.n >= 0 && l.n <= MOST;
      int plugs = 0;
      for (int k = 0; k < l.n; k++) {
        const Line& x = l.line[k];
        text = std::max(text, strlen(x.text)), more = std::max(more, strlen(x.more));
        good &= *x.text && *x.id && *x.app && *x.page && !strstr(x.text, "nan") && !strstr(x.more, "nan") && strlen(x.text) < sizeof x.text - 1 && strlen(x.more) < sizeof x.more - 1 && (!k || l.line[k - 1].rank >= x.rank);
        for (int m = 0; m < k; m++) good &= strcmp(l.line[m].id, x.id) != 0;
        plugs += strstr(x.text, "plug it in") != nullptr;
        good &= x.level != TIP || k == l.n - 1 || l.line[k + 1].level == TIP;
      }
      good &= plugs <= 1;
      if (!good) { show(); break; }
    }
    printf("     at most %d and %d letters\n", (int)text, (int)more);
    check(good && text <= 42 && more <= 44, "300000 made-up days: sorted, nothing twice, nothing cut off"); }
  printf(bad ? "%d FAILED\n" : "all good\n", bad);
  return bad != 0;
}
