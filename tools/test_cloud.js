// Website on Firebase Hosting (cloud mode), end to end without hardware or a
// Firebase project: the real pages and Website/cloud.js in jsdom, an in-memory
// Firebase (tools/fake_firebase.js) and a simulated console following
// ESP32/cloud_commands.h (tools/cloud_console_sim.js).
// The Firebase RULES are not evaluated here: see backend/test-rules-cloud.js.
//   npm install --prefix tools/.web-test --ignore-scripts --no-save jsdom@27
//   node --test tools/test_cloud.js
'use strict';
const {JSDOM} = (() => { try { return require('jsdom'); }
  catch { return require(require('node:path').join(__dirname,'.web-test','node_modules','jsdom')); } })();
const {readFileSync} = require('node:fs');
const path = require('node:path');
const {test} = require('node:test');
const assert = require('node:assert/strict');
const {createFakeFirebase} = require('./fake_firebase');
const {CloudConsoleSim} = require('./cloud_console_sim');
const page = name => readFileSync(path.join(__dirname,'..','Website',name),'utf8');
const wait = (ms = 0) => new Promise(r => setTimeout(r, ms));
const until = async (fn, ms = 3000) => { for (let i = 0; i < ms / 10; i++) { const v = await fn(); if (v) return v; await wait(10); } return fn(); };

const USERS = {
  adminuid: {email:'admin@test.example', password:'admin-pass'},
  facuid: {email:'facilitator@test.example', password:'fac-pass'},
  boxuid: {email:'console@test.example', password:'device-pass-123456'}
};
function world(t) {
  let offset = 0;
  const clock = () => Date.now() + offset;
  const fb = createFakeFirebase({users:USERS, clock});
  fb.write('access/users/adminuid', {role:'admin', active:true, name:'Admin'});
  fb.write('access/users/facuid', {role:'facilitator', active:true, name:'Facilitator'});
  fb.write('devices/boxuid', {active:true});
  const sim = new CloudConsoleSim(fb, {clock});
  sim.publish();
  const loop = setInterval(() => sim.poll(), 15);
  t.after(() => clearInterval(loop));
  return {fb, sim, clock, advance: ms => { offset += ms; }};
}
async function open(t, w, name, query = '') {
  const {window: win} = new JSDOM(page(name), {url:'https://escape-box.web.app/' + name + query, runScripts:'outside-only', pretendToBeVisual:true});
  t.after(() => win.close());
  win.firebase = w.fb.firebase;
  win.ESCAPE_SITE = {facilitatorEmail:USERS.facuid.email, adminEmail:USERS.adminuid.email};
  win.structuredClone = structuredClone;
  win.confirm = () => true;
  win.alert = () => {};
  if (!win.crypto?.subtle) Object.defineProperty(win,'crypto',{value:require('node:crypto').webcrypto});
  win.HTMLDialogElement && (win.HTMLDialogElement.prototype.showModal ||= function () { this.open = true; });
  win.HTMLDialogElement && (win.HTMLDialogElement.prototype.close ||= function (v) { this.open = false; if (v !== undefined) this.returnValue = v; this.dispatchEvent(new win.Event('close')); });
  win.SVGElement && (win.SVGElement.prototype.getBoundingClientRect ||= () => ({left:0,top:0,width:640,height:220}));
  win.eval(page('cloud.js'));
  win.eval(page(name === 'settings.html' ? 'settings.js' : 'script.js'));
  await wait(20);
  const $ = id => win.document.getElementById(id);
  const tabs = () => [...win.document.querySelectorAll('[data-tab]')].filter(x => !x.hidden).map(x => x.dataset.tab);
  return {win, $, tabs, cloud: win.EscapeCloud};
}
function answerPassword(win, password) {
  const dialog = win.document.getElementById('reauthDialog');
  dialog.showModal = function () {
    this.open = true;
    setTimeout(() => {
      win.document.getElementById('reauthPassword').value = password;
      this.returnValue = 'ok'; this.open = false;
      this.dispatchEvent(new win.Event('close'));
    }, 0);
  };
}

