#pragma once
// Shared by the three network files of the Smart home app only.
#include <atomic>
#include "smart.h"

struct mbedtls_ssl_context;
namespace smart {
struct PsramJson : ArduinoJson::Allocator {
  void* allocate(size_t n) override { return ps_malloc(n); }
  void deallocate(void* p) override { free(p); }
  void* reallocate(void* p, size_t n) override { return ps_realloc(p, n); }
};
extern PsramJson psram;

// ---- smart_net.cpp: sockets that can be given up at any moment
extern std::atomic<bool> quit;    // the app is closing: every wait ends now
extern std::atomic<bool> urgent;  // the owner did something: background questions end now
extern bool background;           // this is a background question
struct Tls;
struct Link {  // one connection that stays open between questions
  int fd = -1;
  uint32_t ip = 0, usedAt = 0;
  uint16_t port = 0;
  Tls* tls = nullptr;
  bool open(uint32_t ip, uint16_t port, bool secure, int ms);  // keeps the one it has if it is the same
  bool write(const void* p, size_t n, int ms = 1500);
  int read(void* p, size_t n, int ms);  // 0 = the other side closed, -1 = nothing in time
  void close();
};
extern Link plainLink, safeLink;     // one of each: TLS takes 40 KB of the small fast memory
extern char* page;                   // the last answer, PAGE bytes with a 0 at the end
extern size_t pageN;
constexpr size_t PAGE = 160 * 1024;
bool netOpen();
void netClose();
bool netReady();
bool aborted();                      // stop waiting?
extern bool answered;                // set it when the packet somebody waits for with pump(-1) has come
bool pump(int fd, bool writing, int ms);  // waits for this connection (or just waits, fd = -1) while the search keeps listening
void sendTo(uint32_t ip, uint16_t port, const void* p, size_t n, int from);  // from: one of the five below
enum { ASK_SSDP, ASK_MDNS, ASK_BULBS, ASK_GOVEE, ASK_TUYA, ASKS };
void listenOn(uint16_t port);        // the fifth one moves from port to port
struct Ask { const char* method = "GET"; uint32_t ip = 0; uint16_t port = 80; const char* path = "/"; const char* body = nullptr; const char* type = "application/json"; const char* extra = ""; int ms = 2500; bool secure = false; };
int http(const Ask& a);              // the status, 0 = no answer. The body is in page
bool jsonPage(JsonDocument& doc, const JsonDocument* filter = nullptr);
void pageText(const char* from, const char* tag, char* out, size_t size);

// ---- smart_talk.cpp: what each kind of device says
enum Went : uint8_t { OK_, NO_ANSWER, REFUSED, GIVEN_UP };
bool identify(Kind k, uint32_t ip, uint16_t port, const char* path, bool secure, Device& d);  // true = d is filled in
Went ask(Device& d, bool open);                             // its state now. open: its page is on screen
Went tell(Device& d, Want& w, const char*& why);            // why: in words for the owner when it did not work
void bulbSaid(uint32_t ip, uint16_t port, uint8_t* p, size_t n);
void goveeSaid(uint32_t ip, uint8_t* p, size_t n);
void wake(const Device& d);
uint16_t* rokuLogo(const Device& d, const char* id, bool& later);  // nullptr = no picture. later: it was only interrupted
bool rokuChannels(const Device& d);
int huePair(Device& d);                                     // 1 = got the key, 0 = button not pressed yet, -1 = no answer
const char* wizScene(int i);
int gapMs(Kind k);                                          // the shortest time between two orders

// ---- smart_tuya.cpp: Smart Life devices, their keys and the maker's cloud
bool tuyaWho(uint32_t ip, const char* about, Device& d);
Went tuyaAsk(Device& d, bool open);
Went tuyaTell(Device& d, Want& w, const char*& why);
void tuyaForgo(const Device& d);                            // an order came to nothing: show what it really is again
void tuyaSaid(uint32_t ip, uint8_t* p, size_t n);
void tuyaTurn();                                            // every round of the task: listen on the next port, hang up what is idle
void tuyaDrop();
void tuyaLoad();
void tuyaSave(bool now);
void tuyaFree();
int tuyaEffects(const Device& d);
const char* tuyaEffect(const Device& d, int i);

// ---- smart.cpp: the table and the task
void recheck(Kind k);                                       // ask all of these who they are again: their keys changed
void sayAll(bool ok, const char* text);                     // a note about no device
struct Lock { Lock(); ~Lock(); };
void ssdpSaid(uint32_t ip, const char* p, size_t n);
void mdnsSaid(uint32_t ip, const uint8_t* p, size_t n);
void candidate(Kind k, uint32_t ip, uint16_t port, const char* path = "/", bool secure = false);  // worth asking who it is
void merge(Device& d);                                      // new or found again
void rooms(const Device& bridge, const std::function<void(Device&)>& f);  // changes the live state of every room of a bridge
void put(const Device& d);                                  // live state back into the table, unless the owner just changed it
void heardFrom(uint32_t ip, const char* name, const char* what, const char* says, const char* maker, Icon icon, uint8_t rank);
void setChannels(const char* id, const Channel* list, int n);
void setEffects(const char* id, char* text);                // names one after the other, each with a 0, ended by an empty one. Takes the memory
}  // namespace smart
