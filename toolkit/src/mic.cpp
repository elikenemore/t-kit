// The one microphone, and who has it: an app that needs it, or Room, which borrows it for a second when nobody does.
#include <driver/i2s.h>
#include "core.h"

namespace mic {
static bool byApp = false, lent = false;

static bool install(int buffers, int samples) {
  i2s_config_t c = {};
  c.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX | I2S_MODE_PDM);
  c.sample_rate = 16000;
  c.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  c.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
  c.communication_format = I2S_COMM_FORMAT_STAND_PCM_SHORT;
  c.dma_buf_count = buffers;
  c.dma_buf_len = samples;
  if (i2s_driver_install(I2S_NUM_0, &c, 0, nullptr) != ESP_OK) return false;
  i2s_pin_config_t p = {};
  p.mck_io_num = p.bck_io_num = p.data_out_num = I2S_PIN_NO_CHANGE;
  p.ws_io_num = PIN_MIC_CLK;
  p.data_in_num = PIN_MIC_DATA;
  if (i2s_set_pin(I2S_NUM_0, &p) == ESP_OK) return true;
  i2s_driver_uninstall(I2S_NUM_0);
  return false;
}
bool start(int buffers, int samples) {
  giveBack();  // an app always goes first
  if (!install(buffers, samples)) return false;
  return byApp = true;
}
void stop() {
  if (lent) return;  // not the app's any more
  byApp = false;
  i2s_driver_uninstall(I2S_NUM_0);
}
bool taken() { return byApp; }
bool borrow(int buffers, int samples) {
  if (byApp || lent) return false;
  return lent = install(buffers, samples);
}
bool borrowed() { return lent; }
void giveBack() {
  if (!lent) return;
  lent = false;
  i2s_driver_uninstall(I2S_NUM_0);
}
}  // namespace mic
