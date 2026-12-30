#pragma once
#include <stdint.h>
#define USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY 8
inline void usb_serial_jtag_ll_disable_intr_mask(uint32_t) {}
int usb_serial_jtag_ll_txfifo_writable();  // tools/cmd_test.cpp is the computer at the other end
uint32_t usb_serial_jtag_ll_write_txfifo(const uint8_t* b, uint32_t n);
inline void usb_serial_jtag_ll_txfifo_flush() {}
