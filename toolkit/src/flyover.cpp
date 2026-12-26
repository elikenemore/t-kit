// Flyover's engine: the microphone, the flight site, the search for passes and the place. See flyover.h.
#include "flyover.h"
#include <driver/i2s.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_timer.h>
#include <sys/time.h>

// The header of this name that the build finds first belongs to WiFiClientSecure and lacks this function.
extern "C" esp_err_t esp_crt_bundle_attach(void* conf);

namespace flyover {
namespace {
constexpr char FILE_[] = "/flyover.json";
constexpr int KEEP_PLANES = fly::Solver::LOOKS, KEEP_CARS = 2;
constexpr int DEMO_FAST = 10;            // the demo runs this many times faster than real time
constexpr double OLD_S = 2 * 3600;       // passes this much older than the newest go when that one does not fit them
constexpr float DEMO_1 = 105, DEMO_2 = 228;  // the demo's two searches end here
constexpr size_t BODY_MAX = 320 * 1024;  // about 500 planes
constexpr double DEMO_LAT = 32.9, DEMO_LON = -97.04;  // Dallas airport, when no area is set

SemaphoreHandle_t mutex() {
  static SemaphoreHandle_t m = xSemaphoreCreateMutex();
  return m;
}
double epoch() {
  timeval t;
  gettimeofday(&t, nullptr);
  return t.tv_sec + t.tv_usec * 1e-6;
}
String urlSafe(const String& s) {
  String o;
  for (size_t i = 0; i < s.length(); i++) {
    uint8_t c = s[i];
    if (isalnum(c) || c == '-' || c == '_' || c == '.') { o += (char)c; continue; }
    char b[4];
    snprintf(b, sizeof b, "%%%02X", c);
    o += b;
  }
  return o;
}
// The name before a comma, and what comes after it: "Dallas, Oregon"
bool fits(const String& want, const String& have) {
  String a = want, b = have;
  a.toLowerCase();
  b.toLowerCase();
  return a.length() && b.startsWith(a);
}
}  // namespace

// A second lock for the live flights alone: reading a long answer takes a while, and the screen must not wait for that.
// Whoever needs both takes Hold first.
SemaphoreHandle_t skyMutex() {
  static SemaphoreHandle_t m = xSemaphoreCreateMutex();
  return m;
}
struct HoldSky {
  bool got;
  explicit HoldSky(TickType_t wait = portMAX_DELAY) : got(xSemaphoreTake(skyMutex(), wait) == pdTRUE) {}
  ~HoldSky() { if (got) xSemaphoreGive(skyMutex()); }
};

Hold::Hold() { xSemaphoreTake(mutex(), portMAX_DELAY); }
Hold::~Hold() { xSemaphoreGive(mutex()); }

Engine& engine() {
  static Engine e;
  return e;
}

bool Engine::clockSet() const { return net::timeValid(); }
double Engine::now() const { return mode == DEMO ? demoStart_ + demoS_ : epoch(); }

// ================================================================ start and stop
void Engine::open() {
  mutex();
  skyMutex();
  want_ = true;
  noMemory_ = false;
  mode = LIVE;
  load();
  startAt_ = 0;
}
void Engine::close() {
  want_ = false;
  mode = OFF;
  quit_ = true;  // poll() frees everything once the tasks have ended: one of them may be waiting for the internet
  net::cancel(this);  // or a late answer would switch the Wi-Fi off under the next app
  lookup_ = NONE;
  if (usedNet_) net::off(), usedNet_ = false;
  towns.clear();
}
bool Engine::start() {
  fly::grab = [](size_t n) -> void* { return ps_malloc(n); };
  fly::grabFast = [](size_t n) -> void* {  // Wi-Fi and a secure connection come first
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 64000 ? heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) : nullptr;
  };
  quit_ = false;
  micBad = demoOver = false;
  owner_ = NOBODY;
  skyAt_ = 0;
  skyFails_ = 0;
  tight_ = false;
  lands_ = 0;
  busy = REST;
  level = 0;
  ear = new fly::Ear;
  sky_ = new fly::Tracks;
  finder_ = new fly::Finder;
  solver_ = new fly::Solver;
  told_ = new fly::Solver;
  toldPhone_ = new fly::Solver;
  if (!ear->begin()) return false;
  visit_++;
  areaNo_++;
  tasks_ = true;
  alive_ = 3;  // counted before they run, so the first one can't be taken for the last
  int bad = 0;
  bad += xTaskCreatePinnedToCore(ears, "flyears", 5120, this, 5, nullptr, 0) != pdPASS;
  bad += xTaskCreatePinnedToCore(brain, "flybrain", 16384, this, 1, nullptr, 0) != pdPASS;
  bad += xTaskCreatePinnedToCore(air, "flysky", 9216, this, 2, nullptr, 0) != pdPASS;
  alive_ -= bad;
  return !bad;
}
void Engine::cleanUp() {
  if (ear) ear->end();
  if (sky_) sky_->end();
  if (demoSky_) demoSky_->end();
  if (finder_) finder_->release();
  if (solver_) solver_->end();
  delete ear; delete sky_; delete demoSky_; delete finder_; delete solver_; delete told_; delete toldPhone_; delete demo_;
  ear = nullptr; sky_ = demoSky_ = nullptr; finder_ = nullptr; solver_ = told_ = toldPhone_ = nullptr; demo_ = nullptr;
  dropKept(show.kept);
  dropKept(aside_);
  free(show.all.heat); free(show.near.heat); free(body_);
  body_ = nullptr;
  bodyCap_ = bodyN_ = 0;
  show = Show();
  show.dots.shrink_to_fit();
  demoHere_ = false;
  demoS_ = 0;
  secretLat = secretLon = 0;
  planes = 0;
  tasks_ = false;
}
void Engine::dropKept(std::vector<Keep*>& v) {
  for (Keep* k : v) delete k;
  v.clear();
  v.shrink_to_fit();
}

void Engine::poll() {
  if (tasks_ && quit_ && alive_ == 0) cleanUp();
  if (want_ && !tasks_ && !noMemory_ && !ear) {
    if (!start()) { noMemory_ = true; quit_ = true; tasks_ = true; }  // the next pass cleans up
  }
  pollLookup();
  if (!want_) return;
  online = net::connected();
  if (home_.set && settings.ssid.length() && !online) net::connect(), usedNet_ = true;
  // The clock can jump when the internet sets it. The ear follows by itself, what was found has to be moved along.
  double gap = epoch() - esp_timer_get_time() * 1e-6;
  if (clockGap_ && fabs(gap - clockGap_) > 2 && mode == LIVE) {
    Hold hold;
    for (Keep* k : show.kept) {
      k->pass.tc += gap - clockGap_;
      if (k->look) memcpy(k->look, &k->pass.tc, 8);
    }
  }
  clockGap_ = gap;
  static uint32_t lookedAt = 0;
  if (millis() - lookedAt < 200) return;
  lookedAt = millis();
  auto tell = [](const char* what, uint32_t n) {
    JsonDocument d;
    d["event"] = "flyover";
    d["what"] = what;
    if (n) d["serial"] = n;
    cmd::event(d);
  };
  String state = String((int)mode) + home_.lat + "," + home_.lon + "," + home_.km + home_.set + feet_ + why() + (lookup_ != NONE) + lookupFailed;
  if (toldPass_ != newPass) toldPass_ = newPass, tell("pass", serial);
  if (toldAnswer_ != newAnswer) toldAnswer_ = newAnswer, tell("answer", serial);
  if (toldState_ != state) toldState_ = state, tell("state", 0);
}

