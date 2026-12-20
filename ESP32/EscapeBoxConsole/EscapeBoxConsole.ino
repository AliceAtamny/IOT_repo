/* =====================================================================
 * EscapeBoxConsole.ino · Group 6 · the console firmware (POC)
 * Task 8 (Alice): the website and cloud code merged into Nour's console code.
 *
 *   From Nour  (Unit Tests/tft_nfc_integration_test.ino, console_pins.h):
 *     ILI9341 2.8" display + PN532 card reader (I2C) → player identification
 *   From Alice (Tasks 3–7):
 *     web_server.h  dashboard at http://<console-ip>/
 *     ws_link.h     ws://<console-ip>/ws  (protocol v1.1 commands, state, events)
 *     firebase_link.h + game_results.h  results at /sessions/<sessionId>
 *   Game logic (state machine, timer, fixed 5×5 maze, session IDs in NVS):
 *     the tested ConsoleTest version, unchanged.
 *
 *   Wi-Fi settings (no reflash to change networks): wifi_manager.h (NVS, setup
 *     hotspot), wifi_settings_ui.h (touch screen: hold the screen 3 s + admin PIN,
 *     or hold BOOT 3 s for setup mode), wifi_settings_web.h + /settings.html.
 *     See Documentation/wifi_configuration.md
 *
 * NOT YET IN THIS VERSION (other tasks, marked TODO below):
 *   - maze drawing on the display (Nour)          - LEDs + speaker (Nour)
 *   - ESP-NOW receiver of the hand module (Jawad)
 *   Until then, tilt and the hand-module button come from the Serial Monitor:
 *     w a s d = tilt, b = button, h = hand link on/off, c/v = test cards, i = status
 *
 * Credentials: only in secrets_local.h (git-ignored). Never put them here.
 * BEFORE COMPILING (from the repo root):  python3 tools/build_website.py
 * Libraries: ESP Async WebServer + Async TCP (ESP32Async), ArduinoJson 7.x,
 *   FirebaseClient 2.x (Mobizt), Adafruit ILI9341 + Adafruit GFX,
 *   Adafruit PN532 (Library Manager). Nour's test used Seeed's PN532 library;
 *   Adafruit's is the one console_pins.h was written for (IRQ/RESET -1, I2C
 *   polling) and is installable from the Library Manager by everyone.
 * ===================================================================== */
/* ---------- DEVELOPER PERFORMANCE MEASUREMENTS (mentor feedback) ----------
 * 1 = measure real response times and print them to the Serial Monitor only
 *     (keys: p = report, x = reset). Nothing changes on the display, the
 *     website or the WebSocket protocol. See Documentation/performance_measurement.md
 * 0 = normal build: all measurement code compiles away.                      */
#define DEBUG_MODE 0

#define WS_LINK_LOG 1

#include <SPI.h>
#include <Wire.h>
#include <Preferences.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <Adafruit_PN532.h>

#include "console_pins.h"
#include "wifi_manager.h"
#include "web_server.h"
#include "ws_link.h"
#include "firebase_link.h"
#include "game_results.h"
#include "perf_metrics.h"
#include "espnow_perf.h"
#include "admin_auth.h"
#include "touch_xpt2046.h"
#include "wifi_settings_ui.h"
#include "wifi_settings_web.h"

/* PN532 pins. TODO (Nour): console_pins.h says SDA 14 / SCL 13 (and gives 25/26
 * to the amplifier), but the newer tft_nfc_integration_test.ino (Dec 16) reads
 * the card on SDA 25 / SCL 26. This follows the newer, tested sketch. Fix
 * whichever is wrong, then delete these two lines to use console_pins.h. */
#define NFC_SDA_PIN 25
#define NFC_SCL_PIN 26

/* ---------- players (protocol §1: fixed card list in the console) ----------
 * UID = uppercase hex, no spaces. An unknown card prints its UID on the
 * Serial Monitor and the display: copy it here to register the card.
 * TODO (Nour): replace the test UIDs with the team's real cards. */
