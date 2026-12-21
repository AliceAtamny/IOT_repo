/* =====================================================================
 * IoT Escape Box · Facilitator Dashboard · script.js
 * Group 6 · follows Documentation/communication_protocol.md v1.1
 * Vanilla JavaScript, no libraries, works offline.
 *
 * SECTIONS
 *   1. CONFIG ............. timings, the fixed maze, simulation switch
 *   2. Maze ............... reads the ASCII maze, legal moves, shortest path
 *   3. SimulatedConsole ... a fake ESP32 console that speaks protocol v1.1  [SIMULATION ONLY]
 *   4. ConsoleLink ........ transport: the ONLY code that knows how messages travel
 *   4b. Perf .............. developer-only timings, browser console only   [DEBUG_MODE]
 *   5. Dashboard .......... the UI: renders `state` / `event` / `ack`, sends `command`
 *   6. SimPanel ........... buttons that stand in for the hardware          [SIMULATION ONLY]
 *   6b. RecentGames ....... "Game history" button: side panel with the last 5 results
 *   6c. NewChip ........... adds the player of an unregistered chip (facilitator or admin)
 *   7. Decor .............. star field
 *   8. Boot
 *
 * The Dashboard never touches the simulator. It only receives parsed protocol
 * messages from ConsoleLink and gives it commands. ConsoleLink (section 4)
 * talks either to the simulator or to the real ESP32 over WebSocket (Task 4);
 * CONFIG.SIMULATION picks one from the page address (see CONFIG).
 *
 * PROTOCOL GAPS (protocol not changed; to agree with the team):
 *   G1. Closed: the console sends its random maze (`maze`, `level`) in every
 *       `state`, so the website always draws the console's maze.
 *   G2. There is no movement history. The website builds it from successive
 *       robotX/robotY values, so it is lost on a page reload, and moves made
 *       while the link was down are missed. The website detects this (`moves`
 *       grew by more than 1, or the step is not legal in the maze), starts a
 *       new trail segment instead of drawing through walls, and marks the
 *       history as incomplete.
 *   G3. There is no `pauses` field in `state`. The website counts
 *       RUNNING → PAUSED changes itself (Firebase gets `pauses` from the console).
 *   G4. Active time is not sent. The website shows timeLimit − timeLeft,
 *       which equals active play because the timer is frozen while paused.
 *   G5. After RESET, `state` keeps sessionId/result/resultSaved of the last
 *       game but not its moves, wall hits or time. The website keeps a
 *       snapshot taken at ENDED; after a page reload those details show "—".
 * ===================================================================== */
'use strict';

/* ---------- 1. CONFIG ---------- */
/* The gateway authenticates a same-origin WSS connection with a secure session
 * cookie. Only the simulator runs from a local file or an HTTP development server. */
const PARAMS = new URLSearchParams(location.search);
const LOCAL = location.protocol === 'file:' || (location.protocol === 'http:' &&
  /^(localhost|127\.0\.0\.1|\[::1\])$/.test(location.hostname));
const CONSOLE_HOST = location.host;
/* OFFLINE MODE: the console serves this page itself, over plain http on its
 * "EscapeBox-Offline" access point, only while the gateway is unreachable
 * (ESP32/offline_mode.h). The page then talks to ws://<console>/ws and signs in
 * with the 6-digit access code shown on the console (hold BOOT 3 s). */
const OFFLINE_LOCAL = !LOCAL && location.protocol === 'http:';
const OFFLINE_CODE_KEY = 'escapebox.offlineCode';

const CONFIG = {
  SIMULATION: LOCAL,
  /* Developer-only performance measurements (mentor feedback). Printed to the
   * browser's Developer Console only (F12 → Console); nothing on the page changes.
   * Turn on with https://<gateway>/?debug  — or set this to true. Never on in
   * the simulation: its delays are made up, so they are not measurements. */
  DEBUG_MODE: PARAMS.has('debug'),
  WS_PATH: '/ws',            // protocol §1: wss://<gateway>/ws
  RECONNECT_MS: 3000,        // protocol §6: retry every 3 s
  OPEN_TIMEOUT_MS: 5000,     // give up on a connection attempt that hangs
  STALE_MS: 6000,            // no message for 3 keep-alives (§6 d: every 2 s) → link is dead
  TIME_LIMIT: 600,           // shown before the first `state`; the console's timeLimit wins
  TIME_MIN: 30, TIME_MAX: 3600,   // protocol §2 SET_TIME: shortest and longest game (seconds)
  START: { x: 0, y: 0 },     // protocol §4: robot starts at (0,0)

  /* Difficulty levels (protocol: LEVEL command, `level` and `maze` in state).
   * MUST match ESP32/maze.h. The console makes a new random maze for every
   * level change and RESET, and sends it to the website. `seconds` are only the
   * defaults: the administrator's game timers (gameSettings) decide. */
  LEVELS: {
    1: { name: 'Easy', size: 7, seconds: 600 },
    2: { name: 'Medium', size: 9, seconds: 480 },
    3: { name: 'Hard', size: 11, seconds: 360 }
  },

  SIM: {                      // used only by the simulator
    STATE_RUNNING_MS: 500,    // protocol §6(c)
    STATE_IDLE_MS: 2000,      // protocol §6(d)
    UPLOAD_RETRY_MS: 5000,    // protocol §8
    UPLOAD_DELAY_MS: 1200,    // pretend Firebase round trip
    LATENCY_MS: 15,
    TILT_HOLD_MS: 350,
    AUTOPILOT_MS: 700,
    CARDS: { '04A1B2C3': 'Dana', '04D5E6F7': 'Noam' }   // the console's fixed card list
  }
};

const DIRS = { UP: [0, -1], DOWN: [0, 1], LEFT: [-1, 0], RIGHT: [1, 0] };
const SVG_NS = 'http://www.w3.org/2000/svg';
const mmss = (s) => {
  s = Math.max(0, Math.round(s || 0));
  return String(Math.floor(s / 60)).padStart(2, '0') + ':' + String(s % 60).padStart(2, '0');
};

/* ---------- 2. Maze ---------- */
const Maze = {
  /** Walls of one cell, as in ESP32/maze.h: one hex digit per cell, row by row. */
  BITS: { UP: 1, RIGHT: 2, DOWN: 4, LEFT: 8 },

  /** Decode the console's `maze` text into { size, code, cells[y][x] = { UP, DOWN, LEFT, RIGHT } } (true = wall). */
  decode(code, size) {
    if (!Number.isInteger(size) || size < 2 || size > 11 || typeof code !== 'string' ||
      code.length !== size * size || !/^[0-9A-F]+$/i.test(code)) return null;
    const cells = [];
    for (let y = 0; y < size; y++) {
      const row = [];
      for (let x = 0; x < size; x++) {
        const v = parseInt(code[y * size + x], 16);
        row.push({ UP: !!(v & 1), RIGHT: !!(v & 2), DOWN: !!(v & 4), LEFT: !!(v & 8) });
      }
      cells.push(row);
    }
    return { size, code: code.toUpperCase(), cells };
  },

  /** A new random maze (depth-first search, always solvable), same algorithm as the console. */
  generate(size) {
    const B = Maze.BITS, cells = new Array(size * size).fill(15), seen = new Array(size * size).fill(false);
    const stack = [0];
    seen[0] = true;
    while (stack.length) {
      const cur = stack[stack.length - 1], x = cur % size, y = Math.floor(cur / size), next = [];
      if (y > 0 && !seen[cur - size]) next.push([cur - size, B.UP, B.DOWN]);
      if (x + 1 < size && !seen[cur + 1]) next.push([cur + 1, B.RIGHT, B.LEFT]);
      if (y + 1 < size && !seen[cur + size]) next.push([cur + size, B.DOWN, B.UP]);
      if (x > 0 && !seen[cur - 1]) next.push([cur - 1, B.LEFT, B.RIGHT]);
      if (!next.length) { stack.pop(); continue; }
      const [to, side, opposite] = next[Math.floor(Math.random() * next.length)];
      cells[cur] &= ~side; cells[to] &= ~opposite; seen[to] = true;
      stack.push(to);
    }
    return Maze.decode(cells.map((c) => c.toString(16).toUpperCase()).join(''), size);
  },

  /** An open board of `size` (outer walls only): drawn until the console sends its maze. */
  empty(size) {
    const last = size - 1, code = [];
    for (let y = 0; y < size; y++) for (let x = 0; x < size; x++) {
      code.push(((y === 0 ? 1 : 0) | (x === last ? 2 : 0) | (y === last ? 4 : 0) | (x === 0 ? 8 : 0)).toString(16));
    }
    return Maze.decode(code.join('').toUpperCase(), size);
  },

  /** True when the robot can move from (x,y) in `dir` (no wall, stays inside). */
  canMove(maze, x, y, dir) {
    const [dx, dy] = DIRS[dir];
    const nx = x + dx, ny = y + dy;
    return nx >= 0 && ny >= 0 && nx < maze.size && ny < maze.size && !maze.cells[y][x][dir];
  },

  /** Breadth-first search: list of directions from `from` to `to`, or null. */
  shortestPath(maze, from, to) {
    const key = (p) => p.x + ',' + p.y;
    const prev = new Map([[key(from), null]]);
    const queue = [from];
    while (queue.length) {
      const p = queue.shift();
      if (p.x === to.x && p.y === to.y) {
        const path = [];
        for (let k = key(p); prev.get(k); k = key(prev.get(k).from)) path.unshift(prev.get(k).dir);
        return path;
      }
      for (const dir of Object.keys(DIRS)) {
        if (!Maze.canMove(maze, p.x, p.y, dir)) continue;
        const n = { x: p.x + DIRS[dir][0], y: p.y + DIRS[dir][1] };
        if (!prev.has(key(n))) { prev.set(key(n), { from: p, dir }); queue.push(n); }
      }
    }
    return null;
  }
};

/* ---------- 3. SimulatedConsole [SIMULATION ONLY] ----------
 * Behaves like the ESP32 firmware described in protocol v1.1: state machine,
 * timer, RFID, ESP-NOW hand module, Firebase upload queue. It talks only in
 * JSON text, exactly like a WebSocket, so the dashboard cannot tell the difference. */
