// "Smart Life" (Tuya) devices. They obey anybody on the home network who has their key, and the key only comes from the maker's cloud:
// the owner gives this T-Kit the two texts of a free developer project once, it fetches keys and lists of settings, then all is local.
// Keys and the owner's texts live in /tuya.json only. They never go into a reply, an event, a log or a Device.
#include <WiFi.h>
#include <esp_random.h>
#include <mbedtls/aes.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <mbedtls/md5.h>
#include <mbedtls/sha256.h>
#include <sys/time.h>
#include "smart_in.h"
#include "smart_tuya_proto.h"

namespace smart {
namespace tuya {
void md5(const void* p, size_t n, uint8_t out[16]) { mbedtls_md5_ret((const uint8_t*)p, n, out); }
void sha256(const void* p, size_t n, uint8_t out[32]) { mbedtls_sha256_ret((const uint8_t*)p, n, out, 0); }
void hmac(const void* key, size_t kn, const void* p, size_t n, uint8_t out[32]) { mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const uint8_t*)key, kn, (const uint8_t*)p, n, out); }
void ecb(const uint8_t key[16], bool encrypt, uint8_t* p, size_t n) {
  mbedtls_aes_context a;
  mbedtls_aes_init(&a);
  if (encrypt) mbedtls_aes_setkey_enc(&a, key, 128); else mbedtls_aes_setkey_dec(&a, key, 128);
  alignas(16) uint8_t b[16];  // the chip's AES wants memory it can reach, the messages lie in the big slow one
  for (size_t i = 0; i + 16 <= n; i += 16) {
    memcpy(b, p + i, 16);
    mbedtls_aes_crypt_ecb(&a, encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT, b, b);
    memcpy(p + i, b, 16);
  }
  mbedtls_aes_free(&a);
}
bool gcm(const uint8_t key[16], bool encrypt, const uint8_t iv[12], const void* aad, size_t an, uint8_t* p, size_t n, uint8_t tag[16]) {
  mbedtls_gcm_context g;
  mbedtls_gcm_init(&g);
  int r = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, key, 128);
  if (!r) r = encrypt ? mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, n, iv, 12, (const uint8_t*)aad, an, p, p, 16, tag)
                      : mbedtls_gcm_auth_decrypt(&g, n, iv, 12, (const uint8_t*)aad, an, tag, 16, p, p);
  mbedtls_gcm_free(&g);
  return !r;
}
void random(void* p, size_t n) { esp_fill_random(p, n); }
}  // namespace tuya
using namespace tuya;

constexpr int GEARS = MAX_DEVICES;
struct Gear {  // what is known about one device, found or not
  char id[32], key[17], name[32], model[32];
  uint8_t version;               // 31 .. 35, 0 = not known yet
  bool old, worked, spec, fresh; // old: see Session. worked: the key was right once. spec: the maker's list of settings came. fresh: still to be asked for it
  uint8_t hung;                  // how often in a row it hung up at the hello
  uint8_t n;
  Point p[MAX_POINTS];
  char* ranges;                  // the choices of all its points
};
struct Box { char id[48], secret[80], region[8]; Gear g[GEARS]; };
static Box* box = nullptr;
static std::atomic<bool> dirty{false};

static Gear* gear(const char* id, bool make = false) {
  if (!box || !id || !*id) return nullptr;
  for (Gear& g : box->g) if (!strcmp(g.id, id)) return &g;
  if (make) for (Gear& g : box->g) if (!*g.id) { free(g.ranges); memset(&g, 0, sizeof g); copy(g.id, id); return &g; }
  return nullptr;
}
static bool keyed(const Gear* g) { return g && *g->key; }
static Point* point(Gear& g, int id) {
  for (int i = 0; i < g.n; i++) if (g.p[i].id == id) return &g.p[i];
  return nullptr;
}
static const char* choice(const Point& p, int i) {  // "" past the end
  const char* c = p.range ? p.range : "";
  while (i-- > 0 && *c) c += strlen(c) + 1;
  return c;
}
static const char* offered(const Point* p, const char* what) {  // the device's own spelling, nullptr = it has no such choice
  if (p) for (const char* c = choice(*p, 0); *c; c += strlen(c) + 1) if (!strcasecmp(c, what)) return c;
  return nullptr;
}

// ---------------------------------------------------------------- the settings as they are on the device
static void first(Point& p, JsonVariantConst v) {  // a setting nobody described: guessed from what it says
  p.guessed = p.writes = true;
  snprintf(p.code, sizeof p.code, "%d", p.id);
  snprintf(p.name, sizeof p.name, "Setting %d", p.id);
  p.step = 1;
  if (v.is<bool>()) p.kind = P_SWITCH;
  else if (v.is<int>()) { int n = v; p.kind = P_NUMBER; p.max = n <= 100 ? 100 : n <= 255 ? 255 : n <= 1000 ? 1000 : n < 1000000 ? n * 2 : n; if (n < 0) p.min = n * 2; }
  else { int f = colourForm(v | ""); p.kind = f == 12 || f == 14 ? P_COLOUR : P_TEXT; p.max = f == 12 ? 1000 : 255; }
}
// Without the maker's list: bulbs and most things with a light number their settings in one of two ways.
static void guess(Gear& g) {
  static const char MODES_[] = "white\0colour\0scene\0music\0";
  static const char* const NAMES[2][5] = {{"switch_led", "work_mode", "bright_value", "temp_value", "colour_data"}, {"switch_led", "work_mode", "bright_value_v2", "temp_value_v2", "colour_data_v2"}};
  Point* high = point(g, 20);
  int from = high && high->kind == P_SWITCH ? 20 : 1;  // a plug that measures tells its voltage as number 20
  Point *sw = point(g, from), *mode = point(g, from + 1);
  if (!sw || sw->kind != P_SWITCH) return;
  bool bulb = mode && (mode->kind == P_CHOICE || !strcmp(mode->text, "white") || !strncmp(mode->text, "colour", 6) || !strncmp(mode->text, "scene", 5) || !strcmp(mode->text, "music"));
  Point *b = point(g, from + 2), *c = point(g, from + 4);
  bool fine = from == 20 || (b && b->max > 255) || (c && colourForm(c->text) == 12);  // counts to 1000, not to 255
  for (int i = 0; i < (bulb ? 5 : 1); i++) {
    static const PointKind K[] = {P_SWITCH, P_TEXT, P_NUMBER, P_NUMBER, P_COLOUR};
    Point* p = point(g, from + i);
    if (!p || !p->guessed || p->kind != K[i]) continue;
    copy(p->code, bulb ? NAMES[from == 20][i] : "switch");
    readable(p->code, p->name, sizeof p->name);
    if (i == 1) { p->kind = P_CHOICE; p->range = MODES_; }
    if (i == 2) { p->min = fine ? 10 : 25; p->max = fine ? 1000 : 255; }
    if (i == 3) { p->min = 0; p->max = fine ? 1000 : 255; }
  }
}
static bool learn(Gear& g, const char* text, size_t n) {  // {"dps":{..}} or {"data":{"dps":{..}}}
  JsonDocument j(&psram);
  if (!n || deserializeJson(j, text, n)) return false;
  JsonObjectConst dps = j["dps"];
  if (dps.isNull()) dps = j["data"]["dps"];
  if (dps.isNull()) return false;
  Lock l;
  for (JsonPairConst kv : dps) {
    int id = atoi(kv.key().c_str());
    JsonVariantConst v = kv.value();
    if (id < 1 || id > 255 || v.isNull()) continue;
    Point* p = point(g, id);
    if (!p) {
      if (g.n == MAX_POINTS) continue;
      p = &g.p[g.n++];
      *p = Point();
      p->id = id;
      first(*p, v);
    }
    if (p->wanted || (p->touchedAt && millis() - p->touchedAt < 1000)) continue;
    p->known = true;
    if (v.is<bool>()) { p->value = v.as<bool>(); if (p->kind != P_SWITCH) copy(p->text, p->value ? "true" : "false"); }
    else if (v.is<int>()) { p->value = v; if (p->kind != P_NUMBER) snprintf(p->text, sizeof p->text, "%d", p->value); if (p->guessed && p->value > p->max) p->max = p->value; }
    else copy(p->text, v | "");
  }
  if (!g.spec) guess(g);
  return true;
}

