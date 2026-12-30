#pragma once
// Everything an app needs: input, drawing, LEDs, sound, storage, settings, Wi-Fi, Bluetooth, commands.
#include <Arduino.h>
#include <FS.h>
#include <ArduinoJson.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <Wire.h>
#include <functional>
#include <vector>
#include "board.h"
using fs::File;  // TFT_eSPI hides the global one

#define FW_NAME "T-Kit"
#define FW_VERSION "2.5.1"

// ---------------------------------------------------------------- input
struct Input {
  int turn = 0;        // knob steps since the last loop, + is clockwise
  bool click = false;  // knob pressed and released
  bool hold = false;   // knob held for 600 ms (no click follows)
  bool back = false;   // side button pressed and released
  bool any() const { return turn || click || hold || back; }
};

// ---------------------------------------------------------------- colours (RGB565)
constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}
namespace col {
constexpr uint16_t bg = rgb(10, 12, 18);
constexpr uint16_t panel = rgb(24, 28, 40);
constexpr uint16_t panel2 = rgb(40, 46, 64);
constexpr uint16_t line = rgb(56, 64, 86);
constexpr uint16_t text = rgb(238, 242, 250);
constexpr uint16_t dim = rgb(150, 160, 182);
constexpr uint16_t good = rgb(74, 222, 128);
constexpr uint16_t warn = rgb(251, 191, 36);
constexpr uint16_t bad = rgb(248, 90, 90);
}  // namespace col

// ---------------------------------------------------------------- apps
enum class Icon : uint8_t { Radio, Nfc, Ir, Wifi, Ble, Knob, Sound, Light, Clock, Battery, Game, Gear, Phone, Spark, Code, Plus, Home, Music, Sensor, Key, Star, Heart, Dice, Chart, Chat, Tv, Flame, Headphones, Mouse, Keyboard, Watch, Tag, Laptop, Car, Speaker, Door, Friends, Pencil, Mask, Rope, Bolt, Question, Crown, Globe, Ways, COUNT };
Icon iconNamed(const String& name);  // "radio", "star" ... for scripts. Star if unknown
enum Shelf : uint8_t { SIGNALS, CONNECT, TOOLS, PLAY, MINE, SHELVES };  // pages of the home screen

class App {
 public:
  App(const char* id, const char* title, const char* blurb, Icon icon, uint16_t color)
      : id(id), title(title), blurb(blurb), icon(icon), color(color) {}
  virtual ~App() {}
  const char* id;     // short name used by the USB commands, e.g. "radio"
  const char* title;  // shown in the menu and the header
  const char* blurb;  // one short line under the title in the menu
  Icon icon;
  uint16_t color;     // accent colour
  Shelf shelf = TOOLS;  // set where the app list is made, in main.cpp

  virtual void enter() {}                 // start hardware here
  virtual void exit() {}                  // and stop it here, always
  virtual void startAt(const char* page) {}  // call it before openApp(): the next enter() begins with this page. For Today, today_core.h has the names
  virtual void loop(const Input& in) = 0; // every pass, keep it under ~20 ms
  virtual void draw(TFT_eSprite& g) = 0;  // full repaint; the canvas is already cleared to col::bg
  virtual int fps() { return 30; }
  virtual bool keepAwake() { return false; }  // true stops the auto sleep
  virtual void background() {}                // every pass even while closed: timers only, no drawing
  virtual bool busy() { return false; }       // true blocks deep sleep even while closed (a running timer)
  virtual void sleeping() {}                  // the device is about to sleep or switch off: save now what only is in memory. Also called while closed
  // Command "<id> <verb> <args>" from the PC, the phone page or a script. Return true if handled. Can be called while the app is closed.
  virtual bool command(const String& verb, const String& args) { return false; }
  virtual const char* help() { return ""; }   // its commands in one line, e.g. "list | send <n>". Claude reads this
};

void goHome();                 // leave the current app after this loop
void openApp(const char* id);  // switch app after this loop
bool isOpen(const App* app);
void noteActivity();           // reset the sleep timer

// ---------------------------------------------------------------- shared buses
namespace bus {
SPIClass& spi();   // the shared SPI bus (screen, CC1101, SD). Main loop only, never from another task.
void deselect();   // all chip selects high. Call before and after using the CC1101 or SD.
}  // namespace bus

