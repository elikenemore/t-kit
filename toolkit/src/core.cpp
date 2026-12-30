// Core services: power, screen, input, LEDs, sound, storage and settings.
#include "core.h"
#include <Adafruit_NeoPixel.h>
#include <LittleFS.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <WiFi.h>
#include <driver/i2s.h>
#include <driver/rtc_io.h>
#include <esp_private/esp_clk.h>
#include <esp_sleep.h>
#include <esp_task_wdt.h>
#include <time.h>
#define XPOWERS_CHIP_BQ25896
#include <XPowersLib.h>
#include "apps.h"
#include "core_internal.h"

TFT_eSPI tft;
TFT_eSprite canvas(&tft);
Settings settings;
Power power;

// ================================================================ buses
namespace bus {
SPIClass& spi() { return tft.getSPIinstance(); }
void deselect() {
  for (int p : {PIN_LCD_CS, PIN_SD_CS, PIN_CC_CS}) digitalWrite(p, HIGH);
}
}  // namespace bus

// ================================================================ backlight (AW9364)
// The driver steps down one of 16 levels on every pulse and wraps back to full.
static uint8_t blLevel = 0;
void setBacklight(uint8_t level) {
  level = min<uint8_t>(level, 16);
  if (level == blLevel) return;
  if (level == 0) {
    digitalWrite(PIN_LCD_BL, LOW);
    delay(3);
    blLevel = 0;
    return;
  }
  if (blLevel == 0) {
    digitalWrite(PIN_LCD_BL, HIGH);
    delayMicroseconds(40);
    blLevel = 16;
  }
  int pulses = (blLevel - level + 16) % 16;
  noInterrupts();
  for (int i = 0; i < pulses; i++) {
    digitalWrite(PIN_LCD_BL, LOW);
    delayMicroseconds(1);
    digitalWrite(PIN_LCD_BL, HIGH);
    delayMicroseconds(1);
  }
  interrupts();
  blLevel = level;
}

// ================================================================ screen
// The picture goes out in 10 bands, and only those that changed. A still screen leaves the bus to the radio.
void pushCanvas(bool all) {
  constexpr int H = 17, BANDS = SCREEN_H / H;
  static uint32_t sums[BANDS];
  const uint32_t* px = (const uint32_t*)canvas.getPointer();
  if (!px) return;
  bus::deselect();
  for (int b = 0; b < BANDS; b++) {
    uint32_t sum = 2166136261u;
    for (int i = 0; i < SCREEN_W * H / 2; i++) sum = (sum ^ *px++) * 16777619u;
    if (!all && sum == sums[b]) continue;
    sums[b] = sum;
    canvas.pushSprite(0, b * H, 0, b * H, SCREEN_W, H);
  }
  bus::deselect();
}

// ================================================================ input
static volatile int32_t encRaw = 0;
static volatile uint8_t encPrev = 0;
static int32_t encSeen = 0;
static Input injected;
static uint32_t lastActivity = 0;

static void IRAM_ATTR onKnob() {
  static const int8_t steps[16] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};
  uint8_t cur = (digitalRead(PIN_KNOB_A) << 1) | digitalRead(PIN_KNOB_B);
  encRaw += steps[(encPrev << 2) | cur];
  encPrev = cur;
}

struct Button {
  uint8_t pin;
  bool down = false, held = false;  // held: nothing more comes from this press
  uint32_t since = 0;
  // 0 nothing, 1 short press, 2 hold
  int poll() {
    bool now = digitalRead(pin) == LOW;
    uint32_t t = millis();
    if (now != down && t - since > 15) {
      down = now;
      since = t;
      if (down) { held = false; noteActivity(); return 0; }
      return held ? 0 : 1;
    }
    if (down && !held && t - since > 600) { held = true; return 2; }
    return 0;
  }
};
static Button knobKey{PIN_KNOB_KEY}, sideKey{PIN_SIDE_KEY};
void swallowPress() { for (Button* b : {&knobKey, &sideKey}) if (b->down) b->held = true; }

void noteActivity() { lastActivity = millis(); }
uint32_t idleMs() { return millis() - lastActivity; }
void injectInput(const Input& in) {
  injected.turn += in.turn;
  injected.click |= in.click;
  injected.hold |= in.hold;
  injected.back |= in.back;
}

Input readInput(bool& backHeld) {
  Input in = injected;
  injected = Input();
  int32_t raw = encRaw;
  int32_t d = (raw - encSeen) / 2;  // two edges per click of the knob
  encSeen += d * 2;
  in.turn += d;
  int k = knobKey.poll();
  in.click |= k == 1;
  in.hold |= k == 2;
  int s = sideKey.poll();
  in.back |= s == 1;
  backHeld = s == 2;
  if (in.any() || backHeld) noteActivity();
  return in;
}

