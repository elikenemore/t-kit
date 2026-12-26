// The phone link: a web page served by the device itself, over home Wi-Fi or its own hotspot, or the same commands over Bluetooth.
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <Update.h>
#include <WiFi.h>
#include <esp_ota_ops.h>
#include <lwip/sockets.h>
#include "core_internal.h"
#include "page.gen.h"  // made from web/ by paths.py before every build
#include "web.h"

namespace remote {
static Mode mode_ = OFF;
static char code_[8] = "";
static String hotName_, hotPass_;
static const char SITE_URL[] = "https://elikenemore.github.io/t-kit/app/";  // the same page for Bluetooth: browsers only allow that over https

// ---------------------------------------------------------------- access code
// Counted apart for the hotspot, or a guest who guesses would lock the owner out.
struct Tries {
  volatile int wrong = 0;
  volatile uint32_t at = 0;
  bool locked() {
    if (wrong < 5) return false;
    if (millis() - at < 60000) return true;
    wrong = 0;
    return false;
  }
  bool right(const char* c) {
    if (locked()) return false;
    if (!strcmp(c, code_)) { wrong = 0; return true; }
    if (++wrong >= 5) at = millis();
    return false;
  }
};
static Tries atHome, onHotspot, overBle;
static Tries& triesOf(int fd) { return web::fromHotspot(fd) ? onHotspot : atHome; }
static void greet(cmd::Client& c, bool good, Tries& t) {
  if (good) {
    JsonDocument d;
    d["ok"] = true;
    d["name"] = FW_NAME;
    d["version"] = FW_VERSION;
    String s;
    serializeJson(d, s);
    c.heard = true;
    c.heardAt = millis();
    c.line(">" + s);
    ui::toast("Phone connected", col::good);
    sfx::ok();
    noteActivity();
  } else {
    c.line(t.locked() ? ">{\"error\":\"Too many wrong codes. Wait a minute.\",\"code\":true}" : ">{\"error\":\"Wrong code\",\"code\":true}");
  }
}

// ---------------------------------------------------------------- web server
// It lives in web.cpp. Its task only moves bytes, every command runs in the main loop.
static QueueHandle_t inbox;
enum Kind : uint8_t { OPENED, CLOSED, TEXT };
struct Mail { int fd; Kind kind; char* text; };
static uint16_t gens[64];  // goes up when a socket number is used again
static volatile int updating_ = -1;
static volatile bool restartSoon = false;

static void post(int fd, Kind k, char* text = nullptr) {
  Mail m{fd, k, text};
  if (xQueueSend(inbox, &m, pdMS_TO_TICKS(500)) != pdTRUE) free(text);
}

struct Parcel { int fd; uint16_t gen; httpd_ws_type_t type; volatile int* pending; size_t len; uint8_t bytes[]; };
static void deliver(void* a) {
  Parcel* p = (Parcel*)a;
  httpd_handle_t server = web::server();
  if (gens[p->fd & 63] == p->gen && httpd_ws_get_fd_info(server, p->fd) == HTTPD_WS_CLIENT_WEBSOCKET) {
    httpd_ws_frame_t f = {};
    f.final = true;
    f.type = p->type;
    f.payload = p->bytes;
    f.len = p->len;
    if (httpd_ws_send_frame_async(server, p->fd, &f) != ESP_OK) httpd_sess_trigger_close(server, p->fd);
  }
  __atomic_sub_fetch(p->pending, 1, __ATOMIC_SEQ_CST);
  free(p);
}

struct WebClient : cmd::Client {
  int fd;
  uint16_t gen;
  bool in = false;
  uint32_t since = millis();
  volatile int* pending = (volatile int*)calloc(1, sizeof(int));  // outlives the client while parcels are on their way
  void send(httpd_ws_type_t type, const String& head, const uint8_t* p, size_t n) {
    if (*pending > 40) return;  // the phone stopped reading
    bool text = type == HTTPD_WS_TYPE_TEXT;
    size_t h = head.length() + (text ? 0 : 1);
    Parcel* q = (Parcel*)ps_malloc(sizeof(Parcel) + h + n);
    if (!q) return;
    q->fd = fd;
    q->gen = gen;
    q->type = type;
    q->pending = pending;
    q->len = h + n;
    memcpy(q->bytes, head.c_str(), head.length());
    if (!text) q->bytes[h - 1] = '\n';
    if (n) memcpy(q->bytes + h, p, n);
    __atomic_add_fetch(pending, 1, __ATOMIC_SEQ_CST);
    if (!web::server() || httpd_queue_work(web::server(), deliver, q) != ESP_OK) { __atomic_sub_fetch(pending, 1, __ATOMIC_SEQ_CST); free(q); }
  }
  void line(const String& s) override { send(HTTPD_WS_TYPE_TEXT, s, nullptr, 0); }
  void data(const String& head, const uint8_t* p, size_t n) override { send(HTTPD_WS_TYPE_BINARY, head, p, n); }
};
static std::vector<WebClient*> pages;

static int sendAll(httpd_handle_t, int fd, const char* b, size_t n, int flags) {
  for (size_t done = 0; done < n;) {
    int k = ::send(fd, b + done, n - done, flags);
    if (k <= 0) return HTTPD_SOCK_ERR_FAIL;
    done += k;
  }
  return n;
}
esp_err_t webSocket(httpd_req_t* r) {
  int fd = httpd_req_to_sockfd(r);
  if (r->method == HTTP_GET) {  // the handshake just finished
    httpd_sess_set_send_override(r->handle, fd, sendAll);
    int on = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    gens[fd & 63]++;
    post(fd, OPENED);
    return ESP_OK;
  }
  httpd_ws_frame_t f = {};
  if (httpd_ws_recv_frame(r, &f, 0) != ESP_OK || f.len > 4096) return ESP_FAIL;
  char* buf = (char*)malloc(f.len + 1);
  if (!buf) return ESP_FAIL;
  f.payload = (uint8_t*)buf;
  if (f.len && httpd_ws_recv_frame(r, &f, f.len) != ESP_OK) { free(buf); return ESP_FAIL; }
  buf[f.len] = 0;
  if (f.type == HTTPD_WS_TYPE_TEXT) post(fd, TEXT, buf);
  else free(buf);
  return ESP_OK;
}
void webClosed(int fd) {
  gens[fd & 63]++;
  post(fd, CLOSED);
}
static esp_err_t sendBlob(httpd_req_t* r, const char* type, const uint8_t* p, size_t n, bool gz) {
  httpd_resp_set_type(r, type);
  if (gz) httpd_resp_set_hdr(r, "Content-Encoding", "gzip");
  httpd_resp_set_hdr(r, "Cache-Control", "no-cache");
  return httpd_resp_send(r, (const char*)p, n);
}
esp_err_t webGet(httpd_req_t* r) {
  char host[48] = "";
  httpd_req_get_hdr_value_str(r, "Host", host, sizeof host);
  // Phones look for a sign-in page on a new network by asking for some known site. Answering with ours makes it pop up.
  // Whoever is on the hotspot already has its password, so the code can go along.
  bool ours = isdigit((uint8_t)host[0]) || !strncasecmp(host, "tkit.local", 10);
  if (!ours && mode_ == HOTSPOT && web::viaHotspot(r)) {
    char to[48];
    snprintf(to, sizeof to, "http://%s/#%s", net::HOTSPOT_IP, code_);
    httpd_resp_set_status(r, "302 Found");
    httpd_resp_set_hdr(r, "Location", to);
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_send(r, "T-Kit", 5);
  }
  if (!strncmp(r->uri, "/icon.png", 9)) return sendBlob(r, "image/png", ICON_PNG, sizeof ICON_PNG, false);
  if (!strncmp(r->uri, "/manifest", 9)) return sendBlob(r, "application/manifest+json", MANIFEST, sizeof MANIFEST, false);
  if (!strcmp(r->uri, "/") || !strncmp(r->uri, "/?", 2) || !strncmp(r->uri, "/index", 6)) return sendBlob(r, "text/html; charset=utf-8", PAGE_GZ, sizeof PAGE_GZ, true);
#ifdef HAS_CLAUDE_JS
  if (!strncmp(r->uri, "/claude.js", 10)) return sendBlob(r, "text/javascript; charset=utf-8", CLAUDE_GZ, sizeof CLAUDE_GZ, true);
#endif
#ifdef HAS_FLYOVER_JS
  if (!strncmp(r->uri, "/flyover.js", 11)) return sendBlob(r, "text/javascript; charset=utf-8", FLYOVER_GZ, sizeof FLYOVER_GZ, true);
  if (!strncmp(r->uri, "/flyover-core.js", 16)) return sendBlob(r, "text/javascript; charset=utf-8", FLYOVER_CORE_GZ, sizeof FLYOVER_CORE_GZ, true);
#endif
  httpd_resp_set_status(r, "404 Not Found");
  return httpd_resp_send(r, "Not here", 8);
}
static esp_err_t fail(httpd_req_t* r, const char* status, const char* why) {
  httpd_resp_set_status(r, status);
  httpd_resp_sendstr(r, why);
  return ESP_FAIL;  // closes it, the rest of the upload is not wanted
}
esp_err_t webUpdate(httpd_req_t* r) {
  char c[16] = "";
  httpd_req_get_hdr_value_str(r, "X-Code", c, sizeof c);
  if (!triesOf(httpd_req_to_sockfd(r)).right(c)) return fail(r, "403 Forbidden", "Wrong code");
  size_t total = r->content_len, done = 0;
  if (updating_ >= 0) return fail(r, "409 Conflict", "Already updating");
  if (total < 200000 || !Update.begin(total)) return fail(r, "400 Bad Request", "That is not a firmware file for this device");
  static uint8_t buf[4096];
  updating_ = 0;
  while (done < total) {
    int n = httpd_req_recv(r, (char*)buf, min(sizeof buf, total - done));
    if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
    if (n <= 0 || Update.write(buf, n) != (size_t)n) {
      Update.abort();
      updating_ = -1;
      return fail(r, "400 Bad Request", n <= 0 ? "The upload stopped" : "That is not a firmware file for this device");
    }
    done += n;
    updating_ = done * 100ULL / total;
  }
  if (!Update.end(true)) { updating_ = -1; return fail(r, "400 Bad Request", Update.errorString()); }
  httpd_resp_sendstr(r, "{\"ok\":true}");
  restartSoon = true;
  return ESP_OK;
}

static void drop(size_t i) {
  WebClient* c = pages[i];
  pages.erase(pages.begin() + i);
  if (c->in) cmd::remove(c);
  if (!*c->pending) free((void*)c->pending);  // else a few bytes are lost, which is better than a crash
  delete c;
}
static void readMail() {
  Mail m;
  for (int k = 0; k < 4 && xQueueReceive(inbox, &m, 0) == pdTRUE; k++) {
    int at = -1;
    for (size_t i = 0; i < pages.size(); i++) if (pages[i]->fd == m.fd) at = i;
    if (m.kind == CLOSED || m.kind == OPENED) {
      if (at >= 0) drop(at);
      if (m.kind == CLOSED) continue;
      auto* c = new WebClient;
      c->fd = m.fd;
      c->gen = gens[m.fd & 63];
      pages.push_back(c);
      continue;
    }
    if (at >= 0 && m.text) {
      WebClient* c = pages[at];
      if (c->in) cmd::run(*c, m.text);
      else if (!strncmp(m.text, "hello ", 6)) {
        Tries& t = triesOf(c->fd);
        c->in = t.right(m.text + 6);
        greet(*c, c->in, t);
        if (c->in) cmd::add(c);
      } else c->line(">{\"error\":\"Say hello first\",\"code\":true}");
    }
    free(m.text);
  }
}
static void serverOff() {
  for (auto* c : pages) web::hangUp(c->fd);  // the server may stay on for guests
  web::phone(false);
  Mail m;
  while (xQueueReceive(inbox, &m, 0) == pdTRUE) free(m.text);
  while (pages.size()) drop(0);
}

// ---------------------------------------------------------------- Bluetooth: a serial-style service
// To the phone: 'T' or 'B', length as 4 bytes (low first), then the bytes. From the phone: lines of text.
static const char UUID_SVC[] = "6e400001-b5a3-f393-e0a9-e50e24dcca9e", UUID_RX[] = "6e400002-b5a3-f393-e0a9-e50e24dcca9e", UUID_TX[] = "6e400003-b5a3-f393-e0a9-e50e24dcca9e";
static NimBLECharacteristic* tx = nullptr;
static QueueHandle_t bleOut = nullptr;
static volatile uint16_t bleConn = 0xFFFF;
static volatile int blePiece = 20;
static volatile bool bleClosing = false;
struct BleBlock { size_t len; uint8_t bytes[]; };

struct BleClient : cmd::Client {
  bool in = false;
  void send(char kind, const String& head, const uint8_t* p, size_t n) {
    if (bleConn == 0xFFFF || !bleOut) return;
    size_t h = head.length() + (kind == 'B'), len = h + n;
    auto* b = (BleBlock*)ps_malloc(sizeof(BleBlock) + 5 + len);
    if (!b) return;
    b->len = 5 + len;
    b->bytes[0] = kind;
    memcpy(b->bytes + 1, &len, 4);
    memcpy(b->bytes + 5, head.c_str(), head.length());
    if (kind == 'B') b->bytes[5 + h - 1] = '\n';
    if (n) memcpy(b->bytes + 5 + h, p, n);
    if (xQueueSend(bleOut, &b, 0) != pdTRUE) free(b);
  }
  void line(const String& s) override { send('T', s, nullptr, 0); }
  void data(const String& head, const uint8_t* p, size_t n) override { send('B', head, p, n); }
} static ble;

static void bleTask(void*) {
  BleBlock* b;
  for (;;) {
    if (xQueueReceive(bleOut, &b, portMAX_DELAY) != pdTRUE) continue;
    if (!b) break;  // told to stop
    for (size_t i = 0; i < b->len && bleConn != 0xFFFF && tx;) {
      size_t n = min<size_t>(blePiece, b->len - i);
      if (tx->notify(b->bytes + i, n, bleConn)) i += n;
      else vTaskDelay(pdMS_TO_TICKS(8));  // its buffers are full
    }
    free(b);
  }
  vQueueDelete(bleOut);
  bleOut = nullptr;
  vTaskDelete(nullptr);
}
struct BleEvents : NimBLEServerCallbacks, NimBLECharacteristicCallbacks {
  std::string part;
  void onConnect(NimBLEServer* s, NimBLEConnInfo& c) override {
    part.clear();
    blePiece = 20;
    bleConn = c.getConnHandle();
    s->updateConnParams(c.getConnHandle(), 12, 24, 0, 300);
  }
  void onDisconnect(NimBLEServer*, NimBLEConnInfo&, int) override {
    bleConn = 0xFFFF;
    post(-1, CLOSED);
    if (!bleClosing) NimBLEDevice::startAdvertising();
  }
  void onMTUChange(uint16_t mtu, NimBLEConnInfo&) override { blePiece = constrain(mtu - 3, 20, 495); }
  void onWrite(NimBLECharacteristic* ch, NimBLEConnInfo&) override {
    NimBLEAttValue v = ch->getValue();
    for (size_t i = 0; i < v.size(); i++) {
      char k = v.data()[i];
      if (k != '\n') { if (part.size() < 4000) part += k; continue; }
      post(-1, TEXT, strdup(part.c_str()));
      part.clear();
    }
  }
} static bleEvents;

void bleStart() {
  bleClosing = false;
  NimBLEDevice::setMTU(517);
  NimBLEDevice::setSecurityAuth(true, false, true);  // the first write makes the phone pair, which encrypts the link
  NimBLEServer* s = NimBLEDevice::createServer();
  s->setCallbacks(&bleEvents, false);
  NimBLEService* v = s->createService(UUID_SVC);
  tx = v->createCharacteristic(UUID_TX, NIMBLE_PROPERTY::NOTIFY);
  v->createCharacteristic(UUID_RX, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC, 512)->setCallbacks(&bleEvents);
  s->start();
  if (!bleOut) {
    bleOut = xQueueCreate(24, sizeof(BleBlock*));
    xTaskCreatePinnedToCore(bleTask, "bletx", 3584, nullptr, 3, nullptr, 0);
  }
  NimBLEAdvertising* a = NimBLEDevice::getAdvertising();
  a->addServiceUUID(UUID_SVC);
  a->setName("T-Kit");
  a->enableScanResponse(true);
  a->start();
}
void bleStop() {
  bleClosing = true;
  bleConn = 0xFFFF;
  tx = nullptr;
  if (ble.in) { ble.in = false; cmd::remove(&ble); }
  if (bleOut) {
    BleBlock* stop = nullptr;
    xQueueSend(bleOut, &stop, pdMS_TO_TICKS(200));
    for (int i = 0; i < 100 && bleOut; i++) delay(5);
  }
}
static void bleMail(Mail& m) {
  if (m.kind == CLOSED) { if (ble.in) cmd::remove(&ble); ble.in = false; return; }
  if (!m.text) return;
  if (ble.in) cmd::run(ble, m.text);
  else if (!strncmp(m.text, "hello ", 6)) {
    ble.in = overBle.right(m.text + 6);
    greet(ble, ble.in, overBle);
    if (ble.in) cmd::add(&ble);
  } else ble.line(">{\"error\":\"Say hello first\",\"code\":true}");
}

// ---------------------------------------------------------------- state
static DNSServer dns;
static bool mdnsUp = false;
static bool paused = false;
static uint32_t tryAt = 0, movedAt = 0;  // joining the home network on request of the phone page

static void remember() {
  Preferences p;
  if (!p.begin("tkit", false)) return;
  p.putUChar("link", mode_);
  p.putString("code", code_);
  p.putString("hotpass", hotPass_);
  p.end();
}
static void freshCode() { snprintf(code_, sizeof code_, "%06u", (unsigned)(esp_random() % 1000000)); }

static void start() {
  if (mode_ == HOTSPOT && net::guestsOn()) { paused = true; return; }  // guestsOff() starts it again
  net::quick(mode_ == HOME || mode_ == HOTSPOT);
  net::hold(mode_ == HOME);
  net::setHotspot(mode_ == HOTSPOT, hotName_, hotPass_);
  if (mode_ == HOTSPOT) { dns.setErrorReplyCode(DNSReplyCode::NoError); dns.start(53, "*", WiFi.softAPIP()); web::phone(true); }
  bt::linkWanted(mode_ == BLUETOOTH);
}
static void stop() {
  if (mdnsUp) { MDNS.end(); mdnsUp = false; }
  if (mode_ == HOTSPOT) dns.stop();
  serverOff();
  tryAt = movedAt = 0;
}

void begin() {
  inbox = xQueueCreate(24, sizeof(Mail));
  Preferences p;
  if (p.begin("tkit", true)) {
    mode_ = (Mode)min<uint8_t>(p.getUChar("link", OFF), BLUETOOTH);
    strlcpy(code_, p.getString("code", "").c_str(), sizeof code_);
    hotPass_ = p.getString("hotpass", "");
    p.end();
  }
  uint64_t mac = ESP.getEfuseMac();
  char n[16];
  snprintf(n, sizeof n, "T-Kit-%02X%02X", (uint8_t)(mac >> 32), (uint8_t)(mac >> 40));
  hotName_ = n;
  if (strlen(code_) != 6 || hotPass_.length() < 8) {
    freshCode();
    hotPass_ = "";
    for (int i = 0; i < 10; i++) hotPass_ += "abcdefghjkmnpqrstuvwxyz23456789"[esp_random() % 31];
    remember();
  }
  if (mode_ != OFF) start();
}
Mode mode() { return mode_; }
bool setMode(Mode m) {
  if (m == HOTSPOT && net::guestsOn()) { ui::toast(NO_HOTSPOT, col::warn, 3000); return false; }
  if (m == mode_) return true;
  delay(80);  // let the last answer out
  stop();
  mode_ = m;
  remember();
  paused = false;
  start();
  return true;
}
void pause(bool on) {
  if (on == paused) return;
  if (!on) { paused = false; start(); return; }
  delay(80);
  stop();
  paused = true;
  net::quick(false);
  net::hold(false);
  net::setHotspot(false);
  bt::linkWanted(false);
}
void newCode() {
  freshCode();
  remember();
  for (auto* c : pages) web::hangUp(c->fd);
  if (bleConn != 0xFFFF) NimBLEDevice::getServer()->disconnect(bleConn);
}
String host() {
  if (paused) return "";
  if (mode_ == HOME) return net::connected() ? WiFi.localIP().toString() : String();
  if (mode_ == HOTSPOT) return net::HOTSPOT_IP;
  return "";
}
String url() {
  if (mode_ == BLUETOOTH) return String(SITE_URL) + "#ble" + code_;
  String h = host();
  return h.length() ? "http://" + h + "/#" + code_ : String();
}
String code() { return code_; }
String hotName() { return hotName_; }
String hotPass() { return hotPass_; }
int guests() { return mode_ == HOTSPOT && !paused ? WiFi.softAPgetStationNum() : 0; }
int clients() {
  int n = ble.in;
  for (auto* c : pages) n += c->in;
  return n;
}
bool active() {
  if (ble.in && ble.here()) return true;
  for (auto* c : pages) if (c->in && c->here()) return true;
  return false;
}
int updating() { return updating_; }

void tryHome(const String& ssid, const String& pass) {
  delay(80);
  net::join(ssid, pass);
  if (mode_ != HOTSPOT || paused) return;  // joined when it is next needed
  net::hold(true);
  tryAt = millis();
}
static void pollTry() {
  if (!tryAt) return;
  JsonDocument d;
  d["event"] = "joined";
  if (!movedAt && net::connected()) {
    movedAt = millis();
    d["ip"] = WiFi.localIP().toString();
    d["url"] = "http://" + WiFi.localIP().toString() + "/#" + code_;
    cmd::event(d);
    ui::toast("On " + ui::ascii(settings.ssid), col::good, 3000);
  } else if (!movedAt && millis() - tryAt > 25000) {
    tryAt = 0;
    net::hold(false);
    d["error"] = "Could not join. Is the password right?";
    cmd::event(d);
    ui::toast("Could not join that network", col::bad, 3000);
  } else if (movedAt && millis() - movedAt > 25000) {  // time enough for the phone to read the new address
    setMode(HOME);
  }
}

void poll() {
  Mail m;
  while (xQueuePeek(inbox, &m, 0) == pdTRUE && m.fd < 0) { xQueueReceive(inbox, &m, 0); bleMail(m); free(m.text); }
  readMail();
  for (auto* c : pages) if (!c->in && millis() - c->since > 60000) { c->since = millis(); web::hangUp(c->fd); }
  if (paused) return;
  if (mode_ == HOTSPOT) dns.processNextRequest();
  if (mode_ == HOME) {
    bool now = net::connected();
    if (now) web::phone(true);
    if (now && !mdnsUp) { mdnsUp = MDNS.begin("tkit"); if (mdnsUp) MDNS.addService("http", "tcp", 80); }
    if (!now && mdnsUp) { MDNS.end(); mdnsUp = false; }
  }
  pollTry();
  static uint32_t doneAt = 0;
  if (restartSoon) { if (!doneAt) doneAt = millis(); if (millis() - doneAt > 1200) ESP.restart(); }
}
}  // namespace remote

// ---------------------------------------------------------------- safe updates
// A new firmware that arrived over Wi-Fi is on trial: if it crashes before the main loop approves it, the old one comes back.
extern "C" bool verifyRollbackLater() { return true; }
