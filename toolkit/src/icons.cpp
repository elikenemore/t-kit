// Icons drawn from shapes, so they scale and take any colour.
#include "core.h"

static const char* const NAMES[] = {"radio", "nfc", "ir", "wifi", "bluetooth", "knob", "sound", "light", "clock", "battery", "game", "gear", "phone", "spark", "code", "plus", "home", "music", "sensor", "key", "star", "heart", "dice", "chart", "chat", "tv", "flame", "headphones", "mouse", "keyboard", "watch", "tag", "laptop", "car", "speaker", "door",
                                    "friends", "pencil", "mask", "rope", "bolt", "question", "crown", "globe", "ways"};
constexpr int DRAWN = sizeof NAMES / sizeof *NAMES;
static_assert(DRAWN >= (int)Icon::COUNT, "one name for each icon");

Icon iconNamed(const String& name) {
  for (int i = 0; i < DRAWN; i++) if (name == NAMES[i]) return (Icon)i;
  return Icon::Star;
}

namespace ui {
// The ones after Door, in the order of NAMES (create_draw.h has names for them).
static void more(TFT_eSprite& g, int k, int cx, int cy, int s, uint16_t c, uint16_t bg) {
  const int r = s / 2, t = max(2, s / 14);
  auto line = [&](float x0, float y0, float x1, float y1, float w, uint16_t k) { g.drawWideLine(cx + r * x0, cy + r * y0, cx + r * x1, cy + r * y1, w, k, bg); };
  switch (k) {
    case 1: {  // friends: two behind, one in front
      auto one = [&](int x, int y, int q, uint16_t k) { g.fillCircle(x, y - q, q * 6 / 10, k); g.fillRoundRect(x - q, y - q * 2 / 10, q * 2 + 1, q * 14 / 10, q * 7 / 10, k); };
      const uint16_t faint = blend(bg, c, 140);
      const int q = r * 45 / 100;
      one(cx - r * 58 / 100, cy + r / 12, q * 85 / 100, faint);
      one(cx + r * 58 / 100, cy + r / 12, q * 85 / 100, faint);
      one(cx, cy + r * 3 / 10, q + max(1, t / 2), bg);
      one(cx, cy + r * 3 / 10, q, c);
      break;
    }
    case 2:  // pencil
      line(-0.45f, 0.45f, 0.6f, -0.6f, r * 0.5f, c);
      g.fillTriangle(cx - r, cy + r, cx - r * 75 / 100, cy + r * 3 / 10, cx - r * 3 / 10, cy + r * 75 / 100, c);
      line(0.22f, -0.62f, 0.62f, -0.22f, t * 0.8f, bg);
      break;
    case 3:  // mask, with a hat
      g.fillRoundRect(cx - r * 55 / 100, cy - r * 95 / 100, r * 11 / 10, r * 8 / 10, 3, c);
      g.fillRoundRect(cx - r, cy - r * 3 / 10, s, max(2, r * 24 / 100), 2, c);
      for (int d : {-1, 1}) { g.fillCircle(cx + d * r * 45 / 100, cy + r * 45 / 100, r * 36 / 100, c); g.fillCircle(cx + d * r * 45 / 100, cy + r * 45 / 100, max(1, r * 36 / 100 - t), bg); }
      g.fillRect(cx - r / 6, cy + r * 35 / 100, r / 3, max(1, t * 2 / 3), c);
      break;
    case 4:  // rope with a flag in the middle
      line(-0.95f, 0.35f, 0.95f, 0.35f, max(2.0f, r * 0.22f), c);
      for (int d : {-1, 1}) g.fillCircle(cx + d * r * 78 / 100, cy + r * 35 / 100, r * 24 / 100, c);
      g.fillTriangle(cx, cy - r * 9 / 10, cx, cy, cx + r * 7 / 10, cy - r * 45 / 100, c);
      g.fillRect(cx - t / 2, cy - r * 9 / 10, t, r * 15 / 10, c);
      break;
    case 5:  // bolt
      g.fillTriangle(cx + r * 3 / 10, cy - r, cx - r * 6 / 10, cy + r * 15 / 100, cx + r / 10, cy + r * 15 / 100, c);
      g.fillTriangle(cx - r * 3 / 10, cy + r, cx + r * 6 / 10, cy - r * 15 / 100, cx - r / 10, cy - r * 15 / 100, c);
      break;
    case 6: {  // question mark in a speech ring
      g.drawSmoothArc(cx, cy, r, r - t, 0, 360, c, bg);
      const int q = r * 4 / 10, w = max(2, r / 5);
      g.drawSmoothArc(cx, cy - r * 2 / 10, q, q - w, 90, 360, c, bg);
      g.fillRect(cx - w / 2, cy + q - r * 2 / 10 - w, w, r * 3 / 10, c);
      g.fillCircle(cx, cy + r * 6 / 10, max(1, w * 6 / 10), c);
      break;
    }
    case 7:  // crown
      for (int d : {-1, 0, 1}) g.fillCircle(cx + d * r * 85 / 100, cy - r * (d ? 45 : 7 * 11) / 100, max(1, r / 7), c);
      g.fillTriangle(cx - r * 85 / 100, cy - r * 4 / 10, cx - r * 7 / 10, cy + r * 45 / 100, cx, cy + r * 45 / 100, c);
      g.fillTriangle(cx + r * 85 / 100, cy - r * 4 / 10, cx + r * 7 / 10, cy + r * 45 / 100, cx, cy + r * 45 / 100, c);
      g.fillTriangle(cx, cy - r * 7 / 10, cx - r / 2, cy + r * 45 / 100, cx + r / 2, cy + r * 45 / 100, c);
      g.fillRoundRect(cx - r * 7 / 10, cy + r * 55 / 100, r * 14 / 10, max(2, r / 5), 1, c);
      break;
    case 8:  // globe
      for (int k = 0; k < t; k++) { g.drawCircle(cx, cy, r - k, c); if (k * 2 < t) g.drawEllipse(cx, cy, r * 45 / 100 - k, r, c); }
      g.fillRect(cx - r, cy - max(1, t / 2) / 2, s, max(1, t / 2), c);
      for (int d : {-1, 1}) g.fillRect(cx - r * 85 / 100, cy + d * r / 2, r * 17 / 10, max(1, t / 2), c);
      break;
    case 9:  // one way becomes two
      line(0, 0.95f, 0, 0.2f, r * 0.26f, c);
      for (int d : {-1, 1}) {
        line(0, 0.2f, d * 0.6f, -0.45f, r * 0.26f, c);
        g.fillTriangle(cx + d * r * 95 / 100, cy - r * 9 / 10, cx + d * r * 25 / 100, cy - r * 7 / 10, cx + d * r * 85 / 100, cy - r / 10, c);
      }
      break;
  }
}

// s is the full width.
void icon(TFT_eSprite& g, Icon i, int cx, int cy, int s, uint16_t c, uint16_t bg) {
  int r = s / 2;
  int t = max(2, s / 14);  // stroke
  auto arc = [&](int x, int y, int ro, int from, int to) { g.drawArc(x, y, ro, max(0, ro - t), from, to, c, bg, false); };
  switch (i) {
    case Icon::Radio:
      g.fillCircle(cx, cy - r / 6, t + 1, c);
      g.fillTriangle(cx, cy - r / 6, cx - r / 3, cy + r, cx + r / 3, cy + r, c);
      arc(cx, cy - r / 6, r * 6 / 10, 45, 135);
      arc(cx, cy - r / 6, r * 6 / 10, 225, 315);
      arc(cx, cy - r / 6, r, 45, 135);
      arc(cx, cy - r / 6, r, 225, 315);
      break;
    case Icon::Nfc:
      for (int k = 0; k < t; k++) g.drawRoundRect(cx - r + k, cy - r * 7 / 10 + k, s - 2 * k, r * 14 / 10 - 2 * k, 5, c);
      g.fillCircle(cx - r / 2, cy, t + 1, c);
      arc(cx - r / 2, cy, r * 5 / 10, 215, 325);
      arc(cx - r / 2, cy, r * 9 / 10, 225, 315);
      break;
    case Icon::Ir:
      g.fillRoundRect(cx - r / 3, cy - r / 4, r * 2 / 3, r * 5 / 4, 4, c);
      g.fillCircle(cx, cy + r / 12, t, bg);
      g.fillCircle(cx - r / 7, cy + r / 2, t - 1, bg);
      g.fillCircle(cx + r / 7, cy + r / 2, t - 1, bg);
      arc(cx, cy - r / 5, r * 5 / 10, 135, 225);
      arc(cx, cy - r / 5, r * 8 / 10, 140, 220);
      break;
    case Icon::Wifi:
      g.fillCircle(cx, cy + r * 6 / 10, t + 1, c);
      for (int k = 1; k <= 3; k++) arc(cx, cy + r * 6 / 10, r * k * 45 / 100 + t, 135, 225);
      break;
    case Icon::Ble: {
      int h = r, w = r / 2;
      for (int k = -t / 2; k <= t / 2; k++) {
        g.drawLine(cx + k, cy - h, cx + k, cy + h, c);
        g.drawLine(cx + k, cy - h, cx + w + k, cy - h / 2, c);
        g.drawLine(cx + w + k, cy - h / 2, cx - w + k, cy + h / 2, c);
        g.drawLine(cx + k, cy + h, cx + w + k, cy + h / 2, c);
        g.drawLine(cx + w + k, cy + h / 2, cx - w + k, cy - h / 2, c);
      }
      break;
    }
    case Icon::Knob:
      arc(cx, cy, r, 40, 320);
      g.fillCircle(cx, cy, r * 6 / 10, c);
      g.fillRect(cx - t / 2, cy - r * 5 / 10, t, r * 4 / 10, bg);
      break;
    case Icon::Sound: {
      const int hs[] = {30, 70, 100, 55, 85, 40};
      int bw = max(2, s / 11);
      for (int k = 0; k < 6; k++) {
        int h = s * hs[k] / 100;
        g.fillRoundRect(cx - r + k * (s - bw) / 5, cy - h / 2, bw, h, bw / 2, c);
      }
      break;
    }
    case Icon::Light:
      g.fillCircle(cx, cy - r / 4, r * 6 / 10, c);
      g.fillRect(cx - r / 4, cy + r / 4, r / 2, r / 4, c);
      g.fillRoundRect(cx - r / 4, cy + r * 6 / 10, r / 2, t, 1, c);
      g.fillRoundRect(cx - r / 6, cy + r * 6 / 10 + t + 2, r / 3, t, 1, c);
      break;
    case Icon::Clock:
      arc(cx, cy, r, 0, 360);
      g.fillRect(cx - t / 2, cy - r * 6 / 10, t, r * 6 / 10 + t / 2, c);
      g.fillRect(cx - t / 2, cy - t / 2, r / 2, t, c);
      break;
    case Icon::Battery:
      for (int k = 0; k < t; k++) g.drawRoundRect(cx - r + k, cy - r / 2 + k, s - t * 2 - 2 * k, r - 2 * k, 4, c);
      g.fillRect(cx + r - t * 2 + 1, cy - r / 5, t + 1, r * 2 / 5, c);
      g.fillTriangle(cx + r / 8, cy - r / 3, cx - r / 2, cy + r / 12, cx - r / 10, cy + r / 12, c);
      g.fillTriangle(cx - r / 3, cy + r / 3, cx + r / 4, cy - r / 12, cx - r / 8, cy - r / 12, c);
      break;
    case Icon::Game:
      g.fillRoundRect(cx - r, cy - r / 2, s, r * 11 / 10, r / 2, c);
      g.fillRect(cx - r * 6 / 10, cy - t / 2, r / 2, t, bg);
      g.fillRect(cx - r * 6 / 10 + r / 4 - t / 2, cy - r / 4, t, r / 2, bg);
      g.fillCircle(cx + r * 3 / 10, cy + r / 8, t, bg);
      g.fillCircle(cx + r * 6 / 10, cy - r / 8, t, bg);
      break;
    case Icon::Gear:
      for (int k = 0; k < 8; k++) {
        float a = k * PI / 4;
        g.fillCircle(cx + cosf(a) * r * 0.8f, cy + sinf(a) * r * 0.8f, s / 9, c);
      }
      g.fillCircle(cx, cy, r * 75 / 100, c);
      g.fillCircle(cx, cy, r * 3 / 10, bg);
      break;
    case Icon::Phone:
      g.fillRoundRect(cx - r * 6 / 10, cy - r, r * 12 / 10, s, 4, c);
      g.fillRect(cx - r * 6 / 10 + t, cy - r * 7 / 10, r * 12 / 10 - 2 * t, r * 12 / 10, bg);
      g.fillCircle(cx, cy + r * 3 / 4, max(1, t / 2), bg);
      break;
    case Icon::Spark:  // a burst of rays
      for (int k = 0; k < 10; k++) {
        float a = k * PI / 5 + 0.12f, l = r * (k % 2 ? 0.72f : 1.0f);
        g.drawWedgeLine(cx + cosf(a) * r * 0.12f, cy + sinf(a) * r * 0.12f, cx + cosf(a) * l, cy + sinf(a) * l, t * 0.9f, t * 0.45f, c, bg);
      }
      break;
    case Icon::Code:
      for (int d : {-1, 1}) {
        g.drawWideLine(cx + d * r * 0.5f, cy - r * 0.55f, cx + d * r, cy, t, c, bg);
        g.drawWideLine(cx + d * r, cy, cx + d * r * 0.5f, cy + r * 0.55f, t, c, bg);
      }
      g.drawWideLine(cx + r * 0.2f, cy - r * 0.75f, cx - r * 0.2f, cy + r * 0.75f, t, c, bg);
      break;
    case Icon::Plus:
      g.fillRoundRect(cx - r, cy - r, s, s, r / 2, c);
      g.fillRect(cx - r * 55 / 100, cy - t / 2, r * 11 / 10, t, bg);
      g.fillRect(cx - t / 2, cy - r * 55 / 100, t, r * 11 / 10, bg);
      break;
    case Icon::Home:
      g.fillTriangle(cx, cy - r, cx - r, cy, cx + r, cy, c);
      g.fillRect(cx - r * 7 / 10, cy, r * 14 / 10, r * 9 / 10, c);
      g.fillRect(cx - r / 5, cy + r * 3 / 10, r * 2 / 5, r * 6 / 10, bg);
      break;
    case Icon::Music:
      g.fillCircle(cx - r / 2, cy + r * 6 / 10, r * 35 / 100, c);
      g.fillCircle(cx + r * 6 / 10, cy + r * 35 / 100, r * 35 / 100, c);
      g.fillRect(cx - r / 2 + r * 35 / 100 - t + 1, cy - r * 7 / 10, t, r * 13 / 10, c);
      g.fillRect(cx + r * 95 / 100 - t + 1, cy - r, t, r * 14 / 10, c);
      for (int k = 0; k < t + 2; k++) g.drawLine(cx - r / 2 + r * 35 / 100 - t + 1, cy - r * 7 / 10 + k, cx + r * 95 / 100, cy - r + k, c);
      break;
    case Icon::Sensor:  // a thermometer
      g.fillRoundRect(cx - r / 3, cy - r, r * 2 / 3, r * 3 / 2, r / 3, c);
      g.fillCircle(cx, cy + r * 55 / 100, r * 45 / 100, c);
      g.fillRect(cx - t / 2, cy - r * 6 / 10, t, r, bg);
      g.fillCircle(cx, cy + r * 55 / 100, r / 5, bg);
      break;
    case Icon::Key:
      g.fillCircle(cx - r / 2, cy, r / 2, c);
      g.fillCircle(cx - r / 2, cy, r / 5, bg);
      g.fillRect(cx, cy - t / 2, r, t + 1, c);
      g.fillRect(cx + r - t, cy, t, r * 45 / 100, c);
      g.fillRect(cx + r / 2 - t / 2, cy, t, r / 3, c);
      break;
    case Icon::Star:
      for (int k = 0; k < 5; k++) {
        float a = -PI / 2 + k * TWO_PI / 5, b1 = a - PI / 5, b2 = a + PI / 5;
        g.fillTriangle(cx + cosf(a) * r, cy + sinf(a) * r, cx + cosf(b1) * r * 0.42f, cy + sinf(b1) * r * 0.42f, cx + cosf(b2) * r * 0.42f, cy + sinf(b2) * r * 0.42f, c);
      }
      g.fillCircle(cx, cy, r * 4 / 10, c);
      break;
    case Icon::Heart:
      g.fillCircle(cx - r * 45 / 100, cy - r * 3 / 10, r * 52 / 100, c);
      g.fillCircle(cx + r * 45 / 100, cy - r * 3 / 10, r * 52 / 100, c);
      g.fillTriangle(cx - r * 9 / 10, cy, cx + r * 9 / 10, cy, cx, cy + r * 9 / 10, c);
      break;
    case Icon::Dice:
      g.fillRoundRect(cx - r, cy - r, s, s, r / 3, c);
      for (int k : {-1, 0, 1}) g.fillCircle(cx + k * r / 2, cy + k * r / 2, max(2, r / 6), bg);
      for (int k : {-1, 1}) g.fillCircle(cx + k * r / 2, cy - k * r / 2, max(2, r / 6), bg);
      break;
    case Icon::Chart:
      for (int k = 0; k < 4; k++) {
        const int hs[] = {40, 75, 55, 100};
        int h = s * hs[k] / 100, w = s / 5;
        g.fillRoundRect(cx - r + k * (s - w) / 3, cy + r - h, w, h, 1, c);
      }
      break;
    case Icon::Chat:
      g.fillRoundRect(cx - r, cy - r * 8 / 10, s, r * 13 / 10, r / 3, c);
      g.fillTriangle(cx - r / 2, cy + r * 4 / 10, cx, cy + r * 4 / 10, cx - r / 2, cy + r, c);
      for (int k : {-1, 0, 1}) g.fillCircle(cx + k * r / 2, cy - r / 6, max(1, r / 7), bg);
      break;
    case Icon::Tv:
      g.fillRoundRect(cx - r, cy - r * 8 / 10, s, r * 13 / 10, 3, c);
      g.fillRect(cx - r + t, cy - r * 8 / 10 + t, s - 2 * t, r * 13 / 10 - 2 * t, bg);
      g.fillRect(cx - t / 2, cy + r / 2, t, r * 3 / 10, c);
      g.fillRoundRect(cx - r / 2, cy + r * 8 / 10 - t / 2, r, t, 1, c);
      break;
    case Icon::Flame:
      g.fillCircle(cx, cy + r * 35 / 100, r * 62 / 100, c);
      g.fillTriangle(cx - r * 58 / 100, cy + r * 2 / 10, cx + r * 5 / 10, cy + r * 1 / 10, cx + r / 10, cy - r, c);
      g.fillTriangle(cx + r * 1 / 10, cy + r * 2 / 10, cx + r * 62 / 100, cy + r * 3 / 10, cx + r * 5 / 10, cy - r * 4 / 10, c);
      g.fillCircle(cx, cy + r * 55 / 100, r * 27 / 100, bg);
      g.fillTriangle(cx - r * 25 / 100, cy + r * 5 / 10, cx + r * 25 / 100, cy + r * 5 / 10, cx + r / 20, cy + r / 20, bg);
      break;
    case Icon::Headphones:
      arc(cx, cy + r / 8, r * 95 / 100, 90, 270);
      g.fillRoundRect(cx - r, cy + r / 10, r * 5 / 10, r * 8 / 10, 2, c);
      g.fillRoundRect(cx + r * 5 / 10, cy + r / 10, r * 5 / 10, r * 8 / 10, 2, c);
      break;
    case Icon::Mouse:
      g.fillRoundRect(cx - r * 6 / 10, cy - r * 9 / 10, r * 12 / 10, r * 18 / 10, r * 55 / 100, c);
      g.fillRect(cx - r * 6 / 10, cy - r / 10, r * 12 / 10, max(1, t / 2), bg);
      g.fillRoundRect(cx - t / 2, cy - r * 6 / 10, t, r * 4 / 10, t / 2, bg);
      break;
    case Icon::Keyboard: {
      g.fillRoundRect(cx - r, cy - r * 6 / 10, s, r * 12 / 10, 3, c);
      int d = max(1, s / 12);
      for (int row = 0; row < 2; row++) for (int k = 0; k < 4; k++) g.fillRect(cx - r + s * (2 * k + 1) / 8 - d / 2, cy - r * 3 / 10 + row * r * 35 / 100, d, d, bg);
      g.fillRect(cx - r / 2, cy + r * 35 / 100, r, d, bg);
      break;
    }
    case Icon::Watch:
      g.fillRect(cx - r * 35 / 100, cy - r, r * 7 / 10, s, c);
      g.fillRoundRect(cx - r * 65 / 100, cy - r * 6 / 10, r * 13 / 10, r * 12 / 10, 4, c);
      g.fillRoundRect(cx - r * 65 / 100 + t, cy - r * 6 / 10 + t, r * 13 / 10 - 2 * t, r * 12 / 10 - 2 * t, 2, bg);
      g.fillRect(cx - max(1, t / 2) / 2, cy - r * 25 / 100, max(1, t / 2), r * 3 / 10, c);
      g.fillRect(cx, cy, r * 25 / 100, max(1, t / 2), c);
      break;
    case Icon::Tag:
      g.fillRoundRect(cx - r * 2 / 10, cy - r * 6 / 10, r * 12 / 10, r * 12 / 10, 3, c);
      g.fillTriangle(cx - r, cy, cx, cy - r * 6 / 10, cx, cy + r * 6 / 10, c);
      g.fillCircle(cx - r * 35 / 100, cy, max(1, r / 6), bg);
      break;
    case Icon::Laptop:
      g.fillRoundRect(cx - r * 7 / 10, cy - r * 7 / 10, r * 14 / 10, r * 11 / 10, 3, c);
      g.fillRect(cx - r * 7 / 10 + t, cy - r * 7 / 10 + t, r * 14 / 10 - 2 * t, r * 11 / 10 - 2 * t, bg);
      g.fillRoundRect(cx - r, cy + r * 5 / 10, s, max(2, r / 4), 2, c);
      break;
    case Icon::Car:
      g.fillRoundRect(cx - r, cy - r / 10, s, r * 6 / 10, 3, c);
      g.fillRoundRect(cx - r * 65 / 100, cy - r * 6 / 10, r * 13 / 10, r * 7 / 10, r / 4, c);
      g.fillRect(cx - r * 45 / 100, cy - r * 4 / 10, r * 38 / 100, r * 3 / 10, bg);
      g.fillRect(cx + r * 7 / 100, cy - r * 4 / 10, r * 38 / 100, r * 3 / 10, bg);
      for (int k : {-1, 1}) { g.fillCircle(cx + k * r * 55 / 100, cy + r / 2, r * 27 / 100, c); g.fillCircle(cx + k * r * 55 / 100, cy + r / 2, max(1, r / 9), bg); }
      break;
    case Icon::Speaker:
      g.fillRect(cx - r, cy - r * 3 / 10, r * 4 / 10, r * 6 / 10, c);
      g.fillTriangle(cx - r * 8 / 10, cy, cx, cy - r * 8 / 10, cx, cy + r * 8 / 10, c);
      arc(cx, cy, r * 5 / 10, 225, 315);
      arc(cx, cy, r * 95 / 100, 225, 315);
      break;
    case Icon::Door:
      g.fillRoundRect(cx - r * 6 / 10, cy - r, r * 12 / 10, s, 2, c);
      g.fillRect(cx - r * 6 / 10 + t, cy - r + t, r * 12 / 10 - 2 * t, s - t, bg);
      g.fillTriangle(cx - r * 6 / 10 + t, cy - r + t, cx + r * 2 / 10, cy - r * 6 / 10, cx - r * 6 / 10 + t, cy + r, c);
      g.fillTriangle(cx + r * 2 / 10, cy - r * 6 / 10, cx + r * 2 / 10, cy + r, cx - r * 6 / 10 + t, cy + r, c);
      break;
    default: more(g, (int)i - (int)Icon::Door, cx, cy, s, c, bg);
  }
}
}  // namespace ui
