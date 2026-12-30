#pragma once
// What the app Today says: which of the things the other apps know matter now, in which order, and in which words.
// Only thinking, nothing of the device, so that a PC can test it (tools/today_test.cpp). The numbers come from the apps, see apps.h.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <initializer_list>
#include "room_core.h"

namespace digest {
// ================================================================ what the apps tell
struct Clock {
  bool set = false;             // the clock knows the time. Without it only the timers count
  int alarms = 0;               // so many are switched on
  int64_t alarm = 0;            // the next one, seconds since 1970. 0 = none
  bool snoozed = false;         // it rang already, and rings again then
  int32_t timer = -1, focus = -1, watch = -1;  // seconds left, left and gone. -1 = not running
  bool resting = false;         // the focus round is a break
  int64_t sun = 0;              // the next sunrise or sunset. 0 = nobody knows where this is, or there is none
  bool rises = false;
  char longer[40] = "";         // "2 minutes longer than yesterday"
  int64_t fullMoon = 0, newMoon = 0;  // only when it is today
};
struct Cell {                   // the battery
  bool ok = false, usb = false, charging = false, full = false;
  int percent = 0;
  int left = -1;                // minutes while it is awake, or until it is full. -1 = it cannot say
  char leftText[24] = "";       // the same in words
  bool habit = false;           // from the last day, not from what it takes right now
  float perHour = NAN;          // percent, while it is awake
  // from the last charges
  float lastsH = 0;             // hours that a full one lasts, asleep and awake as usual. 0 = not known
  char lasts[24] = "";          // how long what is in it now lasts then
  int fullMin = 0;              // so many minutes a day it is full on the cable. 0 = no reason to talk about it
  char fullText[24] = "";
  int hot = 0;                  // C, when it often gets warm while it charges
};
struct Night {                  // the last one, as Room sees it
  bool known = false, soFar = false, air = false;  // air: with a score. Else it only listened
  int score = 0, dB = 0;
  room::Mood mood = room::FINE, noise = room::FINE;  // of the air, and how loud it was
  const char *word = "", *noiseWord = "", *advice = "";  // an empty noiseWord: it did not listen
  char range[40] = "", loud[40] = "";  // "67 to 70 F, 45 to 51%", "Loudest 10:20 PM, about 58 dB"
};
struct Note {                   // a line that has its words already
  room::Mood mood = room::FINE;
  char text[56] = "", more[72] = "";
  bool any() const { return *text; }
};
struct Air {                    // from Room
  bool sensor = false, looking = false, ears = false;  // something is plugged in, it does not know yet, it listens
  room::Say feel = {"", "", room::FINE}, fresh = {"", "", room::FINE}, sky = {"", "", room::FINE};  // an empty word: not known
  char temp[12] = "", humid[8] = "";
  int ppm = 0;
  Night night;
  Note open, odd, co2, humidity;  // a window is open, it is warmer or colder than usual, and what was wrong for a part of the last 24 hours
};
struct Device {
  char version[16] = "", before[16] = "", made[28] = "";
  bool fresh = false;           // this version is new, and nobody has seen that here yet
  float used = 0;               // part of the storage
  int freeKB = 0;
  bool mute = false;            // the volume is 0
};
struct All {
  int64_t now = 0;
  int minute = -1;              // of the day, -1 = the clock is not set
  void (*when)(char* to, size_t n, int64_t t) = nullptr;  // "6:45 AM", as the Clock app is set
  int (*weekday)(int64_t t) = nullptr;  // 0 = Sunday
  Clock clock;
  Cell cell;
  Air air;
  Device device;
};

// ================================================================ what comes out
enum Level : uint8_t { OKAY, LOOK, URGENT, TIP };  // TIP: nothing happened, but this could be added
inline const char* levelName(Level l) { static const char* const N[] = {"fine", "look", "bad", "tip"}; return N[l]; }
struct Line {
  const char *id, *app, *page;  // where it comes from. The names of the pages are those of App::startAt()
  Level level;
  int rank;
  char text[56], more[72];
};
constexpr int MOST = 8, ENOUGH = 3;  // with fewer lines than that it also says what could be added

inline void span(char* to, size_t n, int64_t seconds) {  // 45 min, 9 h 14 min, 3 days
  const int m = (int)((seconds + 59) / 60);
  if (m < 60) snprintf(to, n, "%d min", m);
  else if (m < 48 * 60) snprintf(to, n, m % 60 ? "%d h %d min" : "%d h", m / 60, m % 60);
  else snprintf(to, n, "%d days", (m + 720) / 1440);
}
inline void ticking(char* to, size_t n, int32_t s) {  // 4:05, 1:02:03
  if (s >= 3600) snprintf(to, n, "%d:%02d:%02d", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60));
  else snprintf(to, n, "%d:%02d", (int)(s / 60), (int)(s % 60));
}
inline void small(char* s) { if (*s >= 'A' && *s <= 'Z') *s += 32; }  // the first letter
inline bool about(const room::Say& s, const char* list) { return *s.word && strstr(list, s.word); }
inline Level levelOf(room::Mood m) { return m == room::BAD ? URGENT : m == room::NOTE ? LOOK : OKAY; }

