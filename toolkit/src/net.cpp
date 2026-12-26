// Wi-Fi and Bluetooth, shared between the apps and the phone link, plus fetching from the web.
#include <NimBLEDevice.h>
#include <WiFi.h>
#include <esp_http_client.h>
#include <esp_sntp.h>
#include <esp_wifi.h>
#include "core_internal.h"

// The header of this name that the build finds first belongs to WiFiClientSecure and lacks this function.
extern "C" esp_err_t esp_crt_bundle_attach(void* conf);

namespace net {
static bool hotWanted = false, held = false, appOn = false, appJoin = false, wantQuick = false;
static bool busyScan = false, wasConnected = false;
static uint32_t beganAt = 0, scanAt = 0, awakeUntil = 0, foundMs = 0;
static uint8_t scanCh = 0, foundCh = 0;
static std::vector<Network> nets;

void sleepMode() { WiFi.setSleep(wantQuick && !bt::on() ? WIFI_PS_NONE : WIFI_PS_MIN_MODEM); }  // Bluetooth crashes without modem sleep
void quick(bool on) { wantQuick = on; if (WiFi.getMode() != WIFI_OFF) sleepMode(); }

static void apply() {
  bool sta = held || appOn || (int32_t)(awakeUntil - millis()) > 0;
  wifi_mode_t want = hotWanted ? (sta ? WIFI_AP_STA : WIFI_AP) : sta ? WIFI_STA : WIFI_OFF;
  if (WiFi.getMode() == want) return;
  WiFi.persistent(false);
  if (want == WIFI_OFF && sntp_enabled()) sntp_stop();
  WiFi.mode(want);
  if (want != WIFI_OFF) sleepMode();
}
static bool wantJoin() { return (held || appJoin) && settings.ssid.length(); }
static void begin() {
  beganAt = millis();
  WiFi.begin(settings.ssid.c_str(), settings.pass.c_str());
}

void on() {
  appOn = true;
  appJoin = false;
  apply();
  if (!held && !connected()) WiFi.disconnect();  // scans are refused while it is trying to join
}
bool connect() {
  if (!settings.ssid.length()) return false;
  appOn = appJoin = true;
  apply();
  if (!connected() && !busyScan && (!beganAt || millis() - beganAt > 12000)) begin();
  return true;
}
void join(const String& ssid, const String& pass) {
  settings.ssid = ssid;
  settings.pass = pass;
  saveSettings();
  if (WiFi.getMode() & WIFI_STA) WiFi.disconnect();
  beganAt = 0;
}
void forget() { join("", ""); }
bool connected() { return (WiFi.getMode() & WIFI_STA) && WiFi.status() == WL_CONNECTED; }
void off() {
  appOn = appJoin = false;
  if (!held && (WiFi.getMode() & WIFI_STA)) { WiFi.disconnect(); beganAt = 0; }
  if (!busyScan) awakeUntil = millis();
  apply();
}
void hold(bool on) {
  held = on;
  if (!on && !appJoin && (WiFi.getMode() & WIFI_STA)) { WiFi.disconnect(); beganAt = 0; }
  apply();
}
void setHotspot(bool on, const String& name, const String& pass) {
  if (!on && !hotWanted) return;
  hotWanted = on;
  if (!on) WiFi.softAPdisconnect(false);
  apply();
  if (on) WiFi.softAP(name.c_str(), pass.length() ? pass.c_str() : nullptr, 6, 0, 4);
}
void hotspot(const String& name, const String& pass) {
  remote::pause(true);
  setHotspot(true, name, pass);
}
void hotspotOff() {
  setHotspot(false);
  remote::pause(false);
}

bool timeValid() { return time(nullptr) > 1760000000; }
void syncTime() { configTzTime(settings.tz.c_str(), "pool.ntp.org", "time.google.com"); }

// ---------------------------------------------------------------- scanning
bool scan(uint8_t ch) {
  if (busyScan) return false;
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
  }
  cmd::reply(d);
}

// ---------------------------------------------------------------- fetching
struct Job {
  Request r;
  Answer done;
  const void* owner;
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
bool fetch(const Request& r, Answer done, const void* owner) {
  if (jobs.size() >= 3) return false;
  Job* j = new Job;
  j->r = r;
  j->done = done;
  j->owner = owner;
  jobs.push_back(j);
  if (xTaskCreatePinnedToCore(fetchTask, "fetch", 7168, j, 2, nullptr, 0) == pdPASS) return true;
  jobs.pop_back();
  delete j;
  return false;
}
void cancel(const void* owner) { for (Job* j : jobs) if (j->owner == owner) j->done = nullptr; }

void poll() {
  pollScan();
  bool now = connected();
  if (now != wasConnected) {
    wasConnected = now;
    if (now) syncTime();
    JsonDocument d;
    d["event"] = "wifi";
    d["connected"] = now;
    if (now) d["ip"] = WiFi.localIP().toString();
    cmd::event(d);
  }
  if (!now && wantJoin() && !busyScan && (!beganAt || millis() - beganAt > 15000)) {
    apply();
    if (beganAt) WiFi.disconnect();
    begin();
  }
  if (awakeUntil && !busyScan && (int32_t)(awakeUntil - millis()) <= 0) { awakeUntil = 0; apply(); }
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
