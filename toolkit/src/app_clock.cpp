// Clock: three faces, weather for one town, the sun and the moon, alarms, timer, stopwatch and focus rounds.
// Timers and alarms ring from any app. An alarm also wakes the device from deep sleep.
#include <esp_private/esp_clk.h>
#include <esp_sleep.h>
#include <time.h>
#include "apps.h"
#include "sky_core.h"
#include "today_core.h"

namespace {
const char* const PATH = "/clock.json";
constexpr int MAX_ALARMS = 8, MAX_TIMER = 6 * 3600;
constexpr uint32_t MAX_WATCH = 1000 * 3600000u - 1;  // 999:59:59.99. After 1193 hours millis() begins at zero again
constexpr uint16_t SKY = rgb(125, 200, 255), SUN = rgb(255, 200, 60), CLOUD = rgb(170, 182, 206);

struct Alarm { uint8_t h = 7, m = 0, days = 0; bool on = true; };  // days: bit 0 is Sunday, 0 = once
struct Place { String name; float lat = 0, lon = 0; bool f = false; };
struct Weather {
  struct Day { uint8_t wd, code, rain; int8_t hi, lo; };
  uint32_t at = 0;  // millis() of the answer, 0 = none
  float now = 0, feels = 0, wind = 0;
  uint8_t code = 0, hour0 = 0, hours = 0, days = 0;
  bool day = true;
  int8_t t[24];
  uint8_t rain[24];
  Day d[5];
};

// They outlive deep sleep and a restart, so an alarm that woke the device a little late still rings. After a power cut this memory holds
// anything, and then the second half does not fit the first.
struct Held {
  time_t t, not_;
  operator time_t() const { return not_ == ~t ? t : 0; }
  void operator=(time_t to) { t = to; not_ = ~to; }
};
RTC_NOINIT_ATTR Held dueAt, snoozeAt;
// And so does what the timer and the stopwatch show, even after a crash. All in ms; at: on the clock that goes on while it sleeps, 0 = nothing kept.
struct Kept {
  int64_t at;
  int32_t setMs, left;
  uint32_t watch, focusLeft, laps[99];
  uint8_t nLaps, part, running, swOn;
  uint32_t sum;
  uint32_t check() const { uint32_t h = 2166136261u; for (const uint8_t* p = (const uint8_t*)this; p < (const uint8_t*)&sum; p++) h = (h ^ *p) * 16777619u; return h; }
};
RTC_NOINIT_ATTR Kept kept;
int64_t sleepClock() { return esp_clk_rtc_time() / 1000; }

// ---------------------------------------------------------------- round digits
// The fonts have no big smooth ones, so these are made from lines and arcs, once per height, as a map of how much each pixel is covered.
class Digits {
 public:
  int h = 0;
  void make(int height) {
    end();
    h = height;
    w_ = lroundf(h * 0.6f);
    a_ = (uint8_t*)heap_caps_calloc(10, w_ * h, MALLOC_CAP_SPIRAM);
    if (!a_) return;
    r_ = h * 0.066f;
    const float K = 0.269f;
    to(0); arc(.5, K, .5, K, 270, 450); line(1, K, 1, 1 - K); arc(.5, 1 - K, .5, K, 90, 270); line(0, 1 - K, 0, K);
    to(1); line(.16, .19, .58, 0); line(.58, 0, .58, 1);
    to(2); arc(.5, K, .5, K, 278, 490); line(.883, .442, 0, 1); line(0, 1, 1, 1);
    to(3); arc(.5, .235, .44, .235, 285, 540); line(.36, .47, .5, .47); arc(.5, .735, .5, .265, 0, 255);
    to(4); line(.74, 0, 0, .7); line(0, .7, 1, .7); line(.74, 0, .74, 1);
    to(5); line(.9, 0, .15, 0); line(.15, 0, .075, .5); arc(.5, .69, .5, .31, 302, 598);
    to(6); six(false);
    to(7); line(0, 0, 1, 0); line(1, 0, .34, 1);
    to(8); arc(.5, .235, .43, .235, 0, 360); arc(.5, .735, .5, .265, 0, 360);
    to(9); six(true);
  }
  void end() { free(a_); a_ = nullptr; h = 0; }
  int adv(char c) const { return isdigit(c) ? w_ + gap() : lroundf(h * 0.27f); }
  int width(const String& s) const { int w = -gap(); for (char c : s) w += adv(c); return w; }
  // Digits, ':' and '.', the middle at cx
  void draw(TFT_eSprite& g, const String& s, int cx, int y, uint16_t color) const {
    uint16_t* px = (uint16_t*)g.getPointer();
    if (!a_ || !px) return;
    int x = cx - width(s) / 2, W = g.width(), H = g.height();
    for (char c : s) {
      if (isdigit(c)) {
        const uint8_t* a = a_ + (c - '0') * w_ * h;
        for (int j = 0; j < h; j++)
          for (int i = 0; i < w_; i++, a++) {
            if (!*a || x + i < 0 || x + i >= W || y + j < 0 || y + j >= H) continue;
            uint16_t& p = px[(y + j) * W + x + i];  // sprites store the bytes swapped
            uint16_t v = *a == 255 ? color : ui::blend(p >> 8 | p << 8, color, *a);
            p = v >> 8 | v << 8;
          }
      } else {
        int mx = x + (adv(c) - gap()) / 2, r = max(1, (int)lroundf(h * 0.075f));
        if (c == ':') g.fillSmoothCircle(mx, y + h * 32 / 100, r, color, col::bg);
        g.fillSmoothCircle(mx, y + h * (c == ':' ? 70 : 93) / 100, r, color, col::bg);
      }
      x += adv(c);
    }
  }
 private:
  uint8_t* a_ = nullptr;
  int w_ = 0, n_ = 0;
  float r_ = 0;
  int gap() const { return max(2, h / 9); }
  void to(int n) { n_ = n; }
  void line(float x0, float y0, float x1, float y1) {  // in units of the box that the pen's middle moves in
    float sx = w_ - 1 - 2 * r_, sy = h - 1 - 2 * r_;
    x0 = r_ + x0 * sx; x1 = r_ + x1 * sx; y0 = r_ + y0 * sy; y1 = r_ + y1 * sy;
    float dx = x1 - x0, dy = y1 - y0, l2 = max(dx * dx + dy * dy, 0.001f);
    for (int j = max(0.0f, min(y0, y1) - r_ - 1); j <= min(h - 1.0f, max(y0, y1) + r_ + 1); j++)
      for (int i = max(0.0f, min(x0, x1) - r_ - 1); i <= min(w_ - 1.0f, max(x0, x1) + r_ + 1); i++) {
        float t = constrain(((i - x0) * dx + (j - y0) * dy) / l2, 0.0f, 1.0f), ex = i - x0 - t * dx, ey = j - y0 - t * dy;
        float cover = constrain(r_ + 0.5f - sqrtf(ex * ex + ey * ey), 0.0f, 1.0f) * 255;
        uint8_t& a = a_[(n_ * h + j) * w_ + i];
        if (cover > a) a = cover;
      }
  }
  void arc(float cx, float cy, float rx, float ry, float from, float to, bool turned = false) {  // degrees, 0 = top, clockwise
    float px = NAN, py = 0;
    int n = (to - from) / 14 + 1;
    for (int k = 0; k <= n; k++) {
      float a = (from + (to - from) * k / n) * DEG_TO_RAD, x = cx + rx * sinf(a), y = cy - ry * cosf(a);
      if (turned) { x = 1 - x; y = 1 - y; }
      if (!isnan(px)) line(px, py, x, y);
      px = x;
      py = y;
    }
  }
  void six(bool turned) { arc(.5, .69, .5, .31, 0, 360, turned); arc(.86, .69, .86, .69, 270, 354, turned); }
};

// ---------------------------------------------------------------- small drawings
void ring(TFT_eSprite& g, int cx, int cy, int r, int th, float v, uint16_t c) {
  g.drawArc(cx, cy, r, r - th, 0, 360, col::panel2, col::bg);
  int w = 360 * constrain(v, 0.0f, 1.0f);
  if (w < 1) return;
  if (w >= 359) g.drawArc(cx, cy, r, r - th, 0, 360, c, col::bg);
  else g.drawArc(cx, cy, r, r - th, 180, (180 + w) % 360, c, col::bg);  // 180 is the top
  float a = w * DEG_TO_RAD, m = r - th / 2.0f;
  g.fillSmoothCircle(cx + lroundf(sinf(a) * m), cy - lroundf(cosf(a) * m), th / 2 + 1, col::text, c);
}
void bell(TFT_eSprite& g, float cx, float cy, float s, uint16_t c) {
  g.fillSmoothCircle(cx, cy - s * 0.5f, max(1.0f, s * 0.09f), c);
  g.fillSmoothCircle(cx, cy - s * 0.12f, s * 0.34f, c);
  g.fillRect(cx - s * 0.34f, cy - s * 0.12f, s * 0.68f + 1, s * 0.34f, c);
  g.fillRoundRect(cx - s * 0.5f, cy + s * 0.18f, s + 1, max(2.0f, s * 0.13f), max(1.0f, s * 0.06f), c);
  g.fillSmoothCircle(cx, cy + s * 0.4f, max(1.0f, s * 0.11f), c);
}
void cloud(TFT_eSprite& g, float cx, float cy, float s, uint16_t c) {
  g.fillSmoothCircle(cx - s * 0.3f, cy + s * 0.1f, s * 0.2f, c);
  g.fillSmoothCircle(cx - s * 0.02f, cy - s * 0.06f, s * 0.29f, c);
  g.fillSmoothCircle(cx + s * 0.3f, cy + s * 0.08f, s * 0.22f, c);
  g.fillRect(cx - s * 0.3f, cy + s * 0.08f, s * 0.6f, s * 0.22f, c);
}
// Sky for a weather code of the World Meteorological Organization, about s pixels wide
void sky(TFT_eSprite& g, int code, bool day, int cx, int cy, int s, uint16_t bg = col::bg) {
  bool clear = code <= 1, partly = code == 2, storm = code >= 95, fog = code == 45 || code == 48;
  bool snow = (code >= 71 && code <= 77) || code == 85 || code == 86, wet = !snow && !fog && code >= 51;
  if (clear || partly) {
    float x = partly ? cx + s * 0.2f : cx, y = partly ? cy - s * 0.18f : cy, r = s * (partly ? 0.2f : 0.25f);
    if (day) {
      g.fillSmoothCircle(x, y, r, SUN);
      for (int k = 0; k < 8; k++) {
        float a = k * PI / 4 + millis() % 3600000 / 9000.0f;
        g.drawWideLine(x + sinf(a) * r * 1.4f, y - cosf(a) * r * 1.4f, x + sinf(a) * r * 1.85f, y - cosf(a) * r * 1.85f, max(1.0f, s / 20.0f), SUN);
      }
    } else {
      g.fillSmoothCircle(x, y, r * 1.2f, rgb(225, 230, 250));
      g.fillSmoothCircle(x + r * 0.6f, y - r * 0.4f, r, bg, rgb(225, 230, 250));
    }
  }
  if (clear) return;
  if (fog) {
    for (int k = 0; k < 4; k++) g.drawWideLine(cx - s * (k % 2 ? 0.28f : 0.4f), cy - s * 0.24f + k * s * 0.16f, cx + s * (k % 2 ? 0.4f : 0.28f), cy - s * 0.24f + k * s * 0.16f, max(1.5f, s / 16.0f), CLOUD);
    return;
  }
  float y = partly ? cy + s * 0.08f : wet || snow || storm ? cy - s * 0.12f : cy;
  cloud(g, cx, y, s * 0.92f, code >= 3 && (storm || code == 65 || code == 82) ? rgb(120, 132, 158) : CLOUD);
  if (storm) {
    float x = cx - s * 0.02f, t = cy + s * 0.12f;
    g.fillTriangle(x + s * 0.06f, t, x - s * 0.12f, t + s * 0.2f, x + s * 0.03f, t + s * 0.2f, SUN);
    g.fillTriangle(x + s * 0.12f, t + s * 0.13f, x - s * 0.04f, t + s * 0.13f, x - s * 0.08f, t + s * 0.36f, SUN);
  } else if (wet || snow) {
    for (int k = 0; k < 3; k++) {  // drops fall, flakes fall slower
      float f = (millis() % 3600000 / (snow ? 1600.0f : 800.0f) + k * 0.37f), x = cx + (k - 1) * s * 0.24f, d = cy + s * (0.24f + 0.2f * (f - floorf(f)));
      if (snow) g.fillSmoothCircle(x, d, max(1.0f, s * 0.045f), TFT_WHITE, bg);
      else g.drawWideLine(x + s * 0.03f, d - s * 0.04f, x - s * 0.02f, d + s * 0.06f, max(1.5f, s / 18.0f), SKY);
    }
  }
}
const char* skyName(int c) {
  if (c == 0) return "Clear";
  if (c == 1) return "Mostly clear";
  if (c == 2) return "Some clouds";
  if (c == 3) return "Cloudy";
  if (c == 45 || c == 48) return "Fog";
  if (c >= 51 && c <= 57) return "Drizzle";
  if (c >= 61 && c <= 67) return c == 61 ? "Light rain" : c == 65 ? "Heavy rain" : c >= 66 ? "Icy rain" : "Rain";
  if ((c >= 71 && c <= 77) || c == 85 || c == 86) return c == 71 ? "Light snow" : c == 75 ? "Heavy snow" : "Snow";
  if (c >= 80 && c <= 82) return "Showers";
  if (c >= 95) return "Thunder";
  return "Weather";
}
const char* const DAY[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
String daysName(uint8_t d) {
  if (!d) return "Once";
  if (d == 127) return "Every day";
  if (d == 0b0111110) return "Weekdays";
  if (d == 0b1000001) return "Weekends";
  String s;
  for (int k = 1; k <= 7; k++) if (d >> (k % 7) & 1) s += String(s.length() ? " " : "") + DAY[k % 7];
  return s;
}
const uint8_t REPEATS[] = {0, 127, 0b0111110, 0b1000001, 2, 4, 8, 16, 32, 64, 1};
String hms(uint32_t s) {
  char b[16];
  if (s >= 3600) snprintf(b, sizeof b, "%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
  else snprintf(b, sizeof b, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
  return b;
}
String lapTime(uint32_t ms) { char b[8]; snprintf(b, sizeof b, ".%02u", (unsigned)(ms / 10 % 100)); return hms(ms / 1000) + b; }
String urlSafe(const String& s) {
  String o;
  char b[4];
  for (uint8_t c : s) if (isalnum(c)) o += (char)c; else { snprintf(b, sizeof b, "%%%02X", c); o += b; }
  return o;
}

struct ClockApp : App {
  ClockApp() : App("clock", "Clock", "Alarms, timers, weather", Icon::Clock, rgb(45, 212, 191)) {}
  enum Page { FACE, MENU, TIMER, WATCH, FOCUS, ALARMS, EDIT, WEATHER, TOWNS, HEAVENS } page = FACE;
  enum Ring : uint8_t { QUIET, TIMER_RING, ALARM_RING } ringing = QUIET;
  Digits font[4];
  int face = 0, tile = 0;
  bool& h24 = ui::hours24;
  bool loaded = false, unsaved = false;
  uint32_t touched = 0;
  bool demo = false;
  // timer
  int setSec = 300;
  bool running = false;
  uint32_t endAt = 0, leftMs = 300000, noteAt = 0, ringStart = 0;
  int note = 0;
  uint32_t keptAt = 0;
  // stopwatch
  bool swOn = false;
  uint32_t swStart = 0, swHeld = 0;
  std::vector<uint32_t> laps;
  int lapTop = 0;
  // focus rounds: work, break, work, break ... the 8th part is a long break
  bool fOn = false;
  int fPart = 0, fWork = 25;
  uint32_t fEnd = 0, fLeft = 25 * 60000UL;
  // alarms
  std::vector<Alarm> alarms, realAlarms;
  int aSel = 0, aTop = 0, field = 0, editing = -1;
  Alarm edit;
  uint32_t dueCheck = 0;
  bool sunrise = false, resync = false;
  // weather
  Place place, realPlace;
  Weather wx, realWx;
  std::vector<Place> towns;
  ui::List townList;
  ui::TextEntry entry;
  String query, netError;
  bool asking = false, up = false, firstTown = false;
  uint32_t upAt = 0, failedAt = 0, restMs = 0;  // restMs: ms to wait after it failed
  Page asker = WEATHER;  // where the town was asked for
  // sun and moon, worked out once a minute
  struct Heavens {
    time_t minute = -1;
    String tz, town;
    float lat = 0, lon = 0;
    bool placed = false, guessed = false, far = false;  // far: in another time zone than the clock
    almanac::Sun sun;
    almanac::Moon moon;
    int32_t longer = 0;  // seconds of day more than yesterday
    int64_t again = 0;   // the end of a polar day or night
  } sm;
  time_t demoNow = 0;

  // ---------------------------------------------------------------- saved things
  void load() {
    if (loaded) return;
    loaded = true;
    read();
    takeUp();
    keep();
    esp_register_shutdown_handler([] { clockApp()->sleeping(); });  // every restart on purpose comes past here, an update too
  }
  // Back from deep sleep or a restart: go on where it was
  void takeUp() {
    if (kept.sum != kept.check() || !kept.at) return;
    const int64_t slept = max<int64_t>(0, sleepClock() - kept.at);
    setSec = constrain(kept.setMs / 1000, 1, MAX_TIMER);
    leftMs = kept.left;
    if (kept.running) {
      const int64_t l = kept.left - slept;
      if (l < -600000) { leftMs = setSec * 1000UL; ui::toast("The timer ended while it slept", col::warn, 4000); }
      else { running = true; endAt = millis() + max<int64_t>(0, l); }
    }
    laps.assign(kept.laps, kept.laps + min<int>(kept.nLaps, 99));
    swHeld = min<int64_t>(kept.watch + (kept.swOn ? slept : 0), MAX_WATCH);
    swStart = millis();
    swOn = kept.swOn;
    fPart = kept.part % 8;
    fLeft = min(kept.focusLeft, fMs(fPart));
  }
  void keep() {
    if (demo) return;
    kept = {};
    if (running || leftMs != setSec * 1000UL || watch() || fPart || fRest() != fMs(0)) {
      kept.at = sleepClock();
      kept.setMs = setSec * 1000;
      kept.left = left();
      kept.running = running;
      kept.watch = watch();
      kept.swOn = swOn;
      kept.nLaps = laps.size();
      std::copy(laps.begin(), laps.end(), kept.laps);
      kept.part = fPart;
      kept.focusLeft = fRest();  // focus rounds wait: whoever puts it to sleep is not working with it
    }
    kept.sum = kept.check();
  }
  void sleeping() override {
    if (!loaded || demo) return;
    keep();
    if (!running) return;
    uint32_t s = left() / 1000 + 1;  // wake up to ring, or before that for an alarm
    if (dueAt) { const int32_t a = max<int32_t>(1, dueAt - time(nullptr)), m = margin(a); s = min<uint32_t>(s, a > m ? a - m : 1); }
    wakeWithin(s);
  }
  void read() {
    JsonDocument d;
    if (!store::load(PATH, d)) return;
    face = constrain(d["face"] | 0, 0, 2);
    h24 = d["h24"] | false;
    fWork = constrain(d["focus"] | 25, 5, 90);
    fLeft = fWork * 60000UL;
    for (JsonObject o : d["alarms"].as<JsonArray>()) {
      if ((int)alarms.size() == MAX_ALARMS) break;
      Alarm a;
      a.h = constrain(o["h"] | 7, 0, 23);
      a.m = constrain(o["m"] | 0, 0, 59);
      a.days = (o["days"] | 0) & 127;
      a.on = o["on"] | false;
      alarms.push_back(a);
    }
    place.name = d["town"] | "";
    place.lat = d["lat"] | 0.0f;
    place.lon = d["lon"] | 0.0f;
    place.f = d["f"] | false;
  }
  void save() {
    unsaved = false;
    if (demo) return;
    JsonDocument d;
    d["face"] = face;
    d["h24"] = h24;
    d["focus"] = fWork;
    JsonArray l = d["alarms"].to<JsonArray>();
    for (auto& a : alarms) { JsonObject o = l.add<JsonObject>(); o["h"] = a.h; o["m"] = a.m; o["days"] = a.days; o["on"] = a.on; }
    if (place.name.length()) { d["town"] = place.name; d["lat"] = place.lat; d["lon"] = place.lon; d["f"] = place.f; }
    store::save(PATH, d);
  }

  // ---------------------------------------------------------------- time helpers
  static struct tm local(time_t t) { struct tm m; localtime_r(&t, &m); return m; }
  String hm(int h, int m) const { return ui::clockText(h, m, false); }
  String hmText(int h, int m) const { return ui::clockText(h, m); }
  String whenText(time_t t) const { struct tm m = local(t); return hmText(m.tm_hour, m.tm_min); }
  Digits& digits(int h) {
    for (auto& f : font) if (f.h == h) return f;
    for (auto& f : font) if (!f.h) { f.make(h); return f; }
    font[3].make(h);
    return font[3];
  }
  uint32_t left() const { return running ? max<int32_t>(0, endAt - millis()) : leftMs; }
  uint32_t watch() const { return swHeld + (swOn ? millis() - swStart : 0); }
  uint32_t fMs(int part) const { return fWork * 60000UL / (part % 2 == 0 ? 1 : 5) * (part == 7 ? 3 : 1); }
  uint32_t fRest() const { return fOn ? max<int32_t>(0, fEnd - millis()) : fLeft; }
  static const char* fName(int part) { return part % 2 == 0 ? "Focus" : part == 7 ? "Long break" : "Break"; }

  // ---------------------------------------------------------------- alarms
  time_t nextOf(const Alarm& a, time_t now) const {
    if (!a.on) return 0;
    for (int k = 0; k < 8; k++) {
      struct tm t = local(now);
      t.tm_mday += k;
      t.tm_hour = a.h;
      t.tm_min = a.m;
      t.tm_sec = 0;
      t.tm_isdst = -1;
      time_t at = mktime(&t);
      if (at > now && (!a.days || a.days >> t.tm_wday & 1)) return at;
    }
    return 0;
  }
  time_t nextAlarm(time_t now) const {
    time_t best = snoozeAt > now ? (time_t)snoozeAt : 0;
    for (auto& a : alarms) { time_t t = nextOf(a, now); if (t && (!best || t < best)) best = t; }
    return best;
  }
  void plan() { dueAt = net::timeValid() ? nextAlarm(time(nullptr)) : 0; dueCheck = 0; }  // at once, or one that is due in the next second would be lost
  void changed() { plan(); save(); }
  bool snoozing() const { return snoozeAt > time(nullptr); }
  void noSnooze() { snoozeAt = 0; plan(); }
  // The slow clock that runs in deep sleep can be about 1 % off, so wake early and look up the real time.
  static uint32_t margin(uint32_t s) { return min<uint32_t>(25 + s / 80, 600); }
  void checkAlarms() {
    static bool first = true, armed = false;
    if (demo || (dueCheck && millis() - dueCheck < 1000)) return;
    dueCheck = millis() | 1;
    if (!net::timeValid()) return;
    time_t now = time(nullptr);
    if (dueAt && now >= dueAt) {
      bool late = now - dueAt > 600, snoozed = dueAt == snoozeAt;
      if (snoozed) snoozeAt = 0;
      bool save1 = false;
      if (!snoozed) for (auto& a : alarms) if (a.on && !a.days && nextOf(a, dueAt - 1) == dueAt) { a.on = false; save1 = true; }
      dueAt = 0;
      if (save1) save();
      if (!late) ring_(ALARM_RING);
    }
    dueAt = nextAlarm(now);
    if (first && dueAt && esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER && dueAt - now < 700) {
      sunrise = resync = true;
      openApp(id);
    }
    first = false;
    if (dueAt) {
      uint32_t s = dueAt - now, m = margin(s);
      wakeWithin(s > m ? s - m : 1);
      armed = true;
    } else if (armed) {
      wakeWithin(0);
      armed = false;
    }
  }
  bool alarmSoon() const {
    if (!dueAt || demo) return false;
    int32_t s = dueAt - time(nullptr);
    return s < (int32_t)margin(max<int32_t>(s, 0)) + 60;
  }

  // ---------------------------------------------------------------- ringing
  void ring_(Ring what) {
    endDemo();
    ringing = what;
    ringStart = millis();
    noteAt = note = 0;
    if (what == TIMER_RING) page = TIMER;
    else page = FACE;
    entry = ui::TextEntry();
    if (!isOpen(this)) openApp(id);
    noteActivity();
    JsonDocument d;
    d["event"] = id;
    d["ringing"] = what == TIMER_RING ? "timer" : "alarm";
    cmd::event(d);
  }
  void hush() {
    if (!ringing) return;
    ringing = QUIET;
    sunrise = false;
    sfx::stop();
    leds::off();
    touched = millis();
  }
  void snooze() {
    hush();
    snoozeAt = time(nullptr) + 9 * 60;
    dueCheck = 0;
    ui::toast("Rings again at " + whenText(snoozeAt), color, 2500);
  }
  void background() override {
    load();
    if (millis() - keptAt >= 500) { keptAt = millis(); keep(); }
    if (running && !demo && (int32_t)(millis() - endAt) >= 0) {
      running = false;
      leftMs = setSec * 1000UL;
      keep();  // before anything that could crash, or it would ring and crash again after every start
      ring_(TIMER_RING);
    }
    if (swOn && !demo && watch() >= MAX_WATCH) { swHeld = MAX_WATCH; swOn = false; }
    if (fOn && !demo && (int32_t)(millis() - fEnd) >= 0) {
      fPart = (fPart + 1) % 8;
      fEnd = millis() + fMs(fPart);
      bool rest = fPart % 2;
      sfx::tone(rest ? 880 : 660, 140);
      sfx::tone(rest ? 660 : 880, 260);
      noteActivity();
      ui::toast(rest ? "Break: " + String(fMs(fPart) / 60000) + (fMs(fPart) < 120000 ? " minute" : " minutes") : String("Back to work"), rest ? col::good : col::warn, 5000);
      JsonDocument d;
      d["event"] = id;
      d["focus"] = fName(fPart);
      cmd::event(d);
    }
    if (demo && dueAt && time(nullptr) >= dueAt) endDemo();  // a real alarm goes first
    checkAlarms();
    if (!ringing || demo) return;
    noteActivity();
    uint32_t since = millis() - ringStart;
    if (since > (ringing == ALARM_RING ? 180000u : 60000u)) {
      if (ringing == ALARM_RING) snooze(); else hush();
      return;
    }
    if (ringing == TIMER_RING) {
      if (!noteAt || millis() - noteAt > 900) {
        noteAt = millis() | 1;
        for (int i = 0; i < 3; i++) { sfx::tone(1760, 90); sfx::tone(0, 60); }
      }
      bool on = millis() / 150 % 2;
      leds::fill(on ? 255 : 0, on ? 80 : 0, 0);
    } else {
      static const uint16_t TUNE[] = {523, 659, 784, 1047, 784, 659, 0, 0};  // starts softly and gets louder
      if (!noteAt || millis() - noteAt > 230) {
        noteAt = millis() | 1;
        uint16_t f = TUNE[note++ % 8];
        if (f) sfx::tone(f, 210, constrain(0.3f + since / 25000.0f, 0.3f, 1.0f));
      }
      int v = 90 + 80 * sinf(millis() % 3600000 / 400.0f);
      for (int i = 0; i < LED_COUNT; i++) leds::set(i, 85 + v, (85 + v) * 6 / 10, v / 3);
    }
    leds::show();
  }
  // A forgotten stopwatch keeps it awake for an hour, then it goes on counting while it sleeps
  bool busy() override { return !demo && (running || ringing || (swOn && millis() - swStart < 3600000) || fOn || alarmSoon()); }

  // ---------------------------------------------------------------- internet: the time, a town, the weather
  bool stale() const { return place.name.length() && (!wx.at || millis() - wx.at > 30 * 60000UL); }
  void online() {
    if (demo) return;
    bool want = query.length() || stale() || !net::timeValid() || resync;
    if (!want || !settings.ssid.length() || millis() - failedAt < restMs) {
      if (up && !asking && millis() - upAt > 6000) { net::off(); up = false; }
      return;
    }
    if (!up) { net::connect(); up = true; upAt = millis(); }
    if (!net::connected()) {
      if (millis() - upAt > 20000) fail("No Wi-Fi in reach");
      return;
    }
    if (resync && millis() - upAt > 6000) resync = false;  // joining asks for the time by itself
    if (asking) return;
    if (query.length()) findTown();
    else if (stale()) askWeather();
  }
  void townFailed() {
    if (!firstTown) return;
    firstTown = false;
    JsonDocument e;
    e["event"] = id;
    e["error"] = netError;
    cmd::event(e);
  }
  void fail(const char* why) {
    netError = why;
    townFailed();
    query = "";
    resync = false;
    failedAt = millis(), restMs = 60000;
    if (up) { net::off(); up = false; }
  }
  void findTown() {
    net::Request r;
    r.url = "https://geocoding-api.open-meteo.com/v1/search?count=8&language=en&format=json&name=" + urlSafe(query);
    r.maxBytes = 16000;
    asking = net::fetch(r, [this](int status, const String& body) {
      asking = false;
      query = "";
      JsonDocument d;
      if (status != 200 || deserializeJson(d, body)) { netError = "The town search did not answer"; townFailed(); return; }
      towns.clear();
      townList.clear();
      for (JsonObject o : d["results"].as<JsonArray>()) {
        Place p;
        p.name = ui::ascii(o["name"] | "?").substring(0, 40);
        p.lat = o["latitude"] | 0.0f;
        p.lon = o["longitude"] | 0.0f;
        String cc = o["country_code"] | "";
        p.f = cc == "US";
        String where = o["admin1"] | "";
        townList.add(p.name, ui::ascii((where.length() && where != p.name ? where.substring(0, 18) + ", " : String()) + cc.substring(0, 2)));
        towns.push_back(p);
      }
      JsonDocument e;
      e["event"] = id;
      if (firstTown && !towns.empty()) { choose(0); e["town"] = place.name; e["lat"] = place.lat; e["lon"] = place.lon; }
      else if (towns.empty()) { netError = "No town with that name"; e["error"] = netError; }
      if (firstTown) cmd::event(e);
      firstTown = false;
    }, this);
  }
  void choose(int i) {
    if (i < 0 || i >= (int)towns.size()) return;
    place = towns[i];
    towns.clear();
    wx.at = 0;
    restMs = 0;
    page = asker;
    save();
  }
  void askWeather() {
    net::Request r;
    r.url = "https://api.open-meteo.com/v1/forecast?latitude=" + String(place.lat, 2) + "&longitude=" + String(place.lon, 2) +
            "&current=temperature_2m,apparent_temperature,weather_code,is_day,wind_speed_10m&hourly=temperature_2m,precipitation_probability&forecast_hours=24"
            "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max&forecast_days=5&timezone=auto";
    r.maxBytes = 16000;
    asking = net::fetch(r, [this](int status, const String& body) {
      asking = false;
      JsonDocument d;
      if (status != 200 || deserializeJson(d, body) || !d["current"].is<JsonObject>()) {
        netError = "The weather service did not answer";
        failedAt = millis(), restMs = 120000;
        return;
      }
      readWeather(d);
      netError = "";
      JsonDocument e;
      e["event"] = id;
      weatherJson(e["weather"].to<JsonObject>());
      cmd::event(e);
    }, this);
  }
  static int8_t deg(JsonVariantConst v) { return constrain(lroundf(v | 0.0f), -99L, 99L); }
  void readWeather(JsonDocument& d) {
    Weather w;
    JsonObject c = d["current"];
    w.now = c["temperature_2m"] | 0.0f;
    w.feels = c["apparent_temperature"] | 0.0f;
    w.wind = c["wind_speed_10m"] | 0.0f;
    w.code = c["weather_code"] | 0;
    w.day = (c["is_day"] | 1) != 0;
    JsonArray t = d["hourly"]["temperature_2m"], r = d["hourly"]["precipitation_probability"];
    w.hours = min<size_t>(24, t.size());
    for (int i = 0; i < w.hours; i++) { w.t[i] = deg(t[i]); w.rain[i] = constrain(r[i] | 0, 0, 100); }
    w.hour0 = String(d["hourly"]["time"][0] | "0000-00-00T00:00").substring(11, 13).toInt() % 24;
    JsonObject q = d["daily"];
    w.days = min<size_t>(5, q["weather_code"].size());
    for (int i = 0; i < w.days; i++) {
      struct tm m = {};
      sscanf(q["time"][i] | "", "%d-%d-%d", &m.tm_year, &m.tm_mon, &m.tm_mday);
      m.tm_year -= 1900;
      m.tm_mon--;
      m.tm_hour = 12;
      mktime(&m);
      w.d[i] = {(uint8_t)(m.tm_wday % 7), (uint8_t)(q["weather_code"][i] | 0), (uint8_t)constrain(q["precipitation_probability_max"][i] | 0, 0, 100), deg(q["temperature_2m_max"][i]), deg(q["temperature_2m_min"][i])};
    }
    w.at = millis() ? millis() : UINT32_MAX;  // 0 is none. Never one from the next millisecond: that would be the oldest there is, and it would ask again
    wx = w;
  }
  int temp(float c) const { return lroundf(place.f ? c * 1.8f + 32 : c); }
  void weatherJson(JsonObject o) const {
    o["town"] = place.name;
    if (!wx.at) return;
    o["temp"] = temp(wx.now);
    o["feels"] = temp(wx.feels);
    o["unit"] = place.f ? "F" : "C";
    o["sky"] = skyName(wx.code);
    o["windKmh"] = lroundf(wx.wind);
    for (int i = 0; i < wx.days; i++) { JsonObject d = o["days"].add<JsonObject>(); d["day"] = DAY[wx.d[i].wd]; d["sky"] = skyName(wx.d[i].code); d["high"] = temp(wx.d[i].hi); d["low"] = temp(wx.d[i].lo); d["rain"] = wx.d[i].rain; }
    o["minutesOld"] = max<int32_t>(0, millis() - wx.at) / 60000;
  }

  // ---------------------------------------------------------------- coming and going
  void enter() override {
    load();
    touched = millis();
    netError = "";
    restMs = 0;
    lapTop = 0;
    if (!ringing && !demo) page = want >= 0 ? (Page)want : running ? TIMER : swOn ? WATCH : fOn ? FOCUS : FACE;
    want = -1;
  }
  void exit() override {
    hush();
    endDemo();
    if (unsaved) save();
    entry = ui::TextEntry();
    net::cancel(this);
    asking = false;
    query = "";
    firstTown = false;
    towns.clear();
    townList.clear();
    if (up) { net::off(); up = false; }
    for (auto& f : font) f.end();
    leds::off();
  }
  int want = -1;
  void startAt(const char* p) override {
    static const struct { const char* name; Page page; } P[] = {{"face", FACE}, {"timer", TIMER}, {"stopwatch", WATCH}, {"focus", FOCUS}, {"alarms", ALARMS}, {"sun", HEAVENS}};
    for (auto& x : P) if (!strcmp(p, x.name)) want = x.page;
  }
  void show(Page p) { endDemo(); touched = millis(); if (isOpen(this)) page = p; else { want = p; openApp(id); } noteActivity(); }
  bool keepAwake() override { return page == FACE && power.usb; }
  bool still() const { return page == FACE && !ringing && millis() - touched > 6000; }  // nobody touched it: only the clock
  int fps() override { return page == HEAVENS ? 10 : page == FACE && face != 1 && !ringing ? 10 : 20; }

  void loop(const Input& in) override {
    if (in.any()) touched = millis();
    if (demo) { if (in.any()) { endDemo(); page = MENU; } return; }
    if (ringing) {
      if (ringing == ALARM_RING && in.turn) snooze();
      else if (in.any()) hush();
      return;
    }
    if (entry.handle(in)) return;
    online();
    if (in.back) { back(); return; }
    switch (page) {
      case FACE:
        if (in.turn) { face = ((face + in.turn) % 3 + 3) % 3; unsaved = true; sfx::tick(); }
        if (in.click) { page = MENU; sfx::tick(); }
        if (in.hold && snoozing()) { noSnooze(); sfx::ok(); ui::toast("No more ringing", color); }
        if (sunrise) {  // the last minutes before the alarm that woke it
          int32_t s = dueAt - time(nullptr);
          float v = constrain(1 - s / 300.0f, 0.03f, 1.0f);
          leds::fill(255 * v, 110 * v * v, 20 * v * v * v);
          leds::show();
        }
        break;
      case MENU:
        if (in.turn) { int was = tile; tile = constrain(tile + in.turn, 0, 5); if (tile != was) sfx::tick(); }
        if (in.click) {
          sfx::tick();
          if (tile == 5) { h24 = !h24; unsaved = true; }
          else page = (Page)(tile == 4 ? WEATHER : TIMER + tile);
        }
        break;
      case TIMER: timerLoop(in); break;
      case WATCH: watchLoop(in); break;
      case FOCUS: focusLoop(in); break;
      case ALARMS: alarmsLoop(in); break;
      case EDIT: editLoop(in); break;
      case WEATHER:
        if (in.click) askTown();
        if (in.hold && place.name.length()) { place.f = !place.f; unsaved = true; }
        if (in.turn) { page = HEAVENS; sfx::tick(); }
        break;
      case HEAVENS:
        if (in.click) askTown();
        if (in.turn) { page = WEATHER; sfx::tick(); }
        break;
      case TOWNS: {
        int c = townList.handle(in);
        if (c >= 0) choose(c);
        if (in.click && towns.empty() && !asking && !query.length()) askTown();
        break;
      }
    }
  }
  void back() {
    leds::off();
    sunrise = false;
    if (page == FACE) goHome();
    else if (page == MENU) page = FACE;
    else if (page == TOWNS) { page = asker; query = ""; }
    else if (page == EDIT) { if (field) field--; else page = ALARMS; }
    else page = MENU;
  }
  void askTown() {
    if (!settings.ssid.length()) { ui::toast("Join a network in the Wi-Fi app first", col::warn, 2500); return; }
    const Page from = page == TOWNS ? asker : page;
    entry.open("Which town?", "", 40, [this, from](const String& s) { if (s.length()) { search(s, false); asker = from; } });
  }
  void search(const String& s, bool takeFirst) {
    query = s;
    firstTown = takeFirst;
    asker = WEATHER;
    netError = "";
    restMs = 0;
    towns.clear();
    townList.clear();
    page = TOWNS;
  }

  static int step(int v, int turns, int lo, int hi) {  // small steps when short, bigger when long
    for (int i = 0; i < abs(turns); i++) {
      int s = turns > 0 ? v : v - 1;
      v += (turns > 0 ? 1 : -1) * (s < 60 ? 10 : s < 600 ? 60 : 300);
    }
    return constrain(v, lo, hi);
  }
  void ringLeds(float v, uint16_t c) {
    for (int i = 0; i < LED_COUNT; i++) {
      float k = constrain(v * LED_COUNT - i, 0.0f, 1.0f);
      leds::set(i, ((c >> 11) << 3) * k, ((c >> 5 & 63) << 2) * k, ((c & 31) << 3) * k);
    }
    leds::show();
  }
  void startTimer(int s) { setSec = s; leftMs = s * 1000UL; endAt = millis() + leftMs; running = true; }
  void timerLoop(const Input& in) {
    if (in.turn && !running) {
      setSec = step(setSec, in.turn, 10, MAX_TIMER);
      leftMs = setSec * 1000UL;
      sfx::tick();
    } else if (in.turn) {  // a minute more or less while it runs
      int32_t l = constrain((int32_t)left() + in.turn * 60000, 1000, MAX_TIMER * 1000);
      endAt = millis() + l;
      setSec = max(setSec, (int)(l + 999) / 1000);
      sfx::tick();
    }
    if (in.click) {
      if (running) { leftMs = left(); running = false; sfx::tick(); }
      else { endAt = millis() + leftMs; running = true; sfx::ok(); }
    }
    if (in.hold) { running = false; leftMs = setSec * 1000UL; sfx::tick(); }
    ringLeds(left() / (setSec * 1000.0f), running ? col::good : col::bg);
  }
  void lap() { if (swOn && laps.size() < 99 && (laps.empty() || watch() - laps.back() > 300)) { laps.push_back(watch()); lapTop = 0; sfx::tick(); } }
  void swStartStop() { if (swOn) { swHeld = watch(); swOn = false; } else { swStart = millis(); swOn = true; } sfx::tick(); }
  void swReset() { swOn = false; swHeld = 0; laps.clear(); lapTop = 0; sfx::tick(); }
  void watchLoop(const Input& in) {
    if (in.click) swStartStop();
    if (in.turn && swOn) lap();
    else if (in.turn) lapTop = constrain(lapTop + in.turn, 0, max(0, (int)laps.size() - 4));
    if (in.hold) swReset();
    if (swOn) { leds::fill(0, 0, 0); leds::set(watch() / 125 % 8, 20, 200, 170); leds::show(); }
    else leds::off();
  }
  void fStartStop() { if (fOn) { fLeft = fRest(); fOn = false; } else { fEnd = millis() + fLeft; fOn = true; } }
  void fSkip() { fPart = (fPart + 1) % 8; fLeft = fMs(fPart); fEnd = millis() + fLeft; }
  void focusLoop(const Input& in) {
    if (in.turn && !fOn && fLeft == fMs(fPart)) {
      fWork = constrain(fWork + in.turn * 5, 5, 90);
      fLeft = fMs(fPart);
      unsaved = true;
      sfx::tick();
    }
    if (in.click) { fStartStop(); fOn ? sfx::ok() : sfx::tick(); }
    if (in.hold) { fSkip(); sfx::tick(); }
    ringLeds(fRest() / (float)fMs(fPart), !fOn ? col::bg : fPart % 2 ? col::good : rgb(255, 90, 60));
  }

  void alarmsLoop(const Input& in) {
    int n = alarms.size() + ((int)alarms.size() < MAX_ALARMS);
    if (in.turn) { int was = aSel; aSel = constrain(aSel + in.turn, 0, n - 1); if (was != aSel) sfx::tick(); }
    bool isNew = aSel >= (int)alarms.size();
    if ((in.click && isNew) || (in.hold && !isNew)) {
      editing = isNew ? -1 : aSel;
      edit = isNew ? Alarm() : alarms[aSel];
      field = 0;
      page = EDIT;
      sfx::tick();
    } else if (in.click) {
      alarms[aSel].on = !alarms[aSel].on;
      if (!alarms[aSel].on) noSnooze();
      sfx::tick();
      changed();
      if (alarms[aSel].on) sayWhen(alarms[aSel]);
    }
  }
  void sayWhen(const Alarm& a) {
    if (!net::timeValid()) { ui::toast("Set the clock first, in Settings", col::warn, 2500); return; }
    int m = (nextOf(a, time(nullptr)) - time(nullptr) + 30) / 60;
    ui::toast("Rings in " + (m >= 1440 ? String(m / 1440) + " d " : String()) + (m >= 60 ? String(m / 60 % 24) + " h " : String()) + String(m % 60) + " min", col::good, 2200);
  }
  void editLoop(const Input& in) {
    static uint32_t turned = 0;
    if (in.turn) {
      int fast = millis() - turned < 60 ? 3 : 1;  // spin fast to skip ahead
      turned = millis();
      if (field == 0) edit.h = ((edit.h + in.turn) % 24 + 24) % 24;
      if (field == 1) edit.m = ((edit.m + in.turn * fast) % 60 + 60) % 60;
      if (field == 2) {
        int n = sizeof REPEATS, i = 0;
        for (int k = 0; k < n; k++) if (REPEATS[k] == edit.days) i = k;
        edit.days = REPEATS[((i + in.turn) % n + n) % n];
      }
      sfx::tick();
    }
    if (in.hold && editing >= 0) {
      alarms.erase(alarms.begin() + editing);
      noSnooze();
      aSel = max(0, editing - 1);
      page = ALARMS;
      ui::toast("Alarm removed", col::warn);
      changed();
    } else if (in.click) {
      if (field < 2) { field++; sfx::tick(); return; }
      edit.on = true;
      if (editing < 0) { alarms.push_back(edit); aSel = alarms.size() - 1; } else alarms[editing] = edit;
      page = ALARMS;
      sfx::ok();
      changed();
      sayWhen(edit);
    }
  }

  // ---------------------------------------------------------------- drawing
  // "41" with a small ring for the degrees. x is the left or right end.
  int degText(TFT_eSprite& g, int v, int x, int y, uint16_t c, int size = 1, ui::Align al = ui::L) {
    int w = ui::textW(g, String(v), size), r = size >= 3 ? 3 : 2;
    if (al == ui::R) x -= w + 2 * r + 2;
    ui::text(g, String(v), x, y, c, size);
    g.drawCircle(x + w + r + 1, y + (size == 1 ? 4 : 5), r, c);
    return w + 2 * r + 2;
  }
  // Weather and the next alarm in one line, in the middle around cx
  void extras(TFT_eSprite& g, int cx, int y, int room = SCREEN_W - 16) {
    String t = temp1(), al = due() ? whenText(due()) : String();
    const bool w = recent();
    String in = demo ? String("71 F") : roomGlance(true);  // a sensor in here
    auto width = [&] { return (w ? 30 + ui::textW(g, t) + 6 : 0) + (al.length() ? 18 + ui::textW(g, al) : 0) + (in.length() ? 19 + ui::textW(g, in) : 0) + 22 * max(0, (int)w + (al.length() > 0) + (in.length() > 0) - 1); };
    if (width() > room) in = "";
    int x = cx - width() / 2;
    if (in.length()) {
      ui::icon(g, Icon::Home, x + 7, y + 7, 14, col::dim, col::bg);
      x += 19 + ui::text(g, in, x + 19, y, col::text) + 22;
    }
    if (w) {
      sky(g, wx.code, wx.day, x + 10, y + 8, 24);
      x += 30;
      x += degText(g, temp(wx.now), x, y, col::text) + (al.length() ? 22 : 0);
    }
    if (al.length()) { bell(g, x + 6, y + 8, 13, snoozeAt && due() == snoozeAt ? col::warn : color); ui::text(g, al, x + 18, y, col::dim); }
  }
  // Weather that is hours old says nothing about now
  bool recent() const { return wx.at && millis() - wx.at < 3 * 3600000UL; }
  String temp1() const { return String(temp(wx.now)); }

  void noClock(TFT_eSprite& g) {
    if (up) { ui::spinner(g, SCREEN_W / 2, 62, 12, color); ui::text(g, "Getting the time over Wi-Fi", SCREEN_W / 2, 92, col::text, 1, ui::C); }
    else ui::message(g, "The clock is not set", settings.ssid.length() ? "No Wi-Fi in reach right now.\nThe PC app can set it too." : "Join a network in the Wi-Fi app,\nor open the PC app once.", color);
  }
  void faceDraw(TFT_eSprite& g) {
    bool bare = still();
    if (!bare) { ui::header(g, title, color); snoozing() && !demo ? ui::footer(g, "Face", "Menu", "Back", "Stop snooze") : ui::footer(g, "Other face", "Timer, alarms"); }
    if (!net::timeValid()) { noClock(g); return; }
    time_t now = time(nullptr);
    struct tm t = local(now);
    char b[40];
    String tm_ = hm(t.tm_hour, t.tm_min);
    if (face == 0) {
      int h = bare ? 88 : 64, y = bare ? 22 : 31;
      Digits& f = digits(h);
      int shift = h24 ? 0 : -12;
      f.draw(g, tm_, SCREEN_W / 2 + shift, y, col::text);
      if (!h24) ui::text(g, t.tm_hour < 12 ? "AM" : "PM", SCREEN_W / 2 + shift + f.width(tm_) / 2 + 8, y + h - 16, color, 2);
      strftime(b, sizeof b, "%A, %B ", &t);
      ui::text(g, String(b) + String(t.tm_mday), SCREEN_W / 2, bare ? 122 : 102, col::text, 2, ui::C);
      extras(g, SCREEN_W / 2, bare ? 143 : 130);
      if (bare) edge(g, (t.tm_sec + sub()) / 60);
      return;
    }
    if (face == 1) {
      int cx = 88, cy = bare ? 85 : 88, r = bare ? 76 : 60;
      g.fillSmoothCircle(cx, cy, r, col::panel, col::bg);
      for (int k = 0; k < 60; k++) {
        float a = k * TWO_PI / 60, s = sinf(a), c = cosf(a);
        if (k % 5) { if (bare) g.drawPixel(cx + lroundf(s * (r - 5)), cy - lroundf(c * (r - 5)), col::dim); }
        else g.drawWideLine(cx + s * (r - 4), cy - c * (r - 4), cx + s * (r - (k % 15 ? 9 : 13)), cy - c * (r - (k % 15 ? 9 : 13)), k % 15 ? 2 : 3, k % 15 ? col::dim : col::text, col::panel);
      }
      float s = t.tm_sec + sub(), m = t.tm_min + s / 60, h = t.tm_hour % 12 + m / 60;
      hand(g, cx, cy, h / 12, r * 0.5f, 6, col::text);
      hand(g, cx, cy, m / 60, r * 0.76f, 4, col::text);
      hand(g, cx, cy, s / 60, r * 0.84f, 2, color);
      g.fillSmoothCircle(cx, cy, 5, color, col::text);
      g.fillSmoothCircle(cx, cy, 2, col::bg, color);
      int x = 236, y = bare ? 26 : 34;
      strftime(b, sizeof b, "%A", &t);
      ui::text(g, b, x, y, color, 2, ui::C);
      strftime(b, sizeof b, "%b ", &t);
      ui::text(g, String(b) + String(t.tm_mday), x, y + 20, col::text, 3, ui::C);
      if (recent()) { sky(g, wx.code, wx.day, x - 24, y + 66, 36); degText(g, temp(wx.now), x + 4, y + 56, col::text, 3); }
      else ui::text(g, hmText(t.tm_hour, t.tm_min), x, y + 58, col::dim, 1, ui::C);
      if (due()) { String al = whenText(due()); int w = ui::textW(g, al) + 18; bell(g, x - w / 2 + 6, y + 99, 13, color); ui::text(g, al, x - w / 2 + 18, y + 91, col::dim); }
      return;
    }
    // two cards, like the old flip clocks
    int ch = bare ? 104 : 80, cw = bare ? 136 : 112, y = bare ? 14 : 31, hd = bare ? 74 : 56, h = h24 ? t.tm_hour : t.tm_hour % 12 ? t.tm_hour % 12 : 12;
    Digits& f = digits(hd);
    for (int k = 0; k < 2; k++) {
      int x = SCREEN_W / 2 + (k ? 5 : -5 - cw);
      g.fillSmoothRoundRect(x, y, cw, ch, 10, col::panel2, col::bg);
      g.fillRect(x, y + ch / 2, cw, ch / 4, col::panel);
      g.fillSmoothRoundRect(x, y + ch / 2, cw, ch / 2, 10, col::panel, col::bg);
      g.fillRect(x, y + ch / 2, cw, 12, col::panel);
      snprintf(b, sizeof b, k || h24 ? "%02d" : "%d", k ? t.tm_min : h);
      f.draw(g, b, x + cw / 2, y + (ch - hd) / 2, col::text);
      g.fillRect(x, y + ch / 2 - 1, cw, 2, col::bg);
      g.fillRect(x, y + ch / 2 - 5, 3, 10, color);
      g.fillRect(x + cw - 3, y + ch / 2 - 5, 3, 10, color);
      if (!k && !h24) ui::text(g, t.tm_hour < 12 ? "AM" : "PM", x + 8, y + ch - 13, col::dim, 0);
    }
    strftime(b, sizeof b, "%a, %b ", &t);
    int yb = bare ? 132 : 122;
    bool more = recent() || due() || roomGlance(true).length();
    ui::text(g, String(b) + String(t.tm_mday), more ? SCREEN_W / 2 - 74 : SCREEN_W / 2, yb, col::text, 2, ui::C);
    if (more) extras(g, SCREEN_W / 2 + 68, yb, 176);
    if (bare) edge(g, (t.tm_sec + sub()) / 60);
  }
  // Part of a second since the last full one, so that seconds move smoothly
  static float sub() {
    static time_t s = 0;
    static uint32_t at = 0;
    time_t now = time(nullptr);
    if (now != s) { s = now; at = millis(); }
    return min(0.99f, (millis() - at) / 1000.0f);
  }
  static void hand(TFT_eSprite& g, int cx, int cy, float turn, float len, float w, uint16_t c) {
    float a = turn * TWO_PI, s = sinf(a), k = cosf(a);
    g.drawWideLine(cx - s * len * 0.14f, cy + k * len * 0.14f, cx + s * len, cy - k * len, w, c);
  }
  // Seconds run around the screen, once a minute, from the top middle
  void edge(TFT_eSprite& g, float v) {
    const int W = SCREEN_W - 1, H = SCREEN_H - 1;
    int left = v * 2 * (W + H), run[] = {W / 2, H, W, H, W / 2};
    for (int k = 0; k < 5 && left > 0; k++) {
      int n = min(left, run[k]);
      left -= n;
      if (k == 0) g.fillRect(W / 2, 0, n, 3, color);
      if (k == 1) g.fillRect(W - 2, 0, 3, n, color);
      if (k == 2) g.fillRect(W - n, H - 2, n + 1, 3, color);
      if (k == 3) g.fillRect(0, H - n, 3, n + 1, color);
      if (k == 4) g.fillRect(0, 0, n, 3, color);
    }
  }

  void menuDraw(TFT_eSprite& g) {
    ui::header(g, title, color);
    static const char* const NAMES[] = {"Timer", "Stopwatch", "Focus", "Alarms", "Weather", "Time format"};
    for (int k = 0; k < 6; k++) {
      int w = 98, h = 58, x = 8 + k % 3 * 103, y = 29 + k / 3 * 62, ix = x + 19, iy = y + 21;
      bool on = k == tile;
      uint16_t bg = on ? ui::blend(col::panel, color, 70) : col::panel, c = on ? color : col::dim;
      g.fillRoundRect(x, y, w, h, 7, bg);
      if (on) g.drawRoundRect(x, y, w, h, 7, color);
      String v;
      if (k == 0) {
        g.drawArc(ix, iy, 11, 8, 0, 360, ui::blend(bg, c, 90), bg);
        g.drawArc(ix, iy, 11, 8, 180, (180 + (int)(running ? 359 * (left() / (setSec * 1000.0f)) : 240)) % 360, c, bg);
        v = running ? hms((left() + 999) / 1000) : hms(setSec);
      } else if (k == 1) {
        ui::icon(g, Icon::Watch, ix, iy, 24, c, bg);
        v = watch() ? hms(watch() / 1000) : String("0:00");
      } else if (k == 2) {
        for (int i = 0; i < 4; i++) g.fillSmoothCircle(ix - 6 + i % 2 * 12, iy - 6 + i / 2 * 12, 4, i * 2 < fPart || (fOn && i * 2 == fPart) ? c : ui::blend(bg, c, 90), bg);
        v = fOn ? hms((fRest() + 999) / 1000) : String(fWork) + " min";
      } else if (k == 3) {
        bell(g, ix, iy + 1, 22, c);
        v = due() ? whenText(due()) : String("none");
      } else if (k == 4) {
        if (wx.at) sky(g, wx.code, wx.day, ix + 1, iy, 30, bg); else cloud(g, ix, iy, 24, c);
        v = wx.at ? String() : place.name.length() ? place.name : String("off");
        if (wx.at) degText(g, temp(wx.now), x + w - 8, y + 12, on ? col::text : col::dim, 1, ui::R);
      } else {
        ui::text(g, h24 ? "24" : "12", ix, iy - 10, c, 3, ui::C);
        v = h24 ? "hours" : "am, pm";
      }
      ui::text(g, ui::fit(g, v, w - 38, 1), x + w - 8, y + 12, on ? col::text : col::dim, 1, ui::R);
      ui::text(g, NAMES[k], x + 9, y + h - 21, col::text, 1);
    }
    ui::footer(g, "Choose", tile == 5 ? "Change" : "Open");
  }

  void ringBig(TFT_eSprite& g, float v, uint16_t c, const String& s, const String& under) {
    ring(g, 82, 88, 58, 9, v, c);
    Digits& f = digits(s.length() > 5 ? 22 : 28);
    f.draw(g, s, 82, 88 - f.h / 2 - 3, col::text);
    ui::text(g, under, 82, 108, col::dim, 1, ui::C);
  }
  void timerDraw(TFT_eSprite& g) {
    ui::header(g, "Timer", color);
    uint32_t l = left();
    bool fresh = !running && l == setSec * 1000UL;
    ringBig(g, l / (setSec * 1000.0f), running ? col::good : color, hms((l + 999) / 1000), running ? "left" : fresh ? "ready" : "paused");
    const int x = 162;
    if (running) {
      ui::text(g, "Running", x, 38, col::good, 2);
      if (net::timeValid()) { ui::text(g, "Rings at", x, 64, col::dim); ui::text(g, whenText(time(nullptr) + l / 1000), x, 80, col::text, 3); }
      ui::text(g, "Keeps going in other", x, 114, col::dim);
      ui::text(g, "apps too", x, 130, col::dim);
    } else {
      ui::text(g, fresh ? "How long?" : "Paused", x, 38, fresh ? col::text : col::warn, 2);
      ui::text(g, fresh ? "Turn the knob to set it," : "Press to go on.", x, 66, col::dim);
      ui::text(g, fresh ? "press to start." : "Hold to start over.", x, 83, col::dim);
      if (settings.volume == 0) { ui::text(g, "The sound is off, so", x, 114, col::warn); ui::text(g, "only lights will blink.", x, 130, col::warn); }
    }
    ui::footer(g, running ? "+/- 1 min" : fresh ? "Set time" : "", running ? "Pause" : "Start", "Back", fresh && !running ? "" : "Reset");
  }
  void watchDraw(TFT_eSprite& g) {
    ui::header(g, "Stopwatch", color);
    String s = lapTime(watch());
    int n = laps.size();
    digits(40).draw(g, s, SCREEN_W / 2, n ? 32 : 54, swOn ? col::text : watch() ? col::warn : col::dim);
    if (!n) ui::text(g, swOn ? "Turn the knob for a lap" : watch() ? "Stopped" : "Press to start", SCREEN_W / 2, 112, col::dim, 1, ui::C);
    uint32_t best = UINT32_MAX, worst = 0;
    for (int i = 0; i < n; i++) { uint32_t d = laps[i] - (i ? laps[i - 1] : 0); best = min(best, d); worst = max(worst, d); }
    for (int k = 0; k < 4; k++) {
      int i = n - 1 - k - lapTop, y = 79 + k * 18;
      if (i < 0) break;
      uint32_t d = laps[i] - (i ? laps[i - 1] : 0);
      uint16_t c = n < 3 ? col::text : d == best ? col::good : d == worst ? col::bad : col::text;
      ui::text(g, "Lap " + String(i + 1), 12, y, col::dim);
      ui::bar(g, 70, y + 5, 92, 7, worst ? d / (float)worst : 0, n < 3 ? color : ui::blend(col::panel2, c == col::text ? color : c, 220));
      ui::text(g, lapTime(d), 234, y, c, 1, ui::R);
      ui::text(g, lapTime(laps[i]), SCREEN_W - 12, y, col::dim, 1, ui::R);
    }
    ui::footer(g, swOn ? "Lap" : n > 4 ? "Look" : "", swOn ? "Stop" : "Start", "Back", watch() ? "Reset" : "");
  }
  void focusDraw(TFT_eSprite& g) {
    ui::header(g, "Focus rounds", color);
    bool rest = fPart % 2, fresh = !fOn && fLeft == fMs(fPart);
    uint16_t c = rest ? col::good : rgb(255, 110, 80);
    ringBig(g, fRest() / (float)fMs(fPart), c, hms((fRest() + 999) / 1000), fOn ? "left" : fresh ? "ready" : "paused");
    const int x = 162;
    ui::text(g, fName(fPart), x, 34, c, 2);
    ui::text(g, rest ? "Get up, look outside." : "One task, no phone.", x, 56, col::text);
    for (int k = 0; k < 4; k++) {
      uint16_t f = k * 2 < fPart ? c : k * 2 == fPart ? ui::blend(col::panel2, c, fOn ? 128 + 100 * sinf(millis() % 3600000 / 500.0f) : 120) : col::panel2;
      g.fillSmoothCircle(x + 8 + k * 26, 90, 8, f, col::bg);
    }
    ui::text(g, "Round " + String(fPart / 2 + 1) + " of 4", x, 106, col::dim);
    int next = (fPart + 1) % 8;
    ui::text(g, "Then " + String(next % 2 ? next == 7 ? "long break" : "break" : "focus") + ", " + String(fMs(next) / 60000) + " min", x, 124, col::dim);
    ui::footer(g, fresh ? "Length" : "", fOn ? "Pause" : "Start", "Back", "Skip");
  }

  static void pill(TFT_eSprite& g, int x, int y, bool on, uint16_t c) {
    g.fillSmoothRoundRect(x, y, 34, 18, 9, on ? c : col::panel2, col::bg);
    g.fillSmoothCircle(x + (on ? 25 : 8), y + 8, 6, on ? TFT_WHITE : col::dim, on ? c : col::panel2);
  }
  void alarmsDraw(TFT_eSprite& g) {
    ui::header(g, "Alarms", color);
    int have = alarms.size(), n = have + (have < MAX_ALARMS);
    aTop = constrain(aTop, max(0, aSel - 3), aSel);
    for (int k = 0; k < 4 && aTop + k < n; k++) {
      int i = aTop + k, y = 27 + k * 31;
      bool sel = i == aSel;
      if (sel) { g.fillRoundRect(6, y, SCREEN_W - 20, 29, 6, ui::blend(col::panel, color, 60)); g.fillRoundRect(6, y, 4, 29, 2, color); }
      if (i == have) {
        g.fillRect(24, y + 14, 13, 3, color);
        g.fillRect(29, y + 9, 3, 13, color);
        ui::text(g, "New alarm", 50, y + 7, sel ? col::text : col::dim);
        break;
      }
      auto& a = alarms[i];
      uint16_t c = a.on ? col::text : col::dim;
      int w = ui::text(g, hm(a.h, a.m), 18, y + 4, c, 3);
      if (!h24) ui::text(g, a.h < 12 ? "AM" : "PM", 22 + w, y + 10, c);
      ui::text(g, ui::fit(g, daysName(a.days), 120), 130, y + 7, a.on ? color : col::dim);
      pill(g, SCREEN_W - 58, y + 6, a.on, col::good);
    }
    if (!have) ui::paragraph(g, "It rings from every app, and wakes T-Kit when it sleeps. It stays quiet only when T-Kit is turned off completely.", 18, 70, SCREEN_W - 40, 4, col::dim);
    if (n > 4) { int h = 124, bh = h * 4 / n; g.fillRoundRect(SCREEN_W - 5, 27 + (h - bh) * aTop / (n - 4), 3, bh, 1, color); }
    bool isNew = aSel >= have;
    ui::footer(g, "Choose", isNew ? "Add" : "On or off", "Back", isNew ? "" : "Edit");
  }
  void editDraw(TFT_eSprite& g) {
    ui::header(g, editing < 0 ? "New alarm" : "Change alarm", color);
    Digits& f = digits(56);
    String h = hm(edit.h, 0), m;
    h = h.substring(0, h.indexOf(':'));
    m = String(edit.m < 10 ? "0" : "") + String(edit.m);
    int wh = f.width("00"), mid = h24 ? 160 : 146, y = 36;
    int hx = mid - 12 - f.width(h) / 2, mx = mid + wh / 2 + 12;
    f.draw(g, h, hx, y, field == 0 ? color : col::text);
    f.draw(g, ":", mid, y, col::dim);
    f.draw(g, m, mx, y, field == 1 ? color : col::text);
    if (!h24) ui::text(g, edit.h < 12 ? "AM" : "PM", mx + wh / 2 + 10, y + 40, field == 0 ? color : col::dim, 2);
    if (field < 2) g.fillRoundRect((field ? mx : hx) - 30, y + 62, 60, 3, 1, color);
    uint16_t bg = field == 2 ? ui::blend(col::panel, color, 90) : col::panel;
    g.fillRoundRect(70, 110, 180, 26, 13, bg);
    if (field == 2) g.drawRoundRect(70, 110, 180, 26, 13, color);
    ui::text(g, daysName(edit.days), SCREEN_W / 2, 115, field == 2 ? col::text : col::dim, 1, ui::C);
    if (settings.volume == 0) ui::text(g, "The sound is off, only lights will blink", SCREEN_W / 2, 136, col::warn, 1, ui::C);
    ui::footer(g, "Change", field < 2 ? "Next" : "Save", field ? "Before" : "Cancel", editing >= 0 ? "Remove" : "");
  }
  void ringDraw(TFT_eSprite& g) {
    bool alarm = ringing == ALARM_RING;
    uint16_t c = alarm ? col::warn : col::bad;
    float w = sinf(millis() % 3600000 / 60.0f) * (millis() / 700 % 2 ? 0 : 1), pulse = millis() % 1400 / 1400.0f;
    ui::header(g, alarm ? "Alarm" : "Timer", c);
    for (int k = 0; k < 2; k++) { float p = fmodf(pulse + k * 0.5f, 1); g.drawCircle(82, 88, 30 + p * 32, ui::blend(c, col::bg, p * 255)); g.drawCircle(82, 88, 31 + p * 32, ui::blend(c, col::bg, p * 255)); }
    bell(g, 82 + w * 4, 88, 50, c);
    if (alarm) {
      struct tm t = local(time(nullptr));
      ui::text(g, t.tm_hour < 5 ? "Wake up" : t.tm_hour < 12 ? "Good morning" : "It is time", 228, 38, c, 2, ui::C);
      digits(40).draw(g, hm(t.tm_hour, t.tm_min), 228, 66, col::text);
      if (!h24) ui::text(g, t.tm_hour < 12 ? "AM" : "PM", 228, 116, col::dim, 2, ui::C);
    } else {
      ui::text(g, "Time is up", 226, 58, c, 2, ui::C);
      ui::text(g, "Your " + hms(setSec) + " timer", 226, 84, col::text, 1, ui::C);
    }
    ui::footer(g, alarm ? "9 minutes more" : "", "Stop", "Stop");
  }

  void weatherDraw(TFT_eSprite& g) {
    ui::header(g, place.name.length() ? place.name : String("Weather"), color);
    if (!place.name.length()) {
      sky(g, 2, true, 52, 84, 74);
      ui::text(g, "Weather on your clock", 104, 34, col::text, 2);
      ui::paragraph(g, "Type the name of your town. It is sent to open-meteo.com, a free weather service, over your Wi-Fi. Nothing else is.", 104, 58, 208, 5, col::dim);
      ui::footer(g, "Sun, moon", "Type a town");
      return;
    }
    if (!wx.at) {
      if (netError.length() || !settings.ssid.length()) ui::message(g, "No weather yet", netError.length() ? netError + ".\nIt tries again in a minute." : String("Join a network in the Wi-Fi app first."), col::warn);
      else { ui::spinner(g, SCREEN_W / 2, 70, 14, color); ui::text(g, up && !net::connected() ? "Joining your Wi-Fi" : "Asking for the weather", SCREEN_W / 2, 100, col::dim, 1, ui::C); }
      ui::footer(g, "Sun, moon", "Other town");
      return;
    }
    sky(g, wx.code, wx.day, 38, 58, 58);
    Digits& f = digits(32);
    int v = temp(wx.now), fw = f.width(String(abs(v)));
    int x = 78;
    if (v < 0) { g.fillRoundRect(x, 48, 10, 4, 2, col::text); x += 14; }
    f.draw(g, String(abs(v)), x + fw / 2, 34, col::text);
    g.drawCircle(x + fw + 6, 38, 3, col::text);
    g.drawCircle(x + fw + 6, 38, 4, col::text);
    ui::text(g, place.f ? "F" : "C", x + fw + 15, 34, col::dim);
    ui::text(g, ui::fit(g, skyName(wx.code), 88), 76, 71, col::text);
    const int old = (millis() - wx.at) / 60000;
    if (old > 90) ui::text(g, "from " + String((old + 30) / 60) + " hours ago", 76, 88, col::warn, 0);
    else ui::text(g, "wind " + String(lroundf(place.f ? wx.wind * 0.621f : wx.wind)) + (place.f ? " mph" : " km/h"), 76, 88, col::dim, 0);
    // the next 24 hours: temperature as a line, chance of rain as bars
    const int gx = 166, gy = 28, gw = 146, gh = 66;
    g.fillRoundRect(gx, gy, gw, gh, 5, col::panel);
    if (wx.hours > 1) {
      int lo = 127, hi = -128, at = 0;
      for (int i = 0; i < wx.hours; i++) { lo = min<int>(lo, wx.t[i]); if (wx.t[i] > hi) { hi = wx.t[i]; at = i; } }
      int px = -1, py = 0, span = max(4, hi - lo);
      auto X = [&](int i) { return gx + 6 + (gw - 12) * i / (wx.hours - 1); };
      for (int i = 0; i < wx.hours; i++) { int h = 30 * wx.rain[i] / 100; if (h) g.fillRect(X(i) - 2, gy + gh - 13 - h, 5, h, ui::blend(col::panel, rgb(60, 130, 255), 150)); }
      for (int i = 0; i < wx.hours; i++) {
        int cx = X(i), cy = gy + gh - 18 - (wx.t[i] - lo) * 30 / span;
        if (px >= 0) g.drawWideLine(px, py, cx, cy, 2, SUN, col::panel);
        px = cx;
        py = cy;
      }
      degText(g, temp(hi), constrain(X(at) - 8, gx + 4, gx + gw - 26), gy + 1, SUN);
      for (int i = 0; i < wx.hours; i += 6) { int h = (wx.hour0 + i) % 24; ui::text(g, h24 ? String(h) : String(h % 12 ? h % 12 : 12) + (h < 12 ? "am" : "pm"), X(i) - (i ? 6 : 2), gy + gh - 10, col::dim, 0); }
    }
    for (int i = 0; i < wx.days; i++) {
      auto& d = wx.d[i];
      int w = 58, x = 8 + i * 61, y = 98;
      g.fillRoundRect(x, y, w, 52, 5, col::panel);
      ui::text(g, i ? DAY[d.wd] : "Today", x + 5, y + 5, i ? col::dim : color, 0);
      sky(g, d.code, true, x + 46, y + 16, 21, col::panel);
      ui::text(g, d.rain ? String(d.rain) + "%" : String("dry"), x + 6, y + 19, d.rain >= 30 ? SKY : col::dim, 0);
      const int hi = temp(d.hi), lo = temp(d.lo);
      if (ui::textW(g, String(hi)) + ui::textW(g, String(lo)) > 34) {  // 102 and 77: no room for the rings
        ui::text(g, String(hi), x + 5, y + 33, col::text);
        ui::text(g, String(lo), x + w - 4, y + 33, col::dim, 1, ui::R);
        continue;
      }
      degText(g, hi, x + 5, y + 33, col::text);
      degText(g, lo, x + w - 4, y + 33, col::dim, 1, ui::R);
    }
    ui::footer(g, "Sun, moon", "Other town", "Back", place.f ? "Celsius" : "Fahrenheit");
  }

  // ---------------------------------------------------------------- the sun and the moon. sky_core.h does the thinking
  time_t skyTime() const { return demo && demoNow ? demoNow : time(nullptr); }
  void lookUp() {
    const time_t now = skyTime();
    if (sm.minute == now / 60 && sm.tz == settings.tz && sm.town == place.name && sm.lat == place.lat && sm.lon == place.lon) return;
    sm.minute = now / 60, sm.tz = settings.tz, sm.town = place.name, sm.lat = place.lat, sm.lon = place.lon;
    sm.moon = almanac::moonAt(now);
    float lat, lon;
    if (!skyPlace(lat, lon)) return;
    const almanac::Sun was = sm.sun, s = almanac::sunNow(now, lat, lon, &sm.far);
    sm.longer = s.light - almanac::sunDay(s.noon - 86400, lat, lon).light;
    if (s.noon != was.noon || s.kind != was.kind || !sm.again) sm.again = almanac::usualAgain(s, lat, lon);  // looks at many days, so once a day
    sm.sun = s;
  }
  // The town of the weather, or else a city of the time zone
  bool skyPlace(float& lat, float& lon) {
    const almanac::City* c = place.name.length() ? nullptr : almanac::cityOf(settings.tz.c_str());
    sm.guessed = c;
    sm.placed = c || place.name.length();
    lat = c ? c->lat : place.lat, lon = c ? c->lon : place.lon;
    return sm.placed;
  }
  String skyTown() const { const almanac::City* c = sm.guessed ? almanac::cityOf(settings.tz.c_str()) : nullptr; return c ? String(c->name) : place.name; }
  static String dateText(time_t t, bool weekday = true) {
    struct tm m = local(t);
    char b[24];
    strftime(b, sizeof b, weekday ? "%a, %b " : "%b ", &m);
    return String(b) + String(m.tm_mday);
  }
  String phaseText(const char* what, int64_t at) const {
    const struct tm a = local(at), n = local(skyTime());
    return String(what) + (a.tm_yday == n.tm_yday && a.tm_year == n.tm_year ? " today, " + whenText(at) : " on " + dateText(at));
  }
  static String longerText(int32_t s) {
    const int a = abs(s), m = (a + 30) / 60;
    if (a < 5) return "As long as yesterday";
    const String n = a < 60 ? String(a) + " seconds" : m < 60 ? String(m) + (m == 1 ? " minute" : " minutes") : String(m / 60) + " h " + String(m % 60) + " min";
    return n + (s > 0 ? " longer than yesterday" : " shorter than yesterday");
  }
  // As it looks from here: in the south it stands on its head
  void moonDraw(TFT_eSprite& g, int cx, int cy, int r, bool south, uint16_t bg) {
    static const float SEAS[][3] = {{-0.35f, -0.45f, 0.3f}, {0.2f, -0.35f, 0.24f}, {0.48f, -0.1f, 0.2f}, {-0.55f, 0.05f, 0.26f}, {-0.2f, 0.42f, 0.17f}, {0.72f, -0.38f, 0.1f}};  // x, y and size of the dark spots
    const uint16_t light = rgb(236, 232, 214), sea = rgb(186, 184, 176), dark = rgb(38, 42, 58);
    almanac::Moon m = sm.moon;
    if (m.lit > 0.005f) m.lit = max(m.lit, 0.035f);  // else the thinnest one falls between the pixels
    for (int j = -r; j <= r; j++) {
      float from, to;
      almanac::litLine(m, south ? -j / (float)r : j / (float)r, from, to);
      for (int i = -r; i <= r; i++) {
        const float d = r + 0.5f - sqrtf(i * i + j * j);
        if (d <= 0) continue;
        const float x = south ? -i : i, y = south ? -j : j, lit = constrain(min(x - from * r, to * r - x) + 0.5f, 0.0f, 1.0f);
        uint16_t c = light;
        for (auto& s : SEAS) { const float a = x / r - s[0], b = y / r - s[1], k = (s[2] - sqrtf(a * a + b * b)) * r; if (k > -1) c = ui::blend(c, sea, constrain(k * 0.5f + 0.5f, 0.0f, 1.0f) * 255); }
        c = ui::blend(dark, c, lit * 255);
        g.drawPixel(cx + i, cy + j, d >= 1 ? c : ui::blend(bg, c, d * 255));
      }
    }
  }
  void sunDraw(TFT_eSprite& g) {
    using namespace almanac;
    const Sun& s = sm.sun;
    const uint16_t low = ui::blend(col::bg, SUN, 110);
    const int left = 6, right = 164, tail = 15, x0 = left + tail, x1 = right - tail, mid = (left + right) / 2, up = 40, down = 8, zero = s.kind == POLAR_NIGHT ? 50 : 74;
    auto X = [&](float w) { return s.kind != USUAL ? left + (w + 1) / 3 * (right - left) : w < 0 ? x0 + w * tail : w > 1 ? x1 + (w - 1) * tail : x0 + w * (x1 - x0); };
    auto Y = [&](float w) -> float {
      if (s.kind != USUAL) { const float k = (1 + cosf((w - 0.5f) / 1.5f * PI)) / 2; return s.kind == POLAR_DAY ? zero - 8 - (up - 8) * k : zero + 4 + 26 * (1 - k); }
      if (w >= 0 && w <= 1) return zero - up * 2 * sqrtf(max(0.0f, w * (1 - w)));
      const float d = w < 0 ? 1 + w : 2 - w;
      return zero + down * sqrtf(max(0.0f, 1 - d * d));
    };
    const float now = sunWay(s, skyTime());
    const bool isUp = Y(now) < zero;
    if (s.kind != POLAR_NIGHT)  // the part of the day that is over
      for (int x = s.kind == USUAL ? x0 : left; x <= min((float)(s.kind == USUAL ? x1 : right), X(now)); x++) { const int y = lroundf(Y(s.kind == USUAL ? (x - x0) / (float)(x1 - x0) : (x - left) * 3.0f / (right - left) - 1)); if (y < zero) g.drawFastVLine(x, y, zero - y, ui::blend(col::bg, SUN, 38)); }
    float px = X(-1), py = Y(-1);
    for (int k = 1; k <= 72; k++) {
      const float w = k <= 12 ? -1 + k / 12.0f : k <= 60 ? (1 - cosf((k - 12) / 48.0f * PI)) / 2 : 1 + (k - 60) / 12.0f, x = X(w), y = Y(w);
      const bool above = min(y, py) < zero;
      g.drawWideLine(px, py, x, y, above ? 3 : 2, above ? w <= now ? SUN : low : col::line);
      px = x, py = y;
    }
    g.drawFastHLine(left, zero, right - left, col::dim);
    const float sx = X(now), sy = Y(now);
    g.fillSmoothCircle(sx, sy, 8, col::bg, col::bg);
    g.fillSmoothCircle(sx, sy, 6, isUp ? SUN : ui::blend(col::bg, SUN, 130), col::bg);
    if (!isUp) g.fillSmoothCircle(sx, sy, 4, col::bg, ui::blend(col::bg, SUN, 130));
    if (s.kind == USUAL) {
      const int m = (s.light + 30) / 60;
      ui::text(g, String(m / 60) + " h " + String(m % 60) + " min", mid, 53, col::text, 1, ui::C);
      ui::text(g, s.rise ? whenText(s.rise) : String("no sunrise"), left, 86, s.rise ? col::text : col::dim);
      ui::text(g, s.set ? whenText(s.set) : String("no sunset"), right, 86, s.set ? col::text : col::dim, 1, ui::R);
    } else ui::text(g, s.kind == POLAR_DAY ? "The sun stays up" : "The sun stays down", mid, 86, col::text, 1, ui::C);
    if (s.dawn && s.dusk) { ui::text(g, "dawn " + whenText(s.dawn), left, 105, col::dim, 0); ui::text(g, "dusk " + whenText(s.dusk), right, 105, col::dim, 0, ui::R); }
    else ui::text(g, s.black ? "dark all day" : s.kind == POLAR_DAY ? "no night at all" : "twilight all night", mid, 105, col::dim, 0, ui::C);
    ui::text(g, s.kind == USUAL ? longerText(sm.longer) : "Until " + dateText(sm.again), 8, 119, s.kind == USUAL && sm.longer >= 5 ? SUN : col::text);
  }
  void heavensDraw(TFT_eSprite& g) {
    ui::header(g, "Sun and moon", color);
    if (!net::timeValid()) { noClock(g); ui::footer(g, "Weather", ""); return; }
    lookUp();
    if (sm.placed) sunDraw(g);
    else {
      sky(g, 0, true, 84, 56, 50);
      ui::text(g, "Where are you?", 84, 86, col::text, 1, ui::C);
      ui::text(g, "Your time zone does not say which town.", 8, 119, col::dim);
      ui::text(g, "With one, this shows when the sun rises.", 8, 135, col::dim);
    }
    // the moon
    const almanac::Moon& m = sm.moon;
    const int x = 170, w = 144, cx = x + w / 2;
    g.fillRoundRect(x, 27, w, 91, 6, col::panel);
    const String part = String((int)lroundf(m.lit * 100)) + " %";
    moonDraw(g, x + 42, 50, 20, sm.placed && (sm.guessed ? almanac::cityOf(settings.tz.c_str())->lat : place.lat) < 0, col::panel);
    ui::text(g, part, x + 74, 34, col::text, 2);
    ui::text(g, "lit", x + 74, 52, col::dim);
    ui::text(g, m.name, cx, 71, col::text, 1, ui::C);
    const bool full = m.nextFull < m.nextNew;
    ui::text(g, full ? phaseText("Full", m.nextFull) : phaseText("New", m.nextNew), cx, 86, rgb(236, 232, 214), 1, ui::C);
    ui::text(g, full ? phaseText("New", m.nextNew) : phaseText("Full", m.nextFull), cx, 101, col::dim, 1, ui::C);
    // which place this is for
    if (sm.guessed) ui::text(g, "For " + skyTown() + ", guessed from your time zone", 8, 135, col::dim);
    else if (sm.placed) { const String more = sm.far ? ", times of your clock" : ""; ui::text(g, "For " + ui::fit(g, skyTown(), 278 - ui::textW(g, more)) + more, 8, 135, col::dim); }
    ui::footer(g, "Weather", place.name.length() ? "Other town" : "Type your town");
  }
  void sunJson(JsonDocument& d) {
    lookUp();
    const almanac::Sun& s = sm.sun;
    auto put = [&](const char* k, int64_t t) { if (sm.placed && t) d[k] = (long)t; else d[k] = nullptr; };  // null: it does not happen today, or nobody knows where this is
    put("rise", s.rise), put("set", s.set), put("noon", s.noon), put("dawn", s.dawn), put("dusk", s.dusk);
    if (sm.placed) {
      d["dayMinutes"] = (s.light + 30) / 60;
      d["longerBySeconds"] = sm.longer;
      if (s.kind != almanac::USUAL) { d["polar"] = s.kind == almanac::POLAR_DAY ? "day" : "night"; d["until"] = (long)sm.again; }
    } else d["dayMinutes"] = nullptr;
    d["moon"] = sm.moon.name;
    d["litPercent"] = lroundf(sm.moon.lit * 100);
    d["moonDays"] = lroundf(sm.moon.age * 10) / 10.0;
    d["nextFull"] = (long)sm.moon.nextFull;
    d["nextNew"] = (long)sm.moon.nextNew;
    if (sm.placed) d["place"] = skyTown(); else d["place"] = nullptr;
    if (sm.guessed) d["note"] = "the place is guessed from the time zone. Another one: weather <town>";
    else if (!sm.placed) d["note"] = "the time zone does not say where this is. For the sun: weather <town>";
  }
  // For the app Today
  void tell(digest::Clock& c) {
    load();
    if (demo) endDemo();
    c = digest::Clock();
    c.set = net::timeValid();
    for (auto& a : alarms) c.alarms += a.on;
    if (running) c.timer = (left() + 999) / 1000;
    if (fOn) c.focus = (fRest() + 999) / 1000, c.resting = fPart % 2;
    if (swOn) c.watch = watch() / 1000;
    if (!c.set) return;
    const time_t now = time(nullptr);
    c.alarm = dueAt, c.snoozed = dueAt && dueAt == snoozeAt;
    lookUp();
    if (sm.placed && sm.sun.kind == almanac::USUAL) {
      const almanac::Sun& s = sm.sun;
      if (s.rise > now) c.sun = s.rise, c.rises = true;
      else if (s.set > now) c.sun = s.set;
      else {
        float lat, lon;
        skyPlace(lat, lon);
        c.sun = almanac::sunDay(s.noon + 86400, lat, lon).rise, c.rises = true;
      }
      strlcpy(c.longer, longerText(sm.longer).c_str(), sizeof c.longer);
    }
    if (strcmp(sm.moon.name, "Full moon") && strcmp(sm.moon.name, "New moon")) return;
    struct tm m = local(now);
    const int today = m.tm_yday;
    m.tm_hour = m.tm_min = m.tm_sec = 0, m.tm_isdst = -1;
    const almanac::Moon first = almanac::moonAt(mktime(&m));  // as it was at midnight: what comes next then may be today
    if (local(first.nextFull).tm_yday == today) c.fullMoon = first.nextFull;
    if (local(first.nextNew).tm_yday == today) c.newMoon = first.nextNew;
  }
  void townsDraw(TFT_eSprite& g) {
    ui::header(g, "Which one?", color);
    if (!towns.empty()) { townList.draw(g, color); ui::footer(g, "Choose", "Take it"); return; }
    if (netError.length()) { ui::message(g, netError, netError.startsWith("No town") ? "Try the English name, or a bigger town nearby." : "Press to type the name again.", col::warn); ui::footer(g, "", "Type again"); return; }
    ui::spinner(g, SCREEN_W / 2, 70, 14, color);
    ui::text(g, up && !net::connected() ? "Joining your Wi-Fi" : "Looking for the town", SCREEN_W / 2, 100, col::dim, 1, ui::C);
    ui::footer(g, "", "", "Cancel");
  }
  void draw(TFT_eSprite& g) override {
    if (ringing) { ringDraw(g); return; }
    if (entry.active()) { entry.draw(g, color); return; }
    switch (page) {
      case FACE: faceDraw(g); break;
      case MENU: menuDraw(g); break;
      case TIMER: timerDraw(g); break;
      case WATCH: watchDraw(g); break;
      case FOCUS: focusDraw(g); break;
      case ALARMS: alarmsDraw(g); break;
      case EDIT: editDraw(g); break;
      case WEATHER: weatherDraw(g); break;
      case TOWNS: townsDraw(g); break;
      case HEAVENS: heavensDraw(g); break;
    }
  }

  // ---------------------------------------------------------------- commands
  const char* help() override {
    return "status | face <1-3> | hours <12|24> | timer <seconds> | timer stop | stopwatch <start|stop|lap|reset> | focus <start|pause|skip|minutes> | alarms | "
           "alarm <HH:MM> [once|daily|weekdays|weekends|mon,wed..] | alarm <on|off|remove> <n> | snooze | stop (ringing) | weather [town|off] | sun (and moon: when it rises and sets, the next full moon)";
  }
  static bool parseDays(String s, uint8_t& d) {
    s.toLowerCase();
    if (s == "" || s == "once") { d = 0; return true; }
    if (s == "daily" || s == "every day") { d = 127; return true; }
    if (s == "weekdays") { d = 0b0111110; return true; }
    if (s == "weekends") { d = 0b1000001; return true; }
    d = 0;
    for (int from = 0; from < (int)s.length(); from += 4) {
      int k = 0;
      while (k < 7 && !s.substring(from, from + 3).equalsIgnoreCase(DAY[k])) k++;
      if (k == 7) return false;
      d |= 1 << k;
    }
    return true;
  }
  void alarmsJson(JsonDocument& d) {
    JsonArray l = d["alarms"].to<JsonArray>();
    for (size_t i = 0; i < alarms.size(); i++) {
      JsonObject o = l.add<JsonObject>();
      char b[8];
      snprintf(b, sizeof b, "%02d:%02d", alarms[i].h, alarms[i].m);
      o["n"] = i + 1;
      o["time"] = String(b);
      o["repeat"] = daysName(alarms[i].days);
      o["on"] = alarms[i].on;
    }
    if (net::timeValid()) if (time_t t = nextAlarm(time(nullptr))) { d["next"] = (long)t; d["nextIn"] = (long)(t - time(nullptr)); }
  }
  bool alarmCommand(const String& args) {
    int sp = args.indexOf(' '), h, m;
    String a = sp < 0 ? args : args.substring(0, sp), b = sp < 0 ? String() : args.substring(sp + 1);
    int n = b.toInt() - 1;
    if (a == "on" || a == "off" || a == "remove") {
      if (n < 0 || n >= (int)alarms.size()) { cmd::error("no alarm with that number, see alarms"); return true; }
      if (a == "remove") alarms.erase(alarms.begin() + n); else alarms[n].on = a == "on";
      if (a != "on") noSnooze();
    } else {
      char extra;
      uint8_t days;
      if (sscanf(a.c_str(), "%d:%d%c", &h, &m, &extra) != 2 || h < 0 || h > 23 || m < 0 || m > 59 || !parseDays(b, days)) { cmd::error("alarm <HH:MM, 24 hours> [once|daily|weekdays|weekends|mon,wed..]"); return true; }
      if ((int)alarms.size() >= MAX_ALARMS) { cmd::error("there are 8 already, remove one first"); return true; }
      Alarm x;
      x.h = h;
      x.m = m;
      x.days = days;
      alarms.push_back(x);
    }
    aSel = min(aSel, (int)alarms.size());
    if (page == EDIT) page = ALARMS;  // the alarm being changed may be gone
    changed();
    JsonDocument d;
    d["ok"] = true;
    if (!net::timeValid()) d["note"] = "the clock is not set yet, so it cannot ring";
    alarmsJson(d);
    cmd::reply(d);
    return true;
  }
  bool command(const String& verb, const String& args) override {
    load();
    if (verb == "demo") return demoPage(args.toInt());
    if (demo) endDemo();
    if (verb == "alarm") return alarmCommand(args);
    if (verb == "alarms") { JsonDocument d; alarmsJson(d); cmd::reply(d); if (isOpen(this)) page = ALARMS; return true; }
    if (verb == "sun") {
      if (!net::timeValid()) { cmd::error("the clock is not set yet, and the sun needs the date"); return true; }
      JsonDocument d;
      sunJson(d);
      cmd::reply(d);
      if (isOpen(this)) page = HEAVENS;
      return true;
    }
    if (verb == "status") {
      JsonDocument d;
      d["time"] = net::timeValid() ? whenText(time(nullptr)) : String("not set");
      d["face"] = face + 1;
      d["hours"] = h24 ? 24 : 12;
      d["ringing"] = ringing == TIMER_RING ? "timer" : ringing ? "alarm" : "no";
      d["timer"]["running"] = running;
      d["timer"]["left"] = (left() + 999) / 1000;
      d["stopwatch"]["running"] = swOn;
      d["stopwatch"]["ms"] = watch();
      for (uint32_t l : laps) d["stopwatch"]["laps"].add(l);
      d["focus"]["running"] = fOn;
      d["focus"]["part"] = fName(fPart);
      d["focus"]["round"] = fPart / 2 + 1;
      d["focus"]["left"] = fRest() / 1000;
      alarmsJson(d);
      if (place.name.length()) weatherJson(d["weather"].to<JsonObject>());
      cmd::reply(d);
      return true;
    }
    if (verb == "face") {
      int n = args.toInt();
      if (n < 1 || n > 3) { cmd::error("face 1, 2 or 3"); return true; }
      face = n - 1;
      save();
      show(FACE);
    } else if (verb == "hours") {
      if (args != "12" && args != "24") { cmd::error("hours 12 or 24"); return true; }
      h24 = args == "24";
      save();
    } else if (verb == "timer") {
      int s = args.toInt();
      if (args == "stop") { running = false; leftMs = setSec * 1000UL; hush(); }
      else if (s < 1 || s > MAX_TIMER) { cmd::error("timer <seconds, up to 21600>, or timer stop"); return true; }
      else { hush(); startTimer(s); if (isOpen(this)) page = TIMER; }
    } else if (verb == "stopwatch") {
      if (args == "start") { if (!swOn) swStartStop(); }
      else if (args == "stop") { if (swOn) swStartStop(); }
      else if (args == "lap") lap();
      else if (args == "reset") swReset();
      else { cmd::error("stopwatch start, stop, lap or reset"); return true; }
      if (isOpen(this)) page = WATCH;
    } else if (verb == "focus") {
      int n = args.toInt();
      if (args == "start") { if (!fOn) fStartStop(); }
      else if (args == "pause") { if (fOn) fStartStop(); }
      else if (args == "skip") fSkip();
      else if (n >= 5 && n <= 90) { fWork = n; fPart = 0; fLeft = fMs(0); fEnd = millis() + fLeft; save(); }
      else { cmd::error("focus start, pause, skip, or the minutes of work: 5 to 90"); return true; }
      if (isOpen(this)) page = FOCUS;
    } else if (verb == "stop") { if (!ringing) noSnooze(); hush(); }
    else if (verb == "snooze") { if (ringing != ALARM_RING) { cmd::error("no alarm is ringing"); return true; } snooze(); }
    else if (verb == "weather") {
      if (args == "off") { place = Place(); wx = Weather(); save(); }
      else if (args.length()) {
        if (!settings.ssid.length()) { cmd::error("no Wi-Fi is saved, join one first"); return true; }
        show(TOWNS);
        search(args.substring(0, 40), true);
        want = isOpen(this) ? -1 : TOWNS;
      } else {
        if (!place.name.length()) { cmd::error("no town yet: weather <town>"); return true; }
        JsonDocument d;
        weatherJson(d.to<JsonObject>());
        cmd::reply(d);
        show(WEATHER);
        return true;
      }
    } else return false;
    cmd::ok();
    return true;
  }

  // Invented data for pictures. The real alarms and town wait in real*.
  bool demoPage(int n) {
    endDemo();
    if (n < 1 || n > 18) { cmd::error("demo 1 to 18"); return true; }
    if (running || swOn || fOn || ringing) { cmd::error("stop the timer, stopwatch and focus first"); return true; }
    entry = ui::TextEntry();
    net::cancel(this);  // no real answer may land in a picture
    asking = false;
    query = "";
    realAlarms = alarms;
    realPlace = place;
    realWx = wx;
    demo = true;
    alarms = {{6, 45, 0b0111110, true}, {9, 0, 0b1000001, true}, {21, 30, 0, false}};
    aSel = 0;
    place = Place();
    place.name = "Springfield";
    place.f = true;
    Weather w;
    w.at = millis() | 1;
    w.now = 5.2; w.feels = 2; w.wind = 14; w.code = 2; w.hour0 = 16; w.hours = 24; w.days = 5;
    for (int i = 0; i < 24; i++) { w.t[i] = lroundf(5 + 6 * sinf((i + 4) * 0.26f)); w.rain[i] = i > 11 && i < 19 ? 90 - abs(i - 15) * 20 : 0; }
    const Weather::Day five[] = {{5, 2, 20, 9, -1}, {6, 61, 80, 7, 2}, {0, 71, 60, 1, -5}, {1, 0, 0, 3, -7}, {2, 95, 70, 11, 4}};
    memcpy(w.d, five, sizeof five);
    wx = w;
    demoDue = nextAlarm(time(nullptr));
    static const Page P[] = {FACE, FACE, FACE, MENU, TIMER, WATCH, FOCUS, ALARMS, EDIT, FACE, WEATHER, TOWNS, WEATHER, TIMER, HEAVENS, HEAVENS, HEAVENS, HEAVENS};
    page = P[n - 1];
    if (n <= 3) { demoFace = face; face = n - 1; }
    if (n == 5) { setSec = 900; endAt = millis() + 642000; running = true; }
    if (n == 6) { laps = {21480, 43910, 64020, 88350}; swStart = millis() - 97260; swOn = true; }
    if (n == 7) { fPart = 2; fEnd = millis() + 17 * 60000 + 21000; fOn = true; }
    if (n == 9) { edit = alarms[0]; editing = 0; field = 1; }
    if (n == 10 || n == 14) { ringing = n == 10 ? ALARM_RING : TIMER_RING; ringStart = millis() - 1000; noteAt = millis(); }
    if (n == 11) { place = Place(); wx = Weather(); }
    if (n == 12) { towns.resize(4); townList.clear(); for (const char* s : {"Illinois, US", "Missouri, US", "Oregon, US", "Ohio, US"}) townList.add("Springfield", s); }
    if (n >= 15) demoSky(n - 15);
    touched = millis();
    if (!isOpen(this)) openApp(id);
    noteActivity();
    JsonDocument d;
    d["ok"] = true;
    d["pages"] = 18;
    cmd::reply(d);
    return true;
  }
  // The sun over the city of the time zone in the afternoon, over a town in the south at night, a polar day and a polar night
  void demoSky(int k) {
    struct tm t = local(time(nullptr));
    const almanac::City* c = almanac::cityOf(settings.tz.c_str());
    const int hour[] = {14, 21, 22, 11}, month[] = {t.tm_mon, 9, 5, 11}, day[] = {t.tm_mday, 11, 21, 21};
    const float lat[] = {0, -38, 70, 72};
    static const char* const NAME[] = {"", "Southport", "Northport", "Polar Bay"};
    t.tm_hour = hour[k], t.tm_min = 40, t.tm_mon = month[k], t.tm_mday = day[k], t.tm_isdst = -1;
    demoNow = mktime(&t);
    place = Place();
    place.name = NAME[k];
    place.lat = lat[k];
    place.lon = c ? c->lon : 0;
  }
  int demoFace = -1;
  time_t demoDue = 0;
  time_t due() const { return demo ? demoDue : (time_t)dueAt; }
  void endDemo() {
    if (!demo) return;
    demo = false;
    demoNow = 0;
    alarms = realAlarms;
    place = realPlace;
    wx = realWx;
    if (demoFace >= 0) { face = demoFace; demoFace = -1; }
    if (running) { running = false; setSec = 300; leftMs = 300000; }
    if (swOn) { swOn = false; swHeld = 0; laps.clear(); }
    if (fOn) { fOn = false; fPart = 0; fLeft = fMs(0); }
    ringing = QUIET;
    towns.clear();
    townList.clear();
    dueCheck = 0;
    page = FACE;
    leds::off();
  }
};
}  // namespace
static ClockApp& theClock() { static ClockApp a; return a; }
App* clockApp() { return &theClock(); }
void clockToday(digest::Clock& to) { theClock().tell(to); }
