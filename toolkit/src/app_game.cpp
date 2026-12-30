// Six small games for a knob and a press. Every game can also play itself: that is the show behind its start card.
#include "apps.h"

namespace {
constexpr int SKY = 20;  // the score line is above, the game below
bool quiet = false;      // the game plays itself: no sound, no lights, no records
void snd(float hz, int ms, float vol = 0.5f) { if (!quiet) sfx::tone(hz, ms, vol); }

// Sparks and a short flash of the LED ring, shared because only one game runs at a time.
struct Spark { float x, y, vx, vy; uint16_t c; uint8_t life; };
Spark sparks[36];
uint16_t glowColor = 0;
uint8_t glow = 0;
void flash(uint16_t c, uint8_t level = 255) { if (!quiet) { glowColor = c; glow = level; } }
void burst(float x, float y, uint16_t c, int n, float speed) {
  for (auto& s : sparks) {
    if (s.life || n <= 0) continue;
    float a = random(628) / 100.0f, v = speed * (30 + random(70)) / 100;
    s = {x, y, cosf(a) * v, sinf(a) * v, c, (uint8_t)(18 + random(20))};
    n--;
  }
}
void stepSparks() { for (auto& s : sparks) if (s.life) { s.life--; s.x += s.vx; s.y += s.vy; s.vy += 0.03f; } }
void drawSparks(TFT_eSprite& g) { for (auto& s : sparks) if (s.life && s.y > SKY) g.fillRect(s.x, s.y, 2, 2, ui::blend(col::bg, s.c, min(255, s.life * 12))); }
void starSky(TFT_eSprite& g) { for (int i = 0; i < 40; i++) g.drawPixel((i * 97 + 13) % SCREEN_W, SKY + 4 + (i * 61) % 110, i % 3 ? col::line : col::dim); }

struct Game {
  enum State : uint8_t { READY, PLAY, PAUSED, OVER } state = READY;
  const char *name, *key, *how1, *how2;  // key = its record in /game.json
  uint16_t color;
  int score = 0, best = 0;
  bool dead = false, record = false;
  Game(const char* n, const char* k, uint16_t c, const char* h1, const char* h2) : name(n), key(k), how1(h1), how2(h2), color(c) {}
  virtual void start() = 0;
  virtual void input(const Input& in) = 0;   // every pass while it runs
  virtual void step() = 0;                   // every 16 ms
  virtual Input bot() = 0;                   // what a player would do now
  virtual void draw(TFT_eSprite& g) = 0;
  virtual void art(TFT_eSprite& g, float t) = 0;  // picture for the menu, 100 x 40
  virtual void run(bool on) {}               // the player starts or stops playing
  virtual void option(int turn) {}           // knob on the start card
  virtual bool lights() { return false; }    // true: the game sets the LEDs itself
  virtual bool needsBack() { return false; } // the side button is part of the game
  virtual bool lowWins() { return false; }
  virtual bool counts() { return true; }
  virtual String result() { return "Score " + String(score); }
  virtual String bestText() { return best ? String(best) : String(); }
};

// ================================================================ Breakout
struct Breakout : Game {
  Breakout() : Game("Breakout", "b", rgb(244, 114, 182), "Turn to move the paddle.", "Catch the falling capsules.") {}
  static constexpr int COLS = 10, ROWS = 5, BW = 31, BH = 10, TOPY = 30, PY = 158;
  struct Ball { float x, y, vx, vy; bool on; } ball[3];
  uint8_t brick[ROWS][COLS];
  float px, want, dx, dy;
  char drop = 0;  // the capsule that is falling: Wide, Slow, More balls, + life
  int lives, level, wide, slow;
  bool stuck;

