// Wi-Fi and Bluetooth, shared between the apps and the phone link, plus fetching from the web.
#include <DNSServer.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_http_client.h>
#include <esp_sntp.h>
#include <esp_wifi.h>
#include <esp_wpa2.h>
#include "core_internal.h"
#include "nat.h"

// The header of this name that the build finds first belongs to WiFiClientSecure and lacks this function.
extern "C" esp_err_t esp_crt_bundle_attach(void* conf);

namespace net {
static bool hotWanted = false, held = false, appOn = false, appJoin = false, wantQuick = false;
static bool busyScan = false, wasConnected = false;
static bool hopScan = false;  // the device radar looking in on another channel: that is no list of networks
static bool guestNet = false, needed = false;
static DNSServer names;
static uint32_t beganAt = 0, scanAt = 0, awakeUntil = 0, foundMs = 0;
static uint8_t scanCh = 0, foundCh = 0, tries = 0;
static std::vector<Network> nets;
char HOTSPOT_IP[16] = "192.168.44.1";

void sleepMode() { WiFi.setSleep((wantQuick || guestNet) && !bt::on() ? WIFI_PS_NONE : WIFI_PS_MIN_MODEM); }  // Bluetooth crashes without modem sleep
void quick(bool on) { wantQuick = on; if (WiFi.getMode() != WIFI_OFF) sleepMode(); }

// ---------------------------------------------------------------- networks that worked
struct Known { String ssid, pass, user; uint8_t way; };  // way: see begin()
constexpr size_t KNOWN = 8;
static std::vector<Known>& past() {  // the newest first
  static std::vector<Known> v;
  static bool read = false;
  if (read) return v;
  read = true;
  Preferences p;
  JsonDocument d;
  if (!p.begin("tkit", true)) return v;
  if (!deserializeJson(d, p.getString("wifis", "[]")))
    for (JsonVariant o : d.as<JsonArray>()) if (v.size() < KNOWN) v.push_back({o["s"] | "", o["p"] | "", o["u"] | "", (uint8_t)(o["w"] | 0)});
  p.end();
  return v;
}
static void savePast() {
  JsonDocument d;
  JsonArray a = d.to<JsonArray>();
  for (auto& k : past()) {
    JsonObject o = a.add<JsonObject>();
    o["s"] = k.ssid;
    o["p"] = k.pass;
    if (k.user.length()) { o["u"] = k.user; o["w"] = k.way; }
  }
  String s;
  serializeJson(d, s);
  Preferences p;
  if (p.begin("tkit", false)) { p.putString("wifis", s); p.end(); }
}
static void drop(const String& ssid) {
  auto& v = past();
  v.erase(std::remove_if(v.begin(), v.end(), [&](const Known& k) { return k.ssid == ssid; }), v.end());
}
static uint8_t way = 0;
static void remember() {
  if (!settings.ssid.length() || WiFi.SSID() != settings.ssid) return;
  auto& v = past();
  const uint8_t w = settings.user.length() ? way : 0;
  if (v.size() && v[0].ssid == settings.ssid && v[0].pass == settings.pass && v[0].user == settings.user && v[0].way == w) return;
  drop(settings.ssid);
  if (v.size() >= KNOWN) v.pop_back();
  v.insert(v.begin(), {settings.ssid, settings.pass, settings.user, w});
  savePast();
}
std::vector<String> known() { std::vector<String> n; for (auto& k : past()) n.push_back(k.ssid); return n; }
static const Known* of(const String& ssid) { for (auto& k : past()) if (k.ssid == ssid) return &k; return nullptr; }
String passOf(const String& ssid) { auto k = of(ssid); return k ? k->pass : String(); }
String userOf(const String& ssid) { auto k = of(ssid); return k ? k->user : String(); }

static bool stay() { return held || (guestNet && nat::wanted()); }  // the home Wi-Fi is needed whatever apps do
static void apply() {
  bool sta = stay() || appOn || (int32_t)(awakeUntil - millis()) > 0;
  wifi_mode_t want = hotWanted || guestNet ? (sta ? WIFI_AP_STA : WIFI_AP) : sta ? WIFI_STA : WIFI_OFF;
  if (WiFi.getMode() == want) return;
  WiFi.persistent(false);
  if (want == WIFI_OFF && sntp_enabled()) sntp_stop();
  WiFi.mode(want);
  if (want != WIFI_OFF) sleepMode();
}
static bool wantJoin() { return (stay() || appJoin) && settings.ssid.length(); }

// A Wi-Fi with a user name and a password (WPA2 enterprise). The other side picks PEAP or TTLS. Inside TTLS the password goes over in
// one of two ways: 0 MSCHAPv2, 1 as plain text. PEAP knows only the first one and stays with it. Its certificate is not checked.
static volatile uint8_t noes = 0, odd = 0;           // noes: bit 0 it refused way 0, bit 1 way 1. odd: failed otherwise while logging in
static volatile bool asUser = false, told = false;   // told: this try got its no
static volatile uint32_t restFrom = 0, restMs = 0;   // no tries for a while, so that a wrong password does not lock the account
static bool resting() { return restMs && millis() - restFrom < restMs; }
static void fresh() { noes = odd = 0; restMs = 0; tries = 0; }
static void watch() {
  static bool on = false;
  if (on) return;
  on = true;
  WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t i) {  // in another task
    const uint8_t r = i.wifi_sta_disconnected.reason;
    if (!asUser) return;
    if (r == WIFI_REASON_802_1X_AUTH_FAILED) { noes = noes | 1 << way; told = true; }
    else if (r != WIFI_REASON_NO_AP_FOUND && r != WIFI_REASON_ASSOC_LEAVE && r != WIFI_REASON_BEACON_TIMEOUT) odd = odd + 1;
    else return;
    if (noes == 3) { restFrom = millis(); restMs = 600000; }
    else if (odd >= 6) { odd = 0; restFrom = millis(); restMs = 120000; }
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
}
static void login(bool want) {
  static bool set = false;
  if (!want && !set) return;
  esp_wifi_sta_wpa2_ent_disable();  // first in any case: Wi-Fi was off in between and the driver has forgotten it, the library has not
  esp_wifi_sta_wpa2_ent_clear_identity();
  esp_wifi_sta_wpa2_ent_clear_username();
  esp_wifi_sta_wpa2_ent_clear_password();
  set = want;
  if (!want) return;
  watch();
  auto* u = (const unsigned char*)settings.user.c_str();
  esp_wifi_sta_wpa2_ent_set_identity(u, settings.user.length());
  esp_wifi_sta_wpa2_ent_set_username(u, settings.user.length());
  esp_wifi_sta_wpa2_ent_set_password((const unsigned char*)settings.pass.c_str(), settings.pass.length());
  esp_wifi_sta_wpa2_ent_set_ttls_phase2_method(way ? ESP_EAP_TTLS_PHASE2_PAP : ESP_EAP_TTLS_PHASE2_MSCHAPV2);
  esp_wifi_sta_wpa2_ent_enable();
}
static void begin() {
  beganAt = millis();
  if (tries < 255) tries++;
  const Known* k = of(settings.ssid);
  if (k && !settings.user.length() && k->pass == settings.pass) settings.user = k->user;  // resetting the settings loses it
  const bool who = settings.user.length();
  if (!who) noes = 0;
  else if (!noes) way = k && k->user == settings.user ? k->way : 0;
  else if (noes >> way & 1) way ^= 1;
  asUser = who;
  told = false;
  login(who);
  // The library tries again at once and without end, which would leave no air for guests and lock an account.
  WiFi.setAutoReconnect(!who && (!guestNet || tries <= 2));
  WiFi.begin(settings.ssid.c_str(), who ? nullptr : settings.pass.c_str());
}

void on() {
  appOn = true;
  appJoin = false;
  apply();
  if (!stay() && !connected()) WiFi.disconnect();  // scans are refused while it is trying to join
}
bool connect() {
  if (!settings.ssid.length()) return false;
  appOn = appJoin = true;
  apply();
  if (!connected() && !busyScan && !resting() && (!beganAt || millis() - beganAt > 12000)) begin();
  return true;
}
static bool openNow(const String& ssid) {  // it may have had a password once
  bool seen = false;
  for (auto& e : nets) if (e.ssid == ssid) { if (!e.open) return false; seen = true; }
  return seen;
}
static bool loginNow(const String& ssid) { for (auto& e : nets) if (e.ssid == ssid && e.auth == WIFI_AUTH_WPA2_ENTERPRISE) return true; return false; }
static String nextUser;
void loginAs(const String& user) { nextUser = user; }
void join(const String& ssid, const String& pass, const String& user) {
  const String who = user.length() ? user : nextUser;
  nextUser = "";
  const bool same = !pass.length() && !openNow(ssid);
  settings.ssid = ssid;
  settings.pass = same ? passOf(ssid) : pass;
  settings.user = who.length() ? who : same || loginNow(ssid) ? userOf(ssid) : String();
  saveSettings();
  if (WiFi.getMode() & WIFI_STA) WiFi.disconnect();
  beganAt = 0;
  fresh();
}
void forget() { drop(settings.ssid); savePast(); join("", ""); }
void forgetAll() { past().clear(); savePast(); join("", ""); }
bool connected() { return (WiFi.getMode() & WIFI_STA) && WiFi.status() == WL_CONNECTED; }
bool failing() { return (tries > 2 || refused()) && !connected(); }
bool refused() { return settings.user.length() && noes == 3; }
void off() {
  appOn = appJoin = false;
  if (!stay() && (WiFi.getMode() & WIFI_STA)) { WiFi.disconnect(); beganAt = 0; }
  if (!busyScan) awakeUntil = millis();
  apply();
}
static void settle() {
  if (needed && !stay() && !appJoin && (WiFi.getMode() & WIFI_STA)) { WiFi.disconnect(); beganAt = 0; }
  needed = stay();
  apply();
}
void hold(bool on) {
  held = on;
  settle();
}
String joinCode(const String& ssid, const String& pass) {
  auto safe = [](const String& s) { String o; for (char c : s) { if (strchr("\\;,:\"", c)) o += '\\'; o += c; } return o; };
  if (settings.user.length() && ssid == settings.ssid && pass == settings.pass) return "WIFI:T:WPA2-EAP;S:" + safe(ssid) + ";;";  // somebody's own login is not for sharing
  return "WIFI:T:" + String(pass.length() ? "WPA" : "nopass") + ";S:" + safe(ssid) + (pass.length() ? ";P:" + safe(pass) : String()) + ";;";
}
static IPAddress hotspotIp() { IPAddress a; a.fromString(HOTSPOT_IP); return a; }
static void hotspotAddress() {  // once: setting it restarts the address hand-out, which forgets who has which
  IPAddress me = hotspotIp();
  if (WiFi.softAPIP() == me) return;
  WiFi.softAPConfig(me, me, IPAddress(255, 255, 255, 0));
  // It keeps 8 addresses and a ninth device takes the oldest one, so who has left has to become the oldest soon.
  esp_netif_t* ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  uint32_t minutes = 10;
  esp_netif_dhcps_stop(ap);
  esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET, ESP_NETIF_IP_ADDRESS_LEASE_TIME, &minutes, sizeof minutes);
  esp_netif_dhcps_start(ap);
}
// The Wi-Fi behind the extender hands out our addresses too: ours have to change, and everybody on it asks for a new one.
static void makeRoom() {
  static uint32_t at = 0;
  if (!guestNet || !connected() || millis() - at < 1000) return;
  at = millis();
  const uint32_t to = nat::elsewhere();
  if (!to) return;
  strlcpy(HOTSPOT_IP, IPAddress(to).toString().c_str(), sizeof HOTSPOT_IP);
  hotspotAddress();
  esp_wifi_deauth_sta(0);
}
void setHotspot(bool on, const String& name, const String& pass) {
  if (!on && !hotWanted) return;
  hotWanted = on;
  apply();
  if (!on) return;
  hotspotAddress();
  WiFi.softAP(name.c_str(), pass.length() ? pass.c_str() : nullptr, 6, 0, 4);
}
bool guests(const String& name, const String& pass) {
  if (remote::mode() == remote::HOTSPOT) remote::pause(true);
  if (!guestNet) {
    guestNet = true;
    names.setErrorReplyCode(DNSReplyCode::NoError);
    names.setTTL(5);  // the right answer may come soon
    names.start(53, "*", hotspotIp());
  }
  settle();
  hotspotAddress();
  nat::guard(true);
  wifi_ap_record_t home;  // both have to share a channel. WiFi.channel() is wrong during a scan
  int ch = connected() && esp_wifi_sta_get_ap_info(&home) == ESP_OK ? home.primary : 6;
  if (WiFi.softAP(name.c_str(), pass.length() ? pass.c_str() : nullptr, ch, 0, 8)) {
    sleepMode();
    tries = 0;
    if (beganAt && !connected()) beganAt = millis() - 12000;  // the start broke off a join that was under way: again in 3 s
    return true;
  }
  guestsOff();
  return false;
}
void guestsOff() {
  if (!guestNet) return;
  guestNet = false;
  strcpy(HOTSPOT_IP, "192.168.44.1");
  names.stop();
  settle();
  sleepMode();
  nat::guard(false);
  remote::pause(false);
}
bool guestsOn() { return guestNet; }
std::vector<Station> stations() {
  std::vector<Station> v;
  wifi_sta_list_t near;
  esp_netif_sta_list_t ips;
  if (!(WiFi.getMode() & WIFI_AP) || esp_wifi_ap_get_sta_list(&near) != ESP_OK || esp_netif_get_sta_list(&near, &ips) != ESP_OK) return v;
  for (int i = 0; i < near.num; i++) {
    Station p = {{}, 0, near.sta[i].rssi};
    memcpy(p.mac, near.sta[i].mac, 6);
    for (int k = 0; k < ips.num; k++) if (!memcmp(ips.sta[k].mac, p.mac, 6)) p.ip = ips.sta[k].ip.addr;
    v.push_back(p);
  }
  return v;
}
String newPassword() {
  static const char* const A[] = {"sunny", "happy", "lucky", "funny", "quick", "sweet", "green", "royal", "cosmic", "golden", "gentle", "brave", "crazy", "fresh", "magic", "super"};
  static const char* const B[] = {"tiger", "lemon", "robot", "piano", "mango", "comet", "panda", "pizza", "rocket", "island", "banana", "castle", "dragon", "garden", "pirate", "waffle"};
  return String(A[esp_random() & 15]) + (100 + esp_random() % 900) + B[esp_random() & 15];
}

