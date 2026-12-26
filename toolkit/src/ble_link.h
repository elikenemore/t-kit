#pragma once
// A connection to one device that the user picked, for "Look inside" and the mouse tester.
// Every NimBLE client call waits for an answer, so all of them happen in a task of its own. The app only
// reads the results. Looking inside never writes: the one thing it may ask for is a running heart rate or the like.
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <atomic>
#include "ble_decode.h"

namespace ble {
struct Row {               // one value of the device
  uint16_t svc, id;        // 16-bit numbers, 0 = a private one, see uuid
  char uuid[37], home[37]; // its number and that of its service
  uint8_t v[64];
  uint16_t n, full;        // bytes kept here, bytes it has
  int16_t rc;              // 0 = read. Else why not
  uint16_t handle;
  bool read, push, live;   // can be read, can send by itself, does so now
  uint32_t at;
};

class Link : NimBLEClientCallbacks {
 public:
  enum State : uint8_t { IDLE, CONNECTING, PAIRING, READING, READY, FAILED, GONE };
  static constexpr int ROWS = 80;
  std::atomic<State> state{IDLE};
  std::atomic<int> why{0}, count{0}, rev{0}, rssi{0}, watch{-1};
  // The tester. The app takes the movement with exchange(0).
  std::atomic<int32_t> dx{0}, dy{0}, wheel{0}, pan{0};
  std::atomic<uint32_t> buttons{0}, reports{0}, pressed{0};  // pressed and tapped also keep what was let go again before the app looked
  std::atomic<uint8_t> tapped{0};
  std::atomic<int> battery{-1}, media{0};
  std::atomic<bool> hasMouse{false}, hasKeys{false};
  struct Now { uint8_t mods, key[6], keys, raw[12], n, id; };  // what is pressed at this moment, and the last bytes

  bool busy() const { return alive_; }
  bool testing() const { return test_; }
  bool start(const uint8_t addr[6], uint8_t type, bool test) {
    if (alive_) return false;
    if (!rows_) rows_ = (Row*)ps_calloc(ROWS, sizeof(Row));
    if (!maps_) maps_ = (HidMap*)ps_calloc(2, sizeof(HidMap));
    if (!rows_ || !maps_) return false;
    ble_addr_t to;
    to.type = type;
    memcpy(to.val, addr, 6);
    peer_ = NimBLEAddress(to);  // not NimBLEAddress(addr, type): that one takes the bytes the other way round
    test_ = test;
    quit_ = false;
    why = count = rssi = media = 0;
    watch = battery = -1;
    dx = dy = wheel = pan = 0;
    buttons = reports = pressed = 0;
    tapped = 0;
    hasMouse = hasKeys = false;
    now_ = {};
    rev++;
    state = CONNECTING;
    alive_ = true;
    if (xTaskCreatePinnedToCore([](void* p) { ((Link*)p)->run(); }, "ble link", 6144, this, 1, nullptr, 1) != pdPASS) { alive_ = false; state = FAILED; return false; }
    return true;
  }
  void stop() { quit_ = true; }
  // Call often after stop(): breaks off whatever the task is waiting for. It can start waiting again just after, hence again and again.
  void kick() {
    if (!alive_ || !quit_ || millis() - kicked_ < 80) return;
    kicked_ = millis();
    Hold h(ctl_);
    if (!client_) return;
    if (client_->isConnected()) client_->disconnect(); else client_->cancelConnect();
  }
  void end() {  // waits for the task, then frees everything
    stop();
    for (uint32_t t = millis(); alive_ && millis() - t < 15000; delay(10)) kick();
    if (alive_) return;
    free(rows_);
    free(maps_);
    rows_ = nullptr;
    maps_ = nullptr;
    count = 0;
    state = IDLE;
  }
  bool row(int i, Row& r) {
    Hold h(data_);
    if (!rows_ || i < 0 || i >= count) return false;
    r = rows_[i];
    return true;
  }
  Now now() { Hold h(data_); return now_; }

 private:
  struct Hold {
    SemaphoreHandle_t s;
    Hold(SemaphoreHandle_t s) : s(s) { xSemaphoreTake(s, portMAX_DELAY); }
    ~Hold() { xSemaphoreGive(s); }
  };
  SemaphoreHandle_t data_ = xSemaphoreCreateMutex(), ctl_ = xSemaphoreCreateMutex();
  std::atomic<bool> alive_{false}, quit_{false}, gone_{false};
  bool test_ = false;
  uint32_t kicked_ = 0;
  NimBLEAddress peer_, id_;         // id_ = its lasting address, once pairing has told it
  NimBLEClient* client_ = nullptr;  // changed by the task only, under ctl_
  Row* rows_ = nullptr;
  HidMap* maps_ = nullptr;
  Now now_ = {};

