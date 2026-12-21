/* =====================================================================
 * ws_link.h · IoT Escape Box console · WebSocket link to the dashboard
 * Group 6 · Owner: Alice · Task 4 (WebSocket) · protocol v1.1 §2, §3, §5, §6
 *
 * Adds ws://<console-ip>/ws to the HTTP server of web_server.h (same port 80).
 *   - Browser → console: `command` messages (START / PAUSE / RESUME / RESET).
 *   - Console → browser: `ack`, `state` and `event` messages.
 *
 * THREADING RULE (important):
 *   WebSocket frames arrive on the AsyncTCP task, NOT in loop(). This module
 *   only parses them there and puts them in a FreeRTOS queue. The game reads
 *   them in loop() with wsNextCommand(), so the game state is only ever
 *   changed by the game loop.
 *
 * What this module does by itself (in wsNextCommand / webSocketLoop):
 *   - sends a `state` to every browser that just connected        (§6 a)
 *   - sends `state` every 500 ms while RUNNING, every 2 s otherwise (§6 c, d)
 *   - answers BAD_JSON / UNKNOWN_COMMAND itself                   (§5.2)
 * What the game must do:
 *   - for each command from wsNextCommand(): check the state, change it,
 *     call wsSendAck(), then wsSendState()                        (§2)
 *   - call wsSendEvent() and then wsSendState() when something happens (§6)
 *   - call wsSendState() whenever a field changes (except timeLeft / tilt alone)
 *
 * Libraries (Library Manager), on top of those of web_server.h:
 *   - "ArduinoJson" by Benoit Blanchon (7.x)
 *
 * Usage (header-only, include it in ONE .ino/.cpp file, after web_server.h):
 *   #include "wifi_manager.h"
 *   #include "web_server.h"
 *   #include "ws_link.h"
 *
 *   ConsoleState game;                       // the game fills this in
 *   void setup() { ...; connectToWiFi(); startWebServer(); startWebSocket(); }
 *   void loop() {
 *     webServerLoop();
 *     WsCommand c;
 *     while (wsNextCommand(c, game)) handleCommand(c);   // your game logic
 *     webSocketLoop(game);                         // periodic + new clients
 *   }
 *
 * Optional settings (define BEFORE including this file):
 *   #define WS_LINK_LOG 1                    // print commands / clients to Serial
 * ===================================================================== */
#ifndef WS_LINK_H
#define WS_LINK_H

#include <Arduino.h>
#include <ArduinoJson.h>
#include "maze.h"                // difficulty levels and the random maze
#if !defined(ESCAPE_GATEWAY) && !defined(ESCAPE_CLOUD)
#include <ESPAsyncWebServer.h>
#include "web_server.h"
#endif
#include "perf_metrics.h"     // DEBUG_MODE timings (no effect when DEBUG_MODE is 0)
#include "session_id.h"       // globally unique session IDs

#if !defined(ARDUINOJSON_VERSION_MAJOR) || ARDUINOJSON_VERSION_MAJOR < 7
#error "ws_link.h needs ArduinoJson 7.x (Library Manager: ArduinoJson by Benoit Blanchon)."
#endif

#ifndef WS_LINK_PATH
#define WS_LINK_PATH "/ws"            // protocol v1.1 §1
#endif
#ifndef WS_LINK_LOG
#define WS_LINK_LOG 0
#endif
#ifndef WS_STATE_RUNNING_MS
#define WS_STATE_RUNNING_MS 500       // §6 (c)
#endif
#ifndef WS_STATE_IDLE_MS
#define WS_STATE_IDLE_MS 2000         // §6 (d)
#endif

/* ---------- The shared data model (protocol §3) ---------- */

enum class GameState : uint8_t { IDLE, RUNNING, PAUSED, WAIT_READY, ENDED };
enum class Tilt : uint8_t { NONE, UP, DOWN, LEFT, RIGHT };
enum class GameResult : uint8_t { NONE, SUCCESS, TIMEOUT };          // NONE → null
enum class SaveStatus : uint8_t { NONE, PENDING, SAVED };            // resultSaved: null / false / true

