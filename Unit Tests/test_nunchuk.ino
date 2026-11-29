/*
 * Unit test: Wii Nunchuk via Keyes "WiiChuck" adapter (I2C)
 * ---------------------------------------------------------
 * Target: ESP32 (Arduino IDE / Arduino core). Uses only the built-in Wire library.
 *
 * Wiring (adapter labels -> ESP32):
 *   d  (data)  -> GPIO 21 (SDA)
 *   c  (clock) -> GPIO 22 (SCL)
 *   +          -> 3.3V   (do NOT use 5V)
 *   -          -> GND
 * Plug the Nunchuk into the adapter so the notch faces the "d c" side
 * (if test 1 fails, flip the Nunchuk plug 180 degrees and retry).
 *
 * Open Serial Monitor at 115200 baud. Automatic tests run first, then
 * interactive tests ask you to move the stick / press buttons / tilt it.
 * Each interactive step times out after STEP_TIMEOUT_MS -> counted as FAIL.
 */

#include <Wire.h>

#define SDA_PIN 21
#define SCL_PIN 22
#define NUNCHUK_ADDR 0x52
#define STEP_TIMEOUT_MS 10000

// Data type must come before any function so the Arduino IDE's
// auto-generated prototypes can see it.
struct NunchukData {
  uint8_t joyX, joyY;
  uint16_t accX, accY, accZ;   // 10-bit
  bool c, z;                   // true = pressed
  bool valid;
};

// ---------- tiny test framework ----------
int passed = 0, failed = 0;
void check(const char *name, bool ok, const String &detail = "") {
  Serial.print(ok ? "[PASS] " : "[FAIL] ");
  Serial.print(name);
  if (detail.length()) { Serial.print("  ("); Serial.print(detail); Serial.print(")"); }
  Serial.println();
  ok ? passed++ : failed++;
}

// ---------- Nunchuk driver (no external library) ----------
bool nunchukInit() {
  // "Unencrypted" init sequence - works for original and 3rd-party Nunchuks
  Wire.beginTransmission(NUNCHUK_ADDR);
  Wire.write(0xF0); Wire.write(0x55);
  if (Wire.endTransmission() != 0) return false;
  delay(10);
  Wire.beginTransmission(NUNCHUK_ADDR);
  Wire.write(0xFB); Wire.write(0x00);
  if (Wire.endTransmission() != 0) return false;
  delay(10);
  return true;
}

NunchukData nunchukRead() {
  NunchukData d = {};
  Wire.beginTransmission(NUNCHUK_ADDR);
  Wire.write(0x00);
  if (Wire.endTransmission() != 0) return d;
  delayMicroseconds(500);
  if (Wire.requestFrom(NUNCHUK_ADDR, 6) != 6) return d;
  uint8_t b[6];
  for (int i = 0; i < 6; i++) b[i] = Wire.read();

  bool allFF = true;
  for (int i = 0; i < 6; i++) if (b[i] != 0xFF) allFF = false;
  if (allFF) return d;           // typical "not initialised / bad contact" pattern

  d.joyX = b[0];
  d.joyY = b[1];
  d.accX = (b[2] << 2) | ((b[5] >> 2) & 0x03);
  d.accY = (b[3] << 2) | ((b[5] >> 4) & 0x03);
  d.accZ = (b[4] << 2) | ((b[5] >> 6) & 0x03);
  d.z = !(b[5] & 0x01);
  d.c = !(b[5] & 0x02);
  d.valid = true;
  return d;
}

// Wait until cond(data) is true or timeout. Returns true on success.
bool waitFor(const char *prompt, bool (*cond)(const NunchukData &)) {
  Serial.print("  >> "); Serial.println(prompt);
  unsigned long t0 = millis();
  while (millis() - t0 < STEP_TIMEOUT_MS) {
    NunchukData d = nunchukRead();
    if (d.valid && cond(d)) return true;
    delay(20);
  }
  return false;
}

bool waitReleaseAll() {
  unsigned long t0 = millis();
  while (millis() - t0 < STEP_TIMEOUT_MS) {
    NunchukData d = nunchukRead();
    if (d.valid && !d.c && !d.z && abs((int)d.joyX - 128) < 40 && abs((int)d.joyY - 128) < 40) return true;
    delay(20);
  }
  return false;
}