void Engine::go(Mode m) {
  if (mode == m && m != DEMO) return;
  mode = m;
  demoOver = false;
  visit_++;
  show.phoneOk = false;
  clipsFrom_ = ++clipNo_;
}
void Engine::clear() {
  wipe_ = true;
  if (mode == DEMO) mode = LIVE;
  visit_++;
  show.phoneOk = false;
  clipsFrom_ = ++clipNo_;
}

String Engine::why() {
  if (noMemory_) return "Too little free memory. Restart the device";
  if (mode == DEMO) return "";
  if (micBad) return "The microphone did not start";
  if (!home_.set) return "";
  if (!settings.ssid.length()) return "Wi-Fi is not set up";
  if (!online) return net::failing() ? "No internet" : "Joining the Wi-Fi";
  if (!clockSet()) return "Waiting for the exact time";
  if (tight_) return "Too little free memory for the flight site";
  if (skyFails_ > 2) return "The flight site does not answer";
  return "";
}

// ================================================================ the start area
void Engine::load() {
  if (loaded_) return;
  loaded_ = true;
  JsonDocument d;
  if (!store::load(FILE_, d)) return;
  feet_ = d["feet"] | true;
  home_.set = d["set"] | false;
  home_.automatic = d["auto"] | false;
  home_.name = d["name"] | "";
  home_.lat = d["lat"] | 0.0;
  home_.lon = d["lon"] | 0.0;
  home_.km = constrain(d["km"] | 30, 5, 60);
}
void Engine::save() {
  JsonDocument d;
  d["set"] = home_.set;
  d["auto"] = home_.automatic;
  d["name"] = home_.name;
  d["lat"] = serialized(String(home_.lat, 4));
  d["lon"] = serialized(String(home_.lon, 4));
  d["km"] = home_.km;
  d["feet"] = feet_;
  store::save(FILE_, d);
}
bool Engine::feet() { load(); return feet_; }
void Engine::setFeet(bool on) {
  load();
  if (feet_ != on) feet_ = on, save();
}
const Home& Engine::home() { load(); return home_; }
void Engine::changedArea() {
  save();
  lookupFailed = "";
  areaNo_++;
  show.phoneOk = false;
  clipsFrom_ = ++clipNo_;
}
void Engine::setArea(double lat, double lon, int km, const String& name, bool automatic) {
  load();
  {
    Hold hold;
    home_.set = true;
    home_.automatic = automatic;
    home_.lat = lat;
    home_.lon = lon;
    home_.km = constrain(km, 5, 60);
    home_.name = name;
  }
  changedArea();
}
void Engine::setRadius(int km) {
  load();
  { Hold hold; home_.km = constrain(km, 5, 60); }
  changedArea();
}
void Engine::areaOff() {
  load();
  { Hold hold; home_ = Home(); }
  changedArea();
  if (usedNet_) net::off(), usedNet_ = false;
}

bool Engine::findTown(const String& text, bool takeFirst) {
  if (lookup_ != NONE || !settings.ssid.length()) return false;
  town_ = text;
  town_.trim();
  if (!town_.length()) return false;
  takeFirst_ = takeFirst;
  lookup_ = TOWN;
  asked_ = false;
  lookupAt_ = millis();
  lookupError = lookupFailed = "";
  towns.clear();
  return true;
}
bool Engine::findMe() {
  if (lookup_ != NONE || !settings.ssid.length()) return false;
  lookup_ = ME;
  asked_ = false;
  lookupAt_ = millis();
  lookupError = lookupFailed = "";
  return true;
}
void Engine::lookupEnds(const char* error) {
  lookup_ = NONE;
  if (error) lookupError = lookupFailed = error;
  if (!want_ && usedNet_) net::off(), usedNet_ = false;
}
void Engine::pollLookup() {
  if (lookup_ == NONE) return;
  if (!asked_) {
    if (!net::connected()) {
      if (millis() - lookupAt_ > 20000) { lookupEnds("No internet"); return; }
      net::connect();
      usedNet_ = true;
      return;
    }
    if (lineOpen_) return;  // it hangs up as soon as it sees that somebody is looking
    net::Request r;
    r.maxBytes = 16 * 1024;
    int comma = town_.indexOf(',');
    if (lookup_ == TOWN) r.url = "https://geocoding-api.open-meteo.com/v1/search?count=10&name=" + urlSafe(comma > 0 ? town_.substring(0, comma) : town_);
    else r.url = "https://ipwho.is/?fields=success,city,region,latitude,longitude";
    if (net::fetch(r, [this](int status, const String& body) { gotTowns(status, body); }, this)) asked_ = true;
    return;
  }
  if (millis() - lookupAt_ > 45000) lookupEnds("No answer");
}
void Engine::gotTowns(int status, const String& body) {
  Lookup was = lookup_;
  if (was == NONE) return;
  const char* error = nullptr;
  JsonDocument d;
  bool ok = status == 200 && !deserializeJson(d, body);
  if (!ok) error = "The search did not answer";
  else if (was == ME) {
    if (d["success"] | false) {
      String name = d["city"] | "";
      setArea(d["latitude"] | 0.0, d["longitude"] | 0.0, 50, name.length() ? name : String("Near this internet address"), true);  // often a town or two off, so look wide
    } else error = "Your internet address has no place";
  } else {
    int comma = town_.indexOf(',');
    String rest = comma > 0 ? town_.substring(comma + 1) : String();
    rest.trim();
    for (JsonVariant v : d["results"].as<JsonArray>()) {
      Town t;
      t.name = v["name"] | "";
      String land = v["country"] | "", state = v["admin1"] | "", code = v["country_code"] | "";
      t.where = state.length() ? code == "US" || code == "CA" ? state : state + ", " + land : land;
      t.lat = v["latitude"] | 0.0;
      t.lon = v["longitude"] | 0.0;
      if (rest.length() && (fits(rest, state) || fits(rest, land) || fits(rest, code))) towns.insert(towns.begin(), t);
      else towns.push_back(t);
    }
    if (towns.empty()) error = "No town with that name";
    else if (takeFirst_) setArea(towns[0].lat, towns[0].lon, home().km, towns[0].name + ", " + towns[0].where, false), towns.clear();
  }
  lookupEnds(error);
}
// The area that counts now
bool Engine::where(fly::Area& a) {
  if (mode == DEMO || home_.set) {
    a.lat = home_.set ? home_.lat : DEMO_LAT;
    a.lon = home_.set ? home_.lon : DEMO_LON;
    a.radius = mode == DEMO ? 30000 : home_.km * 1000;
    if (mode != DEMO) a.tempC = tempC_, a.ground = ground_, a.rough = home_.automatic;
    return true;
  }
  return false;
}