  float half() { return (max(34, 58 - level * 4) + (wide ? 26 : 0)) / 2.0f; }
  void wall() {
    for (int r = 0; r < ROWS; r++) for (int c = 0; c < COLS; c++) {
      int p = (level - 1) % 4;
      bool on = p == 0 || (p == 1 && (r + c) % 2 == 0) || (p == 2 && c >= r && c < COLS - r) || (p == 3 && c % 3 != 2);
      brick[r][c] = on ? (level > 1 && r == 0 ? 2 : 1) : 0;
    }
  }
  void serve() {
    float v = min(4.6f, 2.5f + level * 0.25f);
    for (auto& b : ball) b.on = false;
    ball[0] = {px, PY - 5.0f, random(2) ? v * 0.5f : v * -0.5f, v * -0.87f, true};
    stuck = true;
    drop = 0;
    wide = slow = 0;
  }
  void start() override { score = 0; lives = 3; level = 1; wide = 0; px = want = 160; wall(); serve(); }
  void input(const Input& in) override {
    want = constrain(want + in.turn * 15, half(), SCREEN_W - half());
    if (in.click) stuck = false;
  }
  Input bot() override {
    Input in;
    Ball* b = &ball[0];
    for (auto& o : ball) if (o.on && (!b->on || o.y > b->y)) b = &o;
    float d = b->x + sinf(millis() % 3600000 / 700.0f) * 12 - want;
    if (fabsf(d) > 12) in.turn = d > 0 ? 1 : -1;
    in.click = stuck;
    return in;
  }
  void hit(int r, int c) {
    brick[r][c]--;
    score += 10 * level;
    float x = 5 + c * BW + BW / 2, y = TOPY + r * (BH + 2) + BH / 2;
    burst(x, y, shade(r), 5, 1.4f);
    snd(780 + (ROWS - r) * 70, 15, 0.4f);
    if (!drop && random(100) < 16) { drop = "WWSSMM+"[random(7)]; dx = x; dy = y; }
  }
  static uint16_t shade(int r) { static const uint16_t cs[] = {rgb(248, 113, 113), rgb(251, 146, 60), rgb(250, 204, 21), rgb(74, 222, 128), rgb(56, 189, 248)}; return cs[r]; }
  static uint16_t shade(char d) { return d == 'W' ? col::good : d == 'S' ? rgb(56, 189, 248) : d == 'M' ? col::warn : rgb(244, 114, 182); }
  void take() {
    if (drop == 'W') wide = 900;
    if (drop == 'S') slow = 600;
    if (drop == '+') lives = min(5, lives + 1);
    if (drop == 'M') {
      Ball b = ball[0];
      for (auto& o : ball) if (o.on) b = o;
      int k = 0;
      for (auto& o : ball) if (!o.on) { o = b; o.vx = k++ ? -b.vy * 0.6f : b.vy * 0.6f; o.vy = -fabsf(b.vy) * 0.9f; }
    }
    snd(1300, 40); flash(shade(drop));
    drop = 0;
  }
  void step() override {
    px += (want - px) * 0.35f;
    if (wide) wide--;
    if (slow) slow--;
    if (drop) {
      dy += 1.1f;
      if (dy > PY - 6 && dy < PY + 8 && fabsf(dx - px) < half() + 10) take();
      else if (dy > SCREEN_H + 6) drop = 0;
    }
    if (stuck) { ball[0].x = px; ball[0].y = PY - 5; return; }
    int alive = 0;
    for (auto& b : ball) if (b.on) { for (int k = 0; k < 2 && b.on; k++) if (move(b)) return; alive += b.on; }
    if (alive) return;
    burst(px, PY, color, 20, 2);
    flash(col::bad);
    if (--lives <= 0) dead = true; else { snd(180, 200); serve(); }
  }
  bool move(Ball& b) {  // half steps, so the ball never jumps over a brick. true = the wall is gone
    float f = slow ? 0.33f : 0.5f;
    b.x += b.vx * f;
    b.y += b.vy * f;
    if (b.x < 4) { b.x = 4; b.vx = fabsf(b.vx); }
    if (b.x > SCREEN_W - 4) { b.x = SCREEN_W - 4; b.vx = -fabsf(b.vx); }
    if (b.y < SKY + 4) { b.y = SKY + 4; b.vy = fabsf(b.vy); }
    if (b.vy > 0 && b.y >= PY - 4 && b.y < PY + 6 && fabsf(b.x - px) < half() + 4) {  // where it lands on the paddle sets the angle
      float v = sqrtf(b.vx * b.vx + b.vy * b.vy), a = constrain((b.x - px) / (half() + 4), -1.0f, 1.0f) * 1.05f;
      b.vx = v * sinf(a);
      b.vy = -v * cosf(a);
      b.y = PY - 5;
      snd(520, 12, 0.4f);
    }
    if (b.y > SCREEN_H + 6) b.on = false;
    int c = (b.x - 5) / BW, r = (b.y - TOPY) / (BH + 2);
    if (b.y < TOPY || r >= ROWS || b.x < 5 || c >= COLS || !brick[r][c]) return false;
    hit(r, c);
    float ox = fabsf(b.x - (5 + c * BW + BW / 2)) / BW, oy = fabsf(b.y - (TOPY + r * (BH + 2) + BH / 2)) / BH;
    if (ox > oy) b.vx = -b.vx; else b.vy = -b.vy;
    for (auto& row : brick) for (auto k : row) if (k) return false;
    level++;
    wall();
    serve();
    if (!quiet) { sfx::ok(); ui::toast("Level " + String(level)); }
    flash(col::good);
    return true;
  }
  void draw(TFT_eSprite& g) override {
    for (int i = 0; i < lives; i++) g.fillCircle(SCREEN_W - 10 - i * 12, 9, 4, color);
    ui::text(g, "Level " + String(level), SCREEN_W / 2, 1, col::dim, 1, ui::C);
    for (int r = 0; r < ROWS; r++) for (int c = 0; c < COLS; c++)
      if (brick[r][c]) {
        int x = 5 + c * BW, y = TOPY + r * (BH + 2);
        uint16_t k = brick[r][c] == 2 ? rgb(200, 208, 224) : shade(r);
        g.fillRoundRect(x, y, BW - 2, BH, 2, ui::blend(k, col::bg, 70));
        g.fillRoundRect(x, y, BW - 2, BH - 2, 2, k);
      }
    if (drop) { g.fillRoundRect(dx - 11, dy - 7, 22, 14, 6, shade(drop)); ui::text(g, String(drop), dx, dy - 8, col::bg, 1, ui::C); }
    float h = half();
    g.fillRoundRect(px - h, PY, 2 * h, 7, 3, wide ? col::good : color);
    g.fillRoundRect(px - h + 4, PY + 1, 2 * h - 8, 2, 1, col::text);
    for (auto& b : ball) if (b.on) {
      for (int k = 3; k > 0 && !stuck; k--) g.fillCircle(b.x - b.vx * k * 1.6f, b.y - b.vy * k * 1.6f, 4 - k, ui::blend(col::bg, slow ? shade('S') : color, 150 - k * 35));
      g.fillSmoothCircle(b.x, b.y, 4, col::text, col::bg);
    }
    if (stuck && state == PLAY) ui::text(g, "Press to launch", SCREEN_W / 2, 114, col::dim, 1, ui::C);
  }
  void art(TFT_eSprite& g, float t) override {
    for (int i = 0; i < 15; i++) if (i != 7 && i != 12) g.fillRoundRect(6 + i % 5 * 18, 4 + i / 5 * 7, 16, 5, 1, shade(i / 5));
    float p = fabsf(fmodf(t * 0.7f, 2) - 1);
    g.fillRoundRect(16 + p * 50, 36, 22, 4, 2, color);
    g.fillCircle(27 + p * 50 + sinf(t * 3) * 4, 33 - fabsf(sinf(t * 3)) * 7, 2, col::text);
  }
};

// ================================================================ Snake
struct Snake : Game {
  Snake() : Game("Snake", "s", col::good, "Turn to steer left or right.", "Mind the wall and your own tail.") {}
  static constexpr int CELL = 10, GW = 32, GH = 15, GY = 20;
  std::vector<uint16_t> body;  // tail first, y * GW + x
  int dir, food, gem, gemLeft, turnQ, eaten;
  uint32_t wait;

