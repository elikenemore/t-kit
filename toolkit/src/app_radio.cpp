// Internet radio: plays stations over Wi-Fi through the speaker. player.cpp fetches and decodes the stream,
// this file is what you see: the player, the station lists, near me, search, the sleep timer.
#include <WiFi.h>
#include "apps.h"
#include "player.h"

namespace {
// Tried for 22 s each on 2026-12-25.
struct Preset { const char *name, *kind, *url; };
const Preset PICKED[] = {
  {"NPR News & Talk", "News", "http://npr-ice.streamguys1.com/live.mp3"},
  {"BBC World Service", "News", "http://stream.live.vc.bbcmedia.co.uk/bbc_world_service"},
  {"WNYC 93.9 New York", "News and talk", "http://fm939.wnyc.org/wnycfm"},
  {"WTOP News Washington", "News", "http://playerservices.streamtheworld.com/api/livestream-redirect/WTOPFM.mp3"},
  {"77 WABC New York", "Talk", "http://playerservices.streamtheworld.com/api/livestream-redirect/WABCAM.mp3"},
  {"181.FM Comedy", "Comedy", "http://listen.181fm.com/181-comedy_128k.mp3"},
  {"WQXR New York", "Classical", "http://stream.wqxr.org/wqxr"},
  {"YourClassical", "Classical", "http://cms.stream.publicradio.org/cms.mp3"},
  {"WBGO Newark", "Jazz", "http://ais-sa8.cdnstream1.com/3629_128.mp3"},
  {"Jazz24 Seattle", "Jazz", "http://knkx-live-a.edge.audiocdn.com/6285_128k"},
  {"181.FM The Eagle", "Classic rock", "http://listen.181fm.com/181-eagle_128k.mp3"},
  {"Radio Paradise", "Rock and more", "http://stream.radioparadise.com/mp3-128"},
  {"Hot 108 Jamz", "Hip hop", "http://sc.hot108.com:4000/"},
  {"181.FM Old School", "Hip hop", "http://listen.181fm.com/181-oldschool_128k.mp3"},
  {"SomaFM DEF CON", "Electronic", "http://ice1.somafm.com/defcon-128-mp3"},
  {"FRISKY", "Electronic", "http://stream2.friskyradio.com/frisky_mp3_hi"},
  {"Lofi 24/7", "Lofi", "http://usa9.fastcast4u.com/proxy/jamz?mp=/1"},
  {"SomaFM Groove Salad", "Chill", "http://ice1.somafm.com/groovesalad-128-mp3"},
  {"SomaFM Drone Zone", "Ambient", "http://ice1.somafm.com/dronezone-128-mp3"},
  {"181.FM Kickin Country", "Country", "http://listen.181fm.com/181-kickincountry_128k.mp3"},
  {"KEXP Seattle", "Indie", "http://kexp.streamguys1.com/kexp160.aac"},
  {"WFMU Freeform", "Anything goes", "http://stream0.wfmu.org/freeform-128k"},
  {"WPRB Princeton", "College", "http://wprb.streamguys1.com/live"},
  {"KFJC Foothill College", "College", "http://netcast.kfjc.org/kfjc-128k-mp3"},
};
constexpr int PICKED_N = sizeof PICKED / sizeof *PICKED;

struct Pair { const char *name, *code; };
const Pair GENRES[] = {  // the second part goes into the question to the station list
  {"News", "tag=news&language=english"}, {"Talk", "tag=talk&language=english"}, {"Sports", "tag=sports&language=english"}, {"Pop", "tag=pop"}, {"Rock", "tag=rock"},
  {"Classic rock", "tag=classic%20rock"}, {"Indie", "tag=indie"}, {"Metal", "tag=metal"}, {"Hip hop", "tag=hip%20hop"}, {"Soul", "tag=soul"}, {"Dance", "tag=dance"}, {"House", "tag=house"},
  {"Electronic", "tag=electronic"}, {"Lofi", "tag=lofi"}, {"Ambient", "tag=ambient"}, {"Country", "tag=country"}, {"Folk", "tag=folk"}, {"Blues", "tag=blues"}, {"Jazz", "tag=jazz"},
  {"Classical", "tag=classical"}, {"Soundtracks", "tag=soundtrack"}, {"Reggae", "tag=reggae"}, {"Latin", "tag=latin"}, {"Christian", "tag=christian"}, {"Oldies", "tag=oldies"},
  {"80s", "tag=80s"}, {"90s", "tag=90s"}, {"Comedy", "tag=comedy&language=english"}, {"For kids", "tag=kids"}, {"Christmas", "tag=christmas"}};
const Pair COUNTRIES[] = {
  {"United States", "US"}, {"Canada", "CA"}, {"United Kingdom", "GB"}, {"Ireland", "IE"}, {"Australia", "AU"}, {"New Zealand", "NZ"}, {"Mexico", "MX"},
  {"Argentina", "AR"}, {"Austria", "AT"}, {"Belgium", "BE"}, {"Brazil", "BR"}, {"Bulgaria", "BG"}, {"Chile", "CL"}, {"China", "CN"}, {"Colombia", "CO"}, {"Croatia", "HR"},
  {"Czechia", "CZ"}, {"Denmark", "DK"}, {"Ecuador", "EC"}, {"Finland", "FI"}, {"France", "FR"}, {"Germany", "DE"}, {"Greece", "GR"}, {"Hungary", "HU"}, {"India", "IN"}, {"Indonesia", "ID"},
  {"Italy", "IT"}, {"Jamaica", "JM"}, {"Japan", "JP"}, {"Netherlands", "NL"}, {"Norway", "NO"}, {"Peru", "PE"}, {"Philippines", "PH"}, {"Poland", "PL"}, {"Portugal", "PT"}, {"Romania", "RO"},
  {"Russia", "RU"}, {"Serbia", "RS"}, {"South Africa", "ZA"}, {"Spain", "ES"}, {"Sweden", "SE"}, {"Switzerland", "CH"}, {"Turkey", "TR"}, {"Ukraine", "UA"}, {"Uruguay", "UY"}, {"Venezuela", "VE"}};
const char* const STATES[] = {"Alabama", "Alaska", "Arizona", "Arkansas", "California", "Colorado", "Connecticut", "Delaware", "District of Columbia", "Florida", "Georgia", "Hawaii", "Idaho",
  "Illinois", "Indiana", "Iowa", "Kansas", "Kentucky", "Louisiana", "Maine", "Maryland", "Massachusetts", "Michigan", "Minnesota", "Mississippi", "Missouri", "Montana", "Nebraska", "Nevada",
  "New Hampshire", "New Jersey", "New Mexico", "New York", "North Carolina", "North Dakota", "Ohio", "Oklahoma", "Oregon", "Pennsylvania", "Rhode Island", "South Carolina", "South Dakota",
  "Tennessee", "Texas", "Utah", "Vermont", "Virginia", "Washington", "West Virginia", "Wisconsin", "Wyoming"};
const char* const HOSTS[] = {"http://all.api.radio-browser.info", "http://de1.api.radio-browser.info", "http://fi1.api.radio-browser.info"};
const char* const WHERE = "http://ipwho.is/?fields=success,country_code,region,latitude,longitude";
const char* const AGENT = "User-Agent: ESP32-Radio/1.0";
const uint8_t MINUTES[] = {0, 15, 30, 45, 60, 90, 120};

constexpr int PER = 30, FOUND_MAX = 150, FAV_MAX = 40, BARS = 25;
constexpr int FIVE = 125;  // a list this high shows five rows

struct Station {  // plain memory, so that long lists live in PSRAM
  char name[48] = "", kind[24] = "", url[300] = "";
  int16_t km = -1;  // how far away, -1 = unknown
};
Station station(const String& name, const String& kind, const String& url) {
  Station s;
  strlcpy(s.name, name.c_str(), sizeof s.name);
  strlcpy(s.kind, kind.c_str(), sizeof s.kind);
  strlcpy(s.url, url.c_str(), sizeof s.url);
  return s;
}
String encoded(const String& s) {
  String o;
  for (uint8_t c : s) {
    if (isalnum(c) || strchr("-_.~", c)) o += (char)c;
    else { char h[4]; snprintf(h, sizeof h, "%%%02X", c); o += h; }
  }
  return o;
}
bool clean(const char* url) {  // an address with other letters in it is broken
  for (const char* c = url; *c; c++) if (*c < 33 || *c > 126) return false;
  return true;
}
String hostOf(const char* url) {
  String h = url;
  int a = h.indexOf("//");
  h = a < 0 ? h : h.substring(a + 2);
  for (char c : {'/', '?', ':'}) { int e = h.indexOf(c); if (e >= 0) h = h.substring(0, e); }
  return player::plain(h.c_str());
}
String tidyName(const char* raw, const char* url) {  // people decorate names so that they come first in lists
  String s = player::plain(raw), o;
  int known = 0, lost = 0;
  for (char c : s) {
    if (!o.length() && !isalnum((uint8_t)c) && c != '(' && c != '?') continue;
    if (c == ' ' && o.endsWith(" ")) continue;
    if (isalnum((uint8_t)c)) known++;
    if (c == '?') lost++;
    o += c;
  }
  o.trim();
  return known < 2 || lost > known ? "Station at " + hostOf(url) : o;  // the name is in letters the screen does not have
}

struct RadioApp : App {
  RadioApp() : App("radio", "Radio", "Thousands of stations over Wi-Fi", Icon::Music, rgb(244, 114, 182)) {}
  enum Page : uint8_t { HUB, PLAYER, LIST, GENRE, COUNTRY, STATE, NEAR, SLEEP, DETAILS, ABOUT, NOWIFI } page = HUB, from = HUB, above = HUB;  // from: where the player was opened, above: where the list was opened
  enum Source : uint8_t { NONE, FAVS, PICKS, ASKED, NEARBY, SURPRISE } source = NONE;
  enum Row : uint8_t { NOW, R_FAVS, R_PICKED, R_GENRE, R_COUNTRY, R_NEAR, R_SEARCH, R_SURPRISE, R_SLEEP, R_DETAILS, R_ABOUT };