// ================================================================ the microphone
bool Engine::mic(bool on) {
  if (!on) return i2s_driver_uninstall(I2S_NUM_0) == ESP_OK;
  i2s_config_t c = {};
  c.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX | I2S_MODE_PDM);
  c.sample_rate = fly::RATE;
  c.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  c.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
  c.communication_format = I2S_COMM_FORMAT_STAND_PCM_SHORT;
  c.dma_buf_count = 8;
  c.dma_buf_len = 512;  // a quarter of a second in all
  if (i2s_driver_install(I2S_NUM_0, &c, 0, nullptr) != ESP_OK) return false;
  i2s_pin_config_t p = {};
  p.mck_io_num = p.bck_io_num = p.data_out_num = I2S_PIN_NO_CHANGE;
  p.ws_io_num = PIN_MIC_CLK;
  p.data_in_num = PIN_MIC_DATA;
  if (i2s_set_pin(I2S_NUM_0, &p) == ESP_OK) return true;
  i2s_driver_uninstall(I2S_NUM_0);
  return false;
}
void Engine::ears(void* p) {
  ((Engine*)p)->hear();
  ((Engine*)p)->alive_--;
  vTaskDelete(nullptr);
}
void Engine::hear() {
  int16_t b[512];
  bool on = false;
  uint32_t seen = 0, onAt = 0;
  float dcX = 0, dcY = 0, sum = 0;
  int n = 0;
  while (!quit_) {
    if (mode != LIVE) {
      if (on) mic(false), on = false;
      if (owner_ == EARS) owner_ = NOBODY;
      seen = 0;
      vTaskDelay(20);
      continue;
    }
    if (owner_ != EARS) {  // the demo may still be playing into it
      uint8_t nobody = NOBODY;
      if (!owner_.compare_exchange_strong(nobody, EARS)) { vTaskDelay(10); continue; }
    }
    if (!on) {
      if (!mic(true)) { micBad = true; vTaskDelay(1000); continue; }
      micBad = false;
      on = true;
      onAt = millis();
    }
    if (seen != visit_) {
      seen = visit_;
      ear->begin();
      run++;
    }
    size_t got = 0;
    if (i2s_read(I2S_NUM_0, b, sizeof b, &got, 100) != ESP_OK || !got) continue;
    if (millis() - onAt < 700) continue;  // it starts with a thump
    ear->push(b, got / 2, epoch());
    for (size_t i = 0; i < got / 2; i++) {
      dcY = b[i] - dcX + 0.995f * dcY;
      dcX = b[i];
      sum += dcY * dcY;
    }
    if ((n += got / 2) >= 1024) {
      float db = 10 * log10f(sum / n + 1) + 12;
      level = constrain((db - 25) / 50, 0.0f, 1.0f);
      sum = n = 0;
    }
  }
  if (on) mic(false);
  if (owner_ == EARS) owner_ = NOBODY;
}

