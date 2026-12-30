// What only the computer on the USB cable can do: install a new version, and bring saved files back. cmd.cpp lets nobody else in here.
#include <LittleFS.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <mbedtls/base64.h>
#include <algorithm>
#include "apps.h"
#include "core_internal.h"

namespace cabled {
bool isNumber(const String& s) {
  for (char c : s) if (!isdigit((uint8_t)c)) return false;
  return s.length();
}
bool from64(String b64, uint8_t* to, size_t room, size_t& n) {
  n = 0;
  b64.trim();
  // the decoder says nothing when the last group of four is not complete, and leaves it out
  return b64.length() % 4 == 0 && mbedtls_base64_decode(to, room, &n, (const uint8_t*)b64.c_str(), b64.length()) == 0;
}

// ---------------------------------------------------------------- a new version
// It goes into the other half of the flash, and only when all of it is there and right does the next start take it. main.cpp has it
// prove itself then, as one that came from the phone.
constexpr uint32_t PATIENCE = 30000;  // so long without a piece: the cable is out, or the page is closed
constexpr size_t LEAST = 200000;
#define MADE __DATE__ " " __TIME__
static const char RUNS[] = FW_NAME " " FW_VERSION " for the T-Embed CC1101, made " MADE;  // pc/room.html looks for these words in a file, to know what it is
const char* made() { return MADE; }
static size_t total = 0, done = 0, lastAt = 0;  // total: 0 = none is coming. lastAt: where the last piece began
static uint32_t heardAt = 0;

int updating() { return total ? (int)(done * 100ULL / total) : -1; }
static void drop() {
  if (total) Update.abort();  // only its own, never one that comes from the phone
  total = done = lastAt = 0;
}
void poll() {
  if (!total || millis() - heardAt <= PATIENCE) return;
  drop();
  ui::toast("The update stopped. The old version stays", col::warn, 6000);
}
static void sizeReply() {
  JsonDocument d;
  d["size"] = done;
  if (!done) d["runs"] = RUNS;
  cmd::reply(d);
}
static bool isMd5(const String& s) {
  for (char c : s) if (!isxdigit((uint8_t)c)) return false;
  return s.length() == 32;
}
// The version that runs came a moment ago and may still go back by itself: a restart now would bring the old one, and it is all there is to go back to
static bool onTrial() {
  esp_ota_img_states_t state;
  return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
}
static const char* const TRIAL = "it started a moment ago and still tries out the version it has. Wait 20 seconds";
static void begin(const String& args) {
  const int sp = args.indexOf(' ');
  const String size = sp < 0 ? args : args.substring(0, sp);
  String md5 = sp < 0 ? String() : args.substring(sp + 1);
  md5.toLowerCase();
  if (!isNumber(size) || size.length() > 8 || !isMd5(md5)) return cmd::error("update begin <size> <md5>");
  drop();  // it begins again: the page was opened anew, or the answer got lost
  if (remote::updating() >= 0 || Update.isRunning()) return cmd::error("another update is running already");
  if (power.ok && !power.usb && power.percent < 20) return cmd::error("the battery is too low, charge it to 20% first");
  if (onTrial()) return cmd::error(TRIAL);
  const size_t n = size.toInt();
  const esp_partition_t* to = esp_ota_get_next_update_partition(nullptr);
  if (n < LEAST) return cmd::error("that is not a firmware file for this device");
  if (!to || n > to->size) return cmd::error("that file is too big");
  if (!Update.begin(n)) return cmd::error(String("it cannot begin: ") + Update.errorString());
  Update.setMD5(md5.c_str());
  total = n;
  heardAt = millis();
  sfx::stop();
  mic::giveBack();  // the apps stand still until it is done, so nobody would switch it off
  sizeReply();
}
// The first bytes: a program for the ESP32-S3, with the description that only an app has. A file for a new device (tkit-full.bin) begins
// with the starter instead, which would never run from here
static bool isApp(const uint8_t* b, size_t n) {
  static const uint8_t APP[] = {0x32, 0x54, 0xCD, 0xAB};
  return n >= 64 && b[0] == 0xE9 && b[12] == 9 && b[13] == 0 && memcmp(b + 32, APP, sizeof APP) == 0;
}
static void piece(const String& offset, const String& b64) {
  static uint8_t buf[3072];
  size_t n = 0;
  if (!total) return cmd::error("no update is running");
  if (offset.length() > 8 || !from64(b64, buf, sizeof buf, n) || !n) return cmd::error("that is not base64");
  const size_t at = offset.toInt();
  if (at == lastAt && at + n == done) { heardAt = millis(); return sizeReply(); }  // once more, as only the answer got lost
  if (at != done) return cmd::error("next piece starts at " + String((unsigned)done));
  if (at + n > total) return cmd::error("that is more than the size it began with");
  if (!at && !isApp(buf, n)) { drop(); return cmd::error("that is not a firmware file for this device"); }
  if (Update.write(buf, n) != n) {
    const String why = Update.errorString();
    drop();
    return cmd::error("it could not be written: " + why);
  }
  lastAt = at;
  done += n;
  heardAt = millis();
  sizeReply();
}
static void restart() {
  cmd::ok();  // first, as nobody hears it afterwards
  closeApps();
  delay(200);
  ESP.restart();
}
static void finish() {
  if (!total) return cmd::error("no update is running");
  if (done != total) return cmd::error("next piece starts at " + String((unsigned)done));
  const bool good = Update.end();  // looks at the MD5, then at the program itself, and only then the next start takes it
  const String why = good ? String() : String(Update.errorString());
  if (!good) { drop(); return cmd::error("it did not arrive whole, so the old version stays: " + why); }
  total = done = lastAt = 0;
  restart();
}
void update(const String& args) {
  const int sp = args.indexOf(' ');
  const String what = sp < 0 ? args : args.substring(0, sp), rest = sp < 0 ? String() : args.substring(sp + 1);
  if (what == "begin") return begin(rest);
  if (what == "end") return finish();
  if (what == "stop") { drop(); return cmd::ok(); }
  if (isNumber(what)) return piece(what, rest);
  cmd::error("update begin <size> <md5>, <offset> <base64>, end or stop");
}

// ---------------------------------------------------------------- saved files that come back
// The apps have these in memory and would write them again before a restart. So the computer puts each one beside the real one, as NAME.new,
// "file restore" looks at all of them and calls them NAME.back, and the next start takes them before any app reads something.
static const char* const KEPT[] = {"room.bin", "year.bin", "battery.bin", "room.json", "clock.json", "light.json", "game.json"};  // nothing else, and nothing with a password in it

static bool isWhole(const char* name, const String& path) {
  if (!LittleFS.exists(path)) return false;
  if (!strcmp(name, "battery.bin")) return batteryFileGood(path.c_str());
  if (String(name).endsWith(".bin")) return roomFileGood(path.c_str(), !strcmp(name, "year.bin"));
  File f = LittleFS.open(path, "r");
  const bool fits = f && !f.isDirectory() && f.size() < 16384;
  if (f) f.close();
  JsonDocument d;
  return fits && store::load(path.c_str(), d) && d.is<JsonObject>();
}
static void forget(const char* end) {
  for (const char* k : KEPT) { const String p = String("/") + k + end; if (LittleFS.exists(p)) LittleFS.remove(p); }
}
void restore(const String& names) {
  std::vector<const char*> list;
  for (int from = 0; from < (int)names.length();) {
    int to = names.indexOf(' ', from);
    if (to < 0) to = names.length();
    const String one = names.substring(from, to);
    from = to + 1;
    const char* found = nullptr;
    for (const char* k : KEPT) if (one == k) found = k;
    if (!found) return cmd::error("file restore takes room.bin, year.bin, battery.bin, room.json, clock.json, light.json and game.json");
    if (std::find(list.begin(), list.end(), found) == list.end()) list.push_back(found);
  }
  if (list.empty()) return cmd::error("file restore <name> ...");
  if (total) return cmd::error("an update is running");
  if (onTrial()) return cmd::error(TRIAL);
  for (const char* k : list) {
    if (isWhole(k, String("/") + k + ".new")) continue;
    forget(".new");
    return cmd::error(String(k) + " is damaged or from another version, so nothing was changed");
  }
  for (const char* k : list) {
    if (LittleFS.rename((String("/") + k + ".new").c_str(), (String("/") + k + ".back").c_str())) continue;
    forget(".new");
    forget(".back");
    return cmd::error(String("could not keep ") + k + ", so nothing was changed");
  }
  restart();
}
void takeBack() {
  forget(".new");  // the cable was out before all of them were there
  for (const char* k : KEPT) {
    const String from = String("/") + k + ".back", to = String("/") + k;
    if (!LittleFS.exists(from)) continue;
    if (!isWhole(k, from) || !LittleFS.rename(from.c_str(), to.c_str())) LittleFS.remove(from);
  }
}
}  // namespace cabled
