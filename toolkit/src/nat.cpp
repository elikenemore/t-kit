// Internet for guests. Every packet of the two networks passes here first, in the network library's own task, so nothing
// needs a lock. What a guest may not have never gets to the rest of the device.
#include <Arduino.h>
#include <atomic>
#include <esp_heap_caps.h>
#include <esp_netif.h>
#include <esp_netif_net_stack.h>
#include <lwip/dns.h>
#include <lwip/etharp.h>
#include <lwip/netif.h>
#include <lwip/pbuf.h>
#include <lwip/tcpip.h>
#include <netif/ethernet.h>
#include "nat.h"
#include "nat_core.h"

namespace nat {
static volatile bool wants = false, guarding = false, all = false, pages = false;
static struct netif *ap = nullptr, *sta = nullptr;
static Table* table = nullptr;
static std::atomic<Watch> watcher{nullptr};
static volatile uint32_t guests[16];  // allowed, in network order
static volatile uint64_t sentUp = 0, sentDown = 0;
static Visits visits;
static volatile struct { uint32_t ip, up, down; } meters[16];  // ip as a plain number
static struct { uint8_t mac[6]; char name[26]; } names[16];
static portMUX_TYPE namesLock = portMUX_INITIALIZER_UNLOCKED;

static uint32_t addr(struct netif* n) { return lwip_ntohl(netif_ip4_addr(n)->addr); }
static uint32_t mask(struct netif* n) { return lwip_ntohl(netif_ip4_netmask(n)->addr); }
static bool alive(struct netif* n) { return n && netif_is_up(n) && netif_is_link_up(n) && netif_ip4_addr(n)->addr; }

void want(bool on) { wants = on; }
bool wanted() { return wants; }
bool up() { return wants && guarding && table && alive(ap) && alive(sta) && ((addr(ap) ^ addr(sta)) & mask(ap) & mask(sta)); }
bool clash() { return alive(ap) && alive(sta) && !((addr(ap) ^ addr(sta)) & mask(ap) & mask(sta)); }
void everyone(bool on) { all = on; }
void page(bool on) { pages = on; }
bool toPage(uint32_t ip, uint16_t port) { return pages && visits.find(lwip_ntohl(ip), port); }
bool allowed(uint32_t ip) {
  if (ip) for (auto& g : guests) if (g == ip) return true;
  return false;
}
void allow(uint32_t ip, bool yes) {
  if (!ip || allowed(ip) == yes) return;
  for (auto& g : guests) if (g == (yes ? 0 : ip)) { g = yes ? ip : 0; return; }
}
void clear() {
  for (auto& g : guests) g = 0;
  for (auto& m : meters) { m.ip = 0; m.up = m.down = 0; }
}
static void count(uint32_t ip, uint32_t up, uint32_t down) {
  static uint8_t turn = 0;
  for (auto& m : meters) if (m.ip == ip) { m.up = m.up + up; m.down = m.down + down; return; }
  for (int i = 0; i < 16; i++) {
    auto& m = meters[turn++ & 15];
    if (m.ip && i < 15) continue;
    m.ip = 0; m.up = up; m.down = down; m.ip = ip;
    return;
  }
}
Use use(uint32_t ip) {
  ip = lwip_ntohl(ip);
  for (auto& m : meters) if (m.ip == ip) return {m.up, m.down, 0};
  return {0, 0, 0};
}
static void learn(const uint8_t* b, int n) {  // from a request for an address
  static uint8_t turn = 0;
  char name[sizeof names->name];
  if (!hostName(b, n, name, sizeof name)) return;
  portENTER_CRITICAL(&namesLock);
  int i = 0;
  while (i < 16 && memcmp(names[i].mac, b + 28, 6)) i++;
  if (i == 16) i = turn++ & 15;
  memcpy(names[i].mac, b + 28, 6);
  memcpy(names[i].name, name, sizeof name);
  portEXIT_CRITICAL(&namesLock);
}
String nameOf(const uint8_t* mac) {
  char name[sizeof names->name] = "";
  portENTER_CRITICAL(&namesLock);
  for (auto& n : names) if (!memcmp(n.mac, mac, 6)) memcpy(name, n.name, sizeof name);
  portEXIT_CRITICAL(&namesLock);
  return name;
}
Use use() {
  Use u;
  do { u.up = sentUp; u.down = sentDown; } while (u.up != sentUp || u.down != sentDown);
  u.links = table ? table->live(millis()) : 0;
  return u;
}

static err_t drop(struct pbuf* p) { pbuf_free(p); return ERR_OK; }
// Packets waiting for the radio take the memory apps need, and what is still coming in can take 50 KB more. When memory runs low
// guests get slower first, then nothing.
static bool shortOfMemory() {
  static uint32_t at = 0, sent = 0, left = 0;
  uint32_t now = millis();
  if (now - at > 1) { at = now; left = heap_caps_get_free_size(MALLOC_CAP_INTERNAL); }
  if (left > 64000) return false;
  if (left < 30000 || now - sent < (left < 40000 ? 20 : 4)) return true;
  sent = now;
  return false;
}
// A received packet has no room for a new header in front, so a copy goes on, with the guest's side of it changed. other: a new
// address for the far side too, for name lookups.
static err_t pass(struct pbuf* p, const Packet& k, struct netif* to, uint32_t next, bool source, uint32_t a, uint16_t port, uint32_t other) {
  const uint8_t* b = (const uint8_t*)p->payload + SIZEOF_ETH_HDR;
  if (shortOfMemory()) return drop(p);
  struct pbuf* q = pbuf_alloc(PBUF_LINK, k.len, PBUF_RAM);
  if (!q) return drop(p);
  uint8_t* c = (uint8_t*)q->payload;
  memcpy(c, b, k.len);
  if (!age(c, source)) { pbuf_free(q); return drop(p); }
  readdress(c, k, source, a, port);
  if (other) readdress(c, k, !source, other, 53);
  clampSegment(c, k);
  ip4_addr_t dest = {lwip_htonl(next)};
  to->output(to, q, &dest);
  pbuf_free(q);
  return drop(p);
}
static uint32_t nameServer() {
  for (int i = 0; i < DNS_MAX_SERVERS; i++) {
    const ip_addr_t* d = dns_getserver(i);
    if (IP_IS_V4(d) && ip_2_ip4(d)->addr) return lwip_ntohl(ip_2_ip4(d)->addr);
  }
  return lwip_ntohl(netif_ip4_gw(sta)->addr);
}
uint32_t elsewhere() {
  if (!all || !alive(ap) || !alive(sta)) return 0;
  const uint32_t to = elsewhere(addr(ap), addr(sta), mask(sta), lwip_ntohl(netif_ip4_gw(sta)->addr), nameServer());
  return to ? lwip_htonl(to) : 0;
}
static err_t toInternet(struct pbuf* p, const Packet& k, uint32_t to, bool dns) {
  Link* l = table->out(k, to, dns, millis());
  if (!l) return drop(p);
  sentUp = sentUp + k.len;
  count(k.from, k.len, 0);
  return pass(p, k, sta, to, true, addr(sta), l->port, dns ? to : 0);
}

static err_t fromGuest(struct pbuf* p, struct netif* n) {
  if (!guarding) return ethernet_input(p, n);
  const uint8_t* e = (const uint8_t*)p->payload;
  if (p->len < SIZEOF_ETH_HDR) return drop(p);
  uint16_t type = rd16(e + 12);
  if (type == ETHTYPE_ARP) return ethernet_input(p, n);
  Packet k;
  if (type != ETHTYPE_IP || !parse(e + SIZEOF_ETH_HDR, p->len - SIZEOF_ETH_HDR, k)) return drop(p);
  uint32_t me = addr(n), net = mask(n);
  if (k.proto == UDP && k.toPort == 67 && (k.to == me || k.to == ~0u || k.to == (me | ~net))) {
    learn(e + SIZEOF_ETH_HDR + k.head + 8, k.len - k.head - 8);
    return ethernet_input(p, n);
  }
  if (((k.from ^ me) & net) || k.from == me) return drop(p);
  const bool web = k.proto == TCP && k.toPort == 80;
  if (web && pages && alive(sta) && k.to == addr(sta)) {  // our own page, called at our other address
    visits.note(k.from, k.fromPort, k.to, millis());
    readdress((uint8_t*)p->payload + SIZEOF_ETH_HDR, k, false, me, 80);
    return ethernet_input(p, n);
  }
  bool may = up() && (all || allowed(lwip_htonl(k.from)));
  if (k.to == me) {
    if (web && (k.kind & SYN)) visits.forget(k.from, k.fromPort);
    if (may && k.toPort == 53 && k.proto != ICMP) return toInternet(p, k, nameServer(), true);
    if (all && k.toPort == 53) return drop(p);  // no answer beats a wrong one: ours would pop up a sign-in page
    // Nothing listens on 443 and 853, but there a quick "no" keeps phones from waiting for an answer.
    bool ok = k.proto == TCP ? k.toPort == 80 || k.toPort == 443 || k.toPort == 853 : k.proto == UDP ? k.toPort == 53 : k.kind == PING;
    return ok ? ethernet_input(p, n) : drop(p);
  }
  if (!may || (k.proto == ICMP && k.kind != PING)) return drop(p);
  const uint32_t home = addr(sta), wide = ~mask(sta);
  if (all ? !isHost(k.to) || k.to == home || !((k.to ^ me) & net) || k.to == (home | wide) : !isPublic(k.to) || !((k.to ^ home) & ~wide)) return drop(p);
  return toInternet(p, k, k.to, false);
}
static void notice(Watch tell, const uint8_t* e, int n) {
  if (n < SIZEOF_ETH_HDR + 28) return;
  const uint8_t* b = e + SIZEOF_ETH_HDR;
  if (rd16(e + 12) == ETHTYPE_ARP) {
    uint32_t ip;
    memcpy(&ip, b + 14, 4);
    if (ip && rd16(b) == 1 && rd16(b + 2) == ETHTYPE_IP && b[4] == 6 && b[5] == 4) tell(ip, b + 8, nullptr);
    return;
  }
  Packet k;
  char name[26];
  if (rd16(e + 12) != ETHTYPE_IP || !parse(b, n - SIZEOF_ETH_HDR, k) || k.proto != UDP || k.toPort != 67) return;
  if (hostName(b + k.head + 8, k.len - k.head - 8, name, sizeof name)) tell(0, b + k.head + 8 + 28, name);
}
static err_t fromHome(struct pbuf* p, struct netif* n) {
  const uint8_t* e = (const uint8_t*)p->payload;
  if (Watch w = watcher) notice(w, e, p->len);
  if (!guarding || p->len < SIZEOF_ETH_HDR + 20 || rd16(e + 12) != ETHTYPE_IP) return ethernet_input(p, n);
  uint32_t to = rd32(e + SIZEOF_ETH_HDR + 16), me = addr(n);
  if (to != me) return ap && to == addr(ap) ? drop(p) : ethernet_input(p, n);  // the guest side is not for people at home
  Packet k;
  if (!table || !parse(e + SIZEOF_ETH_HDR, p->len - SIZEOF_ETH_HDR, k) || (k.proto == ICMP && k.kind != PONG)) return ethernet_input(p, n);
  Link* l = table->back(k, millis());
  if (!l) return ethernet_input(p, n);
  if (!up() || !(all || allowed(lwip_htonl(l->in)))) return drop(p);
  sentDown = sentDown + k.len;
  count(l->in, 0, k.len);
  return pass(p, k, ap, l->in, false, l->in, l->inPort, l->dns ? addr(ap) : 0);
}
// In the Wi-Fi task. The library's own version of this hands every packet to ethernet_input.
static err_t tap(struct pbuf* p, struct netif* n) { return tcpip_inpkt(p, n, n == ap ? fromGuest : fromHome); }

// What our own network stack sends to the hotspot.
static netif_output_fn send = nullptr;
static err_t leaving(struct netif* n, struct pbuf* p, const ip4_addr_t* to) {
  uint8_t* b = (uint8_t*)p->payload;
  Packet k;
  if (pages && parse(b, p->len, k, false) && k.proto == TCP && k.fromPort == 80 && k.from == addr(n))
    if (Visit* v = visits.find(k.to, k.toPort)) readdress(b, k, true, v->home, 80);
  return send(n, p, to);
}

static void attach(struct netif*& n, const char* key) {
  if (!n) {
    esp_netif_t* h = esp_netif_get_handle_from_ifkey(key);
    if (h) n = (struct netif*)esp_netif_get_netif_impl(h);
  }
  netif_input_fn to = guarding || (n == sta && watcher.load()) ? tap : tcpip_input;
  if (n && n->input && n->input != to) n->input = to;  // starting Wi-Fi puts the original back
  if (!n || n != ap || !n->output) return;
  if (guarding && n->output != leaving) { send = n->output; n->output = leaving; }
  else if (!guarding && n->output == leaving) n->output = send;
}
void poll() {
  attach(ap, "WIFI_AP_DEF");
  attach(sta, "WIFI_STA_DEF");
}
void watch(Watch w) {
  watcher = w;
  poll();
}
void guard(bool on) {
  if (on && !table) {
    auto* t = (Table*)heap_caps_malloc(sizeof(Table), MALLOC_CAP_SPIRAM);
    if (t) { t->clear(); table = t; }
  }
  guarding = on;
  poll();
}
}  // namespace nat
