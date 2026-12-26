#pragma once
// The device's side of Flyover: listening, flights, the start area, searching and solving. app_flyover.cpp draws what is in here,
// flyover_core.h does the maths. Four parts run side by side while the app is open:
//   main loop   poll(), commands, the start area
//   "flyears"   the microphone: reads all the time, so no sound is lost while the screen draws
//   "flybrain"  low priority: looks for passes, works out the place, plays the demo
//   "flysky"    asks the flight site every few seconds
#include <array>
#include <atomic>
#include "core.h"
#include "flyover_core.h"

namespace flyover {
constexpr int MAP_W = 320, MAP_H = 126, PIC_W = 320, PIC_H = 88, PATH = 24;
constexpr float PIC_S = 60;  // the picture of a pass shows this many seconds on each side

// Where to look for this device: a town and how far around it. The only thing about the owner that is saved or sent.
struct Home {
  bool set = false, automatic = false;
  String name;
  double lat = 0, lon = 0;
  int km = 30;
};

// One pass that is worth showing. Only the brain changes these, under the lock.
struct Keep {
  fly::Pass pass;
  uint8_t* look = nullptr;     // packLook(): the pass and the planes that were around
  size_t lookSize = 0;
  uint8_t* pic = nullptr;      // PIC_W x PIC_H, 0 to 255, top row = highest pitch
  float lo = 50, hi = 200;     // pitch at its bottom and top
  int tone = 1;                // the overtone that is in the middle of it
  bool whole = false;          // the picture has its last second
  // the plane it was, once there is an answer
  float match = 0;             // how sure, 0 to 1. 0 = not known
  char flight[9] = "", type[5] = "";
  float height = 0;            // m above the sea
  int n = 0, at = 0;           // its way over the map in m from the middle, and the point where it was closest
  float x[PATH], y[PATH];
  Keep() {}
  Keep(const Keep&) = delete;
  ~Keep() { free(look); free(pic); }
};

struct Place { double lat = 0, lon = 0; float x = 0, y = 0, weight = 0, r68 = 0, r95 = 0; };  // x, y: m from the middle of the area
struct Answer {
  fly::Solver::State state = fly::Solver::NOTHING;
  int heard = 0, places = 0;   // planes it was made from
  float r68 = -1, r95 = -1, unknown = 1;
  bool outside = false, odd = false;  // it lies past the area's edge; the newest plane does not fit it
  uint32_t set = 0;            // the set of passes it was made from: goes up with each plane that comes or goes
  Place place[3];
};
struct View { float x = 0, y = 0, mpp = 0; uint8_t* heat = nullptr; };  // middle of the picture, metres to a pixel (0 = no such view), MAP_W x MAP_H
struct Dot {  // a plane on the map now
  float x, y, vx, vy, h, age;
  uint32_t hex;
  char flight[9], type[5];
  int n;
  float tx[12], ty[12];  // where it was, newest first
};

// Everything the map and the pass page show. The previews fill in one of their own.
struct Show {
  std::vector<Keep*> kept;     // oldest first
  Answer own, phone;           // worked out here, and by the phone page
  bool phoneOk = false;
  View all, near, phoneNear;
  std::vector<Dot> dots;
  float radius = 30000;
  // The one that knows the newest planes. Both know the same ones: the phone hears finer, unless it found fewer of them
  const Answer& best() const { return phoneOk && (phone.set > own.set || (phone.set == own.set && phone.heard >= own.heard)) ? phone : own; }
  const View& close() const { return &best() == &phone ? phoneNear : near; }
};

enum Mode : uint8_t { OFF, LIVE, DEMO };

struct Hold {  // the lock around Show and the flights. Keep it short
  Hold();
  ~Hold();
};

class Engine {
 public:
  // ---- main loop only
  void open();                 // the app is on the screen: listen
  void close();                // stop, and give all memory back as soon as the tasks have ended
  void poll();                 // every pass, also while closed
  void go(Mode m);             // listen, play the demo, or neither
  void clear();                // "I moved": forget the sound, the passes and the answer
  void setArea(double lat, double lon, int km, const String& name, bool automatic);
  void setRadius(int km);
  bool feet();                 // show feet and miles, else metres
  void setFeet(bool on);
  void areaOff();
  struct Town { String name, where; double lat, lon; };
  std::vector<Town> towns;     // what the last search found
  bool findTown(const String& text, bool takeFirst);  // false = still busy with one, or no Wi-Fi saved
  bool findMe();               // the rough place of this internet address. Only when the owner picked that
  String lookupError;          // said once, then the app clears it
  String lookupFailed;         // the same for the phone: stays until the next try
  bool looking() const { return lookup_ != NONE; }
  const Home& home();
  bool command(const String& verb, const String& args);  // false = not one of these
  void refreshDots();          // about once a second
  String why();                // what is in the way, in one plain sentence. "" = nothing
  double secretLat = 0, secretLon = 0;  // the demo's hidden place, to compare with once there is an answer

