// Checks toolkit/src/smart_tuya_proto.h on a PC. tuya_test.py builds and runs it, also against the pretend device of tuya.py.
//   tuya_test                                  the signatures of the maker's own examples, colors, words, every version against itself, rubbish
//   tuya_test talk <port> <version> <key> [old] [dps]   connects to 127.0.0.1, asks, changes, prints what it hears
//   tuya_test open <hex>                       what a device calls out
#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#include <string>
#include <vector>
#include "../../toolkit/src/smart_tuya_proto.h"
using namespace smart;
using namespace smart::tuya;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); bad++; } } while (0)
static int bad = 0;
static uint32_t seed = 1;
static uint32_t rnd() { seed ^= seed << 13; seed ^= seed >> 17; return seed ^= seed << 5; }

// ---------------------------------------------------------------- the arithmetic, from Windows
static BCRYPT_ALG_HANDLE alg(LPCWSTR id, LPCWSTR mode, ULONG flags) {
  BCRYPT_ALG_HANDLE h = nullptr;
  BCryptOpenAlgorithmProvider(&h, id, nullptr, flags);
  if (mode) BCryptSetProperty(h, BCRYPT_CHAINING_MODE, (PUCHAR)mode, (ULONG)(wcslen(mode) + 1) * 2, 0);
  return h;
}
static void digest(BCRYPT_ALG_HANDLE h, const void* key, size_t kn, const void* p, size_t n, uint8_t* out, size_t on) {
  BCRYPT_HASH_HANDLE x;
  BCryptCreateHash(h, &x, nullptr, 0, (PUCHAR)key, (ULONG)kn, 0);
  BCryptHashData(x, (PUCHAR)p, (ULONG)n, 0);
  BCryptFinishHash(x, out, (ULONG)on, 0);
  BCryptDestroyHash(x);
}
namespace smart { namespace tuya {
void md5(const void* p, size_t n, uint8_t out[16]) { static auto h = alg(BCRYPT_MD5_ALGORITHM, nullptr, 0); digest(h, nullptr, 0, p, n, out, 16); }
void sha256(const void* p, size_t n, uint8_t out[32]) { static auto h = alg(BCRYPT_SHA256_ALGORITHM, nullptr, 0); digest(h, nullptr, 0, p, n, out, 32); }
void hmac(const void* k, size_t kn, const void* p, size_t n, uint8_t out[32]) { static auto h = alg(BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG); digest(h, k, kn, p, n, out, 32); }
void ecb(const uint8_t key[16], bool enc, uint8_t* p, size_t n) {
  static auto h = alg(BCRYPT_AES_ALGORITHM, BCRYPT_CHAIN_MODE_ECB, 0);
  BCRYPT_KEY_HANDLE k;
  ULONG got;
  BCryptGenerateSymmetricKey(h, &k, nullptr, 0, (PUCHAR)key, 16, 0);
  if (enc) BCryptEncrypt(k, p, (ULONG)n, nullptr, nullptr, 0, p, (ULONG)n, &got, 0);
  else BCryptDecrypt(k, p, (ULONG)n, nullptr, nullptr, 0, p, (ULONG)n, &got, 0);
  BCryptDestroyKey(k);
}
bool gcm(const uint8_t key[16], bool enc, const uint8_t iv[12], const void* aad, size_t an, uint8_t* p, size_t n, uint8_t tag[16]) {
  static auto h = alg(BCRYPT_AES_ALGORITHM, BCRYPT_CHAIN_MODE_GCM, 0);
  BCRYPT_KEY_HANDLE k;
  ULONG got;
  BCryptGenerateSymmetricKey(h, &k, nullptr, 0, (PUCHAR)key, 16, 0);
  BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO m;
  BCRYPT_INIT_AUTH_MODE_INFO(m);
  m.pbNonce = (PUCHAR)iv; m.cbNonce = 12; m.pbAuthData = (PUCHAR)aad; m.cbAuthData = (ULONG)an; m.pbTag = tag; m.cbTag = 16;
  NTSTATUS r = enc ? BCryptEncrypt(k, p, (ULONG)n, &m, nullptr, 0, p, (ULONG)n, &got, 0) : BCryptDecrypt(k, p, (ULONG)n, &m, nullptr, 0, p, (ULONG)n, &got, 0);
  BCryptDestroyKey(k);
  return r >= 0;
}
void random(void* p, size_t n) { BCryptGenRandom(nullptr, (PUCHAR)p, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG); }
}}  // namespace smart::tuya

