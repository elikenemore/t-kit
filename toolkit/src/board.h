#pragma once
// Pin map for the LilyGO T-Embed CC1101 (hardware v1.0), from LilyGO's schematic.

#define PIN_POWER_EN 15  // switches the 3.3 V rail for the CC1101 and the LED ring

#define PIN_KNOB_A 4
#define PIN_KNOB_B 5
#define PIN_KNOB_KEY 0   // press the knob (also the BOOT pin)
#define PIN_SIDE_KEY 6   // side button

#define PIN_I2C_SDA 8    // shared by PN532 (0x24), BQ27220 (0x55), BQ25896 (0x6B)
#define PIN_I2C_SCL 18

#define PIN_SPI_SCK 11   // shared by the screen, the CC1101 and the SD card
#define PIN_SPI_MOSI 9
#define PIN_SPI_MISO 10

#define PIN_LCD_CS 41
#define PIN_LCD_DC 16
#define PIN_LCD_BL 21    // AW9364 driver: 16 brightness steps set by counting pulses

#define PIN_SD_CS 13

#define PIN_CC_CS 12
#define PIN_CC_GDO0 3
#define PIN_CC_GDO2 38
#define PIN_CC_SW1 47    // antenna filter: SW1/SW0 = 1/0 315 MHz, 1/1 434 MHz, 0/1 868-915 MHz
#define PIN_CC_SW0 48

#define PIN_NFC_IRQ 17
#define PIN_NFC_RST 45

#define PIN_IR_TX 2
#define PIN_IR_RX 1

#define PIN_MIC_CLK 39   // PDM microphone, use I2S_NUM_0
#define PIN_MIC_DATA 42
#define PIN_SPK_BCLK 46  // MAX98357A speaker amp, uses I2S_NUM_1
#define PIN_SPK_LRCLK 40
#define PIN_SPK_DIN 7

#define PIN_LEDS 14
#define LED_COUNT 8

#define PIN_EXT_TX 43    // free pins on the expansion connector
#define PIN_EXT_RX 44

#define SCREEN_W 320
#define SCREEN_H 170
