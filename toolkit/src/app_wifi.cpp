// Wi-Fi: how good your own network is (strength, speed, lag), what is nearby and how far, which channel is free, and joining.
#include <WiFi.h>
#include <esp_wifi.h>
#include <lwip/dns.h>
#include <lwip/inet.h>
#include <lwip/sockets.h>
#include <lwip/tcpip.h>
#include "apps.h"
#include "extender.h"
#include "far.h"

namespace {
const char* authName(uint8_t a) {
  switch (a) {
    case WIFI_AUTH_OPEN: return "Open";
    case WIFI_AUTH_WEP: return "WEP (weak)";
    case WIFI_AUTH_WPA_PSK: return "WPA (old)";
    case WIFI_AUTH_WPA2_PSK: return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2";
    case WIFI_AUTH_WPA3_PSK: return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "With user name";
    case WIFI_AUTH_WPA3_ENT_192: return "Certificate";
    default: return "Other";
  }
}
int quality(float dbm) { return isnan(dbm) ? 0 : constrain((int)lroundf((dbm + 90) * 2), 0, 100); }  // -40 dBm and up is as good as it gets
const char* word(int q) { return q >= 70 ? "Very good" : q >= 45 ? "Good" : q >= 25 ? "Usable" : q >= 10 ? "Weak" : "Very weak"; }
uint16_t tint(int q) { return q >= 45 ? col::good : q >= 25 ? col::warn : col::bad; }

// Pings one or two addresses again and again, from its own task with one socket for both. (With two sessions of esp_ping
// each one receives the answers of the other too, and then waits for ever for one that got lost.)
struct Pings {
  struct Target { uint32_t ip = 0; volatile float last = NAN; volatile uint32_t count = 0; uint32_t taken = 0; } t[2];
  int n = 0, every = 500;
  volatile bool quit = false, alive = false;

  void start(int ms, IPAddress a, IPAddress b = IPAddress(0, 0, 0, 0)) {
    stop();
    t[0] = Target();
    t[1] = Target();
    t[0].ip = (uint32_t)a;
    t[1].ip = (uint32_t)b;
    n = t[1].ip ? 2 : 1;
    every = ms;
    quit = false;
    alive = true;
    if (xTaskCreatePinnedToCore([](void* p) { ((Pings*)p)->run(); }, "pings", 3072, this, 4, nullptr, 0) != pdPASS) alive = false;
  }
  void stop() {  // the task looks at quit every 20 ms
    quit = true;
    while (alive) delay(2);
  }
  bool take(int i, float& ms) {  // true = there is a new answer, NAN = it got lost
    if (t[i].count == t[i].taken) return false;
    t[i].taken = t[i].count;
    ms = t[i].last;
    return true;
  }
  void run() {
    struct Echo { uint8_t type = 8, code = 0; uint16_t sum = 0, id = 0, seq = 0; uint8_t pad[24] = {}; } e;
    uint8_t in[128];
    uint32_t sentAt[2] = {}, next = millis();  // sentAt in microseconds
    bool open[2] = {};
    uint16_t seqs[2] = {}, seq = 0;
    e.id = esp_random();
    int s = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    timeval wait{0, 20000};
    if (s >= 0) setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    while (s >= 0 && !quit) {
      for (int i = 0; i < n; i++) if (open[i] && micros() - sentAt[i] > 1000000) { open[i] = false; done(i, NAN); }
      if ((int32_t)(millis() - next) >= 0) {
        next = millis() + every;
        for (int i = 0; i < n; i++) {
          if (open[i]) continue;  // a slow one gets its full second
          e.seq = seqs[i] = ++seq;
          e.sum = 0;
          uint32_t sum = 0;
          for (size_t k = 0; k < sizeof e / 2; k++) { uint16_t w; memcpy(&w, (uint8_t*)&e + 2 * k, 2); sum += w; }
          while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
          e.sum = ~sum;
          sockaddr_in to{};
          to.sin_family = AF_INET;
          to.sin_addr.s_addr = t[i].ip;
          sentAt[i] = micros();
          open[i] = true;  // also if it can not be sent: that is a lost one
          sendto(s, &e, sizeof e, 0, (sockaddr*)&to, sizeof to);
        }
      }
      sockaddr_in from{};
      socklen_t fl = sizeof from;
      int len = recvfrom(s, in, sizeof in, 0, (sockaddr*)&from, &fl);
      uint32_t now = micros();
      int head = len > 0 ? (in[0] & 15) * 4 : 0;
      if (len < head + 8 || head < 20 || in[head] != 0) continue;
      for (int i = 0; i < n; i++)
        if (open[i] && from.sin_addr.s_addr == t[i].ip && !memcmp(in + head + 4, &e.id, 2) && !memcmp(in + head + 6, &seqs[i], 2)) { open[i] = false; done(i, (now - sentAt[i]) / 1000.0f); }
    }
    if (s >= 0) close(s);
    alive = false;
    vTaskDelete(nullptr);
  }
  void done(int i, float ms) { t[i].last = ms; t[i].count = t[i].count + 1; }
};

// Loads from a public speed test over several lines at once: one alone is held back by the small receive window of this chip.
struct Loader {
  static constexpr int LINES = 8;  // with 12 it was slower
  static constexpr uint32_t QUIET = 1600, WARM = 900, LONGEST = 8000, MOST = 14000000;  // ms, ms, ms, bytes
  enum State : uint8_t { IDLE, QUIETLY, LOADING, DONE, FAILED };
  volatile State state = IDLE;
  volatile bool quit = false, alive = false;
  volatile uint32_t bytes = 0;
  float mbps = 0;
  const char* why = "";
  char host[48];
  uint16_t port = 80;

  // The name is looked up without waiting inside the network code, so that quit works at any moment.
  static volatile uint32_t addr;
  static volatile int turn, answered;
  static void onName(const char*, const ip_addr_t* ip, void* a) {
    if ((int)(intptr_t)a != turn) return;
    addr = ip && IP_IS_V4(ip) ? ip_2_ip4(ip)->addr : 0;
    answered = turn;
  }
  static void lookUp(void* a) {
    ip_addr_t ip;
    err_t e = dns_gethostbyname(((Loader*)a)->host, &ip, onName, (void*)(intptr_t)turn);
    if (e != ERR_INPROGRESS) onName(nullptr, e == ERR_OK ? &ip : nullptr, (void*)(intptr_t)turn);
  }

  bool start(const String& from) {
    if (alive) return false;
    int colon = from.indexOf(':');
    strlcpy(host, from.length() ? from.substring(0, colon < 0 ? from.length() : colon).c_str() : "speed.cloudflare.com", sizeof host);
    port = colon > 0 ? from.substring(colon + 1).toInt() : 80;
    quit = false;
    bytes = 0;
    mbps = 0;
    why = "";
    turn = turn + 1;
    state = QUIETLY;
    alive = true;
    if (xTaskCreatePinnedToCore([](void* a) { ((Loader*)a)->run(); }, "speed", 4096, this, 3, nullptr, 0) == pdPASS) return true;
    alive = false;
    state = FAILED;
    why = "Not enough memory";
    return false;
  }
  void stop() {  // the task looks at quit every 20 ms
    quit = true;
    while (alive) delay(2);
    if (state != DONE) state = IDLE;
  }

  void run() {
    uint32_t t0 = millis();
    tcpip_callback(lookUp, this);
    while (!quit && (millis() - t0 < QUIET || (answered != turn && millis() - t0 < 6000))) delay(20);
    if (!quit) {
      if (answered != turn || !addr) why = "The Wi-Fi works, but there is no internet behind it";
      else load();
      state = *why || quit ? FAILED : DONE;
    }
    alive = false;
    vTaskDelete(nullptr);
  }
  void load() {
    struct Line { int s = -1; bool asked = false, checked = false; } l[LINES];
    uint8_t* buf = (uint8_t*)ps_malloc(6000);
    char ask[160];
    int len = snprintf(ask, sizeof ask, "GET /__down?bytes=2500000 HTTP/1.1\r\nHost: %s\r\nUser-Agent: T-Kit\r\nConnection: close\r\n\r\n", host);
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    to.sin_addr.s_addr = addr;
    uint32_t t0 = millis(), warmAt = 0, warmBytes = 0;
    int broken = 0;
    state = LOADING;
    if (!buf) why = "Not enough memory";
    while (!quit && !*why) {
      uint32_t now = millis();
      if (now - t0 > LONGEST || bytes > MOST) break;
      if (!bytes && now - t0 > 5000) why = "The test server does not answer";
      if (broken > 40) why = "The connection breaks again and again";
      if (!warmAt && bytes) warmAt = now + WARM;  // the first second only gets up to speed
      if (warmAt && !warmBytes && (int32_t)(now - warmAt) >= 0) { warmAt = now; warmBytes = bytes; }
      if (warmBytes && now - warmAt > 300) mbps = (bytes - warmBytes) * 8.0f / (now - warmAt) / 1000;
      fd_set in, out;
      FD_ZERO(&in);
      FD_ZERO(&out);
      int top = -1;
      for (Line& k : l) {
        if (k.s < 0) {
          k = Line();
          k.s = socket(AF_INET, SOCK_STREAM, 0);
          if (k.s < 0) continue;  // the phone page and web fetches may hold some
          fcntl(k.s, F_SETFL, fcntl(k.s, F_GETFL, 0) | O_NONBLOCK);
          if (connect(k.s, (sockaddr*)&to, sizeof to) < 0 && errno != EINPROGRESS) { close(k.s); k.s = -1; broken++; continue; }
        }
        FD_SET(k.s, k.asked ? &in : &out);
        top = max(top, k.s);
      }
      timeval wait{0, 20000};
      if (top < 0) { delay(20); continue; }
      if (select(top + 1, &in, &out, nullptr, &wait) <= 0) continue;
      for (Line& k : l) {
        if (k.s < 0) continue;
        bool over = false;
        if (!k.asked && FD_ISSET(k.s, &out)) {
          int err = 0;
          socklen_t n = sizeof err;
          getsockopt(k.s, SOL_SOCKET, SO_ERROR, &err, &n);
          k.asked = !err && send(k.s, ask, len, 0) == len;
          over = !k.asked;
          broken += over;
        } else if (k.asked && FD_ISSET(k.s, &in)) {
          int n = recv(k.s, buf, 6000, 0);
          if (n > 0 && !k.checked) {
            k.checked = true;
            if (n > 12 && memcmp(buf + 9, "200", 3)) why = buf[9] == '3' ? "This Wi-Fi wants you to log in on a web page first" : "The test server is busy, try again in a minute";
          }
          if (n > 0) bytes = bytes + n;
          else over = true;
          broken += n < 0;
        }
        if (over) { close(k.s); k.s = -1; }
      }
    }
    for (Line& k : l) if (k.s >= 0) close(k.s);
    free(buf);
    if (!*why && !quit && mbps <= 0) why = "The connection is too slow to measure";
  }
};
volatile uint32_t Loader::addr = 0;
volatile int Loader::turn = 0, Loader::answered = 0;

struct WifiApp : App {
  WifiApp() : App("wifi", "Wi-Fi", "Strength, speed, networks", Icon::Wifi, rgb(56, 189, 248)) {}
  enum Page : uint8_t { MENU, MINE_, SPEED, LAG, LIST, FINDER, CHANNELS, JOIN, SHARE, FORGET, HOWFAR, TUNE, LOGIN } page = MENU, want = MENU;
  static constexpr float TOP_SPEED = 16;    // the end of the gauge, Mbps
  static constexpr const char* FILE_ = "/wifi.json";

