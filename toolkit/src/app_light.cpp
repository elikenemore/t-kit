// The LED ring as a lamp: effects and colors, a flashlight, a mood lamp with a timer, lights that follow sound.
#include <driver/i2s.h>
#include "apps.h"

namespace {
struct Rgb { uint8_t r, g, b; };
Rgb hsv(float h, float s, float v) {  // h in degrees, s and v 0..1
  h = fmodf(h, 360);
  if (h < 0) h += 360;
  auto ch = [&](float n) { float k = fmodf(n + h / 60, 6); return (uint8_t)(255 * v * (1 - s * constrain(min(k, 4 - k), 0.0f, 1.0f))); };
  return {ch(5), ch(3), ch(1)};
}
Rgb mix(Rgb a, Rgb b, float t) { return {(uint8_t)(a.r + (b.r - a.r) * t), (uint8_t)(a.g + (b.g - a.g) * t), (uint8_t)(a.b + (b.b - a.b) * t)}; }
Rgb dimmed(Rgb a, float v) { return {(uint8_t)(a.r * v), (uint8_t)(a.g * v), (uint8_t)(a.b * v)}; }
uint16_t to565(Rgb c) { return rgb(c.r, c.g, c.b); }

// The first seven keep their numbers: they are in the saved file.
struct Fx { const char* name; bool hue; };
const Fx FX[] = {{"Solid", true}, {"White", false}, {"Rainbow", false}, {"Breathe", true}, {"Fire", false}, {"Comet", true}, {"Sparkle", true}, {"Waves", true}, {"Two colors", true}, {"Party", false}};
constexpr int FX_N = sizeof FX / sizeof *FX;
const char* const HUES[] = {"Red", "Orange", "Yellow", "Lime", "Green", "Mint", "Cyan", "Sky blue", "Blue", "Purple", "Pink", "Rose"};
const char* const TORCH[] = {"White", "Warm", "Red", "SOS"};
struct Mood { const char* name; Rgb c[4]; };
const Mood MOODS[] = {
    {"Sunset", {{255, 90, 20}, {255, 30, 60}, {150, 20, 120}, {255, 150, 30}}},
    {"Ocean", {{0, 60, 255}, {0, 190, 210}, {20, 20, 170}, {0, 220, 140}}},
    {"Forest", {{40, 160, 30}, {130, 180, 20}, {0, 110, 60}, {200, 170, 40}}},
    {"Aurora", {{0, 255, 120}, {0, 120, 210}, {120, 0, 210}, {0, 220, 180}}},
    {"Lavender", {{170, 90, 255}, {255, 110, 190}, {110, 70, 230}, {210, 150, 255}}},
    {"Candle", {{255, 120, 20}, {255, 90, 10}, {255, 140, 40}, {230, 80, 10}}},
};
constexpr int MOOD_N = sizeof MOODS / sizeof *MOODS;
const uint8_t MINUTES[] = {0, 5, 10, 15, 20, 30, 45, 60, 90, 120};
const char* const DANCES[] = {"Level meter", "Beat", "Bass to treble"};

struct LightApp : App {
  LightApp() : App("lamp", "Lights", "Lamp, flashlight, mood light", Icon::Light, rgb(251, 146, 60)) {}
  enum Page { MENU, LAMP, FLASH, MOOD, DANCE } page = MENU;
  enum Field { EFFECT, COLOUR, PALE, BRIGHT };
  ui::List menu;
  Rgb out[LED_COUNT] = {};    // what the ring shows, also drawn on the screen
  float heat[LED_COUNT] = {}, spark[LED_COUNT] = {};
  uint32_t frameAt = 0;
  bool dirty = false, demo = false, invented = false;  // demo: nothing moves. invented: settings to forget again
  // lamp
  int field = EFFECT, fx = 2, hue = 20, pale = 0, bright = 60;
  bool dark = false;
  TFT_eSprite* wheel = nullptr;
  // flashlight
  int torch = 0, torchLevel = 10;
  uint8_t screenAt = 0, screenWas = 0;  // the screen brightness of this app (0 = the owner's) and the owner's while it is borrowed
  // mood lamp
  int mood = 0, minutes = 3;
  uint32_t endsAt = 0;    // 0 = no timer
  bool hidden = false;    // screen dark, ring on
  // dance
  int dance = 0, sens = 5;
  bool micOn = false;
  float dcX = 0, dcY = 0, low = 0, mid = 0;
  float env[3] = {}, top[3] = {}, loud = 0, spin = 0;  // bass, middle, treble
  uint32_t micAt = 0;

