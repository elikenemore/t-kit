// Checks toolkit/src/smart_parse.h on a PC: right answers first, then three million broken ones.
//   uv tool run --from ziglang python-zig c++ -std=c++17 -O1 -g -fsanitize=undefined tools/mocks/parse_test.cpp -o test.exe && ./test.exe
#include <assert.h>
#include <string>
#include <vector>
#include <windows.h>
#include "../../toolkit/src/smart_parse.h"
using namespace smart;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); bad++; } } while (0)
static int bad = 0;
static uint32_t seed = 1;
static uint32_t rnd() { seed ^= seed << 13; seed ^= seed >> 17; return seed ^= seed << 5; }

static std::string web(const std::string& s, size_t step, Http& h, size_t cap = 1000) {
  static std::vector<char> b;
  b.assign(cap + 8, '#');
  h.begin(b.data(), cap);
  for (size_t i = 0; i < s.size(); i += step) h.feed(s.data() + i, std::min(step, s.size() - i));
  h.ended();
  for (size_t i = cap; i < b.size(); i++) CHECK(b[i] == '#');
  return std::string(b.data());
}
// Memory that ends exactly at a page nobody may touch, so reading one byte too far crashes.
static char* edge(size_t n) {
  static char* page = nullptr;
  DWORD was;
  if (!page) { page = (char*)VirtualAlloc(nullptr, 1 << 17, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); VirtualProtect(page + (1 << 16), 1 << 16, PAGE_NOACCESS, &was); }
  return page + (1 << 16) - n;
}
static std::string clean(const std::string& s) { char o[64]; plain(s.data(), s.size(), o, sizeof o); return o; }