inline const char *gameStateName(GameState s) {
  switch (s) {
    case GameState::IDLE: return "IDLE";
    case GameState::RUNNING: return "RUNNING";
    case GameState::PAUSED: return "PAUSED";
    case GameState::WAIT_READY: return "WAIT_READY";
    case GameState::ENDED: return "ENDED";
  }
  return "IDLE";
}
inline const char *tiltName(Tilt t) {
  switch (t) {
    case Tilt::UP: return "UP";
    case Tilt::DOWN: return "DOWN";
    case Tilt::LEFT: return "LEFT";
    case Tilt::RIGHT: return "RIGHT";
    default: return "NONE";
  }
}

/** Everything the `state` message carries. Empty strings are sent as null. */
struct ConsoleState {
  GameState state = GameState::IDLE;
  char playerId[24] = "";        // permanent player ID, "" = null
  char playerName[24] = "";      // "" = null
  char sessionId[SESSION_ID_SIZE] = "";   // "S-3FA9C21B-000124" (or old "S-000124"), "" = null
  uint16_t timeLeft = 600;
  uint16_t timeLimit = 600;
  uint8_t level = 1;             // difficulty 1..3 (maze.h)
  uint8_t mazeSize = 7;
  char maze[maze::CODE_SIZE] = "";   // maze::encode(): one hex digit of walls per cell
  uint8_t robotX = 0, robotY = 0;
  uint8_t goalX = 6, goalY = 6;
  uint16_t moves = 0;
  uint16_t wallHits = 0;
  Tilt tilt = Tilt::NONE;
  bool handConnected = false;
  bool firebaseConnected = false;
  GameResult result = GameResult::NONE;
  SaveStatus resultSaved = SaveStatus::NONE;
};

/* ---------- Commands (protocol §2) ---------- */

enum class WsCmd : uint8_t { START, PAUSE, RESUME, RESET, LEVEL, SET_TIME };
#define WS_TIME_MIN_S 30       // SET_TIME: shortest and longest game
#define WS_TIME_MAX_S 3600

struct WsCommand {
  uint32_t clientId;   // which browser sent it (the ack goes back to it)
  int32_t id;          // the website's counter, echoed in the ack
  WsCmd cmd;
  uint8_t level = 0;   // LEVEL only: the difficulty asked for (1..3)
  int64_t rxUs = 0;    // DEBUG_MODE only: when the frame arrived (console clock, µs); never sent
  uint16_t seconds = 0;   // SET_TIME only: time limit of the next game
};

inline const char *wsCmdName(WsCmd c) {
  switch (c) {
    case WsCmd::START: return "START";
    case WsCmd::PAUSE: return "PAUSE";
    case WsCmd::RESUME: return "RESUME";
    case WsCmd::RESET: return "RESET";
    case WsCmd::LEVEL: return "LEVEL";
    case WsCmd::SET_TIME: return "SET_TIME";
  }
  return "";
}

/* Reasons for a refused command (pass to wsSendAck). */
#define WS_INVALID_STATE "INVALID_STATE"
#define WS_NO_PLAYER "NO_PLAYER"
#define WS_INVALID_TIME "INVALID_TIME"

