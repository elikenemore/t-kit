// Lua apps: one file each in /apps, run in a small sandbox. docs/SCRIPTING.md lists what a script can use.
// Rule for every function called from Lua: check the arguments first, and only then make C++ objects.
// A Lua error jumps straight out, past their clean-up.
#include <LittleFS.h>
#include <sys/time.h>
#include "core_internal.h"
extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

namespace {
constexpr size_t MEMORY = 1024 * 1024;
constexpr const char* DIR = "/apps";

// ---------------------------------------------------------------- JSON <-> Lua
void toLua(lua_State* L, JsonVariantConst v, int depth = 0) {
  if (depth > 20 || !lua_checkstack(L, 4)) { lua_pushnil(L); return; }
  if (v.is<JsonObjectConst>()) {
    lua_newtable(L);
    for (JsonPairConst p : v.as<JsonObjectConst>()) {
      lua_pushstring(L, p.key().c_str());
      toLua(L, p.value(), depth + 1);
      lua_rawset(L, -3);
    }
  } else if (v.is<JsonArrayConst>()) {
    lua_newtable(L);
    int i = 1;
    for (JsonVariantConst e : v.as<JsonArrayConst>()) { toLua(L, e, depth + 1); lua_rawseti(L, -2, i++); }
  } else if (v.is<bool>()) lua_pushboolean(L, v.as<bool>());
  else if (v.is<lua_Integer>()) lua_pushinteger(L, v.as<lua_Integer>());
  else if (v.is<double>()) lua_pushnumber(L, v.as<double>());
  else if (v.is<const char*>()) lua_pushstring(L, v.as<const char*>());
  else lua_pushnil(L);
}
// Never raises an error. false = something that JSON cannot hold.
bool fromLua(lua_State* L, int i, JsonVariant out, int depth = 0) {
  i = lua_absindex(L, i);
  switch (lua_type(L, i)) {
    case LUA_TNIL: return true;
    case LUA_TBOOLEAN: return out.set((bool)lua_toboolean(L, i));
    case LUA_TNUMBER: return lua_isinteger(L, i) ? out.set(lua_tointeger(L, i)) : out.set(lua_tonumber(L, i));
    case LUA_TSTRING: return out.set(String(lua_tostring(L, i)));
    case LUA_TTABLE: break;
    default: return false;
  }
  if (depth > 7 || !lua_checkstack(L, 4)) return false;  // reading it back stops at ten levels, and the file and the answers add some
  int n = lua_rawlen(L, i);
  lua_pushnil(L);
  bool empty = !lua_next(L, i);
  if (!empty) lua_pop(L, 2);
  if (n || empty) {
    JsonArray a = out.to<JsonArray>();
    for (int k = 1; k <= n; k++) {
      lua_rawgeti(L, i, k);
      bool good = fromLua(L, -1, a.add<JsonVariant>(), depth + 1);
      lua_pop(L, 1);
      if (!good) return false;
    }
    return true;
  }
  JsonObject o = out.to<JsonObject>();
  for (lua_pushnil(L); lua_next(L, i); lua_pop(L, 1)) {
    char key[64];
    if (lua_type(L, -2) == LUA_TSTRING) strlcpy(key, lua_tostring(L, -2), sizeof key);
    else if (lua_isinteger(L, -2)) snprintf(key, sizeof key, "%d", (int)lua_tointeger(L, -2));
    else { lua_pop(L, 2); return false; }
    if (!fromLua(L, -1, o[String(key)].to<JsonVariant>(), depth + 1)) { lua_pop(L, 2); return false; }
  }
  return true;
}

// ---------------------------------------------------------------- one script
struct Ear : cmd::Client {  // collects events for a script that has an event() function
  std::vector<String> got;
  String skip;  // its own log lines
  void line(const String& s) override { if (s[0] == '!' && got.size() < 12 && s.indexOf(skip) < 0) got.push_back(s.substring(1)); }
  void data(const String&, const uint8_t*, size_t) override {}
};

struct ScriptApp : App {
  explicit ScriptApp(const String& i) : App("", "", "", Icon::Star, rgb(217, 119, 87)), sid(i) { id = sid.c_str(); shelf = MINE; }
  String sid, name, about, commands;
  bool gone = false;

  lua_State* L = nullptr;
  size_t used = 0;
  uint32_t deadline = 0;
  int calling = 0;
  TFT_eSprite* g = nullptr;  // only set while draw() runs
  String error;
  bool ledsChanged = false, usedNet = false, leaving = false, again = false;
  JsonDocument saved;
  bool unsaved = false;
  uint32_t unsavedAt = 0, logAt = 0;
  int logs = 0;
  struct Wait { net::Request r; int ref; uint32_t at; };
  std::vector<Wait> waits;
  Ear ear;
  bool hears = false;
  uint32_t life = 0;  // changes when the script starts again, so late answers are dropped

  String path() const { return String(DIR) + "/" + sid + ".lua"; }
  String savePath() const { return String(DIR) + "/" + sid + ".json"; }

