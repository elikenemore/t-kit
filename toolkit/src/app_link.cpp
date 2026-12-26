// Phone: puts this device's own page on a phone, over home Wi-Fi, a hotspot of its own, or Bluetooth.
#include "apps.h"

namespace {
struct LinkApp : App {
  LinkApp() : App("link", "Phone", "Control it from your phone", Icon::Phone, rgb(217, 119, 87)) {}
  enum Page { PICK, SHOW, OPTIONS } page = PICK;
  ui::List pick, options;
  bool pageCode = false;  // on the hotspot: false = the code to join, true = the code to open the page
  int seenGuests = 0;
  uint32_t since = 0;

  void enter() override {
    pick.clear();
    pick.add("Home Wi-Fi");
    pick.add("Its own hotspot");
    pick.add("Bluetooth");
    pick.add("Off");
    options.clear();
    for (const char* s : {"Show the code again", "Connect another way", "New access code", "Turn off"}) options.add(s);
    show(remote::mode() != remote::OFF);
  }
  void show(bool on) {
    page = on ? SHOW : PICK;
    pageCode = false;
    seenGuests = 0;
    since = millis();
    pick.sel = remote::mode() == remote::BLUETOOTH ? 2 : remote::mode() == remote::HOTSPOT || !settings.ssid.length() ? 1 : 0;
  }
  void use(remote::Mode m) {
    remote::setMode(m);
    show(m != remote::OFF);
  }
  bool keepAwake() override { return page == SHOW && remote::clients() == 0 && millis() - since < 300000; }

  void loop(const Input& in) override {
    if (page == PICK) {
      if (in.back) { if (remote::mode() != remote::OFF) page = SHOW; else goHome(); return; }
      int c = pick.handle(in);
      if (c == 0) {
        if (settings.ssid.length()) use(remote::HOME);
        else { ui::toast("Use the hotspot first. Its page sets up Wi-Fi", col::warn, 3000); pick.sel = 1; }
      }
      if (c == 1) use(remote::HOTSPOT);
      if (c == 2) use(remote::BLUETOOTH);
      if (c == 3) use(remote::OFF);
      return;
    }
    if (page == OPTIONS) {
      if (in.back) { page = SHOW; return; }
      int c = options.handle(in);
      if (c == 0) show(true);
      if (c == 1) page = PICK;
      if (c == 2) { remote::newCode(); show(true); ui::toast("Old code no longer works"); }
      if (c == 3) use(remote::OFF);
      return;
    }
    if (in.back) { goHome(); return; }
    if (in.click) { page = OPTIONS; options.sel = 0; sfx::tick(); return; }
    int g = remote::guests();
    if (g > seenGuests) pageCode = true;  // a phone joined: next step
    seenGuests = g;
    if (in.turn && remote::mode() == remote::HOTSPOT) { pageCode = in.turn > 0; sfx::tick(); }
  }

  static String wifiCode() {  // what phone cameras understand as "join this network"
    return "WIFI:T:WPA;S:" + remote::hotName() + ";P:" + remote::hotPass() + ";;";
  }
  void step(TFT_eSprite& g, int y, const String& label, const String& value, uint16_t c = col::text) {
    ui::text(g, ui::fit(g, label, 172, 0), 142, y, col::dim, 0);
    ui::text(g, ui::fit(g, value, 172), 142, y + 9, c);
  }
  void draw(TFT_eSprite& g) override {
    ui::header(g, page == OPTIONS ? "Phone options" : title, color);
    if (page == PICK) {
      pick.setValue(0, settings.ssid.length() ? ui::ascii(settings.ssid) : String("not set up yet"));
      pick.setValue(1, "works anywhere");
      pick.setValue(2, "Android or PC Chrome");
      pick.draw(g, color);
      ui::footer(g, "Choose", "Connect");
      return;
    }
    if (page == OPTIONS) {
      options.draw(g, color);
      ui::footer(g, "Choose", "Select");
      return;
    }
    remote::Mode m = remote::mode();
    int phones = remote::clients();
    String qr = m == remote::HOTSPOT && !pageCode ? wifiCode() : remote::url();
    if (m == remote::HOME && !settings.ssid.length()) {
      ui::message(g, "Wi-Fi is not set up", "Pick its own hotspot instead. That page\nalso sets up your home Wi-Fi.", color);
      ui::footer(g, "", "Options");
      return;
    }
    if (!qr.length()) {
      ui::spinner(g, SCREEN_W / 2, 62, 16, color);
      ui::text(g, "Joining " + ui::fit(g, ui::ascii(settings.ssid), 200), SCREEN_W / 2, 92, col::text, 1, ui::C);
      if (millis() - since > 15000) ui::text(g, "Still trying. Press for other ways.", SCREEN_W / 2, 114, col::warn, 1, ui::C);
      ui::footer(g, "", "Options");
      return;
    }
    ui::qr(g, qr, 10, 29, 118);
    if (m == remote::HOTSPOT) {
      ui::text(g, pageCode ? "2. Open the page" : "1. Join its Wi-Fi", 142, 30, col::text, 2);
      if (pageCode) { step(g, 56, "OR TYPE THIS ADDRESS", remote::host()); step(g, 86, "ACCESS CODE", remote::code(), color); }
      else { step(g, 56, "NETWORK", remote::hotName()); step(g, 86, "PASSWORD", remote::hotPass(), color); }
    } else {
      ui::text(g, "Scan with a phone", 142, 30, col::text, 2);
      step(g, 56, m == remote::HOME ? "OR TYPE THIS ADDRESS" : "NEEDS CHROME, NOT IPHONE", m == remote::HOME ? remote::host() : String("Then pick T-Kit"));
      step(g, 86, "ACCESS CODE", remote::code(), color);
    }
    uint16_t dot = phones ? col::good : remote::guests() ? col::warn : col::dim;
    g.fillCircle(147, 129, 4, dot);
    ui::text(g, phones ? String(phones) + (phones == 1 ? " connected" : " connected") : remote::guests() ? String("Phone joined") : String("Waiting for a phone"), 158, 121, phones ? col::good : col::dim);
    ui::footer(g, m == remote::HOTSPOT ? (pageCode ? "Step 1" : "Step 2") : "", "Options");
  }

  const char* help() override { return "status | off | home | hotspot | bluetooth | new"; }  // in cmd.cpp
};
}  // namespace
App* linkApp() { static LinkApp a; return &a; }