struct Card { const char *uid; const char *name; };
static const Card CARDS[] = {
  {"04A1B2C3", "Dana"},     // test UID (Serial key c)
  {"04D5E6F7", "Noam"},     // test UID (Serial key v)
};

/* The fixed maze. MUST be identical to CONFIG.MAZE in Website/script.js. */
static const char *const MAZE_ART[] = {
  "+---+---+---+---+---+",
  "|       |           |",
  "+   +---+   +---+   +",
  "|           |       |",
  "+   +---+---+   +---+",
  "|   |       |       |",
  "+   +   +   +---+   +",
  "|   |   |   |   |   |",
  "+   +   +   +   +   +",
  "|       |       |   |",
  "+---+---+---+---+---+",
};
const uint8_t N = 5;
const uint16_t TIME_LIMIT = 300;
const uint32_t TILT_HOLD_MS = 350;
const uint32_t RFID_POLL_MS = 300;          // look for a card every 0.3 s, only in IDLE
const uint16_t RFID_TIMEOUT_MS = 60;        // short: the website and game keep running

Adafruit_ILI9341 tft(TFT_CS, TFT_DC, TFT_RST);
Adafruit_PN532 nfc(PN532_IRQ, PN532_RESET, &Wire);   // I2C, IRQ/RESET not wired (console_pins.h)
bool nfcOk = false;
TouchXpt2046 touch;                         // XPT2046 on the display PCB (T_CS = TOUCH_CS)
WifiSettingsUi wifiUi;                      // Wi-Fi settings screens (administrators)
const uint8_t BOOT_BUTTON_PIN = 0;          // the DevKit's BOOT button: hold 3 s = physical setup mode
const uint32_t SETUP_HOLD_MS = 3000;
uint32_t bootHeldSince = 0;

ConsoleState game;
Preferences prefs;
uint32_t lastTick = 0, tiltSince = 0, lastRfidPoll = 0;
uint16_t pauses = 0;
uint32_t lastEndedSession = 0;
GameResult lastEndedResult = GameResult::NONE;
char lastUnknownCard[24] = "";
bool screenDirty = true;                    // redraw the whole screen
uint16_t shownTimeLeft = 0xFFFF;            // last time drawn (only the timer is redrawn every second)
uint32_t shownKey = 0;                      // what the full screen shows; redraw only when it changes

#if DEBUG_MODE
/* Measurement helpers (DEBUG_MODE only). All times: this console's clock, µs. */
uint32_t perfStateSends = 0;                // counts sendState(): tells whether an input produced a `state`
int64_t perfCardUidUs = 0;                  // when the PN532 returned the UID being handled now
bool perfFirebaseWasUp = false;             // fb.reconnect_outage counts only after a first connection
volatile int64_t perfWifiBeginUs = 0;       // WiFi.begin() at boot
volatile int64_t perfWifiDownUs = 0;        // WiFi lost
volatile bool perfWifiUp = false;

/* WiFi events arrive on the event task: only timestamps here, printing happens in loop(). */
void perfOnWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t) {
  if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
    if (perfWifiBeginUs) { perfRecordSince(PERF_WIFI_FIRST_CONNECT, perfWifiBeginUs); perfWifiBeginUs = 0; }
    else if (perfWifiDownUs) { perfRecordSince(PERF_WIFI_RECONNECT, perfWifiDownUs); perfWifiDownUs = 0; }
    perfWifiUp = true;
  } else if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    if (perfWifiUp) { perfWifiDownUs = perfNowUs(); perfWifiUp = false; }
  }
}
#endif

/* ---------- maze ---------- */
bool wallAt(uint8_t x, uint8_t y, Tilt dir) {
  switch (dir) {
    case Tilt::UP:    return MAZE_ART[2 * y][4 * x + 2] == '-';
    case Tilt::DOWN:  return MAZE_ART[2 * y + 2][4 * x + 2] == '-';
    case Tilt::LEFT:  return MAZE_ART[2 * y + 1][4 * x] == '|';
    case Tilt::RIGHT: return MAZE_ART[2 * y + 1][4 * x + 4] == '|';
    default: return true;
  }
}