  // ---- saved in /stations.json
  Station cur;
  std::vector<Station> favs;
  bool on = false;     // it was playing when the app was left
  String place, land;  // near me: state or region, and country code. "" = never asked
  float lat = NAN, lon = NAN;
  bool dirty = false;

  // ---- lists
  ui::List hub, menu, rows;  // menu: genres, countries, states, near me
  uint8_t hubRows[12];
  std::vector<Station> found;
  String listName, query, problem;
  bool loading = false, sent = false, more = false, toCommand = false, playFirst = false;
  int luck = -1;  // which of found was chosen by itself. If it does not play, the next one gets a try
  uint8_t stage = 0, host = 0;  // near me asks twice: around the place, then the whole state
  int offset = 0;
  uint32_t askedAt = 0;
  ui::TextEntry entry;

  // ---- playing
  Station pending;        // from a command while the app was closed
  Source told = NONE;     // the list that was given to a command last, for "play 3"
  String pendingFind;
  player::State seen = player::OFF;
  String seenTitle;
  uint32_t soundAt = 0;   // the last time there was sound
  uint32_t offAt = 0, volAt = 0, volSaveAt = 0, joinAt = 0, traceAt = 0, tickAt = 0, playAt = 0;
  uint8_t sleepSel = 2;
  int demo = 0;
  struct Live { float level[BARS], peak[BARS]; uint8_t hold[BARS]; ui::Trace ahead, wifi; };
  Live* live = nullptr;
  uint32_t drawnAt = 0;
  bool ringLit = false;

  // ================================================================ saved things
  static void put(JsonObject o, const Station& s) { o["n"] = s.name; o["k"] = s.kind; o["u"] = s.url; }
  static Station get(JsonObjectConst o) { return station(o["n"] | "", o["k"] | "", o["u"] | ""); }
  bool load() {
    JsonDocument d;
    favs.clear();
    if (!store::load("/stations.json", d)) return false;
    for (JsonObjectConst o : d["fav"].as<JsonArrayConst>()) {
      Station s = get(o);
      if (s.url[0] && favs.size() < FAV_MAX) favs.push_back(s);
    }
    cur = get(d["last"]);
    on = d["on"] | false;
    place = d["place"] | "";
    land = d["land"] | "";
    lat = d["lat"] | NAN;
    lon = d["lon"] | NAN;
    return true;
  }
  void save() {
    JsonDocument d;
    for (auto& s : favs) put(d["fav"].add<JsonObject>(), s);
    if (cur.url[0]) put(d["last"].to<JsonObject>(), cur);
    d["on"] = on;
    if (place.length() || land.length()) { d["place"] = place; d["land"] = land; }
    if (!isnan(lat)) { d["lat"] = serialized(String(lat, 1)); d["lon"] = serialized(String(lon, 1)); }
    store::save("/stations.json", d);
    dirty = false;
  }
  bool liked() { return demo ? demo == 1 : favIndex(cur.url) >= 0; }
  int favIndex(const char* url) {
    for (size_t i = 0; i < favs.size(); i++) if (!strcmp(favs[i].url, url)) return i;
    return -1;
  }
  // What is kept is what the screen shows, so a favourite needs a name.
  bool favourite(const Station& s, bool want) {
    int i = favIndex(s.url);
    if (!s.url[0]) return false;
    if (want && i < 0) {
      if (favs.size() >= FAV_MAX) { ui::toast("That is the limit: 40 favorites", col::warn); return false; }
      favs.push_back(s);
      ui::toast("Added to favorites");
    } else if (!want && i >= 0) {
      favs.erase(favs.begin() + i);
      ui::toast("Removed from favorites", col::dim);
    }
    save();
    return true;
  }

  // ================================================================ start and stop
  void enter() override {
    bool known = load();
    live = (Live*)ps_calloc(1, sizeof(Live));
    page = !settings.ssid.length() ? NOWIFI : !known ? ABOUT : cur.url[0] ? PLAYER : HUB;
    from = HUB;
    offAt = 0;
    seen = player::OFF;
    seenTitle = "";
    hub.sel = 0;
    if (demo) { setDemo(demo); return; }
    if (page == NOWIFI) return;
    net::connect();
    joinAt = millis();
    if (pending.url[0]) play(pending);
    else if (pendingFind.length()) findAndPlay(pendingFind);
    else if (on && cur.url[0]) play(cur, false);
    pending = Station();
    pendingFind = "";
  }
  void exit() override {
    player::end();
    player::level(1);
    net::cancel(this);
    net::off();
    closeEntry();
    if (ringLit) { leds::off(); ringLit = false; }
    if (volSaveAt) { volSaveAt = 0; saveSettings(); }
    if (dirty && !demo) save();
    loading = toCommand = playFirst = false;
    demo = 0;
    source = NONE;
    if (told != FAVS && told != PICKS) told = NONE;
    offAt = 0;
    free(live);
    live = nullptr;
    std::vector<Station>().swap(found);
    std::vector<Station>().swap(favs);
    for (ui::List* l : {&hub, &menu, &rows}) std::vector<ui::List::Item>().swap(l->items);
  }
  void closeEntry() {
    Input b;
    b.back = true;
    while (entry.active()) entry.handle(b);
  }
  // The screen may go dark, the music goes on. But 10 minutes without a sound (no Wi-Fi) must not empty the battery.
  bool busy() override { return isOpen(this) && player::active() && millis() - soundAt < 600000; }

