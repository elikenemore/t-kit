// The guest network on the device: keeps what guest_engine.cpp plays with, answers the web server for it, and lets guests who
// gave their name out to the internet.
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <lwip/sockets.h>
#include "apps.h"
#include "extender.h"
#include "guest.h"
#include "nat.h"
#include "page.gen.h"
#include "web.h"

namespace guest {
constexpr char SAVED[] = "/guests.json", QUIZ_FILE[] = "/quiz.json", OLD[] = "/create_guests.json";
constexpr size_t BODY_MAX = 6000;
constexpr int KEPT = 12;

struct Psram : ArduinoJson::Allocator {
  void* allocate(size_t n) override { return ps_malloc(n); }
  void deallocate(void* p) override { free(p); }
  void* reallocate(void* p, size_t n) override { return ps_realloc(p, n); }
};
static Psram psram;
static SemaphoreHandle_t mutex = nullptr;
static State* S = nullptr;
static struct Kept { Event e; uint32_t at; }* kept = nullptr;  // for next()
static int keptHead = 0, keptLen = 0;
static Setup cfg = {"", "", false, false};
static bool isOn = false, faking = false;
static volatile bool netUp = false;
static int phoneN = 0;
static String quizBad;
static uint32_t dirtyAt = 0;  // since when there is something to save
static uint32_t let[PLAYERS];  // who gets the internet now
static struct { uint32_t ip; uint8_t mac[6]; } known[PLAYERS];  // the phone a player was last heard from

Lock::Lock() { xSemaphoreTake(mutex, portMAX_DELAY); }
Lock::~Lock() { xSemaphoreGive(mutex); }

// ---------------------------------------------------------------- what is saved
static void save() {
  dirtyAt = 0;
  JsonDocument d(&psram);
  {
    Lock l;
    S->dirty = false;
    d["name"] = cfg.name; d["pass"] = cfg.pass; d["share"] = cfg.share; d["lead"] = cfg.lead;
    d["title"] = S->title; d["hello"] = S->hello; d["set"] = S->set;
    const bool now = S->act == POLL;
    d["ask"] = now ? S->question : S->pollQ;
    for (int i = 0; i < (now ? S->optionN : S->pollN); i++) d["options"].add(now ? S->options[i] : S->pollO[i]);
    for (int i = 0; i < S->noteN; i++) { JsonObject o = d["notes"].add<JsonObject>(); o["n"] = S->notes[i].name; o["t"] = S->notes[i].text; o["c"] = S->notes[i].color; }
    for (int i = 0; i < S->textN; i++) { JsonObject o = d["texts"].add<JsonObject>(); o["n"] = S->texts[i].name; o["t"] = S->texts[i].data; }
  }
  if (store::save(SAVED, d) && LittleFS.exists(OLD)) LittleFS.remove(OLD);
}
static void load() {
  reset(*S);
  JsonDocument d(&psram);
  const bool was = store::load(SAVED, d);
  if (!was) {  // the first time: take over what the older version kept
    JsonDocument old(&psram);
    store::load(OLD, d);
    if (store::load("/create.json", old)) { d["name"] = old["net"]; d["pass"] = old["pass"]; }
  }
  const char* pass = d["pass"] | "-";
  cfg.name = d["name"] | "";
  if (!cfg.name.length() || cfg.name.length() > 32) cfg.name = "T-Kit Guest";
  cfg.pass = (was && !*pass) || (strlen(pass) >= 8 && strlen(pass) < 64) ? String(pass) : net::newPassword();
  cfg.share = d["share"] | (settings.ssid.length() > 0);  // internet is what people expect of a guest Wi-Fi
  S->guestsLead = cfg.lead = d["lead"] | false;
  if (d["title"].is<const char*>()) copy(S->title, sizeof S->title, d["title"]);
  if (d["hello"].is<const char*>()) copy(S->hello, sizeof S->hello, d["hello"]);
  copy(S->set, sizeof S->set, d["set"] | "");
  JsonArrayConst o = d["options"];
  if (*(d["ask"] | "") && o.size() >= 2) {
    copy(S->pollQ, sizeof S->pollQ, d["ask"]);
    S->pollN = 0;
    for (JsonVariantConst v : o) if (S->pollN < OPTIONS) copy(S->pollO[S->pollN++], sizeof S->pollO[0], v | "");
  }
  for (JsonObjectConst n : d["notes"].as<JsonArrayConst>()) addNote(*S, 0, n["n"] | "", n["t"] | "", n["c"] | 0);
  for (JsonObjectConst n : d["texts"].as<JsonArrayConst>()) {
    if (S->textN == TEXTS) break;
    Text& t = S->texts[S->textN++];
    t.id = S->nextId++;
    copy(t.name, sizeof t.name, n["n"] | "");
    copy(t.data, sizeof t.data, n["t"] | "", true);
    t.len = strlen(t.data);
  }
  S->dirty = false;
  if (!was) save();
}

// Own questions: the list and every text in it are one piece of memory.
static bool useQuiz(JsonArrayConst a) {
  static void* mine = nullptr;
  const size_t n = a.size();
  size_t need = n * sizeof(Question);
  for (JsonVariantConst q : a) { need += strlen(q["q"] | "") + 1; for (JsonVariantConst o : q["a"].as<JsonArrayConst>()) need += strlen(o | "") + 1; }
  void* room = n ? ps_malloc(need) : nullptr;
  if (n && !room) return false;
  Question* list = (Question*)room;
  char* at = (char*)(list + n);
  auto put = [&](const char* t) { char* was = at; at += strlen(strcpy(at, t)) + 1; return (const char*)was; };
  for (size_t i = 0; i < n; i++) {
    Question& q = list[i];
    q.text = put(a[i]["q"] | "");
    for (int k = 0; k < 4; k++) q.options[k] = put(a[i]["a"][k] | "");
    q.set = "Mine";
    q.right = 0;
  }
  Lock l;
  ownQuiz(list, n);
  free(mine);
  mine = room;
  return true;
}
static bool goodQuiz(JsonDocument& d, String& why) {
  if (!d.is<JsonArray>()) { why = "It has to be a list: [{\"q\":\"\",\"a\":[\"right\",\"wrong\",\"wrong\",\"wrong\"]}]"; return false; }
  JsonArrayConst a = d.as<JsonArrayConst>();
  if (a.size() > 100) { why = "100 questions at most"; return false; }
  int n = 0;
  for (JsonVariantConst q : a) {
    why = "Question " + String(++n);
    const char* t = q["q"] | "";
    JsonArrayConst o = q["a"];
    if (!*t) { why += " has no text"; return false; }
    if (strlen(t) > 160) { why += " is too long, 160 letters at most"; return false; }
    if (o.size() != 4) { why += " needs four answers, the right one first"; return false; }
    for (int i = 0; i < 4; i++) {
      const char* x = o[i] | "";
      if (!*x) { why += " has an empty answer"; return false; }
      if (strlen(x) > 40) { why += " has an answer that is too long, 40 letters at most"; return false; }
      for (int k = 0; k < i; k++) if (!strcmp(x, o[k] | "")) { why += " has the same answer twice"; return false; }
    }
  }
  why = "";
  return true;
}
bool saveQuiz(const String& json, String& why) {
  JsonDocument d(&psram);
  if (!st()) { why = "Not enough memory"; return false; }
  if (deserializeJson(d, json)) { why = "Those questions could not be read"; return false; }
  if (!goodQuiz(d, why)) return false;
  if (!useQuiz(d.as<JsonArrayConst>())) { why = "Not enough memory"; return false; }
  quizBad = "";
  if (!store::save(QUIZ_FILE, d)) { why = "They could not be saved"; return false; }
  return true;
}
void readQuiz() {  // the file may have been put there by hand
  JsonDocument d(&psram);
  quizBad = "";
  if (!LittleFS.exists(QUIZ_FILE)) d.to<JsonArray>();
  else if (!store::load(QUIZ_FILE, d)) { quizBad = "The file could not be read"; return; }
  if (goodQuiz(d, quizBad) && !useQuiz(d.as<JsonArrayConst>())) quizBad = "Not enough memory";
}
const String& quizProblem() { return quizBad; }

State* st() {
  if (S) return S;
  if (!mutex && !(mutex = xSemaphoreCreateMutex())) return nullptr;
  if (!kept && !(kept = (Kept*)ps_calloc(KEPT, sizeof(Kept)))) return nullptr;
  if (!(S = (State*)ps_calloc(1, sizeof(State)))) return nullptr;
  dice = esp_random;
  load();
  readQuiz();
  return S;
}
Setup setup() { st(); return cfg; }
void touched(bool keep) { S->version++; S->dirty |= keep; }
void pretend(bool on) {
  if (!st() || on == faking) return;
  if (on && (dirtyAt || S->dirty)) save();
  faking = on;
  if (!on) load();
}

// ---------------------------------------------------------------- web server, in its own task
static uint32_t peer(httpd_req_t* r) {
  sockaddr_in6 a = {};
  socklen_t n = sizeof a;
  if (getpeername(httpd_req_to_sockfd(r), (sockaddr*)&a, &n)) return 0;
  return a.sin6_family == AF_INET6 ? a.sin6_addr.un.u32_addr[3] : ((sockaddr_in*)&a)->sin_addr.s_addr;
}
static const char* statusText(int n) {
  switch (n) {
    case 200: return "200 OK";
    case 204: return "204 No Content";
    case 302: return "302 Found";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 409: return "409 Conflict";
    case 413: return "413 Payload Too Large";
    case 415: return "415 Unsupported Media Type";
    case 429: return "429 Too Many Requests";
    case 503: return "503 Service Unavailable";
  }
  return "400 Bad Request";
}
static esp_err_t no(httpd_req_t* r, int status, const char* body) {
  httpd_resp_set_status(r, statusText(status));
  httpd_resp_set_type(r, "application/json");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  return httpd_resp_sendstr(r, body);
}
static esp_err_t sendPage(httpd_req_t* r) {
  httpd_resp_set_type(r, "text/html; charset=utf-8");
  httpd_resp_set_hdr(r, "Content-Encoding", "gzip");
  httpd_resp_set_hdr(r, "Cache-Control", "no-cache");
  httpd_resp_set_hdr(r, "Content-Security-Policy", "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'; img-src data:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'");
  return httpd_resp_send(r, (const char*)GUEST_GZ, sizeof GUEST_GZ);
}
static esp_err_t onRequest(httpd_req_t* r) {
  const int64_t at = esp_timer_get_time();  // before anything else: this is what decides who was first
  const bool post = r->method == HTTP_POST;
  char path[200], head[40] = "";
  strlcpy(path, r->uri, sizeof path);
  char* query = strchr(path, '?');
  if (query) *query++ = 0;
  char* body = nullptr;
  size_t len = 0;
  if (post) {
    len = r->content_len;
    if (len > BODY_MAX) { no(r, 413, "{\"error\":\"That is too long\"}"); return ESP_FAIL; }
    httpd_req_get_hdr_value_str(r, "Content-Type", head, sizeof head);
    if (strncmp(head, "application/json", 16)) { no(r, 415, "{\"error\":\"Please use the page\"}"); return ESP_FAIL; }  // another website can't send this
    if (!(body = (char*)ps_malloc(len + 1))) { no(r, 503, "{\"error\":\"Not enough memory, try again\"}"); return ESP_FAIL; }
    for (size_t got = 0; got < len;) {
      const int n = httpd_req_recv(r, body + got, len - got);
      if (n <= 0 || esp_timer_get_time() - at > 4000000) { free(body); return ESP_FAIL; }  // one slow phone must not keep the others waiting
      got += n;
    }
    body[len] = 0;
  } else if (!strcmp(path, "/")) {  // the start page of some other website: a phone that looks for the internet
    httpd_req_get_hdr_value_str(r, "Host", head, sizeof head);
    if (strcmp(head, URL + 7)) strlcpy(path, "/elsewhere", sizeof path);
  }
  Reply a;
  {
    const Asked q = {post ? "POST" : "GET", path, query ? query : "", body ? body : "", len, peer(r), netUp};
    Lock l;
    handle(*S, at, q, a);
  }
  free(body);
  if (a.page) return sendPage(r);
  httpd_resp_set_status(r, statusText(a.status));
  httpd_resp_set_type(r, a.type.c_str());
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  if (a.location.size()) httpd_resp_set_hdr(r, "Location", a.location.c_str());
  if (!strncmp(path, "/t/", 3)) {
    httpd_resp_set_hdr(r, "X-Content-Type-Options", "nosniff");
    if (query && !strcmp(query, "save")) httpd_resp_set_hdr(r, "Content-Disposition", "attachment; filename=\"text.txt\"");
  }
  return httpd_resp_send(r, a.body.data(), a.body.size());
}

// ---------------------------------------------------------------- on and off
bool on() { return isOn; }
int phones() { return isOn ? phoneN : 0; }
bool internet() { return isOn && netUp; }
std::vector<Phone> list() { return isOn ? net::stations() : std::vector<Phone>(); }
bool open(String* why) {
  auto fail = [&](const char* t) { if (why) *why = t; return false; };
  if (!st()) return fail("Not enough memory");
  if (isOn) return true;
  if (faking) return fail("Not during a preview");
  if (extender::on()) { extender::close(); ui::toast("Extender is off now. One at a time", col::warn, 3000); }
  nat::clear();
  nat::want(cfg.share);
  memset(let, 0, sizeof let);
  memset(known, 0, sizeof known);
  phoneN = 0;
  netUp = false;
  bool good = net::guests(cfg.name, cfg.pass);
  if (good) web::guests(onRequest);
  isOn = true;
  if (good && web::server()) return true;
  close();
  return fail(good ? "The page did not start. Try again" : "The Wi-Fi did not start. Try again");
}
void close() {
  if (!isOn) return;
  isOn = netUp = false;
  nat::want(false);
  nat::clear();
  net::guestsOff();
  web::guests(nullptr);  // after the Wi-Fi: a guest who still asked would get the phone link's page and code
  {
    Lock l;  // everyone leaves. The notes, the texts and the vote stay
    show(*S, LOBBY);
    stop(*S);
    for (auto& p : S->players) { p = Player{}; p.pick = p.ms = p.wish = -1; }
    memset(S->turns, 0, sizeof S->turns);
    S->banN = S->evLen = 0;
    memset(S->banned, 0, sizeof S->banned);
    S->version++;
  }
  keptLen = 0;
  if (dirtyAt || S->dirty) save();
}
void setSetup(const Setup& n) {
  if (!st() || faking) return;
  char name[33];
  copy(name, sizeof name, n.name.c_str());
  const Setup was = cfg;
  if (name[0]) cfg.name = name;
  if (!n.pass.length() || (n.pass.length() >= 8 && n.pass.length() < 64)) cfg.pass = n.pass;
  cfg.share = n.share;
  cfg.lead = n.lead;
  {
    Lock l;
    S->guestsLead = cfg.lead;
    touched();
  }
  if (!isOn || (cfg.name == was.name && cfg.pass == was.pass && cfg.share == was.share)) return;
  nat::want(cfg.share);
  if (!net::guests(cfg.name, cfg.pass)) close();
}
String joinCode() {
  st();
  return net::joinCode(cfg.name, cfg.pass);
}

// ---------------------------------------------------------------- main loop
// The internet is for whoever gave their name, as long as their phone is here. The page may sleep in a pocket meanwhile. An
// address can go to another phone later, that one has to say its name again.
static void people() {
  const auto near = list();
  phoneN = near.size();
  uint32_t want[PLAYERS] = {};
  {
    Lock l;
    for (int i = 0; i < PLAYERS; i++) {
      const Player& p = S->players[i];
      if (!p.key[0] || !p.ip) continue;
      const Phone* f = nullptr;
      for (auto& x : near) if (x.ip == p.ip) f = &x;
      if (p.here && f) { known[i].ip = p.ip; memcpy(known[i].mac, f->mac, 6); }
      if (p.here || (f && known[i].ip == p.ip && !memcmp(known[i].mac, f->mac, 6))) want[i] = p.ip;
    }
    const bool up = cfg.share && nat::up();
    if (up != netUp) { netUp = up; S->version++; }
  }
  for (uint32_t ip : let) if (ip && std::find(want, want + PLAYERS, ip) == want + PLAYERS) nat::allow(ip, false);
  for (uint32_t ip : want) if (ip) nat::allow(ip, true);
  memcpy(let, want, sizeof let);
}
static void tell(const Event& e) {
  static const char* const WHAT[] = {"join", "note", "buzz", "vote", "text", "start", "round", "right", "win", "light", "sound"};
  if (!cmd::listening()) return;
  JsonDocument d(&psram);
  d["event"] = "guests"; d["what"] = WHAT[e.what];
  if (e.who[0]) d["who"] = String(e.who);
  if (e.text[0]) d["text"] = String(e.text);
  cmd::event(d);
}
// The app plays these itself while it is open. In the background they stay short, and quiet where they would disturb.
static uint32_t glowTill = 0;
static void playSound(int i) {
  struct T { uint16_t hz, ms; };
  static const T LIST[8][7] = {{{1760, 90}, {1320, 260}}, {{988, 70}, {1319, 260}}, {{2000, 25}, {1700, 25}, {1400, 25}, {1100, 25}, {850, 25}, {600, 30}, {400, 40}},
    {{300, 30}, {420, 30}, {560, 30}, {720, 30}, {900, 60}}, {{95, 70}, {0, 50}, {95, 70}, {190, 60}, {95, 120}}, {{523, 110}, {659, 110}, {784, 110}, {1047, 320}},
    {{392, 200}, {370, 200}, {349, 200}, {330, 400}}, {{880, 130}, {660, 130}, {880, 130}, {660, 130}}};
  for (App* a : {soundApp(), clockApp(), lightApp(), claudeApp(), radioApp()}) if (isOpen(a)) return;  // they listen or play
  if (i < 0 || i > 7 || sfx::busy()) return;
  for (const T& t : LIST[i]) if (t.ms) sfx::tone(t.hz, t.ms, 0.8f);
}
static void party(int32_t light, int sound) {
  static uint32_t color = 0, glowAt = 0;
  const uint32_t t = millis();
  bool may = isOpen(nullptr);
  for (App* a : {linkApp(), batteryApp()}) may |= isOpen(a);
  if (isOpen(guestApp())) { glowTill = 0; return; }
  if (sound >= 0) playSound(sound);
  if (light >= 0 && may) { color = light; glowTill = (t + 1500) | 1; }
  if (!glowTill) return;
  if (!may) { glowTill = 0; return; }
  if ((int32_t)(t - glowTill) >= 0) { glowTill = 0; return leds::off(); }
  if (t - glowAt < 40) return;
  glowAt = t;
  leds::fill(color >> 16, color >> 8, color);
  leds::show();
}
void poll() {
  if (!S || faking) return;
  static uint32_t peopleAt = 0;
  const uint32_t t = millis();
  int32_t light = -1;
  int sound = -1;
  if (isOn && t - peopleAt >= 250) { peopleAt = t; people(); }
  for (;;) {
    Event e;
    bool more;
    {
      Lock l;
      if (isOn) tick(*S, esp_timer_get_time());
      if (S->dirty) { S->dirty = false; if (!dirtyAt) dirtyAt = t | 1; }
      if (S->light >= 0) light = S->light;
      if (S->sound >= 0) sound = S->sound;
      S->light = S->sound = -1;
      more = nextEvent(*S, e);
    }
    if (!more) break;
    tell(e);
    if (keptLen == KEPT) { keptHead = (keptHead + 1) % KEPT; keptLen--; }
    kept[(keptHead + keptLen++) % KEPT] = {e, t};
  }
  party(light, sound);
  if (dirtyAt && (int32_t)(t - dirtyAt) > 10000) save();
}
bool next(Event& e) {
  while (keptLen) {
    const Kept& k = kept[keptHead];
    keptHead = (keptHead + 1) % KEPT;
    keptLen--;
    if (millis() - k.at > 3000) continue;  // from before the app was opened
    e = k.e;
    return true;
  }
  return false;
}
}  // namespace guest