  // Reads the "-- title: ..." lines at the top.
  void readHeader(const String& src) {
    name = sid;
    about = "Made by you and Claude";
    commands = "";
    icon = Icon::Star;
    color = rgb(217, 119, 87);
    for (int from = 0; from < (int)src.length();) {
      int nl = src.indexOf('\n', from);
      if (nl < 0) nl = src.length();
      String l = src.substring(from, nl);
      from = nl + 1;
      l.trim();
      if (!l.length()) continue;
      if (!l.startsWith("--")) break;
      l.remove(0, 2);
      int c = l.indexOf(':');
      if (c < 0) continue;
      String k = l.substring(0, c), v = l.substring(c + 1);
      k.trim();
      v.trim();
      k.toLowerCase();
      if (k == "title") name = ui::ascii(v);
      else if (k == "about") about = ui::ascii(v);
      else if (k == "commands") commands = v;
      else if (k == "icon") icon = iconNamed(v);
      else if (k == "color" && v.length() == 7) { uint32_t x = strtoul(v.c_str() + 1, nullptr, 16); color = rgb(x >> 16, x >> 8, x); }
    }
    title = name.c_str();
    blurb = about.c_str();
  }
  const char* help() override { return commands.c_str(); }

  static void* alloc(void* ud, void* p, size_t old, size_t want) {
    auto* a = (ScriptApp*)ud;
    if (!p) old = 0;
    if (!want) { free(p); a->used -= old; return nullptr; }
    if (want > old && a->used + want - old > MEMORY) return nullptr;
    void* q = ps_realloc(p, want);
    if (q) a->used += want - old;
    return q;
  }
  static void hook(lua_State* L, lua_Debug*) {
    if ((int32_t)(millis() - of(L).deadline) <= 0) return;
    lua_sethook(L, hook, LUA_MASKCOUNT, 1);  // from now on every step fails, so pcall() cannot swallow this one
    luaL_error(L, "This took too long. Do a little on every loop() instead of waiting");
  }
  static ScriptApp& of(lua_State* L) { return **(ScriptApp**)lua_getextraspace(L); }
  static int trace(lua_State* L) {
    const char* m = lua_tostring(L, 1);
    luaL_traceback(L, L, m ? m : "error without a message", 1);
    return 1;
  }

  void fail(const char* m) {
    error = m ? m : "out of memory";
    JsonDocument d;
    d["event"] = "script";
    d["id"] = sid;
    d["error"] = error;
    cmd::event(d);
    int at = error.indexOf("\nstack traceback");
    if (at > 0) error = error.substring(0, at);
    leds::off();
    sfx::err();
  }
  // Like lua_pcall, with a time limit and the error on the screen.
  bool call(int args, int results, uint32_t ms) {
    int base = lua_gettop(L) - args;
    lua_pushcfunction(L, trace);
    lua_insert(L, base);
    uint32_t before = deadline;
    if (!calling) { deadline = millis() + ms; lua_sethook(L, hook, LUA_MASKCOUNT, 2000); }
    calling++;
    int rc = lua_pcall(L, args, results, base);
    calling--;
    if (calling) deadline = before;
    if (rc != LUA_OK) { fail(lua_tostring(L, -1)); lua_settop(L, base - 1); return false; }
    lua_remove(L, base);
    return true;
  }
  bool global(const char* fn) {
    if (lua_getglobal(L, fn) == LUA_TFUNCTION) return true;
    lua_pop(L, 1);
    return false;
  }

  void enter() override { start(); }
  void start() {
    life++;
    error = "";
    leaving = again = false;
    used = 0;
    File f = LittleFS.open(path(), "r");
    String src = f ? f.readString() : String();
    f.close();
    readHeader(src);
    saved.clear();
    store::load(savePath().c_str(), saved);
    if (!saved.is<JsonObject>()) saved.to<JsonObject>();
    L = lua_newstate(alloc, this);
    if (!L) { error = "out of memory"; return; }
    *(ScriptApp**)lua_getextraspace(L) = this;
    lua_sethook(L, hook, LUA_MASKCOUNT, 2000);
    openLibs(L);
    String chunk = "=" + sid;
    if (luaL_loadbufferx(L, src.c_str(), src.length(), chunk.c_str(), "t") != LUA_OK) { fail(lua_tostring(L, -1)); return; }
    src = String();
    if (!call(0, 0, 3000)) return;
    if (global("start")) call(0, 0, 3000);
    if (!error.length() && global("event")) {
      lua_pop(L, 1);
      ear.skip = "\"id\":\"" + sid + "\"";
      ear.got.clear();
      ear.heard = hears = true;
      ear.heardAt = millis();
      cmd::add(&ear);
    }
  }
  void exit() override {
    if (L && !error.length() && global("stop")) call(0, 0, 500);
    net::cancel(this);
    if (hears) { hears = false; cmd::remove(&ear); }
    waits.clear();
    if (usedNet) { usedNet = false; net::off(); }
    keep(true);
    if (L) lua_close(L);
    L = nullptr;
    g = nullptr;
    sfx::stop();
    leds::off();
  }
  void restart() { exit(); start(); }
  void keep(bool now) {
    if (!unsaved || (!now && millis() - unsavedAt < 3000)) return;
    unsaved = false;
    if (!gone) store::save(savePath().c_str(), saved);
  }
  bool keepAwake() override { return false; }