// ---------------------------------------------------------------- one connection. Many of these devices only have room for one, so it is given back soon
enum { GOOD = 1, NOBODY = 0, SILENT = -1, WRONG = -2, SAYS_NO = -3, OLD = -4 };
static Link line;
static Session s;
static char with[32] = "";  // whose connection it is
static uint8_t *in = nullptr, *out = nullptr;
static size_t inN = 0, used = 0;
constexpr size_t OUT = 1600;

void tuyaDrop() { line.close(); *with = 0; inN = used = 0; }
static int receive(Frame& f, int ms) {  // 1 = a message, 0 = it hung up, SILENT, WRONG
  if (used) { memmove(in, in + used, inN -= used); used = 0; }
  uint32_t t0 = millis();
  for (;;) {
    int k = frameSize(in, inN);
    if (k < 0) return WRONG;
    if (k) { used = k; return unpack(s, in, k, f) ? 1 : WRONG; }
    int left = ms - (int)(millis() - t0), r = line.read(in + inN, FRAME - inN, left > 0 ? left : 0);
    if (r <= 0) return r;
    inN += r;
  }
}
static int reach(Gear& g, uint32_t ip) {
  if (line.fd >= 0 && line.ip == ip && !strcmp(with, g.id) && s.version == g.version && millis() - line.usedAt < 12000) return GOOD;
  tuyaDrop();
  if (!in) in = (uint8_t*)heap_caps_malloc(FRAME + OUT, MALLOC_CAP_SPIRAM);
  if (!in) return SILENT;
  out = in + FRAME;
  if (!line.open(ip, PORT, false, 1500)) return NOBODY;
  s = Session();
  {
    Lock l;
    memcpy(s.real, g.key, 16);
    copy(with, g.id);
  }
  memcpy(s.key, s.real, 16);
  s.version = g.version;
  s.old = g.old;
  if (s.version < 34) return GOOD;
  Frame f;
  int r = line.write(out, hello(s, out, OUT)) ? receive(f, 2000) : 0;
  size_t n = r == 1 ? helloDone(s, f, out, OUT) : 0;
  if (n && line.write(out, n)) { g.hung = 0; return GOOD; }
  tuyaDrop();
  if (r == 0 && g.hung < 3) g.hung++;  // so does one with another key, but also one that is busy with the phone: only a row of them counts
  return r == WRONG || (r == 1 && !n) || (r == 0 && g.hung == 3) ? WRONG : SILENT;
}
static int talk(Gear& g, uint32_t ip, bool changing, const char* dps) {  // asks for everything or changes something
  for (int go = 0; go < 2; go++) {
    bool before = line.fd >= 0 && !strcmp(with, g.id);
    int r = reach(g, ip);
    if (r != GOOD) return r;
    static char body[1000];
    uint8_t cmd;
    size_t n = changing ? change(s, g.id, time(nullptr), dps, body, sizeof body, cmd) : question(s, g.id, time(nullptr), dps, body, sizeof body, cmd);
    n = n ? pack(s, cmd, body, n, out, OUT) : 0;
    if (!n) return SAYS_NO;
    r = 0;
    if (line.write(out, n)) {
      uint32_t t0 = millis();
      for (int k = 0; k < 8; k++) {
        Frame f;
        int left = (changing ? 1500 : 2500) - (int)(millis() - t0);
        r = receive(f, left > 0 ? left : 0);
        if (r != 1) break;
        if (f.ret && f.n && strstr(f.text, "data unvalid") && !changing && !s.old && s.version >= 32 && s.version < 35) return OLD;
        if (f.ret) return SAYS_NO;
        bool news = learn(g, f.text, f.n);
        if (changing ? f.cmd != ALIVE : news && (f.cmd != STATUS || s.old)) return GOOD;  // some confirm a change only by telling the new state
      }
    }
    tuyaDrop();
    if (!before || aborted()) return r == 1 ? SILENT : r == 0 ? SILENT : r;  // an older connection may have been shut just now: once more with a new one
  }
  return SILENT;
}
static int askAll(Gear& g, uint32_t ip) {
  int r = g.old ? OLD : talk(g, ip, false, "{}");
  if (r != OLD) return r;
  if (!g.old) { g.old = s.old = true; dirty = true; }
  static const uint8_t PART[][2] = {{2, 11}, {11, 21}, {21, 31}, {50, 61}, {61, 71}, {100, 111}, {111, 121}, {121, 131}, {131, 141}};
  char names[256];
  bool any = false;
  auto ask = [&](const std::function<bool(int)>& in_) {
    size_t w = snprintf(names, sizeof names, "{\"1\":null");
    for (int i = 2; i < 256 && w < sizeof names - 14; i++) if (in_(i)) w += snprintf(names + w, sizeof names - w, ",\"%d\":null", i);
    snprintf(names + w, sizeof names - w, "}");
    r = talk(g, ip, false, names);
    any |= r == GOOD;
  };
  if (g.n) ask([&](int i) { return point(g, i) != nullptr; });
  else for (auto& p : PART) { ask([&](int i) { return i >= p[0] && i < p[1]; }); if (r == NOBODY || r == WRONG || aborted()) break; }
  return any ? GOOD : r;
}
static int askIt(Gear& g, uint32_t ip) {  // finds out the version if nobody told it
  if (g.version) return askAll(g, ip);
  int worst = SILENT;
  for (uint8_t v : {33, 34, 35, 31}) {
    g.version = v;
    int r = askAll(g, ip);
    if (r == GOOD) { dirty = true; return r; }
    if (r == WRONG) worst = r;
    if (r == NOBODY || aborted()) { g.version = 0; return r; }
    g.old = false;
  }
  g.version = 0;
  return worst;
}