test('sign-in page: facilitator password, Admin button, switch to admin, sign out', async t => {
  const w = world(t);
  let s = await open(t, w, 'settings.html');
  assert.ok(s.cloud, 'cloud mode detected on Firebase Hosting');
  assert.equal(s.$('login').hidden, false);
  assert.equal(s.$('emailField').hidden, true);                  // password only
  assert.equal(s.$('adminLogin').hidden, false);
  s.$('forgotAdmin').click();                                     // forgot the admin password: link by email
  await until(() => w.fb.auth.resets.length);
  assert.deepEqual([...w.fb.auth.resets], [USERS.adminuid.email]);
  w.fb.auth.resets.length = 0;
  s.$('password').value = 'wrong';
  s.$('login').querySelector('.btn-start').click();
  await until(() => /Wrong password/.test(s.$('loginMsg').textContent));
  assert.match(s.$('loginMsg').textContent, /Wrong password/);
  s.$('password').value = 'fac-pass';
  s.$('login').querySelector('.btn-start').click();
  await until(() => !s.$('account').hidden);
  assert.equal(s.$('title').textContent, 'Facilitator panel');
  assert.deepEqual(s.tabs(), ['history']);
  assert.equal(s.$('switchAdmin').hidden, false);
  assert.equal(s.$('password').value, '');                       // never kept in the page
  s.$('logout').click();                                         // signing out reloads the sign-in page
  await until(() => !w.fb.auth.currentUser);
  const s2 = await open(t, w, 'settings.html');
  await until(() => !s2.$('login').hidden);
  answerPassword(s2.win, 'admin-pass');                          // Admin with an empty box asks for the password
  s2.$('adminLogin').click();
  await until(() => s2.$('title').textContent === 'Admin panel');
  assert.equal(s2.$('title').textContent, 'Admin panel');
  await w.fb.auth.signOut();
  const s3 = await open(t, w, 'settings.html');
  await until(() => !s3.$('login').hidden);
  s3.$('password').value = 'fac-pass';
  s3.$('login').querySelector('.btn-start').click();
  await until(() => s3.$('title').textContent === 'Facilitator panel');
  s = s3;
  answerPassword(s.win, 'admin-pass');
  s.$('switchAdmin').click();
  await until(() => s.$('title').textContent === 'Admin panel');
  assert.deepEqual(s.tabs(), ['players','history','game','wifi','audit']);   // no account management: two shared accounts
  assert.equal(s.$('switchAdmin').hidden, true);
  assert.equal(s.$('cloudAccounts').hidden, false);
  // Admin stays signed in on this browser until Sign out (a reload keeps it).
  const again = await open(t, w, 'settings.html');
  await until(() => !again.$('account').hidden);
  assert.equal(again.$('title').textContent, 'Admin panel');
  s.$('resetFacilitator').click();
  await until(() => w.fb.auth.resets.length);
  assert.deepEqual(w.fb.auth.resets, [USERS.facuid.email]);
  const before = Object.values(w.fb.get('audit') || {}).filter(a => a.op === 'logout').length;
  s.$('logout').click();
  await until(() => !w.fb.auth.currentUser);
  assert.equal(w.fb.auth.currentUser, null);
  assert.equal(Object.values(w.fb.get('audit') || {}).filter(a => a.op === 'logout').length, before + 1);
});

