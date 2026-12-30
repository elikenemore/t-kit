// The bigger graphics: gauges, radar, donut, waterfall, QR codes, pulse trains.
#include <qrcodegen.h>
#include <time.h>
#include "core.h"
#include "room_core.h"

namespace ui {
uint16_t heat(float v) {
  static const uint8_t stop[][3] = {{10, 12, 22}, {22, 40, 120}, {20, 160, 190}, {250, 210, 60}, {255, 70, 60}};
  v = constrain(v, 0.0f, 1.0f) * 4;
  int i = min((int)v, 3);
  float f = v - i;
  auto mix = [&](int k) -> uint8_t { return stop[i][k] + (stop[i + 1][k] - stop[i][k]) * f; };
  return rgb(mix(0), mix(1), mix(2));
}

bool ease(float& v, float target, float tau) {
  // Time since the last frame, the same for every value eased in one frame.
  static uint32_t at = 0, seen = 0;
  static float dt = 33;
  uint32_t now = millis();
  if (now - seen > 4) { dt = min<uint32_t>(now - at, 100); at = now; }
  seen = now;
  if (isnan(v)) v = target;
  v += (target - v) * (1 - expf(-dt / tau));
  if (fabsf(target - v) < 0.002f * max(1.0f, fabsf(target))) { v = target; return false; }
  return true;
}

void spinner(TFT_eSprite& g, int cx, int cy, int r, uint16_t color) {
  int at = millis() / 80 % 12;
  for (int k = 0; k < 12; k++) {
    float a = k * PI / 6;
    int age = (at - k + 12) % 12;
    g.fillCircle(cx + lroundf(sinf(a) * r), cy - lroundf(cosf(a) * r), max(1, r / 7), blend(color, col::panel2, min(255, age * 32)));
  }
}

void loading(TFT_eSprite& g, const String& title, const String& sub, uint16_t color, float part) {
  text(g, title, SCREEN_W / 2, 92, col::text, 2, C);
  text(g, fit(g, sub, 304), SCREEN_W / 2, 114, col::dim, 1, C);
  if (isnan(part)) spinner(g, SCREEN_W / 2, 60, 17, color);
  else {
    text(g, String((int)(constrain(part, 0.0f, 1.0f) * 100)) + "%", SCREEN_W / 2, 40, color, 3, C);
    bar(g, SCREEN_W / 2 - 70, 72, 140, 8, part, color);
  }
}

void splash(TFT_eSprite& g, float part) {
  text(g, FW_NAME, SCREEN_W / 2, 54, col::text, 3, C);
  text(g, "T-Embed CC1101 multi-tool", SCREEN_W / 2, 84, col::dim, 1, C);
  bar(g, SCREEN_W / 2 - 70, 114, 140, 6, part, rgb(56, 189, 248));
  text(g, FW_VERSION, SCREEN_W / 2, 152, col::dim, 0, C);
}

void timeAxis(TFT_eSprite& g, int x, int y, int w, int minutes) {
  const bool days = minutes > 48 * 60;
  for (int k = 0; k <= 4; k++) {
    const int ago = minutes * (4 - k) / 4;
    String s = "now";
    if (ago && net::timeValid()) {
      static const char* const DAY[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
      time_t t = time(nullptr) - ago * 60;
      struct tm m;
      localtime_r(&t, &m);
      s = days ? String(DAY[m.tm_wday]) : clockText(m.tm_hour, m.tm_min, minutes >= 720);  // over half a day the same time comes twice
    } else if (ago) s = days ? "-" + String(ago / 1440.0f, ago % 1440 ? 1 : 0) + " d" : ago < 60 ? "-" + String(ago) + " min" : "-" + String(ago / 60.0f, ago % 60 ? 1 : 0) + " h";
    text(g, s, x + w * k / 4, y, col::dim, 0, k == 4 ? R : k ? C : L);
  }
}

void chart(TFT_eSprite& g, int x, int y, int w, int h, int n, const std::function<float(int)>& at, uint16_t color, int minutes, float minSpan, int digits) {
  static float v[SCREEN_W];  // one for each column: the average of what falls on it
  w = min(w, (int)SCREEN_W);
  float lo = NAN, hi = NAN;
  for (int c = 0; c < w; c++) v[c] = NAN;
  for (int i = 0, c = -1, k = 0; i < n; i++) {
    const float f = at(i);
    if (isnan(f)) continue;
    const int to = n > 1 ? (w - 1) * i / (n - 1) : w - 1;
    k = to == c ? k + 1 : 1;
    c = to;
    v[c] = k == 1 ? f : v[c] + (f - v[c]) / k;
    if (isnan(lo) || f < lo) lo = f;
    if (isnan(hi) || f > hi) hi = f;
  }
  timeAxis(g, x, y + h + 5, w, minutes);
  if (isnan(lo)) { g.drawFastHLine(x, y + h, w, col::line); return; }
  if (hi - lo < minSpan) { const float mid = (lo + hi) / 2; lo = mid - minSpan / 2; hi = mid + minSpan / 2; }
  const float pad = (hi - lo) * 0.08f, step = room::niceStep(hi - lo + 2 * pad, 5);
  lo -= pad, hi += pad;
  auto py = [&](float f) { return y + h - 1 - (int)((h - 1) * (f - lo) / (hi - lo)); };
  for (float f = ceilf(lo / step) * step; f <= hi; f += step) {
    const int gy = py(f);
    g.drawFastHLine(x, gy, w, col::panel2);
    if (gy > y + 1 || digits == 0) text(g, String(fabsf(f) < step / 100 ? 0.0f : f, digits), x - 5, gy - 4, col::dim, 0, R);
  }
  g.drawFastHLine(x, y + h, w, col::line);
  const int wide = n > 1 ? (w - 1) / (n - 1) + 1 : 1;  // columns between two neighbours
  const uint16_t under = blend(col::bg, color, 55);
  int px = -1, qy = 0;
  for (int c = 0; c < w; c++) {
    if (isnan(v[c])) continue;
    const int cy = py(v[c]);
    if (px >= 0 && c - px <= max(wide * 2, 4)) {
      for (int q = px + 1; q <= c; q++) {
        const int ly = qy + (cy - qy) * (q - px) / (c - px);
        g.drawFastVLine(x + q, ly, y + h - ly, under);
      }
      g.drawWideLine(x + px, qy, x + c, cy, 2.2f, color);
    } else {
      for (int q = px + 3; px >= 0 && q < c - 2; q += 5) g.drawFastHLine(x + q, qy + (cy - qy) * (q - px) / (c - px), 2, col::line);
      g.fillRect(x + c - (c > 0), cy - 1, 2, 2, color);
    }
    px = c;
    qy = cy;
  }
  if (px >= w - 1 - max(wide * 2, 4)) g.fillSmoothCircle(x + px, qy, 3, col::text, col::bg);
}

void bars(TFT_eSprite& g, int x, int y, float dbm, uint16_t color) {
  static const int8_t need[] = {-90, -80, -70, -60, -50};
  for (int i = 0; i < 5; i++) {
    int h = 4 + i * 3;
    g.fillRect(x + i * 6, y + 16 - h, 4, h, dbm > need[i] ? color : col::panel2);
  }
}

void lock(TFT_eSprite& g, int x, int y, uint16_t c) {
  g.fillRoundRect(x, y + 5, 8, 7, 1, c);
  g.drawRoundRect(x + 1, y, 6, 9, 3, c);
}

void gauge(TFT_eSprite& g, int cx, int cy, int r, int th, float v, uint16_t color, const String& big, const String& unit, float peak) {
  if (!(v > 0)) v = 0;
  v = min(v, 1.0f);
  g.drawArc(cx, cy, r, r - th, 45, 315, col::panel2, col::bg);
  int end = 45 + 270 * v;
  if (end > 46) g.drawArc(cx, cy, r, r - th, 45, end, color, col::bg);
  float a = (45 + 270 * v) * DEG_TO_RAD, rm = r - th / 2.0f;
  g.fillSmoothCircle(cx - sinf(a) * rm, cy + cosf(a) * rm, th / 2 + 1, col::text, color);
  if (!isnan(peak)) {
    float p = (45 + 270 * constrain(peak, 0.0f, 1.0f)) * DEG_TO_RAD;
    g.drawWideLine(cx - sinf(p) * (r - th), cy + cosf(p) * (r - th), cx - sinf(p) * r, cy + cosf(p) * r, 2, col::warn);
  }
  bool huge = r > 45 && textW(g, big, 4) <= 1.7f * (r - th);
  text(g, big, cx, cy - (huge ? 24 : 13), col::text, huge ? 4 : 3, C);
  text(g, unit, cx, cy + (huge ? 28 : 11), col::dim, 1, C);
}

void radar(TFT_eSprite& g, int cx, int cy, int r, const std::vector<Blip>& blips, uint16_t accent) {
  uint16_t ring = blend(col::bg, accent, 70);
  for (int k = 1; k <= 3; k++) g.drawCircle(cx, cy, r * k / 3, ring);
  g.drawFastHLine(cx - r, cy, 2 * r, ring);
  g.drawFastVLine(cx, cy - r, 2 * r, ring);
  float sweep = millis() % 3000 / 3000.0f * TWO_PI;
  for (int k = 0; k < 14; k++) {
    float a = sweep - k * 0.045f;
    g.drawLine(cx, cy, cx + sinf(a) * r, cy - cosf(a) * r, blend(accent, col::bg, 60 + k * 14));
  }
  for (int pass = 0; pass < 2; pass++)  // the chosen one goes on top
    for (auto& b : blips) {
      if (b.sel != (pass == 1)) continue;
      float a = (b.key * 2654435761u >> 16) / 65536.0f * TWO_PI, d = r * (0.1f + 0.86f * (1 - constrain(b.near01, 0.0f, 1.0f)));
      int x = cx + sinf(a) * d, y = cy - cosf(a) * d;
      g.fillCircle(x, y, b.sel ? 4 : 3, blend(col::panel2, b.color, 60 + 195 * constrain(b.fresh01, 0.0f, 1.0f)));
      if (b.sel) { g.drawCircle(x, y, 7, col::text); g.drawCircle(x, y, 8, col::text); }
    }
}

void donut(TFT_eSprite& g, int cx, int cy, int r, int th, const std::vector<Slice>& s, int sel) {
  float sum = 0, at = 180;  // 180 is the top
  for (auto& e : s) sum += e.value;
  if (sum <= 0) { g.drawArc(cx, cy, r, r - th, 0, 360, col::panel2, col::bg); return; }
  for (size_t i = 0; i < s.size(); i++) {
    float w = 360 * s[i].value / sum;
    int from = lroundf(at), to = lroundf(at + w) - (s.size() > 1 ? 2 : 0), grow = (int)i == sel ? 4 : 0;
    if (to > from) {
      if (to - from >= 359) g.drawArc(cx, cy, r + grow, r - th, 0, 360, s[i].color, col::bg);
      else g.drawArc(cx, cy, r + grow, r - th, from % 360, to % 360, s[i].color, col::bg);
    }
    at += w;
  }
}

bool qr(TFT_eSprite& g, const String& t, int x, int y, int size) {
  constexpr int MAXV = 12;
  static uint8_t* code = nullptr;
  static String made;
  static bool good = false;
  if (!code) code = (uint8_t*)ps_malloc(qrcodegen_BUFFER_LEN_FOR_VERSION(MAXV) * 2);
  if (!code) return false;
  if (made != t) {
    made = t;
    good = qrcodegen_encodeText(t.c_str(), code + qrcodegen_BUFFER_LEN_FOR_VERSION(MAXV), code, qrcodegen_Ecc_LOW, 1, MAXV, qrcodegen_Mask_AUTO, true);
  }
  if (!good) return false;
  int n = qrcodegen_getSize(code), k = max(1, (size - 6) / (n + 4)), off = (size - n * k) / 2;  // at least 2 light modules around it
  g.fillRoundRect(x, y, size, size, 6, TFT_WHITE);
  for (int r = 0; r < n; r++)
    for (int c = 0; c < n; c++)
      if (qrcodegen_getModule(code, c, r)) g.fillRect(x + off + c * k, y + off + r * k, k, k, TFT_BLACK);
  return true;
}

void pulses(TFT_eSprite& g, int x, int y, int w, int h, const uint16_t* us, int n, uint32_t from, float usPerPx, uint16_t color) {
  g.fillRoundRect(x, y, w, h, 4, col::panel);
  for (int k = 1; k < 8; k++) g.drawFastVLine(x + w * k / 8, y + 2, h - 4, blend(col::panel, col::line, 140));
  int hi = y + h / 5, lo = y + h - h / 5;
  float t = 0;
  int was = -1;
  for (int i = 0; i < n; i++) {
    float a = (t - from) / usPerPx, b = (t + us[i] - from) / usPerPx;
    t += us[i];
    if (b < 0) continue;
    if (a > w - 4) break;
    int px = x + 2 + max(0, (int)a), qx = x + 2 + min(w - 4, (int)b), at = i % 2 ? lo : hi;
    if (i % 2 == 0) g.fillRect(px, hi, max(1, qx - px), lo - hi, blend(col::panel, color, 60));
    g.drawFastHLine(px, at, max(1, qx - px + 1), color);
    if (was >= 0 && a >= 0) g.drawFastVLine(px, hi, lo - hi + 1, color);
    was = at;
  }
}

void stat(TFT_eSprite& g, int x, int y, int w, int h, const String& label, const String& value, const String& unit, uint16_t color, const Trace* trace, float lo, float hi) {
  g.fillRoundRect(x, y, w, h, 5, col::panel);
  if (trace && trace->n > 1) {  // the history fills the bottom of the tile
    int base = y + h - 4, tall = h - 26, px = -1, py = 0;
    for (int i = 0; i < trace->n; i++) {
      float f = trace->at(i);
      if (isnan(f)) { px = -1; continue; }
      int cx = x + 4 + (w - 9) * (Trace::N - trace->n + i) / (Trace::N - 1), cy = base - tall * constrain((f - lo) / (hi - lo), 0.0f, 1.0f);
      g.drawFastVLine(cx, cy, base - cy + 1, blend(col::panel, color, 50));
      if (px >= 0) g.drawLine(px, py, cx, cy, blend(col::panel, color, 170));
      px = cx;
      py = cy;
    }
  }
  text(g, label, x + 7, y + 5, col::dim, 0);
  int vw = text(g, value, x + 7, y + 16, col::text, h >= 46 ? 3 : 1);
  text(g, unit, x + 10 + vw, y + (h >= 46 ? 23 : 16), col::dim, 1);
}

bool Waterfall::begin(int w, int h) {
  end();
  s_ = new TFT_eSprite(nullptr);
  s_->setColorDepth(16);
  w_ = w;
  h_ = h;
  if (!s_->createSprite(w, h)) { delete s_; s_ = nullptr; return false; }
  s_->fillSprite(heat(0));
  return true;
}
void Waterfall::end() {
  if (s_) { s_->deleteSprite(); delete s_; }
  s_ = nullptr;
}
void Waterfall::push(const float* v, int bins) {
  if (!s_ || bins <= 0) return;
  uint16_t* p = (uint16_t*)s_->getPointer();
  memmove(p + 2 * w_, p, (h_ - 2) * w_ * 2);
  for (int x = 0; x < w_; x++) {
    uint16_t c = heat(v[x * bins / w_]);
    p[x] = p[x + w_] = c >> 8 | c << 8;  // sprites store the bytes swapped
  }
}
void Waterfall::draw(TFT_eSprite& g, int x, int y) {
  if (s_) s_->pushToSprite(&g, x, y);
}

int paragraph(TFT_eSprite& g, const String& s, int x, int y, int w, int maxLines, uint16_t color, int skip) {
  int lines = 0, n = s.length();
  auto put = [&](int a, int b) {
    if (lines >= skip && lines < skip + maxLines && b > a) text(g, s.substring(a, b), x, y + (lines - skip) * 17, color);
    lines++;
  };
  for (int from = 0; from < n;) {
    int nl = s.indexOf('\n', from);
    if (nl < 0) nl = n;
    int end = from, space = -1;
    while (end < nl) {
      int next = end + 1;
      while (next < nl && s[next] != ' ') next++;
      if (textW(g, s.substring(from, next)) > w) break;
      end = space = next;
    }
    if (end >= nl) { put(from, nl); from = nl + 1; continue; }
    if (space < 0) {  // one word wider than the line
      end = from + 1;
      while (end < nl && textW(g, s.substring(from, end + 1)) <= w) end++;
      put(from, end);
      from = end;
    } else { put(from, end); from = end + 1; }
  }
  return lines;
}
}  // namespace ui