// ================================================================ LEDs
static Adafruit_NeoPixel strip(LED_COUNT, PIN_LEDS, NEO_GRB + NEO_KHZ800);
static uint8_t ledScale = 60;
namespace leds {
void set(int i, uint8_t r, uint8_t g, uint8_t b) {
  auto s = [](uint8_t v) -> uint8_t { return (uint16_t)v * ledScale / 255; };
  if (i >= 0 && i < LED_COUNT) strip.setPixelColor(i, s(r), s(g), s(b));
}
void fill(uint8_t r, uint8_t g, uint8_t b) {
  for (int i = 0; i < LED_COUNT; i++) set(i, r, g, b);
}
void fill565(uint16_t c, uint8_t k) {
  fill(((c >> 11) << 3) * k / 255, (((c >> 5) & 63) << 2) * k / 255, ((c & 31) << 3) * k / 255);
}
void hsv(int i, uint16_t hue, uint8_t sat, uint8_t val) {
  uint32_t c = Adafruit_NeoPixel::ColorHSV((uint32_t)(hue % 360) * 65536 / 360, sat, val);
  set(i, c >> 16, c >> 8, c);
}
void show() { strip.show(); }
void off() { strip.clear(); strip.show(); }
void setLevel(uint8_t l) { ledScale = l; }
}  // namespace leds

// ================================================================ sound
struct Note { float hz; uint16_t ms; float vol; };
static QueueHandle_t noteQ;
static volatile bool sfxTaken = false, sfxIdle = true, sfxDrop = false;

static void soundTask(void*) {
  static int16_t buf[128];
  Note n;
  for (;;) {
    sfxIdle = true;
    if (xQueueReceive(noteQ, &n, portMAX_DELAY) != pdTRUE) continue;
    if (sfxTaken) continue;
    sfxIdle = false;
    int total = n.ms * sfx::RATE / 1000, done = 0;
    float ph = 0, step = TWO_PI * n.hz / sfx::RATE, amp = 24000 * sfx::gain() * n.vol;
    int ramp = min(total / 4 + 1, 80);  // soft start and end, no pops
    while (done < total && !sfxTaken && !sfxDrop) {
      int c = min(128, total - done);
      for (int i = 0; i < c; i++, done++) {
        float e = min(1.0f, min(done, total - done) / (float)ramp);
        buf[i] = n.hz > 0 ? (int16_t)(sinf(ph) * amp * e) : 0;
        ph += step;
        if (ph > TWO_PI) ph -= TWO_PI;
      }
      size_t w;
      i2s_write(I2S_NUM_1, buf, c * 2, &w, portMAX_DELAY);
    }
    sfxDrop = false;
  }
}

static void soundBegin() {
  i2s_config_t c = {};
  c.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  c.sample_rate = sfx::RATE;
  c.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  c.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
  c.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  c.dma_buf_count = 6;
  c.dma_buf_len = 128;
  c.tx_desc_auto_clear = true;  // silence when nothing is playing
  i2s_driver_install(I2S_NUM_1, &c, 0, nullptr);
  i2s_pin_config_t p = {};
  p.mck_io_num = I2S_PIN_NO_CHANGE;
  p.bck_io_num = PIN_SPK_BCLK;
  p.ws_io_num = PIN_SPK_LRCLK;
  p.data_out_num = PIN_SPK_DIN;
  p.data_in_num = I2S_PIN_NO_CHANGE;
  i2s_set_pin(I2S_NUM_1, &p);
  i2s_zero_dma_buffer(I2S_NUM_1);
  noteQ = xQueueCreate(64, sizeof(Note));
  xTaskCreatePinnedToCore(soundTask, "sfx", 3072, nullptr, 5, nullptr, 0);
}

namespace mic {
bool start(int buffers, int samples) {
  i2s_config_t c = {};
  c.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX | I2S_MODE_PDM);
  c.sample_rate = 16000;
  c.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  c.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
  c.communication_format = I2S_COMM_FORMAT_STAND_PCM_SHORT;
  c.dma_buf_count = buffers;
  c.dma_buf_len = samples;
  if (i2s_driver_install(I2S_NUM_0, &c, 0, nullptr) != ESP_OK) return false;
  i2s_pin_config_t p = {};
  p.mck_io_num = p.bck_io_num = p.data_out_num = I2S_PIN_NO_CHANGE;
  p.ws_io_num = PIN_MIC_CLK;
  p.data_in_num = PIN_MIC_DATA;
  if (i2s_set_pin(I2S_NUM_0, &p) == ESP_OK) return true;
  i2s_driver_uninstall(I2S_NUM_0);
  return false;
}
void stop() { i2s_driver_uninstall(I2S_NUM_0); }
}  // namespace mic