// ---------------------------------------------------------------- as one of the lights everybody else knows
struct Parts { Point *power = nullptr, *mode = nullptr, *bright = nullptr, *white = nullptr, *colour = nullptr; };
static Parts parts(Gear& g) {
  auto of = [&](PointKind k, std::initializer_list<const char*> codes) -> Point* {
    for (const char* c : codes) for (int i = 0; i < g.n; i++) if (g.p[i].kind == k && g.p[i].writes && !strcasecmp(g.p[i].code, c)) return &g.p[i];
    return nullptr;
  };
  Parts p;
  p.power = of(P_SWITCH, {"switch", "switch_led", "led_switch", "switch_1", "switch_led_1", "power"});
  p.mode = of(P_CHOICE, {"work_mode"});
  p.bright = of(P_NUMBER, {"bright_value_v2", "bright_value", "bright_value_1"});
  p.white = of(P_NUMBER, {"temp_value_v2", "temp_value"});
  p.colour = of(P_COLOUR, {"colour_data_v2", "colour_data"});
  return p;
}
static bool look_(const char* mode) { return !strcasecmp(mode, "white") || !strcasecmp(mode, "colour"); }  // the two that are no effects
static int toPercent(const Point& p) { return p.max > p.min ? clampInt(1 + ((p.value - p.min) * 99L + (p.max - p.min) / 2) / (p.max - p.min), 1, 100) : 100; }
static int fromPercent(const Point& p, int percent) { return p.min + (long)(clampInt(percent, 1, 100) - 1) * (p.max - p.min) / 99; }
static const char* effectAt(const Point& mode, int n) {  // 1 .. for all choices but white and color
  for (const char* c = choice(mode, 0); *c; c += strlen(c) + 1) if (!look_(c) && !--n) return c;
  return "";
}
static void describe(Gear& g, Device& d) {
  Lock l;
  Parts p = parts(g);
  copy(d.name, *g.name ? g.name : "Smart Life device");
  copy(d.model, g.model);
  d.switches = p.power;
  d.colours = p.colour;
  d.dims = p.bright || p.colour;
  d.whites = p.white;
  d.effects = p.mode && *effectAt(*p.mode, 1);
}
static void show(Gear& g, Device& d) {  // its settings -> how the light looks
  Lock l;
  Parts p = parts(g);
  d.on = p.power ? p.power->value : true;
  const char* mode = p.mode ? p.mode->text : "";
  Colour c;
  bool have = p.colour && readColour(p.colour->text, p.colour->max, c), colour = have && (p.mode ? !strcasecmp(mode, "colour") : !p.bright);
  if (have) { d.hue = c.hue; d.sat = c.sat; }
  if (colour) d.level = max(1, c.val);
  else if (p.bright) d.level = p.bright->known ? toPercent(*p.bright) : -1;
  d.kelvin = colour ? 0 : p.white ? 2700 + (toPercent(*p.white) - 1) * 3800 / 99 : 4000;
  d.effect = d.effects ? 0 : -1;
  if (d.effects && !look_(mode)) for (int i = 1; *effectAt(*p.mode, i); i++) if (!strcmp(effectAt(*p.mode, i), mode)) d.effect = i;
}
int tuyaEffects(const Device& d) {
  if (!box) return 0;  // the invented pictures: nothing was started, not even the lock
  Lock l;
  Gear* g = gear(d.path);
  Parts p;
  if (g) p = parts(*g);
  int n = 0;
  if (p.mode) while (*effectAt(*p.mode, n + 1)) n++;
  return n ? n + 1 : 0;
}
const char* tuyaEffect(const Device& d, int i) {  // main loop only. The names are made on the spot, a picture needs a handful of them
  if (!i) return "No effect";
  if (!box) return "";
  static char name[8][28];
  static uint8_t turn = 0;
  Lock l;
  Gear* g = gear(d.path);
  Parts p;
  if (g) p = parts(*g);
  const char* e = p.mode && i > 0 ? effectAt(*p.mode, i) : "";
  if (!*e) return "";
  char* to = name[turn++ % 8];
  readable(e, to, sizeof name[0]);
  return to;
}
static Went went(Gear& g, Device& d, int r) {
  if (r == GOOD) { if (!g.worked) { g.worked = true; dirty = true; } d.trouble = FINE; return OK_; }
  if (aborted()) return GIVEN_UP;
  if (r == SAYS_NO) return REFUSED;
  if (r == WRONG || (r == SILENT && !g.worked)) { d.trouble = WRONG_KEY; return OK_; }
  return NO_ANSWER;
}
static bool knock(uint32_t ip) {
  Link l;
  bool there = l.open(ip, PORT, false, 1200);
  l.close();
  return there;
}
static struct Called { uint32_t ip; char about[72]; } called[12];  // the last ones that said where they are