// ---------------------------------------------------------------- drawing helpers
// Layout: header 0..23, content 24..151, footer 152..169. 320 x 170.
namespace ui {
constexpr int HEAD = 24, FOOT = 18, TOP = 26, BOTTOM = 150;
enum Align : uint8_t { L = 0, C = 1, R = 2 };
// size: 0 = 8 px tiny, 1 = 16 px body, 2 = bold 9pt title, 3 = 26 px large, 4 = 48 px digits (0-9 : . - only)
// y is always the TOP of the text.
int text(TFT_eSprite& g, const String& s, int x, int y, uint16_t color = col::text, int size = 1, Align a = L);
int textW(TFT_eSprite& g, const String& s, int size = 1);
String fit(TFT_eSprite& g, const String& s, int maxW, int size = 1);  // cut with ".." to fit
String ascii(const String& s, bool lines = false);  // what the fonts can draw: letters without their dots, '?' for the rest. lines: keep \n
void header(TFT_eSprite& g, const String& title, uint16_t accent);    // title, clock, battery
extern bool hours24;  // as chosen in the Clock app
String clockText(int h, int m, bool half = true);  // 7:05 PM or 19:05. half: with AM or PM
void footer(TFT_eSprite& g, const String& turn, const String& click, const String& back = "Back", const String& hold = "");  // "" hides one
void bar(TFT_eSprite& g, int x, int y, int w, int h, float v01, uint16_t color);
void card(TFT_eSprite& g, int x, int y, int w, int h, const String& label, const String& value, uint16_t color = col::text);
void message(TFT_eSprite& g, const String& title, const String& body, uint16_t accent);  // centred, \n splits lines
int paragraph(TFT_eSprite& g, const String& s, int x, int y, int w, int maxLines, uint16_t color = col::text, int skip = 0);  // 16 px text wrapped at words. Returns how many lines it has in all
void icon(TFT_eSprite& g, Icon i, int cx, int cy, int size, uint16_t color, uint16_t bg = col::panel);  // bg = what is behind it
void toast(const String& s, uint16_t color = col::good, uint32_t ms = 1600);  // floats over any screen
uint16_t blend(uint16_t a, uint16_t b, uint8_t t);  // t = 0 gives a, 255 gives b
uint16_t heat(float v01);                           // dark blue, cyan, yellow, red: for waterfalls
bool ease(float& v, float target, float tauMs = 80);  // call once per frame for smooth motion. false = arrived
void spinner(TFT_eSprite& g, int cx, int cy, int r, uint16_t color);  // "working on it"
// A whole page that says what is being waited for. part: 0..1 draws how far it is, NAN a spinner because nobody knows.
void loading(TFT_eSprite& g, const String& title, const String& sub, uint16_t color, float part = NAN);
void splash(TFT_eSprite& g, float part);  // the start-up picture
// A graph with a scale. at(i): value i of n, oldest first, NAN = not known, drawn as a dotted gap. The newest is now, minutes is the whole width.
// lo and hi follow the values, but never show less than minSpan. digits: after the point, on the scale.
void chart(TFT_eSprite& g, int x, int y, int w, int h, int n, const std::function<float(int)>& at, uint16_t color, int minutes, float minSpan, int digits);
void timeAxis(TFT_eSprite& g, int x, int y, int w, int minutes);  // the times under a graph that ends now: 10:30, or -2 h while the clock is not set
void bars(TFT_eSprite& g, int x, int y, float dbm, uint16_t color);   // five signal bars, 28 x 16
void lock(TFT_eSprite& g, int x, int y, uint16_t color);              // padlock, 8 x 11
// Round gauge open at the bottom. big: text in the middle (digits only if r > 45), unit under it.
void gauge(TFT_eSprite& g, int cx, int cy, int r, int th, float v01, uint16_t color, const String& big, const String& unit, float peak01 = NAN);
struct Blip { uint32_t key; float near01; uint16_t color; bool sel; float fresh01; };  // key keeps its angle steady
void radar(TFT_eSprite& g, int cx, int cy, int r, const std::vector<Blip>& blips, uint16_t accent);
struct Slice { String label; float value; uint16_t color; };
void donut(TFT_eSprite& g, int cx, int cy, int r, int th, const std::vector<Slice>& s, int sel = -1);  // ring only, no legend
// Square code for a phone camera, on a white card of size x size. The last text is cached. false = too long.
bool qr(TFT_eSprite& g, const String& text, int x, int y, int size);
// Pulse train: us[] holds mark, space, mark ... lengths. from = first microsecond shown.
void pulses(TFT_eSprite& g, int x, int y, int w, int h, const uint16_t* us, int n, uint32_t from, float usPerPx, uint16_t color);

// Scrolling list used by every sub menu.
class List {
 public:
  struct Item { String label; String value; uint16_t color = col::text; int8_t dbm = 0; bool locked = false; Icon icon = Icon::COUNT; };
  std::vector<Item> items;
  int sel = 0;
  void clear() { items.clear(); sel = 0; }
  void add(const String& label, const String& value = "", uint16_t color = col::text) { items.push_back({label, value, color}); }
  void addSignal(const String& label, const String& value, int dbm, bool locked = false, uint16_t color = col::text) { items.push_back({label, value, color, (int8_t)dbm, locked}); }  // with signal bars
  void setIcon(Icon i) { if (!items.empty()) items.back().icon = i; }  // on the row added last
  void setValue(int i, const String& v) { if (i >= 0 && i < (int)items.size()) items[i].value = v; }
  // Moves with the knob (plays the tick). Returns the clicked index or -1.
  int handle(const Input& in);
  void draw(TFT_eSprite& g, uint16_t accent, int y = TOP, int h = BOTTOM - TOP);
 private:
  int top_ = 0, run_ = 0;                // run_: clicks in one go, + is down
  uint32_t turnAt_ = 0, quickAt_ = 0;
};

// Type text with the knob. Call handle() first in loop() and draw() last while active().
class TextEntry {
 public:
  void open(const String& title, const String& start, size_t maxLen, std::function<void(const String&)> done);
  bool active() const { return on_; }
  bool handle(const Input& in);  // true = the input was used here
  void draw(TFT_eSprite& g, uint16_t accent);
  static bool type(const String& s);  // text sent by the PC: fills it in and finishes
 private:
  bool on_ = false;
  String title_, text_;
  size_t max_ = 64;
  int pick_ = 0;
  uint32_t lastTurn_ = 0;
  std::function<void(const String&)> done_;
  static TextEntry* live_;
  void finish();
};

// A scrolling line graph. NAN leaves a gap.
struct Trace {
  static constexpr int N = 150;
  float v[N];
  int n = 0, head = 0;
  void clear() { n = head = 0; }
  void push(float x) { v[head] = x; head = (head + 1) % N; if (n < N) n++; }
  float at(int i) const { return v[(head - n + i + 2 * N) % N]; }  // 0 = oldest
  void draw(TFT_eSprite& g, int x, int y, int w, int h, float lo, float hi, uint16_t color) const;
};

// A number with a label and its history, for tiles. trace may be null.
void stat(TFT_eSprite& g, int x, int y, int w, int h, const String& label, const String& value, const String& unit, uint16_t color, const Trace* trace = nullptr, float lo = 0, float hi = 1);

// Scrolling heat map. Make it in enter(), free it in exit().
class Waterfall {
 public:
  bool begin(int w, int h);
  void end();
  void push(const float* v01, int bins);  // one new row at the top, 2 px high
  void draw(TFT_eSprite& g, int x, int y);
 private:
  TFT_eSprite* s_ = nullptr;
  int w_ = 0, h_ = 0;
};

// Signal finder screen shared by Radio, Wi-Fi and Bluetooth.
void signal(TFT_eSprite& g, const String& name, const String& sub, float dbm, const Trace& t, uint16_t accent);
}  // namespace ui