  void play(const Station& s, bool store = true) {
    Station copy = s;  // s may be in a list that changes
    cur = copy;
    luck = -1;
    bool was = on;
    on = true;
    if (store || !was) save();  // before the sound starts
    else dirty = true;
    player::level(1);
    player::play(cur.url);
    playAt = tickAt = soundAt = millis();
    seenTitle = "";
    if (page != PLAYER) { from = page == LIST ? LIST : HUB; page = PLAYER; }
  }
  void pause() {
    player::stop();
    on = false;
    dirty = true;
  }

  // ================================================================ lists
  int count(Source s) { return s == FAVS ? (demo ? 0 : favs.size()) : s == PICKS ? PICKED_N : s == NONE ? 0 : found.size(); }
  int count() { return count(source); }
  Station at(int i) { return at(source, i); }
  Station at(Source s, int i) {
    if (i < 0 || i >= count(s)) return Station();
    if (s == FAVS) return favs[i];
    if (s == PICKS) return station(PICKED[i].name, PICKED[i].kind, PICKED[i].url);
    return found[i];
  }
  void fillRows() {
    int was = rows.sel;
    rows.clear();
    for (int i = 0; i < count(); i++) {
      Station s = at(i);
      bool mine = !strcmp(s.url, cur.url) && player::active();
      String far = s.km < 0 ? String(s.kind) : land == "US" ? String(lroundf(s.km * 0.6214f)) + " mi" : String(s.km) + " km";
      rows.add(s.name, far, mine ? color : col::text);
      if (mine) rows.setIcon(Icon::Music);
    }
    if (more) { rows.add("More stations", "", col::dim); rows.setIcon(Icon::Plus); }
    rows.sel = constrain(was, 0, max(0, (int)rows.items.size() - 1));
  }
  void openList(Source s, const String& name, Page up) {
    net::cancel(this);
    loading = more = false;
    luck = -1;
    problem = "";
    source = s;
    listName = name;
    above = up;
    found.clear();
    rows.sel = 0;
    fillRows();
    page = LIST;
  }
  // Asks radio-browser.info, a list of stations that volunteers keep up.
  void ask(Source s, const String& name, const String& q, Page up) {
    openList(s, name, up);
    query = q;
    offset = stage = 0;
    playFirst = false;
    next();
  }
  void next() {
    loading = true;
    sent = false;
    problem = "";
    askedAt = millis();
    host = 0;
  }
  void askNear() {
    bool us = land == "US" && place.length();
    ask(NEARBY, !place.length() ? String("Near me") : isnan(lat) ? place : "Near me, " + place,
        us ? "countrycode=US&state=" + encoded(place) + "&stateExact=true" : String(), page == STATE ? NEAR : HUB);
    stage = isnan(lat) ? 1 : 0;
  }
  void send() {
    net::Request r;
    String q = query;
    if (source == NEARBY && !stage) q = "geo_lat=" + String(lat, 1) + "&geo_long=" + String(lon, 1) + "&geo_distance=80000&has_geo_info=true";
    r.url = String(HOSTS[host]) + "/json/stations/search?" + q + "&hidebroken=true&order=clickcount&reverse=true&limit=" + PER + "&offset=" + (source == NEARBY && !stage ? 0 : offset);
    r.headers = AGENT;
    r.maxBytes = 120 * 1024;
    r.timeoutMs = 9000;
    sent = net::fetch(r, [this](int status, const String& body) { answer(status, body); }, this);
  }
  void answer(int status, const String& body) {
    int all = status == 200 ? take(body) : -1;
    if (all < 0) {
      if (host + 1 < (int)(sizeof HOSTS / sizeof *HOSTS)) { host++; sent = false; return; }
      loading = false;
      problem = "The station list does not answer";
      tellList();
      return;
    }
    if (source == NEARBY && !stage) {
      std::sort(found.begin(), found.end(), [](const Station& a, const Station& b) { return a.km < b.km; });
      stage = 1;
      if (query.length()) { sent = false; host = 0; fillRows(); return; }
      all = 0;
    }
    loading = false;
    offset += PER;
    more = all >= PER && (int)found.size() < FOUND_MAX && source != SURPRISE;
    fillRows();
    if ((source == SURPRISE || playFirst) && found.size()) {
      playFirst = false;
      play(found[0]);
      luck = 0;
      from = source == SURPRISE ? HUB : LIST;
    }
    tellList();
  }
  // Adds the stations that can be played. Returns how many there were in the answer, -1 = not a list.
  int take(const String& body) {
    JsonDocument filter, d;
    for (const char* k : {"name", "url_resolved", "codec", "hls", "state", "countrycode", "geo_distance"}) filter[0][k] = true;
    deserializeJson(d, body, DeserializationOption::Filter(filter));  // of a cut answer the first part is still good
    if (!d.is<JsonArray>()) return -1;
    int all = 0;
    for (JsonObjectConst o : d.as<JsonArrayConst>()) {
      all++;
      const char *url = o["url_resolved"] | "", *codec = o["codec"] | "", *cc = o["countrycode"] | "";
      if (o["hls"].as<int>() || (strcmp(codec, "MP3") && strncmp(codec, "AAC", 3))) continue;
      if (strncmp(url, "http", 4) || strlen(url) >= sizeof(Station::url) || (int)found.size() >= FOUND_MAX) continue;
      if (!clean(url)) continue;
      String where = player::plain(!strcmp(cc, "US") ? o["state"] | "" : cc);
      if (!strcmp(cc, "US") && !where.length()) where = "USA";
      if (strcmp(cc, "US")) for (auto& c : COUNTRIES) if (!strcmp(c.code, cc)) where = c.name;
      Station s = station(tidyName(o["name"] | "", url), where, url);
      if (o["geo_distance"].is<float>()) s.km = constrain(o["geo_distance"].as<float>() / 1000, 0.0f, 30000.0f);
      bool twice = false;
      for (auto& f : found) if (!strcmp(f.url, s.url) || !strcasecmp(f.name, s.name)) { twice = true; break; }
      if (!twice) found.push_back(s);
    }
    return all;
  }
  void locate() {  // only after a yes on the screen
    openList(NEARBY, "Near me", HUB);
    loading = sent = true;
    askedAt = millis();
    net::Request r;
    r.url = WHERE;
    r.headers = AGENT;
    r.maxBytes = 2048;
    bool going = net::connected() && net::fetch(r, [this](int status, const String& body) {
      JsonDocument d;
      deserializeJson(d, body);
      const char* cc = d["country_code"] | "";
      if (status != 200 || !(d["success"] | false) || strlen(cc) != 2 || !d["latitude"].is<float>()) {
        loading = false;
        problem = "It could not tell where you are";
        return;
      }
      land = player::plain(cc);
      place = player::plain(d["region"] | "").substring(0, 40);
      place.trim();
      lat = constrain(roundf(d["latitude"].as<float>() * 10) / 10, -90.0f, 90.0f);  // about 10 km: no need to know more
      lon = constrain(roundf(d["longitude"].as<float>() * 10) / 10, -180.0f, 180.0f);
      save();
      page = HUB;
      askNear();
    }, this);
    if (!going) { loading = false; problem = "No internet right now"; }
  }
  void surprise() {
    ask(SURPRISE, "Surprise me", "language=english", HUB);
    offset = random(400);
  }
  void findAndPlay(const String& text) {
    ask(ASKED, "Search: " + player::plain(text.c_str()), "name=" + encoded(text), HUB);
    playFirst = true;
  }

