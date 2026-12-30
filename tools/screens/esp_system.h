#pragma once
inline int esp_register_shutdown_handler(void (*)()) { return 0; }
inline int esp_reset_reason() { return 1; }  // the power came on
