/* =====================================================================
 * FirebaseTest.ino · Task 5 · Alice · Group 6
 * Tests firebase_link.h: the unit test's sign-in, adapted for the console.
 *   1. connects WiFi, syncs the clock and signs in (without blocking loop())
 *   2. writes a TEST record to the results path /sessions/S-000000
 *      (S-000000 is never used by a real game: the counter starts at 1)
 *   3. reads it back and checks every field exactly (ArduinoJson), then deletes it
 *   4. prints TEST PASS only when the check AND the delete both succeeded
 * The web server runs at the same time, to check that TLS (Firebase) and the
 * dashboard fit in memory together.
 *
 * Serial Monitor 115200 baud:  r = run the test again,  i = status
 *
 * BEFORE COMPILING (from the repo root):
 *     python3 tools/build_website.py
 * secrets_local.h needs WIFI_SSID / WIFI_PASSWORD and the four FIREBASE_*
 * values (see ESP32/secrets_local.example.h).
 *
 * Libraries: "FirebaseClient" by Mobizt (2.x), "ArduinoJson" 7.x,
 * "ESP Async WebServer" and "Async TCP" (ESP32Async). Board: ESP32 Dev Module.
 *
 * Pass criteria (task 5): "signed in", then WRITE OK, READ OK, CHECK OK,
 * REMOVE OK and finally "TEST PASS" with the path /sessions/S-000000.
 * Task 6 replaces this test value with the real game result.
 * ===================================================================== */
#include <ArduinoJson.h>
#include "wifi_manager.h"
#include "web_server.h"
#include "firebase_link.h"

const char *const TEST_SESSION = "S-000000";

enum class Step : uint8_t { WAIT, WRITING, READING, REMOVING, DONE };
Step step = Step::WAIT;
String testPath;
uint64_t writtenAt = 0;        // the writtenAt we sent (0 = sent as null)
bool verified = false;         // the read-back matched exactly
uint32_t lastStatus = 0;
bool lastConnected = false;

void printStatus() {
  Serial.printf("[TEST] WiFi %s | Firebase %s | firebaseConnected=%s | free heap %u bytes (min %u)\n",
                isWiFiConnected() ? "OK" : "DOWN", firebaseStatusText(), firebaseConnected() ? "true" : "false",
                (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap());
}

void finishTest(bool pass, const char *why) {
  if (pass) Serial.println("[TEST] TEST PASS: write confirmed, exact read-back, and test record deleted.");
  else Serial.printf("[TEST] TEST FAIL: %s\n", why);
  step = Step::DONE;
  Serial.println("[TEST] Send r to run again.");
}

void onRemoved(bool ok, const String &payload) {
  if (!ok || payload != "null") {
    Serial.printf("[TEST] REMOVE FAILED: %s\n", payload.c_str());
    finishTest(false, "could not delete the test record (delete it by hand in the Firebase console)");
    return;
  }
  Serial.println("[TEST] REMOVE OK: test record deleted");
  finishTest(verified, "the record read back was different (see CHECK above)");
}

/* Exact comparison of what Firebase returned with what we wrote. */
bool checkRecord(const String &payload) {
  JsonDocument doc;
  if (deserializeJson(doc, payload) || !doc.is<JsonObject>()) {
    Serial.println("[TEST] CHECK: the answer is not a JSON object");
    return false;
  }
  const bool idOk = doc["sessionId"].is<const char *>() && strcmp(doc["sessionId"].as<const char *>(), TEST_SESSION) == 0;
  const bool testOk = doc["test"].is<bool>() && doc["test"].as<bool>();
  const bool valueOk = doc["value"].is<long>() && doc["value"].as<long>() == 123;
  // Firebase does not store null, so a null writtenAt comes back as a missing key.
  const bool timeOk = writtenAt ? (doc["writtenAt"].is<uint64_t>() && doc["writtenAt"].as<uint64_t>() == writtenAt)
                                : doc["writtenAt"].isNull();
  Serial.printf("[TEST] CHECK sessionId %s | test %s | value %s | writtenAt %s\n", idOk ? "ok" : "WRONG",
                testOk ? "ok" : "WRONG", valueOk ? "ok" : "WRONG", timeOk ? "ok" : "WRONG");
  return idOk && testOk && valueOk && timeOk;
}

void onRead(bool ok, const String &payload) {
  if (!ok) {
    Serial.printf("[TEST] READ FAILED: %s\n", payload.c_str());
    finishTest(false, "read-back failed");
    return;
  }
  Serial.printf("[TEST] READ OK: %s\n", payload.c_str());
  verified = checkRecord(payload);
  if (verified) Serial.println("[TEST] CHECK OK: every field matches");
  step = Step::REMOVING;                       // clean up in both cases
  if (!firebaseRemove(testPath, onRemoved)) finishTest(false, "could not start REMOVE");
}

void onWritten(bool ok, const String &payload) {
  if (!ok) {
    Serial.printf("[TEST] WRITE FAILED: %s\n", payload.c_str());
    Serial.println("[TEST] \"Permission denied\" means the database rules do not allow /sessions yet.");
    finishTest(false, "write failed");
    return;
  }
  Serial.println("[TEST] WRITE OK (confirmed by Firebase)");
  step = Step::READING;
  if (!firebaseGet(testPath, onRead)) finishTest(false, "could not start READ");
}

void startTest() {
  testPath = firebaseSessionPath(TEST_SESSION);
  Serial.printf("[TEST] path for %s: %s\n", TEST_SESSION, testPath.c_str());
  Serial.printf("[TEST] path check: \"bad\" -> \"%s\" (must be empty)\n", firebaseSessionPath("bad").c_str());

  writtenAt = firebaseEpochMs();
  verified = false;
  String json = String("{\"sessionId\":\"") + TEST_SESSION + "\",\"test\":true,\"value\":123,\"writtenAt\":" +
                (writtenAt ? String((unsigned long long)writtenAt) : String("null")) + "}";
  step = Step::WRITING;
  if (!firebaseSetJson(testPath, json, onWritten)) { Serial.println("[TEST] could not start WRITE"); step = Step::WAIT; }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println("=== Escape Box · FirebaseTest (Task 5) ===");
  printStatus();
  connectToWiFi();
  startWebServer();
  startFirebase();
}

void loop() {
  webServerLoop();
  firebaseLoop();

  if (step == Step::WAIT && firebaseCanSend()) startTest();

  const bool connected = firebaseConnected();
  if (connected != lastConnected) {
    lastConnected = connected;
    Serial.printf("[TEST] firebaseConnected -> %s\n", connected ? "true" : "false");
  }

  while (Serial.available()) {
    const char k = Serial.read();
    if ((k == 'r' || k == 'R') && step == Step::DONE) step = Step::WAIT;
    if (k == 'i' || k == 'I') printStatus();
  }

  if (millis() - lastStatus >= 30000) { lastStatus = millis(); printStatus(); }
}