/* ---------- display (status screen; TODO Nour: draw the maze) ---------- */
void drawTimer() {
  char t[8];
  snprintf(t, sizeof(t), "%02u:%02u", game.timeLeft / 60, game.timeLeft % 60);
  tft.fillRect(0, 150, TFT_WIDTH, 40, ILI9341_BLACK);
  tft.setTextColor(game.timeLeft <= 30 ? ILI9341_RED : ILI9341_WHITE);
  tft.setTextSize(4);
  tft.setCursor(60, 152);
  tft.print(t);
  shownTimeLeft = game.timeLeft;
}

void drawScreen() {
  screenDirty = false;
  shownKey = screenKey();
  tft.fillScreen(ILI9341_BLACK);
  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(3);
  tft.setCursor(30, 20);
  tft.print("ESCAPE BOX");
  tft.setTextSize(2);
  tft.setCursor(10, 70);
  switch (game.state) {
    case GameState::IDLE:
      if (game.playerId[0]) {
        tft.setTextColor(ILI9341_GREEN);
        tft.printf("Player: %s", game.playerName);
        tft.setTextColor(ILI9341_WHITE);
        tft.setCursor(10, 100);
        tft.print("Ready. Waiting for");
        tft.setCursor(10, 120);
        tft.print("Start on the website");
      } else {
        tft.print(nfcOk ? "Scan your card" : "Card reader missing");
        if (lastUnknownCard[0]) {
          tft.setTextColor(ILI9341_YELLOW);
          tft.setCursor(10, 100);
          tft.print("Unknown card:");
          tft.setCursor(10, 120);
          tft.print(lastUnknownCard);
        }
      }
      break;
    case GameState::RUNNING:
      tft.printf("Player: %s", game.playerName);
      tft.setCursor(10, 100);
      tft.print("Guide the robot!");
      drawTimer();
      break;
    case GameState::PAUSED:
      tft.setTextColor(ILI9341_YELLOW);
      tft.print("PAUSED");
      drawTimer();
      break;
    case GameState::WAIT_READY:
      tft.setTextColor(ILI9341_YELLOW);
      tft.print("Press the hand-module");     // protocol §2 RESUME text
      tft.setCursor(10, 90);
      tft.print("button when ready");
      drawTimer();
      break;
    case GameState::ENDED:
      tft.setTextColor(game.result == GameResult::SUCCESS ? ILI9341_GREEN : ILI9341_RED);
      tft.setTextSize(3);
      tft.print(game.result == GameResult::SUCCESS ? "SUCCESS!" : "TIME UP");
      tft.setTextColor(ILI9341_WHITE);
      tft.setTextSize(2);
      tft.setCursor(10, 110);
      tft.printf("Moves %u  Walls %u", game.moves, game.wallHits);
      tft.setCursor(10, 140);
      tft.printf("Time %us", (unsigned)(game.timeLimit - game.timeLeft));
      break;
  }
  // bottom line: links (helps the facilitator during setup)
  tft.setTextSize(1);
  tft.setTextColor(ILI9341_CYAN);
  tft.setCursor(4, TFT_HEIGHT - 30);
  tft.printf("WiFi %s  %s", isWiFiConnected() ? WiFi.localIP().toString().c_str() : "down",
             firebaseConnected() ? "Cloud OK" : "Cloud offline");
  tft.setCursor(4, TFT_HEIGHT - 15);
  if (game.sessionId[0]) {
    const char *save = game.resultSaved == SaveStatus::SAVED ? "saved" : game.resultSaved == SaveStatus::PENDING ? "upload pending" : "";
    tft.printf("%s %s", game.sessionId, save);
  }
}

/* ---------- helpers ---------- */
/* BOOT button held 3 s (only while no game is running) = physical setup mode. */
bool bootButtonHeld() {
  if (digitalRead(BOOT_BUTTON_PIN) == HIGH) { bootHeldSince = 0; return false; }
  if (!bootHeldSince) bootHeldSince = millis();
  if (millis() - bootHeldSince < SETUP_HOLD_MS) return false;
  bootHeldSince = 0;
  return true;
}