  void sendWaiting() {
    if (waits.empty()) return;
    Wait& w = waits[0];
    bool ready = net::connected();
    if (!ready && settings.ssid.length() && millis() - w.at < 20000) { net::connect(); usedNet = true; return; }
    uint32_t mine = life;
    int ref = w.ref;
    auto answer = [this, mine, ref](int status, const String& body) {
      if (mine != life || !L || error.length()) return;
      lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
      luaL_unref(L, LUA_REGISTRYINDEX, ref);
      if (!lua_isfunction(L, -1)) { lua_pop(L, 1); return; }
      lua_pushinteger(L, status);
      lua_pushlstring(L, body.c_str(), body.length());
      call(2, 0, 1000);
    };
    if (!ready) {
      String why = settings.ssid.length() ? "no Wi-Fi" : "no Wi-Fi network is set up";
      waits.erase(waits.begin());
      answer(0, why);
    } else if (net::fetch(w.r, answer, this)) waits.erase(waits.begin());
  }

  void hear() {
    if (!hears) return;
    ear.heardAt = millis();
    std::vector<String> now;
    now.swap(ear.got);
    for (auto& s : now) {
      if (error.length() || !global("event")) return;
      JsonDocument d;
      deserializeJson(d, s);
      toLua(L, d.as<JsonVariantConst>());
      call(1, 0, 500);
    }
  }

  void loop(const Input& in) override {
    if (again) { restart(); return; }
    if (error.length()) {
      if (in.back) goHome();
      else if (in.click) restart();
      return;
    }
    sendWaiting();
    keep(false);
    hear();
    bool handled = false;
    if (!error.length() && global("loop")) {
      lua_createtable(L, 0, 4);
      lua_pushinteger(L, in.turn); lua_setfield(L, -2, "turn");
      lua_pushboolean(L, in.click); lua_setfield(L, -2, "click");
      lua_pushboolean(L, in.hold); lua_setfield(L, -2, "hold");
      lua_pushboolean(L, in.back); lua_setfield(L, -2, "back");
      if (call(1, 1, 500)) { handled = lua_toboolean(L, -1); lua_pop(L, 1); }
    }
    if (ledsChanged) { ledsChanged = false; leds::show(); }
    if ((in.back && !handled && !error.length()) || leaving) goHome();
  }
  void draw(TFT_eSprite& canvas) override {
    if (!error.length() && L) {
      g = &canvas;
      if (global("draw")) call(0, 0, 500);
      else { ui::header(canvas, title, color); ui::message(canvas, name, "This script has no draw() function yet.", color); }
      g = nullptr;
      canvas.resetViewport();
    }
    if (!error.length()) return;
    canvas.fillSprite(col::bg);
    ui::header(canvas, title, col::bad);
    ui::text(canvas, "This app stopped", 10, 30, col::bad, 2);
    ui::paragraph(canvas, ui::ascii(error), 10, 54, 300, 5, col::text);
    ui::footer(canvas, "", "Start again");
  }
  bool command(const String& verb, const String& args) override {
    if (verb == "restart") { if (!isOpen(this)) openApp(id); else again = true; cmd::ok(); return true; }
    if (!isOpen(this) || !L || error.length() || calling || !global("command")) return false;
    lua_pushlstring(L, verb.c_str(), verb.length());
    lua_pushlstring(L, args.c_str(), args.length());
    if (!call(2, 1, 1000)) { cmd::error(error); return true; }
    JsonDocument d;
    bool good = fromLua(L, -1, d["result"].to<JsonVariant>());
    lua_pop(L, 1);
    if (good) cmd::reply(d); else cmd::error("command() returned something that JSON cannot hold");
    return true;
  }

