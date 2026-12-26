#pragma once
// Pictures for the Create app. Angles are in degrees, 0 = up, clockwise.
#include "core.h"

namespace art {
using G = TFT_eSprite;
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
}  // namespace art
