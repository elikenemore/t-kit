// The table of devices and the one task that talks to them. In each round the task does the most urgent thing:
// what the owner wants, then new devices, then the state of the page that is open, then all others.
// A saved device is only asked or ordered after it said again who it is: its old address may belong to something else today.
#include <WiFi.h>
#include <algorithm>
#include <new>
#include "smart_in.h"

namespace smart {
constexpr int MAX_JOBS = 64, PER_ADDRESS = 32;
struct Job { Kind kind; uint32_t ip; uint16_t port; bool secure, used, over; uint8_t tries; uint32_t at; char path[104]; };  // somebody to ask who it is. over: asked, `at` = when it may be asked again
struct Table {
  Device d[MAX_DEVICES];
  Heard h[MAX_HEARD];
  Job j[MAX_JOBS];
  Channel c[MAX_CHANNELS];
  uint16_t* logo[MAX_CHANNELS];
  bool tried[MAX_CHANNELS];
  Note note[6];
  int n, hn, cn, notes;
  char focus[44], pairing[44];
  bool wantChannels, channelsDone;
  uint32_t focusNo, pairUntil, pairAt, searchAt, lookUntil;
  int burst;
  uint32_t typedIp, typedAt;
  uint16_t typedPort;
  int typedStep;  // 0 = nothing typed
};
static Table* t = nullptr;
static char* effects = nullptr;  // names of the WLED strip in focus. Only the main loop frees it
static SemaphoreHandle_t mutex = nullptr;
static std::atomic<bool> gone{true};
static bool dirty = false;
static uint32_t dirtyAt = 0;

Lock::Lock() { xSemaphoreTakeRecursive(mutex, portMAX_DELAY); }
Lock::~Lock() { xSemaphoreGiveRecursive(mutex); }
static Device* find(const char* id) {
  for (int i = 0; t && i < t->n; i++) if (!strcmp(t->d[i].id, id)) return &t->d[i];
  return nullptr;
}
static bool past(uint32_t at) { return (int32_t)(millis() - at) >= 0; }
static void say(const Device& d, bool ok, const char* text, bool asked = false) {
  Lock l;
  if (t->notes == 6) { memmove(t->note, t->note + 1, sizeof(Note) * 5); t->notes--; }
  Note& n = t->note[t->notes++];
  copy(n.id, d.id);
  n.ok = ok;
  n.asked = asked;
  copy(n.text, text);
}

void sayAll(bool ok, const char* text) { if (t) say(Device(), ok, text, true); }

// ---------------------------------------------------------------- names
const char* kindName(Kind k) {
  static const char* const N[] = {"Roku", "Speaker or TV", "Sonos speaker", "Google speaker or TV", "Hue bridge", "Hue room", "WLED strip", "WiZ light", "Govee light", "LIFX light", "Kasa switch", "Shelly", "Tasmota", "Smart Life device"};
  return k < KINDS ? N[k] : "";
}
Icon kindIcon(const Device& d) {
  switch (d.kind) {
    case ROKU: return Icon::Tv;
    case SPEAKER: return d.tv ? Icon::Tv : Icon::Speaker;
    case SONOS: case CAST: return Icon::Speaker;
    case BRIDGE: return Icon::Key;
    case HUE: return Icon::Light;
    case SHELLY: case TASMOTA: case KASA: case WIZ: case TUYA: return d.light() ? Icon::Light : Icon::Flame;
    default: return Icon::Light;
  }
}
uint16_t Device::colour() const {
  if (!light()) return kind == ROKU ? rgb(168, 85, 247) : sounds ? rgb(56, 189, 248) : rgb(74, 222, 128);
  if (effects && effect > 0) return rgb(232, 121, 249);
  Rgb c = kelvin || !colours ? kelvinRgb(kelvin ? kelvin : 2700) : hsv(hue, sat);
  return rgb(c.r, c.g, c.b);
}
const char* effectName(const Device& d, int i) {
  if (d.kind == WIZ) return wizScene(i);
  if (d.kind == TUYA) return tuyaEffect(d, i);
  if (!t || i < 0) return "";
  Lock l;
  const char* p = effects;
  if (!p || strcmp(t->focus, d.id)) return "";
  while (i-- && *p) p += strlen(p) + 1;
  return p;
}
void setEffects(const char* id, char* text) {
  Lock l;
  if (effects || strcmp(t->focus, id)) free(text);
  else effects = text;
}

// ---------------------------------------------------------------- what was heard
void heardFrom(uint32_t ip, const char* name, const char* what, const char* says, const char* maker, Icon icon, uint8_t rank) {
  Lock l;
  Heard* h = nullptr;
  for (int i = 0; i < t->hn; i++) if (t->h[i].ip == ip) h = &t->h[i];
  if (!h) {
    if (t->hn == MAX_HEARD) return;
    h = &t->h[t->hn++];
    *h = Heard();
    h->ip = ip;
    h->icon = Icon::Wifi;
  }
  h->at = millis();
  if (*name && (rank >= h->rank || !*h->name)) plain(h->name, name);
  if (*what && (rank >= h->rank || !*h->what)) { copy(h->what, what); h->icon = icon; }
  if (*maker && (rank >= h->rank || !*h->maker)) plain(h->maker, maker);
  if (rank > h->rank) h->rank = rank;
  size_t n = strlen(h->says);
  if (*says && !strstr(h->says, says) && n + strlen(says) + 3 < sizeof h->says) snprintf(h->says + n, sizeof h->says - n, "%s%s", n ? ", " : "", says);
}
void candidate(Kind k, uint32_t ip, uint16_t port, const char* path, bool secure) {
  Lock l;
  Job* free = nullptr;
  int same = 0;
  for (Job& j : t->j) {
    if (j.used && j.ip == ip) {
      same++;
      if (j.kind == k && j.port == port && !strcmp(j.path, path)) {
        if (j.over && past(j.at)) { j.over = false; j.tries = 0; j.at = millis(); }
        return;
      }
    }
    if (!j.used) { if (!free || free->used) free = &j; }
    else if (j.over && (!free || (free->used && (int32_t)(j.at - free->at) < 0))) free = &j;
  }
  if (!free || same >= PER_ADDRESS || strlen(path) >= sizeof free->path) return;
  *free = Job{k, ip, port, secure, true, false, 0, millis(), ""};
  copy(free->path, path);
}
void ssdpSaid(uint32_t ip, const char* p, size_t n) {
  if (n < 12 || strncmp(p, "HTTP/1.1 200", 12)) return;
  char st[80], where[180], server[60];
  Url u;
  header(p, n, "ST", st, sizeof st);
  header(p, n, "SERVER", server, sizeof server);
  bool roku = !strcmp(st, "roku:ecp"), sound = strstr(st, "MediaRenderer") || strstr(st, "ZonePlayer");
  heardFrom(ip, "", roku ? "Roku" : sound ? "Speaker, TV or receiver" : "", roku ? "Roku" : sound ? "Speaker (UPnP)" : "UPnP", server, roku ? Icon::Tv : Icon::Speaker, roku ? 5 : sound ? 4 : 1);
  if (!header(p, n, "LOCATION", where, sizeof where) || !parseUrl(where, u) || u.ip != ip) return;  // a device only speaks for itself
  if (roku) candidate(ROKU, ip, u.port);
  else candidate(SPEAKER, ip, u.port, u.path);
}
struct Service { const char* type; const char* what; const char* says; Icon icon; uint8_t rank; Kind kind; uint16_t port; };
static const Service SERVICES[] = {
    {"_googlecast._tcp", "Google speaker or TV", "Google Cast", Icon::Speaker, 5, CAST, 8009},
    {"_hue._tcp", "Hue bridge", "Hue", Icon::Light, 5, BRIDGE, 443},
    {"_wled._tcp", "LED strip", "WLED", Icon::Light, 5, WLED, 80},
    {"_shelly._tcp", "Shelly switch", "Shelly", Icon::Light, 5, SHELLY, 80},
    {"_sonos._tcp", "Sonos speaker", "Sonos", Icon::Speaker, 5, SONOS, 1400},
    {"_http._tcp", "Has a web page", "Web page", Icon::Wifi, 1, KINDS, 0},
    {"_airplay._tcp", "Speaker or TV", "AirPlay", Icon::Tv, 4, KINDS, 0},
    {"_raop._tcp", "Speaker", "AirPlay sound", Icon::Speaker, 3, KINDS, 0},
    {"_spotify-connect._tcp", "Speaker", "Spotify", Icon::Music, 3, KINDS, 0},
    {"_androidtvremote2._tcp", "Android TV", "Android TV", Icon::Tv, 4, KINDS, 0},
    {"_amzn-wplay._tcp", "Amazon Fire TV or Echo", "Amazon", Icon::Tv, 4, KINDS, 0},
    {"_viziocast._tcp", "Vizio TV", "Vizio", Icon::Tv, 4, KINDS, 0},
    {"_ipp._tcp", "Printer", "Printing", Icon::Laptop, 4, KINDS, 0},
    {"_printer._tcp", "Printer", "Printing", Icon::Laptop, 3, KINDS, 0},
    {"_pdl-datastream._tcp", "Printer", "Printing", Icon::Laptop, 3, KINDS, 0},
    {"_uscan._tcp", "Printer with scanner", "Scanning", Icon::Laptop, 4, KINDS, 0},
    {"_hap._tcp", "Apple Home device", "Apple Home", Icon::Home, 3, KINDS, 0},
    {"_homekit._tcp", "Apple Home hub", "Apple Home hub", Icon::Home, 3, KINDS, 0},
    {"_matter._tcp", "Matter device", "Matter", Icon::Home, 3, KINDS, 0},
    {"_companion-link._tcp", "Apple device", "Apple", Icon::Phone, 2, KINDS, 0},
    {"_smb._tcp", "Shared files", "File sharing", Icon::Laptop, 3, KINDS, 0},
    {"_afpovertcp._tcp", "Shared files", "File sharing", Icon::Laptop, 3, KINDS, 0},
    {"_workstation._tcp", "Computer", "Computer", Icon::Laptop, 3, KINDS, 0},
    {"_ssh._tcp", "Computer", "Remote login", Icon::Laptop, 2, KINDS, 0},
    {"_rfb._tcp", "Computer", "Screen sharing", Icon::Laptop, 2, KINDS, 0},
    {"_home-assistant._tcp", "Home Assistant", "Home Assistant", Icon::Home, 5, KINDS, 0},
    {"_esphomelib._tcp", "Home-made device", "ESPHome", Icon::Sensor, 4, KINDS, 0},
    {"_elg._tcp", "Elgato light", "Elgato", Icon::Light, 4, KINDS, 0},
    {"_nanoleafapi._tcp", "Nanoleaf light", "Nanoleaf", Icon::Light, 4, KINDS, 0},
    {"_octoprint._tcp", "3D printer", "OctoPrint", Icon::Gear, 4, KINDS, 0},
};
constexpr int SERVICES_N = sizeof SERVICES / sizeof *SERVICES;
static const char ALL_SERVICES[] = "_services._dns-sd._udp.local";
static const Service* serviceOf(const char* name) {  // "_wled._tcp.local"
  for (const Service& s : SERVICES) { size_t n = strlen(s.type); if (!strncasecmp(name, s.type, n) && !strcasecmp(name + n, ".local")) return &s; }
  return nullptr;
}
void mdnsSaid(uint32_t ip, const uint8_t* p, size_t n) {
  struct Seen { const Service* s; char full[120]; uint16_t port; const uint8_t* txt; size_t txtN; };
  static Seen seen[6];  // only this task comes here
  int k = 0;
  char name[160];
  dnsAnswers(p, n, [&](const DnsRecord& r) {
    if (r.type != DNS_PTR || !dnsName(p, n, r.at, name, sizeof name)) return;
    if (!strcasecmp(r.name, ALL_SERVICES)) {
      if (const Service* s = serviceOf(name)) heardFrom(ip, "", s->what, s->says, "", s->icon, s->rank - 1);
      return;
    }
    const Service* s = serviceOf(r.name);
    if (!s || k == 6 || strlen(name) >= sizeof seen[0].full) return;
    Seen& x = seen[k++];
    x.s = s; x.port = s->port; x.txt = nullptr; x.txtN = 0;
    copy(x.full, name);
  });
  dnsAnswers(p, n, [&](const DnsRecord& r) {
    for (int i = 0; i < k; i++) {
      if (strcasecmp(r.name, seen[i].full)) continue;
      if (r.type == DNS_SRV && r.n > 6) seen[i].port = r.data[4] << 8 | r.data[5];
      if (r.type == DNS_TXT) { seen[i].txt = r.data; seen[i].txtN = r.n; }
    }
  });
  for (int i = 0; i < k; i++) {
    const Service& s = *seen[i].s;
    size_t cut = strlen(seen[i].full), tail = strlen(s.type) + 7;  // ".local" and the dot before the type
    char title[40], model[36] = "";
    plain(seen[i].full, cut > tail ? cut - tail : 0, title, sizeof title);
    if (const char* at = s.says[0] == 'A' && strstr(s.says, "sound") ? strchr(title, '@') : nullptr) memmove(title, at + 1, strlen(at));  // "A1B2C3@Kitchen"
    if (seen[i].txt) for (const char* key : {"md", "ty", "model", "am"}) if (txt(seen[i].txt, seen[i].txtN, key, model, sizeof model) && *model) break;
    Kind kind = s.kind;
    if (kind == KINDS && s.rank == 1 && !strncasecmp(title, "shelly", 6)) kind = SHELLY;
    if (kind == CAST) {
      char about[104], id[40];
      if (seen[i].txt && txt(seen[i].txt, seen[i].txtN, "fn", about, 32) && *about) copy(title, about);
      if (!seen[i].txt || !txt(seen[i].txt, seen[i].txtN, "id", id, sizeof id)) *id = 0;
      snprintf(about, sizeof about, "%.31s\n%.31s\n%.36s", title, model, id);
      candidate(CAST, ip, seen[i].port, about);
    } else if (kind != KINDS && seen[i].port) candidate(kind == SONOS ? SPEAKER : kind, ip, seen[i].port, kind == SONOS ? "/xml/device_description.xml" : "/", kind == BRIDGE);
    heardFrom(ip, title, s.what, s.says, model, s.icon, s.rank);
  }
}

// ---------------------------------------------------------------- the table
void merge(Device& d) {
  Lock l;
  Device* o = find(d.id);
  for (int i = 0; i < t->n; i++) {
    Device& x = t->d[i];
    if (&x != o && x.kind == d.kind && d.kind != HUE && x.ip == d.ip && x.port == d.port) {
      if (d.kind == TUYA && !o && !strncmp(x.id, "tuya-at-", 8)) { copy(x.id, d.id); o = &x; }  // that one had no number yet
      else x.online = false;  // its address belongs to this one now
    }
  }
  bool news = !o;
  if (!o) {
    if (t->n == MAX_DEVICES) {  // full: one that is away and no favourite makes room
      for (int i = 0; i < t->n && !o; i++) if (!t->d[i].online && !t->d[i].fav && !t->d[i].named) o = &t->d[i];
      if (!o) return;
      *o = Device();
    } else o = &t->d[t->n++];
    *o = d;
  } else {
    news = o->ip != d.ip || o->port != d.port || (!o->named && strcmp(o->name, d.name)) || strcmp(o->about, d.about) || strcmp(o->key, d.key[0] ? d.key : o->key) || o->sub != d.sub || o->dims != d.dims || o->colours != d.colours || o->switches != d.switches;
    if (!o->named) copy(o->name, d.name);
    if (*d.key) copy(o->key, d.key);
    copy(o->model, d.model); copy(o->about, d.about); copy(o->path, d.path);
    if (*d.path2 || d.kind != CAST) copy(o->path2, d.path2);
    o->ip = d.ip; o->port = d.port; o->top = d.top; o->sub = d.sub;
    memcpy(o->mac, d.mac, 6);
    o->switches = d.switches; o->dims = d.dims; o->colours = d.colours; o->whites = d.whites; o->effects = d.effects; o->sounds = d.sounds; o->tv = d.tv;
    o->plays |= d.plays;
    if (d.kind == BRIDGE) o->trouble = *o->key ? FINE : NOT_PAIRED;
    else if (d.trouble || o->trouble == NEEDS_LOGIN || d.kind == TUYA || (d.kind == ROKU && d.sub == 3)) o->trouble = d.trouble;
  }
  if (!o->online || !o->known) o->polledAt = 0;
  o->online = true;
  o->fails = 0;
  o->heardAt = millis();
  if (news) saveSoon();
  if (d.kind != HUE) heardFrom(d.ip, o->name, kindName(d.kind), "Works with T-Kit", d.model, kindIcon(*o), 9);
}
static void live(Device& o, const Device& d) {  // what it says now, except for what the owner is just changing
  o.trouble = d.trouble;
  o.sub = d.sub; o.plays = d.plays;
  o.real = d.real; o.pos = d.pos; o.len = d.len; o.watts = d.watts;
  copy(o.now, d.now); copy(o.by, d.by); copy(o.path2, d.path2);
  if (o.want.what || (int32_t)(millis() - o.touchedAt) < 1000) return;
  o.on = d.on; o.muted = d.muted; o.playing = d.playing;
  o.level = d.level; o.hue = d.hue; o.sat = d.sat; o.kelvin = d.kelvin; o.effect = d.effect;
}
void put(const Device& d) {
  Lock l;
  if (Device* o = find(d.id)) {
    live(*o, d);
    if (d.kind == TUYA) { o->switches = d.switches; o->dims = d.dims; o->colours = d.colours; o->whites = d.whites; o->effects = d.effects; }
    if (strcmp(o->key, d.key)) { copy(o->key, d.key); saveSoon(); }
  }
}
void Want::add(const Want& w) {
  constexpr uint16_t LOOK = COLOUR | WHITE | EFFECT;  // a light shows one of these
  if (w.what & LOOK) { what &= ~LOOK; hue = w.hue; sat = w.sat; kelvin = w.kelvin; effect = w.effect; }
  if (w.what & ON) on = w.on;
  if (w.what & LEVEL) level = w.level;
  if (w.what & PLAY) play = w.play;
  if (w.what & TRACK) track = w.track;
  if (w.what & MUTE) mute = w.mute;
  if (w.what & STEP) step = clampInt((what & STEP ? step : 0) + w.step, -100, 100);
  if (w.what & LAUNCH) copy(app, w.app);
  if (w.what & KEY) {
    if (what & TYPE && !(what & KEY)) textFirst = true;
    for (int i = 0; i < w.keyN && keyN < sizeof keys; i++) keys[keyN++] = w.keys[i];
  }
  if (w.what & TYPE) {
    if (!(what & TYPE)) { text[0] = 0; textFirst = false; }
    size_t n = strlen(text);
    snprintf(text + n, sizeof text - n, "%s", w.text);
  }
  what |= w.what;
  tell |= w.tell;
}
void rooms(const Device& b, const std::function<void(Device&)>& f) {
  Lock l;
  for (int i = 0; i < t->n; i++) {
    if (t->d[i].kind != HUE || t->d[i].ip != b.ip || t->d[i].port != b.port) continue;
    Device d = t->d[i];
    f(d);
    live(t->d[i], d);
    t->d[i].known = t->d[i].online = true;
    t->d[i].heardAt = millis();
  }
}
static void away(const char* id) {
  Lock l;
  Device* d = find(id);
  if (!d) return;
  d->online = d->known = false;
  d->polledAt = millis();
  if (d->kind == BRIDGE) for (int i = 0; i < t->n; i++) if (t->d[i].kind == HUE && t->d[i].ip == d->ip) t->d[i].online = false;
}
void setChannels(const char* id, const Channel* list, int n) {
  Lock l;
  if (t->cn || strcmp(t->focus, id)) return;  // another Roku is on screen by now
  memcpy(t->c, list, n * sizeof(Channel));
  t->cn = n;
}

// ---------------------------------------------------------------- the task: one step of each kind. true = it did something
static bool orders() {
  static Device d;  // too big for the stack
  static int from = 0;
  Want one;
  {
    Lock l;
    Device* o = nullptr;
    for (int i = 0; i < t->n && !o; i++) {
      Device& x = t->d[(from + i) % t->n];
      if (x.want.what && millis() - x.sentAt >= (uint32_t)gapMs(x.kind)) { o = &x; from += i + 1; }
    }
    if (!o) return false;
    Want& w = o->want;
    one = w;
    if (o->kind == ROKU) {  // buttons go one by one, in the order a person would press them
      for (uint16_t bit : {Want::ON, Want::LAUNCH, w.textFirst ? Want::TYPE : Want::KEY, w.textFirst ? Want::KEY : Want::TYPE, Want::STEP, Want::MUTE, Want::PLAY}) if (w.what & bit) { one.what = bit; break; }
      w.what &= ~one.what;
      if (one.what == Want::KEY && w.keyN > 1) { memmove(w.keys, w.keys + 1, --w.keyN); w.what |= Want::KEY; }
      else if (one.what == Want::KEY) w.keyN = 0;
      if (one.what == Want::TYPE && w.text[1]) { memmove(w.text, w.text + 1, strlen(w.text)); w.what |= Want::TYPE; }
      if (one.what == Want::STEP) { w.step += w.step > 0 ? -1 : 1; if (w.step) w.what |= Want::STEP; }
    } else w = Want();
    d = *o;
  }
  background = false;
  Went r = NO_ANSWER;
  const char* why = "It doesn't answer";
  if (!d.online && d.kind != HUE) {  // is that really still it?
    static Device now;
    if (identify(d.kind, d.ip, d.port, d.about, d.kind == BRIDGE, now) && !strcmp(now.id, d.id)) { copy(now.about, d.about); merge(now); d.online = true; }
    else if (d.kind == ROKU && one.what == Want::ON && one.on) { wake(d); pump(-1, false, 1500); }
  }
  if (d.online) r = tell(d, one, why);
  else if (d.kind == ROKU && one.what == Want::ON && one.on) { why = "Woken up. It can take a while"; r = OK_; candidate(ROKU, d.ip, d.port); }
  if (quit) return true;
  put(d);
  Lock l;
  Device* o = find(d.id);
  if (!o) return true;
  o->sentAt = millis();
  if (r == OK_) {
    o->fails = 0;
    if (!o->want.what && one.tell) say(d, true, d.online ? "Done" : why);
  } else if (r != GIVEN_UP) {
    o->want = Want();
    if (o->kind == TUYA) tuyaForgo(*o);
    o->touchedAt = millis() - 1000;  // show what it really is again
    o->polledAt = 0;
    if (r == NO_ANSWER && ++o->fails >= 2) away(d.id);
    say(d, false, why);
  }
  return true;
}
static bool pairing() {
  static Device b;
  {
    Lock l;
    Device* o = t->pairUntil ? find(t->pairing) : nullptr;
    if (!o) { t->pairUntil = 0; return false; }
    if (!past(t->pairAt)) return false;
    b = *o;
  }
  background = false;
  int r = huePair(b);
  Lock l;
  t->pairAt = millis() + 1000;
  if (r == 1) {
    put(b);
    if (Device* o = find(b.id)) { o->trouble = FINE; o->polledAt = 0; }
    t->pairUntil = 0;
    say(b, true, "The bridge is yours. Rooms are coming");
    saveSoon();
  } else if (past(t->pairUntil)) {
    t->pairUntil = 0;
    say(b, false, r ? "The bridge didn't answer" : "Nobody pressed the button. Try again");
  }
  return true;
}
static void askBulbs(uint32_t ip) {
  static const char WIZ_HI[] = "{\"method\":\"registration\",\"params\":{\"phoneMac\":\"AAAAAAAAAAAA\",\"register\":false,\"phoneIp\":\"1.2.3.4\",\"id\":\"1\"}}";
  static const char KASA_HI[] = "{\"system\":{\"get_sysinfo\":{}}}";
  static const uint8_t KASA_NEW[] = {2, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0x46, 0x3c, 0xb5, 0xd3}, NOBODY[6] = {};
  uint8_t m[40];
  sendTo(ip, 38899, WIZ_HI, sizeof WIZ_HI - 1, ASK_BULBS);
  sendTo(ip, 56700, m, lifx(m, 2, NOBODY, 0, 1, nullptr, 0), ASK_BULBS);
  pump(-1, false, 150);
  memcpy(m, KASA_HI, sizeof KASA_HI - 1);
  kasaMix(m, sizeof KASA_HI - 1);
  sendTo(ip, 9999, m, sizeof KASA_HI - 1, ASK_BULBS);
  sendTo(ip, 20002, KASA_NEW, sizeof KASA_NEW, ASK_BULBS);
}
static void askNames(uint32_t ip, bool one) {  // mDNS
  static char full[SERVICES_N + 1][36];
  const char* q[SERVICES_N + 1];
  for (int i = 0; i <= SERVICES_N; i++) { snprintf(full[i], sizeof full[i], "%s.local", i < SERVICES_N ? SERVICES[i].type : "_services._dns-sd._udp"); q[i] = full[i]; }
  uint8_t m[700];
  for (int i = 0; i <= SERVICES_N; i += 16) {
    size_t n = dnsQuery(m, sizeof m, q + i, min(16, SERVICES_N + 1 - i), true);
    if (n) sendTo(ip, 5353, m, n, ASK_MDNS);
    if (!one) pump(-1, false, 120);
  }
}
static void askUpnp(uint32_t ip, const char* what) {
  char m[220];
  int n = snprintf(m, sizeof m, "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\nST: %s\r\n\r\n", what);
  sendTo(ip, 1900, m, n, ASK_SSDP);
}
static const char* const TARGETS[] = {"roku:ecp", "urn:schemas-upnp-org:device:ZonePlayer:1", "urn:schemas-upnp-org:device:MediaRenderer:1", "upnp:rootdevice"};
static const char GOVEE_HI[] = "{\"msg\":{\"cmd\":\"scan\",\"data\":{\"account_topic\":\"reserve\"}}}";
static bool search() {
  {
    Lock l;
    if (!past(t->searchAt)) return false;
    static const uint16_t WAIT[] = {1000, 1500};
    t->searchAt = millis() + (t->burst < 2 ? WAIT[t->burst] : 30000);
    t->burst++;
  }
  background = true;
  uint32_t group = (uint32_t)IPAddress(239, 255, 255, 250), all = (uint32_t)WiFi.localIP() | ~(uint32_t)WiFi.subnetMask();
  for (const char* what : TARGETS) { askUpnp(group, what); pump(-1, false, 80); }
  sendTo(group, 4001, GOVEE_HI, sizeof GOVEE_HI - 1, ASK_GOVEE);
  askBulbs(all);
  askNames((uint32_t)IPAddress(224, 0, 0, 251), false);
  return true;
}
static bool typedOne() {  // the owner typed an address: ask it in every language, one per round
  uint32_t ip, at;
  uint16_t port;
  int step;
  {
    Lock l;
    if (!t->typedStep) return false;
    ip = t->typedIp; port = t->typedPort; at = t->typedAt;
    step = t->typedStep++;
  }
  background = false;
  struct Try { Kind kind; uint16_t port; const char* path; bool secure; };
  static const Try TRIES[] = {{ROKU, 8060, "/", false}, {SPEAKER, 1400, "/xml/device_description.xml", false}, {WLED, 80, "/", false}, {SHELLY, 80, "/", false}, {TASMOTA, 80, "/", false}, {BRIDGE, 443, "/", true},
                              {SPEAKER, 0, "/description.xml", false}, {BRIDGE, 0, "/", false}, {KASA, 9999, "/", false}, {TUYA, 6668, "", false}};
  static Device d;
  if (step == 1) {
    for (const char* what : TARGETS) askUpnp(ip, what);
    askNames(ip, true);
    sendTo(ip, 4001, GOVEE_HI, sizeof GOVEE_HI - 1, ASK_GOVEE);
    askBulbs(ip);
    pump(-1, false, 1200);
    return true;
  }
  auto found = [&]() -> const Device* { for (int i = 0; i < t->n; i++) if (t->d[i].ip == ip && (!port || t->d[i].port == port) && (int32_t)(t->d[i].heardAt - at) >= 0) return &t->d[i]; return nullptr; };
  if (step - 2 < (int)(sizeof TRIES / sizeof *TRIES)) {
    const Try& y = TRIES[step - 2];
    { Lock l; if (port && found()) return true; }
    if ((port && !y.secure) || (port && y.kind == BRIDGE) || (!port && y.port)) {
      if (identify(y.kind, ip, port ? port : y.port, y.path, y.secure, d)) { if (y.kind != TUYA) copy(d.about, y.path); merge(d); }
    }
    return true;
  }
  if (millis() - at < 4000) { pump(-1, false, 200); Lock l; if (t->typedStep && t->typedAt == at) t->typedStep = step; return false; }  // answers to the first round may still be waiting for their turn
  Lock l;
  if (t->typedAt != at) return true;  // another one was typed meanwhile
  t->typedStep = 0;
  char text[84];
  const Device* f = found();
  if (f) { snprintf(text, sizeof text, "Found %s", f->name); say(*f, true, text, true); }
  else { d = Device(); say(d, false, "Nothing T-Kit knows answers there", true); }
  return true;
}
static bool who() {
  static Job j;
  {
    Lock l;
    Job* best = nullptr;
    for (Job& x : t->j) if (x.used && !x.over && past(x.at) && (!best || (int32_t)(x.at - best->at) < 0)) best = &x;
    if (!best) return false;
    j = *best;
    for (int i = 0; i < t->n; i++) {  // already here and answering
      Device& d = t->d[i];
      if (d.online && d.ip == j.ip && d.port == j.port && (d.kind == j.kind || (d.kind == SONOS && j.kind == SPEAKER)) && !strcmp(d.about, j.path)) {
        d.heardAt = millis();
        best->over = true;
        best->at = millis() + 20000;
        return true;
      }
    }
  }
  background = true;
  static Device d;
  bool ok = identify(j.kind, j.ip, j.port, j.path, j.secure, d);
  if (quit || (!ok && aborted())) return true;  // the owner is faster: once more later
  if (ok) { if (d.kind != TUYA) copy(d.about, j.path); merge(d); }
  Lock l;
  for (Job& x : t->j) {
    if (!x.used || x.ip != j.ip || x.port != j.port || x.kind != j.kind || strcmp(x.path, j.path)) continue;
    if (ok || d.online || ++x.tries >= 3) { x.over = true; x.at = millis() + (ok ? 20000 : d.online ? 600000 : 60000); }
    else x.at = millis() + 1500 * x.tries * x.tries;
  }
  return true;
}
static bool states() {
  static Device d;
  bool open = false;
  {
    Lock l;
    Device* o = nullptr;
    int32_t most = 0;
    for (int i = 0; i < t->n; i++) {
      Device& x = t->d[i];
      bool here = !strcmp(x.id, t->focus);
      if (x.want.what || (int32_t)(millis() - x.touchedAt) < 1000) continue;
      if (x.kind == HUE && (!here || !x.online)) continue;                   // the bridge tells about all rooms at once
      if (x.kind == CAST && !here && x.online && x.known) continue;          // costs a TLS connection each time
      if (x.kind == BRIDGE && x.online && !*x.key) continue;
      int32_t every = !x.online ? 25000 : here ? (x.sounds ? 1500 : x.kind == HUE ? 2000 : 3000) : x.kind == BRIDGE ? 15000 : 10000;
      if (x.kind == TUYA && x.online) every = x.trouble ? (here ? 8000 : 60000) : here ? 3000 : 30000;  // most have room for one talk at a time, and the owner's phone wants it too
      int32_t late = x.polledAt ? (int32_t)(millis() - x.polledAt) - every : 1000000;
      if (late > most || (late > 0 && here)) { most = here ? 2000000 : late; o = &x; open = here; }
    }
    if (!o) return false;
    if (!o->online) { o->polledAt = millis(); if (o->ip) candidate(o->kind == SONOS ? SPEAKER : o->kind, o->ip, o->port, o->about, o->kind == BRIDGE); return false; }
    d = *o;
  }
  background = true;
  Went r = ask(d, open);
  if (quit || r == GIVEN_UP) return true;
  if (r == OK_) put(d);
  Lock l;
  Device* o = find(d.id);
  if (!o) return true;
  o->polledAt = millis();
  if (r == OK_) { o->fails = 0; o->known = true; }
  else if (++o->fails >= 2) away(d.id);
  else o->polledAt -= 8000;  // once more soon
  return true;
}
static bool pictures() {
  static Device d;
  static Channel c;
  int which = -1;
  uint32_t no;
  bool list;
  {
    Lock l;
    Device* o = t->wantChannels ? find(t->focus) : nullptr;
    if (!o || !o->online || o->kind != ROKU) return false;
    list = !t->channelsDone;
    for (int i = 0; i < t->cn && which < 0; i++) if (!t->tried[i] && !t->c[i].input) which = i;
    if (!list && which < 0) return false;
    d = *o;
    no = t->focusNo;
    if (which >= 0) c = t->c[which];
  }
  background = true;
  if (list) {
    bool ok = rokuChannels(d);
    if (!ok && aborted()) return true;
    Lock l;
    if (no == t->focusNo) t->channelsDone = true;
    return true;
  }
  bool later = false;
  uint16_t* px = rokuLogo(d, c.id, later);
  Lock l;
  if (no != t->focusNo || quit) { free(px); return true; }
  t->logo[which] = px;
  t->tried[which] = !later;
  return true;
}
static void task(void*) {
  while (!quit) {
    if (!net::connected()) { netClose(); vTaskDelay(pdMS_TO_TICKS(50)); continue; }
    if (!netReady()) {
      if (!netOpen()) { vTaskDelay(pdMS_TO_TICKS(300)); continue; }
      Lock l;
      t->searchAt = millis();
      t->burst = 0;
      t->lookUntil = millis() + 6000;
      for (int i = 0; i < t->n; i++) { t->d[i].online = t->d[i].known = false; t->d[i].polledAt = 0; }  // maybe another Wi-Fi than before
    }
    urgent = false;
    tuyaTurn();
    if (orders() || pairing() || typedOne() || search() || who() || states() || pictures()) { vTaskDelay(1); continue; }
    background = true;
    pump(-1, false, 40);
  }
  netClose();
  gone = true;
  vTaskDelete(nullptr);
}

// ---------------------------------------------------------------- for the app, main loop only
static void load() {
  JsonDocument j(&psram);
  if (!store::load("/smart.json", j)) return;
  for (JsonVariantConst v : j["devices"].as<JsonArrayConst>()) {
    if (t->n == MAX_DEVICES) break;
    int kind = v["kind"] | -1;
    const char* id = v["id"] | "";
    if (kind < 0 || kind >= KINDS || !*id || find(id)) continue;
    Device& d = t->d[t->n++];
    d.kind = (Kind)kind;
    copy(d.id, id);
    plain(d.name, v["name"] | "");
    plain(d.model, v["model"] | "");
    copy(d.about, v["about"] | "/"); copy(d.path, v["path"] | ""); copy(d.path2, v["path2"] | ""); copy(d.key, v["key"] | "");
    parseIp(v["ip"] | "", d.ip);
    d.port = v["port"] | 0;
    d.sub = v["sub"] | 0;
    d.top = clampInt(v["top"] | 100, 1, 1000);
    d.fav = v["fav"] | false;
    d.named = v["named"] | false;
    for (int i = 0; i < 6; i++) d.mac[i] = v["mac"][i] | 0;
    int can = v["can"] | 0;
    d.switches = can & 1; d.dims = can & 2; d.colours = can & 4; d.whites = can & 8; d.effects = can & 16; d.plays = can & 32; d.sounds = can & 64; d.tv = can & 128;
    if (d.kind == BRIDGE && !*d.key) d.trouble = NOT_PAIRED;
  }
}
void saveSoon() { dirty = true; dirtyAt = millis(); }
void saveIfDue(bool now) {
  if (!t || !dirty || (!now && millis() - dirtyAt < 4000)) return;
  dirty = false;
  JsonDocument j(&psram);
  {
    Lock l;
    for (int i = 0; i < t->n; i++) {
      const Device& d = t->d[i];
      JsonObject v = j["devices"].add<JsonObject>();
      v["id"] = d.id; v["kind"] = (int)d.kind; v["name"] = d.name; v["model"] = d.model;
      v["ip"] = IPAddress(d.ip).toString(); v["port"] = d.port;
      if (strcmp(d.about, "/")) v["about"] = d.about;
      if (*d.path) v["path"] = d.path;
      if (*d.path2 && d.kind != CAST) v["path2"] = d.path2;
      if (*d.key && d.kind == BRIDGE) v["key"] = d.key;
      if (d.sub) v["sub"] = d.sub;
      if (d.top != 100) v["top"] = d.top;
      if (d.fav) v["fav"] = true;
      if (d.named) v["named"] = true;
      if (memcmp(d.mac, "\0\0\0\0\0\0", 6)) for (int k = 0; k < 6; k++) v["mac"][k] = d.mac[k];
      v["can"] = d.switches | d.dims << 1 | d.colours << 2 | d.whites << 3 | d.effects << 4 | d.plays << 5 | d.sounds << 6 | d.tv << 7;
    }
  }
  store::save("/smart.json", j);
}
bool running() { return t; }
bool start() {
  if (t) return true;
  if (!mutex) mutex = xSemaphoreCreateRecursiveMutex();
  void* m = ps_calloc(1, sizeof(Table));
  if (!m || !mutex) { free(m); return false; }
  t = (Table*)m;
  for (Device& d : t->d) new (&d) Device();
  dirty = false;
  load();
  tuyaLoad();
  quit = urgent = gone = false;
  if (xTaskCreatePinnedToCore(task, "smart", 10240, nullptr, 1, nullptr, 0) == pdPASS) return true;
  gone = true;
  tuyaFree();
  free(t);
  t = nullptr;
  return false;
}
static void dropPictures() {
  for (uint16_t*& p : t->logo) { free(p); p = nullptr; }
  memset(t->tried, 0, sizeof t->tried);
  t->cn = 0;
  t->channelsDone = false;
  free(effects);
  effects = nullptr;
}
void stop() {
  if (!t) return;
  quit = true;
  while (!gone) delay(2);
  saveIfDue(true);
  tuyaFree();
  dropPictures();
  free(t);
  t = nullptr;
}
void look() {
  if (!t) return;
  Lock l;
  t->searchAt = millis();
  t->burst = 0;
  t->lookUntil = millis() + 6000;
  for (int i = 0; i < t->n; i++) if (!t->d[i].online) t->d[i].polledAt = 0;
  for (Job& j : t->j) if (j.used && j.over) j.at = millis();
}
bool looking() { return t && t->lookUntil && !past(t->lookUntil); }
int snapshot(Device* out, int max, bool all) {
  if (!t) return 0;
  Lock l;
  uint8_t order[MAX_DEVICES];
  int n = 0;
  for (int i = 0; i < t->n; i++) if (all || t->d[i].kind != BRIDGE || !*t->d[i].key) order[n++] = i;
  std::sort(order, order + n, [](uint8_t a, uint8_t b) {
    const Device &x = t->d[a], &y = t->d[b];
    if (x.fav != y.fav) return x.fav;
    if (x.kind != y.kind) return x.kind < y.kind;
    int c = strcasecmp(x.name, y.name);
    return c ? c < 0 : strcmp(x.id, y.id) < 0;
  });
  if (n > max) n = max;
  for (int i = 0; i < n; i++) out[i] = t->d[order[i]];
  return n;
}
bool get(const char* id, Device& out) {
  if (!t) return false;
  Lock l;
  Device* d = find(id);
  if (d) out = *d;
  return d;
}
bool want(const char* id, const std::function<void(Device&, Want&)>& f) {
  if (!t) return false;
  Lock l;
  Device* d = find(id);
  if (!d) return false;
  f(*d, d->want);
  d->touchedAt = millis() + (d->kind == ROKU && d->want.what & Want::ON ? 5000 : 0);  // a TV takes its time to wake up
  urgent = true;
  return true;
}
void focus(const char* id, bool withChannels) {
  if (!t) return;
  Lock l;
  if (strcmp(t->focus, id)) {
    copy(t->focus, id);
    t->focusNo++;
    dropPictures();
    t->wantChannels = false;
    if (Device* d = find(id)) if (d->online) d->polledAt = 0;
  }
  if (withChannels) t->wantChannels = true;
}
void recheck(Kind k) {
  if (!t) return;
  Lock l;
  for (int i = 0; i < t->n; i++) if (t->d[i].kind == k) { t->d[i].online = false; t->d[i].polledAt = 0; }
  for (Job& j : t->j) if (j.used && j.kind == k) { j.over = false; j.tries = 0; j.at = millis(); }
}
void again(const char* id) {
  if (!t) return;
  Lock l;
  Device* d = find(id);
  if (!d) return;
  if (d->kind == ROKU) d->sub = 0;
  d->trouble = d->kind == BRIDGE && !*d->key ? NOT_PAIRED : FINE;
  d->polledAt = 0;
  for (Job& j : t->j) if (j.used && j.over && j.ip == d->ip) j.at = millis();
}
bool pair(const char* id) {
  if (!t) return false;
  Lock l;
  Device* d = find(id);
  if (!d || d->kind != BRIDGE) return false;
  copy(t->pairing, id);
  t->pairAt = millis();
  t->pairUntil = millis() + 30000;
  if (!t->pairUntil) t->pairUntil = 1;
  urgent = true;
  return true;
}
int pairLeft() { return t && t->pairUntil && !past(t->pairUntil) ? (t->pairUntil - millis() + 999) / 1000 : 0; }
bool addAddress(const char* s) {
  if (!t) return false;
  uint32_t ip;
  uint16_t port = 0;
  while (*s == ' ') s++;
  if (!parseIp(s, ip, &s)) return false;
  if (*s == ':' && !parsePort(++s, port)) return false;
  while (*s == ' ') s++;
  uint8_t a = ip, b = ip >> 8;
  if (*s || !(a == 10 || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168) || (a == 169 && b == 254))) return false;  // only addresses inside a home
  Lock l;
  t->typedIp = ip;
  t->typedPort = port;
  t->typedAt = millis();
  t->typedStep = 1;
  urgent = true;
  return true;
}
bool adding() { return t && t->typedStep; }
void forget(const char* id) {
  if (!t) return;
  Lock l;
  Device* d = find(id);
  if (!d) return;
  uint32_t ip = d->kind == BRIDGE ? d->ip : 0;
  int k = 0;
  for (int i = 0; i < t->n; i++) if (strcmp(t->d[i].id, id) && !(ip && t->d[i].kind == HUE && t->d[i].ip == ip)) { if (k != i) t->d[k] = t->d[i]; k++; }
  for (int i = k; i < t->n; i++) t->d[i] = Device();
  t->n = k;
  saveSoon();
}
void rename(const char* id, const char* name) {
  if (!t) return;
  Lock l;
  Device* d = find(id);
  if (!d) return;
  d->named = *name;
  if (*name) plain(d->name, name);
  else d->online = false;  // it tells its own name when it is asked again
  saveSoon();
}
void favourite(const char* id, bool on) {
  if (!t) return;
  Lock l;
  if (Device* d = find(id)) { d->fav = on; saveSoon(); }
}
int heard(Heard* out, int max) {
  if (!t) return 0;
  Lock l;
  int n = min(max, t->hn);
  memcpy(out, t->h, n * sizeof(Heard));
  std::sort(out, out + n, [](const Heard& a, const Heard& b) { return a.rank != b.rank ? a.rank > b.rank : ntohl(a.ip) < ntohl(b.ip); });
  return n;
}
int channels(Channel* out, int max, bool* done) {
  if (!t) return 0;
  Lock l;
  int n = min(max, t->cn);
  memcpy(out, t->c, n * sizeof(Channel));
  if (done) *done = t->channelsDone;
  return n;
}
const uint16_t* logo(int i) { return t && i >= 0 && i < t->cn ? t->logo[i] : nullptr; }
bool note(Note& out) {
  if (!t || !t->notes) return false;
  Lock l;
  out = t->note[0];
  memmove(t->note, t->note + 1, sizeof(Note) * --t->notes);
  return true;
}
}  // namespace smart