/* ---------- internals (not for direct use) ---------- */
namespace ws_link_detail {

inline bool parseCmd(const char *s, WsCmd &out) {
  if (!strcmp(s, "START")) { out = WsCmd::START; return true; }
  if (!strcmp(s, "PAUSE")) { out = WsCmd::PAUSE; return true; }
  if (!strcmp(s, "RESUME")) { out = WsCmd::RESUME; return true; }
  if (!strcmp(s, "RESET")) { out = WsCmd::RESET; return true; }
  if (!strcmp(s, "LEVEL")) { out = WsCmd::LEVEL; return true; }
  if (!strcmp(s, "SET_TIME")) { out = WsCmd::SET_TIME; return true; }
  return false;
}

inline void fillState(JsonDocument &doc, const ConsoleState &s) {
  // Char arrays are cast to const char*: ArduinoJson 7.3+ treats a const char[N]
  // as a string literal of length N-1, which would send the padding bytes too.
  doc["type"] = "state";
  doc["state"] = gameStateName(s.state);
  if (s.playerId[0]) doc["playerId"] = (const char *)s.playerId; else doc["playerId"] = nullptr;
  if (s.playerName[0]) doc["playerName"] = (const char *)s.playerName; else doc["playerName"] = nullptr;
  if (s.sessionId[0]) doc["sessionId"] = (const char *)s.sessionId; else doc["sessionId"] = nullptr;
  doc["timeLeft"] = s.timeLeft;
  doc["timeLimit"] = s.timeLimit;
  doc["level"] = s.level;
  doc["mazeSize"] = s.mazeSize;
  doc["maze"] = (const char *)s.maze;
  doc["robotX"] = s.robotX;
  doc["robotY"] = s.robotY;
  doc["goalX"] = s.goalX;
  doc["goalY"] = s.goalY;
  doc["moves"] = s.moves;
  doc["wallHits"] = s.wallHits;
  doc["tilt"] = tiltName(s.tilt);
  doc["handConnected"] = s.handConnected;
  doc["firebaseConnected"] = s.firebaseConnected;
  if (s.result == GameResult::SUCCESS) doc["result"] = "SUCCESS";
  else if (s.result == GameResult::TIMEOUT) doc["result"] = "TIMEOUT";
  else doc["result"] = nullptr;
  if (s.resultSaved == SaveStatus::NONE) doc["resultSaved"] = nullptr;
  else doc["resultSaved"] = (s.resultSaved == SaveStatus::SAVED);
}

} // namespace ws_link_detail

