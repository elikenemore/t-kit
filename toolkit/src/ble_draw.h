#pragma once
// The pictures of the Bluetooth app: list rows with coloured icons, earbuds, a mouse, a keyboard, the way to a device.
#include "ble_decode.h"
#include "core.h"

namespace ble {
constexpr uint16_t ACCENT = rgb(129, 140, 248);

struct Look { Icon icon; uint16_t color; };
inline Look looks(Kind k) {
  static const Look t[] = {
      {Icon::Phone, rgb(96, 165, 250)}, {Icon::Phone, rgb(203, 213, 225)}, {Icon::Headphones, rgb(244, 114, 182)}, {Icon::Speaker, rgb(251, 146, 60)}, {Icon::Mouse, rgb(74, 222, 128)}, {Icon::Keyboard, rgb(45, 212, 191)},
      {Icon::Watch, rgb(192, 132, 252)}, {Icon::Heart, rgb(248, 90, 90)}, {Icon::Tag, rgb(251, 191, 36)}, {Icon::Tv, rgb(56, 189, 248)}, {Icon::Laptop, rgb(150, 160, 255)}, {Icon::Sensor, rgb(163, 230, 53)},
      {Icon::Light, rgb(253, 224, 71)}, {Icon::Game, rgb(232, 121, 249)}, {Icon::Car, rgb(125, 211, 200)}, {Icon::Home, rgb(110, 231, 183)}, {Icon::Radio, rgb(214, 180, 130)}, {Icon::Ble, rgb(140, 150, 172)}};
  return t[k < KINDS ? k : OTHER];
}
inline uint16_t nearColor(float dbm) { return isnan(dbm) ? col::dim : dbm > -62 ? col::good : dbm > -76 ? col::warn : col::bad; }

struct Line { Icon icon; uint16_t color; String label, value; float dbm = NAN; uint16_t valueColor = col::dim; };
// Rows of 24 px in the style of ui::List, with a colour for each icon. h / 24 rows are shown, top keeps the place.
template <class F> void lines(TFT_eSprite& g, int x, int y, int w, int h, int n, int sel, int& top, F row) {
  constexpr int ROW = 24;
  const int fit = max(1, h / ROW);
  if (sel < top) top = sel;
  if (sel >= top + fit) top = sel - fit + 1;
  top = constrain(top, 0, max(0, n - fit));
  if (n > fit) {
    const int th = max(10, h * fit / n);
    g.fillRoundRect(x + w - 3, y, 3, h, 1, col::panel);
    g.fillRoundRect(x + w - 3, y + (h - th) * top / (n - fit), 3, th, 1, ACCENT);
    w -= 7;
  }
  for (int i = top; i < min(n, top + fit); i++) {
    const Line l = row(i);
    const int ry = y + (i - top) * ROW;
    const uint16_t back = i == sel ? ui::blend(col::panel, l.color, 60) : col::bg;
    if (i == sel) {
      g.fillRoundRect(x, ry, w, ROW - 1, 5, back);
      g.fillRoundRect(x, ry, 4, ROW - 1, 2, l.color);
    }
    ui::icon(g, l.icon, x + 19, ry + 11, 16, i == sel ? l.color : ui::blend(col::bg, l.color, 190), back);
    int right = x + w - 8;
    if (!isnan(l.dbm)) { ui::bars(g, right - 28, ry + 3, l.dbm, l.color); right -= 38; }
    if (l.value.length()) right -= ui::text(g, ui::fit(g, l.value, w * 45 / 100), right, ry + 3, i == sel && l.valueColor == col::dim ? col::text : l.valueColor, 1, ui::R) + 8;
    ui::text(g, ui::fit(g, l.label, right - x - 34), x + 34, ry + 3);
  }
}

inline void bolt(TFT_eSprite& g, int x, int y, uint16_t c) {  // charging, 7 x 11
  g.fillTriangle(x + 4, y, x, y + 6, x + 4, y + 6, c);
  g.fillTriangle(x + 2, y + 5, x + 6, y + 5, x + 2, y + 11, c);
}
inline uint16_t cellColor(int pct) { return pct < 0 ? col::dim : pct <= 15 ? col::bad : pct <= 35 ? col::warn : col::good; }
inline void cell(TFT_eSprite& g, int x, int y, int pct, bool charging = false) {  // battery with its number, starts at x
  g.drawRoundRect(x, y + 3, 22, 11, 2, col::dim);
  g.fillRect(x + 22, y + 6, 2, 5, col::dim);
  if (pct > 0) g.fillRect(x + 2, y + 5, max(1, 18 * pct / 100), 7, cellColor(pct));
  int at = x + 29;
  if (charging) { bolt(g, at, y + 3, col::warn); at += 11; }
  ui::text(g, pct < 0 ? String("--") : String(pct) + "%", at, y, pct < 0 ? col::dim : col::text);
}
inline int cellW(TFT_eSprite& g, int pct, bool charging = false) { return 29 + (charging ? 11 : 0) + ui::textW(g, pct < 0 ? String("--") : String(pct) + "%"); }

// The kind in a round badge. ring = battery around it, -1 = none
inline void badge(TFT_eSprite& g, int cx, int cy, int r, Look k, int ring = -1) {
  const uint16_t in = ui::blend(col::panel, k.color, 45);
  g.fillSmoothCircle(cx, cy, r, in, col::bg);
  if (ring >= 0) {
    g.drawArc(cx, cy, r + 5, r + 2, 0, 360, col::panel2, col::bg);
    const int w = 360 * min(ring, 100) / 100;
    if (w >= 360) g.drawArc(cx, cy, r + 5, r + 2, 0, 360, cellColor(ring), col::bg);
    else if (w > 2) {  // from the top, clockwise
      if (w <= 180) g.drawArc(cx, cy, r + 5, r + 2, 180, 180 + w == 360 ? 359 : 180 + w, cellColor(ring), col::bg);
      else { g.drawArc(cx, cy, r + 5, r + 2, 180, 359, cellColor(ring), col::bg); g.drawArc(cx, cy, r + 5, r + 2, 0, w - 180, cellColor(ring), col::bg); }
    }
  }
  ui::icon(g, k.icon, cx, cy, r * 11 / 10, k.color, in);
}

// ---------------------------------------------------------------- earbuds and their case
inline void bud(TFT_eSprite& g, int cx, int cy, bool right, bool there, bool inEar) {
  const int s = right ? -1 : 1;  // the tip points inwards
  const uint16_t body = there ? rgb(236, 240, 248) : ui::blend(col::bg, rgb(236, 240, 248), 70), shade = ui::blend(col::bg, body, 160), dark = ui::blend(col::bg, body, 60);
  if (inEar) {
    const int beat = millis() / 260 % 4;
    for (int k = 0; k < 3; k++) {
      const int r = 20 + k * 5;
      const uint16_t c = ui::blend(col::bg, ACCENT, k < beat ? 200 - k * 45 : 40);
      if (right) g.drawArc(cx, cy, r, r - 2, 235, 305, c, col::bg); else g.drawArc(cx, cy, r, r - 2, 55, 125, c, col::bg);
    }
  }
  g.fillSmoothCircle(cx + s * 12, cy + 3, 7, shade, col::bg);
  g.fillSmoothRoundRect(cx - s * 5 - 4, cy + 2, 9, 34, 4, body, col::bg);
  g.fillSmoothCircle(cx, cy, 13, body, col::bg);
  g.fillSmoothRoundRect(cx - s * 4 - 2, cy - 7, 5, 9, 2, dark, body);
  g.fillRect(cx - s * 5 - 2, cy + 33, 5, 2, shade);
}
inline void budCase(TFT_eSprite& g, int cx, int cy, bool there, bool open, int lamp) {  // lamp: the battery level it glows for, -1 = dark
  const uint16_t body = there ? rgb(236, 240, 248) : ui::blend(col::bg, rgb(236, 240, 248), 70), shade = ui::blend(col::bg, body, 150);
  if (open) {
    g.fillSmoothRoundRect(cx - 31, cy - 32, 62, 22, 10, shade, col::bg);
    g.fillRect(cx - 27, cy - 12, 54, 5, ui::blend(col::bg, body, 70));
    g.fillSmoothRoundRect(cx - 31, cy - 8, 62, 34, 13, body, col::bg);
    g.fillRect(cx - 31, cy - 8, 62, 10, body);
  } else {
    g.fillSmoothRoundRect(cx - 31, cy - 22, 62, 47, 17, body, col::bg);
    g.fillRect(cx - 31, cy - 5, 62, 2, shade);
  }
  g.fillSmoothCircle(cx, cy + 7, 2, lamp < 0 ? shade : lamp > 30 ? rgb(40, 180, 90) : rgb(230, 140, 20), body);
}
inline void centred(TFT_eSprite& g, int cx, int y, int pct, bool charging) { cell(g, cx - cellW(g, pct, charging) / 2, y, pct, charging); }

// ---------------------------------------------------------------- a mouse with live buttons and wheel
inline void mouse(TFT_eSprite& g, int cx, int y, int w, int h, uint32_t buttons, float turned, uint16_t c) {
  const int x = cx - w / 2, r = w * 45 / 100, split = h * 42 / 100;
  const uint16_t body = col::panel2, edge = ui::blend(col::panel2, col::text, 90);
  g.fillSmoothRoundRect(x, y, w, h, r, body, col::bg);
  for (int b = 0; b < 2; b++) {
    if (!(buttons >> b & 1)) continue;
    for (int i = 1; i < split; i++) {  // line by line, inside the round shoulder
      const int in = i < r ? r - (int)sqrtf(r * r - (r - i) * (r - i)) + 1 : 1;
      g.drawFastHLine(b ? cx + 1 : x + in, y + i, w / 2 - in, c);
    }
  }
  g.drawSmoothRoundRect(x, y, r, r - 1, w, h, edge, col::bg);
  g.drawFastVLine(cx, y + 1, split, edge);
  g.drawFastHLine(x + 1, y + split, w - 2, edge);
  // wheel: the notches move with it
  const int wx = cx - 4, wy = y + 9, wh = split - 15;
  g.fillRoundRect(wx - 1, wy - 1, 10, wh + 2, 4, col::bg);
  g.fillRoundRect(wx, wy, 8, wh, 3, buttons & 4 ? c : col::dim);
  const int shift = ((int)lroundf(turned * 3) % 5 + 5) % 5;
  for (int k = shift; k < wh; k += 5) g.drawFastHLine(wx + 1, wy + k, 6, col::bg);
  for (int b = 3; b < 5; b++) g.fillRoundRect(x - 3, y + split + 5 + (4 - b) * 11, 5, 9, 2, buttons >> b & 1 ? c : edge);  // back and forward sit on the left
}

// ---------------------------------------------------------------- a whole keyboard, the pressed keys lit
inline void keyboard(TFT_eSprite& g, int x, int y, const uint8_t* key, int keys, uint8_t mods, uint16_t c) {
  struct K { uint8_t use, w; };  // w in quarters of a key, use 0 = a gap
  static const K rows[6][24] = {
      {{0x29, 4}, {0, 4}, {0x3A, 4}, {0x3B, 4}, {0x3C, 4}, {0x3D, 4}, {0, 2}, {0x3E, 4}, {0x3F, 4}, {0x40, 4}, {0x41, 4}, {0, 2}, {0x42, 4}, {0x43, 4}, {0x44, 4}, {0x45, 4}, {0, 1}, {0x46, 4}, {0x47, 4}, {0x48, 4}},
      {{0x35, 4}, {0x1E, 4}, {0x1F, 4}, {0x20, 4}, {0x21, 4}, {0x22, 4}, {0x23, 4}, {0x24, 4}, {0x25, 4}, {0x26, 4}, {0x27, 4}, {0x2D, 4}, {0x2E, 4}, {0x2A, 8}, {0, 1}, {0x49, 4}, {0x4A, 4}, {0x4B, 4}, {0, 1}, {0x53, 4}, {0x54, 4}, {0x55, 4}, {0x56, 4}},
      {{0x2B, 6}, {0x14, 4}, {0x1A, 4}, {0x08, 4}, {0x15, 4}, {0x17, 4}, {0x1C, 4}, {0x18, 4}, {0x0C, 4}, {0x12, 4}, {0x13, 4}, {0x2F, 4}, {0x30, 4}, {0x31, 6}, {0, 1}, {0x4C, 4}, {0x4D, 4}, {0x4E, 4}, {0, 1}, {0x5F, 4}, {0x60, 4}, {0x61, 4}, {0x57, 4}},
      {{0x39, 7}, {0x04, 4}, {0x16, 4}, {0x07, 4}, {0x09, 4}, {0x0A, 4}, {0x0B, 4}, {0x0D, 4}, {0x0E, 4}, {0x0F, 4}, {0x33, 4}, {0x34, 4}, {0x28, 9}, {0, 14}, {0x5C, 4}, {0x5D, 4}, {0x5E, 4}},
      {{0xE1, 9}, {0x1D, 4}, {0x1B, 4}, {0x06, 4}, {0x19, 4}, {0x05, 4}, {0x11, 4}, {0x10, 4}, {0x36, 4}, {0x37, 4}, {0x38, 4}, {0xE5, 11}, {0, 5}, {0x52, 4}, {0, 5}, {0x59, 4}, {0x5A, 4}, {0x5B, 4}, {0x58, 4}},
      {{0xE0, 5}, {0xE3, 5}, {0xE2, 5}, {0x2C, 25}, {0xE6, 5}, {0xE7, 5}, {0x65, 5}, {0xE4, 5}, {0, 1}, {0x50, 4}, {0x51, 4}, {0x4F, 4}, {0, 1}, {0x62, 8}, {0x63, 4}}};
  g.fillRoundRect(x - 4, y - 4, 314, 86, 6, col::panel);
  for (int r = 0; r < 6; r++) {
    int q = 0;
    for (auto& k : rows[r]) {
      if (!k.w) break;
      if (k.use) {
        bool on = k.use >= 0xE0 && mods >> (k.use - 0xE0) & 1;
        for (int i = 0; i < keys; i++) on |= key[i] == k.use;
        const int kx = x + q * 34 / 10, kw = (q + k.w) * 34 / 10 - q * 34 / 10 - 2, ky = y + r * 13;
        g.fillRoundRect(kx, ky, kw, 11, 2, on ? c : col::panel2);
        if (on) g.drawRoundRect(kx - 1, ky - 1, kw + 2, 13, 3, col::text);
      }
      q += k.w;
    }
  }
}

// ---------------------------------------------------------------- small scenes
inline void tkit(TFT_eSprite& g, int cx, int cy) {  // this device
  g.fillSmoothRoundRect(cx - 24, cy - 14, 48, 28, 5, col::panel2, col::bg);
  g.drawRoundRect(cx - 24, cy - 14, 48, 28, 5, col::dim);
  g.fillRect(cx - 20, cy - 10, 27, 20, ui::blend(col::bg, ACCENT, 90));
  ui::icon(g, Icon::Ble, cx - 7, cy, 14, ACCENT, ui::blend(col::bg, ACCENT, 90));
  g.fillSmoothCircle(cx + 15, cy, 6, col::dim, col::panel2);
}
inline void waves(TFT_eSprite& g, int x, int y, bool toLeft, uint16_t c, int n = 4) {  // something calls out
  const int beat = millis() / 220 % (n + 1);
  for (int k = 0; k < n; k++) {
    const int r = 8 + k * 7;
    const uint16_t f = ui::blend(col::bg, c, k < beat ? 230 - k * 35 : 45);
    if (toLeft) g.drawArc(x, y, r, r - 2, 55, 125, f, col::bg); else g.drawArc(x, y, r, r - 2, 235, 305, f, col::bg);
  }
}
inline void hop(TFT_eSprite& g, int x0, int x1, int y, uint16_t c, bool done) {  // the way between two things
  if (done) { g.fillRect(x0, y - 1, x1 - x0, 2, c); return; }
  const int step = 12, shift = millis() / 40 % step;
  for (int x = x0 - step + shift; x < x1; x += step)
    if (x >= x0 && x <= x1 - 4) g.fillRect(x, y - 1, 5, 3, ui::blend(col::bg, c, 90 + 150 * (x - x0) / (x1 - x0)));
}
inline void cross(TFT_eSprite& g, int cx, int cy, int r) {
  g.drawWideLine(cx - r, cy - r, cx + r, cy + r, 4, col::bad, col::bg);
  g.drawWideLine(cx - r, cy + r, cx + r, cy - r, 4, col::bad, col::bg);
}
inline void ripple(TFT_eSprite& g, int cx, int cy, int from, int to, uint16_t c) {  // waiting for something to call
  for (int k = 0; k < 3; k++) {
    const float f = (millis() % 2400 / 2400.0f + k / 3.0f);
    const float p = f - (int)f;
    g.drawCircle(cx, cy, from + (to - from) * p, ui::blend(c, col::bg, 90 + 165 * p));
  }
}
inline void dots(TFT_eSprite& g, int n, int at, uint16_t c) {  // which page of how many
  const int x = SCREEN_W / 2 - (n - 1) * 5;
  for (int i = 0; i < n; i++) g.fillCircle(x + i * 10, 147, i == at ? 2 : 1, i == at ? c : col::dim);
}

// The answer to "can it read what my mouse is sending", as five pictures.
constexpr int CARDS = 5;
inline void answerCard(TFT_eSprite& g, int page) {
  static const char* const head[] = {"In the open", "Once it is connected", "Mice with a USB stick", "Music and calls", "What pairing shows"};
  static const char* const body[] = {
      "Every Bluetooth thing calls out now and then: its name, its maker, sometimes a battery level. T-Kit hears all of that. It is what the radar shows.",
      "A mouse or headset in use talks only to its own phone or PC. That talk is scrambled and jumps between channels. No one nearby can read it, not even T-Kit.",
      "They have a private radio of their own, not Bluetooth. T-Kit has no ear for it, so nothing shows up, even right beside the mouse.",
      "Sound mostly travels over the older Bluetooth, which this chip cannot hear. Many headphones also call out in the new way: then you see battery and state.",
      "Pair a mouse or keyboard with T-Kit and it tells everything: each move, click and key, how often it reports, its battery. Click to try it."};
  const int y = 60;
  ui::text(g, head[page], 10, 28, ACCENT, 2);
  const Look m = looks(MOUSE), h = looks(HEADPHONES), pc = looks(LAPTOP);
  if (page == 0) {
    ui::icon(g, h.icon, 62, y + 2, 24, h.color, col::bg);
    ui::icon(g, m.icon, 110, y + 2, 22, m.color, col::bg);
    ui::icon(g, Icon::Watch, 154, y + 2, 22, looks(WATCH).color, col::bg);
    waves(g, 172, y + 2, false, ACCENT, 3);
    tkit(g, 250, y + 2);
  } else if (page == 1) {
    ui::icon(g, m.icon, 52, y + 2, 24, m.color, col::bg);
    for (int k = 0; k < 12; k++) {  // pieces of data on changing channels
      const uint32_t t = millis() / 120 + k, at = t * 2654435761u >> 28;
      g.fillRect(76 + k * 9, y - 10 + at * 3 / 2, 6, 4, ui::blend(col::bg, m.color, 90 + (k * 53 + t * 31) % 160));
    }
    ui::lock(g, 190, y - 4, col::warn);
    ui::icon(g, pc.icon, 220, y + 2, 26, pc.color, col::bg);
    tkit(g, 282, y + 2);
    cross(g, 282, y + 2, 9);
  } else if (page == 2) {
    ui::icon(g, m.icon, 60, y + 2, 24, m.color, col::bg);
    hop(g, 80, 128, y + 2, col::warn, false);
    g.fillRoundRect(134, y - 5, 22, 14, 2, col::panel2);  // the stick
    g.drawRoundRect(134, y - 5, 22, 14, 2, col::dim);
    g.fillRect(156, y - 2, 10, 8, col::dim);
    ui::icon(g, pc.icon, 190, y + 2, 26, pc.color, col::bg);
    tkit(g, 262, y + 2);
    cross(g, 262, y + 2, 9);
  } else if (page == 3) {
    ui::icon(g, Icon::Phone, 52, y + 2, 24, looks(PHONE).color, col::bg);
    for (int k = 0; k < 9; k++) {
      const int t = 3 + 8 * fabsf(sinf(millis() / 240.0f + k * 0.9f));
      g.fillRect(74 + k * 7, y + 2 - t, 4, 2 * t, h.color);
    }
    ui::icon(g, h.icon, 156, y + 2, 26, h.color, col::bg);
    waves(g, 174, y + 2, false, ACCENT, 3);
    tkit(g, 250, y + 2);
  } else {
    ui::icon(g, m.icon, 70, y + 2, 26, m.color, col::bg);
    hop(g, 90, 146, y + 2, col::good, false);
    tkit(g, 176, y + 2);
    ui::icon(g, Icon::Keyboard, 252, y + 2, 28, looks(KEYBOARD).color, col::bg);
  }
  ui::paragraph(g, body[page], 10, 82, 302, 4, col::text);
}
}  // namespace ble
