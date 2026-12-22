# IoT Escape Box – Website ↔ Console Communication Protocol (POC)

**Group 6** · Version 1.1 (POC) · Scope: the **Maze** puzzle controlled by the wireless hand module, with RFID player identification.

The website team and the console team use this document as the shared contract, so both sides can be built in parallel. It does not include implementation code.

**Changes from v1.0:**
- PN532 RFID player identification is now part of the POC.
- The maze is random, always solvable, with visible walls (Movement Only). Its size follows the level: 7 × 7, 9 × 9 or 11 × 11 (see `LEVEL`).
- The only physical button is on the hand module. It sends `CONFIRM` over ESP-NOW.
- The console hosts the website as well as the WebSocket.
- New `state` fields: `playerId`, `playerName`, `firebaseConnected` and `resultSaved`.
- Session IDs stay unique across restarts.
- A finished result is kept for upload even after `RESET`.

---

## 1. Architecture

```
 Hand module (ESP32 + MPU6500 + 1 push button)
        │  ESP-NOW: tilt data + CONFIRM      ← message format set by the console team
        ▼
 PN532 RFID ──I²C──► Console (ESP32)
                       │  HTTP server  http://<console-ip>/    (serves the website files)
                       │  WebSocket    ws://<console-ip>/ws    (live data + commands)
                       │        ▲ │
                       │        │ ▼
                       │     Website (browser, JavaScript)
                       │        │
                       └──► Firebase (HTTPS) ◄── reads results (browser needs internet)
```

- **The console is the single source of truth.** It runs the game, the timer, the maze, the state machine and player identification. The website only shows what the console reports and sends commands. It never computes game logic.
- **The console hosts the website.** The HTML, CSS and JS files are stored on the console and served by its HTTP server at `http://<console-ip>/`. The facilitator opens this address in a browser.
- **WebSocket server:** on the console, at `ws://<console-ip>/ws`, on the same port **80** as the HTTP server. Port 80 is used because the lab network (ICST) blocks some ports.
- **Automatic connection:** the website builds the WebSocket address from the hostname of the page it was loaded from (`location.hostname`), so no IP address is typed into the code. Because the page is plain `http://`, the browser allows the plain `ws://` connection.
- **Console IP address:** printed to the Serial Monitor at boot. The console and the facilitator's computer must be on the same Wi-Fi network.
- **Only one website client** is expected in the POC. If more connect, the console sends the same messages to all of them.
- **Message format:** all messages are JSON text frames, encoded as UTF-8. Use ArduinoJson on the console and `JSON.parse` / `JSON.stringify` on the website.

**POC scope (simplified from the full design in the User Stories):**
- **Puzzle:** the maze puzzle only, in Movement Only mode, at level 1, 2 or 3.
- **Maze:** a **new random, always solvable maze**, generated on the console (`ESP32/maze.h`): 7 × 7, 9 × 9 or 11 × 11 by level. Walls are visible on the console display. The start is at (0,0) and the goal in the opposite corner (`goalX`, `goalY`).
- **Players:** identified with the PN532. The [player directory](player_management.md) resolves cards to permanent IDs. Legacy examples with UID-based IDs describe the test sketches.
- **Out of scope:**
  - calibration, hints and automatic level changes
  - assigning or cancelling cards
  - remote control through Firebase

---

## 2. Commands: Website → Console