  // ================================================================ menus
  void openHub() {
    page = HUB;
    fillHub();
  }
  void fillHub() {
    int was = hub.sel, n = 0;
    hub.clear();
    auto row = [&](Row r, Icon i, const char* label, const String& value) { hub.add(label, value); hub.setIcon(i); hubRows[n++] = r; };
    if (cur.url[0]) {
      row(NOW, Icon::Music, cur.name, player::active() ? "playing" : "paused");
      if (player::active()) hub.items.back().color = color;
    }
    row(R_FAVS, Icon::Heart, "Favorites", favs.size() && !demo ? String(favs.size()) : String());
    row(R_PICKED, Icon::Star, "Picked stations", String(PICKED_N));
    row(R_GENRE, Icon::Headphones, "By genre", "");
    row(R_COUNTRY, Icon::Tv, "By country", "");
    row(R_NEAR, Icon::Home, "Near me", demo ? String() : place);  // no real place in photographs
    row(R_SEARCH, Icon::Keyboard, "Search by name", "");
    row(R_SURPRISE, Icon::Dice, "Surprise me", "");
    row(R_SLEEP, Icon::Clock, "Sleep timer", offAt ? "off in " + leftText() : String("off"));
    row(R_DETAILS, Icon::Chart, "Stream details", "");
    row(R_ABOUT, Icon::Radio, "What about FM and AM?", "");
    hub.sel = constrain(was, 0, n - 1);
  }
  String leftText() {
    int s = max(0, (int)(offAt - millis())) / 1000;
    return s >= 60 ? String((s + 59) / 60) + " min" : String(s) + " s";
  }
  void openMenu(Page p) {
    page = p;
    menu.clear();
    if (p == GENRE) for (auto& g : GENRES) menu.add(g.name);
    if (p == COUNTRY) {
      menu.add("US states", "pick one", color);
      for (auto& c : COUNTRIES) menu.add(c.name, c.code);
    }
    if (p == STATE) for (const char* s : STATES) { menu.add(s); if (place == s) menu.sel = menu.items.size() - 1; }
    if (p == NEAR) {
      bool known = place.length() || !isnan(lat);
      menu.add(known ? "Look again" : "Yes, find stations near me");
      menu.setIcon(Icon::Home);
      menu.add("Pick a US state myself");
      menu.setIcon(Icon::Knob);
      if (known) { menu.add("Forget my place"); menu.setIcon(Icon::Door); }
    }
  }

  void loop(const Input& in) override {
    player::poll();
    if (demo) { if (in.any()) endDemo(); return; }
    if (page == NOWIFI && settings.ssid.length()) { joinAt = millis(); net::connect(); openHub(); }  // it was set up meanwhile, from the phone or the PC
    if (page != NOWIFI) work();
    if (entry.handle(in)) return;
    switch (page) {
      case PLAYER: inPlayer(in); break;
      case HUB: inHub(in); break;
      case LIST: inList(in); break;
      case GENRE: case COUNTRY: case STATE: case NEAR: inMenu(in); break;
      case SLEEP:
        if (in.back) { openHub(); break; }
        if (in.turn) {
          int was = sleepSel;
          sleepSel = constrain(sleepSel + in.turn, 0, (int)sizeof MINUTES - 1);
          if (was != sleepSel) sfx::tick();
        }
        if (in.click) { sleepIn(MINUTES[sleepSel]); openHub(); }
        break;
      case DETAILS: if (in.back) openHub(); break;
      case ABOUT:
        if (in.back || in.click) { if (in.click && !cur.url[0]) hub.sel = 1; openHub(); }
        break;
      case NOWIFI:
        if (in.back) goHome();
        if (in.click) openApp("link");
        break;
    }
  }
  void sleepIn(int minutes) {
    player::level(1);
    offAt = minutes ? max(1u, (uint32_t)(millis() + minutes * 60000UL)) : 0;
    if (minutes) ui::toast("Music stops in " + String(minutes) + (minutes == 1 ? " minute" : " minutes"));
  }
  void inPlayer(const Input& in) {
    if (in.turn) {
      int v = constrain((int)settings.volume + in.turn, 0, 10);
      volAt = millis();
      if (v != settings.volume) { settings.volume = v; volSaveAt = millis(); }
    }
    if (in.click) {
      if (player::active()) pause();
      else if (cur.url[0]) play(cur, false);
    }
    if (in.hold) favourite(cur, favIndex(cur.url) < 0);
    if (in.back) { if (from == LIST && source != NONE) { page = LIST; fillRows(); } else openHub(); }
  }
  void inHub(const Input& in) {
    if (in.back) { goHome(); return; }
    int c = hub.handle(in);
    if (c < 0) return;
    switch (hubRows[c]) {
      case NOW: from = HUB; page = PLAYER; if (!player::active()) play(cur, false); break;
      case R_FAVS: openList(FAVS, "Favorites", HUB); break;
      case R_PICKED: openList(PICKS, "Picked stations", HUB); break;
      case R_GENRE: openMenu(GENRE); break;
      case R_COUNTRY: openMenu(COUNTRY); break;
      case R_NEAR: if (place.length() || !isnan(lat)) askNear(); else openMenu(NEAR); break;
      case R_SEARCH: entry.open("Station name", "", 40, [this](const String& s) { String t = s; t.trim(); if (t.length()) ask(ASKED, "Search: " + t, "name=" + encoded(t), HUB); }); break;
      case R_SURPRISE: surprise(); break;
      case R_SLEEP: page = SLEEP; if (!offAt) sleepSel = 2; break;
      case R_DETAILS: page = DETAILS; break;
      case R_ABOUT: page = ABOUT; break;
    }
  }
  void inList(const Input& in) {
    if (in.back) {
      if (loading) { net::cancel(this); loading = false; }
      if (above == HUB) openHub();
      else { int keep = menu.sel; Page p = above; openMenu(p); menu.sel = min(keep, (int)menu.items.size() - 1); }
      return;
    }
    if (in.hold && source == NEARBY && !loading) { openMenu(NEAR); return; }
    if (in.click && !count()) {
      if (problem.length()) { if (source == NEARBY && place.isEmpty() && isnan(lat)) openMenu(NEAR); else if (source == NEARBY) askNear(); else next(); }
      else if (source == FAVS) openList(PICKS, "Picked stations", HUB);
      return;
    }
    int c = rows.handle(in);
    if (in.hold && rows.sel < count()) {
      Station s = at(rows.sel);
      favourite(s, favIndex(s.url) < 0);
      fillRows();
      return;
    }
    if (c < 0) return;
    if (c < count()) play(at(c));
    else if (more && !loading) next();
  }
  void inMenu(const Input& in) {
    if (in.back) {
      if (page == STATE) openMenu(above == NEAR ? NEAR : COUNTRY);
      else openHub();
      return;
    }
    int c = menu.handle(in);
    if (c < 0) return;
    if (page == GENRE) ask(ASKED, GENRES[c].name, GENRES[c].code, GENRE);
    else if (page == COUNTRY) {
      if (!c) { above = COUNTRY; openMenu(STATE); }
      else ask(ASKED, COUNTRIES[c - 1].name, String("countrycode=") + COUNTRIES[c - 1].code, COUNTRY);
    } else if (page == STATE) {
      if (above == NEAR) { place = STATES[c]; land = "US"; lat = lon = NAN; save(); askNear(); }
      else ask(ASKED, STATES[c], "countrycode=US&stateExact=true&state=" + encoded(STATES[c]), STATE);
    } else if (c == 0) locate();
    else if (c == 1) { above = NEAR; openMenu(STATE); }
    else { place = land = ""; lat = lon = NAN; save(); ui::toast("Forgotten"); openHub(); }
  }

