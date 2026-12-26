#pragma once
// The packet work of nat.cpp, kept free of the Wi-Fi library so it can be tested on a computer. Addresses and ports are plain numbers here.
#include <stdint.h>
#include <string.h>

namespace nat {
enum : uint8_t { ICMP = 1, TCP = 6, UDP = 17 };
constexpr int LINKS = 1024, BUCKETS = 256;
constexpr uint32_t FIRST_PORT = 20000, PORTS = 16 * LINKS;  // the network library takes its own from 49152 up
constexpr uint16_t MAX_SEGMENT = 1400;

inline uint16_t rd16(const uint8_t* p) { return p[0] << 8 | p[1]; }
inline uint32_t rd32(const uint8_t* p) { return (uint32_t)rd16(p) << 16 | rd16(p + 2); }
inline void wr16(uint8_t* p, uint16_t v) { p[0] = v >> 8; p[1] = v; }
inline void wr32(uint8_t* p, uint32_t v) { wr16(p, v >> 16); wr16(p + 2, v); }

// One other device somewhere, as opposed to this one, the ones next to it or everyone at once.
inline bool isHost(uint32_t a) {
  uint8_t x = a >> 24, y = a >> 16;
  return !(x == 0 || x == 127 || x >= 224 || (x == 169 && y == 254));
}
// The internet, as opposed to somebody's home too.
inline bool isPublic(uint32_t a) {
  uint8_t x = a >> 24, y = a >> 16;
  return isHost(a) && !(x == 10 || (x == 100 && (y & 0xC0) == 64) || (x == 172 && (y & 0xF0) == 16) || (x == 192 && y == 168));
}

// Where our own network can be: the first number of three, each with 254 addresses. The one behind the extender may be on the same.
constexpr uint32_t PLACES[] = {0xC0A82C01, 0x0AD52C01, 0xAC1D2C01};  // 192.168.44.1, 10.213.44.1, 172.29.44.1
// The place to move to, 0 = stay. home, mask: our address over there. gate, names: its router and its name server.
inline uint32_t elsewhere(uint32_t now, uint32_t home, uint32_t mask, uint32_t gate, uint32_t names) {
  auto free = [&](uint32_t p) { return ((p ^ home) & mask & 0xFFFFFF00) && (p ^ gate) >> 8 && (p ^ names) >> 8; };
  if (free(now)) return 0;
  for (uint32_t p : PLACES) if (free(p)) return p;
  return 0;
}

struct Packet {
  int len, head;            // all of it, and its IP header
  uint8_t proto, kind;      // kind: ICMP type or TCP flags
  uint32_t from, to;
  uint16_t fromPort, toPort;  // both the id for ICMP
};
enum : uint8_t { FIN = 1, SYN = 2, RST = 4, ACK = 16, PING = 8, PONG = 0 };

// false for anything but one whole TCP, UDP or ICMP packet. whole = false: the headers are enough, the rest is somewhere else.
inline bool parse(const uint8_t* b, int have, Packet& p, bool whole = true) {
  if (have < 20 || b[0] >> 4 != 4) return false;
  p.head = (b[0] & 15) * 4;
  p.len = rd16(b + 2);
  if (p.head < 20 || (whole && p.len > have) || have < p.head + 8 || p.len < p.head + 8 || (rd16(b + 6) & 0x3FFF)) return false;
  const uint8_t* t = b + p.head;
  p.proto = b[9];
  p.from = rd32(b + 12);
  p.to = rd32(b + 16);
  p.kind = 0;
  if (p.proto == ICMP) {
    p.kind = t[0];
    p.fromPort = p.toPort = rd16(t + 4);
    return true;
  }
  p.fromPort = rd16(t);
  p.toPort = rd16(t + 2);
  if (p.proto == UDP) return true;
  if (p.proto != TCP || p.len < p.head + 20 || have < p.head + 20) return false;
  int h = (t[12] >> 4) * 4;
  p.kind = t[13];
  return h >= 20 && p.head + h <= p.len;
}

// Corrects a checksum for one changed word (RFC 1624).
inline void fix(uint8_t* sum, uint16_t was, uint16_t is) {
  uint32_t s = (uint32_t)(uint16_t)~rd16(sum) + (uint16_t)~was + is;
  s = (s & 0xFFFF) + (s >> 16);
  wr16(sum, ~(s + (s >> 16)));
}
// Puts another address and port in, as the source or the destination.
inline void readdress(uint8_t* b, const Packet& p, bool source, uint32_t addr, uint16_t port) {
  uint8_t *t = b + p.head, *a = b + (source ? 12 : 16), *q = t + (p.proto == ICMP ? 4 : source ? 0 : 2);
  uint8_t* sum = t + (p.proto == TCP ? 16 : p.proto == UDP ? 6 : 2);
  bool summed = p.proto != UDP || rd16(sum);
  for (int i = 0; i < 2; i++) {
    uint16_t was = rd16(a + 2 * i), is = i ? addr : addr >> 16;
    fix(b + 10, was, is);
    if (summed && p.proto != ICMP) fix(sum, was, is);
  }
  if (summed) {
    fix(sum, rd16(q), port);
    if (p.proto == UDP && !rd16(sum)) wr16(sum, 0xFFFF);
  }
  wr32(a, addr);
  wr16(q, port);
}
// How far a packet may still go. false = no further. Some networks that allow one device look at this number: each step takes one off,
// so a second device behind the first gives itself away, and phones and PCs start from different ones. Up, all leave with the one this
// device uses, only the small ones of traceroute still count down. Down, some send everything with 1 so that it ends here.
inline bool age(uint8_t* b, bool up) {
  const uint8_t was = b[8], is = up && was > 32 ? 64 : was > 1 ? was - 1 : up ? 0 : 1;
  if (!is) return false;
  b[8] = is;
  fix(b + 10, was << 8 | b[9], is << 8 | b[9]);
  return true;
}
// Packets have to fit both networks: neither side can be told later that one was too big.
inline void clampSegment(uint8_t* b, const Packet& p) {
  if (p.proto != TCP || !(p.kind & SYN)) return;
  uint8_t* t = b + p.head;
  int end = (t[12] >> 4) * 4;
  for (int i = 20; i < end && t[i];) {
    if (t[i] == 1) { i++; continue; }
    if (i + 1 >= end || t[i + 1] < 2 || i + t[i + 1] > end) return;
    if (t[i] == 2 && t[i + 1] == 4 && rd16(t + i + 2) > MAX_SEGMENT) {
      uint16_t was = rd16(t + i + 2);
      wr16(t + i + 2, MAX_SEGMENT);
      if (i & 1) {  // straddles two words: the bytes count the other way round
        was = was << 8 | was >> 8;
        fix(t + 16, was, (uint16_t)(MAX_SEGMENT << 8 | MAX_SEGMENT >> 8));
      } else fix(t + 16, was, MAX_SEGMENT);
    }
    i += t[i + 1];
  }
}

// One conversation between a guest and somewhere on the internet.
struct Link {
  uint32_t in, out, at;
  uint16_t inPort, outPort, port;  // port: what the internet sees
  int16_t next;
  uint8_t proto, ended, turn;      // proto 0 = free. ended: bit 0 the guest, bit 1 the other side
  bool answered, dns;              // dns: the guest thinks it asked us
};
inline uint32_t lasts(const Link& k) {
  if (k.proto != TCP) return k.proto == ICMP || k.outPort == 53 ? 10000 : 60000;
  return k.ended == 3 ? 10000 : k.ended ? 60000 : k.answered ? 7200000 : 30000;  // apps keep one open for hours without a word
}

class Table {
  Link l[LINKS];
  int16_t first[BUCKETS];
  int at = 0;
  static int bucket(uint32_t in, uint32_t out, uint16_t a, uint16_t b, uint8_t proto) {
    return ((in ^ out ^ ((uint32_t)a << 16 | b) ^ proto) * 2654435761u) >> 24;
  }
  void unhook(int i) {
    Link& k = l[i];
    for (int16_t* p = &first[bucket(k.in, k.out, k.inPort, k.outPort, k.proto)]; *p >= 0; p = &l[*p].next)
      if (*p == i) { *p = k.next; break; }
    k.proto = 0;
  }
  static void follow(Link& k, const Packet& p, bool guest, uint32_t now) {
    k.at = now;
    if (!guest) k.answered = true;
    if (p.proto != TCP) return;
    if (guest && (p.kind & (SYN | ACK)) == SYN && k.ended) { k.ended = 0; k.answered = false; }  // the same ports again
    if (p.kind & RST) k.ended = 3;
    if (p.kind & FIN) k.ended |= guest ? 1 : 2;
  }

