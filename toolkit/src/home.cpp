// The home screen: apps on five shelves, six to a page.
#include "apps.h"
#include "core_internal.h"
#include "extender.h"
#include "guest.h"

namespace home {
static const char* const NAMES[] = {"Signals", "Connect", "Tools", "Play", "Mine"};
static int sel = 0;
static float slide = 0;            // the page moving in from the side, in pixels
static float hx = 4, hy = 46;      // the highlight, on its way to the chosen tile
static int shownPage = -1;

struct Spot { App* app; int page; int cell; uint8_t shelf; };
static std::vector<Spot> spots;

// Every shelf starts on a new page. An empty "Mine" still gets one, with a hint.
static void layout() {
  spots.clear();
  int page = -1;
  for (int s = 0; s < SHELVES; s++) {
    int cell = 6;
    auto put = [&](App* a) {
      if (cell == 6) { cell = 0; page++; }
      spots.push_back({a, page, cell++, (uint8_t)s});
    };
    for (App* a : apps) if (a->shelf == s) put(a);
    if (s != MINE) continue;
    for (App* a : scripts::all()) put(a);
    if (scripts::all().empty()) put(nullptr);
  }
  sel = constrain(sel, 0, (int)spots.size() - 1);
}
void select(App* a) {
  layout();
  for (size_t i = 0; i < spots.size(); i++) if (spots[i].app == a) sel = i;
}
void enter() {
  layout();
  shownPage = -1;
}

static void moveTo(int to) {
  int was = spots[sel].page;
  sel = to;
  if (spots[sel].page != was) slide = spots[sel].page > was ? SCREEN_W : -SCREEN_W;
}
void loop(const Input& in) {
  layout();
  int n = spots.size();
  if (in.turn) { moveTo(((sel + in.turn) % n + n) % n); sfx::tick(); }
  if (in.hold) {  // next shelf
    int s = (spots[sel].shelf + 1) % SHELVES;
    for (int i = 0; i < n; i++) if (spots[i].shelf == s) { moveTo(i); break; }
    sfx::tick();
  }
  if (in.click) {
    App* a = spots[sel].app;
    openApp(a ? a->id : "claude");
    sfx::tone(1200, 40, 0.5f);
  }
}

static void tile(TFT_eSprite& g, App* a, int x, int y, bool on) {
  uint16_t bg = on ? ui::blend(col::panel, a->color, 70) : col::panel;
  if (!on) g.fillRoundRect(x, y, 102, 50, 6, bg);
  ui::icon(g, a->icon, x + 51, y + 17, 24, on ? a->color : ui::blend(col::dim, a->color, 170), bg);
  ui::text(g, ui::fit(g, a->title, 96), x + 51, y + 32, on ? col::text : col::dim, 1, ui::C);
  if ((guest::on() && !strcmp(a->id, "guests")) || (extender::on() && !strcmp(a->id, "extend"))) {
    g.fillRoundRect(x + 70, y + 5, 27, 14, 7, col::good);
    ui::text(g, "ON", x + 84, y + 8, col::bg, 0, ui::C);
  }
}
void draw(TFT_eSprite& g) {
  if (spots.empty()) layout();
  Spot& at = spots[sel];
  uint16_t accent = at.app ? at.app->color : rgb(217, 119, 87);
  ui::header(g, FW_NAME, accent);
  if (!guest::on() && !extender::on()) ui::text(g, roomGlance(), 66, 3, col::dim);  // there is room for it then
  for (int i = 0; i < SHELVES; i++) {
    int x = 4 + i * 63;
    bool on = i == at.shelf;
    if (on) g.fillRoundRect(x, 26, 60, 16, 4, ui::blend(col::panel, accent, 90));
    ui::text(g, NAMES[i], x + 30, 30, on ? col::text : col::dim, 0, ui::C);
  }
  bool moving = ui::ease(slide, 0, 45);
  int off = moving ? (int)slide : 0;
  int tx = 4 + at.cell % 3 * 105, ty = 46 + at.cell / 3 * 52;
  if (shownPage != at.page) { hx = tx; hy = ty; shownPage = at.page; }
  ui::ease(hx, tx, 40);
  ui::ease(hy, ty, 40);
  if (at.app) {
    int x = lroundf(hx) + off, y = lroundf(hy);
    g.fillRoundRect(x, y, 102, 50, 6, ui::blend(col::panel, accent, 70));
    g.drawRoundRect(x, y, 102, 50, 6, accent);
    g.drawRoundRect(x + 1, y + 1, 100, 48, 5, accent);
  }
  int pages = 0, first = -1;
  for (auto& s : spots) {
    if (s.shelf == at.shelf) { if (first < 0) first = s.page; pages = s.page - first + 1; }
    if (s.page == at.page && s.app) tile(g, s.app, 4 + s.cell % 3 * 105 + off, 46 + s.cell / 3 * 52, &s == &at);
  }
  for (int i = 0; pages > 1 && i < pages; i++) g.fillCircle(SCREEN_W - 3, 90 + i * 8 - pages * 4, 1, i == at.page - first ? accent : col::dim);
  if (!at.app) {
    ui::icon(g, Icon::Spark, SCREEN_W / 2 + off, 68, 34, accent, col::bg);
    ui::text(g, "Apps you ask Claude for land here", SCREEN_W / 2 + off, 94, col::text, 1, ui::C);
    ui::text(g, "Press to see how", SCREEN_W / 2 + off, 114, col::dim, 1, ui::C);
  }
  g.fillRect(0, SCREEN_H - ui::FOOT, SCREEN_W, ui::FOOT, col::panel);
  ui::text(g, ui::fit(g, at.app ? at.app->blurb : "Your own apps", 304), SCREEN_W / 2, SCREEN_H - ui::FOOT + 1, col::dim, 1, ui::C);
  static uint16_t lit = 0;
  static uint32_t litAt = 0;
  if (screenDark()) lit = 0;
  else if (lit != accent || millis() - litAt > 1000) { lit = accent; litAt = millis(); leds::fill565(accent, 90); leds::show(); }
}
}  // namespace home
