// The command line. One text protocol for the PC (USB), the phone page (Wi-Fi or Bluetooth) and scripts.
#include <LittleFS.h>
#include <esp_ota_ops.h>
#include <esp_sleep.h>
#include <hal/usb_serial_jtag_ll.h>
#include <mbedtls/base64.h>
#include <sys/time.h>
#include "core_internal.h"
#include "extender.h"
#include "guest.h"

namespace cmd {
static std::vector<Client*> clients;
static Client* asker = nullptr;
static Client* wired = nullptr;  // the computer on the USB cable
using cabled::isNumber;

void add(Client* c) { clients.push_back(c); }
void remove(Client* c) {
  clients.erase(std::remove(clients.begin(), clients.end(), c), clients.end());
  free(c->seen);
  c->seen = nullptr;
  if (asker == c) asker = nullptr;  // it left before the answer
}
static void onlyUtf8(String& text) {  // a browser hangs up on a text with a broken letter, and the name of a network can have any bytes. JSON has no bytes below 32
  uint8_t* s = (uint8_t*)text.begin();
  for (size_t i = 0, all = text.length(); i < all;) {
    const uint8_t a = s[i], b = i + 1 < all ? s[i + 1] : 0;
    size_t n = a < 0x20 ? 0 : a < 0x80 ? 1 : a >= 0xC2 && a < 0xE0 ? 2 : (a & 0xF0) == 0xE0 ? 3 : a >= 0xF0 && a < 0xF5 ? 4 : 0;
    if ((a == 0xE0 && b < 0xA0) || (a == 0xED && b > 0x9F) || (a == 0xF0 && b < 0x90) || (a == 0xF4 && b > 0x8F) || i + n > all) n = 0;
    for (size_t k = 1; k < n; k++) if ((s[i + k] & 0xC0) != 0x80) n = 0;
    if (n) i += n;
    else s[i++] = '?';
  }
}
static String pack(char mark, const JsonDocument& doc) {
  String body, s;
  serializeJson(doc, body);
  onlyUtf8(body);
  s.reserve(body.length() + 1);
  s += mark;
  s += body;
  return s;
}
void reply(const JsonDocument& doc) { if (asker) asker->line(pack('>', doc)); }
void ok() { if (asker) asker->line(">{\"ok\":true}"); }
void error(const String& why) {
  JsonDocument d;
  d["error"] = why;
  reply(d);
}
void data(const String& head, const uint8_t* p, size_t n) { if (asker) asker->data(head, p, n); }
bool byScript() { return asker && asker->script; }
bool listening() {
  for (Client* c : clients) if (c->here()) return true;
  return false;
}
void event(const JsonDocument& doc) {
  if (!listening()) return;
  String s = pack('!', doc);
  for (Client* c : clients) if (c->here()) c->line(s);
}

// ---------------------------------------------------------------- the screen as data
// Triples of bytes: count, RGB565 high, low. With count 0 the other two are a number of pixels that did not change.
// "frame" holds a whole picture, "patch" builds on the one before, "same" means nothing changed.
static void sendShot(bool changesOnly) {
  static uint8_t* out = nullptr;
  constexpr int N = SCREEN_W * SCREEN_H;
  if (!asker) return;
  if (!out) out = (uint8_t*)ps_malloc(N * 3);
  const uint16_t* px = (const uint16_t*)canvas.getPointer();
  if (!px || !out) return error("no memory for a picture");
  if (!asker->seen) { changesOnly = false; asker->seen = (uint16_t*)ps_malloc(N * 2); }
  const uint16_t* old = changesOnly ? asker->seen : nullptr;
  size_t n = 0;
  bool any = false;
  for (int i = 0; i < N;) {
    int same = 0, run = 1;
    if (old) while (same < 65535 && i + same < N && px[i + same] == old[i + same]) same++;
    while (run < 255 && i + run < N && px[i + run] == px[i]) run++;
    if (same >= run) {
      out[n++] = 0;
      out[n++] = same >> 8;
      out[n++] = same;
      i += same;
      continue;
    }
    any = true;
    out[n++] = run;
    out[n++] = px[i];  // sprites store the bytes swapped
    out[n++] = px[i] >> 8;
    i += run;
  }
  if (old && !any) return data("same", nullptr, 0);
  if (asker->seen) memcpy(asker->seen, px, N * 2);
  data(old ? "patch 320 170" : "frame 320 170", out, n);
}

static const char* shelfName(uint8_t s) {
  static const char* const names[] = {"signals", "connect", "tools", "play", "mine"};
  return s < SHELVES ? names[s] : "";
}
static void addApp(JsonArray l, App* a) {
  char hex[8];
  snprintf(hex, sizeof hex, "#%02x%02x%02x", (a->color >> 11) * 255 / 31, ((a->color >> 5) & 63) * 255 / 63, (a->color & 31) * 255 / 31);
  JsonObject o = l.add<JsonObject>();
  o["id"] = a->id;
  o["title"] = a->title;
  o["blurb"] = a->blurb;
  o["shelf"] = shelfName(a->shelf);
  o["icon"] = (int)a->icon;
  o["color"] = String(hex);
  if (*a->help()) o["commands"] = a->help();
}

static void sendInfo() {
  JsonDocument d;
  d["name"] = FW_NAME;
  d["version"] = FW_VERSION;
  d["made"] = cabled::made();
  d["uptime"] = millis() / 1000;
  d["app"] = currentApp() ? currentApp()->id : "home";
  d["title"] = currentApp() ? currentApp()->title : "Home";
  d["fps"] = roundf(currentFps() * 10) / 10;
  d["idle"] = idleMs() / 1000;  // seconds since somebody touched it
  d["heap"] = ESP.getFreeHeap();
  d["heapMin"] = ESP.getMinFreeHeap();
  d["heapBlock"] = ESP.getMaxAllocHeap();
  d["psram"] = ESP.getFreePsram();
  d["stack"] = uxTaskGetStackHighWaterMark(nullptr);
  d["fsUsed"] = LittleFS.usedBytes();
  d["fsTotal"] = LittleFS.totalBytes();
  d["time"] = (long)time(nullptr);
  d["reset"] = (int)esp_reset_reason();
  d["wake"] = (int)esp_sleep_get_wakeup_cause();  // 3 = side button, 4 = timer
  d["slot"] = esp_ota_get_running_partition()->label;
  d["wifi"] = settings.ssid;
  d["link"] = (int)remote::mode();
  d["url"] = remote::host();
  d["phones"] = remote::clients();
  if (guest::on()) {
    JsonObject g = d["guests"].to<JsonObject>();
    g["on"] = true;
    g["phones"] = guest::phones();
    g["internet"] = guest::internet();
  }
  if (extender::on()) {
    JsonObject e = d["extender"].to<JsonObject>();
    e["on"] = true;
    e["devices"] = extender::count();
    e["internet"] = extender::net() == extender::GOOD;
  }
  JsonObject b = d["battery"].to<JsonObject>();
  b["ok"] = power.ok;
  b["percent"] = power.percent;
  b["mv"] = power.mv;
  b["ma"] = power.ma;
  b["leftMah"] = power.leftMah;
  b["fullMah"] = power.fullMah;
  b["designMah"] = power.designMah;
  b["tempC"] = roundf(power.tempC * 10) / 10;
  b["usb"] = power.usb;
  b["charging"] = power.charging;
  b["limitMa"] = chargeLimitMa();
  JsonObject s = d["settings"].to<JsonObject>();
  s["bright"] = settings.brightness;
  s["leds"] = settings.ledLevel;
  s["volume"] = settings.volume;
  s["sleep"] = settings.sleepMin;
  s["flip"] = settings.flip;
  s["clicks"] = settings.clicks;
  s["dim"] = settings.dim;
  reply(d);
}

static const char* const HELP[] = {
    "info", "apps", "open <app>", "home", "key turn <n>", "key click", "key hold", "key back", "type <text>",
    "shot (whole screen)", "shotd (changes only)", "say <text> (message on the screen)", "light <#rrggbb|off>", "beep <hz> <ms>",
    "time <unix seconds> [posix tz]", "set <bright|leds|volume|sleep|flip|clicks|dim|tz> <value>",
    "wifi scan", "wifi list", "wifi <ssid><TAB><password>[<TAB><user name>]", "wifi forget", "link status", "link <off|home|hotspot|bluetooth>", "link new (new access code)",
    "files", "file read <path> [offset]", "file write <path> <offset> <base64>", "file remove <path>",
    "file restore <name> ... (over USB: takes over NAME.new and restarts)", "update begin <size> <md5>", "update <offset> <base64>", "update <end|stop> (a new version, only over USB)",
    "ask <text> (Claude, through the T-Kit helper on a computer)",
    "script list", "script save <id> <path of an uploaded file>", "script remove <id>",
    "i2c", "restart", "sleep [seconds]", "<app> <command> ...  (see apps)"};

// ---------------------------------------------------------------- files
static const char* const ONLY_USB = "that only works over the USB cable";
constexpr size_t PIECE = 2400;  // fits one line as base64, for every kind of link
static bool goodPath(const String& p) { return p.startsWith("/") && p.length() > 1 && p.length() < 60 && p.indexOf("..") < 0 && p.indexOf("//") < 0 && p.indexOf("/./") < 0 && !p.endsWith("/") && !p.endsWith("/."); }  // one file, one name

static bool hasKeys(String p) {  // also the .tmp that is left when the power goes while it is saved
  if (p.endsWith(".tmp")) p.remove(p.length() - 4);
  return p == "/tuya.json" || p == "/smart.json";
}

static void listFiles(JsonObject o, const String& dir) {
  File root = LittleFS.open(dir);
  for (File f = root.openNextFile(); f; f = root.openNextFile()) {
    String path = f.path();
    if (f.isDirectory()) listFiles(o, path);
    else o[path] = f.size();
  }
}
static void fileCommand(const String& args) {
  if (args == "restore" || args.startsWith("restore ")) return asker == wired ? cabled::restore(args.substring(8)) : error(ONLY_USB);
  int a = args.indexOf(' '), b = args.indexOf(' ', a + 1);
  String what = args.substring(0, a), path = args.substring(a + 1, b < 0 ? args.length() : b).c_str(), rest = b < 0 ? String() : args.substring(b + 1);
  // c_str(): for the files a zero byte ends the name, so it has to end it here too
  if (a < 0 || !goodPath(path)) return error("file read|write|remove </path> ...");
  if (what == "remove") return LittleFS.remove(path) ? ok() : error("no file " + path);
  if (what == "read") {
    if (hasKeys(path)) return error("that file has keys in it, so it stays here");
    File f = LittleFS.exists(path) ? LittleFS.open(path, "r") : File();
    if (!f || f.isDirectory()) return error("no file " + path);
    size_t from = max(0L, rest.toInt()), size = f.size();
    static uint8_t buf[PIECE];
    f.seek(from);
    size_t n = from < size ? f.read(buf, PIECE) : 0;
    return data("file " + String(from) + " " + String(size), buf, n);
  }
  if (what == "write") {
    int c = rest.indexOf(' ');
    size_t at = rest.toInt(), n = 0;
    static uint8_t buf[3072];
    if (!isNumber(c < 0 ? rest : rest.substring(0, c))) return error("file write </path> <offset> <base64>");  // without this it would start the file again
    if (!cabled::from64(c < 0 ? String() : rest.substring(c + 1), buf, sizeof buf, n)) return error("that is not base64");
    if (byScript() && path.startsWith("/room.json")) return error("apps cannot change the settings of Room that way");  // the next start would take them, .new and .back too, and turn the microphone on
    if (LittleFS.totalBytes() - LittleFS.usedBytes() < n + 65536) return error("the storage is full");
    if (at) {  // look first: opening it to write would make an empty file
      File old = LittleFS.exists(path) ? LittleFS.open(path, "r") : File();
      const size_t have = old ? old.size() : 0;
      if (have != at) return error("next piece starts at " + String((unsigned)have));
    }
    File f = LittleFS.open(path, at ? "a" : "w", true);
    if (!f || f.isDirectory()) return error("cannot write " + path);
    if (f.write(buf, n) != n) return error("write failed");
    f.close();
    JsonDocument d;
    d["size"] = at + n;
    return reply(d);
  }
  error("file read|write|remove </path> ...");
}

static long offsetOf(const String& tz, time_t at) {  // seconds from world time
  setenv("TZ", tz.c_str(), 1);
  tzset();
  struct tm l, u;
  localtime_r(&at, &l);
  gmtime_r(&at, &u);
  setenv("TZ", settings.tz.c_str(), 1);
  tzset();
  const int days = l.tm_year != u.tm_year ? l.tm_year - u.tm_year : l.tm_yday - u.tm_yday;
  return days * 86400L + (l.tm_hour - u.tm_hour) * 3600L + (l.tm_min - u.tm_min) * 60L;
}

static bool goodZone(const String& tz) { return tz.length() && tz.length() < 64; }  // a long one would fill the memory for settings

static bool parseColor(const String& s, uint32_t& rgb) {
  if (s.length() != 7 || s[0] != '#') return false;
  char* end;
  rgb = strtoul(s.c_str() + 1, &end, 16);
  return !*end;
}

// ---------------------------------------------------------------- one line in, one answer out
static void handle(String line) {
  while (line.startsWith(" ")) line.remove(0, 1);  // spaces and tabs at the end can belong to a password
  int sp = line.indexOf(' ');
  String verb = sp < 0 ? line : line.substring(0, sp), args = sp < 0 ? "" : line.substring(sp + 1);
  if (verb == "ping") return ok();
  if (verb == "toolong") return error("that line is too long, 4000 characters at most");
  if (verb == "help") {
    JsonDocument d;
    for (const char* h : HELP) d["commands"].add(h);
    return reply(d);
  }
  if (verb == "info") return sendInfo();
  if (verb == "shot") return sendShot(false);
  if (verb == "shotd") return sendShot(true);
  if (verb == "home") { goHome(); noteActivity(); return ok(); }
  if (verb == "restart") { ok(); closeApps(); delay(200); ESP.restart(); }
  if (verb == "sleep") { ok(); delay(200); sleepNow(max(0L, args.toInt())); }
  if (verb == "apps") {
    JsonDocument d;
    JsonArray l = d["apps"].to<JsonArray>();
    for (App* a : apps) addApp(l, a);
    for (App* a : scripts::all()) addApp(l, a);
    return reply(d);
  }
  if (verb == "open") {
    if (!findApp(args)) return error("no app called " + args);
    openApp(args.c_str());
    noteActivity();
    return ok();
  }
  if (verb == "key") {
    Input in;
    if (args.startsWith("turn ")) in.turn = constrain(args.substring(5).toInt(), -50, 50);
    else if (args == "click") in.click = true;
    else if (args == "hold") in.hold = true;
    else if (args == "back") in.back = true;
    else return error("key turn <n>, click, hold or back");
    injectInput(in);
    return ok();
  }
  if (verb == "say") { ui::toast(args, col::text, 5000); sfx::ok(); noteActivity(); return ok(); }
  if (verb == "beep") {
    int s2 = args.indexOf(' ');
    sfx::tone(constrain(args.toFloat(), 0.0f, 8000.0f), s2 < 0 ? 200 : constrain(args.substring(s2 + 1).toInt(), 5L, 3000L));
    return ok();
  }
  if (verb == "light") {
    uint32_t c = 0;
    if (args != "off" && !parseColor(args, c)) return error("light #rrggbb, or light off");
    leds::fill(c >> 16, c >> 8, c);
    leds::show();
    return ok();
  }
  if (verb == "time") {
    int s2 = args.indexOf(' ');
    long t = args.toInt();
    if (t < 1760000000) return error("bad time");
    timeval tv{t, 0};
    settimeofday(&tv, nullptr);
    if (s2 > 0) {
      const String tz = args.substring(s2 + 1);
      if (!goodZone(tz)) return ok();
      // "<+11>-11" is what a phone sends when it does not know the rule of a place. If the clock shows the same with the zone that
      // was chosen, that one is better: it knows about summer time
      if (tz != settings.tz && !(tz.startsWith("<") && offsetOf(tz, t) == offsetOf(settings.tz, t))) { settings.tz = tz; saveSettings(); }
    }
    return ok();
  }
  if (verb == "ask") { findApp("claude")->command(verb, args); return; }
  if (verb == "type") return ui::TextEntry::type(args) ? ok() : error("nothing is asking for text");
  if (verb == "wifi") {
    int t = args.indexOf('\t');
    if (args == "forget") { net::forget(); return ok(); }
    if (args == "scan") return net::scan() ? ok() : error("Wi-Fi is busy, try again in a moment");
    if (args == "list") return net::listReply();
    if (t > 0) {
      const int u = args.indexOf('\t', t + 1);  // for a network that asks for a user name too
      net::loginAs(u < 0 ? String() : args.substring(u + 1));
      ok();
      return remote::tryHome(args.substring(0, t), u < 0 ? args.substring(t + 1) : args.substring(t + 1, u));
    }
    return error("wifi scan, list, forget, or <ssid><TAB><password>[<TAB><user name>]");
  }
  if (verb == "link") {
    if (args == "status") {
      static const char* const NAMES[] = {"off", "home", "hotspot", "bluetooth"};
      JsonDocument d;
      d["mode"] = NAMES[remote::mode()];
      d["address"] = remote::host();
      d["url"] = remote::url();
      d["code"] = remote::code();  // whoever can ask is past the code already, or has the cable
      d["hotspot"] = remote::hotName();
      d["password"] = remote::hotPass();
      d["connected"] = remote::clients();
      d["guests"] = remote::guests();
      return reply(d);
    }
    if (args == "new") { ok(); remote::newCode(); return; }
    if (args == "off") { ok(); remote::setMode(remote::OFF); return; }
    if (args == "home") { ok(); remote::setMode(remote::HOME); return; }
    if (args == "hotspot") { if (net::guestsOn()) return error(remote::NO_HOTSPOT); ok(); remote::setMode(remote::HOTSPOT); return; }
    if (args == "bluetooth") { ok(); remote::setMode(remote::BLUETOOTH); return; }
    return error("link status, off, home, hotspot, bluetooth or new");
  }
  if (verb == "set") {
    int s2 = args.indexOf(' ');
    String k = args.substring(0, s2), v = args.substring(s2 + 1);
    if (s2 < 0) return error("set <name> <value>");
    const bool word = k == "flip" || k == "clicks" || k == "dim";
    if (word && (v == "on" || v == "off")) v = v == "on" ? "1" : "0";
    if (k == "tz") {
      if (v.length() && !goodZone(v)) return error("that is not a time zone");
    } else {
      if (!isNumber(v)) return error("set " + k + " takes a number" + (word ? ", on or off" : ""));
    }
    if (k == "bright") settings.brightness = constrain(v.toInt(), 1, 16);
    else if (k == "leds") settings.ledLevel = constrain(v.toInt(), 0, 255);
    else if (k == "volume") settings.volume = constrain(v.toInt(), 0, 10);
    else if (k == "sleep") settings.sleepMin = constrain(v.toInt(), 0, 60);
    else if (k == "flip") settings.flip = v.toInt();
    else if (k == "clicks") settings.clicks = v.toInt();
    else if (k == "dim") settings.dim = v.toInt();
    else if (k == "tz") settings.tz = v;
    else return error("no setting called " + k);
    saveSettings();
    return ok();
  }
  if (verb == "i2c") {
    JsonDocument d;
    JsonArray l = d["found"].to<JsonArray>();
    for (int a = 8; a < 120; a++) {
      Wire.beginTransmission(a);
      if (Wire.endTransmission() == 0) l.add(String("0x") + String(a, HEX));
    }
    return reply(d);
  }
  if (verb == "files") {
    JsonDocument d;
    listFiles(d["files"].to<JsonObject>(), "/");
    return reply(d);
  }
  if (verb == "file") return fileCommand(args);
  if (verb == "update") return asker == wired ? cabled::update(args) : error(ONLY_USB);  // not from the phone, a script or Bluetooth
  if (verb == "script") {
    int s2 = args.indexOf(' ');
    String what = args.substring(0, s2), rest = s2 < 0 ? String() : args.substring(s2 + 1);
    if (what == "list") {
      JsonDocument d;
      JsonArray l = d["scripts"].to<JsonArray>();
      for (App* a : scripts::all()) addApp(l, a);
      return reply(d);
    }
    if (what == "remove") return scripts::remove(rest) ? ok() : error("no script called " + rest);
    int s3 = rest.indexOf(' ');
    if (what == "save" && s3 > 0) {
      String path = rest.substring(s3 + 1), why;
      File f = goodPath(path) && LittleFS.exists(path) ? LittleFS.open(path, "r") : File();
      if (!f || f.isDirectory()) return error("no file " + path);
      String source = f.readString();
      f.close();
      const String name = rest.substring(0, s3);
      const bool good = scripts::save(name, source, why);
      if (!path.startsWith("/apps/") && (good || path == "/new.lua")) LittleFS.remove(path);  // that one was only uploaded for this
      return good ? ok() : error(why);
    }
    return error("script list, save <id> <path>, remove <id>");
  }
  if (App* a = findApp(verb)) {
    int s2 = args.indexOf(' ');
    if (!a->command(s2 < 0 ? args : args.substring(0, s2), s2 < 0 ? "" : args.substring(s2 + 1)))
      error("unknown " + verb + " command" + (*a->help() ? String(". It knows: ") + a->help() : String()));
    return;
  }
  error("unknown command, try help");
}

void run(Client& from, const String& line) {
  if (!line.length()) return;
  Client* before = asker;  // a script can ask while someone else's command is running
  asker = &from;
  from.heard = true;
  from.heardAt = millis();
  handle(line);
  asker = before;
}
}  // namespace cmd