  bool in(int cell) { return std::find(body.begin(), body.end(), (uint16_t)cell) != body.end(); }
  int freeCell() { int c; do c = random(GW * GH); while (in(c) || c == food || c == gem); return c; }
  void start() override {
    score = dir = turnQ = eaten = 0;
    gem = food = -1;
    gemLeft = 0;
    wait = 0;
    body.clear();
    for (int i = 0; i < 4; i++) body.push_back(7 * GW + 8 + i);
    food = freeCell();
  }
  void input(const Input& i) override { turnQ = constrain(turnQ + i.turn, -2, 2); }
  int ahead(int d) {  // -1 = the wall
    static const int DX[] = {1, 0, -1, 0}, DY[] = {0, 1, 0, -1};
    int x = body.back() % GW + DX[d], y = body.back() / GW + DY[d];
    return x < 0 || y < 0 || x >= GW || y >= GH ? -1 : y * GW + x;
  }
  Input bot() override {
    Input i;
    if (turnQ) return i;
    int goal = gem >= 0 ? gem : food, bestD = 9999;
    for (int t : {0, 1, -1}) {
      int n = ahead((dir + t + 4) % 4);
      if (n < 0 || in(n)) continue;
      int d = abs(n % GW - goal % GW) + abs(n / GW - goal / GW);
      if (d < bestD) { bestD = d; i.turn = t; }
    }
    return i;
  }
  void step() override {
    if (++wait < (uint32_t)max(5, 11 - (int)body.size() / 6)) return;
    wait = 0;
    if (turnQ) { dir = (dir + (turnQ > 0 ? 1 : 3)) % 4; turnQ -= turnQ > 0 ? 1 : -1; }
    int n = ahead(dir);
    if (n < 0 || (n != body.front() && in(n))) {
      for (auto c : body) burst(c % GW * CELL + 5, GY + c / GW * CELL + 5, color, 2, 1.5f);
      dead = true;
      return;
    }
    body.push_back(n);
    if (gem >= 0 && --gemLeft <= 0) gem = -1;
    if (n != food && n != gem) { body.erase(body.begin()); return; }
    bool gold = n == gem;
    burst(n % GW * CELL + 5, GY + n / GW * CELL + 5, gold ? col::warn : col::bad, 10, 1.6f);
    flash(gold ? col::warn : col::good);
    score += gold ? 50 : 10;
    snd(gold ? 1700 : 1300, 30);
    if (gold) { gem = -1; return; }
    if (body.size() + 3 > GW * GH) { dead = true; return; }  // the field is full: no place for food
    food = freeCell();
    if (++eaten % 5 == 0) { gem = freeCell(); gemLeft = 45; }
  }
  void draw(TFT_eSprite& g) override {
    ui::text(g, "Length " + String(body.size()), SCREEN_W - 6, 1, col::dim, 1, ui::R);
    g.fillRect(0, GY, GW * CELL, GH * CELL, col::panel);
    for (int y = 0; y < GH; y++) for (int x = y % 2; x < GW; x += 2) g.fillRect(x * CELL, GY + y * CELL, CELL, CELL, ui::blend(col::panel, col::panel2, 60));
    g.drawRect(0, GY, GW * CELL, GH * CELL, col::line);
    int n = body.size();
    for (int i = 0; i < n; i++) {
      int x = body[i] % GW * CELL, y = GY + body[i] / GW * CELL;
      uint16_t c = ui::blend(rgb(16, 110, 66), color, (i + 1) * 255 / n);
      g.fillRoundRect(x + 1, y + 1, CELL - 2, CELL - 2, 3, c);
      if (i + 1 < n) {  // join it to the next piece
        int m = body[i + 1], ex = m % GW * CELL, ey = GY + m / GW * CELL;
        g.fillRect(min(x, ex) + 2, min(y, ey) + 2, abs(ex - x) + CELL - 4, abs(ey - y) + CELL - 4, c);
      }
    }
    int hx = body.back() % GW * CELL + 5, hy = GY + body.back() / GW * CELL + 5, sx = dir % 2 ? 2 : 0, sy = dir % 2 ? 0 : 2;
    int fx = dir == 0 ? 2 : dir == 2 ? -2 : 0, fy = dir == 1 ? 2 : dir == 3 ? -2 : 0;
    g.fillRect(hx + fx + sx - 1, hy + fy + sy - 1, 2, 2, col::bg);
    g.fillRect(hx + fx - sx - 1, hy + fy - sy - 1, 2, 2, col::bg);
    int ax = food % GW * CELL + 5, ay = GY + food / GW * CELL + 5;
    g.fillSmoothCircle(ax, ay + 1, 4, col::bad, col::panel);
    g.drawFastVLine(ax, ay - 4, 3, col::good);
    if (gem >= 0 && (gemLeft > 12 || millis() / 120 % 2)) {
      int x = gem % GW * CELL + 5, y = GY + gem / GW * CELL + 5;
      g.fillTriangle(x - 5, y, x + 5, y, x, y - 5, col::warn);
      g.fillTriangle(x - 5, y, x + 5, y, x, y + 5, rgb(217, 130, 20));
    }
  }
  void art(TFT_eSprite& g, float t) override {
    for (int i = 0; i < 26; i++) {
      float x = 12 + i * 2.6f, y = 22 + sinf(x * 0.13f + t * 2) * 10;
      g.fillCircle(x, y, 4, ui::blend(rgb(16, 110, 66), color, i * 10));
    }
    g.fillRect(77, 22 + sinf(77 * 0.13f + t * 2) * 10 - 2, 2, 2, col::bg);
    g.fillCircle(91, 20, 4, col::bad);
    g.drawFastVLine(91, 13, 4, col::good);
  }
};

// ================================================================ Lunar lander
struct Lander : Game {
  Lander() : Game("Lander", "l", rgb(125, 211, 252), "Turn to tilt, hold the knob to burn.", "Land slowly and upright on a pad.") {}
  static constexpr int COL = 10, N = SCREEN_W / COL + 1;
  uint8_t ground[N];
  struct Pad { uint8_t at, wide, times; } pad[2];
  float x, y, vx, vy, tilt, fuel;
  int ships, level, pauseT, burnT;
  bool burning = false, rawSeen = false;
  const char* word = "";

