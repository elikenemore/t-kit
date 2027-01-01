// Sensors: weather stations, door and motion sensors and car tires nearby. It only listens.
#include <esp_heap_caps.h>
#include <time.h>
#include <algorithm>
#include <new>
#include "apps.h"
#include "decode.h"
#include "rf.h"

namespace {
using decode::Reading;

// ================================================================ measured things and their units
enum Q : uint8_t { TEMP, HUMID, TIRE, RAINED, WIND, AIR, NONE };
bool metric = false;  // local choice for dimensions set to By app
const Units& units = settings.units;

float shown(Q q, float v) {
  switch (q) {
    case TEMP: return units.temperature(v, metric);
    case TIRE: return units.tire(v, metric);
    case RAINED: return units.rain(v, metric);
    case WIND: return units.wind(v, metric);
    case AIR: return units.air(v, metric);
    default: return v;
  }
}
float stored(Q q, float v) { return q == TEMP ? units.toC(v, metric) : units.toKPa(v, metric); }
const char* unit(Q q) {
  switch (q) {
    case TEMP: return units.celsius(metric) ? "C" : "F";
    case HUMID: return "%";
    case TIRE: return units.bar(metric) ? "bar" : "psi";
    case RAINED: return units.mm(metric) ? "mm" : "in";
    case WIND: return units.kmh(metric) ? "km/h" : "mph";
    case AIR: return units.bar(metric) ? "hPa" : "inHg";
    default: return "";
  }
}
int digitsFor(Q q) {
  switch (q) {
    case TEMP: return 1;
    case TIRE: return units.bar(metric) ? 1 : 0;
    case RAINED: return units.mm(metric) ? 1 : 2;
    case AIR: return units.bar(metric) ? 0 : 2;
    default: return 0;
  }
}
String num(Q q, float v) {
  if (isnan(v)) return "--";
  int digits = digitsFor(q);
  String s(shown(q, v), digits);
  return s == "-0.0" ? String("0.0") : s;
}
const char* qName(Q q) {
  static const char* const N[] = {"Temperature", "Humidity", "Pressure", "Rain", "Wind", "Air pressure", ""};
  return N[q];
}
uint16_t tempColor(float c) {
  static const struct { float c; uint8_t r, g, b; } S[] = {{-10, 129, 140, 248}, {5, 56, 189, 248}, {15, 45, 212, 191}, {22, 74, 222, 128}, {28, 250, 204, 21}, {36, 248, 113, 90}};
  if (isnan(c)) return col::text;
  int i = 0;
  while (i < 4 && c > S[i + 1].c) i++;
  float f = constrain((c - S[i].c) / (S[i + 1].c - S[i].c), 0.0f, 1.0f);
  auto mix = [&](uint8_t a, uint8_t b) -> uint8_t { return a + (b - a) * f; };
  return rgb(mix(S[i].r, S[i + 1].r), mix(S[i].g, S[i + 1].g), mix(S[i].b, S[i + 1].b));
}
constexpr uint16_t WATER = rgb(96, 165, 250);

// ================================================================ one sensor
// Two values over time. The graph always reaches from the first message to now: when it is full, two neighbours become one.
struct Hist {
  static constexpr int N = 120;
  uint32_t from = 0, step = 30000;
  int n = 0;
  float a[N], b[N];
  static float mid(float x, float y) { return isnan(x) ? y : isnan(y) ? x : (x + y) / 2; }
  void add(uint32_t now, float x, float y) {
    if (!n) { from = now; step = 30000; }
    uint32_t at = (now - from) / step;
    while (at >= N) {
      if (step >= 720000) {  // a whole day: from here on the oldest quarter goes
        int cut = min<uint32_t>(n, at - N * 3 / 4);
        memmove(a, a + cut, (n - cut) * sizeof *a);
        memmove(b, b + cut, (n - cut) * sizeof *b);
        n -= cut;
        from += (at - N * 3 / 4) * step;
      } else {
        for (int i = 0; i * 2 < n; i++) {
          bool two = i * 2 + 1 < n;
          a[i] = two ? mid(a[i * 2], a[i * 2 + 1]) : a[i * 2];
          b[i] = two ? mid(b[i * 2], b[i * 2 + 1]) : b[i * 2];
        }
        n = (n + 1) / 2;
        step *= 2;
      }
      at = (now - from) / step;
    }
    while (n <= (int)at) { a[n] = b[n] = NAN; n++; }
    if (!isnan(x)) a[at] = x;
    if (!isnan(y)) b[at] = y;
  }
};

struct Change { uint32_t at; bool open; };
struct Sensor {
  char model[24] = "", name[20] = "";
  Reading r;                 // the newest of everything it said
  bool used = false, proven = false, desk = false;
  uint8_t band = 0;
  float dbm = NAN;
  uint32_t firstAt = 0, at = 0;  // at = 0: known from before, not heard yet
  uint32_t every = 0, heard = 0;
  float low = NAN, high = NAN, low2 = NAN, high2 = NAN, rain0 = NAN;
  bool onOpen = false, rang = false;
  float below = NAN, above = NAN;  // alarm limits
  uint32_t rangAt = 0;
  Change changes[5];         // newest first
  uint8_t changeN = 0;
  Hist h;
  bool alarmed() const { return onOpen || !isnan(below) || !isnan(above); }
  bool kept() const { return name[0] || desk || alarmed(); }
  bool event() const { return r.kind == Reading::DOOR || r.kind == Reading::MOTION || r.kind == Reading::SMOKE; }
  Q mainQ() const {
    switch (r.kind) {
      case Reading::WEATHER: return !isnan(r.tempC) || !at ? TEMP : !isnan(r.humidity) ? HUMID : !isnan(r.windKmh) ? WIND : AIR;
      case Reading::TYRE: return isnan(r.kPa) && !isnan(r.tempC) ? TEMP : TIRE;
      case Reading::RAIN: return RAINED;
      case Reading::OTHER: return !isnan(r.humidity) ? HUMID : !isnan(r.tempC) ? TEMP : NONE;
      default: return NONE;
    }
  }
  Q sideQ() const {
    Q m = mainQ();
    if (event() || m == NONE) return NONE;
    if (m == TEMP) return isnan(r.humidity) ? NONE : HUMID;
    return isnan(r.tempC) ? NONE : TEMP;
  }
  float value(Q q) const {
    switch (q) {
      case TEMP: return r.tempC;
      case HUMID: return r.humidity;
      case TIRE: return r.kPa;
      case RAINED: return r.rainMm - rain0;  // the sensor counts for ever, so show what fell since the first message
      case WIND: return r.windKmh;
      case AIR: return r.hPa;
      default: return NAN;
    }
  }
};

String ago(uint32_t at, bool brief = false) {
  if (!at) return brief ? "" : "not heard yet";
  uint32_t s = (millis() - at) / 1000;
  if (s < 5) return "now";
  String t = s < 100 ? String(s) + " s" : s < 6000 ? String((s + 30) / 60) + " min" : String((s + 1800) / 3600) + " h";
  return brief ? t : t + " ago";
}
String clockAt(uint32_t at) {  // "10:42", or how long ago while the clock is not set
  if (!net::timeValid()) return ago(at);
  time_t t = time(nullptr) - (millis() - at) / 1000;
  struct tm m;
  localtime_r(&t, &m);
  char b[12];
  snprintf(b, sizeof b, "%d:%02d", m.tm_hour % 12 ? m.tm_hour % 12 : 12, m.tm_min);
  return b;
}

// ================================================================ where it listens
struct Band { const char* id; float mhz; const char* label; Reading::Kind kind; const char* what; const char* who; const char* when; uint8_t seconds; };
const Band BANDS[] = {
  {"433", 433.92f, "433", Reading::WEATHER, "Weather sensors", "Most brands", "Every 16 to 60 s", 62},
  {"915", 915, "915", Reading::WEATHER, "Weather stations", "Ambient, Ecowitt", "About every minute", 64},
  {"345", 345, "345", Reading::DOOR, "Alarm sensors", "Honeywell, 2GIG", "When a door moves", 14},
  {"319", 319.5f, "319", Reading::DOOR, "Alarm sensors", "GE, Interlogix", "When a door moves", 14},
  {"315", 315, "315", Reading::TYRE, "Car tires", "Most US cars", "While they drive", 16},
  {"tires433", 433.92f, "433", Reading::TYRE, "Car tires", "Some other cars", "While they drive", 8},
};
constexpr int BAND_N = 6, MAX = 32;

// Everything big, in PSRAM. It stays between visits, so that the readings are still there.
struct Data {
  Sensor s[MAX];
  uint32_t signals[BAND_N] = {}, known[BAND_N] = {}, listenedMs[BAND_N] = {};
  // the last signal nobody understood, for a look from the PC
  struct { float mhz, dbm; uint32_t at, n; int32_t us[400]; } odd = {};
};
Data* makeData() {
  void* p = heap_caps_malloc(sizeof(Data), MALLOC_CAP_SPIRAM);
  return p ? new (p) Data() : nullptr;
}

// ================================================================ pictures
void glyph(TFT_eSprite& g, Reading::Kind k, int cx, int cy, int s, uint16_t c, uint16_t bg) {
  int r = s / 2;
  switch (k) {
    case Reading::WEATHER: {  // thermometer
      int w = max(3, s / 5), b = max(3, s / 4), x = cx - s / 10;
      g.fillRoundRect(x - w / 2 - 1, cy - r, w + 2, s - b, w / 2 + 1, c);
      g.fillCircle(x, cy + r - b, b, c);
      if (s >= 16) {
        g.drawFastVLine(x, cy - r + 3, s / 4, bg);
        for (int i = 0; i < 3; i++) g.drawFastHLine(x + w / 2 + 3, cy - r + 2 + i * max(3, s / 6), max(2, s / 8), c);
      }
      break;
    }
    case Reading::RAIN:
      g.fillCircle(cx, cy + r / 3, r * 6 / 10, c);
      g.fillTriangle(cx, cy - r, cx - r * 5 / 10, cy + r / 8, cx + r * 5 / 10, cy + r / 8, c);
      break;
    case Reading::DOOR: ui::icon(g, Icon::Door, cx, cy, s, c, bg); break;
    case Reading::MOTION: {  // someone walking past
      int t = max(1, s / 12);
      g.fillCircle(cx, cy - r + s / 8, s / 8, c);
      auto limb = [&](float x0, float y0, float x1, float y1) { g.drawWideLine(cx + x0 * r, cy + y0 * r, cx + x1 * r, cy + y1 * r, t + 1, c, bg); };
      limb(0, -0.4f, -0.05f, 0.25f);
      limb(-0.05f, 0.25f, 0.4f, 1);
      limb(-0.05f, 0.25f, -0.45f, 1);
      limb(0, -0.35f, 0.5f, 0.05f);
      limb(0, -0.35f, -0.5f, 0.1f);
      break;
    }
    case Reading::TYRE:
      g.fillCircle(cx, cy, r, c);
      g.fillCircle(cx, cy, r * 6 / 10, bg);
      g.fillCircle(cx, cy, max(1, r / 4), c);
      break;
    case Reading::SMOKE: ui::icon(g, Icon::Flame, cx, cy, s, c, bg); break;
    default: ui::icon(g, Icon::Sensor, cx, cy, s, c, bg);
  }
}
void glyph(TFT_eSprite& g, const Reading& r, int cx, int cy, int s, uint16_t c, uint16_t bg) {
  if (r.kind != Reading::WEATHER || isnan(r.windKmh) || !isnan(r.tempC)) return glyph(g, r.kind, cx, cy, s, c, bg);
  int h = s / 2, k = max(2, s / 5), thick = max(1, s / 12);  // only wind: three gusts that curl up
  for (int i = 0; i < 3; i++) {
    int y = cy - h / 2 + i * h * 6 / 10, end = cx + (i == 1 ? h : h / 2) - k, up = i < 2 ? 1 : -1;
    for (int j = 0; j < thick; j++) g.drawFastHLine(cx - h, y + j, end - cx + h, c);
    g.drawArc(end, y - up * k + (thick - 1) * (up > 0 ? 1 : 0), k, k - thick, 180, 360, c, bg);
  }
}
// 48 px digits in the round font: 0-9 . - only. ui::text has the ones of a digital clock, where a 1 leaves a hole.
int digits(TFT_eSprite& g, const String& s, int x, int y, uint16_t c) {
  g.setTextFont(6);
  g.setTextColor(c);
  int w = g.drawString(s, x, y);
  g.setTextFont(2);
  return w;
}
void drop(TFT_eSprite& g, int x, int y, uint16_t c) {  // 7 x 10
  g.fillCircle(x + 3, y + 6, 3, c);
  g.fillTriangle(x + 3, y, x + 1, y + 5, x + 5, y + 5, c);
}
void cell(TFT_eSprite& g, int x, int y, uint16_t c) {  // battery, 14 x 8, nearly empty
  g.drawRect(x, y, 12, 8, c);
  g.fillRect(x + 12, y + 2, 2, 4, c);
  g.fillRect(x + 2, y + 2, 2, 4, c);
}
void doorPicture(TFT_eSprite& g, int x, int y, int w, int h, bool open, uint16_t c) {
  uint16_t leaf = ui::blend(col::panel, c, 110);
  g.fillRect(x, y, w, h, open ? rgb(4, 5, 9) : leaf);
  for (int k = 0; k < 3; k++) g.drawRect(x - k, y - k, w + 2 * k, h + 2 * k, c);
  g.drawFastHLine(x - 12, y + h + 2, w + 24, c);
  if (open) {  // the leaf stands half open, towards you
    int fw = w * 6 / 10, d = h / 8;
    g.fillTriangle(x, y, x + fw, y + d, x, y + h, leaf);
    g.fillTriangle(x + fw, y + d, x + fw, y + h + d, x, y + h, leaf);
    g.drawLine(x, y, x + fw, y + d, c);
    g.drawFastVLine(x + fw, y + d, h, c);
    g.drawLine(x, y + h, x + fw, y + h + d, c);
    g.fillCircle(x + fw - 6, y + h / 2 + d, 3, c);
  } else {
    g.drawRect(x + 9, y + 10, w - 18, h / 3, c);
    g.drawRect(x + 9, y + h / 2 + 4, w - 18, h / 3, c);
    g.fillCircle(x + w - 7, y + h / 2, 3, c);
  }
}
// The curve, filled below. It ends at the right edge, which is now.
void curve(TFT_eSprite& g, const Hist& h, bool second, Q q, int x, int y, int w, int hgt, float lo, float hi, uint16_t c, uint16_t bg) {
  if (!h.n || isnan(lo)) return;
  float pad = max((hi - lo) * 0.15f, q == TEMP ? 0.4f : q == HUMID ? 2.0f : q == TIRE ? 7.0f : 0.5f);
  lo -= pad, hi += pad;
  const float* v = second ? h.b : h.a;
  float span = max<uint32_t>(millis() - h.from, h.step);
  uint16_t under = ui::blend(bg, c, 60);
  int px = -1, py = 0;
  auto to = [&](int cx, int cy) {
    if (px >= 0) for (int k = px; k <= cx; k++) {
      int ky = cx == px ? cy : py + (cy - py) * (k - px) / (cx - px);
      g.drawFastVLine(k, ky, y + hgt - ky, under);
      g.drawFastVLine(k, ky - 1, 2 + abs(cy - py) / max(1, cx - px), c);
    }
    px = cx, py = cy;
  };
  for (int i = 0; i < h.n; i++) {
    if (isnan(v[i])) continue;
    to(x + constrain((int)(w * (i * (float)h.step) / span), 0, w - 1), y + 2 + (int)((hgt - 4) * (hi - v[i]) / (hi - lo)));
  }
  if (px >= 0) { to(x + w - 1, py); g.fillCircle(x + w - 3, py, 2, col::text); }
}

// ================================================================ the app
struct SensorsApp : App {
  SensorsApp() : App("sensors", "Sensors", "Weather, door and tire sensors nearby", Icon::Sensor, rgb(250, 204, 21)) {}
  enum Page : uint8_t { LIST, WHERE, DETAIL, OPTIONS, DESK, ALARM } page = LIST;
  Data* real = nullptr;   // from the air and the file
  Data* d = nullptr;      // what is shown: real, or invented for a demo
  bool demo = false, loaded = false, metricWas = false;
  int sel = 0;            // LIST: 0 is the row of bands, then the sensors
  int top = 0;            // first visible row of cards
  int cur = 0;            // slot of the open sensor
  int view = 0;           // DETAIL: which graph, the last one is the facts page
  int deskSel = 0;
  Page cameFrom = LIST;
  ui::List opts;
  std::vector<uint8_t> optIds;
  ui::TextEntry entry;
  int editing = -1;       // limit being turned: 0 below, 1 above
  float editV = 0;
  // radio
  rf::Burst burst;
  int band = 0, pin = -1;
  bool radioOk = false, second = false;
  uint32_t tunedAt = 0, turnAt = 0, levelAt = 0, passAt = 0, enteredAt = 0, inputAt = 0;
  float level = 0;
  ui::Trace* trace = nullptr;
  // LEDs and alarm
  uint32_t flashAt = 0, sirenAt = 0, alarmAt = 0;
  uint16_t flashColor = 0;
  bool lit = false;
  int alarmSlot = 0;
  String alarmText;
  Page beforeAlarm = LIST;
  float foot = 1;         // desk view: the footer slides away when nobody touches the knob