bool tuyaWho(uint32_t ip, const char* about, Device& d) {  // about: id, version and product number on three lines. Nothing = the owner typed the address
  if (*about < '0') { about = ""; for (Called& c : called) if (c.ip == ip) about = c.about; }
  char id[32], known[72];
  size_t n = strcspn(about, "\n");
  snprintf(id, sizeof id, "%.*s", (int)min(n, sizeof id - 1), about);
  Gear *g, *maybe[GEARS];
  int left = 0;
  {
    Lock l;
    g = gear(id);
    if (!*id) {  // the one that is there already, or one of ours that was not found yet
      for (Gear& x : box->g) {
        char full[44];
        snprintf(full, sizeof full, "tuya-%s", x.id);
        Device o;
        if (!*x.id || !*x.key) continue;
        bool on = get(full, o) && o.online;
        if (on && o.ip == ip) { maybe[0] = &x; left = 1; break; }
        if (!on) maybe[left++] = &x;
      }
      if (left == 1) g = maybe[0];
    }
    if (g && about[n] && about[n + 1] == '3' && about[n + 2] == '.' && isdigit((uint8_t)about[n + 3])) {
      uint8_t v = clampInt(30 + about[n + 3] - '0', 31, 35);
      if (g->version != v) { g->version = v; g->old = false; dirty = true; }
    }
  }
  for (int i = 0; left > 1 && i < left && !g; i++) {  // it only talks to its own key. 3.1 tells everybody, so that proves nothing
    Gear& x = *maybe[i];
    uint8_t version = x.version, hung = x.hung, points = x.n;
    bool old = x.old;
    int r = askIt(x, ip);
    if (r == GOOD && x.version > 31) { g = &x; break; }
    Lock l;
    if (r == GOOD) x.n = points;  // what it just learned belongs to another one
    x.version = version; x.hung = hung; x.old = old;
    if (r == NOBODY || aborted()) return false;
  }
  if (g && !*id) { snprintf(known, sizeof known, "%s\n\n", g->id); about = known; copy(id, g->id); }
  if (*id) snprintf(d.id, sizeof d.id, "tuya-%s", id);
  else { snprintf(d.id, sizeof d.id, "tuya-at-%s", IPAddress(ip).toString().c_str()); for (char* c = d.id; *c; c++) if (*c == '.') *c = '-'; }
  copy(d.name, "Smart Life device");
  copy(d.about, about);
  copy(d.path, id);
  if (!keyed(g)) { d.trouble = NEEDS_KEY; return knock(ip); }
  int r = askIt(*g, ip);
  if (r == NOBODY || aborted()) return false;
  went(*g, d, r);
  describe(*g, d);
  if (!d.trouble) show(*g, d);
  return true;
}
Went tuyaAsk(Device& d, bool open) {
  Gear* g = gear(d.path);
  if (!keyed(g)) { d.trouble = NEEDS_KEY; return millis() - d.heardAt < 40000 || knock(d.ip) ? OK_ : aborted() ? GIVEN_UP : NO_ANSWER; }
  Went w = went(*g, d, askIt(*g, d.ip));
  if (!open) tuyaDrop();
  if (w == OK_ && !d.trouble) { describe(*g, d); show(*g, d); }  // without the maker's list what it can do only shows in its answer
  return w == REFUSED ? NO_ANSWER : w;
}
Went tuyaTell(Device& d, Want& w, const char*& why) {
  Gear* g = gear(d.path);
  if (!keyed(g)) { d.trouble = NEEDS_KEY; why = "It needs its key first"; return REFUSED; }
  static char body[900];
  {
    Lock l;
    JsonDocument j(&psram);
    Parts p = parts(*g);
    auto put = [&](Point* q, int value, const char* text) {
      if (!q) return;
      char name[5];
      snprintf(name, sizeof name, "%d", q->id);
      if (text && text != q->text) copy(q->text, text);
      if (q->kind == P_SWITCH || q->kind == P_NUMBER) q->value = value;
      q->known = true;
      q->wanted = false;
      q->touchedAt = millis() | 1;
      if (q->kind == P_SWITCH) j[name] = (bool)value;
      else if (q->kind == P_NUMBER) j[name] = value;
      else j[name] = String(q->text);
    };
    auto mode = [&](const char* m) { if (const char* c = offered(p.mode, m)) put(p.mode, 0, c); };
    bool colour = w.what & Want::COLOUR || (!(w.what & (Want::WHITE | Want::EFFECT)) && w.what & Want::LEVEL && p.colour && (p.mode ? !strcasecmp(p.mode->text, "colour") : !p.bright));
    int level = w.what & Want::LEVEL ? w.level : d.level > 0 ? d.level : 100;
    if (w.what & Want::ON) put(p.power, w.on, nullptr);
    if (colour && p.colour) {
      char digits[72];
      int form = colourForm(p.colour->text);
      Colour c;
      c.hue = w.what & Want::COLOUR ? w.hue : d.hue;
      c.sat = w.what & Want::COLOUR ? w.sat : d.sat;
      c.val = level;
      writeColour(c, form ? form : p.colour->max > 255 ? 12 : 14, p.colour->max, digits, sizeof digits);
      if (w.what & Want::COLOUR) mode("colour");
      put(p.colour, 0, digits);
    } else if (w.what & Want::LEVEL && p.bright) put(p.bright, fromPercent(*p.bright, w.level), nullptr);
    if (w.what & Want::WHITE) {
      bool was = p.mode && !strcasecmp(p.mode->text, "white");
      mode("white");
      if (p.white) put(p.white, fromPercent(*p.white, 1 + (clampInt(w.kelvin, 2700, 6500) - 2700) * 99 / 3800), nullptr);
      if (!was && !(w.what & Want::LEVEL) && p.bright && d.level > 0) put(p.bright, fromPercent(*p.bright, d.level), nullptr);
    }
    if (w.what & Want::EFFECT && p.mode) {
      if (w.effect > 0) { const char* e = effectAt(*p.mode, w.effect); if (*e) put(p.mode, 0, e); }
      else mode(p.colour && (!p.bright || !d.kelvin) ? "colour" : "white");
    }
    if (w.what & Want::POINT && p.colour && p.colour->wanted && !(p.mode && p.mode->wanted)) mode("colour");  // else it would keep the color for later
    if (w.what & Want::POINT) for (int i = 0; i < g->n; i++) if (g->p[i].wanted) put(&g->p[i], g->p[i].value, g->p[i].text);
    if (!j.size()) return OK_;
    if (measureJson(j) >= sizeof body) { why = "That is too much at once"; return REFUSED; }
    serializeJson(j, body, sizeof body);
  }
  if (!g->version) { int r = askIt(*g, d.ip); if (r != GOOD) { Went x = went(*g, d, r); why = "It doesn't take its key. Fetch the keys once more"; return x == OK_ ? REFUSED : x; } }
  int r = talk(*g, d.ip, true, body);
  Went x = went(*g, d, r);
  if (r == GOOD) { show(*g, d); return OK_; }
  if (r == SAYS_NO) why = "It said no to that";
  else if (x == OK_) { why = "It doesn't take its key. Fetch the keys once more"; return REFUSED; }
  else why = "No answer. Close the Smart Life app, many only talk to one at a time";
  return x;
}
void tuyaForgo(const Device& d) {
  Lock l;
  if (Gear* g = gear(d.path)) for (int i = 0; i < g->n; i++) { g->p[i].wanted = false; g->p[i].touchedAt = 0; }
}

// ---------------------------------------------------------------- finding them. They call out every few seconds on two ports; the newest only answer a call on a third
void tuyaSaid(uint32_t ip, uint8_t* p, size_t n) {
  char* text = tuya::found(p, n);
  char id[32], version[6], product[24], about[72];
  if (!text || !field(text, "gwId", id, sizeof id) || !idOk(id)) return;
  if (!field(text, "version", version, sizeof version) || !idOk(version)) *version = 0;
  if (!field(text, "productKey", product, sizeof product) || !idOk(product)) *product = 0;
  snprintf(about, sizeof about, "%s\n%s\n%s", id, version, product);
  Called* c = &called[0];
  for (Called& x : called) if (x.ip == ip || (c->ip && !x.ip)) { c = &x; if (x.ip == ip) break; }
  c->ip = ip;
  copy(c->about, about);
  candidate(TUYA, ip, PORT, about);
  heardFrom(ip, "", "Smart Life device", "Smart Life", "", Icon::Light, 5);
}
void tuyaTurn() {  // one socket takes turns on the three ports, sockets are scarce
  static uint8_t step = 0;
  static uint32_t next = 0;
  if (line.fd >= 0 && millis() - line.usedAt > 7000) tuyaDrop();
  if ((int32_t)(millis() - next) < 0) return;
  static const struct { uint16_t port, ms; } TURN[] = {{7000, 2000}, {6667, 6500}, {6666, 5500}};
  auto& t = TURN[step++ % 3];
  next = millis() + t.ms;
  listenOn(t.port);
  if (t.port != 7000) return;
  uint8_t m[160];
  size_t n = callOut(WiFi.localIP().toString().c_str(), m, sizeof m);
  sendTo((uint32_t)WiFi.localIP() | ~(uint32_t)WiFi.subnetMask(), 7000, m, n, ASK_TUYA);
}