// ---------------------------------------------------------------- LED ring (8 pixels)
namespace leds {
void set(int i, uint8_t r, uint8_t g, uint8_t b);  // global brightness is applied for you
void fill(uint8_t r, uint8_t g, uint8_t b);
void fill565(uint16_t c, uint8_t scale = 255);
void hsv(int i, uint16_t hue360, uint8_t sat, uint8_t val);
void show();
void off();        // clear and show
void setLevel(uint8_t level);  // 0..255, from settings
}  // namespace leds

// ---------------------------------------------------------------- speaker
namespace sfx {
constexpr int RATE = 16000;  // I2S_NUM_1, mono, 16 bit
void tone(float hz, int ms, float vol = 1.0f);  // queued, returns at once. hz = 0 is a rest.
void tick();
void ok();
void err();
void stop();               // drop everything queued
bool busy();
void takeover(bool on);    // true: the sound task stays quiet and you may i2s_write(I2S_NUM_1) yourself
bool taken();              // somebody does that right now: the radio, a recording ...
float gain();              // 0..1 from the volume setting, use it to scale your own samples
}  // namespace sfx

// ---------------------------------------------------------------- microphone
// There is one: 16 kHz, 16 bit, mono. Read it with i2s_read(I2S_NUM_0, ...).
namespace mic {
bool start(int buffers, int samples);  // false = it does not start
void stop();
bool taken();    // an app has it
// For somebody who only wants to hear something while no app does. start() takes it away again at once, so ask borrowed() before each read
bool borrow(int buffers, int samples);
bool borrowed();
void giveBack();
// Samples to a level, the same for all who show one. It is rough, as this microphone was never compared with a real meter: near dB SPL.
constexpr float GAIN = 4;  // the mic is quiet
inline float db(float rms) { return 20 * log10f(rms > 1 ? rms : 1) + 10; }  // rms: after GAIN
}  // namespace mic

