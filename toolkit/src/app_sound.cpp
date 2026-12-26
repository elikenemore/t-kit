// Microphone and speaker: level meter, spectrum, tuner, voice recorder, metronome, synth, tone maker, clap counter.
#include <driver/i2s.h>
#include "apps.h"

namespace {
constexpr int RATE = 16000;  // for the microphone and the speaker, whose amplifier only knows 8, 16, 32, 44.1 and 48 kHz
constexpr int FFT = 1024, FINE = 150, REC_SECS = 60, ENV_N = REC_SECS * 50, LMAX = 400, YIN = 700;
const char* const NOTES[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
const char* const WAVES[] = {"Sine", "Square", "Triangle", "Saw"};
const char* const VOICES[] = {"Theremin", "Flute", "Organ", "Game", "Bell"};
struct Strings { const char* name; uint8_t n; uint8_t midi[6]; };
const Strings TUNE[] = {{"Any note", 0, {}}, {"Guitar", 6, {40, 45, 50, 55, 59, 64}}, {"Ukulele", 4, {67, 60, 64, 69}}, {"Violin", 4, {55, 62, 69, 76}}, {"Bass", 4, {28, 33, 38, 43}}};
const uint8_t MAJOR[] = {0, 2, 4, 5, 7, 9, 11};

float hzOf(float midi) { return 440 * powf(2, (midi - 69) / 12); }
String noteName(int midi) { return String(NOTES[(midi % 12 + 12) % 12]) + String(midi / 12 - 1); }

// Small in-place radix-2 FFT
void fft(float* re, float* im, int n) {
  for (int i = 1, j = 0; i < n; i++) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
  }
  for (int len = 2; len <= n; len <<= 1) {
    float a = -TWO_PI / len, cr = cosf(a), ci = sinf(a);
    for (int i = 0; i < n; i += len) {
      float wr = 1, wi = 0;
      for (int k = 0; k < len / 2; k++) {
        int p = i + k, q = p + len / 2;
        float tr = re[q] * wr - im[q] * wi, ti = re[q] * wi + im[q] * wr;
        re[q] = re[p] - tr; im[q] = im[p] - ti;
        re[p] += tr; im[p] += ti;
        float t = wr * cr - wi * ci;
        wi = wr * ci + wi * cr;
        wr = t;
      }
    }
  }
}

// One wave, p = 0..1. The same shapes are heard and drawn.
float shape(int kind, float p) {
  switch (kind) {
    case 1: return p < 0.5f ? 0.55f : -0.55f;
    case 2: return p < 0.25f ? 4 * p : p < 0.75f ? 2 - 4 * p : 4 * p - 4;
    case 3: return p < 0.5f ? 1.2f * p : 1.2f * p - 1.2f;
    default: return sinf(p * TWO_PI);
  }
}
float timbre(int voice, float p, float age) {
  float a = p * TWO_PI;
  switch (voice) {
    case 1: return 0.8f * sinf(a) + 0.16f * sinf(2 * a) + 0.06f * sinf(3 * a);
    case 2: return 0.45f * sinf(a) + 0.28f * sinf(2 * a) + 0.16f * sinf(3 * a) + 0.14f * sinf(4 * a);
    case 3: return p < 0.25f ? 0.5f : -0.2f;
    case 4: return 0.85f * sinf(a + 2.2f * expf(-age * 4) * sinf(3 * a));
    default: return 0.85f * sinf(a) + 0.12f * sinf(2 * a);
  }
}

struct Work {  // big, so it lives in the slow memory and only while the app is open
  int16_t ring[2048];                   // the newest samples
  float re[FFT], im[FFT];
  float fine[FINE], cap[FINE / 3], rest[FINE];  // spectrum, 80 Hz to 7 kHz
  float x[YIN + LMAX], d[LMAX + 2];
  uint8_t env[ENV_N];                   // recording: the loudest moment of every 20 ms
  uint8_t past[300];                    // clap counter: one level per 32 ms
  bool hit[300];
  ui::Trace trace;
};

struct SoundApp : App {
  SoundApp() : App("sound", "Sound", "Level, spectrum, tuner, recorder", Icon::Sound, rgb(192, 132, 252)) {}
  enum Page : uint8_t { MENU, LEVEL, SPEC, TUNER, REC, METRO, SYNTH, TONE, CLAPS, PAGES } page = MENU;
  ui::List menu;
  Work* k = nullptr;
  bool demo = false;
  uint32_t ringAt = 0;  // the LED ring does not need every pass

  // ================================================================ microphone
  bool micOn = false;
  int w = 0;
  uint32_t fresh = 0, micAt = 0;
  float dcX = 0, dcY = 0;   // removes the microphone's constant offset
  float rms = 0, db = 0;

  bool mic(bool on) {
    if (on == micOn) return true;
    if (!on) { i2s_driver_uninstall(I2S_NUM_0); micOn = false; return true; }
    i2s_config_t c = {};
    c.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX | I2S_MODE_PDM);
    c.sample_rate = RATE;
    c.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
    c.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
    c.communication_format = I2S_COMM_FORMAT_STAND_PCM_SHORT;
    c.dma_buf_count = 8;
    c.dma_buf_len = 512;  // a quarter of a second, so a slow moment leaves no hole in a recording
    if (i2s_driver_install(I2S_NUM_0, &c, 0, nullptr) != ESP_OK) return false;
    i2s_pin_config_t p = {};
    p.mck_io_num = p.bck_io_num = p.data_out_num = I2S_PIN_NO_CHANGE;
    p.ws_io_num = PIN_MIC_CLK;
    p.data_in_num = PIN_MIC_DATA;
    if (i2s_set_pin(I2S_NUM_0, &p) != ESP_OK) { i2s_driver_uninstall(I2S_NUM_0); return false; }
    micAt = millis();
    dcX = dcY = 0;
    fresh = 0;
    memset(k->ring, 0, sizeof k->ring);
    return micOn = true;
  }
  bool settled() { return micOn && millis() - micAt > 600; }  // it starts with a thump
  void pump() {
    if (!micOn) return;
    int16_t b[256];
    size_t got = 0;
    for (int t = 0; t < 12; t++) {
      if (i2s_read(I2S_NUM_0, b, sizeof b, &got, 0) != ESP_OK || !got) return;
      int n = got / 2, top = 0;
      for (int i = 0; i < n; i++) {
        float x = b[i];
        dcY = x - dcX + 0.995f * dcY;
        dcX = x;
        int16_t s = constrain(dcY * 4, -32000.0f, 32000.0f);  // the mic is quiet
        k->ring[w] = s;
        w = (w + 1) & 2047;
        top = max(top, abs(s));
        if (recording && recN < recMax && millis() - micAt > 400) {
          int e = recN * 50 / RATE;
          if (recN % (RATE / 50) == 0) k->env[e] = 0;
          k->env[e] = max<int>(k->env[e], min(255, abs(s) >> 6));
          rec[recN++] = s;
        }
      }
      fresh += n;
      if (page == CLAPS && settled()) listenClap(top);
    }
  }
  float sample(int back) const { return k->ring[(w - 1 - back) & 2047]; }
  void levels() {
    float s = 0;
    for (int i = 0; i < 512; i++) { float v = sample(i); s += v * v; }
    rms = sqrtf(s / 512);
    db = 20 * log10f(max(rms, 1.0f)) + 10;  // rough: never compared with a real meter
  }