| Command | Allowed in state | Description | Expected console behavior |
|---|---|---|---|
| `START` | `IDLE` **and** a player is identified (`playerId` is not `null`) | Start a new game for the identified player. | 1. Creates a new unique `sessionId` (see §8).<br>2. Keeps the maze of the selected level (see `LEVEL`), places the robot at (0,0) and sets the timer.<br>3. Moves to `RUNNING`.<br>4. Sends `ack`, then `state`. |
| `PAUSE` | `RUNNING` | The facilitator pauses the game. | Freezes the timer and ignores hand-module tilt for the maze. Moves to `PAUSED`. Sends `ack`, then `state`. |
| `RESUME` | `PAUSED` | The facilitator allows the game to continue. | **Does not resume play directly.** Moves to `WAIT_READY`, and the display shows "Press the hand-module button when ready". The timer stays frozen. Play continues only after the player presses the **hand-module button**, which sends `CONFIRM` to the console over ESP-NOW (see §4). Sends `ack`, then `state`. |
| `LEVEL` | `IDLE` only | The facilitator picks the difficulty of the next game: `"level": 1` Easy (7×7 maze), `2` Medium (9×9), `3` Hard (11×11). Any admin or facilitator with the sessions permission, before a player is identified or after. | 1. Generates a new random, always solvable maze of that size (depth-first search, `ESP32/maze.h`).<br>2. Sets `timeLimit` to the level's game timer (admin `gameSettings`; defaults 600 / 480 / 360 s), unless a time was chosen with `SET_TIME`.<br>3. Sends `ack`, then `state` with `level`, `mazeSize` and `maze`. In any other state: `ack` with `INVALID_STATE`, so a running game never changes. A level outside 1–3: `INVALID_LEVEL`. |
| `RESET` | any state | Return to idle. | 1. Stops the current game and clears the timer, the robot position and the identified player. Keeps the level and generates a new maze of it. Moves to `IDLE`.<br>2. A game stopped before `ENDED` is **not saved**.<br>3. A result that is already **waiting for upload stays queued** and is still uploaded (see §8).<br>4. Sends `ack`, then `state`. |
| `SET_TIME` | `IDLE` | Optional: choose the time limit of the **next game**. Carries `seconds`, a whole number from 30 to 3600. | Sets `timeLimit` and `timeLeft`. The time stays when a player logs in or the level changes, for one game; `RESET` brings the usual time back. Between games any facilitator may send it, like `RESET`. Sends `ack`, then `state`. |

When a command is not allowed, the console **changes nothing** and replies with an `ack` where `"ok": false`:
- `INVALID_STATE` when the command does not fit the current state.
- `INVALID_TIME` for `SET_TIME` with `seconds` missing or outside 30–3600.
- `NO_PLAYER` for `START` while `IDLE` with no identified player.

**Inputs from the console's own hardware (not website commands):**
- **RFID card scan:** handled only in `IDLE`.
  - A known card sets (or replaces) the player.
  - An unknown card leaves the player unchanged.
  - A card scanned in any other state is ignored.
- **`CONFIRM` from the hand-module button:** handled only in `WAIT_READY`. It is ignored in every other state.

---

## 3. Live data: Console → Website

The `state` message carries these fields (see §5 for the full message).

| Field | Type | Description | Possible values | Example |
|---|---|---|---|---|
| `state` | string | Current game state | `IDLE`, `RUNNING`, `PAUSED`, `WAIT_READY`, `ENDED` | `"RUNNING"` |
| `playerId` | string or null | Permanent profile ID independent of the card | `null` until a known card is scanned; cleared by `RESET` | `"P-1234567890ABCDEF1234"` |
| `playerName` | string or null | Name captured at identification | `null` when `playerId` is `null` | `"Dana"` |
| `sessionId` | string or null | ID of the current game, or, in `IDLE`, of the last game that reached `ENDED`. Also used as the Firebase key. | `null` if no game has ended since boot | `"S-000124"` |
| `timeLeft` | int (seconds) | Remaining game time. Frozen in `PAUSED` and `WAIT_READY`. | 0 … `timeLimit` | `173` |
| `timeLimit` | int (seconds) | Total game time | usual time of the level (default 600, 480 or 360), or the time chosen with `SET_TIME` | `480` |
| `level` | int | Difficulty of the current or next game | `1` Easy, `2` Medium, `3` Hard | `2` |
| `mazeSize` | int | Maze width and height in cells | `7`, `9` or `11` (by level) | `9` |
| `maze` | string | The console's maze: one hex digit per cell, row by row from the top-left; bits `1` wall up, `2` right, `4` down, `8` left | `mazeSize`² characters | `"9A3C…"` |
| `robotX` | int | Robot column (0 = left) | 0 … `mazeSize`−1 | `2` |
| `robotY` | int | Robot row (0 = top) | 0 … `mazeSize`−1 | `1` |
| `goalX` | int | Exit (reactor room) column | `mazeSize`−1 | `8` |
| `goalY` | int | Exit row | `mazeSize`−1 | `8` |
| `moves` | int | Successful robot moves in the current game | ≥ 0 | `9` |
| `wallHits` | int | Attempts to move into a wall in the current game | ≥ 0 | `3` |
| `tilt` | string | Current direction read from the hand module | `NONE`, `UP`, `DOWN`, `LEFT`, `RIGHT` | `"LEFT"` |
| `handConnected` | bool | Hand module currently linked over ESP-NOW | `true` / `false` | `true` |
| `firebaseConnected` | bool | Console has Wi-Fi with internet, and its Firebase client is ready (its last Firebase request succeeded) | `true` / `false` | `true` |
| `result` | string or null | Outcome of the game in `sessionId` | `null` while a game runs, or when no game has ended; `SUCCESS` or `TIMEOUT` after `ENDED` | `null` |
| `resultSaved` | bool or null | Whether Firebase has **confirmed** the write of the result of `sessionId` | `null` when there is no result; `false` while waiting for upload; `true` only after Firebase confirms the write | `false` |