// ---------------------------------------------------------------- a talk over a real connection
static SOCKET sock;
static uint8_t in[FRAME];
static size_t inN = 0, used = 0;
static int receive(const Session& s, Frame& f) {  // 1 = one message, 0 = closed, -1 = nothing in time, -2 = another key
  memmove(in, in + used, inN -= used);
  used = 0;
  for (;;) {
    int n = frameSize(in, inN);
    if (n < 0) return -2;
    if (n) { used = n; return unpack(s, in, n, f) ? 1 : -2; }
    int k = recv(sock, (char*)in + inN, (int)(sizeof in - inN), 0);
    if (k <= 0) return k ? -1 : 0;
    inN += k;
  }
}
static int talk(int port, int version, const char* key, bool old, const char* dps) {
  const char* id = "ebmock0123456789abcd";
  WSADATA w;
  WSAStartup(0x202, &w);
  sock = socket(AF_INET, SOCK_STREAM, 0);
  DWORD ms = 1500;
  setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (char*)&ms, sizeof ms);
  sockaddr_in a = {};
  a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = 0x0100007F;
  if (connect(sock, (sockaddr*)&a, sizeof a)) return puts("no connection"), 1;
  Session s;
  Frame f;
  static uint8_t out[FRAME];
  char t[1024];
  uint8_t cmd;
  s.version = version; s.old = old;
  memcpy(s.real, key, 16);
  memcpy(s.key, key, 16);
  if (version >= 34) {
    size_t n = hello(s, out, sizeof out);
    send(sock, (char*)out, (int)n, 0);
    int r = receive(s, f);
    if (r != 1) return printf("no hello %d\n", r), 1;
    if (!(n = helloDone(s, f, out, sizeof out))) return puts("wrong key"), 1;
    send(sock, (char*)out, (int)n, 0);
  }
  auto ask = [&](bool changing, const char* what) {
    size_t n = changing ? change(s, id, 1700000000, what, t, sizeof t, cmd) : question(s, id, 1700000000, what, t, sizeof t, cmd);
    n = pack(s, cmd, t, n, out, sizeof out);
    send(sock, (char*)out, (int)n, 0);
    for (int i = 0; i < 2; i++) {
      int r = receive(s, f);
      if (r != 1) { printf("%d\n", r); return false; }
      printf("%u %u %s\n", (unsigned)f.cmd, (unsigned)f.ret, f.text);
      if (f.ret || (!changing && f.n)) break;
    }
    return true;
  };
  if (!ask(false, "{\"1\":null,\"101\":null}")) return 1;
  if (*dps && !ask(true, dps)) return 1;
  size_t n = pack(s, ALIVE, "{}", 2, out, sizeof out);
  send(sock, (char*)out, (int)n, 0);
  if (receive(s, f) == 1) printf("%u %u %s\n", (unsigned)f.cmd, (unsigned)f.ret, f.text);
  return 0;
}