namespace sfx {
float gain() { float v = settings.volume / 10.0f; return v * v; }
void tone(float hz, int ms, float vol) {
  if (sfxTaken || settings.volume == 0) return;
  Note n{hz, (uint16_t)ms, vol};
  xQueueSend(noteQ, &n, 0);
}
void tick() { if (settings.clicks && !busy()) tone(1900, 6, 0.35f); }
void ok() { tone(880, 60, 0.6f); tone(1318, 90, 0.6f); }
void err() { tone(330, 90, 0.7f); tone(220, 140, 0.7f); }
void stop() { xQueueReset(noteQ); if (!sfxIdle) sfxDrop = true; }
bool busy() { return !sfxIdle || uxQueueMessagesWaiting(noteQ); }
void takeover(bool on) {
  sfxTaken = on;
  if (on) {
    xQueueReset(noteQ);
    for (int i = 0; i < 50 && !sfxIdle; i++) delay(2);
  } else {
    i2s_zero_dma_buffer(I2S_NUM_1);
  }
}
}  // namespace sfx

// ================================================================ settings
static void applySettings() {
  leds::setLevel(settings.ledLevel);
  tft.setRotation(settings.flip ? 1 : 3);
  setenv("TZ", settings.tz.c_str(), 1);
  tzset();
}

static void loadSettings() {
  Preferences p;
  if (!p.begin("tkit", true)) return;
  settings.brightness = constrain(p.getUChar("bright", settings.brightness), 1, 16);
  settings.ledLevel = p.getUChar("leds", settings.ledLevel);
  settings.volume = min<uint8_t>(p.getUChar("vol", settings.volume), 10);
  settings.sleepMin = p.getUChar("sleep", settings.sleepMin);
  settings.flip = p.getBool("flip", settings.flip);
  settings.clicks = p.getBool("clicks", settings.clicks);
  settings.dim = p.getBool("dim", settings.dim);
  settings.ssid = p.getString("ssid", "");
  settings.pass = p.getString("pass", "");
  settings.user = p.getString("user", "");
  settings.tz = p.getString("tz", settings.tz);
  p.end();
}

void saveSettings() {
  Preferences p;
  if (p.begin("tkit", false)) {
    p.putUChar("bright", settings.brightness);
    p.putUChar("leds", settings.ledLevel);
    p.putUChar("vol", settings.volume);
    p.putUChar("sleep", settings.sleepMin);
    p.putBool("flip", settings.flip);
    p.putBool("clicks", settings.clicks);
    p.putBool("dim", settings.dim);
    p.putString("ssid", settings.ssid);
    p.putString("pass", settings.pass);
    p.putString("user", settings.user);
    p.putString("tz", settings.tz);
    p.end();
  }
  applySettings();
}

// ================================================================ battery
static XPowersPPM pmu;
static bool pmuOk = false;
constexpr uint8_t GAUGE = 0x55;

static bool gauge16(uint8_t reg, uint16_t& out) {
  Wire.beginTransmission(GAUGE);
  Wire.write(reg);
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom((int)GAUGE, 2) != 2) return false;
  out = Wire.read();
  out |= Wire.read() << 8;
  return true;
}

static void powerBegin() {
  pmuOk = pmu.init(Wire, PIN_I2C_SDA, PIN_I2C_SCL, 0x6B);  // also turns the watchdog off
  if (!pmuOk) return;
  // The chip starts at 2 A. This 1300 mAh cell must stay under 600 mA.
  pmu.setChargerConstantCurr(512);
  pmu.setPrechargeCurr(128);
  pmu.setTerminationCurr(128);
  pmu.setChargeTargetVoltage(4208);
  pmu.setSysPowerDownVoltage(3300);
  pmu.enableMeasure();
  pmu.enableCharge();
}