**In `IDLE` after `RESET`:**
- The live game fields go back to their start values: `timeLeft = timeLimit`, robot at (0,0), `moves = 0`, `wallHits = 0`.
- `sessionId`, `result` and `resultSaved` keep showing the **last finished game** until the next `START`, so the website can follow its upload.

---

## 4. Game states and transitions

| State | Meaning |
|---|---|
| `IDLE` | No game is running. A player is identified by scanning an RFID card. `START` is allowed only once a player is identified. |
| `RUNNING` | The game is active. The timer runs and tilting the hand module moves the robot. |
| `PAUSED` | The game is frozen by the facilitator, or automatically because the hand module's ESP-NOW link was lost. The timer is stopped and tilt is ignored. |
| `WAIT_READY` | The facilitator sent `RESUME`. The game stays frozen until the player presses the hand-module button (`CONFIRM`). |
| `ENDED` | The robot reached the goal (`SUCCESS`) or the time ran out (`TIMEOUT`). The result is queued for upload to Firebase. |

```
     known card scanned
        ┌──────┐
        ▼      │          START (player identified)          PAUSE
       IDLE ───┴──────────────────────────────► RUNNING ──────────► PAUSED
        ▲                                        ▲   │                 │ RESUME
        │                                        │   │                 ▼
        │       CONFIRM (hand-module button,     └───┼───────────── WAIT_READY
        │       via ESP-NOW)                         │
        │                                            │ goal reached / timeLeft = 0
        │                                            ▼
        └──────────────── RESET ──────────────── ENDED   (result queued for upload)

  RESET from any state → IDLE (player cleared; a queued result is still uploaded)
```

| From | Trigger | To |
|---|---|---|
| `IDLE` | Known RFID card scanned | `IDLE` (player set or replaced) |
| `IDLE` | `START` command, with a player identified | `RUNNING` |
| `RUNNING` | `PAUSE` command | `PAUSED` |
| `PAUSED` | `RESUME` command | `WAIT_READY` |
| `WAIT_READY` | `CONFIRM` from the hand-module button (ESP-NOW) | `RUNNING` |
| `RUNNING` | Hand-module link lost (no message for 1 s) | `PAUSED` (automatic; events `HAND_DISCONNECTED`, `AUTO_PAUSED`) |
| `PAUSED` (automatic) | Hand-module link back | `WAIT_READY` (event `HAND_CONNECTED`; the player confirms with a **new** button press) |
| `RUNNING` | Robot reaches the reactor (`goalX`, `goalY`) | `ENDED` (`result = SUCCESS`) |
| `RUNNING` | `timeLeft` reaches 0 | `ENDED` (`result = TIMEOUT`) |
| any | `RESET` command | `IDLE` |

A new game always starts from `IDLE`. After `ENDED`, the facilitator sends `RESET`, and the next player scans a card.

**Hand-module link lost** (`ESP32/hand_pause.h`, PC-tested):
- During `RUNNING` the console pauses by itself: timer, robot and moves freeze, `pauses` counts it, and the website gets `HAND_DISCONNECTED`, `AUTO_PAUSED` and a `state` with `PAUSED` and `handConnected: false`. The TFT shows "HAND UNIT LOST".
- When the link returns, an automatically paused game moves to `WAIT_READY` (the existing `RESUME` path). Play continues only after a **new** press of the hand-module button. A press made before the link came back (a radio resend, or one queued during the outage) is ignored; "before" is decided with the hand unit's own `bootId` and `uptimeMs`, so the two boards' clocks are never compared. Steps move the robot only in `RUNNING`, and duplicates are dropped by sequence number.
- A pause the facilitator made is never resumed by the link coming back. The facilitator may still send `RESUME` (→ `WAIT_READY`) or `RESET` while the link is down.
- During `WAIT_READY`, `CONFIRM` cannot arrive while the link is down: the game stays in `WAIT_READY` until the link returns and the player presses, or until `RESET`.