function createSimulatedConsole() {
  const S = CONFIG.SIM;
  const T = CONFIG.LEVELS[1].seconds;
  let maze = Maze.generate(CONFIG.LEVELS[1].size);
  const goal = { x: maze.size - 1, y: maze.size - 1 };
  const st = {
    state: 'IDLE', playerId: null, playerName: null, sessionId: null,
    timeLeft: T, timeLimit: T, level: 1, mazeSize: maze.size, maze: maze.code,
    robotX: CONFIG.START.x, robotY: CONFIG.START.y, goalX: goal.x, goalY: goal.y,
    moves: 0, wallHits: 0, tilt: 'NONE',
    handConnected: true, firebaseConnected: true, result: null, resultSaved: null
  };
  const clients = new Set();
  /* Results waiting for Firebase, oldest first (protocol §8). The simulation lets
   * this grow without limit so no unsaved result is ever lost. ESP32 firmware TODO:
   * keep the queue in persistent storage (NVS) so it survives a restart, and agree
   * on a bounded overflow policy (for example: stop accepting new games and warn
   * the facilitator when the queue is full, rather than deleting old results). */
  const uploadQueue = [];
  const firebase = {};          // pretend /sessions/<sessionId>
  let lastEnded = null;         // { sessionId, result, resultSaved } shown in IDLE after RESET
  let pauses = 0, activeSec = 0;
  let handPaused = false;       // the pause came from a lost hand link (firmware: handPaused)
  let consoleOnline = true, uploading = false;
  let tiltTimer = null, autoTimer = null, periodicTimer = null;
  let autopilotListener = null;  // SimPanel callback, keeps the button in sync

  /* Autopilot stops at START, ENDED and RESET, so a game never moves on its own. */
  function stopAutopilot() {
    if (!autoTimer) return;
    clearInterval(autoTimer); autoTimer = null;
    if (autopilotListener) autopilotListener(false);
  }

  /* Session counter kept like NVS: survives a page reload (protocol §8). */
  function nextSessionId() {
    let n = 123;
    try { n = parseInt(localStorage.getItem('escapebox.sim.counter'), 10) || 123; } catch (e) { /* storage blocked */ }
    n += 1;
    try { localStorage.setItem('escapebox.sim.counter', String(n)); } catch (e) { /* ignore */ }
    return 'S-' + String(n).padStart(6, '0');
  }

  function emit(obj) {
    const text = JSON.stringify(obj);
    clients.forEach((c) => setTimeout(() => clients.has(c) && c.onText(text), S.LATENCY_MS));
  }
  const sendState = () => emit(Object.assign({ type: 'state' }, st));
  const sendEvent = (event, extra) => emit(Object.assign({ type: 'event', event }, extra));
  const sendAck = (id, cmd, ok, reason) => emit(ok ? { type: 'ack', id, cmd, ok: true } : { type: 'ack', id, cmd, ok: false, reason });

  /* Periodic `state`: 500 ms while RUNNING, 2 s otherwise (protocol §6). */
  function schedulePeriodic() {
    clearTimeout(periodicTimer);
    periodicTimer = setTimeout(() => { if (clients.size) sendState(); schedulePeriodic(); },
      st.state === 'RUNNING' ? S.STATE_RUNNING_MS : S.STATE_IDLE_MS);
  }

  /* One-second game clock. */
  setInterval(() => {
    if (st.state !== 'RUNNING') return;
    st.timeLeft = Math.max(0, st.timeLeft - 1);
    activeSec += 1;
    if (st.timeLeft === 0) endGame('TIMEOUT');
  }, 1000);

  let chosenTime = 0;                    // SET_TIME: seconds for the next game, 0 = the level's usual time

  /* A new maze for `level` (like newMaze() in the firmware). */
  function newMaze(level) {
    const L = CONFIG.LEVELS[level];
    maze = Maze.generate(L.size);
    goal.x = goal.y = L.size - 1;
    Object.assign(st, { level, mazeSize: L.size, maze: maze.code, goalX: goal.x, goalY: goal.y,
      timeLimit: chosenTime || L.seconds, timeLeft: chosenTime || L.seconds, robotX: CONFIG.START.x, robotY: CONFIG.START.y });
  }

  /* Website → console commands (protocol §2). Return a reason string to refuse. */
  const COMMANDS = {
    LEVEL(msg) {                        // difficulty of the next game: only before it starts
      if (st.state !== 'IDLE') return 'INVALID_STATE';
      if (!CONFIG.LEVELS[msg.level]) return 'INVALID_LEVEL';
      newMaze(msg.level);
    },
    SET_TIME(msg) {                      // for the next game, at any level; RESET brings the usual time back
      if (st.state !== 'IDLE') return 'INVALID_STATE';
      if (!Number.isInteger(msg.seconds) || msg.seconds < CONFIG.TIME_MIN || msg.seconds > CONFIG.TIME_MAX) return 'INVALID_TIME';
      chosenTime = st.timeLimit = st.timeLeft = msg.seconds;
    },
    START() {
      if (st.state !== 'IDLE') return 'INVALID_STATE';
      if (!st.playerId) return 'NO_PLAYER';
      stopAutopilot();
      Object.assign(st, {
        state: 'RUNNING', sessionId: nextSessionId(), timeLeft: st.timeLimit,
        robotX: CONFIG.START.x, robotY: CONFIG.START.y, moves: 0, wallHits: 0,
        tilt: 'NONE', result: null, resultSaved: null
      });
      pauses = 0; activeSec = 0; handPaused = false;
    },
    PAUSE() {
      if (st.state !== 'RUNNING') return 'INVALID_STATE';
      st.state = 'PAUSED'; st.tilt = 'NONE'; pauses += 1;
    },
    RESUME() {
      if (st.state !== 'PAUSED') return 'INVALID_STATE';
      st.state = 'WAIT_READY';          // play continues only after CONFIRM
    },
    RESET() {                            // allowed in any state; upload queue untouched
      stopAutopilot();
      handPaused = false;
      chosenTime = 0;
      newMaze(st.level);                 // same level, a new maze
      Object.assign(st, {
        state: 'IDLE', playerId: null, playerName: null, timeLeft: st.timeLimit,
        robotX: CONFIG.START.x, robotY: CONFIG.START.y, moves: 0, wallHits: 0, tilt: 'NONE',
        sessionId: lastEnded ? lastEnded.sessionId : null,
        result: lastEnded ? lastEnded.result : null,
        resultSaved: lastEnded ? lastEnded.resultSaved : null
      });
    }
  };

  function handleText(text) {
    let msg;
    try { msg = JSON.parse(text); } catch (e) { return sendAck(-1, '', false, 'BAD_JSON'); }
    const id = msg && Number.isInteger(msg.id) ? msg.id : -1;
    const cmd = msg && typeof msg.cmd === 'string' ? msg.cmd : '';
    if (!msg || msg.type !== 'command' || !Object.prototype.hasOwnProperty.call(COMMANDS, cmd)) return sendAck(id, cmd, false, 'UNKNOWN_COMMAND');
    const reason = COMMANDS[cmd](msg);
    sendAck(id, cmd, !reason, reason);   // ack first, then state (protocol §2)
    if (!reason) { sendState(); schedulePeriodic(); }
  }

  function endGame(result) {
    stopAutopilot();
    st.state = 'ENDED'; st.result = result; st.tilt = 'NONE'; st.resultSaved = false;
    sendEvent(result === 'SUCCESS' ? 'GOAL_REACHED' : 'TIME_UP');
    // Never drop an unsaved result: in the simulation the queue simply grows.
    // The real firmware must keep the queue in persistent storage (NVS) and
    // define a bounded overflow policy (see the note at uploadQueue above).
    uploadQueue.push({                   // Firebase record, protocol §8
      sessionId: st.sessionId, playerId: st.playerId, playerName: st.playerName,
      puzzle: 'maze', mode: 'movement', level: st.level, mazeSize: st.mazeSize, result,
      durationSec: activeSec, moves: st.moves, wallHits: st.wallHits, pauses, endedAt: Date.now()
    });
    lastEnded = { sessionId: st.sessionId, result, resultSaved: false };
    sendState(); schedulePeriodic(); processQueue();
  }

  /* Upload the oldest result; it leaves the queue only after "Firebase" confirms. */
  function processQueue() {
    if (uploading || !uploadQueue.length || !st.firebaseConnected) return;
    uploading = true;
    setTimeout(() => {
      uploading = false;
      if (!st.firebaseConnected) return;               // failed: the retry loop tries again
      const rec = uploadQueue.shift();
      firebase[rec.sessionId] = rec;                   // same key replaces, never duplicates
      if (lastEnded && lastEnded.sessionId === rec.sessionId) lastEnded.resultSaved = true;
      if (st.sessionId === rec.sessionId) st.resultSaved = true;
      sendEvent('RESULT_SAVED', { sessionId: rec.sessionId });
      sendState();
      processQueue();
    }, S.UPLOAD_DELAY_MS);
  }
  setInterval(processQueue, S.UPLOAD_RETRY_MS);

  /* Inputs from the console's own hardware (RFID, ESP-NOW). Driven by SimPanel. */
  let onNewChip = () => {};
  const passwords = {};                                // simulation only: kept in this page's memory
  const hardware = {
    /* An unregistered chip and its player, as watchNewChip() and `register` in cloud.js. */
    watchNewChip(cb) { onNewChip = cb; },
    async register({ card, name, password }) {
      if (Object.values(S.CARDS).some((n) => n.toLowerCase() === name.toLowerCase()))
        throw Object.assign(new Error(`There is already a player called ${name}. Choose another name.`), { status: 409 });
      S.CARDS[card] = name; passwords[card] = password;
      return { ok: true };
    },
    /* The console's touchscreen login: username (the player's name) and password. */
    passwordLogin(user, password) {
      if (st.state !== 'IDLE') return 'Log in only before a game';
      const card = Object.keys(S.CARDS).find((c) => S.CARDS[c].toLowerCase() === user.trim().toLowerCase());
      if (!card) return 'Player not found';
      if (!passwords[card]) return 'No password yet: use the card';
      if (passwords[card] !== password) return 'Wrong password';
      hardware.scanCard(card);
      return `${S.CARDS[card]} logged in with the password`;
    },
    scanCard(uid) {
      if (st.state !== 'IDLE') return 'ignored';       // cards are read only in IDLE
      const name = S.CARDS[uid];
      if (!name) { sendEvent('CARD_UNKNOWN', { cardId: uid }); onNewChip({ card: uid, at: Date.now() }); return 'unknown'; }
      st.playerId = uid; st.playerName = name;
      sendEvent('PLAYER_IDENTIFIED'); sendState();
      return 'ok';
    },
    tilt(dir) {
      if (!st.handConnected || !DIRS[dir]) return;
      st.tilt = dir;
      clearTimeout(tiltTimer);
      tiltTimer = setTimeout(() => { st.tilt = 'NONE'; }, S.TILT_HOLD_MS);
      if (st.state !== 'RUNNING') return;              // tilt moves the robot only while RUNNING
      if (!Maze.canMove(maze, st.robotX, st.robotY, dir)) {
        st.wallHits += 1; sendEvent('WALL_HIT'); sendState(); return;
      }
      st.robotX += DIRS[dir][0]; st.robotY += DIRS[dir][1]; st.moves += 1;
      if (st.robotX === goal.x && st.robotY === goal.y) endGame('SUCCESS');
      else sendState();
    },
    pressButton() {                                    // CONFIRM over ESP-NOW
      if (!st.handConnected || st.state !== 'WAIT_READY') return false;
      st.state = 'RUNNING'; handPaused = false; sendEvent('PLAYER_READY'); sendState(); schedulePeriodic();
      return true;
    },
    /* Like handLinkLost() / handLinkUp() in the firmware: a running game pauses by
     * itself and continues only through WAIT_READY (link back + button press). */
    setHandConnected(on) {
      if (st.handConnected === on) return;
      st.handConnected = on; if (!on) st.tilt = 'NONE';
      sendEvent(on ? 'HAND_CONNECTED' : 'HAND_DISCONNECTED');
      if (!on && st.state === 'RUNNING') {
        stopAutopilot(); st.state = 'PAUSED'; pauses += 1; handPaused = true; sendEvent('AUTO_PAUSED');
      } else if (!on && st.state === 'WAIT_READY') handPaused = true;
      if (on && handPaused && st.state === 'PAUSED') st.state = 'WAIT_READY';
      sendState(); schedulePeriodic();
    },
    setInternet(on) {
      if (st.firebaseConnected === on) return;
      st.firebaseConnected = on; sendState(); processQueue();
    },
    setConsoleOnline(on) {
      consoleOnline = on;
      if (!on) { const list = [...clients]; clients.clear(); list.forEach((c) => setTimeout(c.onClose, 0)); }
    },
    jumpToLast10() {
      if (!['RUNNING', 'PAUSED', 'WAIT_READY'].includes(st.state)) return false;
      st.timeLeft = Math.min(st.timeLeft, 10); activeSec = st.timeLimit - st.timeLeft; sendState();
      return true;
    },
    /** Returns true when autopilot is now on. Only allowed during a game. */
    setAutopilot(on) {
      stopAutopilot();
      if (!on || !['RUNNING', 'PAUSED', 'WAIT_READY'].includes(st.state)) return false;
      autoTimer = setInterval(() => {
        if (st.state !== 'RUNNING') return;
        const path = Maze.shortestPath(maze, { x: st.robotX, y: st.robotY }, goal);
        if (path && path.length) hardware.tilt(path[0]);
      }, S.AUTOPILOT_MS);
      return true;
    },
    onAutopilotChange(fn) { autopilotListener = fn; },
    recentGames: () => Object.values(firebase).sort((a, b) => b.endedAt - a.endedAt).slice(0, 5),
    info: () => ({ state: st.state, queued: uploadQueue.length, saved: Object.keys(firebase).length })
  };

  /* Open a pretend WebSocket. handlers = { onOpen, onText, onClose }. */
  function connect(handlers) {
    if (!consoleOnline) { setTimeout(handlers.onClose, 400); return null; }
    const client = { onText: handlers.onText, onClose: handlers.onClose };
    setTimeout(() => {
      if (!consoleOnline) return;
      clients.add(client); handlers.onOpen();
      setTimeout(sendState, S.LATENCY_MS);             // protocol §6(a): snapshot on connect
      schedulePeriodic();
    }, 150);
    return {
      send(text) { if (clients.has(client)) setTimeout(() => handleText(text), S.LATENCY_MS); },
      close() { clients.delete(client); }
    };
  }

  return { connect, hardware };
}

