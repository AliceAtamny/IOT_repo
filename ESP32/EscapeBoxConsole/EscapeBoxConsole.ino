/* =====================================================================
 * EscapeBoxConsole.ino · Group 6 · the console firmware
 *
 * PRODUCTION BUILD: ESCAPE_CLOUD (default). The website runs on Firebase
 * Hosting and works whenever the console is online; it sends commands through
 * the Realtime Database (cloud_commands.h). Firebase rules decide who may write
 * a command (facilitator or admin sign-in) and the console checks each one
 * again (admin_auth.h). The console has no open listener on the network.
 * Alternative: ESCAPE_GATEWAY (website through the laptop gateway, backend/).
 * Offline: an access point + a code shown only on this screen (offline_mode.h).
 * Provisioning over USB: tools/provision_device.py. See
 * Documentation/admin_management.md.
 *
 * Hardware: ILI9341 + XPT2046 touch, Seeed PN532 on I2C (Nour), hand unit over
 * ESP-NOW (Jawad: HandReceiver), dashboard + cloud (Alice).
 * BEFORE COMPILING (from the repo root):  python3 tools/build_website.py
 * Tools -> Partition Scheme -> "Minimal SPIFFS (1.9MB APP with OTA)".
 * ===================================================================== */
#if !defined(ESCAPE_GATEWAY) && !defined(ESCAPE_CLOUD)
#define ESCAPE_CLOUD 1                       // website on Firebase Hosting (set ESCAPE_GATEWAY instead for the laptop gateway)
#endif
/* ---------- DEVELOPER PERFORMANCE MEASUREMENTS (mentor feedback) ----------
 * 1 = measure real response times and print them to the Serial Monitor only
 *     (keys: p = report, x = reset). Nothing changes on the display, the
 *     website or the WebSocket protocol. See Documentation/performance_measurement.md
 * 0 = normal build: all measurement code compiles away.
 * Also settable without editing: arduino-cli ... --build-property
 * "compiler.cpp.extra_flags=-DDEBUG_MODE=1" (tools/compile_firmware.sh).    */
#ifndef DEBUG_MODE
#define DEBUG_MODE 0
#endif
#if DEBUG_MODE
#pragma message "DEBUG_MODE build: developer timings on (Serial only)"
#endif

#define WS_LINK_LOG 1

#include <SPI.h>
#include <Wire.h>
#include <Preferences.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#define NFC_INTERFACE_I2C
#include <PN532_I2C.h>
#include <PN532.h>

#include "console_pins.h"
#include "wifi_manager.h"
#include "ws_link.h"
#include "firebase_link.h"
#include "game_results.h"
#include "perf_metrics.h"
#include "espnow_perf.h"
#include "admin_auth.h"
#include "touch_xpt2046.h"
#include "wifi_settings_ui.h"
#include "offline_screen.h"
#include "wifi_settings_web.h"
#include "HandReceiver.h"                   // Jawad's hand unit receiver (ESP-NOW)
#include "hand_pause.h"                     // lost hand link -> auto-pause, WAIT_READY to continue
#if __has_include("build_info.h")
#include "build_info.h"                     // commit of this build (tools/build_website.py)
#else
#define BUILD_COMMIT "unknown (run tools/build_website.py)"
#endif

#if !defined(ESCAPE_GATEWAY) && !defined(ESCAPE_CLOUD)
#error "EscapeBoxConsole must be built with ESCAPE_CLOUD or ESCAPE_GATEWAY (authenticated modes only)."
#endif
#if defined(ESCAPE_GATEWAY) && defined(ESCAPE_CLOUD)
#error "Choose one: ESCAPE_CLOUD or ESCAPE_GATEWAY."
#endif

/* Serial test keys that move the robot, press the hand button or fake the
 * hand link. Off in production: anyone with a USB cable could play. */
#ifndef CONSOLE_SERIAL_TEST_KEYS
#define CONSOLE_SERIAL_TEST_KEYS DEBUG_MODE
#endif

HandReceiver hand;

#ifndef TFT_ROTATION
#define TFT_ROTATION 0                      // portrait. Use 2 if the picture is upside down.
#endif
const uint32_t RFID_I2C_HZ = 100000;        // pins: console_pins.h (NFC_SDA, NFC_SCL)
const uint8_t RFID_I2C_ADDR = 0x24;

uint32_t identifiedVersion = 0;

/* The maze of the next or current game (maze.h). A new random, always
 * solvable maze is made at start-up, for every difficulty change and on RESET.
 * The `state` message carries it ("maze"), so the website draws the same one. */
maze::Maze currentMaze;
bool levelChosen = false;                   // the facilitator picked the level: a login keeps it
const uint32_t TILT_HOLD_MS = 350;
const uint32_t RFID_POLL_MS = 50;           // ask the reader "card found?" every 50 ms, only in IDLE
const uint32_t RFID_REARM_MS = 2000;        // start the search again if nothing was found for 2 s

Adafruit_ILI9341 tft(TFT_CS, TFT_DC, TFT_RST);
PN532_I2C pn532_i2c(Wire);
PN532 nfc(pn532_i2c);
bool nfcOk = false;
TouchXpt2046 touch;                         // XPT2046 on the display PCB (T_CS = TOUCH_CS)
WifiSettingsUi wifiUi;
OfflineScreen offlineScreen;                // offline access details (BOOT button while offline)                      // Wi-Fi settings screens (administrators)
const uint8_t BOOT_BUTTON_PIN = 0;          // the DevKit's BOOT button: hold 3 s = physical setup mode
const uint32_t SETUP_HOLD_MS = 3000;
uint32_t bootHeldSince = 0;

ConsoleState game;
Preferences prefs;
uint32_t lastTick = 0, tiltSince = 0;
uint32_t lastRfidPoll = 0, rfidArmedAt = 0;
bool rfidArmed = false;                     // the PN532 is searching for a card
uint8_t rfidFails = 0;                      // commands in a row the reader did not accept
uint16_t pauses = 0;
/* Hand unit link (protocol §4): a running game pauses by itself when the link is
 * lost, and continues only through WAIT_READY: link back + a NEW button press. */