bool timeValid() { return time(nullptr) > 1760000000; }
void syncTime() { configTzTime(settings.tz.c_str(), "pool.ntp.org", "time.google.com"); }

// ---------------------------------------------------------------- scanning
bool scan(uint8_t ch, uint16_t ms) {
  if (busyScan) return false;
  hopScan = ms;
  awakeUntil = millis() + 12000;
  apply();
  if (!connected() && beganAt) { WiFi.disconnect(); beganAt = millis(); }  // poll() tries again later
  // Not WiFi.scanNetworks(): it leaves the passive time unset, and channels 12 and 13 can then scan forever.
  WiFi.scanDelete();
  wifi_scan_config_t c = {};
  c.channel = ch;
  c.show_hidden = true;
  c.scan_time.active.min = 100;
  c.scan_time.active.max = 120;
  c.scan_time.passive = 120;
  if (guestNet) { c.scan_time.active.min = 50; c.scan_time.active.max = 90; c.home_chan_dwell_time = 120; }  // guests are waiting on our channel
  if (ms) c.scan_time.active.min = c.scan_time.active.max = c.scan_time.passive = ms;
  scanAt = millis();
  scanCh = ch;
  return busyScan = esp_wifi_scan_start(&c, false) == ESP_OK;
}
bool scanning() { return busyScan; }
const std::vector<Network>& found() { return nets; }
uint32_t foundAt() { return foundMs; }
uint8_t foundOn() { return foundCh; }
static void pollScan() {
  if (!busyScan) return;
  int n = WiFi.scanComplete();
  if (n < 0) {
    if (millis() - scanAt < 7000) return;
    esp_wifi_scan_stop();
    n = 0;
  }
  busyScan = false;
  if (hopScan) { WiFi.scanDelete(); return; }
  nets.clear();
  for (int i = 0; i < n; i++) {
    Network e{WiFi.SSID(i), WiFi.RSSI(i), (uint8_t)WiFi.channel(i), WiFi.encryptionType(i) == WIFI_AUTH_OPEN, (uint8_t)WiFi.encryptionType(i), {}};
    memcpy(e.mac, WiFi.BSSID(i), 6);
    nets.push_back(e);
  }
  WiFi.scanDelete();
  std::sort(nets.begin(), nets.end(), [](const Network& a, const Network& b) { return a.rssi > b.rssi; });
  foundMs = millis();
  foundCh = scanCh;
  if (scanCh) return;
  JsonDocument d;
  d["event"] = "networks";
  d["count"] = n;
  cmd::event(d);
}
void listReply() {
  JsonDocument d;
  d["scanning"] = busyScan;
  d["saved"] = settings.ssid;
  d["connected"] = connected();
  if (connected()) d["ip"] = WiFi.localIP().toString();
  JsonArray l = d["networks"].to<JsonArray>();
  for (auto& e : nets) {
    JsonObject o = l.add<JsonObject>();
    o["ssid"] = e.ssid;
    o["rssi"] = e.rssi;
    o["ch"] = e.ch;
    o["open"] = e.open;
    if (e.auth == WIFI_AUTH_WPA2_ENTERPRISE) o["login"] = true;  // wants a user name too
    if (e.auth == WIFI_AUTH_WPA3_ENT_192) o["cannot"] = true;
    for (auto& k : past()) if (k.ssid == e.ssid) o["known"] = true;  // joins without its password
  }
  JsonArray k = d["known"].to<JsonArray>();
  for (auto& n : past()) k.add(n.ssid);
  cmd::reply(d);
}