  // ---------------------------------------------------------------- list of sensors
  int order(uint8_t* out) const {  // the kept ones first, then in the order of arrival
    int n = 0;
    for (int i = 0; i < MAX; i++) if (d->s[i].used && d->s[i].proven) out[n++] = i;
    std::sort(out, out + n, [this](uint8_t a, uint8_t b) {
      const Sensor &x = d->s[a], &y = d->s[b];
      if (x.kept() != y.kept()) return x.kept();
      return x.kept() || x.firstAt == y.firstAt ? a < b : x.firstAt < y.firstAt;
    });
    return n;
  }
  int deskOrder(uint8_t* out) const {
    uint8_t all[MAX];
    int n = 0, k = order(all);
    for (int i = 0; i < k; i++) if (d->s[all[i]].desk) out[n++] = all[i];
    return n;
  }
  String nameOf(const Sensor& s, bool brief = false) const {
    if (s.name[0]) return s.name;
    String n = s.model;
    if (brief) for (const char* w : {" sensor", " tire", " alarm"}) if (n.endsWith(w)) n.remove(n.length() - strlen(w));  // the picture says it
    for (auto& o : d->s) if (&o != &s && o.used && o.proven && !o.name[0] && !strcmp(o.model, s.model)) return n + " " + String(s.r.id % 100);
    return n;
  }

  bool ensure() {
    if (!real) real = makeData();
    if (!real) return false;
    if (!d) d = real;
    if (!loaded) { loaded = true; load(); }
    return true;
  }
  void load() {
    JsonDocument j;
    if (!store::load("/sensors.json", j)) return;
    metric = j["metric"] | false;
    int i = 0;
    for (JsonObject o : j["sensors"].as<JsonArray>()) {
      if (i >= MAX) break;
      Sensor& s = real->s[i++];
      strlcpy(s.model, ui::ascii(o["model"] | "").c_str(), sizeof s.model);
      strlcpy(s.name, ui::ascii(o["name"] | "").c_str(), sizeof s.name);
      s.r.id = o["id"] | 0u;
      s.r.channel = o["ch"] | -1;
      s.r.kind = (Reading::Kind)constrain(o["kind"] | 0, 0, (int)Reading::OTHER);
      s.band = constrain(o["band"] | 0, 0, BAND_N - 1);
      s.desk = o["desk"] | false;
      s.onOpen = o["open"] | false;
      s.below = o["below"] | NAN;
      s.above = o["above"] | NAN;
      s.used = s.proven = true;
    }
  }
  void save() {
    if (demo) return;
    JsonDocument j;
    j["metric"] = metric;
    JsonArray a = j["sensors"].to<JsonArray>();
    for (auto& s : real->s) {
      if (!s.used || !s.kept()) continue;
      JsonObject o = a.add<JsonObject>();
      o["model"] = s.model; o["name"] = s.name; o["id"] = s.r.id; o["ch"] = s.r.channel; o["kind"] = (int)s.r.kind; o["band"] = s.band;
      if (s.desk) o["desk"] = true;
      if (s.onOpen) o["open"] = true;
      if (!isnan(s.below)) o["below"] = s.below;
      if (!isnan(s.above)) o["above"] = s.above;
    }
    bool on = isOpen(this) && rf::ready();
    if (on) rf::capture(false);  // edges are lost while the flash is written
    if (!store::save("/sensors.json", j)) ui::toast("Could not save", col::bad);
    if (on) tune();
  }

