#pragma once
#include <stddef.h>
#define I2S_NUM_0 0
#define I2S_NUM_1 1
#define ESP_OK 0
int i2s_write(int port, const void* from, size_t n, size_t* wrote, unsigned wait);
int i2s_read(int port, void* to, size_t n, size_t* got, int wait);  // some noise, from tools/screens.cpp