// ---------------------------------------------------------------- fetching
struct Job {
  Request r;
  Answer done;
  const void* owner;
  uint32_t at;
  bool begun = false;
  volatile bool finished = false;
  int status = 0;
  String body;
};
static std::vector<Job*> jobs;

static int fetchOnce(Job* j) {
  esp_http_client_config_t c = {};
  c.url = j->r.url.c_str();
  c.timeout_ms = j->r.timeoutMs;
  c.crt_bundle_attach = esp_crt_bundle_attach;
  c.user_agent = "T-Kit";
  c.buffer_size = 2048;
  c.buffer_size_tx = 1024;
  c.keep_alive_enable = false;
  const String& m = j->r.method;
  c.method = m == "POST" ? HTTP_METHOD_POST : m == "PUT" ? HTTP_METHOD_PUT : m == "DELETE" ? HTTP_METHOD_DELETE : m == "HEAD" ? HTTP_METHOD_HEAD : HTTP_METHOD_GET;
  esp_http_client_handle_t h = esp_http_client_init(&c);
  if (!h) return 0;
  if (j->r.type.length()) esp_http_client_set_header(h, "Content-Type", j->r.type.c_str());
  for (int from = 0; from < (int)j->r.headers.length();) {
    int nl = j->r.headers.indexOf('\n', from);
    if (nl < 0) nl = j->r.headers.length();
    String l = j->r.headers.substring(from, nl);
    int colon = l.indexOf(':');
    if (colon > 0) { String v = l.substring(colon + 1); v.trim(); esp_http_client_set_header(h, l.substring(0, colon).c_str(), v.c_str()); }
    from = nl + 1;
  }
  int status = 0;
  for (int hop = 0; hop < 5; hop++) {
    if (esp_http_client_open(h, j->r.body.length()) != ESP_OK) break;
    if (j->r.body.length() && esp_http_client_write(h, j->r.body.c_str(), j->r.body.length()) < 0) break;
    if (esp_http_client_fetch_headers(h) < 0) break;
    status = esp_http_client_get_status_code(h);
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
      if (!j->r.follow) break;
      if (esp_http_client_set_redirection(h) != ESP_OK) break;
      esp_http_client_close(h);
      continue;
    }
    size_t cap = 0, n = 0;
    char* buf = nullptr;
    for (;;) {
      if (n >= j->r.maxBytes) break;
      if (cap - n < 1025) {
        cap = min(cap ? cap * 2 : (size_t)4096, j->r.maxBytes + 1025);
        char* more = (char*)ps_realloc(buf, cap);
        if (!more) break;
        buf = more;
      }
      int got = esp_http_client_read(h, buf + n, min<size_t>(1024, j->r.maxBytes - n));
      if (got <= 0) break;
      n += got;
    }
    if (buf) { buf[n] = 0; j->body.concat(buf, n); free(buf); }
    break;
  }
  esp_http_client_cleanup(h);
  return status;
}
static void fetchTask(void* a) {
  Job* j = (Job*)a;
  j->status = fetchOnce(j);
  j->finished = true;
  vTaskDelete(nullptr);
}
static void startJobs() {
  auto secure = [](Job* j) { return j->r.follow || !j->r.url.startsWith("http://"); };  // plain ones can be sent on to a secure page
  bool running = false;
  for (Job* j : jobs) if (j->begun && !j->finished && secure(j)) running = true;
  for (Job* j : jobs) {
    if (j->begun || j->finished) continue;
    if (!j->done) { j->finished = true; continue; }  // nobody waits for it any more
    const bool line = secure(j), late = millis() - j->at > 5000;
    if (line && running) continue;
    // What an app has just given back is free in a moment
    if (!late && heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < (line ? 60000 : 20000)) continue;
    if (xTaskCreatePinnedToCore(fetchTask, "fetch", 7168, j, 2, nullptr, 0) == pdPASS) j->begun = true, running |= line;
    else if (late) j->finished = true;
  }
}
bool fetch(const Request& r, Answer done, const void* owner) {
  if (jobs.size() >= 3) return false;
  Job* j = new Job;
  j->r = r;
  j->done = done;
  j->owner = owner;
  j->at = millis();
  jobs.push_back(j);
  startJobs();
  return true;
}
void cancel(const void* owner) { for (Job* j : jobs) if (j->owner == owner) j->done = nullptr; }