struct List {
  Line line[MOST];
  int n = 0;
  // Sorted, the most useful first. With the same rank the one that came first. What does not fit falls off at the end
  Line* add(int rank, Level level, const char* id, const char* app, const char* page) {
    int at = n;
    while (at > 0 && line[at - 1].rank < rank) at--;
    if (at >= MOST) return nullptr;
    if (n < MOST) n++;
    for (int i = n - 1; i > at; i--) line[i] = line[i - 1];
    Line& l = line[at];
    l.id = id, l.app = app, l.page = page, l.level = level, l.rank = rank;
    *l.text = *l.more = 0;
    return &l;
  }
  void say(int rank, Level level, const char* id, const char* app, const char* page, const char* text, const char* more = "") {
    if (Line* l = add(rank, level, id, app, page)) snprintf(l->text, sizeof l->text, "%s", text), snprintf(l->more, sizeof l->more, "%s", more);
  }
  const Line* find(const char* id) const { for (int i = 0; i < n; i++) if (!strcmp(line[i].id, id)) return &line[i]; return nullptr; }
};

// Does the battery last for so many hours? 1 yes, 0 no, -1 it cannot tell. Asleep it needs very little, so what it takes
// while it is awake only proves a yes
inline int lastsFor(const Cell& c, float hours) {
  if (!c.ok || c.usb) return -1;
  if (c.lastsH > 0) return c.lastsH * (c.percent - 5) / 100 >= hours * 1.25f;  // at 5 % and less it soon switches itself off
  if (c.perHour > 0 && (c.percent - 5) / c.perHour >= hours * 1.25f) return 1;
  return -1;
}