void sendState() {
#if DEBUG_MODE
  perfStateSends++;
#endif
  wsSendState(game);
}

/* Everything the full screen shows, except the timer and the moves. A full
 * redraw takes ~150 ms, so it happens only when one of these changes. */
uint32_t screenKey() {
  uint32_t k = (uint32_t)game.state | ((uint32_t)game.result << 4) | ((uint32_t)game.resultSaved << 6)
             | ((uint32_t)isWiFiConnected() << 8) | ((uint32_t)firebaseConnected() << 9) | ((uint32_t)nfcOk << 10);
  for (const char *p = game.playerId; *p; p++) k = k * 31 + *p;
  for (const char *p = lastUnknownCard; *p; p++) k = k * 31 + *p;
  for (const char *p = game.sessionId; *p; p++) k = k * 31 + *p;
  return k;
}
void formatSession(uint32_t n, char *out, size_t len) { snprintf(out, len, "S-%06lu", (unsigned long)(n % 1000000)); }
void resetLiveFields() {
  game.timeLeft = game.timeLimit;
  game.robotX = 0; game.robotY = 0;
  game.moves = 0; game.wallHits = 0;
  game.tilt = Tilt::NONE;
}

/* ---------- commands from the website (protocol §2) ---------- */
void handleCommand(const WsCommand &c) {
  switch (c.cmd) {
    case WsCmd::START: {
      if (game.state != GameState::IDLE) { wsSendAck(c, WS_INVALID_STATE); return; }
      if (!game.playerId[0]) { wsSendAck(c, WS_NO_PLAYER); return; }
      const uint32_t n = prefs.getUInt("session", 0) + 1;
      prefs.putUInt("session", n);                     // saved BEFORE the game begins (§8)
      formatSession(n, game.sessionId, sizeof(game.sessionId));
      resetLiveFields();
      game.result = GameResult::NONE;
      game.resultSaved = SaveStatus::NONE;
      game.state = GameState::RUNNING;
      pauses = 0;
      lastTick = millis();
      break;
    }
    case WsCmd::PAUSE:
      if (game.state != GameState::RUNNING) { wsSendAck(c, WS_INVALID_STATE); return; }
      game.state = GameState::PAUSED;
      game.tilt = Tilt::NONE;
      pauses++;
      break;
    case WsCmd::RESUME:
      if (game.state != GameState::PAUSED) { wsSendAck(c, WS_INVALID_STATE); return; }
      game.state = GameState::WAIT_READY;              // play continues only after CONFIRM
      break;
    case WsCmd::RESET:
      game.state = GameState::IDLE;
      game.playerId[0] = 0; game.playerName[0] = 0;
      lastUnknownCard[0] = 0;
      resetLiveFields();
      if (lastEndedSession) {                          // keep showing the last finished game (§3)
        formatSession(lastEndedSession, game.sessionId, sizeof(game.sessionId));
        game.result = lastEndedResult;
        game.resultSaved = resultsIsPending(game.sessionId) ? SaveStatus::PENDING : SaveStatus::SAVED;
      } else {
        game.sessionId[0] = 0; game.result = GameResult::NONE; game.resultSaved = SaveStatus::NONE;
      }
      break;
  }
  Serial.printf("[GAME] %s accepted -> %s\n", wsCmdName(c.cmd), gameStateName(game.state));
  wsSendAck(c);          // ack first, then state (§2)
  sendState();
  PERF_RECORD_SINCE(PERF_WS_CMD_RX_TO_STATE, c.rxUs);   // `state` queued to AsyncWebSocket
}