  // ================================================================ speaker
  // A small task makes the samples, so the screen can take its time. It lives only while something sounds.
  enum Voice : uint8_t { NONE, PLAY, PITCH, BEAT, NOTE } voice = NONE;
  volatile bool want = false, ended = true;
  volatile float pitch = 440;
  volatile int wave = 0, bpm = 100, beats = 4, beatNo = -1, playAt = 0, instr = 0;
  volatile uint32_t beatAt = 0, noteSeq = 0;
  volatile bool sustain = false;
  volatile float loud = 0;  // how loud the synth note is now, for the picture
  uint32_t pitchUntil = 0;

  static void task(void* p) { ((SoundApp*)p)->make(); ((SoundApp*)p)->ended = true; vTaskDelete(nullptr); }
  void make() {
    int16_t b[128];
    float ph = 0, env = 0, hz = pitch, lfo = 0, tick = 0, tickHz = 1000, tickPh = 0;
    uint32_t seq = noteSeq, age = 0;
    int left = 0, quiet = 0;
    bool over = false;
    const float fall[] = {0.99995f, 0.99990f, 0.99992f, 0.99982f, 0.99988f};  // per sample, how the notes fade
    float body = 1;
    while (true) {
      bool on = want && !over;
      float g = 24000 * sfx::gain();
      for (int i = 0; i < 128; i++) {
        float s = 0;
        env += on ? (1 - env) * 0.01f : env * -0.03f;  // soft start and end, no pops
        if (voice == PLAY) {
          int at = playAt;
          if (at < recN) { s = rec[at] / recPeak * 1.1f; if (on) playAt = at + 1; } else over = true;
        } else if (voice == PITCH) {
          hz += (pitch - hz) * 0.004f;
          s = shape(wave, ph) * 0.8f;
        } else if (voice == NOTE) {
          if (seq != noteSeq) { seq = noteSeq; age = 0; body = 1; if (instr) hz = pitch; }
          hz += (pitch - hz) * 0.0012f;  // the theremin slides
          age++;
          if (!sustain) body *= fall[instr];
          float vib = instr == 0 ? 1 + 0.011f * sinf(lfo) : instr == 1 ? 1 + 0.004f * sinf(lfo) : 1;
          lfo += TWO_PI * 5.6f / RATE;
          if (lfo > TWO_PI) lfo -= TWO_PI;
          s = timbre(instr, ph, age / (float)RATE) * body * min(1.0f, age / 120.0f + (instr == 0 ? 1 : 0));
          ph += hz * (vib - 1) / RATE;
        } else if (voice == BEAT) {
          if (--left <= 0) {
            left = RATE * 60 / bpm;
            beatNo = beatNo + 1;
            beatAt = millis() + 45;  // it is heard after the buffer has played
            tick = 1;
            tickPh = 0;
            tickHz = beats > 1 && beatNo % beats == 0 ? 1700 : 1100;
          }
          tickPh += TWO_PI * tickHz / RATE;
          s = sinf(tickPh) * tick;
          tick *= 0.9955f;
        }
        ph += hz / RATE;
        ph -= floorf(ph);
        b[i] = constrain(s * env * g, -32000.0f, 32000.0f);
      }
      loud = body * env;
      size_t wrote;
      i2s_write(I2S_NUM_1, b, sizeof b, &wrote, portMAX_DELAY);
      if (!on && ++quiet > 9) return;  // the last pieces are silence, they push the rest out of the buffer
    }
  }
  bool sounding() { return voice != NONE && want && !ended; }
  void start(Voice v) {
    if (sounding() && voice == v) return;
    silence();
    if (demo) return;
    if (!settings.volume && v != BEAT) { ui::toast("The volume is 0, see Settings", col::warn); return; }
    sfx::takeover(true);
    voice = v;
    beatNo = -1;
    ended = false;
    want = true;
    if (xTaskCreatePinnedToCore(task, "sound", 4096, this, 5, nullptr, 0) != pdPASS) { ended = true; ui::toast("Not enough memory", col::bad); }
  }
  void silence() {  // waits for the end, about 80 ms
    pitchUntil = 0;
    if (voice == NONE) return;
    want = false;
    for (int i = 0; i < 200 && !ended; i++) delay(2);
    voice = NONE;
    sfx::takeover(false);
  }