  static void openLibs(lua_State* L);
};

// ---------------------------------------------------------------- arguments
TFT_eSprite& paper(lua_State* L) {
  TFT_eSprite* g = ScriptApp::of(L).g;
  if (!g) luaL_error(L, "screen functions only work inside draw()");
  return *g;
}
int px(lua_State* L, int i) {
  lua_Number v = luaL_checknumber(L, i);
  return v > 4000 ? 4000 : v < -4000 ? -4000 : isnan(v) ? 0 : (int)lroundf(v);
}
int px(lua_State* L, int i, int def) { return lua_isnoneornil(L, i) ? def : px(L, i); }

uint32_t colorOf(lua_State* L, int i) {  // 0xRRGGBB
  if (lua_type(L, i) == LUA_TSTRING) {
    const char* s = lua_tostring(L, i);
    if (*s == '#' && strlen(s) == 7) return strtoul(s + 1, nullptr, 16);
    static const struct { const char* n; uint32_t c; } NAMES[] = {
        {"text", 0xEEF2FA}, {"white", 0xFFFFFF}, {"dim", 0x96A0B6}, {"bg", 0x0A0C12}, {"black", 0x000000}, {"panel", 0x181C28}, {"line", 0x384056},
        {"good", 0x4ADE80}, {"green", 0x4ADE80}, {"warn", 0xFBBF24}, {"yellow", 0xFBBF24}, {"bad", 0xF85A5A}, {"red", 0xF85A5A},
        {"blue", 0x38BDF8}, {"cyan", 0x22D3EE}, {"purple", 0xC084FC}, {"pink", 0xF472B6}, {"orange", 0xFB923C}};
    for (auto& n : NAMES) if (!strcmp(s, n.n)) return n.c;
    if (!strcmp(s, "accent")) {
      uint16_t c = ScriptApp::of(L).color;
      return ((c >> 11) * 255 / 31) << 16 | ((c >> 5 & 63) * 255 / 63) << 8 | (c & 31) * 255 / 31;
    }
    luaL_argerror(L, i, "unknown color. Use 0xRRGGBB, \"#rrggbb\" or a name such as \"text\"");
  }
  return (uint32_t)luaL_checkinteger(L, i) & 0xFFFFFF;
}
uint16_t ink(lua_State* L, int i, uint16_t def = col::text) {
  if (lua_isnoneornil(L, i)) return def;
  uint32_t c = colorOf(L, i);
  return rgb(c >> 16, c >> 8, c);
}
const char* textOf(lua_State* L, int i, const char* def = nullptr) {  // numbers, booleans and nil print too
  if (def && lua_isnoneornil(L, i)) return def;
  luaL_checkany(L, i);
  const char* s = luaL_tolstring(L, i, nullptr);
  lua_replace(L, i);  // keeps it alive for the rest of the call
  return s;
}

// ---------------------------------------------------------------- screen
int sClear(lua_State* L) { paper(L).fillSprite(ink(L, 1, col::bg)); return 0; }
int sText(lua_State* L) {
  auto& g = paper(L);
  static const char* const ALIGN[] = {"left", "center", "right", nullptr};
  const char* s = textOf(L, 1);
  int x = px(L, 2), y = px(L, 3), size = constrain(px(L, 5, 1), 0, 4);
  uint16_t c = ink(L, 4);
  auto a = (ui::Align)luaL_checkoption(L, 6, "left", ALIGN);
  lua_pushinteger(L, ui::text(g, ui::ascii(s), x, y, c, size, a));
  return 1;
}
int sWrap(lua_State* L) {
  auto& g = paper(L);
  const char* s = textOf(L, 1);
  int x = px(L, 2), y = px(L, 3), w = px(L, 4), lines = px(L, 6, 7), skip = px(L, 7, 0);
  uint16_t c = ink(L, 5);
  lua_pushinteger(L, ui::paragraph(g, ui::ascii(s, true), x, y, max(w, 20), lines, c, max(skip, 0)));
  return 1;
}
int sWidth(lua_State* L) {
  const char* s = textOf(L, 1);
  int size = constrain(px(L, 2, 1), 0, 4);
  lua_pushinteger(L, ui::textW(canvas, ui::ascii(s), size));
  return 1;
}
int sRect(lua_State* L) {
  auto& g = paper(L);
  int x = px(L, 1), y = px(L, 2), w = px(L, 3), h = px(L, 4), r = px(L, 6, 0);
  uint16_t c = ink(L, 5);
  if (w <= 0 || h <= 0) return 0;
  r = min(r, min(w, h) / 2);
  if (r > 0) g.fillRoundRect(x, y, w, h, r, c); else g.fillRect(x, y, w, h, c);
  return 0;
}
int sFrame(lua_State* L) {
  auto& g = paper(L);
  int x = px(L, 1), y = px(L, 2), w = px(L, 3), h = px(L, 4), r = px(L, 6, 0);
  uint16_t c = ink(L, 5);
  if (w <= 0 || h <= 0) return 0;
  r = min(r, min(w, h) / 2);
  if (r > 0) g.drawRoundRect(x, y, w, h, r, c); else g.drawRect(x, y, w, h, c);
  return 0;
}
int sCircle(lua_State* L) {
  auto& g = paper(L);
  int x = px(L, 1), y = px(L, 2), r = constrain(px(L, 3), 0, 400);
  g.fillSmoothCircle(x, y, r, ink(L, 4), 0x00FFFFFF);
  return 0;
}
int sRing(lua_State* L) {
  auto& g = paper(L);
  int x = px(L, 1), y = px(L, 2), r = constrain(px(L, 3), 0, 400), t = max(px(L, 5, 1), 1);
  uint16_t c = ink(L, 4);
  if (t == 1) g.drawCircle(x, y, r, c);
  else g.drawSmoothArc(x, y, r, max(r - t, 0), 0, 360, c, col::bg);
  return 0;
}
int sArc(lua_State* L) {  // degrees, 0 = up, clockwise
  auto& g = paper(L);
  int x = px(L, 1), y = px(L, 2), r = constrain(px(L, 3), 1, 400), t = constrain(px(L, 4), 1, r), a = px(L, 5), b = px(L, 6);
  uint16_t c = ink(L, 7);
  if (b <= a) return 0;
  if (b - a >= 360) { g.drawArc(x, y, r, r - t, 0, 360, c, col::bg, false); return 0; }
  int s = ((a + 180) % 360 + 360) % 360, e = ((b + 180) % 360 + 360) % 360;
  if (e == 0) e = 360;
  g.drawArc(x, y, r, r - t, s, e, c, col::bg, true);
  return 0;
}
int sLine(lua_State* L) {
  auto& g = paper(L);
  int a = px(L, 1), b = px(L, 2), c = px(L, 3), d = px(L, 4), w = px(L, 6, 1);
  uint16_t k = ink(L, 5);
  if (w <= 1) g.drawLine(a, b, c, d, k); else g.drawWideLine(a, b, c, d, min(w, 60), k, 0x00FFFFFF);
  return 0;
}
int sTri(lua_State* L) {
  auto& g = paper(L);
  g.fillTriangle(px(L, 1), px(L, 2), px(L, 3), px(L, 4), px(L, 5), px(L, 6), ink(L, 7));
  return 0;
}
int sPixel(lua_State* L) { auto& g = paper(L); g.drawPixel(px(L, 1), px(L, 2), ink(L, 3)); return 0; }
int sSprite(lua_State* L) {  // rows of text, a table from letter to color, x, y, scale
  auto& g = paper(L);
  luaL_checktype(L, 1, LUA_TTABLE);
  luaL_checktype(L, 2, LUA_TTABLE);
  int x = px(L, 3), y = px(L, 4), k = constrain(px(L, 5, 1), 1, 40), rows = lua_rawlen(L, 1);
  uint16_t ink565[128];
  bool have[128] = {};
  for (lua_pushnil(L); lua_next(L, 2); lua_pop(L, 1)) {
    if (lua_type(L, -2) != LUA_TSTRING) continue;
    uint8_t c = *lua_tostring(L, -2);
    if (c < 128) { ink565[c] = ink(L, lua_gettop(L)); have[c] = true; }
  }
  for (int r = 0; r < rows; r++) {
    lua_rawgeti(L, 1, r + 1);
    const char* s = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
    for (int c = 0; s[c];) {
      uint8_t ch = s[c];
      int n = 1;
      while (s[c + n] == ch) n++;
      if (ch < 128 && have[ch]) g.fillRect(x + c * k, y + r * k, n * k, k, ink565[ch]);
      c += n;
    }
    lua_pop(L, 1);
  }
  return 0;
}
int sBar(lua_State* L) {
  auto& g = paper(L);
  ui::bar(g, px(L, 1), px(L, 2), px(L, 3), px(L, 4), luaL_checknumber(L, 5), ink(L, 6, ScriptApp::of(L).color));
  return 0;
}
int sGauge(lua_State* L) {
  auto& g = paper(L);
  if (px(L, 3) < 1) return 0;
  int x = px(L, 1), y = px(L, 2), r = constrain(px(L, 3), 12, 85);
  float v = luaL_checknumber(L, 4);
  uint16_t c = ink(L, 5, ScriptApp::of(L).color);
  const char *big = textOf(L, 6, ""), *unit = textOf(L, 7, "");
  ui::gauge(g, x, y, r, max(r / 6, 3), v, c, big, unit);
  return 0;
}
int sIcon(lua_State* L) {
  auto& g = paper(L);
  const char* n = luaL_checkstring(L, 1);
  int x = px(L, 2), y = px(L, 3), size = constrain(px(L, 4, 24), 8, 120);
  uint16_t c = ink(L, 5, ScriptApp::of(L).color), b = ink(L, 6, col::bg);
  ui::icon(g, iconNamed(n), x, y, size, c, b);
  return 0;
}
int sHeader(lua_State* L) {
  auto& g = paper(L);
  ScriptApp& a = ScriptApp::of(L);
  const char* t = textOf(L, 1, a.title);
  uint16_t c = ink(L, 2, a.color);
  ui::header(g, ui::ascii(t), c);
  return 0;
}
int sFooter(lua_State* L) {
  auto& g = paper(L);
  const char *t = textOf(L, 1, ""), *c = textOf(L, 2, ""), *b = textOf(L, 3, "Back"), *h = textOf(L, 4, "");
  ui::footer(g, ui::ascii(t), ui::ascii(c), ui::ascii(b), ui::ascii(h));
  return 0;
}
int sMessage(lua_State* L) {
  auto& g = paper(L);
  const char *t = textOf(L, 1), *b = textOf(L, 2, "");
  uint16_t c = ink(L, 3, ScriptApp::of(L).color);
  ui::message(g, ui::ascii(t), ui::ascii(b, true), c);
  return 0;
}
int sGraph(lua_State* L) {  // values, x, y, w, h, lo, hi, color
  auto& g = paper(L);
  luaL_checktype(L, 1, LUA_TTABLE);
  int x = px(L, 2), y = px(L, 3), w = px(L, 4), h = px(L, 5), n = lua_rawlen(L, 1);
  float lo = luaL_checknumber(L, 6), hi = luaL_checknumber(L, 7);
  uint16_t c = ink(L, 8, ScriptApp::of(L).color);
  static ui::Trace t;
  t.clear();
  for (int i = max(1, n - ui::Trace::N + 1); i <= n; i++) {
    lua_rawgeti(L, 1, i);
    t.push(lua_isnumber(L, -1) ? (float)lua_tonumber(L, -1) : NAN);
    lua_pop(L, 1);
  }
  if (w > 4 && h > 4) t.draw(g, x, y, w, h, lo, hi > lo ? hi : lo + 1, c);
  return 0;
}
int sQr(lua_State* L) {
  auto& g = paper(L);
  const char* s = luaL_checkstring(L, 1);
  lua_pushboolean(L, ui::qr(g, s, px(L, 2), px(L, 3), constrain(px(L, 4, 120), 40, 170)));
  return 1;
}
int sToast(lua_State* L) {
  const char* s = textOf(L, 1);
  uint16_t c = ink(L, 2, col::good);
  int ms = px(L, 3, 1600);
  ui::toast(ui::ascii(s), c, constrain(ms, 200, 4000));
  return 0;
}
int hsvColor(lua_State* L) {  // hue 0..360, saturation and value 0..1
  float h = fmodf(fmodf(luaL_checknumber(L, 1), 360) + 360, 360) / 60, s = luaL_optnumber(L, 2, 1), v = luaL_optnumber(L, 3, 1);
  auto f = [&](int n) { float k = fmodf(n + h, 6); return (uint32_t)(255 * constrain(v - v * s * max(0.0f, min(min(k, 4 - k), 1.0f)), 0.0f, 1.0f)); };
  lua_pushinteger(L, f(5) << 16 | f(3) << 8 | f(1));
  return 1;
}

// ---------------------------------------------------------------- lights and sound
int lSet(lua_State* L) {  // 1..8
  int i = luaL_checkinteger(L, 1);
  uint32_t c = colorOf(L, 2);
  luaL_argcheck(L, i >= 1 && i <= LED_COUNT, 1, "lights are numbered 1 to 8");
  leds::set(i - 1, c >> 16, c >> 8, c);
  ScriptApp::of(L).ledsChanged = true;
  return 0;
}
int lAll(lua_State* L) { uint32_t c = colorOf(L, 1); leds::fill(c >> 16, c >> 8, c); ScriptApp::of(L).ledsChanged = true; return 0; }
int lOff(lua_State* L) { leds::fill(0, 0, 0); ScriptApp::of(L).ledsChanged = true; return 0; }

int nTone(lua_State* L) {
  float hz = luaL_checknumber(L, 1), vol = luaL_optnumber(L, 3, 1);
  int ms = px(L, 2, 150);
  sfx::tone(constrain(hz, 0.0f, 8000.0f), constrain(ms, 5, 4000), constrain(vol, 0.0f, 1.0f));
  return 0;
}
int nPlay(lua_State* L) {  // "c4 e4 g4:400 - c5", length of a note in ms
  const char* s = luaL_checkstring(L, 1);
  int len = constrain(px(L, 2, 150), 5, 4000);
  while (*s) {
    while (*s == ' ') s++;
    if (!*s) break;
    static const int8_t STEP[] = {9, 11, 0, 2, 4, 5, 7};
    int note = -1, octave = 4, ms = len;
    char c = tolower(*s);
    if (c >= 'a' && c <= 'g') {
      note = STEP[c - 'a'];
      s++;
      if (*s == '#') { note++; s++; } else if (*s == 'b') { note--; s++; }
      if (isdigit((uint8_t)*s)) octave = *s++ - '0';
    } else if (c == '-') s++;
    else return luaL_argerror(L, 1, "notes look like c4, f#5, eb3:300, or - for a rest");
    if (*s == ':') { s++; ms = constrain((int)strtol(s, (char**)&s, 10), 5, 4000); }
    if (*s && *s != ' ') return luaL_argerror(L, 1, "notes look like c4, f#5, eb3:300, or - for a rest");
    sfx::tone(note < 0 && c == '-' ? 0 : 440 * powf(2, (note - 9) / 12.0f + octave - 4), ms);
  }
  return 0;
}
int nTick(lua_State*) { sfx::tick(); return 0; }
int nOk(lua_State*) { sfx::ok(); return 0; }
int nErr(lua_State*) { sfx::err(); return 0; }
int nStop(lua_State*) { sfx::stop(); return 0; }
int nBusy(lua_State* L) { lua_pushboolean(L, sfx::busy()); return 1; }

// ---------------------------------------------------------------- saved values
int kGet(lua_State* L) {
  const char* k = luaL_checkstring(L, 1);
  lua_settop(L, 2);
  JsonVariantConst v = ScriptApp::of(L).saved[k];
  if (v.isNull()) return 1;  // the default
  toLua(L, v);
  return 1;
}
int kSet(lua_State* L) {
  const char* k = luaL_checkstring(L, 1);
  luaL_checkany(L, 2);
  ScriptApp& a = ScriptApp::of(L);
  bool good = true;
  if (lua_isnil(L, 2)) a.saved.remove(k);
  else good = fromLua(L, 2, a.saved[String(k)].to<JsonVariant>());
  if (!a.unsaved) a.unsavedAt = millis();
  a.unsaved = true;
  if (!good) return luaL_argerror(L, 2, "can only save numbers, text, true, false and tables of them");
  return 0;
}

// ---------------------------------------------------------------- web
int request(lua_State* L, const char* url, const char* method, const char* body, size_t bodyN, const char* type, const char* headers, int fn) {
  ScriptApp& a = ScriptApp::of(L);
  if (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)) return luaL_error(L, "the address has to start with http:// or https://");
  if (a.waits.size() >= 8) return luaL_error(L, "too many requests at once. Wait for the answers");
  lua_pushvalue(L, fn);
  int ref = luaL_ref(L, LUA_REGISTRYINDEX);
  ScriptApp::Wait w;
  w.r.url = url;
  w.r.method = method;
  w.r.body.concat(body, bodyN);
  w.r.type = type;
  w.r.headers = headers;
  w.ref = ref;
  w.at = millis();
  a.waits.push_back(w);
  return 0;
}
int hGet(lua_State* L) {
  const char* url = luaL_checkstring(L, 1);
  luaL_checktype(L, 2, LUA_TFUNCTION);
  return request(L, url, "GET", "", 0, "", luaL_optstring(L, 3, ""), 2);
}
int hPost(lua_State* L) {
  size_t n;
  const char *url = luaL_checkstring(L, 1), *body = luaL_checklstring(L, 2, &n);
  luaL_checktype(L, 3, LUA_TFUNCTION);
  return request(L, url, "POST", body, n, luaL_optstring(L, 4, "application/json"), luaL_optstring(L, 5, ""), 3);
}
int hReady(lua_State* L) { lua_pushboolean(L, net::connected()); return 1; }

