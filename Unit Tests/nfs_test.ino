// PN532 NFC reader test (I2C mode)
// Board DIP switch must be: 1 = ON, 2 = OFF (I2C). Change it with power off.
// Wiring: PN532 GND -> GND, VCC -> 3.3V or 5V, SDA -> board SDA, SCL -> board SCL
// Library: "Adafruit PN532" (install from Library Manager, accept its dependencies)
// Serial Monitor: 115200 baud

#include <Wire.h>
#include <Adafruit_PN532.h>

// IRQ/RESET aren't wired in I2C 4-wire setups; these just need to be unused pins.
#define PN532_IRQ   2
#define PN532_RESET 3

Adafruit_PN532 nfc(PN532_IRQ, PN532_RESET);

void scanI2C() {
  Serial.println("Scanning I2C bus...");
  bool found = false;
  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      Serial.print("  Device at 0x");
      if (addr < 16) Serial.print("0");
      Serial.print(addr, HEX);
      if (addr == 0x24) Serial.print("  <-- PN532");
      Serial.println();
      found = true;
    }
  }
  if (!found) {
    Serial.println("  Nothing found. Check SDA/SCL wiring, power, and DIP switch (1=ON, 2=OFF).");
  }
}

void setup() {
  Serial.begin(115200);
  delay(2000);  // give USB serial time to connect (ESP32 / native-USB boards)
  Serial.println();
  Serial.println("=== PN532 test ===");

  Wire.begin();  // on ESP32 with non-default pins use: Wire.begin(SDA_PIN, SCL_PIN);
  scanI2C();

  nfc.begin();
  uint32_t version = nfc.getFirmwareVersion();
  if (!version) {
    Serial.println("Didn't find PN532. Check DIP switch, wiring, and SDA/SCL pins.");
    while (true) delay(1000);
  }

  Serial.print("Found chip PN5");
  Serial.println((version >> 24) & 0xFF, HEX);
  Serial.print("Firmware ver. ");
  Serial.print((version >> 16) & 0xFF, DEC);
  Serial.print('.');
  Serial.println((version >> 8) & 0xFF, DEC);

  nfc.SAMConfig();  // configure to read cards
  Serial.println("Ready. Tap a card (bank card, MIFARE, NTAG)...");
}

void loop() {
  uint8_t uid[7] = {0};
  uint8_t uidLength = 0;

  // Wait up to 1 second for a Type A card
  bool success = nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &uidLength, 1000);

  if (success) {
    Serial.print("Card detected! UID (");
    Serial.print(uidLength);
    Serial.print(" bytes): ");
    for (uint8_t i = 0; i < uidLength; i++) {
      if (uid[i] < 0x10) Serial.print("0");
      Serial.print(uid[i], HEX);
      Serial.print(i < uidLength - 1 ? ":" : "");
    }
    Serial.println();

    if (uidLength == 4)      Serial.println("  Type: probably MIFARE Classic or a bank card");
    else if (uidLength == 7) Serial.println("  Type: probably NTAG / MIFARE Ultralight");

    delay(1000);  // avoid spamming while the card stays on the reader
  } else {
    Serial.println("Waiting for card...");
  }
}