  void land() {  // new ground with two pads, the small one is worth more
    float h = 135;
    for (auto& v : ground) { h = constrain(h + random(-16, 17), 96.0f, 162.0f); v = h; }
    pad[0] = {(uint8_t)(2 + random(9)), (uint8_t)(level < 3 ? 5 : 4), 1};
    pad[1] = {(uint8_t)(18 + random(9)), (uint8_t)(level < 4 ? 3 : 2), 3};
    for (auto& p : pad) for (int i = 1; i <= p.wide; i++) ground[p.at + i] = ground[p.at];
    x = 60 + random(200);
    y = 34;
    vx = random(2) ? 0.35f : -0.35f;
    vy = 0;
    tilt = 0;
    pauseT = burnT = 0;
  }
  void start() override { score = 0; ships = 3; level = 1; fuel = 100; land(); }
  void run(bool on) override { rawSeen = false; burning = false; burnT = 0; }
  void input(const Input& in) override {
    if (!quiet) {
      burning = digitalRead(PIN_KNOB_KEY) == LOW;
      if (burning) rawSeen = true;
      if (in.click) { if (!rawSeen) burnT = 20; rawSeen = false; }  // a click from the phone page is a short burn
    }
    if (!pauseT) tilt = constrain(tilt + in.turn * 9.0f, -90.0f, 90.0f);
  }
  Input bot() override {
    Input in;
    int k = abs(x - (pad[0].at + pad[0].wide / 2.0f) * COL) < abs(x - (pad[1].at + pad[1].wide / 2.0f) * COL) ? 0 : 1;
    float goal = (pad[k].at + pad[k].wide / 2.0f) * COL, high = ground[pad[k].at] - 8 - y;
    float needX = constrain((goal - x) * 0.012f, -0.5f, 0.5f) - vx, lean = high < 14 ? 0 : constrain(needX * 130, -36.0f, 36.0f);
    if (fabsf(lean - tilt) > 5) in.turn = lean > tilt ? 1 : -1;
    float limit = fabsf(goal - x) > 22 && high < 40 ? 0 : 0.18f + max(0.0f, high) * 0.008f;
    burning = vy > limit || (fabsf(needX) > 0.15f && fabsf(tilt) > 15 && high > 20 && vy > 0.05f);
    return in;
  }
  float floorAt(float px) {
    px = constrain(px, 0.0f, SCREEN_W - 1.0f);
    int i = px / COL;
    float f = px / COL - i;
    return ground[i] + (ground[i + 1] - ground[i]) * f;
  }
  void step() override {
    if (pauseT) { if (--pauseT == 0) { if (ships) land(); else dead = true; } return; }
    bool fire = (burning || burnT > 0) && fuel > 0;
    if (burnT) burnT--;
    float a = tilt * DEG_TO_RAD;
    vy += 0.0060f;
    if (fire) {
      fuel = max(0.0f, fuel - 0.14f);
      vx += sinf(a) * 0.017f;
      vy -= cosf(a) * 0.017f;
      if (millis() / 16 % 2) burst(x - sinf(a) * 8, y + cosf(a) * 8, millis() % 3 ? col::warn : col::bad, 1, 0.5f);
      static uint32_t at = 0;
      if (millis() - at > 45) { at = millis(); snd(60 + random(30), 50, 0.5f); }
      flash(rgb(255, 120, 20), 120);
    }
    x += vx;
    y += vy;
    if (x < 6) { x = 6; vx = fabsf(vx) * 0.4f; }
    if (x > SCREEN_W - 6) { x = SCREEN_W - 6; vx = -fabsf(vx) * 0.4f; }
    if (y < SKY + 8) { y = SKY + 8; vy = max(vy, 0.0f); }
    if (y + 7 < min(floorAt(x - 5), floorAt(x + 5))) return;
    word = "Missed the pad";
    for (auto& p : pad) {
      if (x - 4 < p.at * COL || x + 4 > (p.at + p.wide) * COL) continue;
      if (vy > 0.5f || fabsf(vx) > 0.3f || fabsf(tilt) > 12) { word = vy > 0.5f ? "Too fast" : fabsf(vx) > 0.3f ? "Slipped" : "Tipped over"; break; }
      int won = 50 * p.times + (int)fuel / 4;
      score += won;
      level++;
      fuel = min(100.0f, fuel + 45);
      tilt = 0;
      y = ground[p.at] - 7;
      word = "Landed";
      pauseT = 90;
      if (!quiet) sfx::ok();
      flash(col::good);
      return;
    }
    burst(x, y, col::warn, 24, 2.2f);
    burst(x, y, col::text, 8, 1.2f);
    snd(90, 260, 0.7f);
    flash(col::bad);
    ships--;
    fuel = max(fuel, 60.0f);
    pauseT = 80;
  }
  static void ship(TFT_eSprite& g, float x, float y, float deg, bool fire, float s = 1) {
    float c = cosf(deg * DEG_TO_RAD) * s, n = sinf(deg * DEG_TO_RAD) * s;
    auto X = [&](float a, float b) { return x + a * c - b * n; };
    auto Y = [&](float a, float b) { return y + a * n + b * c; };
    if (fire) { float len = 11 + random(7); g.fillTriangle(X(-3, 5), Y(-3, 5), X(3, 5), Y(3, 5), X(0, len), Y(0, len), random(2) ? col::warn : rgb(255, 120, 20)); }
    g.drawLine(X(-4, 2), Y(-4, 2), X(-7, 7), Y(-7, 7), col::text);
    g.drawLine(X(4, 2), Y(4, 2), X(7, 7), Y(7, 7), col::text);
    g.fillTriangle(X(-5, 4), Y(-5, 4), X(5, 4), Y(5, 4), X(-4, -3), Y(-4, -3), col::dim);
    g.fillTriangle(X(5, 4), Y(5, 4), X(4, -3), Y(4, -3), X(-4, -3), Y(-4, -3), col::dim);
    g.fillSmoothCircle(X(0, -3), Y(0, -3), 5 * s, col::text, col::bg);
    g.fillCircle(X(0, -4), Y(0, -4), 2 * s, rgb(56, 140, 220));
  }
  void draw(TFT_eSprite& g) override {
    bool slow = vy < 0.5f, straight = fabsf(vx) < 0.3f;
    ui::text(g, "Fuel", 96, 1, fuel < 20 ? col::bad : col::dim);
    ui::bar(g, 126, 6, 54, 8, fuel / 100, fuel < 20 ? col::bad : color);
    ui::text(g, "Down " + String(max(0, (int)lroundf(vy * 20))), 192, 1, slow ? col::good : col::bad);
    ui::text(g, "Side " + String((int)lroundf(fabsf(vx) * 20)), 256, 1, straight ? col::good : col::bad);
    starSky(g);
    for (int i = 0; i < ships; i++) ship(g, 14 + i * 18, SKY + 14, 0, false, 0.7f);
    const uint16_t rock = rgb(70, 76, 96), edge = rgb(168, 176, 200);
    for (int px = 0; px < SCREEN_W; px++) { int f = floorAt(px); g.drawFastVLine(px, f, SCREEN_H - f, rock); g.drawFastVLine(px, f, 2, edge); }
    for (auto& p : pad) {
      int l = p.at * COL, w = p.wide * COL, h = ground[p.at];
      g.fillRect(l, h - 1, w, 4, p.times > 1 ? col::warn : col::good);
      ui::text(g, "x" + String(p.times), l + w / 2, h + 19 > SCREEN_H ? h - 19 : h + 3, col::text, 1, ui::C);     // no room below: above the pad
      if (millis() / 300 % 2) { g.fillCircle(l, h - 3, 2, col::text); g.fillCircle(l + w, h - 3, 2, col::text); }
    }
    bool gone = pauseT && strcmp(word, "Landed");
    if (!gone) ship(g, x, y, tilt, (burning || burnT) && fuel > 0 && !pauseT);
    if (pauseT) ui::text(g, word, SCREEN_W / 2, 66, gone ? col::bad : col::good, 3, ui::C);
  }
  void art(TFT_eSprite& g, float t) override {
    for (int i = 0; i < 12; i++) g.drawPixel((i * 37 + 9) % 100, 3 + (i * 17) % 28, col::dim);
    for (int px = 0; px < 100; px++) { int h = 34 + sinf(px * 0.12f) * 4 + sinf(px * 0.31f) * 2; if (px > 38 && px < 62) h = 36; g.drawFastVLine(px, h, 44 - h, rgb(90, 98, 120)); }
    g.fillRect(40, 35, 21, 3, col::good);
    ship(g, 50, 18 + sinf(t * 1.6f) * 6, sinf(t) * 8, cosf(t * 1.6f) < 0, 0.9f);
  }
};

// ================================================================ Safe cracker
struct Safe : Game {
  Safe() : Game("Safe", "c", col::warn, "Turn slowly and watch the ticks.", "Press on the tallest, heaviest one.") {}
  static constexpr int NUMS = 40, TICKS = 34;
  uint8_t tick[TICKS], code[5], fake;
  int at, found, need, level, left, openT, wrongT;  // left = time in steps of 16 ms
  int way, head = 0;                                // the bolts only click when turned the right way
  float shown = 0;
  int botWait = 0;

