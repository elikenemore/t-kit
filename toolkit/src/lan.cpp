#include "lan.h"
#include <LittleFS.h>
#include <WiFi.h>
#include <atomic>
#include <esp_heap_caps.h>
#include <esp_netif.h>
#include <esp_netif_net_stack.h>
#include <lwip/etharp.h>
#include <lwip/sockets.h>
#include <lwip/tcpip.h>
#include "makers.gen.h"
#include "nat.h"

namespace lan {
constexpr int MAX_KNOWN = 400, RING = 64, PASSES = 3;
static_assert(MAX_KNOWN > MAX_HOSTS + 64, "those that are here must never push each other out");
constexpr uint32_t PACE = 8, ROUND = 4000;  // ms between two questions, and between two to the same device
static const char* const FILE_ = "/lan.txt";
enum { FROM_DHCP = 1, FROM_WINDOWS, FROM_ROUTER, FROM_ITSELF, FROM_HOME, SURE };  // whose word for its name counts more

struct Seen { uint32_t ip; uint8_t mac[6]; char name[26]; };
struct Known { uint8_t mac[6]; bool router; char name[32]; };
struct Memory {  // stays: the network task may still be writing into the ring when we stop
  Host host[MAX_HOSTS];
  Seen ring[RING], late[8];  // late: named themselves before they had an address
  Known known[MAX_KNOWN];
};
static Memory* m = nullptr;
static std::atomic<uint32_t> head{0}, tail{0};
static bool on = false, close_ = false, dirty = false, read_ = false, knownNet = false, netSaid = false;
static int n = 0, knownN = 0, lateN = 0, sock = -1, pass = 0;
static uint32_t self = 0, gate = 0, mask_ = 0, dns = 0;
static uint32_t base = 0, size_ = 0, next = 0;  // the addresses to ask: base + 1 to base + size_, as plain numbers
static uint32_t paceAt = 0, slowAt = 0, judgeAt = 0, savedAt = 0, settledAt = 0, polledAt = 0, badAt = 0, gateAt = 0;
static News waiting[4];
static int newsN = 0;

// ---------------------------------------------------------------- questions to the whole network, sent by the network task
static struct { struct netif* to; uint32_t ip[12]; std::atomic<int> count; } batch;
static void sendBatch(void*) {
  int k = batch.count;
  if (batch.to && netif_is_up(batch.to) && netif_is_link_up(batch.to)) for (int i = 0; i < k; i++) { ip4_addr_t a = {batch.ip[i]}; etharp_request(batch.to, &a); }
  batch.count = 0;
}
static int asking = 0;
static bool ask(uint32_t ip) { if (asking >= 12) return false; batch.ip[asking++] = ip; return true; }
static void flush() {
  if (!asking) return;
  esp_netif_t* h = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  batch.to = h ? (struct netif*)esp_netif_get_netif_impl(h) : nullptr;
  batch.count = asking;
  asking = 0;
  if (tcpip_callback(sendBatch, nullptr) != ERR_OK) batch.count = 0;
}
// Called by the network task for whatever says who it is
static void seen(uint32_t ip, const uint8_t* mac, const char* name) {
  uint32_t h = head.load(std::memory_order_relaxed);
  if (h - tail.load(std::memory_order_acquire) >= RING) return;
  Seen& s = m->ring[h % RING];
  s.ip = ip;
  memcpy(s.mac, mac, 6);
  smart::copy(s.name, name ? name : "");
  head.store(h + 1, std::memory_order_release);
}

// ---------------------------------------------------------------- what is remembered: who was here before, and names from the owner
static Known* find(const uint8_t* mac) {
  for (int i = 0; i < knownN; i++) if (!memcmp(m->known[i].mac, mac, 6)) return &m->known[i];
  return nullptr;
}
static bool here(const uint8_t* mac) {
  for (int i = 0; i < n; i++) if (!memcmp(m->host[i].mac, mac, 6)) return true;
  return false;
}
static Known* remember(const uint8_t* mac) {  // the last in the list is the one met last
  Known k = Known();
  memcpy(k.mac, mac, 6);
  int i = -1;
  if (Known* old = find(mac)) {
    k = *old;
    i = old - m->known;
    if (knownN > MAX_KNOWN * 3 / 4) dirty = true;  // before that the order doesn't matter
  } else {
    dirty = true;
    // Full: the one that was away longest goes. Better one that nobody named, and no router.
    for (int may = 0; may < 3 && i < 0 && knownN == MAX_KNOWN; may++)
      for (int j = 0; j < knownN && i < 0; j++) if ((may > 0 || !*m->known[j].name) && (may > 1 || !m->known[j].router) && !here(m->known[j].mac)) i = j;
    if (i < 0 && knownN == MAX_KNOWN) i = 0;
  }
  if (i >= 0) memmove(m->known + i, m->known + i + 1, sizeof(Known) * (--knownN - i));
  m->known[knownN] = k;
  return &m->known[knownN++];
}
static void load() {
  if (read_) return;
  read_ = true;
  knownN = 0;
  if (!LittleFS.exists(FILE_)) return;
  File f = LittleFS.open(FILE_);
  while (f && f.available() && knownN < MAX_KNOWN) {
    String s = f.readStringUntil('\n');
    Known k = Known();
    bool good = s.length() >= 14 && (s[0] == 'N' || s[0] == 'D');
    for (int i = 0; i < 12 && good; i++) {
      char c = s[2 + i];
      if (!isxdigit((uint8_t)c)) { good = false; break; }
      k.mac[i / 2] = k.mac[i / 2] << 4 | (c <= '9' ? c - '0' : (c | 32) - 'a' + 10);
    }
    if (!good) continue;
    k.router = s[0] == 'N';
    if (s.length() > 15) smart::plain(k.name, s.c_str() + 15);
    m->known[knownN++] = k;
  }
  if (f) f.close();
  dirty = false;
}
static void save() {
  if (!dirty) return;
  dirty = false;
  savedAt = millis();
  File f = LittleFS.open("/lan.tmp", "w");
  if (!f) return;
  bool good = true;
  for (int i = 0; i < knownN; i++) {
    const Known& k = m->known[i];
    good &= f.printf("%c %02x%02x%02x%02x%02x%02x %s\n", k.router ? 'N' : 'D', k.mac[0], k.mac[1], k.mac[2], k.mac[3], k.mac[4], k.mac[5], k.name) > 0;
  }
  f.close();
  if (good) LittleFS.rename("/lan.tmp", FILE_);
}
bool rename(const uint8_t* mac, const char* name) {
  if (!m) return false;
  load();
  Known* k = remember(mac);
  smart::plain(k->name, name);
  dirty = true;
  for (int i = 0; i < n; i++) if (!memcmp(m->host[i].mac, mac, 6)) { smart::copy(m->host[i].own, k->name); describe(m->host[i]); }
  save();
  return true;
}

// ---------------------------------------------------------------- the devices
Icon icon(Kind k) {
  static const Icon I[KINDS] = {Icon::Phone, Icon::Phone, Icon::Watch, Icon::Laptop, Icon::Tv, Icon::Speaker, Icon::Game, Icon::Flame, Icon::Light, Icon::Sensor, Icon::Home, Icon::Home, Icon::Laptop, Icon::Bolt, Icon::Laptop, Icon::Mask, Icon::Question, Icon::Wifi, Icon::Globe, Icon::Knob};
  return k < KINDS ? I[k] : Icon::Question;
}
void describe(Host& h) {
  if (!*h.maker) smart::copy(h.maker, makerOf(MAKERS_BIN, sizeof MAKERS_BIN, h.mac));
  if (h.kind == SELF || h.kind == ROUTER) { smart::copy(h.what, h.kind == SELF ? "This T-Kit" : "Router"); return; }
  const Rule* r = *h.own ? byName(h.own) : nullptr;
  if (!r) r = byName(h.name);
  const Rule* by = byMaker(h.maker);
  if (r && r->kind == GADGET && !strcmp(r->what, "Smart gadget") && by && by->kind != UNKNOWN) r = by;
  if (!r) r = by;
  h.kind = r ? r->kind : hidden(h.mac) ? HIDDEN : UNKNOWN;
  if (h.hintRank >= 5 || (h.hintRank && (h.kind == UNKNOWN || h.kind == HIDDEN || h.kind == GADGET))) { h.kind = h.hintKind; smart::copy(h.what, h.hint); }
  else if (r) smart::copy(h.what, r->what);
  else if (h.kind == HIDDEN) smart::copy(h.what, "Phone or tablet?");
  else if (*h.maker) snprintf(h.what, sizeof h.what, "%s device", h.maker);
  else smart::copy(h.what, "Unknown device");
}
void closely(bool on_) { close_ = on_; }
static uint32_t every() { return max<uint32_t>(close_ ? 1500 : ROUND, n * 40); }
static Host* at(uint32_t ip) {
  for (int i = 0; i < n; i++) if (m->host[i].ip == ip) return &m->host[i];
  return nullptr;
}
static void tell(News::What what, const Host& h) {
  if (newsN == 4) { memmove(waiting, waiting + 1, sizeof(News) * 3); newsN--; }
  News& w = waiting[newsN++];
  w.what = what;
  w.ip = h.ip;
  memcpy(w.mac, h.mac, 6);
  smart::copy(w.name, *h.own ? h.own : *h.name ? h.name : h.what);
}
bool news(News& out) {
  if (!newsN) return false;
  out = waiting[0];
  memmove(waiting, waiting + 1, sizeof(News) * --newsN);
  return true;
}
static void call(Host& h, const char* name, uint8_t rank) {
  if (!*name || rank < h.rank || h.kind == SELF) return;
  h.rank = rank;
  if (!strcmp(h.name, name)) return;
  smart::copy(h.name, name);
  describe(h);
}
void learn(uint32_t ip, const char* name, const char* what, Icon ic, int rank) {
  Host* h = on ? at(ip) : nullptr;
  if (!h || h->kind == SELF || h->kind == ROUTER || rank < 3) return;
  char clean[40];
  friendly(name, clean, sizeof clean);
  call(*h, rank > 9 ? name : clean, rank > 9 ? SURE : rank >= 5 ? FROM_HOME : FROM_DHCP);  // a low rank is one program on it, not the thing itself
  if (!*what || rank < h->hintRank || !strcmp(what, "Shared files") || !strcmp(what, "Network device") || (rank == h->hintRank && !strncmp(h->hint, what, sizeof h->hint - 1))) return;
  const Rule* r = byName(what);
  h->hintKind = r ? r->kind : ic == Icon::Tv ? TV : ic == Icon::Speaker || ic == Icon::Music ? SPEAKER : ic == Icon::Light ? LIGHT : ic == Icon::Laptop ? COMPUTER : ic == Icon::Phone ? PHONE : ic == Icon::Flame ? FIRE : GADGET;
  h->hintRank = rank;
  smart::copy(h->hint, what);
  describe(*h);
}
static void meet(const Seen& s, uint32_t now) {
  Host* h = at(s.ip);
  if (h && memcmp(h->mac, s.mac, 6)) {
    if (now - h->seen < 3000 || h->kind == SELF) return;  // two on one address: the one we know stays
    *h = m->host[--n];
    h = nullptr;
  }
  if (!h) {  // the same device with another address? Behind some repeaters many have the same one, those are not
    Host* one = nullptr;
    int same = 0;
    for (int i = 0; i < n; i++) if (!memcmp(m->host[i].mac, s.mac, 6)) { one = &m->host[i]; same++; }
    if (same == 1 && one->kind != SELF && one->kind != ROUTER && s.ip != gate && now - one->seen > 10000) {
      h = one;
      h->ip = s.ip;
      h->asks = h->hintRank = 0;
      h->rank = min<uint8_t>(h->rank, FROM_DHCP);  // what it says now counts more than the old name
      h->askAt = now;
    }
  }
  if (!h) {
    if (n >= MAX_HOSTS - (s.ip != gate && !at(gate))) return;  // one place is for the router
    h = &m->host[n++];
    *h = Host();
    h->ip = s.ip;
    memcpy(h->mac, s.mac, 6);
    h->first = h->countAt = now;
    h->askAt = now + 150;
    if (s.ip == gate) h->kind = ROUTER;
    if (Known* k = find(s.mac)) smart::copy(h->own, k->name);
    describe(*h);
    for (int i = 0; i < lateN; i++) if (!memcmp(m->late[i].mac, s.mac, 6)) call(*h, m->late[i].name, FROM_DHCP);
    h->told = settledAt && now - settledAt > max<uint32_t>(25000, size_ * 130) ? 0 : 1;  // not before every address was asked once more
  }
  if (h->quiet) {
    if (h->told == 2 || now - h->seen > 180000) h->first = now;  // it was away. A phone that sleeps for a minute was not
    h->quiet = false; h->steady = 0; if (h->told == 2) { h->told = 1; tell(News::BACK, *h); } }
  h->seen = now;
  if (now - h->countAt > every() / 2) { h->countAt = now; if (h->steady < 250) h->steady++; }
}

// ---------------------------------------------------------------- names
static bool atHome(uint32_t ip) { uint8_t b[4]; memcpy(b, &ip, 4); return b[0] == 10 || (b[0] == 192 && b[1] == 168) || (b[0] == 172 && (b[1] & 0xF0) == 16) || (b[0] == 100 && (b[1] & 0xC0) == 64); }
static void sendTo(uint32_t ip, uint16_t port, const uint8_t* b, size_t k) {
  sockaddr_in a = {};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = ip;
  sendto(sock, b, k, MSG_DONTWAIT, (sockaddr*)&a, sizeof a);
}
bool wake(const uint8_t* mac) {
  if (!on || sock < 0 || !net::connected()) return false;
  uint8_t b[102];
  memset(b, 0xFF, 6);
  for (int i = 1; i < 17; i++) memcpy(b + 6 * i, mac, 6);
  const int yes = 1;
  setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &yes, sizeof yes);
  for (int i = 0; i < 3; i++) for (uint32_t to : {self | ~mask_, 0xFFFFFFFFu}) sendTo(to, 9, b, sizeof b);
  return true;
}
static void askNames(uint32_t now) {
  static const uint16_t AFTER[] = {900, 1500, 2500, 5000, 20000};
  static uint32_t lastAt = 0;
  if (sock < 0 || now - lastAt < 25) return;
  for (int i = 0; i < n; i++) {
    Host& h = m->host[i];
    if (h.asks > 5 || h.kind == SELF || (int32_t)(now - h.askAt) < 0) continue;
    lastAt = now;
    h.askAt = now + (h.asks < 5 ? AFTER[h.asks] : 0);
    uint8_t b[96], w[50];
    if (h.rank < FROM_ROUTER && atHome(gate)) {
      size_t k = askName(b, sizeof b, h.ip, false);
      if (k) { sendTo(gate, 53, b, k); if (dns) sendTo(dns, 53, b, k); }
    }
    if (h.rank < FROM_ITSELF && h.asks) { size_t k = askName(b, sizeof b, h.ip, true); if (k) sendTo(h.ip, 5353, b, k); }
    if (!h.rank && h.asks > 1) sendTo(h.ip, 137, w, askWindows(w));
    h.asks++;
    return;
  }
}
static void listen() {
  uint8_t b[600];
  for (int i = 0; i < 6 && sock >= 0; i++) {
    sockaddr_in a = {};
    socklen_t al = sizeof a;
    int k = recvfrom(sock, b, sizeof b, MSG_DONTWAIT, (sockaddr*)&a, &al);
    if (k <= 0) return;
    const uint32_t from = a.sin_addr.s_addr;
    const uint16_t port = ntohs(a.sin_port);
    uint32_t ip = from;
    char name[40];
    uint8_t rank = 0;
    if (port == 137) rank = readWindows(b, k, name, sizeof name) ? FROM_WINDOWS : 0;
    else if (readName(b, k, ip, name, sizeof name)) rank = port == 53 && (from == gate || from == dns) ? FROM_ROUTER : port == 5353 && ip == from ? FROM_ITSELF : 0;
    if (!rank) continue;
    if (Host* h = at(ip)) call(*h, name, rank);
  }
}