int jDecode(lua_State* L) {
  size_t n;
  const char* s = luaL_checklstring(L, 1, &n);
  bool good;
  {
    JsonDocument d;
    good = !deserializeJson(d, s, n);
    if (good) toLua(L, d.as<JsonVariantConst>());
  }
  if (good) return 1;
  lua_pushnil(L);
  lua_pushliteral(L, "that is not JSON");
  return 2;
}
int jEncode(lua_State* L) {
  luaL_checkany(L, 1);
  bool good;
  {
    JsonDocument d;
    good = fromLua(L, 1, d.to<JsonVariant>());
    if (good) { String s; serializeJson(d, s); lua_pushlstring(L, s.c_str(), s.length()); }
  }
  return good ? 1 : luaL_argerror(L, 1, "JSON holds numbers, text, true, false and tables of them");
}

// ---------------------------------------------------------------- the device
struct Catcher : cmd::Client {  // takes the answer to cmd("...")
  Catcher() { script = true; }
  String answer, head;
  uint8_t* bytes = nullptr;
  size_t n = 0;
  ~Catcher() { free(bytes); }
  void line(const String& s) override { if (s[0] == '>') answer = s.substring(1); }
  void data(const String& h, const uint8_t* p, size_t len) override {
    head = h;
    free(bytes);
    bytes = (uint8_t*)ps_malloc(len + 1);
    n = bytes ? len : 0;
    if (n) memcpy(bytes, p, n);
  }
};
int dCmd(lua_State* L) {
  const char* line = luaL_checkstring(L, 1);
  bool bad = false;
  while (*line == ' ') line++;
  if (!strncmp(line, "claude ", 7) || !strncmp(line, "link ", 5) || !strncmp(line, "ask ", 4)) return luaL_error(L, "apps cannot use that command");  // nor allow things for themselves
  {
    Catcher c;
    cmd::run(c, line);
    if (c.head.length()) {
      lua_newtable(L);
      lua_pushstring(L, c.head.c_str()); lua_setfield(L, -2, "head");
      lua_pushlstring(L, (const char*)c.bytes, c.n); lua_setfield(L, -2, "data");
      return 1;
    }
    JsonDocument d;
    deserializeJson(d, c.answer);
    if (d["error"].is<const char*>()) { bad = true; lua_pushnil(L); lua_pushstring(L, d["error"].as<const char*>()); }
    else toLua(L, d.as<JsonVariantConst>());
  }
  return bad ? 2 : 1;
}
int dMillis(lua_State* L) { lua_pushinteger(L, millis()); return 1; }
int dTime(lua_State* L) { if (!net::timeValid()) return 0; lua_pushinteger(L, (lua_Integer)time(nullptr)); return 1; }
int dDate(lua_State* L) {  // strftime
  const char* f = luaL_optstring(L, 1, "%Y-%m-%d %H:%M");
  time_t t = lua_isnoneornil(L, 2) ? time(nullptr) : (time_t)luaL_checkinteger(L, 2);
  struct tm tm;
  localtime_r(&t, &tm);
  char b[96];
  lua_pushlstring(L, b, strftime(b, sizeof b, f, &tm));
  return 1;
}
int dBattery(lua_State* L) {
  lua_pushinteger(L, power.percent);
  lua_pushboolean(L, power.charging);
  lua_pushinteger(L, power.mv);
  lua_pushinteger(L, power.ma);
  return 4;
}
int dLog(lua_State* L) {
  ScriptApp& a = ScriptApp::of(L);
  int n = lua_gettop(L);
  luaL_Buffer b;
  luaL_buffinit(L, &b);
  for (int i = 1; i <= n; i++) {
    if (i > 1) luaL_addchar(&b, ' ');
    luaL_tolstring(L, i, nullptr);
    luaL_addvalue(&b);
  }
  luaL_pushresult(&b);
  if (millis() - a.logAt > 1000) { a.logAt = millis(); a.logs = 0; }
  if (++a.logs > 20) return 0;  // a second
  JsonDocument d;
  d["event"] = "log";
  d["id"] = a.sid;
  d["text"] = String(lua_tostring(L, -1)).substring(0, 1000);
  cmd::event(d);
  return 0;
}
int dExit(lua_State* L) { ScriptApp::of(L).leaving = true; return 0; }
int dMemory(lua_State* L) { lua_pushinteger(L, ScriptApp::of(L).used); lua_pushinteger(L, MEMORY); return 2; }