---

## 5. JSON message format

Every message is one JSON object with a **`type`** field. The other fields depend on the type.

### 5.1 Website → Console

**`command`**

```json
{ "type": "command", "cmd": "START", "id": 1 }
```

| Field | Type | Description |
|---|---|---|
| `cmd` | string | `START`, `PAUSE`, `RESUME`, `RESET`, `LEVEL` (with `level`) or `SET_TIME` (with `seconds`) |
| `level` | int | `LEVEL` only: 1, 2 or 3 |
| `id` | int | Increasing counter set by the website, so it can match each `ack` to its command |

More examples:

```json
{ "type": "command", "cmd": "PAUSE",  "id": 2 }
{ "type": "command", "cmd": "RESUME", "id": 3 }
{ "type": "command", "cmd": "RESET",  "id": 4 }
{ "type": "command", "cmd": "LEVEL",  "id": 5, "level": 2 }
{ "type": "command", "cmd": "SET_TIME", "id": 6, "seconds": 420 }
```

### 5.2 Console → Website

**`ack`**: the reply to each command.

```json
{ "type": "ack", "id": 2, "cmd": "PAUSE", "ok": true }
```

```json
{ "type": "ack", "id": 1, "cmd": "START", "ok": false, "reason": "NO_PLAYER" }
```

| Field | Type | Description |
|---|---|---|
| `id` | int | The `id` of the command being answered |
| `cmd` | string | The command being answered |
| `ok` | bool | `true` if the command was carried out |
| `reason` | string | Present only when `ok` is `false`: `INVALID_STATE`, `INVALID_LEVEL`, `INVALID_TIME`, `NO_PLAYER`, `UNKNOWN_COMMAND` or `BAD_JSON` |

For `BAD_JSON` the console cannot read the `id` or `cmd`, so it sends `"id": -1` and `"cmd": ""`.

**`state`**: a full snapshot with all the fields from §3.

```json
{
  "type": "state",
  "state": "RUNNING",
  "playerId": "P-1234567890ABCDEF1234",
  "playerName": "Dana",
  "sessionId": "S-000124",
  "timeLeft": 173,
  "timeLimit": 480,
  "level": 2,
  "mazeSize": 9,
  "maze": "<81 hex digits>",
  "robotX": 2, "robotY": 1,
  "goalX": 8,  "goalY": 8,
  "moves": 9,
  "wallHits": 3,
  "tilt": "LEFT",
  "handConnected": true,
  "firebaseConnected": true,
  "result": null,
  "resultSaved": null
}
```

**`event`**: a one-time event the website can show, for example as a log line or a sound.

```json
{ "type": "event", "event": "WALL_HIT" }
```

```json
{ "type": "event", "event": "RESULT_SAVED", "sessionId": "S-000124" }
```

| `event` value | Extra fields | When it is sent |
|---|---|---|
| `PLAYER_IDENTIFIED` | — | A known card was scanned in `IDLE`. The new `state` carries `playerId` and `playerName`. |
| `CARD_UNKNOWN` | `cardId` (string) | A card that is not in the console's list was scanned in `IDLE`. The player is unchanged. |
| `WALL_HIT` | — | The player tilted toward a wall. The robot did not move. |
| `PLAYER_READY` | — | The hand-module button sent `CONFIRM` in `WAIT_READY`. The game is running again. |
| `GOAL_REACHED` | — | The robot reached the exit. |
| `TIME_UP` | — | The timer reached 0. |
| `HAND_DISCONNECTED` / `HAND_CONNECTED` | — | The ESP-NOW link to the hand module was lost (no message for 1 s) or restored. |
| `AUTO_PAUSED` | — | Sent right after `HAND_DISCONNECTED` when a running game was paused because of it (§4). |
| `RESULT_SAVED` | `sessionId` (string) | Firebase confirmed the write of that session's result. This is also sent for a result that was queued before a later `RESET` or `START`. |

The `state` message always holds the full truth. An `event` only adds context, so the website must not rebuild the game state from events.

---

## 6. When messages are sent

