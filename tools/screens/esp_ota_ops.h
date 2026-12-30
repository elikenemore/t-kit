#pragma once
#include <stdint.h>
#define ESP_OK 0
struct esp_partition_t { char label[17]; uint32_t size; };
enum esp_ota_img_states_t { ESP_OTA_IMG_NEW, ESP_OTA_IMG_PENDING_VERIFY, ESP_OTA_IMG_VALID };
inline bool otaTrial = false, otaSecond = false;  // it still has to prove itself. It runs from the other half
inline const esp_partition_t* esp_ota_get_running_partition() { static const esp_partition_t p[] = {{"app0", 0x640000}, {"app1", 0x640000}}; return &p[otaSecond]; }
inline const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t*) { static const esp_partition_t p{"app1", 0x640000}; return &p; }
inline int esp_ota_get_state_partition(const esp_partition_t*, esp_ota_img_states_t* s) { *s = otaTrial ? ESP_OTA_IMG_PENDING_VERIFY : ESP_OTA_IMG_VALID; return 0; }
