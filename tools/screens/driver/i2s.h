#pragma once
#include <stddef.h>
#include <stdint.h>
#define I2S_NUM_0 0
#define I2S_NUM_1 1
#ifndef ESP_OK
#define ESP_OK 0
#endif
#define I2S_PIN_NO_CHANGE -1
enum i2s_mode_t { I2S_MODE_MASTER = 1, I2S_MODE_RX = 8, I2S_MODE_PDM = 64 };
enum { I2S_BITS_PER_SAMPLE_16BIT = 16, I2S_CHANNEL_FMT_ONLY_LEFT = 4, I2S_COMM_FORMAT_STAND_PCM_SHORT = 4 };
struct i2s_config_t { i2s_mode_t mode; int sample_rate, bits_per_sample, channel_format, communication_format, dma_buf_count, dma_buf_len; };
struct i2s_pin_config_t { int mck_io_num, bck_io_num, ws_io_num, data_out_num, data_in_num; };
int i2s_write(int port, const void* from, size_t n, size_t* wrote, unsigned wait);
int i2s_read(int port, void* to, size_t n, size_t* got, int wait);  // some noise, from tools/screens.cpp
// Only for the microphone. As on the device, a second one does not start before the first one is off
int i2s_driver_install(int port, const i2s_config_t* c, int, void*);
int i2s_driver_uninstall(int port);
inline int i2s_set_pin(int, const i2s_pin_config_t*) { return ESP_OK; }
