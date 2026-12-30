#pragma once
// Made-up days for the app Today, for tools/today_test.cpp and tools/screens.cpp
#include <stdlib.h>
#include "../toolkit/src/today_core.h"

namespace days {
using namespace digest;
constexpr int64_t DAY = 1798588800;  // midnight, a Wednesday. The clock here is world time
static All at(int hour, int minute = 0) {
  All a;
  a.now = DAY + hour * 3600 + minute * 60, a.minute = hour * 60 + minute;
  a.when = [](char* to, size_t n, int64_t t) { snprintf(to, n, "%02d:%02d", int(t / 3600 % 24), int(t / 60 % 60)); };
  a.weekday = [](int64_t t) { return int((t / 86400 + 4) % 7); };
  a.clock.set = true;
  return a;
}
static void battery(All& a, int percent, float lastsH = 0) {
  a.cell.ok = true, a.cell.percent = percent, a.cell.lastsH = lastsH;
  a.cell.left = percent * 6, a.cell.perHour = 10;
  snprintf(a.cell.leftText, sizeof a.cell.leftText, "%d min", a.cell.left), snprintf(a.cell.lasts, sizeof a.cell.lasts, "%d hours", int(lastsH * percent / 100));
}
static void night(All& a, int score) {
  auto& n = a.air.night;
  a.air.sensor = true;
  n.known = n.air = true, n.score = score, n.mood = score >= 85 ? room::FINE : score >= 60 ? room::NOTE : room::BAD, n.word = score >= 85 ? "Good air" : score >= 60 ? "Fair air" : "Poor air", n.advice = "Air the room before bed";
  snprintf(n.range, sizeof n.range, "67 to 70 F, 45 to 51%%");
}
// Anything that can come together, and things that never do
static All anyDay() {
  auto some = [](int n) { return rand() % n == 0; };
  All a = at(rand() % 24, rand() % 60);
  if (some(5)) a.minute = -1, a.clock.set = false;
  auto& c = a.clock;
  c.alarms = rand() % 9;
  if (some(2)) c.alarm = a.now + rand() % 700000 - 1000, c.snoozed = some(4);
  if (some(4)) c.timer = rand() % 21601;
  if (some(4)) c.focus = rand() % 5400, c.resting = some(2);
  if (some(4)) c.watch = rand() % 3600000;
  if (some(2)) c.sun = a.now + rand() % 90000 - 100, c.rises = some(2), snprintf(c.longer, sizeof c.longer, some(3) ? "As long as yesterday" : "59 seconds shorter than yesterday");
  if (some(9)) c.fullMoon = a.now;
  if (some(9)) c.newMoon = a.now;
  if (some(9)) a.device.fresh = true, snprintf(a.device.version, sizeof a.device.version, "2.5.1"), snprintf(a.device.made, sizeof a.device.made, "Dec 30 2026 10:00:00");
  a.device.used = (rand() % 101) / 100.0f, a.device.freeKB = rand() % 4000, a.device.mute = some(5);
  if (!some(5)) battery(a, rand() % 101, some(2) ? 0 : rand() % 300);
  a.cell.usb = some(2), a.cell.charging = a.cell.usb && some(2), a.cell.full = a.cell.usb && some(3), a.cell.fullMin = some(4) ? 500 : 0, a.cell.hot = some(4) ? 45 : 0;
  if (some(3)) a.cell.left = -1;
  if (some(4)) a.cell.perHour = NAN;
  if (some(2)) night(a, rand() % 101), a.air.night.soFar = some(4), a.air.night.air = !some(4);
  if (some(2)) a.air.night.dB = 44, a.air.night.noiseWord = "Some noise", a.air.night.noise = room::NOTE;
  snprintf(a.air.night.loud, sizeof a.air.night.loud, "Loudest 10:20 PM, about 102 dB");
  if (some(2)) a.air.feel = room::comfort(some(5) ? NAN : rand() % 45 - 3, some(5) ? NAN : rand() % 101);
  if (some(2)) a.air.fresh = room::freshness(a.air.ppm = 400 + rand() % 3000);
  if (some(2)) a.air.sky = room::outlook(rand() % 20 - 10, some(2) ? NAN : 980 + rand() % 60);
  if (some(5)) a.air.open = {room::NOTE, "A window is open since 12:58 PM", "It got 12.8 C warmer in 48 minutes"};
  if (some(3)) a.air.odd = {room::NOTE, "12.8 F warmer than usual", "At this time it mostly is 108 F"};
  if (some(3)) a.air.co2 = {room::BAD, "Stuffy for 24 hours of 24", "No window was open in the last 24 hours"};
  if (some(6)) snprintf(a.air.co2.more, sizeof a.air.co2.more, "Aired 12 times, last at 12:58 PM, quickly");
  if (some(3)) a.air.humidity = {room::NOTE, "Damp for 24 hours of 24", "Over 60%. Air more, or heat a little"};
  return a;
}
}  // namespace days