  // ---- microphone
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
    dcX = dcY = low = mid = loud = 0;
    for (int i = 0; i < 3; i++) env[i] = top[i] = 0;
    micAt = millis();
    return micOn = true;
  }
  void listen() {
    int16_t b[256];
    size_t got = 0;
    for (int k = 0; k < 4 && i2s_read(I2S_NUM_0, b, sizeof b, &got, 0) == ESP_OK && got; k++) {
      int n = got / 2;
      float e[3] = {};
      for (int i = 0; i < n; i++) {
        dcY = b[i] - dcX + 0.99f * dcY;  // takes the constant offset out
        dcX = b[i];
        low += (dcY - low) * 0.06f;      // below about 150 Hz
        mid += (dcY - mid) * 0.5f;       // below about 2 kHz
        float part[3] = {low, mid - low, dcY - mid};
        for (int j = 0; j < 3; j++) e[j] += part[j] * part[j];
      }
      if (millis() - micAt < 700) continue;  // it starts with a thump that would count as the loudest for a long time
      float quiet = 400.0f / (1 << sens / 2) * (sens % 2 ? 0.7f : 1), most = 0;
      for (int j = 0; j < 3; j++) {
        float r = sqrtf(e[j] / n);
        top[j] = max(max(top[j] * 0.996f, r), quiet);  // the loudest lately counts as full
        float v = r < quiet * 0.25f ? 0 : r / top[j];
        env[j] = max(v * v, env[j] * 0.88f);
        most = max(most, env[j]);
      }
      loud = most;
    }
  }

  // ---- what each lamp looks like at time t (seconds)
  void effect(float t) {
    float s = 1 - pale / 100.0f;
    for (int i = 0; i < LED_COUNT; i++) {
      Rgb& c = out[i];
      switch (fx) {
        case 0: c = hsv(hue, s, 1); break;
        case 1: c = {255, 190, 120}; break;
        case 2: c = hsv(t * 60 + i * 45, 1, 1); break;
        case 3: { float v = (sinf(t * 1.6f) + 1) / 2; c = hsv(hue, s, 0.05f + v * v * 0.95f); break; }
        case 4: heat[i] += (random(40, 255) - heat[i]) * 0.18f; c = hsv(heat[i] / 9, 1, heat[i] / 255); break;
        case 5: c = hsv(hue, s, powf(0.55f, fmodf(t * 9 - i + 800, 8))); break;
        case 6: spark[i] *= 0.9f; if (random(100) < 3) spark[i] = 1; c = hsv(hue, s * 0.6f, spark[i]); break;
        case 7: { float v = (sinf(t * 2.2f + i * TWO_PI / 8) + 1) / 2; c = hsv(hue + v * 50, s, 0.15f + 0.85f * v * v); break; }
        case 8: { float v = (sinf(t * 1.1f + (i % 4) * TWO_PI / 4) + 1) / 2; c = hsv(v < 0.5f ? hue : hue + 180, s, fabsf(v * 2 - 1)); break; }
        case 9: c = hsv((int)(t * 3) * 137 + i / 2 * 90, 1, fmodf(t * 3, 1) < 0.8f ? 1 : 0.25f); break;
      }
    }
  }
  Rgb moodAt(float p) const {  // p goes round the palette once per whole number
    p = (p - floorf(p)) * 4;
    int i = (int)p & 3;
    float f = p - (int)p;
    return mix(MOODS[mood].c[i], MOODS[mood].c[(i + 1) & 3], f * f * (3 - 2 * f));
  }
  float fade() const {  // the last minute gets darker
    if (!endsAt) return 1;
    return constrain((int32_t)(endsAt - millis()) / 60000.0f, 0.03f, 1.0f);
  }
  void moods(float t) {
    for (int i = 0; i < LED_COUNT; i++) {
      if (mood == MOOD_N - 1) heat[i] += (random(90, 255) - heat[i]) * 0.10f;
      float flicker = mood == MOOD_N - 1 ? heat[i] / 255 : 1;
      out[i] = dimmed(moodAt(t / 40 + i / 16.0f), flicker * fade());
    }
  }
  static bool sos(uint32_t t) {  // ... --- ... in steps of 0.2 s
    static const char* const P = "1010100011101110111000101010000000";
    return P[t / 200 % 34] == '1';
  }
  void dances(float dt) {
    for (int i = 0; i < LED_COUNT; i++) {
      if (dance == 0) out[i] = hsv(125 - i * 17, 1, constrain(loud * 8.5f - i, 0.0f, 1.0f));
      else if (dance == 1) out[i] = hsv(spin + i * 12, 1 - env[2] * 0.4f, 0.04f + 0.96f * env[0]);
      else { static const uint8_t band[] = {0, 0, 0, 1, 1, 1, 2, 2}; int b = band[i]; out[i] = hsv(b == 0 ? 0 : b == 1 ? 110 : 215, 1, env[b]); }
    }
    spin += dt * (20 + 400 * env[0]);
  }