HandPause<GameState> handPause;             // rules: hand_pause.h (PC-tested)
char lastEndedId[SESSION_ID_SIZE] = "";     // session ID of the last finished game (shown after RESET)
GameResult lastEndedResult = GameResult::NONE;
char lastUnknownCard[24] = "";
/* Before a game the player chooses how to log in: chip or username + password. */
enum class LoginView : uint8_t { CHOICE, CHIP };
const LoginView FIRST_LOGIN_VIEW = LoginView::CHOICE;
LoginView loginView = FIRST_LOGIN_VIEW;
bool manualLogin = false;                   // identified with a password: chips are ignored until Change player / Reset
uint32_t unknownSeenAt = 0;                 // last read of a chip that is not a player
const char *loginNote = "";                 // one line under the two buttons
const ui::Rect BTN_CHIP{20, 92, 200, 74}, BTN_MANUAL{20, 178, 200, 74},
               BTN_BACK{60, 262, 120, 36}, BTN_CHANGE{40, 278, 160, 26};   // portrait
bool screenDirty = true;                    // redraw the whole screen
uint32_t shownKey = 0;                      // what the full screen shows; redraw only when it changes
uint32_t shownLinks = 0;                    // what the bottom line shows
uint16_t shownTimeLeft = 0xFFFF;            // during a game only the parts that changed are redrawn:
uint16_t shownMoves = 0, shownHits = 0;     //   timer, counters, and the two cells of a move
uint8_t shownX = 0, shownY = 0;

#if DEBUG_MODE
/* Measurement helpers (DEBUG_MODE only). All times: this console's clock, µs. */
uint32_t perfStateSends = 0;                // counts sendState(): tells whether an input produced a `state`
int64_t perfCardUidUs = 0;                  // when the PN532 returned the UID being handled now
bool perfFirebaseWasUp = false;             // fb.reconnect_outage counts only after a first connection
int64_t perfTftInputUs = 0;                 // ESP-NOW arrival of the move the TFT has not drawn yet
/* The input changed the game: the next cloud state write carries it (cloud.input->state_saved). */
inline void perfCloudInput(int64_t us) {
#ifdef ESCAPE_CLOUD
  cloud::perfMarkInput(us);
#else
  (void)us;
#endif
}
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
    case Tilt::UP:    return currentMaze.wall(x, y, maze::UP);
    case Tilt::DOWN:  return currentMaze.wall(x, y, maze::DOWN);
    case Tilt::LEFT:  return currentMaze.wall(x, y, maze::LEFT);
    case Tilt::RIGHT: return currentMaze.wall(x, y, maze::RIGHT);
    default: return true;
  }
}

/* Game time of a level: the administrator's game timers (gameSettings,
 * defaults 10 / 8 / 6 minutes for Easy / Medium / Hard). */
uint16_t levelSeconds(uint8_t level) {
  return players::settings.seconds[maze::validLevel(level) ? level - 1 : 0];
}

/* Time of the next game: chosen on the website (SET_TIME), or the level's usual time.
 * A chosen time stays when the level or the player changes; RESET clears it. */
uint16_t chosenTime = 0;                    // seconds, 0 = not chosen
uint16_t nextGameSeconds() { return chosenTime ? chosenTime : levelSeconds(game.level); }

/* A new random maze for `level` (only while no game is running). */
void newMaze(uint8_t level) {
  if (!maze::validLevel(level)) level = 1;
  const uint8_t n = maze::sizeForLevel(level);
  maze::generate(currentMaze, n, [] { return esp_random(); });
  maze::encode(currentMaze, game.maze);
  game.level = level;
  game.mazeSize = n;
  game.goalX = n - 1; game.goalY = n - 1;
  game.timeLimit = game.timeLeft = nextGameSeconds();  // game.level is set above
  Serial.printf("[GAME] level %u (%s): new %ux%u maze, %u s, shortest path %d moves\n", (unsigned)level,
                maze::levelName(level), (unsigned)n, (unsigned)n, (unsigned)game.timeLimit, maze::shortestPath(currentMaze));
}

/* ---------- TFT (portrait 240 x 320; same game and maze as the website) ---------- */
#define C_BG       tft.color565(53,24,46)
#define C_HEADER   tft.color565(167,46,104)
#define C_PANEL    tft.color565(121,56,99)
#define C_SOFT     tft.color565(251,207,232)
#define C_PATH     tft.color565(252,231,243)
#define C_ACCENT   tft.color565(233,30,121)
#define C_GOAL     tft.color565(167,243,208)
#define C_WALL     tft.color565(110,48,88)
const int TFT_W = 240, MAZE_AREA = 200, MAZE_TOP = 80;   // the maze fits in 200 x 200 under the panels
int MAZE_CELL = 28, MAZE_X = 22, MAZE_Y = 82;            // set by mazeLayout() for the maze size
/* 3x3 -> 66 px cells, 5x5 -> 40 px, 7x7 -> 28 px, centered. */
void mazeLayout() {
  MAZE_CELL = MAZE_AREA / game.mazeSize;
  MAZE_X = (TFT_W - MAZE_CELL * game.mazeSize) / 2;
  MAZE_Y = MAZE_TOP + (MAZE_AREA - MAZE_CELL * game.mazeSize) / 2;
}

void centered(const char *text, int y, uint8_t size, uint16_t color) {
  int16_t bx, by;
  uint16_t bw, bh;
  do {
    tft.setTextSize(size);
    tft.getTextBounds(text, 0, y, &bx, &by, &bw, &bh);
    if (bw <= tft.width() - 8 || size == 1) break;
    --size;
  } while (true);
  tft.setTextColor(color);
  tft.setCursor(bw < tft.width() ? (tft.width() - bw) / 2 : 2, y);
  tft.print(text);
}