// ---------------------------------------------------------------- the maker's list of settings: from the cloud or from the file
struct Fresh { Point p[MAX_POINTS]; int n; char text[12 * 1024]; size_t at; };
static Fresh* fresh() { return (Fresh*)ps_calloc(1, sizeof(Fresh)); }
static void choices(Fresh& f, Point& p, JsonArrayConst range) {
  p.range = f.text + f.at;
  for (JsonVariantConst v : range) {
    String c = v.as<String>();
    if (!c.length() || c.length() > 60 || f.at + c.length() + 3 > sizeof f.text) continue;
    memcpy(f.text + f.at, c.c_str(), c.length() + 1);
    f.at += c.length() + 1;
  }
  f.text[f.at++] = 0;
}
static void describePoint(Fresh& f, int id, const char* code, const char* name, const char* type, bool writes, JsonVariantConst spec) {
  if (id < 1 || id > 255 || !*code || f.n == MAX_POINTS || f.at + 2 > sizeof f.text) return;
  for (int i = 0; i < f.n; i++) if (f.p[i].id == id) return;
  Point& p = f.p[f.n++];
  p = Point();
  p.id = id;
  p.writes = writes;
  plain(p.code, code);
  for (char* c = p.code; *c; c++) if (*c == ' ') *c = '_';
  plain(p.name, name);
  if (!*p.name || strpbrk(p.name, "?_") || !strcasecmp(p.name, code)) readable(p.code, p.name, sizeof p.name);
  p.step = 1;
  switch (*type | 32) {
    case 'b': p.kind = !strncasecmp(type, "bitmap", 6) ? P_RAW : P_SWITCH; break;
    case 'e': p.kind = P_CHOICE; choices(f, p, spec["range"]); break;
    case 'v': case 'i': case 'f': case 'd':
      p.kind = P_NUMBER;
      p.min = spec["min"] | 0;
      p.max = spec["max"] | 100;
      p.step = max(1, spec["step"] | 1);
      p.scale = clampInt(spec["scale"] | 0, 0, 4);
      plain(p.unit, spec["unit"] | "");
      if (!strcmp(p.unit, "?") || !strcmp(p.unit, "?C")) copy(p.unit, "C");
      if (!strcmp(p.unit, "?F")) copy(p.unit, "F");
      break;
    case 's': case 'j':
      p.kind = strstr(code, "colour") || strstr(code, "color") ? P_COLOUR : P_TEXT;
      p.max = spec["v"]["max"] | (strstr(code, "_v2") ? 1000 : 255);
      break;
    default: p.kind = P_RAW;
  }
  if (p.kind == P_RAW && !strncasecmp(type, "bitmap", 6)) p.writes = false;
}
static void install(Gear& g, Fresh& f) {  // takes the list, keeps the values. Main loop only: the app looks at the choices from there
  char* text = f.at ? (char*)ps_malloc(f.at) : nullptr;
  if (f.at && !text) return;
  Lock l;
  for (int i = 0; i < f.n; i++) {
    Point& p = f.p[i];
    if (p.range) p.range = text + (p.range - f.text);
    if (const Point* o = point(g, p.id)) { p.known = o->known; p.value = o->value; copy(p.text, o->text); }
  }
  if (text) memcpy(text, f.text, f.at);
  std::swap(g.ranges, text);
  memcpy(g.p, f.p, sizeof g.p);
  g.n = f.n;
  g.spec = f.n;
  free(text);
}

// ---------------------------------------------------------------- the file
void tuyaLoad() {
  Lock l;
  if (!box) box = (Box*)ps_calloc(1, sizeof(Box));
  memset(called, 0, sizeof called);
  JsonDocument j(&psram);
  if (!box || !store::load("/tuya.json", j)) return;
  copy(box->id, j["id"] | ""); copy(box->secret, j["secret"] | ""); copy(box->region, j["region"] | "");
  Fresh* f = fresh();
  for (JsonVariantConst v : j["devices"].as<JsonArrayConst>()) {
    Gear* g = idOk(v["id"] | "") ? gear(v["id"], true) : nullptr;
    if (!g) continue;
    copy(g->key, v["key"] | ""); plain(g->name, v["name"] | ""); plain(g->model, v["model"] | "");
    g->version = v["version"] | 0;
    g->old = v["old"] | false;
    g->worked = v["ok"] | false;
    if (!f) continue;
    memset(f, 0, sizeof *f);
    for (JsonVariantConst q : v["settings"].as<JsonArrayConst>()) describePoint(*f, q["id"] | 0, q["code"] | "", q["name"] | "", q["type"] | "", !(q["fixed"] | false), q["spec"]);
    if (f->n) install(*g, *f);
  }
  free(f);
}
void tuyaSave(bool now) {
  static uint32_t since = 0;
  if (!box || !dirty) { since = 0; return; }
  if (!since) since = millis() | 1;
  if (!now && millis() - since < 3000) return;
  dirty = false;
  JsonDocument j(&psram);
  {
    Lock l;
    if (*box->id) { j["id"] = box->id; j["secret"] = box->secret; j["region"] = box->region; }
    for (const Gear& g : box->g) {
      if (!*g.id) continue;
      JsonObject v = j["devices"].add<JsonObject>();
      v["id"] = g.id; v["key"] = g.key; v["name"] = g.name; v["model"] = g.model; v["version"] = g.version;
      if (g.old) v["old"] = true;
      if (g.worked) v["ok"] = true;
      if (g.spec) for (int i = 0; i < g.n; i++) {
        const Point& p = g.p[i];
        if (p.guessed) continue;
        static const char* const TYPE[] = {"bool", "value", "enum", "string", "string", "raw"};
        JsonObject q = v["settings"].add<JsonObject>();
        q["id"] = p.id; q["code"] = p.code; q["name"] = p.name; q["type"] = p.kind == P_RAW && !p.writes ? "bitmap" : TYPE[p.kind];
        if (!p.writes) q["fixed"] = true;
        if (p.kind == P_NUMBER) { q["spec"]["min"] = p.min; q["spec"]["max"] = p.max; q["spec"]["step"] = p.step; q["spec"]["scale"] = p.scale; q["spec"]["unit"] = p.unit; }
        if (p.kind == P_COLOUR) q["spec"]["v"]["max"] = p.max;
        if (p.kind == P_CHOICE) for (const char* c = choice(p, 0); *c; c += strlen(c) + 1) q["spec"]["range"].add(c);
      }
    }
  }
  store::save("/tuya.json", j);
}