test('admin and facilitator operations through Firebase and the console', async t => {
  const w = world(t);
  const s = await open(t, w, 'settings.html');
  const cloud = s.cloud;
  await cloud.signIn(USERS.facuid.email, 'fac-pass');
  for (const op of ['settingsSave','historyDelete','audit','scan','create','wifiStatus','wifiConnect','users','settings'])
    await assert.rejects(cloud.run({op, confirm:true}), {status:403}, op);
  assert.equal((await cloud.run({op:'players'})).players.length, 0);
  await cloud.signIn(USERS.adminuid.email, 'admin-pass');
  // New player: the card comes from the console's reader, never from the page.
  assert.equal((await cloud.run({op:'scan', id:''})).ok, true);
  assert.equal(w.sim.tapCard('04A1B2C3'), 'captured');
  assert.equal((await cloud.run({op:'scanStatus'})).captured, true);
  assert.equal((await cloud.run({op:'create', name:'Dana', level:1, version:0})).ok, true);
  const dir = w.fb.get('playerDirectory');
  const dana = Object.keys(dir.profiles)[0];
  assert.equal(dir.cards['04A1B2C3'], dana);
  assert.equal(dir.revision, 1);
  assert.equal(w.fb.get('console/scan'), null);                 // scan closed after saving
  await cloud.run({op:'scan', id:''}); w.sim.tapCard('04A1B2C3');
  assert.equal((await cloud.run({op:'scanStatus'})).duplicate, true);
  await assert.rejects(cloud.run({op:'create', name:'Copy', level:1, version:1}), {status:400});
  await cloud.run({op:'cancelScan'});
  await assert.rejects(cloud.run({op:'disable', id:dana, version:0, confirm:true}), {status:409});   // stale version
  assert.equal((await cloud.run({op:'disable', id:dana, version:1, confirm:true})).ok, true);
  assert.equal(w.fb.get('playerDirectory').profiles[dana].active, false);
  await cloud.run({op:'enable', id:dana, version:2, confirm:true});
  // Timers, Wi-Fi, history.
  await assert.rejects(cloud.run({op:'settingsSave', standard:200, advanced:150, expert:100, version:0}), {status:400});
  assert.equal((await cloud.run({op:'settingsSave', standard:200, advanced:150, expert:100, version:0, confirm:true})).ok, true);
  assert.equal(w.fb.get('gameSettings').version, 1);
  assert.equal((await cloud.run({op:'wifiStatus'})).ssid, 'SimNet');
  await assert.rejects(cloud.run({op:'wifiConnect', ssid:'Lab', password:'12345678'}), {status:400});
  assert.equal((await cloud.run({op:'wifiConnect', ssid:'Lab', password:'12345678', confirm:true})).ok, true);
  assert.equal(w.sim.wifi.ssid, 'Lab');
  assert.equal(w.fb.get('console/inbox'), null);                // read once, then deleted
  assert.equal(w.fb.get('console/outbox'), null);               // each reply removed after reading
  w.fb.write('sessions/S-0A1B2C3D-000001', {sessionId:'S-0A1B2C3D-000001', playerId:dana, playerName:'Dana', result:'SUCCESS',
    durationSec:90, moves:20, wallHits:2, pauses:0, level:1, mazeSize:5, puzzle:'maze', mode:'movement', endedAt:w.clock()});
  await cloud.signIn(USERS.facuid.email, 'fac-pass');
  assert.equal((await cloud.run({op:'history'})).sessions.length, 1);
  assert.equal((await cloud.run({op:'historyStats'})).totalGames, 1);
  await cloud.signIn(USERS.adminuid.email, 'admin-pass');
  assert.equal((await cloud.run({op:'historyDelete', sessionId:'S-0A1B2C3D-000001', confirm:true})).ok, true);
  assert.equal(w.fb.get('sessions'), null);
  assert(w.fb.get('sessionTombstones/S-0A1B2C3D-000001'));
  // Audit: newest first, paged, never an email, password or card number.
  w.sim.uploadOfflineAudit([{kind:'code_wrong', cmd:'', ok:false}, {kind:'command', cmd:'RESET', ok:true}]);
  const all = [];
  for (let p = await cloud.run({op:'audit'}); ; p = await cloud.run({op:'audit', before:p.before})) { all.push(...p.entries); if (!p.before) break; }
  const ops = all.map(a => a.op);
  for (const op of ['login.ok','create','disable','enable','settingsSave','wifiConnect','historyDelete','offline.command'])
    assert(ops.includes(op), 'audit has ' + op);
  assert.equal(new Set(all.map(a => a.key)).size, all.length);                    // no page overlap
  assert(all.every((a, i) => i === 0 || all[i - 1].at >= a.at));                  // newest first
  assert(!/test\.example|pass|04A1B2C3/.test(JSON.stringify(all)));
});