// ---------------------------------------------------------------- saved data (LittleFS)
namespace store {
bool load(const char* path, JsonDocument& doc);       // false if missing or broken
bool save(const char* path, const JsonDocument& doc); // written to a temp file first, then renamed
bool swap(const char* tmp, const char* path, size_t size);  // the last step for files written by hand: takes tmp only if it really has this size, else the old one stays
}  // namespace store

// ---------------------------------------------------------------- settings (NVS)
struct Settings {
  uint8_t brightness = 12;  // 1..16
  uint8_t ledLevel = 60;    // 0..255
  uint8_t volume = 4;       // 0..10
  uint8_t sleepMin = 5;     // 0 = never
  bool flip = false;        // rotate the screen 180 degrees
  bool clicks = true;       // knob tick sound
  bool dim = false;         // a darker screen when it is dark: by a light sensor, or else from 10 PM to 7 AM
  String ssid, pass, user;  // home Wi-Fi. user: only for one that asks for a user name too (WPA2 enterprise)
  String tz = "MST7MDT,M3.2.0,M11.1.0";  // POSIX time zone
};
extern Settings settings;
void saveSettings();   // store and apply (brightness, LEDs, rotation, time zone)

// ---------------------------------------------------------------- Wi-Fi
// The phone link may be using Wi-Fi too, so apps never call WiFi.mode() or WiFi.disconnect(true) themselves.
namespace net {
void on();             // Wi-Fi awake but not joining anything (for scanning)
bool connect();        // starts joining the saved network and returns at once. false if none is saved
// Save this network. It is joined now or when next needed. user: for one that wants a user name and a password.
void join(const String& ssid, const String& pass, const String& user = "");
void forget();         // the saved one
// The last eight that worked. Going back to one of them needs no password: join fills in an empty one.
std::vector<String> known();
String passOf(const String& ssid);  // "" = not one of them, or an open one
String userOf(const String& ssid);
void forgetAll();
bool connected();
bool failing();        // it tried more than twice and could not join
bool refused();        // it did not take the user name and password. The next try is ten minutes later: many places lock an account after a few wrong ones
// What is behind the joined Wi-Fi. LOGIN: a web page has to be filled in first, like in a hotel. It asks again when the last answer
// is older than this, so call it as long as somebody wants to know.
enum Outside : uint8_t { UNKNOWN, OPEN, LOGIN, NOTHING };
Outside outside(uint32_t every = 30000);
void off();            // done with Wi-Fi: call it in exit() if you used it. The phone link stays up
bool scan(uint8_t channel = 0, uint16_t ms = 0);  // look for networks, 0 = all channels. ms = how long on each, 0 = as usual. false = busy
bool scanning();
struct Network { String ssid; int rssi; uint8_t ch; bool open; uint8_t auth; uint8_t mac[6]; };  // auth is a wifi_auth_mode_t
const std::vector<Network>& found();  // from the last scan, strongest first
uint32_t foundAt();    // millis() when it finished, 0 = never
uint8_t foundOn();     // the channel it looked at, 0 = all
// Where this device is on Wi-Fi of its own. Not the usual 192.168.4.1: some home routers (eero) are on that one, and then the
// home network and its own can't be on together. The pages in web/ and guest.h have this address too. The extender moves to
// another one when the Wi-Fi behind it is on this one (nat_core.h has the list).
extern char HOTSPOT_IP[16];
// The guest network, at HOTSPOT_IP, for up to 8 phones. pass "" = open, else 8 to 63 characters. It stays up whatever apps do with
// the rest here, next to the phone link (only its hotspot has to wait). Every name asked for leads to it, except for
// guests who get the internet (nat.h). While nat::want is on, the home Wi-Fi stays joined too. Call it again to change it.
bool guests(const String& name, const String& pass);
void guestsOff();
bool guestsOn();
struct Station { uint8_t mac[6]; uint32_t ip; int rssi; };
std::vector<Station> stations();  // who is on this device's own Wi-Fi. ip in network order, 0 = none yet
String newPassword();             // for such a Wi-Fi, easy to read out
String joinCode(const String& ssid, const String& pass);  // the text of the QR code with which a phone joins that Wi-Fi
bool timeValid();      // the clock was set by the internet or the PC
void syncTime();       // start NTP, needs connected()
// Fetches in a background task, then calls done in the main loop. status 0 = no answer. body is cut at maxBytes.
// headers: "Name: value" lines. https is checked against the usual certificate authorities. follow = false: a redirect is the answer.
struct Request { String url, method = "GET", body, type, headers; size_t maxBytes = 64 * 1024; uint16_t timeoutMs = 8000; bool follow = true; };
using Answer = std::function<void(int status, const String& body)>;
bool fetch(const Request& r, Answer done, const void* owner);  // false = already 3 running or waiting
void cancel(const void* owner);                                // call in exit(): its answers are dropped
// A secure connection takes 40 to 50 KB of the inner memory, so there is only one at a time: https fetches come one after the other.
}  // namespace net