/* ---------- 4. ConsoleLink ----------
 * The only place that knows HOW messages travel. The dashboard gets parsed
 * objects through handlers.onMessage and sends objects with link.send().
 * Two transports with the same three callbacks (opened / receive / closed):
 *   - CONFIG.SIMULATION: the SimulatedConsole of section 3
 *   - otherwise: a real WebSocket to wss://<gateway>/ws (protocol v1.1 §1, Task 4)
 * Robustness on the real link:
 *   - reconnect every 3 s after any close or error (§6)
 *   - a connection attempt that hangs is dropped after OPEN_TIMEOUT_MS
 *   - the console sends `state` at least every 2 s (§6 d), so silence for
 *     STALE_MS means the link is dead (e.g. WiFi lost without a TCP close):
 *     the page shows "Disconnected" instead of frozen data, and reconnects
 *   - each attempt has a number; callbacks of an old socket are ignored */
function createConsoleLink(handlers, sim) {
  // Firebase Hosting: the console is reached through the Realtime Database (cloud.js).
  if (window.EscapeCloud && !CONFIG.SIMULATION) {
    if (!Perf.on) return window.EscapeCloud.consoleLink(handlers);
    Perf.useCloud();                                   // developer timings (?debug): same hooks as the WebSocket
    Perf.wsAttempt();
    return window.EscapeCloud.consoleLink({
      onOpen() { Perf.wsOpen(); handlers.onOpen(); },
      onClose() { Perf.wsLost(); handlers.onClose(); },
      onMessage(msg) {
        const rxAt = performance.now();
        Perf.received(msg, rxAt);
        handlers.onMessage(msg);
        Perf.handled(msg, rxAt);
      }
    }, Perf.hook);
  }
  let conn = null, open = false, attempt = 0, lastRx = 0;
  const wsUrl = (OFFLINE_LOCAL ? 'ws://' : 'wss://') + CONSOLE_HOST + CONFIG.WS_PATH;
  let offlineNoticeShown = false;

  /* Offline mode: the access code from the console screen (kept for this tab only). */
  function offlineCode() {
    let code = '';
    try { code = sessionStorage.getItem(OFFLINE_CODE_KEY) || ''; } catch (e) { /* storage blocked */ }
    if (!/^\d{6}$/.test(code)) {
      code = (window.prompt('Offline mode: enter the 6-digit access code shown on the console (hold its BOOT button for 3 seconds).') || '').trim();
      if (!/^\d{6}$/.test(code)) return '';
      try { sessionStorage.setItem(OFFLINE_CODE_KEY, code); } catch (e) { /* ignore */ }
    }
    return code;
  }
  function forgetOfflineCode() { try { sessionStorage.removeItem(OFFLINE_CODE_KEY); } catch (e) { /* ignore */ } }

  function connect() {
    const my = ++attempt;
    const opened = () => { if (my !== attempt) return; open = true; lastRx = Date.now(); Perf.wsOpen(); handlers.onOpen(); };
    const closed = () => {
      if (my !== attempt) return;
      if (open) Perf.wsLost();
      attempt += 1; open = false;
      if (conn) { const c = conn; conn = null; c.close(); }
      handlers.onClose();
      setTimeout(connect, CONFIG.RECONNECT_MS);        // protocol §6: retry every 3 s
    };
    const text = (t, rxAt) => { if (my === attempt && open) { lastRx = Date.now(); receive(t, rxAt); } };
    conn = CONFIG.SIMULATION
      ? sim.connect({ onOpen: opened, onText: text, onClose: closed })
      : openWebSocket(opened, text, closed);
  }

  /* Real console. Returns { send, close } like the simulator's connection. */
  function openWebSocket(opened, text, closed) {
    let ws;
    try {
      Perf.wsAttempt();
      ws = new WebSocket(wsUrl);
    } catch (e) {
      console.warn('ConsoleLink: cannot open', wsUrl, e);
      setTimeout(closed, 0);
      return null;
    }
    const openTimer = setTimeout(() => { if (ws.readyState !== WebSocket.OPEN) closed(); }, CONFIG.OPEN_TIMEOUT_MS);
    ws.onopen = () => {
      clearTimeout(openTimer);
      if (OFFLINE_LOCAL) {                                // sign in before anything else
        const code = offlineCode();
        if (!code) { ws.close(); return; }
        ws.send(JSON.stringify({ type: 'auth', code }));
      }
      opened();
    };
    ws.onmessage = (e) => { const rxAt = Perf.on ? performance.now() : 0; if (typeof e.data === 'string') text(e.data, rxAt); };
    ws.onerror = () => { /* always followed by onclose */ };
    ws.onclose = (event) => {
      clearTimeout(openTimer);
      if (OFFLINE_LOCAL) {
        if (event.code === 4401) forgetOfflineCode();      // wrong or missing code: ask again next time
      } else if (event.code === 4401 || event.code === 4403) {
        location.replace('settings.html');
        return;
      }
      closed();
    };
    return {
      send(t) { if (ws.readyState !== WebSocket.OPEN) return false; ws.send(t); return true; },
      close() {
        clearTimeout(openTimer);
        ws.onopen = ws.onmessage = ws.onerror = ws.onclose = null;
        try { ws.close(); } catch (e) { /* already closed */ }
      }
    };
  }

  /* Dead-link watchdog (real console only). */
  if (!CONFIG.SIMULATION) {
    setInterval(() => {
      if (open && Date.now() - lastRx > CONFIG.STALE_MS) {
        console.warn('ConsoleLink: no message for', CONFIG.STALE_MS, 'ms, reconnecting');
        Perf.wsLost();
        if (conn) { const c = conn; conn = null; c.close(); }
        attempt += 1; open = false;
        handlers.onClose();
        setTimeout(connect, 0);
      }
    }, 1000);
    console.info('ConsoleLink: real console at', wsUrl);
  }

  function receive(text, rxAt) {
    let msg;
    try { msg = JSON.parse(text); } catch (e) { console.warn('Ignored non-JSON game message'); return; }
    if (!msg || typeof msg.type !== 'string') return;
    if (msg.type === 'auth') {                            // offline mode sign-in result
      if (!msg.ok) {
        forgetOfflineCode();
        window.alert(msg.reason === 'LOCKED' ? `Too many wrong codes. Try again in ${msg.retryIn} s.`
          : msg.reason === 'FULL' ? 'Two dashboards are already connected to the console.'
          : 'Wrong access code. Check the code on the console screen (hold BOOT 3 s).');
      }
      return;
    }
    if (msg.type === 'wifi') {                            // offline mode: result of a Wi-Fi change
      const why = { CONFIRM_REQUIRED: 'It was not confirmed.', GAME_RUNNING: 'Finish or reset the game first.',
        INVALID: 'Check the network name and password (8–63 characters).' }[msg.reason] || 'It was refused.';
      window.alert(msg.ok ? `The console is trying “${msg.ssid}”. This page disconnects while it switches.`
        : 'The console did not change its network. ' + why);
      return;
    }
    if (msg.type === 'offline' && msg.ended) {            // internet is back: use the normal dashboard
      if (!offlineNoticeShown) {
        offlineNoticeShown = true;
        window.alert('The console is online again. Join your normal network and open the dashboard' +
          (msg.origin ? ' at ' + msg.origin : '') + '.');
      }
      return;
    }
    if (Perf.on) Perf.received(msg, rxAt);
    handlers.onMessage(msg);
    if (Perf.on) Perf.handled(msg, rxAt);
  }

  connect();
  return {
    send(obj) { if (!open || !conn) return false; return conn.send(JSON.stringify(obj)) !== false; },
    isOpen: () => open
  };
}