  void lock() {
    need = min(5, 2 + level);
    found = openT = 0;
    for (int i = 0; i < need; i++) do code[i] = random(NUMS); while (abs(code[i] - (i ? code[i - 1] : at)) < 6);
    fake = random(NUMS);
    way = 1;
  }
  void start() override { score = 0; level = 1; at = 0; shown = 0; wrongT = 0; left = 60 * 62; memset(tick, 0, sizeof tick); lock(); }
  void turn(int n) {
    int s = n > 0 ? 1 : -1, top = 0;
    for (int i = abs(n); i; i--) {
      at = (at + s + NUMS) % NUMS;
      shown += s;
      int d = abs(at - code[found]);
      d = min(d, NUMS - d);
      int h = 3 + random(3);
      if (s == way) {
        if (d == 0) h = 30;
        else if (d < 4) h = 13 - d * 2;
        else if (level > 1 && at == fake) h = 19;  // a worn spot that only sounds a bit heavy
      }
      tick[head = (head + 1) % TICKS] = h;
      top = max(top, h);
    }
    if (top == 30) { snd(240, 30, 1); flash(color); }
    else snd(2100 - top * 60, 4, 0.35f);
  }
  void input(const Input& in) override {
    if (openT) return;
    if (in.turn) turn(in.turn);
    if (!in.click) return;
    if (at != code[found]) { wrongT = 25; left -= 62 * 4; snd(130, 160, 0.7f); flash(col::bad); return; }
    found++;
    way = -way;
    fake = random(NUMS);
    score += 10 * level;
    left += 62 * 4;
    flash(col::good);
    snd(700 + found * 160, 60);
    if (found < need) return;
    score += 50 + left / 62;
    openT = 110;
    burst(82, 96, color, 30, 2.4f);
    if (!quiet) sfx::ok();
  }
  Input bot() override {
    Input in;
    if (openT || ++botWait < 6) return in;
    botWait = 0;
    if (at == code[found]) in.click = true; else in.turn = way;
    return in;
  }
  void step() override {
    if (wrongT) wrongT--;
    if (openT) { if (--openT == 0) { level++; left = min(left + 62 * 15, 62 * 99); lock(); } return; }
    if (--left <= 0) dead = true;
  }
  void draw(TFT_eSprite& g) override {
    int secs = left / 62;
    ui::text(g, "Safe " + String(level), SCREEN_W / 2, 1, col::dim, 1, ui::C);
    ui::text(g, String(secs) + " s", SCREEN_W - 6, 1, secs < 10 ? col::bad : col::text, 1, ui::R);
    const int cx = 82 + (wrongT ? (wrongT / 2 % 2 ? 2 : -2) : 0), cy = 96;
    const uint16_t steel = rgb(52, 60, 80);
    g.fillRoundRect(6, 25, 152, 142, 10, steel);
    g.drawRoundRect(6, 25, 152, 142, 10, col::line);
    for (int i = 0; i < 4; i++) g.fillCircle(i % 2 ? 147 : 17, i / 2 ? 156 : 36, 4, col::line);
    if (openT) {
      g.fillRoundRect(18, 37, 128, 118, 6, col::bg);
      for (int i = 0; i < 10; i++) g.fillRoundRect(36 + (i % 4) * 24 - i / 4 * 2 + i / 7 * 14, 138 - i / 4 * 13, 22, 11, 2, i % 2 ? color : rgb(217, 150, 20));
      ui::text(g, "Open!", 82, 62, col::good, 3, ui::C);
    } else {
      ui::ease(dial, shown, 40);
      g.fillSmoothCircle(cx, cy, 60, rgb(18, 22, 32), steel);
      for (int i = 0; i < NUMS; i++) {
        float a = (i - dial) * TWO_PI / NUMS, s = sinf(a), c = cosf(a);
        bool five = i % 5 == 0;
        g.drawLine(cx + s * 57, cy - c * 57, cx + s * (five ? 49 : 53), cy - c * (five ? 49 : 53), five ? col::text : col::dim);
        if (five) ui::text(g, String(i), cx + s * 40, cy - c * 40 - 4, col::dim, 0, ui::C);
      }
      g.fillSmoothCircle(cx, cy, 28, wrongT ? ui::blend(col::panel2, col::bad, 140) : col::panel2, rgb(18, 22, 32));
      for (int i = 0; i < 3; i++) { float a = -dial * TWO_PI / NUMS + i * TWO_PI / 3; g.drawWideLine(cx, cy, cx + sinf(a) * 20, cy - cosf(a) * 20, 6, col::dim, col::panel2); }
      g.fillTriangle(cx - 6, 30, cx + 6, 30, cx, 41, color);
    }
    const int x = 168, w = 146;
    for (int i = 0; i < need; i++) {  // the bolts
      int bx = x + 14 + i * 28;
      if (i < found) g.fillSmoothCircle(bx, 38, 9, col::good, col::bg);
      else { g.drawCircle(bx, 38, 9, i == found ? color : col::line); g.drawCircle(bx, 38, 8, i == found ? color : col::line); }
    }
    ui::text(g, openT ? String("Well done") : "Turn " + String(way > 0 ? "right" : "left"), x, 55, color, 2);
    g.fillRoundRect(x, 80, w, 86, 5, col::panel);
    ui::text(g, "TICKS", x + 6, 85, col::dim, 0);
    g.drawFastHLine(x + 4, 130, w - 8, col::line);
    for (int i = 0; i < TICKS; i++) {
      int h = tick[(head - i + TICKS) % TICKS], tx = x + w - 8 - i * 4;
      if (h) g.fillRect(tx, 130 - h, 2, h * 2, ui::blend(i ? color : col::text, col::panel, i * 6));
    }
  }
  float dial = 0;
  void art(TFT_eSprite& g, float t) override {
    float r = sinf(t * 0.8f) * 2;
    g.fillSmoothCircle(50, 21, 19, col::panel2, col::panel);
    for (int i = 0; i < 20; i++) { float a = r + i * TWO_PI / 20; g.drawLine(50 + sinf(a) * 18, 21 - cosf(a) * 18, 50 + sinf(a) * 14, 21 - cosf(a) * 14, i % 5 ? col::dim : col::text); }
    g.fillSmoothCircle(50, 21, 8, color, col::panel2);
    for (int i = 0; i < 6; i++) { int h = i == 3 ? 12 : 3 + i % 2 * 2; g.fillRect(8 + i * 4, 21 - h / 2, 2, h, color); g.fillRect(76 + i * 4, 21 - (i == 1 ? 6 : 2), 2, i == 1 ? 12 : 4, col::dim); }
  }
};

// ================================================================ Reflex
volatile uint32_t edgeAt[2];  // first press of the knob and the side button since the round began, in microseconds
void IRAM_ATTR onKnobKey() { if (!edgeAt[0]) edgeAt[0] = micros() | 1; }
void IRAM_ATTR onSideKey() { if (!edgeAt[1]) edgeAt[1] = micros() | 1; }

struct Reflex : Game {
  Reflex() : Game("Reflex", "r", rgb(167, 139, 250), "Press the moment it turns green.", "") {}
  static constexpr int ROUNDS = 5;
  enum Phase : uint8_t { WAIT, GO, SHOW } phase;
  bool duel = false, drawn, attached = false, skip[2] = {};
  int ms[ROUNDS], round, points[2], timer, last;
  uint32_t goAt;
  char note[24];

  void arm() { phase = WAIT; timer = 95 + random(220); drawn = false; goAt = 0; edgeAt[0] = edgeAt[1] = 0; }
  void start() override { score = round = points[0] = points[1] = 0; for (auto& m : ms) m = 0; arm(); }
  void run(bool on) override {
    if (on == attached) return;
    attached = on;
    skip[0] = skip[1] = false;
    if (on) { attachInterrupt(PIN_KNOB_KEY, onKnobKey, FALLING); attachInterrupt(PIN_SIDE_KEY, onSideKey, FALLING); if (phase != SHOW) arm(); }
    else { detachInterrupt(PIN_KNOB_KEY); detachInterrupt(PIN_SIDE_KEY); }
  }
  void option(int turn) override { duel = turn > 0; }
  bool needsBack() override { return duel; }
  bool lights() override { return true; }
  bool lowWins() override { return true; }
  bool counts() override { return !duel; }
  String result() override { return duel ? String(points[0]) + " : " + String(points[1]) : "Average " + String(score) + " ms"; }
  String bestText() override { return best ? String(best) + " ms" : String(); }

