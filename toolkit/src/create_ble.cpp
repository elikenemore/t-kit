// Bluetooth devices for the Create app: what they send, how they pair, and what their bytes mean.
#include <LittleFS.h>
#include <NimBLEDevice.h>
#include <NimBLEHIDDevice.h>
#include <atomic>
#include <nimble/nimble/host/services/gap/include/services/gap/ble_svc_gap.h>
#include <nvs.h>
#include <utility>
#include "create_ble.h"

namespace maker {
// ---------------------------------------------------------------- report maps
const uint8_t MAP_MEDIA[] = {  // one media key at a time, so phones keep their keyboard on the screen
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x01, 0x15, 0x00, 0x26, 0xFF, 0x03, 0x19, 0x00, 0x2A, 0xFF, 0x03,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x00, 0xC0};
const uint8_t MAP_KEYS[] = {  // a plain keyboard
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xC0};
const uint8_t MAP_PAD[] = {  // 16 buttons, a hat, four axes
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0x85, 0x01,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x10, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x10, 0x81, 0x02,
    0x05, 0x01, 0x09, 0x39, 0x15, 0x01, 0x25, 0x08, 0x35, 0x00, 0x46, 0x3B, 0x01, 0x65, 0x14,
    0x75, 0x04, 0x95, 0x01, 0x81, 0x42,
    0x65, 0x00, 0x45, 0x00, 0x75, 0x04, 0x95, 0x01, 0x81, 0x03,
    0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x04, 0x81, 0x02, 0xC0};
const uint8_t MAP_WHEEL[] = {  // bit 0 = pressed, 15 bits = turned by, in tenths of a degree
    0x05, 0x01, 0x09, 0x0E, 0xA1, 0x01, 0x85, 0x01, 0x05, 0x0D, 0x09, 0x21, 0xA1, 0x00,
    0x05, 0x09, 0x09, 0x01, 0x95, 0x01, 0x75, 0x01, 0x15, 0x00, 0x25, 0x01, 0x81, 0x02,
    0x05, 0x01, 0x09, 0x37, 0x95, 0x01, 0x75, 0x0F, 0x55, 0x0F, 0x65, 0x14,
    0x36, 0xF0, 0xF1, 0x46, 0x10, 0x0E, 0x16, 0xF0, 0xF1, 0x26, 0x10, 0x0E, 0x81, 0x06, 0xC0, 0xC0};

struct Hid { const uint8_t* map; uint8_t len; uint16_t looks; };
const Hid HIDS[] = {{MAP_MEDIA, sizeof MAP_MEDIA, 0x0180}, {MAP_KEYS, sizeof MAP_KEYS, 0x03CA}, {MAP_WHEEL, sizeof MAP_WHEEL, 0x03C0}, {MAP_PAD, sizeof MAP_PAD, 0x03C4}};
#define MIDI_SERVICE "03B80E5A-EDE8-4B33-A751-6CE34EC4C700"
#define MIDI_IO "7772E5DB-3868-4112-A1A9-F2669D106BF3"
#define OWN_UUID(n) "7D1A000" n "-5B1E-4F0A-9C6D-2B8E54204B17"  // made up for this app

// ---------------------------------------------------------------- pairings
// The Bluetooth library files its pairings under the other side's address only, so a phone that pairs with the remote and
// then with the gamepad would lose the first one. Each kind therefore gets its own set, swapped in before Bluetooth starts.
constexpr char NS[] = "nimble_bond", USUAL[] = "/pairs/usual";
static String pairsPath(Kind k) { return "/pairs/" + String((int)k); }

static void wipePairs() {
  nvs_handle_t h;
  if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
  nvs_erase_all(h);
  nvs_commit(h);
  nvs_close(h);
}
static void keepPairs(const String& path) {  // NVS to a file: name length, name, size, bytes
  std::vector<String> keys;
  for (nvs_iterator_t it = nvs_entry_find("nvs", NS, NVS_TYPE_BLOB); it; it = nvs_entry_next(it)) {  // the last call frees it
    nvs_entry_info_t e;
    nvs_entry_info(it, &e);
    keys.push_back(e.key);
  }
  if (keys.empty()) { if (LittleFS.exists(path)) LittleFS.remove(path); if (path != USUAL) return; }
  nvs_handle_t h;
  File f = LittleFS.open(path, "w", true);
  if (!f || keys.empty() || nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
  for (auto& k : keys) {
    uint8_t buf[256];
    size_t n = sizeof buf;
    if (nvs_get_blob(h, k.c_str(), buf, &n) != ESP_OK) continue;
    f.write((uint8_t)k.length());
    f.write((const uint8_t*)k.c_str(), k.length());
    f.write((uint8_t)n);
    f.write(buf, n);
  }
  nvs_close(h);
}
static int readPairs(const String& path, bool load) {  // counts the keys of the other side
  File f = LittleFS.exists(path) ? LittleFS.open(path, "r") : File();
  nvs_handle_t h = 0;
  if (!f || (load && nvs_open(NS, NVS_READWRITE, &h) != ESP_OK)) return 0;
  int peers = 0;
  while (f.available()) {
    char key[17] = "";
    uint8_t buf[256];
    int k = f.read();
    if (k < 1 || k > 15 || f.read((uint8_t*)key, k) != (size_t)k) break;
    int n = f.read();
    if (n < 1 || f.read(buf, n) != (size_t)n) break;
    peers += !strncmp(key, "peer_sec", 8);
    if (load) nvs_set_blob(h, key, buf, n);
  }
  if (load) { nvs_commit(h); nvs_close(h); }
  return peers;
}
static void swapIn(Kind k) {
  if (!LittleFS.exists(USUAL)) keepPairs(USUAL);  // still there after a crash: then what is in NVS is ours
  wipePairs();
  readPairs(pairsPath(k), true);
}
static void swapOut(int k) {
  if (!LittleFS.exists(USUAL)) return;
  if (k >= 0) keepPairs(pairsPath((Kind)k));
  wipePairs();
  readPairs(USUAL, true);
  LittleFS.remove(USUAL);
}

// ---------------------------------------------------------------- the device
static int now = -1;
constexpr int JOKE = KINDS;  // no kind of Create: only `now` ever has this value
static bool up() { return now >= 0; }
static std::atomic<int> conn{-1};
static std::atomic<bool> safe{false}, tune{false}, noted{false}, poked{false};
static std::atomic<int> midiIn{-1};
static char noteBuf[65];
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static NimBLEHIDDevice* hid = nullptr;
static NimBLECharacteristic *io = nullptr, *batt = nullptr, *warm = nullptr, *num = nullptr;
static Packet air;
static bool wantAir = false, slow = false;
static uint32_t airSince = 0, airUntil = 0, rssiAt = 0;
static int rssi = 0;
static uint8_t lastPad[7], padNow[7];
static uint32_t padAt = 0;

struct Report { uint8_t d[8]; uint8_t n; uint8_t gap; };
static Report queue[24];
static int qHead = 0, qLen = 0;
static uint32_t qAt = 0;

struct Server : NimBLEServerCallbacks {  // runs in the Bluetooth task: only leaves messages
  void onConnect(NimBLEServer*, NimBLEConnInfo& c) override { conn = c.getConnHandle(); poked = true; }
  void onAuthenticationComplete(NimBLEConnInfo& c) override { safe = c.isEncrypted(); tune = c.isEncrypted(); }
  void onDisconnect(NimBLEServer*, NimBLEConnInfo&, int) override { safe = false; conn = -1; }
} server;
struct Writes : NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo&) override {
    NimBLEAttValue v = c->getValue();
    if (now == MIDI) {  // header, time, then status and two bytes
      for (size_t i = 2; i + 2 < v.size(); i++) if ((v.data()[i] & 0xF0) == 0x90 && v.data()[i + 2] && v.data()[i + 2] < 128) midiIn = v.data()[i + 1] & 0x7F;
      return;
    }
    size_t n = min<size_t>(v.size(), sizeof noteBuf - 1);
    portENTER_CRITICAL(&mux);
    memcpy(noteBuf, v.data(), n);
    noteBuf[n] = 0;
    portEXIT_CRITICAL(&mux);
    noted = true;
  }
} writes;