// ---------------------------------------------------------------- the cloud: one question after the other, in the main loop. Each takes a secure connection
enum Step : uint8_t { IDLE, CLOCK, TOKEN, LIST, MODEL, SPEC };
static struct Cloud { Step step = IDLE; bool waiting = false, bad = false; int got = 0, extra = 0; uint32_t at = 0, since = 0; String token, row, text; char now[32] = ""; } cloud;
static void cloudGo(Step s);

static void cloudEnd(bool ok, const String& text) {
  net::cancel(&cloud);
  cloud.step = IDLE;
  cloud.waiting = false;
  cloud.bad = !ok;
  cloud.text = text;
  cloud.token = cloud.row = "";
  if (cloud.got) recheck(TUYA);
  sayAll(ok, text.c_str());
}
static String cloudWords(int code, const char* msg) {
  switch (code) {
    case 1004: return "The Access Secret doesn't fit. Copy both texts once more";
    case 1005: return "The Access ID doesn't fit. Copy both texts once more";
    case 1013: return "The clock here is wrong. Wait a minute and try again";
    case 1114: return "The project only lets certain addresses in. Switch that list off there";
    case 1106: case 28841101: case 28841105: return "Not allowed yet: in the project open Service API and add IoT Core";
    case 28841002: return "The free time is over. On the site open IoT Core and extend it, it's free";
    case 28841106: case 28841107: return "That is not the project's data center. Choose another one";
  }
  char text[60];
  plain(text, msg);
  return String("The maker's cloud says: ") + (*text ? text : "no") + " (" + code + ")";
}
static void nextModel() {
  Gear* g = nullptr;
  {
    Lock l;
    if (millis() - cloud.since < 120000) for (Gear& x : box->g) if (*x.id && x.fresh) { g = &x; break; }  // the keys are here, so it ends well either way
    if (g) { g->fresh = false; copy(cloud.now, g->id); }
  }
  if (g) { cloud.text = String("Asking what ") + g->name + " can do"; cloudGo(MODEL); return; }
  String text = cloud.got == 1 ? String("Got the key of 1 device") : "Got the keys of " + String(cloud.got) + " devices";
  if (cloud.extra) text += ". " + String(cloud.extra) + " more don't fit in here";
  cloudEnd(true, text);
}
static void cloudSaid(int status, const String& body) {
  cloud.waiting = false;
  if (!box || cloud.step == IDLE) return;
  JsonDocument j(&psram);
  bool read = !deserializeJson(j, body.c_str(), body.length());
  int code = j["code"] | 0;
  JsonVariantConst r = j["result"];
  bool ok = read && (j["success"] | false);
  if (!read && cloud.step < MODEL) { cloudEnd(false, status ? "The maker's cloud gave no clear answer. Try again" : "The maker's cloud doesn't answer. Is the internet working?"); return; }
  if (!ok && cloud.step < MODEL) { cloudEnd(false, cloudWords(code, j["msg"] | "")); return; }
  switch (cloud.step) {
    case TOKEN:
      cloud.token = r["access_token"] | "";
      cloud.row = "";
      cloudGo(LIST);
      break;
    case LIST: {
      for (JsonVariantConst v : r["devices"].as<JsonArrayConst>()) {
        const char *id = v["id"] | "", *key = v["local_key"] | "";
        if (!idOk(id) || strlen(id) >= sizeof Gear::id || strlen(key) != 16 || (v["sub"] | false)) continue;  // those behind a hub don't speak Wi-Fi
        Lock l;
        Gear* g = gear(id, true);
        if (!g) { cloud.extra++; continue; }
        if (strcmp(g->key, key)) { copy(g->key, key); g->worked = g->old = false; }
        plain(g->name, v["name"] | "");
        plain(g->model, v["product_name"] | "");
        g->fresh = dirty = true;
        cloud.got++;
      }
      String row = r["last_row_key"] | "";
      if ((r["has_more"] | false) && idOk(row.c_str()) && row != cloud.row) { cloud.row = row; cloudGo(LIST); }
      else if (!cloud.got) cloudEnd(false, "No devices came. Is the app linked there, and the data center right?");
      else nextModel();
      break;
    }
    case MODEL: case SPEC: {
      Gear* g = gear(cloud.now);
      Fresh* f = g && ok ? fresh() : nullptr;
      if (f && cloud.step == MODEL) {
        JsonDocument m(&psram);
        const char* text = r["model"] | "";
        if (!deserializeJson(m, text)) for (JsonVariantConst s : m["services"].as<JsonArrayConst>()) for (JsonVariantConst p : s["properties"].as<JsonArrayConst>())
          describePoint(*f, p["abilityId"] | 0, p["code"] | "", p["name"] | "", p["typeSpec"]["type"] | "raw", strcmp(p["accessMode"] | "rw", "ro"), p["typeSpec"]);
      } else if (f) {
        for (bool writes : {true, false}) for (JsonVariantConst p : r[writes ? "functions" : "status"].as<JsonArrayConst>()) {
          JsonDocument m(&psram);
          const char* text = p["values"] | "{}";
          deserializeJson(m, text);
          describePoint(*f, p["dp_id"] | 0, p["code"] | "", p["name"] | "", p["type"] | "raw", writes, m);
        }
      }
      bool some = f && f->n;
      if (some) { install(*g, *f); dirty = true; }
      free(f);
      if (!some && status && cloud.step == MODEL) cloudGo(SPEC);  // no answer: the key is here, the rest is only nicer
      else nextModel();
      break;
    }
    default: break;
  }
}
static void cloudGo(Step step) {
  cloud.step = step;
  cloud.at = millis();
  const Region* to = region(box->region);
  if (!to) { cloudEnd(false, "Which data center? Give the two texts once more"); return; }
  String url = step == TOKEN ? String("/v1.0/token?grant_type=1") : step == LIST ? "/v1.0/iot-01/associated-users/devices?" + (cloud.row.length() ? "last_row_key=" + cloud.row + "&" : String()) + "size=20"
             : step == MODEL ? String("/v2.0/cloud/thing/") + cloud.now + "/model" : String("/v1.1/devices/") + cloud.now + "/specifications";
  timeval now;
  gettimeofday(&now, nullptr);
  char t[20], signature[65];
  snprintf(t, sizeof t, "%lld", (long long)now.tv_sec * 1000 + now.tv_usec / 1000);
  if (!sign(box->id, box->secret, cloud.token.c_str(), t, "", "GET", "", url.c_str(), "", signature)) { cloudEnd(false, "The maker's cloud gave no clear answer. Try again"); return; }
  net::Request r;
  r.url = String("https://") + to->host + url;
  r.headers = String("client_id: ") + box->id + "\nsign: " + signature + "\nsign_method: HMAC-SHA256\nt: " + t;
  if (cloud.token.length()) r.headers += "\naccess_token: " + cloud.token;
  r.maxBytes = 256 * 1024;
  r.timeoutMs = 12000;
  cloud.waiting = net::fetch(r, cloudSaid, &cloud);
}
void tuyaLoop() {
  tuyaSave(false);
  if (cloud.step == IDLE || cloud.waiting) return;
  if (cloud.step == CLOCK) {  // the signature carries the time
    if (net::connected() && net::timeValid()) { cloud.text = "Asking the maker's cloud"; cloudGo(TOKEN); }
    else if (millis() - cloud.since > 20000) cloudEnd(false, "The clock isn't set yet. Is the internet working?");
  } else if (millis() - cloud.at > 400) {  // three others were fetching something
    if (millis() - cloud.since > 120000) cloudEnd(false, "That took too long. Try again");
    else cloudGo(cloud.step);
  }
}
bool tuyaBusy() { return cloud.step != IDLE; }
void tuyaFree() {
  if (cloud.step != IDLE) { net::cancel(&cloud); cloud = Cloud(); }
  tuyaSave(true);
  if (box) for (Gear& g : box->g) free(g.ranges);
  free(box);
  box = nullptr;
  free(in);
  in = nullptr;
}