  void show(const char* s, int t = 75) { strlcpy(note, s, sizeof note); phase = SHOW; timer = t; }
  void pressed(int who, uint32_t when) {
    bool early = phase == WAIT || !goAt || (int32_t)(when - goAt) < 0;
    int took = early ? 500 : min(999, (int)((when - goAt) / 1000));
    char b[24];
    if (duel) {
      last = early ? 1 - who : who;
      points[last]++;
      snprintf(b, sizeof b, early ? "%s: too soon" : "%s: %d ms", who ? "Side" : "Knob", took);
    } else {
      ms[round] = took;
      snprintf(b, sizeof b, early ? "Too soon" : "%d ms", took);
    }
    if (early) snd(150, 160, 0.7f); else snd(1200, 40);
    show(b);
  }
  void input(const Input& in) override {
    if (phase == GO && drawn && !goAt) goAt = micros();  // the green picture is out now
    if (in.hold) skip[0] = false;
    bool key[2] = {in.click, in.back};
    for (int i = 0; i < (duel ? 2 : 1); i++) {
      uint32_t t = edgeAt[i];
      if (key[i]) { if (skip[i]) { skip[i] = false; key[i] = false; } }  // the release of a press that has been counted
      if (t && !quiet) { skip[i] = true; if (key[i]) skip[i] = false; } else if (key[i]) t = micros();
      if (phase == SHOW) { if (t) edgeAt[i] = 0; continue; }
      if (t) {  // in a duel the earlier press counts
        uint32_t o = edgeAt[1 - i];
        if (duel && !i && o && (int32_t)(o - t) < 0) { skip[1] = true; pressed(1, o); } else pressed(i, t);
        return;
      }
    }
  }
  Input bot() override { Input in; in.click = phase == GO && timer < -14 && random(5) == 0; return in; }
  void step() override {
    timer--;
    if (phase == WAIT && timer <= 0) { phase = GO; timer = 0; }
    if (phase == GO && timer < -60 * 3 && !duel) { goAt = micros() - 999000; pressed(0, micros()); }
    if (phase != SHOW || timer > 0) return;
    round++;
    if (duel ? max(points[0], points[1]) >= ROUNDS : round >= ROUNDS) {
      for (int m : ms) score += m;
      score /= ROUNDS;
      dead = true;
    } else arm();
  }
  void leds() {
    if (phase == GO) ::leds::fill(0, 255, 60);
    else if (phase == WAIT) ::leds::fill(60, 0, 0);
    else ::leds::fill(0, 0, 0);
    ::leds::show();
  }
  void draw(TFT_eSprite& g) override {
    uint16_t c = phase == WAIT ? rgb(150, 30, 40) : phase == GO ? rgb(20, 170, 80) : col::panel;
    if (phase == GO) drawn = true;
    g.fillRoundRect(6, 24, SCREEN_W - 12, 96, 10, c);
    ui::text(g, phase == WAIT ? "Wait ..." : phase == GO ? "Press!" : note, SCREEN_W / 2, 60, col::text, 3, ui::C);
    if (duel) {
      ui::text(g, "First to " + String(ROUNDS) + " wins", SCREEN_W / 2, 1, col::dim, 1, ui::C);
      for (int k = 0; k < 2; k++) {
        int x = k ? SCREEN_W - 10 : 10;
        uint16_t pc = k ? rgb(34, 211, 238) : rgb(244, 114, 182);
        ui::text(g, k ? "Side button" : "Knob", x, 126, pc, 1, k ? ui::R : ui::L);
        for (int i = 0; i < ROUNDS; i++) { int cx = k ? x - 8 - i * 20 : x + 8 + i * 20; if (i < points[k]) g.fillSmoothCircle(cx, 153, 7, pc, col::bg); else g.drawCircle(cx, 153, 7, col::line); }
      }
      return;
    }
    ui::text(g, "Round " + String(min(ROUNDS, round + 1)) + " of " + String(ROUNDS), SCREEN_W / 2, 1, col::dim, 1, ui::C);
    for (int i = 0; i < ROUNDS; i++) {
      int x = 8 + i * 62;
      g.fillRoundRect(x, 126, 56, 38, 5, i == round && phase != SHOW ? col::panel2 : col::panel);
      if (!ms[i]) continue;
      ui::bar(g, x + 5, 153, 46, 6, ms[i] / 500.0f, ms[i] < 230 ? col::good : ms[i] < 330 ? col::warn : col::bad);
      ui::text(g, ms[i] == 500 ? "early" : String(ms[i]), x + 28, 131, col::text, 1, ui::C);
    }
  }
  void art(TFT_eSprite& g, float t) override {
    bool go = fmodf(t, 3) > 2;
    for (int i = 0; i < 3; i++) {
      bool on = go ? i == 2 : i == (int)fmodf(t, 3);
      uint16_t c = i == 0 ? col::bad : i == 1 ? col::warn : col::good;
      g.fillSmoothCircle(22 + i * 28, 21, 11, on ? c : ui::blend(col::panel, c, 60), col::panel);
    }
  }
};

// ================================================================ Cave run
struct Cave : Game {
  Cave() : Game("Cave", "v", rgb(251, 146, 60), "Turn to fly up and down.", "Stay off the rock, collect the gems.") {}
  static constexpr int COL = 8, N = SCREEN_W / COL + 2, SX = 64;
  uint8_t top[N], low[N], gemY[N];
  int first, gems, run_, goal, gap;
  float off, y, want, mid, speed;

  void column(int i) {
    if (random(9) == 0 || fabsf(mid - goal) < 3) goal = SKY + 34 + random(SCREEN_H - SKY - 68);
    float g2 = gap / 2.0f;
    mid = constrain(mid + constrain((goal - mid) * 0.16f, -5.0f, 5.0f), SKY + 6 + g2, SCREEN_H - 6 - g2);
    top[i] = max(SKY + 2, (int)(mid - g2) - (int)random(5));
    low[i] = min(SCREEN_H - 2, (int)(mid + g2) + (int)random(5));
    gemY[i] = random(26) == 0 ? mid + random(-gap / 4, gap / 4 + 1) : 0;
  }
  void start() override {
    score = gems = run_ = first = 0;
    gap = 104;
    off = 0;
    speed = 2;
    mid = goal = y = want = 95;
    for (int i = 0; i < N; i++) { column(i); if (i < 14) gemY[i] = 0; }
  }
  void input(const Input& in) override { want = constrain(want + in.turn * 9, SKY + 4.0f, SCREEN_H - 4.0f); }
  float at(uint8_t* v, float px) { float w = (px + off) / COL; int i = w; return v[(first + i) % N] + (v[(first + i + 1) % N] - v[(first + i) % N]) * (w - i); }
  Input bot() override {
    Input in;
    float m = (at(top, SX + 24) + at(low, SX + 24)) / 2;
    if (fabsf(m - want) > 6) in.turn = m > want ? 1 : -1;
    return in;
  }
  void step() override {
    y += (want - y) * 0.22f;
    off += speed;
    while (off >= COL) { off -= COL; int i = first; first = (first + 1) % N; column(i); if (++run_ % 40 == 0) { gap = max(46, gap - 5); speed = min(3.8f, speed + 0.1f); } }
    score = run_ + gems * 25;
    for (int k = 0; k < 3; k++) {
      int i = (first + (int)((SX - 8 + k * 8 + off) / COL)) % N;
      if (gemY[i] && fabsf(gemY[i] - y) < 11) { gems++; burst(SX, gemY[i], col::warn, 10, 1.6f); snd(1500, 30); flash(col::warn); gemY[i] = 0; }
    }
    if (random(2)) burst(SX - 10, y + 1, rgb(255, 120, 20), 1, 0.4f);
    for (int dx : {-7, 0, 8}) if (y - 4 < at(top, SX + dx) || y + 4 > at(low, SX + dx)) { burst(SX, y, color, 34, 2.5f); snd(80, 300, 0.8f); dead = true; return; }
  }
  void draw(TFT_eSprite& g) override {
    static const uint16_t rocks[] = {rgb(72, 58, 110), rgb(40, 86, 110), rgb(110, 60, 60), rgb(50, 96, 70)};
    int z = run_ / 160 % 4;
    uint16_t rock = ui::blend(rocks[z], rocks[(z + 1) % 4], run_ % 160 * 255 / 160), edge = ui::blend(rock, col::text, 110);
    for (int px = 0; px < SCREEN_W; px++) {
      int t = at(top, px), b = at(low, px);
      g.drawFastVLine(px, SKY, t - SKY, rock);
      g.drawFastVLine(px, t - 2, 2, edge);
      g.drawFastVLine(px, b, SCREEN_H - b, rock);
      g.drawFastVLine(px, b, 2, edge);
    }
    for (int k = 0; k < N - 1; k++) if (int gy = gemY[(first + k) % N]) {
      int gx = k * COL - off;
      g.fillTriangle(gx - 6, gy, gx + 6, gy, gx, gy - 6, col::warn);
      g.fillTriangle(gx - 6, gy, gx + 6, gy, gx, gy + 6, rgb(217, 130, 20));
    }
    if (!dead) plane(g, SX, y, constrain((want - y) * 0.06f, -0.6f, 0.6f));
    ui::text(g, String(gems) + (gems == 1 ? " gem" : " gems"), SCREEN_W - 6, 1, col::warn, 1, ui::R);
  }
  static void plane(TFT_eSprite& g, float x, float y, float a) {
    float c = cosf(a), s = sinf(a);
    auto X = [&](float p, float q) { return x + p * c - q * s; };
    auto Y = [&](float p, float q) { return y + p * s + q * c; };
    g.fillTriangle(X(-9, -5), Y(-9, -5), X(-9, 5), Y(-9, 5), X(10, 0), Y(10, 0), col::text);
    g.fillTriangle(X(-9, -5), Y(-9, -5), X(-9, 5), Y(-9, 5), X(-4, 0), Y(-4, 0), rgb(251, 146, 60));
    g.fillCircle(X(1, 0), Y(1, 0), 2, rgb(56, 140, 220));
  }
  void art(TFT_eSprite& g, float t) override {
    for (int px = 0; px < 100; px++) {
      float w = px + t * 30, m = sinf(w * 0.05f) * 6;
      int a = 9 + m + sinf(w * 0.4f), b = 34 + m + sinf(w * 0.33f);
      g.drawFastVLine(px, 0, a, rgb(72, 58, 110));
      g.drawFastVLine(px, b, 44 - b, rgb(72, 58, 110));
    }
    plane(g, 34, 21 + sinf((34 + t * 30) * 0.05f) * 6, 0);
    g.fillTriangle(70, 21, 78, 21, 74, 16, col::warn);
    g.fillTriangle(70, 21, 78, 21, 74, 26, rgb(217, 130, 20));
  }
};

Breakout breakout; Snake snake; Lander lander; Safe safe; Reflex reflex; Cave cave;
Game* const GAMES[] = {&breakout, &snake, &lander, &safe, &reflex, &cave};
constexpr int GAME_N = 6;

struct GameApp : App {
  GameApp() : App("game", "Games", "Six games for the knob", Icon::Game, rgb(244, 114, 182)) {}
  int sel = 0;
  Game* cur = nullptr;  // nullptr = the menu
  uint32_t stepAt = 0;
  bool demo = false;