  // ---------------------------------------------------------------- listening
  bool guarded(uint8_t& mask) const {  // an alarm on a door: it speaks once, so stay on its band
    mask = 0;
    bool door = false;
    for (auto& s : d->s) {
      if (!s.used) continue;
      if (s.onOpen) { mask |= 1 << s.band; door = true; }
      if (!isnan(s.below) || !isnan(s.above)) mask |= 1 << s.band;
    }
    return door;
  }
  uint8_t plan() const {
    if (pin >= 0) return 1 << pin;
    uint8_t mask;
    if (guarded(mask)) return mask;
    if (page == DESK) {
      for (auto& s : d->s) if (s.used && s.desk) mask |= 1 << s.band;
      if (mask) return mask;
    }
    return (1 << BAND_N) - 1;
  }
  void tune() {
    if (demo || !rf::ready()) return;
    rf::Tuning t;
    t.mhz = BANDS[band].mhz;
    tunedAt = millis();
    if (band == 1) {
      t.mod = rf::FSK, t.kbaud = 17.241f, t.devKhz = 38;
      radioOk = rf::packets(t, 0x2DD4, 32);
    } else {
      if (band == 5 || (band == 4 && !second)) t.mod = rf::FSK, t.kbaud = 40, t.bwKhz = 200;
      radioOk = rf::capture(true) && rf::listen(t);
    }
  }
  void go(int b) {
    band = b;
    second = false;
    turnAt = millis();
    tune();
  }
  // How many seconds the radio stays on this band.
  // An alarm on a door needs it nearly always there, so other bands get only a look now and then.
  uint32_t stay(uint8_t mask) const {
    uint8_t doors = 0;
    if (pin < 0) for (auto& s : d->s) if (s.used && s.onOpen) doors |= 1 << s.band;
    return doors >> band & 1 && mask != doors ? 600 : BANDS[band].seconds;
  }
  void schedule() {
    if (rf::hearing()) return;
    uint8_t mask = plan();
    uint32_t now = millis();
    if (!(mask >> band & 1) || now - turnAt > stay(mask) * 1000) {
      int b = band;
      do b = (b + 1) % BAND_N; while (!(mask >> b & 1));
      if (b != band) go(b);
      else turnAt = now;  // the only one: tuning again would just make it deaf for a moment
    } else if (band == 4 && now - tunedAt > (second ? 2000 : 6000)) {  // tires at 315 MHz speak in two ways
      second = !second;
      tune();
    }
  }
  void listen() {
    if (band == 1) {
      uint8_t b[32];
      float dbm;
      if (!rf::packet(b, dbm)) return;
      if (dbm > rf::floorDbm() + 8) d->signals[1]++;  // weaker ones are noise that looked like a start
      Reading r;
      if (decode::packet915(b, sizeof b, r)) { d->known[1]++; accept(r, dbm); }
      return;
    }
    if (!rf::burst(burst) || burst.us.size() < 48) return;  // shorter ones are crackle, every sensor sends more
    d->signals[band]++;
    Reading r;
    const int32_t* us = burst.us.data();
    size_t n = burst.us.size();
    bool ok = band < 4 && decode::sensor(us, n, burst.mhz, r);
    if (!ok && (band == 0 || band > 3)) ok = decode::tyre(us, n, burst.mhz, r);
    if (ok) { d->known[band]++; accept(r, burst.dbm); return; }
    auto& o = d->odd;
    o.mhz = burst.mhz, o.dbm = burst.dbm, o.at = burst.at, o.n = n;
    memcpy(o.us, us, min<size_t>(n, 400) * sizeof *us);
  }

  int slotFor(const Reading& r) {
    int spare = -1;
    uint32_t oldest = 0, now = millis();
    for (int i = 0; i < MAX; i++) {
      Sensor& s = d->s[i];
      if (s.used && s.r.id == r.id && s.r.channel == r.channel && !strcmp(s.model, r.model)) return i;
      uint32_t age = !s.used ? UINT32_MAX : s.kept() ? 0 : now - s.at + 1;
      if (age > oldest) oldest = age, spare = i;
    }
    if (spare < 0) return -1;
    Sensor& s = d->s[spare];
    if (s.used && page != LIST && page != WHERE && cur == spare) return -1;
    s = Sensor();
    strlcpy(s.model, r.model, sizeof s.model);
    s.r = r;
    s.used = true;
    s.firstAt = now;
    return spare;
  }
  void accept(const Reading& r, float dbm) {
    int slot = slotFor(r);
    if (slot < 0) return;
    Sensor& s = d->s[slot];
    uint32_t now = millis(), gap = s.at ? now - s.at : 0;
    int was = s.at ? s.r.open : -1;
    if (!s.heard) s.firstAt = now;
    if (gap > 8000 && (!s.every || gap < s.every)) s.every = gap;  // it hops, so the shortest gap is the real one
    s.heard++;
    s.at = now;
    s.dbm = dbm;
    s.band = band;
    s.r.kind = r.kind;
    s.r.checked = r.checked;
    auto keep = [](float& to, float from) { if (!isnan(from)) to = from; };
    keep(s.r.tempC, r.tempC); keep(s.r.humidity, r.humidity); keep(s.r.hPa, r.hPa); keep(s.r.kPa, r.kPa);
    keep(s.r.rainMm, r.rainMm); keep(s.r.windKmh, r.windKmh);
    if (r.open >= 0) s.r.open = r.open;
    if (r.lowBattery >= 0) s.r.lowBattery = r.lowBattery;
    if (isnan(s.rain0) || s.r.rainMm < s.rain0) s.rain0 = s.r.rainMm;  // less than before: it got a new battery
    note(s, now);
    if (r.open >= 0 && (r.open != was || (r.kind == Reading::MOTION && gap > 5000))) {
      memmove(s.changes + 1, s.changes, sizeof s.changes - sizeof *s.changes);
      s.changes[0] = {now, r.open == 1};
      s.changeN = min(s.changeN + 1, 5);
    }
    // Noise can look like a message once. So a new sensor has to say the same twice, or carry a strong checksum.
    bool strong = band == 1 || !strncmp(s.model, "Honeywell", 9) || !strncmp(s.model, "2GIG", 4);
    if (!s.proven && ((r.checked && (strong || r.times > 1)) || s.heard > 1)) {
      s.proven = true;
      if (page == LIST || page == WHERE) { sfx::tone(1047, 45, 0.3f); sfx::tone(1568, 70, 0.3f); }
      tellAll("new", slot);
    } else if (s.proven && (gap > 4000 || r.open != was)) tellAll("reading", slot);
    if (!s.proven) return;
    flashAt = now;
    flashColor = s.r.kind == Reading::WEATHER ? tempColor(s.r.tempC) : color;
    check(slot, was);
  }
  static void note(Sensor& s, uint32_t now) {
    Q a = s.mainQ(), b = s.sideQ();
    if (a == NONE) return;
    float x = s.value(a), y = s.value(b);
    s.h.add(now, x, y);
    auto range = [](float& lo, float& hi, float v) { if (isnan(v)) return; if (isnan(lo) || v < lo) lo = v; if (isnan(hi) || v > hi) hi = v; };
    range(s.low, s.high, x);
    range(s.low2, s.high2, y);
  }
  void forgetOld() {
    uint32_t now = millis();
    for (int i = 0; i < MAX; i++) {
      Sensor& s = d->s[i];
      if (!s.used || s.kept() || !s.at || (page == DETAIL && cur == i)) continue;
      uint32_t age = now - s.at;
      // Cars drive past and are gone. Nobody needs a record of them.
      if (age > (!s.proven ? 900000u : s.r.kind == Reading::TYRE ? 1800000u : 86400000u)) s.used = false;
    }
  }

  // ---------------------------------------------------------------- alarm
  void check(int slot, int was) {
    Sensor& s = d->s[slot];
    uint32_t now = millis();
    if (s.onOpen && s.r.open == 1 && (s.r.kind == Reading::MOTION ? !s.rangAt || now - s.rangAt > 60000 : was != 1))
      return ring(slot, s.r.kind == Reading::DOOR ? was == 0 ? "was opened" : "is open" : s.r.kind == Reading::MOTION ? "saw someone move" : "is sounding");
    Q q = s.mainQ();
    if (q != TEMP && q != TIRE) return;
    float v = s.value(q), slack = q == TEMP ? 0.5f : 5;
    if (isnan(v)) return;
    bool cold = v < s.below, hot = v > s.above;  // false for NAN, which is off
    if ((cold || hot) && !s.rang) {
      s.rang = true;
      ring(slot, num(q, v) + " " + unit(q) + (q == TIRE ? ", below " : cold ? ", colder than " : ", warmer than ") + num(q, cold ? s.below : s.above));
    } else if (s.rang && !(v < s.below + slack) && !(v > s.above - slack)) s.rang = false;
  }
  void ring(int slot, const String& text) {
    if (page != ALARM) beforeAlarm = page;
    if (entry.active()) entry = ui::TextEntry();
    d->s[slot].rangAt = alarmAt = millis();
    alarmSlot = slot;
    alarmText = text;
    sirenAt = 0;
    page = ALARM;
    noteActivity();
    tellAll("alarm", slot);
  }
  void lights() {
    uint32_t now = millis();
    if (page == ALARM) {
      if (now - alarmAt < 45000 && !demo && now - sirenAt > 1300) {
        sirenAt = now;
        for (float hz : {1319.0f, 988.0f, 1319.0f}) sfx::tone(hz, 130, 0.9f);
      }
      leds::fill(40 + 215 * fabsf(sinf(now / 260.0f)), 0, 0);
      leds::show();
      lit = true;
      return;
    }
    uint32_t age = now - flashAt;
    if (flashAt && age < 700 && (page == LIST || page == WHERE)) {
      leds::fill565(flashColor, 200 * (700 - age) / 700);
      leds::show();
      lit = true;
    } else if (lit) { leds::off(); lit = false; }
  }

