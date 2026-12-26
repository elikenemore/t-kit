#pragma once
// The one web server, on port 80. Guests on the guest network get the guest page, everyone else the phone link, by the way they came in.
#include <esp_http_server.h>

namespace web {
using Handler = esp_err_t (*)(httpd_req_t*);
void phone(bool on);          // the phone link needs it (remote.cpp)
void guests(Handler h);       // answers everything that comes in over the guest network. nullptr = no guests
bool viaHotspot(httpd_req_t* r);
bool fromHotspot(int fd);     // whoever is at the other end is on the hotspot, whatever address they asked for
httpd_handle_t server();      // nullptr = off
void hangUp(int fd);
}  // namespace web

// What the phone link answers with (remote.cpp), called by the server's task.
namespace remote {
esp_err_t webSocket(httpd_req_t* r);
esp_err_t webUpdate(httpd_req_t* r);
esp_err_t webGet(httpd_req_t* r);
void webClosed(int fd);  // a web socket has gone
}  // namespace remote