 public:
  void clear() {
    memset(l, 0, sizeof l);
    for (auto& f : first) f = -1;
  }
  // From a guest, to `to`. Makes the link if there is none: the oldest goes when all are taken.
  Link* out(const Packet& p, uint32_t to, bool dns, uint32_t now) {
    uint16_t toPort = p.proto == ICMP ? 0 : p.toPort;
    int h = bucket(p.from, to, p.fromPort, toPort, p.proto);
    for (int i = first[h]; i >= 0; i = l[i].next) {
      Link& k = l[i];
      if (k.in == p.from && k.out == to && k.inPort == p.fromPort && k.outPort == toPort && k.proto == p.proto && k.dns == dns) { follow(k, p, true, now); return &k; }
    }
    if (p.proto == TCP && (p.kind & (SYN | ACK)) != SYN) return nullptr;  // the middle of something from before
    int best = -1;
    uint32_t oldest = 0;
    for (int n = 0; n < LINKS; n++) {
      at = (at + 1) % LINKS;
      uint32_t idle = now - l[at].at;
      if (!l[at].proto || idle > lasts(l[at])) { best = at; break; }
      if (best < 0 || idle > oldest) { best = at; oldest = idle; }
    }
    Link& k = l[best];
    if (k.proto) unhook(best);
    uint8_t turn = (k.turn + 1) & 15;  // another port than last time, so late packets go nowhere
    k = Link{p.from, to, now, p.fromPort, toPort, (uint16_t)(FIRST_PORT + turn * LINKS + best), first[h], p.proto, 0, turn, false, dns};
    first[h] = best;
    follow(k, p, true, now);
    return &k;
  }
  static bool ours(uint16_t port) { return port >= FIRST_PORT && port < FIRST_PORT + PORTS; }
  // From the internet, nullptr when no guest asked for it.
  Link* back(const Packet& p, uint32_t now) {
    if (!ours(p.toPort)) return nullptr;
    Link& k = l[(p.toPort - FIRST_PORT) % LINKS];
    if (k.port != p.toPort || k.proto != p.proto || k.out != p.from || (p.proto != ICMP && k.outPort != p.fromPort)) return nullptr;
    follow(k, p, false, now);
    return &k;
  }
  int live(uint32_t now) const {
    int n = 0;
    for (auto& k : l) n += k.proto && now - k.at < lasts(k);
    return n;
  }
};

// Who on our own network called us by our address on the other one. Answers have to come from the address they called.
struct Visit { uint32_t ip, home, at; uint16_t port; };
class Visits {
  Visit v[32] = {};