// ---------------------------------------------------------------- USB
namespace {
// Straight into the USB hardware, 64 bytes at a time. Arduino's Serial drops packets when a busy chip makes it think
// for a moment that the cable was pulled.
bool usbPut(const void* data, size_t n) {
  const uint8_t* p = (const uint8_t*)data;
  usb_serial_jtag_ll_disable_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY);
  for (uint32_t moved = millis(); n;) {
    uint32_t w = usb_serial_jtag_ll_txfifo_writable() ? usb_serial_jtag_ll_write_txfifo(p, min<size_t>(n, 64)) : 0;
    if (w) {
      usb_serial_jtag_ll_txfifo_flush();
      p += w;
      n -= w;
      moved = millis();
    } else {
      uint32_t still = millis() - moved;
      if (still > 300) return false;  // nobody is reading
      if (still > 2) delay(1);
      else delayMicroseconds(10);
    }
  }
  return true;
}
struct UsbClient : cmd::Client {
  bool cut = false;  // nobody was reading, so a line has no end yet. Without it the next answer would stick to that piece
  bool begin() { return !cut || usbPut("\n", 1); }
  void line(const String& s) override { cut = !(begin() && usbPut(s.c_str(), s.length()) && usbPut("\n", 1)); }
  void data(const String& head, const uint8_t* p, size_t n) override {
    String h = "#" + head + " ";
    bool ok = begin() && usbPut(h.c_str(), h.length());
    static uint8_t out[1025];
    for (size_t i = 0; ok && i < n; i += 768) {
      size_t w = 0;
      mbedtls_base64_encode(out, sizeof out, &w, p + i, min<size_t>(768, n - i));
      ok = usbPut(out, w);
    }
    cut = !(ok && usbPut("\n", 1));
  }
} usbClient;
}  // namespace

void usbPoll() {
  static bool added = false;
  if (!added) { added = true; cmd::add(&usbClient); cmd::wired = &usbClient; }
  cabled::poll();
  // A message that fills the last 64-byte USB packet is only delivered once an empty packet follows it.
  static uint32_t flushedAt = 0;
  if (usbClient.here() && millis() - flushedAt >= 20) {
    flushedAt = millis();
    if (usb_serial_jtag_ll_txfifo_writable()) usb_serial_jtag_ll_txfifo_flush();
  }
  static String buf;
  static bool tooLong = false;
  for (int k = 0; k < 2048 && Serial.available(); k++) {
    char c = Serial.read();
    if (c == '\n') {
      String l = tooLong ? String("toolong") : buf;  // half a command could do something else than the whole one
      buf = "";
      tooLong = false;
      cmd::run(usbClient, l);
      return;
    }
    if (c == '\r') continue;
    if (buf.length() < 4000) buf += c; else tooLong = true;
  }
}