test('an unregistered chip: the facilitator adds its player on the dashboard', async t => {
  const w = world(t);
  const s = await open(t, w, 'settings.html');
  await assert.rejects(s.cloud.run({op:'register', card:'04FFEE01', name:'Eve', password:'pass', level:1}), {status:401});   // signed out
  await s.cloud.signIn(USERS.facuid.email, 'fac-pass');
  await assert.rejects(s.cloud.run({op:'register', card:'04FFEE01', name:'Eve', password:'pass', level:1}), {status:409});   // never tapped
  const d = await open(t, w, 'index.html');
  assert.equal(d.$('newChip').hidden, true);
  const submit = () => d.$('newChipForm').dispatchEvent(new d.win.Event('submit', {cancelable:true}));
  await wait(40);
  assert.equal(w.sim.tapCard('04FFEE01'), 'unknown');
  await until(() => !d.$('newChip').hidden);
  assert.match(d.$('newChipLive').textContent, /New chip scanned/);
  assert.equal(d.win.document.activeElement.id, 'newChipName');
  submit();
  assert.match(d.$('newChipMsg').textContent, /Enter a name/);
  d.$('newChipName').value = '<b>';
  submit();
  assert.equal(d.$('newChipName').getAttribute('aria-invalid'), 'true');
  // A name typed for one chip is never kept for another chip.
  d.$('newChipName').value = 'Wrong chip';
  w.sim.tapCard('04FFEE02');
  await until(() => d.$('newChipName').value === '');
  assert.match(d.$('newChipMsg').textContent, /different chip/);
  d.$('newChipName').value = ' Maya ';
  submit();
  assert.match(d.$('newChipMsg').textContent, /Enter a password/);
  d.$('newChipPass').value = 'abc';
  submit();
  assert.match(d.$('newChipMsg').textContent, /at least 4/);
  assert.equal(d.$('newChipPass').getAttribute('aria-invalid'), 'true');
  d.$('newChipPass').value = 'moon 42!';
  d.$('newChipLevel').value = '2';
  submit();
  await until(() => /tap the chip again/.test(d.$('newChipMsg').textContent));
  const dir = w.fb.get('playerDirectory'), id = Object.keys(dir.profiles)[0];
  assert.deepEqual(dir, {revision:1, profiles:{[id]:{name:'Maya', active:true, difficulty:2}}, cards:{'04FFEE02':id}});
  await until(() => !w.fb.get('console/scan'));
  assert.equal(w.sim.tapCard('04FFEE02'), 'identified');
  await until(() => d.$('newChip').hidden);
  // The same player by name and password; only a hash is stored, never the password.
  assert.equal(d.$('newChipPass').value, '');
  assert.equal(w.sim.passwordLogin('maya', 'moon 43!'), 'WRONG_PASSWORD');
  assert.equal(w.sim.passwordLogin('maya', 'moon 42!'), 'identified');
  assert(!/moon 42/.test(JSON.stringify(w.fb.get(''))));
  w.fb.write('console/scan', {unknown:true, card:'04FFEE04', at:w.clock()});
  await assert.rejects(s.cloud.run({op:'register', card:'04FFEE04', name:'MAYA', password:'pass', level:1}), /already a player called/);
  // Taken, stale and full are refused.
  w.fb.write('console/scan', {unknown:true, card:'04FFEE02', at:w.clock()});
  await assert.rejects(s.cloud.run({op:'register', card:'04FFEE02', name:'Copy', password:'pass', level:1}), {status:409});
  w.fb.write('console/scan', {unknown:true, card:'04FFEE03', at:w.clock() - 400000});
  await assert.rejects(s.cloud.run({op:'register', card:'04FFEE03', name:'Late', password:'pass', level:1}), {status:409});
  assert.equal(Object.keys(w.fb.get('playerDirectory').profiles).length, 1);
  const audit = Object.values(w.fb.get('audit'));
  assert(audit.some(a => a.op === 'register' && a.status === 'applied' && a.uid === 'facuid' && a.target === id));
  assert(!/04FFEE0/.test(JSON.stringify(audit)));              // no chip numbers in the log
});