 public:
  Visit* find(uint32_t ip, uint16_t port) {
    for (auto& x : v) if (x.ip == ip && x.port == port && ip) return &x;
    return nullptr;
  }
  void note(uint32_t ip, uint16_t port, uint32_t home, uint32_t now) {
    Visit* x = find(ip, port);
    if (!x) {
      x = v;
      for (auto& y : v) if (!y.ip || (x->ip && now - y.at > now - x->at)) x = &y;
    }
    *x = {ip, home, now, port};
  }
  void forget(uint32_t ip, uint16_t port) { if (Visit* x = find(ip, port)) x->ip = 0; }
};

// The name a phone or computer gives itself when it asks for an address. b: the DHCP message.
inline bool hostName(const uint8_t* b, int n, char* out, int size) {
  if (n < 240 || b[0] != 1 || rd32(b + 236) != 0x63825363) return false;
  for (int i = 240; i < n && b[i] != 255;) {
    if (!b[i]) { i++; continue; }
    if (i + 1 >= n || i + 2 + b[i + 1] > n) return false;
    if (b[i] == 12) {
      int k = 0;
      for (int j = 0; j < b[i + 1] && k < size - 1; j++) { char c = b[i + 2 + j]; if (c >= ' ' && c < 127) out[k++] = c; }
      out[k] = 0;
      return k > 0;
    }
    i += 2 + b[i + 1];
  }
  return false;
}
}  // namespace nat