// A plug that is pulled in the middle of a word can leave a chip holding the data wire down. Then nobody on it is heard any more,
// the battery chip too. A few ticks of the clock let it finish the word.
static void freeWires() {
  if (digitalRead(PIN_I2C_SDA) == HIGH) return;  // they are free
  Wire.end();
  pinMode(PIN_I2C_SDA, INPUT_PULLUP);
  pinMode(PIN_I2C_SCL, OUTPUT_OPEN_DRAIN);
  for (int i = 0; i < 9 && digitalRead(PIN_I2C_SDA) == LOW; i++) {
    digitalWrite(PIN_I2C_SCL, LOW);
    delayMicroseconds(6);
    digitalWrite(PIN_I2C_SCL, HIGH);
    delayMicroseconds(6);
  }
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 100000);
  Wire.setTimeOut(20);
}

void powerPoll() {
  static uint32_t silent = 0;
  Power p;
  uint16_t v;
  p.ok = gauge16(0x2C, v) && v <= 100;
  silent = p.ok ? 0 : silent + 1;
  if (silent && silent % 3 == 0) freeWires();
  if (silent && silent < 4 && power.ok) return;  // one missed answer is no reason to show an empty battery: the last values stay for 8 s
  if (p.ok) {
    p.percent = v;
    if (gauge16(0x08, v)) p.mv = v;
    if (gauge16(0x0C, v)) p.ma = (int16_t)v;
    if (gauge16(0x06, v)) p.tempC = v / 10.0f - 273.15f;
    if (gauge16(0x10, v)) p.leftMah = v;
    if (gauge16(0x12, v)) p.fullMah = v;
    if (gauge16(0x3C, v)) p.designMah = v;
    if (gauge16(0x2A, v) && v < 5000) p.cycles = v;
  }
  if (pmuOk) {
    p.usb = pmu.isVbusIn();
    p.vbusMv = p.usb ? pmu.getVbusVoltage() : 0;
    p.vsysMv = pmu.getSystemVoltage();
    auto s = pmu.chargeStatus();
    p.charging = s == XPowersPPM::CHARGE_STATE_PRE_CHARGE || s == XPowersPPM::CHARGE_STATE_FAST_CHARGE;
    p.full = s == XPowersPPM::CHARGE_STATE_DONE;
  }
  power = p;
}

int chargeLimitMa() { return pmuOk ? pmu.getChargerConstantCurr() : -1; }

static void radiosOff() {
  if (bt::on()) NimBLEDevice::deinit(true);
  WiFi.mode(WIFI_OFF);  // says goodbye to the access point and to phones on the hotspot
}

static void quiet() {
  leds::off();
  setBacklight(0);
  digitalWrite(PIN_NFC_RST, LOW);
  bus::deselect();
}

void closeApps() {
  static bool told = false;  // switching off falls back to sleep
  if (told) return;
  told = true;
  if (currentApp()) currentApp()->exit();
  for (App* a : apps) a->sleeping();
}

// In deep sleep it can wake for a moment, with a dark screen, only to let Room read its sensors (see peekBoot)
RTC_DATA_ATTR static uint32_t wakeAt = 0, peekS = 0;  // when it really has to wake, on the clock that goes on, and every how many seconds it peeks. 0 = not
RTC_NOINIT_ATTR static uint32_t peekMark;             // still set after a restart: the peek did not end well
constexpr uint32_t PEEKING = 0x5065656B;
static uint32_t sleepClockS() { return esp_clk_rtc_time() / 1000000; }
static void down();

static uint32_t wakeS = 0;
void wakeWithin(uint32_t s) {
  wakeS = s;
  if (s) esp_sleep_enable_timer_wakeup(s * 1000000ULL); else esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
}
void sleepNow(uint32_t wakeAfterS) {
  closeApps();
  radiosOff();
  quiet();
  while (digitalRead(PIN_SIDE_KEY) == LOW) { delay(10); esp_task_wdt_reset(); }  // or it wakes at once. Something may lean on it for hours
  const uint32_t first = !wakeS || (wakeAfterS && wakeAfterS < wakeS) ? wakeAfterS : wakeS;
  wakeAt = first ? sleepClockS() + first : 0;
  peekS = power.ok && power.percent <= 5 && !power.usb ? 0 : roomPeekEvery();
  down();
}
static void down() {
  digitalWrite(PIN_POWER_EN, LOW);
  esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);  // or the pull-up is lost and the pin floats
  rtc_gpio_pullup_en((gpio_num_t)PIN_SIDE_KEY);
  rtc_gpio_pulldown_dis((gpio_num_t)PIN_SIDE_KEY);
  esp_sleep_enable_ext1_wakeup(1ULL << PIN_SIDE_KEY, ESP_EXT1_WAKEUP_ANY_LOW);
  uint32_t s = wakeAt ? max<int32_t>(1, wakeAt - sleepClockS()) : 0;
  if (peekS && (!s || peekS < s)) s = peekS;
  if (s) esp_sleep_enable_timer_wakeup(s * 1000000ULL); else esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
  delay(50);
  esp_deep_sleep_start();
}