// ================================================================ the flight site
// Keeps the last answer's bytes in the slow memory; the flights are read out of them under the lock in one go.
int Engine::event(void* p) {
  esp_http_client_event_t* e = (esp_http_client_event_t*)p;
  Engine* me = (Engine*)e->user_data;
  if (e->event_id != HTTP_EVENT_ON_DATA || me->bodyN_ >= BODY_MAX) return ESP_OK;
  size_t n = std::min((size_t)e->data_len, BODY_MAX - me->bodyN_);
  if (me->bodyN_ + n + 1 > me->bodyCap_) {
    size_t cap = std::max(me->bodyCap_ * 2, me->bodyN_ + n + 16384);
    char* more = (char*)ps_realloc(me->body_, cap);
    if (!more) return ESP_OK;
    me->body_ = more;
    me->bodyCap_ = cap;
  }
  memcpy(me->body_ + me->bodyN_, e->data, n);
  me->bodyN_ += n;
  me->body_[me->bodyN_] = 0;
  return ESP_OK;
}
static esp_err_t onEvent(esp_http_client_event_t* e) { return (esp_err_t)Engine::event(e); }
static esp_http_client_handle_t client(const char* url, void* me) {
  esp_http_client_config_t c = {};
  c.url = url;
  c.timeout_ms = 7000;
  c.crt_bundle_attach = esp_crt_bundle_attach;
  c.user_agent = "T-Kit";
  c.buffer_size = 2048;
  c.buffer_size_tx = 2560;  // the question for a hundred heights is long
  c.keep_alive_enable = true;
  c.event_handler = onEvent;
  c.user_data = me;
  return esp_http_client_init(&c);
}
int Engine::get(void* c, const char* url) {
  esp_http_client_handle_t h = (esp_http_client_handle_t)c;
  bodyN_ = 0;
  if (!h) return 0;
  if (url) esp_http_client_set_url(h, url);
  if (esp_http_client_perform(h) != ESP_OK) {
    esp_http_client_close(h);
    return 0;
  }
  return esp_http_client_get_status_code(h);
}
// How high the land is around the area, and how warm the air: both shift the answer a little.
bool Engine::askLand(double lat, double lon, int km) {
  constexpr int N = 10;
  String url = "https://api.open-meteo.com/v1/elevation?latitude=", lons;
  float at[N * N][2];
  for (int i = 0; i < N * N; i++) {
    float up = (i / N - (N - 1) / 2.0f) / ((N - 1) / 2.0f) * km, right = (i % N - (N - 1) / 2.0f) / ((N - 1) / 2.0f) * km;
    at[i][0] = lat + up / 111.2;
    at[i][1] = lon + right / (111.3 * cos(lat * DEG_TO_RAD));
    url += (i ? "," : "") + String(at[i][0], 3);
    lons += (i ? "," : "") + String(at[i][1], 3);
  }
  url += "&longitude=" + lons;
  esp_http_client_handle_t h = client(url.c_str(), this);
  int status = get(h, nullptr);
  bool ok = false;
  if (status == 200 && body_) {
    JsonDocument d;
    if (!deserializeJson(d, (const char*)body_)) {
      JsonArray a = d["elevation"];
      Hold hold;
      lands_ = 0;
      ground_ = 0;
      for (int i = 0; i < N * N && i < (int)a.size(); i++) {
        if (!a[i].is<float>()) continue;
        land_[lands_][0] = at[i][0];
        land_[lands_][1] = at[i][1];
        land_[lands_++][2] = a[i];
        ground_ += a[i].as<float>();
      }
      if (lands_) ground_ /= lands_, ok = true;
    }
  }
  if (ok && !quit_ && lookup_ == NONE) {
    url = "https://api.open-meteo.com/v1/forecast?current=temperature_2m&latitude=" + String(lat, 2) + "&longitude=" + String(lon, 2);
    if (get(h, url.c_str()) == 200 && body_) {
      JsonDocument d;
      if (!deserializeJson(d, (const char*)body_)) tempC_ = d["current"]["temperature_2m"] | tempC_;
    }
  }
  if (h) esp_http_client_cleanup(h);
  return ok;
}
void Engine::air(void* p) {
  ((Engine*)p)->watch();
  ((Engine*)p)->alive_--;
  vTaskDelete(nullptr);
}
void Engine::watch() {
  esp_http_client_handle_t line = nullptr;  // stays open between two questions: a new one costs a second and 40 KB each time
  static int spare = 0;                     // questions to the second site today. It allows 500
  static long day = 0;
  uint32_t seen = 0, nextAt = 0, landAt = 0, idleAt = millis();
  int landTries = 0, misses = 0, other = 0;  // failures of the first site in a row, and how many questions the second one still gets
  bool haveLand = false, ready = false;
  double lat = 0, lon = 0;
  int km = 30;
  while (!quit_) {
    vTaskDelay(50);
    if (seen != areaNo_) {
      seen = areaNo_;
      Hold hold;
      HoldSky sky;
      lat = round(home_.lat * 100) / 100;  // nobody outside needs it closer than about a kilometre
      lon = round(home_.lon * 100) / 100;
      km = home_.km;
      ready = false;
      planes = 0;
      if (home_.set) {
        ready = sky_->begin();
        sky_->seaGapM = fly::seaGap(lat, lon);
      } else sky_->end();
      haveLand = false;
      landTries = 0;
      lands_ = 0;
      ground_ = 0;
      nextAt = landAt = millis();
      tight_ = false;
      skyFails_ = 0;
      skyAt_ = 0;
      stirred_++;
    }
    bool go = ready && online && clockSet() && mode != OFF && lookup_ == NONE;
    if (!go) {
      if (line && millis() - idleAt > (lookup_ != NONE ? 0 : 15000)) esp_http_client_cleanup(line), line = nullptr;
      lineOpen_ = line != nullptr;
      continue;
    }
    lineOpen_ = true;
    if (lookup_ != NONE) continue;  // it asked in this very moment
    idleAt = millis();
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < (line ? 24000 : 60000)) { tight_ = true; vTaskDelay(2000); continue; }
    tight_ = false;
    if (!haveLand && landTries < 4 && (int32_t)(millis() - landAt) >= 0) {
      if (line) esp_http_client_cleanup(line), line = nullptr;
      haveLand = askLand(lat, lon, km);
      landTries++;
      landAt = millis() + 30000;
      if (haveLand) stirred_++;
      continue;
    }
    if ((int32_t)(millis() - nextAt) < 0) continue;
    int nm = (int)ceil((km + 20) / 1.852);  // we may be 12 km past the edge, and the plane some more
    if (long today = (long)(epoch() / 86400); today != day) day = today, spare = 0;
    bool first = !other || spare >= 300;
    String url = first ? "https://opendata.adsb.fi/api/v3/lat/" + String(lat, 2) + "/lon/" + String(lon, 2) + "/dist/" + nm
                       : "https://api.adsb.lol/v2/point/" + String(lat, 2) + "/" + String(lon, 2) + "/" + nm;
    int status;
    if (first) {
      bool old = line;
      if (!line) line = client(url.c_str(), this);
      status = get(line, url.c_str());
      if (!status && old && !quit_) status = get(line, url.c_str());  // it had hung up in the meantime
    } else {
      spare++;
      esp_http_client_handle_t h = client(url.c_str(), this);
      status = get(h, nullptr);
      if (h) esp_http_client_cleanup(h);
    }
    double when = epoch();
    bool good = false;
    if (status == 200 && bodyN_ && seen == areaNo_ && !quit_) {
      HoldSky sky;
      sky_->open();
      sky_->feed(body_, (int)bodyN_);
      good = sky_->close(when) || strstr(body_, "\"ac\":[]") || strstr(body_, "\"ac\": []");  // an empty sky is an answer too
      sky_->forget(when - 660);
      planes = sky_->got;
    }
    if (good) skyFails_ = 0, skyAt_ = when;
    else skyFails_++;
    if (!first) other--;
    else if (good) misses = 0;
    else if (++misses >= 3) misses = 1, other = 5;
    nextAt = millis() + (status == 429 ? 30000 : good ? (first ? 6000 : 20000) : skyFails_ < 3 ? 5000 : 15000);
  }
  if (line) esp_http_client_cleanup(line);
  lineOpen_ = false;
}
// ================================================================ the brain
void Engine::brain(void* p) {
  ((Engine*)p)->think();
  ((Engine*)p)->alive_--;
  vTaskDelete(nullptr);
}
void Engine::think() {
  uint32_t seen = 0, area = 0, stirred = 0, searchAt = millis();
  double done = 0;  // passes up to here were looked for
  int part = 0;     // of the demo
  while (!quit_) {
    vTaskDelay(1);  // lets the core's idle task breathe, the watchdog listens to that one
    if (seen != visit_) {
      seen = visit_;
      busy = REST;
      visitChanged();
      searchAt = millis();
      done = 0;
      part = 0;
    }
    if (area != areaNo_ || stirred != stirred_) {
      if (area != areaNo_ && mode != DEMO) {
        if (busy == SOLVING) solver_->end(), busy = REST;  // it would answer for the old area
        Hold hold;
        forgetAnswer();
      }
      area = areaNo_;
      stirred = stirred_;
      solveSoon_ = !show.kept.empty();
    }
    feedDemo();
    pictures();
    uint32_t until = millis() + 18;
    if (busy == SEARCHING) {
      bool ready = false;
      while (!ready && (int32_t)(until - millis()) > 0) ready = finder_->step();
      progress = finder_->progress();
      if (ready) busy = REST, takePasses();
    } else if (busy == SOLVING) {
      bool ready = false;
      while (!ready && (int32_t)(until - millis()) > 0) ready = solver_->step();
      progress = solver_->progress();
      if (ready) busy = REST, finishSolve();
    } else if (solveSoon_) {
      solveSoon_ = false;
      progress = 0;
      if (beginSolve()) busy = SOLVING;
    } else if (mode == DEMO && owner_ == BRAIN) {
      double from = demoStart_ + (part ? DEMO_1 : 0), to = demoStart_ + (part ? DEMO_2 : DEMO_1);
      if (part < 2 && demoS_ > (part ? fly::Demo::LENGTH - 0.5f : DEMO_1 + 30)) {
        part++;
        progress = 0;
        if (finder_->begin(ear->sound(), from, to)) busy = SEARCHING;
      } else if (part == 2) demoOver = true;
    } else if (mode == LIVE && owner_ == EARS && ear->made > 180 && millis() - searchAt > 21000) {
      // A pass shows best with half a minute of what came after it. Each stretch is looked at twice, the second time with more around it.
      searchAt = millis();
      double end = ear->timeOf(ear->made - 1) - 30, from = std::max(end - 60, done - 35);
      done = end;
      progress = 0;
      if (finder_->begin(ear->sound(), from, end)) busy = SEARCHING;
    }
  }
}