// ---------------------------------------------------------------- is the internet really there
// Hotels and the like answer everything with a page of their own until somebody logs in. Phones find out the same way: they ask an
// address that is there for this and always gives an empty answer.
static Outside behind = UNKNOWN;
static bool asking = false;
static uint32_t askAt = 0;
static void askAnew() { cancel(&askAt); asking = false; behind = UNKNOWN; askAt = millis(); }
Outside outside(uint32_t every) {
  if (!connected()) return UNKNOWN;
  if (asking || millis() - askAt < (behind == UNKNOWN ? 1500 : every)) return behind;
  Request r;
  r.url = "http://connectivitycheck.gstatic.com/generate_204";
  r.maxBytes = 200;
  r.timeoutMs = 6000;
  r.follow = false;
  askAt = millis();
  asking = fetch(r, [](int status, const String& body) {
    asking = false;
    askAt = millis();
    behind = status == 204 || (status == 200 && !body.length()) ? OPEN : (status >= 200 && status < 400) || status == 511 ? LOGIN : NOTHING;
  }, &askAt);
  return behind;
}

void poll() {
  nat::poll();
  if (guestNet) for (int i = 0; i < 3; i++) names.processNextRequest();
  if (stay() != needed) settle();
  pollScan();
  bool now = connected();
  if (now != wasConnected) {
    wasConnected = now;
    fresh();
    askAnew();
    if (now) { syncTime(); remember(); }
    JsonDocument d;
    d["event"] = "wifi";
    d["connected"] = now;
    if (now) d["ip"] = WiFi.localIP().toString();
    cmd::event(d);
  }
  makeRoom();
  const uint32_t wait = told ? 1500 : guestNet && tries > 2 ? 40000 : 15000;  // looking for it disturbs guests. After a no the other way comes at once
  if (!now && wantJoin() && !busyScan && !resting() && (!beganAt || millis() - beganAt > wait)) {
    apply();
    if (beganAt) WiFi.disconnect();
    begin();
  }
  if (awakeUntil && !busyScan && (int32_t)(awakeUntil - millis()) <= 0) { awakeUntil = 0; apply(); }
  startJobs();
  for (size_t i = 0; i < jobs.size(); i++) {
    Job* j = jobs[i];
    if (!j->finished) continue;
    jobs.erase(jobs.begin() + i);
    if (j->done) j->done(j->status, j->body);
    delete j;
    break;  // one per pass, the answer may have started another
  }
}
}  // namespace net