  // ---------------------------------------------------------------- app
  void enter() override {
    page = LIST;
    sel = top = 0;
    pin = editing = -1;
    band = 0;
    trace = (ui::Trace*)heap_caps_calloc(1, sizeof(ui::Trace), MALLOC_CAP_SPIRAM);
    if (!ensure()) return;
    enteredAt = inputAt = passAt = millis();
    if (rf::begin()) go(0);
  }
  void exit() override {
    endDemo(false);
    rf::end();
    radioOk = false;
    burst = rf::Burst();
    free(trace);
    trace = nullptr;
    entry = ui::TextEntry();
    opts = ui::List();
    std::vector<uint8_t>().swap(optIds);
    if (page == ALARM) sfx::stop();
    page = LIST;
    leds::off();
    lit = false;
  }
  bool keepAwake() override {
    if (page == DESK || page == ALARM || millis() - enteredAt < 240000) return true;
    if (d) for (auto& s : d->s) if (s.used && s.alarmed()) return true;
    return false;
  }
  int fps() override {
    if (rf::hearing()) return 6;
    bool calm = millis() - inputAt > 3000;  // our own screen can be heard at 319 MHz while it is painted
    return calm && (page == DESK || (band == 3 && !demo && page != ALARM)) ? 6 : 25;
  }

  void open(int slot) { cur = slot; view = 0; page = DETAIL; }
  void openOptions() { page = OPTIONS; editing = -1; opts.clear(); fillOptions(); }

  void loop(const Input& in) override {
    if (!d) { if (in.back) goHome(); return; }
    uint32_t now = millis();
    if (in.any()) inputAt = now;
    if (!demo && rf::ready()) {
      d->listenedMs[band] += now - passAt;
      if (!radioOk && now - tunedAt > 1000) tune();
      listen();
      if (page != OPTIONS || !entry.active()) schedule();
      if (!rf::hearing() && now - levelAt > 90) {
        levelAt = now;
        float v = rf::rssi();
        level = constrain((v - rf::floorDbm() - 2) / 35, 0.0f, 1.0f);
        if (trace) trace->push(v);
      }
      static uint32_t oldAt = 0;
      if (now - oldAt > 10000) { oldAt = now; forgetOld(); }
    } else if (demo && now - levelAt > 90) {
      levelAt = now;
      level = max(0.0f, sinf(now / 700.0f) * sinf(now / 1900.0f)) * 0.8f;
      if (trace) trace->push(-98 + level * 45 + now % 7 * 0.4f);
    }
    passAt = now;
    lights();
    if (entry.handle(in)) return;
    if (demo && in.back) { endDemo(true); return; }
    switch (page) {
      case LIST: listLoop(in); break;
      case WHERE:
        if (in.turn) {
          int was = pin;
          pin = constrain(pin + in.turn, -1, BAND_N - 1);
          if (pin != was) { sfx::tick(); if (trace) trace->clear(); if (pin >= 0 && pin != band) go(pin); }
        }
        if (in.click || in.back) page = LIST;
        break;
      case DETAIL: {
        Sensor& s = d->s[cur];
        if (!s.used) { page = LIST; break; }
        int views = (s.sideQ() == NONE ? 1 : 2) + 1, was = view;
        view = constrain(view + in.turn, 0, views - 1);
        if (view != was) sfx::tick();
        if (in.click) openOptions();
        if (in.back) page = cameFrom;
        break;
      }
      case OPTIONS: optionsLoop(in); break;
      case DESK: {
        uint8_t o[MAX];
        int n = deskOrder(o);
        if (in.turn && n) { int was = deskSel; deskSel = constrain(deskSel + in.turn, 0, n - 1); if (was != deskSel) sfx::tick(); }
        if (in.click && deskSel < n) { cameFrom = DESK; open(o[deskSel]); }
        if (in.back) page = LIST;
        break;
      }
      case ALARM:
        if (in.any()) { page = beforeAlarm; sfx::stop(); }
        break;
    }
  }
  void listLoop(const Input& in) {
    uint8_t o[MAX];
    int n = order(o), was = sel;
    sel = constrain(sel + in.turn, 0, n);
    if (sel != was) sfx::tick();
    if (in.back) goHome();
    else if (in.hold) { page = DESK; deskSel = 0; foot = 1; }
    else if (in.click) {
      if (!sel) { page = WHERE; if (trace) trace->clear(); }
      else { cameFrom = LIST; open(o[sel - 1]); }
    }
  }

  // ---------------------------------------------------------------- options of one sensor
  enum Opt : uint8_t { NAME, ON_OPEN, BELOW, ABOVE, TRY, ON_DESK, UNITS, FORGET };
  void fillOptions() {
    Sensor& s = d->s[cur];
    int keep = opts.sel;
    opts.items.clear();
    optIds.clear();
    auto add = [&](Opt id, const String& label, const String& value, uint16_t c = col::text) { opts.add(label, value, c); optIds.push_back(id); };
    add(NAME, "Name", s.name[0] ? String(s.name) : String("give it one"));
    if (s.event()) add(ON_OPEN, s.r.kind == Reading::DOOR ? "Alarm when it opens" : s.r.kind == Reading::MOTION ? "Alarm when someone moves" : "Alarm when it goes off", s.onOpen ? "On" : "Off");
    Q q = s.mainQ();
    int digits = q == TIRE ? digitsFor(q) : 0;
    auto limit = [&](int which, float v) { return editing == which ? "< " + String(editV, digits) + " " + unit(q) + " >" : isnan(v) ? String("Off") : String(shown(q, v), digits) + " " + unit(q); };
    if (q == TEMP || q == TIRE) add(BELOW, q == TEMP ? "Alarm if colder than" : "Alarm if below", limit(0, s.below), editing == 0 ? color : col::text);
    if (q == TEMP) add(ABOVE, "Alarm if warmer than", limit(1, s.above), editing == 1 ? color : col::text);
    if (s.alarmed()) add(TRY, "Try the alarm", "");
    add(ON_DESK, "Show in desk view", s.desk ? "Yes" : "No");
    add(UNITS, units.pack() ? "Local units" : "Units", metric ? "Metric" : "US");
    add(FORGET, "Forget this sensor", "", col::bad);
    opts.sel = min(keep, (int)opts.items.size() - 1);
  }
  void setName(int slot, const String& n) {
    Sensor& s = d->s[slot];
    String t = ui::ascii(n);
    t.trim();
    bool had = s.name[0];
    strlcpy(s.name, t.c_str(), sizeof s.name);
    if (!had && s.name[0]) s.desk = true;
  }
  void optionsLoop(const Input& in) {
    Sensor& s = d->s[cur];
    if (!s.used) { page = LIST; return; }
    Q q = s.mainQ();
    if (editing >= 0) {
      float& limit = editing ? s.above : s.below;
      if (in.turn) { editV += in.turn * (q == TIRE && units.bar(metric) ? 0.1f : 1); sfx::tick(); }
      if (in.click || in.hold) {
        limit = in.hold ? NAN : stored(q, editV);
        s.rang = false;
        editing = -1;
        save();
        if (!in.hold) ui::toast("Works while Sensors is open", col::good, 2200);
      } else if (in.back) editing = -1;
      fillOptions();
      return;
    }
    if (in.back) { page = DETAIL; return; }
    int c = opts.handle(in);
    if (c < 0 || c >= (int)optIds.size()) return;
    switch (optIds[c]) {
      case NAME: entry.open("Name", s.name, sizeof s.name - 1, [this](const String& t) { setName(cur, t); save(); fillOptions(); }); break;
      case ON_OPEN:
        s.onOpen = !s.onOpen;
        s.rangAt = 0;
        save();
        ui::toast(s.onOpen ? "On while Sensors is open. Stays on " + String(BANDS[s.band].label) : String("Alarm off"), col::good, 2600);
        break;
      case BELOW: {
        editing = 0;
        float scale = q == TIRE && units.bar(metric) ? 10 : 1;
        if (!isnan(s.below)) editV = roundf(shown(q, s.below) * scale) / scale;
        else if (q == TIRE) editV = units.bar(metric) ? 1.9f : 28;
        else editV = units.celsius(metric) ? 2 : 36;
        break;
      }
      case ABOVE: editing = 1; editV = roundf(isnan(s.above) ? (units.celsius(metric) ? 28 : 82) : shown(q, s.above)); break;
      case TRY: ring(cur, "Only a test"); return;
      case ON_DESK: s.desk = !s.desk; save(); break;
      case UNITS:
        metric = !metric;
        save();
        if (units.pack()) ui::toast("Settings > Units takes priority", color);
        break;
      case FORGET: s.used = false; save(); page = LIST; sel = 0; ui::toast("Forgotten"); return;
    }
    fillOptions();
  }

  // ---------------------------------------------------------------- drawing: parts
  struct Show { String big, unit; uint16_t c; };
  Show show(const Sensor& s) const {
    if (s.event()) {
      if (!s.at || s.r.open < 0) return {"--", "", col::dim};
      bool on = s.r.open == 1;
      if (s.r.kind == Reading::DOOR) return {on ? "Open" : "Closed", "", on ? col::warn : col::good};
      if (s.r.kind == Reading::SMOKE) return {on ? "ALARM" : "Quiet", "", on ? col::bad : col::good};
      on = on && millis() - s.at < 60000;  // many never say that it is quiet again
      return {on ? "Motion" : "Quiet", "", on ? col::warn : col::good};
    }
    Q q = s.mainQ();
    if (q == NONE) return {s.at ? "Heard" : "--", "", col::text};
    float v = s.value(q);
    uint16_t c = isnan(v) ? col::dim : q == TEMP ? tempColor(v) : q == HUMID || q == RAINED ? WATER : col::text;
    return {num(q, v), unit(q), c};
  }
  String sideText(const Sensor& s) const {
    Q q = s.sideQ();
    if (q == NONE) return isnan(s.r.windKmh) || s.mainQ() == WIND ? "" : num(WIND, s.r.windKmh) + " " + unit(WIND);
    return num(q, s.value(q)) + (q == HUMID ? "%" : " " + String(unit(q)));
  }
  static bool stale(const Sensor& s) { return !s.at || millis() - s.at > (s.event() ? 7200000u : 900000u); }