// Nothing is known any more, but what was heard stays. Under the lock
void Engine::forgetAnswer() {
  show.own = Answer();
  show.all.mpp = show.near.mpp = 0;
  told_->spots = told_->looks = 0;
  told_->state = fly::Solver::NOTHING;
  told_->unknown = 1;
  told_->outside = told_->odd = false;
  for (Keep* k : show.kept) k->match = 0, k->n = 0;
  set_++;
  serial++;
}
// A new start: the demo began or ended, or the owner moved
void Engine::visitChanged() {
  if (mode == DEMO) {
    uint8_t nobody = NOBODY;
    while (owner_ != BRAIN && mode == DEMO && !quit_ && !owner_.compare_exchange_strong(nobody, BRAIN)) nobody = NOBODY, vTaskDelay(5);
    if (owner_ != BRAIN) return;
    Hold hold;
    if (!demoHere_) aside_.swap(show.kept);
    dropKept(show.kept);
    demoHere_ = true;
    if (!demo_) demo_ = new fly::Demo;
    if (!demoSky_) demoSky_ = new fly::Tracks;
    demoSky_->begin();
    demoStart_ = clockSet() ? floor(epoch()) : 1790000000.0;
    fly::Area a;
    where(a);
    demo_->begin(esp_random(), a.lat, a.lon, demoStart_);
    secretLat = demo_->lat;
    secretLon = demo_->lon;
    demoS_ = 0;
    demoSky5_ = 0;
    demoMs_ = millis();
    ear->begin();
    run++;
    forgetAnswer();
    return;
  }
  if (owner_ == BRAIN) owner_ = NOBODY;
  Hold hold;
  if (demoHere_) {
    dropKept(show.kept);
    show.kept.swap(aside_);
    demoHere_ = false;
    if (demoSky_) demoSky_->end();
    secretLat = secretLon = 0;
  }
  if (wipe_) wipe_ = false, dropKept(show.kept);
  forgetAnswer();
  solveSoon_ = !show.kept.empty();
}

void Engine::feedDemo() {
  if (mode != DEMO || owner_ != BRAIN || !demo_) return;
  float due = std::min((millis() - demoMs_) * 0.001f * DEMO_FAST, demoS_ + 2);
  if (demoS_ + 2 <= due) demoMs_ = millis() - (uint32_t)(demoS_ * 1000 / DEMO_FAST);  // something took long: go on from here
  while (demoS_ < due && demoS_ < fly::Demo::LENGTH) {
    float b[100], top = 0;
    int n = demo_->sound(b, 100);
    if (!n) break;
    float s = demoS_ + (float)n / fly::SLOW;
    if (s >= demoSky5_) {
      Hold hold;
      demo_->sky(*demoSky_, demoStart_ + demoSky5_);
      planes = demoSky_->planes;
      demoSky5_ += 5;
    }
    ear->push2k(b, n, demoStart_ + s);
    demoS_ = s;
    for (int i = 0; i < n; i++) top += b[i] * b[i];
    level = level + (constrain((10 * log10f(top / n + 1) - 28) / 26, 0.0f, 1.0f) - level) * 0.2f;
  }
  if (demoS_ >= fly::Demo::LENGTH) level = level * 0.98f;
}

// The search is over: keep what is worth it, with the planes that were around just then
void Engine::takePasses() {
  bool news = false;
  for (int i = 0; i < finder_->found; i++) {
    const fly::Pass& p = finder_->pass[i];
    bool plane = p.kind == fly::Pass::PLANE;
    if (p.sure < (plane ? 60 : 75)) continue;
    Keep* k = nullptr;
    for (Keep* o : show.kept) if (fabs(o->pass.tc - p.tc) < 5) k = o;
    // Cut off by the edge of a search the same pass fits quite another curve: of two that share a pitch and a stretch of time the longer one counts
    bool shorter = false;
    for (Keep* o : show.kept) {
      const fly::Pass& q = o->pass;
      double both = std::min(p.tc + p.to, q.tc + q.to) - std::max(p.tc + p.from, q.tc + q.from), mine = p.to - p.from, its = q.to - q.from;
      if (k || fabsf(logf(p.hz / q.hz)) > 0.15f || both < 0.6 * std::min(mine, its)) continue;
      if (its > mine) shorter = true;
      else k = o;
    }
    if (shorter) continue;
    bool fresh = !k, first = plane && (fresh || k->pass.kind != fly::Pass::PLANE);
    if (fresh) k = new Keep;
    uint8_t* look = nullptr;
    size_t size = 0;
    if (plane) {  // before the other lock: the flights may be busy for a while, and the screen must not wait for them
      HoldSky sky;
      fly::Tracks none, *t = tracks();
      if (!t || !t->plane) t = &none;
      size = fly::packLook(nullptr, 0, p, *t);
      look = (uint8_t*)ps_malloc(size);
      if (look) fly::packLook(look, size, p, *t);
      else size = 0;
    }
    Hold hold;
    if (plane != (!fresh && k->pass.kind == fly::Pass::PLANE)) set_++;
    k->pass = p;
    free(k->look);
    k->look = look;
    k->lookSize = size;
    k->tone = 1;
    float best = 0;
    for (int h = 1; h <= fly::Pass::HARM; h++) {  // the strongest tone goes in the middle of its picture, best one with some room to fall
      float f = p.hz * h, v = p.tone[h - 1] * (f < 80 ? 0.7f : f > 380 ? 0.5f : 1);
      if (v > best) best = v, k->tone = h;
    }
    float f = p.hz * k->tone;
    k->hi = std::min(f * 1.7f, fly::F1);
    k->lo = std::max(k->hi / 2.9f, fly::F0);
    k->whole = false;
    if (fresh) show.kept.push_back(k);
    std::sort(show.kept.begin(), show.kept.end(), [](const Keep* a, const Keep* b) { return a->pass.tc < b->pass.tc; });
    if (first) newPass++;
    solveSoon_ |= plane;
    news = true;
    for (bool fly : {true, false}) {  // one too many: the oldest goes, but first what may have been a fast car
      int n = 0, out = -1, road = -1;
      for (int j = (int)show.kept.size() - 1; j >= 0; j--) {
        const Keep* o = show.kept[j];
        if ((o->pass.kind == fly::Pass::PLANE) != fly) continue;
        n++;
        out = j;
        if (o->pass.road() && !(o->match > 0)) road = j;
      }
      if (n <= (fly ? KEEP_PLANES : KEEP_CARS)) continue;
      if (road >= 0) out = road;
      delete show.kept[out];
      show.kept.erase(show.kept.begin() + out);
      set_ += fly;
    }
  }
  if (news) serial++;
}

bool Engine::beginSolve() {
  fly::Area a;
  solveArea_ = areaNo_;
  solveSet_ = set_;
  std::vector<std::array<float, 3>> land;
  {
    Hold hold;
    if (!where(a)) return false;
    if (mode != DEMO) for (int i = 0; i < lands_; i++) land.push_back({land_[i][0], land_[i][1], land_[i][2]});
  }
  if (mode != DEMO && !clockSet()) return false;
  if (!solver_->begin(a)) return false;
  for (auto& p : land) solver_->land(p[0], p[1], p[2]);
  int n = 0;
  for (Keep* k : show.kept) if (k->look) n += solver_->add(k->look, k->lookSize);
  if (!n || !solver_->start()) { solver_->end(); return false; }
  return true;
}

