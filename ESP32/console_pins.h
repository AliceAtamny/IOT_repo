#ifndef CONSOLE_PINS_H
#define CONSOLE_PINS_H

// ST7789 Display - SPI
#define TFT_CS    17
#define TFT_DC    16
#define TFT_RST    4
#define TFT_SCLK  18
#define TFT_MOSI  23

// PN532 RFID Reader - I2C
#define RFID_SDA     21
#define RFID_SCL     22
#define PN532_IRQ    33
#define PN532_RESET  13

// RGB LED Strip
#define LED_PIN   27
#define NUM_LEDS   3

// MAX98357A Speaker - I2S
#define BCLK  26
#define LRC   25
#define DIN   32

#endif