  void loadBest() { JsonDocument d; store::load("/game.json", d); for (Game* g : GAMES) g->best = d[g->key] | 0; }
  void saveBest() { JsonDocument d; for (Game* g : GAMES) d[g->key] = g->best; store::save("/game.json", d); }

  void enter() override { cur = nullptr; quiet = demo = false; loadBest(); }
  void exit() override { pause(); endDemo(); sfx::stop(); }
  bool keepAwake() override { return cur && cur->state == Game::PLAY; }
  int fps() override { return 40; }

  void begin(Game* g) {  // a new game for a person
    cur = g;
    quiet = false;
    glow = 0;
    memset(sparks, 0, sizeof sparks);
    g->dead = false;
    g->start();
    g->state = Game::PLAY;
    g->run(true);
    stepAt = millis();
  }
  void ready(Game* g) {  // the start card, with the game playing itself behind it
    cur = g;
    if (g->state == Game::PAUSED) return;
    quiet = true;
    memset(sparks, 0, sizeof sparks);
    g->dead = false;
    g->state = Game::READY;
    g->start();
    stepAt = millis();
  }
  void pause() { if (cur && cur->state == Game::PLAY) { cur->run(false); cur->state = Game::PAUSED; } }
  void resume() { quiet = false; cur->state = Game::PLAY; cur->run(true); stepAt = millis(); }
  void toMenu() { cur = nullptr; quiet = false; leds::off(); }
  void finish() {
    cur->run(false);
    cur->state = Game::OVER;
    cur->record = cur->counts() && cur->score > 0 && (!cur->best || (cur->lowWins() ? cur->score < cur->best : cur->score > cur->best));
    if (cur->record) { cur->best = cur->score; saveBest(); }
    if (cur->record || !cur->counts()) sfx::ok(); else sfx::err();
    flash(cur->record ? col::good : col::bad);
  }
  void endDemo() {
    if (!demo) return;
    demo = quiet = false;
    for (Game* g : GAMES) g->state = Game::READY;
    cur = nullptr;
    loadBest();
  }

  void steps() {
    if (millis() - stepAt > 100) stepAt = millis() - 16;  // after a slow moment do not rush to catch up
    while (millis() - stepAt >= 16) {
      stepAt += 16;
      stepSparks();
      if (cur->state != Game::PLAY && cur->state != Game::READY) continue;
      if (quiet) { cur->input(cur->bot()); }
      cur->step();
      if (!cur->dead) continue;
      if (quiet) { cur->dead = false; cur->start(); }
      else { finish(); return; }
    }
  }
  void loop(const Input& in) override {
    if (demo && in.any()) { endDemo(); return; }
    if (!cur) {
      if (in.back) { goHome(); return; }
      int was = sel;
      sel = constrain(sel + in.turn, 0, GAME_N - 1);
      if (sel != was) sfx::tick();
      if (in.click) ready(GAMES[sel]);
      return;
    }
    if (demo && cur->state != Game::READY) return;
    switch (cur->state) {
      case Game::READY:
        if (in.back) { toMenu(); return; }
        if (in.turn) cur->option(in.turn);
        if (in.click) { begin(cur); return; }
        break;
      case Game::PLAY:
        if (cur->needsBack() ? in.hold : in.back) { pause(); return; }
        cur->input(in);
        break;
      case Game::PAUSED:
        if (in.back) { toMenu(); return; }
        if (in.click) resume();
        else if (in.hold) begin(cur);
        return;
      case Game::OVER:
        if (in.back) { cur->state = Game::READY; toMenu(); return; }
        if (in.click) { begin(cur); return; }
    }
    steps();
    lights();
  }
  void lights() {
    static uint32_t at = 0;
    if (quiet || millis() - at < 30) return;
    at = millis();
    if (cur->lights() && cur->state == Game::PLAY) { reflex.leds(); return; }
    leds::fill565(glowColor, glow);
    leds::show();
    glow = glow > 24 ? glow - 24 : 0;
  }

