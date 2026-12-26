// Pranks: a joke Bluetooth device, small noises from a hiding place, and a ghost that uses your own remote. Harmless on purpose:
// one device under one address, no pairing and no keys, one button a minute at most, and everything ends by itself.
#include <driver/i2s.h>
#include "apps.h"
#include "create_ble.h"
#include "player.h"
#include "prank_art.h"
#include "prank_names.h"

namespace {
constexpr uint16_t ACCENT = rgb(129, 140, 248), PINK = rgb(244, 114, 182), LIME = rgb(163, 230, 53), CYAN = rgb(34, 211, 238);
constexpr uint16_t COLOR[] = {PINK, LIME, ACCENT};  // of the three pranks
constexpr char FILE_[] = "/prank.json";
constexpr uint32_t SEC = 1000, MIN = 60000;
constexpr const char* OFTEN[] = {"rare", "sometimes", "often"};
constexpr const char* LOUDNESS[] = {"quiet", "normal", "loud"};
constexpr float LOUD[] = {0.07f, 0.22f, 0.65f};
constexpr uint8_t EVERY[] = {0, 3, 5, 10};      // minutes until the next name
constexpr uint8_t LAST[] = {30, 60, 120, 240};  // minutes until it stops by itself
constexpr uint32_t NOISE_GAP[][2] = {{10 * MIN, 20 * MIN}, {3 * MIN, 7 * MIN}, {40 * SEC, 100 * SEC}};
constexpr uint32_t GHOST_GAP[][2] = {{20 * MIN, 40 * MIN}, {7 * MIN, 15 * MIN}, {2 * MIN, 4 * MIN}};
constexpr char PAIR[] = "Volume up, down";
constexpr const char* KIND_ID[] = {"cricket", "tap", "mosquito", "meow", "door", "psst", "giggle", "boing", "fanfare", "raspberry", "none"};
constexpr const char* KIND[] = {"Cricket", "Dripping tap", "Mosquito", "Faint meow", "Creaky door", "Psst", "Giggle", "Boing", "Fanfare", "Raspberry", "No sound"};
constexpr const char* ABOUT[] = {"Goes quiet when it hears you, then starts again", "Three drops, then nothing for a while", "Comes near and flies off again", "Is there a cat in here?",
    "An old door that opens slowly", "Did somebody say something?", "Somebody small finds this very funny"};
constexpr noise::Kind TAPS[] = {noise::GIGGLE, noise::BOING, noise::FANFARE, noise::MEOW, noise::RASPBERRY, noise::PSST, noise::SILENT};  // when somebody taps the joke device

template <size_t N> int find(const char* const (&list)[N], const String& s) { for (size_t i = 0; i < N; i++) if (s.equalsIgnoreCase(list[i])) return i; return -1; }
bool due(uint32_t at) { return (int32_t)(millis() - at) >= 0; }
uint32_t within(const uint32_t (&gap)[2]) { return millis() + random(gap[0], gap[1]); }
String capital(String s) { if (s.length()) s[0] = toupper(s[0]); return s; }

struct Ask : cmd::Client {  // asks another app the way the PC does
  String got;
  void line(const String& s) override { if (s.startsWith(">")) got = s.substring(1); }
  void data(const String&, const uint8_t*, size_t) override {}
};
}  // namespace

class PrankApp : public App {
  enum Page : uint8_t { DEVICE, NOISE, GHOST, MAIN, SETUP };  // the first three can run
  enum Row : uint8_t { STOP, DEV, NOI, GHO, ENDS };
  enum Act : uint8_t { OWN_NAME, NEW_NAME, SOUND, TALK, HOW_LOUD, HOW_OFTEN, DARK, TRY, GHOST_OFTEN, ONCE, STOPS };
  struct Run { bool on = false; uint32_t end = 0; } run[3];
  struct Key { String remote, button; const char* cap; bool pair; };

  Page page = MAIN, from = DEVICE;
  uint8_t at = DEV;
  int demo = 0, fakeOn = 0, pick = 0;
  art::SideList side;
  ui::List opts;
  std::vector<uint8_t> acts;
  ui::TextEntry entry;
  uint32_t touched = 0;
  bool dimmed = false;
  uint8_t bright = 12;

  // Kept in FILE_
  String name = joke::NAMES[0].name, target;  // target: "remote/button"
  std::vector<String> own;
  uint8_t every = 0, tapSound = noise::GIGGLE, talks = 1, loud = 1, kind = noise::CRICKET, often = 1, dark = 1, haunts = 1, last = 2;
  bool loaded = false, dirty = false;

 public:
  PrankApp() : App("prank", "Pranks", "A ghost for jokes among friends", Icon::Dice, ACCENT) {}

  void enter() override {
    load();
    page = MAIN;
    at = any() ? STOP : DEV;
    touched = millis();
    side.clear();
    findPick();
  }
  void exit() override {
    dim(false);
    entry = ui::TextEntry();
    endDemo();
    save();
  }
  int fps() override { return dimmed ? 2 : 30; }
  bool keepAwake() override { return demo || dimmed; }  // or the dark screen glows for a while before the sleep timer ends
  bool busy() override { return run[DEVICE].on || run[NOISE].on || run[GHOST].on || mine || lightsAt; }

  void loop(const Input& in) override {
    lit();
    if (in.any()) touched = millis();
    if (dimmed && in.any()) { dim(false); return; }
    if (entry.handle(in)) return;
    if (demo) { if (in.any()) { endDemo(); toMain(); } return; }
    if (run[NOISE].on && dark && (page == NOISE || page == MAIN) && millis() - touched > 8000) dim(true);
    switch (page) {
      case MAIN: loopMain(in); break;
      case DEVICE: loopDevice(in); break;
      case NOISE: loopNoise(in); break;
      case GHOST: loopGhost(in); break;
      case SETUP: loopSetup(in); break;
    }
  }