View around(const Answer& a, float radius) {
  View v;
  if (!a.places) return v;
  float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
  int n = a.state == fly::Solver::GOOD ? 1 : a.state == fly::Solver::TWO ? std::min(a.places, 2) : a.places;
  for (int i = 0; i < n; i++) {
    const Place& p = a.place[i];
    float r = constrain(p.r95, 60.0f, radius);
    x0 = std::min(x0, p.x - r); x1 = std::max(x1, p.x + r);
    y0 = std::min(y0, p.y - r); y1 = std::max(y1, p.y + r);
  }
  v.x = (x0 + x1) / 2;
  v.mpp = std::max({(x1 - x0) / (MAP_W * 0.6f), (y1 - y0) / (MAP_H * 0.5f), 6.0f});
  v.y = (y0 + y1) / 2 + v.mpp * 12;  // a little lower: the words are above
  if (v.mpp > radius * 2.1f / MAP_H) v.mpp = 0;
  return v;
}
static void soften(uint8_t* p, int w, int h) {
  uint8_t row[MAP_W];
  for (int turn = 0; turn < 2; turn++) {
    for (int y = 0; y < h; y++) {
      memcpy(row, p + y * w, w);
      for (int x = 1; x < w - 1; x++) p[y * w + x] = (row[x - 1] + 2 * row[x] + row[x + 1]) >> 2;
    }
    memcpy(row, p, w);
    for (int y = 1; y < h - 1; y++)
      for (int x = 0; x < w; x++) {
        uint8_t was = p[y * w + x];
        p[y * w + x] = (row[x] + 2 * was + p[(y + 1) * w + x]) >> 2;
        row[x] = was;
      }
  }
}
void Engine::finishSolve() {
  if (solveArea_ != areaNo_ && mode != DEMO) { solver_->end(); return; }  // the area changed just now
  Answer a;
  a.set = solveSet_;
  a.outside = solver_->outside;
  a.odd = solver_->odd;
  a.state = solver_->state;
  a.heard = solver_->looks;
  a.unknown = solver_->unknown;
  a.r68 = solver_->r68;
  a.r95 = solver_->r95;
  if (a.state != fly::Solver::NOTHING)
    for (int i = 0; i < solver_->spots && i < 3; i++) {
      const fly::Spot& s = solver_->spot[i];
      if (i && s.weight < 0.03f) break;
      a.place[a.places++] = {s.lat, s.lon, s.x, s.y, s.weight, s.r68, s.r95};
    }
  float radius = mode == DEMO ? 30000 : home_.km * 1000;
  View all, near = around(a, radius);
  all.mpp = radius * 2.1f / MAP_H;
  for (View* v : {&all, &near}) {
    if (!v->mpp || !(v->heat = (uint8_t*)ps_malloc(MAP_W * MAP_H))) continue;
    solver_->heat(v->heat, MAP_W, MAP_H, v->x, v->y, v->mpp);
    soften(v->heat, MAP_W, MAP_H);
  }
  int looks = solver_->looks;
  solver_->end();
  solver_->looks = looks;  // its tables are gone, the answer stays readable
  Hold hold;
  bool changed = a.state != show.own.state || a.heard != show.own.heard || a.places != show.own.places || (a.places && fabsf(a.place[0].x - show.own.place[0].x) + fabsf(a.place[0].y - show.own.place[0].y) > 5);
  *told_ = *solver_;
  std::swap(show.all, all);
  std::swap(show.near, near);
  free(all.heat);
  free(near.heat);
  show.own = a;
  show.radius = radius;
  nameThem();
  serial++;
  if (changed) newAnswer++;
  if (!a.odd || mode == DEMO) return;
  // The newest plane does not fit the older ones: we may have been somewhere else then. What is hours old has to go
  double newest = 0;
  for (Keep* k : show.kept) if (k->look) newest = std::max(newest, k->pass.tc);
  for (int j = (int)show.kept.size() - 1; j >= 0; j--) {
    Keep* k = show.kept[j];
    if (!k->look || k->pass.tc > newest - OLD_S) continue;
    delete k;
    show.kept.erase(show.kept.begin() + j);
    set_++;
    solveSoon_ = true;
  }
}

// Which plane each pass was, and its way over the map, out of the case that was kept with it
void Engine::nameThem() {
  int look = 0;
  for (Keep* k : show.kept) {
    k->match = 0;
    k->n = 0;
    if (!k->look || look >= told_->looks) continue;
    const auto* m = told_->spots ? &told_->spot[0].by[look] : nullptr;
    look++;
    if (!m || !m->hex || m->sure < 0.5f || told_->state == fly::Solver::NOTHING) continue;
    k->match = m->sure;
    memcpy(k->flight, m->flight, sizeof k->flight);
    memcpy(k->type, m->type, sizeof k->type);
    fly::Unpack in{k->look, k->lookSize};
    size_t skip = 8 + 40 + 4 + k->pass.n * sizeof(fly::Knot);
    in.p += skip;
    in.left -= skip;
    int planes = in.get<int16_t>();
    for (int i = 0; i < planes && !in.bad; i++) {
      uint32_t hex = in.get<uint32_t>();
      char name[12];
      in.get(name, 12);
      int n = fly::Count(in.get<int16_t>()).n;
      float close = -k->pass.far() / 340, gap = 1e9f;
      int every = n / PATH + 1;
      for (int j = 0; j < n && !in.bad; j++) {
        fly::Fix f = in.get<fly::Fix>();
        if (hex != m->hex) continue;
        if (fabsf(f.t - close) < gap) gap = fabsf(f.t - close), k->height = f.h / 2.0f;
        if (j % every || k->n == PATH) continue;
        told_->map.to(f.lat * 1e-7, f.lon * 1e-7, k->x[k->n], k->y[k->n]);
        if (k->n == 0 || f.t < close) k->at = k->n;
        k->n++;
      }
    }
  }
}

// The minute before and after a pass, frozen before the ring of the ear writes over it
void Engine::paint(Keep& k) {
  if (!k.pic && !(k.pic = (uint8_t*)ps_calloc(PIC_W, PIC_H))) return;
  uint32_t made = ear->made, old = made - ear->cols();
  if (!made) return;
  float at[PIC_H];
  for (int y = 0; y < PIC_H; y++) at[y] = constrain((k.lo * powf(k.hi / k.lo, 1 - (y + 0.5f) / PIC_H)) / fly::DF - fly::BIN0, 0.0f, fly::BINS - 1.01f);
  double first = ear->timeOf(0);
  for (int x = 0; x < PIC_W; x++) {
    double c = (k.pass.tc - PIC_S + 2 * PIC_S * (x + 0.5) / PIC_W - first) / fly::COL_S;
    if (c < old + 1 || c >= made - 1) continue;
    uint32_t col = (uint32_t)c;
    float w = c - col;
    const uint8_t *a = ear->row(col), *b = ear->row(col + 1);
    for (int y = 0; y < PIC_H; y++) {
      int i = (int)at[y];
      float u = at[y] - i, v = (a[i] * (1 - u) + a[i + 1] * u) * (1 - w) + (b[i] * (1 - u) + b[i + 1] * u) * w;
      k.pic[y * PIC_W + x] = constrain((v - ear->floor[i] - 5) * 5.2f, 0.0f, 255.0f);
    }
  }
}
void Engine::pictures() {
  static uint32_t at = 0;
  if (millis() - at < 400 || owner_ == NOBODY || !ear->made) return;
  at = millis();
  double end = ear->timeOf(ear->made - 1);
  for (Keep* k : show.kept) {
    if (k->whole) continue;
    if (end < k->pass.tc - PIC_S || ear->timeOf(ear->made - ear->cols()) > k->pass.tc + PIC_S) { k->whole = true; continue; }
    paint(*k);  // no lock: only this task changes the list, and a half painted picture does no harm
    if (end > k->pass.tc + PIC_S + 1 || demoOver) k->whole = true;
  }
}