// ---------------------------------------------------------------- Bluetooth
// One app at a time may advertise as a device. Scanning can share the radio with the phone link.
namespace bt {
void begin(const char* name);  // take Bluetooth for yourself under this name (the phone link pauses)
void share();                  // only scan or connect outwards; the phone link stays up
void end();                    // give it back. Call it in exit()
bool on();
}  // namespace bt

// ---------------------------------------------------------------- phone link (Wi-Fi page and Bluetooth)
namespace remote {
enum Mode : uint8_t { OFF, HOME, HOTSPOT, BLUETOOTH };
Mode mode();
bool setMode(Mode m);  // false = the hotspot can't run next to the guest network. That is said on the screen too
constexpr const char* NO_HOTSPOT = "Turn Guest Wi-Fi or Extender off first";
String url();       // what the phone opens, with the access code in it. "" until it is ready
String host();      // the same without the code, short enough to read out
String code();      // six digits
void pause(bool on);  // an app needs port 80 or all of Bluetooth or Wi-Fi: the link stops, and comes back with false
void newCode();     // also drops everyone who is connected
String hotName();
String hotPass();
int guests();       // phones on the hotspot
int clients();      // pages connected and past the code
bool active();      // one of them spoke in the last 15 s
}  // namespace remote

// ---------------------------------------------------------------- battery
struct Power {
  bool ok = false;        // gauge answered
  int percent = 0;
  int mv = 0;
  int ma = 0;             // + charging, - draining
  float tempC = 0;
  int fullMah = 0, leftMah = 0, designMah = 0;
  int cycles = -1;        // how often it was filled, as the chip counts it. -1 = not known
  bool usb = false;
  bool charging = false;
  bool full = false;
  int vbusMv = 0, vsysMv = 0;
};
extern Power power;    // refreshed every 2 s by the core
void sleepNow(uint32_t wakeAfterS = 0);  // deep sleep, side button wakes it (or the timer, if given)
void wakeWithin(uint32_t s);             // whenever it goes to sleep, wake after this many seconds at the latest. 0 = no longer
void powerOff();       // battery fully off (ship mode). Plug USB in to start again

// ---------------------------------------------------------------- commands
// A command is one line of text. The answer goes back to whoever asked: USB, the phone page, Bluetooth or a script.
// Replies are '>' + JSON, events '!' + JSON, and pictures or sound '#' + a short header + the bytes.
namespace cmd {
struct Client {
  virtual ~Client() { free(seen); }
  virtual void line(const String& s) = 0;                                  // no newline at the end
  virtual void data(const String& head, const uint8_t* p, size_t n) = 0;   // head without the '#'
  uint32_t heardAt = 0;
  bool heard = false;
  bool script = false;       // a Lua app: some things are for the owner to decide
  uint16_t* seen = nullptr;  // the last picture it was sent
  bool here() const { return heard && millis() - heardAt < 15000; }
};
void add(Client* c);        // from now on it gets events
void remove(Client* c);
void run(Client& from, const String& line);  // main loop only
bool byScript();            // the command that runs right now came from a Lua app
void reply(const JsonDocument& doc);
void ok();
void error(const String& why);
void data(const String& head, const uint8_t* p, size_t n);
void event(const JsonDocument& doc);         // to every client that is listening. Main loop only
bool listening();
}  // namespace cmd

// ---------------------------------------------------------------- scripts (Lua apps in /apps)
namespace scripts {
void refresh();                       // read the folder again
const std::vector<App*>& all();
bool save(const String& id, const String& source, String& error);  // checks that it compiles first
bool remove(const String& id);
}  // namespace scripts
