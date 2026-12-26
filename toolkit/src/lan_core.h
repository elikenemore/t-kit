#pragma once
// Works out what the devices on a Wi-Fi are, from their address, their name and their maker. Plain C++ without Arduino, so
// tools/lan_test.cpp can feed it rubbish on a PC. Everything here comes from strangers: lengths are checked, text goes through plain().
#include "smart_parse.h"

namespace lan {
enum Kind : uint8_t { PHONE, TABLET, WATCH, COMPUTER, TV, SPEAKER, CONSOLE, FIRE, LIGHT, CAMERA, APPLIANCE, VACUUM, PRINTER, GADGET, STORAGE, HIDDEN, UNKNOWN, NETBOX, ROUTER, SELF, KINDS };
enum Group : uint8_t { PEOPLE, MEDIA, THINGS, OTHERS, NETWORK, GROUPS };  // in this order on the screen
inline Group groupOf(Kind k) { return k <= COMPUTER ? PEOPLE : k <= CONSOLE ? MEDIA : k <= STORAGE ? THINGS : k <= UNKNOWN ? OTHERS : NETWORK; }

struct Rule { const char* word; Kind kind; const char* what; };
// Words in the name. They have to start where a word starts. A * at the end: more letters may follow, a * in front: also inside a word.
static const Rule NAMES[] = {
    {"iphone", PHONE, "iPhone"}, {"ipad", TABLET, "iPad"}, {"ipod", PHONE, "iPod"}, {"*watch", WATCH, "Watch"}, {"macbook*", COMPUTER, "MacBook"}, {"imac", COMPUTER, "iMac"}, {"mac", COMPUTER, "Mac"},
    {"macmini", COMPUTER, "Mac mini"}, {"mbp", COMPUTER, "MacBook"}, {"mba", COMPUTER, "MacBook"}, {"homepod*", SPEAKER, "HomePod"}, {"appletv", TV, "Apple TV"}, {"apple-tv", TV, "Apple TV"},
    {"roku*", TV, "Roku"}, {"chromecast*", TV, "Chromecast"}, {"firetv*", TV, "Fire TV"}, {"fire-tv", TV, "Fire TV"}, {"aftv*", TV, "Fire TV"}, {"bravia*", TV, "Sony TV"}, {"webos*", TV, "LG TV"}, {"lgwebos*", TV, "LG TV"},
    {"vizio*", TV, "Vizio TV"}, {"hisense*", TV, "Hisense TV"}, {"shield", TV, "Nvidia Shield"}, {"plus-series*", TV, "TV"}, {"smarttv*", TV, "TV"}, {"tv", TV, "TV"}, {"*-tv", TV, "TV"},
    {"fireplace*", FIRE, "Fireplace"}, {"heater*", FIRE, "Heater"}, {"touchstone*", FIRE, "Fireplace"}, {"dimplex*", FIRE, "Fireplace"}, {"sideline*", FIRE, "Fireplace"},
    {"washer*", APPLIANCE, "Washer"}, {"dryer*", APPLIANCE, "Dryer"}, {"dishwasher*", APPLIANCE, "Dishwasher"}, {"fridge*", APPLIANCE, "Fridge"}, {"refrigerator*", APPLIANCE, "Fridge"}, {"oven", APPLIANCE, "Oven"},
    {"microwave*", APPLIANCE, "Microwave"}, {"thermostat*", APPLIANCE, "Thermostat"}, {"ecobee*", APPLIANCE, "Thermostat"}, {"airfryer*", APPLIANCE, "Air fryer"}, {"purifier*", APPLIANCE, "Air purifier"},
    {"garage*", GADGET, "Garage door"}, {"myq*", GADGET, "Garage door"}, {"sprinkler*", GADGET, "Sprinklers"}, {"rachio*", GADGET, "Sprinklers"},
    {"roomba*", VACUUM, "Robot vacuum"}, {"irobot*", VACUUM, "Robot vacuum"}, {"roborock*", VACUUM, "Robot vacuum"}, {"vacuum*", VACUUM, "Robot vacuum"}, {"braava*", VACUUM, "Robot mop"},
    {"camera*", CAMERA, "Camera"}, {"ipcam*", CAMERA, "Camera"}, {"wyze*", CAMERA, "Wyze camera"}, {"doorbell*", CAMERA, "Doorbell"}, {"ring-*", CAMERA, "Ring camera"}, {"blink-*", CAMERA, "Blink camera"}, {"arlo*", CAMERA, "Camera"}, {"reolink*", CAMERA, "Camera"},
    {"sonos*", SPEAKER, "Sonos speaker"}, {"echo", SPEAKER, "Echo speaker"}, {"echo-*", SPEAKER, "Echo speaker"}, {"alexa*", SPEAKER, "Echo speaker"}, {"google-home*", SPEAKER, "Google speaker"}, {"googlehome*", SPEAKER, "Google speaker"},
    {"nest-mini*", SPEAKER, "Google speaker"}, {"nest-hub*", SPEAKER, "Google display"}, {"soundbar*", SPEAKER, "Soundbar"}, {"bose*", SPEAKER, "Bose speaker"}, {"denon*", SPEAKER, "Receiver"}, {"yamaha*", SPEAKER, "Receiver"}, {"speaker*", SPEAKER, "Speaker"},
    {"xbox*", CONSOLE, "Xbox"}, {"playstation*", CONSOLE, "PlayStation"}, {"ps5*", CONSOLE, "PlayStation 5"}, {"ps4*", CONSOLE, "PlayStation 4"}, {"nintendo*", CONSOLE, "Nintendo"}, {"steamdeck*", CONSOLE, "Steam Deck"}, {"quest", CONSOLE, "VR headset"}, {"oculus*", CONSOLE, "VR headset"},
    {"printer*", PRINTER, "Printer"}, {"epson*", PRINTER, "Printer"}, {"canon*", PRINTER, "Printer"}, {"brw*", PRINTER, "Brother printer"}, {"brn*", PRINTER, "Brother printer"}, {"npi*", PRINTER, "HP printer"}, {"officejet*", PRINTER, "HP printer"}, {"deskjet*", PRINTER, "HP printer"}, {"laserjet*", PRINTER, "HP printer"}, {"envy*", PRINTER, "HP printer"},
    {"desktop-*", COMPUTER, "Windows PC"}, {"laptop*", COMPUTER, "Laptop"}, {"pc", COMPUTER, "Computer"}, {"*-pc", COMPUTER, "Computer"}, {"surface*", COMPUTER, "Surface"}, {"chromebook*", COMPUTER, "Chromebook"}, {"thinkpad*", COMPUTER, "Laptop"}, {"raspberrypi*", COMPUTER, "Raspberry Pi"},
    {"alienware*", COMPUTER, "Alienware PC"}, {"ubuntu*", COMPUTER, "Linux computer"}, {"server*", COMPUTER, "Server"}, {"homeassistant*", COMPUTER, "Home Assistant"},
    {"diskstation*", STORAGE, "Network drive"}, {"nas", STORAGE, "Network drive"}, {"mycloud*", STORAGE, "Network drive"},
    {"android*", PHONE, "Android phone"}, {"galaxy-tab*", TABLET, "Galaxy tablet"}, {"galaxy*", PHONE, "Galaxy phone"}, {"pixel*", PHONE, "Pixel phone"}, {"oneplus*", PHONE, "OnePlus phone"}, {"sm-*", PHONE, "Samsung phone"}, {"redmi*", PHONE, "Xiaomi phone"}, {"moto-*", PHONE, "Motorola phone"}, {"phone*", PHONE, "Phone"}, {"*phone", PHONE, "Phone"}, {"kindle*", TABLET, "Kindle"}, {"tablet*", TABLET, "Tablet"},
    {"hue*", LIGHT, "Hue bridge"}, {"philips-hue*", LIGHT, "Hue bridge"}, {"wled*", LIGHT, "LED strip"}, {"lifx*", LIGHT, "LIFX light"}, {"wiz*", LIGHT, "WiZ light"}, {"govee*", LIGHT, "Govee light"}, {"nanoleaf*", LIGHT, "Nanoleaf light"}, {"bulb*", LIGHT, "Light"}, {"lamp*", LIGHT, "Light"}, {"light*", LIGHT, "Light"},
    {"shelly*", GADGET, "Shelly switch"}, {"tasmota*", GADGET, "Tasmota gadget"}, {"plug*", GADGET, "Smart plug"}, {"wemo*", GADGET, "Wemo switch"}, {"kasa*", GADGET, "Kasa gadget"}, {"tapo*", GADGET, "Tapo gadget"}, {"hs1*", GADGET, "Kasa switch"}, {"hs2*", GADGET, "Kasa switch"}, {"kl1*", LIGHT, "Kasa light"},
    {"esphome*", GADGET, "Home-made gadget"}, {"esp*", GADGET, "Smart gadget"}, {"tuya*", GADGET, "Smart gadget"}, {"wlan0", GADGET, "Smart gadget"}, {"lwip*", GADGET, "Smart gadget"},
    {"router*", NETBOX, "Router"}, {"gateway*", NETBOX, "Router"}, {"eero*", NETBOX, "Wi-Fi box"}, {"deco*", NETBOX, "Wi-Fi box"}, {"orbi*", NETBOX, "Wi-Fi box"}, {"mesh*", NETBOX, "Wi-Fi box"}, {"extender*", NETBOX, "Wi-Fi extender"}, {"repeater*", NETBOX, "Wi-Fi extender"}, {"accesspoint*", NETBOX, "Wi-Fi box"}, {"unifi*", NETBOX, "Wi-Fi box"},
};
// The maker of its Wi-Fi part, when the name says nothing. Exactly as in tools/makers.py
static const Rule MAKERS[] = {
    {"Apple", UNKNOWN, "Apple device"}, {"Samsung", UNKNOWN, "Samsung device"}, {"Google", UNKNOWN, "Google device"}, {"Amazon", SPEAKER, "Echo, Fire TV or Kindle"}, {"Roku", TV, "Roku"}, {"Sonos", SPEAKER, "Sonos speaker"},
    {"Sony PlayStation", CONSOLE, "PlayStation"}, {"Nintendo", CONSOLE, "Nintendo"}, {"Microsoft", COMPUTER, "Xbox or Surface"}, {"Valve", CONSOLE, "Steam Deck"}, {"Meta", CONSOLE, "VR headset"},
    {"Espressif", GADGET, "Smart gadget"}, {"Tuya", GADGET, "Smart Life gadget"}, {"Bouffalo Lab", GADGET, "Smart gadget"}, {"Beken", GADGET, "Smart gadget"}, {"Realtek", UNKNOWN, "Computer or gadget"}, {"High-Flying", GADGET, "Smart gadget"}, {"AltoBeam", GADGET, "Smart gadget"},
    {"Philips Hue", LIGHT, "Hue bridge"}, {"LIFX", LIGHT, "LIFX light"}, {"WiZ", LIGHT, "WiZ light"}, {"Shelly", GADGET, "Shelly switch"}, {"BroadLink", GADGET, "Smart remote"}, {"Belkin", GADGET, "Wemo or router"},
    {"Ring", CAMERA, "Ring camera"}, {"Wyze", CAMERA, "Wyze camera"}, {"Arlo", CAMERA, "Camera"}, {"Reolink", CAMERA, "Camera"}, {"Hikvision", CAMERA, "Camera"}, {"Dahua", CAMERA, "Camera"}, {"Ezviz Software", CAMERA, "Camera"},
    {"Vizio", TV, "Vizio TV"}, {"TCL", TV, "TCL TV"}, {"Hisense", TV, "Hisense TV"}, {"Gaoshengda", TV, "TV or TV stick"}, {"Skyworth", TV, "TV or box"}, {"LG", UNKNOWN, "LG device"}, {"Sony", UNKNOWN, "Sony device"}, {"Philips", UNKNOWN, "Philips device"},
    {"Bose", SPEAKER, "Bose speaker"}, {"iRobot", VACUUM, "Robot vacuum"}, {"Roborock", VACUUM, "Robot vacuum"}, {"Ecobee", APPLIANCE, "Thermostat"}, {"Honeywell", APPLIANCE, "Thermostat"}, {"Haier", APPLIANCE, "Appliance"}, {"GE", APPLIANCE, "Appliance"}, {"Whirlpool", APPLIANCE, "Appliance"}, {"Bosch Siemens", APPLIANCE, "Appliance"}, {"GD Midea", APPLIANCE, "Appliance"},
    {"Chamberlain MyQ", GADGET, "Garage door"}, {"Peloton", GADGET, "Peloton"}, {"Tesla", GADGET, "Tesla"}, {"Garmin", WATCH, "Garmin"}, {"Fitbit", WATCH, "Fitbit"},
    {"Canon", PRINTER, "Printer"}, {"Epson", PRINTER, "Printer"}, {"Brother", PRINTER, "Printer"}, {"HP", UNKNOWN, "HP printer or PC"}, {"Xerox", PRINTER, "Printer"},
    {"Intel", COMPUTER, "Computer"}, {"Dell", COMPUTER, "Dell computer"}, {"Lenovo", COMPUTER, "Lenovo computer"}, {"Raspberry Pi", COMPUTER, "Raspberry Pi"}, {"Gigabyte", COMPUTER, "Computer"}, {"MSI", COMPUTER, "Computer"}, {"ASRock", COMPUTER, "Computer"}, {"AzureWave", UNKNOWN, "Computer or TV"}, {"Lite-On", COMPUTER, "Computer"}, {"Foxconn", UNKNOWN, "Computer or console"}, {"Asus", UNKNOWN, "Asus device"}, {"Compal", COMPUTER, "Computer"}, {"Quanta", COMPUTER, "Computer"}, {"Pegatron", COMPUTER, "Computer"}, {"Nvidia", TV, "Nvidia Shield"},
    {"Synology", STORAGE, "Network drive"}, {"QNAP", STORAGE, "Network drive"}, {"Western Digital", STORAGE, "Network drive"}, {"Seagate", STORAGE, "Network drive"},
    {"OnePlus", PHONE, "OnePlus phone"}, {"Oppo", PHONE, "Oppo phone"}, {"Vivo", PHONE, "Vivo phone"}, {"Realme", PHONE, "Realme phone"}, {"Honor", PHONE, "Honor phone"}, {"Motorola", PHONE, "Motorola phone"}, {"HTC", PHONE, "HTC phone"}, {"HMD Global", PHONE, "Nokia phone"}, {"Xiaomi", UNKNOWN, "Xiaomi device"}, {"Huawei", UNKNOWN, "Huawei device"},
    {"Eero", NETBOX, "Wi-Fi box"}, {"Ubiquiti", NETBOX, "Wi-Fi box"}, {"Netgear", NETBOX, "Wi-Fi box"}, {"Arris", NETBOX, "Modem or TV box"}, {"Technicolor", NETBOX, "Modem or TV box"}, {"Sagemcom", NETBOX, "Wi-Fi or TV box"}, {"Arcadyan", NETBOX, "Wi-Fi box"}, {"AVM Fritz", NETBOX, "Wi-Fi box"}, {"Zyxel", NETBOX, "Wi-Fi box"}, {"D-Link", NETBOX, "Wi-Fi box"}, {"Cisco", NETBOX, "Network box"}, {"Ruckus", NETBOX, "Network box"}, {"Juniper", NETBOX, "Network box"}, {"TP-Link", UNKNOWN, "TP-Link or Kasa"}, {"Askey Computer", NETBOX, "Wi-Fi box"}, {"WNC", NETBOX, "Wi-Fi box"}, {"Actiontec", NETBOX, "Wi-Fi box"},
};

inline char low(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c == '_' || c == ' ' ? '-' : c; }
inline bool letter(char c) { return c >= 'a' && c <= 'z'; }
inline bool fits(const char* name, const char* word) {
  bool inside = *word == '*';
  if (inside) word++;
  size_t n = strlen(word);
  bool more = n && word[n - 1] == '*';
  if (more) n--;
  char before = 0;
  for (const char* p = name; *p; before = low(*p++)) {
    if (!inside && letter(before)) continue;
    size_t i = 0;
    while (i < n && p[i] && low(p[i]) == word[i]) i++;
    if (i == n && (more || !letter(low(p[n])))) return true;
  }
  return false;
}
inline const Rule* byName(const char* name) {
  for (const Rule& r : NAMES) if (fits(name, r.word)) return &r;
  return nullptr;
}
inline const Rule* byMaker(const char* maker) {
  for (const Rule& r : MAKERS) if (!strcmp(maker, r.word)) return &r;
  return nullptr;
}

// ---------------------------------------------------------------- the maker of a Wi-Fi address, from tools/makers.bin
inline bool hidden(const uint8_t* mac) { return mac[0] & 2; }  // made up by the device itself: phones do that
inline const char* makerOf(const uint8_t* t, size_t size, const uint8_t* mac) {
  if (hidden(mac) || size < 4) return "";
  uint32_t n = t[0] | t[1] << 8 | t[2] << 16 | (uint32_t)t[3] << 24, lo = 0, hi = n;
  while (lo < hi) {
    uint32_t mid = (lo + hi) / 2;
    const uint8_t* e = t + 4 + mid * 5;
    int d = memcmp(e, mac, 3);
    if (!d) return (const char*)t + 4 + n * 5 + (e[3] | e[4] << 8);
    if (d < 0) lo = mid + 1; else hi = mid;
  }
  return "";
}

// ---------------------------------------------------------------- names
// "Annas-iPhone.lan" -> "Annas iPhone". Empty when it only repeats the address or says nothing.
inline void friendly(const char* from, char* out, size_t size) {
  char s[80];
  smart::plain(from, strlen(from), s, sizeof s);
  out[0] = 0;
  if (char* dot = strchr(s, '.')) *dot = 0;
  int letters = 0, small = 0;
  for (char* p = s; *p; p++) { if (letter(low(*p))) letters++; if (letter(*p)) small++; }
  if (letters < 2) return;  // 192-168-1-20
  for (const char* no : {"unknown", "localhost", "localdomain", "none", "null", "host", "device", "dhcp", "client", "unnamed", "user-pc"}) if (!strcasecmp(s, no)) return;
  if (!strncasecmp(s, "ip-", 3) || !strncasecmp(s, "dhcp-", 5) || !strncasecmp(s, "host-", 5)) return;
  if (small && strncasecmp(s, "esp", 3)) for (char* p = s; *p; p++) if (*p == '-' || *p == '_') *p = ' ';  // not DESKTOP-4F2A
  smart::plain(s, strlen(s), out, size);
}
inline void backwards(uint32_t ip, char out[32]) {  // the name under which a name server keeps the name of an address. ip in network order
  uint8_t b[4];
  memcpy(b, &ip, 4);
  snprintf(out, 32, "%u.%u.%u.%u.in-addr.arpa", b[3], b[2], b[1], b[0]);
}
constexpr uint8_t PTR = 12, NBSTAT = 33;
inline size_t askName(uint8_t* out, size_t size, uint32_t ip, bool multicast) {  // multicast: the device itself is asked, not the router
  char who[32];
  backwards(ip, who);
  const char* list[] = {who};
  size_t n = smart::dnsQuery(out, size, list, 1, multicast);
  if (!multicast) { out[0] = 0x54; out[1] = 0x4B; out[2] = 1; }  // "please find out"
  return n;
}
// The answer to that, from the router or the device. true = it has a name for ip
inline bool readName(const uint8_t* m, size_t n, uint32_t& ip, char* out, size_t size) {
  if (n < 12 || !(m[2] & 0x80)) return false;
  int questions = m[4] << 8 | m[5], answers = m[6] << 8 | m[7];
  size_t at = 12;
  char name[160], to[160];
  for (int i = 0; i < questions; i++) {
    at = smart::dnsName(m, n, at, name, sizeof name);
    if (!at || (at += 4) > n) return false;
  }
  for (int i = 0; i < answers && i < 20; i++) {
    at = smart::dnsName(m, n, at, name, sizeof name);
    if (!at || at + 10 > n) return false;
    uint16_t type = m[at] << 8 | m[at + 1];
    size_t k = m[at + 8] << 8 | m[at + 9];
    at += 10;
    if (at + k > n) return false;
    const char* end = nullptr;
    uint32_t back;
    if (type == PTR && smart::parseIp(name, back, &end) && !strcasecmp(end, ".in-addr.arpa") && smart::dnsName(m, n, at, to, sizeof to)) {
      uint8_t a[4], b[4];
      memcpy(a, &back, 4);
      for (int j = 0; j < 4; j++) b[j] = a[3 - j];
      memcpy(&ip, b, 4);
      friendly(to, out, size);
      return *out;
    }
    at += k;
  }
  return false;
}
inline size_t askWindows(uint8_t out[50]) {  // "who are you" for Windows and file servers, port 137
  memset(out, 0, 50);
  out[0] = 0x54; out[1] = 0x4B; out[5] = 1; out[12] = 32; out[13] = 'C'; out[14] = 'K';
  memset(out + 15, 'A', 30);
  out[47] = NBSTAT; out[49] = 1;
  return 50;
}
inline bool readWindows(const uint8_t* m, size_t n, char* out, size_t size) {
  char name[80];
  if (n < 12 || !(m[2] & 0x80) || !(m[6] << 8 | m[7])) return false;
  size_t at = smart::dnsName(m, n, 12, name, sizeof name);
  if (!at || at + 11 > n || (m[at] << 8 | m[at + 1]) != NBSTAT) return false;
  int k = m[at + 10];
  at += 11;
  for (int i = 0; i < k && at + 18 <= n; i++, at += 18) {
    if (m[at + 15] || m[at + 16] & 0x80) continue;  // a service, or the name of the whole group
    char s[16];
    memcpy(s, m + at, 15);
    s[15] = 0;
    friendly(s, out, size);
    return *out;
  }
  return false;
}
}  // namespace lan
