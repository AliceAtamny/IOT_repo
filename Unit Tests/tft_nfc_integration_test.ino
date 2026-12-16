#include <SPI.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>

#define NFC_INTERFACE_I2C
#include <PN532_I2C.h>
#include <PN532.h>

// ===== TFT DISPLAY =====
#define TFT_CS    5
#define TFT_DC    15
#define TFT_RST   4
#define TFT_SCLK  18
#define TFT_MOSI  23
#define TFT_MISO  19
#define TOUCH_CS  21

// ===== NFC =====
#define NFC_SDA 25
#define NFC_SCL 26

Adafruit_ILI9341 tft(TFT_CS, TFT_DC, TFT_RST);

PN532_I2C pn532_i2c(Wire);
PN532 nfc(pn532_i2c);

// ===== WAITING SCREEN =====
void showWaiting() {
  tft.fillScreen(ILI9341_NAVY);

  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(3);
  tft.setCursor(30, 80);
  tft.println("ESCAPE BOX");

  tft.setTextSize(2);
  tft.setCursor(40, 160);
  tft.println("Scan your card");

  tft.setCursor(40, 190);
  tft.println("Waiting...");
}

// ===== SETUP =====
void setup() {
  Serial.begin(115200);

  // Disable touch controller
  pinMode(TOUCH_CS, OUTPUT);
  digitalWrite(TOUCH_CS, HIGH);

  // Initialize TFT
  SPI.begin(TFT_SCLK, TFT_MISO, TFT_MOSI);

  tft.begin(10000000);
  tft.setRotation(0);
  tft.fillScreen(ILI9341_BLACK);

  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(20, 100);
  tft.println("Starting NFC...");

  // Initialize NFC
  Wire.begin(NFC_SDA, NFC_SCL);
  Wire.setClock(100000);

  nfc.begin();

  uint32_t version = nfc.getFirmwareVersion();

  if (!version) {
    Serial.println("PN532 NOT FOUND!");

    tft.fillScreen(ILI9341_RED);
    tft.setCursor(20, 100);
    tft.println("NFC NOT FOUND");

    while (true) {
      delay(1000);
    }
  }

  Serial.println("PN532 detected!");

  nfc.SAMConfig();

  showWaiting();
}

// ===== MAIN LOOP =====
void loop() {
  uint8_t uid[7];
  uint8_t uidLength = 0;

  bool detected = nfc.readPassiveTargetID(
    PN532_MIFARE_ISO14443A,
    uid,
    &uidLength,
    500
  );

  if (detected) {
    String uidText = "";

    for (uint8_t i = 0; i < uidLength; i++) {
      if (uid[i] < 0x10) {
        uidText += "0";
      }

      uidText += String(uid[i], HEX);

      if (i < uidLength - 1) {
        uidText += " ";
      }
    }

    uidText.toUpperCase();

    Serial.println("CARD DETECTED!");
    Serial.println("UID: " + uidText);

    // Green success screen
    tft.fillScreen(ILI9341_GREEN);
    tft.setTextColor(ILI9341_BLACK);

    // Draw check mark
    tft.drawLine(65, 70, 100, 105, ILI9341_BLACK);
    tft.drawLine(100, 105, 175, 35, ILI9341_BLACK);

    tft.setTextSize(3);
    tft.setCursor(25, 130);
    tft.println("CARD FOUND");

    tft.setTextSize(2);
    tft.setCursor(20, 190);
    tft.println("Card UID:");

    tft.setCursor(20, 220);
    tft.println(uidText);

    delay(3000);

    showWaiting();
  }

  delay(100);
}