#if defined(ESCAPE_CLOUD)
#include "cloud_commands.h"      // website on Firebase Hosting: commands through the database
#elif defined(ESCAPE_GATEWAY)
#include "gateway_commands.h"    // website through the laptop gateway
#else
// Standalone protocol test sketches only, never started by EscapeBoxConsole.
namespace ws_link_detail {
enum class InKind : uint8_t { CONNECTED, COMMAND, BAD_JSON, UNKNOWN_COMMAND };

struct Inbox {              // copied by value through the FreeRTOS queue
  InKind kind;
  uint32_t clientId;
  int32_t id;
  WsCmd cmd;
  uint8_t level;
  char cmdText[16];         // for UNKNOWN_COMMAND: the text that was sent
  int64_t rxUs;             // DEBUG_MODE: arrival time on the AsyncTCP task (0 when off)
};

struct State {
  bool started = false;
  QueueHandle_t inbox = nullptr;
  uint32_t lastStateMs = 0;
  uint32_t lastCleanupMs = 0;
  volatile uint32_t dropped = 0;    // frames lost because the inbox was full
};

inline AsyncWebSocket &socket() { static AsyncWebSocket instance(WS_LINK_PATH); return instance; }
inline State &state() { static State instance; return instance; }

inline void push(const Inbox &m) {
  if (xQueueSend(state().inbox, &m, 0) != pdTRUE) state().dropped = state().dropped + 1;
}

/* Runs on the AsyncTCP task: parse only, never touch the game. */
inline void onText(uint32_t clientId, const uint8_t *data, size_t len) {
  Inbox m{};
  m.rxUs = PERF_NOW();                             // first thing: frame arrival
  m.clientId = clientId;
  m.id = -1;
  JsonDocument doc;
  if (len > 256 || deserializeJson(doc, (const char *)data, len) || !doc.is<JsonObject>()) {
    m.kind = InKind::BAD_JSON;                     // §5.2: id -1, cmd ""
    push(m);
    return;
  }
  if (doc["id"].is<int32_t>()) m.id = doc["id"].as<int32_t>();
  const char *type = doc["type"] | "";
  const char *cmd = doc["cmd"] | "";
  strlcpy(m.cmdText, cmd, sizeof(m.cmdText));
  m.kind = (!strcmp(type, "command") && parseCmd(cmd, m.cmd)) ? InKind::COMMAND : InKind::UNKNOWN_COMMAND;
  m.level = doc["level"] | 0;
  push(m);
}

inline void onEvent(AsyncWebSocket *, AsyncWebSocketClient *client, AwsEventType type,
                    void *arg, uint8_t *data, size_t len) {
  switch (type) {
    case WS_EVT_CONNECT: {
#if WS_LINK_LOG
      Serial.printf("[WS] client #%u connected from %s\n", (unsigned)client->id(),
                    client->remoteIP().toString().c_str());
#endif
      Inbox m{};
      m.kind = InKind::CONNECTED;
      m.clientId = client->id();
      push(m);
      break;
    }
    case WS_EVT_DISCONNECT:
#if WS_LINK_LOG
      Serial.printf("[WS] client #%u disconnected\n", (unsigned)client->id());
#endif
      break;
    case WS_EVT_DATA: {
      AwsFrameInfo *info = (AwsFrameInfo *)arg;
      // The dashboard sends small single-frame text messages. Anything else is not valid JSON for us.
      if (info->final && info->index == 0 && info->len == len && info->opcode == WS_TEXT) {
        onText(client->id(), data, len);
      } else if (info->final && info->index + len == info->len) {
        Inbox m{};
        m.kind = InKind::BAD_JSON;
        m.clientId = client->id();
        m.id = -1;
        push(m);
      }
      break;
    }
    default:
      break;
  }
}

/* Sends one serialized document. clientId 0 = all clients. Returns false if not sent. */
inline bool sendDoc(JsonDocument &doc, uint32_t clientId = 0) {
  AsyncWebSocket &ws = socket();
  if (ws.count() == 0) return false;
  static char buf[1024];                          // a state with an 11x11 maze is ~600 bytes
  const size_t n = serializeJson(doc, buf, sizeof(buf));
  if (n == 0 || n >= sizeof(buf)) {
    Serial.println("[WS] ERROR: message too long, not sent");
    return false;
  }
  if (clientId) return ws.text(clientId, buf, n);
  ws.textAll(buf, n);
  return true;
}

inline void sendAckRaw(uint32_t clientId, int32_t id, const char *cmd, const char *reason) {
  JsonDocument doc;
  doc["type"] = "ack";
  doc["id"] = id;
  doc["cmd"] = cmd;
  doc["ok"] = (reason == nullptr);
  if (reason) doc["reason"] = reason;
  sendDoc(doc, clientId);
}

}  // namespace ws_link_detail

/* ---------- public API ---------- */

/** Attaches ws://<console-ip>/ws to the web server. Call once in setup(),
 *  right after startWebServer(). */
inline bool startWebSocket() {
  using namespace ws_link_detail;
  State &s = state();
  if (s.started) return true;
  s.inbox = xQueueCreate(16, sizeof(Inbox));
  if (!s.inbox) {
    Serial.println("[WS] ERROR: could not create the command queue");
    return false;
  }
  socket().onEvent(onEvent);
  getWebServer().addHandler(&socket());
  s.started = true;
  Serial.printf("[WS] WebSocket ready at ws://<console-ip>%s\n", WS_LINK_PATH);
  return true;
}

/** Sends the full `state` to every connected browser (§5.2). Call it right
 *  after any field changes, and after each ack / event. */
inline void wsSendState(const ConsoleState &s) {
  using namespace ws_link_detail;
  if (!state().started) return;
  JsonDocument doc;
  fillState(doc, s);
  sendDoc(doc);
  state().lastStateMs = millis();
}

/** Replies to a command. reason = nullptr means ok:true, otherwise
 *  WS_INVALID_STATE or WS_NO_PLAYER. The ack goes to the browser that sent
 *  the command (its `id` only means something to that browser). */