  // ================================================================ recorder
  int16_t* rec = nullptr;
  int recN = 0, recMax = 0;
  bool recording = false;
  float recPeak = 1000;
  void startRec() {
    silence();
    if (!rec) { rec = (int16_t*)ps_malloc(RATE * REC_SECS * 2); recMax = rec ? RATE * REC_SECS : 0; }
    if (!rec) { ui::toast("Not enough memory", col::bad); return; }
    recN = playAt = 0;
    sfx::stop();
    recording = true;
  }
  void stopRec() {
    if (!recording) return;
    recording = false;
    recPeak = 1000;
    for (int i = 0; i < recN; i++) recPeak = max(recPeak, fabsf((float)rec[i]));
    playAt = 0;
  }
  void play() {
    if (!recN || !rec) return;
    if (playAt >= recN - RATE / 10) playAt = 0;
    start(PLAY);
  }
  static String mmss(int samples) { char b[12]; int s = samples / RATE; snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60); return b; }

  // ================================================================ analysis
  float dbMax = 0, dbSum = 0, peak = 0, shownDb = 30, sumFast = 0;
  uint32_t dbN = 0, peakAt = 0, traceAt = 0;
  void meter() {
    if (db > peak) { peak = db; peakAt = millis(); }
    else if (millis() - peakAt > 1500) peak = max(db, peak - 0.8f);
    dbMax = max(dbMax, db);
    dbSum += db;
    dbN++;
    sumFast = max(sumFast, db);
    if (millis() - traceAt > 100) { traceAt = millis(); k->trace.push(sumFast); sumFast = 0; }
    float on = (db - 35) / 7;
    for (int i = 0; i < 8; i++) leds::hsv(i, 120 - i * 17, 255, 255 * constrain(on - i, 0.0f, 1.0f));
    leds::show();
  }

  int sens = 5, view = 0, rows = 0;
  float topHz = 0;
  bool topOk = false;
  ui::Waterfall water;
  void spectrum() {
    for (int i = 0; i < FFT; i++) { k->re[i] = sample(FFT - 1 - i) * (0.5f - 0.5f * cosf(TWO_PI * i / FFT)) / 32768; k->im[i] = 0; }
    fft(k->re, k->im, FFT);
    float* p = k->im;  // from here on: strength of every step of 15.6 Hz in dB
    float best = -99;
    int bi = 0;
    for (int i = 1; i < FFT / 2; i++) {
      p[i] = 10 * log10f(k->re[i] * k->re[i] + k->im[i] * k->im[i] + 1e-9f);
      if (i > 5 && p[i] > best) { best = p[i]; bi = i; }
    }
    p[0] = p[1];
    if ((topOk = best > -30 && bi < FFT / 2 - 1)) {
      float a = p[bi - 1], c = p[bi + 1], q = a - 2 * best + c;
      topHz = (bi + (q ? 0.5f * (a - c) / q : 0)) * RATE / FFT;
    }
    static const float STEP = powf(87.5f, 1.0f / FINE);
    float lo = 80.0f * FFT / RATE;
    for (int b = 0; b < FINE; b++) {
      float hi = lo * STEP, m;
      if (hi - lo < 1) { int i = lo; m = p[i] + (p[i + 1] - p[i]) * (lo - i); }
      else { m = -99; for (int i = lo; i <= min((int)hi, FFT / 2 - 1); i++) m = max(m, p[i]); }
      lo = hi;
      putBand(b, (m + 26 + b * 0.1f + (sens - 5) * 5) / 50);
    }
    afterBands();
  }
  void putBand(int b, float v) {
    v = constrain(v, 0.0f, 1.0f);
    float& f = k->fine[b];
    f = v > f ? f * 0.3f + v * 0.7f : f * 0.8f + v * 0.2f;
    k->rest[b] = max(k->rest[b], v);
  }
  float bar3(int b) { return max(k->fine[b * 3], max(k->fine[b * 3 + 1], k->fine[b * 3 + 2])); }
  void afterBands() {
    for (int b = 0; b < FINE / 3; b++) k->cap[b] = max(bar3(b), k->cap[b] - 0.014f);
    if (++rows % 3 == 0) { water.push(k->rest, FINE); memset(k->rest, 0, sizeof k->rest); }
    for (int i = 0; i < LED_COUNT; i++) {
      float v = 0;
      for (int b = i * 6; b < i * 6 + 6; b++) v = max(v, bar3(b));
      leds::hsv(i, 270 + i * 40, 230, v * v * 255);
    }
    leds::show();
  }

  // ---- tuner: finds the repeat length of the wave (YIN)
  float hz = 0, cents = 0, needle = 0;
  int note = 69, tuning = 0, stringNo = 0;
  uint32_t heardAt = 0, refUntil = 0;
  void tune() {
    if (millis() < refUntil) return;
    float* x = k->x; float* d = k->d;
    float low = 0, low2 = 0, high = 0, old = 0, power = 0;
    for (int i = -400; i < YIN + LMAX; i++) {  // without the rumble and the hiss it hears much softer notes
      float v = sample(YIN + LMAX - 1 - i);
      high = v - old + 0.98f * high;
      old = v;
      low += (high - low) * 0.35f;
      low2 += (low - low2) * 0.35f;
      if (i >= 0) { x[i] = low2; power += low2 * low2; }
    }
    if (power < 30.0f * 30 * (YIN + LMAX)) return;
    float sum = 0;
    int best = -1;
    for (int l = 1; l <= LMAX; l++) {
      float s = 0;
      for (int i = 0; i < YIN; i += 2) { float e = x[i] - x[i + l]; s += e * e; }
      sum += s;
      d[l] = sum > 0 ? s * l / sum : 1;
    }
    for (int l = 14; l < LMAX; l++) if (d[l] < 0.25f) { while (l + 1 < LMAX && d[l + 1] < d[l]) l++; best = l; break; }
    if (best < 0) return;
    auto exact = [&](int l) { float a = d[l - 1], b = d[l], c = d[l + 1], q = a - 2 * b + c; return l + (q != 0 ? 0.5f * (a - c) / q : 0); };
    float len = exact(best);
    for (int n = 2; n <= 8 && len * n < LMAX - 4; n++) {  // several waves together tell the length better than one
      int c = lroundf(len * n), at = c;
      for (int l = c - 2; l <= c + 2; l++) if (d[l] < d[at]) at = l;
      if (d[at] > 0.5f) break;
      len = exact(at) / n;
    }
    float f = RATE / len;
    hz = millis() - heardAt < 400 && fabsf(f - hz) < hz * 0.03f ? hz * 0.7f + f * 0.3f : f;
    heardAt = millis();
    judge();
  }
  void judge() {  // how far from the nearest note, or from the nearest string
    float m = 69 + 12 * log2f(hz / 440);
    const Strings& t = TUNE[tuning];
    note = lroundf(m);
    if (t.n) {
      for (int i = 0; i < t.n; i++) if (i == 0 || fabsf(t.midi[i] - m) < fabsf(t.midi[stringNo] - m)) stringNo = i;
      note = t.midi[stringNo];
    }
    cents = (m - note) * 100;
  }
  bool heard() { return demo || (hz > 0 && millis() - heardAt < 900); }

  // ---- claps: a sudden loud moment
  int claps = 0, clapSens = 5, pastAt = 0, pastN = 0;
  float calm = 300;
  int before = 0;
  uint32_t clapAt = 0;
  void listenClap(int top) {  // top = the loudest sample of 16 ms
    float need = max(calm * (9 - clapSens * 0.7f), 9000.0f - clapSens * 800);
    if (top > need && top > before * 2 && millis() - clapAt > 140) clap();
    before = top;
    calm = top > calm ? calm + (top - calm) * 0.02f : calm + (top - calm) * 0.08f;
    calm = max(calm, 60.0f);
    pastPut(top);
  }
  void clap() {
    claps++;
    clapAt = millis();
    k->hit[pastAt] = true;
    leds::fill565(color);
    leds::show();
    if (demo) return;
    JsonDocument d;
    d["event"] = "clap"; d["count"] = claps;
    cmd::event(d);
  }
  void pastPut(int top) {
    int v = constrain((int)(20 * log10f(max(top, 1)) - 30) * 4, 0, 240);
    if (pastN++ % 2) { k->past[pastAt] = max<int>(k->past[pastAt], v); pastAt = (pastAt + 1) % 300; k->past[pastAt] = 0; k->hit[pastAt] = false; }
    else k->past[pastAt] = v;
  }

  // ---- synth
  int key = 14;  // white keys up from C3
  int keyMidi() { return instr == 0 ? 48 + thereKey : 48 + key / 7 * 12 + MAJOR[key % 7]; }
  int thereKey = 24;  // the theremin moves in half tones
  void playKey() {
    pitch = hzOf(keyMidi());
    noteSeq = noteSeq + 1;
    start(NOTE);
  }

  // ================================================================ pages
  void show(Page p) {
    stopRec();
    silence();
    page = p;
    leds::off();
    k->trace.clear();
    dbMax = dbSum = dbN = peak = 0;
    hz = 0;
    refUntil = 0;
    sustain = false;
    if (p != SPEC) water.end();
    else if (!water.begin(300, 54)) ui::toast("Not enough memory", col::bad);
    memset(k->fine, 0, sizeof k->fine + sizeof k->cap + sizeof k->rest);
    if (p == CLAPS) { memset(k->past, 0, sizeof k->past + sizeof k->hit); claps = 0; }
    bool needMic = p == LEVEL || p == SPEC || p == TUNER || p == REC || p == CLAPS;
    if (!mic(needMic && !demo)) ui::toast("The microphone did not start", col::bad);
  }
  void enter() override {
    k = (Work*)heap_caps_calloc(1, sizeof(Work), MALLOC_CAP_SPIRAM);
    demo = false;
    menu.clear();
    static const struct { const char *name, *hint; Icon icon; } M[] = {
        {"Sound level", "how loud is it?", Icon::Chart}, {"Spectrum", "see the sound", Icon::Sound}, {"Tuner", "guitar, voice", Icon::Music}, {"Voice recorder", "up to 60 s", Icon::Radio},
        {"Metronome", "keeps the beat", Icon::Clock}, {"Synth", "play the knob", Icon::Keyboard}, {"Tone maker", "one steady tone", Icon::Speaker}, {"Clap counter", "counts loud sounds", Icon::Star}};
    for (auto& m : M) { menu.add(m.name, m.hint); menu.setIcon(m.icon); }
    if (!k) { ui::toast("Not enough memory", col::bad); goHome(); return; }
    show(MENU);
  }
  void exit() override {
    if (!k) return;
    demo = false;
    show(MENU);
    if (rec) free(rec);
    rec = nullptr;
    recN = playAt = 0;
    free(k);
    k = nullptr;
  }
  bool keepAwake() override { return page != MENU; }
  int fps() override { return page == MENU ? 25 : 33; }

  void loop(const Input& in) override {
    if (!k) return;
    if (demo && in.any()) { endDemo(); return; }
    if (in.back) { if (page == MENU) goHome(); else show(MENU); return; }
    if (demo) { fake(); return; }
    if (voice != NONE && ended) { voice = NONE; sfx::takeover(false); }
    if (pitchUntil && (int32_t)(millis() - pitchUntil) > 0) silence();
    pump();
    bool look = micOn && fresh >= 512, ring = millis() - ringAt >= 30;
    if (ring) ringAt = millis();
    if (look) { fresh = 0; levels(); }
    switch (page) {
      case LEVEL:
        if (look && settled()) meter();
        if (in.click) { dbMax = dbSum = dbN = peak = 0; k->trace.clear(); }
        break;
      case SPEC:
        if (in.turn) { sens = constrain(sens + in.turn, 0, 10); ui::toast("Sensitivity " + String(sens) + " of 10", color, 700); }
        if (in.click) view = (view + 1) % 3;
        if (look && settled()) spectrum();
        break;
      case TUNER: {
        if (in.turn) { tuning = constrain(tuning + in.turn, 0, 4); stringNo = 0; if (!heard()) note = TUNE[tuning].n ? TUNE[tuning].midi[0] : 69; hz = 0; }
        if (in.click) { int m = TUNE[tuning].n ? note : 69; tone(hzOf(m), 0, 1800); refUntil = millis() + 2100; note = m; hz = 0; }
        if (look && settled()) {
          tune();
          bool live = heard();
          int at = constrain(lroundf(cents / 12.5f) + 4, 0L, 7L);  // the ring is a needle too
          for (int i = 0; i < 8; i++) { uint16_t c = live && (i == at || fabsf(cents) < 5) ? (fabsf(cents) < 5 ? col::good : col::warn) : 0; leds::set(i, (c >> 11) << 3, (c >> 5 & 63) << 2, (c & 31) << 3); }
          leds::show();
        }
        break;
      }
      case REC:
        if (in.click) { if (recording) stopRec(); else if (sounding()) silence(); else if (recN) play(); else startRec(); }
        if (in.hold) { if (recording) stopRec(); else startRec(); }
        if (recording && recN >= recMax) { stopRec(); ui::toast("Full: 60 seconds"); }
        if (in.turn && recN && !recording) playAt = constrain((int)playAt + in.turn * RATE, 0, recN - 1);
        if (!ring) break;
        leds::fill(recording && millis() / 500 % 2 ? 255 : 0, sounding() ? 160 : 0, 0);
        leds::show();
        break;
      case METRO: {
        if (in.turn) bpm = constrain(bpm + in.turn * 2, 30, 240);
        if (in.click) { if (sounding()) silence(); else start(BEAT); }
        if (in.hold) { beats = beats % 6 + 1; beatNo = -1; }
        if (!ring) break;
        int32_t ago = millis() - beatAt;
        bool one = beats > 1 && beatNo % beats == 0;
        int v = sounding() && beatNo >= 0 && ago >= 0 ? max<int>(0, 255 - ago * 2) : 0;
        leds::fill(one ? v : v / 4, one ? v / 5 : 0, one ? 0 : v);
        leds::show();
        break;
      }
      case SYNTH:
        if (in.turn) { if (instr) key = constrain(key + in.turn, 0, 21); else thereKey = constrain(thereKey + in.turn, 0, 36); playKey(); }
        if (in.click) { sustain = !sustain; if (sustain) playKey(); }
        if (in.hold) { instr = (instr + 1) % 5; ui::toast(VOICES[instr], color, 900); playKey(); }
        if (!ring) break;
        for (int i = 0; i < 8; i++) leds::hsv(i, (keyMidi() * 30 + i * 6) % 360, 230, voice == NOTE ? 255 * loud * loud : 0);
        leds::show();
        break;
      case TONE:
        if (in.turn) pitch = constrain(hzOf(lroundf(69 + 12 * log2f(pitch / 440)) + in.turn), 40.0f, 7000.0f);
        if (in.click) { if (sounding()) silence(); else start(PITCH); }
        if (in.hold) wave = (wave + 1) % 4;
        break;
      case CLAPS:
        if (in.turn) { clapSens = constrain(clapSens + in.turn, 0, 10); ui::toast("Sensitivity " + String(clapSens) + " of 10", color, 700); }
        if (in.click) claps = 0;
        if (ring && millis() - clapAt > 150) leds::off();
        break;
      default: { int c = menu.handle(in); if (c >= 0) show((Page)(c + 1)); }
    }
  }
  void tone(float f, int form, int ms) { pitch = f; wave = form; start(PITCH); pitchUntil = millis() + ms; }

  // ================================================================ drawing
  void chip(TFT_eSprite& g, const String& s, int right, int y, uint16_t c) {
    int tw = ui::textW(g, s, 1) + 12;
    g.fillRoundRect(right - tw, y, tw, 18, 5, col::panel2);
    ui::text(g, s, right - 6, y + 1, c, 1, ui::R);
  }
  void big(TFT_eSprite& g, const String& s, int cx, int y, uint16_t c) {
    g.setFreeFont(&FreeSansBold24pt7b);
    g.setTextDatum(TC_DATUM);
    g.setTextColor(c);
    g.drawString(s, cx, y);
    g.setTextDatum(TL_DATUM);
    g.setFreeFont(nullptr);
  }
  void drawLevel(TFT_eSprite& g) {
    ui::header(g, "Sound level", color);
    bool any = dbN || demo;
    ui::ease(shownDb, any ? db : 30, 60);
    auto c = [](float d) { return d < 62 ? col::good : d < 80 ? col::warn : col::bad; };
    const int cx = 70, cy = 92, r = 54;
    g.drawArc(cx, cy, r + 6, r + 3, 45, 168, ui::blend(col::bg, col::good, 130), col::bg);   // which part is calm, loud, very loud
    g.drawArc(cx, cy, r + 6, r + 3, 170, 237, ui::blend(col::bg, col::warn, 130), col::bg);
    g.drawArc(cx, cy, r + 6, r + 3, 239, 315, ui::blend(col::bg, col::bad, 130), col::bg);
    ui::gauge(g, cx, cy, r, 11, (shownDb - 30) / 70, c(shownDb), any ? String((int)lroundf(shownDb)) : String("-"), "about dB", any ? (peak - 30) / 70 : NAN);
    const int x = 142;
    const char* word = !any ? "Listening .." : db < 38 ? "Very quiet" : db < 50 ? "Quiet room" : db < 62 ? "Talking" : db < 72 ? "Lively" : db < 82 ? "Loud" : "Very loud";
    ui::text(g, word, x, 33, any ? c(db) : col::dim, 2);
    ui::text(g, "Average", x, 54, col::dim);
    ui::text(g, dbN ? String((int)(dbSum / dbN)) : String("-"), x + 56, 54);
    ui::text(g, "Loudest", x + 88, 54, col::dim);
    ui::text(g, dbN ? String((int)dbMax) : String("-"), x + 142, 54);
    k->trace.draw(g, x, 76, SCREEN_W - x - 8, 72, 30, 100, color);
    ui::footer(g, "", "Start again");
  }
  void drawSpec(TFT_eSprite& g) {
    static const char* const NAMES[] = {"Spectrum", "Equalizer", "Sound wave"};
    ui::header(g, NAMES[view], color);
    const int x0 = 10;
    if (view == 2) {
      g.fillRoundRect(6, 28, SCREEN_W - 12, 120, 5, col::panel);
      for (int i = 1; i < 6; i++) g.drawFastVLine(6 + i * 51, 30, 116, ui::blend(col::panel, col::line, 120));
      g.drawFastHLine(8, 88, SCREEN_W - 16, col::line);
      int from = 0;
      if (!demo) for (int i = 640; i < 1200; i++) if (sample(i) < 0 && sample(i - 1) >= 0) { from = i; break; }  // start at the same point of the wave: it stands still
      float s = powf(1.5f, sens - 5) / 9000;
      int py = 88;
      for (int i = 0; i < 300; i++) {
        float v = demo ? 0.6f * sinf(i * 0.09f) + 0.25f * sinf(i * 0.27f + millis() / 400.0f) : (sample(max(0, from - i * 2)) + sample(max(0, from - i * 2 - 1))) / 2 * s;
        int y = 88 - 56 * constrain(v, -1.0f, 1.0f);
        if (i) { g.drawLine(x0 + i - 1, py, x0 + i, y, color); g.drawLine(x0 + i - 1, py + 1, x0 + i, y + 1, color); }
        py = y;
      }
    } else {
      const int base = view ? 138 : 82, h = view ? 106 : 52;
      for (int b = 0; b < FINE / 3; b++) {
        int x = x0 + b * 6, v = bar3(b) * h;
        uint16_t c = ui::blend(rgb(110, 80, 255), rgb(255, 80, 150), b * 255 / 49);
        if (view) for (int y = 0; y < v; y += 5) g.fillRect(x, base - y - 4, 5, 4, ui::blend(c, col::text, constrain(y * 170 / h, 0, 255)));
        else if (v) { g.fillRect(x, base - v, 5, v, c); g.fillRect(x, base - v, 5, 2, ui::blend(c, col::text, 150)); }
        g.fillRect(x, base - (int)(k->cap[b] * h) - 3, 5, 1, col::dim);
      }
      static const struct { int f; const char* s; } MARK[] = {{100, "100 Hz"}, {300, "300"}, {1000, "1000"}, {3000, "3000"}};
      for (auto& m : MARK) {
        int x = x0 + 300 * log2f(m.f / 80.0f) / log2f(87.5f);
        g.drawFastVLine(x, base + 1, 4, col::dim);
        ui::text(g, m.s, x + 4, base + 3, col::dim, 0);
      }
      if (!view) water.draw(g, x0, 96);
    }
    if (topOk || demo) { float f = demo ? 442 : topHz; chip(g, String((int)lroundf(f)) + " Hz  " + noteName(lroundf(69 + 12 * log2f(f / 440))), SCREEN_W - 8, 28, col::text); }
    ui::footer(g, "Sensitivity", "Next view");
  }
  void drawTuner(TFT_eSprite& g) {
    ui::header(g, "Tuner", color);
    const Strings& t = TUNE[tuning];
    bool live = heard(), ref = millis() < refUntil, good = live && fabsf(cents) < 5;
    ui::ease(needle, live ? constrain(cents, -50.0f, 50.0f) : 0, 90);
    const int cx = 160, cy = 188, r = 150;
    auto ang = [](float c) { return 180 + c * 0.76f; };
    g.drawArc(cx, cy, r, r - 5, ang(-50), ang(-6), col::panel2, col::bg);
    g.drawArc(cx, cy, r, r - 5, ang(6), ang(50), col::panel2, col::bg);
    g.drawArc(cx, cy, r, r - 5, ang(-5), ang(5), good ? col::good : ui::blend(col::panel2, col::good, 130), col::bg);
    for (int c = -50; c <= 50; c += 10) {
      float a = (ang(c) - 180) * DEG_TO_RAD, in = c % 50 ? r - 11 : r - 15;
      g.drawLine(cx + sinf(a) * (r - 7), cy - cosf(a) * (r - 7), cx + sinf(a) * in, cy - cosf(a) * in, col::dim);
    }
    uint16_t c = good ? col::good : live ? col::warn : col::dim;
    float a = needle * 0.76f * DEG_TO_RAD;
    g.drawWedgeLine(cx + sinf(a) * (r - 32), cy - cosf(a) * (r - 32), cx + sinf(a) * (r + 1), cy - cosf(a) * (r + 1), 3.5f, 1.5f, live ? c : col::line, col::bg);
    if (live || ref) {
      String n = noteName(note);
      big(g, n.substring(0, n.length() - 1), cx, 78, ref ? color : c);
      ui::text(g, String(n[n.length() - 1]), cx + (n.length() > 2 ? 34 : 22), 100, col::dim);
      const char* what = t.n ? (cents < 0 ? " low: tighten" : " high: loosen") : cents < 0 ? " too low" : " too high";
      ui::text(g, ref ? "Listen: " + String(hzOf(note), 1) + " Hz" : good ? String("In tune") : String(abs((int)lroundf(cents))) + what, 14, 108, ref ? color : c);
      if (live) ui::text(g, String(hz, 1) + " Hz", SCREEN_W - 14, 108, col::dim, 1, ui::R);
    } else ui::text(g, t.n ? "Play a string" : "Play or sing a note", cx, 90, col::text, 2, ui::C);
    if (t.n) {
      ui::text(g, t.name, 14, 131, col::dim);
      for (int i = 0; i < t.n; i++) {
        int x = 82 + i * 38;
        bool on = (live || ref) && t.midi[i] == note;
        g.fillRoundRect(x, 129, 34, 20, 5, on ? (ref ? color : c) : col::panel);
        ui::text(g, noteName(t.midi[i]), x + 17, 131, on ? col::bg : col::dim, 1, ui::C);
      }
    } else ui::text(g, "Turn for guitar, ukulele, violin or bass", cx, 131, col::dim, 1, ui::C);
    ui::footer(g, t.name, t.n ? "Hear the string" : "Hear A");
  }
  void drawRec(TFT_eSprite& g) {
    ui::header(g, "Voice recorder", color);
    const int x0 = 10, n = 300, mid = 104;
    if (!recN && !recording) {
      float v = constrain((db - 35) / 50, 0.0f, 1.0f);
      ui::ease(shownDb, demo ? 0.4f : micOn && settled() ? v : 0, 60);
      g.fillSmoothCircle(160, 74, 34 + shownDb * 10, ui::blend(col::bg, col::bad, 60), col::bg);  // breathes with your voice: it hears you
      g.fillSmoothCircle(160, 74, 32, col::panel, ui::blend(col::bg, col::bad, 60));
      g.fillSmoothCircle(160, 74, 14, col::bad, col::panel);
      ui::text(g, "Press and talk", 160, 122, col::text, 2, ui::C);
      ui::footer(g, "", "Record");
      return;
    }
    if (recording && millis() / 500 % 2) g.fillSmoothCircle(20, 46, 7, col::bad, col::bg);
    int tw = ui::text(g, mmss(recording ? recN : (int)playAt), recording ? 36 : 12, 34, recording ? col::text : sounding() ? col::good : col::text, 3);
    if (recording) ui::text(g, mmss(RATE * REC_SECS - recN) + " left", SCREEN_W - 10, 39, col::dim, 1, ui::R);
    else { ui::text(g, "of " + mmss(recN), 20 + tw, 39, col::dim); ui::text(g, "Kept until you leave Sound", SCREEN_W - 10, 39, col::dim, 1, ui::R); }
    g.fillRoundRect(6, 64, SCREEN_W - 12, 80, 5, col::panel);
    int blocks = recN * 50 / RATE, at = recN ? (int)((int64_t)playAt * n / recN) : 0;
    float scale = 0;
    if (!recording) for (int i = 0; i < blocks; i++) scale = max<float>(scale, k->env[i]);
    scale = 36 / max(scale, recording ? 150.0f : 20.0f);
    for (int i = 0; i < n; i++) {
      int e = 0;
      if (recording) { int b = blocks - n + i; if (b >= 0) e = k->env[b]; else continue; }  // the last 6 seconds run by
      else for (int b = i * blocks / n; b <= min(blocks - 1, (i + 1) * blocks / n); b++) e = max<int>(e, k->env[b]);
      int h = max(1, (int)(e * scale));
      g.drawFastVLine(x0 + i, mid - h, h * 2, recording ? col::bad : i < at ? col::good : color);
    }
    if (recording) ui::bar(g, 6, 146, SCREEN_W - 12, 4, (float)recN / (RATE * REC_SECS), col::bad);
    else { g.fillRect(x0 + at - 1, 66, 2, 76, col::text); g.fillSmoothCircle(x0 + at, 67, 4, col::text, col::panel); }
    if (recording) ui::footer(g, "", "Stop");
    else ui::footer(g, "Skip", sounding() ? "Stop" : "Play", "Back", "New one");
  }
  void drawMetro(TFT_eSprite& g) {
    ui::header(g, "Metronome", color);
    bool on = sounding() || demo;
    int no = beatNo;
    float f = on && no >= 0 ? constrain((int32_t)(millis() - beatAt) * bpm / 60000.0f, -0.5f, 1.2f) : 0.5f;
    float a = cosf((no + f) * PI) * 0.52f;
    const int px = 80, py = 152, len = 112;
    g.fillTriangle(px - 34, 150, px + 34, 150, px - 18, 32, col::panel);  // the wooden box
    g.fillTriangle(px + 34, 150, px - 18, 32, px + 18, 32, col::panel);
    for (int i = 0; i < 6; i++) g.drawFastHLine(px - 7, 50 + i * 13, 14, col::line);
    g.fillRect(px - 32, 134, 64, 16, col::panel2);
    float s = sinf(a), c = cosf(a), at = 38 + (240 - bpm) * 0.27f;  // a lower weight swings faster, as on a real one
    g.drawWideLine(px, py - 16, px + s * len, py - c * len, 3, col::text, col::panel);
    g.fillSmoothCircle(px + s * at, py - c * at, 8, color, col::panel);
    ui::text(g, String(bpm), 176, 32, on ? col::text : col::dim, 4);
    ui::text(g, "beats a minute", 176, 82, col::dim);
    const char* word = bpm < 60 ? "Very slow" : bpm < 80 ? "Slow" : bpm < 110 ? "Walking" : bpm < 140 ? "Lively" : bpm < 180 ? "Fast" : "Very fast";
    ui::text(g, word, 176, 98, color, 2);
    for (int i = 0; i < beats; i++) {
      bool now = on && no >= 0 && no % beats == i && f >= 0;
      int x = 183 + i * 22;
      if (now) g.fillSmoothCircle(x, 129, 9, i ? color : col::warn, col::bg);
      else { g.fillSmoothCircle(x, 129, 6, col::panel2, col::bg); if (!i) g.drawCircle(x, 129, 6, col::warn); }
    }
    if (!settings.volume) ui::text(g, "volume 0: only the lights", SCREEN_W - 8, 138, col::dim, 0, ui::R);
    ui::footer(g, "Speed", sounding() ? "Stop" : "Start", "Back", String(beats) + (beats == 1 ? " beat" : " beats"));
  }
  void drawSynth(TFT_eSprite& g) {
    ui::header(g, "Synth", color);
    int m = keyMidi();
    float v = demo ? 0.8f : voice == NOTE ? (float)loud : 0;
    big(g, String(NOTES[m % 12]), 46, 34, v > 0.05f ? color : col::dim);
    ui::text(g, VOICES[instr], 14, 80, col::text);
    g.fillRoundRect(100, 30, SCREEN_W - 106, 66, 5, col::panel);
    float t = demo ? 0 : millis() / 1000.0f;
    int last = 63;
    float cyc = 1.5f * powf(2, (m - 48) / 18.0f);  // higher notes, tighter waves
    for (int i = 0; i < 206; i++) {
      float p = i / 206.0f * cyc + t * 0.7f;
      int y = 63 - 28 * v * timbre(instr, p - floorf(p), 0.1f);
      if (i) { g.drawLine(103 + i, last, 104 + i, y, v > 0.02f ? color : col::line); g.drawLine(103 + i, last + 1, 104 + i, y + 1, v > 0.02f ? color : col::line); }
      last = y;
    }
    // three octaves of keys
    static const int8_t BLACK[] = {1, 3, -1, 6, 8, 10, -1};  // half tone right of each white key
    for (int i = 0; i < 22; i++) {
      bool on = m == 48 + i / 7 * 12 + MAJOR[i % 7];
      g.fillRoundRect(6 + i * 14, 102, 13, 47, 2, on ? color : rgb(214, 220, 232));
      if (i % 7 == 0) ui::text(g, "C", 12 + i * 14, 139, col::bg, 0, ui::C);
    }
    for (int i = 0; i < 21; i++) if (BLACK[i % 7] > 0) g.fillRect(15 + i * 14, 102, 9, 28, m == 48 + i / 7 * 12 + BLACK[i % 7] ? color : rgb(20, 22, 30));
    ui::footer(g, "Play", sustain ? "Let go" : "Keep sounding", "Back", "Voice");
  }
  void drawTone(TFT_eSprite& g) {
    ui::header(g, "Tone maker", color);
    bool on = sounding() || demo;
    float f = pitch, m = 69 + 12 * log2f(f / 440);
    int tw = ui::text(g, String((int)lroundf(f)), 14, 32, on ? col::good : col::text, 4);
    ui::text(g, "Hz", 20 + tw, 58, col::dim, 2);
    ui::text(g, noteName(lroundf(m)), SCREEN_W - 12, 34, color, 3, ui::R);
    ui::text(g, WAVES[wave], SCREEN_W - 12, 61, col::dim, 1, ui::R);
    g.fillRoundRect(6, 88, SCREEN_W - 12, 46, 5, col::panel);
    float cyc = 2 * powf(2, (m - 27) / 22), t = on ? millis() / 1000.0f : 0;
    int last = 111;
    for (int i = 0; i < 300; i++) {
      float p = i / 300.0f * cyc + t;
      int y = 111 - 18 * shape(wave, p - floorf(p)) / (wave == 1 ? 0.55f : wave == 3 ? 0.6f : 1);
      if (i) { g.drawLine(9 + i, last, 10 + i, y, on ? col::good : color); g.drawLine(9 + i, last + 1, 10 + i, y + 1, on ? col::good : color); }
      last = y;
    }
    float at = log2f(f / 40) / log2f(7000 / 40.0f);  // low to high
    g.fillRoundRect(10, 142, 300, 3, 1, col::panel2);
    g.fillSmoothCircle(10 + 300 * at, 143, 5, color, col::bg);
    ui::footer(g, "Pitch", sounding() ? "Stop" : "Play", "Back", "Wave");
  }
  void drawClaps(TFT_eSprite& g) {
    ui::header(g, "Clap counter", color);
    float hot = clapAt ? max(0.0f, 1 - (millis() - clapAt) / 400.0f) : 0;
    const int cx = 66, cy = 88;
    g.fillSmoothCircle(cx, cy, 50 + 8 * hot, ui::blend(col::panel2, color, 70 + 185 * hot), col::bg);
    g.fillSmoothCircle(cx, cy, 46, col::panel, col::panel2);
    ui::text(g, String(claps), cx, cy - 24, col::text, claps < 1000 ? 4 : 3, ui::C);
    ui::text(g, "The last 10 seconds", 134, 32, col::dim);
    g.fillRoundRect(132, 52, 180, 96, 5, col::panel);
    for (int i = 0; i < 174; i++) {
      int n = (pastAt - 173 + i + 300) % 300, h = k->past[n] * 82 / 240;
      if (k->hit[n]) { g.drawFastVLine(135 + i, 56, 90, col::warn); g.fillTriangle(132 + i, 54, 138 + i, 54, 135 + i, 59, col::warn); }
      else if (h > 0) g.drawFastVLine(135 + i, 146 - h, h, color);
    }
    ui::footer(g, "Sensitivity", "Back to 0");
  }
  void draw(TFT_eSprite& g) override {
    if (!k) return;
    switch (page) {
      case LEVEL: drawLevel(g); break;
      case SPEC: drawSpec(g); break;
      case TUNER: drawTuner(g); break;
      case REC: drawRec(g); break;
      case METRO: drawMetro(g); break;
      case SYNTH: drawSynth(g); break;
      case TONE: drawTone(g); break;
      case CLAPS: drawClaps(g); break;
      default: ui::header(g, title, color); menu.draw(g, color); ui::footer(g, "Choose", "Open");
    }
  }

  // ================================================================ demo
  void endDemo() {
    if (!demo) return;
    demo = recording = false;
    recN = playAt = 0;
    show(MENU);
  }
  void fakeBands(float t) {
    for (int b = 0; b < FINE; b++) {
      float v = (0.16f + random(100) / 900.0f) * (1 - b / 220.0f);
      for (int h = 1; h < 6; h++) { float c = 57 + sinf(t * 0.9f) + 23 * log2f(h); v += (0.8f / h) * expf(-(b - c) * (b - c) / 6) * (0.75f + 0.25f * sinf(t * 7 + h)); }
      putBand(b, v + 0.3f * expf(-(b - 12) * (b - 12) / 30.0f) * (fmodf(t, 0.5f) < 0.12f));
    }
    afterBands();
  }
  void fake() {  // invented sound that moves
    static uint32_t at = 0;
    if (millis() - at < 32) return;
    at = millis();
    float t = at / 1000.0f;
    if (page == SPEC) fakeBands(t);
    if (page == LEVEL) { db = 56 + 9 * sinf(t * 1.7f) + random(60) / 10.0f; meter(); }
    if (page == METRO && millis() - beatAt > 60000u / bpm) { beatAt = millis(); beatNo = beatNo + 1; }
    if (page == CLAPS) { pastPut(400 + random(500)); if (millis() - clapAt > 900) { pastPut(24000); clap(); } }
  }
  bool startDemo(int n) {
    static const uint8_t P[] = {LEVEL, SPEC, SPEC, SPEC, TUNER, TUNER, REC, REC, REC, METRO, SYNTH, TONE, CLAPS};
    demo = recording = false;
    show(MENU);
    recN = playAt = 0;
    if (n < 1 || n > 13) return n == 0;
    demo = true;
    show((Page)P[n - 1]);
    if (n == 1) for (int i = 0; i < 150; i++) { db = 52 + 10 * sinf(i * 0.13f) + random(80) / 10.0f; k->trace.push(db); dbSum += db; dbN++; dbMax = max(dbMax, db); }
    if (page == SPEC) { view = n - 2; for (int i = 90; i; i--) fakeBands(millis() / 1000.0f - i * 0.032f); }
    if (n == 5) { tuning = 0; hz = 440.6f; judge(); }
    if (n == 6) { tuning = 1; hz = 109.1f; judge(); }
    if (n > 7 && page == REC) {
      recN = RATE * 14;
      for (int i = 0; i < 700; i++) k->env[i] = (0.25f + 0.75f * fabsf(sinf(i * 0.021f))) * (30 + random(120)) * (sinf(i * 0.09f) > -0.5f);
      recording = n == 8;
      playAt = n == 9 ? RATE * 5 : 0;
    }
    if (n == 10) { bpm = 112; beats = 4; beatNo = 1; beatAt = millis(); }
    if (n == 11) { instr = 2; key = 11; }
    if (n == 12) { pitch = hzOf(57); wave = 2; }
    if (n == 13) { claps = 6; for (int i = 0; i < 590; i++) { if (i % 131 == 90) { claps++; k->hit[pastAt] = true; pastPut(24000); } else pastPut(400 + random(500)); } }
    return true;
  }

  // ================================================================ commands
  static int midiOf(String s) {  // "C4", "f#3", "Bb3"
    static const uint8_t AT[] = {9, 11, 0, 2, 4, 5, 7};
    s.toUpperCase();
    if (!s.length() || s[0] < 'A' || s[0] > 'G') return -1;
    int m = AT[s[0] - 'A'], i = 1;
    if (s[i] == '#') { m++; i++; } else if (s[i] == 'B') { m--; i++; }
    return isdigit(s[i]) ? m + 12 * (s.substring(i).toInt() + 1) : -1;
  }
  bool command(const String& verb, const String& args) override {
    static const char* const NAMES[] = {"menu", "level", "spectrum", "tuner", "recorder", "metronome", "synth", "tone", "claps"};
    static const char* const VERBS[] = {"level", "wav", "show", "rec", "play", "stop", "tone", "metronome", "note", "tuner", "spectrum", "claps", "recorder", "demo"};
    bool known = false;
    for (auto v : VERBS) known |= verb == v;
    if (!known) return false;
    if (!isOpen(this) || !k) { cmd::error("open sound first"); return true; }
    if (verb == "demo") {
      startDemo(args.toInt());
      JsonDocument d;
      d["ok"] = true; d["pages"] = 13;
      cmd::reply(d);
      return true;
    }
    endDemo();
    JsonDocument d;
    String a = args, b;
    int sp = args.indexOf(' ');
    if (sp > 0) { a = args.substring(0, sp); b = args.substring(sp + 1); }
    if (verb == "level") {
      d["page"] = NAMES[page]; d["mic"] = micOn; d["db"] = lroundf(db * 10) / 10.0; d["rms"] = lroundf(rms);
      if (dbN) { d["average"] = (int)(dbSum / dbN); d["loudest"] = (int)dbMax; }
      d["hz"] = heard() ? hz : 0; d["heard"] = heard(); d["samples"] = recN;
    } else if (verb == "wav") {
      if (!rec || !recN || recording) { cmd::error("no finished recording"); return true; }
      cmd::data("pcm " + String(RATE) + " " + String(recN), (const uint8_t*)rec, recN * 2);
      return true;
    } else if (verb == "show") {
      int p = -1;
      for (int i = 0; i < PAGES; i++) if (args == NAMES[i]) p = i;
      if (p < 0) { cmd::error("which page? menu, level, spectrum, tuner, recorder, metronome, synth, tone or claps"); return true; }
      show((Page)p);
      cmd::ok();
      return true;
    } else if (verb == "rec" || verb == "recorder") {
      if (page != REC && args != "stop" && verb == "rec") show(REC);
      if (args == "start") startRec();
      if (args == "stop") stopRec();
      d["recording"] = recording; d["seconds"] = recN / (float)RATE; d["playing"] = sounding() && voice == PLAY; d["at"] = playAt / (float)RATE; d["left"] = REC_SECS - recN / RATE;
    } else if (verb == "play") {
      if (!recN || recording) { cmd::error("no finished recording: sound rec start, then sound rec stop"); return true; }
      if (!settings.volume) { cmd::error("the volume is 0"); return true; }
      play();
      cmd::ok();
      return true;
    } else if (verb == "stop") {
      stopRec();
      silence();
      sustain = false;
      cmd::ok();
      return true;
    } else if (verb == "tone") {
      float f = a.toFloat();
      if (f < 40 || f > 7000) { cmd::error("tone <40 to 7000 Hz> [sine|square|triangle|saw] [seconds, at most 60]"); return true; }
      if (!settings.volume) { cmd::error("the volume is 0"); return true; }
      if (page != TONE) show(TONE);
      int form = 0, s2 = b.lastIndexOf(' ');
      for (int i = 0; i < 4; i++) if (b.substring(0, s2 < 0 ? b.length() : s2).equalsIgnoreCase(WAVES[i])) form = i;
      float secs = (s2 < 0 ? b : b.substring(s2 + 1)).toFloat();
      tone(f, form, constrain(secs > 0 ? secs : 3, 0.1f, 60.0f) * 1000);
      cmd::ok();
      return true;
    } else if (verb == "metronome") {
      if (args == "stop") { silence(); cmd::ok(); return true; }
      int n = a.toInt();
      if (n < 30 || n > 240) { cmd::error("metronome <30 to 240> [beats in a bar, 1 to 6], or metronome stop"); return true; }
      if (page != METRO) show(METRO);
      bpm = n;
      if (b.toInt() >= 1 && b.toInt() <= 6) beats = b.toInt();
      start(BEAT);
      cmd::ok();
      return true;
    } else if (verb == "note") {
      int m = midiOf(a);
      if (m < 36 || m > 96) { cmd::error("note <C2 to C7> [theremin|flute|organ|game|bell], for example: note F#4 bell"); return true; }
      if (!settings.volume) { cmd::error("the volume is 0"); return true; }
      if (page != SYNTH) show(SYNTH);
      for (int i = 0; i < 5; i++) if (b.equalsIgnoreCase(VOICES[i])) instr = i;
      thereKey = constrain(m - 48, 0, 36);
      for (int i = 0; i < 22; i++) if (48 + i / 7 * 12 + MAJOR[i % 7] <= m) key = i;
      playKey();
      pitch = hzOf(m);
      cmd::ok();
      return true;
    } else if (verb == "tuner") {
      if (page != TUNER) show(TUNER);
      for (int i = 0; i < 5; i++) if (args.length() && String(TUNE[i].name).substring(0, args.length()).equalsIgnoreCase(args)) tuning = i;
      d["for"] = TUNE[tuning].name; d["heard"] = heard();
      if (heard()) { d["hz"] = hz; d["note"] = noteName(note); d["cents"] = (int)lroundf(cents); }
    } else if (verb == "spectrum") {
      if (page != SPEC) show(SPEC);
      d["loudestHz"] = topOk ? (int)lroundf(topHz) : 0; d["from"] = 80; d["to"] = 7000;
      for (int i = 0; i < FINE / 3; i++) d["bands"].add((int)(bar3(i) * 100));
    } else if (verb == "claps") {
      if (page != CLAPS) show(CLAPS);
      if (args == "reset") claps = 0;
      d["count"] = claps; d["sensitivity"] = clapSens;
    }
    cmd::reply(d);
    return true;
  }
  const char* help() override {
    return "show <menu|level|spectrum|tuner|recorder|metronome|synth|tone|claps> | level | spectrum | tuner [guitar|ukulele|violin|bass|any] | rec start|stop | recorder | play | stop | "
           "tone <hz> [sine|square|triangle|saw] [seconds] | metronome <bpm> [beats] | metronome stop | note <C4> [theremin|flute|organ|game|bell] | claps [reset] | wav (the recording as bytes)";
  }
};
}  // namespace
App* soundApp() { static SoundApp a; return &a; }