// ================================================================ Bluetooth
namespace bt {
static bool linkWants = false, linkUp = false, appHas = false, appShares = false;
bool on() { return linkUp || appHas; }
bool forLink() { return linkUp; }
static void up(const char* name) {
  net::sleepMode();
  NimBLEDevice::init(name);
  NimBLEDevice::setOwnAddrType(BLE_OWN_ADDR_PUBLIC);     // deinit() keeps the last app's choice
  NimBLEDevice::getScan()->setScanResponseTimeout(400);  // else a device that never answers shows up 10 s late
}
static void down() {
  NimBLEDevice::deinit(true);
  net::sleepMode();
}
static void linkOn() {
  linkUp = true;
  up("T-Kit");
  remote::bleStart();
}
static void linkOff() {
  remote::bleStop();
  linkUp = false;
  down();
}
void begin(const char* name) {
  if (linkUp) linkOff();
  appHas = true;
  appShares = false;
  up(name);
}
void share() {
  appShares = true;
  if (linkUp) return;
  appHas = true;
  up("T-Kit");
}
void end() {
  if (appShares && linkUp) NimBLEDevice::getScan()->stop();
  appShares = false;
  if (appHas) { appHas = false; down(); }
  if (linkWants && !linkUp) linkOn();
}
void linkWanted(bool want) {
  linkWants = want;
  if (want && !linkUp && !appHas) linkOn();
  if (!want && linkUp) { linkOff(); if (appShares) { appHas = true; up("T-Kit"); } }
}
}  // namespace bt