  // Everything that goes on by itself.
  void work() {
    uint32_t now = millis();
    if (!net::connected()) { if (now - joinAt > 13000) { joinAt = now; net::connect(); } }
    if (loading && !sent) {
      if (net::connected()) send();
      else if (now - askedAt > 25000) { loading = false; problem = "Could not join your Wi-Fi"; tellList(); }
    }
    if (volSaveAt && now - volSaveAt > 3000) { volSaveAt = 0; saveSettings(); }
    if (offAt) {
      int left = offAt - now;
      if (left < 20000) player::level(max(0, left) / 20000.0f);  // the last 20 seconds get quieter
      if (left <= 0) { offAt = 0; pause(); save(); ui::toast("Sleep timer: music off", col::dim, 4000); if (page == HUB) fillHub(); }
    }
    if (now - traceAt < 500) return;
    traceAt = now;
    if (page == HUB) fillHub();
    player::State s = player::state();
    player::Info i = player::info();
    if (s == player::PLAYING) soundAt = now;
    if (live) {
      live->ahead.push(player::active() ? i.ahead : NAN);
      live->wifi.push(net::connected() ? WiFi.RSSI() : NAN);
    }
    if (s == player::PLAYING && i.name.length() > 2 && hostOf(cur.url) == cur.name) {  // an address somebody typed: now it has a name
      String t = tidyName(i.name.c_str(), cur.url).substring(0, sizeof cur.name - 1);
      if (t != cur.name) { strlcpy(cur.name, t.c_str(), sizeof cur.name); save(); }  // some send their address as the name
    }
    if (s == player::FAILED && luck >= 0 && luck + 1 < min(5, (int)found.size())) {
      int try_ = luck + 1;
      Page back = from;
      play(found[try_], false);
      from = back;
      luck = try_;
      return;
    }
    bool changed = s != seen && (s == player::PLAYING || s == player::FAILED);
    if (i.title != seenTitle) { seenTitle = i.title; tickAt = now; changed |= s == player::PLAYING && i.title.length(); }
    seen = s;
    if (!changed) return;
    JsonDocument d;
    d["event"] = "radio";
    d["state"] = stateName(s);
    d["station"] = cur.name;
    if (i.title.length()) d["title"] = i.title;
    if (s == player::FAILED) d["error"] = i.error;
    cmd::event(d);
  }

  // ================================================================ screens
  static uint16_t hue(int b, int n) {  // pink over violet to blue, low notes to high notes
    float t = (float)b / (n - 1) * 2;
    return t < 1 ? ui::blend(rgb(244, 114, 182), rgb(150, 100, 250), t * 255) : ui::blend(rgb(150, 100, 250), rgb(34, 211, 238), (t - 1) * 255);
  }
  // A long text runs through its window. The pause at the start is for reading.
  void ticker(TFT_eSprite& g, const String& s, int x, int y, int w, uint16_t c, int size) {
    int tw = ui::textW(g, s, size);
    if (tw <= w) { ui::text(g, s, x, y, c, size); return; }
    int lap = tw + 36, t = (millis() - tickAt) % (2500 + lap * 30), shift = max(0, t - 2500) / 30;
    g.setViewport(x, y - 1, w, 20, false);
    ui::text(g, s, x - shift, y, c, size);
    if (shift + w > lap) ui::text(g, s, x - shift + lap, y, c, size);
    g.resetViewport();
  }
  player::Info view() {
    if (!demo) return player::info();
    player::Info i;
    i.state = demo == 2 ? player::CONNECTING : demo == 3 ? player::BUFFERING : demo == 4 ? player::FAILED : demo == 5 ? player::OFF : demo == 6 ? player::RETRYING : player::PLAYING;
    if (i.state == player::PLAYING) i.title = demo == 7 ? "The Porch Light Orchestra - Walking Home the Long Way Round in the Rain (Live at the Harbor)" : "Blue Lantern Trio - Slow Train North";
    if (demo == 4) i.error = "This station is gone (404)";
    if (demo == 6) i.error = "The station hung up";
    i.codec = "AAC+";
    i.kbps = 64;
    i.rate = 44100;
    i.channels = 2;
    i.ahead = i.state == player::PLAYING ? 8.4f : i.state == player::BUFFERING ? 1.2f : 0;
    i.ready01 = 0.6f;
    i.bytes = 14200000;
    i.played = demo == 2 || demo == 3 ? 0 : 1834;
    i.load = 0.13f;
    return i;
  }
  void levels(const player::Info& i, float ms) {
    float v[BARS];
    if (demo) for (int b = 0; b < BARS; b++) v[b] = i.state == player::PLAYING ? 0.45f + 0.4f * sinf(b * 0.55f + 1.2f) * cosf(b * 0.21f + demo) : 0;
    else player::spectrum(v, BARS);
    for (int b = 0; b < BARS; b++) {
      float& l = live->level[b];
      if (v[b] > l) l += (v[b] - l) * min(1.0f, ms / 25);
      else l = max(v[b], l - ms / 450);
      float& p = live->peak[b];
      if (l >= p) { p = l; live->hold[b] = 14; }
      else if (live->hold[b]) live->hold[b]--;
      else p = max(l, p - ms / 1100);
    }
  }
  void ring(const player::Info& i) {
    bool wait = i.state != player::OFF && i.state != player::FAILED && i.state != player::PLAYING;
    if (i.state != player::PLAYING && !wait) {
      if (ringLit) leds::off();
      ringLit = false;
      return;
    }
    ringLit = true;
    int at = millis() / 90 % LED_COUNT;
    for (int k = 0; k < LED_COUNT; k++) {
      float m = 0;
      for (int b = k * BARS / LED_COUNT; b < (k + 1) * BARS / LED_COUNT; b++) m = max(m, live->level[b]);
      m = wait ? (k == at ? 0.5f : k == (at + LED_COUNT - 1) % LED_COUNT ? 0.15f : 0) : m * m;
      uint16_t c = hue(k, LED_COUNT);
      leds::set(k, (c >> 11 << 3) * m, ((c >> 5 & 63) << 2) * m, ((c & 31) << 3) * m);
    }
    leds::show();
  }