  bool stopNow() { return quit_ || !client_->isConnected(); }
  void onDisconnect(NimBLEClient*, int reason) override { if (!why) why = reason; gone_ = true; }

  void noteId() {
    const NimBLEAddress a = client_->getConnInfo().getIdAddress();
    if (!a.isNull()) id_ = a;
  }

  // The library's own read starts pairing when the device refuses. This one only reports it.
  struct Answer { TaskHandle_t task; int rc = 0; uint8_t v[512]; uint16_t n = 0; std::atomic<bool> done{false}; };
  static int answered(uint16_t, const ble_gatt_error* e, ble_gatt_attr* a, void* p) {
    Answer* r = (Answer*)p;
    r->rc = e->status;
    if (!e->status && a) ble_hs_mbuf_to_flat(a->om, r->v, sizeof r->v, &r->n);
    TaskHandle_t t = r->task;
    r->done = true;  // r may be gone after this
    xTaskNotifyGive(t);
    return 0;
  }
  void readRow(int i, Answer& r) {
    r.task = xTaskGetCurrentTaskHandle();
    r.rc = 0;
    r.n = 0;
    r.done = false;
    int rc = ble_gattc_read(client_->getConnHandle(), rows_[i].handle, answered, &r);
    if (!rc) while (!r.done) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));  // the stack always answers: value, end of the link, or 30 s
    store(i, r.v, r.n, rc ? rc : r.rc);
  }
  void store(int i, const uint8_t* d, size_t n, int rc, bool live = false) {
    Hold h(data_);
    if (!rows_ || i >= ROWS) return;
    Row& r = rows_[i];
    r.rc = rc;
    if (!rc) {
      r.full = n;
      r.n = n < sizeof r.v ? n : sizeof r.v;
      memcpy(r.v, d, r.n);
    }
    r.live |= live;
    r.at = millis();
    rev++;
  }

  void run() {
    NimBLEClient* c = NimBLEDevice::createClient();
    { Hold h(ctl_); client_ = c; }
    bool good = false;
    if (c) {
      const int bonds = NimBLEDevice::getNumBonds();
      id_ = NimBLEAddress();
      c->setClientCallbacks(this, false);
      c->setConnectTimeout(6000);
      c->setConnectRetries(1);
      c->setConnectionParams(test_ ? 6 : 12, test_ ? 12 : 24, 0, 400);
      if (!quit_ && c->connect(peer_)) {
        why = 0;
        gone_ = false;
        good = test_ ? listen() : lookInside();
        if (good && !stopNow()) { state = READY; stay(); }
        noteId();
        if (c->isConnected()) c->disconnect();
        for (int k = 0; k < 500 && !gone_; k++) vTaskDelay(pdMS_TO_TICKS(10));
        // Pairing leaves keys behind. They are of no use later and would fill the store. Those of the phone link stay.
        if (NimBLEDevice::getNumBonds() > bonds && !id_.isNull()) NimBLEDevice::deleteBond(id_);
      } else why = c->getLastError();
      Hold h(ctl_);
      client_ = nullptr;
      NimBLEDevice::deleteClient(c);
    } else why = -1;
    state = quit_ ? IDLE : good ? GONE : FAILED;
    alive_ = false;
    vTaskDelete(nullptr);
  }

  static bool measures(uint16_t id) {  // standard values that are only ever sent, never read
    return id == 0x2A37 || id == 0x2A1C || id == 0x2A9D || id == 0x2A63 || id == 0x2A5B || id == 0x2A53 || id == 0x2A5E || id == 0x2A5F || id == 0x2A35 || id == 0x2ACD || id == 0x2AD2;
  }
  NimBLERemoteCharacteristic* find(int i) {
    for (auto* s : client_->getServices()) for (auto* c : s->getCharacteristics()) if (c->getHandle() == rows_[i].handle) return c;
    return nullptr;
  }
  void follow(int i) {  // ask for a value that comes by itself
    NimBLERemoteCharacteristic* c = find(i);
    if (c) c->subscribe(c->canNotify(), [this, i](NimBLERemoteCharacteristic*, uint8_t* d, size_t n, bool) { store(i, d, n, 0, true); });
  }

  bool lookInside() {
    state = READING;
    Answer* a = new Answer;
    for (NimBLERemoteService* s : client_->getServices(true)) {
      if (stopNow() || count >= ROWS) break;
      for (NimBLERemoteCharacteristic* c : s->getCharacteristics(true)) {
        const int i = count;
        if (stopNow() || i >= ROWS) break;
        {
          Hold h(data_);
          Row& r = rows_[i];
          memset(&r, 0, sizeof r);
          const NimBLEUUID u = c->getUUID(), su = s->getUUID();
          if (u.bitSize() == 16) r.id = le16(u.getValue());
          if (su.bitSize() == 16) r.svc = le16(su.getValue());
          put(r.uuid, u.toString().c_str());
          put(r.home, su.toString().c_str());
          r.handle = c->getHandle();
          r.read = c->canRead();
          r.push = c->canNotify() || c->canIndicate();
          r.rc = -1;
        }
        if (rows_[i].read) readRow(i, *a);
        count = i + 1;
        rev++;
      }
    }
    delete a;
    for (int i = 0; i < count && !stopNow(); i++) if (rows_[i].id == 0x2A37) follow(i);
    return count > 0 && client_->isConnected();
  }

  bool listen() {
    state = PAIRING;
    // Pairing with keeping the keys, as mice expect it. Only when the store is full nothing is kept: a new key would push out one of a phone.
    NimBLEDevice::setSecurityAuth(NimBLEDevice::getNumBonds() < CONFIG_BT_NIMBLE_MAX_BONDS, false, true);
    const bool paired = client_->secureConnection();
    NimBLEDevice::setSecurityAuth(true, false, true);  // as the phone link has it
    if (!paired) { if (!why) why = client_->getLastError(); return false; }
    noteId();
    state = READING;
    int maps = 0, heard = 0;
    for (NimBLERemoteService* s : client_->getServices(true)) {
      if (stopNow()) return false;
      if (s->getUUID() == NimBLEUUID((uint16_t)0x180F))
        if (auto* c = s->getCharacteristic((uint16_t)0x2A19)) {
          NimBLEAttValue v = c->readValue();
          if (v.size() && v.data()[0] <= 100) battery = v.data()[0];
          if (c->canNotify()) c->subscribe(true, [this](NimBLERemoteCharacteristic*, uint8_t* d, size_t n, bool) { if (n && d[0] <= 100) battery = d[0]; });
        }
      if (s->getUUID() != NimBLEUUID((uint16_t)0x1812) || maps >= 2) continue;
      auto* rm = s->getCharacteristic((uint16_t)0x2A4B);
      if (!rm) continue;
      NimBLEAttValue v = rm->readValue();
      const HidMap& m = maps_[maps];
      hidMap(v.data(), v.size(), maps_[maps]);
      if (!m.mouse && !m.keyboard && !m.media) continue;
      maps++;
      hasMouse = hasMouse || m.mouse;
      hasKeys = hasKeys || m.keyboard || (m.media && !m.mouse);
      for (NimBLERemoteCharacteristic* c : s->getCharacteristics(true)) {
        if (stopNow()) return false;
        if (c->getUUID() != NimBLEUUID((uint16_t)0x2A4D) || !c->canNotify()) continue;
        // The report number is not in the bytes that arrive, it stands in a descriptor.
        NimBLERemoteDescriptor* ref = c->getDescriptor(NimBLEUUID((uint16_t)0x2908));
        NimBLEAttValue w = ref ? ref->readValue() : NimBLEAttValue();
        const uint8_t id = w.size() ? w.data()[0] : 0;
        if (!m.uses(id)) continue;
        heard += c->subscribe(true, [this, &m, id](NimBLERemoteCharacteristic*, uint8_t* d, size_t n, bool) { report(m, id, d, n); });
      }
    }
    if (!heard && !why) why = -2;  // paired, but nothing in it that this app understands
    return heard && client_->isConnected();
  }
  void report(const HidMap& m, uint8_t id, const uint8_t* d, size_t n) {  // in the Bluetooth task
    const HidNews w = hidRead(m, id, d, n);
    dx += w.dx;
    dy += w.dy;
    wheel += w.wheel;
    pan += w.pan;
    if (w.clicked) { buttons = w.buttons; pressed |= w.buttons; }
    if (w.typed && w.keys) tapped = w.key[w.keys - 1];
    if (w.mediaKey) media = w.media;
    {
      Hold h(data_);
      if (w.typed) { now_.mods = w.mods; now_.keys = w.keys; memcpy(now_.key, w.key, sizeof now_.key); }
      now_.id = id;
      now_.n = n < sizeof now_.raw ? n : sizeof now_.raw;
      memcpy(now_.raw, d, now_.n);
    }
    reports++;
  }

  void stay() {  // until the app stops it or the device leaves
    Answer* a = new Answer;
    uint32_t at = 0;
    int asked = -1;
    while (!stopNow()) {
      vTaskDelay(pdMS_TO_TICKS(50));
      if (millis() - at < 700) continue;
      at = millis();
      const int r = client_->getRssi(), w = watch;
      if (r) rssi = r;
      if (test_ || w < 0 || w >= count) continue;
      if (rows_[w].read && !rows_[w].live) readRow(w, *a);
      else if (!rows_[w].live && asked != w && measures(rows_[w].id)) { asked = w; follow(w); }
    }
    delete a;
  }
};
}  // namespace ble
