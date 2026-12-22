'use strict';

// Only this trusted gateway can mutate accounts, game settings or the directory.
// Browser and touch submit the same commands. ctx.card comes from the reader
// session in the gateway, never the request JSON.
const { randomBytes } = require('node:crypto');

const UID = /^(?!__)[A-Za-z0-9_-]{1,128}$/;
const PID = /^P-[A-F0-9]{20}$/;
// Session IDs: "S-<install>-<counter>" (each console, and each flash erase, has
// its own random install ID) or the original "S-<counter>". Never reused.
const SID = /^S-(?:[0-9]{6}|[0-9A-F]{8}-[0-9]{6})$/;
const GAME = { standard: 600, advanced: 480, expert: 360, version: 0 };   // levels 1-3: Easy, Medium, Hard
const ACCOUNT_OPS = ['userCreate', 'userSave', 'userDelete'];
const PLAYER_OPS = ['create', 'save', 'delete', 'enable', 'disable', 'revoke'];
const WRITES = [...ACCOUNT_OPS, ...PLAYER_OPS, 'settingsSave', 'historyDelete'];
const allowed = (user, key) => user.role === 'admin' ||
  (user.role === 'facilitator' && user.permissions.includes(key));
const inScope = (user, id, key) => user.role === 'admin' ||
  (user.role === 'player' ? id === user.playerId : allowed(user, key) && user.assigned.includes(id));