/* ---------- 4b. Perf [DEBUG_MODE, developers only] ----------
 * Every interval starts and stops on the browser's own monotonic clock
 * (performance.now()), so the console's clock is never compared with it.
 * Measured here:
 *   ws.cmd->ack            command handed to WebSocket.send -> its `ack` arrives (round trip)
 *   ws.cmd->state_rendered command sent -> the `state` that follows its ok ack is rendered
 *   ws.cmd->next_frame     ... -> the next animation frame (the update is painted right after)
 *   ui.state_rx->rendered  a `state` arrives -> render() finished (DOM updated)
 *   ui.state_rx->next_frame a `state` arrives -> next animation frame (skipped while the tab is hidden)
 *   ws.handshake           new WebSocket() -> open
 *   ws.reconnect_outage    link seen as lost -> open again. After a socket close this
 *                          INCLUDES the configured RECONNECT_MS wait (3000 ms); after the
 *                          STALE_MS watchdog it reconnects at once, but the 6 s of silence
 *                          before the watchdog fired are NOT included. Not a network time.
 * Website on Firebase Hosting (cloud mode) the same metrics are named cloud.*
 * (cloud.cmd->ack = written to RTDB, read by the console's next inbox poll,
 * acked, ack read back: a full round trip through Firebase), plus:
 *   cloud.console_online   page asked for the console link -> first fresh console state
 *   rtdb.connect           page start -> Realtime Database connected (.info/connected)
 *   rtdb.reconnect_outage  RTDB disconnected -> connected again
 *   rtdb.cmd_write_confirmed command handed to the SDK -> the server confirmed the write
 *   hosting.ttfb / hosting.page_load / hosting.asset   Navigation and Resource Timing of
 *                          the page from Firebase Hosting (page.* when served elsewhere)
 *   game.end->result_saved_seen  GOAL_REACHED/TIME_UP event -> RESULT_SAVED event, as
 *                          this browser saw them (both on its clock)
 * Not measured: one-way console->browser time (needs synchronized clocks).
 * Console (DevTools): escapePerf.report(), .reset(), .csv(), .download() (CSV file) */
const Perf = (() => {
  const on = CONFIG.DEBUG_MODE && !CONFIG.SIMULATION;
  const noop = () => {};
  if (CONFIG.DEBUG_MODE && CONFIG.SIMULATION) {
    console.info('[PERF] simulation mode: no measurements (the simulator\'s delays are made up). Open the page from the console with ?debug.');
  }
  if (!on) return { on: false, commandSent: noop, received: noop, handled: noop, wsAttempt: noop, wsOpen: noop, wsLost: noop, useCloud: noop, hook: null };

  const WINDOW = 500;                 // samples kept per metric for the P95
  const metrics = new Map();
  const pending = new Map();          // command id -> { cmd, sentAt }
  let awaitingState = null;           // { sentAt } of the last ok-acked command
  let attemptAt = 0, lostAt = 0;
  let T = 'ws';                       // metric prefix: 'ws' (WebSocket) or 'cloud' (Firebase)
  let endAt = 0;                      // GOAL_REACHED / TIME_UP seen, waiting for RESULT_SAVED

  function record(name, ms) {
    if (!(ms >= 0)) return;
    let m = metrics.get(name);
    if (!m) metrics.set(name, m = { n: 0, sum: 0, min: Infinity, max: 0, ring: [] });
    m.n += 1; m.sum += ms; m.min = Math.min(m.min, ms); m.max = Math.max(m.max, ms);
    m.ring.push(ms); if (m.ring.length > WINDOW) m.ring.shift();
    console.log(`[PERF] ${name} = ${ms.toFixed(2)} ms`);
  }
  function rows() {
    return [...metrics].map(([metric, m]) => {
      const sorted = [...m.ring].sort((a, b) => a - b);
      const p95 = sorted[Math.max(0, Math.ceil(0.95 * sorted.length) - 1)];
      return { metric, n: m.n, avg_ms: +(m.sum / m.n).toFixed(2), min_ms: +m.min.toFixed(2), max_ms: +m.max.toFixed(2),
        p95_ms: +p95.toFixed(2), p95_of: sorted.length + (sorted.length < 20 ? ' (few)' : '') };
    });
  }
  window.escapePerf = {
    report() {
      console.log(`[PERF] report · ${new Date().toLocaleTimeString()} · avg/min/max over all samples, p95 over the last ≤${WINDOW}`);
      console.table(rows());
      console.log('[PERF] ws.reconnect_outage: after a close it includes the ' + CONFIG.RECONNECT_MS + ' ms retry wait; after the ' + CONFIG.STALE_MS + ' ms watchdog it excludes the silent time. One-way latency is not measured.');
    },
    reset() { metrics.clear(); console.log('[PERF] reset'); },
    csv() {
      const text = ['metric,n,avg_ms,min_ms,max_ms,p95_ms'].concat(rows().map((r) =>
        [r.metric, r.n, r.avg_ms, r.min_ms, r.max_ms, r.p95_ms].join(','))).join('\n');
      console.log(text);
      return text;
    },
    /** Saves the CSV as a file (browser download). Nothing is uploaded anywhere. */
    download() {
      const text = this.csv();
      const a = document.createElement('a');
      a.href = URL.createObjectURL(new Blob([text + '\n'], { type: 'text/csv' }));
      a.download = `escapebox-perf-${T}-${new Date().toISOString().replace(/[:.]/g, '-')}.csv`;
      document.body.appendChild(a); a.click(); a.remove();
      setTimeout(() => URL.revokeObjectURL(a.href), 1000);
      return a.download;
    }
  };
  // Page delivery (Firebase Hosting or the console/gateway): browser Navigation and
  // Resource Timing, read once after the load event. Real measurements of this page load.
  const where = /\.web\.app$|\.firebaseapp\.com$/.test(location.hostname) ? 'hosting' : 'page';
  function pageTimings() {
    const nav = performance.getEntriesByType && performance.getEntriesByType('navigation')[0];
    if (nav) {
      if (nav.responseStart > 0) record(where + '.ttfb', nav.responseStart - nav.requestStart);
      if (nav.loadEventEnd > 0) record(where + '.page_load', nav.loadEventEnd - nav.startTime);
    }
    (performance.getEntriesByType ? performance.getEntriesByType('resource') : [])
      .filter((r) => r.name.startsWith(location.origin) && r.duration > 0)
      .forEach((r) => record(where + '.asset', r.duration));
  }
  if (document.readyState === 'complete') setTimeout(pageTimings, 0);
  else window.addEventListener('load', () => setTimeout(pageTimings, 0), { once: true });
  console.info('[PERF] DEBUG_MODE on. Measurements print here. Use escapePerf.report() / .csv() / .reset()');

  const afterFrame = (fn) => requestAnimationFrame(() => fn(performance.now()));
  return {
    on: true,
    commandSent(id, cmd) { pending.set(id, { cmd, sentAt: performance.now() }); },
    /** A message arrived (rxAt taken in onmessage, before JSON.parse). */
    received(msg, rxAt) {
      if (msg.type === 'event') {
        if (msg.event === 'GOAL_REACHED' || msg.event === 'TIME_UP') endAt = rxAt;
        else if (msg.event === 'RESULT_SAVED' && endAt) { record('game.end->result_saved_seen', rxAt - endAt); endAt = 0; }
        return;
      }
      if (msg.type !== 'ack') return;
      const p = pending.get(msg.id);
      if (!p) return;
      pending.delete(msg.id);
      record(T + '.cmd->ack', rxAt - p.sentAt);
      if (msg.ok) awaitingState = { sentAt: p.sentAt };
    },
    /** The dashboard finished handling the message (render() is synchronous). */
    handled(msg, rxAt) {
      if (msg.type !== 'state') return;
      const done = performance.now();
      record('ui.state_rx->rendered', done - rxAt);
      const cmd = awaitingState;
      awaitingState = null;
      if (cmd) record(T + '.cmd->state_rendered', done - cmd.sentAt);
      if (document.hidden) return;              // hidden tabs pause animation frames: not a real delay
      afterFrame((t) => {
        record('ui.state_rx->next_frame', t - rxAt);
        if (cmd) record(T + '.cmd->next_frame', t - cmd.sentAt);
      });
    },
    wsAttempt() { attemptAt = performance.now(); },
    wsOpen() {
      const now = performance.now();
      if (attemptAt) record(T === 'cloud' ? 'cloud.console_online' : 'ws.handshake', now - attemptAt);
      if (lostAt) record(T + '.reconnect_outage', now - lostAt);
      attemptAt = 0; lostAt = 0;
    },
    wsLost() { if (!lostAt) lostAt = performance.now(); pending.clear(); awaitingState = null; },
    useCloud() { T = 'cloud'; },
    /** For cloud.js: Firebase timings measured there (rtdb.*), on this browser's clock. */
    hook: (name, ms) => record(name, ms)
  };
})();

