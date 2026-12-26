#pragma once
// The ghost of Pranks and the pictures of its noises.
#include "create_draw.h"
#include "prank_noise.h"

namespace art {
enum Mood : uint8_t { ASLEEP, WATCHING, CAUGHT };
inline void ghost(G& g, float cx, float cy, int s, Mood m, uint16_t bg, uint16_t accent) {  // s: half its width
  const float t = millis() / 1000.0f, ground = cy + s * 1.62f;
  float y = cy + (m == ASLEEP ? 1.5f * sinf(t * 1.3f) : 3 * sinf(t * 2.2f));
  if (m == CAUGHT) { y = cy + 3 - fabsf(sinf(t * 6)) * s * 0.4f; cx += 2 * sinf(t * 21); }
  const uint16_t body = m == ASLEEP ? ui::blend(bg, rgb(232, 230, 255), 170) : rgb(238, 236, 255), dark = rgb(38, 32, 72), low = ui::blend(body, accent, 70);
  g.fillEllipse(cx, ground, s * (0.75f + (cy - y) * -0.012f), max(2, s / 8), ui::blend(bg, TFT_BLACK, 120));
  const int hand = max(3, s / 4), up = m == CAUGHT ? -s * 0.45f - 3 * sinf(t * 14) : s * 0.45f;
  for (int d : {-1, 1}) g.fillSmoothCircle(cx + d * (s + hand / 3), y + up, hand, low, bg);
  g.fillSmoothCircle(cx, y, s, body, bg);
  const int r = s / 4, x0 = lroundf(cx) - 4 * r;
  g.fillRect(lroundf(cx) - s, y, s * 2 + 1, s * 0.6f, body);
  for (int pass = 0; pass < 2; pass++) for (int i = 0; i < 4; i++) {  // the hem waves: first the round ends, then the cloth over them
    const int x = x0 + r + i * 2 * r, end = y + s * 0.95f + 2 * sinf(t * (m == CAUGHT ? 13 : 4) + i * 1.7f);
    if (pass) g.fillRect(x - r - (i ? 0 : s - 4 * r), y + s / 2, 2 * r + 1 + (i % 3 ? 0 : s - 4 * r), end - (int)(y + s / 2), body);
    else g.fillSmoothCircle(x, end, r, body, bg);
  }
  const float ex = s * 0.36f, ey = y - s * 0.08f;
  if (m == ASLEEP) {
    for (int d : {-1, 1}) arc(g, cx + d * ex, ey, s / 5, 2, 110, 250, dark, body);
    g.fillEllipse(cx, y + s * 0.38f, 2, 2, dark);
    for (int i = 0; i < 3; i++) {
      const float f = fmodf(t / 3 + i / 3.0f, 1);
      ui::text(g, "z", cx + s + 4 + f * 14 + 2 * sinf(f * 9), y - s * 0.2f - f * s, ui::blend(bg, col::dim, 255 * (1 - f)), f > 0.5f ? 1 : 0);
    }
  } else if (m == WATCHING) {
    const float look = 3 * constrain(sinf(t * 0.8f) * 3, -1.0f, 1.0f);
    for (int d : {-1, 1}) {
      if (fmodf(t, 3.7f) < 0.13f) { g.drawWideLine(cx + d * ex - 4, ey, cx + d * ex + 4, ey, 2, dark, body); continue; }
      g.fillEllipse(cx + d * ex + look, ey, max(3, s / 7), max(4, s / 5), dark);
      g.fillCircle(cx + d * ex + look + 1, ey - s / 12 - 1, 1, TFT_WHITE);
    }
    arc(g, cx + look / 2, y + s * 0.2f, s / 4, 2, 125, 235, dark, body);
  } else {
    for (int d : {-1, 1}) for (int e : {-1, 1}) g.drawWideLine(cx + d * ex, ey - s * 0.16f, cx + d * ex + e * s * 0.18f, ey + s * 0.06f, 2.5f, dark, body);
    g.fillEllipse(cx, y + s * 0.36f, s / 4, s / 5, dark);
    g.fillEllipse(cx, y + s * 0.45f, s / 7, s / 11, rgb(251, 113, 133));
  }
  if (m != ASLEEP) for (int d : {-1, 1}) g.fillEllipse(cx + d * s * 0.66f, y + s * 0.2f, s / 8, s / 12, rgb(255, 178, 200));
}

// One picture for each hiding noise, about 100 wide and 90 high. loud: it is making the noise right now.
inline void noisy(G& g, noise::Kind k, int cx, int cy, bool loud, uint16_t bg) {
  const float t = millis() / 1000.0f, w = loud ? sinf(t * 45) : 0;
  auto ln = [&](float x0, float y0, float x1, float y1, float th, uint16_t c) { g.drawWideLine(cx + x0, cy + y0, cx + x1, cy + y1, th, c, bg); };
  auto dot = [&](float x, float y, int r, uint16_t c, uint16_t on) { g.fillSmoothCircle(cx + x, cy + y, r, c, on); };
  const uint16_t dark = rgb(38, 32, 72);
  if (loud) for (int i = 1; i <= 2; i++) for (int d : {-1, 1}) arc(g, cx, cy, 44 + i * 9, 3, 90 * d - 24, 90 * d + 24, ui::blend(bg, col::text, 190 - i * 60), bg);
  switch (k) {
    case noise::CRICKET: {
      const uint16_t c = rgb(132, 204, 22), d = rgb(77, 124, 15);
      for (int i = 0; i < 3; i++) ln(-14 + i * 14, 14, -20 + i * 15, 34, 3, d);
      g.fillEllipse(cx - 4, cy + 6, 32, 13, c);
      ln(-34, 0 + w * 2, 14, -6, 5, d);
      ln(-12, 8, -30, -26, 5, c);
      ln(-30, -26, -42, 34, 3.5f, c);
      dot(30, -2, 13, c, bg);
      dot(35, -5, 4, TFT_WHITE, c);
      dot(36, -5, 2, dark, TFT_WHITE);
      ln(36, -12, 48, -34 + 2 * sinf(t * 3), 2, d);
      ln(30, -14, 34, -38 + 2 * sinf(t * 3 + 1), 2, d);
      break;
    }
    case noise::TAP: {
      const uint16_t c = rgb(186, 198, 220), d = rgb(120, 134, 160), water = rgb(56, 189, 248);
      g.fillRoundRect(cx - 46, cy - 22, 62, 16, 4, c);
      g.fillRoundRect(cx - 50, cy - 28, 8, 28, 3, d);
      g.fillRoundRect(cx + 6, cy - 22, 16, 28, 6, c);
      g.fillRect(cx + 4, cy + 3, 20, 5, d);
      g.fillRect(cx - 14, cy - 32, 6, 12, d);
      g.fillRoundRect(cx - 28, cy - 38, 34, 8, 4, c);
      const float f = fmodf(t / 1.2f, 1), y = f < 0.45f ? 12 : 12 + 28 * (f - 0.45f) / 0.55f * (f - 0.45f) / 0.55f;
      const int r = f < 0.45f ? 1 + f * 9 : 5;
      dot(14, y, r, water, bg);
      if (r > 3) g.fillTriangle(cx + 14 - r + 1, cy + y - 1, cx + 14 + r - 1, cy + y - 1, cx + 14, cy + y - 2.2f * r, water);
      g.drawEllipse(cx + 14, cy + 42, 8 + f * 18, 2 + f * 3, ui::blend(water, bg, 255 * f));
      break;
    }
    case noise::MOSQUITO: {
      cx += 8 * sinf(t * 1.7f);
      cy += 6 * sinf(t * 2.9f);
      const uint16_t c = rgb(148, 163, 184), wing = ui::blend(bg, rgb(186, 230, 253), 130);
      const int f = 6 * sinf(t * 38);
      for (int d : {-1, 1}) { g.fillTriangle(cx - 2, cy - 4, cx - 26 + d * 10, cy - 34 + f * d, cx - 4 + d * 12, cy - 36 - f * d, wing); }
      for (int i = 0; i < 3; i++) { ln(-6 + i * 8, 4, -18 + i * 13, 20, 1.6f, c); ln(-18 + i * 13, 20, -22 + i * 15, 38, 1.6f, c); }
      ln(-32, 12, 4, 0, 9, c);
      for (int i = 0; i < 3; i++) ln(-24 + i * 8, 5 - i * 2.5f, -22 + i * 8, 13 - i * 2.5f, 2, dark);
      dot(14, -4, 9, c, bg);
      dot(17, -7, 4, rgb(248, 113, 113), c);
      ln(20, 0, 44, 16, 2, c);
      ln(16, -12, 26, -24, 1.5f, c);
      break;
    }
    case noise::MEOW: {
      const uint16_t c = rgb(251, 146, 60), d = rgb(194, 84, 20), in = rgb(255, 178, 200);
      for (int s : {-1, 1}) {
        g.fillTriangle(cx + s * 34, cy - 8, cx + s * 32, cy - 42, cx + s * 8, cy - 26, c);
        g.fillTriangle(cx + s * 29, cy - 16, cx + s * 29, cy - 34, cx + s * 16, cy - 25, in);
      }
      g.fillSmoothCircle(cx, cy + 2, 34, c, bg);
      for (int s : {-1, 0, 1}) g.drawWideLine(cx + s * 9, cy - 28 + abs(s) * 2, cx + s * 7, cy - 18, 3, d, c);
      for (int s : {-1, 1}) {
        const bool shut = loud || fmodf(t, 4.1f) < 0.15f;
        if (shut) arc(g, cx + s * 14, cy + 2, 6, 2, -60, 60, dark, c);
        else { g.fillEllipse(cx + s * 14, cy - 2, 6, 7, rgb(190, 242, 100)); g.fillEllipse(cx + s * 14, cy - 2, 2, 6, dark); }
        for (int i : {-1, 1}) ln(s * 20, 12 + i * 2, s * 46, 10 + i * 6, 1.5f, col::text);
      }
      g.fillTriangle(cx - 4, cy + 8, cx + 4, cy + 8, cx, cy + 13, in);
      if (loud) g.fillEllipse(cx, cy + 22, 7, 7, dark);
      else for (int s : {-1, 1}) arc(g, cx + s * 5, cy + 14, 6, 2, 100, 260, dark, c);
      break;
    }
    case noise::DOOR: {
      const float open = 0.5f + 0.5f * sinf(t * 0.9f);
      const uint16_t c = rgb(180, 110, 60), d = rgb(110, 62, 32);
      g.fillRect(cx - 32, cy - 44, 64, 88, d);
      g.fillRect(cx - 26, cy - 38, 52, 82, rgb(6, 6, 12));
      if (open > 0.35f) for (int s : {0, 1}) g.fillEllipse(cx + 13 + s * 8, cy - 8, 2, fmodf(t, 3.3f) < 0.15f ? 1 : 4, rgb(253, 224, 71));  // somebody is in there
      const int x = cx + 25 - open * 34, h = open * 7;
      g.fillTriangle(cx - 26, cy - 38, cx - 26, cy + 44, x, cy - 38 + h, c);
      g.fillTriangle(cx - 26, cy + 44, x, cy - 38 + h, x, cy + 44 + h / 2, c);
      const int a = cx - 26, wd = x - a;
      for (int i : {0, 1}) g.drawRect(a + wd / 5, cy - 28 + i * 34 + h / 2, wd * 3 / 5, 26, d);
      g.fillCircle(x - 5, cy + 4, 3, rgb(253, 224, 71));
      break;
    }
    case noise::PSST: {
      ghost(g, cx - 24, cy + 6, 22, WATCHING, bg, rgb(129, 140, 248));
      const int x = cx - 4 + w, y = cy - 42;
      g.fillRoundRect(x, y, 58, 26, 9, col::text);
      g.fillTriangle(x + 8, y + 22, x + 22, y + 22, x + 4, y + 34, col::text);
      ui::text(g, "psst", x + 29, y + 5, dark, 2, ui::C);
      break;
    }
    default: {  // the giggle
      const uint16_t c = rgb(250, 204, 21);
      cy += loud ? 3 * w : 2 * sinf(t * 3);
      g.fillSmoothCircle(cx, cy, 38, c, bg);
      for (int s : {-1, 1}) {
        arc(g, cx + s * 15, cy - 4, 9, 4, -75, 75, dark, c);
        g.fillEllipse(cx + s * 27, cy + 6, 6, 4, rgb(251, 146, 60));
      }
      g.fillRoundRect(cx - 17, cy + 7, 35, 6, 3, dark);
      g.setViewport(cx - 20, cy + 10, 41, 22, false);
      g.fillSmoothCircle(cx, cy + 9, 17, dark, c);
      g.fillEllipse(cx, cy + 24, 10, 6, rgb(251, 113, 133));
      g.resetViewport();
    }
  }
}
}  // namespace art