inline void choose(const All& a, List& l) {
  l.n = 0;
  const Clock& c = a.clock;
  const Cell& b = a.cell;
  const Air& r = a.air;
  const bool timed = c.set && a.minute >= 0 && a.when;
  const bool morning = timed && a.minute >= 240 && a.minute < 660, evening = timed && (a.minute >= 1080 || a.minute < 180);
  char x[64], y[96], z[128], t[24];
  auto at = [&](int64_t s) { *t = 0; if (a.when) a.when(t, sizeof t, s); return t; };

  // ---- what is running
  if (c.timer >= 0) {
    ticking(t, sizeof t, c.timer);
    snprintf(x, sizeof x, "Timer: %s left", t);
    *y = 0;
    if (timed) snprintf(y, sizeof y, "It rings at %s", at(a.now + c.timer));
    l.say(95, OKAY, "timer", "clock", "timer", x, y);
  }
  if (c.focus >= 0) {
    ticking(t, sizeof t, c.focus);
    snprintf(x, sizeof x, "%s: %s left", c.resting ? "Break" : "Focus", t);
    l.say(90, OKAY, "focus", "clock", "focus", x, c.resting ? "Then it is back to work" : "Then comes a break");
  }
  if (c.watch >= 0) {
    ticking(t, sizeof t, c.watch);
    snprintf(x, sizeof x, "The stopwatch runs: %s", t);
    l.say(64, OKAY, "stopwatch", "clock", "stopwatch", x);
  }

  // ---- the alarm, and whether it will ring
  bool plug = false;  // that line says already that it needs the cable
  if (timed && c.alarm > a.now) {
    const int64_t in = c.alarm - a.now;
    span(y, sizeof y, in);
    const int lasts = lastsFor(b, in / 3600.0f);
    if (c.snoozed) {
      snprintf(x, sizeof x, "Snoozed until %s", at(c.alarm));
      snprintf(z, sizeof z, "It rings again in %s", y);
      l.say(100, LOOK, "snooze", "clock", "face", x, z);
    } else if (in <= 86400) {
      if (lasts == 0) {
        plug = true;
        snprintf(x, sizeof x, "Alarm at %s: plug it in", at(c.alarm));
        l.say(in < 16 * 3600 ? 92 : 60, LOOK, "alarm", "clock", "alarms", x, "The battery may be empty before that");
      } else if (a.device.mute) {
        snprintf(x, sizeof x, "Alarm at %s, but silent", at(c.alarm));
        l.say(in < 16 * 3600 ? 91 : 60, LOOK, "alarm", "clock", "alarms", x, "The volume is 0, so it only blinks");
      } else {
        snprintf(x, sizeof x, "Alarm at %s", at(c.alarm));
          snprintf(z, sizeof z, lasts == 1 ? "In %s, and the battery lasts" : "In %s", y);
        l.say(in < 3 * 3600 || (evening && in < 14 * 3600) ? 74 : 40, OKAY, "alarm", "clock", "alarms", x, z);
      }
    } else {
      static const char* const DAY[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
      if (a.weekday) snprintf(x, sizeof x, "Next alarm %s, %s", DAY[(unsigned)a.weekday(c.alarm) % 7], at(c.alarm));
      else snprintf(x, sizeof x, "Next alarm at %s", at(c.alarm));
      snprintf(z, sizeof z, "In %s", y);
      l.say(15, OKAY, "alarm", "clock", "alarms", x, z);
    }
  }
  if (!c.set) l.say(c.alarms ? 93 : 70, LOOK, "clock", "settings", "clock", "The clock is not set", c.alarms ? "So no alarm can ring" : "Alarms, the sun and the night need it");

  // ---- the battery
  if (b.ok && !b.usb) {
    if (b.percent <= 15) {
      snprintf(x, sizeof x, plug ? "Battery at %d%%" : "Battery at %d%%, plug it in", b.percent);
      *y = 0;
      if (b.left >= 0) snprintf(y, sizeof y, "About %s left", b.leftText);
      l.say(b.percent <= 5 ? 98 : 88, b.percent <= 5 ? URGENT : LOOK, "battery", "battery", "now", x, y);
    } else if (evening && !plug && lastsFor(b, 10) == 0) {
      snprintf(y, sizeof y, "%d%% is about %s, as you use it", b.percent, b.lasts);
      l.say(56, LOOK, "battery", "battery", "now", "The battery may not last the night", y);
    } else if (b.lastsH > 0) {
      snprintf(x, sizeof x, "The battery lasts about %s", b.lasts);
      snprintf(y, sizeof y, "%d%% now, used as usual", b.percent);
      l.say(evening ? 42 : 26, OKAY, "battery", "battery", "now", x, y);
    } else if (b.left >= 0) {
      snprintf(x, sizeof x, "The battery lasts about %s", b.leftText);
      snprintf(y, sizeof y, b.habit ? "%d%% now, as on other days" : "%d%% now, at this pace", b.percent);
      l.say(evening ? 42 : 26, OKAY, "battery", "battery", "now", x, y);
    }
  } else if (b.ok && b.full) {
    if (b.fullMin) {
      snprintf(y, sizeof y, "Full for %s a day, that ages it", b.fullText);
      l.say(47, LOOK, "battery", "battery", "facts", "It is full, take it off the cable", y);
    } else l.say(24, OKAY, "battery", "battery", "now", "The battery is full", "You can unplug it any time");
  } else if (b.ok && b.charging && b.left >= 0) {
    snprintf(x, sizeof x, "Full in about %s", b.leftText);
    snprintf(y, sizeof y, "The battery is at %d%%", b.percent);
    l.say(evening || morning ? 41 : 30, OKAY, "battery", "battery", "now", x, y);
  }
  if (b.ok && b.fullMin && !(b.usb && b.full)) {
    snprintf(y, sizeof y, "Full for %s a day, that ages it", b.fullText);
    l.say(13, OKAY, "cable", "battery", "facts", "Take it off the cable when it is full", y);
  }
  if (b.ok && b.hot) {
    snprintf(y, sizeof y, "%d C, %d F. A cooler place is better", b.hot, (int)lroundf(b.hot * 1.8f + 32));
    l.say(b.charging ? 48 : 14, b.charging ? LOOK : OKAY, "warm", "battery", "facts", "It gets warm while it charges", y);
  }

  // ---- the air now. What one line explains, no other one says again
  const bool ofWater = about(r.feel, "Too damp|Sticky|Very dry|A bit dry"), stuffy = r.fresh.mood != room::FINE;
  if (r.open.any()) l.say(86, LOOK, "window", "room", "facts", r.open.text, r.open.more);
  if (stuffy && !r.open.any()) {
    snprintf(t, sizeof t, "%s", r.fresh.word);
    small(t);
    snprintf(x, sizeof x, "The air is %s, %d ppm", t, r.ppm);
    l.say(r.fresh.mood == room::BAD ? 84 : 76, levelOf(r.fresh.mood), "stuffy", "room", "now", x, r.fresh.why);
  }
  const bool cold = !ofWater && r.feel.mood != room::FINE;
  if (r.feel.mood != room::FINE && !(cold && r.open.any())) {
    snprintf(t, sizeof t, "%s", r.feel.word);
    small(t);
    snprintf(x, sizeof x, "It is %s in here, %s", t, ofWater ? r.humid : r.temp);
    l.say(r.feel.mood == room::BAD ? 80 : about(r.feel, "Too damp|Sticky|Cold|Hot") ? 60 : 44, levelOf(r.feel.mood), "air", "room", "comfort", x, r.feel.why);
  }
  if (r.odd.any() && !cold && !r.open.any()) l.say(49, LOOK, "unusual", "room", "usual", r.odd.text, r.odd.more);
  if (r.co2.any() && !stuffy) l.say(r.co2.mood == room::BAD ? 45 : 36, levelOf(r.co2.mood), "co2", "room", "facts", r.co2.text, r.co2.more);
  if (r.humidity.any() && !ofWater) l.say(r.humidity.mood == room::BAD ? 43 : 35, levelOf(r.humidity.mood), "humidity", "room", "facts", r.humidity.text, r.humidity.more);

  // ---- last night, until the afternoon is over
  const Night& n = r.night;
  if (timed && n.known && !n.soFar && a.minute >= 240 && a.minute < 1080) {
    char s[24];
    snprintf(t, sizeof t, "%s", n.word), snprintf(s, sizeof s, "%s", n.noiseWord);
    small(t), small(s);
    snprintf(x, sizeof x, n.air ? "Last night: %s, %d of 100" : "Last night: %s, about %d dB", n.air ? t : s, n.air ? n.score : n.dB);
    const char* more = !n.air ? n.loud : n.mood == room::FINE && *n.range ? n.range : n.advice;
    if (n.air && n.noise > n.mood) snprintf(y, sizeof y, "But %s, about %d dB", s, n.dB), more = y;
    l.say(a.minute < 720 ? 78 : 32, levelOf(!n.air || n.noise > n.mood ? n.noise : n.mood), "night", "room", "night", x, more);
  }

  // ---- the weather, from the air pressure. That nothing changes is worth a line in the morning only
  if (*r.sky.word) {
    snprintf(t, sizeof t, "%s", r.sky.word);
    small(t);
    const bool same = !strcmp(r.sky.word, "No big change");
    snprintf(x, sizeof x, "Weather: %s", t);
    snprintf(t, sizeof t, "%s", r.sky.why);
    small(t);
    snprintf(y, sizeof y, "Air pressure: %s", t);
    if (!same || morning) l.say(r.sky.mood == room::BAD ? 82 : r.sky.mood == room::NOTE ? morning ? 72 : 57 : same ? 39 : morning ? 61 : 34, levelOf(r.sky.mood), "weather", "room", "outlook", x, y);
  }

  // ---- the sky
  if (timed && c.sun > a.now) {
    snprintf(x, sizeof x, "%s at %s", c.rises ? "Sunrise" : "Sunset", at(c.sun));
    *y = 0;
    if (*c.longer) snprintf(y, sizeof y, "Day: %s", c.longer);
    if (!strncmp(c.longer, "As ", 3)) snprintf(y, sizeof y, "The day is as long as yesterday");
    l.say(c.sun - a.now < 5400 ? 50 : morning ? 38 : 20, OKAY, "sun", "clock", "sun", x, y);
  }
  if (timed && c.fullMoon) l.say(evening ? 46 : 22, OKAY, "moon", "clock", "sun", "Full moon today", "It lights the whole night");
  else if (timed && c.newMoon) l.say(evening ? 46 : 22, OKAY, "moon", "clock", "sun", "New moon today", "The night is dark, good for stars");

  // ---- the T-Embed itself
  if (a.device.fresh) {
    snprintf(x, sizeof x, "T-Kit %s is installed", a.device.version);
    if (*a.device.before && strcmp(a.device.before, a.device.version)) snprintf(y, sizeof y, "Before that it was %s", a.device.before);
    else snprintf(y, sizeof y, "Made %s", a.device.made);
    l.say(58, OKAY, "update", "settings", "about", x, y);
  }
  if (a.device.used > 0.9f) {
    snprintf(x, sizeof x, "The storage is nearly full");
    snprintf(y, sizeof y, "%d KB left. See what takes the most", a.device.freeKB);
    l.say(a.device.used > 0.97f ? 83 : 59, LOOK, "storage", "settings", "storage", x, y);
  }

  // ---- hardly anything: what could be added
  if (l.n < ENOUGH && !r.sensor && !r.looking) l.say(3, TIP, "sensor", "room", "sensors", "Plug in a small sensor", "For the air, the night and the weather");
  if (l.n < ENOUGH && !r.ears) l.say(2, TIP, "listen", "room", "listen", "Room can tell how loud it is", "It keeps a number, never the sound");
  if (l.n < ENOUGH && timed && !c.alarms) l.say(1, TIP, "noalarm", "clock", "alarms", "No alarm is set", "It wakes the T-Embed from sleep too");
}
inline int real(const List& l) { int n = 0; for (int i = 0; i < l.n; i++) n += l.line[i].level != TIP; return n; }
}  // namespace digest
