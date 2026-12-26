// Tests toolkit/src/nat_core.h on a computer:
//   zig c++ -std=c++17 -O2 -fsanitize=undefined tools/nat_test.cpp -o nat_test && ./nat_test
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>
#include "../toolkit/src/nat_core.h"
using namespace nat;

static int checks = 0, bad = 0;
#define CHECK(x) do { checks++; if (!(x)) { bad++; if (bad < 20) printf("line %d: %s\n", __LINE__, #x); } } while (0)
static std::mt19937 rng(7);
static uint32_t rnd(uint32_t n) { return rng() % n; }

static uint32_t add(const uint8_t* p, int n, uint32_t s) {
  for (int i = 0; i < n; i++) s += i & 1 ? p[i] : p[i] << 8;
  return s;
}
static uint16_t fold(uint32_t s) { while (s >> 16) s = (s & 0xFFFF) + (s >> 16); return s; }
static uint32_t pseudo(const uint8_t* b, int head, int len) { return add(b + 12, 8, 0) + b[9] + (len - head); }
static bool sound(const uint8_t* b) {  // both checksums, from scratch
  int head = (b[0] & 15) * 4, len = rd16(b + 2);
  if (fold(add(b, head, 0)) != 0xFFFF) return false;
  if (b[9] == UDP && !rd16(b + head + 6)) return true;
  return fold(add(b + head, len - head, b[9] == ICMP ? 0 : pseudo(b, head, len))) == 0xFFFF;
}
static std::vector<uint8_t> make(uint8_t proto, uint32_t from, uint32_t to, uint16_t a, uint16_t z, int data, uint8_t kind, bool sum = true, uint16_t mss = 0) {
  int opt = rnd(3) * 4, head = 20 + opt, th = proto == TCP ? 20 + (mss ? 8 : 0) : 8, len = head + th + data;
  std::vector<uint8_t> b(len);
  for (auto& x : b) x = rng();
  b[0] = 0x40 | head / 4;
  wr16(&b[2], len); wr16(&b[6], 0x4000);
  b[8] = 64; b[9] = proto;
  wr16(&b[10], 0); wr32(&b[12], from); wr32(&b[16], to);
  wr16(&b[10], ~fold(add(b.data(), head, 0)));
  uint8_t *t = &b[head], *s = t + (proto == TCP ? 16 : proto == UDP ? 6 : 2);
  if (proto == ICMP) { t[0] = kind; t[1] = 0; wr16(t + 4, a); }
  else { wr16(t, a); wr16(t + 2, z); }
  if (proto == TCP) {
    t[12] = th / 4 << 4; t[13] = kind;
    if (mss) { int at = rnd(2) ? 20 : 21; if (at == 21) t[20] = 1; t[at] = 2; t[at + 1] = 4; wr16(t + at + 2, mss); for (int i = at + 4; i < 28; i++) t[i] = 1; }
  }
  if (proto == UDP) wr16(t + 4, 8 + data);
  wr16(s, 0);
  if (sum) { uint16_t v = ~fold(add(t, len - head, proto == ICMP ? 0 : pseudo(b.data(), head, len))); wr16(s, proto == UDP && !v ? 0xFFFF : v); }
  return b;
}