test('live game control through Firebase: facilitator runs games, reset confirmation, stale commands refused', async t => {
  const w = world(t);
  w.fb.write('playerDirectory', {revision:1, profiles:{'P-AAAAAAAAAAAAAAAAAAAA':{name:'Dana', active:true, difficulty:1}},
    cards:{'04A1B2C3':'P-AAAAAAAAAAAAAAAAAAAA'}});
  const s = await open(t, w, 'settings.html');
  await s.cloud.signIn(USERS.facuid.email, 'fac-pass');
  const msgs = [];
  let opened = 0;
  const link = s.cloud.consoleLink({onOpen: () => opened++, onClose: () => {}, onMessage: m => msgs.push(m)});
  await until(() => opened);
  assert.equal(link.isOpen(), true);
  w.sim.tapCard('04A1B2C3');
  await until(() => msgs.some(m => m.type === 'state' && m.playerId === 'P-AAAAAAAAAAAAAAAAAAAA'));
  assert(msgs.some(m => m.type === 'event' && m.event === 'PLAYER_IDENTIFIED'));
  const ack = async (cmd, extra = {}) => {
    const id = 100 + msgs.length;
    await wait(40);                                          // the console's latest state has reached the page
    link.send({type:'command', cmd, id, ...extra});
    return until(() => msgs.find(m => m.type === 'ack' && m.id === id));
  };
  assert.equal((await ack('SET_TIME', {seconds:420})).ok, true);          // the next game's time
  assert.equal(w.sim.game.timeLimit, 420);
  assert.equal((await ack('START')).ok, true);
  assert.equal(w.sim.game.state, 'RUNNING');
  assert.equal((await ack('SET_TIME', {seconds:600})).reason, 'INVALID_STATE');   // never during a game
  assert.equal(w.sim.game.timeLimit, 420);
  assert.equal((await ack('PAUSE')).ok, true);
  assert.equal((await ack('RESET')).reason, 'ACCESS_DENIED');           // no confirmation
  assert.equal(w.sim.game.state, 'PAUSED');
  assert.equal((await ack('RESET', {confirm:true})).ok, true);
  assert.equal(w.sim.game.state, 'IDLE');
  assert.equal((await ack('START')).reason, 'ACCESS_DENIED');           // facilitator, nobody identified
  // A command written long ago (console was off) never runs later.
  const ref = w.fb.ref('console/inbox').push();
  await ref.set({kind:'command', cmd:'START', id:999, by:'facuid', role:'facilitator', at:w.clock() - 60000, scope:'', session:''});
  await until(() => !w.fb.get('console/inbox'));
  assert.equal(w.fb.get('console/outbox/' + ref.key).reason, 'EXPIRED');
  // Every command's outcome is in the audit log.
  const audit = Object.values(w.fb.get('audit'));
  assert(audit.some(a => a.op === 'START' && a.status === 'applied' && a.uid === 'facuid'));
  assert(audit.some(a => a.op === 'RESET' && a.status === 'denied' && a.reason === 'ACCESS_DENIED'));
});

test('dashboard page: Game history opens on click with the newest 5 games', async t => {
  const w = world(t);
  for (let n = 1; n <= 7; n++) w.fb.write('sessions/S-00000' + n, {sessionId:'S-00000' + n, playerId:'P-1234567890ABCDEF1234',
    playerName:'Player ' + n, puzzle:'maze', mode:'movement', level:1, mazeSize:5, result:n % 2 ? 'SUCCESS' : 'TIMEOUT',
    durationSec:60 + n, moves:n, wallHits:0, pauses:0, endedAt:w.clock() - 100000 + n});
  await w.fb.auth.signInWithEmailAndPassword(USERS.facuid.email, 'fac-pass');
  const d = await open(t, w, 'index.html');
  assert.equal(d.$('historyPanel').hidden, true);
  d.$('historyBtn').click();
  await until(() => d.$('recentList').children.length);
  assert.deepEqual([...d.win.document.querySelectorAll('.recent-name')].map(x => x.textContent),
    ['Player 7','Player 6','Player 5','Player 4','Player 3']);
  assert.equal(w.fb.get('console/inbox'), null);                 // nothing was sent to the console
});

test('dashboard page: signed-in facilitator sees the console state from Firebase', async t => {
  const w = world(t);
  w.fb.write('playerDirectory', {revision:1, profiles:{'P-AAAAAAAAAAAAAAAAAAAA':{name:'Dana', active:true, difficulty:1}},
    cards:{'04A1B2C3':'P-AAAAAAAAAAAAAAAAAAAA'}});
  await w.fb.auth.signInWithEmailAndPassword(USERS.facuid.email, 'fac-pass');
  const d = await open(t, w, 'index.html');
  await wait(150);
  w.sim.tapCard('04A1B2C3');
  await until(() => /Dana/.test(d.win.document.body.textContent));
  assert.match(d.win.document.body.textContent, /Dana/);
});