void drawTimer() {
  char timeText[8];
  snprintf(timeText, sizeof(timeText), "%02u:%02u", game.timeLeft / 60, game.timeLeft % 60);
  tft.fillRect(9, 57, 98, 17, C_PANEL);
  tft.setTextColor(game.timeLeft <= 30 ? ILI9341_RED : ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(13, 57); tft.print(timeText);
  shownTimeLeft = game.timeLeft;
}

void drawStats() {
  tft.fillRect(124, 57, 108, 17, C_PANEL);
  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(126, 57);
  tft.printf("%u / %u", (unsigned)game.moves, (unsigned)game.wallHits);
  shownMoves = game.moves;
  shownHits = game.wallHits;
}

/* One maze cell: floor, reactor, robot and the cell's walls, from the SAME
 * maze that wallAt() uses. Everything stays inside the cell, so a move
 * redraws two cells and not the whole screen. */
void drawCell(uint8_t x, uint8_t y) {
  const int c = MAZE_CELL, px = MAZE_X + x * c, py = MAZE_Y + y * c;
  const int w = c >= 26 ? 3 : 2;                       // wall thickness
  tft.fillRect(px, py, c, c, C_PATH);
  if (x == game.goalX && y == game.goalY) {            // reactor with a flag, scaled to the cell
    const int in = c * 7 / 40;
    tft.fillRoundRect(px + in, py + in, c - 2 * in, c - 2 * in, 3, C_GOAL);
    tft.drawLine(px + c * 13 / 40, py + c * 30 / 40, px + c * 13 / 40, py + c * 10 / 40, C_WALL);
    tft.fillTriangle(px + c * 13 / 40, py + c * 10 / 40, px + c * 31 / 40, py + c * 17 / 40,
                     px + c * 13 / 40, py + c * 23 / 40, C_WALL);
  }
  if (x == game.robotX && y == game.robotY) {          // robot, scaled to the cell
    const int cx = px + c / 2, cy = py + c / 2, eye = c >= 60 ? 4 : c >= 36 ? 3 : 2;
    tft.fillCircle(cx, cy, c * 13 / 40, C_ACCENT);
    tft.fillRoundRect(cx - c * 9 / 40, cy - c * 7 / 40, c * 18 / 40, c * 14 / 40, 2, ILI9341_WHITE);
    tft.fillCircle(cx - c / 10, cy - c / 40, eye, C_BG);
    tft.fillCircle(cx + c / 10, cy - c / 40, eye, C_BG);
  }
  tft.fillRect(px, py, w, w, C_WALL);                  // corner post
  if (wallAt(x, y, Tilt::UP)) tft.fillRect(px, py, c, w, C_WALL);
  if (wallAt(x, y, Tilt::LEFT)) tft.fillRect(px, py, w, c, C_WALL);
  if (x == game.mazeSize - 1) tft.fillRect(px + c - w, py, w, c, C_WALL);   // outer walls
  if (y == game.mazeSize - 1) tft.fillRect(px, py + c - w, c, w, C_WALL);
}

void drawMaze() {
  mazeLayout();
  for (uint8_t y = 0; y < game.mazeSize; y++) for (uint8_t x = 0; x < game.mazeSize; x++) drawCell(x, y);
  shownX = game.robotX;
  shownY = game.robotY;
}

/* Bottom line: address and cloud (helps the facilitator during setup). */
uint32_t linksKey() {
  if (offlineActive()) return 2u + offlineDashboards();
  return isWiFiConnected() ? (uint32_t)WiFi.localIP() ^ (firebaseConnected() ? 1u : 0u) : 0;
}
void drawLinks() {
  shownLinks = linksKey();
  char text[52];
  if (offlineActive()) {
    snprintf(text, sizeof(text), "OFFLINE - local access: hold BOOT (%u)", offlineDashboards());
  } else if (isWiFiConnected()) {
#ifdef ESCAPE_CLOUD
    snprintf(text, sizeof(text), "Website %s", firebaseConnected() ? "online" : "connecting...");
#else
    snprintf(text, sizeof(text), "%s  Cloud %s", ADMIN_HOST, firebaseConnected() ? "OK" : "offline");
#endif
  } else {
    snprintf(text, sizeof(text), "WiFi not connected");
  }
  tft.fillRect(0, 308, TFT_W, 12, C_BG);
  centered(text, 310, 1, C_SOFT);
}

void loginButton(const ui::Rect &r, const char *label, const char *hint = "") {
  tft.fillRoundRect(r.x, r.y, r.w, r.h, 8, C_PANEL);
  tft.drawRoundRect(r.x, r.y, r.w, r.h, 8, C_SOFT);
  if (!*hint) { ui::textCenter(tft, r, label, r.h > 30 ? 2 : 1, ILI9341_WHITE); return; }
  ui::textCenter(tft, {r.x, (int16_t)(r.y + 8), r.w, 34}, label, 3, ILI9341_WHITE);
  ui::textCenter(tft, {r.x, (int16_t)(r.y + 46), r.w, 18}, hint, 1, C_SOFT);
}

void drawScreen() {
  screenDirty = false;
  shownKey = screenKey();
  tft.fillScreen(C_BG);
  tft.fillRect(0, 0, tft.width(), 38, C_HEADER);
  centered("ESCAPE BOX", 9, 3, ILI9341_WHITE);

  if (game.state == GameState::IDLE) {
    char lv[40];                                       // difficulty chosen on the website
    snprintf(lv, sizeof(lv), "Level %u %s - %ux%u - %02u:%02u", (unsigned)game.level, maze::levelName(game.level),
             (unsigned)game.mazeSize, (unsigned)game.mazeSize, game.timeLimit / 60, game.timeLimit % 60);
    centered(lv, 44, 1, C_GOAL);
    if (game.playerId[0]) {
      tft.drawCircle(120, 94, 26, C_GOAL);
      tft.drawLine(106,94,117,105,C_GOAL);
      tft.drawLine(117,105,135,82,C_GOAL);
      centered("Welcome", 145, 3, ILI9341_WHITE);
      centered(game.playerName, 179, strlen(game.playerName)>10 ? 2 : 4, C_SOFT);
      centered("Press Start", 236, 2, ILI9341_WHITE);
      centered("on the website", 256, 2, ILI9341_WHITE);
      loginButton(BTN_CHANGE, "Change player");
    } else if (loginView == LoginView::CHOICE) {
      centered("How do you log in?", 58, 2, ILI9341_WHITE);
      loginButton(BTN_CHIP, "Chip", "Hold it near the reader");
      loginButton(BTN_MANUAL, "Password", "Username and password");
      centered(loginNote, 272, 1, ILI9341_YELLOW);
    } else {
      if (FIRST_LOGIN_VIEW == LoginView::CHOICE) {
        loginButton(BTN_BACK, "");
        ui::backLabel(tft, BTN_BACK, ILI9341_WHITE);
      }
      centered(nfcOk ? "Scan your card" : "NFC ERROR", 112, 3, C_SOFT);
      if (lastUnknownCard[0] && !strcmp(lastUnknownCard, players::unknown.card)) {
        centered("New chip", 160, 2, ILI9341_YELLOW);        // only the website can register it
        centered("Ask the facilitator to add you", 190, 1, ILI9341_WHITE);
      } else if (lastUnknownCard[0]) {
        centered(players::cache.conflict ? "Sync conflict" : "Card not active", 160, 2, ILI9341_YELLOW);
        centered("Ask an administrator", 190, 1, ILI9341_WHITE);
      } else {
        centered(nfcOk ? "Waiting for player" : "Check reader / send N", 165, 2, ILI9341_WHITE);
      }
    }
  } else if (game.state == GameState::ENDED) {
    centered(game.result == GameResult::SUCCESS ? "SUCCESS!" : "TIME UP", 85, 3,
             game.result == GameResult::SUCCESS ? C_GOAL : ILI9341_YELLOW);
    centered(game.playerName, 123, 2, C_SOFT);
    char stats[48];
    snprintf(stats,sizeof(stats),"Time: %u sec", (unsigned)(game.timeLimit-game.timeLeft));
    centered(stats, 168, 2, ILI9341_WHITE);
    snprintf(stats,sizeof(stats),"Steps: %u", (unsigned)game.moves);
    centered(stats, 199, 2, ILI9341_WHITE);
    snprintf(stats,sizeof(stats),"Wall hits: %u", (unsigned)game.wallHits);
    centered(stats, 230, 2, ILI9341_WHITE);
    snprintf(stats, sizeof(stats), "%s %s", game.sessionId,
             game.resultSaved == SaveStatus::SAVED ? "saved to the cloud" : "waiting for upload");
    centered(stats, 264, 1, C_SOFT);
  } else {
    tft.fillRoundRect(5, 42, 110, 34, 5, C_PANEL);
    tft.fillRoundRect(120,42,115,34,5,C_PANEL);
    tft.setTextSize(1); tft.setTextColor(C_SOFT);
    tft.setCursor(13,46); tft.print("TIME LEFT");
    tft.setCursor(126,46); tft.print("STEPS / HITS");
    drawStats();
    drawTimer();
    drawMaze();
    if (!game.handConnected) {                         // lost hand link: the game waits (auto-paused)
      centered("HAND UNIT LOST", 281, 2, ILI9341_RED);
      centered(game.state == GameState::WAIT_READY ? "Reconnect it, then press its button"
                                                     : "Game paused - reconnect the hand unit", 300, 1, ILI9341_YELLOW);
    } else if (game.state == GameState::WAIT_READY) {         // protocol §2 RESUME text
      centered("Press the button", 283, 2, ILI9341_YELLOW);
      centered("on the hand module when ready", 300, 1, ILI9341_YELLOW);
    } else if (game.state == GameState::PAUSED) {
      centered("PAUSED", 285, 2, ILI9341_YELLOW);
    } else {
      centered("Guide the robot", 285, 2, C_SOFT);
    }
  }
  drawLinks();
}

/* Call every loop(): a full redraw (~0.3 s) only for a new screen, otherwise
 * just what changed, so the website and the game keep running smoothly. */
void displayLoop() {
  if (screenDirty || screenKey() != shownKey) {
#if DEBUG_MODE
    const int64_t t0 = perfNowUs();
    drawScreen();
    perfRecordSince(PERF_TFT_FULL_REDRAW, t0);
    perfTftInputUs = 0;                                // a whole new screen, not a robot move
#else
    drawScreen();
#endif
    return;
  }
  if (linksKey() != shownLinks) drawLinks();
  if (game.state == GameState::IDLE || game.state == GameState::ENDED) return;
  if (game.robotX != shownX || game.robotY != shownY) {
    const uint8_t oldX = shownX, oldY = shownY;
    shownX = game.robotX;
    shownY = game.robotY;
#if DEBUG_MODE
    const int64_t t0 = perfNowUs();
#endif
    drawCell(oldX, oldY);
    drawCell(shownX, shownY);
#if DEBUG_MODE
    perfRecordSince(PERF_TFT_MOVE_REDRAW, t0);
    if (perfTftInputUs) { perfRecordSince(PERF_INPUT_ESPNOW_TO_TFT, perfTftInputUs); perfTftInputUs = 0; }
#endif
  }
  if (game.moves != shownMoves || game.wallHits != shownHits) drawStats();
  if (game.timeLeft != shownTimeLeft) drawTimer();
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

/* Real hand-unit packets, next to the 'p' report (DEBUG_MODE): loss is counted from
 * the sequence numbers the hand unit puts in every message (HandLinkTracker). */
void handPerfReport() {
#if DEBUG_MODE
  const HandRxStats &h = hand.tracker().stats();
  perfLossLine("hand.packets(link_up)", h.received, h.missingWhileUp);
  perfLossLine("hand.packets(all)", h.received, h.missing);
  Serial.printf("[PERF] hand link: duplicates dropped %lu, link losses %lu, reconnects %lu, queue overflow %lu, "
                "rssi last %d dBm worst %d dBm\n", (unsigned long)h.duplicates, (unsigned long)h.linkLosses,
                (unsigned long)h.reconnects, (unsigned long)h.queueOverflow, hand.lastRssi(), hand.worstRssi());
#endif
}

/* The hand unit must send on the console's exact Wi-Fi channel. On a nearby
 * channel some messages still get through, so the link looks up but moves are lost. */
void handChannelCheck() {
  static uint32_t lastCheck = 0, lastWarn = 0;
  if (millis() - lastCheck < 2000) return;
  lastCheck = millis();
  if (!hand.connected()) return;
  const uint8_t theirs = hand.tracker().last().channel, ours = hand.channel();
  if (theirs && ours && theirs != ours && millis() - lastWarn > 10000) {
    lastWarn = millis();
    Serial.printf("[hand] WARNING: the hand unit sends on channel %u, the console is on channel %u. "
                  "Restart the hand unit so it searches again.\n", theirs, ours);
  }
}

void sendState() {
#if DEBUG_MODE
  perfStateSends++;
#endif
  wsSendState(game);
}

/* What the full screen shows, except the parts displayLoop() updates alone. */
uint32_t screenKey() {
  uint32_t k = (uint32_t)game.state | ((uint32_t)nfcOk << 3) | ((uint32_t)loginView << 8);
  if (game.state == GameState::ENDED) k |= ((uint32_t)game.result << 4) | ((uint32_t)game.resultSaved << 6);
  if (game.state == GameState::IDLE) k = k * 31 + game.level * 4099u + game.timeLimit;
  else if (game.state != GameState::ENDED) k |= (uint32_t)game.handConnected << 12;   // "hand unit lost" text
  for (const char *p = game.playerId; *p; p++) k = k * 31 + *p;
  for (const char *p = lastUnknownCard; *p; p++) k = k * 31 + *p;
  return k;
}
void resetLiveFields() {
  game.timeLeft = game.timeLimit;
  game.robotX = 0; game.robotY = 0;
  game.moves = 0; game.wallHits = 0;
  game.tilt = Tilt::NONE;
}

/* Back to the first question: chip or username + password. */
void showLoginChoice(const char *note = "") {
  loginView = FIRST_LOGIN_VIEW;
  loginNote = note;
  manualLogin = false;
  lastUnknownCard[0] = 0;
  screenDirty = true;
}

/* ---------- commands from the website (protocol §2) ---------- */
void handleCommand(const WsCommand &c) {
  switch (c.cmd) {
    case WsCmd::START: {
      if (game.state != GameState::IDLE) { wsSendAck(c, WS_INVALID_STATE); return; }
      if (resultsQueueFull()) {                        // never lose a result: 5 are still waiting for upload
        Serial.println("[GAME] START refused: 5 results wait for upload. Connect the console to the internet.");
        wsSendAck(c, "RESULTS_QUEUE_FULL");
        return;
      }
      if (!game.playerId[0] || players::scan.token || identifiedVersion!=players::generation) { wsSendAck(c, WS_NO_PLAYER); return; }
      // Globally unique ID "S-<install>-<counter>" (session_id.h), saved in NVS
      // BEFORE the game begins (§8): resets, flash erasure and other consoles
      // can never produce an ID that is already in Firebase.
      if (!sessionIdNext(game.sessionId, sizeof(game.sessionId))) { wsSendAck(c,"SESSION_STORAGE"); return; }
      resetLiveFields();
      game.result = GameResult::NONE;
      game.resultSaved = SaveStatus::NONE;
      game.state = GameState::RUNNING;
      pauses = 0;
      handPause.clear();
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
    case WsCmd::LEVEL:                                 // difficulty of the next game: only before it starts
      if (game.state != GameState::IDLE) { wsSendAck(c, WS_INVALID_STATE); return; }
      if (!maze::validLevel(c.level)) { wsSendAck(c, "INVALID_LEVEL"); return; }
      newMaze(c.level);
      levelChosen = true;
      resetLiveFields();
      screenDirty = true;
      break;
    case WsCmd::SET_TIME:                              // optional: time of the next game only
      if (game.state != GameState::IDLE) { wsSendAck(c, WS_INVALID_STATE); return; }
      if (c.seconds < WS_TIME_MIN_S || c.seconds > WS_TIME_MAX_S) { wsSendAck(c, WS_INVALID_TIME); return; }
      chosenTime = game.timeLimit = game.timeLeft = c.seconds;
      break;
    case WsCmd::RESET:
      game.state = GameState::IDLE;
      handPause.clear();
      chosenTime = 0;
      newMaze(game.level);                             // same difficulty, a new maze
      levelChosen = false;
      game.playerId[0] = 0; game.playerName[0] = 0;
      showLoginChoice();
      resetLiveFields();
      if (lastEndedId[0]) {                            // keep showing the last finished game (§3)
        strlcpy(game.sessionId, lastEndedId, sizeof(game.sessionId));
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
  handPause.clear();
  game.result = r;
  game.tilt = Tilt::NONE;
  game.resultSaved = SaveStatus::PENDING;
  wsSendEvent(r == GameResult::SUCCESS ? "GOAL_REACHED" : "TIME_UP");
  strlcpy(lastEndedId, game.sessionId, sizeof(lastEndedId));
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
  rec.level = game.level;
  rec.endedAt = firebaseEpochMs();
  if (!resultsEnqueue(rec)) Serial.println("[GAME] WARNING: result not queued (see above)");
  Serial.printf("[GAME] %s ended: %s\n", game.sessionId, rec.success ? "SUCCESS" : "TIMEOUT");
  // TODO (Nour): success LEDs + sound here.
  sendState();
}

/* The hand unit's ESP-NOW link went down (no message for HAND_LINK_TIMEOUT_MS).
 * A running game pauses at once: the timer and the robot freeze, the website gets
 * HAND_DISCONNECTED + AUTO_PAUSED and a `state` with PAUSED, the TFT shows it. */
void handLinkLost() {
  PERF_START(PERF_HAND_RECONNECT);
  game.handConnected = false;
  game.tilt = Tilt::NONE;
  Serial.println("[hand] LINK LOST");
  wsSendEvent("HAND_DISCONNECTED");
  if (handPause.lost(game.state)) {                   // RUNNING -> PAUSED
    pauses++;
    Serial.println("[GAME] auto-paused: hand unit lost");
    wsSendEvent("AUTO_PAUSED");
  }
  screenDirty = true;
  sendState();
}
/* The link is back. An auto-paused game moves to WAIT_READY: the player confirms
 * with a NEW press of the hand-unit button (resends from before are ignored). */
void handLinkUp(uint32_t handUptime) {
  PERF_STOP(PERF_HAND_RECONNECT);
  game.handConnected = true;
  Serial.printf("[hand] LINK UP (hand on channel %u)\n", hand.tracker().last().channel);
  wsSendEvent("HAND_CONNECTED");
  if (handPause.up(game.state, hand.tracker().last().bootId, handUptime))   // auto-paused -> WAIT_READY
    Serial.println("[GAME] hand unit back: waiting for the player's button press");
  screenDirty = true;
  sendState();
}
/* A press from the hand unit counts only if it was made after the link came back. */
bool handPressFresh() {
  const HandMsg &m = hand.tracker().last();
  return handPause.pressFresh(m.bootId, m.uptimeMs);
}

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
  handPause.clear();
  lastTick = millis();
  wsSendEvent("PLAYER_READY");
  sendState();
}

/* A card was read. Cards count only in IDLE (protocol §2). */
void clearIdentification() {
  if (!game.playerId[0]) return;
  game.playerId[0]=game.playerName[0]=0;
  game.timeLeft=game.timeLimit=nextGameSeconds();
  sendState();
}
/* The player of the next game, from a chip or from a password login. */
void identifyPlayer(const players::Profile &p, bool manual) {
  identifiedVersion=players::generation;
  // The profile's difficulty is the default, unless the facilitator already chose one.
  if (!levelChosen && maze::validLevel(p.level) && p.level != game.level) newMaze(p.level);
  game.timeLimit=game.timeLeft=nextGameSeconds();
  strlcpy(game.playerId,p.id,sizeof(game.playerId));
  strlcpy(game.playerName,p.name,sizeof(game.playerName));
  lastUnknownCard[0] = 0;
  loginNote = "";
  manualLogin = manual;
  Serial.println(manual ? "[LOGIN] player identified by password" : "[RFID] player identified");
  wsSendEvent("PLAYER_IDENTIFIED");
  sendState();
}
/* The username and password of this profile were accepted. */
void loginPlayer(const char *id) {
  if (game.state != GameState::IDLE || players::scan.token) return;
  const int i = players::cache.dir.find(id);
  if (i < 0 || !players::cache.dir.rows[i].active || !players::storageOk || players::cache.conflict) {
    players::refresh();                                // e.g. a player created a moment ago
    showLoginChoice("Player list updating. Try again soon.");
    return;
  }
  identifyPlayer(players::cache.dir.rows[i], true);
}
/* Taps on the login buttons. The touch chip reports landscape positions
 * (touch_xpt2046.h); this screen is portrait. */
void loginTouch() {
  static uint32_t lastPoll = 0, downAt = 0;
  static uint8_t samples = 0;
  static int16_t lx = 0, ly = 0;
  if (millis() - lastPoll < 20) return;
  lastPoll = millis();
  int16_t x, y;
  if (touch.calibrated() ? touch.read(x, y) : touch.readRaw(x, y)) {
    if (!samples) downAt = millis();
    if (samples < 255) samples++;
    lx = x; ly = y;
    return;
  }
  const bool tap = samples >= 2 && millis() - downAt < 1500;   // longer = administrators' 3 s press
  samples = 0;
  if (!tap) return;
  if (!touch.calibrated()) { wifiUi.openCalibration(); return; }
  const int16_t px = 239 - ly, py = lx;
  if (game.playerId[0]) {
    if (BTN_CHANGE.contains(px, py)) { clearIdentification(); showLoginChoice(); }
  } else if (loginView == LoginView::CHIP) {
    if (FIRST_LOGIN_VIEW == LoginView::CHOICE && BTN_BACK.contains(px, py)) showLoginChoice();
  } else if (BTN_CHIP.contains(px, py)) loginView = LoginView::CHIP;
  else if (BTN_MANUAL.contains(px, py)) wifiUi.openPlayerLogin();
}
void scanCard(const char *uid) {
  if (game.state != GameState::IDLE || players::scan.token) return;
  if (wifiUi.playerLogin() || (manualLogin && game.playerId[0])) return;   // a chip never replaces a password login
  const auto *p=players::cache.dir.identify(uid);
  if (p && players::storageOk && !players::cache.conflict) {
      if (!strcmp(game.playerId,p->id)) return;
      identifyPlayer(*p, false);
#if DEBUG_MODE
      if (perfCardUidUs) PERF_RECORD_SINCE(PERF_NFC_UID_TO_IDENTIFIED, perfCardUidUs);   // real PN532 reads only
#endif
      return;
  }
  clearIdentification();
  loginView = LoginView::CHIP;                         // that screen shows the "Card not active" message
  unknownSeenAt = millis();
  if (!strcmp(lastUnknownCard, uid)) return;           // report an unknown card once, not every poll
  strlcpy(lastUnknownCard, uid, sizeof(lastUnknownCard));
#ifdef ESCAPE_CLOUD
  if (cloudOnline()) players::noteUnknown(uid);        // the website offers it to the signed-in staff
#endif
  Serial.println("[RFID] card unavailable");
  wsSendEvent("CARD_UNKNOWN");
  screenDirty = true;
}

/* Nour's PN532 read without waiting inside loop(). readPassiveTargetID() of the
 * Seeed library blocks for about 7 s when there is no card (its timeout starts a
 * second, slower wait), and the website shows "Disconnected" after 6 s of silence.
 * So: start the same search command, ask for the one-byte "ready" status every
 * 50 ms, and read the answer only when it is there. Cards count only in IDLE
 * (protocol §2). UID as uppercase hex without spaces (§3). */
void rfidLoop() {
  if (!nfcOk) return;
  if (game.state != GameState::IDLE) { rfidArmed = false; return; }   // a card shown during a game is dropped
  const uint32_t now = millis();
  if (now - lastRfidPoll < RFID_POLL_MS) return;
  lastRfidPoll = now;

  if (!rfidArmed || now - rfidArmedAt >= RFID_REARM_MS) {
    const uint8_t search[] = {PN532_COMMAND_INLISTPASSIVETARGET, 1, PN532_MIFARE_ISO14443A};
    rfidArmed = pn532_i2c.writeCommand(search, sizeof(search)) == 0;
    rfidArmedAt = now;
    if (rfidArmed) rfidFails = 0;
    else if (rfidFails < 255 && ++rfidFails == 40) Serial.println("[RFID] WARNING: the reader stopped answering. Check the wiring, then send N.");
    return;
  }
#if DEBUG_MODE
  const int64_t t0 = perfNowUs();
#endif
  if (Wire.requestFrom(RFID_I2C_ADDR, (size_t)1) != 1 || !(Wire.read() & 1)) {           // no card yet
    PERF_RECORD_SINCE(PERF_NFC_POLL_EMPTY, t0);
    return;
  }

  rfidArmed = false;                                   // search again on the next poll
  uint8_t r[32];   // [0] cards found, [1] card number, [2..3] SENS_RES, [4] SEL_RES, [5] UID length, [6..] UID
  const int16_t n = pn532_i2c.readResponse(r, sizeof(r), 20);
  if (n < 7 || r[0] != 1 || r[5] == 0 || r[5] > 10 || 6 + r[5] > n) return;
#if DEBUG_MODE
  perfRecordSince(PERF_NFC_READ_CARD, t0);
  perfCardUidUs = perfNowUs();
#endif
  char text[21];
  for (uint8_t i = 0; i < r[5]; i++) snprintf(text + 2 * i, 3, "%02X", r[6 + i]);
  if (!players::capture(text)) scanCard(text);
#if DEBUG_MODE
  perfCardUidUs = 0;
#endif
}

/* Nour's working PN532 start-up (setup, and Serial key N in IDLE). A missing
 * reader is a warning, not a halt: the website and the cloud keep working. */
void initNFC() {
  nfcOk = false;
  rfidArmed = false;
  rfidFails = 0;
  Wire.begin(NFC_SDA, NFC_SCL);
  Wire.setClock(RFID_I2C_HZ);
  nfc.begin();
  delay(150);
  Wire.beginTransmission(RFID_I2C_ADDR);
  Serial.printf("[RFID] I2C 0x24 status=%u (0=ACK)\n", (unsigned)Wire.endTransmission());
  uint32_t version = 0;
  for (int i = 1; i <= 5 && !version; i++) {
    Serial.printf("[RFID] PN532 firmware check %d/5\n", i);
    version = nfc.getFirmwareVersion();
    if (!version) delay(300);
  }
  if (!version) {
    Serial.println("[RFID] PN532 NOT FOUND. Check wiring/DIP switch; send N in IDLE to retry.");
    screenDirty = true;
    return;
  }
  Serial.printf("[RFID] PN532 FOUND: 0x%08lX\n", (unsigned long)version);
  bool ok = nfc.SAMConfig();
  if (!ok) { delay(150); ok = nfc.SAMConfig(); }
  Serial.println(ok ? "[RFID] SAMConfig OK" : "[RFID] SAMConfig not confirmed; card test enabled");
  nfcOk = true;
  lastUnknownCard[0] = 0;
  screenDirty = true;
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
    if (perfStateSends != sendsBefore) { perfRecordSince(PERF_INPUT_SERIAL_TO_STATE, t0); perfCloudInput(t0); }
    return;
  }
  if (k == 'p') { perfReport(); espNowPerfReport(); handPerfReport(); return; }
  if (k == 'x') { perfReset(); espNowPerfReset(); hand.tracker().resetStats(); return; }
#endif
  switch (k) {
#if CONSOLE_SERIAL_TEST_KEYS
    case 'w': tilt(Tilt::UP); break;
    case 'a': tilt(Tilt::LEFT); break;
    case 's': tilt(Tilt::DOWN); break;
    case 'd': tilt(Tilt::RIGHT); break;
    case 'b': pressButton(); break;
    case 'h':                                          // simulate a lost / restored hand link
      if (game.handConnected) { handLinkLost(); PERF_CANCEL(PERF_HAND_RECONNECT); }   // simulated: never measured
      else { handLinkUp(hand.tracker().last().uptimeMs); handPause.gate = false; }
      break;
#endif
    case 'H':
      hand.printStatus(millis());
      break;
    case 'n': case 'N':
      if (game.state == GameState::IDLE) initNFC();
      else Serial.println("[RFID] Reset to IDLE before retrying NFC.");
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

/* A different game already had this ID in Firebase (left untouched): the
 * result was re-filed under a new ID. Keep the screen and dashboards in step. */
void onResultRenamed(const char *oldId, const char *newId) {
  if (!strcmp(game.sessionId, oldId)) strlcpy(game.sessionId, newId, sizeof(game.sessionId));
  if (!strcmp(lastEndedId, oldId)) strlcpy(lastEndedId, newId, sizeof(lastEndedId));
  screenDirty = true;
  sendState();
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
  Serial.printf("=== Escape Box · Console · build %s ===\n", BUILD_COMMIT);

  // Display (Nour) and its touch chip, both on hardware SPI.
  touch.begin(TOUCH_CS);                               // keeps T_CS high between reads
  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
  SPI.begin(TFT_SCLK, TFT_MISO, TFT_MOSI);
  tft.begin(10000000);
  tft.setRotation(TFT_ROTATION);
  tft.setTextWrap(false);
  tft.fillScreen(ILI9341_BLACK);
  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(20, 100);
  tft.print("Starting...");

  if (!deviceSetup::begin()) {                         // never provisioned: one clear screen, not two texts on top of each other
    tft.fillScreen(C_BG);
    tft.fillRect(0, 0, tft.width(), 38, C_HEADER);
    centered("ESCAPE BOX", 9, 3, ILI9341_WHITE);
    centered("First setup needed", 70, 2, C_SOFT);
    centered("This console has no device", 110, 1, ILI9341_WHITE);
    centered("account or Wi-Fi yet.", 124, 1, ILI9341_WHITE);
    centered("1. Keep it connected by USB", 160, 1, C_GOAL);
    centered("2. On the computer run:", 180, 1, C_GOAL);
    centered("provision_device.py", 198, 2, ILI9341_WHITE);
    centered("3. Type the Wi-Fi name and password", 228, 1, C_GOAL);
    centered("Waiting for USB setup...", 270, 1, ILI9341_YELLOW);
    centered("Documentation/setup.md, section 5", 300, 1, C_SOFT);
    return;
  }
  initNFC();

  prefs.begin("console", false);                       // the real session counter (§8)
  newMaze(1);                                          // Easy until the website picks a level
  game.handConnected = false;                          // set by the ESP-NOW link (hand.takeLinkChange)
  game.firebaseConnected = false;
  resetLiveFields();

#if DEBUG_MODE
  WiFi.onEvent(perfOnWiFiEvent);
  perfWifiBeginUs = perfNowUs();
#endif
  players::begin(nfcOk);
  wifiManagerBegin();                                  // non-blocking: saved network (NVS) in the background
  wifiOnChannelChange([](uint8_t ch) {
    Serial.printf("[hand] console is now on Wi-Fi channel %u (the hand unit follows it)\n", ch);
  });
  hand.begin();                                        // ESP-NOW receiver, after Wi-Fi is started
  startWebSocket();
  wifiUi.begin(tft, touch, TFT_ROTATION);
#ifdef ESCAPE_CLOUD
  panel::reachable = [] { return cloudOnline(); };    // touchscreen Wi-Fi settings (cloud_panel.h)
  panel::gameFree = [] { return game.state == GameState::IDLE || game.state == GameState::ENDED; };
  panel::audit = cloudTouchAudit;
#endif
  offlineScreen.begin(tft, touch);
  resultsBegin();                                      // results saved before a reset / power cut (NVS)
  startFirebase();
  resultsOnSaved(onResultSaved);
  resultsOnRenamed(onResultRenamed);
#if DEBUG_MODE
  // One ESP-NOW receive callback per board: the hand receiver owns it and passes
  // every packet to the ping responder first (perf pings never reach the game).
  HandReceiver::setRawFilter(espNowPerfHandleRx);
  espNowPerfBeginResponder(false);                     // answers EspNowPerfTest pings (developer only)
  Serial.println("[PERF] DEBUG_MODE on: measurements print here. Keys: p = report, x = reset");
#endif
#if CONSOLE_SERIAL_TEST_KEYS
  Serial.println("Serial keys: w a s d = tilt, b = button, h = hand link, H = hand status, N = NFC retry, i = status");
#else
  Serial.println("Serial keys: H = hand status, N = NFC retry, i = status");
#endif
}

void loop() {
  if (!deviceSetup::ready) { deviceSetup::poll(); return; }
#if DEBUG_MODE
  const int64_t loopStartUs = perfNowUs();
#endif
  // A reconnect attempt scans every channel and would cut the hand module's
  // ESP-NOW link, so automatic reconnects wait while a game is being played.
  const bool gameActive = game.state == GameState::RUNNING || game.state == GameState::WAIT_READY;
  wifiSetQuiet(gameActive);
  wifiManagerLoop();
  // Firebase work (TLS connect, sign-in, uploads) can hold loop() for seconds,
  // so it runs only between games: the upload starts as soon as a game ENDs
  // and is retried every 5 s while idle. Gameplay itself never waits for it.
#ifdef ESCAPE_CLOUD
  firebaseLoop();                                      // website commands arrive through Firebase, also mid-game
  if (!gameActive) resultsLoop();
#else
  if (!gameActive) {
    firebaseLoop();
    resultsLoop();
  }
#endif
  if (firebaseConnected() != game.firebaseConnected) {   // protocol §6 (b)
    game.firebaseConnected = firebaseConnected();
#if DEBUG_MODE
    if (!game.firebaseConnected && perfFirebaseWasUp) PERF_START(PERF_FB_RECONNECT);
    if (game.firebaseConnected) { perfFirebaseWasUp = true; PERF_STOP(PERF_FB_RECONNECT); }
#endif
    sendState();
  }

  players::reader=nfcOk;
#ifdef ESCAPE_CLOUD
  offlineLoop(game, cloudOnline(), gameActive);         // local dashboard only while Firebase is unreachable
#else
  gatewayLoop(game);
  offlineLoop(game, gateway::open(), gameActive);       // local dashboard only while the gateway is unreachable
#endif
  if (!gameActive) players::sync();
  if (game.state==GameState::IDLE && (identifiedVersion!=players::generation || players::scan.token))
    clearIdentification();
  if (game.state==GameState::IDLE && game.timeLimit!=nextGameSeconds()) {   // admin changed the timers
    game.timeLimit=game.timeLeft=nextGameSeconds();
    sendState();
  }
  WsCommand c;
  while (wsNextCommand(c, game)) handleCommand(c);
  while (Serial.available()) {                         // JSON lines = USB Wi-Fi update (device_setup.h)
    const char k = (char)Serial.read();
    if (!deviceSetup::feed(k, game.state == GameState::IDLE || game.state == GameState::ENDED)) handleKey(k);
  }
  rfidLoop();

  // Hand unit (ESP-NOW) -> game (Jawad's integration)
  for (InputEvent e; (e = hand.poll(millis())) != InputEvent::None;) {
#if DEBUG_MODE
    const int64_t rxUs = hand.lastRxUs();              // radio callback time of this message
    const uint32_t sendsBefore = perfStateSends;
    const uint8_t beforeX = game.robotX, beforeY = game.robotY;
#endif
    if (e == InputEvent::NavUp) tilt(Tilt::UP);
    else if (e == InputEvent::NavDown) tilt(Tilt::DOWN);
    else if (e == InputEvent::NavLeft) tilt(Tilt::LEFT);
    else if (e == InputEvent::NavRight) tilt(Tilt::RIGHT);
    else if (e == InputEvent::Confirm) {
      if (handPressFresh()) pressButton();
      else Serial.println("[hand] press from before the reconnection ignored");
    }
#if DEBUG_MODE
    if (perfStateSends != sendsBefore) { perfRecordSince(PERF_INPUT_ESPNOW_TO_STATE, rxUs); perfCloudInput(rxUs); }
    if (game.robotX != beforeX || game.robotY != beforeY) perfTftInputUs = rxUs;
#endif
  }
  handChannelCheck();
  switch (hand.takeLinkChange()) {
    case HandLinkTracker::LinkChange::Connected: handLinkUp(hand.tracker().last().uptimeMs); break;
    case HandLinkTracker::LinkChange::Lost: handLinkLost(); break;
    default: break;
  }

  const uint32_t now = millis();
  if (game.state == GameState::RUNNING && now - lastTick >= 1000) {   // game clock
    lastTick += 1000;
    if (game.timeLeft > 0) game.timeLeft--;
    if (game.timeLeft == 0) endGame(GameResult::TIMEOUT);
  }
  if (game.tilt != Tilt::NONE && millis() - tiltSince >= TILT_HOLD_MS) game.tilt = Tilt::NONE;

  // Unknown chip: 5 s after it leaves the reader, back to Chip / Password.
  if (game.state == GameState::IDLE && lastUnknownCard[0] && millis() - unknownSeenAt >= 5000) showLoginChoice();

  // Wi-Fi settings (administrators): they own the screen while open.
  if (offlineScreen.active()) {
    if (offlineScreen.loop()) {
      screenDirty = true;
#ifdef ESCAPE_CLOUD
      if (offlineScreen.takeWifiSetup() && (game.state == GameState::IDLE || game.state == GameState::ENDED))
        wifiUi.openPhysical();                         // physical access, offline
#endif
    }
  } else if (wifiUi.active()) {
#ifdef ESCAPE_CLOUD
    const bool closeUi = game.state != GameState::IDLE && game.state != GameState::ENDED;   // also when paused
#else
    const bool closeUi = gameActive;
#endif
    if (wifiUi.loop(closeUi)) {                         // closed: redraw the game screen
      screenDirty = true;
      char id[23];
      if (wifiUi.takePlayer(id)) loginPlayer(id);
    }
  } else if (!gameActive) {
#ifdef ESCAPE_CLOUD
    // Administration is on the website. On the console itself, Wi-Fi only:
    //  - offline: BOOT 3 s -> offline access screen -> "Wi-Fi setup" (physical access)
    //  - online: BOOT 3 s or touchscreen held 3 s -> admin sign-in (checked with Firebase)
    //  Never during a game, also not while it is paused (a network change would cut it off).
    const bool betweenGames = game.state == GameState::IDLE || game.state == GameState::ENDED;
    if (bootButtonHeld() && betweenGames) {
      if (offlineActive()) offlineScreen.open();
      else wifiUi.open(true);
    } else if (betweenGames && wifiUi.longPressed()) wifiUi.open(false);
    else if (game.state == GameState::IDLE) loginTouch();
#else
    if (wifiUi.longPressed()) wifiUi.open(false);          // gateway requires sign-in
    else if (bootButtonHeld()) {                           // physical access
      if (offlineActive()) offlineScreen.open();           // offline: local access details
      else wifiUi.open(true);                              // online: setup mode
    } else if (game.state == GameState::IDLE) loginTouch();
#endif
  }
  if (!wifiUi.active() && !offlineScreen.active()) displayLoop();

  webSocketLoop(game);
#if DEBUG_MODE
  perfRecordSince(PERF_LOOP_ITERATION, loopStartUs);
  perfLoop();                                          // prints new samples, outside every measured interval
#endif
}