static std::string words(const char* code, size_t size = 32) { char o[64]; readable(code, o, size); return o; }
int main(int n, char** v) {
  if (n > 4 && !strcmp(v[1], "talk")) { bool old = n > 5 && !strcmp(v[5], "old"); return talk(atoi(v[2]), atoi(v[3]), v[4], old, n > (old ? 6 : 5) ? v[old ? 6 : 5] : ""); }
  if (n == 3 && !strcmp(v[1], "open")) {
    std::vector<uint8_t> b;
    for (const char* p = v[2]; p[0] && p[1]; p += 2) b.push_back(hexNumber(p, 2));
    b.push_back(0);
    const char* t = found(b.data(), b.size() - 1);
    puts(t ? t : "nothing");
    return !t;
  }
  // the two examples in "Sign Requests for Cloud Authorization" on developer.tuya.com
  char s[65];
  const char *id = "1KAD46OrT9HafiKdsXeg", *secret = "4OHBOnWOqaEC1mWXOpVL3yV50s0qGSRC", *t = "1588925778000", *nonce = "5138cc3a9033d69856923fd07b491173";
  const char* heads = "area_id:29a33e8796834b1efa6\ncall_id:8afdb70ab2ed11eb85290242ac130003\n";
  CHECK(sign(id, secret, "", t, nonce, "GET", heads, "/v1.0/token?grant_type=1", "", s) && !strcmp(s, "9E48A3E93B302EEECC803C7241985D0A34EB944F40FB573C7B5C2A82158AF13E"));
  CHECK(sign(id, secret, "3f4eda2bdec17232f67c0b188af3eec1", t, nonce, "GET", heads, "/v2.0/apps/schema/users?page_no=1&page_size=50", "", s) && !strcmp(s, "AE4481C692AA80B25F3A7E12C3A5FD9BBF6251539DD78E565A1A72A508A88784"));
  CHECK(region("US") && !strcmp(region("us-e")->host, "openapi-ueaz.tuyaus.com") && !region("mars"));
  CHECK(crc32((const uint8_t*)"123456789", 9) == 0xCBF43926);

  Colour c;
  CHECK(readColour("ff0000000064ff", 255, c) && c.hue == 0 && c.sat == 39 && c.val == 100);
  CHECK(readColour("00b403e801f4", 1000, c) && c.hue == 180 && c.sat == 100 && c.val == 50);
  CHECK(readColour("0000ff", 255, c) && c.hue == 240 && c.sat == 100 && c.val == 100);
  CHECK(readColour("{\"h\":120,\"s\":500,\"v\":1000}", 1000, c) && c.hue == 120 && c.sat == 50 && c.val == 100);
  CHECK(!readColour("white", 1000, c) && !readColour("00b403e801fx", 1000, c) && !readColour("", 1000, c));
  for (int form : {14, 12, 1}) for (int h = 0; h < 360; h += 7) for (int sa = 0; sa <= 100; sa += 9) for (int val = 0; val <= 100; val += 13) {
    char o[48];
    Colour d;
    writeColour({h, sa, val}, form, 1000, o, sizeof o);
    CHECK((form == 1 || (int)strlen(o) == form) && colourForm(o) == form && readColour(o, 1000, d) && d.hue == h && abs(d.sat - sa) < 2 && abs(d.val - val) < 2);
  }
  char o[48];
  writeColour({0, 100, 100}, 14, 255, o, sizeof o);
  CHECK(!strcmp(o, "ff00000000ffff"));
  CHECK(words("flame_color") == "Flame color" && words("flame_colour") == "Flame color" && words("switch_led") == "Light" && words("led_mode") == "LED mode" && words("FlameSpeed") == "Flame speed" && words("a") == "A" && words("") == "");
  CHECK(words("flame_colour_and_more", 8) == "Flame c");

  // every version against itself, the way the other side answers
  static uint8_t b[FRAME + 1];
  for (int version : {31, 32, 33, 34, 35}) for (int len : {0, 1, 15, 16, 17, 300, 2000}) {
    Session a, d;
    a.version = d.version = version;
    memcpy(a.real, "0123456789abcdef", 16); memcpy(a.key, version >= 34 ? "fedcba9876543210" : "0123456789abcdef", 16);
    d = a;
    std::string text = "{" + std::string(len, 'x');
    Frame f;
    for (uint32_t cmd : {(uint32_t)ORDER, (uint32_t)QUERY}) {
      size_t k = pack(a, cmd, text.data(), text.size(), b, FRAME);
      CHECK(k && frameSize(b, k) == (int)k && frameSize(b, k - 1) == 0 && frameSize(b, 10) == 0);
      CHECK(unpack(d, b, k, f) && f.cmd == cmd && std::string(f.text, f.n) == text && !f.text[f.n]);
      if (version < 32 && cmd == QUERY) continue;
      pack(a, cmd, text.data(), text.size(), b, FRAME);
      Session other = d;
      memcpy(other.key, "another key 1234", 16);
      CHECK(!unpack(other, b, k, f) || std::string(f.text, f.n) != text);
    }
    CHECK(!pack(a, QUERY, text.data(), text.size(), b, text.size() + 60));
  }
  // rubbish: no crash, no endless loop, nothing outside the message is touched
  for (int i = 0; i < 400000; i++) {
    Session a;
    a.version = 31 + rnd() % 5;
    memcpy(a.real, "0123456789abcdef", 16); memcpy(a.key, a.real, 16);
    size_t k = i % 3 ? pack(a, rnd() % 20, "{\"dps\":{\"1\":true}}", 18, b, FRAME) : 40 + rnd() % 200;
    if (i % 3 == 0) { for (size_t q = 0; q < k; q++) b[q] = rnd(); big32(b, rnd() % 2 ? 0x55AA : 0x6699); big32(b + 12, k - 16); if (b[2] == 0x66) { big32(b + 14, k - 22); } }
    for (int q = rnd() % 4; q > 0; q--) b[rnd() % k] = rnd();
    b[k] = 0xEE;
    a.version = 31 + rnd() % 5;
    int z = frameSize(b, k);
    Frame f;
    if (z > 0 && z <= (int)k && unpack(a, b, z, f)) CHECK(f.text >= (char*)b && f.text + f.n < (char*)b + z);
    CHECK(b[k] == 0xEE);
    b[k] = 0;
    if (const char* x = found(b, k)) CHECK(field(x, "gwId", o, sizeof o) || true);
  }
  puts(bad ? "BROKEN" : "all right");
  return bad;
}
