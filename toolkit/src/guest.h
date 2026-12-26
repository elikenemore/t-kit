#pragma once
// The guest network on the device: a second Wi-Fi of your own, with a page of games for whoever joins, and the internet if you
// share it. It keeps running in the background of every app until it is turned off. The page runs in the web server's own task,
// so State is only touched while holding a Lock.
#include <vector>
#include "core.h"
#include "guest_engine.h"

namespace guest {
struct Setup { String name, pass; bool share, lead; };  // share: guests get the internet of the home Wi-Fi. pass "" = open
struct Lock { Lock(); ~Lock(); };

State* st();                     // makes it, with what was saved, on the first call
Setup setup();
void setSetup(const Setup& s);   // saved. Works at once when the network is on (a new name or password drops everyone)
bool open(String* why = nullptr);
void close();
bool on();
int phones();                    // on the network now, cheap enough for every frame
using Phone = net::Station;
std::vector<Phone> list();
bool internet();                 // shared and working right now
void poll();                     // from net's side of the main loop, always
bool next(Event& e);             // for the app that is open. Events also go out as commands events by themselves
void touched(bool keep = true);  // Lock held: State was changed. keep: worth saving
void pretend(bool on);           // demo: a made-up State, nothing is saved
bool saveQuiz(const String& json, String& why);  // own questions: [{"q":"","a":["right","wrong","wrong","wrong"]}]
void readQuiz();                 // /quiz.json again. The questions stay as they were when something is wrong with it
const String& quizProblem();     // what is wrong with it, "" = nothing
String joinCode();               // the text of the QR code that joins this Wi-Fi
constexpr const char* URL = "http://192.168.44.1";  // net::HOTSPOT_IP
}  // namespace guest