  // ---- drawing
  static void shade(TFT_eSprite& g) {  // everything at half brightness. Two pixels at a time, their bytes are swapped
    uint32_t* p = (uint32_t*)g.getPointer();
    if (!p) return;
    for (int i = 0; i < SCREEN_W * SCREEN_H / 2; i++) {
      uint32_t v = p[i];
      if (!v) continue;
      v = (v >> 8 & 0x00FF00FF) | (v << 8 & 0xFF00FF00);
      v = v >> 1 & 0x7BEF7BEF;
      p[i] = (v >> 8 & 0x00FF00FF) | (v << 8 & 0xFF00FF00);
    }
  }
  void panel(TFT_eSprite& g, int y, int h) {
    shade(g);
    g.fillRoundRect(26, y, 268, h, 10, col::panel);
    g.drawRoundRect(26, y, 268, h, 10, cur->color);
  }
  void drawMenu(TFT_eSprite& g) {
    ui::header(g, title, color);
    float t = millis() % 3600000 / 1000.0f;
    for (int i = 0; i < GAME_N; i++) {
      Game& m = *GAMES[i];
      int x = 5 + i % 3 * 105, y = 27 + i / 3 * 63;
      bool on = i == sel;
      g.fillRoundRect(x, y, 100, 60, 7, col::panel);
      g.setViewport(x, y + 1, 100, 42);
      m.art(g, on ? t : 1.3f);
      g.resetViewport();
      if (on) { g.drawRoundRect(x, y, 100, 60, 7, m.color); g.drawRoundRect(x + 1, y + 1, 98, 58, 6, m.color); }
      ui::text(g, m.name, x + 7, y + 43, on ? col::text : col::dim);
      bool wait = m.state == Game::PAUSED;
      if (wait) for (int k : {84, 90}) g.fillRect(x + k, y + 46, 3, 10, m.color);  // two bars: it waits
      else ui::text(g, m.bestText(), x + 93, y + 48, col::dim, 0, ui::R);
    }
    ui::footer(g, "Choose", "Play");
  }
  void draw(TFT_eSprite& g) override {
    if (!cur) { drawMenu(g); return; }
    Game& m = *cur;
    if (m.state != Game::READY && !(&m == &reflex)) ui::text(g, "Score " + String(m.score), 6, 1, col::text);
    m.draw(g);
    drawSparks(g);
    if (m.state == Game::PLAY) return;
    if (m.state == Game::READY) {
      panel(g, 34, 108);
      ui::text(g, m.name, SCREEN_W / 2, 41, m.color, 3, ui::C);
      ui::text(g, m.how1, SCREEN_W / 2, 71, col::text, 1, ui::C);
      ui::text(g, &m == &reflex ? (reflex.duel ? "Two players: knob and side button." : "One player, five rounds.") : m.how2, SCREEN_W / 2, 89, col::text, 1, ui::C);
      String b = m.bestText();
      ui::text(g, b.length() ? "Best " + b : "No record yet", SCREEN_W / 2, 116, m.color, 1, ui::C);
      ui::footer(g, &m == &reflex ? "One or two players" : "", "Start", "Games");
    } else if (m.state == Game::PAUSED) {
      panel(g, 50, 72);
      ui::text(g, "Paused", SCREEN_W / 2, 59, m.color, 3, ui::C);
      ui::text(g, "It waits for you, also when you leave.", SCREEN_W / 2, 92, col::dim, 1, ui::C);
      ui::footer(g, "", "Go on", "Games", "Start over");
    } else {
      bool more = m.counts() && m.best && !m.record;
      panel(g, more ? 44 : 50, more ? 88 : 74);
      int y = more ? 53 : 60;
      String t = m.record ? "New record!" : &m == &reflex && reflex.duel ? (reflex.points[0] > reflex.points[1] ? "The knob wins!" : "The side button wins!") : &m == &reflex ? "Well done" : "Game over";
      ui::text(g, t, SCREEN_W / 2, y, m.record ? col::good : col::text, 3, ui::C);
      ui::text(g, m.result(), SCREEN_W / 2, y + 31, col::text, 2, ui::C);
      if (more) ui::text(g, "Best " + m.bestText(), SCREEN_W / 2, 107, m.color, 1, ui::C);
      ui::footer(g, "", "Play again", "Games");
    }
  }

  Game* named(const String& s) { for (Game* g : GAMES) if (s.equalsIgnoreCase(g->name)) return g; return nullptr; }
  bool command(const String& verb, const String& args) override {
    static const char* const STATE[] = {"ready", "playing", "paused", "over"};
    if (verb == "scores") {
      if (!isOpen(this)) loadBest();
      JsonDocument d;
      for (Game* g : GAMES) d[g->name] = g->best;
      cmd::reply(d);
      return true;
    }
    if (verb == "state") {
      JsonDocument d;
      d["open"] = isOpen(this);
      if (cur) { d["game"] = cur->name; d["state"] = STATE[cur->state]; d["score"] = cur->score; }
      for (Game* g : GAMES) if (g->state == Game::PAUSED) d["paused"].add(g->name);
      cmd::reply(d);
      return true;
    }
    if (verb == "forget") {  // records
      if (args != "scores") { cmd::error("game forget scores: this clears all records"); return true; }
      for (Game* g : GAMES) g->best = 0;
      saveBest();
      cmd::ok();
      return true;
    }
    if (verb != "play" && verb != "pause" && verb != "demo") return false;
    if (!isOpen(this)) { cmd::error("open game first"); return true; }
    if (verb == "pause") { if (!cur || cur->state != Game::PLAY) cmd::error("no game is running"); else { pause(); cmd::ok(); } return true; }
    if (verb == "play") {
      Game* g = named(args);
      if (!g) { cmd::error("which game? breakout, snake, lander, safe, reflex or cave"); return true; }
      endDemo();
      pause();
      if (g->state == Game::PAUSED) { cur = g; resume(); } else begin(g);
      cmd::ok();
      return true;
    }
    int n = args.toInt();
    endDemo();
    pause();
    JsonDocument d;
    d["ok"] = true;
    d["pages"] = 12;
    cmd::reply(d);
    if (n < 1 || n > 12) { cur = nullptr; return true; }
    demo = quiet = true;
    static const int BEST[] = {2140, 380, 615, 290, 238, 1475};
    for (int i = 0; i < GAME_N; i++) { GAMES[i]->best = BEST[i]; GAMES[i]->state = Game::READY; }
    snake.state = Game::PAUSED;
    if (n == 1) { cur = nullptr; return true; }
    // 2 to 7 = each game after some seconds of playing itself, then the cards
    cur = GAMES[n <= 7 ? n - 2 : n == 8 ? 0 : n == 9 ? 2 : n == 10 ? 5 : 4];
    snake.state = Game::READY;
    memset(sparks, 0, sizeof sparks);
    cur->dead = false;
    reflex.duel = n == 12;
    cur->start();
    static const uint16_t RUN[] = {900, 1500, 170, 500, 700, 700};
    for (int i = 0; n < 11 && i < RUN[n <= 7 ? n - 2 : n == 10 ? 5 : 0]; i++) { stepSparks(); cur->input(cur->bot()); cur->step(); if (cur->dead) { cur->dead = false; cur->start(); } }
    cur->state = n <= 7 || n >= 11 ? Game::PLAY : n == 8 ? Game::READY : n == 9 ? Game::PAUSED : Game::OVER;
    if (n == 10) cur->record = true;
    if (n == 6) { static const int M[] = {251, 212, 0, 0, 0}; memcpy(reflex.ms, M, sizeof M); reflex.round = 2; reflex.arm(); reflex.timer = 200; }
    if (n == 11) { static const int M[] = {251, 212, 338, 0, 0}; memcpy(reflex.ms, M, sizeof M); reflex.round = 3; reflex.phase = Reflex::GO; }
    if (n == 12) { reflex.points[0] = 3; reflex.points[1] = 2; reflex.show("Knob: 214 ms"); }
    return true;
  }
  const char* help() override { return "scores | state | play <breakout|snake|lander|safe|reflex|cave> | pause | forget scores"; }
};
}  // namespace
App* gameApp() { static GameApp a; return &a; }