  void drawPlayer(TFT_eSprite& g, const player::Info& i) {
    using namespace player;
    bool playing = i.state == PLAYING, waiting = !playing && i.state != OFF && i.state != FAILED;
    ui::header(g, offAt ? "Radio, off in " + leftText() : String(title), color);
    // what is on
    constexpr int W = 208;
    ticker(g, cur.name, 12, 30, W, col::text, 2);
    int x = 12;
    if (liked()) { ui::icon(g, Icon::Heart, x + 6, 58, 13, color, col::bg); x += 19; }
    ui::text(g, ui::fit(g, cur.kind, W - 20), x, 50, col::dim);
    String a, b;
    uint16_t ca = ui::blend(color, col::text, 110), cb = col::dim;
    switch (i.state) {
      case PLAYING: {
        int cut = i.title.indexOf(" - ");
        a = cut > 0 ? i.title.substring(cut + 3) : i.title;
        b = cut > 0 ? i.title.substring(0, cut) : String();
        if (!a.length() && i.played > 8) { a = "Live"; b = "This station sends no song names"; }
        break;
      }
      case OFF: a = "Paused"; b = "Press to listen"; break;
      case CONNECTING: a = "Calling the station ..."; break;
      case BUFFERING: a = "Collecting some music first ..."; break;
      case RETRYING: a = i.played ? "Lost it. Trying again ..." : "No luck yet. Trying again ..."; b = i.error; ca = col::warn; break;
      case NO_WIFI: a = "Joining " + ui::ascii(settings.ssid) + " ..."; if (millis() - playAt > 20000) b = "Is that Wi-Fi in reach?"; break;
      case FAILED: a = i.error; b = "Press to try again."; ca = col::bad; break;
    }
    if (i.state == FAILED) {  // why it failed is read once, so it stands still
      int lines = min(ui::paragraph(g, a, 12, 70, W, 2, ca), 2);
      ui::paragraph(g, b, 12, 72 + lines * 17, W, 2, cb);
    } else {
      ticker(g, a, 12, 70, W, ca, 1);
      ticker(g, b, 12, 86, W, cb, 1);
    }
    // volume ring with the play button in it
    constexpr int CX = 270, CY = 65, R = 35;
    ui::gauge(g, CX, CY, R, 7, settings.volume / 10.0f, color, "", "");
    if (demo == 8 || (volAt && millis() - volAt < 1400)) {
      ui::text(g, settings.volume ? String(settings.volume) : String("off"), CX, CY - 12, col::text, 3, ui::C);
    } else if (waiting) ui::spinner(g, CX, CY - 2, 16, color);
    else if (playing) { g.fillRoundRect(CX - 9, CY - 11, 7, 22, 2, col::text); g.fillRoundRect(CX + 2, CY - 11, 7, 22, 2, col::text); }
    else g.fillTriangle(CX - 7, CY - 12, CX - 7, CY + 12, CX + 13, CY, col::text);
    ui::text(g, "volume", CX, CY + 27, col::dim, 0, ui::C);
    // the sound
    constexpr int X0 = 11, PITCH = 12, BASE = 138, TALL = 33;
    for (int k = 0; k < BARS; k++) {
      float v = live->level[k];
      if (waiting) v = 0.12f + 0.10f * sinf(millis() / 160.0f - k * 0.5f);  // something is going on
      int h = 2 + v * (TALL - 2), bx = X0 + k * PITCH;
      uint16_t c = waiting ? col::line : hue(k, BARS);
      if (h < 4) g.fillRect(bx, BASE - h, 9, h, ui::blend(col::bg, c, playing || waiting ? 170 : 90));
      else {
        g.fillRect(bx, BASE - h, 9, h, ui::blend(col::bg, c, 150));
        g.fillRect(bx, BASE - h, 9, max(2, h / 3), c);
      }
      int p = live->peak[k] * (TALL - 2);
      if (!waiting && p > 3) g.fillRect(bx, BASE - p - 4, 9, 2, ui::blend(c, col::text, 120));
    }
    // small print
    String how = playing ? String(i.codec) + "  " + i.kbps + " kbps" + (i.ad ? "  ad break" : "") : String();
    if (!playing && !waiting) return;
    ui::text(g, how, 11, 142, col::dim, 0);
    float full = playing ? i.ahead / 10 : i.state == BUFFERING ? i.ready01 : 0;
    uint16_t c = !playing ? color : i.ahead < 1 ? col::bad : i.ahead < 2.5f ? col::warn : col::good;
    ui::text(g, playing ? "buffer " + String(i.ahead, 1) + " s" : String("buffer"), 220, 142, col::dim, 0, ui::R);
    g.fillRoundRect(226, 143, 82, 5, 2, col::panel2);
    if (full > 0.03f) g.fillRoundRect(226, 143, 82 * min(1.0f, full), 5, 2, c);
  }

  void drawList(TFT_eSprite& g) {
    ui::header(g, listName, color);
    int n = count();
    if (n) {
      rows.draw(g, color, ui::TOP, FIVE);
      if (loading) ui::spinner(g, 300, 138, 9, color);
      bool fav = rows.sel < n && favIndex(at(rows.sel).url) >= 0;
      ui::footer(g, "Choose", rows.sel < n ? "Play" : "Load", "Back", source == NEARBY ? "Place" : rows.sel >= n ? "" : fav ? "Unfavorite" : "Favorite");
      return;
    }
    if (loading) {
      ui::spinner(g, SCREEN_W / 2, 66, 17, color);
      ui::text(g, !net::connected() && !demo ? "Joining " + ui::fit(g, ui::ascii(settings.ssid), 180) + " ..." : source == SURPRISE ? String("Rolling the dice ...") : String("Looking for stations ..."), SCREEN_W / 2, 98, col::text, 1, ui::C);
      ui::text(g, "The list comes from radio-browser.info", SCREEN_W / 2, 118, col::dim, 1, ui::C);
      ui::footer(g, "", "", "Cancel");
      return;
    }
    if (problem.length()) {
      ui::message(g, problem, "Press to try again.", col::warn);
      ui::footer(g, "", "Try again");
    } else if (source == FAVS) {
      ui::icon(g, Icon::Heart, SCREEN_W / 2, 50, 30, ui::blend(col::bg, color, 150), col::bg);
      ui::text(g, "No favorites yet", SCREEN_W / 2, 76, col::text, 2, ui::C);
      ui::text(g, "While a station plays, hold the knob down.", SCREEN_W / 2, 100, col::dim, 1, ui::C);
      ui::text(g, "Then it waits for you here.", SCREEN_W / 2, 118, col::dim, 1, ui::C);
      ui::footer(g, "", "Picked stations");
    } else {
      ui::message(g, "Nothing found", source == NEARBY ? "Hold the knob to choose another place." : "Try fewer letters, or another list.", color);
      ui::footer(g, "", "", "Back", source == NEARBY ? "Place" : "");
    }
  }

  void drawDetails(TFT_eSprite& g, const player::Info& i) {
    ui::header(g, "Stream details", color);
    bool has = i.state != player::OFF && i.rate;
    ui::stat(g, 8, 29, 150, 56, "SOUND WAITING HERE", has ? String(i.ahead, 1) : String("-"), "s", color, &live->ahead, 0, 26);
    int dbm = net::connected() ? WiFi.RSSI() : 0;
    if (demo) dbm = -58;
    ui::stat(g, 162, 29, 150, 56, "WI-FI SIGNAL", dbm ? String(dbm) : String("-"), !dbm ? "" : dbm > -60 ? "strong" : dbm > -72 ? "good" : "weak", rgb(34, 211, 238), &live->wifi, -95, 0);
    auto line = [&](int y, const char* label, const String& value) {
      ui::text(g, label, 12, y, col::dim);
      ui::text(g, ui::fit(g, value, 224), 84, y, col::text);
    };
    if (!has) { ui::text(g, "Play a station to see its numbers.", SCREEN_W / 2, 108, col::dim, 1, ui::C); ui::footer(g, "", ""); return; }
    line(87, "Sound", String(i.codec) + ", " + i.kbps + " kbps, " + String(i.rate / 1000.0f, i.rate % 1000 ? 1 : 0) + " kHz " + (i.channels == 2 ? "stereo" : "mono"));
    line(102, "Internet", String(i.bytes / 1e6f, 1) + " MB so far, " + String(lroundf(i.kbps * 0.45f)) + " MB an hour");
    int gaps = i.dropouts + i.starved;
    line(117, "Trouble", !gaps && !i.reconnects ? String("none") : String(gaps) + (gaps == 1 ? " gap, " : " gaps, ") + i.reconnects + (i.reconnects == 1 ? " new connection" : " new connections"));
    line(132, "Playing", String(i.played / 60) + " min " + String(i.played % 60) + " s, chip " + String(lroundf(i.load * 50)) + "% busy with it");
    ui::footer(g, "", "");
  }

  void drawNear(TFT_eSprite& g) {
    ui::header(g, "Near me", color);
    bool known = menu.items.size() > 2;
    if (known) {
      ui::text(g, "Your place: " + ui::fit(g, place.length() ? place : String("saved"), 170) + (isnan(lat) ? "" : ", roughly"), 12, 30, col::text);
      ui::text(g, "Looking again asks ipwho.is where you are.", 12, 48, col::dim);
      menu.draw(g, color, 72, 78);
    } else {
      ui::paragraph(g, "This asks the website ipwho.is which town your internet address is in, and then asks radio-browser.info for stations around there. Only the rough place is kept, on this device.", 12, 29, 298, 4, col::text);
      menu.draw(g, color, 100, 50);
    }
    ui::footer(g, "Choose", "Select");
  }