// ---------------------------------------------------------------- life
static void reset(uint32_t now) {  // another network, or another address on it
  self = WiFi.localIP(); gate = WiFi.gatewayIP(); mask_ = WiFi.subnetMask();
  dns = WiFi.dnsIP();
  if (dns == gate || !atHome(dns)) dns = 0;  // never ask a server on the internet about the devices at home
  uint32_t wide = ~ntohl(mask_);
  if (wide > 1023) wide = 1023;  // big networks: only the part around us
  base = ntohl(self) & ~wide;
  size_ = wide > 1 ? wide - 1 : 0;
  n = pass = newsN = lateN = 0;
  next = 0;
  settledAt = 0;
  knownNet = netSaid = false;
  tail.store(head.load());
  paceAt = badAt = now;
  Host& me = m->host[n++];
  me = Host();
  me.ip = self;
  WiFi.macAddress(me.mac);
  me.kind = SELF;
  me.seen = me.first = now;
  me.told = 1;
  describe(me);
  if (sock >= 0) close(sock);
  sock = socket(AF_INET, SOCK_DGRAM, 0);
  if (sock < 0) return;
  sockaddr_in a = {};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = self;
  if (bind(sock, (sockaddr*)&a, sizeof a) < 0) { close(sock); sock = -1; }
}
bool start() {
  if (on) return true;
  if (!m) {
    m = (Memory*)heap_caps_calloc(1, sizeof(Memory), MALLOC_CAP_SPIRAM);
    if (!m) return false;
  }
  load();
  self = 0;
  n = newsN = pass = 0;
  settledAt = 0;
  close_ = false;
  on = true;
  nat::watch(seen);
  return true;
}
void stop() {
  if (!on) return;
  on = false;
  nat::watch(nullptr);
  if (sock >= 0) close(sock);
  sock = -1;
  save();
}
bool running() { return on; }
int progress() { return !self || !size_ ? 0 : settledAt ? 100 : min(99, (int)((pass * size_ + next) * 100 / (PASSES * size_))); }
int count() { int k = 0; if (m) for (int i = 0; i < n; i++) k += !m->host[i].quiet; return k; }

