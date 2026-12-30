// Drawing helpers: text, header, footer, cards, lists and toasts.
#include <time.h>
#include "core.h"
#include "extender.h"
#include "guest.h"

namespace {
String toastText;
uint16_t toastColor = col::good;
uint32_t toastUntil = 0;

void useFont(TFT_eSprite& g, int size) {
  if (size == 2) { g.setFreeFont(&FreeSansBold9pt7b); return; }
  g.setFreeFont(nullptr);
  g.setTextFont(size == 0 ? 1 : size == 1 ? 2 : size == 3 ? 4 : 7);
}
}  // namespace

namespace ui {

uint16_t blend(uint16_t a, uint16_t b, uint8_t t) {
  int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31, br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
  return ((ar + (br - ar) * t / 255) << 11) | ((ag + (bg - ag) * t / 255) << 5) | (ab + (bb - ab) * t / 255);
}

// More than fits on any screen is cut off first: measuring and drawing need a copy, and a long web page would not fit on the stack
static const String& brief(const String& s, String& cut) {
  if (s.length() <= 330) return s;
  cut = s.substring(0, 330);
  return cut;
}

// The next letter of a text and where it ends. Broken bytes count as one letter each.
static uint32_t letter(const String& s, size_t& i) {
  const uint8_t c = s[i++];
  if (c < 0xC0) return c < 0x80 ? c : 0xFFFD;
  int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
  uint32_t u = c & (0x3F >> more);
  for (; more; more--, i++) {
    if ((s[i] & 0xC0) != 0x80) return 0xFFFD;
    u = u << 6 | (s[i] & 0x3F);
  }
  return u;
}
String ascii(const String& s, bool lines) {
  static const char PLAIN[] =  // U+00C0 to U+017F without their dots and strokes
      "AAAAAA?CEEEEIIIIDNOOOOOxOUUUUY??aaaaaa?ceeeeiiiidnooooo/ouuuuy?y"
      "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOo??RrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
  String o;
  o.reserve(s.length());
  for (size_t i = 0; i < s.length();) {
    const uint32_t u = letter(s, i);
    if ((u >= 32 && u < 127) || (u == '\n' && lines)) o += (char)u;
    else if (u >= 0xC0 && u < 0x180 && PLAIN[u - 0xC0] != '?') o += PLAIN[u - 0xC0];
    else if ((u >= 0x300 && u < 0x370) || (u >= 0x200B && u < 0x2010) || (u >= 0xFE00 && u < 0xFE10)) continue;  // dots on the letter before it, and things nobody sees
    else switch (u) {
      case 0xC6: o += "AE"; break;
      case 0xE6: o += "ae"; break;
      case 0xDE: o += "Th"; break;
      case 0xFE: o += "th"; break;
      case 0xDF: o += "ss"; break;
      case 0x152: o += "OE"; break;
      case 0x153: o += "oe"; break;
      case 0x20AC: o += "EUR"; break;
      case 0x2026: o += "..."; break;
      case 0xA0: case 0x202F: o += ' '; break;
      case 0xB4: case 0x2018: case 0x2019: case 0x201A: o += '\''; break;
      case 0x201C: case 0x201D: case 0x201E: o += '"'; break;
      case 0xB7: case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2015: case 0x2212: o += '-'; break;
      default: o += '?';
    }
  }
  return o;
}

int textW(TFT_eSprite& g, const String& s, int size) {
  String cut;
  useFont(g, size);
  return g.textWidth(brief(s, cut));
}

String fit(TFT_eSprite& g, const String& s, int maxW, int size) {
  if (s.length() <= 330 && textW(g, s, size) <= maxW) return s;
  String t = s.substring(0, 330);
  useFont(g, size);
  while (t.length() && g.textWidth(t + "..") > maxW) t.remove(t.length() - 1);
  return t + "..";
}

int text(TFT_eSprite& g, const String& s, int x, int y, uint16_t color, int size, Align a) {
  useFont(g, size);
  g.setTextDatum(a == L ? TL_DATUM : a == C ? TC_DATUM : TR_DATUM);
  g.setTextColor(color);
  String cut;
  int w = g.drawString(brief(s, cut), x, y);
  g.setTextDatum(TL_DATUM);
  g.setFreeFont(nullptr);
  g.setTextFont(2);
  return w;
}

bool hours24 = false;
String clockText(int h, int m, bool half) {
  char b[12];
  snprintf(b, sizeof b, "%d:%02d%s", hours24 ? h : h % 12 ? h % 12 : 12, m, hours24 || !half ? "" : h < 12 ? " AM" : " PM");
  return b;
}
void header(TFT_eSprite& g, const String& title, uint16_t accent) {
  g.fillRect(0, 0, SCREEN_W, HEAD, col::panel);
  g.fillRect(0, HEAD - 2, SCREEN_W, 2, accent);
  const bool guests = guest::on() || extender::on();
  text(g, fit(g, title, guests ? 160 : 190, 2), 8, 3, col::text, 2);
  // battery
  int x = SCREEN_W - 34;
  uint16_t c = power.charging || power.full ? col::good : power.percent <= 15 ? col::bad : col::text;
  g.drawRoundRect(x, 6, 24, 11, 2, col::dim);
  g.fillRect(x + 24, 9, 2, 5, col::dim);
  if (power.ok) g.fillRect(x + 2, 8, max(1, 20 * power.percent / 100), 7, c);
  int right = x - 5;
  if (power.ok) right -= text(g, String(power.percent) + "%", right, 3, col::dim, 1, R) + 8;
  if (net::timeValid()) {
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    right -= text(g, clockText(t.tm_hour, t.tm_min, false), right, 3, col::text, 1, R) + 8;
  }
  if (guests) {  // two people, and how many phones are on
    int n = guest::on() ? guest::phones() : extender::count();
    uint16_t c = n ? col::good : col::dim;
    right -= text(g, String(n), right, 3, c, 1, R) + 11;
    g.fillCircle(right + 1, 8, 2, ui::blend(col::panel, c, 150));
    g.fillRoundRect(right - 1, 12, 7, 5, 2, ui::blend(col::panel, c, 150));
    g.fillCircle(right - 5, 8, 3, c);
    g.fillRoundRect(right - 10, 12, 10, 5, 2, c);
  }
}

void footer(TFT_eSprite& g, const String& turn, const String& click, const String& back, const String& hold) {
  int y = SCREEN_H - FOOT;
  g.fillRect(0, y, SCREEN_W, FOOT, col::panel);
  int x = 8;
  if (turn.length()) {  // a ring with arrows means "turn"
    g.drawCircle(x + 5, y + 9, 5, col::dim);
    g.drawFastVLine(x + 5, y + 4, 3, col::text);
    x += 15;
    x += text(g, turn, x, y + 1, col::dim, 1) + 14;
  }
  if (click.length()) {  // a filled dot means "press"
    g.drawCircle(x + 5, y + 9, 5, col::dim);
    g.fillCircle(x + 5, y + 9, 3, col::text);
    x += 15;
    x += text(g, click, x, y + 1, col::dim, 1) + 14;
  }
  if (hold.length()) {  // a dot on a line means "keep it pressed"
    g.drawCircle(x + 5, y + 7, 5, col::dim);
    g.fillCircle(x + 5, y + 7, 3, col::text);
    g.drawFastHLine(x, y + 15, 11, col::text);
    x += 15;
    text(g, hold, x, y + 1, col::dim, 1);
  }
  if (back.length()) {
    int w = textW(g, back, 1);
    text(g, back, SCREEN_W - 8, y + 1, col::dim, 1, R);
    int ax = SCREEN_W - 8 - w - 10;
    g.fillTriangle(ax, y + 9, ax + 5, y + 5, ax + 5, y + 13, col::dim);
  }
}

void bar(TFT_eSprite& g, int x, int y, int w, int h, float v, uint16_t color) {
  if (!(v > 0)) v = 0;  // also what is no number at all
  v = min(v, 1.0f);
  int r = min(h / 2, 4);
  g.fillRoundRect(x, y, w, h, r, col::panel2);
  int f = (int)(w * v);
  if (f >= 2 * r) g.fillRoundRect(x, y, f, h, r, color);
  else if (f > 0) g.fillRect(x + 1, y + r / 2, f, h - r, color);
}

void card(TFT_eSprite& g, int x, int y, int w, int h, const String& label, const String& value, uint16_t color) {
  g.fillRoundRect(x, y, w, h, 5, col::panel);
  text(g, label, x + 7, y + 5, col::dim, 0);
  text(g, fit(g, value, w - 12, 1), x + 7, y + h - 19, color, 1);
}

void message(TFT_eSprite& g, const String& title, const String& body, uint16_t accent) {
  int lines = 1;
  for (char c : body) lines += c == '\n';
  int y = TOP + (BOTTOM - TOP - 24 - lines * 18) / 2;
  text(g, title, SCREEN_W / 2, y, accent, 2, C);
  y += 26;
  int from = 0;
  while (from <= (int)body.length()) {
    int nl = body.indexOf('\n', from);
    if (nl < 0) nl = body.length();
    text(g, fit(g, body.substring(from, nl), 304), SCREEN_W / 2, y, col::dim, 1, C);
    y += 18;
    from = nl + 1;
  }
}

void toast(const String& s, uint16_t color, uint32_t ms) {
  toastText = s;
  toastColor = color;
  toastUntil = millis() + ms;
}

void drawToast(TFT_eSprite& g) {
  if (!toastText.length()) return;
  if ((int32_t)(toastUntil - millis()) <= 0) { toastText = ""; return; }  // else it would come back after 25 days
  String s = fit(g, toastText, 280);
  int w = textW(g, s) + 28, x = (SCREEN_W - w) / 2;
  g.fillRoundRect(x, 118, w, 26, 8, col::panel2);
  g.drawRoundRect(x, 118, w, 26, 8, toastColor);
  text(g, s, SCREEN_W / 2, 123, col::text, 1, C);
}

int List::handle(const Input& in) {
  int n = items.size();
  if (!n) return -1;
  if (in.turn) {
    // In a long list a knob that spins on goes faster and faster. One slow click is always one row
    const uint32_t t = millis();
    if (n < 20 || t - turnAt_ > 90 || (run_ > 0) != (in.turn > 0)) run_ = 0;
    run_ = constrain(run_ + in.turn, -40, 40);
    turnAt_ = t;
    const int far = abs(run_), by = far < 6 ? 1 : far < 14 ? 2 : far < 24 ? 4 : max(4, n / 40);
    if (by > 1) quickAt_ = t ? t : 1;
    int was = sel;
    sel = constrain(sel + in.turn * by, 0, n - 1);
    if (sel != was) sfx::tick();
  }
  return in.click ? sel : -1;
}

void List::draw(TFT_eSprite& g, uint16_t accent, int y, int h) {
  const int rowH = 25;
  int rows = max(1, h / rowH), n = items.size();
  sel = constrain(sel, 0, max(0, n - 1));
  if (sel < top_) top_ = sel;
  if (sel >= top_ + rows) top_ = sel - rows + 1;
  top_ = constrain(top_, 0, max(0, n - rows));
  int w = n > rows ? SCREEN_W - 18 : SCREEN_W - 12;
  for (int i = top_; i < min(n, top_ + rows); i++) {
    int ry = y + (i - top_) * rowH;
    bool on = i == sel;
    if (on) {
      g.fillRoundRect(6, ry, w, rowH - 2, 5, blend(col::panel, accent, 70));
      g.fillRoundRect(6, ry, 4, rowH - 2, 2, accent);
    }
    int right = 6 + w - 8, vw = 0;
    if (items[i].dbm) { bars(g, right - 28, ry + 3, items[i].dbm, accent); right -= 36; vw = 36; }
    if (items[i].locked) { lock(g, right - 8, ry + 5, col::dim); right -= 14; vw += 14; }
    if (items[i].value.length()) {
      String v = fit(g, items[i].value, 130);
      vw += text(g, v, right, ry + 4, on ? col::text : col::dim, 1, R) + 10;
    }
    int left = 18;
    if (items[i].icon != Icon::COUNT) {
      icon(g, items[i].icon, 25, ry + 11, 16, on ? accent : blend(col::dim, accent, 120), on ? blend(col::panel, accent, 70) : col::bg);
      left = 40;
    }
    text(g, fit(g, items[i].label, w - 8 - left - vw), left, ry + 4, items[i].color, 1);
  }
  if (n > rows) {
    int th = max(10, h * rows / n);
    g.fillRoundRect(SCREEN_W - 7, y, 3, h, 1, col::panel);
    g.fillRoundRect(SCREEN_W - 7, y + (h - th) * top_ / (n - rows), 3, th, 1, accent);
  }
  if (quickAt_ && millis() - quickAt_ < 700) {  // where you are, while the rows fly past
    const String s = String(sel + 1) + " of " + String(n);
    const int bw = textW(g, s) + 20, by = y + h / 2 - 12;
    g.fillRoundRect((SCREEN_W - bw) / 2, by, bw, 24, 7, col::panel2);
    g.drawRoundRect((SCREEN_W - bw) / 2, by, bw, 24, 7, accent);
    text(g, s, SCREEN_W / 2, by + 4, col::text, 1, C);
  } else quickAt_ = 0;
}

TextEntry* TextEntry::live_ = nullptr;
static const char KEYS[] = "abcdefghijklmnopqrstuvwxyz0123456789 .-_@/:!?#$%&*+=,;'\"()[]{}<>\\|^~`ABCDEFGHIJKLMNOPQRSTUVWXYZ";
constexpr int KEY_N = sizeof(KEYS) - 1;

void TextEntry::open(const String& title, const String& start, size_t maxLen, std::function<void(const String&)> done) {
  title_ = title;
  text_ = start;
  max_ = maxLen;
  done_ = done;
  pick_ = 0;
  on_ = true;
  live_ = this;
}
void TextEntry::finish() {
  on_ = false;
  live_ = nullptr;
  if (done_) done_(text_);
}
bool TextEntry::type(const String& s) {
  if (!live_ || !live_->on_) return false;
  size_t end = min<size_t>(s.length(), live_->max_);
  while (end && end < s.length() && (s[end] & 0xC0) == 0x80) end--;  // not through the middle of a letter
  live_->text_ = s.substring(0, end);
  live_->finish();
  return true;
}
bool TextEntry::handle(const Input& in) {
  if (!on_) return false;
  if (in.turn) {
    int step = millis() - lastTurn_ < 45 ? 3 : 1;  // spin fast to skip ahead
    lastTurn_ = millis();
    pick_ = ((pick_ + in.turn * step) % KEY_N + KEY_N) % KEY_N;
    sfx::tick();
  }
  if (in.click && text_.length() < max_) text_ += KEYS[pick_];
  if (in.back) {
    if (text_.length()) {
      size_t at = text_.length() - 1;
      while (at && (text_[at] & 0xC0) == 0x80) at--;  // a letter can be up to four bytes
      text_.remove(at);
    }
    else { on_ = false; live_ = nullptr; }
  }
  if (in.hold) finish();
  return true;
}
void TextEntry::draw(TFT_eSprite& g, uint16_t accent) {
  header(g, title_, accent);
  g.fillRoundRect(8, 32, SCREEN_W - 16, 28, 5, col::panel);
  String t = ascii(text_);
  while (t.length() && textW(g, t) > SCREEN_W - 44) t.remove(0, 1);
  int w = text(g, t, 16, 38);
  if (millis() / 400 % 2) g.fillRect(18 + w, 37, 2, 18, accent);
  for (int k = -6; k <= 6; k++) {
    char c = KEYS[((pick_ + k) % KEY_N + KEY_N) % KEY_N];
    int x = SCREEN_W / 2 + k * 24 + (k > 0 ? 8 : k < 0 ? -8 : 0);
    if (x < 8 || x > SCREEN_W - 8) continue;
    if (k == 0) {
      g.fillRoundRect(x - 17, 74, 34, 38, 6, blend(col::panel, accent, 90));
      g.drawRoundRect(x - 17, 74, 34, 38, 6, accent);
    }
    if (c == ' ') g.drawRect(x - 6, k ? 98 : 102, 12, 2, k ? col::dim : col::text);
    else text(g, String(c), x, k ? 85 : 81, k ? col::dim : col::text, k ? 1 : 3, C);
  }
  text(g, "Hold the knob when done, or type on phone or PC", SCREEN_W / 2, 124, col::dim, 1, C);
  footer(g, "Pick", "Add", text_.length() ? "Delete" : "Cancel");
}

void Trace::draw(TFT_eSprite& g, int x, int y, int w, int h, float lo, float hi, uint16_t color) const {
  g.fillRoundRect(x, y, w, h, 4, col::panel);
  for (int k = 1; k < 4; k++) g.drawFastHLine(x + 2, y + h * k / 4, w - 4, blend(col::panel, col::line, 140));
  int px = -1, py = 0;
  for (int i = 0; i < n; i++) {
    float f = at(i);
    if (isnan(f)) { px = -1; continue; }
    int cx = x + 2 + (w - 5) * (N - n + i) / (N - 1);
    int cy = y + h - 3 - (int)((h - 6) * constrain((f - lo) / (hi - lo), 0.0f, 1.0f));
    if (px >= 0) { g.drawLine(px, py, cx, cy, color); g.drawLine(px, py + 1, cx, cy + 1, color); }
    px = cx;
    py = cy;
  }
}

void signal(TFT_eSprite& g, const String& name, const String& sub, float dbm, const Trace& t, uint16_t accent) {
  const char* word = isnan(dbm) ? "Lost" : dbm > -45 ? "Right here" : dbm > -60 ? "Close" : dbm > -75 ? "Near" : "Far";
  uint16_t c = isnan(dbm) ? col::dim : dbm > -60 ? col::good : dbm > -75 ? col::warn : col::bad;
  text(g, fit(g, name, 190, 2), 10, 31, col::text, 2);
  text(g, fit(g, sub, 190), 10, 50, col::dim);
  text(g, isnan(dbm) ? String("--") : String((int)dbm), SCREEN_W - 40, 29, c, 3, R);
  text(g, "dBm", SCREEN_W - 10, 36, col::dim, 1, R);
  text(g, word, SCREEN_W - 10, 53, c, 1, R);
  t.draw(g, 8, 74, SCREEN_W - 16, 60, -100, -30, accent);
  bar(g, 8, 139, SCREEN_W - 16, 8, isnan(dbm) ? 0 : (dbm + 100) / 70, c);
}

}  // namespace ui
