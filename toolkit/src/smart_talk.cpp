// What each kind of device wants to hear and what it answers. All of it runs in the Smart home task, one device at a time.
#include <WiFi.h>
#include <esp32s3/rom/miniz.h>
#include <esp32s3/rom/tjpgd.h>
#include "smart_in.h"

namespace smart {
const char* const KEYS[] = {"Up", "Down", "Left", "Right", "Select", "Back", "Home", "Info", "InstantReplay", "Rev", "Play", "Fwd", "VolumeMute", "Power", "FindRemote", "VolumeUp", "VolumeDown", "PowerOn", "PowerOff", "Enter", "Backspace"};
static_assert(sizeof KEYS / sizeof *KEYS == K_COUNT, "one name per key");

int gapMs(Kind k) { return k == ROKU ? 170 : k == HUE ? 330 : k == WIZ || k == GOVEE || k == LIFX ? 80 : k == TUYA ? 300 : 200; }
static const char* end() { return page + pageN; }
template <size_t N> static void makeId(char (&out)[N], const char* kind, const char* unique, uint32_t ip) {  // letters and digits only
  size_t n = snprintf(out, N, "%s-", kind), n0 = n;
  for (; unique && *unique && n + 1 < N; unique++) if (isalnum((uint8_t)*unique) || *unique == '_') out[n++] = *unique;
  out[n] = 0;
  if (n < n0 + 4) snprintf(out + n0, N - n0, "%08x", (unsigned)ip);
}
static bool parseMac(const char* s, uint8_t* mac) {  // with or without ':'
  uint8_t m[6];
  for (int i = 0; i < 6; i++) {
    char b[3] = {s[0], s[0] ? s[1] : '\0', 0}, *e;
    m[i] = strtoul(b, &e, 16);
    if (e != b + 2) return false;
    s += 2;
    if (*s == ':' || *s == '-') s++;
  }
  memcpy(mac, m, 6);
  return true;
}
static int level100(JsonVariantConst v, int full = 100) { return v.is<float>() ? clampInt(lroundf(constrain(v.as<float>(), -1e6f, 1e6f) * 100 / full), 0, 100) : -1; }
static int get(const Device& d, const char* path, int ms = 2500) {
  Ask a;
  a.ip = d.ip; a.port = d.port; a.path = path; a.ms = ms;
  return http(a);
}
static int send(const Device& d, const char* method, const char* path, const char* body, const char* extra = "") {
  Ask a;
  a.method = method; a.ip = d.ip; a.port = d.port; a.path = path; a.body = body; a.extra = extra;
  return http(a);
}
static Went went(int status) { return status >= 200 && status < 300 ? OK_ : status ? REFUSED : aborted() ? GIVEN_UP : NO_ANSWER; }

// ---------------------------------------------------------------- one question by UDP: sent up to three times, because packets get lost
static struct { bool wanted = false; uint32_t ip; uint16_t port; char method[20]; uint16_t type; uint8_t text[1024]; size_t n; } reply;
static bool exchange(uint32_t ip, uint16_t port, const void* p, size_t n, const char* method, uint16_t type = 0, uint16_t from = 0) {
  copy(reply.method, method);
  reply.ip = ip;
  reply.port = from ? from : port;
  reply.type = type;
  reply.wanted = true;
  bool ok = false;
  for (int go = 0; go < 3 && !ok && !aborted(); go++) {
    answered = false;
    sendTo(ip, port, p, n, port == 4003 ? ASK_GOVEE : ASK_BULBS);
    pump(-1, false, 450);
    ok = answered;
  }
  answered = reply.wanted = false;
  return ok;
}
static void keep(const uint8_t* p, size_t n) { reply.n = n < sizeof reply.text - 1 ? n : sizeof reply.text - 1; memcpy(reply.text, p, reply.n); reply.text[reply.n] = 0; answered = true; reply.wanted = false; }
static bool jsonReply(JsonDocument& d) { return !deserializeJson(d, (const char*)reply.text, reply.n); }

void bulbSaid(uint32_t ip, uint16_t port, uint8_t* p, size_t n) {
  bool mine = reply.wanted && reply.ip == ip && reply.port == port;
  if (port == 38899) {
    JsonDocument d(&psram);
    if (deserializeJson(d, (const char*)p, n)) return;
    const char* m = d["method"] | "";
    if (mine && !strcmp(m, reply.method)) keep(p, n);
    else if (!strcmp(m, "registration")) candidate(WIZ, ip, 38899);
  } else if (port == 56700 && lifxOk(p, n)) {
    uint16_t type = get16(p + 32);
    if (mine && type == reply.type) keep(p, n);
    else if (type == 3 && n >= 41) {
      char mac[13];
      for (int i = 0; i < 6; i++) sprintf(mac + i * 2, "%02x", p[8 + i]);
      candidate(LIFX, ip, 56700, mac);
    }
  } else if (port == 9999) {
    kasaClear(p, n);
    if (n > 2 && *p == '{') candidate(KASA, ip, 9999);
  } else if (port == 20002 && n > 17 && n < 1400) {  // new TP-Link ones: they say what they are, but want the owner's TP-Link password for the rest
    JsonDocument d(&psram);
    if (deserializeJson(d, (const char*)p + 16, n - 16)) return;
    char model[32];
    plain(model, d["result"]["device_model"] | "");
    heardFrom(ip, *model ? model : "TP-Link device", "Needs a TP-Link login", "New Kasa and Tapo models only talk after a login with the TP-Link password. T-Kit can't do that", "TP-Link", Icon::Key, 6);
  }
}
void goveeSaid(uint32_t ip, uint8_t* p, size_t n) {
  JsonDocument d(&psram);
  if (deserializeJson(d, (const char*)p, n)) return;
  const char* c = d["msg"]["cmd"] | "";
  if (reply.wanted && reply.ip == ip && reply.port == 4003 && !strcmp(c, reply.method)) { keep(p, n); return; }
  if (strcmp(c, "scan")) return;
  char about[80];
  snprintf(about, sizeof about, "%.20s/%.40s", d["msg"]["data"]["sku"] | "", d["msg"]["data"]["device"] | "");
  candidate(GOVEE, ip, 4003, about);
}

// ---------------------------------------------------------------- Roku
static void rokuControl(Device& d) {  // newer ones say whether they take orders from apps. sub: 1 = a button was refused, 2 = it says no, 3 = it says yes
  char t[16];
  if (!xmlText(page, end(), "ecp-setting-mode", t, sizeof t) || !*t) return;
  bool no = !strcasecmp(t, "limited") || !strcasecmp(t, "disabled");
  d.sub = no ? 2 : 3;
  if (no) d.trouble = BLOCKED;
  else if (d.trouble == BLOCKED) d.trouble = FINE;
}
static bool rokuWho(Device& d) {
  if (get(d, "/query/device-info") != 200 || !xml(page, end(), "device-info")) return false;
  char t[40], v[24];
  pageText(page, "serial-number", t, sizeof t);
  if (!*t) pageText(page, "udn", t, sizeof t);
  makeId(d.id, "roku", t, d.ip);
  for (const char* tag : {"user-device-name", "friendly-device-name", "default-device-name", "model-name"}) if (xmlText(page, end(), tag, d.name, sizeof d.name) && *d.name) break;
  pageText(page, "vendor-name", v, sizeof v);
  pageText(page, "model-name", t, sizeof t);
  snprintf(d.model, sizeof d.model, "%s %s", v, t);
  d.tv = xmlIs(page, end(), "is-tv", "true");
  d.sounds = d.tv || xmlIs(page, end(), "supports-audio-volume-control", "true");
  d.plays = true;
  pageText(page, "wifi-mac", t, sizeof t);
  if (!parseMac(t, d.mac)) { pageText(page, "ethernet-mac", t, sizeof t); parseMac(t, d.mac); }
  d.on = !xmlText(page, end(), "power-mode", t, sizeof t) || !strcmp(t, "PowerOn");
  rokuControl(d);
  return true;
}
static Went rokuAsk(Device& d, bool open) {
  int s;
  static uint8_t turn = 0;
  if (!open || !d.sub || turn++ % 4 == 0) {
    s = get(d, "/query/device-info");
    if (s != 200) return s == 401 || s == 403 ? (d.trouble = BLOCKED, OK_) : went(s ? s : 0);
    char t[24];
    d.on = !xmlText(page, end(), "power-mode", t, sizeof t) || !strcmp(t, "PowerOn");
    rokuControl(d);
  }
  s = get(d, "/query/active-app");
  if (!s) return went(s);
  if (s == 200) {
    Span at, a = xml(page, end(), "app", &at);
    char id[40] = "";
    if (a) attr(at, "id", id, sizeof id);
    if (!a || !xmlText(page, end(), "app", d.now, sizeof d.now) || !*d.now) copy(d.now, "");
    else if (!*id || !strcmp(d.now, "Roku")) copy(d.now, "Home screen");
  }
  s = get(d, "/query/media-player");
  if (!s) return went(s);
  if (s == 401 || s == 403) { d.trouble = BLOCKED; return OK_; }
  if (s == 200) {
    if (d.trouble == BLOCKED && !d.sub) d.trouble = FINE;  // sub = a button was refused: only a button can show that it is over
    Span at, a = xml(page, end(), "player", &at);
    char st[16] = "";
    if (a) attr(at, "state", st, sizeof st);
    d.playing = !strcmp(st, "play");
    bool media = d.playing || !strcmp(st, "pause") || !strcmp(st, "buffer");
    long pos = media ? xmlNumber(page, end(), "position") : -1, len = media ? xmlNumber(page, end(), "duration") : -1;
    d.pos = pos >= 0 ? pos / 1000 : -1;
    d.len = len > 0 ? len / 1000 : -1;
  }
  static uint32_t noLevel = 0;  // older Rokus do not know this question: do not keep asking
  if (open && d.sounds && noLevel != d.ip) {
    s = get(d, "/query/audio-device");
    long v = s == 200 ? xmlNumber(page, end(), "volume") : -1;
    if (v >= 0 && v <= 100) { d.level = d.real = v; d.muted = xmlIs(page, end(), "muted", "true"); }
    else if (s >= 400) noLevel = d.ip;
  }
  return OK_;
}
static Went rokuKey(Device& d, const char* key) {
  char path[64];
  snprintf(path, sizeof path, "/keypress/%s", key);
  int s = send(d, "POST", path, nullptr);
  if (s >= 400 && s < 500 && s != 404) { d.trouble = BLOCKED; d.sub = 1; return REFUSED; }  // Roku says the number can differ. 404 = it has no such button
  if (s >= 200 && s < 300) { d.sub = 0; if (d.trouble == BLOCKED) d.trouble = FINE; }
  return went(s);
}
void wake(const Device& d) {
  uint8_t m[102];
  memset(m, 0xFF, 6);
  if (!memcmp(d.mac, "\0\0\0\0\0\0", 6)) return;
  for (int i = 0; i < 16; i++) memcpy(m + 6 + i * 6, d.mac, 6);
  uint32_t all = (uint32_t)WiFi.localIP() | ~(uint32_t)WiFi.subnetMask();
  for (int i = 0; i < 3; i++) { sendTo(all, 9, m, sizeof m, ASK_BULBS); pump(-1, false, 100); }
}
static Went rokuTell(Device& d, Want& w, const char*& why) {  // the task hands over one thing at a time
  Went r = OK_;
  why = "It didn't answer";
  char t[90];
  if (w.what & Want::LAUNCH) {
    snprintf(t, sizeof t, "/launch/%s", w.app);
    int s = send(d, "POST", t, nullptr);
    if (s == 401 || s == 403) d.trouble = BLOCKED;
    r = went(s);
    if (s == 503) r = OK_;  // seen from Rokus that open it anyway
  } else if (w.what & Want::KEY) r = rokuKey(d, KEYS[w.keys[0] < K_COUNT ? w.keys[0] : K_OK]);
  else if (w.what & Want::TYPE) {
    copy(t, "Lit_");
    char one[2] = {w.text[0], 0};
    percent(one, t + 4, sizeof t - 4);
    r = rokuKey(d, t);
  } else if (w.what & Want::STEP) r = rokuKey(d, w.step > 0 ? "VolumeUp" : "VolumeDown");
  else if (w.what & Want::MUTE) r = rokuKey(d, "VolumeMute");
  else if (w.what & Want::PLAY) r = rokuKey(d, "Play");
  else if (w.what & Want::ON) {
    if (w.on) { wake(d); pump(-1, false, 700); }
    r = rokuKey(d, w.on ? "PowerOn" : "PowerOff");
    if (r == NO_ANSWER && w.on) why = "It didn't wake up. A TV that is fully off needs its own remote";
  }
  if (d.trouble == BLOCKED) why = "This TV refuses apps. Open it in Smart home to see what to change";
  else if (r == REFUSED) why = "The Roku said no to that";
  return r;
}

// ---- pictures: JPEG and PNG are unpacked by code in the chip's ROM, then averaged down to one tile
struct Shrink {
  struct Cell { uint32_t r, g, b, n; };
  Cell* c;
  int w, h;
  void add(int x, int y, int r, int g, int b) {
    int i = (y * ICON_H / h) * ICON_W + x * ICON_W / w;
    if (i < 0 || i >= ICON_W * ICON_H) return;
    c[i].r += r; c[i].g += g; c[i].b += b; c[i].n++;
  }
};
struct JpegIn { const uint8_t* p; size_t left; Shrink* s; };
static UINT jpegIn(JDEC* j, BYTE* to, UINT n) {
  JpegIn* in = (JpegIn*)j->device;
  if (n > in->left) n = in->left;
  if (to) memcpy(to, in->p, n);
  in->p += n;
  in->left -= n;
  return n;
}
static UINT jpegOut(JDEC* j, void* px, JRECT* r) {
  Shrink* s = ((JpegIn*)j->device)->s;
  const uint8_t* p = (const uint8_t*)px;
  for (int y = r->top; y <= r->bottom; y++) for (int x = r->left; x <= r->right; x++, p += 3) s->add(x, y, p[0], p[1], p[2]);
  return !quit;
}
static bool jpeg(Shrink& s) {
  JDEC j;
  JpegIn in{(const uint8_t*)page, pageN, &s};
  void* pool = ps_malloc(8192);
  bool ok = pool && jd_prepare(&j, jpegIn, pool, 8192, &in) == JDR_OK && j.width && j.height && j.width <= 1000 && j.height <= 1000;
  if (ok) { s.w = j.width; s.h = j.height; ok = jd_decomp(&j, jpegOut, 0) == JDR_OK; }
  free(pool);
  return ok;
}
static bool png(Shrink& s) {
  Png g;
  const uint8_t *p = (const uint8_t*)page, *e = p + pageN;
  if (!pngHead(p, pageN, g) || g.stride * g.h > 1500000) return false;
  size_t rawN = g.stride * g.h, outN = 0;
  uint8_t* raw = (uint8_t*)ps_malloc(rawN);
  tinfl_decompressor* z = (tinfl_decompressor*)ps_malloc(sizeof(tinfl_decompressor));
  const uint8_t *pal = nullptr, *clear = nullptr;
  uint32_t palN = 0, clearN = 0;
  tinfl_status st = TINFL_STATUS_NEEDS_MORE_INPUT;
  if (raw && z) {
    tinfl_init(z);
    for (p += 8; p + 12 <= e && st > TINFL_STATUS_DONE;) {
      uint32_t n = (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
      if (n > (size_t)(e - p) - 12) break;
      if (!memcmp(p + 4, "PLTE", 4)) { pal = p + 8; palN = n / 3; }
      if (!memcmp(p + 4, "tRNS", 4)) { clear = p + 8; clearN = n; }
      if (!memcmp(p + 4, "IDAT", 4)) {
        size_t in = n, room = rawN - outN;
        st = tinfl_decompress(z, p + 8, &in, raw, raw + outN, &room, TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_HAS_MORE_INPUT | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
        outN += room;
      }
      p += n + 12;
    }
  }
  bool ok = raw && z && outN == rawN && pngUnfilter(raw, g) && (g.kind != 3 || pal);
  if (ok) {
    s.w = g.w; s.h = g.h;
    for (int y = 0; y < g.h; y++) {
      const uint8_t* q = raw + y * g.stride + 1;
      for (int x = 0; x < g.w; x++, q += g.bpp) {
        int r, gr, b, a = 255;
        if (g.kind == 3) { if (*q >= palN) { r = gr = b = 0; } else { r = pal[*q * 3]; gr = pal[*q * 3 + 1]; b = pal[*q * 3 + 2]; } if (*q < clearN) a = clear[*q]; }
        else if (g.kind == 0 || g.kind == 4) { r = gr = b = q[0]; if (g.kind == 4) a = q[1]; }
        else { r = q[0]; gr = q[1]; b = q[2]; if (g.kind == 6) a = q[3]; }
        s.add(x, y, (r * a + 24 * (255 - a)) / 255, (gr * a + 28 * (255 - a)) / 255, (b * a + 40 * (255 - a)) / 255);
      }
      if (!(y & 31)) vTaskDelay(1);
    }
  }
  free(raw);
  free(z);
  return ok;
}
uint16_t* rokuLogo(const Device& d, const char* id, bool& later) {
  char path[64];
  snprintf(path, sizeof path, "/query/icon/%s", id);
  int s = get(d, path, 4000);
  later = !s && aborted();
  if (s != 200) return nullptr;
  Shrink k{(Shrink::Cell*)ps_calloc(ICON_W * ICON_H, sizeof(Shrink::Cell)), 1, 1};
  uint16_t* out = nullptr;
  if (k.c && (pageN > 2 && (uint8_t)page[0] == 0xFF ? jpeg(k) : png(k)) && (out = (uint16_t*)ps_malloc(ICON_W * ICON_H * 2))) {
    for (int i = 0; i < ICON_W * ICON_H; i++) {
      Shrink::Cell c = k.c[i];
      if (!c.n) c = i % ICON_W ? k.c[i - 1] : i ? k.c[i - ICON_W] : Shrink::Cell{0, 0, 0, 1};  // a picture smaller than the tile
      if (!c.n) c.n = 1;
      k.c[i] = c;
      uint16_t v = rgb(c.r / c.n, c.g / c.n, c.b / c.n);
      out[i] = v << 8 | v >> 8;
    }
  }
  free(k.c);
  return out;
}
bool rokuChannels(const Device& d) {
  if (get(d, "/query/apps", 4000) != 200) return false;
  Channel* list = (Channel*)ps_calloc(MAX_CHANNELS, sizeof(Channel));
  if (!list) return false;
  int n = 0;
  const char* p = page;
  while (n < MAX_CHANNELS) {
    Span at, a = xml(p, end(), "app", &at);
    if (!a) break;
    p = a.end();
    Channel& c = list[n];
    char type[8], tmp[200];
    attr(at, "type", type, sizeof type);
    if (!attr(at, "id", c.id, sizeof c.id) || !idOk(c.id) || strstr(c.id, "..")) continue;
    plain(tmp, unescape(a.p, a.n, tmp, sizeof tmp), c.name, sizeof c.name);
    c.input = !strcmp(type, "tvin");
    if (!*c.name) copy(c.name, c.id);
    n++;
  }
  std::stable_partition(list, list + n, [](const Channel& c) { return c.input; });
  setChannels(d.id, list, n);
  free(list);
  return true;
}

// ---------------------------------------------------------------- UPnP speakers and Sonos
static const char RC[] = "urn:schemas-upnp-org:service:RenderingControl:1", AV[] = "urn:schemas-upnp-org:service:AVTransport:1", GRC[] = "urn:schemas-upnp-org:service:GroupRenderingControl:1";
static const char SONOS_GROUP[] = "/MediaRenderer/GroupRenderingControl/Control";
static int soap(const Device& d, const char* path, const char* service, const char* action, const char* args = "") {
  char body[600], head[140];
  snprintf(body, sizeof body, "<?xml version=\"1.0\" encoding=\"utf-8\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
           "<s:Body><u:%s xmlns:u=\"%s\"><InstanceID>0</InstanceID>%s</u:%s></s:Body></s:Envelope>", action, service, args, action);
  snprintf(head, sizeof head, "SOAPACTION: \"%s#%s\"\r\n", service, action);
  Ask a;
  a.method = "POST"; a.ip = d.ip; a.port = d.port; a.path = path; a.body = body; a.type = "text/xml; charset=\"utf-8\""; a.extra = head;
  return http(a);
}
// A path from a description, joined to where the description came from. false = it points somewhere else.
static bool join(const Device& d, const char* base, const char* p, char* out, size_t size) {
  Url u;
  if (!strncasecmp(p, "http", 4)) {
    if (!parseUrl(p, u) || u.ip != d.ip || u.port != d.port) return false;
    p = u.path;
  }
  int n;
  if (*p == '/') n = snprintf(out, size, "%s", p);
  else {
    const char* cut = strrchr(base, '/');
    n = snprintf(out, size, "%.*s%s", cut ? (int)(cut - base + 1) : 0, base, p);
  }
  for (const char* c = out; *c; c++) if (*c <= ' ' || *c > '~') return false;
  return n > 0 && n < (int)size && *out == '/';
}
static bool speakerWho(Device& d, const char* path) {
  if (get(d, path, 4000) != 200) return false;
  d.online = true;
  Span dev = xml(page, end(), "device");
  if (!dev) return false;
  char maker[32], t[64], link[200], scpd[100] = "";
  xmlText(dev.p, dev.end(), "friendlyName", d.name, sizeof d.name);
  xmlText(dev.p, dev.end(), "manufacturer", maker, sizeof maker);
  xmlText(dev.p, dev.end(), "modelName", d.model, sizeof d.model);
  xmlText(dev.p, dev.end(), "UDN", t, sizeof t);
  if (strstr(maker, "Sonos")) {
    d.kind = SONOS;
    if (xmlText(dev.p, dev.end(), "roomName", link, sizeof link) && *link) copy(d.name, link);
    char* mr = strstr(t, "_M");
    if (mr) *mr = 0;
  }
  if (!*d.name) copy(d.name, *d.model ? d.model : "Speaker");
  makeId(d.id, d.kind == SONOS ? "sonos" : "upnp", strncmp(t, "uuid:", 5) ? t : t + 5, d.ip);
  for (Span s = xml(page, end(), "service"); s; s = xml(s.end(), end(), "service")) {  // not "for (; Span s = ...; p = s.end())": this compiler forgets s before the last part
    xmlText(s.p, s.end(), "serviceType", t, sizeof t);
    if (!xmlText(s.p, s.end(), "controlURL", link, sizeof link)) continue;
    if (strstr(t, ":RenderingControl:") && !*d.path && join(d, path, link, d.path, sizeof d.path)) {
      if (xmlText(s.p, s.end(), "SCPDURL", link, sizeof link) && !join(d, path, link, scpd, sizeof scpd)) *scpd = 0;
    }
    if (strstr(t, ":AVTransport:") && !*d.path2) join(d, path, link, d.path2, sizeof d.path2);
  }
  heardFrom(d.ip, d.name, d.kind == SONOS ? "Sonos speaker" : *d.path ? "Speaker, TV or receiver" : "Network device", "UPnP", maker, *d.path ? Icon::Speaker : Icon::Wifi, *d.path ? 6 : 3);
  if (!*d.path) return false;  // a router, a hard disk ...: only listed
  d.plays = *d.path2;
  d.sounds = true;
  if (*scpd && d.kind == SPEAKER && get(d, scpd, 3000) == 200)  // how loud is full? Not always 100
    for (Span s = xml(page, end(), "stateVariable"); s; s = xml(s.end(), end(), "stateVariable"))
      if (xmlIs(s.p, s.end(), "name", "Volume")) { long m = xmlNumber(s.p, s.end(), "maximum"); if (m > 0 && m <= 1000) d.top = m; break; }
  return true;
}
static bool takeLevel(Device& d, const char* tag) {
  long v = xmlNumber(page, end(), tag);
  if (v < 0 || v > d.top) return false;
  d.level = d.real = v * 100 / d.top;
  return true;
}
static Went speakerAsk(Device& d, bool open) {
  int s = 0;
  if (d.kind == SONOS && !d.sub) {
    s = soap(d, SONOS_GROUP, GRC, "GetGroupVolume");
    if (!s) return went(s);
    if (s == 200) takeLevel(d, "CurrentVolume");
    else d.sub = 1;  // part of a group that another speaker leads: only its own volume then
  }
  if (d.kind != SONOS || d.sub) {
    s = soap(d, d.path, RC, "GetVolume", "<Channel>Master</Channel>");
    if (!s) return went(s);
    if (s != 200 || !takeLevel(d, "CurrentVolume")) { d.level = -1; if (s >= 400) d.trouble = FIXED_VOLUME; }
    else if (d.trouble == FIXED_VOLUME) d.trouble = FINE;
  }
  d.on = true;
  if (open) {
    s = d.kind == SONOS && !d.sub ? soap(d, SONOS_GROUP, GRC, "GetGroupMute") : soap(d, d.path, RC, "GetMute", "<Channel>Master</Channel>");
    if (s == 200) d.muted = xmlNumber(page, end(), "CurrentMute") > 0 || xmlIs(page, end(), "CurrentMute", "true");
  }
  if (!*d.path2) return OK_;
  s = soap(d, d.path2, AV, "GetTransportInfo");
  if (!s) return went(s);
  if (s == 200) { char t[24]; pageText(page, "CurrentTransportState", t, sizeof t); d.playing = !strcmp(t, "PLAYING") || !strcmp(t, "TRANSITIONING"); }
  s = soap(d, d.path2, AV, "GetPositionInfo");
  if (!s) return went(s);
  *d.now = *d.by = 0;
  d.pos = d.len = -1;
  if (s != 200) return OK_;
  char t[24];
  pageText(page, "TrackDuration", t, sizeof t);
  d.len = clockSeconds(t);
  if (d.len <= 0) d.len = -1;
  pageText(page, "RelTime", t, sizeof t);
  d.pos = clockSeconds(t);
  Span m = xml(page, end(), "TrackMetaData");
  if (!m) return OK_;
  size_t n = unescape(m.p, m.n, page, m.n + 5 < PAGE ? m.n + 5 : PAGE);  // XML inside XML
  pageN = n;
  if (!xmlText(page, end(), "streamContent", d.now, sizeof d.now) || !*d.now) xmlText(page, end(), "title", d.now, sizeof d.now);
  if (!xmlText(page, end(), "creator", d.by, sizeof d.by) || !*d.by) xmlText(page, end(), "artist", d.by, sizeof d.by);
  return OK_;
}
static Went speakerTell(Device& d, Want& w, const char*& why) {
  char a[120];
  int s = 200;
  why = "It didn't answer";
  if (w.what & Want::LEVEL) {
    int target = clampInt(w.level, 0, 100);
    if (d.kind == SONOS && !d.sub && d.real >= 0) {
      if (target != d.real) {
        snprintf(a, sizeof a, "<Adjustment>%d</Adjustment>", target - d.real);
        s = soap(d, SONOS_GROUP, GRC, "SetRelativeGroupVolume", a);
        if (s == 200) takeLevel(d, "NewVolume");
      }
    } else {
      snprintf(a, sizeof a, "<Channel>Master</Channel><DesiredVolume>%d</DesiredVolume>", (target * d.top + 50) / 100);
      s = soap(d, d.path, RC, "SetVolume", a);
      if (s == 200) d.level = d.real = target;
    }
  }
  if (s && w.what & Want::MUTE) {
    bool group = d.kind == SONOS && !d.sub;
    snprintf(a, sizeof a, "%s<DesiredMute>%d</DesiredMute>", group ? "" : "<Channel>Master</Channel>", w.mute);
    s = soap(d, group ? SONOS_GROUP : d.path, group ? GRC : RC, group ? "SetGroupMute" : "SetMute", a);
    if (s == 200) d.muted = w.mute;
  }
  if (s && *d.path2 && w.what & Want::TRACK) s = soap(d, d.path2, AV, w.track > 0 ? "Next" : "Previous");
  if (s && *d.path2 && w.what & Want::PLAY) { s = soap(d, d.path2, AV, w.play ? "Play" : "Pause", w.play ? "<Speed>1</Speed>" : ""); if (s == 200) d.playing = w.play; }
  if (s >= 400) why = strstr(page, ">701<") ? "Not possible right now. Is something in its queue?" : "The speaker said no to that";
  return went(s);
}

// ---------------------------------------------------------------- Chromecast and Google speakers: one TLS connection, both sides talk whenever they like
static const char TO_LINK[] = "urn:x-cast:com.google.cast.tp.connection", TO_BEAT[] = "urn:x-cast:com.google.cast.tp.heartbeat", TO_BOX[] = "urn:x-cast:com.google.cast.receiver", TO_MEDIA[] = "urn:x-cast:com.google.cast.media";
static uint32_t castIp = 0;
static char castApp[64] = "";  // the running app we said hello to
static int castSession = 0;    // what plays in it, 0 = nothing or not asked yet
static bool castSay(const char* to, const char* space, const char* json) {
  uint8_t f[420];
  size_t n = castFrame(f, sizeof f, to, space, json);
  return n && safeLink.write(f, n);
}
static bool castExact(uint8_t* p, size_t n, uint32_t until) {
  while (n) {
    int left = (int)(until - millis()), k = left > 0 ? safeLink.read(p, n, left) : -1;
    if (k <= 0) return false;
    p += k;
    n -= k;
  }
  return true;
}
static bool castHear(const char* type, JsonDocument& doc, int ms) {  // waits for a message of this type, answers heartbeats meanwhile
  uint32_t until = millis() + ms;
  for (int i = 0; i < 30; i++) {
    uint8_t l[4];
    if (!castExact(l, 4, until)) break;
    size_t n = (uint32_t)l[0] << 24 | l[1] << 16 | l[2] << 8 | l[3];
    if (!n || n >= PAGE || !castExact((uint8_t*)page, n, until)) break;
    page[pageN = n] = 0;
    Span from, space, json;
    if (!castRead((const uint8_t*)page, n, from, space, json) || deserializeJson(doc, json.p, json.n)) continue;
    const char* t = doc["type"] | "";
    if (!strcmp(t, "PING")) castSay("receiver-0", TO_BEAT, "{\"type\":\"PONG\"}");
    if (!strcmp(t, type)) return true;
    if (!strcmp(t, "CLOSE") && from.n && strncmp(from.p, "receiver-0", 10)) *castApp = 0;
  }
  safeLink.close();
  castIp = 0;
  return false;
}
static bool castOpen(Device& d) {
  bool old = safeLink.fd >= 0 && castIp == d.ip && safeLink.ip == d.ip && safeLink.port == d.port;
  if (!safeLink.open(d.ip, d.port, true, 1500)) { castIp = 0; return false; }
  if (old) return true;
  castIp = d.ip;
  *castApp = 0;
  castSession = 0;
  return castSay("receiver-0", TO_LINK, "{\"type\":\"CONNECT\"}");
}
static bool castStatus(Device& d, JsonDocument& doc) {
  if (!castHear("RECEIVER_STATUS", doc, 3000)) return false;
  JsonVariantConst v = doc["status"]["volume"];
  if (v["level"].is<float>()) d.level = d.real = level100(v["level"], 1);
  d.muted = v["muted"] | false;
  d.trouble = !strcmp(v["controlType"] | "", "fixed") ? FIXED_VOLUME : FINE;
  JsonVariantConst a = doc["status"]["applications"][0];
  const char* t = a["transportId"] | "";
  copy(d.path2, idOk(t) && strlen(t) < sizeof d.path2 ? t : "");
  plain(d.now, a["statusText"] | "");
  plain(d.by, a["displayName"] | "");
  if (a["isIdleScreen"] | false) *d.now = *d.by = *d.path2 = 0;
  d.on = true;
  return true;
}
static bool castMedia(Device& d) {
  JsonDocument doc(&psram);
  if (!castHear("MEDIA_STATUS", doc, 2000)) return false;
  JsonVariantConst s = doc["status"][0], m = s["media"];
  castSession = s["mediaSessionId"] | 0;
  d.plays = castSession;
  const char* st = s["playerState"] | "";
  d.playing = !strcmp(st, "PLAYING") || !strcmp(st, "BUFFERING");
  float at = s["currentTime"] | -1.0f, len = m["duration"] | -1.0f;
  d.pos = at >= 0 && at < 1e6f ? at : -1;
  d.len = len > 0 && len < 1e6f ? len : -1;
  const char* t = m["metadata"]["title"] | "";
  const char* by = m["metadata"]["artist"] | (m["metadata"]["subtitle"] | "");
  if (*t) { plain(d.now, t); plain(d.by, by); }
  return true;
}
static Went castAsk(Device& d) {
  JsonDocument doc(&psram);
  if (!castOpen(d) || !castSay("receiver-0", TO_BOX, "{\"type\":\"GET_STATUS\",\"requestId\":1}") || !castStatus(d, doc)) return went(0);
  if (!*d.path2) { *castApp = 0; castSession = 0; d.plays = d.playing = false; d.pos = d.len = -1; return OK_; }
  if (strcmp(castApp, d.path2)) {
    copy(castApp, d.path2);
    castSession = 0;
    castSay(castApp, TO_LINK, "{\"type\":\"CONNECT\"}");
  }
  castSay(castApp, TO_MEDIA, "{\"type\":\"GET_STATUS\",\"requestId\":2}");
  castMedia(d);  // apps without media do not answer that: fine
  return OK_;
}
static Went castTell(Device& d, Want& w, const char*& why) {
  why = "It didn't answer";
  JsonDocument doc(&psram);
  char t[120];
  if (!castOpen(d)) return went(0);
  if (w.what & (Want::LEVEL | Want::MUTE)) {
    if (d.trouble == FIXED_VOLUME) { why = "Its volume is fixed. Use the TV or amplifier it is plugged into"; return REFUSED; }
    if (w.what & Want::LEVEL) snprintf(t, sizeof t, "{\"type\":\"SET_VOLUME\",\"volume\":{\"level\":%.2f},\"requestId\":3}", clampInt(w.level, 0, 100) / 100.0);
    else snprintf(t, sizeof t, "{\"type\":\"SET_VOLUME\",\"volume\":{\"muted\":%s},\"requestId\":3}", w.mute ? "true" : "false");
    if (!castSay("receiver-0", TO_BOX, t) || !castStatus(d, doc)) return went(0);
  }
  if (w.what & (Want::PLAY | Want::TRACK)) {
    if (!castSession || strcmp(castApp, d.path2)) {  // a new connection knows nothing yet
      Went r = castAsk(d);
      if (r != OK_) return r;
    }
    if (!castSession || castIp != d.ip) { why = "Nothing is playing on it"; return REFUSED; }
    if (w.what & Want::TRACK) snprintf(t, sizeof t, "{\"type\":\"QUEUE_UPDATE\",\"jump\":%d,\"mediaSessionId\":%d,\"requestId\":4}", w.track, castSession);
    else snprintf(t, sizeof t, "{\"type\":\"%s\",\"mediaSessionId\":%d,\"requestId\":4}", w.play ? "PLAY" : "PAUSE", castSession);
    if (!castSay(castApp, TO_MEDIA, t) || !castMedia(d)) return went(0);
  }
  return OK_;
}

// ---------------------------------------------------------------- Philips Hue. A bridge gives a key once its button was pressed; rooms are what the owner sees
static int hue(const Device& d, const char* method, const char* path, const char* body = nullptr, int ms = 4000) {
  char head[110] = "";
  if (*d.key) snprintf(head, sizeof head, "hue-application-key: %s\r\n", d.key);
  Ask a;
  a.method = method; a.ip = d.ip; a.port = d.port; a.path = path; a.body = body; a.extra = head; a.ms = ms; a.secure = d.sub;
  return http(a);
}
static bool bridgeWho(Device& d, bool secure) {
  d.sub = secure;
  if (hue(d, "GET", "/api/config") != 200) {
    if (d.port != 443) return false;  // very old bridges only speak without TLS
    d.sub = 0;
    d.port = 80;
    if (hue(d, "GET", "/api/config") != 200) return false;
  }
  JsonDocument j(&psram);
  if (!jsonPage(j) || !(j["bridgeid"] | (const char*)nullptr)) return false;
  makeId(d.id, "hue", j["bridgeid"] | "", d.ip);
  plain(d.name, j["name"] | "Hue Bridge");
  plain(d.model, j["modelid"] | "");
  d.trouble = NOT_PAIRED;
  return true;
}
int huePair(Device& d) {
  int s = hue(d, "POST", "/api", "{\"devicetype\":\"tkit#tembed\",\"generateclientkey\":true}");
  JsonDocument j(&psram);
  if (s != 200 || !jsonPage(j)) return -1;
  const char* k = j[0]["success"]["username"] | "";
  if (!idOk(k) || strlen(k) >= sizeof d.key) return 0;
  copy(d.key, k);
  d.trouble = FINE;
  return 1;
}
static bool hueRooms(Device& b, const char* path) {
  if (hue(b, "GET", path, nullptr, 6000) != 200) return false;
  JsonDocument f, j(&psram);
  f["data"][0]["metadata"]["name"] = f["data"][0]["services"][0]["rid"] = f["data"][0]["services"][0]["rtype"] = true;
  if (!jsonPage(j, &f)) return false;
  for (JsonVariantConst r : j["data"].as<JsonArrayConst>())
    for (JsonVariantConst s : r["services"].as<JsonArrayConst>()) {
      const char* id = s["rid"] | "";
      if (strcmp(s["rtype"] | "", "grouped_light") || !idOk(id) || strlen(id) > 40) continue;
      Device d;
      d.kind = HUE;
      d.sub = b.sub; d.ip = b.ip; d.port = b.port;
      copy(d.key, b.key);
      makeId(d.id, "room", id, b.ip);
      snprintf(d.path, sizeof d.path, "/clip/v2/resource/grouped_light/%s", id);
      plain(d.name, r["metadata"]["name"] | "Room");
      copy(d.model, "Hue room");
      d.switches = d.dims = d.colours = d.whites = true;
      merge(d);
    }
  return true;
}
static void hueState(Device& d, JsonVariantConst g) {
  d.on = g["on"]["on"] | false;
  if (g["dimming"]["brightness"].is<float>()) d.level = d.real = level100(g["dimming"]["brightness"]);
}
static Went bridgeAsk(Device& b) {
  static uint32_t roomsAt = 0, roomsOf = 0;
  if (!*b.key) return went(hue(b, "GET", "/api/config"));
  if (roomsOf != b.ip || !roomsAt || millis() - roomsAt > 300000) {
    if (!hueRooms(b, "/clip/v2/resource/room") && aborted()) return GIVEN_UP;
    hueRooms(b, "/clip/v2/resource/zone");
    roomsAt = millis();
    roomsOf = b.ip;
  }
  int s = hue(b, "GET", "/clip/v2/resource/grouped_light", nullptr, 6000);
  if (s == 401 || s == 403) { b.trouble = NOT_PAIRED; *b.key = 0; roomsAt = 0; return OK_; }
  if (s != 200) return went(s);
  JsonDocument f, j(&psram);
  f["data"][0]["id"] = f["data"][0]["on"] = f["data"][0]["dimming"] = true;
  if (!jsonPage(j, &f)) return REFUSED;
  rooms(b, [&](Device& d) {
    const char* id = strrchr(d.path, '/');
    for (JsonVariantConst g : j["data"].as<JsonArrayConst>()) if (id && !strcmp(g["id"] | "", id + 1)) hueState(d, g);
  });
  return OK_;
}
static Went hueAsk(Device& d) {
  int s = hue(d, "GET", d.path);
  if (s == 401 || s == 403) { d.trouble = NOT_PAIRED; return OK_; }
  if (s != 200) return went(s);
  JsonDocument j(&psram);
  if (!jsonPage(j)) return REFUSED;
  hueState(d, j["data"][0]);
  d.trouble = FINE;
  return OK_;
}
static Went hueTell(Device& d, Want& w, const char*& why) {
  JsonDocument j;
  if (w.what & Want::ON) j["on"]["on"] = w.on;
  if (w.what & Want::LEVEL) j["dimming"]["brightness"] = clampInt(w.level, 1, 100);
  if (w.what & Want::COLOUR) { float x, y; toXy(hsv(w.hue, w.sat), x, y); j["color"]["xy"]["x"] = x; j["color"]["xy"]["y"] = y; }
  if (w.what & Want::WHITE) j["color_temperature"]["mirek"] = clampInt(1000000L / max((int)w.kelvin, 1000), 153, 500);
  j["dynamics"]["duration"] = 300;
  String body;
  serializeJson(j, body);
  int s = hue(d, "PUT", d.path, body.c_str());
  why = !s ? "The Hue bridge didn't answer" : s == 429 ? "Too fast for the bridge, try again" : "The Hue bridge said no to that";
  if (s == 401 || s == 403) { d.trouble = NOT_PAIRED; why = "The bridge forgot T-Kit. Pair it again"; }
  return went(s);
}

// ---------------------------------------------------------------- WLED
static void wledState(Device& d, JsonVariantConst s) {
  d.on = s["on"] | false;
  int l = level100(s["bri"], 255);
  if (l >= 0) d.level = d.real = max(l, 1);
  JsonVariantConst seg = s["seg"][0];
  JsonVariantConst c = seg["col"][0];
  if (c[0].is<int>() && !d.kelvin) { int h = d.hue, sa = d.sat; toHsv(constrain(c[0].as<int>(), 0, 255), constrain(c[1] | 0, 0, 255), constrain(c[2] | 0, 0, 255), h, sa); d.hue = h; d.sat = sa; }
  d.effect = clampInt(seg["fx"] | 0, 0, 255);
}
static bool wledWho(Device& d) {
  if (get(d, "/json/si") != 200) return false;
  JsonDocument j(&psram);
  if (!jsonPage(j) || !j["info"]["leds"].is<JsonObject>() || !j["state"]["bri"].is<int>()) return false;
  makeId(d.id, "wled", j["info"]["mac"] | "", d.ip);
  plain(d.name, j["info"]["name"] | "LED strip");
  snprintf(d.model, sizeof d.model, "WLED, %d LEDs", clampInt(j["info"]["leds"]["count"] | 0, 0, 99999));
  d.switches = d.dims = d.colours = d.whites = d.effects = true;
  wledState(d, j["state"]);
  return true;
}
static Went wledAsk(Device& d, bool open) {
  int s = get(d, "/json/state");
  JsonDocument j(&psram);
  if (s != 200) return went(s);
  if (!jsonPage(j)) return REFUSED;
  wledState(d, j);
  if (!open || effectCount(d)) return OK_;
  if (get(d, "/json/eff", 4000) != 200 || !jsonPage(j)) return OK_;
  char *names = (char*)ps_malloc(256 * 24 + 1), *p = names;
  if (!names) return OK_;
  int n = 0;
  for (JsonVariantConst v : j.as<JsonArrayConst>()) {
    if (n++ >= 256) break;
    char t[24];
    plain(t, v | "");
    if (!*t || !strcmp(t, "RSVD")) copy(t, "-");
    p = stpcpy(p, t) + 1;
  }
  *p = 0;
  setEffects(d.id, names);
  return OK_;
}
static Went wledTell(Device& d, Want& w, const char*& why) {
  JsonDocument j(&psram);
  if (w.what & Want::ON) j["on"] = w.on;
  if (w.what & Want::LEVEL) j["bri"] = max(1, clampInt(w.level, 0, 100) * 255 / 100);
  if (w.what & (Want::COLOUR | Want::WHITE)) {
    Rgb c = w.what & Want::COLOUR ? hsv(w.hue, w.sat) : kelvinRgb(w.kelvin);
    j["seg"]["col"][0][0] = c.r; j["seg"]["col"][0][1] = c.g; j["seg"]["col"][0][2] = c.b;
    j["seg"]["fx"] = 0;  // most effects hide the colour
    d.kelvin = w.what & Want::COLOUR ? 0 : w.kelvin;
  }
  if (w.what & Want::EFFECT) j["seg"]["fx"] = w.effect;
  j["v"] = true;
  String body;
  serializeJson(j, body);
  int s = send(d, "POST", "/json/state", body.c_str());
  why = s ? "The strip said no to that" : "The strip didn't answer";
  if (s == 200 && jsonPage(j) && j["bri"].is<int>()) wledState(d, j);
  return went(s);
}

// ---------------------------------------------------------------- WiZ
struct Scene { uint8_t id; const char* name; };
static const Scene SCENES[] = {{0, "No effect"}, {1, "Ocean"}, {4, "Party"}, {5, "Fireplace"}, {6, "Cozy"}, {11, "Warm white"}, {12, "Daylight"}, {14, "Night light"}, {18, "TV time"}, {27, "Christmas"}, {29, "Candlelight"}};
static bool wizAsk(uint32_t ip, const char* method, JsonDocument& j) {
  char t[64];
  int n = snprintf(t, sizeof t, "{\"method\":\"%s\",\"params\":{}}", method);
  return exchange(ip, 38899, t, n, method) && jsonReply(j);
}
static void wizState(Device& d, JsonVariantConst r) {
  d.on = r["state"] | false;
  int l = level100(r["dimming"]);
  if (l >= 0) d.level = d.real = l;
  d.kelvin = clampInt(r["temp"] | 0, 0, 10000);
  if (r["r"].is<int>()) { int h = d.hue, s = d.sat; toHsv(constrain(r["r"] | 0, 0, 255), constrain(r["g"] | 0, 0, 255), constrain(r["b"] | 0, 0, 255), h, s); d.hue = h; d.sat = s; }
  int scene = r["sceneId"] | 0;
  d.effect = 0;
  for (unsigned i = 1; i < sizeof SCENES / sizeof *SCENES; i++) if (SCENES[i].id == scene) d.effect = i;
}
static bool wizWho(Device& d) {
  JsonDocument j(&psram);
  if (!wizAsk(d.ip, "getSystemConfig", j)) return false;
  const char *mac = j["result"]["mac"] | "", *m = j["result"]["moduleName"] | "";
  makeId(d.id, "wiz", mac, d.ip);
  parseMac(mac, d.mac);
  plain(d.model, m);
  bool plug = strstr(m, "SOCKET");
  copy(d.name, plug ? "WiZ plug" : "WiZ light");
  d.switches = true;
  d.dims = !plug;
  d.whites = d.dims && !strstr(m, "SHDW");
  d.colours = d.effects = d.dims && (strstr(m, "RGB") || !*m);
  return true;
}
static Went wizTell(Device& d, Want& w, const char*& why) {
  JsonDocument j(&psram);
  j["method"] = "setPilot";
  JsonObject p = j["params"].to<JsonObject>();
  if (w.what & Want::ON) p["state"] = w.on;
  if (w.what & Want::LEVEL) p["dimming"] = clampInt(w.level, 10, 100);
  if (w.what & Want::COLOUR) { Rgb c = hsv(w.hue, w.sat); p["r"] = c.r; p["g"] = c.g; p["b"] = c.b; }
  if (w.what & Want::WHITE) p["temp"] = clampInt(w.kelvin, 2200, 6500);
  if (w.what & Want::EFFECT && w.effect > 0 && w.effect < (int)(sizeof SCENES / sizeof *SCENES)) p["sceneId"] = SCENES[w.effect].id;
  if (w.what & Want::EFFECT && !w.effect) p["temp"] = 2700;
  char t[200];
  size_t n = serializeJson(j, t, sizeof t);
  why = "The light didn't answer";
  if (!exchange(d.ip, 38899, t, n, "setPilot") || !jsonReply(j)) return went(0);
  int code = j["error"]["code"] | 0;
  if (code == -32602 || code == -32605) { d.trouble = NEEDS_KEY; why = "This WiZ light only obeys its own app now (it wants a key)"; return REFUSED; }
  why = "The light said no to that";
  return code ? REFUSED : OK_;
}

// ---------------------------------------------------------------- Govee
static bool goveeWho(Device& d, const char* about) {  // "H6076/AA:BB:..."
  const char* slash = strchr(about, '/');
  if (!slash) return false;
  char sku[24];
  plain(about, slash - about, sku, sizeof sku);
  makeId(d.id, "govee", slash + 1, d.ip);
  snprintf(d.name, sizeof d.name, "Govee %s", *sku ? sku : "light");
  copy(d.model, d.name);
  d.switches = d.dims = d.colours = d.whites = true;
  return true;
}
static Went goveeAsk(Device& d) {
  JsonDocument j(&psram);
  static const char Q[] = "{\"msg\":{\"cmd\":\"devStatus\",\"data\":{}}}";
  if (!exchange(d.ip, 4003, Q, sizeof Q - 1, "devStatus") || !jsonReply(j)) return went(0);
  JsonVariantConst s = j["msg"]["data"], c = s["color"];
  d.on = (s["onOff"] | 0) == 1;
  int l = level100(s["brightness"]);
  if (l >= 0) d.level = d.real = l;
  d.kelvin = clampInt(s["colorTemInKelvin"] | 0, 0, 10000);
  if (c["r"].is<int>()) { int h = d.hue, sa = d.sat; toHsv(constrain(c["r"] | 0, 0, 255), constrain(c["g"] | 0, 0, 255), constrain(c["b"] | 0, 0, 255), h, sa); if (!d.kelvin) { d.hue = h; d.sat = sa; } }
  return OK_;
}
static Went goveeTell(Device& d, Want& w) {  // it never confirms: its state is asked for a moment later
  char t[160];
  auto go = [&] { sendTo(d.ip, 4003, t, strlen(t), ASK_GOVEE); pump(-1, false, 25); };
  if (w.what & Want::ON) { snprintf(t, sizeof t, "{\"msg\":{\"cmd\":\"turn\",\"data\":{\"value\":%d}}}", w.on); go(); }
  if (w.what & Want::LEVEL) { snprintf(t, sizeof t, "{\"msg\":{\"cmd\":\"brightness\",\"data\":{\"value\":%d}}}", clampInt(w.level, 1, 100)); go(); }
  if (w.what & (Want::COLOUR | Want::WHITE)) {
    bool white = !(w.what & Want::COLOUR);
    Rgb c = white ? Rgb{0, 0, 0} : hsv(w.hue, w.sat);
    snprintf(t, sizeof t, "{\"msg\":{\"cmd\":\"colorwc\",\"data\":{\"color\":{\"r\":%d,\"g\":%d,\"b\":%d},\"colorTemInKelvin\":%d}}}", c.r, c.g, c.b, white ? clampInt(w.kelvin, 2000, 9000) : 0);
    go();
  }
  return OK_;
}

// ---------------------------------------------------------------- LIFX
static uint8_t lifxSeq = 0;
static Went lifxAsk(Device& d, char* label = nullptr, size_t size = 0) {
  uint8_t m[40];
  size_t n = lifx(m, 101, d.mac, 1, ++lifxSeq, nullptr, 0);
  if (!exchange(d.ip, d.port, m, n, "", 107) || reply.n < 36 + 44) return went(0);
  const uint8_t* p = reply.text + 36;
  d.hue = get16(p) * 360L / 65536;
  d.sat = get16(p + 2) * 100L / 65535;
  d.level = d.real = (get16(p + 4) * 100L + 32767) / 65535;
  d.kelvin = d.sat ? 0 : clampInt(get16(p + 6), 1500, 9000);
  d.on = get16(p + 10);
  if (label) plain((const char*)p + 12, 32, label, size);
  return OK_;
}
static Went lifxTell(Device& d, Want& w) {
  uint8_t m[80], b[25] = {};
  if (w.what & Want::ON) {
    put16(b, w.on ? 65535 : 0);
    put32(b + 2, 250);
    size_t n = lifx(m, 117, d.mac, 2, ++lifxSeq, b, 6);
    if (!exchange(d.ip, d.port, m, n, "", 45)) return went(0);
  }
  if (w.what & (Want::LEVEL | Want::COLOUR | Want::WHITE)) {  // "change only these": nothing has to be read first
    memset(b, 0, sizeof b);
    put16(b + 2, w.hue * 65536L / 360);
    put16(b + 4, w.what & Want::COLOUR ? w.sat * 65535L / 100 : 0);
    put16(b + 6, clampInt(w.level, 0, 100) * 65535L / 100);
    put16(b + 8, clampInt(w.kelvin, 1500, 9000));
    put32(b + 10, 200);
    float once = 1;
    memcpy(b + 14, &once, 4);
    b[21] = (w.what & Want::COLOUR) != 0;
    b[22] = (w.what & (Want::COLOUR | Want::WHITE)) != 0;
    b[23] = (w.what & Want::LEVEL) != 0;
    b[24] = (w.what & Want::WHITE) && !(w.what & Want::COLOUR);
    size_t n = lifx(m, 119, d.mac, 2, ++lifxSeq, b, 25);
    if (!exchange(d.ip, d.port, m, n, "", 45)) return went(0);
  }
  return OK_;
}

// ---------------------------------------------------------------- Kasa with the old firmware. sub: 0 = switch or plug, 1 = bulb
static bool kasa(const Device& d, const char* q, JsonDocument& j) {
  uint8_t b[220];
  size_t n = strlen(q);
  if (n + 4 > sizeof b) return false;
  b[0] = b[1] = 0; b[2] = n >> 8; b[3] = n;
  memcpy(b + 4, q, n);
  kasaMix(b + 4, n);
  plainLink.close();
  bool ok = plainLink.open(d.ip, d.port, false, 1500) && plainLink.write(b, n + 4);
  uint32_t until = millis() + 2500;
  size_t got = 0, want = 4;
  while (ok && got < want) {
    int left = (int)(until - millis()), k = left > 0 ? plainLink.read(page + got, want - got, left) : -1;
    if (k <= 0) { ok = false; break; }
    got += k;
    if (got == 4 && want == 4) { want = 4 + ((uint32_t)(uint8_t)page[0] << 24 | (uint8_t)page[1] << 16 | (uint8_t)page[2] << 8 | (uint8_t)page[3]); if (want < 6 || want >= 40000) ok = false; }
  }
  plainLink.close();
  if (!ok) return false;
  kasaClear((uint8_t*)page + 4, got - 4);
  return !deserializeJson(j, (const char*)page + 4, got - 4);
}
static bool kasaState(Device& d, JsonVariantConst s) {
  JsonVariantConst l = s["light_state"];
  if (l.is<JsonObjectConst>()) {
    d.sub = 1;
    d.on = l["on_off"] | 0;
    JsonVariantConst v = d.on ? l : l["dft_on_state"];
    d.level = d.real = level100(v["brightness"]);
    d.hue = clampInt(v["hue"] | 30, 0, 359);
    d.sat = clampInt(v["saturation"] | 0, 0, 100);
    d.kelvin = clampInt(v["color_temp"] | 0, 0, 9000);
    return true;
  }
  if (!s["relay_state"].is<int>()) return false;
  d.on = s["relay_state"].as<int>();
  if (s["brightness"].is<int>()) d.level = d.real = level100(s["brightness"]);
  return true;
}
static const char SYSINFO[] = "{\"system\":{\"get_sysinfo\":{}}}";
static bool kasaWho(Device& d) {
  JsonDocument j(&psram);
  if (!kasa(d, SYSINFO, j)) return false;
  JsonVariantConst s = j["system"]["get_sysinfo"];
  if (!kasaState(d, s)) return false;
  makeId(d.id, "kasa", s["deviceId"] | (s["mac"] | (s["mic_mac"] | "")), d.ip);
  plain(d.name, s["alias"] | "Kasa");
  plain(d.model, s["model"] | "");
  d.switches = true;
  d.dims = d.level >= 0;
  d.colours = (s["is_color"] | 0) == 1;
  d.whites = (s["is_variable_color_temp"] | 0) == 1;
  return true;
}
static Went kasaTell(Device& d, Want& w, const char*& why) {
  char t[190];
  JsonDocument j(&psram);
  why = "It didn't answer";
  if (d.sub) {
    int n = snprintf(t, sizeof t, "{\"smartlife.iot.smartbulb.lightingservice\":{\"transition_light_state\":{\"ignore_default\":1,\"on_off\":%d", w.what & Want::ON ? w.on : 1);
    if (w.what & Want::LEVEL) n += snprintf(t + n, sizeof t - n, ",\"brightness\":%d", clampInt(w.level, 1, 100));
    if (w.what & Want::COLOUR) n += snprintf(t + n, sizeof t - n, ",\"hue\":%d,\"saturation\":%d,\"color_temp\":0", w.hue, w.sat);
    else if (w.what & Want::WHITE) n += snprintf(t + n, sizeof t - n, ",\"color_temp\":%d", clampInt(w.kelvin, 2500, 9000));
    snprintf(t + n, sizeof t - n, "}}}");
    return kasa(d, t, j) ? OK_ : went(0);
  }
  if (w.what & Want::LEVEL) {
    snprintf(t, sizeof t, "{\"smartlife.iot.dimmer\":{\"set_brightness\":{\"brightness\":%d}}}", clampInt(w.level, 1, 100));
    if (!kasa(d, t, j)) return went(0);
  }
  if (w.what & Want::ON) {
    snprintf(t, sizeof t, "{\"system\":{\"set_relay_state\":{\"state\":%d}}}", w.on);
    if (!kasa(d, t, j)) return went(0);
  }
  return OK_;
}

// ---------------------------------------------------------------- Shelly. sub: 1 = first generation relay, 2 = its light, 3 = newer switch, 4 = newer light
static Went shellyAsk(Device& d) {
  int s = get(d, d.sub < 3 ? "/status" : "/rpc/Shelly.GetStatus");
  if (s == 401) { d.trouble = NEEDS_LOGIN; return OK_; }
  if (s != 200) return went(s);
  JsonDocument f, j(&psram);
  f["relays"] = f["lights"] = f["meters"] = f["switch:0"] = f["light:0"] = true;
  if (!jsonPage(j, &f)) return REFUSED;
  JsonVariantConst r = j, l = d.sub == 1 ? r["relays"][0] : d.sub == 2 ? r["lights"][0] : d.sub == 3 ? r["switch:0"] : r["light:0"];
  if (!l.is<JsonObjectConst>()) return REFUSED;
  d.on = l[d.sub < 3 ? "ison" : "output"] | false;
  if (d.dims) d.level = d.real = level100(l["brightness"]);
  JsonVariantConst p = d.sub < 3 ? r["meters"][0]["power"] : l["apower"];
  d.watts = p.is<float>() ? constrain(p.as<float>(), 0.0f, 99999.0f) : -1;
  return OK_;
}
static bool shellyWho(Device& d) {
  if (get(d, "/shelly") != 200) return false;
  JsonDocument j(&psram);
  if (!jsonPage(j) || !j["mac"].is<const char*>()) return false;
  makeId(d.id, "shelly", j["mac"] | "", d.ip);
  parseMac(j["mac"] | "", d.mac);
  bool newer = j["gen"].is<int>();
  if (!newer && !j["type"].is<const char*>()) return false;
  plain(d.model, newer ? j["app"] | "Shelly" : j["type"] | "Shelly");
  plain(d.name, j["name"] | "");
  if (j["auth"] | (j["auth_en"] | false)) d.trouble = NEEDS_LOGIN;
  d.switches = true;
  if (!*d.name) snprintf(d.name, sizeof d.name, "Shelly %.20s", d.model);
  if (d.trouble) { d.sub = newer ? 3 : 1; return true; }
  if (!newer && get(d, "/settings") == 200) {
    JsonDocument f;
    f["name"] = true;
    if (jsonPage(j, &f) && *(j["name"] | "")) plain(d.name, j["name"] | "");
  }
  for (int sub : {newer ? 4 : 2, newer ? 3 : 1}) {
    d.sub = sub;
    d.dims = sub == 2 || sub == 4;
    if (shellyAsk(d) == OK_) return true;
  }
  return false;  // a sensor or a shutter: nothing to switch
}
static Went shellyTell(Device& d, Want& w, const char*& why) {
  char p[90];
  bool on = w.what & Want::ON ? w.on : true;
  int l = clampInt(w.level, 1, 100);
  bool dim = d.dims && w.what & Want::LEVEL;
  int n = d.sub == 1 ? snprintf(p, sizeof p, "/relay/0?turn=%s", on ? "on" : "off") : d.sub == 2 ? snprintf(p, sizeof p, "/light/0?turn=%s", on ? "on" : "off")
        : snprintf(p, sizeof p, "/rpc/%s.Set?id=0&on=%s", d.sub == 3 ? "Switch" : "Light", on ? "true" : "false");
  if (dim) snprintf(p + n, sizeof p - n, "&brightness=%d", l);
  int s = get(d, p);
  why = s == 401 ? "It is locked with a password in the Shelly app" : s ? "The switch said no to that" : "The switch didn't answer";
  return went(s);
}

// ---------------------------------------------------------------- Tasmota
static Went tasmotaAsk(Device& d) {
  int s = get(d, "/cm?cmnd=State");
  JsonDocument j(&psram);
  if (s != 200) return went(s);
  if (!jsonPage(j)) return REFUSED;
  const char* p = j["POWER"] | (j["POWER1"] | "");
  d.on = !strcmp(p, "ON");
  d.dims = j["Dimmer"].is<int>();
  if (d.dims) d.level = d.real = level100(j["Dimmer"]);
  return *p ? OK_ : REFUSED;
}
static bool tasmotaWho(Device& d) {
  if (get(d, "/cm?cmnd=Status") != 200) return false;
  JsonDocument j(&psram);
  if (!jsonPage(j) || !j["Status"].is<JsonObject>()) return false;
  plain(d.name, j["Status"]["DeviceName"] | (j["Status"]["FriendlyName"][0] | "Tasmota"));
  copy(d.model, "Tasmota");
  char mac[20] = "";
  if (get(d, "/cm?cmnd=Status%205") == 200 && jsonPage(j)) plain(mac, j["StatusNET"]["Mac"] | "");
  makeId(d.id, "tasmota", mac, d.ip);
  d.switches = true;
  return tasmotaAsk(d) == OK_;
}
static Went tasmotaTell(Device& d, Want& w, const char*& why) {
  char p[50];
  if (w.what & Want::LEVEL) snprintf(p, sizeof p, "/cm?cmnd=Dimmer%%20%d", clampInt(w.level, 1, 100));
  else snprintf(p, sizeof p, "/cm?cmnd=Power%%20%s", w.on ? "ON" : "OFF");
  int s = get(d, p);
  why = s ? "The switch said no to that" : "The switch didn't answer";
  return went(s);
}

// ---------------------------------------------------------------- all kinds
bool identify(Kind k, uint32_t ip, uint16_t port, const char* path, bool secure, Device& d) {  // false with d.online = it answered, but it is nothing for us
  d = Device();
  d.kind = k;
  d.ip = ip;
  d.port = port;
  bool ok = false;
  switch (k) {
    case ROKU: ok = rokuWho(d); break;
    case SPEAKER: case SONOS: ok = speakerWho(d, path); break;
    case CAST: {  // the search already told us its name: "name\nmodel\nid"
      const char *a = strchr(path, '\n'), *b = a ? strchr(a + 1, '\n') : nullptr;
      if (!b) return false;
      plain(path, a - path, d.name, sizeof d.name);
      plain(a + 1, b - a - 1, d.model, sizeof d.model);
      makeId(d.id, "cast", b + 1, ip);
      if (!*d.name) copy(d.name, "Google speaker");
      d.sounds = ok = true;
      break;
    }
    case BRIDGE: ok = bridgeWho(d, secure); break;
    case WLED: ok = wledWho(d); break;
    case WIZ: ok = wizWho(d); break;
    case GOVEE: ok = goveeWho(d, path); break;
    case LIFX: {
      ok = parseMac(path, d.mac) && lifxAsk(d, d.name, sizeof d.name) == OK_;
      makeId(d.id, "lifx", path, ip);
      if (!*d.name) copy(d.name, "LIFX light");
      copy(d.model, "LIFX");
      d.switches = d.dims = d.colours = d.whites = true;
      break;
    }
    case KASA: ok = kasaWho(d); break;
    case SHELLY: ok = shellyWho(d); break;
    case TASMOTA: ok = tasmotaWho(d); break;
    case TUYA: ok = tuyaWho(ip, path, d); break;
    default: break;
  }
  return ok;
}
Went ask(Device& d, bool open) {
  switch (d.kind) {
    case ROKU: return rokuAsk(d, open);
    case SPEAKER: case SONOS: return speakerAsk(d, open);
    case CAST: return castAsk(d);
    case BRIDGE: return bridgeAsk(d);
    case HUE: return hueAsk(d);
    case WLED: return wledAsk(d, open);
    case WIZ: { JsonDocument j(&psram); if (!wizAsk(d.ip, "getPilot", j)) return went(0); wizState(d, j["result"]); return OK_; }
    case GOVEE: return goveeAsk(d);
    case LIFX: return lifxAsk(d);
    case KASA: { JsonDocument j(&psram); return kasa(d, SYSINFO, j) && kasaState(d, j["system"]["get_sysinfo"]) ? OK_ : went(0); }
    case SHELLY: return shellyAsk(d);
    case TASMOTA: return tasmotaAsk(d);
    case TUYA: return tuyaAsk(d, open);
    default: return REFUSED;
  }
}
Went tell(Device& d, Want& w, const char*& why) {
  why = "It didn't answer";
  switch (d.kind) {
    case ROKU: return rokuTell(d, w, why);
    case SPEAKER: case SONOS: return speakerTell(d, w, why);
    case CAST: return castTell(d, w, why);
    case HUE: return hueTell(d, w, why);
    case WLED: return wledTell(d, w, why);
    case WIZ: return wizTell(d, w, why);
    case GOVEE: return goveeTell(d, w);
    case LIFX: return lifxTell(d, w);
    case KASA: return kasaTell(d, w, why);
    case SHELLY: return shellyTell(d, w, why);
    case TASMOTA: return tasmotaTell(d, w, why);
    case TUYA: return tuyaTell(d, w, why);
    default: why = "It can't do that"; return REFUSED;
  }
}

int effectCount(const Device& d) {
  if (d.kind == WIZ) return sizeof SCENES / sizeof *SCENES;
  if (d.kind == TUYA) return tuyaEffects(d);
  int n = 0;
  if (d.kind == WLED) while (*effectName(d, n)) n++;
  return n;
}
const char* wizScene(int i) { return i >= 0 && i < (int)(sizeof SCENES / sizeof *SCENES) ? SCENES[i].name : ""; }
}  // namespace smart