  void render() {
    uint32_t now = millis();
    if (now - frameAt < 25) return;
    float dt = min<uint32_t>(now - frameAt, 100) / 1000.0f, t = now % 3600000 / 1000.0f;
    frameAt = now;
    switch (page) {
      case FLASH: { static const Rgb C[] = {{255, 255, 255}, {255, 170, 80}, {255, 0, 0}, {255, 255, 255}}; bool on = torch != 3 || sos(now); for (auto& c : out) c = on ? C[torch] : Rgb{0, 0, 0}; break; }
      case MOOD: moods(t); break;
      case DANCE: dances(dt); break;
      default: effect(t);
    }
    if (dark && page <= LAMP) for (auto& c : out) c = {0, 0, 0};
    for (int i = 0; i < LED_COUNT; i++) leds::set(i, out[i].r, out[i].g, out[i].b);
    leds::show();
  }

  // ---- pages
  void screen(int level) { screenAt = level; }  // 0 = the owner's setting
  // The main loop sets the backlight between background() and loop(). The setting is borrowed only there, so that nobody can save it.
  void background() override {
    if (!screenAt || screenWas) return;
    screenWas = settings.brightness;
    settings.brightness = screenAt;
  }
  void giveBack() { if (screenWas) { settings.brightness = screenWas; screenWas = 0; } }
  void show(Page p) {
    if (invented) load();
    page = p;
    demo = invented = hidden = false;
    endsAt = 0;
    if (p == FLASH) { screen(torchLevel); leds::setLevel(torchLevel * 255 / 16); }
    else { screen(0); leds::setLevel(bright * 255 / 100); }
    if (p == MOOD) { setTimer(); }
    if (!mic(p == DANCE)) ui::toast("Microphone did not start", col::bad);
    if (p == LAMP) { dark = false; makeWheel(); } else dropWheel();
  }
  void setTimer() { endsAt = MINUTES[minutes] ? max<uint32_t>(1, millis() + MINUTES[minutes] * 60000UL) : 0; }
  void makeWheel() {
    if (wheel) return;
    wheel = new TFT_eSprite(nullptr);
    wheel->setColorDepth(16);
    if (!wheel->createSprite(124, 124)) { delete wheel; wheel = nullptr; return; }
    wheel->fillSprite(col::bg);
    for (int y = 0; y < 124; y++)
      for (int x = 0; x < 124; x++) {
        float dx = x - 61.5f, dy = y - 61.5f, d = sqrtf(dx * dx + dy * dy);
        if (d < 53 || d > 62) continue;
        uint16_t c = to565(hsv(atan2f(dx, -dy) * RAD_TO_DEG, 1, 1));
        float edge = min(d - 53, 62 - d);
        wheel->drawPixel(x, y, edge < 1 ? ui::blend(col::bg, c, edge * 255) : c);
      }
  }
  void dropWheel() {
    if (!wheel) return;
    wheel->deleteSprite();
    delete wheel;
    wheel = nullptr;
  }