  void bandCell(TFT_eSprite& g, int b, int x, int y, int w, bool chosen, uint8_t mask) {
    const int h = 21;
    bool on = b == band && radioOk, in = mask >> b & 1;
    uint16_t bg = on ? ui::blend(col::panel, color, 80) : col::panel, c = on ? col::text : in ? col::dim : col::line;
    g.fillRoundRect(x, y, w, h, 4, bg);
    bool wide = w > 60;  // room for the level
    int tx = x + (wide ? 5 : (w - 40) / 2);
    glyph(g, BANDS[b].kind, tx + 5, y + 10, 12, on ? color : c, bg);
    ui::text(g, BANDS[b].label, tx + 15, y + 2, c);
    if (on) {
      // what the antenna hears right now, and how long it stays here
      for (int k = 0; k < 3; k++) {
        int bh = 3 + (int)((3 + 9 * level) * fabsf(sinf(millis() / (150.0f + 40 * k) + k * 2)));
        if (wide) g.fillRect(x + w - 16 + k * 4, y + 16 - bh, 3, bh, color);
      }
      float left = 1 - (millis() - turnAt) / (stay(mask) * 1000.0f);
      bool stays = mask == (1 << b);
      g.fillRect(x + 3, y + h - 3, w - 6, 2, col::panel2);
      g.fillRect(x + 3, y + h - 3, stays ? w - 6 : max(1, (int)((w - 6) * constrain(left, 0.0f, 1.0f))), 2, color);
    }
    if (chosen) { g.drawRoundRect(x, y, w, h, 4, color); g.drawRoundRect(x + 1, y + 1, w - 2, h - 2, 3, color); }
  }
  void bandRow(TFT_eSprite& g, int y, bool chosen) {
    uint8_t mask = plan();
    for (int b = 0, x = 5; b < BAND_N; b++) {
      int w = b == band ? 66 : 46;
      bandCell(g, b, x, y, w, false, mask);
      x += w + 3;
    }
    if (chosen) for (int k = 0; k < 2; k++) g.drawRoundRect(2 + k, y - 2 + k, 316 - 2 * k, 25 - 2 * k, 5, color);
  }

  void cardDraw(TFT_eSprite& g, const Sensor& s, int x, int y, bool on) {
    const int w = 153, h = 48;
    Show v = show(s);
    uint32_t age = s.at ? millis() - s.at : 99999;
    uint16_t bg = on ? ui::blend(col::panel, color, 60) : col::panel;
    if (age < 900) bg = ui::blend(bg, v.c, 90 * (900 - age) / 900);  // it just spoke
    g.fillRoundRect(x, y, w, h, 6, bg);
    if (on) { g.drawRoundRect(x, y, w, h, 6, color); g.drawRoundRect(x + 1, y + 1, w - 2, h - 2, 5, color); }
    bool old = stale(s);
    glyph(g, s.r, x + 14, y + 12, 16, old ? col::dim : v.c == col::text ? color : v.c, bg);
    ui::text(g, ui::fit(g, nameOf(s, true), w - 27 - 38), x + 27, y + 4, s.name[0] ? col::text : ui::blend(col::dim, col::text, 120));
    ui::bars(g, x + w - 35, y + 4, isnan(s.dbm) ? -120 : s.dbm, old ? col::dim : color);
    int vx = x + 9 + ui::text(g, v.big, x + 8, y + 23, old ? col::dim : v.c, 3);
    ui::text(g, v.unit, vx + 2, y + 22, col::dim);
    int rx = x + w - 7;
    String side = sideText(s);
    if (side.length()) {
      int sw = ui::text(g, side, rx, y + 20, old ? col::dim : col::text, 1, ui::R);
      if (s.sideQ() == HUMID) drop(g, rx - sw - 11, y + 23, old ? col::dim : WATER);
    }
    int aw = ui::text(g, s.at ? ago(s.at, true) : String("waiting"), rx, y + 37, col::dim, 0, ui::R);
    if (s.r.lowBattery == 1) cell(g, rx - aw - 19, y + 36, col::bad);
  }

  // ---------------------------------------------------------------- drawing: pages
  void listDraw(TFT_eSprite& g) {
    ui::header(g, title, color);
    uint8_t o[MAX];
    int n = order(o);
    sel = min(sel, n);
    bandRow(g, 28, sel == 0);
    if (!n) {
      // A little mast with waves, so that it is clear that it is busy.
      int cx = 52, cy = 104;
      for (int k = 0; k < 3; k++) {
        float r = fmodf(millis() / 40.0f + k * 15, 45);
        g.drawCircle(cx, cy, r, ui::blend(color, col::bg, r * 255 / 45));
        g.drawCircle(cx, cy, r + 0.6f, ui::blend(color, col::bg, r * 255 / 45));
      }
      ui::icon(g, Icon::Sensor, cx, cy, 26, color, col::bg);
      ui::text(g, "Listening...", 108, 56, col::text, 2);
      static const char* const T[2][4] = {{"Weather stations, door, motion", "and smoke sensors, car tires.", "Most weather sensors speak", "only every 30 to 60 seconds."},
                                          {"Nothing here so far. Try near", "a window or outside. Tires", "only speak while they roll,", "door sensors when they move."}};
      for (int i = 0; i < 4; i++) ui::text(g, T[!demo && millis() - enteredAt > 240000][i], 108, 77 + i * 17, col::dim);
    } else {
      int rows = (n + 1) / 2, row = max(0, sel - 1) / 2;
      if (row < top) top = row;
      if (row > top + 1) top = row - 1;
      top = constrain(top, 0, max(0, rows - 2));
      for (int i = top * 2; i < min(n, top * 2 + 4); i++) cardDraw(g, d->s[o[i]], i % 2 ? 160 : 4, 53 + (i / 2 - top) * 50, sel == i + 1);
      if (rows == 1) {
        bool own = true;  // all named, so they are known
        for (int i = 0; i < n; i++) own &= d->s[o[i]].name[0] != 0;
        ui::text(g, own ? "Click one to see how it changed." : "Some of these may be a neighbor's.", SCREEN_W / 2, 107, col::dim, 1, ui::C);
        ui::text(g, own ? "Desk view shows them in big numbers." : "More bars mean that it is nearer.", SCREEN_W / 2, 125, col::dim, 1, ui::C);
      }
      if (rows > 2) {
        int th = 98 * 2 / rows;
        g.fillRoundRect(SCREEN_W - 4, 53, 3, 98, 1, col::panel);
        g.fillRoundRect(SCREEN_W - 4, 53 + (98 - th) * top / (rows - 2), 3, th, 1, color);
      }
    }
    ui::footer(g, n ? "Choose" : "", sel ? "Open" : "Where", "Back", "Desk view");
  }

  void whereDraw(TFT_eSprite& g) {
    ui::header(g, "Where it listens", color);
    uint8_t mask = plan();
    bool chosen = pin < 0;
    uint16_t bg = chosen ? ui::blend(col::panel, color, 80) : col::panel;
    g.fillRoundRect(4, 28, 42, 21, 4, bg);
    ui::text(g, "Auto", 25, 30, chosen ? col::text : col::dim, 1, ui::C);
    if (chosen) for (int k = 0; k < 2; k++) g.drawRoundRect(4 + k, 28 + k, 42 - 2 * k, 21 - 2 * k, 4 - k, color);
    for (int b = 0; b < BAND_N; b++) bandCell(g, b, 48 + b * 45, 28, 43, pin == b, mask);
    const Band& b = BANDS[band];
    int fx = 8 + digits(g, String(b.mhz, b.mhz == 433.92f ? 2 : 1), 8, 56, col::text);
    ui::text(g, "MHz", fx + 4, 83, col::dim);
    ui::text(g, b.what, SCREEN_W - 8, 53, color, 1, ui::R);
    ui::text(g, b.who, SCREEN_W - 8, 69, col::text, 1, ui::R);
    ui::text(g, b.when, SCREEN_W - 8, 85, col::dim, 1, ui::R);
    float lo = isnan(floorNow()) ? -110 : floorNow() - 6;
    if (trace) trace->draw(g, 4, 107, 206, 42, lo, lo + 60, color);
    if (trace && trace->n) ui::text(g, String((int)trace->at(trace->n - 1)) + " dBm", 10, 110, col::dim, 0);
    uint32_t all = d->signals[band], known = d->known[band];
    ui::text(g, all == 1 ? String("1 signal") : String(all) + " signals", 214, 109, col::text);
    ui::text(g, String(known) + " understood", 214, 129, known ? col::good : col::dim);
    ui::footer(g, pin < 0 ? "Stay on one" : "Change", "Done", "Back");
  }
  float floorNow() const { return demo ? -100 : rf::floorDbm(); }