  void draw(TFT_eSprite& g) override {
    if (dimmed) { g.fillSprite(TFT_BLACK); return; }
    if (entry.active()) { entry.draw(g, ACCENT); return; }
    switch (page) {
      case MAIN: drawMain(g); break;
      case DEVICE: drawDevice(g); break;
      case NOISE: drawNoise(g); break;
      case GHOST: drawGhost(g); break;
      case SETUP:
        ui::header(g, from == DEVICE ? "Joke device" : from == NOISE ? "Hidden noises" : "Ghost remote", COLOR[from]);
        opts.draw(g, COLOR[from]);
        ui::footer(g, "Choose", "Change");
        break;
    }
  }

  void background() override {
    const uint32_t t = millis();
    pump();
    if (later != noise::SILENT && (play(later) || due(laterEnd))) later = noise::SILENT;
    if (lightsAt) glow(t);
    if (run[DEVICE].on) device(t);
    if (run[NOISE].on) hiding(t);
    else if (micOn) mic(false);
    if (run[GHOST].on) haunt(t);
    if (dimmed && settings.brightness) { bright = settings.brightness; settings.brightness = 0; }  // until loop(), see lit()
  }

  // Another app is about to open: it may need Bluetooth, the microphone or the speaker.
  void stepAside(const String& id) {
    hush();
    mic(false);
    if (run[DEVICE].on && (id == "knob" || id == "ble")) { stopRun(DEVICE); tell("Joke device off: Bluetooth is needed"); }
  }

 private:
  // ------------------------------------------------------------ settings
  void load() {
    if (loaded) return;
    loaded = true;
    JsonDocument d;
    if (!store::load(FILE_, d)) return;
    name = d["name"] | name.c_str();
    target = d["ghost"] | "";
    for (JsonVariant v : d["own"].as<JsonArray>()) own.push_back(v.as<String>());
    auto get = [&](const char* k, uint8_t& v, int n) { v = constrain(d[k] | (int)v, 0, n - 1); };
    get("every", every, 4); get("tap", tapSound, noise::KINDS); get("talks", talks, 2); get("loud", loud, 3); get("kind", kind, noise::HIDING);
    get("often", often, 3); get("dark", dark, 2); get("haunts", haunts, 3); get("last", last, 4);
  }
  void save() {
    if (!dirty) return;
    dirty = false;
    JsonDocument d;
    d["name"] = name;
    d["ghost"] = target;
    for (auto& s : own) d["own"].add(s);
    d["every"] = every; d["tap"] = tapSound; d["talks"] = talks; d["loud"] = loud; d["kind"] = kind;
    d["often"] = often; d["dark"] = dark; d["haunts"] = haunts; d["last"] = last;
    store::save(FILE_, d);
  }

  // ------------------------------------------------------------ on and off
  bool isOn(int k) { return demo ? fakeOn >> k & 1 : run[k].on; }
  bool any() { return isOn(DEVICE) || isOn(NOISE) || isOn(GHOST); }
  void tell(const String& s, uint16_t c = col::warn) { ui::toast(s, c, 2800); }
  void begin(int k) { run[k] = {true, millis() + LAST[last] * MIN}; save(); }
  void stopRun(int k) {
    if (!run[k].on) return;
    run[k].on = false;
    if (k == DEVICE) maker::stopJoke();
    if (k == NOISE) { hush(); mic(false); chirps = 0; dim(false); }
    if (k == GHOST) back = "";
  }
  void stopAll() {
    for (int k : {DEVICE, NOISE, GHOST}) stopRun(k);
    hush();
    later = noise::SILENT;
    if (lightsAt) { lightsAt = 0; leds::off(); }
  }
  int minutes(int k) { return (max(1, (int)(run[k].end - millis())) + MIN - 1) / MIN; }
  String left(int k) {
    const int m = demo ? 112 : minutes(k);
    return m >= 60 ? String(m / 60) + " h " + String(m % 60) + " min" : String(m) + " min";
  }
  static String span(int min) { return min < 60 ? String(min) + " min" : min == 60 ? String("1 hour") : String(min / 60) + " hours"; }

  // ------------------------------------------------------------ the joke device
  String shown;  // the name in the air
  int caught = 0;
  uint32_t caughtAt = 0, comeback = 0, nextName = 0, renameAt = 0;

  int names() { return own.size() + joke::COUNT; }
  String nameAt(int i) { return i < (int)own.size() ? own[i] : String(joke::NAMES[i - own.size()].name); }
  void findPick() { pick = 0; for (int i = 0; i < names(); i++) if (nameAt(i).equalsIgnoreCase(name)) { pick = i; name = nameAt(i); } }
  void air(const String& s) { shown = s; maker::renameJoke(s); }
  void addOwn(const String& s) {
    name = s;
    dirty = true;
    findPick();
    if (nameAt(pick).equalsIgnoreCase(s)) return;
    own.insert(own.begin(), s);
    if (own.size() > 6) own.pop_back();
    pick = 0;
  }
  String startDevice() {
    if (maker::running()) return "Stop it in Create first";
    if (isOpen(bleApp()) || isOpen(knobApp())) return String("Close ") + (isOpen(knobApp()) ? "PC Knob" : "Bluetooth") + " first";
    if (run[DEVICE].on) { air(name); comeback = renameAt = 0; return ""; }
    if (!maker::startJoke(name)) return "Bluetooth did not start. Try again";
    shown = name;
    caught = 0;
    caughtAt = comeback = renameAt = 0;
    nextName = millis() + EVERY[every] * MIN;
    begin(DEVICE);
    return "";
  }
  void device(uint32_t t) {
    if (!maker::joking()) { run[DEVICE].on = false; tell("Joke device off: Create uses Bluetooth"); return; }
    if (due(run[DEVICE].end)) { stopRun(DEVICE); tell("Time is up. The joke device is off"); return; }
    if (maker::jokeCaught()) {
      caught++;
      caughtAt = t | 1;
      want((noise::Kind)tapSound);
      if (!isOpen(lightApp()) && !(run[NOISE].on && dark)) lightsAt = caughtAt;
      if (talks) { air(joke::BACK[random(joke::BACKS)]); comeback = t + MIN; }
      if (!isOpen(this)) ui::toast("Caught somebody! That makes " + String(caught), PINK, 2800);
    }
    if (renameAt && due(renameAt)) { renameAt = comeback = 0; air(name); }
    if (comeback && due(comeback)) { comeback = 0; air(name); }
    if (every && !comeback && due(nextName)) {
      nextName = t + EVERY[every] * MIN;
      pick = (pick + 1 + random(names() - 1)) % names();
      name = nameAt(pick);
      air(name);
    }
  }

