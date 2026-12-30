#pragma once
#include <stdint.h>
#define ESP_SLEEP_WAKEUP_TIMER 4
#ifdef SOAK
int esp_sleep_get_wakeup_cause();
#else
inline int esp_sleep_get_wakeup_cause() { return 0; }
#endif
inline void esp_sleep_enable_timer_wakeup(uint64_t) {}
inline void esp_sleep_disable_wakeup_source(int) {}