test('difficulty: facilitator picks level 1-3 before the game, maze and timer follow, locked while playing', async t => {
  const w = world(t);
  w.fb.write('playerDirectory', {revision:1, profiles:{'P-AAAAAAAAAAAAAAAAAAAA':{name:'Dana', active:true, difficulty:1}},
    cards:{'04A1B2C3':'P-AAAAAAAAAAAAAAAAAAAA'}});
  await w.fb.auth.signInWithEmailAndPassword(USERS.facuid.email, 'fac-pass');
  const d = await open(t, w, 'index.html');
  const btn = level => d.win.document.querySelector(`#levelPicker [data-level="${level}"]`);
  const cells = () => d.$('floor').querySelectorAll('rect.cell').length;
  await until(() => !btn(2).disabled);
  assert.equal(btn(1).getAttribute('aria-pressed'), 'true');
  assert.equal(cells(), 49);                                  // Easy: 7x7
  for (const [level, n, time] of [[2, 9, '08:00'], [3, 11, '06:00'], [1, 7, '10:00']]) {
    btn(level).click();
    await until(() => btn(level).getAttribute('aria-pressed') === 'true' && cells() === n * n);
    assert.equal(w.sim.game.level, level);
    assert.equal(w.sim.game.mazeSize, n);
    assert.equal(d.$('timerDigits').textContent, time);
    assert.match(d.$('levelNote').textContent, new RegExp(`Level ${level}.*${n}×${n} maze, ${time}`));
    // The board shows the console's own maze, wall for wall.
    const walls = d.$('walls').getAttribute('d');
    const expected = (w.sim.game.maze.match(/./g)).reduce((acc, ch, i) => {
      const x = i % n, y = Math.floor(i / n), v = parseInt(ch, 16), c = 500 / n;
      if (y > 0 && v & 1) acc += `M${x * c} ${y * c}h${c}`;
      if (x > 0 && v & 8) acc += `M${x * c} ${y * c}v${c}`;
      return acc;
    }, 'M0 0H500V500H0Z');
    assert.equal(walls, expected);
  }
  btn(3).click();
  await until(() => w.sim.game.level === 3);
  w.sim.tapCard('04A1B2C3');
  await until(() => !d.$('btnStart').disabled);
  d.$('btnStart').click();
  await until(() => w.sim.game.state === 'RUNNING');
  await until(() => btn(1).disabled && btn(2).disabled && btn(3).disabled);
  assert.match(d.$('levelNote').textContent, /locked until Reset/);
  // Even a direct LEVEL command (e.g. another tab) is refused during a game.
  const msgs = [];
  let opened = 0;
  const link = d.cloud.consoleLink({onOpen: () => opened++, onClose: () => {}, onMessage: m => msgs.push(m)});
  await until(() => opened);
  await wait(40);
  link.send({type:'command', cmd:'LEVEL', level:1, id:77});
  const ack = await until(() => msgs.find(m => m.type === 'ack' && m.id === 77));
  assert.equal(ack.ok, false);
  assert.equal(ack.reason, 'INVALID_STATE');
  assert.equal(w.sim.game.level, 3);
  // The result keeps the level, and a reset gives a new maze of the same level.
  const before = w.sim.game.maze;
  w.sim.endGame('SUCCESS');
  link.send({type:'command', cmd:'RESET', id:78, confirm:true});
  await until(() => msgs.find(m => m.type === 'ack' && m.id === 78));
  assert.equal(w.sim.game.level, 3);
  assert.equal(w.sim.game.mazeSize, 11);
  assert.notEqual(w.sim.game.maze, before);
  const audit = Object.values(w.fb.get('audit'));
  assert(audit.some(a => a.op === 'LEVEL' && a.status === 'applied' && a.uid === 'facuid'));
  assert(audit.some(a => a.op === 'LEVEL' && a.status === 'denied' && a.reason === 'INVALID_STATE'));
});

test('developer timings in cloud mode (?debug): Firebase round trips measured, CSV export, nothing shown on the page', async t => {
  const w = world(t);
  await w.fb.auth.signInWithEmailAndPassword(USERS.facuid.email, 'fac-pass');
  const logs = [];
  const d = await open(t, w, 'index.html', '?debug');
  d.win.console.log = (...a) => logs.push(a.join(' '));
  d.win.console.table = () => {};
  assert.equal(typeof d.win.escapePerf, 'object');
  const btn = level => d.win.document.querySelector(`#levelPicker [data-level="${level}"]`);
  await until(() => !btn(2).disabled);
  btn(2).click();
  await until(() => w.sim.game.level === 2 && logs.some(l => l.includes('cloud.cmd->ack')));
  const csv = d.win.escapePerf.csv();
  assert.match(csv, /^metric,n,avg_ms,min_ms,max_ms,p95_ms/);
  for (const name of ['cloud.cmd->ack', 'rtdb.cmd_write_confirmed', 'cloud.console_online'])
    assert.match(csv, new RegExp('^' + name.replace(/[.>-]/g, m => '\\' + m) + ',1,', 'm'), name);
  assert(!/PERF|cmd->ack/.test(d.win.document.body.textContent));   // developer-only: console, not the page
});