static bool goingOff = false;
bool switchingOff() { return goingOff; }
void powerOff() {
  goingOff = true;
  closeApps();
  radiosOff();
  quiet();
  if (pmuOk) pmu.shutdown();
  delay(1500);
  sleepNow();  // still here means USB is powering us
}

// ================================================================ start-up
// The first thing after a start. When the timer woke it only to look at the sensors, it does that and sleeps again: nothing below
// happens, the screen stays dark. A press on the side button goes on as usual.
bool peekBoot() {  // false: a peek went wrong and started everything again
  if (peekMark == PEEKING) { peekMark = 0; return false; }
  if (esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_TIMER || !peekS || (wakeAt && (int32_t)(wakeAt - sleepClockS()) < 4)) return true;
  peekMark = PEEKING;
  esp_task_wdt_init(15, true);
  esp_task_wdt_add(nullptr);
  pinMode(PIN_LCD_BL, OUTPUT);
  digitalWrite(PIN_LCD_BL, LOW);
  pinMode(PIN_POWER_EN, OUTPUT);
  digitalWrite(PIN_POWER_EN, HIGH);
  for (int p : {PIN_LCD_CS, PIN_SD_CS, PIN_CC_CS}) { pinMode(p, OUTPUT); digitalWrite(p, HIGH); }
  pinMode(PIN_NFC_RST, OUTPUT);
  digitalWrite(PIN_NFC_RST, LOW);
  rtc_gpio_deinit((gpio_num_t)PIN_SIDE_KEY);
  pinMode(PIN_SIDE_KEY, INPUT_PULLUP);
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 100000);
  Wire.setTimeOut(20);
  powerBegin();
  powerPoll();
  roomPeek();
  if (power.ok && power.percent <= 5 && !power.usb) peekS = 0;  // the rest is for whoever wakes it
  Wire.end();
  esp_task_wdt_delete(nullptr);
  peekMark = 0;
  if (digitalRead(PIN_SIDE_KEY) == LOW) return true;
  down();
  return true;
}

void coreBegin() {
  pinMode(PIN_POWER_EN, OUTPUT);
  digitalWrite(PIN_POWER_EN, HIGH);
  for (int p : {PIN_LCD_CS, PIN_SD_CS, PIN_CC_CS}) { pinMode(p, OUTPUT); digitalWrite(p, HIGH); }
  pinMode(PIN_LCD_BL, OUTPUT);
  digitalWrite(PIN_LCD_BL, LOW);
  pinMode(PIN_NFC_RST, OUTPUT);
  digitalWrite(PIN_NFC_RST, LOW);  // NFC stays off until its app opens
  pinMode(PIN_IR_TX, OUTPUT);
  digitalWrite(PIN_IR_TX, LOW);
  rtc_gpio_deinit((gpio_num_t)PIN_SIDE_KEY);
  for (int p : {PIN_KNOB_A, PIN_KNOB_B, PIN_KNOB_KEY, PIN_SIDE_KEY}) pinMode(p, INPUT_PULLUP);

  Serial.setRxBufferSize(4096);
  Serial.setTxBufferSize(4096);
  Serial.begin(115200);
  Serial.setTxTimeoutMs(60);

  encPrev = (digitalRead(PIN_KNOB_A) << 1) | digitalRead(PIN_KNOB_B);
  attachInterrupt(PIN_KNOB_A, onKnob, CHANGE);
  attachInterrupt(PIN_KNOB_B, onKnob, CHANGE);

  loadSettings();
  tft.init();
  tft.setRotation(settings.flip ? 1 : 3);
  tft.fillScreen(TFT_BLACK);
  canvas.setColorDepth(16);
  canvas.createSprite(SCREEN_W, SCREEN_H);
  strip.begin();
  leds::off();
  applySettings();
  setBacklight(settings.brightness);  // from here on the main loop does it

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 100000);
  Wire.setTimeOut(20);
  powerBegin();
  powerPoll();
  LittleFS.begin(true, "/littlefs", 10, "spiffs");
  // Up to 2.0 the stations and the remotes of the radio shared one file, and saving one lost the other.
  if (!LittleFS.exists("/stations.json") && LittleFS.exists("/radio.json")) {
    bool remotes = LittleFS.open("/radio.json").readStringUntil(':') == "{\"codes\"";
    if (!remotes) LittleFS.rename("/radio.json", "/stations.json");
  }
  soundBegin();
  noteActivity();
}