  void draw(TFT_eSprite& g) override {
    if (!live) return;
    uint32_t now = millis();
    float ms = min(now - drawnAt, 200u);
    bool dark = now - drawnAt > 400;  // the screen is off, so the ring stays off too
    drawnAt = now;
    player::Info i = view();
    levels(i, ms);
    if (!dark) ring(i);
    if (entry.active()) { entry.draw(g, color); return; }
    switch (page) {
      case PLAYER:
        drawPlayer(g, i);
        ui::footer(g, "Volume", i.state == player::OFF || i.state == player::FAILED ? "Play" : "Pause", from == LIST ? "List" : "Stations", liked() ? "Unfavorite" : "Favorite");
        break;
      case HUB:
        ui::header(g, title, color);
        hub.draw(g, color, ui::TOP, FIVE);
        ui::footer(g, "Choose", "Open", player::active() ? "Stop, leave" : "Home");
        break;
      case LIST: drawList(g); break;
      case GENRE: case COUNTRY: case STATE:
        ui::header(g, page == GENRE ? "Genres" : page == COUNTRY ? "Countries" : "US states", color);
        menu.draw(g, color, ui::TOP, FIVE);
        ui::footer(g, "Choose", "Open");
        break;
      case NEAR: drawNear(g); break;
      case SLEEP: {
        ui::header(g, "Sleep timer", color);
        int m = MINUTES[sleepSel];
        ui::gauge(g, 84, 88, 54, 9, m / 120.0f, color, String(m), m ? "minutes" : "off");
        ui::text(g, offAt ? "Running" : "Fall asleep to it", 168, 42, col::text, 2);
        ui::paragraph(g, offAt ? "The music stops in " + leftText() + ". It gets quieter at the end." : String("The music gets quieter and stops by itself. The screen goes dark sooner."), 168, 66, 146, 5, col::dim);
        ui::footer(g, "Minutes", !m ? "No timer" : offAt ? "Set" : "Start");
        break;
      }
      case DETAILS: drawDetails(g, i); break;
      case ABOUT:
        ui::header(g, "Radio over Wi-Fi", color);
        ui::icon(g, Icon::Wifi, 34, 56, 36, color, col::bg);
        ui::text(g, "Stations over Wi-Fi", 68, 29, col::text, 2);
        ui::paragraph(g, "Thousands of real ones, from all over the world and maybe from your town.", 68, 50, 244, 2, col::dim);
        ui::icon(g, Icon::Radio, 34, 118, 34, ui::blend(col::bg, col::dim, 170), col::bg);
        g.drawWideLine(18, 102, 50, 134, 5, col::bg, col::bg);
        g.drawWideLine(18, 102, 50, 134, 3, col::bad, col::bg);
        ui::text(g, "No FM or AM from the air", 68, 93, col::text, 2);
        ui::paragraph(g, "The radio chip in here hears remotes and sensors, but no music.", 68, 114, 244, 2, col::dim);
        ui::footer(g, "", "Stations");
        break;
      case NOWIFI:
        ui::header(g, title, color);
        ui::icon(g, Icon::Wifi, 40, 58, 40, color, col::bg);
        ui::text(g, "First, set up your Wi-Fi", 84, 32, col::text, 2);
        ui::text(g, "1. Press to open the Phone app.", 84, 54, col::text);
        ui::text(g, "2. Pick \"Its own hotspot\".", 84, 71, col::text);
        ui::text(g, "3. Your phone does the rest.", 84, 88, col::text);
        ui::paragraph(g, "Radio plays over Wi-Fi here. This device cannot hear FM or AM from the air.", 12, 114, 296, 2, col::dim);
        ui::footer(g, "", "Open Phone", "Home");
        break;
    }
  }