  void dots(TFT_eSprite& g, int n, int on) {
    for (int i = 0; i < n; i++) g.fillCircle(SCREEN_W / 2 + (i * 2 - n + 1) * 5, 148, 2, i == on ? color : col::panel2);
  }
  void detailDraw(TFT_eSprite& g) {
    const Sensor& s = d->s[cur];
    ui::header(g, nameOf(s), color);
    int views = (s.sideQ() == NONE ? 1 : 2) + 1;
    view = min(view, views - 1);
    if (view == views - 1) factsDraw(g, s);
    else {
      if (s.event()) eventDraw(g, s);
      else valueDraw(g, s, view == 1);
      if (!s.name[0]) ui::text(g, s.r.kind == Reading::TYRE ? "From a car nearby. Yours? Click to name it." : "May be a neighbor's. Yours? Click to name it.", SCREEN_W / 2, 129, col::dim, 1, ui::C);
      else ui::text(g, s.at ? "Heard " + ago(s.at) : String("Not heard since the start"), SCREEN_W / 2, 129, col::dim, 1, ui::C);
    }
    dots(g, views, view);
    ui::footer(g, "More", "Options", "Back");
  }
  void valueDraw(TFT_eSprite& g, const Sensor& s, bool second) {
    Q q = second ? s.sideQ() : s.mainQ();
    if (q == NONE) { ui::message(g, "Heard", ago(s.at), color); return; }
    float v = s.value(q), lo = second ? s.low2 : s.low, hi = second ? s.high2 : s.high;
    uint16_t c = isnan(v) ? col::dim : q == TEMP ? tempColor(v) : q == HUMID || q == RAINED ? WATER : color;
    String t = num(q, v);
    int w = digits(g, t, 8, 32, c);
    ui::text(g, unit(q), 12 + w, 32, col::dim, 2);
    // Up to two more facts, the important ones first.
    int y = 86, rows = 0;
    auto row = [&](const char* label, const String& value, uint16_t vc) {
      if (rows++ > 1) return;
      ui::text(g, value, 9 + ui::text(g, label, 9, y, col::dim) + 6, y, vc);
      y += 18;
    };
    if (s.r.lowBattery == 1) row("Battery", "low", col::bad);
    if (q != TEMP && !isnan(s.r.tempC)) row("Temperature", num(TEMP, s.r.tempC) + " " + unit(TEMP), tempColor(s.r.tempC));
    if (q != HUMID && !isnan(s.r.humidity)) row(s.r.kind == Reading::OTHER ? "Moisture" : "Humidity", num(HUMID, s.r.humidity) + "%", WATER);
    if (q != WIND && !isnan(s.r.windKmh)) row("Wind", num(WIND, s.r.windKmh) + " " + unit(WIND), col::text);
    if (s.r.kind != Reading::RAIN && !isnan(s.r.rainMm)) row("Rain", num(RAINED, s.value(RAINED)) + " " + unit(RAINED), WATER);
    if (!isnan(s.r.hPa)) row("Air", num(AIR, s.r.hPa) + " " + unit(AIR), col::text);
    if (s.r.lowBattery == 0) row("Battery", "fine", col::good);
    if (rows < 2) row("Signal", isnan(s.dbm) ? String("none yet") : String((int)s.dbm) + " dBm", col::text);
    // the graph
    const int gx = 156, gy = 46, gw = 158, gh = 58;
    ui::text(g, s.r.kind == Reading::OTHER && q == HUMID ? "Soil moisture" : qName(q), gx, 27, col::text);
    if (s.h.n) ui::text(g, "since " + clockAt(s.h.from), gx + gw, 27, col::dim, 1, ui::R);
    g.fillRoundRect(gx, gy, gw, gh, 4, col::panel);
    if (s.h.n) for (int k = 1; k < 4; k++) g.drawFastHLine(gx + 2, gy + gh * k / 4, gw - 4, ui::blend(col::panel, col::line, 140));
    if (s.h.n) curve(g, s.h, second, q, gx + 3, gy + 2, gw - 6, gh - 4, lo, hi, c, col::panel);
    else ui::text(g, "Waiting for it", gx + gw / 2, gy + gh / 2 - 8, col::dim, 1, ui::C);
    if (isnan(lo)) return;
    if (q == RAINED) { ui::text(g, "Fell since then", gx, 107, col::dim); return; }
    int lx = gx + ui::text(g, "Low ", gx, 107, col::dim);
    ui::text(g, num(q, lo), lx, 107, q == TEMP ? tempColor(lo) : col::text);
    int hw = ui::text(g, num(q, hi), gx + gw, 107, q == TEMP ? tempColor(hi) : col::text, 1, ui::R);
    ui::text(g, "High ", gx + gw - hw, 107, col::dim, 1, ui::R);
  }
  void eventDraw(TFT_eSprite& g, const Sensor& s) {
    Show v = show(s);
    if (s.r.kind == Reading::DOOR) doorPicture(g, 22, 34, 48, 76, s.r.open == 1, v.c);
    else glyph(g, s.r, 46, 74, 64, v.c, col::bg);
    ui::text(g, v.big, 88, 42, v.c, 3);
    ui::text(g, s.changeN ? millis() - s.changes[0].at < 5000 ? String("just now") : "for " + ago(s.changes[0].at, true) : String(""), 88, 69, col::dim);
    if (s.r.lowBattery >= 0) ui::text(g, s.r.lowBattery ? "Battery low" : "Battery fine", 88, 91, s.r.lowBattery ? col::bad : col::dim);
    const int x = 196, w = 118;
    g.fillRoundRect(x, 29, w, 96, 5, col::panel);
    ui::text(g, "Last changes", x + 8, 32, col::dim);
    if (!s.changeN) ui::text(g, "none yet", x + 8, 54, col::dim);
    for (int i = 0; i < min<int>(s.changeN, 4); i++) {
      const Change& c = s.changes[i];
      int y = 51 + i * 18;
      uint16_t cc = c.open ? s.r.kind == Reading::SMOKE ? col::bad : col::warn : col::good;
      g.fillCircle(x + 12, y + 8, 3, cc);
      String word = s.r.kind == Reading::DOOR ? c.open ? "open" : "closed" : c.open ? s.r.kind == Reading::SMOKE ? "alarm" : "motion" : "quiet";
      ui::text(g, word, x + 21, y, col::text);
      if (net::timeValid() || millis() - c.at > 5000) ui::text(g, net::timeValid() ? clockAt(c.at) : ago(c.at, true), x + w - 7, y, col::dim, 1, ui::R);
    }
  }
  void factsDraw(TFT_eSprite& g, const Sensor& s) {
    int n = 0;
    auto row = [&](const char* k, const String& v, uint16_t c = col::text) {
      int y = 26 + n++ * 33 / 2;
      ui::text(g, k, 10, y, col::dim);
      ui::text(g, ui::fit(g, v, 206), 104, y, c);
    };
    char id[12];
    snprintf(id, sizeof id, "%X", (unsigned)s.r.id);
    row("Model", s.model);
    row("Number", String(id) + (s.r.channel >= 0 ? ", channel " + String(s.r.channel) : String("")));
    row("Radio", String(BANDS[s.band].mhz, 2) + " MHz" + (isnan(s.dbm) ? String("") : ", " + String((int)s.dbm) + " dBm"));
    row("Heard", !s.heard ? String("not since the start") : s.heard == 1 ? "once, " + ago(s.at) : String(s.heard) + " times, " + ago(s.at));
    if (s.every && s.heard > 2 && !s.event()) row("Speaks", "about every " + (s.every < 100000 ? String((s.every + 500) / 1000) + " s" : String((s.every + 30000) / 60000) + " min"));
    row("Battery", s.r.lowBattery < 0 ? "it does not tell" : s.r.lowBattery ? "low, change it soon" : "fine", s.r.lowBattery == 1 ? col::bad : s.r.lowBattery ? col::text : col::good);
    row("Checked", !s.at ? "waiting for it" : s.r.checked ? "the message arrived whole" : "this kind has no checksum");
  }

  void optionsDraw(TFT_eSprite& g) {
    const Sensor& s = d->s[cur];
    ui::header(g, nameOf(s), color);
    opts.draw(g, color);
    if (editing >= 0) ui::footer(g, "Change", "Set", "Cancel", "Off");
    else ui::footer(g, "Choose", "Change");
  }

  void tile(TFT_eSprite& g, const Sensor& s, int x, int y, int w, int h, bool on) {
    Show v = show(s);
    bool old = stale(s), hot = s.event() && s.r.open == 1 && v.c != col::good && !old;
    uint16_t c = old ? col::dim : v.c, bg = hot ? ui::blend(col::panel, v.c, 60) : col::panel;
    g.fillRoundRect(x, y, w, h, 7, bg);
    if (on) { g.drawRoundRect(x, y, w, h, 7, color); g.drawRoundRect(x + 1, y + 1, w - 2, h - 2, 6, color); }
    bool big = h > 90, wide = w > 200, number = !s.event() && s.at && s.mainQ() != NONE && v.big != "--";
    // The history lies along the bottom. In small tiles it needs the room of the footer.
    int ch = big ? h / 3 : h - 50;
    if (!s.event() && s.h.n && ch > 9) curve(g, s.h, false, s.mainQ(), x + 6, y + h - ch - 4, w - 12, ch, s.low, s.high, ui::blend(bg, c, 200), bg);
    glyph(g, s.r, x + 14, y + 13, 16, c == col::text ? color : c, bg);
    String side = old ? s.at ? ago(s.at, !big) : String("waiting") : sideText(s);
    uint16_t sc = old ? col::dim : col::text;
    int nw = w - 34;
    if (s.r.lowBattery == 1) { cell(g, x + w - 21, y + 9, col::bad); nw -= 18; }
    else if (big && !wide && number && side.length()) {  // beside the name
      int sw = ui::text(g, side, x + w - 9, y + 5, sc, 1, ui::R);
      if (!old && s.sideQ() == HUMID) drop(g, x + w - 20 - sw, y + 8, WATER);
      nw -= sw + 14;
    }
    ui::text(g, ui::fit(g, nameOf(s, true), nw), x + 27, y + 5, col::text);
    if (big && number) {
      g.setTextFont(6);
      int tw = g.textWidth(v.big), nx = x + (wide ? 16 : (w - tw - 12) / 2), ny = y + (h - ch - 21 - 48) / 2 + 24;
      digits(g, v.big, nx, ny, c);
      ui::text(g, v.unit, nx + tw + 4, ny, col::dim, 2);
      if (wide) {
        ui::text(g, side, x + w - 14, ny + 4, sc, 3, ui::R);
        if (!old && s.sideQ() == HUMID) ui::text(g, "humidity", x + w - 14, ny + 30, col::dim, 1, ui::R);
      }
    } else if (big) {
      ui::text(g, v.big, x + w / 2, y + h / 2 - 17, c, 3, ui::C);
      ui::text(g, s.changeN ? "since " + clockAt(s.changes[0].at) : side, x + w / 2, y + h / 2 + 13, col::dim, 1, ui::C);
    } else {
      int nx = x + 9 + ui::text(g, v.big, x + 8, y + 25, c, 3);
      nx += 2 + ui::text(g, v.unit, nx + 1, y + 24, col::dim);
      if (s.event() && w > 120) side = s.changeN ? clockAt(s.changes[0].at) : "";
      if (nx + 2 + ui::textW(g, side) <= x + w - 7) ui::text(g, side, x + w - 7, y + 29, sc, 1, ui::R);
    }
  }
  void deskDraw(TFT_eSprite& g) {
    uint8_t o[MAX];
    int n = deskOrder(o);
    bool touched = millis() - inputAt < 5000 || !n;
    ui::ease(foot, touched ? 1 : 0, 120);
    // clock line
    if (net::timeValid()) {
      time_t t = time(nullptr);
      struct tm m;
      localtime_r(&t, &m);
      char day[24];
      strftime(day, sizeof day, "%A, %b %e", &m);
      int x = 10 + ui::text(g, clockAt(millis()), 8, 4, col::text, 3);
      ui::text(g, day, x + 6, 9, col::dim);
    } else ui::text(g, "Sensors", 8, 5, col::text, 2);
    glyph(g, BANDS[band].kind, 276, 14, 12, radioOk || demo ? color : col::dim, col::bg);
    ui::text(g, BANDS[band].label, 286, 7, col::dim);
    if (!n) {
      ui::message(g, "Nothing on the desk yet", "Open a sensor, give it a name like Porch,\nand it shows up here in big numbers.", color);
    } else {
      deskSel = min(deskSel, n - 1);
      int first = deskSel / 6 * 6, k = min(6, n - first);
      int cols = k == 1 ? 1 : k < 5 ? 2 : 3, rows = k < 3 ? 1 : 2;
      int y0 = 31, y1 = 167 - (int)(foot * 18), gap = 4;
      int w = (312 - gap * (cols - 1)) / cols, h = (y1 - y0 - gap * (rows - 1)) / rows;
      for (int i = 0; i < k; i++) tile(g, d->s[o[first + i]], 4 + i % cols * (w + gap), y0 + i / cols * (h + gap), k == 3 && i == 2 ? 312 : w, h, touched && first + i == deskSel);
    }
    if (foot > 0.95f) ui::footer(g, n > 1 ? "Choose" : "", n ? "Open" : "", "All sensors");
  }