static void sweep(uint32_t now) {
  if (batch.count) return;  // the last ones are not sent yet
  if (pass < PASSES) {
    if ((int32_t)(now - paceAt) < 0) return;
    int due = min(10u, (now - paceAt) / PACE + 1);
    paceAt = now + PACE;
    if (!next && gate && !at(gate)) ask(gate);  // on a big network it can be outside of the part we ask
    while (due && next < size_) {
      uint32_t ip = htonl(base + 1 + next++);
      if (ip == self || (pass && at(ip))) continue;
      ask(ip);
      due--;
    }
    if (next >= size_) { next = 0; paceAt = now + 500; if (++pass == PASSES) settledAt = max<uint32_t>(1, now); }
  } else {
    // Those that are here every few seconds, to notice when one goes. The empty addresses slowly, for those that were asleep.
    const uint32_t each = every();
    int room = 4;
    if (gate && now - gateAt > 2000 && !at(gate)) { gateAt = now; ask(gate); }
    for (int i = 0; i < n && room; i++) {
      Host& h = m->host[i];
      bool late = !h.quiet && h.steady > 3 && now - h.seen > each * 2;
      if (h.kind == SELF || now - h.probed < (late ? 1000 : h.quiet && !close_ ? each * 2 : each)) continue;
      h.probed = now;
      ask(h.ip);
      room--;
    }
    if (now - slowAt >= 100 && size_) {
      slowAt = now;
      for (int i = 0; i < 20; i++) {
        if (next >= size_) next = 0;
        uint32_t ip = htonl(base + 1 + next++);
        if (!at(ip)) { ask(ip); break; }
      }
    }
  }
  flush();
}
static void judge(uint32_t now) {
  if (now - judgeAt < 500) return;
  judgeAt = now;
  m->host[0].seen = now;  // that is us
  Host* r = at(gate);
  if (r && !netSaid) {  // the router tells whether we were on this network before
    Known* k = find(r->mac);
    netSaid = true;
    knownNet = k && k->router;
  }
  const uint32_t each = every(), gone = close_ ? each * 5 : each * 7 / 2;
  if (gate && (!r || now - r->seen > each * 3 / 2)) badAt = now;  // it is our own Wi-Fi that is bad
  const bool good = now - badAt > gone;
  int notes = 8;  // in one go
  for (int i = 1; i < n; i++) {
    Host& h = m->host[i];
    if (netSaid && !h.noted) {
      if (knownNet && !find(h.mac)) h.fresh = true;  // on the first visit nobody is new, also not those that wake up later
      if (settledAt && notes) {
        notes--;
        h.noted = true;
        Known* k = remember(h.mac);
        if (&h == r && !k->router) k->router = dirty = true;
      }
    }
    if (!h.told && now - h.first > 2500) { h.told = 1; tell(News::JOINED, h); }
    if (h.quiet || !good) continue;
    bool sure = h.steady >= (close_ ? 3 : 6) && groupOf(h.kind) != PEOPLE && h.kind != HIDDEN;  // phones sleep, a thing on the mains doesn't
    if (now - h.seen > gone && sure) { h.quiet = true; h.told = 2; tell(News::QUIET, h); }
    else if (now - h.seen > max<uint32_t>(each * 10, 40000)) h.quiet = true;
  }
  if (dirty && now - savedAt > 20000) save();
}
void poll() {
  if (!on) return;
  if (!net::connected()) return;
  const uint32_t now = millis();
  if ((uint32_t)WiFi.localIP() != self || (uint32_t)WiFi.gatewayIP() != gate || (uint32_t)WiFi.subnetMask() != mask_) reset(now);
  if (now - polledAt > 2000) for (int i = 0; i < n; i++) if (!m->host[i].quiet) m->host[i].seen = badAt = now;  // it was us who didn't listen
  polledAt = now;
  uint32_t t = tail.load(std::memory_order_relaxed);
  for (int i = 0; i < 24 && t != head.load(std::memory_order_acquire); i++) {
    Seen s = m->ring[t % RING];
    tail.store(++t, std::memory_order_release);
    if (*s.name) {  // it asks for an address, and says its name
      char name[26];
      friendly(s.name, name, sizeof name);
      bool here = false;
      for (int k = 1; k < n; k++) if (!memcmp(m->host[k].mac, s.mac, 6)) { call(m->host[k], name, FROM_DHCP); here = true; }
      if (here) continue;
      if (lateN == 8) { memmove(m->late, m->late + 1, sizeof(Seen) * 7); lateN--; }
      m->late[lateN] = s;
      smart::copy(m->late[lateN++].name, name);
    } else if (s.ip && !((s.ip ^ self) & mask_)) meet(s, now);
  }
  listen();
  sweep(now);
  askNames(now);
  judge(now);
}
int snapshot(Host* out, int max) {
  if (!m) return 0;
  uint8_t order[MAX_HOSTS];
  int k = min(n, max);
  for (int i = 0; i < k; i++) order[i] = i;
  auto label = [](const Host& h) { return *h.own ? h.own : h.name; };
  std::sort(order, order + k, [&](uint8_t a, uint8_t b) {
    const Host &x = m->host[a], &y = m->host[b];
    Group gx = groupOf(x.kind), gy = groupOf(y.kind);
    if (gx != gy) return gx < gy;
    const char *p = label(x), *q = label(y);
    if (!*p != !*q) return *p != 0;
    int d = strcasecmp(p, q);
    return d ? d < 0 : ntohl(x.ip) < ntohl(y.ip);
  });
  for (int i = 0; i < k; i++) out[i] = m->host[order[i]];
  return k;
}
}  // namespace lan