/* ---------- game events ---------- */
void endGame(GameResult r) {
  game.state = GameState::ENDED;
  game.result = r;
  game.tilt = Tilt::NONE;
  game.resultSaved = SaveStatus::PENDING;
  wsSendEvent(r == GameResult::SUCCESS ? "GOAL_REACHED" : "TIME_UP");
  lastEndedSession = strtoul(game.sessionId + 2, nullptr, 10);
  lastEndedResult = r;

  GameRecord rec;                                      // protocol §8
  strlcpy(rec.sessionId, game.sessionId, sizeof(rec.sessionId));
  strlcpy(rec.playerId, game.playerId, sizeof(rec.playerId));
  strlcpy(rec.playerName, game.playerName, sizeof(rec.playerName));
  rec.success = (r == GameResult::SUCCESS);
  rec.durationSec = game.timeLimit - game.timeLeft;    // active play only (timer frozen while paused)
  rec.moves = game.moves;
  rec.wallHits = game.wallHits;
  rec.pauses = pauses;
  rec.mazeSize = game.mazeSize;
  rec.level = 1;
  rec.endedAt = firebaseEpochMs();
  if (!resultsEnqueue(rec)) Serial.println("[GAME] WARNING: result not queued (see above)");
  Serial.printf("[GAME] %s ended: %s\n", game.sessionId, rec.success ? "SUCCESS" : "TIMEOUT");
  // TODO (Nour): success LEDs + sound here.
  sendState();
}

/* TODO (Jawad/Nour): call tilt() and pressButton() from the ESP-NOW receiver. */
void tilt(Tilt dir) {
  if (!game.handConnected) return;
  game.tilt = dir;
  tiltSince = millis();
  if (game.state != GameState::RUNNING) return;
  if (wallAt(game.robotX, game.robotY, dir)) {
    game.wallHits++;
    wsSendEvent("WALL_HIT");
    sendState();
    return;
  }
  if (dir == Tilt::UP) game.robotY--;
  if (dir == Tilt::DOWN) game.robotY++;
  if (dir == Tilt::LEFT) game.robotX--;
  if (dir == Tilt::RIGHT) game.robotX++;
  game.moves++;
  if (game.robotX == game.goalX && game.robotY == game.goalY) endGame(GameResult::SUCCESS);
  else sendState();
}

void pressButton() {
  if (!game.handConnected || game.state != GameState::WAIT_READY) return;
  game.state = GameState::RUNNING;
  lastTick = millis();
  wsSendEvent("PLAYER_READY");
  sendState();
}

/* A card was read (or typed on Serial). Cards count only in IDLE (protocol §2). */
void scanCard(const char *uid) {
  if (game.state != GameState::IDLE) return;
  for (const Card &c : CARDS) {
    if (!strcmp(c.uid, uid)) {
      if (!strcmp(game.playerId, uid)) return;         // same card held still: nothing new
      strlcpy(game.playerId, c.uid, sizeof(game.playerId));
      strlcpy(game.playerName, c.name, sizeof(game.playerName));
      lastUnknownCard[0] = 0;
      Serial.printf("[RFID] player %s identified (%s)\n", c.name, uid);
      wsSendEvent("PLAYER_IDENTIFIED");
      sendState();
#if DEBUG_MODE
      if (perfCardUidUs) PERF_RECORD_SINCE(PERF_NFC_UID_TO_IDENTIFIED, perfCardUidUs);   // real PN532 reads only
#endif
      return;
    }
  }
  if (!strcmp(lastUnknownCard, uid)) return;           // report an unknown card once, not every poll
  strlcpy(lastUnknownCard, uid, sizeof(lastUnknownCard));
  Serial.printf("[RFID] unknown card %s  (add it to CARDS to register it)\n", uid);
  wsSendEvent("CARD_UNKNOWN", "cardId", uid);
  screenDirty = true;
}

/* Nour's PN532 read, made non-blocking for the website: a short timeout, every
 * 0.3 s, only while IDLE. UID as uppercase hex without spaces (protocol §3). */
void rfidLoop() {
  if (!nfcOk || game.state != GameState::IDLE || millis() - lastRfidPoll < RFID_POLL_MS) return;
  lastRfidPoll = millis();
  uint8_t uid[7];
  uint8_t len = 0;
#if DEBUG_MODE
  const int64_t t0 = perfNowUs();
  const bool found = nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &len, RFID_TIMEOUT_MS) && len > 0 && len <= 7;
  perfRecordSince(found ? PERF_NFC_READ_CARD : PERF_NFC_POLL_EMPTY, t0);
  if (!found) return;
  perfCardUidUs = perfNowUs();