// ================================================================ the map's planes
void Engine::refreshDots() {
  Hold hold;
  HoldSky sky(0);
  if (!sky.got) return;  // next time
  fly::Tracks* t = tasks_ ? tracks() : nullptr;
  fly::Area a;
  show.dots.clear();
  if (!t || !t->plane || !where(a)) return;
  double when = now(), ca = cos(a.lat * DEG_TO_RAD);
  show.radius = a.radius;
  for (int i = 0; i < t->planes && show.dots.size() < 90; i++) {
    const fly::Tracks::Plane& p = t->plane[i];
    if (!p.n) continue;
    const fly::Fix* all = t->fixes(i);
    const fly::Fix& f = p.at(all, p.n - 1);
    Dot d;
    d.age = (float)(when - t->t0 - f.t);
    if (d.age > 40 || d.age < -40) continue;
    d.vx = f.ve / 50.0f;
    d.vy = f.vn / 50.0f;
    d.h = f.h / 2.0f;
    d.hex = p.hex;
    memcpy(d.flight, p.flight, sizeof d.flight);
    memcpy(d.type, p.type, sizeof d.type);
    d.n = 0;
    for (int k = p.n - 1; k >= 0 && d.n < 12; k -= 2) {
      const fly::Fix& o = p.at(all, k);
      d.tx[d.n] = (float)((o.lon * 1e-7 - a.lon) * ca * 111320);
      d.ty[d.n++] = (float)((o.lat * 1e-7 - a.lat) * 111132);
    }
    d.x = d.tx[0] + d.vx * d.age;
    d.y = d.ty[0] + d.vy * d.age;
    if (fabsf(d.x) < a.radius * 3 && fabsf(d.y) < a.radius * 1.4f) show.dots.push_back(d);
  }
}