inline void wsSendAck(const WsCommand &c, const char *reason = nullptr) {
  if (!ws_link_detail::state().started) return;
  ws_link_detail::sendAckRaw(c.clientId, c.id, wsCmdName(c.cmd), reason);
  PERF_RECORD_SINCE(PERF_WS_CMD_RX_TO_ACK, c.rxUs);   // ack handed to AsyncWebSocket (queued, not yet on air)
}

/** One-time event (§5.2 table), e.g. wsSendEvent("WALL_HIT").
 *  With an extra field: wsSendEvent("CARD_UNKNOWN", "cardId", uid),
 *  wsSendEvent("RESULT_SAVED", "sessionId", id). Send the event BEFORE the state. */
inline void wsSendEvent(const char *event, const char *key = nullptr, const char *value = nullptr) {
  using namespace ws_link_detail;
  if (!state().started) return;
  JsonDocument doc;
  doc["type"] = "event";
  doc["event"] = event;
  if (key && value) doc[key] = value;
  sendDoc(doc);
}

/** Gets the next valid command, in arrival order. Returns false when there is
 *  none. Handles new clients, BAD_JSON and UNKNOWN_COMMAND by itself, so pass
 *  the current state: a new browser gets it at once (§6 a). */
inline bool wsNextCommand(WsCommand &out, const ConsoleState &current) {
  using namespace ws_link_detail;
  State &s = state();
  if (!s.started) return false;
  Inbox m;
  while (xQueueReceive(s.inbox, &m, 0) == pdTRUE) {
    switch (m.kind) {
      case InKind::CONNECTED: {
        JsonDocument doc;
        fillState(doc, current);
        sendDoc(doc, m.clientId);
        break;
      }
      case InKind::BAD_JSON:
        sendAckRaw(m.clientId, -1, "", "BAD_JSON");
        break;
      case InKind::UNKNOWN_COMMAND:
        sendAckRaw(m.clientId, m.id, m.cmdText, "UNKNOWN_COMMAND");
        break;
      case InKind::COMMAND:
#if WS_LINK_LOG
        Serial.printf("[WS] command %s (id %ld) from client #%u\n", wsCmdName(m.cmd), (long)m.id, (unsigned)m.clientId);
#endif
        out.clientId = m.clientId;
        out.id = m.id;
        out.cmd = m.cmd;
        out.level = m.level;
        out.rxUs = m.rxUs;
        return true;
    }
  }
  return false;
}

/** Call every loop(), after handling the commands. Non-blocking.
 *  Sends the periodic `state` (500 ms while RUNNING, 2 s otherwise) and frees
 *  closed clients. A periodic state is skipped while a browser is still
 *  busy receiving (slow WiFi), so its send queue never overflows. */
inline void webSocketLoop(const ConsoleState &s) {
  using namespace ws_link_detail;
  State &st = state();
  if (!st.started) return;
  const uint32_t now = millis();
  AsyncWebSocket &ws = socket();
  if (now - st.lastCleanupMs >= 1000) {
    st.lastCleanupMs = now;
    ws.cleanupClients();
    if (st.dropped) {
      Serial.printf("[WS] WARNING: %u incoming messages dropped (queue full)\n", (unsigned)st.dropped);
      st.dropped = 0;
    }
  }
  const uint32_t period = (s.state == GameState::RUNNING) ? WS_STATE_RUNNING_MS : WS_STATE_IDLE_MS;
  if (now - st.lastStateMs >= period) {
    if (ws.count() && ws.availableForWriteAll()) wsSendState(s);
    else st.lastStateMs = now;
  }
}

/** Number of connected browsers (for Serial status lines). */
inline size_t wsClientCount() { return ws_link_detail::state().started ? ws_link_detail::socket().count() : 0; }

#endif  // ESCAPE_CLOUD / ESCAPE_GATEWAY
#endif  // WS_LINK_H
