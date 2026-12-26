// One web server for the phone link and the guests. A second one would take three more of the sixteen sockets there are.
#include <WiFi.h>
#include <lwip/sockets.h>
#include "core.h"
#include "nat.h"
#include "web.h"

namespace web {
static httpd_handle_t httpd = nullptr;
static volatile bool phoneOn = false;
static volatile Handler guestPage = nullptr;
enum Kind : uint8_t { PLAIN, GUEST, SOCKET };
static volatile Kind kinds[64];  // by socket number

httpd_handle_t server() { return httpd; }
void hangUp(int fd) { if (httpd) httpd_sess_trigger_close(httpd, fd); }

bool viaHotspot(httpd_req_t* r) {
  sockaddr_in6 a = {};
  socklen_t n = sizeof a;
  if (getsockname(httpd_req_to_sockfd(r), (sockaddr*)&a, &n) != 0) return true;  // when in doubt, not the phone link
  uint32_t ip = a.sin6_family == AF_INET ? ((sockaddr_in*)&a)->sin_addr.s_addr : a.sin6_addr.un.u32_addr[3];
  IPAddress own;
  own.fromString(net::HOTSPOT_IP);
  return ip == (uint32_t)own;
}
// The other end's address on the hotspot, 0 = it is somewhere else. In network order, the port is not.
static uint32_t hotspotPeer(int fd, uint16_t& port) {
  sockaddr_in6 a = {};
  socklen_t n = sizeof a;
  if (getpeername(fd, (sockaddr*)&a, &n) != 0) return 0;
  const bool v4 = a.sin6_family == AF_INET;
  uint32_t ip = v4 ? ((sockaddr_in*)&a)->sin_addr.s_addr : a.sin6_addr.un.u32_addr[3];
  port = ntohs(v4 ? ((sockaddr_in*)&a)->sin_port : a.sin6_port);
  IPAddress own;
  own.fromString(net::HOTSPOT_IP);
  return (ip & 0x00FFFFFF) == ((uint32_t)own & 0x00FFFFFF) ? ip : 0;
}
bool fromHotspot(int fd) { uint16_t port; return hotspotPeer(fd, port) != 0; }
// When all places are taken the one that was quiet for longest has to go. That must not be the phone page's.
static void keepPhones() {
  for (int i = 0; i < 64; i++) if (kinds[i] == SOCKET) httpd_sess_update_lru_counter(httpd, i);
}
static esp_err_t refuse(httpd_req_t* r, const char* status) {
  httpd_resp_set_status(r, status);
  httpd_resp_send(r, "Not here", 8);
  return ESP_FAIL;
}
// The guest page's handler if this one is a guest, else nullptr.
static Handler asGuest(httpd_req_t* r) {
  Handler h = guestPage;
  if (!h || !viaHotspot(r)) return nullptr;
  uint16_t port = 0;
  uint32_t ip = hotspotPeer(httpd_req_to_sockfd(r), port);
  if (ip && phoneOn && nat::toPage(ip, port)) return nullptr;  // asked for the phone page by its home address, which wants the code
  kinds[httpd_req_to_sockfd(r) & 63] = GUEST;
  keepPhones();
  return h;
}
static esp_err_t onSocket(httpd_req_t* r) {
  int fd = httpd_req_to_sockfd(r);
  if (r->method == HTTP_GET) {  // the handshake just finished
    if (asGuest(r) || !phoneOn) return ESP_FAIL;
    kinds[fd & 63] = SOCKET;
  }
  return remote::webSocket(r);
}
static esp_err_t onUpdate(httpd_req_t* r) {
  if (Handler h = asGuest(r)) return h(r);
  return phoneOn ? remote::webUpdate(r) : refuse(r, "404 Not Found");
}
static esp_err_t onGet(httpd_req_t* r) {
  if (Handler h = asGuest(r)) return h(r);
  return phoneOn ? remote::webGet(r) : refuse(r, "404 Not Found");
}
static esp_err_t onPost(httpd_req_t* r) {
  if (Handler h = asGuest(r)) return h(r);
  return refuse(r, "404 Not Found");
}
static esp_err_t onOpen(httpd_handle_t, int fd) { kinds[fd & 63] = PLAIN; return ESP_OK; }
static void onClose(httpd_handle_t, int fd) {
  Kind k = kinds[fd & 63];
  kinds[fd & 63] = PLAIN;
  if (k == SOCKET) remote::webClosed(fd);
  close(fd);
}

static void settle() {
  if (!phoneOn && !guestPage) {
    if (httpd) httpd_stop(httpd);
    httpd = nullptr;
    return;
  }
  if (httpd) return;
  httpd_config_t c = HTTPD_DEFAULT_CONFIG();
  c.stack_size = 8192;
  c.max_open_sockets = 8;
  c.lru_purge_enable = true;
  c.recv_wait_timeout = c.send_wait_timeout = 4;  // one slow guest holds up everyone
  c.open_fn = onOpen;
  c.close_fn = onClose;
  c.uri_match_fn = httpd_uri_match_wildcard;
  c.core_id = 0;
  if (httpd_start(&httpd, &c) != ESP_OK) { httpd = nullptr; return; }
  auto answer = [](const char* uri, httpd_method_t m, Handler h, bool socket = false) {
    httpd_uri_t u = {};
    u.uri = uri; u.method = m; u.handler = h; u.is_websocket = socket;
    httpd_register_uri_handler(httpd, &u);
  };
  answer("/ws", HTTP_GET, onSocket, true);
  answer("/update", HTTP_POST, onUpdate);
  answer("/*", HTTP_GET, onGet);
  answer("/*", HTTP_POST, onPost);
}
void phone(bool on) {
  if (on != phoneOn) nat::page(on);
  phoneOn = on;
  settle();
}
void guests(Handler h) {
  guestPage = h;
  if (!h && phoneOn) for (int i = 0; i < 64; i++) if (kinds[i] == GUEST) hangUp(i);
  settle();
}
}  // namespace web