void ScriptApp::openLibs(lua_State* L) {
  static const luaL_Reg LIBS[] = {{"_G", luaopen_base}, {"table", luaopen_table}, {"string", luaopen_string}, {"math", luaopen_math}, {"utf8", luaopen_utf8}, {"coroutine", luaopen_coroutine}};
  for (auto& l : LIBS) { luaL_requiref(L, l.name, l.func, 1); lua_pop(L, 1); }
  for (const char* n : {"dofile", "load", "loadfile", "collectgarbage", "warn"}) { lua_pushnil(L); lua_setglobal(L, n); }
  static const luaL_Reg SCREEN[] = {{"clear", sClear}, {"text", sText}, {"wrap", sWrap}, {"width", sWidth}, {"rect", sRect}, {"frame", sFrame}, {"circle", sCircle}, {"ring", sRing}, {"arc", sArc},
                                    {"line", sLine}, {"tri", sTri}, {"pixel", sPixel}, {"sprite", sSprite}, {"bar", sBar}, {"gauge", sGauge}, {"icon", sIcon}, {"header", sHeader}, {"footer", sFooter},
                                    {"message", sMessage}, {"graph", sGraph}, {"qr", sQr}, {"toast", sToast}, {"hsv", hsvColor}, {nullptr, nullptr}};
  static const luaL_Reg LED[] = {{"set", lSet}, {"all", lAll}, {"off", lOff}, {nullptr, nullptr}};
  static const luaL_Reg SOUND[] = {{"tone", nTone}, {"play", nPlay}, {"tick", nTick}, {"ok", nOk}, {"err", nErr}, {"stop", nStop}, {"busy", nBusy}, {nullptr, nullptr}};
  static const luaL_Reg STORE[] = {{"get", kGet}, {"set", kSet}, {nullptr, nullptr}};
  static const luaL_Reg HTTP[] = {{"get", hGet}, {"post", hPost}, {"ready", hReady}, {nullptr, nullptr}};
  static const luaL_Reg JSON[] = {{"decode", jDecode}, {"encode", jEncode}, {nullptr, nullptr}};
  static const luaL_Reg SYS[] = {{"millis", dMillis}, {"time", dTime}, {"date", dDate}, {"battery", dBattery}, {"log", dLog}, {"exit", dExit}, {"memory", dMemory}, {nullptr, nullptr}};
  static const struct { const char* n; const luaL_Reg* f; } TABLES[] = {{"screen", SCREEN}, {"led", LED}, {"sound", SOUND}, {"store", STORE}, {"http", HTTP}, {"json", JSON}, {"sys", SYS}};
  for (auto& t : TABLES) {
    lua_newtable(L);
    luaL_setfuncs(L, t.f, 0);
    if (t.f == SCREEN) {
      const struct { const char* n; int v; } NUM[] = {{"w", SCREEN_W}, {"h", SCREEN_H}, {"top", ui::TOP}, {"bottom", ui::BOTTOM}};
      for (auto& k : NUM) { lua_pushinteger(L, k.v); lua_setfield(L, -2, k.n); }
    }
    lua_setglobal(L, t.n);
  }
  lua_register(L, "cmd", dCmd);
  lua_register(L, "print", dLog);
}