| Message | Direction | When |
|---|---|---|
| `command` | Website → Console | When the facilitator clicks a button |
| `ack` | Console → Website | Right after each command is handled |
| `state` | Console → Website | See the list below |
| `event` | Console → Website | Right after it happens, before the `state` message that follows it |

The console sends `state`:

- **(a)** right after a client connects;
- **(b)** right after any field changes, including:
  - state changes
  - robot moves
  - a card scan
  - `handConnected`, `firebaseConnected` or `resultSaved` changing

  Changes to `timeLeft` and `tilt` alone are left to the periodic messages.
- **(c)** every **500 ms** while `RUNNING`;
- **(d)** every **2 s** in the other states, as a keep-alive.

Website rules:

- After `ws.onopen`, wait for the first `state` message before enabling the buttons.
- Enable only the buttons allowed in the current state (see §2). **Start** is enabled only when `state` is `IDLE` and `playerId` is not `null`.
- If the connection closes, show "Disconnected" and try to reconnect every 3 seconds. After reconnecting, the first `state` message brings the page up to date.

---

## 7. Example: a full game

In this example the internet drops near the end of the game, to show that a result survives a `RESET` and is uploaded later.

| # | Direction | Message | Notes |
|---|---|---|---|
| 1 | Console boots | — | The Serial Monitor shows the console IP, e.g. `192.168.1.50`. The session counter is read from NVS (last used: 123). |
| 2 | Browser | Opens `http://192.168.1.50/` | The console serves the website, which connects to `ws://192.168.1.50/ws` |
| 3 | C → W | `{"type":"state","state":"IDLE","playerId":null,"playerName":null,"sessionId":null,"firebaseConnected":true,"result":null,"resultSaved":null,...}` | Start is disabled: no player yet |
| 4 | Player | Holds an RFID card near the PN532 | |
| 5 | C → W | `{"type":"event","event":"PLAYER_IDENTIFIED"}`, then `state` with `"playerId":"P-1234567890ABCDEF1234","playerName":"Dana"` | Start is enabled |
| 6 | W → C | `{"type":"command","cmd":"START","id":1}` | Facilitator clicks Start |
| 7 | C → W | `{"type":"ack","id":1,"cmd":"START","ok":true}` | Counter becomes 124 and is saved to NVS first |
| 8 | C → W | `state` with `"state":"RUNNING","sessionId":"S-000124","timeLeft":300,"robotX":0,"robotY":0` | Maze of the selected level, walls visible on the display |
| 9 | C → W | `state` every 500 ms, plus one on each move | Dana tilts the hand module; `robotX` and `robotY` change |
| 10 | C → W | `{"type":"event","event":"WALL_HIT"}`, then `state` with `wallHits` + 1 | |
| 11 | W → C | `{"type":"command","cmd":"PAUSE","id":2}` | Dana needs a break |
| 12 | C → W | `ack` ok, then `state` with `"state":"PAUSED"` | Timer frozen at e.g. 201 |
| 13 | W → C | `{"type":"command","cmd":"RESUME","id":3}` | |
| 14 | C → W | `ack` ok, then `state` with `"state":"WAIT_READY"` | Display: "Press the hand-module button when ready". Timer still 201 |
| 15 | Hand module → Console | Dana presses the hand-module button, which sends `CONFIRM` over ESP-NOW | |
| 16 | C → W | `{"type":"event","event":"PLAYER_READY"}`, then `state` with `"state":"RUNNING"` | Timer continues from 201 |
| 17 | C → W | `state` with `"firebaseConnected":false` | The internet drops. The game carries on as normal. |
| 18 | C → W | `{"type":"event","event":"GOAL_REACHED"}` | Robot at (`goalX`, `goalY`) |
| 19 | C → W | `state` with `"state":"ENDED","result":"SUCCESS","resultSaved":false` | The result for `S-000124` is queued. The upload cannot succeed yet. |
| 20 | W → C | `{"type":"command","cmd":"RESET","id":4}` | Facilitator resets before the upload finishes |
| 21 | C → W | `ack` ok, then `state` with `"state":"IDLE","playerId":null,"sessionId":"S-000124","result":"SUCCESS","resultSaved":false` | Player cleared. The queued result is **kept**. |
| 22 | C → W | `state` with `"firebaseConnected":true` | The internet returns. The console uploads the queued result to `/sessions/S-000124`. |
| 23 | C → W | `{"type":"event","event":"RESULT_SAVED","sessionId":"S-000124"}`, then `state` with `"resultSaved":true` | Only after Firebase confirms the write. The result leaves the queue. |
| 24 | Player | The next player scans a card | Back to step 5 |