/* ---------- 5. Dashboard (UI) ---------- */
function createDashboard() {
  const $ = (id) => document.getElementById(id);
  const ui = {};
  [
    'sessionId', 'playerBox', 'playerAvatar', 'playerName', 'playerCard', 'playerStatus', 'playerStatusText',
    'connConsole', 'connConsoleVal', 'connHand', 'connHandVal', 'connFirebase', 'connFirebaseVal',
    'statePill', 'banner', 'bannerTitle', 'bannerText', 'lastEvent',
    'board', 'boardInner', 'floor', 'walls', 'wallsGlow', 'trail', 'trailDots', 'robot', 'robotFace', 'reactor',
    'mazeCoords', 'tiltText', 'historyList', 'historyNote',
    'timer', 'timerDigits', 'timerNote', 'timerBar', 'timerFill',
    'statMoves', 'statHits', 'statTime', 'statPauses',
    'btnStart', 'btnPause', 'btnResume', 'btnReset', 'ctrlHint', 'levelNote',
    'btnTime', 'timeDialog', 'timeForm', 'timeClose', 'timeNow', 'timeMin', 'timeSec', 'timeMsg', 'timeCancel', 'timeConfirm',
    'resultBox', 'resultTitle', 'resultGrid', 'resSession', 'resPlayer', 'resTime', 'resMoves', 'resHits', 'saveStatus', 'saveText',
    'resetDialog', 'resetText', 'endDialog', 'endCard', 'endTitle', 'endText', 'endTime', 'endMoves', 'endHits', 'toast'
  ].forEach((id) => { ui[id] = $(id); });
  const dpadCells = document.querySelectorAll('#dpad [data-dir]');
  const levelBtns = document.querySelectorAll('#levelPicker [data-level]');
  let maze = Maze.empty(CONFIG.LEVELS[1].size);       // the console's maze arrives with its first `state`
  let CELL = 500 / maze.size;                          // board drawing units per cell

  let link = null;
  let st = null;                // last `state` from the console
  let connected = false;
  let awaitingState = true;     // protocol §6: buttons stay off until the first `state`
  let nextId = 1;
  let history = [];             // robot positions of the current game, { x, y, jump } (gap G2)
  let historyGaps = false;      // true when some moves were missed (e.g. while disconnected)
  let lastMoves = 0;            // `moves` in the previous state, to detect missed moves
  let pausesSeen = 0;           // gap G3
  let snapshot = null;          // last finished game (gap G5)
  let facingLeft = false;
  let toastTimer = null;
  let timeRequest = null;       // { id, seconds } of a SET_TIME waiting for its ack

  const setText = (node, text) => { if (node.textContent !== text) node.textContent = text; };
  /** True when (x,y) is one step from `from` with no wall in between. */
  const isLegalStep = (from, x, y) => Object.keys(DIRS).some((d) =>
    from.x + DIRS[d][0] === x && from.y + DIRS[d][1] === y && Maze.canMove(maze, from.x, from.y, d));
  const nameOf = () => (st && st.playerName) || 'the player';

  /* --- Board drawing (again whenever the console sends a new maze) --- */
  function buildBoard() {
    CELL = 500 / maze.size;
    let floor = '';
    for (let y = 0; y < maze.size; y++) {
      for (let x = 0; x < maze.size; x++) {
        floor += `<rect class="cell" x="${x * CELL + 5}" y="${y * CELL + 5}" width="${CELL - 10}" height="${CELL - 10}" rx="10"/>`;
      }
    }
    const sx = CONFIG.START.x * CELL, sy = CONFIG.START.y * CELL;
    floor += `<rect class="start-pad" x="${sx + 10}" y="${sy + 10}" width="${CELL - 20}" height="${CELL - 20}" rx="12"/>`;
    const label = Math.min(14, CELL * 0.2);              // smaller on 9x9 and 11x11 boards
    floor += `<text class="start-label" x="${sx + CELL / 2}" y="${sy + CELL * 0.5 + label * 0.35}" text-anchor="middle" style="font-size:${label.toFixed(1)}px;letter-spacing:${CELL < 60 ? 0 : '.12em'}">START</text>`;
    ui.floor.innerHTML = floor;

    let d = 'M0 0H500V500H0Z';                          // outer wall
    maze.cells.forEach((row, y) => row.forEach((c, x) => {
      if (y > 0 && c.UP) d += `M${x * CELL} ${y * CELL}h${CELL}`;
      if (x > 0 && c.LEFT) d += `M${x * CELL} ${y * CELL}v${CELL}`;
    }));
    ui.walls.setAttribute('d', d);
    ui.wallsGlow.setAttribute('d', d);
    const size = 100 / maze.size + '%';
    [ui.robot, ui.reactor].forEach((t) => { t.style.width = size; t.style.height = size; });
  }

  /* --- Messages from ConsoleLink --- */
  function onOpen() { connected = true; awaitingState = true; render(); }
  function onClose() { connected = false; awaitingState = true; render(); }

  function onMessage(msg) {
    if (msg.type === 'state') onState(msg);
    else if (msg.type === 'event') onEvent(msg);
    else if (msg.type === 'ack') onAck(msg);
  }

  function onState(next) {
    // The console's maze (level 1-3: 7x7, 9x9, 11x11). A new one is drawn at once.
    let board = maze;
    if (typeof next.maze === 'string' && next.maze !== maze.code) {
      const decoded = Maze.decode(next.maze, next.mazeSize);
      if (!decoded) return;
      board = decoded;
    } else if (!next.maze && Number.isInteger(next.mazeSize) && next.mazeSize !== maze.size) {
      board = Maze.empty(next.mazeSize);                // e.g. the placeholder state of a gateway
      if (!board) return;
    }
    // Trail coordinates are interpolated into SVG and the history list.
    if (![next.robotX, next.robotY, next.goalX, next.goalY].every(n =>
      Number.isInteger(n) && n >= 0 && n < board.size)) return;
    if (board !== maze) {
      maze = board;
      buildBoard();
      history = []; historyGaps = false;               // a new maze means a new board
    }
    const prev = st;
    st = next; awaitingState = false;

    // Movement history (gap G2) and pause count (gap G3)
    const newGame = next.state !== 'IDLE' && next.sessionId && (!prev || prev.sessionId !== next.sessionId);
    if (next.state === 'IDLE') {
      history = []; historyGaps = false; lastMoves = 0; pausesSeen = 0; facingLeft = false;
    } else if (newGame) {
      history = [{ x: next.robotX, y: next.robotY, jump: next.moves > 0 }];
      historyGaps = next.moves > 0;      // joined mid-game: the earlier moves are unknown
      lastMoves = next.moves; pausesSeen = 0; facingLeft = false;
    } else {
      // A line is drawn only for exactly one legal step. Anything else (several
      // moves between two updates, e.g. after a reconnect) starts a new segment.
      const last = history[history.length - 1];
      const moved = next.moves - lastMoves;
      const changed = !last || last.x !== next.robotX || last.y !== next.robotY;
      if (changed || moved > 0) {
        const oneStep = !!last && moved === 1 && isLegalStep(last, next.robotX, next.robotY);
        if (!oneStep) historyGaps = true;
        if (last && next.robotX !== last.x) facingLeft = next.robotX < last.x;
        history.push({ x: next.robotX, y: next.robotY, jump: !oneStep });
      }
      lastMoves = next.moves;
    }
    if (prev && prev.state === 'RUNNING' && next.state === 'PAUSED') pausesSeen += 1;

    // Result snapshot (gap G5)
    if (next.state === 'ENDED' && (!snapshot || snapshot.sessionId !== next.sessionId)) {
      snapshot = {
        sessionId: next.sessionId, result: next.result, player: next.playerName,
        time: next.timeLimit - next.timeLeft, moves: next.moves, wallHits: next.wallHits, saved: next.resultSaved
      };
      if (prev && prev.state !== 'ENDED') showEnd(snapshot);
    } else if (!snapshot && next.result) {
      snapshot = { sessionId: next.sessionId, result: next.result, saved: next.resultSaved };   // e.g. after a reload
    }
    if (snapshot && next.sessionId === snapshot.sessionId && next.resultSaved !== null) snapshot.saved = next.resultSaved;

    render();
  }

  const EVENT_TEXT = {
    PLAYER_IDENTIFIED: () => 'Player identified',
    CARD_UNKNOWN: () => 'Unregistered or inactive chip',
    WALL_HIT: () => 'The robot bumped into a wall',
    PLAYER_READY: () => `${nameOf()} pressed the button – game running again`,
    GOAL_REACHED: () => 'The robot reached the reactor!',
    TIME_UP: () => 'Time is up',
    HAND_DISCONNECTED: () => 'Hand module disconnected',
    AUTO_PAUSED: () => 'Game paused automatically: the hand module lost its connection',
    HAND_CONNECTED: () => 'Hand module connected again',
    RESULT_SAVED: (e) => `Result ${e.sessionId || ''} saved to Firebase`
  };

  function onEvent(ev) {
    const make = EVENT_TEXT[ev.event];
    const text = make ? make(ev) : `Event: ${ev.event}`;
    const b = document.createElement('b');
    b.textContent = text;
    ui.lastEvent.replaceChildren('Last event: ', b, ' · ' + new Date().toLocaleTimeString([], { hour: '2-digit', minute: '2-digit', second: '2-digit' }));

    if (ev.event === 'WALL_HIT') pulse(ui.robot, 'bump', 450), pulse(ui.board, 'hit', 450);
    if (ev.event === 'PLAYER_IDENTIFIED') pulse(ui.playerBox, 'flash', 1000);
    if (ev.event === 'CARD_UNKNOWN' || ev.event === 'HAND_DISCONNECTED' || ev.event === 'AUTO_PAUSED') toast(text, 'warn');
    if (ev.event === 'PLAYER_READY' || ev.event === 'HAND_CONNECTED' || ev.event === 'RESULT_SAVED') toast(text);
    if (ev.event === 'RESULT_SAVED' && snapshot && snapshot.sessionId === ev.sessionId) { snapshot.saved = true; render(); }
  }

  const ACK_TEXT = {
    FORBIDDEN: 'You do not have access to this session.',
    SYNC_REQUIRED: 'Waiting for the console to sync. Log the player in again after it syncs.',
    CONFIRM_REQUIRED: 'Confirm the reset to continue.',
    NO_PLAYER: 'Log a player in on the console before starting.',
    INVALID_STATE: 'That action is not available right now.',
    INVALID_TIME: 'Choose a time from 00:30 to 60:00.',
    INVALID_LEVEL: 'Choose level 1, 2 or 3.',
    UNKNOWN_COMMAND: 'The console did not recognise the command.',
    BAD_JSON: 'The console could not read the message.',
    RESULTS_QUEUE_FULL: '5 finished games are still waiting for upload. Connect the console to the internet before starting a new game.'
  };
  function onAck(a) {
    const asked = timeRequest && a.id === timeRequest.id ? timeRequest : null;
    if (asked) timeRequest = null;
    if (asked && a.ok) toast(`Game time set to ${mmss(asked.seconds)}`);
    else if (asked && a.reason === 'UNKNOWN_COMMAND') toast('This console needs its new software before the time can be changed.', 'warn');
    else if (!a.ok) toast(ACK_TEXT[a.reason] || 'The console refused the command.', 'warn');
  }

  function sendCommand(cmd, extra) {
    const id = nextId++;
    Perf.commandSent(id, cmd);
    if (!link || !link.send({ type: 'command', cmd, id, ...(cmd === 'RESET' ? { confirm: true } : {}), ...extra })) {
      toast('Not connected to the console.', 'warn');
      return null;
    }
    return id;
  }

  /* --- Small helpers --- */
  function pulse(node, cls, ms) {
    node.classList.remove(cls); void node.offsetWidth; node.classList.add(cls);
    setTimeout(() => node.classList.remove(cls), ms);
  }
  function toast(text, tone) {
    clearTimeout(toastTimer);
    ui.toast.dataset.tone = tone || 'info';
    ui.toast.textContent = text;
    ui.toast.classList.add('show');
    toastTimer = setTimeout(() => { ui.toast.classList.remove('show'); setTimeout(() => { if (!ui.toast.classList.contains('show')) ui.toast.textContent = ''; }, 300); }, 4000);
  }

  /* --- Rendering: everything on screen is derived from `st` --- */
  function render() {
    document.body.classList.toggle('offline', !connected);
    setText(ui.sessionId, (st && st.sessionId) || '—');
    renderConnections(); renderPlayer(); renderStatus(); renderMaze();
    renderTimer(); renderStats(); renderControls(); renderTime(); renderResult();
  }

  function setConn(row, val, status, text) { row.dataset.status = status; setText(val, text); }
  function renderConnections() {
    setConn(ui.connConsole, ui.connConsoleVal, connected ? 'ok' : 'off', connected ? 'Connected' : 'Reconnecting…');
    if (!connected || !st) {
      setConn(ui.connHand, ui.connHandVal, 'unknown', 'Unknown');
      setConn(ui.connFirebase, ui.connFirebaseVal, 'unknown', 'Unknown');
      return;
    }
    setConn(ui.connHand, ui.connHandVal, st.handConnected ? 'ok' : 'off', st.handConnected ? 'Linked' : 'Disconnected');
    setConn(ui.connFirebase, ui.connFirebaseVal, st.firebaseConnected ? 'ok' : 'warn', st.firebaseConnected ? 'Online' : 'Offline');
  }

  function renderPlayer() {
    const has = !!(st && st.playerId);
    ui.playerBox.toggleAttribute('data-empty', !has);
    setText(ui.playerAvatar, has ? st.playerName.charAt(0).toUpperCase() : '?');
    setText(ui.playerName, has ? st.playerName : 'No player yet');
    setText(ui.playerCard, has ? `ID ${st.playerId}` : 'Waiting for a login');
    ui.playerStatus.dataset.tone = has ? 'ok' : 'wait';
    setText(ui.playerStatusText, has ? 'Logged in on the console'
      : (!st || st.state === 'IDLE') ? 'Ask the player to log in on the console: chip or password'
        : 'Login is possible only while the game is idle');
  }

  function statusInfo() {
    if (!connected) return { pill: 'OFFLINE', label: 'Offline', tone: 'alert', title: 'Console disconnected', text: 'Trying to reconnect every 3 seconds. The game keeps running on the console.' };
    if (!st) return { pill: 'OFFLINE', label: 'Connecting', tone: 'idle', title: 'Connecting to the console…', text: 'Waiting for the first status update.' };
    const n = nameOf();
    const handOff = !st.handConnected;
    switch (st.state) {
      case 'IDLE':
        return st.playerId
          ? { pill: 'IDLE', label: 'Idle', tone: 'idle', title: 'Ready for launch', text: `${n} is signed in. Press Start to begin the mission.` }
          : { pill: 'IDLE', label: 'Idle', tone: 'idle', title: 'Waiting for a player', text: 'Ask the player to log in on the console with a chip or a password.' };
      case 'RUNNING':
        return handOff
          ? { pill: 'RUNNING', label: 'Running', tone: 'warn', title: 'Hand module disconnected', text: 'The robot cannot move until the hand module is linked again. You can pause the game.' }
          : { pill: 'RUNNING', label: 'Running', tone: 'idle', title: 'Mission in progress', text: `${n} is guiding the repair robot to the energy reactor.` };
      case 'PAUSED':
        return { pill: 'PAUSED', label: 'Paused', tone: 'warn', title: 'Game paused', text: `The timer and the maze are frozen. Press Resume when ${n} is ready.` };
      case 'WAIT_READY':
        return handOff
          ? { pill: 'WAIT_READY', label: 'Waiting for player', tone: 'warn', title: 'Waiting for the hand module', text: 'The hand module must reconnect before the player can confirm.' }
          : { pill: 'WAIT_READY', label: 'Waiting for player', tone: 'warn', title: `Waiting for ${n}`, text: `Ask ${n} to press the button on the hand module to continue.` };
      case 'ENDED':
        return st.result === 'SUCCESS'
          ? { pill: 'SUCCESS', label: 'Success', tone: 'success', title: 'Power restored!', text: `${n} guided the robot to the reactor. Press Reset to prepare the next game.` }
          : { pill: 'TIMEOUT', label: 'Time up', tone: 'alert', title: 'Time is up', text: 'The station is still dark. Press Reset to prepare another try.' };
      default:
        return { pill: 'OFFLINE', label: st.state, tone: 'alert', title: 'Unknown state', text: `The console reported "${st.state}".` };
    }
  }

  function renderStatus() {
    const s = statusInfo();
    ui.statePill.dataset.state = s.pill;
    setText(ui.statePill, s.label);
    ui.banner.dataset.tone = s.tone;
    setText(ui.bannerTitle, s.title);                  // live region: changes are announced once
    setText(ui.bannerText, s.text);
  }

  function renderMaze() {
    const x = st ? st.robotX : CONFIG.START.x, y = st ? st.robotY : CONFIG.START.y;
    const gx = st ? st.goalX : maze.size - 1, gy = st ? st.goalY : maze.size - 1;
    ui.robot.style.transform = `translate(${x * 100}%, ${y * 100}%)`;
    ui.reactor.style.transform = `translate(${gx * 100}%, ${gy * 100}%)`;
    ui.robotFace.classList.toggle('left', facingLeft);
    ui.robot.classList.toggle('idle', !st || st.state === 'IDLE');
    ui.board.classList.toggle('powered', !!st && st.state === 'ENDED' && st.result === 'SUCCESS');

    // One path, with "M" (move without drawing) wherever moves were missed
    ui.trail.setAttribute('d', history.map((p, i) =>
      `${i === 0 || p.jump ? 'M' : 'L'}${(p.x + 0.5) * CELL} ${(p.y + 0.5) * CELL}`).join(''));
    ui.trailDots.innerHTML = history.slice(0, -1)
      .map((p) => `<circle class="trail-dot" cx="${(p.x + 0.5) * CELL}" cy="${(p.y + 0.5) * CELL}" r="7"/>`).join('');

    const moves = st ? st.moves : 0;
    ui.boardInner.setAttribute('aria-label',
      `Maze, ${maze.size} by ${maze.size}. Robot at column ${x}, row ${y}. Reactor at column ${gx}, row ${gy}. ${moves} moves so far.`);
    setText(ui.mazeCoords, `Robot (${x}, ${y}) → Reactor (${gx}, ${gy})`);

    const tilt = st && connected ? st.tilt : 'NONE';
    dpadCells.forEach((c) => c.classList.toggle('on', c.dataset.dir === tilt));
    setText(ui.tiltText, tilt);

    const shown = history.slice(-10);
    const html = shown.map((p, i) => {
      const isNow = i === shown.length - 1;
      const isStart = history.length <= 10 && i === 0 && !p.jump;
      const label = isStart ? `Start (${p.x},${p.y})` : `(${p.x},${p.y})`;
      const gap = p.jump ? '<li class="gap" aria-label="Missed moves">⋯</li>' : '';
      return `${gap}<li${isNow ? ' class="now" aria-current="step"' : ''}>${label}</li>`;
    }).join('');
    if (ui.historyList.innerHTML !== html) ui.historyList.innerHTML = html;
    let note = moves ? `${moves} move${moves > 1 ? 's' : ''}` : 'No moves yet';
    if (history.length > 10) note += ' · last 10 positions shown';
    if (historyGaps) note += ' · History incomplete: some moves were missed while the console was disconnected.';
    setText(ui.historyNote, note);
    ui.historyNote.classList.toggle('warn', historyGaps);
  }

  function renderTimer() {
    const limit = st ? st.timeLimit : CONFIG.TIME_LIMIT;
    const left = st ? st.timeLeft : limit;
    let tone = 'idle', note = 'Waiting for the console';
    if (st) {
      if (st.state === 'IDLE') note = `Ready · ${mmss(limit)} per game` + (CONFIG.LEVELS[st.level] ? ` · ${CONFIG.LEVELS[st.level].name}` : '');
      else if (st.state === 'ENDED') { tone = 'ended'; note = st.result === 'SUCCESS' ? `Finished with ${mmss(left)} to spare` : 'Time ran out'; }
      else if (st.state === 'PAUSED' || st.state === 'WAIT_READY') { tone = 'frozen'; note = 'Timer frozen'; }
      else if (left <= 30) { tone = 'low'; note = 'Less than 30 seconds left'; }
      else { tone = 'run'; note = `${mmss(limit - left)} played`; }
    }
    ui.timer.dataset.tone = tone;
    setText(ui.timerDigits, mmss(left));
    setText(ui.timerNote, note);
    ui.timerFill.style.width = (limit ? (left / limit) * 100 : 0) + '%';
    ui.timerBar.setAttribute('aria-valuemax', limit);
    ui.timerBar.setAttribute('aria-valuenow', left);
    ui.timerBar.setAttribute('aria-valuetext', `${mmss(left)} left`);
  }

  function renderStats() {
    const inGame = st && st.state !== 'IDLE';
    setText(ui.statMoves, String(inGame ? st.moves : 0));
    setText(ui.statHits, String(inGame ? st.wallHits : 0));
    setText(ui.statTime, mmss(inGame ? st.timeLimit - st.timeLeft : 0));   // gap G4
    setText(ui.statPauses, String(inGame ? pausesSeen : 0));
  }

  function renderControls() {
    const ready = connected && !awaitingState && !!st;
    const btns = { start: ui.btnStart, pause: ui.btnPause, resume: ui.btnResume, reset: ui.btnReset };
    const focusedWasEnabled = Object.values(btns).find((b) => b === document.activeElement && !b.disabled);
    btns.start.disabled = !(ready && st.state === 'IDLE' && st.playerId);
    btns.pause.disabled = !(ready && st.state === 'RUNNING');
    btns.resume.disabled = !(ready && st.state === 'PAUSED');
    btns.reset.disabled = !ready;
    // Difficulty: chosen before the game, locked from Start until Reset.
    const level = st && CONFIG.LEVELS[st.level] ? st.level : 0;
    const canPick = ready && st.state === 'IDLE';
    levelBtns.forEach((b) => {
      b.disabled = !canPick;
      b.setAttribute('aria-pressed', String(Number(b.dataset.level) === level));
    });
    const L = CONFIG.LEVELS[level];
    setText(ui.levelNote, !L ? 'Difficulty appears when the console is connected.'
      : `Level ${level} · ${L.name}: ${st.mazeSize}×${st.mazeSize} maze, ${mmss(st.timeLimit)}` +
        (canPick ? '' : ' · locked until Reset'));
    // Keep keyboard focus on a useful control when the pressed one switches off
    if (focusedWasEnabled && focusedWasEnabled.disabled) {
      const next = [btns.pause, btns.resume, btns.start, btns.reset].find((b) => !b.disabled);
      if (next) next.focus();
    }
    let hint = 'Controls switch on when the console is connected.';
    if (ready) {
      hint = {
        IDLE: st.playerId ? `Press Start when ${nameOf()} is ready.` : 'Start unlocks once a player is logged in.',
        RUNNING: 'Pause freezes the timer and the maze.',
        PAUSED: st.handConnected ? 'Resume asks the player to confirm with the hand-module button.'
          : 'Paused automatically: the hand module is disconnected. When it reconnects, the player presses its button to continue.',
        WAIT_READY: st.handConnected ? 'Waiting for the hand-module button. Reset is still available.'
          : 'Waiting for the hand module to reconnect, then for its button. Reset is still available.',
        ENDED: 'Press Reset to prepare the next game. The result is kept for upload.'
      }[st.state] || '';
    }
    setText(ui.ctrlHint, hint);
  }

  function renderResult() {
    const s = snapshot;
    ui.resultBox.dataset.kind = s ? s.result : 'none';
    ui.resultGrid.hidden = !s;
    if (!s) {
      setText(ui.resultTitle, 'No finished game yet');
      ui.saveStatus.dataset.save = 'none';
      setText(ui.saveText, 'Nothing to save yet');
      return;
    }
    setText(ui.resultTitle, s.result === 'SUCCESS' ? 'Station saved · SUCCESS' : 'Time ran out · TIMEOUT');
    setText(ui.resSession, s.sessionId || '—');
    setText(ui.resPlayer, s.player || '—');
    setText(ui.resTime, s.time != null ? mmss(s.time) : '—');
    setText(ui.resMoves, s.moves != null ? String(s.moves) : '—');
    setText(ui.resHits, s.wallHits != null ? String(s.wallHits) : '—');
    const online = st && st.firebaseConnected;
    ui.saveStatus.dataset.save = s.saved ? 'ok' : 'wait';
    setText(ui.saveText, s.saved ? 'Saved to Firebase'
      : online ? 'Uploading to Firebase…' : 'Waiting for internet · kept on the console');
  }

  /* --- End-of-game dialog --- */
  function showEnd(s) {
    const success = s.result === 'SUCCESS';
    const n = s.player || 'The player';
    ui.endCard.dataset.result = s.result;
    setText(ui.endTitle, success ? 'Power restored!' : 'Time is up');
    setText(ui.endText, success
      ? `${n} guided the repair robot to the energy reactor. The space station's lights are back on!`
      : `The robot did not reach the reactor in time. Great effort, ${n} – the station is ready for another try.`);
    setText(ui.endTime, mmss(s.time));
    setText(ui.endMoves, String(s.moves));
    setText(ui.endHits, String(s.wallHits));
    if (ui.resetDialog.open) ui.resetDialog.close('cancel');
    ui.endCard.classList.remove('play');
    if (typeof ui.endDialog.showModal === 'function') ui.endDialog.showModal();
    else ui.endDialog.setAttribute('open', '');
    void ui.endCard.offsetWidth;                        // restart the animation
    ui.endCard.classList.add('play');
  }

  /* --- Reset with confirmation --- */
  function askReset() {
    const inGame = st && ['RUNNING', 'PAUSED', 'WAIT_READY'].includes(st.state);
    const text = inGame
      ? 'The current game will stop and its result will not be saved. The player will be signed out.'
      : st && st.state === 'ENDED'
        ? 'The finished result is kept and will still be uploaded to Firebase. The player will be signed out.'
        : st && st.playerId ? 'The player will be signed out.' : 'The console will go back to idle.';
    setText(ui.resetText, text);
    if (typeof ui.resetDialog.showModal === 'function') {
      ui.resetDialog.returnValue = '';
      ui.resetDialog.showModal();
    } else if (window.confirm('Reset the game? ' + text)) sendCommand('RESET');
  }

  /* --- Time limit of the next game: optional, only while IDLE --- */
  const canSetTime = () => connected && !awaitingState && !!st && st.state === 'IDLE';
  /** Seconds typed in the panel, or null when they are not a time from TIME_MIN to TIME_MAX. */
  function typedTime() {
    const read = (input) => (/^\d{1,2}$/.test(input.value.trim()) ? Number(input.value) : NaN);
    const min = read(ui.timeMin), sec = read(ui.timeSec), total = min * 60 + sec;
    return sec < 60 && total >= CONFIG.TIME_MIN && total <= CONFIG.TIME_MAX ? total : null;
  }
  function renderTime() {
    const ready = canSetTime();
    ui.btnTime.disabled = !ready;
    if (!ui.timeDialog.open) return;
    const seconds = typedTime();
    if (st) setText(ui.timeNow, mmss(st.timeLimit));
    ui.timeConfirm.disabled = !ready || seconds === null;
    setText(ui.timeConfirm, seconds === null ? 'Confirm' : `Confirm ${mmss(seconds)}`);
    setText(ui.timeMsg, !connected ? 'Not connected to the console.'
      : !ready ? 'The time can be changed only before a game starts.'
        : seconds === null ? `Choose a time from ${mmss(CONFIG.TIME_MIN)} to ${mmss(CONFIG.TIME_MAX)}.` : '');
  }
  function openTime() {
    if (!canSetTime()) return;
    ui.timeMin.value = String(Math.floor(st.timeLimit / 60));
    ui.timeSec.value = String(st.timeLimit % 60).padStart(2, '0');
    if (typeof ui.timeDialog.showModal === 'function') ui.timeDialog.showModal();
    else ui.timeDialog.setAttribute('open', '');
    renderTime();
    ui.timeMin.focus(); ui.timeMin.select();
  }
  function closeTime() {
    if (typeof ui.timeDialog.close === 'function') ui.timeDialog.close();
    else ui.timeDialog.removeAttribute('open');
  }
  function confirmTime(e) {
    e.preventDefault();
    const seconds = typedTime();
    if (seconds === null || !canSetTime()) return;
    closeTime();
    const id = sendCommand('SET_TIME', { seconds });
    if (id !== null) timeRequest = { id, seconds };
  }

  /* --- Wire up --- */
  buildBoard();
  ui.btnStart.addEventListener('click', () => sendCommand('START'));
  ui.btnPause.addEventListener('click', () => sendCommand('PAUSE'));
  ui.btnResume.addEventListener('click', () => sendCommand('RESUME'));
  ui.btnReset.addEventListener('click', askReset);
  ui.btnTime.addEventListener('click', openTime);
  ui.timeForm.addEventListener('submit', confirmTime);
  ui.timeForm.addEventListener('input', renderTime);
  [ui.timeCancel, ui.timeClose].forEach((b) => b.addEventListener('click', closeTime));
  levelBtns.forEach((b) => b.addEventListener('click', () => {
    const level = Number(b.dataset.level);
    if (!st || st.state !== 'IDLE' || st.level === level) return;
    sendCommand('LEVEL', { level });
  }));
  ui.resetDialog.addEventListener('close', () => { if (ui.resetDialog.returnValue === 'reset') sendCommand('RESET'); });
  ui.endDialog.addEventListener('close', () => ui.endCard.classList.remove('play'));
  render();

  return { attach(l) { link = l; }, onOpen, onClose, onMessage };
}

