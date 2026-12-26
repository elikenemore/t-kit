// The light itself: an extra one on the side socket, and the tools of "ir check", which measure what really leaves the pin.
#pragma once
#include <driver/pcnt.h>
#include <driver/periph_ctrl.h>
#include <driver/rmt.h>
#include <esp_rom_gpio.h>
#include <soc/gpio_periph.h>
#include <soc/gpio_sig_map.h>
#include <soc/gpio_struct.h>
#include "board.h"
#include "core.h"

namespace irlight {
constexpr rmt_channel_t CH = RMT_CHANNEL_3;  // the light ring takes the first free one

// ---------------------------------------------------------------- the extra light
// The chip can send one signal to two pins. Nothing else in T-Kit uses this one: the PC talks over USB, not over UART0.
inline bool side = false;
inline void sideJoin(bool live) {  // only while the sender exists, or the pin would follow a stopped clock
  if (side) esp_rom_gpio_connect_out_signal(PIN_EXT_TX, live ? RMT_SIG_OUT0_IDX + CH : SIG_GPIO_OUT_IDX, false, false);
}
// Also needed at the start when it is off: the pin wakes up as a serial output that rests high, and a module would shine all the time.
inline void sideSet(bool on, bool live) {
  sideJoin(false);  // an old connection to the sender ends here
  side = on;
  digitalWrite(PIN_EXT_TX, LOW);
  pinMode(PIN_EXT_TX, on ? OUTPUT : INPUT);  // INPUT = high impedance, no pull
  sideJoin(live);
}

// ---------------------------------------------------------------- measuring
// Two hardware counters listen on the pins of the light and of the receiver. The driver would make the light's pin an input
// and cut the light off, so it gets no pins, and the signals are connected here by hand.
struct Meter {
  static constexpr int PINS[2] = {PIN_IR_TX, PIN_IR_RX};
  static constexpr int SIGNALS[2] = {PCNT_SIG_CH0_IN0_IDX, PCNT_SIG_CH0_IN1_IDX};
  uint32_t route[2], reads[2];
  bool on = false;

  bool start() {
    on = true;
    bool fine = true;
    for (int i = 0; i < 2; i++) {
      pcnt_config_t c = {};
      c.pulse_gpio_num = c.ctrl_gpio_num = PCNT_PIN_NOT_USED;
      c.lctrl_mode = c.hctrl_mode = PCNT_MODE_KEEP;
      c.pos_mode = i ? PCNT_COUNT_DIS : PCNT_COUNT_INC;  // the receiver pulls its pin low when it sees light
      c.neg_mode = i ? PCNT_COUNT_INC : PCNT_COUNT_DIS;
      c.counter_h_lim = 32000;
      c.counter_l_lim = -1;
      c.unit = (pcnt_unit_t)i;
      c.channel = PCNT_CHANNEL_0;
      fine &= pcnt_unit_config(&c) == ESP_OK;
      route[i] = GPIO.func_in_sel_cfg[SIGNALS[i]].val;
      reads[i] = REG_READ(GPIO_PIN_MUX_REG[PINS[i]]) & FUN_IE;
      PIN_INPUT_ENABLE(GPIO_PIN_MUX_REG[PINS[i]]);
      esp_rom_gpio_connect_in_signal(PINS[i], SIGNALS[i], false);
      pcnt_counter_pause((pcnt_unit_t)i);
      pcnt_counter_clear((pcnt_unit_t)i);
      pcnt_counter_resume((pcnt_unit_t)i);
    }
    return fine;
  }
  static int count(int i) { int16_t n = 0; pcnt_get_counter_value((pcnt_unit_t)i, &n); return n; }
  static int share() {  // how much of the time the pin is high, in percent. Takes 2 ms, 76 swings
    uint32_t n = 0, high = 0, from = micros();
    while (micros() - from < 2000) for (int i = 0; i < 16; i++, n++) high += GPIO.in >> PIN_IR_TX & 1;
    return (high * 100 + n / 2) / n;
  }
  void stop() {  // everything as it was
    if (!on) return;
    on = false;
    for (int i = 0; i < 2; i++) {
      pcnt_counter_pause((pcnt_unit_t)i);
      GPIO.func_in_sel_cfg[SIGNALS[i]].val = route[i];
      if (!reads[i]) PIN_INPUT_DISABLE(GPIO_PIN_MUX_REG[PINS[i]]);
      periph_module_disable(PERIPH_PCNT_MODULE);  // once for each unit that was set up
    }
  }
};
}  // namespace irlight