// ---------------------------------------------------------------- for the app and the commands, main loop only
int points(const Device& d, Point* to, int max) {  // what can be set comes first
  if (!box || d.kind != TUYA) return 0;
  Lock l;
  Gear* g = gear(d.path);
  int n = 0;
  for (int set = 1; g && set >= 0; set--) for (int i = 0; i < g->n && n < max; i++) if ((g->p[i].writes && g->p[i].kind != P_RAW) == set) to[n++] = g->p[i];
  return n;
}
int pointsToSet(const Device& d) {
  if (!box || d.kind != TUYA) return 0;
  Lock l;
  Gear* g = gear(d.path);
  int n = 0;
  if (g) for (int i = 0; i < g->n; i++) n += g->p[i].writes && g->p[i].kind != P_RAW;
  return n;
}
bool setPoint(const Device& d, uint8_t id, int value, const char* text) {
  if (!box) return false;
  {
    Lock l;
    Gear* g = gear(d.path);
    Point* p = g ? point(*g, id) : nullptr;
    if (!keyed(g) || !p || !p->writes) return false;
    p->value = value;
    if (text) copy(p->text, text);
    p->known = p->wanted = true;
    p->touchedAt = millis() | 1;
  }
  return want(d.id, [](Device&, Want& w) { w.what |= Want::POINT; });
}
String pointNumber(const Point& p, int v) { return p.scale ? String(v / powf(10, p.scale), (unsigned)p.scale) : String(v); }
bool pointColour(const Point& p, Rgb& c, int* hue, int* sat, int* val) {
  Colour k;
  if (!readColour(p.text, p.max, k)) return false;
  c = hsv(k.hue, k.sat, k.val);
  if (hue) { *hue = k.hue; *sat = k.sat; *val = k.val; }
  return true;
}
void colourDigits(const Point& p, int hue, int sat, int val, char* to, size_t size) {
  Colour c;
  c.hue = hue; c.sat = sat; c.val = val;
  int form = colourForm(p.text);
  writeColour(c, form ? form : p.max > 255 ? 12 : 14, p.max, to, size);
}
String pointText(const Point& p) {
  char text[72];
  if (!p.known) return "?";
  switch (p.kind) {
    case P_SWITCH: return p.value ? "On" : "Off";
    case P_NUMBER: return pointNumber(p, p.value) + (*p.unit ? String(*p.unit == '%' ? "" : " ") + p.unit : String());
    case P_CHOICE: readable(p.text, text, sizeof text); return text;
    case P_COLOUR: { Rgb c; if (!pointColour(p, c)) return "?"; snprintf(text, sizeof text, "#%02x%02x%02x", c.r, c.g, c.b); return text; }
    default: plain(text, p.text); return text;
  }
}
void tellPoints(const Device& d, JsonArray to) {
  Point* p = (Point*)ps_malloc(sizeof(Point) * MAX_POINTS);
  int n = p ? points(d, p, MAX_POINTS) : 0;
  for (int i = 0; i < n; i++) {
    const Point& q = p[i];
    static const char* const KIND[] = {"switch", "number", "choice", "color", "text", "text"};
    JsonObject o = to.add<JsonObject>();
    bool set = q.writes && q.kind < P_TEXT;
    o["dp"] = q.id; o["code"] = (const char*)q.code; o["name"] = (const char*)q.name;  // a const array would only be pointed at, and p is gone before the answer is written
    o["kind"] = set ? KIND[q.kind] : "text";
    if (!q.writes) o["readonly"] = true;
    if (q.guessed) o["guessed"] = true;
    if (!q.known) o["value"] = nullptr;
    else if (!set) o["value"] = pointText(q);
    else if (q.kind == P_SWITCH) o["value"] = (bool)q.value;
    else if (q.kind == P_NUMBER) o["value"] = serialized(pointNumber(q, q.value));
    else if (q.kind == P_CHOICE) o["value"] = String(q.text);
    else o["value"] = pointText(q);
    if (set && q.kind == P_NUMBER) { o["min"] = serialized(pointNumber(q, q.min)); o["max"] = serialized(pointNumber(q, q.max)); o["step"] = serialized(pointNumber(q, q.step)); if (*q.unit) o["unit"] = String(q.unit); }
    if (q.kind == P_CHOICE) for (const char* c = choice(q, 0); *c; c += strlen(c) + 1) o["values"].add(String(c));
  }
  free(p);
}
const char* pointChoice(const Point& p, int i) { return choice(p, i); }
String setPointText(const Device& d, const String& args) {  // "<number or code> <value>". Returns what is wrong, "" = on its way
  int cut = args.indexOf(' ');
  String what = cut < 0 ? args : args.substring(0, cut), v = cut < 0 ? String() : args.substring(cut + 1);
  v.trim();
  Point* all = (Point*)ps_malloc(sizeof(Point) * MAX_POINTS);
  int n = all ? points(d, all, MAX_POINTS) : 0;
  Point q;
  bool found_ = false;
  for (int i = 0; i < n && !found_; i++) if (what.equalsIgnoreCase(all[i].code) || what == String(all[i].id)) { q = all[i]; found_ = true; }
  free(all);
  if (!found_) return n ? "it has no such setting, see: smart show" : "its settings are not known yet";
  if (!q.writes) return "that one can only be read";
  if (!v.length()) return "give a value";
  int value = q.value;
  char text[sizeof q.text] = "";
  switch (q.kind) {
    case P_SWITCH:
      if (v == "on" || v == "true" || v == "1") value = 1;
      else if (v == "off" || v == "false" || v == "0") value = 0;
      else if (v == "toggle") value = !q.value;
      else return "give on or off";
      break;
    case P_NUMBER: {
      char* e;
      float x = strtof(v.c_str(), &e) * powf(10, q.scale);
      if (e == v.c_str() || *e || x < q.min - 0.5f || x > q.max + 0.5f) return "give a number from " + pointNumber(q, q.min) + " to " + pointNumber(q, q.max);
      value = clampInt(q.min + lroundf((x - q.min) / q.step) * q.step, q.min, q.max);
      break;
    }
    case P_CHOICE: {
      const char* c = offered(&q, v.c_str());
      if (!c && *choice(q, 0)) {
        String all_;
        for (const char* x = choice(q, 0); *x; x += strlen(x) + 1) all_ += (all_.length() ? ", " : "") + String(x);
        return "choose one of: " + all_;
      }
      copy(text, c ? c : v.c_str());
      break;
    }
    case P_COLOUR: {
      int h, s_, val;
      Colour k;
      if (v[0] == '#') v.remove(0, 1);
      if (v.length() != 6 || !readColour(v.c_str(), 255, k)) return "give a color like #ff8800";
      h = k.hue; s_ = k.sat; val = max(1, k.val);
      colourDigits(q, h, s_, val, text, sizeof text);
      break;
    }
    default:
      if (v.length() >= sizeof text) return "that is too long";
      copy(text, v.c_str());
  }
  return setPoint(d, q.id, value, text) ? "" : "its key is missing";
}
String tuyaSays() { return cloud.text; }
bool tuyaReady() { return box && *box->id; }
bool tuyaFetch() {
  if (!tuyaReady() || !net::connected()) return false;
  if (cloud.step != IDLE) return true;
  cloud = Cloud();
  cloud.step = CLOCK;
  cloud.since = millis();
  cloud.text = "Setting the clock";
  if (!net::timeValid()) net::syncTime();
  return true;
}