std::vector<ScriptApp*> made;   // never deleted: an app may still be on the screen
std::vector<App*> shown;

ScriptApp* get(const String& id) {
  for (auto* a : made) if (a->sid == id) return a;
  made.push_back(new ScriptApp(id));
  return made.back();
}
bool goodId(const String& s) {
  if (!s.length() || s.length() > 20 || !islower((uint8_t)s[0])) return false;
  for (char c : s) if (!islower((uint8_t)c) && !isdigit((uint8_t)c) && c != '-' && c != '_') return false;
  return true;
}
}  // namespace

namespace scripts {
const std::vector<App*>& all() { return shown; }

void refresh() {
  for (auto* a : made) a->gone = true;
  shown.clear();
  File dir = LittleFS.open(DIR);
  for (File f = dir ? dir.openNextFile() : File(); f; f = dir.openNextFile()) {
    String n = f.name();
    n = n.substring(n.lastIndexOf('/') + 1);
    if (!n.endsWith(".lua")) continue;
    n.remove(n.length() - 4);
    if (!goodId(n)) continue;
    ScriptApp* a = get(n);
    a->gone = false;
    char head[600];
    a->readHeader(String(head, f.readBytes(head, sizeof head)));
    shown.push_back(a);
  }
  std::sort(shown.begin(), shown.end(), [](App* a, App* b) { return strcasecmp(a->title, b->title) < 0; });
}

void begin() {
  if (!LittleFS.exists(DIR)) LittleFS.mkdir(DIR);
  refresh();
}

bool save(const String& id, const String& source, String& error) {
  if (!goodId(id)) { error = "a script id is 1 to 20 of a-z, 0-9, - and _, starting with a letter"; return false; }
  for (App* a : apps) if (id == a->id) { error = "that id belongs to a built-in app"; return false; }
  for (const char* w : {"ping", "help", "info", "shot", "shotd", "home", "restart", "sleep", "apps", "open", "key", "say", "beep", "light", "time", "type", "wifi", "link", "set", "i2c", "files", "file", "script", "update", "ask", "answer", "toolong"})
    if (id == w) { error = "that id is a command. Pick another"; return false; }
  lua_State* L = luaL_newstate();
  if (!L) { error = "out of memory"; return false; }
  String chunk = "=" + id;
  bool good = luaL_loadbufferx(L, source.c_str(), source.length(), chunk.c_str(), "t") == LUA_OK;
  if (!good) error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "it does not compile";
  lua_close(L);
  if (!good) return false;
  ScriptApp* a = get(id);
  File f = LittleFS.open(a->path() + ".new", "w", true);
  bool wrote = f && f.print(source) == source.length();
  f.close();
  if (wrote) wrote = store::swap((a->path() + ".new").c_str(), a->path().c_str(), source.length());
  else LittleFS.remove(a->path() + ".new");
  if (!wrote) { error = "could not write the file"; return false; }
  refresh();
  if (isOpen(a)) a->again = true;  // the new version takes over at once
  return true;
}

bool remove(const String& id) {
  for (auto* a : made) {
    if (a->sid != id || a->gone) continue;
    a->gone = true;
    if (isOpen(a)) goHome();
    LittleFS.remove(a->path());
    LittleFS.remove(a->savePath());
    refresh();
    return true;
  }
  return false;
}
}  // namespace scripts
