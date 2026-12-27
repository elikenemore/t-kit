#include "air.h"
#include <WiFi.h>
#include <esp_private/wifi.h>
#include <esp_timer.h>
#include <esp_wifi.h>

namespace air {
struct Ear {  // one device. The callback writes sum, k, at and ch, the main loop the rest
  uint64_t key = 0;
  int32_t sum = 0;
  uint16_t k = 0;
  uint8_t ch = 0;
  uint32_t at = 0;
};
struct Who { uint8_t mac[6]; uint32_t ip; bool self; Level l; uint32_t mixAt; };
static DRAM_ATTR Ear ears[MAX_HEARD];
static DRAM_ATTR volatile int earN = 0;
static DRAM_ATTR portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static Who* who = nullptr;
static bool on = false;
static int n = 0, turn = 0, hop = 0;
static bool aimed = false, mapping = false, away = false, again = false;
static uint8_t target[6] = {};
static uint32_t askAt = 0, mixAt = 0, hopAt = 0, startAt = 0, mapAt = 0, aimAt = 0;
static uint8_t others[4] = {};  // a Wi-Fi of several boxes is on several channels: these are not ours
static int otherN = 0;
static uint8_t home = 0;        // our own channel. Not WiFi.channel(): that one names where we listen right now

static void whereWeAre() { wifi_ap_record_t ap; if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK && ap.primary) home = ap.primary; }

static IRAM_ATTR uint64_t keyOf(const uint8_t* m) {  // the lowest bit of the first byte is used for something else in some frames
  return (uint64_t)(m[0] & 0xFE) << 40 | (uint64_t)m[1] << 32 | (uint32_t)m[2] << 24 | (uint32_t)m[3] << 16 | (uint32_t)m[4] << 8 | m[5];
}
static IRAM_ATTR void onFrame(void* buf, wifi_promiscuous_pkt_type_t type) {
  const wifi_promiscuous_pkt_t* p = (const wifi_promiscuous_pkt_t*)buf;
  const uint8_t* f = p->payload;
  if (type == WIFI_PKT_MISC || p->rx_ctrl.sig_len < 16) return;
  const uint8_t kind = f[0] & 0x0C, sub = f[0] >> 4;
  if (kind == 0x08 ? (f[1] & 3) != 1 : kind == 0x04 ? !(sub == 8 || sub == 9 || sub == 10 || sub == 11) : kind != 0) return;  // only those that say who sends
  const uint64_t key = keyOf(f + 10);
  const int rssi = p->rx_ctrl.rssi;
  if (rssi >= 0) return;
  for (int i = 0, e = earN; i < e; i++) {
    if (ears[i].key != key) continue;
    portENTER_CRITICAL(&lock);
    Ear& r = ears[i];
    if (r.key == key && r.k < 60000) { r.sum += rssi; r.k++; r.at = (uint32_t)(esp_timer_get_time() / 1000); r.ch = p->rx_ctrl.channel; }
    portEXIT_CRITICAL(&lock);
    return;
  }
}

bool running() { return on; }
bool start() {
  if (on) return true;
  if (!net::connected()) return false;
  if (!who) who = (Who*)ps_calloc(MAX_HEARD, sizeof(Who));
  if (!who) return false;
  n = earN = 0;
  otherN = hop = turn = 0;
  aimed = mapping = away = false;
  wifi_promiscuous_filter_t f = {WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA | WIFI_PROMIS_FILTER_MASK_CTRL};
  wifi_promiscuous_filter_t c = {WIFI_PROMIS_CTRL_FILTER_MASK_BAR | WIFI_PROMIS_CTRL_FILTER_MASK_BA | WIFI_PROMIS_CTRL_FILTER_MASK_PSPOLL | WIFI_PROMIS_CTRL_FILTER_MASK_RTS};
  esp_wifi_set_promiscuous_filter(&f);
  esp_wifi_set_promiscuous_ctrl_filter(&c);
  esp_wifi_set_promiscuous_rx_cb(onFrame);
  if (esp_wifi_set_promiscuous(true) != ESP_OK) return false;
  home = WiFi.channel();
  whereWeAre();
  startAt = millis();
  mapAt = 0;
  return on = true;
}
void stop() {
  if (!on) return;
  on = false;
  esp_wifi_set_promiscuous(false);
  esp_wifi_set_promiscuous_rx_cb(nullptr);
  earN = 0;
  free(who);
  who = nullptr;
}
static int find(const uint8_t* mac) {
  for (int i = 0; i < n; i++) if (!memcmp(who[i].mac, mac, 6)) return i;
  return -1;
}
void list(const lan::Host* h, int m) {
  if (!on) return;
  for (int i = 0; i < m && n < MAX_HEARD; i++) {
    int at = find(h[i].mac);
    if (at >= 0) { who[at].ip = h[i].ip; continue; }
    Who& w = who[n];
    w = Who();
    memcpy(w.mac, h[i].mac, 6);
    w.ip = h[i].ip;
    w.self = h[i].kind == lan::SELF;
    portENTER_CRITICAL(&lock);
    ears[n] = Ear();
    ears[n].key = keyOf(w.mac);
    portEXIT_CRITICAL(&lock);
    earN = ++n;
  }
}
void aim(const uint8_t* mac) {
  if (mac) memcpy(target, mac, 6);
  aimed = mac;
  aimAt = millis();
  askAt = hopAt = 0;
}
bool level(const uint8_t* mac, Level& out) {
  int i = on ? find(mac) : -1;
  if (i < 0) { out = Level(); return false; }
  out = who[i].l;
  return out.heard;
}
bool settled() { return on && millis() - startAt > 12000; }
int channels(uint8_t* out, int max) {
  int k = 0;
  if (max > 0 && on) out[k++] = home;
  for (int i = 0; i < otherN && k < max; i++) out[k++] = others[i];
  return k;
}