static void describe(NimBLECharacteristic* c, const char* s) { c->createDescriptor("2901", NIMBLE_PROPERTY::READ, 24)->setValue(s); }

static void fly() {  // puts the packet in the air
  NimBLEAdvertising* a = NimBLEDevice::getAdvertising();
  a->stop();
  a->reset();
  a->setConnectableMode(air.connectable ? BLE_GAP_CONN_MODE_UND : BLE_GAP_CONN_MODE_NON);
  if (!air.connectable && air.more.empty()) a->setDiscoverableMode(BLE_GAP_DISC_MODE_NON);
  NimBLEAdvertisementData d, m;
  d.addData(air.advert.data(), air.advert.size());
  a->setAdvertisementData(d);
  if (air.more.size()) { m.addData(air.more.data(), air.more.size()); a->setScanResponseData(m); }
  uint16_t ms = air.ms ? air.ms : slow ? 152 : 20;  // quick for the first half minute, as phones like it
  a->setAdvertisingInterval(ms * 8 / 5);
  a->start();
}

static void ownAddress(int k) {  // every kind has one of its own: phones and PCs remember what a device can do by its address
  uint8_t a[6];
  esp_read_mac(a, ESP_MAC_BT);
  std::reverse(a, a + 6);
  a[0] += 1 + k;
  a[5] |= 0xC0;
  NimBLEDevice::setOwnAddr(a);
  NimBLEDevice::setOwnAddrType(BLE_OWN_ADDR_RANDOM);
}