  void alarmDraw(TFT_eSprite& g) {
    const Sensor& s = d->s[alarmSlot];
    float p = 0.5f + 0.5f * sinf((millis() - alarmAt) / 260.0f);
    uint16_t back = ui::blend(rgb(60, 8, 12), rgb(150, 20, 26), 255 * p);
    g.fillRect(0, 0, SCREEN_W, SCREEN_H - ui::FOOT, back);
    if (s.r.kind == Reading::DOOR) doorPicture(g, 30, 32, 56, 88, s.r.open == 1, col::text);
    else glyph(g, s.r, 58, 76, 78, col::text, back);
    ui::text(g, ui::fit(g, nameOf(s), 196, 3), 114, 34, col::text, 3);
    ui::paragraph(g, alarmText, 114, 66, 196, 2, col::text);
    ui::text(g, "at " + clockAt(alarmAt), 114, 106, ui::blend(back, col::text, 170));
    ui::footer(g, "", "OK, stop the alarm", "");
  }

  void draw(TFT_eSprite& g) override {
    if (!d) { ui::header(g, title, color); ui::message(g, "Out of memory", "Restart T-Kit and try again.", color); ui::footer(g, "", ""); return; }
    if (entry.active()) { entry.draw(g, color); return; }
    if (!demo && !rf::ready()) {
      ui::header(g, title, color);
      ui::message(g, "The radio does not answer", "Leave this app and open it again.\nIf that does not help, restart T-Kit.", col::bad);
      ui::footer(g, "", "");
      return;
    }
    switch (page) {
      case LIST: listDraw(g); break;
      case WHERE: whereDraw(g); break;
      case DETAIL: detailDraw(g); break;
      case OPTIONS: optionsDraw(g); break;
      case DESK: deskDraw(g); break;
      case ALARM: alarmDraw(g); break;
    }
  }

  // ---------------------------------------------------------------- commands
  const char* help() override {
    return "list | history <n> | name <n> <text> | alarm <n> open|off|try|below <x>|above <x> | desk [<n> on|off] | forget <n> | units f|c | band auto|433|915|345|319|315|tires433 | bands | odd (the last signal it did not understand)";
  }
  static const char* kindName(Reading::Kind k) {
    static const char* const N[] = {"weather", "door", "motion", "tire", "rain", "smoke", "other"};
    return N[k];
  }
  void tell(JsonObject o, int i) const {
    const Sensor& s = d->s[i];
    auto f = [&](const char* k, float v, int digits) { if (!isnan(v)) o[k] = serialized(String(v, digits)); };
    o["n"] = i + 1;
    if (s.name[0]) o["name"] = s.name;
    o["model"] = s.model;
    o["id"] = s.r.id;
    if (s.r.channel >= 0) o["channel"] = s.r.channel;
    o["kind"] = kindName(s.r.kind);
    o["mhz"] = serialized(String(BANDS[s.band].mhz, 2));
    f("tempC", s.r.tempC, 1);
    f("tempF", s.r.tempC * 1.8f + 32, 1);
    f("humidity", s.r.humidity, 0);
    f("windKmh", s.r.windKmh, 1);
    f("rainMm", s.r.rainMm, 1);
    f("hPa", s.r.hPa, 1);
    f("tirePsi", s.r.kPa / 6.8948f, 1);
    if (units.bar(metric)) f("tireBar", shown(TIRE, s.r.kPa), 1);
    if (s.r.open >= 0) o[s.r.kind == Reading::DOOR ? "open" : "active"] = s.r.open == 1;
    if (s.r.lowBattery >= 0) o["lowBattery"] = s.r.lowBattery == 1;
    f("dbm", s.dbm, 0);
    o["heard"] = s.heard;
    if (s.at) o["agoS"] = (millis() - s.at) / 1000;
    if (s.desk) o["desk"] = true;
    if (s.onOpen) o["alarmOnOpen"] = true;
    f("alarmBelow", isnan(s.below) ? NAN : shown(s.mainQ(), s.below), 1);
    f("alarmAbove", isnan(s.above) ? NAN : shown(s.mainQ(), s.above), 1);
  }
  void tellUnits(JsonDocument& j) const {
    j["units"] = unit(TEMP);
    j["pressureUnit"] = unit(TIRE);
    j["windUnit"] = unit(WIND);
    j["rainUnit"] = unit(RAINED);
  }
  void tellAll(const char* what, int slot) {
    if (demo || !cmd::listening()) return;
    JsonDocument j;
    j["event"] = "sensors";
    j["what"] = what;
    tellUnits(j);
    if (!strcmp(what, "alarm")) j["text"] = alarmText;
    tell(j["sensor"].to<JsonObject>(), slot);
    cmd::event(j);
  }
  void where(JsonDocument& j) const {
    j["listening"] = radioOk;
    if (!radioOk) return;
    j["band"] = BANDS[band].id;
    j["mhz"] = serialized(String(BANDS[band].mhz, 2));
    j["auto"] = pin < 0;
    j["dbm"] = (int)rf::rssi();
    j["quietDbm"] = (int)rf::floorDbm();
  }