/* ---------- 6. SimPanel [SIMULATION ONLY] ---------- */
function createSimPanel(sim) {
  const hw = sim.hardware;
  const panel = document.getElementById('simPanel');
  const info = document.getElementById('simInfo');
  const auto = document.getElementById('simAuto');
  let note = '';
  panel.hidden = false;

  const say = (text) => { note = text; refresh(); };
  function refresh() {
    const i = hw.info();
    info.textContent = `${note ? note + ' · ' : ''}Firebase: ${i.saved} saved, ${i.queued} waiting`;
  }

  panel.querySelectorAll('[data-card]').forEach((b) => b.addEventListener('click', () => {
    const r = hw.scanCard(b.dataset.card);
    say(r === 'ignored' ? 'Card ignored: cards are read only while idle' : `Card ${b.dataset.card} scanned`);
  }));

  const tiltButtons = {};
  panel.querySelectorAll('[data-tilt]').forEach((b) => {
    tiltButtons[b.dataset.tilt] = b;
    b.addEventListener('click', () => hw.tilt(b.dataset.tilt));
  });
  const confirmBtn = document.getElementById('simConfirm');
  confirmBtn.addEventListener('click', () => say(hw.pressButton() ? 'Hand-module button pressed' : 'Button press ignored (only used in WAIT_READY)'));

  document.getElementById('simLogin').addEventListener('click', () => {
    const user = document.getElementById('simUser'), pass = document.getElementById('simPass');
    say(hw.passwordLogin(user.value, pass.value));
    pass.value = '';
  });

  const showAutopilot = (on) => {
    auto.setAttribute('aria-pressed', String(on));
    auto.textContent = 'Autopilot: ' + (on ? 'on' : 'off');
  };
  auto.addEventListener('click', () => {
    const want = auto.getAttribute('aria-pressed') !== 'true';
    const on = hw.setAutopilot(want);
    showAutopilot(on);
    if (want && !on) say('Autopilot works only during a game');
  });
  hw.onAutopilotChange((on) => { showAutopilot(on); if (!on) say('Autopilot switched off'); });
  document.getElementById('simConsole').addEventListener('change', (e) => hw.setConsoleOnline(e.target.checked));
  document.getElementById('simHand').addEventListener('change', (e) => hw.setHandConnected(e.target.checked));
  document.getElementById('simNet').addEventListener('change', (e) => hw.setInternet(e.target.checked));
  document.getElementById('simLast10').addEventListener('click', () => say(hw.jumpToLast10() ? 'Jumped to the last 10 seconds' : 'Start a game first'));

  // Keyboard shortcuts for the pretend hand module
  const KEYS = { ArrowUp: 'UP', ArrowDown: 'DOWN', ArrowLeft: 'LEFT', ArrowRight: 'RIGHT' };
  document.addEventListener('keydown', (e) => {
    if (e.altKey || e.ctrlKey || e.metaKey || document.querySelector('dialog[open]')) return;
    if (e.target.closest && e.target.closest('input, select, textarea')) return;
    const dir = KEYS[e.key];
    if (dir) {
      e.preventDefault();
      hw.tilt(dir);
      const b = tiltButtons[dir];
      b.classList.add('hit'); setTimeout(() => b.classList.remove('hit'), 160);
    } else if (e.key === 'b' || e.key === 'B') {
      confirmBtn.click();
    }
  });
  setInterval(refresh, 1000);
  refresh();
}