  // ------------------------------------------------------------ lights
  uint32_t lightsAt = 0, lightTick = 0;
  void glow(uint32_t t) {
    if (t - lightTick < 40) return;
    lightTick = t;
    const uint32_t age = t - lightsAt;
    if (isOpen(lightApp())) { lightsAt = 0; return; }
    if (age > 3200) { lightsAt = 0; leds::off(); return; }
    for (int i = 0; i < LED_COUNT; i++) leds::hsv(i, (age / 3 + i * 45) % 360, 255, (age / 130 + i) % 2 ? 30 : 255);
    leds::show();
  }

  // ------------------------------------------------------------ speaker: written in small pieces from the main loop
  noise::Voice voice;
  noise::Kind later = noise::SILENT;
  uint32_t laterEnd = 0, soundEnd = 0;
  bool mine = false, owed = false;  // owed: the radio took over while we had the speaker, so we give it back after the radio
  int16_t piece[128];
  int have = 0, sent = 0, tail = 0;

  bool speakerTaken() { return player::active() || isOpen(soundApp()); }
  bool play(noise::Kind k) {
    if (k == noise::SILENT) return true;
    if (owed || speakerTaken() || (!mine && sfx::busy())) return false;
    if (!mine) { sfx::takeover(true); mine = true; have = sent = 0; }
    voice.start(k, esp_random());
    tail = 1000;  // silence behind it, or giving back the speaker would cut off the end
    return true;
  }
  void want(noise::Kind k) { later = k; laterEnd = millis() + 3000; }
  void hush() { if (!mine) return; mine = false; if (player::active()) owed = true; else sfx::takeover(false); }
  void pump() {
    if (owed && !speakerTaken()) { owed = false; sfx::takeover(false); }
    if (!mine) return;
    if (speakerTaken()) { hush(); return; }
    soundEnd = millis();
    for (int k = 0; k < 8; k++) {
      if (sent == have) {
        if (!voice.on() && tail <= 0) { hush(); return; }
        for (int16_t& s : piece) { const float v = voice.on() ? voice.next() : 0; s = constrain(v, -1.0f, 1.0f) * LOUD[loud] * 24000; }  // constrain is a macro
        if (!voice.on()) tail -= 128;
        have = 128;
        sent = 0;
      }
      size_t w = 0;
      i2s_write(I2S_NUM_1, piece + sent, (have - sent) * 2, &w, 0);
      sent += w / 2;
      if (sent < have) return;
    }
  }

  // ------------------------------------------------------------ hidden noises
  uint32_t noiseAt = 0, chirpAt = 0, songEnd = 0, shyUntil = 0;
  int chirps = 0, played = 0;

  void freshNoise() {
    mic(false);
    chirps = played = 0;
    shyUntil = 0;
    noiseAt = millis() + 5 * SEC;  // the first one soon, to hear that it works
  }
  void startNoise() { freshNoise(); begin(NOISE); }
  void hiding(uint32_t t) {
    if (due(run[NOISE].end)) { stopRun(NOISE); tell("Time is up. No more noises"); return; }
    if (!chirps) {
      if (!due(noiseAt)) return;
      if (kind == noise::CRICKET) { chirps = random(8, 21); chirpAt = t + SEC; songEnd = t + 3 * MIN; played++; }
      else if (play((noise::Kind)kind)) { played++; noiseAt = within(NOISE_GAP[often]); }
      else noiseAt = t + 5 * SEC;
      return;
    }
    // The cricket sings a while, and is silent as soon as it hears somebody.
    listen(t);
    if (shyUntil && !due(shyUntil)) return;
    if (shyUntil) { shyUntil = 0; chirpAt = t; }
    if (!due(chirpAt)) return;
    if (!play(noise::CRICKET)) { chirpAt = t + 2 * SEC; if (due(songEnd)) chirps = 0; }
    else { chirpAt = t + random(850, 1400); if (due(songEnd)) chirps = 1; chirps--; }
    if (!chirps) { mic(false); noiseAt = within(NOISE_GAP[often]); }
  }

