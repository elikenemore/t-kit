// The extender: turns the shared hotspot on with every packet let through, and keeps count of who uses it.
#include <Preferences.h>
#include <WiFi.h>
#include "extender.h"
#include "guest.h"
#include "nat.h"

namespace extender {
static Setup cfg;
static bool loaded = false, isOn = false, wasOn = false;
static uint8_t comebacks = 0;  // restarts in a row that ended early. Something may be wrong with it then
static uint32_t openedAt = 0, tickAt = 0, tickN = 0, askAt = 0;
static std::vector<Device> list;
static uint32_t sumDown = 0, sumUp = 0;
static uint64_t sumAll = 0;
static enum { UNKNOWN, OPEN, WALL, NOTHING } outside = UNKNOWN;
static bool asking = false, wasUp = false;
static const char* const ME = "extender";  // owner of its fetches

static void save() {
  Preferences p;
  if (!p.begin("extender", false)) return;
  p.putString("name", cfg.name);
  p.putString("pass", cfg.pass);
  p.putBool("on", isOn);
  p.putUChar("again", comebacks);
  p.end();
}
static void load() {
  if (loaded) return;
  loaded = true;
  Preferences p;
  if (p.begin("extender", true)) {
    cfg = {p.getString("name", ""), p.getString("pass", "")};
    wasOn = p.getBool("on", false);
    comebacks = p.getUChar("again", 0);
    p.end();
  }
  if (!cfg.name.length() || cfg.name.length() > 31) cfg.name = "T-Kit Internet";
  if (cfg.pass.length() < 8 || cfg.pass.length() > 63) { cfg.pass = net::newPassword(); save(); }
}

Setup setup() { load(); return cfg; }
bool on() { return isOn; }
int count() { return isOn ? list.size() : 0; }
const std::vector<Device>& devices() { return list; }
uint32_t down() { return sumDown; }
uint32_t up() { return sumUp; }
uint64_t total() { return sumAll; }
uint32_t ticks() { return tickN; }
String joinCode() { load(); return net::joinCode(cfg.name, cfg.pass); }
Net net() {
  if (!settings.ssid.length()) return NONE;
  if (!net::connected()) return net::failing() ? STUCK : JOINING;
  if (!nat::up()) return nat::clash() ? CLASH : JOINING;
  return outside == OPEN ? GOOD : outside == WALL ? LOGIN : outside == NOTHING ? DEAD : CHECKING;
}

static void forgetUse() { list.clear(); sumDown = sumUp = 0; sumAll = 0; }
bool open(String* why) {
  auto fail = [&](const char* t) { if (why) *why = t; return false; };
  load();
  if (isOn) return true;
  if (guest::on()) { guest::close(); ui::toast("Guest Wi-Fi is off now. One at a time", col::warn, 3000); }
  nat::clear();
  nat::want(true);
  nat::everyone(true);
  forgetUse();
  if (!net::guests(cfg.name, cfg.pass)) {
    nat::everyone(false);
    nat::want(false);
    return fail("The Wi-Fi did not start. Try again");
  }
  isOn = true;
  openedAt = millis();
  tickAt = askAt = 0;
  outside = UNKNOWN;
  wasUp = false;
  save();
  return true;
}
void close() {
  if (!isOn) return;
  isOn = false;
  nat::everyone(false);
  nat::want(false);
  nat::clear();
  net::guestsOff();
  net::cancel(ME);
  asking = false;
  comebacks = 0;
  forgetUse();
  save();
}
void setSetup(const Setup& s) {
  load();
  const Setup was = cfg;
  if (s.name.length() && s.name.length() <= 31) cfg.name = s.name;
  if (s.pass.length() >= 8 && s.pass.length() <= 63) cfg.pass = s.pass;
  if (cfg.name == was.name && cfg.pass == was.pass) return;
  save();
  if (isOn && !net::guests(cfg.name, cfg.pass)) close();
}

// ---------------------------------------------------------------- main loop
static void tell(const char* what, const Device& d) {
  if (!cmd::listening()) return;
  JsonDocument j;
  j["event"] = "extender";
  j["what"] = what;
  j["device"] = d.name;
  cmd::event(j);
}
static void people(float seconds) {
  const auto near = net::stations();
  for (size_t i = 0; i < list.size();) {
    bool here = false;
    for (auto& s : near) here |= !memcmp(s.mac, list[i].mac, 6);
    if (here) { i++; continue; }
    tell("left", list[i]);
    list.erase(list.begin() + i);
  }
  sumDown = sumUp = 0;
  for (auto& s : near) {
    Device* d = nullptr;
    for (auto& k : list) if (!memcmp(k.mac, s.mac, 6)) d = &k;
    const bool fresh = !d;
    if (fresh) { list.push_back({}); d = &list.back(); memcpy(d->mac, s.mac, 6); }
    d->rssi = s.rssi;
    if (!d->name.length() || d->name.startsWith("No name")) {
      d->name = ui::ascii(nat::nameOf(s.mac));
      if (!d->name.length()) { char b[20]; snprintf(b, sizeof b, "No name (%02x%02x)", s.mac[4], s.mac[5]); d->name = b; }
    }
    const nat::Use u = s.ip ? nat::use(s.ip) : nat::Use{};
    if (d->ip != s.ip || fresh) { d->ip = s.ip; d->lastDown = u.down; d->lastUp = u.up; }
    uint32_t in = (uint32_t)u.down - d->lastDown, out = (uint32_t)u.up - d->lastUp;
    if (in > 50000000 || out > 50000000) in = out = 0;  // its counter started over
    d->lastDown = u.down;
    d->lastUp = u.up;
    d->total += in + out;
    sumAll += in + out;
    d->down = in / seconds;
    d->up = out / seconds;
    sumDown += d->down;
    sumUp += d->up;
    if (fresh) tell("joined", *d);
  }
}
// Hotels and the like answer everything with their own page until somebody logs in. A phone that joins shows that page by itself.
static void lookOutside() {
  const bool now = net::connected() && nat::up();
  if (now != wasUp) { wasUp = now; outside = UNKNOWN; askAt = millis(); }
  if (!now || asking) return;
  const uint32_t wait = outside == OPEN ? 300000 : outside == UNKNOWN ? 1500 : 10000;
  if (millis() - askAt < wait) return;
  askAt = millis();
  net::Request r;
  r.url = "http://connectivitycheck.gstatic.com/generate_204";
  r.maxBytes = 200;
  r.timeoutMs = 6000;
  asking = net::fetch(r, [](int status, const String&) {
    asking = false;
    askAt = millis();
    outside = status == 204 ? OPEN : status > 0 ? WALL : NOTHING;
  }, ME);
}
static void comeBack() {  // it was on when the power went
  static bool done = false;
  if (done || millis() < 2500) return;
  done = true;
  load();
  if (!wasOn || isOn || guest::on()) return;
  if (comebacks >= 3) { comebacks = 0; save(); ui::toast("Extender stays off: it kept restarting", col::warn, 4000); return; }
  comebacks++;
  if (open()) ui::toast("Extender is on again");
}
void poll() {
  comeBack();
  if (!isOn) return;
  if (!net::guestsOn()) { close(); return; }
  const uint32_t t = millis();
  if (comebacks && t - openedAt > 120000) { comebacks = 0; save(); }
  lookOutside();
  if (t - tickAt < 1000) return;
  const float seconds = tickAt ? (t - tickAt) / 1000.0f : 1;
  tickAt = t | 1;
  people(seconds);
  tickN++;
}
}  // namespace extender
