/* =====================================================================
 * cloud.js · IoT Escape Box · the website on Firebase Hosting
 * Group 6
 *
 * When the site is opened from Firebase Hosting, the Firebase SDK (served by
 * Hosting itself under /__/firebase/) is present and this file connects the
 * pages to Firebase directly. No laptop or gateway is needed: the site works
 * whenever the console is online.
 *
 *   Facilitator  one shared account: run games, watch, game history, and add
 *                the player of an unregistered chip tapped on the console.
 *   Admin        its own account, opened with the Admin button and the admin
 *                password; stays signed in on this browser until Sign out.
 *
 * Firebase rules (Documentation/firebase_rules.json) enforce every permission;
 * this file only shows what the signed-in role may do. Commands and console
 * requests go through /console/inbox and are answered in /console/outbox
 * (ESP32/cloud_commands.h).
 *
 * Elsewhere (the console's offline page, the laptop gateway, a file on disk)
 * the SDK is absent: window.EscapeCloud is null and the pages work as before.
 * ===================================================================== */
'use strict';
(function () {
  const fb = window.firebase;
  if (!(fb && fb.apps && fb.apps.length && typeof fb.auth === 'function' && typeof fb.database === 'function') ||
      location.protocol !== 'https:') { window.EscapeCloud = null; return; }
  const auth = fb.auth(), db = fb.database();
  const TIMESTAMP = fb.database.ServerValue.TIMESTAMP;
  const site = window.ESCAPE_SITE || {};
  const GAME = { standard: 600, advanced: 480, expert: 360, version: 0 };   // levels 1-3: Easy, Medium, Hard
  const PID = /^P-[A-F0-9]{20}$/;
  const SID = /^S-(?:[0-9]{6}|[0-9A-F]{8}-[0-9]{6})$/;

  const fail = (status, message, extra = {}) => { throw Object.assign(new Error(message), { status, ...extra }); };
  const check = (test, message) => { if (!test) fail(400, message); };
  const permit = test => { if (!test) fail(403, 'Access denied'); };
  const read = async path => (await db.ref(path).once('value')).val();
  const validName = name => typeof name === 'string' && name.trim() === name &&
    /^[a-zA-Z0-9 ._'-]{1,18}$/.test(name) && /[a-zA-Z0-9]/.test(name);
  const hex = n => Array.from(crypto.getRandomValues(new Uint8Array(n)), b => b.toString(16).padStart(2, '0')).join('').toUpperCase();
  const firebaseError = e => {
    const code = String(e && e.code || '');
    if (code.includes('PERMISSION_DENIED') || /permission/i.test(e && e.message || '')) return fail(403, 'Access denied');
    throw e;
  };

  /* ---------- who is signed in ---------- */
  let ready;
  const readyPromise = new Promise(r => { ready = r; });
  auth.onAuthStateChanged(() => ready());

  let me = null;
  async function account() {
    await readyPromise;
    const u = auth.currentUser;
    if (!u) fail(401, 'Sign in again');
    const row = await read('access/users/' + u.uid).catch(() => null);
    if (!row || row.active !== true || !['admin', 'facilitator'].includes(row.role)) {
      await auth.signOut();
      fail(401, 'This account has no access. Ask an administrator.');
    }
    me = {
      uid: u.uid, email: u.email || '', name: row.name || (row.role === 'admin' ? 'Admin' : 'Facilitator'),
      role: row.role, active: true, playerId: '', assigned: [],
      // Facilitators run games and see history; admins can do everything.
      permissions: row.role === 'facilitator' ? ['sessions'] : []
    };
    return me;
  }

  async function audit(op, target, status, extra = {}) {
    if (!me) return;
    const row = { at: TIMESTAMP, uid: me.uid, op, target: /^[A-Za-z0-9_-]{0,128}$/.test(target || '') ? (target || '') : '',
      status, source: 'web' };
    if (typeof extra.reason === 'string' && /^[A-Za-z0-9_ .:-]{1,64}$/.test(extra.reason)) row.reason = extra.reason;
    try { await db.ref('audit').push(row); } catch (e) { /* the change itself already happened */ }
  }

  function signInError(e) {
    const code = String(e && e.code || ''), text = code + ' ' + String(e && e.message || '');
    if (/too-many-requests|TOO_MANY_ATTEMPTS/.test(text)) return 'Too many tries. Wait a few minutes, then try again.';
    if (/network-request-failed/.test(text)) return 'No connection to Firebase. Check the internet.';
    if (/user-disabled/.test(text)) return 'This account is disabled. Ask an administrator.';
    if (/wrong-password|user-not-found|invalid-credential|INVALID_LOGIN_CREDENTIALS/i.test(text)) return 'Wrong password';
    return 'Sign-in failed. Try again.' + (code ? ' (' + code + ')' : '');
  }
  async function signIn(email, password) {
    try { await auth.signInWithEmailAndPassword(email, password); }
    catch (e) { fail(401, signInError(e)); }
    const a = await account();
    await audit('login.ok', a.role, 'applied');
    return a;
  }
  async function signOut() {
    if (me) await audit('logout', '', 'applied');
    me = null;
    await auth.signOut();
  }

  /* ---------- the console: inbox -> outbox ---------- */
  function inbox(entry) {
    permit(me);
    const ref = db.ref('console/inbox').push();
    return ref.set({ ...entry, by: me.uid, role: me.role, at: TIMESTAMP }).then(() => ref.key, firebaseError);
  }
  function answer(key, ms = 10000) {
    return new Promise((resolve, reject) => {
      const out = db.ref('console/outbox/' + key);
      const done = (fn, v) => { clearTimeout(timer); out.off('value', listener); fn(v); };
      const timer = setTimeout(() => done(reject, Object.assign(
        new Error('The console did not answer. Is it on and online?'), { status: 503 })), ms);
      const listener = out.on('value', snap => {
        const v = snap.val();
        if (!v) return;
        out.remove().catch(() => {});
        done(resolve, v);
      }, e => done(reject, e));
    });
  }
  async function request(op, fields = {}) {
    const key = await inbox({ kind: 'request', op, ...fields });
    const reply = await answer(key);
    if (reply.error) fail(409, reply.error);
    return reply;
  }

  /* ---------- players (ported from backend/domain.js) ---------- */
  function version(actual, submitted) {
    if (!Number.isSafeInteger(submitted) || submitted < 0 || (actual ?? 0) !== submitted)
      fail(409, 'Changed elsewhere. Reload and retry');
    return submitted + 1;
  }
  // The SDK may first call the updater with null (value not cached yet). A
  // failed check then returns the value unchanged, so the server retries with
  // the real data; a real failure is reported with its own message.
  async function change(ref, update) {
    let failure, result;
    try {
      result = await ref.transaction(current => {
        failure = null;
        try { return update(structuredClone(current ?? {})); }
        catch (err) { failure = err; return current; }
      }, undefined, false);
    } catch (e) { if (failure) throw failure; firebaseError(e); }
    if (failure) throw failure;
    if (!result.committed) fail(409, 'Conflict. Reload and retry');
  }
  function applyProfile(dir, body, card, id) {
    const { op, name, level } = body;
    dir.revision = version(dir.revision, body.version);
    const profiles = dir.profiles ||= {};
    const cards = dir.cards ||= {};
    if (op === 'create') {
      if (Object.keys(profiles).length >= 16) fail(409, 'Directory full');
      if (profiles[id]) fail(409, 'ID collision. Retry');
      check(card, 'Scan an NFC card first');
      profiles[id] = { active: true };
    }
    const p = profiles[id];
    if (!p) fail(404, 'Player missing');
    if (op === 'create' || op === 'save') {
      check(validName(name) && [1, 2, 3].includes(level), 'Invalid name or difficulty');
      p.name = name;
      p.difficulty = level;
    }
    if (card) {
      check(['create', 'save'].includes(op) && /^[0-9A-F]{8}([0-9A-F]{6})?$/.test(card), 'Invalid NFC scan');
      if (cards[card] && cards[card] !== id) fail(409, 'Card already assigned');
    }
    if (card || op === 'revoke' || op === 'delete')
      for (const uid of Object.keys(cards)) if (cards[uid] === id) delete cards[uid];
    if (card) cards[card] = id;
    if (op === 'enable' || op === 'disable') p.active = op === 'enable';
    if (op === 'delete') delete profiles[id];
    if (!Object.keys(cards).length) delete dir.cards;
    if (!Object.keys(profiles).length) delete dir.profiles;
    return dir;
  }
  async function profileList() {
    const dir = (await read('playerDirectory')) || { revision: 0 };
    const cards = Object.values(dir.cards || {});
    const players = Object.entries(dir.profiles || {}).map(([id, p]) =>
      ({ id, name: p.name, level: p.difficulty, active: p.active, assigned: cards.includes(id) }));
    return { players, version: dir.revision || 0 };
  }

  let scan = null;                                    // {token, id}
  async function scanStatus() {
    permit(scan);
    const s = await read('console/scan');
    if (!s || s.token !== scan.token) return { captured: false, duplicate: false };
    return { captured: !!s.card, duplicate: !!s.duplicate, card: s.card || '' };
  }

  /* ---------- an unregistered chip tapped on the console: facilitator or admin adds its player ---------- */
  const NEW_CHIP_MS = 300000;                         // as in the rules and ESP32/player_admin.h
  let clockOffset = 0;
  db.ref('.info/serverTimeOffset').on('value', s => { clockOffset = s.val() || 0; });
  const isNewChip = s => !!s && s.unknown === true && !!s.card && s.at > Date.now() + clockOffset - NEW_CHIP_MS;
  /** Calls back with {card, at} for a chip that can be registered now, or null. */
  function watchNewChip(onChange) {
    let latest = 0, timer;
    db.ref('console/scan').on('value', async snap => {
      const s = snap.val(), mine = ++latest;
      clearTimeout(timer);
      if (!isNewChip(s)) return onChange(null);
      // The console may not have the newest player list yet.
      const owner = await read('playerDirectory/cards/' + s.card).catch(() => null);
      if (mine !== latest) return;
      if (owner) return onChange(null);
      timer = setTimeout(() => onChange(null), s.at + NEW_CHIP_MS - Date.now() - clockOffset);
      onChange({ card: s.card, at: s.at });
    }, () => onChange(null));
  }
  /* The password itself is never stored: only a salted PBKDF2-SHA256 hash, which
   * only the console may read (ESP32/player_password.h checks it the same way). */
  async function passwordRecord(password) {
    const salt = crypto.getRandomValues(new Uint8Array(16)), rounds = 10000;
    const toHex = bytes => Array.from(bytes, b => b.toString(16).padStart(2, '0')).join('').toUpperCase();
    const key = await crypto.subtle.importKey('raw', Uint8Array.from(password, c => c.charCodeAt(0)), 'PBKDF2', false, ['deriveBits']);
    const bits = await crypto.subtle.deriveBits({ name: 'PBKDF2', hash: 'SHA-256', salt, iterations: rounds }, key, 256);
    return { salt: toHex(salt), hash: toHex(new Uint8Array(bits)), rounds };
  }
  /* The rules let a facilitator write exactly this: one new active player with
   * the chip in /console/scan, its password hash, and the next revision. Existing
   * players cannot be changed, so these are single paths, not the whole directory. */
  async function registerChip({ card, name, level, password }) {
    check(validName(name) && [1, 2, 3].includes(level), 'Invalid name or difficulty');
    check(typeof password === 'string' && /^[ -~]{4,32}$/.test(password), 'Use 4 to 32 English letters, numbers or symbols for the password');
    const id = 'P-' + hex(10), login = await passwordRecord(password);
    for (let attempt = 1; ; attempt++) {
      const s = await read('console/scan');
      if (!isNewChip(s) || s.card !== card) fail(409, 'This chip scan has expired. Tap the chip on the console again.');
      const dir = (await read('playerDirectory')) || {};
      if (dir.cards && dir.cards[card]) fail(409, 'This chip already belongs to a player.');
      if (Object.keys(dir.profiles || {}).length >= 16) fail(409, 'The player list is full (16). An admin can delete a player.');
      // The name is the username on the console, so it must be unique.
      if (Object.values(dir.profiles || {}).some(p => p.name.toLowerCase() === name.toLowerCase()))
        fail(409, `There is already a player called ${name}. Choose another name.`);
      const revision = (dir.revision || 0) + 1;
      try {
        await db.ref().update({
          ['playerDirectory/profiles/' + id]: { name, active: true, difficulty: level },
          ['playerDirectory/cards/' + card]: id, 'playerDirectory/revision': revision, ['playerLogins/' + id]: login
        });
      } catch (e) {
        // Someone else saved in between: the revision moved on, so read again.
        if (attempt < 3 && ((await read('playerDirectory/revision')) || 0) >= revision) continue;
        await audit('register', id, 'failed');
        firebaseError(e);
      }
      await audit('register', id, 'applied');
      request('refresh').catch(() => {});              // the console reloads the players now, not in 30 s
      return { ok: true, id, revision };
    }
  }

  /* ---------- history (ported from backend/domain.js) ---------- */
  function historyFilter(b) {
    if (b.result) check(['TIMEOUT', 'SUCCESS'].includes(b.result), 'Unknown result');
    for (const k of ['from', 'to']) if (b[k] !== undefined) check(Number.isSafeInteger(b[k]) && b[k] >= 0, 'Invalid date');
    if (b.from !== undefined && b.to !== undefined) check(b.from <= b.to, 'Invalid date range');
    return (id, row) => SID.test(id) && row && id === row.sessionId &&
      (!b.playerId || b.playerId === row.playerId) && (!b.result || b.result === row.result) &&
      (b.from === undefined || (Number.isSafeInteger(row.endedAt) && row.endedAt >= b.from)) &&
      (b.to === undefined || (Number.isSafeInteger(row.endedAt) && row.endedAt <= b.to));
  }
  async function matchingSessions(keep) {
    const rows = [];
    let end = null, scanned = 0;
    for (;;) {
      const q = db.ref('sessions').orderByKey().startAt('S-').endAt(end || 'S-\uf8ff').limitToLast(200);
      const chunk = Object.entries((await q.once('value').catch(firebaseError)).val() || {}).sort(([x], [y]) => y.localeCompare(x));
      const fresh = end ? chunk.filter(([id]) => id < end) : chunk;
      scanned += fresh.length;
      for (const [id, row] of fresh) if (keep(id, row)) rows.push(row);
      if (chunk.length < 200 || !fresh.length || scanned >= 5000) return { rows, truncated: scanned >= 5000 };
      end = chunk.at(-1)[0];
    }
  }
  function playOrder(rows) {
    const groups = new Map();
    for (const r of rows) {
      const m = /^S-(?:([0-9A-F]{8})-)?([0-9]{6})$/.exec(r.sessionId);
      const key = m[1] || 'legacy';
      if (!groups.has(key)) groups.set(key, []);
      groups.get(key).push({ r, key, n: Number(m[2]) });
    }
    const all = [];
    for (const list of groups.values()) {
      list.sort((a, b) => a.n - b.n);
      let t = 0;
      for (const g of list) { if (Number.isSafeInteger(g.r.endedAt)) t = Math.max(t, g.r.endedAt); g.t = t; all.push(g); }
    }
    all.sort((a, b) => a.t - b.t || a.key.localeCompare(b.key) || a.n - b.n);
    return all.map(g => g.r);
  }
  const listed = r => {
    const { sessionId, playerId, playerName, puzzle, mode, level, mazeSize, result, durationSec, moves, wallHits, pauses, endedAt } = r;
    return { sessionId, playerId, playerName, puzzle, mode, level, mazeSize, result, durationSec, moves, wallHits, pauses, endedAt };
  };
  async function historyStats(b) {
    const { rows: found, truncated } = await matchingSessions(historyFilter(b));
    const rows = playOrder(found);
    const wins = rows.filter(r => r.result === 'SUCCESS');
    const mean = (list, k) => list.length ? Math.round(10 * list.reduce((t, r) => t + r[k], 0) / list.length) / 10 : null;
    const best = wins.reduce((m, r) => !m || r.durationSec < m.durationSec ? r : m, null);
    const players = new Map();
    for (const r of rows) {
      const p = players.get(r.playerId) || { playerId: r.playerId, playerName: r.playerName, games: 0, successes: 0, bestTimeSec: null };
      p.playerName = r.playerName; p.games++;
      if (r.result === 'SUCCESS') { p.successes++; if (p.bestTimeSec === null || r.durationSec < p.bestTimeSec) p.bestTimeSec = r.durationSec; }
      players.set(r.playerId, p);
    }
    return {
      totalGames: rows.length, successes: wins.length, successRate: rows.length ? wins.length / rows.length : null,
      bestTime: best ? { durationSec: best.durationSec, sessionId: best.sessionId, playerName: best.playerName, endedAt: best.endedAt ?? null } : null,
      averageSuccessSec: mean(wins, 'durationSec'), averageMoves: mean(rows, 'moves'), averageWallHits: mean(rows, 'wallHits'),
      players: [...players.values()].sort((x, y) => y.games - x.games),
      series: rows.slice(-200).map(r => ({ sessionId: r.sessionId, playerName: r.playerName, endedAt: r.endedAt ?? null,
        result: r.result, durationSec: r.durationSec, moves: r.moves, wallHits: r.wallHits })),
      truncated
    };
  }
  async function history(b) {
    const keep = historyFilter(b);
    if (b.cursor) check(typeof b.cursor === 'string' && SID.test(b.cursor), 'Invalid cursor');
    const rows = playOrder((await matchingSessions(keep)).rows).reverse();
    let from = 0;
    if (b.cursor) {
      from = rows.findIndex(r => r.sessionId === b.cursor) + 1;
      if (from === 0) fail(409, 'That session is no longer listed. Apply the filters again.');
    }
    const sessions = rows.slice(from, from + 5).map(listed);
    return from + 5 < rows.length ? { sessions, cursor: sessions.at(-1).sessionId } : { sessions };
  }

  /* ---------- the audit log ---------- */
  async function auditPage(before) {
    let q = db.ref('audit').orderByChild('at');
    let skip = null;
    if (before) {
      const m = /^(\d{1,16}):([A-Za-z0-9_-]{1,64})$/.exec(String(before));
      check(m, 'Invalid cursor');
      q = q.endAt(Number(m[1]), m[2]);
      skip = m[2];
    }
    const snap = await q.limitToLast(22).once('value').catch(firebaseError);
    const rows = [];
    snap.forEach(c => { rows.push({ key: c.key, ...c.val() }); });
    const others = rows.filter(r => r.key !== skip).reverse();       // newest first, without the cursor row
    const list = others.slice(0, 20);
    return others.length > 20 ? { entries: list, before: list.at(-1).at + ':' + list.at(-1).key } : { entries: list };
  }

  /* ---------- the operations the settings page asks for (same shapes as the gateway) ---------- */
  const WIFI = ['wifiStatus', 'wifiNetworks', 'wifiScan', 'wifiConnect', 'wifiCancel', 'wifiForget', 'wifiHotspot'];
  async function run(b) {
    const a = me || await account();
    const op = b.op;
    const admin = a.role === 'admin';
    if (op === 'me') return a;
    if (op === 'history') return history(b);
    if (op === 'historyStats') return historyStats(b);
    if (op === 'players') return profileList();        // names for the history filter (rules: staff may read)
    if (op === 'register') return registerChip(b);     // an unregistered chip: facilitator or admin
    permit(admin);                                     // everything below: admins only
    if (op === 'users') return { users: [], version: 0 };
    if (op === 'settings') return (await read('gameSettings')) || { ...GAME };
    if (op === 'audit') return auditPage(b.before);
    if (WIFI.includes(op)) {
      if (['wifiConnect', 'wifiForget', 'wifiHotspot'].includes(op)) check(b.confirm === true, 'Confirm first');
      const fields = {};
      if (op === 'wifiConnect') {
        check(typeof b.ssid === 'string' && b.ssid && b.ssid.length <= 32 && typeof b.password === 'string' &&
          (!b.password || (b.password.length >= 8 && b.password.length <= 63)), 'Check network name and password');
        Object.assign(fields, { ssid: b.ssid, password: b.password, confirm: true });
      }
      if (op === 'wifiForget') fields.confirm = true;
      if (op === 'wifiHotspot') { check(typeof b.on === 'boolean', 'Expected on or off'); Object.assign(fields, { on: b.on, confirm: true }); }
      try {
        const reply = await request(op, fields);
        if (!['wifiStatus', 'wifiNetworks'].includes(op)) await audit(op, 'console', 'applied');
        return reply;
      } catch (e) {
        if (!['wifiStatus', 'wifiNetworks'].includes(op)) await audit(op, 'console', 'failed');
        throw e;
      }
    }
    if (op === 'scan') {
      const id = b.id || '';
      check(typeof id === 'string' && (!id || PID.test(id)), 'Invalid profile ID');
      const token = crypto.getRandomValues(new Uint32Array(1))[0] || 1;
      await request('scan', { id, token, scope: id });
      scan = { token, id };
      return { ok: true };
    }
    if (op === 'scanStatus') { const s = await scanStatus(); return { captured: s.captured, duplicate: s.duplicate }; }
    if (op === 'cancelScan') {
      const job = scan; scan = null;
      if (job) await request('cancelScan', { token: job.token }).catch(() => {});
      return { ok: true };
    }
    if (['create', 'save', 'enable', 'disable', 'revoke', 'delete'].includes(op)) {
      if (op !== 'create') check(b.confirm === true, 'Confirmation required');
      const id = op === 'create' ? 'P-' + hex(10) : b.id;
      check(typeof id === 'string' && PID.test(id), 'Invalid profile ID');
      let card;
      if (op === 'create' || b.useScan === true) {
        const s = await scanStatus().catch(() => ({}));
        check(scan && (b.id || '') === scan.id && s.captured && !s.duplicate && s.card, 'Scan an unassigned card');
        card = s.card;
      }
      try {
        await change(db.ref('playerDirectory'), dir => applyProfile(dir, b, card, id));
      } catch (e) { await audit(op, id, 'failed'); throw e; }
      await audit(op, id, 'applied');
      if (op === 'delete') db.ref('playerLogins/' + id).remove().catch(() => {});
      if (card) { const job = scan; scan = null; await request('cancelScan', { token: job.token }).catch(() => {}); }
      request('refresh').catch(() => {});              // the console reloads the directory now, not in 30 s
      return { ok: true };
    }
    if (op === 'settingsSave') {
      check(b.confirm === true, 'Confirmation required');
      const { standard, advanced, expert } = b;
      check([standard, advanced, expert].every(t => Number.isInteger(t) && t >= 30 && t <= 3600), 'Use 30-3600 seconds');
      await change(db.ref('gameSettings'), s => ({ standard, advanced, expert, version: version(s.version, b.version) }));
      await audit(op, 'console', 'applied');
      request('refresh').catch(() => {});
      return { ok: true };
    }
    if (op === 'historyDelete') {
      check(b.confirm === true, 'Confirmation required');
      check(typeof b.sessionId === 'string' && SID.test(b.sessionId), 'Invalid session');
      if (!(await read('sessions/' + b.sessionId))) fail(404, 'Session missing');
      await db.ref().update({ ['sessions/' + b.sessionId]: null, ['sessionTombstones/' + b.sessionId]: TIMESTAMP }).catch(firebaseError);
      await audit(op, b.sessionId, 'applied');
      return { ok: true };
    }
    fail(400, 'Unknown operation');
  }

  /* ---------- the live dashboard link (same callbacks as the WebSocket link) ---------- */
  /* perf (optional, developer-only ?debug): perf(name, ms) records a timing taken
   * on this browser's clock (performance.now()). Nothing is sent anywhere. */
  function consoleLink(handlers, perf) {
    let open = false, last = null, lastSeq = null, offset = 0, connected = false, nextId = 0;
    let everConnected = false, droppedAt = 0;
    const STALE_MS = 15000;
    db.ref('.info/serverTimeOffset').on('value', s => { offset = s.val() || 0; });
    db.ref('.info/connected').on('value', s => {
      const now = !!s.val();
      if (perf && now && !connected) {
        if (!everConnected) perf('rtdb.connect', performance.now());   // since the page started
        else if (droppedAt) perf('rtdb.reconnect_outage', performance.now() - droppedAt);
        everConnected = true; droppedAt = 0;
      } else if (perf && !now && connected) droppedAt = performance.now();
      connected = now; update();
    });
    function update() {
      const fresh = connected && last && Date.now() + offset - (last.updatedAt || 0) < STALE_MS;
      if (fresh && !open) { open = true; handlers.onOpen(); handlers.onMessage({ type: 'state', ...last }); }
      else if (!fresh && open) { open = false; handlers.onClose(); }
    }
    setInterval(update, 2000);
    db.ref('console/state').on('value', snap => {
      const v = snap.val();
      if (!v) return;
      // Events: only those that happen after the page loaded (the first
      // snapshot's lastEvent is history).
      const ev = v.lastEvent, seq = ev ? ev.seq : 0;
      if (lastSeq === null) lastSeq = seq;
      else if (seq !== lastSeq) {
        lastSeq = seq;
        const { seq: ignored, ...event } = ev;
        if (open) handlers.onMessage({ type: 'event', ...event });
      }
      const { lastEvent, updatedAt, ...state } = v;
      last = { ...state, updatedAt };
      if (open) handlers.onMessage({ type: 'state', ...state });
      update();
    }, () => { last = null; update(); });
    return {
      isOpen: () => open,
      send(obj) {
        if (!open || !obj || obj.type !== 'command') return false;
        const id = Number.isSafeInteger(obj.id) ? obj.id : ++nextId;
        const entry = { kind: 'command', cmd: obj.cmd, id, scope: last.playerId || '', session: last.sessionId || '',
          revision: last.revision || 0, settingsVersion: last.settingsVersion || 0 };
        if (obj.confirm === true) entry.confirm = true;
        if (obj.cmd === 'SET_TIME') entry.seconds = obj.seconds;
        if (obj.cmd === 'LEVEL') entry.level = obj.level;   // difficulty 1-3 of the next game
        const writeAt = perf ? performance.now() : 0;
        inbox(entry).then(key => { if (perf) perf('rtdb.cmd_write_confirmed', performance.now() - writeAt); return answer(key); }).then(async ack => {
          await audit(obj.cmd, last.sessionId || 'console', ack.ok ? 'applied' : 'denied', { reason: ack.reason });
          handlers.onMessage({ type: 'ack', id, cmd: obj.cmd, ok: !!ack.ok, ...(ack.reason ? { reason: ack.reason } : {}) });
        }).catch(e => {
          handlers.onMessage({ type: 'ack', id, cmd: obj.cmd, ok: false, reason: e.status === 403 ? 'ACCESS_DENIED' : 'TIMEOUT' });
        });
        return true;
      }
    };
  }

  window.EscapeCloud = {
    ready: () => readyPromise,
    account, signIn, signOut, run, consoleLink, watchNewChip,
    sendResetLink: email => auth.sendPasswordResetEmail(email),
    facilitatorEmail: site.facilitatorEmail || '', adminEmail: site.adminEmail || ''
  };
})();
