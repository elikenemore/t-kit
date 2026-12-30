#pragma once
// A made-up microphone behind toolkit/src/mic.cpp: 16 samples every millisecond while it is on, and it counts who does something wrong.
// It says how loud the world is: a tone of 1 kHz with fakeMic.db, or some noise when that is NAN.
#include <driver/i2s.h>
#include <math.h>
#include <stdlib.h>
#include <algorithm>
#include <functional>
#include "../../toolkit/src/core.h"

struct FakeMic {
  bool on = false;
  int starts = 0, wrong = 0;       // wrong: started twice, or read and stopped while it was off
  uint32_t at = 0, onFor = 0;      // onFor: ms, the longest that it was on
  float db = NAN;
  std::function<uint32_t()> clock = [] { return millis(); };
  uint32_t read = 0, room = 0;     // samples so far, and how many it keeps for a slow reader
};
static FakeMic fakeMic;
int i2s_driver_install(int, const i2s_config_t* c, int, void*) {
  if (fakeMic.on) { fakeMic.wrong++; return -1; }
  fakeMic.on = true, fakeMic.starts++, fakeMic.at = fakeMic.clock(), fakeMic.read = 0, fakeMic.room = c->dma_buf_count * c->dma_buf_len;
  return ESP_OK;
}
int i2s_driver_uninstall(int) {
  if (!fakeMic.on) fakeMic.wrong++;
  fakeMic.on = false;
  fakeMic.onFor = std::max(fakeMic.onFor, fakeMic.clock() - fakeMic.at);
  return ESP_OK;
}
int i2s_read(int, void* to, size_t n, size_t* got, int) {
  *got = 0;
  if (!fakeMic.on) { fakeMic.wrong++; return -1; }
  const uint32_t have = (fakeMic.clock() - fakeMic.at) * 16;
  if (have - fakeMic.read > fakeMic.room) fakeMic.read = have - fakeMic.room;  // the older ones are gone
  const uint32_t k = std::min<uint32_t>(n / 2, have - fakeMic.read);
  const float a = isnan(fakeMic.db) ? 0 : powf(10, (fakeMic.db - 10) / 20) / 4 * sqrtf(2);
  for (uint32_t i = 0; i < k; i++) {
    const uint32_t at = fakeMic.read + i;
    ((int16_t*)to)[i] = isnan(fakeMic.db) ? rand() % 6000 - 3000 : 700 + lroundf(at < 8000 ? 9000 - at : a * sinf(at % 16 * float(M_PI) / 8));  // with an offset, and it starts with a thump
  }
  fakeMic.read += k;
  *got = k * 2;
  return ESP_OK;
}
