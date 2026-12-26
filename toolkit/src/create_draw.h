#pragma once
// Pictures for Create and Guest Wi-Fi. Angles are in degrees, 0 = up, clockwise.
#include "core.h"

namespace art {
using G = TFT_eSprite;
constexpr Icon after(int k) { return (Icon)((int)Icon::Door + k); }
constexpr Icon FRIENDS = after(1), PENCIL = after(2), MASK = after(3), ROPE = after(4), BOLT = after(5), QUESTION = after(6), CROWN = after(7), GLOBE = after(8), WAYS = after(9);
inline int px(float cx, float r, float deg) { return lroundf(cx + r * sinf(deg * DEG_TO_RAD)); }
inline int py(float cy, float r, float deg) { return lroundf(cy - r * cosf(deg * DEG_TO_RAD)); }
inline void line(G& g, float cx, float cy, float r1, float r2, float deg, float w, uint16_t c, uint16_t bg = col::bg) {
  float s = sinf(deg * DEG_TO_RAD), k = cosf(deg * DEG_TO_RAD);
  g.drawWideLine(cx + r1 * s, cy - r1 * k, cx + r2 * s, cy - r2 * k, w, c, bg);
}
inline void arc(G& g, int cx, int cy, int r, int th, float from, float to, uint16_t c, uint16_t bg = col::bg) {  // clockwise
  int a = (int)(from + 180 + 720) % 360, b = (int)(to + 180 + 720) % 360;
  if (to - from >= 359) { g.drawSmoothArc(cx, cy, r, r - th, 0, 360, c, bg); return; }
  if (to - from >= 1 && a != b) g.drawSmoothArc(cx, cy, r, r - th, a, b, c, bg, true);
}

// A knob seen from above: turns with the real one.
inline void dial(G& g, int cx, int cy, int r, float deg, uint16_t c, bool down = false) {
  g.fillSmoothCircle(cx, cy, r, col::panel, col::bg);
  for (int i = 0; i < 24; i++) line(g, cx, cy, r - 6, r - 2, i * 15 + deg, i % 6 ? 1.5f : 3, i % 6 ? col::line : ui::blend(col::line, c, 130), col::panel);
  int in = r - (down ? 12 : 9);
  g.fillSmoothCircle(cx, cy, in, down ? ui::blend(col::panel2, c, 110) : col::panel2, col::panel);
  g.fillSmoothCircle(px(cx, in - 6, deg), py(cy, in - 6, deg), 3, c, col::panel2);
}

inline void steering(G& g, int cx, int cy, int r, float deg, uint16_t c, bool down) {
  uint16_t rim = ui::blend(c, col::text, 40), spoke = ui::blend(col::panel2, c, 60);
  for (int a : {90, 180, 270}) line(g, cx, cy, 8, r - 6, a + deg, 9, spoke);
  g.drawSmoothArc(cx, cy, r, r - 9, 0, 360, rim, col::bg);
  for (int a : {-40, 40, 140, 220}) line(g, cx, cy, r - 7, r - 2, a + deg, 2, ui::blend(col::bg, rim, 110), rim);
  arc(g, cx, cy, r, 9, deg - 7, deg + 7, col::text);  // the stripe that shows where the middle is
  g.fillSmoothCircle(cx, cy, 14, down ? c : col::panel2, col::bg);
}

inline void cross(G& g, int cx, int cy, int s, int lit, uint16_t c) {  // lit: 0 none, 1 up, 2 right, 3 down, 4 left
  int w = s * 2 / 3;
  g.fillRoundRect(cx - w / 2, cy - s, w, s * 2, 6, col::panel2);
  g.fillRoundRect(cx - s, cy - w / 2, s * 2, w, 6, col::panel2);
  const int dx[] = {0, 0, 1, 0, -1}, dy[] = {0, -1, 0, 1, 0};
  for (int i = 1; i < 5; i++) {
    int x = cx + dx[i] * s * 2 / 3, y = cy + dy[i] * s * 2 / 3, k = s / 6;
    uint16_t col = i == lit ? c : col::dim;
    if (dy[i]) g.fillTriangle(x - k, y - dy[i] * -k / 1, x + k, y + dy[i] * -k, x, y + dy[i] * k, col);
    else g.fillTriangle(x - dx[i] * k, y - k, x - dx[i] * k, y + k, x + dx[i] * k, y, col);
  }
}

enum Glyph : uint8_t { NONE, PLUS, MINUS, PLAY, NEXT, PREV, SHUTTER, LOCK, SUN, SHADE, STOP, BLACK, FIRST };
inline void glyph(G& g, Glyph k, int cx, int cy, int s, uint16_t c, uint16_t bg) {
  int h = s / 2, t = max(3, s / 5);
  auto tri = [&](int x, int d) { g.fillTriangle(x - d * h / 2, cy - h * 2 / 3, x - d * h / 2, cy + h * 2 / 3, x + d * h / 2, cy, c); };
  switch (k) {
    case PLUS: g.fillRoundRect(cx - t / 2, cy - h, t, s, t / 2, c); [[fallthrough]];
    case MINUS: g.fillRoundRect(cx - h, cy - t / 2, s, t, t / 2, c); break;
    case PLAY: tri(cx - h / 2, 1); g.fillRect(cx + h / 4, cy - h * 2 / 3, t - 1, h * 4 / 3, c); g.fillRect(cx + h / 4 + t + 2, cy - h * 2 / 3, t - 1, h * 4 / 3, c); break;
    case NEXT: tri(cx - h / 2, 1); tri(cx + h / 2, 1); break;
    case PREV: tri(cx - h / 2, -1); tri(cx + h / 2, -1); break;
    case SHUTTER:
      g.drawSmoothArc(cx, cy, h + 2, h - 1, 0, 360, c, bg);
      g.fillSmoothCircle(cx, cy, h - 5, c, bg);
      break;
    case LOCK:
      g.drawSmoothArc(cx, cy - h / 3, h / 2 + 1, h / 2 - 2, 90, 270, c, bg);
      g.fillRoundRect(cx - h * 2 / 3, cy - h / 4, h * 4 / 3 + 1, h + 1, 3, c);
      break;
    case SUN: case SHADE:
      g.fillSmoothCircle(cx, cy, h / 2, c, bg);
      for (int a = 0; a < 360; a += 45) line(g, cx, cy, h * 0.7f, k == SUN ? h * 1.1f : h * 0.85f, a, 2.5f, c, bg);
      break;
    case STOP: g.fillRoundRect(cx - h * 2 / 3, cy - h * 2 / 3, h * 4 / 3, h * 4 / 3, 3, c); break;
    case BLACK: g.drawRoundRect(cx - h, cy - h * 2 / 3, s, h * 4 / 3, 3, c); g.fillRect(cx - h + 3, cy - h * 2 / 3 + 3, s - 6, h * 4 / 3 - 6, TFT_BLACK); break;
    case FIRST: g.fillRect(cx - h, cy - h * 2 / 3, t - 1, h * 4 / 3, c); tri(cx, 1); break;
    default: break;
  }
}

// One presentation slide with its number and a few pretend lines of text.
inline void slide(G& g, int x, int y, int w, int h, int n, uint16_t c) {
  g.fillRoundRect(x, y, w, h, 6, ui::blend(col::panel2, col::text, 20));
  g.fillRoundRect(x, y, w, 8, 4, c);
  g.fillRect(x, y + 5, w, 3, c);
  uint16_t faint = ui::blend(col::panel2, col::dim, 110);
  g.fillRoundRect(x + 12, y + 18, w * 2 / 5, 5, 2, faint);
  static const uint8_t LEN[] = {70, 55, 64, 48, 60, 72};
  for (int i = 0; i < 3; i++) g.fillRoundRect(x + 12, y + 32 + i * 11, w * LEN[(n + i) % 6] / 100 - 40, 4, 2, faint);
  ui::text(g, String(n), x + w - 12, y + h - 32, col::text, 3, ui::R);
}

inline void ripples(G& g, int cx, int cy, int r0, int r1, uint16_t c, int n = 3, uint32_t every = 2400) {  // sending
  g.setViewport(0, ui::TOP, SCREEN_W, ui::BOTTOM - ui::TOP, false);  // never over the header or the footer
  for (int i = 0; i < n; i++) {
    float f = fmodf(millis() / (float)every + i / (float)n, 1);
    int r = r0 + (r1 - r0) * f;
    g.drawSmoothArc(cx, cy, r, r - 2, 0, 360, ui::blend(col::bg, c, 220 * (1 - f) * (1 - f)), col::bg);
  }
  g.resetViewport();
}
inline void burst(G& g, int cx, int cy, int r0, int r1, uint32_t age, uint32_t ms, uint16_t c) {  // one ring running out
  if (age >= ms) return;
  float f = age / (float)ms;
  int r = r0 + (r1 - r0) * f;
  g.setViewport(0, ui::TOP, SCREEN_W, ui::BOTTOM - ui::TOP, false);
  g.drawSmoothArc(cx, cy, r, r - 3, 0, 360, ui::blend(col::bg, c, 255 * (1 - f)), col::bg);
  g.resetViewport();
}
inline void pill(G& g, int x, int y, int w, int h, Icon i, Glyph k, const String& s, uint16_t c, bool on) {
  uint16_t back = on ? ui::blend(col::panel, c, 90) : col::panel;
  g.fillRoundRect(x, y, w, h, 6, back);
  if (on) g.fillRoundRect(x, y, 4, h, 2, c);
  if (k) glyph(g, k, x + 18, y + h / 2, 16, on ? c : col::dim, back);
  else ui::icon(g, i, x + 18, y + h / 2, 16, on ? c : col::dim, back);
  ui::text(g, s, x + 34, y + h / 2 - 8, on ? col::text : col::dim, 1);
}

// A list with signs on the left, and room for a picture beside it.
struct Side { String title, value; Icon icon; uint16_t color; const char* cap = nullptr; uint8_t hearts = 0; };  // cap: a heading above this row
struct SideList {
  std::vector<Side> rows;
  float scroll = NAN;
  void clear() { rows.clear(); scroll = NAN; }
  void draw(G& g, int sel, int w, int bottom = ui::BOTTOM) {
    constexpr int H = 24, CAP = 17;
    int selY = 0, total = 0;
    for (size_t i = 0; i < rows.size(); i++) { if (rows[i].cap) total += CAP; if ((int)i == sel) selY = total; total += H; }
    const int view = bottom - ui::TOP;
    ui::ease(scroll, constrain(selY - (view - H) / 2, 0, max(0, total - view)), 70);
    g.setViewport(0, ui::TOP, w + 10, view, false);  // wide lines go astray in a viewport with its own zero
    int y = ui::TOP - lroundf(scroll);
    for (size_t i = 0; i < rows.size(); i++) {
      const Side& s = rows[i];
      if (s.cap) { ui::text(g, s.cap, 10, y + 5, col::dim, 0); g.drawFastHLine(14 + ui::textW(g, s.cap, 0), y + 8, 60, col::panel2); y += CAP; }
      if (y > ui::TOP - H && y < bottom) {
        const bool on = (int)i == sel;
        const uint16_t back = on ? ui::blend(col::panel, s.color, 80) : col::bg;
        if (on) { g.fillRoundRect(4, y, w, H - 2, 5, back); g.fillRoundRect(4, y, 4, H - 2, 2, s.color); }
        ui::icon(g, s.icon, 22, y + 11, 16, on ? s.color : ui::blend(col::dim, s.color, 150), back);
        int right = w - 4;
        if (s.hearts) { right -= ui::text(g, String(s.hearts), right, y + 3, col::text, 1, ui::R) + 9; ui::icon(g, Icon::Heart, right, y + 11, 12, rgb(251, 113, 133), back); right -= 10; }
        if (s.value.length()) right -= ui::text(g, ui::fit(g, s.value, w / 2), right, y + 3, on ? col::text : col::dim, 1, ui::R) + 6;
        ui::text(g, ui::fit(g, s.title, right - 38), 38, y + 3, on ? col::text : ui::blend(col::dim, col::text, 120));
      }
      y += H;
    }
    g.resetViewport();
    const int th = max(12, view * view / max(total, 1));
    if (total > view) g.fillRoundRect(w + 8, ui::TOP + (view - th) * constrain(scroll / (total - view), 0.0f, 1.0f), 3, th, 1, col::panel2);
  }
};
// The picture on the right. lines: how much is written under it.
inline void poster(G& g, Icon i, uint16_t c, const String& s, bool rings = true, int lines = 3, int h = 120) {
  const int r = min(24, (h - lines * 17 - 14) / 2), y = 28 + (h - lines * 17 - 6) / 2;
  g.fillRoundRect(184, 28, 132, h, 8, col::panel);
  g.setViewport(184, 28, 132, h - lines * 17 - 3, false);
  if (rings) for (int k = 0; k < 2; k++) {
    const float f = fmodf(millis() / 2600.0f + k / 2.0f, 1);
    const int q = r + 40 * f;
    g.drawSmoothArc(250, y, q, q - 2, 0, 360, ui::blend(col::panel, c, 170 * (1 - f)), col::panel);
  }
  g.fillSmoothCircle(250, y, r, ui::blend(col::panel, c, 60), col::panel);
  ui::icon(g, i, 250, y, r * 4 / 3, c, ui::blend(col::panel, c, 60));
  g.resetViewport();
  ui::paragraph(g, s, 192, 28 + h - lines * 17 - 2, 118, lines, col::text);
}
}  // namespace art