const fail = (status, message) => { throw Object.assign(new Error(message), {status}); };
const check = (test, message) => { if (!test) fail(400, message); };
const permit = test => { if (!test) fail(403, 'Access denied'); };
const validUid = uid => typeof uid === 'string' && UID.test(uid) && !Object.hasOwn(Object.prototype, uid);
const validEmail = email => typeof email === 'string' && email.length <= 63 &&
  /^[A-Za-z0-9._%+'-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}$/.test(email);
const validName = name => typeof name === 'string' && name.trim() === name &&
  /^[a-zA-Z0-9 ._'-]{1,18}$/.test(name) && /[a-zA-Z0-9]/.test(name);

function version(actual, submitted) {
  if (!Number.isSafeInteger(submitted) || submitted < 0 || (actual ?? 0) !== submitted)
    fail(409, 'Changed elsewhere. Reload and retry');
  if (submitted >= 0xffffffff) fail(409, 'Revision limit reached');
  return submitted + 1;
}

// RTDB may call the updater with null before it knows the remote value.
// A no-op compare-and-set on that value allows the server to retry with
// current data. Do not perform external side effects in a transaction.
async function change(ref, update) {
  let failure;
  const result = await ref.transaction(current => {
    failure = null;
    try { return update(structuredClone(current ?? {})); }
    catch (err) { failure = err; return current; }
  }, undefined, false);
  if (failure) throw failure;
  if (!result.committed) fail(409, 'Conflict. Reload and retry');
}

function publicUser(uid, row) {
  return {
    uid, name: row.name, email: row.email, role: row.role,
    active: row.active === true && !row.pending,
    assigned: row.assigned || [], permissions: row.permissions || [],
    playerId: row.playerId || '', epoch: row.epoch
  };
}

function accounts(data) {
  return Object.entries(data.users || {}).map(([uid,row]) => publicUser(uid,row));
}

function validateAccount(body, users, profiles, target) {
  const {role, name, email, assigned = [], playerId = '', permissions = [], active = true} = body;
  check(validName(name), 'Enter a name of 1-18 letters, digits and punctuation');
  check(validEmail(email), 'Invalid email address');
  check(['admin','facilitator','player'].includes(role) && typeof active === 'boolean', 'Invalid role or status');
  check(Array.isArray(permissions) && permissions.length <= 2 &&
    new Set(permissions).size === permissions.length &&
    permissions.every(p => p === 'players' || p === 'sessions'), 'Invalid permissions');
  check(Array.isArray(assigned) && assigned.length <= 16 && new Set(assigned).size === assigned.length &&
    assigned.every(id => typeof id === 'string' && PID.test(id) && profiles[id]), 'Unknown assigned player');
  check(role === 'facilitator' || (!assigned.length && !permissions.length), 'Only facilitators receive assignments');
  if (role === 'player') {
    check(typeof playerId === 'string' && PID.test(playerId) && profiles[playerId], 'Select a player profile');
    if (users.some(u => u.uid !== target && u.playerId === playerId)) fail(409, 'Player already linked');
  } else check(playerId === '', 'Unexpected player link');
  return {role, name, email:email.toLowerCase(), active, assigned, permissions, playerId};
}

function applyProfile(dir, body, card, users, id) {
  const {op,name,level} = body;
  dir.revision = version(dir.revision,body.version);
  const profiles = dir.profiles ||= {};
  const cards = dir.cards ||= {};
  if (op === 'create') {
    if (Object.keys(profiles).length >= 16) fail(409, 'Directory full');
    if (profiles[id]) fail(409, 'ID collision. Retry');
    check(card || body.noCard === true, 'Scan an NFC card first');
    profiles[id] = {active:true};
  }
  const p = profiles[id];
  if (!p) fail(404, 'Player missing');
  if (op === 'delete' && users.some(u => u.playerId === id || u.assigned.includes(id)))
    fail(409, 'Unlink this player and remove assignments first');
  if (op === 'enable' && users.some(u => u.playerId === id && !u.active))
    fail(409, 'Enable the linked account first');
  if (op === 'create' || op === 'save') {
    check(validName(name) && [1,2,3].includes(level), 'Invalid name or difficulty');
    p.name = name;
    p.difficulty = level;
  }
  if (card) {
    check(['create','save'].includes(op) && typeof card === 'string' &&
      /^[0-9A-F]{8}([0-9A-F]{6})?$/.test(card), 'Invalid NFC scan');
    if (cards[card] && cards[card] !== id) fail(409, 'Card already assigned');
  }
  if (card || op === 'revoke' || op === 'delete')
    for (const uid of Object.keys(cards)) if (cards[uid] === id) delete cards[uid];
  if (card) cards[card] = id;
  if (op === 'enable' || op === 'disable') p.active = op === 'enable';
  if (op === 'delete') delete profiles[id];
  return dir;
}

function createDomain({auth,db}) {
  const read = async path => (await db.ref(path).get()).val();
  const directory = async () => (await read('playerDirectory')) || {revision:0};
  const accountData = async () => (await read('access')) || {version:0};

  async function access(uid,epoch) {
    permit(validUid(uid));
    const row = await read('access/users/' + uid);
    permit(row && row.active === true && !row.pending && ['admin','facilitator','player'].includes(row.role));
    if (epoch !== undefined) permit(row.epoch === epoch);
    if (row.role === 'player') {
      permit(PID.test(row.playerId) && await read('playerDirectory/profiles/' + row.playerId + '/active') === true);
    }
    return publicUser(uid,row);
  }

  // Players a typed username can mean: the email of a player account (exact, so
  // it wins), otherwise the account name or the profile name. Case is ignored.
  // Names need not be unique, so the caller must handle several matches.
  async function findPlayers(username) {
    const wanted = username.trim().toLowerCase();
    const [data,dir] = await Promise.all([accountData(),directory()]);
    const linked = new Map(accounts(data).filter(u => u.role === 'player').map(u => [u.playerId,u]));
    const rows = Object.entries(dir.profiles || {}).map(([id,p]) => {
      const u = linked.get(id);
      return {id,name:p.name,active:p.active === true,
        account:u ? {uid:u.uid,email:u.email,name:u.name,active:u.active} : null};
    });
    const byEmail = rows.filter(r => r.account?.email.toLowerCase() === wanted);
    return byEmail.length ? byEmail :
      rows.filter(r => r.name.toLowerCase() === wanted || r.account?.name.toLowerCase() === wanted);
  }

  // Never put a request body, card number, credentials or email in the log.
  // extra: source (web | touch | offline | device), reason (an error code),
  // eventAt (when an offline event happened, if the console knew the time).
  const SOURCES = ['web','touch','offline','device'];
  async function append(uid, op, target, status, extra = {}) {
    check(validUid(uid) && typeof op === 'string' && /^[A-Za-z0-9_.:-]{1,48}$/.test(op), 'Invalid audit event');
    const ref = db.ref('audit').push();
    const label = typeof target === 'string' && /^[A-Za-z0-9_-]{1,128}$/.test(target) ? target : '';
    const row = {at:Date.now(),uid,op,target:label,status};
    if (SOURCES.includes(extra.source)) row.source = extra.source;
    if (typeof extra.reason === 'string' && /^[A-Za-z0-9_ .:-]{1,64}$/.test(extra.reason)) row.reason = extra.reason;
    if (Number.isSafeInteger(extra.eventAt) && extra.eventAt > 0) row.eventAt = extra.eventAt;
    await ref.set(row);
    return ref;
  }
  async function audit(uid, op, target, extra = {}) {
    return append(uid, op, target, typeof extra.status === 'string' ? extra.status : 'authorized', extra);
  }
  // Retention: entries older than AUDIT_DAYS are removed (run daily by the gateway).
  const AUDIT_DAYS = 180;
  async function pruneAudit(now = Date.now()) {
    const old = (await db.ref('audit').orderByChild('at').endAt(now - AUDIT_DAYS*86400000).limitToFirst(500).get()).val() || {};
    const gone = Object.fromEntries(Object.keys(old).map(k => [k,null]));
    if (Object.keys(gone).length) await db.ref('audit').update(gone);
    return Object.keys(gone).length;
  }
  // A console reports its session-ID install prefix when it connects. Each
  // install belongs to one device account; the rules accept session IDs only
  // under the device's current or previous prefix (Firebase rules, G11).
  async function registerDevice(uid, install) {
    permit(validUid(uid) && typeof install === 'string' && /^[0-9A-F]{8}$/.test(install));
    permit(await read('devices/'+uid+'/active') === true);
    await change(db.ref('installOwners/'+install), owner => {
      if (typeof owner === 'string' && owner !== uid) fail(409,'Install ID belongs to another console');
      return uid;
    });
    const prefix = 'S-'+install+'-';
    await change(db.ref('devices/'+uid), row => {
      if (row.active !== true) fail(403,'Device not active');
      if (row.prefix !== prefix) { if (row.prefix) row.previousPrefix = row.prefix; row.prefix = prefix; }
      return row;
    });
  }

  async function profileList(user) {
    permit(user.role === 'player' || allowed(user,'players') || allowed(user,'sessions'));
    const dir = await directory();
    const players = [];
    for (const [id,p] of Object.entries(dir.profiles || {})) {
      if (!inScope(user,id,'players') && !inScope(user,id,'sessions')) continue;
      players.push({id,name:p.name,level:p.difficulty,active:p.active,
        assigned: (user.role === 'player' || allowed(user,'players')) && Object.values(dir.cards || {}).includes(id)});
    }
    return {players,version:dir.revision};
  }

  // History filters shared by the list and the statistics. from/to are Unix ms
  // (inclusive); a session without a clock time (endedAt null) matches only
  // when no date filter is set.
  function historyFilter(user,b) {
    permit(user.role === 'player' || allowed(user,'sessions'));
    if (b.playerId) permit(typeof b.playerId === 'string' && inScope(user,b.playerId,'sessions'));
    if (b.result) check(['TIMEOUT','SUCCESS'].includes(b.result),'Unknown result');
    for (const k of ['from','to'])
      if (b[k] !== undefined) check(Number.isSafeInteger(b[k]) && b[k] >= 0,'Invalid date');
    if (b.from !== undefined && b.to !== undefined) check(b.from <= b.to,'Invalid date range');
    return (id,row) => SID.test(id) && row && id === row.sessionId && inScope(user,row.playerId,'sessions') &&
      (!b.playerId || b.playerId === row.playerId) && (!b.result || b.result === row.result) &&
      (b.from === undefined || (Number.isSafeInteger(row.endedAt) && row.endedAt >= b.from)) &&
      (b.to === undefined || (Number.isSafeInteger(row.endedAt) && row.endedAt <= b.to));
  }

  // All matching sessions (read in key pages of 200, at most 5000 sessions).
  // Each game is one key, so a result uploaded late (offline) or twice is one game.
  async function matchingSessions(keep) {
    const rows = [];
    let end = null, scanned = 0;
    for (;;) {
      let query = db.ref('sessions').orderByKey().startAt('S-');
      query = query.endAt(end || 'S-\uf8ff').limitToLast(200);
      const chunk = Object.entries((await query.get()).val() || {}).sort(([x],[y]) => y.localeCompare(x));
      const fresh = end ? chunk.filter(([id]) => id < end) : chunk;     // endAt is inclusive: skip the overlap
      scanned += fresh.length;
      for (const [id,row] of fresh) if (keep(id,row)) rows.push(row);
      if (chunk.length < 200 || !fresh.length || scanned >= 5000) return {rows,truncated:scanned >= 5000};
      end = chunk.at(-1)[0];
    }
  }

  // Play order across ID formats and consoles: by end time. A game without a
  // clock time (endedAt missing) takes the time of the previous game of the
  // same console (same install ID, lower counter), so it stays in sequence.
  function playOrder(rows) {
    const groups = new Map();
    for (const r of rows) {
      const m = /^S-(?:([0-9A-F]{8})-)?([0-9]{6})$/.exec(r.sessionId);
      const key = m[1] || 'legacy';
      if (!groups.has(key)) groups.set(key,[]);
      groups.get(key).push({r,key,n:Number(m[2])});
    }
    const all = [];
    for (const list of groups.values()) {
      list.sort((a,b) => a.n - b.n);
      let t = 0;
      for (const g of list) { if (Number.isSafeInteger(g.r.endedAt)) t = Math.max(t,g.r.endedAt); g.t = t; all.push(g); }
    }
    all.sort((a,b) => a.t - b.t || a.key.localeCompare(b.key) || a.n - b.n);
    return all.map(g => g.r);
  }
  const listed = r => {
    const {sessionId,playerId,playerName,puzzle,mode,level,mazeSize,result,durationSec,moves,wallHits,pauses,endedAt} = r;
    return {sessionId,playerId,playerName,puzzle,mode,level,mazeSize,result,durationSec,moves,wallHits,pauses,endedAt};
  };

  // Statistics and progress over all matching sessions.
  async function historyStats(user,b) {
    const {rows:found,truncated} = await matchingSessions(historyFilter(user,b));
    const rows = playOrder(found);
    const wins = rows.filter(r => r.result === 'SUCCESS');
    const mean = (list,k) => list.length ? Math.round(10 * list.reduce((t,r) => t + r[k],0) / list.length) / 10 : null;
    const best = wins.reduce((m,r) => !m || r.durationSec < m.durationSec ? r : m,null);
    const players = new Map();
    for (const r of rows) {
      const p = players.get(r.playerId) || {playerId:r.playerId,playerName:r.playerName,games:0,successes:0,bestTimeSec:null};
      p.playerName = r.playerName;                          // the name at the latest game
      p.games++;
      if (r.result === 'SUCCESS') {
        p.successes++;
        if (p.bestTimeSec === null || r.durationSec < p.bestTimeSec) p.bestTimeSec = r.durationSec;
      }
      players.set(r.playerId,p);
    }
    return {
      totalGames: rows.length,
      successes: wins.length,
      successRate: rows.length ? wins.length / rows.length : null,
      bestTime: best ? {durationSec:best.durationSec,sessionId:best.sessionId,playerName:best.playerName,endedAt:best.endedAt ?? null} : null,
      averageSuccessSec: mean(wins,'durationSec'),
      averageMoves: mean(rows,'moves'),
      averageWallHits: mean(rows,'wallHits'),
      players: [...players.values()].sort((x,y) => y.games - x.games),
      series: rows.slice(-200).map(r => ({sessionId:r.sessionId,playerName:r.playerName,endedAt:r.endedAt ?? null,
        result:r.result,durationSec:r.durationSec,moves:r.moves,wallHits:r.wallHits})),
      truncated
    };
  }

  // History in pages of 5, newest first. The cursor is the last session shown.
  async function history(user,b) {
    const keep = historyFilter(user,b);
    if (b.cursor) check(typeof b.cursor === 'string' && SID.test(b.cursor),'Invalid cursor');
    const rows = playOrder((await matchingSessions(keep)).rows).reverse();
    let from = 0;
    if (b.cursor) {
      from = rows.findIndex(r => r.sessionId === b.cursor) + 1;
      if (from === 0) fail(409,'That session is no longer listed. Apply the filters again.');
    }
    const sessions = rows.slice(from,from + 5).map(listed);
    return from + 5 < rows.length ? {sessions,cursor:sessions.at(-1).sessionId} : {sessions};
  }

  async function ensureAdminRemains(users,target) {
    for (const u of users) {
      if (u.uid === target || u.role !== 'admin' || !u.active) continue;
      try { if (!(await auth.getUser(u.uid)).disabled) return; }
      catch (error) { if (error.code !== 'auth/user-not-found') throw error; }
    }
    fail(409,'Cannot remove the last active admin');
  }

  // Deactivate before revoking a linked login. Re-enabling the profile
  // afterwards is deliberate so a lost card never silently regains access.
  async function retireCard(id,unlink) {
    await change(db.ref('playerDirectory'), dir => {
      const profile = dir.profiles?.[id];
      if (!profile) fail(409,'Missing profile');
      profile.active = false;
      if (unlink)
        for (const [card,pid] of Object.entries(dir.cards || {})) if (pid === id) delete dir.cards[card];
      dir.revision = version(dir.revision,dir.revision);
      return dir;
    });
  }

  async function accountMutation(actor,b,target) {
    const creating = b.op === 'userCreate', deleting = b.op === 'userDelete';
    const data = await accountData();
    const nextVersion = version(data.version,b.version);
    const old = data.users?.[target];
    if (!creating && !old) fail(404,'Account missing');
    if (creating && old) fail(409,'UID collision. Retry');
    const users = accounts(data);
    const next = deleting ? null : validateAccount(b,users,(await directory()).profiles || {},target);
    if (old?.role === 'admin' && old.active &&
        (!next?.active || next.role !== 'admin' || next.email !== old.email)) await ensureAdminRemains(users,target);
    if (next) {
      const projected = users.filter(u => u.uid !== target).concat(publicUser(target,next));
      if (projected.length > 20 || Buffer.byteLength(JSON.stringify(projected)) > 6900)
        fail(409, 'Account directory full');
    }
    // Only the display name can change without invalidating authorization.
    const cosmetic = old && next && !old.pending && ['role','email','active','playerId','assigned','permissions']
      .every(k => JSON.stringify(publicUser(target,old)[k]) === JSON.stringify(next[k]));
    if (cosmetic) {
      await auth.updateUser(target,{displayName:next.name});
      await change(db.ref('access'), a => {
        a.version = version(a.version,b.version);
        a.users[target].name = next.name;
        return a;
      });
      return;
    }
    if (old?.playerId && (old.playerId !== next?.playerId || !next?.active))
      await retireCard(old.playerId, old.playerId !== next?.playerId);
    if (next?.playerId && !next.active && next.playerId !== old?.playerId) await retireCard(next.playerId,false);

    // An Auth change cannot be in a database transaction. Deny the changing
    // principal until both stores agree. A failed change remains disabled and
    // can be retried by another admin. No password crosses the admin panel.
    const epoch = Math.max(Date.now(), (old?.epoch || 0)+1);
    const token = randomBytes(16).toString('hex');
    await change(db.ref('access'), a => {
      a.version = version(a.version,b.version);
      permit(a.users?.[actor]?.role === 'admin' && a.users[actor].active && !a.users[actor].pending);
      a.users[target] = {...(old || next),active:false,pending:token,epoch};
      return a;
    });
    let failure;
    try {
      if (creating) {
        await auth.createUser({uid:target, email:next.email,displayName:next.name,
          password:randomBytes(32).toString('base64url'),disabled:!next.active});
      } else if (deleting) {
        try { await auth.deleteUser(target); }
        catch (err) { if (err.code !== 'auth/user-not-found') throw err; }
      } else {
        const patch = {displayName:next.name, disabled:!next.active};
        if (next.email !== old.email) Object.assign(patch,{email:next.email,emailVerified:false,
          password:randomBytes(32).toString('base64url')});
        await auth.updateUser(target,patch);
        await auth.revokeRefreshTokens(target);
      }
    } catch (err) { failure = err; }
    await change(db.ref('access'), a => {
      if (a.users?.[target]?.pending !== token) fail(409, 'Account changed. Reload');
      a.version = version(a.version,nextVersion);
      if (failure && !creating) delete a.users[target].pending;
      else if (failure || deleting) delete a.users[target];
      else a.users[target] = {...next,epoch};
      return a;
    });
    if (failure) fail(409,creating ? 'Cannot create account. Check email' : 'Auth change failed. Account locked. Retry');
  }

  async function mutate(uid,b,ctx) {
    const user = await access(uid,ctx.epoch);
    const {op} = b;
    const isProfile = PLAYER_OPS.includes(op);
    const creating = op === 'create' || op === 'userCreate';
    // Every change is confirmed, account creation included (it can grant admin).
    // Only a new player profile is confirmed by its card scan instead.
    if (op !== 'create' || b.noCard === true) check(b.confirm === true, 'Confirmation required');
    let target;
    if (isProfile) {
      target = creating ? 'P-'+randomBytes(10).toString('hex').toUpperCase() : b.id;
      check(typeof target === 'string' && PID.test(target), 'Invalid profile ID');
      permit(user.role === 'admin' || (user.role === 'facilitator' && !creating && op !== 'delete' &&
        inScope(user,target,'players')));
    } else {
      permit(user.role === 'admin');
      if (ACCOUNT_OPS.includes(op)) {
        target = creating ? randomBytes(16).toString('hex') : b.uid;
        check(validUid(target),'Invalid account');
      } else if (op === 'historyDelete') {
        target = b.sessionId;
        check(typeof target === 'string' && SID.test(target),'Invalid session');
      }
    }

    const log = await append(uid,op,target,'requested',{source:ctx.source});
    try {
      if (isProfile) {
        const users = accounts(await accountData());
        await change(db.ref('playerDirectory'), dir => applyProfile(dir,b,ctx.card,users,target));
      } else if (ACCOUNT_OPS.includes(op)) await accountMutation(uid,b,target);
      else if (op === 'settingsSave') {
        const {standard,advanced,expert} = b;
        check([standard,advanced,expert].every(t => Number.isInteger(t) && t>=30 && t<=3600), 'Use 30-3600 seconds');
        await change(db.ref('gameSettings'), s => ({standard,advanced,expert,version:version(s.version,b.version)}));
      } else if (op === 'historyDelete') {
        if (!(await read('sessions/'+target))) fail(404,'Session missing');
        await db.ref().update({['sessions/'+target]:null, ['sessionTombstones/'+target]:Date.now()});
      } else fail(400,'Unknown operation');
    } catch (err) {
      await log.update({status:'failed'});
      throw err;
    }
    await log.update({status:'applied'});
    return {ok:true};
  }

  // One gateway for the single physical console. Serialize cross-service
  // changes and re-check the actor after waiting. RTDB revisions detect stale UIs.
  let tail = Promise.resolve();
  async function run(uid,body,ctx={}) {
    check(body && typeof body.op === 'string', 'Missing operation');
    if (WRITES.includes(body.op)) {
      const job = tail.then(() => mutate(uid,body,ctx));
      tail = job.catch(() => {});
      return job;
    }
    const user = await access(uid,ctx.epoch);
    if (body.op === 'me') return user;
    if (body.op === 'players') return profileList(user);
    if (body.op === 'history') return history(user,body);
    if (body.op === 'historyStats') return historyStats(user,body);
    permit(user.role === 'admin');
    if (body.op === 'users') {
      const data = await accountData();
      return {users:accounts(data), version:data.version};
    }
    if (body.op === 'settings') return (await read('gameSettings')) || {...GAME};
    if (body.op === 'audit') {
      // Pages of 20, newest first; `before` is the key of the oldest entry shown.
      let query = db.ref('audit').orderByKey();
      if (body.before !== undefined) {
        check(typeof body.before === 'string' && /^[A-Za-z0-9_-]{1,40}$/.test(body.before),'Invalid cursor');
        query = query.endBefore(body.before);
      }
      const rows = Object.entries((await query.limitToLast(20).get()).val() || {})
        .sort(([x],[y]) => y.localeCompare(x));
      const entries = rows.map(([key,row]) => ({key,...row}));
      return rows.length === 20 ? {entries,before:rows.at(-1)[0]} : {entries};
    }
    fail(400,'Unknown operation');
  }

  return {access,run,findPlayers,audit,pruneAudit,registerDevice};
}

module.exports = {createDomain,validUid,validEmail,validName,change};