void tuyaCommand(const String& args) {
  String w[6];
  int n = 0;
  for (int at = 0; n < 6 && at < (int)args.length();) { int e = args.indexOf(' ', at); if (e < 0) e = args.length(); if (e > at) w[n++] = args.substring(at, e); at = e + 1; }
  if (!box) { cmd::error("no memory for it right now"); return; }
  JsonDocument j;
  j["ok"] = true;
  if (w[0] == "key") {
    if (n < 4 || !idOk(w[1].c_str()) || !idOk(w[2].c_str()) || w[1].length() >= sizeof box->id || w[2].length() >= sizeof box->secret) { cmd::error("smart tuya key <Access ID> <Access Secret> <us|us-e|eu|eu-w|in|cn|sg>"); return; }
    if (!region(w[3].c_str())) { cmd::error("data centers: us (Western America), us-e (Eastern America), eu (Central Europe), eu-w (Western Europe), in, cn, sg"); return; }
    Lock l;
    copy(box->id, w[1].c_str()); copy(box->secret, w[2].c_str()); copy(box->region, region(w[3].c_str())->code);
    dirty = true;
    tuyaSave(true);
    j["next"] = "smart tuya fetch";
  } else if (w[0] == "fetch") {
    if (!*box->id) { cmd::error("first: smart tuya key <Access ID> <Access Secret> <data center>"); return; }
    if (!tuyaFetch()) { cmd::error("no Wi-Fi right now"); return; }
    j["wait"] = "how it went follows as an event, see also: smart tuya status";
  } else if (w[0] == "add") {
    uint32_t ip = 0;
    const char* end;
    bool here = n > 3 && w[3] != "-", keep = w[2] == "-" && keyed(gear(w[1].c_str()));
    int v = n > 4 && w[4].length() == 3 && w[4].startsWith("3.") ? 30 + w[4][2] - '0' : 0;
    if (n < 4 || !idOk(w[1].c_str()) || w[1].length() >= sizeof Gear::id) { cmd::error("smart tuya add <device id> <local key> <address or -> [version, like 3.3]"); return; }
    if (!keep && w[2].length() != 16) { cmd::error("a local key has 16 characters"); return; }
    if (here && !parseIp(w[3].c_str(), ip, &end)) { cmd::error("give a home address like 192.168.1.20, or -"); return; }
    if (n > 4 && (v < 31 || v > 35)) { cmd::error("versions: 3.1 3.3 3.4 3.5"); return; }
    char about[72];
    {
      Lock l;
      Gear* g = gear(w[1].c_str(), true);
      if (!g) { cmd::error("no room for more than 24"); return; }
      if (!keep) { copy(g->key, w[2].c_str()); g->worked = g->old = false; }
      if (v) g->version = v;
      snprintf(about, sizeof about, "%s\n%s\n", g->id, v ? w[4].c_str() : "");
      dirty = true;
    }
    recheck(TUYA);
    if (ip) candidate(TUYA, ip, PORT, about);
  } else if (w[0] == "forget") {
    if (cloud.step != IDLE) { net::cancel(&cloud); cloud = Cloud(); }
    cloud.text = "";
    {
      Lock l;
      *box->id = *box->secret = *box->region = 0;
      for (Gear& g : box->g) { memset(g.key, 0, sizeof g.key); *g.id = 0; g.n = 0; }
      dirty = true;
    }
    tuyaSave(true);
    recheck(TUYA);
  } else if (w[0] == "status" || !n) {
    j["project"] = *box->id != 0;
    if (*box->region) j["region"] = region(box->region) ? region(box->region)->name : box->region;
    j["busy"] = cloud.step != IDLE;
    if (cloud.text.length()) { j["now"] = cloud.text; if (cloud.bad) j["trouble"] = true; }
    JsonArray a = j["devices"].to<JsonArray>();
    for (const Gear& g : box->g) {
      if (!*g.id) continue;
      char full[44];
      snprintf(full, sizeof full, "tuya-%s", g.id);
      Device* d = new (std::nothrow) Device;
      JsonObject o = a.add<JsonObject>();
      o["id"] = String(full); o["name"] = String(g.name); o["key"] = *g.key != 0; o["settings"] = g.n; o["here"] = d && get(full, *d) && d->online;
      if (g.version) o["version"] = "3." + String(g.version - 30);
      delete d;
    }
    if (!a.size()) j["next"] = *box->id ? "smart tuya fetch" : "smart tuya key <Access ID> <Access Secret> <data center>";
  } else { cmd::error("smart tuya status | key | fetch | add | forget"); return; }
  cmd::reply(j);
}
}  // namespace smart