static void ask(const Who& w) {  // "who has your address?" just to this one. Every device has to answer that
  uint8_t f[42] = {}, own[6];
  if (w.self || esp_wifi_get_mac(WIFI_IF_STA, own) != ESP_OK) return;
  const uint32_t ip = WiFi.localIP();
  static const uint8_t HEAD[] = {0x08, 0x06, 0, 1, 8, 0, 6, 4, 0, 1};
  memcpy(f, w.mac, 6); memcpy(f + 6, own, 6); memcpy(f + 12, HEAD, 10);
  memcpy(f + 22, own, 6); memcpy(f + 28, &ip, 4); memcpy(f + 32, w.mac, 6); memcpy(f + 38, &w.ip, 4);
  esp_wifi_internal_tx(WIFI_IF_STA, f, sizeof f);
}
// The devices that hang on another box of this Wi-Fi speak on its channel. So look in there again and again, for a moment.
static void addChannel(uint8_t c) {
  if (!c || c > 14 || c == home || otherN == sizeof others) return;
  for (int i = 0; i < otherN; i++) if (others[i] == c) return;
  others[otherN++] = c;
}
static void wander(uint32_t now) {
  if (net::scanning()) return;
  whereWeAre();
  if (away) { away = false; hopAt = now; }  // back just now
  if (net::guestsOn()) return;  // the guests need us on our own channel
  if (mapping) {
    mapping = false;
    const String mine = WiFi.SSID();
    otherN = 0;
    for (const net::Network& k : net::found()) if (k.ssid == mine) addChannel(k.ch);
    for (int i = 0; i < n; i++) if (who[i].l.heard && abs(who[i].l.ch - home) > 2) addChannel(who[i].l.ch);  // or it has another name there
    return;
  }
  if (!mapAt || (again && now - mapAt > 15000) || (now - mapAt > 180000 && !aimed)) {  // where is it at all? Takes 2 seconds
    again = !mapAt;  // the first time hardly any device is known yet
    mapping = away = net::scan(0);
    mapAt = now;
    return;
  }
  if (!otherN) return;
  uint8_t to = 0;
  uint16_t rest = 600, stay = 120;
  if (aimed) {
    const int i = find(target);
    if (i < 0) return;
    const Level& l = who[i].l;
    const bool fresh = l.heard && now - l.at < 3000;
    if (l.heard && l.ch == home && now - l.at < 700) return;  // it is right here
    if (fresh && l.ch != home) { to = l.ch; rest = remote::guests() ? 600 : 110; stay = 160; }  // a phone on our hotspot loses us meanwhile
    else rest = 350;
    if (now - hopAt < rest) return;
    ask(who[i]);
  } else {
    if (now - hopAt < rest) return;
    for (int k = 0, asked = 0; k < n && asked < 6; k++) {  // those that are not heard at home
      const Who& w = who[turn++ % n];
      if (w.l.heard && w.l.ch == home && now - w.l.at < 10000) continue;
      ask(w);
      asked++;
    }
  }
  if (!to) to = others[hop++ % otherN];
  away = net::scan(to, stay);
}
void poll() {
  if (!on || !net::connected()) return;
  const uint32_t now = millis();
  if (now - mixAt >= 200) {
    mixAt = now;
    for (int i = 0; i < n; i++) {
      portENTER_CRITICAL(&lock);
      Ear e = ears[i];
      ears[i].sum = 0;
      ears[i].k = 0;
      portEXIT_CRITICAL(&lock);
      if (!e.k) continue;
      Level& l = who[i].l;
      const float v = (float)e.sum / e.k;
      const bool first = !l.heard || now - l.at > 15000;
      const float gap = min<uint32_t>(now - l.at, 2000) / 1000.0f;
      l.quick = first ? v : l.quick + (v - l.quick) * (1 - expf(-gap / 0.7f));
      l.slow = first ? v : l.slow + (v - l.slow) * (1 - expf(-gap / 5.0f));
      l.last = lroundf(v);
      l.heard = true;
      l.count += e.k;
      l.at = now;
      l.ch = e.ch;
    }
  }
  wander(now);
  if (away && !mapping) return;
  if (now - askAt >= (aimed ? 120u : (uint32_t)max(40, 2000 / max(1, n)))) {
    askAt = now;
    const int i = aimed ? find(target) : n ? turn++ % n : -1;
    if (i >= 0) ask(who[i]);
  }
}
}  // namespace air