  bool command(const String& verb, const String& args) override {
    if (verb == "demo") {
      if (!isOpen(this)) { cmd::error("open sensors first"); return true; }
      startDemo(args.toInt());
      return true;
    }
    if (demo && isOpen(this)) endDemo(true);
    if (!ensure()) { cmd::error("out of memory, restart T-Kit"); return true; }
    int sp = args.indexOf(' ');
    String first = sp < 0 ? args : args.substring(0, sp), rest = sp < 0 ? String() : args.substring(sp + 1);
    rest.trim();
    int slot = first.toInt() - 1;
    bool valid = slot >= 0 && slot < MAX && d->s[slot].used && d->s[slot].proven;
    auto need = [&]() { if (!valid) cmd::error("no sensor with that number, see sensors list"); return valid; };
    JsonDocument j;
    if (verb == "list") {
      where(j);
      tellUnits(j);
      JsonArray a = j["sensors"].to<JsonArray>();
      uint8_t o[MAX];
      int n = order(o);
      for (int i = 0; i < min(n, 18); i++) tell(a.add<JsonObject>(), o[i]);
      if (n > 18) j["more"] = n - 18;
      if (!n) j["hint"] = radioOk ? "nothing heard yet. Weather sensors speak every 16 to 60 s, all bands take 3 minutes" : "open sensors to listen";
      cmd::reply(j);
    } else if (verb == "history") {
      if (!need()) return true;
      const Sensor& s = d->s[slot];
      j["n"] = slot + 1;
      j["stepS"] = s.h.step / 1000;
      j["firstAgoS"] = s.h.n ? (millis() - s.h.from) / 1000 : 0;
      j["value"] = qName(s.mainQ());
      JsonArray a = j["points"].to<JsonArray>();
      int digits = max(1, digitsFor(s.mainQ()));
      for (int i = 0; i < s.h.n; i++) if (isnan(s.h.a[i])) a.add(nullptr); else a.add(serialized(String(shown(s.mainQ(), s.h.a[i]), digits)));
      j["unit"] = unit(s.mainQ());
      JsonArray c = j["changes"].to<JsonArray>();
      for (int i = 0; i < s.changeN; i++) { JsonObject e = c.add<JsonObject>(); e["open"] = s.changes[i].open; e["agoS"] = (millis() - s.changes[i].at) / 1000; }
      cmd::reply(j);
    } else if (verb == "name") {
      if (!need()) return true;
      setName(slot, rest);
      save();
      cmd::ok();
    } else if (verb == "alarm") {
      if (!need()) return true;
      Sensor& s = d->s[slot];
      Q q = s.mainQ();
      int s2 = rest.indexOf(' ');
      String what = s2 < 0 ? rest : rest.substring(0, s2);
      String value = s2 < 0 ? String("") : rest.substring(s2 + 1);
      float v = value.toFloat();
      if (!strpbrk(value.c_str(), "0123456789") || fabsf(v) > 999) v = NAN;
      if (what == "try") {
        if (!isOpen(this)) { cmd::error("open sensors first"); return true; }
        ring(slot, "Only a test");
        cmd::ok();
        return true;
      }
      if (what == "off") s.onOpen = false, s.below = s.above = NAN;
      else if (what == "open" && s.event()) s.onOpen = true, s.rangAt = 0;
      else if ((what == "below" || what == "above") && !isnan(v) && (q == TEMP || q == TIRE)) (what == "below" ? s.below : s.above) = stored(q, v), s.rang = false;
      else { cmd::error("use: alarm <n> off, try, open (doors, motion), below <x> or above <x> (temperature or tires, in the chosen unit)"); return true; }
      save();
      JsonDocument j;
      j["ok"] = true;
      if (what != "off") j["note"] = isOpen(this) ? "works while the Sensors app is open" : "works only while the Sensors app is open: send open sensors";
      cmd::reply(j);
    } else if (verb == "desk") {
      if (!args.length()) {
        if (!isOpen(this)) { cmd::error("open sensors first"); return true; }
        page = DESK;
        deskSel = 0;
        cmd::ok();
        return true;
      }
      if (!need()) return true;
      d->s[slot].desk = rest != "off";
      save();
      cmd::ok();
    } else if (verb == "forget") {
      if (!need()) return true;
      d->s[slot].used = false;
      save();
      cmd::ok();
    } else if (verb == "units") {
      if (args != "f" && args != "c") { cmd::error("f or c"); return true; }
      metric = args == "c";
      save();
      cmd::ok();
    } else if (verb == "band") {
      int b = args == "auto" ? -1 : -2;
      for (int i = 0; i < BAND_N; i++) if (args == BANDS[i].id) b = i;
      if (b < -1) { cmd::error("auto, 433, 915, 345, 319, 315 or tires433"); return true; }
      if (!isOpen(this)) { cmd::error("open sensors first"); return true; }
      pin = b;
      if (b >= 0) go(b);
      where(j);
      cmd::reply(j);
    } else if (verb == "bands") {
      where(j);
      JsonArray a = j["bands"].to<JsonArray>();
      for (int i = 0; i < BAND_N; i++) {
        JsonObject o = a.add<JsonObject>();
        o["band"] = BANDS[i].id; o["mhz"] = serialized(String(BANDS[i].mhz, 2)); o["for"] = BANDS[i].what;
        o["seconds"] = d->listenedMs[i] / 1000; o["signals"] = d->signals[i]; o["understood"] = d->known[i];
      }
      int waiting = 0;
      for (auto& s : d->s) waiting += s.used && !s.proven;
      j["heardOnce"] = waiting;  // not shown until they speak again
      cmd::reply(j);
    } else if (verb == "odd") {
      auto& o = d->odd;
      if (!o.n) { cmd::error("nothing yet"); return true; }
      j["mhz"] = serialized(String(o.mhz, 2));
      j["dbm"] = (int)o.dbm;
      j["agoS"] = (millis() - o.at) / 1000;
      j["pulses"] = o.n;
      JsonArray a = j["us"].to<JsonArray>();
      for (uint32_t i = 0; i < min<uint32_t>(o.n, 400); i++) a.add(o.us[i]);
      cmd::reply(j);
    } else return false;
    if (page == OPTIONS && isOpen(this)) fillOptions();
    return true;
  }

  // ---------------------------------------------------------------- demo: invented sensors, no radio
  static constexpr int PAGES = 20;
  Sensor& invent(int i, Reading::Kind k, const char* model, const char* name, float temp, float hum, float dbm, uint32_t agoS) {
    Sensor& s = d->s[i];
    s = Sensor();
    strlcpy(s.model, model, sizeof s.model);
    strlcpy(s.name, name, sizeof s.name);
    s.desk = name[0];
    s.r.kind = k;
    s.r.id = 0x2F15 + i * 977;
    s.r.channel = i % 3 + 1;
    s.r.checked = true;
    s.r.lowBattery = 0;
    s.used = s.proven = true;
    s.dbm = dbm;
    s.heard = 240 + i;
    s.every = 31000;
    uint32_t now = millis();
    // Six hours of a day, ending with the value given.
    for (int m = 360; m >= 0; m -= 2) {
      float x = m / 360.0f;
      s.r.tempC = temp - 4.2f * sinf(x * 3.1f) + 0.35f * sinf(m * 0.7f) * x;
      s.r.humidity = isnan(hum) ? NAN : constrain(hum + 11 * sinf(x * 3.3f) + sinf(m * 0.9f) * x, 5.0f, 99.0f);
      note(s, now - agoS * 1000 - m * 60000u);
    }
    s.firstAt = s.h.from;
    s.at = now - agoS * 1000;
    return s;
  }
  void inventEvents(Sensor& s, bool open, std::initializer_list<uint32_t> minutes) {
    s.h.n = 0;
    s.low = s.high = s.r.tempC = s.r.humidity = NAN;
    s.r.open = open;
    for (uint32_t m : minutes) { s.changes[s.changeN++] = {millis() - m * 60000u, open}; open = !open; if (s.changeN == 5) break; }
  }
  void inventTire(Sensor& s, float kPa) {
    s.h.n = 0;
    s.low = s.high = s.low2 = s.high2 = NAN;
    s.r.kPa = kPa;
    for (int m = 24; m >= 0; m--) { s.r.kPa = kPa - 0.8f * m * (m > 12 ? 0.8f : 1); s.r.tempC = 31 - m * 0.4f; note(s, s.at - m * 30000u); }
  }
  void startDemo(int n) {
    if (n < 1 || n > PAGES) { cmd::error("demo 1 to " + String(PAGES)); return; }
    if (rf::ready()) { rf::idle(); rf::capture(false); }
    if (!demo) { Data* p = makeData(); if (!p) { cmd::error("out of memory"); return; } d = p; metricWas = metric; }
    else { d->~Data(); new (d) Data(); }
    demo = radioOk = true;
    entry = ui::TextEntry();
    band = 0; pin = -1; sel = 1; top = 0; view = 0; editing = -1; foot = 1; cameFrom = LIST;
    turnAt = millis() - 21000;
    inputAt = enteredAt = millis();
    const auto W = Reading::WEATHER;
    invent(0, W, "Acurite Tower", "Porch", 3.4f, 61, -58, 12);
    invent(1, W, "Ambient WH31", "Bedroom", 21.2f, 44, -49, 41);
    inventEvents(invent(2, Reading::DOOR, "Honeywell 5800", "Front door", 0, NAN, -63, 340), true, {5, 47, 49, 190, 192});
    inventTire(invent(3, Reading::TYRE, "Hyundai/Kia tire", "", 0, NAN, -71, 65), 231);
    Sensor& barn = invent(4, W, "LaCrosse TX141", "", 14.8f, 71, -83, 180);
    barn.r.lowBattery = 1;
    inventEvents(invent(5, Reading::MOTION, "GE motion sensor", "", 0, NAN, -77, 20), true, {0, 22, 61});
    for (int i = 0; i < 6; i++) d->s[i].band = "012403"[i] - '0';
    d->signals[0] = 214; d->known[0] = 187; d->signals[1] = 61; d->known[1] = 58; d->signals[4] = 9; d->known[4] = 6;
    if (trace) { trace->clear(); for (int i = 0; i < 150; i++) trace->push(-98 + (i % 47 > 38 ? 34 : 0) + (i * 7 % 5)); }
    auto rain = [&](int i, const char* name) {
      Sensor& s = invent(i, Reading::RAIN, "Ecowitt WH40", name, 0, NAN, -66, 30);
      s.h.n = 0; s.low = s.high = s.r.tempC = NAN; s.rain0 = 120;
      for (int m = 180; m >= 0; m -= 2) { s.r.rainMm = 120 + (m > 120 ? 0 : m > 40 ? (120 - m) * 0.09f : 7.2f); note(s, s.at - m * 60000u); }
    };
    cur = 0;
    switch (n) {
      case 1: page = LIST; break;
      case 2: for (auto& s : d->s) s.used = false; sel = 0; page = LIST; break;
      case 3: for (int i = 2; i < MAX; i++) d->s[i].used = false; sel = 2; page = LIST; break;
      case 4: page = DETAIL; break;
      case 5: page = DETAIL; view = 1; break;
      case 6: page = DETAIL; view = 2; break;
      case 7: page = DETAIL; cur = 2; break;
      case 8: page = DETAIL; cur = 3; break;
      case 9: page = DETAIL; cur = 4; break;
      case 10: page = DETAIL; cur = 5; break;
      case 11: rain(6, "Rain gauge"); page = DETAIL; cur = 6; break;
      case 12: openOptions(); break;
      case 13: d->s[0].below = 2.2222f; openOptions(); opts.sel = 1; editing = 0; editV = metric ? 2 : 36; fillOptions(); break;
      case 14: page = DESK; for (int i : {1, 2, 3, 4, 5}) d->s[i].desk = false; break;
      case 15: page = DESK; d->s[1].desk = false; break;
      case 16: page = DESK; d->s[4].desk = true; strcpy(d->s[4].name, "Barn"); break;
      case 17: page = DESK; for (int i : {3, 4, 5}) d->s[i].desk = true; strcpy(d->s[3].name, "Truck"); strcpy(d->s[4].name, "Barn"); strcpy(d->s[5].name, "Hall"); break;
      case 18: page = DESK; for (auto& s : d->s) s.desk = false; break;
      case 19: d->s[2].onOpen = true; beforeAlarm = LIST; alarmSlot = 2; alarmText = "was opened"; alarmAt = millis(); page = ALARM; break;
      case 20: page = WHERE; pin = 0; break;
    }
    JsonDocument j;
    j["ok"] = true;
    j["pages"] = PAGES;
    cmd::reply(j);
  }
  void endDemo(bool again) {
    if (!demo) return;
    demo = false;
    metric = metricWas;  // units tried in the demo do not stay
    d->~Data();
    free(d);
    d = real;
    page = LIST;
    sel = top = 0;
    pin = editing = -1;
    if (trace) trace->clear();
    radioOk = false;
    if (again && rf::ready()) go(0);
  }
};
}  // namespace
App* sensorsApp() { static SensorsApp a; return &a; }