  // ---- anyone
  Show show;
  fly::Ear* ear = nullptr;     // null while closed. Reading rows needs no lock
  std::atomic<uint8_t> mode{OFF};
  std::atomic<uint32_t> run{0}, serial{0}, newPass{0}, newAnswer{0};
  std::atomic<float> level{0}, progress{0};
  enum Busy : uint8_t { REST, SEARCHING, SOLVING };
  std::atomic<uint8_t> busy{REST};
  std::atomic<int> planes{0};          // in the flights of now
  std::atomic<bool> online{false}, micBad{false}, demoOver{false};
  bool open_() const { return want_; }
  bool ready() const { return tasks_ && ear; }
  float demoAt() const { return demoS_; }  // seconds of the demo that were played
  double now() const;                  // the clock of the sound and the flights
  bool clockSet() const;

  static int event(void* e);   // a piece of a web answer came in

 private:
  enum Lookup : uint8_t { NONE, TOWN, ME };
  enum Owner : uint8_t { NOBODY, EARS, BRAIN };

  bool want_ = false, tasks_ = false, noMemory_ = false, loaded_ = false, usedNet_ = false, feet_ = true;
  std::atomic<bool> quit_{false}, wipe_{false};
  std::atomic<int> alive_{0};
  std::atomic<uint32_t> visit_{1}, areaNo_{1}, stirred_{0};
  std::atomic<uint8_t> owner_{NOBODY};  // who fills the ear now
  Home home_;
  std::atomic<Lookup> lookup_{NONE};
  std::atomic<bool> lineOpen_{false};  // the flight task holds a secure connection. There is memory for one: a lookup waits for it
  bool asked_ = false, takeFirst_ = false;
  String town_;
  uint32_t lookupAt_ = 0, toldSerial_ = 0, toldPass_ = 0, toldAnswer_ = 0, startAt_ = 0;
  String toldState_;
  double clockGap_ = 0;

  // flights
  fly::Tracks *sky_ = nullptr, *demoSky_ = nullptr;
  std::atomic<double> skyAt_{0};
  std::atomic<int> skyFails_{0};
  std::atomic<bool> tight_{false};  // too little memory to ask the flight site
  float land_[100][3];         // latitude and longitude from the middle, height
  int lands_ = 0;
  float tempC_ = 15, ground_ = 0;
  char* body_ = nullptr;
  size_t bodyN_ = 0, bodyCap_ = 0;

  // brain
  fly::Finder* finder_ = nullptr;
  fly::Solver *solver_ = nullptr, *told_ = nullptr, *toldPhone_ = nullptr;  // told_: the last answer, for the phone's JSON. And the phone's own, to say it back
  fly::Demo* demo_ = nullptr;
  std::vector<Keep*> aside_;   // the real passes wait here while the demo plays
  bool demoHere_ = false, solveSoon_ = false;
  double demoStart_ = 0, demoSky5_ = 0;
  volatile float demoS_ = 0;
  uint32_t demoMs_ = 0;
  uint32_t clipNo_ = 1, clipsFrom_ = 1;  // clips given out before this one are about another place
  std::atomic<uint32_t> set_{1};         // see Answer::set
  uint32_t solveSet_ = 0, solveArea_ = 0, clipSet_[8] = {};  // what the running solve and the last clips were made from

  static void ears(void* p);
  static void brain(void* p);
  static void air(void* p);
  void hear();
  void think();
  void watch();
  bool start();
  void cleanUp();
  bool mic(bool on);
  void visitChanged();
  void forgetAnswer();
  void feedDemo();
  void takePasses();
  bool beginSolve();
  void finishSolve();
  void nameThem();
  void paint(Keep& k);
  void pictures();
  void dropKept(std::vector<Keep*>& v);
  bool where(fly::Area& a);
  fly::Tracks* tracks() { return mode == DEMO ? demoSky_ : sky_; }
  int get(void* client, const char* url);
  bool askLand(double lat, double lon, int km);
  void pollLookup();
  void gotTowns(int status, const String& body);
  void lookupEnds(const char* error);
  void load();
  void save();
  void changedArea();
  bool status();
  void columns(const String& args);
  void sendSky(int seconds);
  void clip();
  bool result(const String& json);
  friend struct Hold;
};
Engine& engine();
View around(const Answer& a, float radius);  // a view that shows its places large enough
}  // namespace flyover