/* ---------- 6b. RecentGames ----------
 * The last 5 finished games from Firebase, in a side panel that stays closed
 * until the facilitator clicks "Game history". Read-only: it uses the existing
 * `history` operation of cloud.js or the gateway (newest 5 games) and never
 * sends a command to the console. The page behind it stays usable. It reads when
 * it is opened, and again when a new result is saved while it is open.
 * `load` returns a promise of session records (protocol §8). */
function createRecentGames(load) {
  const $ = (id) => document.getElementById(id);
  const btn = $('historyBtn'), panel = $('historyPanel'), list = $('recentList'), status = $('recentStatus');
  let request = 0;                     // only the answer to the newest request is shown

  function el(tag, cls, text) {
    const node = document.createElement(tag);
    if (cls) node.className = cls;
    if (text !== undefined) node.textContent = text;
    return node;
  }
  function when(ms) {
    if (!Number.isFinite(ms)) return 'Date unknown';     // played before the console had the time
    const d = new Date(ms), clock = d.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });
    const day = d.toDateString() === new Date().toDateString() ? 'Today'
      : d.toLocaleDateString([], { day: 'numeric', month: 'short', year: 'numeric' });
    return day + ', ' + clock;
  }
  function card(g) {
    const won = g.result === 'SUCCESS';
    const item = el('li', 'recent');
    item.dataset.result = won ? 'SUCCESS' : 'TIMEOUT';
    const head = el('div', 'recent-head');
    head.append(el('span', 'recent-name', g.playerName), el('span', 'recent-result', won ? '✓ Success' : '✕ Time out'));
    const stats = el('dl', 'recent-stats');
    for (const [label, value] of [['Time', mmss(g.durationSec)], ['Moves', g.moves], ['Wall hits', g.wallHits]]) {
      const box = el('div');
      box.append(el('dt', '', label), el('dd', '', value));
      stats.append(box);
    }
    item.append(head, el('p', 'recent-when', when(g.endedAt) + ' · Level ' + g.level), stats);
    return item;
  }
  async function refresh() {
    const my = ++request;
    if (!list.children.length) status.textContent = 'Loading…';
    try {
      const games = await load();
      if (my !== request) return;
      list.replaceChildren(...games.map(card));
      status.textContent = games.length ? '' : 'No finished games yet.';
    } catch (e) {
      if (my === request) status.textContent = 'Could not load the game history. Close it and try again.';
    }
  }
  function show(on) {
    panel.hidden = !on;
    btn.setAttribute('aria-expanded', String(on));
    document.body.classList.toggle('history-open', on);
    if (on) { panel.focus({ preventScroll: true }); refresh(); } else { request++; btn.focus({ preventScroll: true }); }
  }
  btn.addEventListener('click', () => show(panel.hidden));
  $('historyClose').addEventListener('click', () => show(false));
  panel.addEventListener('keydown', (e) => { if (e.key === 'Escape') show(false); });
  let savedId = null;                  // last session the console reported as saved
  return {
    onMessage(msg) {
      let fresh = msg.type === 'event' && msg.event === 'RESULT_SAVED';
      if (msg.type === 'state' && msg.resultSaved === true && msg.sessionId !== savedId) { savedId = msg.sessionId; fresh = true; }
      if (fresh && !panel.hidden) refresh();
    }
  };
}