---

## 8. WebSocket vs. Firebase

| | WebSocket (local) | Firebase (cloud) |
|---|---|---|
| **Purpose** | Live monitoring and control during a game | Permanent storage of results |
| **Data** | Commands, `ack`, live `state`, `event` | One final record per finished game |
| **Lifetime** | Temporary: nothing is stored | Kept |
| **Needs internet** | No (local network only) | Yes |
| **Who writes** | Both sides | **The console**, once per game that reaches `ENDED` |
| **Who reads** | Both sides | The website's results view, through the Firebase JS SDK. The browser needs internet access for this. |

**Firebase record (POC)**, written under `/sessions/<sessionId>`:

```json
{
  "sessionId": "S-3FA9C21B-000124",
  "playerId": "P-1234567890ABCDEF1234",
  "playerName": "Dana",
  "puzzle": "maze",
  "mode": "movement",
  "level": 2,
  "mazeSize": 9,
  "result": "SUCCESS",
  "durationSec": 142,
  "moves": 21,
  "wallHits": 4,
  "pauses": 1,
  "endedAt": 1765645200000
}
```

- `durationSec` counts active play only; paused time is not included.
- `endedAt` is a Unix time in milliseconds, taken from NTP on the console. It is `null` if the console has not had NTP time since boot.

**Globally unique session IDs** (`ESP32/session_id.h`):
- Format `"S-<install>-<counter>"`, e.g. `S-3FA9C21B-000124`. `<install>` is 8 random hex digits created the first time the console's NVS is empty and kept there; `<counter>` is 6 digits, +1 at each `START`, **saved to NVS before the game begins**.
- **Resets** never reuse a number (the counter is in NVS). A game stopped by `RESET` uses up its number, so gaps are normal.
- **Flash erasure** creates a new install ID, so the counter restarting at 1 cannot collide with earlier games.
- **Several consoles** have different random install IDs (32 bits), so they never produce the same ID. After 999999 games a new install ID is drawn.
- Session IDs from before this change (`"S-000124"`) stay valid; existing history is unchanged.

**Never overwritten** (Firebase rules, `Documentation/firebase_rules.json`):
- A session is only **created**, or written again with **exactly the same values** (every field is checked), so a retry after a lost confirmation is harmless (idempotent) and nothing can change a stored result. Deleted sessions leave a tombstone and their ID can never be written again.
- If an upload is refused, the console reads what is stored under the ID: the identical record means it was already saved; a **different** game (a conflict) is left untouched and the new result is re-filed under a fresh ID (new install ID), so it is not lost either. The `state` then shows the new `sessionId` and `RESULT_SAVED` carries it.

**Upload queue and `RESET`:**
- When a game reaches `ENDED`, the console builds its record and puts it in an **upload queue kept in NVS** (up to 5 records, uploaded oldest first). The queue survives a reset or power cut and is uploaded after the restart.
- A record leaves the queue **only after Firebase confirms the write**. At that point the console sends `RESULT_SAVED`, and if it is the game in `sessionId`, it sets `resultSaved` to `true`.
- If the upload fails, or `firebaseConnected` is `false`, the console retries every 5 seconds. Firebase work runs only while no game is being played (`RUNNING`/`WAIT_READY`), so an upload never freezes a game; it starts as soon as a game ends.
- **Queue full:** a queued result is never overwritten or dropped. While 5 results are waiting, `START` is refused with `"reason": "RESULTS_QUEUE_FULL"` until an upload frees a slot.
- **`RESET` does not touch the queue**, so a finished result is still uploaded after `RESET`, and also after a new game starts.
- Writing under `sessionId` means a repeated upload replaces the same record instead of creating a copy.
- Records are removed from the queue (and from NVS) only after the write is confirmed and read back. If power is lost between the confirmation and the NVS update, the record is uploaded again after the restart to the same path, which replaces it with identical data (no duplicate).

**Never written to Firebase:**
- games stopped by `RESET` before `ENDED`
- live data (robot position, tilt, timer)
- commands: in the POC, commands go **only** over the WebSocket, and remote control through Firebase is outside the POC
