#ifndef CONSOLE_PINS_H
#define CONSOLE_PINS_H

/*
  Console ESP32 pin map (Group 6, Escape Box)
  Board: ESP32 DevKit 30 pin (ESP32-WROOM-32, CP2102)

  Dec 2026 update:
    - Display is now the 2.8" ILI9341 (TPM408-2.8) on the milled carrier PCB,
      with the same pins as the working sketch (sketch_dec13a).
    - PN532 SDA moved off GPIO21: on the carrier PCB, GPIO21 is the touch chip's T_CS.
    - PN532 SCL moved off GPIO22: GPIO22 sits inside the PCB socket and can't be reached.
    - LED strip stays off GPIO23 (display MOSI), amplifier DIN stays off GPIO22.

  Where each pin can be reached on the console:
    PCB socket side (3V3 row): 3V3 GND 15 2 4 16 17 5 18 19 21 3 1 22 23
      display: 4 5 15 18 19 23, touch T_CS: 21
      16 and 17 come out on the small 2 pin header of the PCB (spare)
    Breadboard side (VIN row): VIN GND 13 12 14 27 26 25 33 32 35 34 39 36 EN
      PN532: 13 14   LED strip: 27   amplifier: 25 26 32

  Keep free: 12 (boot strapping pin, a pull up on it stops the board from booting),
             1 and 3 (USB serial), 6 to 11 (flash).
  Spare:     33 (input/output), 16 and 17 (PCB header), 34 35 36 39 (input only).
*/

// ---------------- ILI9341 2.8" TFT - hardware SPI (VSPI) ----------------
// Backlight (LED) is tied to VCC on the PCB.
#define TFT_CS         5
#define TFT_DC        15
#define TFT_RST        4
#define TFT_SCLK      18   // VSPI default
#define TFT_MOSI      23   // VSPI default
#define TFT_MISO      19   // VSPI default
#define TOUCH_CS      21   // XPT2046 T_CS, wired on the PCB. Touch is unused: keep it HIGH.

#define TFT_WIDTH    240
#define TFT_HEIGHT   320
#define TFT_ROTATION   0   // portrait. Use 2 if the picture is upside down.

// ---------------- PN532 NFC/RFID reader - I2C ----------------
// DIP switch: 1 = ON, 2 = OFF (I2C). Change it only with the power off.
// Power it from 3.3 V only: on this module the I2C lines follow VCC.
#define RFID_SDA      14
#define RFID_SCL      13
#define RFID_I2C_HZ   100000
#define RFID_I2C_ADDR 0x24  // address the I2C scan should report
#define PN532_IRQ     -1    // not wired: the library polls the PN532 over I2C
#define PN532_RESET   -1    // not wired (RSTPDN is on the unpopulated side pads)

// ---------------- RGB LED strip (3 NeoPixel compatible LEDs) ----------------
#define LED_PIN       27
#define NUM_LEDS       3

// ---------------- MAX98357A amplifier - I2S ----------------
#define BCLK          26
#define LRC           25
#define DIN           32

#endif
