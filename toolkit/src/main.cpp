// T-Kit: the app switcher and the main loop.
#include <LittleFS.h>
#include <esp_task_wdt.h>
#include <esp_ota_ops.h>
#include "apps.h"
#include "core_internal.h"
#include "guest.h"
#include "room_core.h"

SET_LOOP_TASK_STACK_SIZE(24 * 1024);  // scripts run in the main loop

std::vector<App*> apps;
static App* current = nullptr;  // nullptr = home screen
static App* wanted = nullptr;
static bool switching = false;
static bool screenOff = false;
bool screenDark() { return screenOff; }
static float fpsNow = 0;

// Darker at night, if that is wanted. In Settings it shows what is being set
static uint8_t brightNow() {
  static room::Dusk dusk;
  if (!settings.dim || (current && !strcmp(current->id, "settings"))) return settings.brightness;
  int hour = -1;
  if (net::timeValid()) { const time_t t = time(nullptr); struct tm m; localtime_r(&t, &m); hour = m.tm_hour; }
  return dusk.feed(roomLux(), hour) ? max(1, settings.brightness / 4) : settings.brightness;
}

void goHome() { wanted = nullptr; switching = true; }
bool isOpen(const App* a) { return current == a; }
App* currentApp() { return current; }
float currentFps() { return fpsNow; }
App* findApp(const String& id) {
  for (App* a : apps) if (id == a->id) return a;
  for (App* a : scripts::all()) if (id == a->id) return a;
  return nullptr;
}
void openApp(const char* id) {
  if (App* a = findApp(id)) { wanted = a; switching = true; }
}

static void shelve(Shelf s, std::initializer_list<App*> list) {
  for (App* a : list) { a->shelf = s; apps.push_back(a); }
}

static void bootScreen(float part) {
  static bool first = true;
  canvas.fillSprite(col::bg);
  ui::splash(canvas, part);
  pushCanvas(first);
  first = false;
}

void setup() {
  const bool good = peekBoot();
  coreBegin();
  cabled::takeBack();
  shelve(SIGNALS, {rfApp(), sensorsApp(), wifiApp(), bleApp(), irApp(), nfcApp()});
  shelve(CONNECT, {guestApp(), extenderApp(), claudeApp(), linkApp(), smartApp(), createApp(), knobApp()});
  shelve(TOOLS, {todayApp(), roomApp(), soundApp(), clockApp(), batteryApp(), settingsApp()});
  shelve(PLAY, {radioApp(), lightApp(), gameApp(), prankApp()});
  scripts::begin();
  for (int i = 0; i < LED_COUNT; i++) {  // the bar on the screen and the ring fill together
    bootScreen((i + 1.0f) / LED_COUNT);
    leds::hsv(i, i * 45, 255, 255);
    leds::show();
    delay(30);
  }
  sfx::tone(660, 70, 0.5f);
  sfx::tone(990, 110, 0.5f);
  remote::begin();
  for (const char* f : {"/flyover.json", "/place.json"}) if (LittleFS.exists(f)) LittleFS.remove(f);  // 2.2 had an app that kept a rough place there
  if (!good) roomPeekFailed();
  home::enter();
  Serial.print("!{\"event\":\"boot\"}\n");  // a PC waiting for an answer from before the restart can stop waiting
}

// A firmware that came over Wi-Fi or the cable has to prove itself for 20 seconds, else the old one starts again.
static void approve() {
  static bool done = false;
  if (done || millis() < 20000) return;
  done = true;
  esp_ota_img_states_t st;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) esp_ota_mark_app_valid_cancel_rollback();
}

static void updateScreen(int percent, const char* say) {
  canvas.fillSprite(col::bg);
  ui::header(canvas, "Updating", col::good);
  ui::gauge(canvas, SCREEN_W / 2, 88, 52, 10, percent / 100.0f, col::good, String(percent), "%");
  ui::text(canvas, percent < 100 ? say : "Restarting", SCREEN_W / 2, 148, col::dim, 1, ui::C);
  pushCanvas();
}

void loop() {
  static bool watched = false;
  if (!watched) { watched = true; esp_task_wdt_init(25, true); esp_task_wdt_add(nullptr); }  // stuck for 25 s: restart
  esp_task_wdt_reset();
  static uint32_t lastFrame = 0, lastPower = 0, fpsAt = 0;
  static int frames = 0;
  static bool repaint = true;
  usbPoll();
  net::poll();
  remote::poll();
  guest::poll();
  approve();
  if (remote::updating() >= 0) {
    if (screenOff) { screenOff = false; }
    setBacklight(settings.brightness);
    updateScreen(remote::updating(), "Keep it switched on");
    delay(50);
    return;
  }
  static int drawn = -1;
  const int part = cabled::updating();
  if (part < 0) drawn = -1;
  else {  // the same over the cable. Each picture takes the time of a piece, so there is only one for each percent
    noteActivity();
    screenOff = false;
    if (part != drawn) { drawn = part; leds::off(); setBacklight(settings.brightness); updateScreen(part, "Leave the cable in"); }
    delay(1);
    return;
  }
  bool backHeld = false;
  Input in = readInput(backHeld);
  uint32_t now = millis();

  if (now - lastPower > 2000) { lastPower = now; powerPoll(); }

  // sleep: dim, then screen off on USB or deep sleep on battery
  bool awake = current && current->keepAwake();
  uint32_t limit = settings.sleepMin * 60000UL;
  if (awake) noteActivity();
  bool busy = remote::active() || guest::on();
  for (App* a : apps) { a->background(); busy |= a->busy(); }
  if (limit && idleMs() > limit) {
    if (!power.usb && !busy) {
      sleepNow();
    }
    if (!screenOff) { screenOff = true; setBacklight(0); leds::off(); }
  } else if (limit && idleMs() > limit - 15000) {
    setBacklight(1);
  } else {
    if (screenOff) { screenOff = false; repaint = true; in = Input(); swallowPress(); }  // the press that wakes the screen does nothing else
    setBacklight(brightNow());
  }

  if (backHeld) goHome();
  else if (current) current->loop(in);
  else home::loop(in);

  if (switching) {
    switching = false;
    if (wanted != current) {
      if (current) current->exit();
      bus::deselect();
      leds::off();
      if (current) home::select(current);
      current = wanted;
      if (current) prankStepAside(current->id);
      if (current) current->enter();
      else home::enter();
      lastFrame = 0;
    }
  }

  static bool flip = settings.flip;
  if (flip != settings.flip) { flip = settings.flip; repaint = true; }
  int fps = current ? constrain(current->fps(), 1, 40) : 30;
  // A dark screen is still drawn now and then, for a phone that is looking at it.
  if (now - lastFrame >= (screenOff ? (remote::active() || cmd::listening() ? 500u : 5000u) : 1000u / fps)) {
    lastFrame = now;
    canvas.fillSprite(col::bg);
    if (current) current->draw(canvas);
    else home::draw(canvas);
    ui::drawToast(canvas);
    if (!screenOff) { pushCanvas(repaint); repaint = false; }
    frames++;
  }
  if (now - fpsAt > 1000) { fpsNow = frames * 1000.0f / (now - fpsAt); frames = 0; fpsAt = now; }
  delay(1);
}