  ui::List menu, list, sure;
  ui::TextEntry entry;
  int demo = 0;

  // ---------------------------------------------------------------- the network it is on
  struct Mine { bool saved = false, on = false; String name, ip, gate; float dbm = NAN; int ch = 0; uint8_t auth = 0; } me;
  uint32_t lookAt = 0, waitFrom = 0;
  net::Outside behind = net::UNKNOWN;
  float needle = 0;
  static volatile uint8_t reason;           // why the last try ended, from the Wi-Fi task
  static volatile uint8_t wrong, missing;   // how often it was the password, and how often nobody was there
  wifi_event_id_t watching = 0;

  void look() {
    if (demo || millis() - lookAt < 400) return;
    lookAt = millis();
    me.saved = settings.ssid.length();
    me.name = ui::ascii(settings.ssid);
    me.on = net::connected();
    if (!me.on) { me.dbm = NAN; me.ip = me.gate = ""; me.ch = 0; return; }
    waitFrom = millis();
    float r = WiFi.RSSI();
    if (r < 0) me.dbm = isnan(me.dbm) ? r : me.dbm + (r - me.dbm) * 0.3f;
    me.ip = WiFi.localIP().toString();
    me.gate = WiFi.gatewayIP().toString();
    me.ch = WiFi.channel();
    if (!me.auth) { wifi_ap_record_t ap; if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) me.auth = ap.authmode; }
  }
  void watch() {
    if (watching) return;
    watching = WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t i) {
      uint8_t r = i.wifi_sta_disconnected.reason;
      reason = r;
      if (r == WIFI_REASON_802_1X_AUTH_FAILED || r == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT || r == WIFI_REASON_HANDSHAKE_TIMEOUT || r == WIFI_REASON_AUTH_FAIL || r == WIFI_REASON_MIC_FAILURE) wrong = wrong + 1;
      if (r == WIFI_REASON_NO_AP_FOUND) missing = missing + 1;
    }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  }
  void restartWatch() { reason = wrong = missing = 0; waitFrom = millis(); }

  // Power saving adds up to 300 ms to an answer, so it is off while lag is measured. Bluetooth needs it.
  bool saving = false;
  void quick(bool on) {
    if (on && !saving && !bt::on() && WiFi.getSleep() != WIFI_PS_NONE) { WiFi.setSleep(WIFI_PS_NONE); saving = true; }
    if (!on && saving) { saving = false; if (WiFi.getMode() != WIFI_OFF) WiFi.setSleep(WIFI_PS_MIN_MODEM); }
  }

  // ---------------------------------------------------------------- pages
  void go(Page p) {
    if (page == SPEED && p != SPEED) endSpeed();
    if (page == LAG && p != LAG) endLag();
    if (page == FINDER || page == MINE_) leds::off();
    page = p;
    noteActivity();
    if (demo) return;
    if (p == MINE_ || p == SPEED || p == LAG || p == SHARE) {
      if (!net::connected()) { restartWatch(); me.on = false; }
      net::connect();
    } else if (p != JOIN) net::on();
    if (p == LAG) { router.clear(); inet.clear(); }
    if (p == MENU) menuRows();
    if (p == FORGET) sure.sel = 0;
    lookAt = 0;
  }
  void show(Page p) {  // by command
    endDemo();
    if (isOpen(this)) go(p);
    else { want = p; openApp(id); }
  }
  void menuRows() {
    int s = menu.sel;
    menu.clear();
    menu.add("My network");
    menu.setIcon(Icon::Wifi);
    menu.add("Who is on it");
    menu.setIcon(Icon::Friends);
    menu.add("How far");
    menu.setIcon(Icon::Knob);
    menu.add("Speed test");
    menu.setIcon(Icon::Car);
    menu.add("Lag test");
    menu.setIcon(Icon::Clock);
    menu.add("Networks nearby");
    menu.setIcon(Icon::Radio);
    menu.add("Channels");
    menu.setIcon(Icon::Chart);
    if (settings.ssid.length() || demo) {
      menu.add("Forget my network", "", col::bad);
      menu.setIcon(Icon::Key);
    }
    menu.sel = min(s, (int)menu.items.size() - 1);
  }

  bool fromDevices = false;  // Back from the list of devices lands on its row
  void enter() override {
    demo = 0;
    menu.sel = fromDevices ? 1 : 0;
    fromDevices = false;
    sure.clear();
    sure.add("No, keep it");
    sure.add("Yes, forget it", "", col::bad);
    near_.clear();
    rows.clear();
    list.clear();
    me = Mine();
    curAt = 0;
    trying = false;
    loadPast();
    watch();
    readAt = net::foundOn() ? net::foundAt() : 0;
    page = MENU;
    Page p = want;
    want = MENU;
    go(p);
    if (net::foundAt() && !net::foundOn()) absorb();
    if (p == MENU || p == LIST || p == CHANNELS || p == HOWFAR) net::scan();
  }
  void exit() override {
    endDemo();
    endSpeed();
    endLag();
    giveUp();
    entry = ui::TextEntry();
    askName = askUser = askPass = false;
    typed = typedUser = "";
    if (watching) WiFi.removeEvent(watching);
    watching = 0;
    std::vector<Near>().swap(near_);
    std::vector<Row>().swap(rows);
    std::vector<Past>().swap(past);
    list.clear();
    leds::off();
    net::off();
  }
  bool keepAwake() override { return !demo && (page == FINDER || page == LAG || trying || (page == SPEED && loader.alive)); }

  // ---------------------------------------------------------------- networks nearby
  struct Near { net::Network n; uint8_t missed = 0; float calm = NAN, fresh = 0; };  // calm, fresh: for the radar
  struct Row { String ssid; net::Network best; int count; };
  std::vector<Near> near_;
  std::vector<Row> rows;
  uint32_t readAt = 0;
  int hidden = 0;

  void absorb() {
    readAt = net::foundAt();
    for (auto& k : near_) k.missed++;
    for (auto& e : net::found()) {
      auto it = std::find_if(near_.begin(), near_.end(), [&](const Near& k) { return !memcmp(k.n.mac, e.mac, 6); });
      if (it == near_.end()) { if (near_.size() < 90) near_.push_back({e}); continue; }
      int r = it->n.rssi;
      it->n = e;
      it->n.rssi = (r + e.rssi) / 2;  // calmer bars
      it->missed = 0;
    }
    near_.erase(std::remove_if(near_.begin(), near_.end(), [](const Near& k) { return k.missed > 3; }), near_.end());  // a scan easily misses one
    makeRows();
    byDistance();
  }
  // One row for each name. While you are choosing, rows stay where they are and new ones come at the end.
  void makeRows() {
    std::vector<Row> now;
    hidden = 0;
    for (auto& k : near_) {
      if (!k.n.ssid.length()) { hidden++; continue; }
      auto it = std::find_if(now.begin(), now.end(), [&](const Row& r) { return r.ssid == k.n.ssid; });
      if (it == now.end()) now.push_back({k.n.ssid, k.n, 1});
      else { it->count++; if (k.n.rssi > it->best.rssi) it->best = k.n; }
    }
    std::sort(now.begin(), now.end(), [](const Row& a, const Row& b) { return a.best.rssi > b.best.rssi; });
    if (list.sel > 0) {
      auto was = [&](const Row& r) { int i = 0; for (; i < (int)rows.size(); i++) if (rows[i].ssid == r.ssid) break; return i; };
      std::stable_sort(now.begin(), now.end(), [&](const Row& a, const Row& b) { return was(a) < was(b); });
    }
    String keep = list.sel < (int)rows.size() ? rows[list.sel].ssid : String();
    int s = list.sel;
    bool last = s && s >= (int)rows.size();
    rows.swap(now);
    list.clear();
    for (auto& r : rows) {
      bool mine = r.ssid == settings.ssid || (demo && r.ssid == me.name);
      list.addSignal(ui::ascii(r.ssid), (mine ? String("yours") : "ch " + String(r.best.ch)) + ", " + away(r.best.rssi), r.best.rssi, !r.best.open, mine ? color : col::text);
    }
    list.add("Not in the list?", "only 2.4 GHz shows", col::dim);
    list.sel = last ? rows.size() : min(s, (int)rows.size());
    if (keep.length()) for (size_t i = 0; i < rows.size(); i++) if (rows[i].ssid == keep) list.sel = i;
  }

  // ---------------------------------------------------------------- how far each one is, about
  static constexpr const char* FAR_ = "/far.json";
  float near1m = NAN;       // what is heard 1 m from a router. NAN = not read yet
  bool tuned = false;       // it was set up at the owner's router
  uint8_t pick[6] = {};
  int pickAt = 0;
  uint32_t turnedAt = 0;    // 0 = the knob was not used yet
  Page from = LIST;         // where the finder was opened
  float heard[5];           // the last readings while setting it up
  int heardN = 0;
  uint32_t heardAt = 0;
  net::Network router1{};   // and whose they are

  float at1m() {
    if (isnan(near1m)) {
      JsonDocument d;
      const float v = store::load(FAR_, d) ? d["at1m"] | 0.0f : 0;
      tuned = v < -10 && v > -70;
      near1m = tuned ? v : dist::WIFI_1M;
    }
    return near1m;
  }
  float feet(float dbm) { return dist::feet(dbm, at1m(), dist::WIFI_FADE); }
  String away(float dbm) { return String(dist::words(feet(dbm))); }
  bool tune(float v) {  // NAN = back to the usual
    JsonDocument d;
    d.to<JsonObject>();
    if (!isnan(v)) d["at1m"] = roundf(v * 10) / 10;
    const bool ok = store::save(FAR_, d);
    near1m = NAN;
    if (!near_.empty()) makeRows();
    return ok;
  }
  static uint32_t angle(const uint8_t* mac) {  // the key for ui::radar: always the same one, and never straight down where the feet are written
    uint32_t h = 2166136261u;
    for (int i = 0; i < 6; i++) h = (h ^ mac[i]) * 16777619u;
    while (fabsf((h * 2654435761u >> 16) / 65536.0f - 0.5f) < 0.09f) h = h * 1664525u + 1013904223u;
    return h;
  }
  void choose(int i) { pickAt = i; memcpy(pick, near_[i].n.mac, 6); }
  int spot() {  // where the picked one is now. If it is gone, its neighbour takes over
    for (size_t i = 0; i < near_.size(); i++) if (!memcmp(near_[i].n.mac, pick, 6)) return pickAt = i;
    if (near_.empty()) return 0;
    choose(constrain(pickAt, 0, (int)near_.size() - 1));
    return pickAt;
  }
  void byDistance() {  // nearest first, but nothing moves while someone turns the knob
    if (turnedAt && millis() - turnedAt < 4000) return;
    std::stable_sort(near_.begin(), near_.end(), [](const Near& a, const Near& b) { return a.n.rssi > b.n.rssi; });
    if (!turnedAt && !near_.empty() && near_[0].n.rssi > near_[spot()].n.rssi + 4) choose(0);
  }
  void fromNearest() { turnedAt = 0; byDistance(); if (!near_.empty()) choose(0); }
  void farLoop(const Input& in) {
    if (!near_.empty()) {
      const int i = spot(), to = constrain(i + in.turn, 0, (int)near_.size() - 1);
      if (in.turn) turnedAt = millis() | 1;
      if (to != i) { sfx::tick(); choose(to); }
      if (in.click) { from = HOWFAR; find(near_[to].n); return; }
      if (in.hold) { heardN = 0; router1 = net::Network{}; go(TUNE); return; }
    }
    if (!demo && !net::scanning() && millis() - net::foundAt() > 3000) net::scan();
  }
  // Every home and every router differs a bit: one reading at a known distance makes the rest fit better.
  void tuneLoop(const Input& in) {
    if (demo) return;
    if (net::foundAt() != readAt) {
      if (!net::foundOn()) absorb();
      readAt = net::foundAt();
      const net::Network* best = nullptr;
      for (auto& e : net::found()) if (settings.ssid.length() ? ours(e) : !memcmp(e.mac, pick, 6)) if (!best || e.rssi > best->rssi) best = &e;
      if (best) {
        if (memcmp(best->mac, router1.mac, 6)) heardN = 0;
        router1 = *best;
        heard[heardN++ % 5] = best->rssi;
        heardAt = millis();
      } else if (millis() - heardAt > 6000) heardN = 0;
    }
    // Only its own channel is quick. As long as it is weak, another box of the same network may be the near one.
    if (!net::scanning()) net::scan(heardN && router1.rssi > -60 ? router1.ch : 0);
    if (in.hold && tuned) { tune(NAN); ui::toast("Back to the usual values", color); }
    if (!in.click) return;
    if (heardN < 3) { ui::toast("One moment, still listening", col::warn); return; }
    float v[5];
    const int n = min(heardN, 5);
    std::copy(heard, heard + n, v);
    std::sort(v, v + n);
    if (v[n / 2] < -62) { sfx::err(); ui::toast("Too weak. Go closer to the router", col::warn, 2600); return; }
    if (!tune(dist::at1m(v[n / 2], 3, dist::WIFI_FADE))) { sfx::err(); ui::toast("Could not save it", col::bad); return; }
    sfx::ok();
    ui::toast("Set. The distances fit your router now");
    go(HOWFAR);
  }

  // ---------------------------------------------------------------- finding one
  net::Network target{};
  ui::Trace trace;
  float dbm = NAN, calmDbm = NAN;
  uint32_t seenAt = 0, beepAt = 0;
  bool quiet = false;

  void find(const net::Network& n) {
    target = n;
    dbm = calmDbm = n.rssi;
    seenAt = millis();
    trace.clear();
    go(FINDER);
  }
  std::vector<net::Network> senders() const {  // all with the name of the target, strongest first
    std::vector<net::Network> v;
    for (auto& k : near_) if (k.n.ssid.length() ? k.n.ssid == target.ssid : !memcmp(k.n.mac, target.mac, 6)) v.push_back(k.n);
    std::sort(v.begin(), v.end(), [](const net::Network& a, const net::Network& b) { return a.rssi > b.rssi; });
    return v;
  }
  void finderLoop(const Input& in) {
    if (in.turn && !demo) {
      auto v = senders();
      int i = 0;
      while (i < (int)v.size() && memcmp(v[i].mac, target.mac, 6)) i++;
      if (v.size() > 1) { sfx::tick(); find(v[((i + (in.turn > 0 ? 1 : -1)) % (int)v.size() + v.size()) % v.size()]); return; }
    }
    if (in.hold) { quiet = !quiet; ui::toast(quiet ? "Quiet" : "It beeps faster when you get closer", color); }
    if (in.click) { if (demo || target.ssid.length()) ask(target); else { askName = true; nameAuth = target.auth; } return; }
    if (!demo) {
      if (net::foundAt() != readAt) {
        readAt = net::foundAt();
        float r = NAN;
        for (auto& e : net::found()) if (!memcmp(e.mac, target.mac, 6)) r = e.rssi;
        if (!isnan(r)) { dbm = r; seenAt = millis(); }
        else if (millis() - seenAt > 4000) dbm = NAN;
        trace.push(r);
      }
      if (!net::scanning()) net::scan(target.ch);
    }
    if (!quiet && !demo && !isnan(dbm) && millis() - beepAt > (uint32_t)constrain(-dbm * 18 - 500, 90, 1400)) { beepAt = millis(); sfx::tone(700 + (dbm + 100) * 14, 25, 0.35f); }
    ring(quality(dbm), color);
  }
  void ring(int q, uint16_t c) {  // the LEDs as a round bar
    for (int i = 0; i < LED_COUNT; i++) {
      float f = constrain(q / 100.0f * LED_COUNT - i, 0.0f, 1.0f) * 0.7f;
      leds::set(i, (c >> 11 << 3) * f, ((c >> 5 & 63) << 2) * f, ((c & 31) << 3) * f);
    }
    leds::show();
  }

  // ---------------------------------------------------------------- joining. A network is kept only once it has worked
  bool trying = false, byCommand = false, askName = false, askUser = false, askPass = false;
  String tryName, tryPass, tryUser, oldName, oldPass, oldUser, typed, typedUser;
  uint8_t tryAuth = 0, nameAuth = 0;  // nameAuth: of a hidden one, whose name is asked for
  uint32_t tryAt = 0;
  const char* failed = "";

  void ask(const net::Network& n) {
    if (demo) { endDemo(); go(MENU); return; }
    tryAuth = n.auth;
    tryName = n.ssid;
    if (n.auth == WIFI_AUTH_WPA3_ENT_192) { ui::toast("It wants a certificate. T-Kit can't do that", col::warn, 2600); return; }
    typed = n.ssid == settings.ssid ? settings.pass : net::passOf(n.ssid);
    typedUser = n.ssid == settings.ssid ? settings.user : net::userOf(n.ssid);
    if (n.ssid == settings.ssid && net::connected()) { ui::toast("You are on it already", color); go(MINE_); }
    else if (n.open) startJoin(n.ssid, "");
    else if (login() && net::userOf(n.ssid).length()) startJoin(n.ssid, net::passOf(n.ssid), net::userOf(n.ssid));  // was here before
    else if (login()) go(LOGIN);
    else if (net::passOf(n.ssid).length()) startJoin(n.ssid, typed);
    else askPass = true;
  }
  bool login() const { return tryAuth == WIFI_AUTH_WPA2_ENTERPRISE; }  // wants a user name and a password
  void questions() {  // opened from here, never from inside an answer
    if (entry.active()) return;
    if (askName) {
      askName = false;
      entry.open("Network name", "", 32, [this](const String& s) {
        if (!s.length()) return;
        tryName = s;
        tryAuth = nameAuth;
        typed = typedUser = "";
        if (tryAuth == WIFI_AUTH_WPA3_ENT_192) ui::toast("It wants a certificate. T-Kit can't do that", col::warn, 2600);
        else if (login()) go(LOGIN);
        else askPass = true;
      });
    } else if (askUser) {
      askUser = false;
      entry.open("User name for " + ui::ascii(tryName), typedUser, 64, [this](String s) {
        s.trim();
        if (!s.length()) return;
        typedUser = s;
        askPass = true;
      });
    } else if (askPass) {
      askPass = false;
      entry.open("Password for " + ui::ascii(tryName), typed, login() ? 64 : 63, [this](const String& s) {
        typed = s;
        if (login()) { if (s.length()) startJoin(tryName, s, typedUser); else ui::toast("This one needs a password", col::warn); return; }
        if (tryAuth != WIFI_AUTH_WEP && s.length() && s.length() < 8) { ui::toast("A Wi-Fi password has 8 characters or more", col::warn, 2600); askPass = true; return; }
        startJoin(tryName, s);
      });
    }
  }
  void startJoin(const String& ssid, const String& pass, const String& user = "", bool cmd = false) {
    if (!trying) { oldName = settings.ssid; oldPass = settings.pass; oldUser = settings.user; }
    trying = true;
    byCommand = cmd;
    tryName = ssid;
    tryPass = pass;
    tryUser = user;
    failed = "";
    go(JOIN);
    net::join(ssid, pass, user);
    restartWatch();
    net::connect();
    tryAt = millis();
    me.auth = 0;
  }
  void giveUp() {  // back to the network that worked before
    if (!trying) return;
    trying = false;
    if (settings.ssid != oldName || settings.pass != oldPass || settings.user != oldUser) {
      net::join(oldName, oldPass, oldUser);
      if (oldName.length()) ui::toast("Still set to " + ui::ascii(oldName), color);
    }
    tryPass = oldPass = typed = typedUser = "";
  }
  void joinLoop(const Input& in) {
    if (demo) { if (in.any()) { endDemo(); go(MENU); } return; }
    if (*failed) {
      if (in.click && login()) { typed = tryPass; typedUser = tryUser; askUser = true; }
      else if (in.click) { if (tryPass.length() || tryAuth != WIFI_AUTH_OPEN) { typed = tryPass; askPass = true; } else startJoin(tryName, tryPass); }
      return;
    }
    uint32_t t = millis() - tryAt;
    if (t > 600 && net::connected() && WiFi.SSID() == tryName) {
      trying = false;
      tryPass = oldPass = typed = typedUser = "";
      sfx::ok();
      ui::toast("You are on " + ui::ascii(tryName));
      if (byCommand) joined("");
      if (!net::timeValid()) net::syncTime();
      go(MINE_);
      return;
    }
    if (login()) {  // it is tried in two ways, see net.cpp
      if (net::refused()) failed = "It refused the user name or password";
      else if (missing >= 2) failed = "It is not in reach any more";
      else if (t > 40000) failed = wrong ? "It refused the user name or password" : "It did not finish the login. Closer may help";
    } else if (wrong >= 2) failed = "The password looks wrong";
    else if (missing >= 2) failed = "It is not in reach any more";
    else if (t > 22000) failed = wrong ? "The password looks wrong" : "It does not answer. Closer may help";
    if (!*failed) return;
    sfx::err();
    net::on();  // stops trying
    if (byCommand) { joined(failed); giveUp(); go(MENU); }
  }
  void joined(const char* why) {
    JsonDocument d;
    d["event"] = "wifi";
    d["joined"] = !*why;
    d["name"] = ui::ascii(tryName);
    if (*why) { d["why"] = why; d["kept"] = ui::ascii(oldName); }
    else d["address"] = WiFi.localIP().toString();
    cmd::event(d);
  }

  // ---------------------------------------------------------------- speed
  struct Past { uint32_t t; float mbps; int calm, busy; };
  std::vector<Past> past;
  Loader loader;
  Pings pings;
  ui::Trace flow;
  float live = 0, top = 0, calmSum = 0, busySum = 0;
  int calmN = 0, busyN = 0;
  uint32_t flowAt = 0, sizes[10] = {};
  int flowN = 0;
  bool wantTest = false, testBy = false, told = true;
  String server;
  Past result{};
  int calm() const { return calmN ? lroundf(calmSum / calmN) : -1; }
  int busy_() const { return busyN ? lroundf(busySum / busyN) : -1; }

  void loadPast() {
    past.clear();
    JsonDocument d;
    if (!store::load(FILE_, d)) return;
    for (JsonVariant v : d["speed"].as<JsonArray>()) if (past.size() < 12) past.push_back({v["t"] | 0u, v["mbps"] | 0.0f, v["calm"] | -1, v["busy"] | -1});
  }
  void savePast() {
    while (past.size() > 12) past.erase(past.begin());
    JsonDocument d;
    JsonArray a = d["speed"].to<JsonArray>();
    for (auto& p : past) { JsonObject o = a.add<JsonObject>(); o["t"] = p.t; o["mbps"] = roundf(p.mbps * 10) / 10; o["calm"] = p.calm; o["busy"] = p.busy; }
    store::save(FILE_, d);
  }
  void startSpeed() {
    wantTest = false;
    told = false;
    result = Past{};
    live = top = calmSum = busySum = 0;
    calmN = busyN = flowN = 0;
    flow.clear();
    quick(true);
    pings.start(250, IPAddress(1, 1, 1, 1));
    loader.start(server);
  }
  void endSpeed() {
    wantTest = false;
    if (testBy) tellSpeed("it was stopped");
    loader.stop();
    pings.stop();
    quick(false);
    loader.state = Loader::IDLE;
    result = Past{};
    told = true;
    leds::off();
  }
  void speedLoop(const Input& in) {
    if (demo) return;
    if (in.click) {
      if (loader.alive || wantTest) { endSpeed(); return; }
      if (me.on) { server = ""; testBy = false; startSpeed(); }
      else if (!me.saved) { go(LIST); return; }
      return;
    }
    if (wantTest && me.on) startSpeed();
    if (wantTest && millis() - waitFrom > 20000) { wantTest = false; if (testBy) tellSpeed("It could not join " + me.name); }
    float ms;
    if (pings.take(0, ms) && !isnan(ms)) {
      if (loader.state == Loader::QUIETLY) { if (pings.t[0].taken > 1) { calmSum += ms; calmN++; } }  // the first one also looks up the router
      else if (loader.state == Loader::LOADING && loader.bytes > 100000) { busySum += ms; busyN++; }
    }
    if (loader.state == Loader::LOADING && millis() - flowAt >= 100) {
      flowAt = millis();
      uint32_t b = loader.bytes;
      int n = min(flowN, 10);
      live = n ? (b - sizes[(flowN - n) % 10]) * 8.0f / (n * 100) / 1000 : 0;
      sizes[flowN++ % 10] = b;
      top = max(top, live);
      flow.push(live);
      ring(100 * scale(live), color);
    }
    if (told || loader.alive) return;
    told = true;
    pings.stop();
    quick(false);
    leds::off();
    noteActivity();
    if (loader.state == Loader::DONE) {
      result = {(uint32_t)(net::timeValid() ? time(nullptr) : 0), loader.mbps, calm(), busy_()};
      if (!server.length()) { past.push_back(result); savePast(); }
      sfx::ok();
    } else sfx::err();
    if (testBy) tellSpeed(loader.why);
  }
  void tellSpeed(const String& why) {
    testBy = false;
    JsonDocument d;
    d["event"] = "wifi";
    JsonObject o = d["speed"].to<JsonObject>();
    if (why.length()) o["error"] = why;
    else {
      o["mbps"] = roundf(result.mbps * 10) / 10;
      o["delayMs"] = result.calm;
      o["delayWhileBusyMs"] = result.busy;
      o["loadedKB"] = loader.bytes / 1024;
      o["means"] = enough(result.mbps);
      o["note"] = "this is what this small device gets. A phone on the same Wi-Fi can get far more";
    }
    cmd::event(d);
  }
  static float scale(float mbps) { return constrain(sqrtf(max(mbps, 0.0f) / TOP_SPEED), 0.0f, 1.0f); }
  static const char* enough(float m) {
    return m < 1 ? "Slow. Fine for messages, not for video." : m < 4 ? "Enough for music and web pages. A phone may get more." : "Enough for HD video. A phone gets more than this small chip.";
  }

  // ---------------------------------------------------------------- lag
  ui::Trace router, inet;
  bool pinging = false;
  uint32_t lagUntil = 0;
  struct Lag { int n = 0, lost = 0; float mid = NAN, worst = 0; };
  static Lag sum(const ui::Trace& t) {  // over the last 15 seconds
    Lag s;
    float v[30];
    int k = 0;
    for (int i = max(0, t.n - 30); i < t.n; i++) { float x = t.at(i); s.n++; if (isnan(x)) s.lost++; else { v[k++] = x; s.worst = max(s.worst, x); } }
    if (k) { std::sort(v, v + k); s.mid = v[k / 2]; }
    return s;
  }
  void endLag() {
    if (page == LAG) pings.stop();
    pinging = false;
    lagUntil = 0;
    quick(false);
    leds::off();
  }
  void lagLoop(const Input& in) {
    if (demo) return;
    if (in.click) { if (!me.saved) { go(LIST); return; } router.clear(); inet.clear(); sfx::tick(); }
    if (me.on && !pinging) {
      pinging = true;
      quick(true);
      pings.start(500, WiFi.gatewayIP(), IPAddress(1, 1, 1, 1));
    } else if (!me.on && pinging) { pings.stop(); pinging = false; }
    float ms;
    if (pinging && pings.take(0, ms) && pings.t[0].taken > 1) router.push(ms);  // the first one also has to find the way
    if (pinging && pings.take(1, ms) && pings.t[1].taken > 1) inet.push(ms);
    if (pinging && router.n > 5) { uint16_t c; verdict(c); leds::fill565(c, 40); leds::show(); }
    if (lagUntil && (int32_t)(millis() - lagUntil) >= 0) {
      lagUntil = 0;
      JsonDocument d;
      d["event"] = "wifi";
      JsonObject o = d["lag"].to<JsonObject>();
      if (!me.on) o["error"] = "it could not join " + me.name;
      else {
        auto put = [&](const char* k, const ui::Trace& t) { Lag s = sum(t); JsonObject x = o[k].to<JsonObject>(); if (!isnan(s.mid)) { x["ms"] = (int)s.mid; x["worst"] = (int)s.worst; } x["sent"] = s.n; x["lost"] = s.lost; };
        put("router", router);
        put("internet", inet);
        uint16_t c;
        o["means"] = verdict(c);
      }
      cmd::event(d);
    }
  }
  String verdict(uint16_t& c) const {
    Lag r = sum(router), w = sum(inet);
    c = color;
    if (min(r.n, w.n) < 5) return "Measuring. Give it a few seconds.";
    bool rDead = isnan(r.mid), wDead = isnan(w.mid);
    c = col::bad;
    if (rDead && wDead) return "Nothing comes back. Move closer to the router, or restart it.";
    if (wDead) return "The Wi-Fi is fine, but there is no internet behind it. Restart the router.";
    if (!rDead && r.lost * 8 > r.n) return "The Wi-Fi is the weak part: messages get lost on the way to the router.";
    if (!rDead && r.mid > 40) return "The Wi-Fi is the slow part. Move closer, or try another channel.";
    if (w.lost * 8 > w.n) return "The Wi-Fi is fine. The internet loses messages: not your fault.";
    c = col::warn;
    if (w.mid - (rDead ? 0 : r.mid) > 90) return "The Wi-Fi is fine. The internet is slow to answer right now.";
    if (w.worst > 250 && w.worst > 5 * w.mid) return "Quick most of the time, with hiccups. Games and calls may stutter.";
    c = col::good;
    if (rDead) return "The internet answers quickly. This router just ignores the test.";
    return "Both answer quickly. If something is slow, it is that site or app.";
  }

  // ---------------------------------------------------------------- channels
  int cur = 6;
  uint32_t curAt = 0;  // 0 = not turned yet
  bool ours(const net::Network& n) const { return demo ? n.ssid == me.name : settings.ssid.length() && n.ssid == settings.ssid; }
  int ownChannel() const {
    if (me.on && me.ch) return me.ch;
    int ch = 0, best = -200;
    for (auto& k : near_) if (ours(k.n) && k.n.rssi > best) { best = k.n.rssi; ch = k.n.ch; }
    return ch;
  }
  float crowd(int ch) const {  // how much signal of other networks lands on it
    float s = 0;
    for (auto& k : near_) { int d = abs(k.n.ch - ch); if (d < 5 && !ours(k.n)) s += powf(10, (k.n.rssi + 90) / 30.0f) * (5 - d) / 5; }
    return s;
  }
  static const char* crowdWord(float c) { return c < 4 ? "clear" : c < 16 ? "fairly clear" : c < 45 ? "busy" : "very busy"; }
  static uint16_t crowdTint(float c) { return c < 16 ? col::good : c < 45 ? col::warn : col::bad; }
  int clearest() const {  // only 1, 6 and 11 do not touch each other
    int best = 1;
    for (int c : {6, 11}) if (crowd(c) < crowd(best)) best = c;
    return best;
  }
  String advice() const {
    int best = clearest(), own = ownChannel();
    if (!own) return "Channel " + String(best) + " is the clearest";
    if (own == best || crowd(own) < crowd(best) * 1.4f + 3) return "Yours is on " + String(own) + ", a good place";
    return "Yours is on " + String(own) + ". Channel " + String(best) + " is clearer";
  }
  void channelsLoop(const Input& in) {
    if (in.turn) {
      if (!curAt) cur = clearest();
      cur = constrain(cur + in.turn, 1, 13);
      curAt = millis();
      sfx::tick();
    }
    if (demo) return;
    if (in.click && !net::scanning()) { net::scan(); ui::toast("Looking again", color, 900); }
    else if (!net::scanning() && millis() - net::foundAt() > 5000) net::scan();
  }

  // ---------------------------------------------------------------- loop
  void loop(const Input& in) override {
    if (entry.handle(in)) return;
    questions();
    look();
    if (!demo && page != FINDER && page != TUNE && net::foundAt() != readAt && !net::foundOn()) absorb();
    if (in.back) { back(); return; }
    if (demo && (in.click || in.hold)) { endDemo(); go(MENU); return; }
    if (page == MINE_ || page == SPEED || page == LAG) {  // three pages next to each other
      if (in.turn && !loader.alive) {
        if (demo) endDemo();
        int p = constrain((int)page + (in.turn > 0 ? 1 : -1), (int)MINE_, (int)LAG);
        if (p != page) { sfx::tick(); go((Page)p); }
        return;
      }
    }
    switch (page) {
      case MENU: {
        if ((menu.items.size() > 7) != (settings.ssid.length() || demo)) menuRows();  // the PC can save or forget one meanwhile
        if (!demo && !net::scanning() && millis() - net::foundAt() > (near_.empty() ? 1000u : 8000u)) net::scan();
        int c = menu.handle(in);
        if (c == 0) go(MINE_);
        if (c == 1) { fromDevices = true; return showDevices("wifi"); }
        if (c == 2) { fromNearest(); go(HOWFAR); }
        if (c == 3) go(SPEED);
        if (c == 4) go(LAG);
        if (c == 5) go(LIST);
        if (c == 6) { curAt = 0; go(CHANNELS); }
        if (c == 7) go(FORGET);
        break;
      }
      case MINE_:
        if (me.on && !demo) ring(quality(me.dbm), tint(quality(me.dbm)));
        if (!demo) behind = me.on ? net::outside(behind == net::OPEN ? 300000 : 30000) : net::UNKNOWN;
        if (in.click && me.on && behind == net::LOGIN) return openApp("extend");
        if (in.click) { if (me.on) { go(SPEED); lookAt = 0; look(); testBy = false; server = ""; startSpeed(); } else go(LIST); }
        if (in.hold && me.saved) go(SHARE);
        break;
      case SPEED: speedLoop(in); break;
      case LAG: lagLoop(in); break;
      case LIST: {
        int c = list.handle(in);
        if (c >= 0 && c < (int)rows.size()) { from = LIST; find(rows[c].best); return; }
        if (c >= 0 && c == (int)rows.size()) { askName = true; nameAuth = WIFI_AUTH_WPA2_PSK; }
        if (!demo && !net::scanning() && millis() - net::foundAt() > 3500) net::scan();
        break;
      }
      case HOWFAR: farLoop(in); break;
      case TUNE: tuneLoop(in); break;
      case FINDER: finderLoop(in); break;
      case CHANNELS: channelsLoop(in); break;
      case JOIN: joinLoop(in); break;
      case SHARE: if (in.click) go(MINE_); break;
      case LOGIN: if (in.click) askUser = true; break;
      case FORGET: {
        int c = sure.handle(in);
        if (c == 0) go(MENU);
        if (c == 1) { net::forget(); ui::toast("Forgotten", col::warn); menu.sel = 0; me = Mine(); go(MENU); }
        break;
      }
    }
  }
  void back() {
    bool was = demo;
    endDemo();
    if (page == MENU) { if (was) go(MENU); else goHome(); }
    else if (page == FINDER) go(from);
    else if (page == TUNE) go(HOWFAR);
    else if (page == LOGIN) go(FINDER);
    else if (page == JOIN) { giveUp(); go(LIST); }
    else if (page == SHARE) go(MINE_);
    else go(MENU);
  }

  // ---------------------------------------------------------------- drawing
  int fps() override { return page == SPEED || page == JOIN || page == FINDER ? 30 : 20; }
  void dots(TFT_eSprite& g) { for (int i = 0; i < 3; i++) g.fillSmoothCircle(148 + i * 12, 146, i == page - MINE_ ? 3 : 2, i == page - MINE_ ? color : col::line, col::bg); }
  // For the pages that need the network: true = there is nothing else to show yet
  bool waiting(TFT_eSprite& g) {
    if (me.on) return false;
    if (!me.saved) {
      ui::message(g, "No network yet", "Click, then pick yours from the list.\nT-Kit remembers the last 8.", color);
      ui::footer(g, "", "Pick one");
      return true;
    }
    uint32_t t = millis() - waitFrom;
    ui::spinner(g, SCREEN_W / 2, 56, 14, color);
    ui::text(g, "Joining " + ui::fit(g, me.name, 200, 2), SCREEN_W / 2, 84, col::text, 2, ui::C);
    const bool user = settings.user.length(), no = user ? net::refused() : wrong;
    ui::text(g, no ? user ? "It refused the login. Click to type it again." : "The password looks wrong. Click to pick it again." : missing || t > 14000 ? "Is it in reach? Still trying..." : "One moment...", SCREEN_W / 2, 108, no ? col::warn : col::dim, 1, ui::C);
    ui::footer(g, "Page", "Other network");
    dots(g);
    return true;
  }
  void mineDraw(TFT_eSprite& g) {
    ui::header(g, "My network", color);
    if (waiting(g)) return;
    int q = quality(me.dbm);
    ui::ease(needle, q / 100.0f, 200);
    ui::gauge(g, 72, 88, 54, 10, needle, tint(q), String(min(q, 99)), "%");
    const int x = 146, w = SCREEN_W - 10 - x;
    ui::text(g, ui::fit(g, me.name, w, 2), x, 31, col::text, 2);
    ui::text(g, word(q), x, 52, tint(q));
    ui::text(g, away(me.dbm), SCREEN_W - 10, 52, col::text, 1, ui::R);
    auto row = [&](int y, const char* k, const String& v) { ui::text(g, k, x, y, col::dim); ui::text(g, v, SCREEN_W - 10, y, col::text, 1, ui::R); };
    const bool wall = behind == net::LOGIN;
    if (wall) ui::paragraph(g, extender::on() ? "It wants a login page. Join " + ui::fit(g, extender::setup().name, 120) + " with your phone and log in there." : "It wants a login page. Turn on the Extender and log in there with your phone, once for all.", x, 73, w, 4, col::warn);
    else {
      row(76, "Address", me.ip);
      row(94, "Router", me.gate);
      row(112, "Channel", String(me.ch) + ", " + String(lroundf(me.dbm)) + " dBm");
    }
    dots(g);
    ui::footer(g, "Page", wall ? "Extender" : "Speed test", "Back", "Share");
  }
  void speedDraw(TFT_eSprite& g) {
    ui::header(g, "Speed test", color);
    if (!me.on && !loader.alive) { waiting(g); return; }
    auto st = loader.state;
    bool run = st == Loader::QUIETLY || st == Loader::LOADING, done = st == Loader::DONE;
    float v = done ? result.mbps : st == Loader::LOADING ? live : 0;
    ui::ease(needle, scale(v), done ? 300 : 160);
    uint16_t c = v < 1.5f && done ? col::bad : v < 4 && done ? col::warn : color;
    ui::gauge(g, 72, 88, 54, 10, needle, c, done || st == Loader::LOADING ? (v < 9.95f ? String(v, 1) : String(lroundf(v))) : String("-"), "Mbps", top > 0 && run ? scale(top) : NAN);
    const int x = 146, w = SCREEN_W - 10 - x;
    if (st == Loader::FAILED) {
      ui::text(g, "That did not work", x, 34, col::warn, 1);
      ui::paragraph(g, loader.why, x, 56, w, 4, col::dim);
      ui::footer(g, "Page", "Try again");
    } else if (run) {
      ui::text(g, st == Loader::QUIETLY ? "Getting ready..." : "Loading...", x, 31, col::text);
      flow.draw(g, x, 52, w, 56, 0, max(5.0f, top * 1.15f), color);
      ui::text(g, calmN ? "Delay " + String(calm()) + " ms" : String("Measuring the delay"), x, 116, col::dim);
      ui::footer(g, "", "Stop");
    } else if (done) {
      ui::paragraph(g, enough(v), x, 29, w, 3, col::text);
      auto two = [&](int px, const char* k, int ms) { ui::text(g, k, px, 86, col::dim, 0); ui::text(g, ms < 0 ? String("?") : String(ms) + " ms", px, 96, ms > 200 ? col::warn : col::text); };
      two(x, "delay", result.calm);
      two(x + 74, "while loading", result.busy);
      bars(g, x, 116, w, 22);
      ui::footer(g, "Page", "Again");
    } else {
      ui::text(g, "How fast is it now?", x, 31, col::text);
      ui::paragraph(g, "Loads up to 14 MB in 8 seconds.", x, 52, w, 2, col::dim);
      if (past.size()) { ui::text(g, "your last tests", x, 101, col::dim, 0); bars(g, x, 112, w, 26); }
      ui::footer(g, "Page", "Start");
    }
    if (!run) dots(g);
  }
  void bars(TFT_eSprite& g, int x, int y, int w, int h) {  // earlier results, newest at the right
    float hi = 1;
    for (auto& p : past) hi = max(hi, p.mbps);
    int n = past.size(), step = w / 12;
    for (int i = 0; i < n; i++) {
      int bh = max(2, (int)(h * past[i].mbps / hi));
      g.fillRoundRect(x + i * step, y + h - bh, step - 3, bh, 2, i == n - 1 ? color : ui::blend(col::bg, color, 95));
    }
    if (n < 11) ui::text(g, "best " + String(hi, hi < 9.95f ? 1 : 0), x + w, y + h - 8, col::dim, 0, ui::R);
  }
  void lagDraw(TFT_eSprite& g) {
    ui::header(g, "Lag test", color);
    if (waiting(g)) return;
    Lag r = sum(router), w = sum(inet);
    auto tile = [&](int x, const char* name, const Lag& s, const ui::Trace& t, uint16_t c) {
      ui::stat(g, x, 27, 150, 74, name, s.n < 1 ? String("-") : isnan(s.mid) ? String("no answer") : String((int)s.mid), isnan(s.mid) ? "" : "ms", c, &t, 0, max(40.0f, s.worst * 1.75f));
      if (s.lost && !isnan(s.mid)) ui::text(g, String(s.lost) + " lost", x + 143, 32, col::bad, 0, ui::R);
    };
    tile(8, "to your router", r, router, col::good);
    tile(162, "to the internet", w, inet, color);
    uint16_t c;
    String s = verdict(c);
    g.fillSmoothRoundRect(8, 106, 4, 32, 2, c, col::bg);
    ui::paragraph(g, s, 18, 105, SCREEN_W - 26, 2, col::text);
    dots(g);
    ui::footer(g, "Page", "Start over");
  }
  void listDraw(TFT_eSprite& g) {
    ui::header(g, "Networks nearby", color);
    if (rows.empty()) {
      ui::spinner(g, SCREEN_W / 2, 66, 14, color);
      ui::text(g, "Listening for networks...", SCREEN_W / 2, 94, col::dim, 1, ui::C);
    } else list.draw(g, color);
    ui::footer(g, "Choose", list.sel < (int)rows.size() ? "Find or join" : "Type its name");
  }
  void farDraw(TFT_eSprite& g) {
    ui::header(g, "How far", color);
    const int cx = 70, cy = 88, r = 58, x = 142, w = SCREEN_W - 8 - x, at = spot(), n = near_.size();
    std::vector<ui::Blip> b;
    b.reserve(n);
    for (int i = 0; i < n; i++) {
      Near& k = near_[i];
      ui::ease(k.calm, k.n.rssi, 700);
      ui::ease(k.fresh, k.missed < 2 ? 1 : k.missed == 2 ? 0.45f : 0, 500);
      b.push_back({angle(k.n.mac), (0.96f - dist::ring01(feet(k.calm))) / 0.86f, tint(quality(k.calm)), i == at, k.fresh});  // the radar draws from 0.1 to 0.96 of r
    }
    ui::radar(g, cx, cy, r, b, color);
    for (int k = 0; k < 3; k++) {
      const String s = String(dist::RING[k]) + (k == 2 ? " ft" : "");
      const int y = cy + r * (k + 1) / 3 - 4, tw = ui::textW(g, s, 0);
      g.fillRect(cx - tw / 2 - 2, y - 1, tw + 4, 10, col::bg);
      ui::text(g, s, cx, y, ui::blend(color, col::text, 90), 0, ui::C);
    }
    if (!n) {
      const bool none = net::foundAt() && !net::foundOn() && !net::scanning();
      ui::text(g, none ? "Nothing heard" : "Listening...", x, 50, col::text, 2);
      ui::paragraph(g, "Networks show up here, the near ones in the middle.", x, 74, w, 3, col::dim);
      ui::footer(g, "", "");
      return;
    }
    const Near& k = near_[at];
    const int q = quality(k.calm);
    int boxes = 0, box = 0;
    for (int i = 0; i < n; i++) if (k.n.ssid.length() && near_[i].n.ssid == k.n.ssid) { boxes++; if (i <= at) box++; }
    ui::text(g, ui::fit(g, k.n.ssid.length() ? ui::ascii(k.n.ssid) : String("(hidden)"), w, 2), x, 29, ours(k.n) ? color : col::text, 2);
    ui::text(g, away(k.calm), x, 48, tint(q), 3);
    ui::bars(g, x, 78, k.calm, tint(q));
    ui::text(g, word(q), x + 36, 79, tint(q));
    ui::text(g, "Channel " + String(k.n.ch) + (boxes > 1 ? ", box " + String(box) + " of " + String(boxes) : String()), x, 98, col::dim);
    ui::text(g, "Walls make it look farther.", x, 122, col::dim, 0);
    ui::text(g, "The direction is not known.", x, 134, col::dim, 0);
    ui::footer(g, String(at + 1) + " of " + String(n), "Find it", "Back", "Set up");
  }
  void tuneDraw(TFT_eSprite& g) {
    ui::header(g, "Set up the distance", color);
    ui::text(g, "Stand 3 feet from your", SCREEN_W / 2, 32, col::text, 2, ui::C);
    ui::text(g, "router and click", SCREEN_W / 2, 52, col::text, 2, ui::C);
    g.fillRoundRect(8, 80, SCREEN_W - 16, 27, 5, col::panel);
    if (heardN) {
      const float v = router1.rssi;
      ui::bars(g, 18, 85, v, tint(quality(v)));
      const int tw = ui::text(g, feet(v) < 4 ? String("it looks right here") : "it looks " + away(v) + " away", SCREEN_W - 18, 86, col::dim, 1, ui::R);
      ui::text(g, ui::fit(g, router1.ssid.length() ? ui::ascii(router1.ssid) : String("(hidden)"), 224 - tw), 54, 86);
    } else {
      ui::spinner(g, 30, 93, 7, color);
      ui::text(g, "Listening for your router...", 50, 86, col::dim);
    }
    at1m();
    ui::text(g, tuned ? "It is set to your router already." : "Without this, the usual values are used.", SCREEN_W / 2, 122, col::dim, 1, ui::C);
    ui::footer(g, "", "I am there", "Back", tuned ? "Undo" : "");
  }
  void finderDraw(TFT_eSprite& g) {
    ui::header(g, "Signal finder", color);
    auto v = senders();
    int i = 0;
    while (i < (int)v.size() && memcmp(v[i].mac, target.mac, 6)) i++;
    String sub = String(authName(target.auth)) + ", channel " + String(target.ch);
    if (v.size() > 1 && i < (int)v.size()) sub += ", " + String(i + 1) + " of " + String(v.size());
    ui::signal(g, target.ssid.length() ? ui::ascii(target.ssid) : String("(hidden)"), sub, dbm, trace, color);
    if (isnan(dbm)) calmDbm = NAN;
    else {  // feet say more than the word there
      ui::ease(calmDbm, dbm, 600);
      g.fillRect(SCREEN_W - 110, 53, 102, 17, col::bg);
      ui::text(g, away(calmDbm) + (feet(calmDbm) < 4 ? "" : " away"), SCREEN_W - 10, 53, tint(quality(calmDbm)), 1, ui::R);
    }
    ui::footer(g, v.size() > 1 ? "Next box" : "", !target.ssid.length() ? "Type its name" : ours(target) && me.on ? "Details" : "Join", "Back", quiet ? "Beep" : "Quiet");
  }
  void joinDraw(TFT_eSprite& g) {
    ui::header(g, "Joining", color);
    if (*failed) {
      const String more = login() ? ".\nIf it allows one device, take the other one off.\nNetworks that want a certificate don't work" : "";
      ui::message(g, "Not on " + ui::fit(g, ui::ascii(tryName), 200, 2), failed + more + (oldName.length() && oldName != tryName ? ".\nThe side button goes back to " + ui::fit(g, ui::ascii(oldName), 90) + "." : "."), col::warn);
      ui::footer(g, "", tryPass.length() || tryAuth != WIFI_AUTH_OPEN ? "Type it again" : "Try again");
      return;
    }
    // rings that go out from a dot, as long as it waits
    for (int k = 0; k < 3; k++) {
      float f = fmodf(millis() / 1500.0f + k / 3.0f, 1);
      int r = 8 + f * 26;
      g.drawSmoothArc(SCREEN_W / 2, 66, r, r - 2, 0, 360, ui::blend(color, col::bg, 255 * f), col::bg);
    }
    g.fillSmoothCircle(SCREEN_W / 2, 66, 5, color, col::bg);
    ui::text(g, ui::fit(g, ui::ascii(tryName), 290, 2), SCREEN_W / 2, 106, col::text, 2, ui::C);
    ui::text(g, wrong ? "It said no. One more try..." : login() ? "This can take twenty seconds" : "This can take ten seconds", SCREEN_W / 2, 128, col::dim, 1, ui::C);
    ui::footer(g, "", "");
  }
  void loginDraw(TFT_eSprite& g) {
    ui::header(g, ui::ascii(tryName), color);
    ui::message(g, "User name and password", "It asks for your user name, then your password.\nT-Kit can't tell a real network from a fake one\nwith the same name. Go on only if you trust it.", color);
    ui::footer(g, "", "Go on");
  }
  void shareDraw(TFT_eSprite& g) {
    ui::header(g, "Share my network", color);
    if (demo ? demo == 25 : settings.user.length() > 0) {
      ui::message(g, "This login is yours alone", "So there is no code for others. Open the app\nExtender and turn it on: your other devices\njoin that one, and need no login.", color);
      return ui::footer(g, "", "Close");
    }
    String name = demo ? me.name : settings.ssid, pass = demo ? String("sunny-side-up") : settings.pass;
    bool ok = ui::qr(g, net::joinCode(name, pass), 12, 28, 120);
    if (!ok) { g.fillRoundRect(12, 28, 120, 120, 6, col::panel); ui::text(g, "Name too long", 72, 80, col::dim, 1, ui::C); }
    ui::text(g, ui::fit(g, ui::ascii(name), 166, 2), 146, 34, col::text, 2);
    ui::paragraph(g, "Point a phone camera at the code to join. It holds the password, so show it to friends only.", 146, 58, 166, 5, col::dim);
    ui::footer(g, "", "Close");
  }

  // Each network is a hill over the channels it covers. Drawn column by column so that the colours mix.
  void channelsDraw(TFT_eSprite& g) {
    ui::header(g, "Channels", color);
    const uint16_t cs[] = {rgb(74, 222, 128), rgb(251, 191, 36), rgb(192, 132, 252), rgb(244, 114, 182), rgb(251, 146, 60), rgb(45, 212, 191), rgb(129, 140, 248)};
    const int y0 = 129, h = 66, half = 46;
    auto cx = [](int ch) { return 22 + (ch - 1) * 23; };
    if (near_.empty()) {
      ui::spinner(g, SCREEN_W / 2, 66, 14, color);
      ui::text(g, "Listening on all channels...", SCREEN_W / 2, 94, col::dim, 1, ui::C);
      ui::footer(g, "", "");
      return;
    }
    struct Hill { int x, top; uint16_t c; bool lit; const net::Network* n; };
    std::vector<Hill> hills;
    for (auto& k : near_) if (k.n.ch >= 1 && k.n.ch <= 13) hills.push_back({cx(k.n.ch), constrain((k.n.rssi + 95) * h / 60, 3, h), 0, !curAt || k.n.ch == cur, &k.n});
    std::sort(hills.begin(), hills.end(), [](const Hill& a, const Hill& b) { return a.top > b.top; });
    if (hills.size() > 24) hills.resize(24);
    int used = 0;
    for (auto& k : hills) k.c = ours(*k.n) ? color : cs[used++ % 7];  // yours is blue, always
    if (curAt) g.fillRect(cx(cur) - 11, y0 - h - 8, 23, h + 8, ui::blend(col::bg, col::panel2, 150));
    std::vector<int16_t> was(hills.size(), y0);
    for (int x = 0; x < SCREEN_W; x++) {
      uint16_t c = curAt && abs(x - cx(cur)) <= 11 ? ui::blend(col::bg, col::panel2, 150) : col::bg;
      struct Cut { int top; uint16_t c; bool lit; } cut[24];
      int n = 0;
      for (auto& k : hills) {
        float u = (x - k.x) / (float)half;
        if (u <= -1 || u >= 1) continue;
        int t = k.top * (1 - u * u);
        int i = n++;
        while (i > 0 && cut[i - 1].top < t) { cut[i] = cut[i - 1]; i--; }
        cut[i] = {t, k.c, k.lit};
      }
      for (int i = 0; i < n; i++) {
        c = ui::blend(c, cut[i].c, cut[i].lit ? 62 : 22);
        int below = i + 1 < n ? cut[i + 1].top : 0;
        if (cut[i].top > below) g.drawFastVLine(x, y0 - cut[i].top, cut[i].top - below, c);
      }
      for (size_t i = hills.size(); i-- > 0;) {
        auto& k = hills[i];
        float u = (x - k.x) / (float)half;
        int y = u <= -1 || u >= 1 ? y0 : y0 - (int)(k.top * (1 - u * u));
        if (y < y0 || was[i] < y0) g.drawFastVLine(x, min(y, (int)was[i]), abs(y - was[i]) + (k.lit ? 2 : 1), k.lit ? k.c : ui::blend(col::bg, k.c, 90));
        was[i] = y;
      }
    }
    // Names on the highest hills, as far as there is room
    struct Box { int x, y, w; String s; };
    std::vector<Box> taken;
    for (auto& k : hills) {
      if (!k.lit || taken.size() >= 5) continue;
      String s = ui::fit(g, k.n->ssid.length() ? ui::ascii(k.n->ssid) : String("(hidden)"), 78, 0);
      int w = ui::textW(g, s, 0) + 4, x = constrain(k.x - w / 2, 2, SCREEN_W - w - 2), y = y0 - k.top - 10;
      bool hit = false;
      for (auto& b : taken) if ((x < b.x + b.w + 6 && b.x < x + w + 6 && abs(y - b.y) < 18) || (s == b.s && x == b.x)) hit = true;
      if (hit) continue;
      taken.push_back({x, y, w, s});
      ui::text(g, s, x + 2, y, ui::blend(k.c, col::text, 90), 0);
    }
    g.drawFastHLine(0, y0, SCREEN_W, col::line);
    int best = clearest();
    for (int c = 1; c <= 13; c++) {
      if (curAt ? c == cur : c == best) {
        g.fillSmoothRoundRect(cx(c) - 11, y0 + 2, 22, 19, 5, curAt ? col::panel2 : ui::blend(col::bg, col::good, 80), col::bg);
        ui::text(g, String(c), cx(c), y0 + 4, col::text, 1, ui::C);
      } else ui::text(g, String(c), cx(c), y0 + 4, crowdTint(crowd(c)), 1, ui::C);
    }
    if (curAt) {
      int n = 0;
      for (auto& k : near_) n += k.n.ch == cur;
      float f = crowd(cur);
      ui::text(g, "Channel " + String(cur) + " is " + crowdWord(f), 8, 28, crowdTint(f));
      ui::text(g, String(n) + (n == 1 ? " network" : " networks"), SCREEN_W - 8, 28, col::dim, 1, ui::R);
    } else {
      ui::text(g, advice(), 8, 28, col::text);
      ui::text(g, String(near_.size()) + " seen", SCREEN_W - 8, 28, col::dim, 1, ui::R);
    }
    ui::footer(g, "Channel", "Look again");
  }

  void draw(TFT_eSprite& g) override {
    if (entry.active()) { entry.draw(g, color); return; }
    switch (page) {
      case MENU:
        menu.setValue(0, me.saved ? ui::fit(g, me.name, 120) : String("none yet"));
        menu.setValue(1, "Phones, TVs, gadgets");
        menu.setValue(2, me.on ? "router " + away(me.dbm) : near_.empty() ? String("...") : String(near_.size()) + " heard");
        menu.setValue(3, past.size() ? String(past.back().mbps, past.back().mbps < 9.95f ? 1 : 0) + " Mbps" : String());
        menu.setValue(4, "Wi-Fi or internet?");
        menu.setValue(5, near_.empty() ? String("...") : String(rows.size()));
        menu.setValue(6, near_.empty() ? String("...") : String(clearest()) + " is clearest");
        ui::header(g, title, color);
        menu.draw(g, color);
        ui::footer(g, "Choose", "Open");
        break;
      case MINE_: mineDraw(g); break;
      case SPEED: speedDraw(g); break;
      case LAG: lagDraw(g); break;
      case LIST: listDraw(g); break;
      case HOWFAR: farDraw(g); break;
      case TUNE: tuneDraw(g); break;
      case FINDER: finderDraw(g); break;
      case CHANNELS: channelsDraw(g); break;
      case JOIN: joinDraw(g); break;
      case SHARE: shareDraw(g); break;
      case LOGIN: loginDraw(g); break;
      case FORGET:
        ui::header(g, "Forget my network", col::bad);
        ui::text(g, ui::fit(g, me.name, 290, 2), SCREEN_W / 2, 34, col::text, 2, ui::C);
        ui::text(g, "The name and password are deleted here.", SCREEN_W / 2, 56, col::dim, 1, ui::C);
        sure.draw(g, color, 84, 62);
        ui::footer(g, "Choose", sure.sel ? "Forget" : "Keep");
        break;
    }
  }

  // ---------------------------------------------------------------- commands
  const char* help() override { return "status | networks | devices (everything on this Wi-Fi) | far (about how many feet to each one; far show = on the screen; far reset = forget the setup) | channels | find <name> | join <name>[TAB<password>[TAB<user name>]] | speed [host[:port] of your own test server] | lag [seconds] | guest | forget yes | stop. Ask as: settings wifi <verb>"; }
  bool command(const String& verb, const String& args) override {
    if (verb == "demo") return demoPage(args.toInt());
    if (verb == "devices") return smartApp()->command(verb, args);
    if (demo) { endDemo(); if (isOpen(this)) go(MENU); }  // its page would now show nothing
    JsonDocument d;
    if (verb == "status") {
      lookAt = 0;
      look();
      d["saved"] = me.name;
      d["connected"] = me.on;
      if (me.on) {
        int q = quality(me.dbm);
        d["strengthPercent"] = q;
        d["strength"] = word(q);
        d["dbm"] = (int)lroundf(me.dbm);
        d["away"] = away(me.dbm);
        d["channel"] = me.ch;
        d["address"] = me.ip;
        d["router"] = me.gate;
        const auto o = net::outside();
        if (o != net::UNKNOWN) d["internet"] = o == net::OPEN ? "on" : o == net::LOGIN ? "it wants a login page: turn on the extender, join that with a phone and log in there, once for all devices" : "none";
      }
      if (settings.user.length()) d["user"] = settings.user;
      if (!isOpen(this)) loadPast();
      if (past.size()) { d["lastSpeedMbps"] = serialized(String(past.back().mbps, 1)); d["lastSpeedAt"] = past.back().t; }
      if (!isOpen(this)) std::vector<Past>().swap(past);
      cmd::reply(d);
    } else if (verb == "networks" || verb == "list") {
      bool open = isOpen(this);
      if (!open || near_.empty()) { if (net::foundAt() != readAt && !net::foundOn()) absorb(); if (!net::scanning() && (!net::foundAt() || millis() - net::foundAt() > 15000)) net::scan(); }
      d["scanning"] = net::scanning();
      JsonArray a = d["networks"].to<JsonArray>();
      for (auto& r : rows) {
        if (a.size() >= 45) break;
        JsonObject o = a.add<JsonObject>();
        o["name"] = ui::ascii(r.ssid);
        o["dbm"] = r.best.rssi;
        o["channel"] = r.best.ch;
        o["lock"] = authName(r.best.auth);
        if (r.count > 1) o["boxes"] = r.count;
      }
      d["hidden"] = hidden;
      if (net::scanning()) d["note"] = "ask again in 3 seconds";
      cmd::reply(d);
    } else if (verb == "far") {
      if (args == "reset") { if (tune(NAN)) cmd::ok(); else cmd::error("could not save it"); return true; }
      if (args == "show") { fromNearest(); show(HOWFAR); cmd::ok(); return true; }
      if (args.length()) { cmd::error("far, far show or far reset"); return true; }
      if (net::foundAt() && !net::foundOn() && (near_.empty() || net::foundAt() != readAt)) absorb();
      if (!net::scanning() && (!net::foundAt() || net::foundOn() || millis() - net::foundAt() > 15000)) net::scan();
      d["scanning"] = net::scanning();
      std::vector<const Near*> v;
      for (auto& k : near_) v.push_back(&k);
      std::sort(v.begin(), v.end(), [](const Near* a, const Near* b) { return a->n.rssi > b->n.rssi; });
      JsonArray a = d["networks"].to<JsonArray>();
      for (auto* k : v) {
        if (a.size() >= 45) break;
        JsonObject o = a.add<JsonObject>();
        o["name"] = k->n.ssid.length() ? ui::ascii(k->n.ssid) : String("(hidden)");
        o["dbm"] = k->n.rssi;
        o["away"] = away(k->n.rssi);
        o["channel"] = k->n.ch;
      }
      if (v.size() > a.size()) d["more"] = v.size() - a.size();
      d["setUp"] = tuned;
      d["note"] = net::scanning() ? "ask again in 3 seconds" : "a rough guess from the signal. Walls make things look farther";
      cmd::reply(d);
    } else if (verb == "channels") {
      if (net::foundAt() != readAt && !net::foundOn()) absorb();
      if (near_.empty()) { if (!net::scanning()) net::scan(); cmd::error("nothing heard yet, ask again in 3 seconds"); return true; }
      d["clearest"] = clearest();
      if (ownChannel()) d["yours"] = ownChannel();
      d["advice"] = advice();
      JsonArray a = d["channels"].to<JsonArray>();
      for (int c = 1; c <= 13; c++) {
        JsonObject o = a.add<JsonObject>();
        int n = 0;
        for (auto& k : near_) n += k.n.ch == c;
        o["channel"] = c;
        o["networks"] = n;
        o["is"] = crowdWord(crowd(c));
      }
      curAt = 0;
      show(CHANNELS);
      cmd::reply(d);
    } else if (verb == "find") {
      const Row* r = named(args);
      if (!r) { cmd::error("no network of that name was heard. Ask for networks first, then use a name from there"); return true; }
      if (!isOpen(this)) { cmd::error("open wifi first"); return true; }
      from = LIST;
      find(r->best);
      d["finding"] = ui::ascii(target.ssid);
      d["dbm"] = target.rssi;
      d["away"] = away(target.rssi);
      cmd::reply(d);
    } else if (verb == "join") {
      int t = args.indexOf('\t');
      String name = t < 0 ? args : args.substring(0, t), pass = t < 0 ? String() : args.substring(t + 1), user;
      if ((t = pass.indexOf('\t')) >= 0) { user = pass.substring(t + 1); pass.remove(t); }
      if (!name.length() || name.length() > 32 || pass.length() > 64 || user.length() > 64 || (!user.length() && pass.length() && (pass.length() > 63 || pass.length() < 8))) { cmd::error("join <name><TAB><password>. A password has 8 to 63 characters, leave it out for an open network. With a user name too: join <name><TAB><password><TAB><user name>"); return true; }
      if (!isOpen(this)) { cmd::error("open wifi first"); return true; }
      const Row* r = named(name);
      if (!pass.length() && !(r && r->best.open)) { pass = net::passOf(r ? r->ssid : name); if (!user.length()) user = net::userOf(r ? r->ssid : name); }
      if (r && r->best.auth == WIFI_AUTH_WPA3_ENT_192) { cmd::error("that one wants a certificate, T-Kit can't join it"); return true; }
      if (r && r->best.auth == WIFI_AUTH_WPA2_ENTERPRISE && (!user.length() || !pass.length())) { cmd::error("that one asks for a user name too: join <name><TAB><password><TAB><user name>"); return true; }
      if (r && !r->best.open && !pass.length()) { cmd::error("that one has a password: join <name><TAB><password>"); return true; }
      tryAuth = r ? r->best.auth : user.length() ? WIFI_AUTH_WPA2_ENTERPRISE : pass.length() ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
      if (!login()) user = "";
      cmd::ok();
      startJoin(r ? r->ssid : name, pass, user, true);
    } else if (verb == "speed" || verb == "lag") {
      if (!settings.ssid.length()) { cmd::error("no network is saved. Join one first"); return true; }
      if (verb == "speed" && loader.alive) { cmd::error("a test is running, its result comes as an event"); return true; }
      if (verb == "speed") {
        show(SPEED);
        server = args;
        wantTest = testBy = true;
      } else {
        int s = args.length() ? constrain((int)args.toInt(), 3, 60) : 10;
        show(LAG);
        lagUntil = millis() + s * 1000 + (net::connected() ? 1000 : 9000);
      }
      waitFrom = millis();
      cmd::ok();
    } else if (verb == "guest") {
      if (!settings.ssid.length()) { cmd::error("no network is saved. Join one first"); return true; }
      if (settings.user.length()) { cmd::error("this network has a personal login, there is no code for others. The extender passes it on: extend on"); return true; }
      show(SHARE);
      d["ok"] = true;
      d["note"] = "the screen shows a code that lets a phone join. It holds the password";
      cmd::reply(d);
    } else if (verb == "forget") {
      if (args != "yes") { cmd::error("this deletes the saved network and its password. If the owner wants that: forget yes"); return true; }
      net::forget();
      me = Mine();
      if (isOpen(this)) { trying = false; go(MENU); }
      cmd::ok();
    } else if (verb == "stop") {
      if (isOpen(this)) { giveUp(); go(MENU); }
      cmd::ok();
    } else return false;
    return true;
  }
  const Row* named(const String& s) const {
    for (auto& r : rows) if (r.ssid == s || ui::ascii(r.ssid) == s) return &r;
    return nullptr;
  }

  // ---------------------------------------------------------------- invented data for pictures
  void endDemo() {
    if (!demo) return;
    demo = 0;
    near_.clear();
    rows.clear();
    list.clear();
    me = Mine();
    loader.state = Loader::IDLE;
    calmN = busyN = 0;
    top = live = 0;
    flow.clear();
    router.clear();
    inet.clear();
    trace.clear();
    failed = "";
    tryName = oldName = "";
    wrong = missing = 0;
    readAt = 0;
    curAt = 0;
    lookAt = 0;
    loadPast();
    leds::off();
  }
  bool demoPage(int n) {
    static const Page P[] = {MENU, LIST, FINDER, CHANNELS, CHANNELS, MINE_, MINE_, MINE_, SPEED, SPEED, SPEED, SPEED, LAG, LAG, LAG, JOIN, JOIN, SHARE, FORGET, HOWFAR, TUNE, LOGIN, JOIN, MINE_, SHARE};
    const int N = sizeof P / sizeof *P;
    if (n < 1 || n > N) { cmd::error("demo 1 to " + String(N)); return true; }
    if (!isOpen(this)) { cmd::error("open wifi first"); return true; }
    endDemo();
    if (page == SPEED) endSpeed();
    if (page == LAG) endLag();
    giveUp();  // endDemo() forgets which network to go back to
    entry = ui::TextEntry();
    askName = askUser = askPass = false;
    demo = n;
    behind = n == 24 ? net::LOGIN : net::UNKNOWN;
    near_.clear();  // nothing real in these pictures
    if (menu.items.size() < 8) menuRows();
    menu.sel = list.sel = sure.sel = 0;
    me.saved = me.on = true;
    me.name = "Home";
    me.ip = "192.168.1.42";
    me.gate = "192.168.1.1";
    me.dbm = -57;
    me.ch = 6;
    static const struct { const char* s; int8_t r; uint8_t ch, a; } NET[] = {{"Home", -46, 6, 3}, {"Guest", -48, 6, 0}, {"Maple House", -55, 1, 3}, {"Home", -63, 11, 3}, {"Corner Cafe", -64, 11, 0}, {"Printer 2300", -67, 3, 3}, {"Attic", -71, 1, 7}, {"", -73, 6, 3}, {"Garden shed", -77, 9, 3}, {"Blue Door", -80, 6, 4}, {"Upstairs", -83, 13, 6}, {"Old router", -86, 4, 1}};
    int i = 0;
    for (auto& e : NET) {
      net::Network x{e.s, e.r, e.ch, e.a == 0, e.a, {2, 0, 0, 0, 0, (uint8_t)i++}};
      near_.push_back({x});
    }
    makeRows();
    past = {{0, 6.2f, 21, 80}, {0, 8.9f, 19, 77}, {0, 4.1f, 25, 160}, {0, 9.3f, 18, 71}, {0, 10.8f, 18, 66}, {0, 9.7f, 18, 64}};
    result = past.back();
    auto wave = [](ui::Trace& t, int k, float base, float amp, int spike, float high) {
      t.clear();
      for (int i = 0; i < k; i++) t.push(spike && i % spike == spike - 3 ? high : base + amp * (0.5f + 0.3f * sinf(i * 1.7f) + 0.2f * sinf(i * 0.61f)));
    };
    choose(3);
    from = LIST;
    if (n == 3) { target = near_[2].n; dbm = calmDbm = -55; wave(trace, 140, -72, 14, 0, 0); for (int k = 0; k < 40; k++) trace.push(-66 + k * 0.28f + 2 * sinf(k)); }
    if (n == 5) { cur = 6; curAt = millis(); }
    if (n == 7) { me.on = false; waitFrom = millis(); }
    if (n == 8) { me = Mine(); }
    if (n == 9) loader.state = Loader::IDLE;
    if (n == 10) { loader.state = Loader::LOADING; live = 9.4f; top = 10.6f; calmN = 1; calmSum = 18; for (int k = 0; k < 52; k++) flow.push(min(10.2f, k * 0.8f) + sinf(k * 0.9f) * 0.7f); }
    if (n == 11) loader.state = Loader::DONE;
    if (n == 12) { loader.state = Loader::FAILED; loader.why = "The Wi-Fi works, but there is no internet behind it"; }
    if (n == 13) { wave(router, 110, 2, 5, 0, 0); wave(inet, 110, 16, 10, 0, 0); }
    if (n == 14) { wave(router, 110, 48, 60, 9, 210); wave(inet, 110, 70, 80, 9, 240); }
    if (n == 15) { wave(router, 110, 2, 5, 0, 0); wave(inet, 110, 130, 90, 7, 380); inet.push(NAN); inet.push(NAN); }
    if (n >= 16 && n <= 17) { tryName = "Guest"; tryAuth = 3; tryAt = millis(); oldName = "Home"; }
    if (n == 17) failed = "The password looks wrong";
    if (n == 22 || n == 23) { tryName = "Campus"; tryAuth = WIFI_AUTH_WPA2_ENTERPRISE; oldName = "Home"; }
    if (n == 23) failed = "It refused the user name or password";
    if (n == 20) near_[10].missed = 2;
    if (n == 21) { router1 = near_[0].n; router1.rssi = -34; heardN = 5; }
    page = P[n - 1];
    noteActivity();
    JsonDocument d;
    d["ok"] = true;
    d["pages"] = N;
    cmd::reply(d);
    return true;
  }
};
volatile uint8_t WifiApp::reason = 0, WifiApp::wrong = 0, WifiApp::missing = 0;
}  // namespace
App* wifiApp() { static WifiApp a; return &a; }
