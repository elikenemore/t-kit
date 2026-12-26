#pragma once
// Names for the joke device of Pranks. Up to 18 letters fit into what every phone reads first.
#include <Arduino.h>

namespace joke {
struct Name { const char* theme; const char* name; };
const Name NAMES[] = {
    {"Kitchen", "Haunted Toaster"}, {"Kitchen", "Judgmental Fridge"}, {"Kitchen", "Smart Potato"}, {"Kitchen", "Nervous Kettle"}, {"Kitchen", "Sad Sandwich"}, {"Kitchen", "Gossiping Oven"},
    {"Bathroom", "Singing Toilet"}, {"Bathroom", "Smart Toilet Roll"}, {"Bathroom", "Angry Rubber Duck"}, {"Bathroom", "Shower Thoughts"},
    {"Animals", "Invisible Dog"}, {"Animals", "Bluetooth Pigeon"}, {"Animals", "Goldfish Radio"}, {"Animals", "Dust Bunny 3000"}, {"Animals", "Cat on Batteries"},
    {"Around the house", "Lost Left Sock"}, {"Around the house", "Couch Monster"}, {"Around the house", "Ghost in the Sofa"}, {"Around the house", "Dramatic Curtains"}, {"Around the house", "Grumpy Lamp"},
    {"Science", "Pocket Black Hole"}, {"Science", "Time Machine Beta"}, {"Science", "Banana Phone"}, {"Science", "Not a Robot"}, {"Science", "Cloud in a Jar"}};
constexpr int COUNT = sizeof NAMES / sizeof *NAMES;
const char* const BACK[] = {"Nice try", "Stop poking me", "That tickles", "Do I know you?", "Ask nicely", "Too slow", "Not today", "I saw that"};
constexpr int BACKS = sizeof BACK / sizeof *BACK;

// Why a name of your own may not be used, "" = fine. It must stay an obvious joke: nothing that can pass for a real thing.
inline String refuse(const String& name) {
  static const char* const BRANDS[] = {"iphone", "ipad", "ipod", "imac", "macbook", "airpod", "airtag", "homepod", "carplay", "samsung", "galaxy", "google", "android", "pixel", "chromecast", "amazon", "alexa", "kindle", "fitbit", "garmin",
      "sony", "playstation", "xbox", "nintendo", "steam deck", "jbl", "sennheiser", "jabra", "logitech", "microsoft", "windows", "thinkpad", "lenovo", "huawei", "xiaomi", "redmi", "oneplus", "motorola", "nokia", "vizio", "roku",
      "hisense", "panasonic", "toshiba", "philips", "sonos", "tesla", "toyota", "honda", "mercedes", "volkswagen", "hyundai", "nissan", "chevrolet", "subaru", "mazda", "volvo", "gopro", "dyson", "ikea", "starlink", "verizon", "netflix", "spotify", "disney", "t-embed"};
  static const char* const SHORT[] = {"apple", "bose", "beats", "asus", "mac", "hp", "lg", "tcl", "acer", "dell", "echo", "nest", "ring", "siri", "wyze", "arlo", "eufy", "tile", "dji", "bmw", "audi", "ford", "jeep", "kia", "surface"};  // only as whole words
  static const char* const SERIOUS[] = {"police", "sheriff", "swat", "emergency", "ambulance", "paramedic", "firefighter", "alarm", "siren", "smoke", "detector", "security", "surveillance", "camera", "bomb", "weapon", "explosi", "pacemaker", "insulin", "glucose",
      "defibrillator", "hospital", "medical", "oxygen", "hearing aid", "carbon monoxide"};
  static const char* const SERIOUS_SHORT[] = {"cop", "cops", "fbi", "cia", "911", "112", "999", "sos", "fire", "gun", "aed", "cctv"};
  static const char* const THINGS[] = {"phone", "laptop", "watch", "tablet", "buds", "earbuds", "headphones", "headset", "computer", "pc", "car", "tv", "speaker", "keyboard", "mouse"};
  String s = name;
  s.toLowerCase();
  s.trim();
  if (s.length() < 3) return "Use at least 3 letters";
  String words = " ", tight;  // the words with single spaces around them, and all letters without anything between
  for (size_t i = 0; i < s.length(); i++) {
    const char c = s[i];
    if (isalnum((unsigned char)c)) { words += c; tight += c; }
    else if (!words.endsWith(" ")) words += ' ';
  }
  if (!words.endsWith(" ")) words += ' ';
  auto whole = [&](const char* w) { return words.indexOf(String(" ") + w + " ") >= 0; };
  auto part = [&](const char* w) { String t = w; t.replace(" ", ""); t.replace("-", ""); return tight.indexOf(t) >= 0; };
  for (auto w : SERIOUS) if (part(w)) return "Nothing that sounds like police, rescue or safety";
  for (auto w : SERIOUS_SHORT) if (whole(w)) return "Nothing that sounds like police, rescue or safety";
  for (auto w : BRANDS) if (part(w)) return "No names of real brands, please";
  for (auto w : SHORT) if (whole(w)) return "No names of real brands, please";
  if (s.indexOf("'s ") >= 0) return "That could be somebody's real device";
  for (auto w : THINGS) if (words.indexOf(String("s ") + w + " ") > 0) return "That could be somebody's real device";
  return "";
}
}  // namespace joke