  void load() {
    JsonDocument d;
    if (store::load("/light.json", d)) {
      fx = constrain(d["fx"] | 2, 0, FX_N - 1);
      hue = constrain(d["hue"] | 20, 0, 359);
      pale = constrain(d["pale"] | 0, 0, 100);
      bright = constrain(d["br"] | 60, 5, 100);
      mood = constrain(d["mood"] | 0, 0, MOOD_N - 1);
      minutes = constrain(d["min"] | 3, 0, (int)sizeof MINUTES - 1);
      dance = constrain(d["dance"] | 0, 0, 2);
      sens = constrain(d["sens"] | 5, 0, 10);
    }
    dirty = false;
  }
  void save() {
    if (!dirty) return;
    dirty = false;
    JsonDocument d;
    d["fx"] = fx; d["hue"] = hue; d["pale"] = pale; d["br"] = bright; d["mood"] = mood; d["min"] = minutes; d["dance"] = dance; d["sens"] = sens;
    store::save("/light.json", d);
  }
  void enter() override {
    load();
    dark = false;
    menu.clear();
    menu.add("Lamp"); menu.setIcon(Icon::Light);
    menu.add("Flashlight"); menu.setIcon(Icon::Spark);
    menu.add("Mood lamp"); menu.setIcon(Icon::Flame);
    menu.add("Dance to sound"); menu.setIcon(Icon::Music);
    show(MENU);
  }
  void exit() override {
    giveBack();
    show(MENU);
    leds::off();
    leds::setLevel(settings.ledLevel);
    save();
  }
  bool keepAwake() override { return page != MENU && !(page == LAMP && dark); }
  int fps() override { return page == FLASH || page == MOOD ? 12 : 30; }

  void turnLamp(int n) {
    if (field == EFFECT) fx = ((fx + n) % FX_N + FX_N) % FX_N;
    if (field == COLOUR) hue = ((hue + n * 6) % 360 + 360) % 360;
    if (field == PALE) pale = constrain(pale + n * 5, 0, 100);
    if (field == BRIGHT) { bright = constrain(bright + n * 5, 5, 100); leds::setLevel(bright * 255 / 100); }
    dark = false;
  }
  void loop(const Input& in) override {
    giveBack();
    if (in.back) { if (page == MENU) goHome(); else show(MENU); return; }
    if (in.any() && page != MENU && !invented) dirty = true;
    if (micOn && !demo) listen();
    switch (page) {
      case MENU: { int c = menu.handle(in); if (c >= 0) show((Page)(LAMP + c)); break; }
      case LAMP:
        if (in.click) { field = (field + 1) % 4; if (!FX[fx].hue && (field == COLOUR || field == PALE)) field = BRIGHT; sfx::tick(); }
        if (in.turn) { turnLamp(in.turn); sfx::tick(); }
        if (in.hold) dark = !dark;
        break;
      case FLASH:
        if (in.turn) { torchLevel = constrain(torchLevel + in.turn, 1, 16); screen(torchLevel); leds::setLevel(torchLevel * 255 / 16); }
        if (in.click) { torch = (torch + 1) % 4; sfx::tick(); }
        break;
      case MOOD:
        if (hidden && in.any()) { hidden = false; screen(0); break; }  // the first touch only brings the screen back
        if (in.turn) { minutes = constrain(minutes + in.turn, 0, (int)sizeof MINUTES - 1); setTimer(); sfx::tick(); }
        if (in.click) { mood = (mood + 1) % MOOD_N; sfx::tick(); }
        if (in.hold) { hidden = true; screen(1); }
        if (endsAt && (int32_t)(millis() - endsAt) >= 0) { show(MENU); dark = true; ui::toast("Mood lamp finished", color); }
        break;
      case DANCE:
        if (in.turn) { sens = constrain(sens + in.turn, 0, 10); sfx::tick(); }
        if (in.click) { dance = (dance + 1) % 3; sfx::tick(); }
        break;
    }
    if (in.any() && page == MENU) dark = false;
    if (!demo) render();
  }