/** The newest 5 games this account may see, from Firebase (directly on Firebase Hosting, else through the gateway). */
async function fetchRecentGames() {
  if (window.EscapeCloud) return (await window.EscapeCloud.run({ op: 'history' })).sessions;
  const res = await fetch('/api/action', {
    method: 'POST', credentials: 'same-origin', cache: 'no-store', redirect: 'error',
    headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ op: 'history' })
  });
  if (!res.ok) throw new Error('history ' + res.status);
  return (await res.json()).sessions;
}

/* ---------- 6c. NewChip ----------
 * A chip without a player was tapped on the console: a form above the dashboard
 * adds the player. Only signed-in staff get here, and the Firebase rules refuse
 * anyone else. The page stays usable, and nothing is lost by "Not now": tapping
 * the chip again brings the form back.
 * `source`: { watchNewChip(callback), register({card, name, password, level}) }. */
function createNewChip(source) {
  const $ = (id) => document.getElementById(id);
  const panel = $('newChip'), form = $('newChipForm'), text = $('newChipText'), msg = $('newChipMsg');
  const pass = $('newChipPass'), show = $('newChipShow'), help = $('newChipPassHelp');
  const name = $('newChipName'), level = $('newChipLevel'), add = $('newChipAdd'), close = $('newChipClose');
  let chip = null;                     // {card, at} the form is for
  let saving = false, waiting = null;  // waiting: {name, revision} until the console has the new player

  const ready = (player) => `To play, ${player} can tap the chip again, or choose Password on the console and use the name ${player}.`;
  function say(message, tone) { msg.dataset.tone = tone || ''; msg.textContent = message || ''; }
  function invalid(field) {              // null: everything is fine
    for (const f of [name, pass]) if (f === field) f.setAttribute('aria-invalid', 'true'); else f.removeAttribute('aria-invalid');
    if (field) field.focus();
  }
  function reveal(on) {
    pass.type = on ? 'text' : 'password';
    show.textContent = on ? 'Hide' : 'Show';
    show.setAttribute('aria-pressed', String(on));
  }
  show.addEventListener('click', () => reveal(pass.type === 'password'));
  function hide() {
    const inside = panel.contains(document.activeElement);
    panel.hidden = true; chip = null; waiting = null;
    form.reset(); reveal(false);         // the password never stays in the page
    $('newChipLive').textContent = '';
    if (inside) $('main').focus({ preventScroll: true });
  }
  function open(next) {
    const other = chip && chip.card !== next.card && (name.value.trim() || pass.value);
    chip = next; waiting = null;
    // A name typed for one chip must never be saved on another.
    form.reset(); reveal(false); form.hidden = help.hidden = false; add.disabled = false; invalid(null);
    form.append(close); close.textContent = 'Not now';
    text.textContent = 'This chip has no player yet. Enter a name and a password to add one.';
    say(other ? 'A different chip was tapped. Enter the name and password for this one.' : '');
    panel.hidden = false;
    $('newChipLive').textContent = 'New chip scanned. You can add its player at the top of the page.';
    // Bring the form into view, ready to type, also when the page is scrolled
    // down. Not while the facilitator is typing elsewhere or a dialog is open.
    const busy = document.querySelector('dialog[open]') ||
      (document.activeElement.matches('input, select, textarea') && !panel.contains(document.activeElement));
    if (!busy) {
      if (panel.scrollIntoView) panel.scrollIntoView({ block: 'center' });
      name.focus({ preventScroll: true });
    }
  }
  source.watchNewChip((next) => {
    if (saving) return;
    if (next) {
      if (chip && !panel.hidden && !form.hidden && chip.card === next.card) { chip = next; add.disabled = false; say(''); }
      else open(next);
    } else if (chip && !form.hidden) {
      if (!name.value.trim() && !pass.value) return hide();
      add.disabled = true;
      say('This scan is no longer active. Tap the chip on the console again.', 'err');
    }
  });
  form.addEventListener('submit', async (e) => {
    e.preventDefault();
    if (saving || !chip || add.disabled) return;
    const player = name.value.trim();
    if (!/^[a-zA-Z0-9 ._'-]{1,18}$/.test(player) || !/[a-zA-Z0-9]/.test(player)) {
      invalid(name);
      return say(player ? "Use English letters, numbers, spaces and . _ ' - only." : 'Enter a name first.', 'err');
    }
    if (!/^[ -~]{4,32}$/.test(pass.value)) {
      invalid(pass);
      return say(!pass.value ? 'Enter a password for the player.' : pass.value.length < 4 ? 'The password needs at least 4 characters.'
        : 'Use English letters, numbers and symbols only, up to 32 characters.', 'err');
    }
    invalid(null);
    saving = add.disabled = close.disabled = true;
    say('Adding the player…');
    try {
      const done = await source.register({ card: chip.card, name: player, password: pass.value, level: Number(level.value) });
      waiting = { name: player, revision: done.revision || 0 };
      form.reset(); reveal(false);
      form.hidden = help.hidden = true;
      msg.after(close); close.textContent = 'Close';
      text.textContent = `${player} was added.`;
      say(waiting.revision ? 'Updating the console…' : ready(player));
      $('newChipLive').textContent = '';
      panel.tabIndex = -1; panel.focus({ preventScroll: true });
    } catch (err) {
      say(err.status === 403 ? 'You do not have permission to add players.' : err.status ? err.message
        : 'Could not save the player. Check the internet connection and try again.', 'err');
      add.disabled = false;
    }
    saving = close.disabled = false;
  });
  close.addEventListener('click', hide);
  panel.addEventListener('keydown', (e) => { if (e.key === 'Escape' && !saving) hide(); });
  return {
    onMessage(m) {
      if (!waiting) return;
      if (m.type === 'state' && waiting.revision && m.revision >= waiting.revision) {
        waiting.revision = 0;
        say(ready(waiting.name));
      }
      if (m.type === 'event' && m.event === 'PLAYER_IDENTIFIED') hide();
    }
  };
}

/* ---------- 7. Decor: star field (generated, so the HTML stays small) ---------- */
function drawStars() {
  const svg = document.getElementById('stars');
  if (!svg) return;
  let seed = 20261213;
  const rnd = () => (seed = (seed * 16807) % 2147483647) / 2147483647;
  const groups = ['tw1', 'tw2', 'tw3'].map((cls) => {
    const g = document.createElementNS(SVG_NS, 'g');
    g.setAttribute('class', cls);
    svg.appendChild(g);
    return g;
  });
  for (let i = 0; i < 140; i++) {
    const c = document.createElementNS(SVG_NS, 'circle');
    c.setAttribute('cx', (rnd() * 1000).toFixed(1));
    c.setAttribute('cy', (rnd() * 1000).toFixed(1));
    c.setAttribute('r', (rnd() < 0.08 ? 1.5 + rnd() : 0.5 + rnd() * 0.8).toFixed(2));
    c.setAttribute('opacity', (0.35 + rnd() * 0.65).toFixed(2));
    groups[i % 3].appendChild(c);
  }
  for (let i = 0; i < 6; i++) {                          // a few four-point glints
    const x = rnd() * 1000, y = rnd() * 1000, r = 5 + rnd() * 4;
    const p = document.createElementNS(SVG_NS, 'path');
    p.setAttribute('class', 'glint');
    p.setAttribute('d', `M${x} ${y - r}L${x + 1} ${y - 1}L${x + r} ${y}L${x + 1} ${y + 1}L${x} ${y + r}L${x - 1} ${y + 1}L${x - r} ${y}L${x - 1} ${y - 1}Z`);
    groups[i % 2].appendChild(p);
  }
}

/* ---------- 8. Boot ---------- */
(async function boot() {
  if (window.EscapeCloud && !CONFIG.SIMULATION) {        // Firebase Hosting: facilitator or admin sign-in
    try {
      await window.EscapeCloud.ready();
      await window.EscapeCloud.account();
    } catch { return location.replace('settings.html'); }
  } else if (OFFLINE_LOCAL) {
    const link = document.querySelector('a.settings-link');   // accounts need the gateway
    if (link) link.hidden = true;
  } else if (!CONFIG.SIMULATION) {
    if (location.protocol !== 'https:') return location.replace('settings.html');
    try {
      const res = await fetch('/api/action', {
        method: 'POST', credentials: 'same-origin', cache: 'no-store', redirect: 'error',
        headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ op: 'me' })
      });
      const user = await res.json();
      if (!res.ok || !(user.role === 'admin' || (user.role === 'facilitator' && user.permissions.includes('sessions'))))
        return location.replace('settings.html');
    } catch { return location.replace('settings.html'); }
  }
  drawStars();
  const sim = CONFIG.SIMULATION ? createSimulatedConsole() : null;
  const dashboard = createDashboard();
  // Offline mode has no gateway, so no Firebase history to show.
  if (OFFLINE_LOCAL) document.getElementById('historyBtn').hidden = true;
  const recent = createRecentGames(sim ? async () => sim.hardware.recentGames() : fetchRecentGames);
  // Only on Firebase Hosting (and in the simulation): the gateway and offline pages cannot add players here.
  const cloud = window.EscapeCloud;
  const newChip = sim ? createNewChip(sim.hardware)
    : cloud ? createNewChip({ watchNewChip: cloud.watchNewChip, register: (p) => cloud.run({ op: 'register', ...p }) }) : null;
  const link = createConsoleLink({
    onOpen: dashboard.onOpen, onClose: dashboard.onClose,
    onMessage: (msg) => { dashboard.onMessage(msg); recent.onMessage(msg); if (newChip) newChip.onMessage(msg); }
  }, sim);
  dashboard.attach(link);
  if (sim) createSimPanel(sim);
  else if (OFFLINE_LOCAL) {
    const badge = document.getElementById('simBadge');
    badge.textContent = 'Offline mode (local)';
    // Move the console to another network (G8). Signed in with the access code
    // only; the console refuses during a game and logs every change.
    const btn = document.getElementById('offlineWifiBtn');
    const dialog = document.getElementById('offlineWifiDialog');
    const ssid = document.getElementById('offlineSsid'), pass = document.getElementById('offlinePass');
    if (btn && dialog && typeof dialog.showModal === 'function') {
      btn.hidden = false;
      btn.addEventListener('click', () => { ssid.value = ''; pass.value = ''; dialog.returnValue = ''; dialog.showModal(); });
      dialog.addEventListener('close', () => {
        const name = ssid.value.trim(), secret = pass.value;
        pass.value = '';
        if (dialog.returnValue !== 'connect' || !name) return;
        if (!window.confirm(`Switch the console to “${name}”? It may go offline briefly.`)) return;
        if (!link.send({ type: 'wifi', ssid: name, password: secret, confirm: true }))
          window.alert('Not connected to the console.');
      });
    }
  } else {
    document.getElementById('simBadge').hidden = true;
    // A sign-out or role change in another tab invalidates this page, including its result snapshot.
    if ('BroadcastChannel' in window) {
      const accounts = new BroadcastChannel('escape-access');
      accounts.onmessage = () => location.replace('settings.html');
    }
    window.addEventListener('pageshow', e => { if (e.persisted) location.reload(); });
  }
})();