// ================================================================ commands, see tools/flyover protocol in the phone page
static const char* const STATES[] = {"nothing", "unsure", "two", "good"};
bool Engine::status() {
  load();
  JsonDocument d;
  static const char* const MODES[] = {"off", "live", "demo"};
  bool on = ready() && mode != OFF;
  d["mode"] = MODES[mode];
  d["now"] = serialized(String(now(), 3));
  d["clock"] = clockSet();
  d["made"] = on ? ear->made : 0;
  d["cols"] = on ? ear->cols() : 0;
  d["run"] = run.load();
  d["level"] = serialized(String(on ? level.load() : 0.0f, 2));
  d["serial"] = serial.load();
  d["busy"] = lookup_ != NONE ? "area" : !on ? "" : busy == SEARCHING ? "searching" : busy == SOLVING ? "solving" : "";
  d["progress"] = serialized(String(on ? progress.load() : 0.0f, 2));
  d["why"] = why();
  d["feet"] = feet_;
  JsonObject a = d["area"].to<JsonObject>();
  a["set"] = home_.set;
  a["name"] = home_.name;
  a["lat"] = serialized(String(home_.lat, 4));
  a["lon"] = serialized(String(home_.lon, 4));
  a["km"] = home_.km;
  a["auto"] = home_.automatic;
  if (lookupFailed.length()) a["error"] = lookupFailed;
  JsonObject s = d["sky"].to<JsonObject>();
  s["planes"] = on ? planes.load() : 0;
  s["age"] = serialized(String(on && skyAt_ > 0 ? epoch() - skyAt_ : -1.0, 1));
  s["ok"] = on && skyFails_ < 3 && (mode == DEMO || skyAt_ > 0);
  String text;
  if (tasks_) {
    Hold hold;
    bool phone = &show.best() == &show.phone;
    d["phone"] = phone;
    if (!show.kept.empty()) {
      constexpr int CAP = 9000;
      size_t n = show.kept.size();
      fly::Pass* p = (fly::Pass*)ps_malloc(n * sizeof(fly::Pass));
      char* b = (char*)ps_malloc(CAP);
      if (p && b) {
        for (size_t i = 0; i < n; i++) memcpy((void*)(p + i), &show.kept[i]->pass, sizeof(fly::Pass));
        if (fly::Tell::answer(b, CAP, p, (int)n, phone ? *toldPhone_ : *told_)) text = b;
      }
      free(p);
      free(b);
    }
    if (mode == DEMO && show.best().state >= fly::Solver::TWO) {
      d["secret"]["lat"] = serialized(String(secretLat, 6));
      d["secret"]["lon"] = serialized(String(secretLon, 6));
    }
  } else d["phone"] = false;
  if (text.length()) d["answer"] = serialized(text);
  cmd::reply(d);
  return true;
}
void Engine::columns(const String& args) {
  uint32_t made = ready() && mode != OFF ? ear->made : 0, first = strtoul(args.c_str(), nullptr, 10);
  int gap = args.indexOf(' '), most = gap > 0 ? args.substring(gap + 1).toInt() : 48;
  int have = made ? ear->cols() : 0;
  first = std::max(std::min(first, made), made - have);
  int n = constrain(most, 0, std::min<int>(48, made - first));
  String head = "columns " + String(first) + " " + n + " " + String(n ? ear->timeOf(first) : 0.0, 3) + " " + made + " " + run.load();
  uint8_t* b = n ? (uint8_t*)ps_malloc((size_t)n * fly::BINS) : nullptr;
  if (n && !b) { cmd::error("too little memory"); return; }
  for (int i = 0; i < n; i++) memcpy(b + (size_t)i * fly::BINS, ear->row(first + i), fly::BINS);
  cmd::data(head, b, (size_t)n * fly::BINS);
  free(b);
}
void Engine::sendSky(int seconds) {
  uint8_t* b = nullptr;
  size_t n = 0;
  int count = 0;
  double t = now();
  if (tasks_ && mode != OFF) {
    HoldSky sky(pdMS_TO_TICKS(15));
    if (!sky.got) { cmd::error("busy, ask again"); return; }
    fly::Tracks* s = tracks();
    if (s && s->plane) {
      n = fly::packSky(nullptr, 0, *s, t - seconds, t + 5);
      b = (uint8_t*)ps_malloc(n);
      if (b) fly::packSky(b, n, *s, t - seconds, t + 5), count = s->planes;
      else n = 0;
    }
  }
  cmd::data("sky " + String(count) + " " + String(t, 3), b, n);
  free(b);
}
void Engine::clip() {
  fly::Area a;
  uint32_t made = ready() && mode != OFF ? ear->made : 0;
  if (!made || ear->cols() < 80) { cmd::error("under 20 seconds of sound"); return; }
  if (mode != DEMO && !clockSet()) { cmd::error("the clock is not set"); return; }
  uint8_t* b = nullptr;
  size_t n = 0;
  String head;
  {
    Hold hold;
    HoldSky sky(pdMS_TO_TICKS(15));
    if (!sky.got) { cmd::error("busy, ask again"); return; }
    if (!where(a)) { cmd::error("no start area"); return; }
    fly::Tracks* s = tracks();
    bool full = ear->cols() == fly::COLS;
    uint32_t first = made - ear->cols() + (full ? 40 : 0);
    double t0 = ear->timeOf(first), from = t0 + (full ? 40 : 5), to = ear->timeOf(made - 1) - 15;
    for (Keep* k : show.kept) if (k->look && fabs(k->pass.tc - from) < 6) from = k->pass.tc + 6;
    for (int turn = 0; turn < 2; turn++) {  // measured first, then written
      size_t cap = turn ? n : 0, at = 0;
      auto put = [&](size_t k) { at += k; };
      auto room = [&] { return cap > at ? cap - at : 0; };
      put(fly::packArea(b ? b + at : nullptr, room(), a));
      if (mode != DEMO) for (int i = 0; i < lands_; i++) put(fly::packLand(b ? b + at : nullptr, room(), land_[i][0], land_[i][1], land_[i][2]));
      for (Keep* k : show.kept) {
        if (!k->look || k->pass.tc >= from) continue;
        put(fly::packPart(b ? b + at : nullptr, room(), fly::LOOK, k->lookSize));
        if (b) memcpy(b + at, k->look, k->lookSize);
        put(k->lookSize);
      }
      if (s && s->plane) put(fly::packSky(b ? b + at : nullptr, room(), *s, from - 120, to + 60));
      if (turn) break;
      n = at;
      if (!(b = (uint8_t*)ps_malloc(n))) { cmd::error("too little memory"); return; }
    }
    clipSet_[(clipNo_ + 1) % 8] = set_;
    head = "clip " + String(++clipNo_) + " " + first + " " + (made - first) + " " + String(t0, 3) + " " + String(from, 3) + " " + String(to, 3) + " " + run.load();
  }
  cmd::data(head, b, n);
  free(b);
}
bool Engine::result(const String& json) {
  JsonDocument d;
  if (deserializeJson(d, json)) { cmd::error("result needs json"); return true; }
  uint32_t id = d["id"] | 0;
  fly::Area a;
  if (!tasks_ || mode == OFF || !where(a) || id <= clipsFrom_ || id > clipNo_) { cmd::error("that was another place"); return true; }
  Answer n;
  String state = d["state"] | "";
  for (int i = 0; i < 4; i++) if (state == STATES[i]) n.state = (fly::Solver::State)i;
  n.heard = d["heard"] | 0;
  n.unknown = d["unknown"] | 1.0f;
  n.r68 = d["r68"] | -1.0f;
  n.r95 = d["r95"] | -1.0f;
  n.outside = d["outside"] | false;
  n.odd = d["odd"] | false;
  n.set = id + 8 > clipNo_ ? clipSet_[id % 8] : 0;
  fly::Map map;
  map.at(a.lat, a.lon);
  fly::Spot by[3] = {};
  for (JsonVariant v : d["spots"].as<JsonArray>()) {
    if (n.places == 3) break;
    Place p;
    p.lat = v["lat"] | 0.0;
    p.lon = v["lon"] | 0.0;
    p.weight = constrain(v["weight"] | 0.0f, 0.0f, 1.0f);
    p.r68 = std::max(v["r68"] | 0.0f, 1.0f);
    p.r95 = std::max(v["r95"] | 0.0f, 1.0f);
    map.to(p.lat, p.lon, p.x, p.y);
    if (!(fabsf(p.x) < 300000 && fabsf(p.y) < 300000)) continue;
    int k = 0;
    for (JsonVariant w : v["by"].as<JsonArray>()) {  // "N123AB C172", or nothing where no plane fits
      if (k == fly::Solver::LOOKS) break;
      auto& m = by[n.places].by[k++];
      String s = w | "";
      int gap = s.indexOf(' ');
      strlcpy(m.flight, (gap < 0 ? s : s.substring(0, gap)).c_str(), sizeof m.flight);
      if (gap >= 0) strlcpy(m.type, s.substring(gap + 1).c_str(), sizeof m.type);
      m.sure = s.length() ? 1 : 0;
    }
    n.place[n.places++] = p;
  }
  if (!n.places) n.state = fly::Solver::NOTHING;
  if (n.state == fly::Solver::TWO && n.places < 2) n.state = fly::Solver::UNSURE;
  {
    Hold hold;
    bool was = &show.best() == &show.phone;
    fly::Solver::State before = show.best().state;
    show.phone = n;
    fly::Solver& t = *toldPhone_;
    t.state = n.state;
    t.unknown = n.unknown;
    t.r68 = n.r68;
    t.r95 = n.r95;
    t.outside = n.outside;
    t.odd = n.odd;
    t.spots = n.places;
    t.looks = constrain(n.heard, 0, fly::Solver::LOOKS);
    for (int i = 0; i < n.places; i++) {
      const Place& p = n.place[i];
      by[i].lat = p.lat; by[i].lon = p.lon; by[i].x = p.x; by[i].y = p.y; by[i].weight = p.weight; by[i].r68 = p.r68; by[i].r95 = p.r95;
      t.spot[i] = by[i];
    }
    show.phoneOk = n.state != fly::Solver::NOTHING;
    show.phoneNear = around(n, a.radius);
    if (&show.best() == &show.phone && (!was || before != n.state)) newAnswer++, serial++;
  }
  cmd::ok();
  return true;
}
bool Engine::command(const String& verb, const String& args) {
  if (verb == "status") return status();
  if (verb == "columns") { columns(args); return true; }
  if (verb == "sky") { sendSky(constrain(args.toInt() ? args.toInt() : 60, 5, 600)); return true; }
  if (verb == "clip") { clip(); return true; }
  if (verb == "result") return result(args);
  if (verb == "units") {
    if (args != "ft" && args != "m") { cmd::error("units takes ft or m"); return true; }
    setFeet(args == "ft");
    cmd::ok();
    return true;
  }
  if (verb == "area") {
    String a = args, w[3];
    a.trim();
    if (!a.length()) { cmd::error("area needs a town, lat lon [km] [name], auto or off"); return true; }
    if (a == "off") { areaOff(); cmd::ok(); return true; }
    int from = 0, k = 0;
    for (; k < 3 && from < (int)a.length(); k++) {
      int to = a.indexOf(' ', from);
      if (to < 0) to = a.length();
      w[k] = a.substring(from, to);
      from = to + 1;
    }
    auto number = [](const String& s) {
      for (size_t i = 0; i < s.length(); i++) if (!isdigit(s[i]) && s[i] != '.' && !(s[i] == '-' && !i)) return false;
      return s.length() > 0 && s != "-";
    };
    if (number(w[0]) && number(w[1])) {
      double lat = w[0].toDouble(), lon = w[1].toDouble();
      if (fabs(lat) > 85 || fabs(lon) > 180) { cmd::error("that is not on the map"); return true; }
      bool km = number(w[2]);
      String name = km ? from < (int)a.length() ? a.substring(from) : String() : a.substring(std::min<int>(a.length(), w[0].length() + w[1].length() + 2));
      name.trim();
      bool same = home().set && fabs(lat - home_.lat) < 2e-4 && fabs(lon - home_.lon) < 2e-4;  // only the distance is new: a rough place stays one
      setArea(lat, lon, km ? w[2].toInt() : 30, name.length() ? name.substring(0, 60) : String(lat, 2) + ", " + String(lon, 2), same && home_.automatic);
      cmd::ok();
      return true;
    }
    if (!settings.ssid.length()) { cmd::error("Wi-Fi is not set up"); return true; }
    if (!(a == "auto" ? findMe() : findTown(a, true))) { cmd::error("still looking"); return true; }
    cmd::ok();
    return true;
  }
  return false;
}
}  // namespace flyover