int main() {
  CHECK(clean("  Caf\xc3\xa9 \xe2\x80\x99 n\x01\x1b x\xf0\x9f\x93\xba ") == "Cafe ' n x");
  CHECK(clean("\xc5\x81\xc3\xb3" "d\xc5\xba \xce\xa9 \xc3") == "Lodz ?");
  CHECK(clean(std::string(500, 'w')).size() == 63);
  Url u;
  CHECK(parseUrl("http://192.168.1.5:8060/a/b.xml", u) && u.port == 8060 && !strcmp(u.path, "/a/b.xml"));
  CHECK(parseUrl("http://192.168.1.5", u) && !strcmp(u.path, "/"));
  for (const char* s : {"http://192.168.1.555/", "http://a.b/", "ftp://1.2.3.4/", "http://1.2.3.4:99999/", "http://1.2.3.4:/", "http://1.2.3.4x/", "http://1.2.3.4/a b", ""}) CHECK(!parseUrl(s, u));
  Http h;
  for (size_t step : {1, 3, 1000}) {
    CHECK(web("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello", step, h) == "hello" && h.done() && h.status == 200 && !h.close);
    CHECK(web("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n4;x=1\r\n you\r\n0\r\n\r\n", step, h) == "hello you" && h.done());
    CHECK(web("HTTP/1.0 403 No\r\n\r\nECP", step, h) == "ECP" && h.done() && h.status == 403 && h.close);
    web("HTTP/1.1 200 OK\r\nContent-Length: -5\r\n\r\nhello", step, h); CHECK(h.bad());
    web("HTTP/1.1 200 OK\r\nContent-Length: 50\r\n\r\nhello", step, h); CHECK(h.bad());
    web("HTTP/1.1 100 Go\r\n\r\nHTTP/1.1 204 OK\r\n\r\n", step, h); CHECK(h.done() && h.status == 204);
    CHECK(web("HTTP/1.1 200 OK\r\n\r\n" + std::string(5000, 'x'), step, h).size() == 999 && h.cut);
  }
  std::string x = "<?xml?><a:root><t>one</t><list><t x='>'>two &amp; &#233;&lt;b&gt;</t><t/></list><n> 42</n><deep><deep>in</deep>out</deep></a:root>";
  const char *p = x.data(), *e = p + x.size();
  char o[40];
  CHECK(xmlText(p, e, "t", o, sizeof o) && !strcmp(o, "one"));
  Span l = xml(p, e, "list");
  CHECK(l && xmlText(l.p, l.end(), "t", o, sizeof o) && !strcmp(o, "two & e<b>"));
  CHECK(xmlNumber(p, e, "n") == 42 && xmlNumber(p, e, "none") == -1);
  Span d = xml(p, e, "deep");
  CHECK(std::string(d.p, d.n) == "<deep>in</deep>out");
  std::string app = "<app id=\"tvinput.hdmi1\" type=\"tvin\" version='1.0'>Game &quot;box&quot;</app>";
  Span at;
  CHECK(xml(app.data(), app.data() + app.size(), "app", &at) && attr(at, "id", o, sizeof o) && !strcmp(o, "tvinput.hdmi1") && attr(at, "version", o, sizeof o) && !strcmp(o, "1.0") && !attr(at, "ype", o, sizeof o));
  CHECK(clockSeconds("0:03:20") == 200 && clockSeconds("NOT_IMPLEMENTED") == -1 && clockSeconds("0:99:00") == -1);
  std::string s = "HTTP/1.1 200 OK\r\nST: roku:ecp\r\nLOCATION:http://1.2.3.4:8060/ \r\n\r\n";
  CHECK(header(s.data(), s.size(), "location", o, sizeof o) && !strcmp(o, "http://1.2.3.4:8060/"));
  // mDNS
  uint8_t q[300];
  const char* types[] = {"_wled._tcp.local", "_hue._tcp.local"};
  size_t n = dnsQuery(q, sizeof q, types, 2, true);
  CHECK(n == 12 + 18 + 4 + 17 + 4);
  CHECK(q[5] == 2 && dnsName(q, n, 12, o, sizeof o) && !strcmp(o, "_wled._tcp.local"));
  std::string m("\0\0\x84\0\0\0\0\2\0\0\0\0\5_wled\4_tcp\5local\0\0\x0c\0\1\0\0\0\x0a\0\7\4Desk\xc0\x0c\xc0\x28\0\x21\0\1\0\0\0\x0a\0\x08\0\0\0\0\0\x50\1a\0", 12 + 18 + 10 + 7 + 2 + 10 + 9);
  int got = 0;
  dnsAnswers((const uint8_t*)m.data(), m.size(), [&](DnsRecord& r) {
    char t[160];
    if (r.type == DNS_PTR) { CHECK(dnsName((const uint8_t*)m.data(), m.size(), r.at, t, sizeof t) && !strcmp(t, "Desk._wled._tcp.local")); got++; }
    if (r.type == DNS_SRV) { CHECK(!strcmp(r.name, "Desk._wled._tcp.local") && r.data[5] == 80); got++; }
  });
  CHECK(got == 2);
  uint8_t k[] = "{\"system\":{}}", k2[sizeof k];
  memcpy(k2, k, sizeof k);
  kasaMix(k2, sizeof k);
  CHECK(k2[0] == (171 ^ '{'));
  kasaClear(k2, sizeof k);
  CHECK(!memcmp(k, k2, sizeof k));
  uint8_t mac[6] = {1, 2, 3, 4, 5, 6}, body[25] = {};
  CHECK(lifx(q, 119, mac, 2, 7, body, 25) == 61 && lifxOk(q, 61) && !lifxOk(q, 60) && q[32] == 119);
  n = castFrame(q, sizeof q, "receiver-0", "urn:x", "{\"type\":\"PING\"}");
  Span f, sp, j;
  CHECK(n && castRead(q + 4, n - 4, f, sp, j) && std::string(j.p, j.n) == "{\"type\":\"PING\"}" && std::string(f.p, f.n) == "sender-0");
  int hu = 0, sa = 0;
  for (int i = 0; i < 360; i += 7) { Rgb c = hsv(i, 100); toHsv(c.r, c.g, c.b, hu, sa); CHECK(abs(hu - i) <= 1 && sa == 100); }
  float cx, cy;
  toXy({255, 0, 0}, cx, cy);
  CHECK(fabsf(cx - 0.640f) < 0.01f && fabsf(cy - 0.330f) < 0.01f);
  // Broken ones: change, cut and repeat real messages.
  std::vector<std::string> real = {x, app, s, m, std::string((char*)q, n), "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n",
    "<root><device><friendlyName>A</friendlyName><service><serviceType>x</serviceType></service></device></root>"};
  for (int i = 0; i < 3000000; i++) {
    std::string r = real[rnd() % real.size()];
    for (int t = rnd() % 6; t >= 0; t--) {
      if (r.empty()) break;
      size_t a = rnd() % r.size();
      switch (rnd() % 4) {
        case 0: r[a] = rnd(); break;
        case 1: r.resize(a); break;
        case 2: r.insert(a, r.substr(rnd() % r.size(), rnd() % 40)); break;
        case 3: r[a] = "<>&;:=\"'\xff\xc0\0/"[rnd() % 12]; break;
      }
    }
    if (r.size() > 60000) continue;
    char* b = edge(r.size());
    memcpy(b, r.data(), r.size());
    const uint8_t* ub = (const uint8_t*)b;
    char t[24];
    for (const char* tag : {"t", "app", "list", "friendlyName", "service"}) { Span a; Span v = xml(b, b + r.size(), tag, &a); if (v) { CHECK(v.end() <= b + r.size()); xmlText(b, b + r.size(), tag, t, sizeof t); attr(a, "id", t, sizeof t); } }
    header(b, r.size(), "location", t, sizeof t);
    dnsAnswers(ub, r.size(), [&](DnsRecord& d) { char w[160]; dnsName(ub, r.size(), d.at, w, sizeof w); txt(d.data, d.n, "fn", t, sizeof t); });
    castRead(ub, r.size(), f, sp, j);
    lifxOk(ub, r.size());
    Png g; pngHead(ub, r.size(), g);
    plain(b, r.size(), t, sizeof t);
    web(r, 1 + rnd() % 50, h, 64);
  }
  printf(bad ? "%d WRONG\n" : "all good\n", bad);
  return bad;
}