bool start(Kind k, const String& name, const Packet& p) {
  stopJoke();
  stop();
  conn = -1;
  safe = tune = noted = false;
  midiIn = -1;
  qLen = 0;
  memset(padNow, 0, sizeof padNow);
  memset(lastPad, 0, sizeof lastPad);
  now = k;
  bool pairs = k <= MIDI;
  if (pairs) swapIn(k);
  bt::begin(name.c_str());
  ownAddress(k);
  if (pairs) NimBLEDevice::setSecurityAuth(true, false, true);
  if (p.connectable) {
    NimBLEServer* s = NimBLEDevice::createServer();
    s->setCallbacks(&server, false);
    if (k <= PAD) {
      hid = new NimBLEHIDDevice(s);
      hid->setManufacturer("T-Kit");
      hid->setPnp(0x02, 0x303A, 0x8010 + k, 0x0100);
      hid->setHidInfo(0x00, 0x01);
      hid->setReportMap((uint8_t*)HIDS[k].map, HIDS[k].len);
      io = hid->getInputReport(1);
      hid->setBatteryLevel(power.percent);
    } else if (k == MIDI) {
      io = s->createService(MIDI_SERVICE)->createCharacteristic(MIDI_IO, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::NOTIFY);
      io->setCallbacks(&writes);
    } else if (k == SENSOR) {
      batt = s->createService("180F")->createCharacteristic("2A19", NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
      warm = s->createService("181A")->createCharacteristic("2A6E", NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
      num = s->createService(OWN_UUID("0"))->createCharacteristic(OWN_UUID("1"), NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
      describe(num, "My number");
    } else {
      NimBLEService* v = s->createService(OWN_UUID("0"));
      NimBLECharacteristic* c = v->createCharacteristic(OWN_UUID("2"), NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE, 64);
      describe(c, "Leave a note");
      c->setValue("Write something here");
      c->setCallbacks(&writes);
    }
    s->start();
  }
  if (p.advert.size()) send(p);
  return NimBLEDevice::isInitialized();
}

void stop() {
  if (!running()) return;
  wantAir = false;
  safe = false;
  conn = -1;
  io = batt = warm = num = nullptr;
  bool pairs = now <= MIDI;
  ble_svc_gap_device_appearance_set(0);
  if (pairs) { NimBLEDevice::deinit(true); swapOut(now); }  // before bt::end(), which may start the phone link again
  now = -1;
  bt::end();
  delete hid;
  hid = nullptr;
}
bool running() { return up() && now != JOKE; }
int link() { return conn < 0 || now == JOKE ? 0 : now <= MIDI && !safe ? (now == MIDI ? 2 : 1) : 2; }
int signal() { return conn < 0 || now == JOKE ? 0 : rssi; }
String address() { return running() ? String(NimBLEDevice::getAddress().toString().c_str()) : String(); }

void send(const Packet& p, uint32_t forMs) {
  if (!up()) return;
  bool same = wantAir && conn < 0 && p.connectable == air.connectable && p.ms == air.ms && p.more == air.more && NimBLEDevice::getAdvertising()->isAdvertising();
  air = p;
  uint16_t looks = 0;  // whoever connects can ask for the kind too: say the same as the advert
  for (size_t i = 0; i + 3 < p.advert.size(); i += p.advert[i] + 1) if (p.advert[i + 1] == 0x19) looks = p.advert[i + 2] | p.advert[i + 3] << 8;
  ble_svc_gap_device_appearance_set(looks);
  airUntil = forMs ? millis() + forMs : 0;
  if (!same) { wantAir = true; slow = false; airSince = millis(); if (conn < 0) fly(); return; }
  NimBLEAdvertisementData d;  // only the contents changed
  d.addData(air.advert.data(), air.advert.size());
  NimBLEDevice::getAdvertising()->setAdvertisementData(d);
}
bool sending() { return running() && wantAir && conn < 0; }

// ---------------------------------------------------------------- the joke device
static bool caught = false;
static uint32_t metAt = 0, pokedAt = 0;
bool startJoke(const String& name) {
  stopJoke();
  if (running()) return false;
  conn = -1;
  safe = tune = poked = caught = false;
  pokedAt = 0;
  now = JOKE;
  swapIn((Kind)JOKE);  // an empty set, so that nobody who taps ends up among the owner's phones
  bt::begin(name.c_str());
  ownAddress(JOKE);
  NimBLEDevice::setSecurityAuth(false, false, true);
  NimBLEDevice::createServer()->setCallbacks(&server, false);
  send(forKeys(REMOTE, name));  // phones list what says it has keys. There are none: whoever connects finds nothing
  if (NimBLEDevice::isInitialized()) return true;
  stopJoke();
  return false;
}
void renameJoke(const String& name) {
  if (!joking()) return;
  NimBLEDevice::setDeviceName(name.c_str());
  send(forKeys(REMOTE, name));
}
void stopJoke() {
  if (!joking()) return;
  wantAir = false;
  conn = -1;
  ble_svc_gap_device_appearance_set(0);
  NimBLEDevice::deinit(true);
  swapOut(-1);
  now = -1;
  bt::end();
}
bool joking() { return now == JOKE; }
bool jokeCaught() { return std::exchange(caught, false); }
static void pollJoke(uint32_t t) {
  if (poked.exchange(false)) {
    caught |= !pokedAt || t - pokedAt > 8000;  // a phone that keeps trying counts once
    metAt = t;
    pokedAt = t | 1;
  }
  if (conn >= 0 && t - metAt > 4000) { metAt += 1000; NimBLEDevice::getServer()->disconnect(conn); }
}

static bool notify(NimBLECharacteristic* c, const uint8_t* d, size_t n) { return c && c->notify(d, n); }

void poll() {
  // After a restart that came in the middle of all this, the usual pairings go back where they belong.
  static bool looked = false;
  if (!looked) {
    looked = true;
    if (!up() && LittleFS.exists(USUAL)) {
      bool link = bt::on();  // the phone link is faster than we are and has read the wrong ones
      if (link) { bt::begin("T-Kit"); NimBLEDevice::deinit(true); }
      swapOut(-1);
      if (link) bt::end();
    }
  }
  if (!up()) return;
  uint32_t t = millis();
  if (joking()) pollJoke(t);
  if (airUntil && (int32_t)(t - airUntil) >= 0) { airUntil = 0; wantAir = false; NimBLEDevice::getAdvertising()->stop(); }
  if (conn < 0) {
    qLen = 0;
    if (wantAir && !NimBLEDevice::getAdvertising()->isAdvertising() && t - airSince > 300) { slow = false; airSince = t; fly(); }  // whoever was here has left
    if (wantAir && !air.ms && !slow && t - airSince > 30000) { slow = true; fly(); }
    return;
  }
  if (tune) {  // only now that it is paired: asking earlier breaks reconnecting
    tune = false;
    NimBLEDevice::getServer()->updateConnParams(conn, 12, 12, 30, 600);
  }
  if (t - rssiAt > 1500) {
    rssiAt = t;
    int8_t v;
    if (ble_gap_conn_rssi(conn, &v) == 0) rssi = v;
    static uint32_t battAt = 0;
    if (hid && safe && t - battAt > 60000) { battAt = t; hid->setBatteryLevel(power.percent, true); }
  }
  if (now == PAD && memcmp(padNow, lastPad, 7) && t - padAt >= 10 && notify(io, padNow, 7)) { memcpy(lastPad, padNow, 7); padAt = t; }
  while (qLen && (int32_t)(t - qAt) >= 0) {
    Report& r = queue[qHead];
    if (!notify(io, r.d, r.n)) break;  // its buffers are full, try again next time
    qAt = t + r.gap;
    qHead = (qHead + 1) % 24;
    qLen--;
  }
}

static void push(std::initializer_list<uint8_t> d, uint8_t gap) {
  if (link() < 2 || qLen >= 24) return;
  Report& r = queue[(qHead + qLen++) % 24];
  r.n = d.size();
  r.gap = gap;
  std::copy(d.begin(), d.end(), r.d);
}
static bool room() { return qLen <= 22; }  // a press never goes without its release
void media(uint16_t u) { if (now == REMOTE && room()) { push({(uint8_t)u, (uint8_t)(u >> 8)}, 30); push({0, 0}, 12); } }
void key(uint8_t c, uint8_t mod) { if (now == SLIDES && room()) { push({mod, 0, c, 0, 0, 0, 0, 0}, 30); push({0, 0, 0, 0, 0, 0, 0, 0}, 12); } }
void wheel(bool down, int tenths) {
  if (now != WHEEL) return;
  uint16_t v = (down ? 1 : 0) | (uint16_t)(tenths << 1);
  push({(uint8_t)v, (uint8_t)(v >> 8)}, 8);
}
void pad(uint16_t b, uint8_t hat, int8_t x, int8_t y) {
  const uint8_t d[7] = {(uint8_t)b, (uint8_t)(b >> 8), hat, (uint8_t)x, (uint8_t)y, 0, 0};
  memcpy(padNow, d, 7);
}
void midi(uint8_t status, uint8_t d1, uint8_t d2) {
  if (now != MIDI) return;
  uint16_t t = millis() & 0x1FFF;
  push({(uint8_t)(0x80 | t >> 7), (uint8_t)(0x80 | (t & 0x7F)), status, (uint8_t)(d1 & 0x7F), (uint8_t)(d2 & 0x7F)}, 0);
}
int heardNote() { return midiIn.exchange(-1); }
void sensor(int battery, float temp, int number) {
  if (now != SENSOR || !batt) return;
  uint8_t b = constrain(battery, 0, 100);
  int16_t w = isnan(temp) ? (int16_t)0x8000 : lroundf(temp * 100);  // 0x8000 means "not known"
  std::string n = std::to_string(number);
  batt->setValue(&b, 1);
  warm->setValue((uint8_t*)&w, 2);
  num->setValue(n);
  if (conn < 0) return;
  batt->notify();
  warm->notify();
  num->notify();
}
bool takeNote(String& out) {
  if (!noted.exchange(false)) return false;
  char b[sizeof noteBuf];
  portENTER_CRITICAL(&mux);
  memcpy(b, noteBuf, sizeof b);
  portEXIT_CRITICAL(&mux);
  out = ui::ascii(b);
  out.trim();
  return out.length() > 0;
}
void forget(Kind k) {
  if (k == now) return;
  if (LittleFS.exists(pairsPath(k))) LittleFS.remove(pairsPath(k));
}
int bonds(Kind k) { return k == now && k <= MIDI ? NimBLEDevice::getNumBonds() : readPairs(pairsPath(k), false); }

// ---------------------------------------------------------------- building packets
bool put(Bytes& b, uint8_t type, const void* d, size_t n) {
  if (b.size() + n + 2 > 31) return false;
  b.push_back(n + 1);
  b.push_back(type);
  b.insert(b.end(), (const uint8_t*)d, (const uint8_t*)d + n);
  return true;
}
static Bytes begun() { return {0x02, 0x01, 0x06}; }
static void putName(Packet& p, const String& name) {
  if (put(p.advert, 0x09, name.c_str(), name.length())) return;
  put(p.more, 0x09, name.c_str(), min<size_t>(name.length(), 29 - p.more.size()));
}
Packet forKeys(Kind k, const String& name) {
  Packet p;
  p.ms = 0;
  p.advert = begun();
  if (k == MIDI) {
    NimBLEUUID u(MIDI_SERVICE);
    put(p.advert, 0x07, u.getValue(), 16);
  } else {
    const uint8_t u[] = {0x12, 0x18}, l[] = {(uint8_t)HIDS[k].looks, (uint8_t)(HIDS[k].looks >> 8)};
    put(p.advert, 0x03, u, 2);
    put(p.advert, 0x19, l, 2);
  }
  putName(p, name);
  return p;
}
Bytes iBeacon(const uint8_t uuid[16], uint16_t major, uint16_t minor) {
  Bytes b = begun();
  uint8_t d[25] = {0x4C, 0x00, 0x02, 0x15};
  memcpy(d + 4, uuid, 16);
  d[20] = major >> 8; d[21] = major;
  d[22] = minor >> 8; d[23] = minor;
  d[24] = (uint8_t)-59;  // how loud it is one metre away
  put(b, 0xFF, d, sizeof d);
  return b;
}
static const char* const URL_PRE[] = {"http://www.", "https://www.", "http://", "https://"};
static const char* const URL_END[] = {".com/", ".org/", ".edu/", ".net/", ".info/", ".biz/", ".gov/", ".com", ".org", ".edu", ".net", ".info", ".biz", ".gov"};
Bytes webBeacon(const String& url) {
  Bytes d = {0xAA, 0xFE, 0x10, (uint8_t)-18};
  int pre = 3, at = 0;  // no scheme typed: https
  for (int i = 0; i < 4; i++) if (url.startsWith(URL_PRE[i])) { pre = i; at = strlen(URL_PRE[i]); break; }
  d.push_back(pre);
  while (at < (int)url.length()) {
    int hit = -1;
    for (int k = 0; k < 14 && hit < 0; k++) if (url.startsWith(URL_END[k], at)) hit = k;
    if (hit >= 0) { d.push_back(hit); at += strlen(URL_END[hit]); }
    else d.push_back(url[at++]);
  }
  Bytes b = begun();
  const uint8_t u[] = {0xAA, 0xFE};
  put(b, 0x03, u, 2);
  if (d.size() < 6 || !put(b, 0x16, d.data(), d.size())) return {};
  return b;
}
Bytes homeButton(const String& name, uint8_t count, uint8_t battery, uint8_t event, int8_t steps) {
  Bytes b = begun(), d = {0xD2, 0xFC, 0x44, 0x00, count, 0x01, battery};  // BTHome version 2, sends only now and then
  if (steps) d.insert(d.end(), {0x3C, (uint8_t)(steps < 0 ? 1 : 2), (uint8_t)abs(steps)});
  else d.insert(d.end(), {0x3A, event});
  put(b, 0x16, d.data(), d.size());
  put(b, 0x09, name.c_str(), min<size_t>(name.length(), 29 - b.size()));
  return b;
}
Packet forSensor(const String& name, int battery, float temp, int number) {
  Packet p;
  p.advert = begun();
  const uint8_t u[] = {0x0F, 0x18, 0x1A, 0x18}, l[] = {0x40, 0x05};
  put(p.advert, 0x03, u, 4);
  Bytes d = {0xD2, 0xFC, 0x40};
  if (battery >= 0) d.insert(d.end(), {0x01, (uint8_t)battery});
  if (!isnan(temp)) { int16_t w = lroundf(temp * 100); d.insert(d.end(), {0x02, (uint8_t)w, (uint8_t)(w >> 8)}); }
  if (number >= 0) d.insert(d.end(), {0x3D, (uint8_t)number, (uint8_t)(number >> 8)});
  if (d.size() > 3) put(p.advert, 0x16, d.data(), d.size());
  put(p.more, 0x19, l, 2);
  put(p.more, 0x09, name.c_str(), min<size_t>(name.length(), 29 - p.more.size()));
  return p;
}
Packet forOwn(const String& name, uint16_t looks, const String& text, int battery, int number, const String& url) {
  Packet p;
  p.advert = begun();
  const uint8_t l[] = {(uint8_t)looks, (uint8_t)(looks >> 8)};
  if (looks) put(p.advert, 0x19, l, 2);
  put(p.advert, 0x09, name.c_str(), min<size_t>(name.length(), 29 - p.advert.size()));
  if (battery >= 0) { const uint8_t d[] = {0x0F, 0x18, (uint8_t)battery}; put(p.more, 0x16, d, 3); }
  if (number >= 0) { const uint8_t d[] = {0xD2, 0xFC, 0x40, 0x3D, (uint8_t)number, (uint8_t)(number >> 8)}; put(p.more, 0x16, d, 6); }
  if (url.length()) { Bytes w = webBeacon(url); if (w.size()) p.more.assign(w.begin() + 3, w.end()); }
  if (text.length()) {  // 0xFFFF is the company number set aside for tests
    Bytes d = {0xFF, 0xFF};
    for (size_t i = 0; i < min<size_t>(text.length(), 27); i++) d.push_back(text[i]);
    put(p.more, 0xFF, d.data(), d.size());
  }
  return p;
}

// ---------------------------------------------------------------- in plain words
const Look LOOKS[] = {
    {"a lamp", 0x0580, Icon::Light}, {"a sensor", 0x0540, Icon::Sensor}, {"a phone", 0x0040, Icon::Phone}, {"a watch", 0x00C0, Icon::Watch},
    {"a clock", 0x0100, Icon::Clock}, {"a computer", 0x0080, Icon::Laptop}, {"a remote", 0x0180, Icon::Ir}, {"a tag", 0x0200, Icon::Tag},
    {"a music player", 0x0280, Icon::Music}, {"a speaker", 0x0841, Icon::Speaker}, {"headphones", 0x0943, Icon::Headphones}, {"a gamepad", 0x03C4, Icon::Game},
    {"a keyboard", 0x03C1, Icon::Keyboard}, {"a mouse", 0x03C2, Icon::Mouse}, {"a screen", 0x0140, Icon::Tv}, {"a car", 0x08C0, Icon::Car},
    {"a door", 0x0700, Icon::Door}, {"a heart monitor", 0x0340, Icon::Heart}, {"something new", 0, Icon::Star}};
const int LOOK_N = sizeof LOOKS / sizeof *LOOKS;

static String looksLike(uint16_t c) {
  for (int i = 0; i < LOOK_N; i++) if (LOOKS[i].code == c) return LOOKS[i].name;
  return c == 0x03CA ? "a slides clicker" : c == 0x03C0 ? "a wheel for a PC" : "device kind " + String(c);
}
static String number(uint16_t v) { return String(v); }
static void say(const Bytes& b, bool more, std::vector<Part>& out) {
  auto u16 = [&](size_t i) -> uint16_t { return i + 1 < b.size() ? b[i] | b[i + 1] << 8 : 0; };
  for (size_t i = 0; i + 1 < b.size();) {
    size_t n = b[i], end = min(b.size(), i + 1 + n), d = i + 2;
    if (!n) break;
    Part p{(uint8_t)i, (uint8_t)(end - i), more, col::dim, "", ""};
    uint8_t t = b[i + 1];
    if (t == 0x01) { p.title = "Hello"; p.words = "Anyone may find me"; p.color = rgb(120, 134, 170); }
    else if (t == 0x09) { p.title = "Name"; p.words = String((const char*)&b[d], end - d); p.color = rgb(56, 189, 248); }
    else if (t == 0x19) { p.title = "Kind"; p.words = "I am " + looksLike(u16(d)); p.color = rgb(251, 191, 36); }
    else if (t == 0x03) {
      p.title = "Can do";
      for (size_t k = d; k + 1 < end; k += 2) {
        uint16_t u = u16(k);
        p.words += String(p.words.length() ? ", " : "") + (u == 0x1812 ? "keys and knobs" : u == 0x180F ? "battery" : u == 0x181A ? "temperature" : u == 0xFEAA ? "web address" : "service " + String(u, HEX));
      }
      p.color = rgb(167, 139, 250);
    } else if (t == 0x07) { p.title = "Can do"; p.words = "music notes (MIDI)"; p.color = rgb(167, 139, 250); }
    else if (t == 0x16) {
      uint16_t u = u16(d);
      p.color = rgb(74, 222, 128);
      p.title = "News";
      if (u == 0x180F && d + 2 < end) p.words = "My battery is at " + number(b[d + 2]) + " %";
      else if (u == 0xFEAA) {
        p.words = d + 4 < end && b[d + 4] < 4 ? URL_PRE[b[d + 4]] : "";
        for (size_t k = d + 5; k < end; k++) p.words += b[k] < 14 ? String(URL_END[b[k]]) : String((char)b[k]);
        p.title = "Address";
      } else if (u == 0xFCD2) {
        p.title = "Home";
        for (size_t k = d + 3; k < end;) {
          uint8_t o = b[k++];
          String s;
          static const char* const PRESS[] = {"no press", "pressed", "pressed twice", "pressed 3 times", "long press"};
          if (o == 0x00) k++;
          else if (o == 0x01) s = "battery " + number(b[k++]) + " %";
          else if (o == 0x02) { s = String((int16_t)u16(k) / 100.0f, 1) + " C"; k += 2; }
          else if (o == 0x3D) { s = "number " + number(u16(k)); k += 2; }
          else if (o == 0x3A) { s = b[k] < 5 ? PRESS[b[k]] : "held"; k++; }
          else if (o == 0x3C) { s = "turned " + String(b[k] == 1 ? "left " : "right ") + number(k + 1 < end ? b[k + 1] : 0); k += 2; }
          else break;
          if (s.length()) p.words += (p.words.length() ? ", " : "") + s;
        }
      }
    } else if (t == 0xFF && u16(d) == 0x004C && end - d >= 25) {
      p.title = "iBeacon";
      p.words = "Place " + number(b[d + 20] << 8 | b[d + 21]) + ", spot " + number(b[d + 22] << 8 | b[d + 23]);
      p.color = rgb(74, 222, 128);
    } else if (t == 0xFF && u16(d) == 0xFFFF) { p.title = "Says"; p.words = String((const char*)&b[d + 2], end - d - 2); p.color = rgb(244, 114, 182); }
    p.words = ui::ascii(p.words);
    out.push_back(p);
    i = end;
  }
}
std::vector<Part> explain(const Packet& p) {
  std::vector<Part> out;
  say(p.advert, false, out);
  say(p.more, true, out);
  return out;
}
}  // namespace maker