  // ================================================================ commands
  static const char* stateName(player::State s) {
    static const char* const N[] = {"paused", "connecting", "buffering", "playing", "retrying", "no wifi", "failed"};
    return N[s];
  }
  void listTo(JsonDocument& d, Source from, const String& name) {
    told = from;
    d["list"] = name;
    if (problem.length() && from != FAVS && from != PICKS) d["error"] = problem;
    JsonArray a = d["stations"].to<JsonArray>();
    int n = count(from), start = from == FAVS || from == PICKS ? 0 : max(0, n - PER - 10);  // after "more" only the newest
    for (int i = start; i < n; i++) {
      Station s = at(from, i);
      JsonObject o = a.add<JsonObject>();
      o["n"] = i + 1;
      o["name"] = s.name;
      if (s.km >= 0) o["km"] = s.km;
      else o["kind"] = s.kind;
    }
    if (from != FAVS && from != PICKS) d["more"] = more;
  }
  void tellList() {
    if (problem.length() && found.size()) ui::toast(problem, col::warn);  // the list itself has no room for it
    if (!toCommand) return;
    toCommand = false;
    JsonDocument d;
    d["event"] = "radio";
    listTo(d, source, listName);
    cmd::event(d);
  }
  void status() {
    JsonDocument d;
    bool open = isOpen(this);
    if (!open) load();
    player::Info i = player::info();
    d["state"] = open ? stateName(i.state) : "closed";
    d["station"] = cur.name;
    d["kind"] = cur.kind;
    d["url"] = cur.url;
    d["favorite"] = favIndex(cur.url) >= 0;
    d["favorites"] = favs.size();
    d["volume"] = settings.volume;
    if (open) {
      d["title"] = i.title;
      if (i.error.length()) d["error"] = i.error;
      d["codec"] = i.codec;
      d["kbps"] = i.kbps;
      d["hz"] = i.rate;
      d["channels"] = i.channels;
      d["buffer_s"] = serialized(String(i.ahead, 1));
      d["played_s"] = i.played;
      d["dropouts"] = i.dropouts;
      d["starved"] = i.starved;
      d["reconnects"] = i.reconnects;
      d["kb"] = i.bytes / 1024;
      d["start_ms"] = i.startMs;
      d["worst_ms"] = i.worstMs;
      d["load"] = serialized(String(i.load, 2));
      d["stack"] = String(i.stackNet) + "/" + i.stackDec;
      d["wifi_dbm"] = net::connected() ? WiFi.RSSI() : 0;
      d["sleep_min"] = offAt ? (int)(offAt - millis() + 59999) / 60000 : 0;
    } else std::vector<Station>().swap(favs);
    cmd::reply(d);
  }
  void started(const Station& s) {
    if (isOpen(this)) { if (demo) endDemo(); play(s); }
    else { pending = s; openApp(id); }
    JsonDocument d;
    d["ok"] = true;
    d["station"] = s.name;
    d["url"] = s.url;
    cmd::reply(d);
  }
  void commandPlay(const String& a) {
    bool open = isOpen(this);
    if (!settings.ssid.length()) { cmd::error("no Wi-Fi is set up. It is done in the Phone app, or with the command: wifi <name><TAB><password>"); return; }
    if (!open) load();
    Station s;
    int n = a.toInt();
    if (!a.length()) { s = cur.url[0] ? cur : station(PICKED[17].name, PICKED[17].kind, PICKED[17].url); }
    else if (a.startsWith("http://") || a.startsWith("https://")) {
      if (a.length() >= sizeof s.url) { cmd::error("that address is too long"); return; }
      if (!clean(a.c_str())) { cmd::error("that address has a space or a special letter in it"); return; }
      s = station(hostOf(a.c_str()), "Your own address", a);
      for (auto& f : favs) if (a == f.url) s = f;
    } else if (n > 0 && String(n) == a) {
      s = at(told ? told : source, n - 1);
      if (!s.url[0]) { cmd::error("no such number. Ask for a list first: picked, favs, genre, country, state or search"); return; }
    } else {
      String want = a;
      want.toLowerCase();
      auto fits = [&](const char* name) { String t = name; t.toLowerCase(); return t.indexOf(want) >= 0; };
      for (auto& f : favs) if (!s.url[0] && fits(f.name)) s = f;
      for (auto& p : PICKED) if (!s.url[0] && fits(p.name)) s = station(p.name, p.kind, p.url);
      if (!s.url[0]) {  // not one of ours: ask the big list and play the best match
        if (a.length() > 60) { cmd::error("that name is too long"); return; }
        if (demo) endDemo();
        if (open) findAndPlay(a);
        else { pendingFind = a; openApp(id); }
        toCommand = true;
        JsonDocument d;
        d["ok"] = true;
        d["searching"] = player::plain(a.c_str());
        cmd::reply(d);
        return;
      }
    }
    started(s);
  }
  template <int N>
  static int named(const Pair (&list)[N], const String& a) {
    for (int i = 0; i < N; i++) if (a.equalsIgnoreCase(list[i].name) || a.equalsIgnoreCase(list[i].code)) return i;
    return -1;
  }
  void names(const char* what, std::function<const char*(int)> name) {
    JsonDocument d;
    d["error"] = String("which one? Say: ") + what + " <name>";
    for (int i = 0; name(i); i++) d["names"].add(name(i));
    cmd::reply(d);
  }
  bool command(const String& verb, const String& args) override {
    static const char* const VERBS[] = {"status", "play", "pause", "stop", "picked", "favs", "fav", "genre", "country", "state", "near", "search", "more", "surprise", "sleep", "demo"};
    bool mine = false, open = isOpen(this);
    for (const char* v : VERBS) mine |= verb == v;
    if (!mine) return false;
    String a = args;
    a.trim();
    if (verb == "demo") {
      if (open && !demo && player::active()) pause();
      demo = constrain(a.toInt(), 1, DEMOS);
      if (open) { setDemo(demo); }
      else openApp(id);
      JsonDocument d;
      d["ok"] = true;
      d["pages"] = DEMOS;
      cmd::reply(d);
      return true;
    }
    if (verb == "status") { status(); return true; }
    if (verb == "play") { commandPlay(a); return true; }
    if (verb == "picked" || verb == "favs") {
      if (!open) load();
      JsonDocument d;  // the screen stays as it is: the phone page asks this too
      listTo(d, verb == "favs" ? FAVS : PICKS, verb == "favs" ? "Favorites" : "Picked stations");
      cmd::reply(d);
      if (!open) std::vector<Station>().swap(favs);
      return true;
    }
    if (!open) { cmd::error("say open radio first"); return true; }
    if (page == NOWIFI) { cmd::error("no Wi-Fi is set up yet"); return true; }
    if (demo) endDemo();
    if (verb == "pause" || verb == "stop") pause();
    else if (verb == "fav") {
      if (!cur.url[0]) { cmd::error("play a station first"); return true; }
      if (!favourite(cur, a == "off" ? false : a == "on" ? true : favIndex(cur.url) < 0)) { cmd::error("there are 40 favorites already"); return true; }
    } else if (verb == "sleep") {
      int m = a.toInt();
      if (m < 0 || m > 600 || (!m && a != "0" && a != "off")) { cmd::error("sleep <minutes 1 to 600>, or sleep off"); return true; }
      sleepIn(m);
    } else {
      if (verb == "genre") {
        int i = named(GENRES, a);
        if (i < 0) { names("genre", [](int k) { return k < (int)(sizeof GENRES / sizeof *GENRES) ? GENRES[k].name : nullptr; }); return true; }
        ask(ASKED, GENRES[i].name, GENRES[i].code, HUB);
      } else if (verb == "country") {
        int i = named(COUNTRIES, a);
        if (i < 0) { names("country", [](int k) { return k < (int)(sizeof COUNTRIES / sizeof *COUNTRIES) ? COUNTRIES[k].name : nullptr; }); return true; }
        ask(ASKED, COUNTRIES[i].name, String("countrycode=") + COUNTRIES[i].code, HUB);
      } else if (verb == "state") {
        const char* s = nullptr;
        for (const char* n : STATES) if (a.equalsIgnoreCase(n)) s = n;
        if (!s) { cmd::error("write the name of a US state in full"); return true; }
        ask(ASKED, s, "countrycode=US&stateExact=true&state=" + encoded(s), HUB);
      } else if (verb == "near") {
        if (!place.length() && isnan(lat)) { cmd::error("the place is not known yet. Someone has to choose it on the device: Radio, Near me. Or use: state <name>"); return true; }
        askNear();
      } else if (verb == "search") {
        if (!a.length() || a.length() > 40) { cmd::error("search <part of a station name>"); return true; }
        ask(ASKED, "Search: " + player::plain(a.c_str()), "name=" + encoded(a), HUB);
      } else if (verb == "more") {
        if (!more || loading) { cmd::error("there are no more"); return true; }
        next();
      } else if (verb == "surprise") surprise();
      toCommand = true;
      JsonDocument d;
      d["ok"] = true;
      d["note"] = "the list comes as an event";
      cmd::reply(d);
      return true;
    }
    cmd::ok();
    return true;
  }
  const char* help() override {
    return "status | play [number in the last list, name or http address] | pause | picked | favs | fav [on|off] | genre <name> | country <name or code> | state <US state> | near | search <text> | more | surprise | sleep <minutes or off>";
  }

  // ================================================================ invented screens, for photographs
  static constexpr int DEMOS = 20;
  void endDemo() {
    demo = 0;
    source = NONE;
    offAt = 0;
    problem = "";
    loading = more = false;
    found.clear();
    live->ahead.clear();
    live->wifi.clear();
    bool was = on;
    load();
    on = was;  // the demo has paused it
    if (settings.ssid.length()) net::connect();
    openHub();
  }
  void setDemo(int n) {
    demo = n;
    net::cancel(this);
    closeEntry();
    toCommand = playFirst = false;
    memset(live->level, 0, sizeof live->level);
    memset(live->peak, 0, sizeof live->peak);
    cur = station(n == 7 ? "Harbor Lights Community Radio 101.7" : "Harbor Jazz", n == 7 ? "Vermont" : "Jazz", "demo:0");
    from = HUB;
    volAt = 0;
    loading = more = false;
    problem = "";
    offAt = n == 1 || n == 16 ? millis() + 24 * 60000 : 0;
    found.clear();
    hub.sel = menu.sel = rows.sel = 0;
    page = PLAYER;
    if (n == 9) openHub();
    if (n == 10) {
      static const Pair S[] = {{"Harbor Jazz", "Vermont"}, {"Night Owl Radio", "New York"}, {"Radio Blau", "Germany"}, {"The Quiet Hour", "United Kingdom"}, {"Smooth Lantern FM", "California"}, {"Brass and Strings", "Ohio"}, {"Cafe Azul", "Spain"}};
      openList(ASKED, "Jazz", GENRE);
      for (auto& s : S) found.push_back(station(s.name, s.code, String("demo:") + found.size()));
      more = true;
      fillRows();
    }
    if (n == 11) { openList(ASKED, "Jazz", GENRE); loading = true; }
    if (n == 12) openList(FAVS, "Favorites", HUB);
    if (n == 13) { openList(ASKED, "Jazz", GENRE); problem = "The station list does not answer"; }
    if (n == 14) openMenu(GENRE);
    if (n == 15) { page = NEAR; menu.clear(); menu.add("Yes, find stations near me"); menu.setIcon(Icon::Home); menu.add("Pick a US state myself"); menu.setIcon(Icon::Knob); }
    if (n == 16) { page = SLEEP; sleepSel = 2; }
    if (n == 17) {
      page = DETAILS;
      for (int k = 0; k < ui::Trace::N; k++) { live->ahead.push(8.5f + 1.5f * sinf(k * 0.2f) + (k % 7) * 0.12f); live->wifi.push(-58 + 4 * sinf(k * 0.13f) + k % 5); }
    }
    if (n == 18) page = ABOUT;
    if (n == 19) page = NOWIFI;
    if (n == 20) openMenu(COUNTRY);
  }
};
}  // namespace
App* radioApp() { static RadioApp a; return &a; }