// Conditions for interactive steps
bool joyLeft (const NunchukData &d) { return d.joyX < 60; }
bool joyRight(const NunchukData &d) { return d.joyX > 196; }
bool joyUp   (const NunchukData &d) { return d.joyY > 196; }
bool joyDown (const NunchukData &d) { return d.joyY < 60; }
bool cPressed(const NunchukData &d) { return d.c && !d.z; }
bool zPressed(const NunchukData &d) { return d.z && !d.c; }

uint16_t restAccX, restAccY;
bool tilted(const NunchukData &d) {
  return abs((int)d.accX - restAccX) > 120 || abs((int)d.accY - restAccY) > 120;
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println("\n===== UNIT TEST: Wii Nunchuk (I2C) =====");

  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(100000);

  // --- 1. Device present on the bus
  Wire.beginTransmission(NUNCHUK_ADDR);
  bool present = (Wire.endTransmission() == 0);
  check("1. Nunchuk ACKs at I2C address 0x52", present);
  if (!present) {
    Serial.println("   -> check wiring (d=SDA, c=SCL, +=3.3V, -=GND) and plug orientation. Stopping.");
    return;
  }

  // --- 2. Init sequence accepted
  check("2. Init sequence accepted", nunchukInit());

  // --- 3. Valid 6-byte read
  NunchukData d = nunchukRead();
  check("3. Reads valid 6-byte packet", d.valid);
  if (!d.valid) { Serial.println("   -> got no data / all 0xFF. Stopping."); return; }

  // --- 4. Stable reads (20 in a row)
  int ok = 0;
  for (int i = 0; i < 20; i++) { if (nunchukRead().valid) ok++; delay(10); }
  check("4. 20 consecutive reads valid", ok == 20, String(ok) + "/20");

  // --- 5. Joystick centred at rest (hands off!)
  Serial.println("  >> Leave the Nunchuk flat on the table, hands off (2 s)...");
  delay(2000);
  d = nunchukRead();
  bool centred = abs((int)d.joyX - 128) < 35 && abs((int)d.joyY - 128) < 35;
  check("5. Joystick centred at rest", centred,
        "x=" + String(d.joyX) + " y=" + String(d.joyY));

  // --- 6. Buttons not pressed at rest
  check("6. C and Z released at rest", !d.c && !d.z);

  // --- 7. Accelerometer in plausible 10-bit range, not stuck
  bool accRange = d.accX > 50 && d.accX < 1000 && d.accY > 50 && d.accY < 1000 && d.accZ > 50 && d.accZ < 1000;
  check("7. Accelerometer values in range", accRange,
        "ax=" + String(d.accX) + " ay=" + String(d.accY) + " az=" + String(d.accZ));
  restAccX = d.accX; restAccY = d.accY;

  // --- Interactive tests
  Serial.println("\n--- Interactive tests (10 s per step) ---");
  check("8. Joystick LEFT",  waitFor("Push joystick fully LEFT",  joyLeft));  waitReleaseAll();
  check("9. Joystick RIGHT", waitFor("Push joystick fully RIGHT", joyRight)); waitReleaseAll();
  check("10. Joystick UP",   waitFor("Push joystick fully UP",    joyUp));    waitReleaseAll();
  check("11. Joystick DOWN", waitFor("Push joystick fully DOWN",  joyDown));  waitReleaseAll();
  check("12. C button (alone)", waitFor("Press and hold the small C button", cPressed)); waitReleaseAll();
  check("13. Z button (alone)", waitFor("Press and hold the big Z (trigger) button", zPressed)); waitReleaseAll();
  check("14. Accelerometer reacts to tilt", waitFor("Pick it up and tilt it ~45 degrees", tilted));

  Serial.println("\n===== SUMMARY =====");
  Serial.print("Passed: "); Serial.print(passed);
  Serial.print("   Failed: "); Serial.println(failed);
  Serial.println(failed == 0 ? "NUNCHUK: ALL TESTS PASSED" : "NUNCHUK: SOME TESTS FAILED");
  Serial.println("\nLive data stream follows (for manual inspection):");
}

void loop() {
  NunchukData d = nunchukRead();
  if (d.valid) {
    Serial.printf("joy(%3u,%3u)  acc(%4u,%4u,%4u)  C=%d Z=%d\n",
                  d.joyX, d.joyY, d.accX, d.accY, d.accZ, d.c, d.z);
  } else {
    Serial.println("read failed"); delay(2800);
  }
  delay(200);
}