#else
  if (!nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &len, RFID_TIMEOUT_MS) || len == 0 || len > 7) return;
#endif
  char text[16];
  for (uint8_t i = 0; i < len; i++) snprintf(text + 2 * i, 3, "%02X", uid[i]);
  scanCard(text);
#if DEBUG_MODE
  perfCardUidUs = 0;
#endif
}

/* ---------- Serial keys (until the hand module is connected) ---------- */
void handleKey(char k) {
#if DEBUG_MODE
  // Console response to a game input: key read here -> game updated and `state`
  // queued. Recorded only when the input really produced a `state`.
  if (k == 'w' || k == 'a' || k == 's' || k == 'd' || k == 'b') {
    const int64_t t0 = perfNowUs();
    const uint32_t sendsBefore = perfStateSends;
    if (k == 'b') pressButton();
    else tilt(k == 'w' ? Tilt::UP : k == 'a' ? Tilt::LEFT : k == 's' ? Tilt::DOWN : Tilt::RIGHT);
    if (perfStateSends != sendsBefore) perfRecordSince(PERF_INPUT_SERIAL_TO_STATE, t0);
    return;
  }
  if (k == 'p') { perfReport(); espNowPerfReport(); return; }
  if (k == 'x') { perfReset(); espNowPerfReset(); return; }
#endif
  switch (k) {
    case 'c': scanCard("04A1B2C3"); break;
    case 'v': scanCard("04D5E6F7"); break;
    case 'w': tilt(Tilt::UP); break;
    case 'a': tilt(Tilt::LEFT); break;
    case 's': tilt(Tilt::DOWN); break;
    case 'd': tilt(Tilt::RIGHT); break;
    case 'b': pressButton(); break;
    case 'h':
      game.handConnected = !game.handConnected;
      if (!game.handConnected) game.tilt = Tilt::NONE;
      wsSendEvent(game.handConnected ? "HAND_CONNECTED" : "HAND_DISCONNECTED");
      sendState();
      break;
    case 'i':
      Serial.printf("[STATUS] %s | player %s | session %s | %us left | robot (%u,%u) | moves %u | browsers %u | NFC %s | Firebase %s | queued %u | heap %u (min %u)\n",
                    gameStateName(game.state), game.playerName[0] ? game.playerName : "-",
                    game.sessionId[0] ? game.sessionId : "-", game.timeLeft, game.robotX, game.robotY, game.moves,
                    (unsigned)wsClientCount(), nfcOk ? "OK" : "missing", firebaseStatusText(), resultsPendingCount(),
                    (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap());
      break;
    default: break;
  }
}

void onResultSaved(const char *id) {
  if (!strcmp(id, game.sessionId)) game.resultSaved = SaveStatus::SAVED;
  wsSendEvent("RESULT_SAVED", "sessionId", id);
  sendState();
}

void setup() {
#if DEBUG_MODE
  Serial.setTxBufferSize(2048);                        // printing measurements must not block loop()
#endif
  Serial.begin(115200);
  delay(300);
  Serial.println();
  Serial.println("=== Escape Box · Console (Task 8 merge) ===");

  // Display (Nour) and its touch chip, both on hardware SPI.
  touch.begin(TOUCH_CS);                               // keeps T_CS high between reads
  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
  SPI.begin(TFT_SCLK, TFT_MISO, TFT_MOSI);
  tft.begin(10000000);
  tft.setRotation(TFT_ROTATION);
  tft.fillScreen(ILI9341_BLACK);
  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(20, 100);
  tft.print("Starting...");

  // Card reader (Nour). Missing reader = warning, not a halt: the website and
  // the cloud keep working, and Serial c/v still identify a test player.
  Wire.begin(NFC_SDA_PIN, NFC_SCL_PIN);
  Wire.setClock(RFID_I2C_HZ);
  nfcOk = nfc.begin() && nfc.getFirmwareVersion() != 0;
  if (nfcOk) {
    nfc.SAMConfig();
    Serial.println("[RFID] PN532 detected");
  } else {
    Serial.println("[RFID] WARNING: PN532 not found (check wiring/DIP switch). Serial c/v still work.");
  }

  prefs.begin("console", false);                       // the real session counter (§8)
  game.timeLimit = TIME_LIMIT;
  game.mazeSize = N;
  game.goalX = N - 1; game.goalY = N - 1;
  game.handConnected = true;                           // TODO (Jawad): from the ESP-NOW link
  game.firebaseConnected = false;
  resetLiveFields();

#if DEBUG_MODE
  WiFi.onEvent(perfOnWiFiEvent);
  perfWifiBeginUs = perfNowUs();
#endif
  adminBegin();
  wifiManagerBegin();                                  // non-blocking: saved network (NVS) in the background
  startWebServer();
  startWebSocket();
  startWifiSettingsWeb();                              // /api/wifi/* for /settings.html (admin PIN)
  wifiUi.begin(tft, touch, TFT_ROTATION);
  startFirebase();
  resultsOnSaved(onResultSaved);
#if DEBUG_MODE
  espNowPerfBeginResponder();                          // answers EspNowPerfTest pings (developer only)
  Serial.println("[PERF] DEBUG_MODE on: measurements print here. Keys: p = report, x = reset");
#endif
  Serial.println("Serial keys: w a s d = tilt, b = button, h = hand link, c/v = test cards, i = status");
}

void loop() {
#if DEBUG_MODE
  const int64_t loopStartUs = perfNowUs();
#endif
  // A reconnect attempt scans every channel and would cut the hand module's
  // ESP-NOW link, so automatic reconnects wait while a game is being played.
  const bool gameActive = game.state == GameState::RUNNING || game.state == GameState::WAIT_READY;
  wifiSetQuiet(gameActive);
  wifiManagerLoop();
  webServerLoop();
  firebaseLoop();
  resultsLoop();
  if (firebaseConnected() != game.firebaseConnected) {   // protocol §6 (b)
    game.firebaseConnected = firebaseConnected();
#if DEBUG_MODE
    if (!game.firebaseConnected && perfFirebaseWasUp) PERF_START(PERF_FB_RECONNECT);
    if (game.firebaseConnected) { perfFirebaseWasUp = true; PERF_STOP(PERF_FB_RECONNECT); }
#endif
    sendState();
  }

  WsCommand c;
  while (wsNextCommand(c, game)) handleCommand(c);
  while (Serial.available()) handleKey((char)Serial.read());
  rfidLoop();

  const uint32_t now = millis();
  if (game.state == GameState::RUNNING && now - lastTick >= 1000) {   // game clock
    lastTick += 1000;
    if (game.timeLeft > 0) game.timeLeft--;
    if (game.timeLeft == 0) endGame(GameResult::TIMEOUT);
  }
  if (game.tilt != Tilt::NONE && millis() - tiltSince >= TILT_HOLD_MS) game.tilt = Tilt::NONE;

  // Wi-Fi settings (administrators): they own the screen while open.
  if (wifiUi.active()) {
    if (wifiUi.loop(gameActive)) screenDirty = true;       // closed: redraw the game screen
  } else if (!gameActive) {
    if (wifiUi.longPressed()) wifiUi.open(false);          // anyone can ask; the admin PIN decides
    else if (bootButtonHeld()) wifiUi.open(true);          // physical setup mode
  }

  if (wifiUi.active()) { /* the settings screens are drawn by wifiUi */ }
  else if (screenDirty || screenKey() != shownKey) drawScreen();
  else if (game.state != GameState::IDLE && game.state != GameState::ENDED && game.timeLeft != shownTimeLeft) drawTimer();

  webSocketLoop(game);
#if DEBUG_MODE
  perfRecordSince(PERF_LOOP_ITERATION, loopStartUs);
  perfLoop();                                          // prints new samples, outside every measured interval
#endif
}