  bool micOn = false;
  uint32_t micAt = 0;
  float dcX = 0, dcY = 0, calm = 0;
  int hits = 0;
  bool mic(bool on) {
    if (on == micOn) return true;
    if (!on) { i2s_driver_uninstall(I2S_NUM_0); micOn = false; return true; }
    i2s_config_t c = {};
    c.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX | I2S_MODE_PDM);
    c.sample_rate = 16000;
    c.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
    c.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
    c.communication_format = I2S_COMM_FORMAT_STAND_PCM_SHORT;
    c.dma_buf_count = 6;
    c.dma_buf_len = 256;
    if (i2s_driver_install(I2S_NUM_0, &c, 0, nullptr) != ESP_OK) return false;
    i2s_pin_config_t p = {};
    p.mck_io_num = p.bck_io_num = p.data_out_num = I2S_PIN_NO_CHANGE;
    p.ws_io_num = PIN_MIC_CLK;
    p.data_in_num = PIN_MIC_DATA;
    if (i2s_set_pin(I2S_NUM_0, &p) != ESP_OK) { i2s_driver_uninstall(I2S_NUM_0); return false; }
    dcX = dcY = calm = 0;
    hits = 0;
    micAt = millis();
    return micOn = true;
  }
  void listen(uint32_t t) {
    if (isOpen(soundApp()) || isOpen(flyoverApp()) || isOpen(lightApp()) || isOpen(claudeApp()) || !mic(true)) return;  // they have the microphone
    int16_t b[256];
    size_t got = 0;
    for (int k = 0; k < 3 && i2s_read(I2S_NUM_0, b, sizeof b, &got, 0) == ESP_OK && got; k++) {
      const int n = got / 2;
      float sum = 0;
      for (int i = 0; i < n; i++) { dcY = b[i] - dcX + 0.99f * dcY; dcX = b[i]; sum += dcY * dcY; }
      if (t - micAt < 800 || mine || t - soundEnd < 250) continue;  // it starts with a thump, and hears its own chirps
      const float level = sqrtf(sum / n);
      if (!calm) calm = level;
      const bool noisy = level > calm * 2.5f + 25;
      calm += (level - calm) * (level < calm ? 0.3f : 0.008f);
      hits = noisy ? hits + 1 : max(0, hits - 1);
      if (hits >= 4) { hits = 0; shyUntil = (t + random(12, 25) * SEC) | 1; }
    }
  }

  // ------------------------------------------------------------ ghost remote
  std::vector<Key> keys;
  int key = 0, pressed = 0, tries = 0;
  uint32_t pressAt = 0, lastPress = 0;
  String back, trouble;  // back: the second half of PAIR

  static String targetOf(const Key& k) { return k.remote + "/" + k.button; }
  static String ask(const String& line) { Ask a; cmd::run(a, line); return a.got; }
  void readKeys() {
    keys.clear();
    JsonDocument d;
    if (deserializeJson(d, ask("ir list"))) return;
    for (JsonObject r : d["remotes"].as<JsonArray>()) {
      if (String(r["kind"] | "") == "ac") continue;
      const String who = r["name"] | "";
      std::vector<String> first, rest;
      bool up = false, down = false;
      for (JsonVariant v : r["buttons"].as<JsonArray>()) {
        const String b = v.as<String>();
        up |= b.equalsIgnoreCase("Volume up");
        down |= b.equalsIgnoreCase("Volume down");
        (b.equalsIgnoreCase("Mute") ? first : rest).push_back(b);
      }
      const size_t was = keys.size();
      if (up && down) keys.push_back({who, PAIR, nullptr, true});
      for (auto* l : {&first, &rest}) for (auto& b : *l) if (keys.size() < 80) keys.push_back({who, b, nullptr, false});
      if (keys.size() > was) keys[was].cap = "";
    }
    findKey();
  }
  void findKey() { key = 0; for (int i = 0; i < (int)keys.size(); i++) if (targetOf(keys[i]).equalsIgnoreCase(target)) key = i; }
  String press(const String& remote, const String& button) {
    if (lastPress && millis() - lastPress < MIN) return "Once a minute at most. Wait " + String((MIN - (millis() - lastPress)) / SEC + 1) + " s";
    JsonDocument d;
    if (deserializeJson(d, ask("ir send " + remote + "/" + button))) return "The remote did not answer";
    if (d["error"].is<const char*>()) return capital(d["error"].as<String>());
    lastPress = millis() | 1;
    pressed++;
    return "";
  }
  bool startGhost() {
    if (keys.empty()) return false;
    if (!run[GHOST].on) pressed = 0;
    target = targetOf(keys[key]);
    dirty = true;
    back = trouble = "";
    tries = 0;
    pressAt = within(GHOST_GAP[haunts]);
    begin(GHOST);
    return true;
  }
  void haunt(uint32_t t) {
    if (due(run[GHOST].end) && !back.length()) { stopRun(GHOST); tell("Time is up. The ghost is gone"); return; }
    if (!due(pressAt)) return;
    const int cut = target.indexOf('/');
    const String remote = target.substring(0, cut), button = target.substring(cut + 1);
    const bool pair = button == PAIR;
    trouble = press(remote, back.length() ? back : pair ? String("Volume up") : button);
    if (trouble.length()) {
      pressAt = t + MIN + SEC;
      if (++tries >= 3) { tries = 0; back = ""; pressAt = within(GHOST_GAP[haunts]); }
      return;
    }
    tries = 0;
    if (pair && !back.length()) { back = "Volume down"; pressAt = t + random(61, 90) * SEC; }
    else { back = ""; pressAt = within(GHOST_GAP[haunts]); }
  }

  // ------------------------------------------------------------ pages
  void toMain() { page = MAIN; side.clear(); if (at != STOP) at = page == MAIN && from <= GHOST ? DEV + from : DEV; }
  void open(Page p) {
    page = from = p;
    side.clear();
    if (p == GHOST) readKeys();
    if (p == DEVICE) findPick();
  }
  void setup() { from = page; page = SETUP; opts.clear(); fill(); }
  void dim(bool on) {
    if (on == dimmed) return;
    dimmed = on;
    if (on) leds::off(); else lit();
  }
  // The main loop sets the backlight between background() and loop(). The brightness is 0 only there, so that nobody can save the 0.
  void lit() { if (!settings.brightness) settings.brightness = bright; }

  std::vector<uint8_t> rows() {
    std::vector<uint8_t> r;
    if (any()) r.push_back(STOP);
    for (uint8_t k : {DEV, NOI, GHO, ENDS}) r.push_back(k);
    return r;
  }
  int rowOf(const std::vector<uint8_t>& r) { for (size_t i = 0; i < r.size(); i++) if (r[i] == at) return i; return 0; }
  void loopMain(const Input& in) {
    auto r = rows();
    const int i = rowOf(r), n = constrain(i + in.turn, 0, (int)r.size() - 1);
    if (n != i) sfx::tick();
    at = r[n];
    if (in.back) { goHome(); return; }
    if (!in.click) return;
    if (at == STOP) { stopAll(); sfx::ok(); at = DEV; ui::toast("Everything is off", col::good); }
    else if (at == ENDS) { cycleLast(); save(); }
    else open((Page)(at - DEV));
  }
  void cycleLast() {
    last = (last + 1) % 4;
    dirty = true;
    for (auto& r : run) if (r.on) r.end = millis() + LAST[last] * MIN;
    sfx::tick();
  }
  static void centred(TFT_eSprite& g, const String& s, int y, uint16_t c = col::text, int size = 1) { ui::text(g, ui::fit(g, s, 126, size), 250, y, c, size, ui::C); }
  bool fresh() { return demo ? fakeOn >> 3 & 1 : caughtAt && millis() - caughtAt < 5000; }  // somebody was caught just now
  void drawMain(TFT_eSprite& g) {
    ui::header(g, "Pranks", ACCENT);
    side.rows.clear();
    auto r = rows();
    for (uint8_t k : r) {
      if (k == STOP) side.rows.push_back({"Stop everything", "", Icon::Flame, col::bad});
      else if (k == ENDS) side.rows.push_back({"Stops after", span(LAST[last]), Icon::Clock, CYAN});
      else {
        static const char* const T[] = {"Joke device", "Hidden noises", "Ghost remote"};
        static const Icon I[] = {Icon::Ble, Icon::Speaker, Icon::Ir};
        side.rows.push_back({T[k - DEV], isOn(k - DEV) ? "On" : "", I[k - DEV], COLOR[k - DEV]});
      }
    }
    side.draw(g, rowOf(r), 170);
    g.fillRoundRect(184, 28, 132, 120, 8, col::panel);
    art::ghost(g, 250, 66, 23, fresh() ? art::CAUGHT : any() ? art::WATCHING : art::ASLEEP, col::panel, ACCENT);
    const int n = demo ? 3 : caught;
    if (isOn(DEVICE)) {
      if (n) centred(g, "Caught " + String(n), 107, PINK, 2);
      else centred(g, "Out there as", 109, col::dim);
      centred(g, demo && !fresh() ? String("Haunted Toaster") : demo ? String("Nice try") : shown, 127);
    } else if (isOn(NOISE)) { centred(g, demo || chirps ? "Singing now" : "Shh, hiding", 109); centred(g, KIND[kind], 127, col::dim); }
    else if (isOn(GHOST)) { centred(g, "The ghost has", 109); centred(g, "your remote", 127); }
    else { centred(g, "The ghost sleeps.", 109, col::dim); centred(g, "Wake it up!", 127, col::dim); }
    ui::footer(g, "Choose", at == STOP ? "Stop" : at == ENDS ? "Change" : "Open", "Home");
  }

  void loopDevice(const Input& in) {
    if (in.back) { save(); toMain(); return; }
    if (in.hold) { setup(); return; }
    if (in.turn) {
      pick = ((pick + in.turn) % names() + names()) % names();
      name = nameAt(pick);
      dirty = true;
      if (run[DEVICE].on) renameAt = (millis() + 900) | 1;  // not every name on the way there
      sfx::tick();
    }
    if (!in.click) return;
    if (run[DEVICE].on) { stopRun(DEVICE); sfx::ok(); return; }
    const bool link = remote::mode() == remote::BLUETOOTH;
    const String why = startDevice();
    if (why.length()) { sfx::err(); tell(why, col::bad); return; }
    sfx::ok();
    if (link) tell("The phone link waits until you stop");
  }
  void drawDevice(TFT_eSprite& g) {
    ui::header(g, "Joke device", PINK);
    const bool on = isOn(DEVICE), hot = fresh();
    const String now = demo ? String(hot ? "Nice try" : "Haunted Toaster") : on && !renameAt ? shown : name;
    // A phone that looks for Bluetooth devices
    g.setViewport(0, ui::TOP, 184, ui::BOTTOM - ui::TOP, false);
    g.fillRoundRect(8, 29, 168, 140, 14, col::panel2);
    g.fillRoundRect(13, 34, 158, 140, 10, rgb(14, 17, 26));
    ui::text(g, "Bluetooth", 92, 38, col::text, 1, ui::C);
    static const uint8_t W[] = {74, 0, 96, 58};
    for (int i = 0; i < 4; i++) {
      const int y = 58 + i * 23;
      if (i == 1) {
        g.fillRoundRect(17, y, 150, 21, 5, on ? ui::blend(rgb(14, 17, 26), PINK, 90) : col::panel2);
        ui::text(g, ui::fit(g, now, 140), 23, y + 3);
      } else {
        g.fillRoundRect(23, y + 7, W[i], 7, 3, col::panel2);
        g.fillCircle(158, y + 10, 3, col::panel2);
      }
    }
    g.resetViewport();
    g.fillRoundRect(184, 28, 132, 120, 8, col::panel);
    if (on) for (int k = 0; k < 2; k++) {
      const float f = fmodf(millis() / 2200.0f + k / 2.0f, 1);
      g.setViewport(184, 28, 132, 76, false);
      g.drawSmoothArc(250, 66, 26 + 34 * f, 24 + 34 * f, 0, 360, ui::blend(col::panel, PINK, 150 * (1 - f)), col::panel);
      g.resetViewport();
    }
    art::ghost(g, 250, 66, 22, hot ? art::CAUGHT : on ? art::WATCHING : art::ASLEEP, col::panel, PINK);
    const int n = demo ? 3 : caught;
    if (on) {
      centred(g, n ? "Caught " + String(n) : String("Nobody yet"), 107, n ? PINK : col::text, 2);
      centred(g, left(DEVICE), 128, col::dim);
    } else {
      centred(g, pick < (int)own.size() ? "Your own" : joke::NAMES[pick - own.size()].theme, 109, PINK);
      centred(g, String(pick + 1) + " of " + String(names()), 127, col::dim);
    }
    ui::footer(g, "Name", on ? "Stop" : "Start", "Back", "More");
  }

  void loopNoise(const Input& in) {
    if (in.back) { save(); toMain(); return; }
    if (in.hold) { setup(); return; }
    if (in.turn) {
      const int n = constrain(kind + in.turn, 0, noise::HIDING - 1);
      if (n != kind) { kind = n; dirty = true; sfx::tick(); if (run[NOISE].on) freshNoise(); }
    }
    if (!in.click) return;
    if (run[NOISE].on) stopRun(NOISE); else startNoise();
    sfx::ok();
  }
  void drawNoise(TFT_eSprite& g) {
    ui::header(g, "Hidden noises", LIME);
    const bool on = isOn(NOISE), shy = demo ? fakeOn >> 4 & 1 : shyUntil && !due(shyUntil);
    const uint16_t back = on ? ui::blend(col::panel, LIME, 26) : col::panel;
    g.fillRoundRect(8, 28, 138, 120, 8, back);
    art::noisy(g, (noise::Kind)kind, 77, 84, demo ? on && !shy : mine, back);
    for (int i = 0; i < noise::HIDING; i++) g.fillCircle(77 + (i - 3) * 11, 141, i == kind ? 3 : 2, i == kind ? LIME : col::line);
    ui::text(g, KIND[kind], 156, 31, col::text, 2);
    if (!on) {
      ui::paragraph(g, ABOUT[kind], 156, 54, 158, 2, col::dim);
      ui::text(g, capital(OFTEN[often]), 156, 94);
      ui::text(g, capital(LOUDNESS[loud]) + (loud == 1 ? " volume" : ""), 156, 112);
      ui::text(g, "For " + span(LAST[last]), 156, 130, col::dim);
    } else {
      const int n = demo ? 4 : played;
      ui::paragraph(g, shy ? "Shh! It heard somebody and waits." : speakerTaken() ? "It waits until the radio is off." : "Hide me somewhere good and walk away.", 156, 54, 158, 2, shy ? LIME : col::text);
      if (dark) ui::text(g, "The screen goes dark", 156, 94, col::dim);
      ui::text(g, n == 1 ? String("Heard once so far") : "Heard " + String(n) + " times", 156, 112, col::text);
      ui::text(g, left(NOISE) + " left", 156, 130, col::dim);
    }
    ui::footer(g, "Noise", on ? "Stop" : "Hide", "Back", "More");
  }

  void loopGhost(const Input& in) {
    if (in.back) { save(); toMain(); return; }
    if (keys.empty()) { if (in.click) openApp("ir"); return; }
    if (in.hold) { setup(); return; }
    if (in.turn) {
      const int n = constrain(key + in.turn, 0, (int)keys.size() - 1);
      if (n != key) sfx::tick();
      key = n;
    }
    if (!in.click) return;
    if (run[GHOST].on && target == targetOf(keys[key])) stopRun(GHOST); else startGhost();
    sfx::ok();
  }
  void drawGhost(TFT_eSprite& g) {
    ui::header(g, "Ghost remote", ACCENT);
    if (keys.empty()) {
      art::ghost(g, 160, 58, 20, art::ASLEEP, col::bg, ACCENT);
      ui::text(g, "The ghost has no remote yet", 160, 102, col::text, 1, ui::C);
      ui::text(g, "Add your TV in Infrared, then come back", 160, 122, col::dim, 1, ui::C);
      ui::footer(g, "", "Open Infrared");
      return;
    }
    const bool on = isOn(GHOST), here = on && target == targetOf(keys[key]);
    side.rows.clear();
    for (auto& k : keys) {
      const bool sound = k.button.startsWith("Volume") || k.button == "Mute";
      side.rows.push_back({k.button, on && target == targetOf(k) ? "On" : "", sound ? Icon::Speaker : Icon::Ir, ACCENT, k.cap ? k.remote.c_str() : nullptr});
    }
    side.draw(g, key, 170);
    g.fillRoundRect(184, 28, 132, 120, 8, col::panel);
    art::ghost(g, 244, 60, 20, on ? art::WATCHING : art::ASLEEP, col::panel, ACCENT);
    g.fillRoundRect(273, 52, 13, 30, 4, col::line);  // its remote
    g.fillCircle(279, 58, 2, on && millis() % 1600 < 200 ? col::bad : col::panel);
    for (int i = 0; i < 4; i++) g.fillRect(276 + i % 2 * 5, 65 + i / 2 * 6, 3, 3, col::dim);
    if (on && !demo && trouble.length()) ui::paragraph(g, trouble, 192, 98, 118, 3, col::warn);
    else {
      const int n = demo ? 2 : pressed;
      centred(g, capital(OFTEN[haunts]), 97, on ? ACCENT : col::text);
      centred(g, !on ? "Press by surprise" : !n ? "Not pressed yet" : n == 1 ? "Pressed once" : "Pressed " + String(n) + " times", 114, on ? col::text : col::dim);
      centred(g, on ? left(GHOST) + " left" : "for " + span(LAST[last]), 131, col::dim);
    }
    ui::footer(g, "Button", here ? "Stop" : on ? "Use this" : "Start", "Back", "More");
  }

  // ------------------------------------------------------------ settings pages
  void fill() {
    const int was = opts.sel;
    opts.items.clear();
    acts.clear();
    auto row = [&](Act a, const char* l, const String& v, Icon i) { acts.push_back(a); opts.add(l, v); opts.setIcon(i); };
    if (from == DEVICE) {
      row(OWN_NAME, "Write your own name", "", Icon::Keyboard);
      row(NEW_NAME, "New name every", every ? String(EVERY[every]) + " min" : String("off"), Icon::Dice);
      row(TALK, "Answers when tapped", talks ? "yes" : "no", Icon::Chat);
      row(SOUND, "Sound when tapped", KIND[tapSound], Icon::Music);
    }
    if (from == NOISE) {
      row(TRY, "Try it now", "", Icon::Music);
      row(HOW_OFTEN, "How often", OFTEN[often], Icon::Clock);
      row(DARK, "Dark while hiding", dark ? "yes" : "no", Icon::Light);
    }
    if (from == GHOST) {
      row(GHOST_OFTEN, "How often", OFTEN[haunts], Icon::Clock);
      row(ONCE, "Press it once now", "", Icon::Ir);
    }
    if (from != GHOST) row(HOW_LOUD, "How loud", LOUDNESS[loud], Icon::Speaker);
    row(STOPS, "Stops after", span(LAST[last]), Icon::Flame);
    opts.sel = constrain(was, 0, (int)opts.items.size() - 1);
  }
  void loopSetup(const Input& in) {
    if (in.back || in.hold) { save(); page = from; side.clear(); return; }
    const int i = opts.handle(in);
    if (i < 0) return;
    dirty = true;
    switch (acts[i]) {
      case OWN_NAME:
        entry.open("Name for the joke", pick < (int)own.size() ? name : String(), 24, [this](const String& s) {
          const String why = ownName(s);
          if (why.length()) { sfx::err(); tell(why, col::bad); return; }
          page = DEVICE;
        });
        return;
      case NEW_NAME: every = (every + 1) % 4; nextName = millis() + EVERY[every] * MIN; break;
      case TALK: talks = !talks; break;
      case SOUND: {
        int k = 0;
        while (k < 6 && TAPS[k] != tapSound) k++;
        tapSound = TAPS[(k + 1) % 7];
        want((noise::Kind)tapSound);
        break;
      }
      case TRY: want((noise::Kind)kind); if (speakerTaken()) tell("Turn the radio off first"); break;
      case HOW_OFTEN: often = (often + 1) % 3; if (run[NOISE].on && !chirps) noiseAt = within(NOISE_GAP[often]); break;
      case DARK: dark = !dark; break;
      case GHOST_OFTEN: haunts = (haunts + 1) % 3; if (run[GHOST].on && !back.length()) pressAt = within(GHOST_GAP[haunts]); break;
      case ONCE: {
        if (keys.empty()) { page = GHOST; return; }  // the remote was deleted from the phone or a PC meanwhile
        const Key& k = keys[key];
        const String why = press(k.remote, k.pair ? String("Volume up") : k.button);
        if (why.length()) { sfx::err(); tell(why, col::bad); } else ui::toast("Pressed: " + String(k.pair ? "Volume up" : k.button.c_str()), col::good);
        return;
      }
      case HOW_LOUD: loud = (loud + 1) % 3; want((noise::Kind)(from == NOISE ? kind : tapSound)); break;
      case STOPS: cycleLast(); break;
    }
    sfx::tick();
    fill();
  }
  String ownName(const String& typed) {  // why not, or ""
    String s = ui::ascii(typed);
    s.trim();
    s = s.substring(0, 24);
    const String why = joke::refuse(s);
    if (why.length()) return why;
    addOwn(s);
    if (run[DEVICE].on) { comeback = renameAt = 0; air(name); }
    return "";
  }

  // ------------------------------------------------------------ commands
 public:
  const char* help() override {
    return "status | names | device <name>|random|off (a joke name in the Bluetooth lists) | noise <cricket|tap|mosquito|meow|door|psst|giggle> [rare|sometimes|often] [quiet|normal|loud] | noise off | "
           "ghost list | ghost <remote>/<button> [rare|sometimes|often] | ghost off | hours <0.5|1|2|4> (stops by itself) | stop (everything)";
  }
  bool command(const String& verb, const String& args) override {
    static const char* const KNOWN[] = {"status", "names", "device", "noise", "ghost", "hours", "stop", "demo"};
    if (find(KNOWN, verb) < 0) return false;
    load();
    String a = args;
    a.trim();
    if (verb == "demo") return fakeIt(a.toInt());
    if (demo) { endDemo(); toMain(); }
    if (verb == "status") { status(); return true; }
    if (verb == "stop") { const bool was = any(); stopAll(); if (was) cmd::ok(); else cmd::error("nothing was running"); return true; }
    if (verb == "names") {
      JsonDocument d;
      d["ok"] = true;
      for (int i = 0; i < names(); i++) d["names"].add(nameAt(i));
      cmd::reply(d);
      return true;
    }
    if (verb == "hours") {
      const int m = a.toFloat() * 60 + 0.5f;
      int k = 0;
      while (k < 4 && LAST[k] != m) k++;
      if (k == 4) { cmd::error("hours takes 0.5, 1, 2 or 4"); return true; }
      last = (k + 3) % 4;
      cycleLast();
      save();
      status();
      return true;
    }
    auto lastWord = [&](const char* const (&list)[3], uint8_t& v) {
      const int cut = a.lastIndexOf(' '), k = cut < 0 ? -1 : find(list, a.substring(cut + 1));
      if (k < 0) return;
      v = k;
      dirty = true;
      a = a.substring(0, cut);
      a.trim();
    };
    if (a == "off") {
      const int k = verb == "device" ? DEVICE : verb == "noise" ? NOISE : GHOST;
      const bool was = run[k].on;
      stopRun(k);
      if (was) cmd::ok(); else cmd::error("it was not running");
      return true;
    }
    if (verb == "device") {
      const String before = name;
      if (a == "random") { pick = random(names()); name = nameAt(pick); }
      else if (a.length()) {
        name = a;
        findPick();
        if (!nameAt(pick).equalsIgnoreCase(a)) { name = before; const String why = ownName(a); if (why.length()) { cmd::error(why); return true; } }
      } else { cmd::error("use: device <name>, device random or device off"); return true; }
      dirty = true;
      const String why = startDevice();
      if (why.length()) { cmd::error(why); return true; }
      save();
    } else if (verb == "noise") {
      lastWord(LOUDNESS, loud);
      lastWord(OFTEN, often);
      lastWord(LOUDNESS, loud);
      const int k = find(KIND_ID, a);
      if (k < 0 || k >= noise::HIDING) { cmd::error("noise takes cricket, tap, mosquito, meow, door, psst, giggle or off"); return true; }
      kind = k;
      dirty = true;
      startNoise();
    } else {
      readKeys();
      if (a == "list" || !a.length()) {
        JsonDocument d;
        d["ok"] = true;
        for (auto& k : keys) d["buttons"].add(targetOf(k));
        if (keys.empty()) d["note"] = "add a remote in Infrared first";
        cmd::reply(d);
        return true;
      }
      lastWord(OFTEN, haunts);
      int k = 0;
      while (k < (int)keys.size() && !targetOf(keys[k]).equalsIgnoreCase(a)) k++;
      if (k == (int)keys.size()) { cmd::error("no such button. See ghost list"); return true; }
      key = k;
      startGhost();
    }
    status();
    return true;
  }

 private:
  void status() {
    JsonDocument d;
    d["ok"] = true;
    auto one = [&](const char* k, int r) { JsonObject o = d[k].to<JsonObject>(); o["on"] = run[r].on; if (run[r].on) o["minutesLeft"] = minutes(r); return o; };
    JsonObject o = one("device", DEVICE);
    o["name"] = run[DEVICE].on ? shown : name;
    o["caught"] = caught;
    o = one("noise", NOISE);
    o["kind"] = KIND_ID[kind];
    o["often"] = OFTEN[often];
    o["loud"] = LOUDNESS[loud];
    o["times"] = played;
    if (run[NOISE].on) o["heardSomebody"] = shyUntil && !due(shyUntil);
    o = one("ghost", GHOST);
    o["button"] = target;
    o["often"] = OFTEN[haunts];
    o["pressed"] = pressed;
    if (trouble.length()) o["problem"] = trouble;
    d["stopsAfterMinutes"] = LAST[last];
    cmd::reply(d);
  }

  // ------------------------------------------------------------ demo: invented data, nothing is sent
  static constexpr int DEMOS = 19;
  uint8_t realKind = 0;
  String realTarget;
  void endDemo() {
    if (!demo) return;
    demo = 0;
    kind = realKind;
    target = realTarget;
    keys.clear();
  }
  bool fakeIt(int n) {
    if (n < 1 || n > DEMOS) { cmd::error("demo takes 1 to " + String(DEMOS)); return true; }
    if (!isOpen(this)) { cmd::error("open prank first"); return true; }
    endDemo();
    if (any()) { cmd::error("stop the prank first"); return true; }
    realKind = kind;
    realTarget = target;
    entry = ui::TextEntry();
    dim(false);
    side.clear();
    demo = n;
    fakeOn = 0;
    at = DEV;
    auto remote = [&] { keys = {{"Living room TV", PAIR, "", true}, {"Living room TV", "Mute", nullptr, false}, {"Living room TV", "Input", nullptr, false}, {"Fan", "Speed", "", false}, {"Fan", "Swing", nullptr, false}}; key = 0; };
    if (n <= 3) { page = MAIN; fakeOn = n == 1 ? 0 : n == 2 ? 7 : 9; at = n == 2 ? STOP : DEV; }
    else if (n <= 6) { page = DEVICE; findPick(); fakeOn = n == 4 ? 0 : n == 5 ? 1 : 9; }
    else if (n == 7) { page = DEVICE; setup(); }
    else if (n <= 14) { page = NOISE; kind = n - 8; fakeOn = n % 2 ? 2 : 0; }
    else if (n == 15) { page = NOISE; kind = noise::CRICKET; fakeOn = 2 | 16; }
    else if (n == 16) { page = NOISE; setup(); }
    else if (n == 19) { page = GHOST; keys.clear(); }
    else { page = GHOST; remote(); fakeOn = n == 18 ? 4 : 0; if (n == 18) target = targetOf(keys[0]); }
    JsonDocument d;
    d["ok"] = true;
    d["pages"] = DEMOS;
    cmd::reply(d);
    return true;
  }
};

static PrankApp& prank() { static PrankApp a; return a; }
App* prankApp() { return &prank(); }
void prankStepAside(const String& id) { prank().stepAside(id); }
