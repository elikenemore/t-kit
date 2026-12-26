// The guest network and its web page. Whatever comes from a phone is cut to length and checked here before anybody sees it.
#include <ArduinoJson.h>
#include <DNSServer.h>
#include <WiFi.h>
#include <esp_http_server.h>
#include <esp_wifi.h>
#include <lwip/sockets.h>
#include "create_page.h"
#include "create_web.h"

namespace guest {
const uint16_t COLORS[8] = {rgb(56, 189, 248), rgb(251, 113, 133), rgb(251, 191, 36), rgb(74, 222, 128), rgb(167, 139, 250), rgb(251, 146, 60), rgb(45, 212, 191), rgb(244, 114, 182)};
constexpr char SAVED[] = "/create_guests.json";
constexpr size_t BODY_MAX = 6000;

static State* S = nullptr;
static SemaphoreHandle_t mutex = nullptr;
static httpd_handle_t server = nullptr;
static DNSServer* dns = nullptr;
static Event events[12];
static int evHead = 0, evLen = 0;
static uint32_t dirtyAt = 0;  // when something worth saving last changed
static bool acting = false;

struct Psram : ArduinoJson::Allocator {
  void* allocate(size_t n) override { return ps_malloc(n); }
  void deallocate(void* p) override { free(p); }
  void* reallocate(void* p, size_t n) override { return ps_realloc(p, n); }
} static psram;

Lock::Lock() { xSemaphoreTake(mutex, portMAX_DELAY); }
Lock::~Lock() { xSemaphoreGive(mutex); }
State* st() { return S; }
void touched(bool keep) { S->version++; if (keep) dirtyAt = millis() | 1; }

void copy(char* to, size_t size, const char* from, bool lines) {
  size_t n = 0;
  if (!from) from = "";
  while (*from == ' ' || *from == '\n' || *from == '\r' || *from == '\t') from++;
  for (; *from && n < size - 1; from++) {
    uint8_t c = *from;
    if (c == '\r') continue;
    to[n++] = c == 0x7F || (c < 0x20 && !(lines && (c == '\n' || c == '\t'))) ? ' ' : c;
  }
  if (*from) {  // cut: not in the middle of a character
    size_t k = n;
    while (k && (to[k - 1] & 0xC0) == 0x80) k--;
    if (k && (uint8_t)to[k - 1] >= 0xC0) {
      uint8_t lead = to[k - 1];
      size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
      if (n - (k - 1) < need) n = k - 1;
    }
  }
  while (n && to[n - 1] == ' ') n--;
  to[n] = 0;
}

static void event(Event::What w, const Player* p, const char* text) {  // Lock held
  if (evLen == 12) { evHead = (evHead + 1) % 12; evLen--; }
  Event& e = events[(evHead + evLen++) % 12];
  e.what = w;
  e.color = p ? p->color : 0;
  copy(e.who, sizeof e.who, p ? p->name : "");
  copy(e.text, sizeof e.text, text);
}
bool nextEvent(Event& e) {
  if (!S) return false;
  Lock l;
  if (!evLen) return false;
  e = events[evHead];
  evHead = (evHead + 1) % 12;
  evLen--;
  return true;
}

// ---------------------------------------------------------------- the game and the lists (Lock held)
static int find(const char* key) {
  for (int i = 0; i < PLAYERS; i++) if (key[0] && !strcmp(S->players[i].key, key)) return i;
  return -1;
}
static int place(int who) {
  for (int i = 0; i < S->buzzN; i++) if (S->order[i] == who) return i;
  return -1;
}
static void clearRound(Round r) {
  S->round = r;
  S->buzzN = 0;
  for (auto& p : S->players) p.out = false;
}
int votes(int o) {
  int n = 0;
  for (auto& p : S->players) n += p.key[0] && p.vote == o;
  return n;
}
static void putNote(const char* name, const char* text, uint8_t color) {
  if (S->noteN == NOTES) { memmove(S->notes, S->notes + 1, sizeof(Note) * (NOTES - 1)); S->noteN--; }
  Note& n = S->notes[S->noteN++];
  n.id = S->nextId++;
  n.at = millis();
  n.color = color & 7;
  copy(n.name, sizeof n.name, name);
  copy(n.text, sizeof n.text, text);
}
static int newPlayer(const char* key) {
  int slot = -1;
  for (int i = 0; i < PLAYERS && slot < 0; i++) if (!S->players[i].key[0]) slot = i;
  if (slot < 0) {  // full: whoever has been away longest makes room, unless they are in the middle of a round
    uint32_t now = millis(), far = 0;
    for (int i = 0; i < PLAYERS; i++) if (place(i) < 0 && now - S->players[i].seen >= far) { far = now - S->players[i].seen; slot = i; }
    if (slot < 0 || far < 15000) return -1;
  }
  Player& p = S->players[slot];
  memset(&p, 0, sizeof p);
  strlcpy(p.key, key, sizeof p.key);
  p.vote = -1;
  p.color = slot & 7;
  return slot;
}

// ---------------------------------------------------------------- web server
static uint32_t peer(httpd_req_t* r) {
  sockaddr_in6 a;
  socklen_t n = sizeof a;
  if (getpeername(httpd_req_to_sockfd(r), (sockaddr*)&a, &n)) return 0;
  return a.sin6_family == AF_INET6 ? a.sin6_addr.un.u32_addr[3] : ((sockaddr_in*)&a)->sin_addr.s_addr;
}
static esp_err_t answer(httpd_req_t* r, const char* body, const char* status = "200 OK") {
  httpd_resp_set_status(r, status);
  httpd_resp_set_type(r, "application/json");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  return httpd_resp_sendstr(r, body);
}
static esp_err_t no(httpd_req_t* r, const char* why, const char* status = "400 Bad Request") {
  char b[120];
  snprintf(b, sizeof b, "{\"error\":\"%s\"}", why);
  return answer(r, b, status);
}
static bool goodKey(const char* k) {
  size_t n = strlen(k);
  if (n < 8 || n > 16) return false;
  for (; *k; k++) if (!(*k >= 'a' && *k <= 'z') && !(*k >= '0' && *k <= '9')) return false;
  return true;
}

static esp_err_t sendState(httpd_req_t* r) {
  char q[80] = "", key[20] = "", v[14] = "";
  httpd_req_get_url_query_str(r, q, sizeof q);
  httpd_query_key_value(q, "id", key, sizeof key);
  httpd_query_key_value(q, "v", v, sizeof v);
  JsonDocument d(&psram);
  {
    Lock l;
    int me = goodKey(key) ? find(key) : -1;
    if (me >= 0) { S->players[me].seen = millis(); S->players[me].ip = peer(r); }
    d["v"] = S->version;
    if (strtoul(v, nullptr, 10) != S->version) {
      d["a"] = (int)S->act;
      d["t"] = String(S->title);
      if (me >= 0) {
        Player& p = S->players[me];
        d["me"]["n"] = String(p.name);
        d["me"]["c"] = p.color;
        if (S->act == WELCOME) d["w"] = String(S->hello);
        if (S->act == BOARD) {
          JsonArray a = d["notes"].to<JsonArray>();
          for (int i = 0; i < S->noteN; i++) {
            JsonObject o = a.add<JsonObject>();
            o["n"] = String(S->notes[i].name); o["t"] = String(S->notes[i].text); o["c"] = S->notes[i].color;
          }
        }
        if (S->act == BUZZER) {
          int at = place(me);
          JsonObject b = d["b"].to<JsonObject>();
          b["s"] = (int)S->round;
          b["me"] = at + 1;
          b["out"] = p.out;
          if (at >= 0) b["ms"] = S->late[at];
          if (S->buzzN) b["who"] = String(S->players[S->order[0]].name);
          JsonArray a = b["sc"].to<JsonArray>();
          int best[PLAYERS], n = 0;
          for (int i = 0; i < PLAYERS; i++) if (S->players[i].key[0]) best[n++] = i;
          std::sort(best, best + n, [](int x, int y) { return S->players[x].score > S->players[y].score; });
          for (int i = 0; i < n; i++) {
            JsonObject o = a.add<JsonObject>();
            o["n"] = String(S->players[best[i]].name); o["s"] = S->players[best[i]].score; o["c"] = S->players[best[i]].color;
          }
        }
        if (S->act == POLL) {
          JsonObject b = d["p"].to<JsonObject>();
          b["q"] = String(S->question);
          b["me"] = p.vote;
          b["o"].to<JsonArray>(); b["c"].to<JsonArray>();
          for (int i = 0; i < S->optionN; i++) { b["o"].add(String(S->options[i])); b["c"].add(votes(i)); }
        }
        if (S->act == DROP) {
          JsonArray a = d["d"].to<JsonArray>();
          for (int i = 0; i < S->textN; i++) {
            char start[161];
            copy(start, sizeof start, S->texts[i].data, true);
            JsonObject o = a.add<JsonObject>();
            bool more = S->texts[i].len > 160;
            o["i"] = S->texts[i].id; o["n"] = String(S->texts[i].name); o["t"] = String(start) + (more ? "..." : "");
            if (more) o["m"] = 1;
          }
        }
      } else d["me"] = nullptr;
    }
  }
  size_t n = measureJson(d);
  char* out = (char*)ps_malloc(n + 1);
  if (!out) return no(r, "The T-Embed is out of memory", "503 Service Unavailable");
  serializeJson(d, out, n + 1);
  esp_err_t e = answer(r, out);
  free(out);
  return e;
}

static esp_err_t sendText(httpd_req_t* r) {
  uint32_t id = strtoul(r->uri + 3, nullptr, 10);
  char* out = (char*)ps_malloc(TEXT_MAX + 1);
  if (!out) return no(r, "The T-Embed is out of memory", "503 Service Unavailable");
  int n = -1;
  {
    Lock l;
    for (int i = 0; i < S->textN; i++) if (S->texts[i].id == id) { n = S->texts[i].len; memcpy(out, S->texts[i].data, n); }
  }
  esp_err_t e;
  if (n < 0) e = no(r, "That text is gone", "404 Not Found");
  else {
    httpd_resp_set_type(r, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(r, "X-Content-Type-Options", "nosniff");
    if (strstr(r->uri, "?save")) httpd_resp_set_hdr(r, "Content-Disposition", "attachment; filename=\"text.txt\"");
    e = httpd_resp_send(r, out, n);
  }
  free(out);
  return e;
}

static esp_err_t onGet(httpd_req_t* r) {
  if (!strncmp(r->uri, "/s?", 3) || !strcmp(r->uri, "/s")) return sendState(r);
  if (!strncmp(r->uri, "/t/", 3)) return sendText(r);
  if (!strcmp(r->uri, "/favicon.ico")) return no(r, "none", "404 Not Found");
  char host[40] = "";
  httpd_req_get_hdr_value_str(r, "Host", host, sizeof host);
  if (strcmp(r->uri, "/") || (dns && strcmp(host, "192.168.4.1"))) {  // a phone looking for the internet: show it our page instead
    httpd_resp_set_status(r, "302 Found");
    httpd_resp_set_hdr(r, "Location", dns ? "http://192.168.4.1/" : "/");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_send(r, nullptr, 0);
  }
  httpd_resp_set_type(r, "text/html; charset=utf-8");
  httpd_resp_set_hdr(r, "Cache-Control", "no-cache");
  httpd_resp_set_hdr(r, "Content-Security-Policy", "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'");
  return httpd_resp_send(r, PAGE, sizeof PAGE - 1);
}

struct Reply { const char* error; const char* status = "400 Bad Request"; bool early = false; };  // no error: it worked
static Reply act(const char* uri, uint32_t ip, const char* body, size_t len, int64_t us) {
  JsonDocument d(&psram);
  if (deserializeJson(d, body, len, DeserializationOption::NestingLimit(3)) || !d.is<JsonObject>()) return {"Please use the page"};
  const char* key = d["id"] | "";
  if (!goodKey(key)) return {"Please use the page"};
  const char* text = d["t"] | "";
  uint32_t now = millis();
  Lock l;
  int me = find(key);
  if (!strcmp(uri, "/name")) {
    char name[17];
    copy(name, sizeof name, d["name"] | "");
    if (!name[0] || !ui::ascii(name).length()) return {"Type a name first"};
    if (me < 0 && (me = newPlayer(key)) < 0) return {"It is full right now, try again in a moment", "503 Service Unavailable"};
    Player& p = S->players[me];
    for (int k = 2; k < 10; k++) {  // two people with one name get a number
      bool taken = false;
      for (int i = 0; i < PLAYERS; i++) taken |= i != me && S->players[i].key[0] && !strcasecmp(S->players[i].name, name);
      if (!taken) break;
      char base[15];
      copy(base, sizeof base, d["name"] | "");
      snprintf(name, sizeof name, "%s %d", base, k);
    }
    bool same = !strcmp(p.name, name);
    strlcpy(p.name, name, sizeof p.name);
    p.seen = now;
    p.ip = ip;
    if (!same) { touched(false); event(Event::NAME, &p, ""); }
    return {};
  }
  if (me < 0) return {"Say your name first", "409 Conflict"};
  Player& p = S->players[me];
  p.seen = now;
  if (!strcmp(uri, "/buzz")) {
    if (S->act != BUZZER) return {"The buzzers are not on", "409 Conflict"};
    if (S->round == CLOSED || (int32_t)(p.early - now) > 0) { p.early = now + 700; return {nullptr, "", true}; }  // hammering does not help
    if (p.out || place(me) >= 0 || S->buzzN >= PLAYERS) return {};
    if (!S->buzzN) S->firstUs = us;
    S->late[S->buzzN] = constrain((us - S->firstUs) / 1000, 0LL, 65000LL);
    S->order[S->buzzN++] = me;
    S->round = BUZZED;
    if (S->buzzN == 1) event(Event::BUZZ, &p, "");
    touched(false);
    return {};
  }
  if (!strcmp(uri, "/vote")) {
    int o = d["o"] | -1;
    if (S->act != POLL || o < 0 || o >= S->optionN) return {"That answer is not there any more", "409 Conflict"};
    if (p.vote != o) { p.vote = o; touched(false); event(Event::VOTE, &p, S->options[o]); }
    return {};
  }
  bool note = !strcmp(uri, "/note"), drop = !strcmp(uri, "/drop");
  if (!note && !drop) return {"There is nothing here", "404 Not Found"};
  if (S->act != (note ? BOARD : DROP)) return {"That is closed right now", "409 Conflict"};
  if ((int32_t)(p.slow - now) > 0) return {"One moment, not so fast", "429 Too Many Requests"};
  char line[41];
  copy(line, sizeof line, text);
  if (!line[0]) return {"Write something first"};
  p.slow = now + 1500;
  if (note) putNote(p.name, text, p.color);
  else {
    if (S->textN == TEXTS) { memmove(S->texts, S->texts + 1, sizeof(Text) * (TEXTS - 1)); S->textN--; }
    Text& t = S->texts[S->textN++];
    t.id = S->nextId++;
    strlcpy(t.name, p.name, sizeof t.name);
    copy(t.data, sizeof t.data, text, true);
    t.len = strlen(t.data);
  }
  event(note ? Event::NOTE : Event::TEXT, &p, line);
  touched();
  return {};
}
static esp_err_t onPost(httpd_req_t* r) {
  int64_t us = esp_timer_get_time();  // before anything else: this is what decides who was first
  if (r->content_len > BODY_MAX) { no(r, "That is too long", "413 Payload Too Large"); return ESP_FAIL; }
  char type[40] = "";
  httpd_req_get_hdr_value_str(r, "Content-Type", type, sizeof type);
  if (strncmp(type, "application/json", 16)) return no(r, "Please use the page", "415 Unsupported Media Type");
  char* body = (char*)ps_malloc(r->content_len + 1);
  if (!body) return no(r, "The T-Embed is out of memory", "503 Service Unavailable");
  size_t got = 0;
  while (got < r->content_len) {
    int n = httpd_req_recv(r, body + got, r->content_len - got);
    if (n <= 0 || esp_timer_get_time() - us > 4000000) { free(body); return ESP_FAIL; }  // one slow phone must not keep the others waiting
    got += n;
  }
  body[got] = 0;
  Reply a = act(r->uri, peer(r), body, got, us);  // the answer goes out when the lock is free again
  free(body);
  return a.error ? no(r, a.error, a.status) : answer(r, a.early ? "{\"early\":true}" : "{\"ok\":true}");
}

static bool serve(uint16_t port) {
  httpd_config_t c = HTTPD_DEFAULT_CONFIG();
  c.server_port = port;
  c.ctrl_port = 32790;
  c.stack_size = 7168;
  c.max_open_sockets = 7;
  c.lru_purge_enable = true;
  c.recv_wait_timeout = c.send_wait_timeout = 3;
  c.uri_match_fn = httpd_uri_match_wildcard;
  c.core_id = 0;
  if (httpd_start(&server, &c) != ESP_OK) { server = nullptr; return false; }
  const httpd_uri_t get = {"/*", HTTP_GET, onGet, nullptr}, post = {"/*", HTTP_POST, onPost, nullptr};
  httpd_register_uri_handler(server, &get);
  httpd_register_uri_handler(server, &post);
  return true;
}

// ---------------------------------------------------------------- from the main loop
void begin() {
  if (S) return;
  if (!mutex) mutex = xSemaphoreCreateMutex();
  State* s = (State*)ps_calloc(1, sizeof(State));
  if (!s) return;
  s->version = esp_random() & 0xFFFFF;
  S = s;
  evLen = 0;
  dirtyAt = 0;
  JsonDocument d(&psram);
  store::load(SAVED, d);
  copy(s->title, sizeof s->title, d["title"] | "Welcome!");
  copy(s->hello, sizeof s->hello, d["hello"] | "Nice to have you here. Take a seat, have a drink, and leave us a note later.");
  for (JsonObject n : d["notes"].as<JsonArray>()) putNote(n["n"] | "", n["t"] | "", n["c"] | 0);
  for (JsonObject n : d["texts"].as<JsonArray>()) {
    if (s->textN == TEXTS) break;
    Text& t = s->texts[s->textN++];
    t.id = s->nextId++;
    copy(t.name, sizeof t.name, n["n"] | "");
    copy(t.data, sizeof t.data, n["t"] | "", true);
    t.len = strlen(t.data);
  }
  copy(s->question, sizeof s->question, d["ask"] | "What shall we eat?");
  if (d["options"].size() < 2) { d["options"].to<JsonArray>().add("Pizza"); d["options"].add("Pasta"); d["options"].add("Something green"); }
  for (JsonVariant o : d["options"].as<JsonArray>()) if (s->optionN < OPTIONS) copy(s->options[s->optionN++], 33, o | "");
}
void pretend(bool on) { acting = on; }
void save() {
  if (!S || !dirtyAt) return;
  dirtyAt = 0;
  if (acting) return;
  JsonDocument d(&psram);
  {
    Lock l;
    d["title"] = String(S->title);
    d["hello"] = String(S->hello);
    for (int i = 0; i < S->noteN; i++) { JsonObject o = d["notes"].add<JsonObject>(); o["n"] = String(S->notes[i].name); o["t"] = String(S->notes[i].text); o["c"] = S->notes[i].color; }
    for (int i = 0; i < S->textN; i++) { JsonObject o = d["texts"].add<JsonObject>(); o["n"] = String(S->texts[i].name); o["t"] = String(S->texts[i].data); }
    d["ask"] = String(S->question);
    for (int i = 0; i < S->optionN; i++) d["options"].add(String(S->options[i]));
  }
  store::save(SAVED, d);
}
bool open(const String& name, const String& pass) {
  if (server) return true;
  net::hotspot(name.c_str(), pass.c_str());
  wifi_config_t w;  // core.cpp lets 4 phones in, a game night wants more
  if (esp_wifi_get_config(WIFI_IF_AP, &w) == ESP_OK && w.ap.max_connection < 8) { w.ap.max_connection = 8; esp_wifi_set_config(WIFI_IF_AP, &w); }
  dns = new DNSServer;
  dns->setErrorReplyCode(DNSReplyCode::NoError);
  dns->start(53, "*", IPAddress(192, 168, 4, 1));
  if (serve(80)) return true;
  close();
  return false;
}
void close() {
  if (server) {  // httpd_stop() waits for the request it is working on, so that one ends now
    int fds[7];
    size_t n = 7;
    if (httpd_get_client_list(server, &n, fds) == ESP_OK) for (size_t i = 0; i < n; i++) shutdown(fds[i], SHUT_RDWR);
    httpd_stop(server);
  }
  server = nullptr;
  if (dns) {
    dns->stop();
    delete dns;
    dns = nullptr;
    net::hotspotOff();
  }
  if (S) {
    Lock l;
    memset(S->players, 0, sizeof S->players);
    clearRound(CLOSED);
    evLen = 0;
    S->version++;
  }
  save();
}
void end() {
  close();
  free(S);
  S = nullptr;
}
bool on() { return server; }
void poll() {
  if (dns) dns->processNextRequest();
  if (dirtyAt && millis() - dirtyAt > 10000) save();
}
std::vector<Phone> phones() {
  std::vector<Phone> out;
  wifi_sta_list_t l;
  esp_netif_sta_list_t ips;
  if (!dns || esp_wifi_ap_get_sta_list(&l) != ESP_OK) return out;
  if (esp_netif_get_sta_list(&l, &ips) != ESP_OK) ips.num = 0;
  for (int i = 0; i < l.num; i++) {
    Phone p{};
    memcpy(p.mac, l.sta[i].mac, 6);
    p.rssi = l.sta[i].rssi;
    for (int k = 0; k < ips.num; k++) if (!memcmp(ips.sta[k].mac, p.mac, 6)) p.ip = ips.sta[k].ip.addr;
    out.push_back(p);
  }
  return out;
}

void show(Act a) { Lock l; if (S->act == a) return; S->act = a; clearRound(CLOSED); touched(false); }
void addNote(const char* name, const char* text, uint8_t color) { Lock l; putNote(name, text, color); touched(); }
void removeNote(int i) {
  Lock l;
  if (i < 0 || i >= S->noteN) return;
  memmove(S->notes + i, S->notes + i + 1, sizeof(Note) * (--S->noteN - i));
  touched();
}
void removeText(int i) {
  Lock l;
  if (i < 0 || i >= S->textN) return;
  memmove(S->texts + i, S->texts + i + 1, sizeof(Text) * (--S->textN - i));
  touched();
}
void openBuzzers() { Lock l; clearRound(OPEN); touched(false); }
String judge(bool right) {
  Lock l;
  if (S->round != BUZZED || !S->buzzN) return "";
  Player& p = S->players[S->order[0]];
  touched(false);
  if (right) {
    p.score++;
    String n = p.name;
    clearRound(CLOSED);
    return n;
  }
  p.out = true;  // wrong: the next in line, or open again for the others
  S->buzzN--;
  memmove(S->order, S->order + 1, S->buzzN);
  memmove(S->late, S->late + 1, S->buzzN * 2);
  if (S->buzzN) return S->players[S->order[0]].name;
  bool left = false;
  for (auto& q : S->players) left |= q.key[0] && !q.out;
  if (left) S->round = OPEN;
  else clearRound(CLOSED);
  return "";
}
void ask(const char* q, const std::vector<String>& o) {
  Lock l;
  copy(S->question, sizeof S->question, q);
  if (o.size()) {
    S->optionN = 0;
    for (auto& s : o) if (S->optionN < OPTIONS) copy(S->options[S->optionN++], 33, s.c_str());
  }
  for (auto& p : S->players) p.vote = -1;
  touched();
}
}  // namespace guest