  // ---- drawing
  void ring(TFT_eSprite& g, int cx, int cy, int r, int size, float level = 1) {  // the real ring, small
    g.drawCircle(cx, cy, r, col::panel2);
    for (int i = 0; i < LED_COUNT; i++) {
      float a = i * TWO_PI / LED_COUNT;
      int x = cx + lroundf(sinf(a) * r), y = cy - lroundf(cosf(a) * r);
      uint8_t most = max(out[i].r, max(out[i].g, out[i].b));
      uint16_t c = to565(dimmed(out[i], level));
      g.fillCircle(x, y, size + 4, ui::blend(col::bg, c, 35));
      g.fillCircle(x, y, size + 2, ui::blend(col::bg, c, 80));
      g.fillSmoothCircle(x, y, size, most > 12 ? ui::blend(col::panel2, c, min(255, 60 + most)) : col::panel2);
    }
  }
  void row(TFT_eSprite& g, int i, const char* name, const String& value, float v01 = -1, uint16_t c = col::text) {
    const int x = 146, w = 166, y = 28 + i * 31;
    bool on = field == i;
    uint16_t bg = on ? ui::blend(col::panel, color, 60) : col::panel;
    g.fillRoundRect(x, y, w, 28, 6, bg);
    if (on) g.fillRoundRect(x, y, 4, 28, 2, color);
    ui::text(g, name, x + 12, y + (v01 >= 0 ? 3 : 6), on ? col::text : col::dim);
    ui::text(g, value, x + w - 10, y + (v01 >= 0 ? 3 : 6), c, 1, ui::R);
    if (v01 >= 0) { g.fillRoundRect(x + 12, y + 21, w - 22, 3, 1, col::line); g.fillRoundRect(x + 12, y + 21, max(3, (int)((w - 22) * v01)), 3, 1, on ? color : col::dim); }
  }
  void drawLamp(TFT_eSprite& g) {
    ui::header(g, "Lamp", color);
    const int cx = 72, cy = 88;
    bool hued = FX[fx].hue;
    if (wheel && hued && (field == COLOUR || field == PALE)) {
      wheel->pushToSprite(&g, cx - 62, cy - 62);
      float a = hue * DEG_TO_RAD;
      int x = cx + lroundf(sinf(a) * 57), y = cy - lroundf(cosf(a) * 57);
      g.fillSmoothCircle(x, y, 7, col::text);
      g.fillSmoothCircle(x, y, 5, to565(hsv(hue, 1, 1)));
      ring(g, cx, cy, 34, 6, 0.4f + 0.6f * bright / 100);
      g.fillSmoothCircle(cx, cy, 13, to565(hsv(hue, 1 - pale / 100.0f, 1)));
    } else ring(g, cx, cy, 45, 9, 0.4f + 0.6f * bright / 100);
    if (dark) ui::text(g, "Off", cx, cy - 8, col::dim, 1, ui::C);
    row(g, 0, "Effect", FX[fx].name);
    if (hued) {
      row(g, 1, "Color", HUES[(hue + 12) / 30 % 12], -1, to565(hsv(hue, 0.85f, 1)));
      row(g, 2, "Paler", String(pale) + "%", pale / 100.0f);
    } else {
      row(g, 1, "Color", "by itself", -1, col::dim);
      row(g, 2, "Paler", "-", -1, col::dim);
    }
    row(g, 3, "Brightness", String(bright) + "%", bright / 100.0f);
    ui::footer(g, "Change", "Next setting", "Back", dark ? "On" : "Off");
  }
  void drawFlash(TFT_eSprite& g) {
    uint16_t c = to565(out[0]);
    g.fillSprite(c);
    bool lit = out[0].r > 100;
    uint16_t ink = !lit ? col::dim : torch == 2 ? rgb(110, 0, 0) : torch == 1 ? rgb(130, 78, 28) : rgb(125, 125, 125);
    ui::text(g, String(TORCH[torch]) + "  " + String(torchLevel * 100 / 16) + "%", SCREEN_W / 2, 134, ink, 1, ui::C);
    ui::text(g, "Turn: brighter    Press: color, SOS    Side: back", SCREEN_W / 2, 153, ink, 1, ui::C);
  }
  void drawMood(TFT_eSprite& g) {
    if (hidden) { g.fillSprite(TFT_BLACK); return; }
    float t = millis() % 3600000 / 1000.0f, f = demo ? 1 : fade();
    for (int y = 0; y < SCREEN_H; y += 5) g.fillRect(0, y, SCREEN_W, 5, to565(dimmed(moodAt(t / 40 + y / 340.0f), f * 0.75f)));
    ui::text(g, MOODS[mood].name, 14, 12, col::text, 3);
    ui::text(g, endsAt ? "fades out in" : "stays on", SCREEN_W / 2, 56, col::text, 1, ui::C);
    if (endsAt) {
      int s = max<int32_t>(0, endsAt - millis() + 999) / 1000;
      char b[12];
      snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60);
      ui::text(g, b, SCREEN_W / 2, 76, col::text, 4, ui::C);
    } else ui::text(g, "Turn for a timer", SCREEN_W / 2, 84, col::text, 3, ui::C);
    ui::footer(g, "Timer", "Colors", "Back", "Screen dark");
  }
  void drawDance(TFT_eSprite& g) {
    ui::header(g, "Dance to sound", color);
    ring(g, 72, 88, 45, 9);
    ui::text(g, DANCES[dance], 150, 34, col::text, 2);
    static const char* const N[] = {"Bass", "Middle", "Treble"};
    static const uint16_t C[] = {rgb(248, 80, 80), rgb(74, 222, 128), rgb(70, 150, 255)};
    for (int i = 0; i < 3; i++) {
      ui::text(g, N[i], 150, 56 + i * 19, col::dim);
      ui::bar(g, 206, 60 + i * 19, 102, 9, env[i], C[i]);
    }
    ui::text(g, "Sensitivity", 150, 122, col::dim);
    for (int i = 0; i < 10; i++) g.fillRoundRect(228 + i * 8, 125, 6, 10, 1, i < sens ? color : col::panel2);
    ui::footer(g, "Sensitivity", "Next style");
  }
  void draw(TFT_eSprite& g) override {
    switch (page) {
      case MENU:
        menu.setValue(0, dark ? String("off") : String(FX[fx].name) + ", " + String(bright) + "%");
        menu.setValue(1, "ring and screen");
        menu.setValue(2, String(MOODS[mood].name) + (MINUTES[minutes] ? ", " + String(MINUTES[minutes]) + " min" : String()));
        menu.setValue(3, DANCES[dance]);
        ui::header(g, title, color);
        menu.draw(g, color);
        ui::footer(g, "Choose", "Open");
        break;
      case LAMP: drawLamp(g); break;
      case FLASH: drawFlash(g); break;
      case MOOD: drawMood(g); break;
      case DANCE: drawDance(g); break;
    }
  }

  // ---- commands
  static int find(const String& s, const char* const* names, int n) {
    for (int i = 0; i < n; i++) if (s.length() && String(names[i]).substring(0, s.length()).equalsIgnoreCase(s)) return i;
    return -1;
  }
  void state() {
    static const char* const P[] = {"menu", "lamp", "flashlight", "mood", "dance"};
    JsonDocument d;
    d["open"] = isOpen(this); d["page"] = P[page]; d["effect"] = FX[fx].name; d["hue"] = hue; d["pale"] = pale; d["brightness"] = bright; d["off"] = dark;
    if (page == MOOD) { d["mood"] = MOODS[mood].name; d["left"] = endsAt ? (int32_t)(endsAt - millis()) / 1000 : 0; }
    if (page == DANCE) { d["style"] = DANCES[dance]; d["bass"] = env[0]; d["middle"] = env[1]; d["treble"] = env[2]; }
    for (auto& c : out) { char b[8]; snprintf(b, sizeof b, "#%02x%02x%02x", c.r, c.g, c.b); d["ring"].add(b); }
    cmd::reply(d);
  }
  bool command(const String& verb, const String& args) override {
    if (verb == "state") { state(); return true; }
    static const char* const VERBS[] = {"fx", "colour", "color", "pale", "brightness", "off", "on", "flash", "mood", "dance", "demo"};
    bool known = false;
    for (auto v : VERBS) known |= verb == v;
    if (!known) return false;
    if (!isOpen(this)) { cmd::error("open lamp first"); return true; }
    int sp = args.indexOf(' ');
    String a = sp < 0 ? args : args.substring(0, sp), b = sp < 0 ? String() : args.substring(sp + 1);
    if (verb == "demo") { showDemo(args.toInt()); return true; }
    if (invented) show(MENU);  // the real settings first, or they would undo this command
    if (verb == "off") { if (page != LAMP) show(MENU); dark = true; cmd::ok(); return true; }
    if (verb == "flash") {
      int t = find(a, TORCH, 4);
      if (t < 0 && a.length()) { cmd::error("flash white, warm, red or sos, then a level from 1 to 16"); return true; }
      torch = max(0, t);
      if (b.length()) torchLevel = constrain((int)b.toInt(), 1, 16);
      show(FLASH);
    } else if (verb == "mood") {
      int m = -1;
      for (int i = 0; i < MOOD_N; i++) if (a.equalsIgnoreCase(MOODS[i].name)) m = i;
      if (m < 0) { cmd::error("mood sunset, ocean, forest, aurora, lavender or candle, then minutes (0 = no timer)"); return true; }
      mood = m;
      show(MOOD);
      if (b.length()) { int n = constrain((int)b.toInt(), 0, 600); endsAt = n ? millis() + n * 60000UL : 0; }
    } else if (verb == "dance") {
      int s = find(a, DANCES, 3);
      if (s < 0 && a.length()) { cmd::error("dance level, beat or bass"); return true; }
      if (s >= 0) dance = s;
      show(DANCE);
    } else {
      if (page != LAMP) show(LAMP);
      dark = false;
      if (verb == "fx") {
        int f = -1;
        String want = args;
        want.toLowerCase();
        want.replace("colour", "color");
        for (int i = 0; i < FX_N; i++) if (want.equalsIgnoreCase(FX[i].name)) f = i;
        if (f < 0) { String s; for (auto& e : FX) s += String(s.length() ? ", " : "") + e.name; cmd::error("unknown effect, use one of: " + s); return true; }
        fx = f;
        field = EFFECT;
      }
      if (verb == "colour" || verb == "color") {
        if (a.startsWith("#") && a.length() == 7) {
          uint32_t v = strtoul(a.c_str() + 1, nullptr, 16);
          float r = v >> 16 & 255, gr = v >> 8 & 255, bl = v & 255, hi = max(r, max(gr, bl)), lo = min(r, min(gr, bl)), k = hi - lo;
          if (k > 0) hue = (int)(60 * (hi == r ? (gr - bl) / k : hi == gr ? 2 + (bl - r) / k : 4 + (r - gr) / k) + 360) % 360;
          pale = hi > 0 ? 100 - (int)(100 * k / hi) : 100;
        } else if (a.length() && isdigit(a[0])) hue = a.toInt() % 360;
        else { cmd::error("color 0 to 359 around the wheel, or #rrggbb"); return true; }
        if (!FX[fx].hue) fx = 0;
        field = COLOUR;
      }
      if (verb == "pale") pale = constrain((int)a.toInt(), 0, 100);
      if (verb == "brightness") { bright = constrain((int)a.toInt(), 5, 100); field = BRIGHT; leds::setLevel(bright * 255 / 100); }
    }
    dirty = true;
    cmd::ok();
    return true;
  }
  void showDemo(int n) {
    save();
    if (n == 1) { show(LAMP); field = COLOUR; fx = 7; hue = 285; pale = 0; bright = 80; }
    else if (n == 2) { show(LAMP); field = EFFECT; fx = 2; bright = 80; }
    else if (n == 3) { show(MOOD); mood = 0; endsAt = millis() + 754000; }
    else if (n == 4) { show(DANCE); demo = true; dance = 0; env[0] = 0.86f; env[1] = 0.6f; env[2] = 0.35f; loud = 0.72f; dances(0); }
    else { show(FLASH); n = 5; torch = 0; }
    leds::setLevel(n == 5 ? torchLevel * 255 / 16 : 200);
    invented = true;
    JsonDocument d;
    d["ok"] = true;
    d["pages"] = 5;
    cmd::reply(d);
  }
  const char* help() override { return "state | fx <name> | color <0-359 or #rrggbb> | pale <0-100> | brightness <5-100> | on | off | flash [white|warm|red|sos] [1-16] | mood <sunset|ocean|forest|aurora|lavender|candle> [minutes] | dance [level|beat|bass]"; }
};
}  // namespace
App* lightApp() { static LightApp a; return &a; }