int main() {
  const uint32_t ME = 0xC0A82C01, HOME = 0xC0A80CC5;
  for (int n = 0; n < 60000; n++) {  // rewriting keeps every checksum right
    uint8_t proto = rnd(3) == 0 ? ICMP : rnd(2) ? TCP : UDP;
    bool syn = proto == TCP && rnd(3) == 0;
    auto b = make(proto, rng(), rng(), rng(), rng(), rnd(60), proto == ICMP ? PING : syn ? SYN : ACK, proto != UDP || rnd(4), syn ? 536 + rnd(1000) : 0);
    CHECK(sound(b.data()));
    Packet k, h;
    CHECK(parse(b.data(), b.size(), k));
    CHECK(!parse(b.data(), b.size() - 1, h));
    int least = k.head + (proto == TCP ? 20 : 8);
    CHECK(!parse(b.data(), least - 1, h, false));
    if (!syn) CHECK(parse(b.data(), least, h, false) && h.from == k.from && h.toPort == k.toPort);
    uint32_t a = rng();
    uint16_t p = rng();
    bool source = rnd(2);
    readdress(b.data(), k, source, a, p);
    uint8_t ttl = rnd(4) ? b[8] : rng();
    fix(&b[10], b[8] << 8 | b[9], ttl << 8 | b[9]);
    b[8] = ttl;
    bool up = rnd(2), on = age(b.data(), up);
    clampSegment(b.data(), k);
    CHECK(sound(b.data()));
    CHECK(parse(b.data(), b.size(), h));
    CHECK((source ? h.from : h.to) == a && (source ? h.to == k.to : h.from == k.from));
    CHECK((source || proto == ICMP ? h.fromPort : h.toPort) == p);
    CHECK(on == (!up || ttl > 1) && b[8] == (!on ? ttl : up && ttl > 32 ? 64 : ttl > 1 ? ttl - 1 : 1));
    if (syn) { const uint8_t* t = &b[k.head]; int at = t[20] == 1 ? 21 : 20; CHECK(t[at] == 2 && rd16(t + at + 2) <= MAX_SEGMENT); }
  }
  for (int n = 0; n < 200000; n++) {  // junk never reads past its end (the sanitizer watches) nor passes as whole
    std::vector<uint8_t> b(rnd(80));
    for (auto& x : b) x = rng();
    if (b.size() > 9 && rnd(2)) { b[0] = 0x40 | (5 + rnd(3)); b[2] = 0; b[3] = rnd(90); b[6] = b[7] = 0; b[9] = rnd(2) ? TCP : UDP; }
    Packet k;
    if (parse(b.data(), b.size(), k)) { CHECK(k.len <= (int)b.size() && k.head + 8 <= k.len); clampSegment(b.data(), k); }
    parse(b.data(), b.size(), k, false);
  }

  static Table t;
  t.clear();
  {  // there and back, for many guests and links
    struct Way { uint32_t in, out; uint16_t a, z, port; };
    std::vector<Way> ways;
    uint32_t now = 5000;
    for (int i = 0; i < LINKS; i++) {
      Packet k{40, 20, TCP, SYN, ME + 1 + rnd(8), rng() | 1, (uint16_t)(1024 + i), 443};
      Link* l = t.out(k, k.to, false, now);
      CHECK(l && Table::ours(l->port));
      ways.push_back({k.from, k.to, k.fromPort, k.toPort, l->port});
    }
    CHECK(t.live(now) == LINKS);
    for (auto& w : ways) {
      Packet r{40, 20, TCP, ACK, w.out, HOME, w.z, w.port};
      Link* l = t.back(r, now);
      CHECK(l && l->in == w.in && l->inPort == w.a);
      r.from ^= 1;
      CHECK(!t.back(r, now));
      r.from ^= 1; r.fromPort = 80;
      CHECK(!t.back(r, now));
    }
    CHECK(t.live(now + 3600000) == LINKS);  // an open connection may be quiet for an hour
    CHECK(t.live(now + 7300000) == 0);
    Packet k{40, 20, TCP, SYN, ME + 1, 0x08080808, 9, 443};
    t.back(Packet{40, 20, TCP, ACK, ways[5].out, HOME, 443, ways[5].port}, now + 9);
    CHECK(t.out(k, k.to, false, now + 10));  // full: the one that was quiet longest goes
    CHECK(t.live(now + 10) == LINKS);
    CHECK(t.back(Packet{40, 20, TCP, ACK, ways[5].out, HOME, 443, ways[5].port}, now + 11));
    k.kind = ACK; k.fromPort = 10;
    CHECK(!t.out(k, k.to, false, now));  // the middle of something unknown
  }
  t.clear();
  {  // a finished link frees its place, the next one there has another port
    Packet k{40, 20, TCP, SYN, ME + 1, 0x01020304, 1, 80};
    Link* l = t.out(k, k.to, false, 1);
    uint16_t was = l->port;
    k.kind = RST; t.out(k, k.to, false, 2);
    CHECK(t.live(3) == 1 && t.live(20000) == 0);
    bool again = false;
    for (int i = 0; i < LINKS + 1; i++) { Packet q{28, 20, UDP, 0, ME + 2, 0x01010101, (uint16_t)(i + 1), 53}; Link* m = t.out(q, q.to, true, 20000); again |= m && m->port == was; }
    CHECK(!again);
    CHECK(!t.back(Packet{40, 20, TCP, ACK, 0x01020304, HOME, 80, was}, 20001));
  }
  CHECK(FIRST_PORT + PORTS < 49152);

  {  // from a phone behind us, a PC and a traceroute: the first two look like this device, the last one still ends where it should
    auto b = make(TCP, ME + 2, 0x08080808, 1, 443, 0, SYN);
    for (int from : {64, 128, 255, 63, 33}) { fix(&b[10], b[8] << 8 | b[9], from << 8 | b[9]); b[8] = from; CHECK(age(b.data(), true) && b[8] == 64 && sound(b.data())); }
    for (int from = 32; from > 1; from--) { fix(&b[10], b[8] << 8 | b[9], from << 8 | b[9]); b[8] = from; CHECK(age(b.data(), true) && b[8] == from - 1 && sound(b.data())); }
    CHECK(!age(b.data(), true) && b[8] == 1);
    CHECK(age(b.data(), false) && b[8] == 1 && sound(b.data()));  // sent with 1 to end here: it goes on
  }
  {  // where our own network goes when the other one is on the same addresses
    const uint32_t A = PLACES[0], B = PLACES[1], C = PLACES[2], M24 = 0xFFFFFF00, M16 = 0xFFFF0000, M8 = 0xFF000000, DNS = 0x08080808;
    CHECK(A == ME);
    CHECK(elsewhere(A, HOME, M24, 0xC0A80C01, 0xC0A80C01) == 0);             // the usual case: stay
    CHECK(elsewhere(A, 0xC0A82C63, M24, 0xC0A82C01, 0xC0A82C01) == B);       // the same 24
    CHECK(elsewhere(B, 0xC0A82C63, M24, 0xC0A82C01, 0xC0A82C01) == 0);       // moved once, and then it stays
    CHECK(elsewhere(A, 0xC0A80505, M16, 0xC0A80001, DNS) == B);              // a wide one that has ours in it
    CHECK(elsewhere(B, 0x0A050607, M8, 0x0A000001, DNS) == A);               // back, when the next Wi-Fi is on the new ones
    CHECK(elsewhere(A, 0xC0A80505, M16, 0xC0A80001, B + 5) == C);            // and its name server is where we would go
    CHECK(elsewhere(A, 0x0A050607, M8, 0x0A000001, A + 9) == C);             // only the name server is in the way
    CHECK(elsewhere(A, 0x0A050607, M8, A, DNS) == C);                        // or the router
    CHECK(elsewhere(A, 0xC0A82C63, 0xFFFFFFF0, 0xC0A82C61, DNS) == B);       // a small part of ours
    CHECK(elsewhere(A, 0x05060708, 0, 0x05060701, DNS) == 0);                // everything is taken: nowhere to go
    for (int n = 0; n < 20000; n++) {
      uint32_t home = rnd(2) ? rng() : PLACES[rnd(3)] ^ rnd(1024), m = ~0u << (2 + rnd(23)), gate = (home & m) | 1, now = PLACES[rnd(3)];
      uint32_t to = elsewhere(now, home, m, gate, rnd(2) ? gate : rng());
      if (to) CHECK(to != now && ((to ^ home) & m & M24) && ((to ^ gate) >> 8));
    }
  }

  Visits v;
  CHECK(!v.find(0, 0));
  v.note(ME + 1, 5000, HOME, 10);
  CHECK(v.find(ME + 1, 5000) && v.find(ME + 1, 5000)->home == HOME && !v.find(ME + 1, 5001) && !v.find(ME + 2, 5000));
  for (int i = 0; i < 31; i++) v.note(ME + 2, i, HOME, 20 + i);
  CHECK(v.find(ME + 1, 5000));
  v.note(ME + 1, 5000, HOME, 60);
  v.note(ME + 3, 1, HOME, 61);  // full: the quietest goes
  CHECK(v.find(ME + 1, 5000) && !v.find(ME + 2, 0) && v.find(ME + 2, 1));
  v.forget(ME + 1, 5000);
  CHECK(!v.find(ME + 1, 5000));
  v.note(ME + 4, 4, HOME, 0xFFFFFFF0u);  // takes the free place, and time may wrap
  CHECK(v.find(ME + 3, 1) && v.find(ME + 4, 4));
  {  // the round trip of our own page
    auto b = make(TCP, ME + 1, HOME, 50000, 80, 30, ACK);
    Packet k;
    parse(b.data(), b.size(), k);
    readdress(b.data(), k, false, ME, 80);
    CHECK(sound(b.data()) && rd32(&b[16]) == ME);
    auto r = make(TCP, ME, ME + 1, 80, 50000, 500, ACK);
    parse(r.data(), 60, k, false);
    readdress(r.data(), k, true, HOME, 80);
    CHECK(sound(r.data()) && rd32(&r[12]) == HOME && rd16(&r[k.head]) == 80);
  }

  std::vector<uint8_t> d(300);
  d[0] = 1; wr32(&d[236], 0x63825363);
  const uint8_t opts[] = {53, 1, 3, 0, 12, 7, 'M', 'y', 1, 'P', 'h', 'o', 'n', 255};
  memcpy(&d[240], opts, sizeof opts);
  char name[6];
  CHECK(hostName(d.data(), d.size(), name, sizeof name) && !strcmp(name, "MyPho"));
  CHECK(!hostName(d.data(), 250, name, sizeof name));  // cut off
  d[0] = 2;
  CHECK(!hostName(d.data(), d.size(), name, sizeof name));
  for (int n = 0; n < 100000; n++) {
    std::vector<uint8_t> x(240 + rnd(40));
    for (auto& c : x) c = rnd(20);
    x[0] = 1; wr32(&x[236], 0x63825363);
    if (hostName(x.data(), x.size(), name, sizeof name)) CHECK(strlen(name) > 0 && strlen(name) < sizeof name);
  }
  CHECK(isPublic(0x08080808) && !isPublic(HOME) && !isPublic(0x0A000001) && !isPublic(0xAC1F0001) && isPublic(0xAC200001) && !isPublic(0x64400001) && !isPublic(0xE0000001));
  CHECK(isHost(HOME) && isHost(0x0A000001) && !isHost(~0u) && !isHost(0x7F000001) && !isHost(0xA9FE0101) && !isHost(5));
  printf("%d checks, %d failed\n", checks, bad);
  return bad != 0;
}
