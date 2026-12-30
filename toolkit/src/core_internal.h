#pragma once
// Shared between the core files only (core, cmd, net, remote, ui, home, scripts, main). Apps use core.h.
#include "core.h"
extern TFT_eSPI tft;
extern TFT_eSprite canvas;
extern std::vector<App*> apps;  // the built-in ones, in home screen order. Scripts are in scripts::all()
void coreBegin();
bool peekBoot();
void setBacklight(uint8_t level);
Input readInput(bool& backHeld);
void swallowPress();       // a button that is down right now does nothing when it comes up
bool screenDark();         // switched off because nobody touched it for a while. Then a ring that is only decoration stays off too
void closeApps();          // before a restart or sleep: the open app closes, all may save. Only once
bool switchingOff();       // powerOff() is under way: the memory that outlives sleep will not outlive this
void injectInput(const Input& in);
uint32_t idleMs();
uint32_t untouchedMs();    // since a hand was on the knob or the button. idleMs() is also 0 while an app stays awake
void powerPoll();
int chargeLimitMa();
App* findApp(const String& id);  // built in or script, nullptr if there is none
App* currentApp();
float currentFps();
void pushCanvas(bool all = false);  // sends only the parts of the screen that changed

void usbPoll();
namespace cabled {  // cable.cpp: only for the computer on the USB cable
void update(const String& args);   // the command "update": a new version, piece by piece
int updating();                    // percent of it, -1 = none
void poll();                       // gives up when no more pieces come
void restore(const String& names); // "file restore": saved files that come back with the next start
const char* made();                // when this version was built, as the compiler writes it
void takeBack();                   // that next start. Before any app reads a file
bool from64(String b64, uint8_t* to, size_t room, size_t& n);  // base64 to bytes. false = it is damaged
bool isNumber(const String& s);
}  // namespace cabled
namespace net {
void poll();
void setHotspot(bool on, const String& name = "", const String& pass = "");  // for the phone link
void hold(bool on);      // the phone link needs the home network to stay joined
void quick(bool on);     // true: quick answers instead of saving power
void sleepMode();        // call around starting or stopping Bluetooth
void listReply();        // networks from the last scan, as a reply
void loginAs(const String& user);  // the next join() without a user name takes this one
}  // namespace net
namespace bt {
void linkWanted(bool on);  // the phone link wants Bluetooth whenever no app has it
bool forLink();            // true while the link may use it
}  // namespace bt
namespace remote {
void begin();
void poll();
void tryHome(const String& ssid, const String& pass);  // from the phone page: join it, then move the link there
int updating();  // percent of a firmware update over Wi-Fi, -1 = none
void bleStart();
void bleStop();
}  // namespace remote
namespace scripts { void begin(); }
namespace ui { void drawToast(TFT_eSprite& g); }
namespace home {
void enter();
void loop(const Input& in);
void draw(TFT_eSprite& g);
void select(App* a);
}  // namespace home
