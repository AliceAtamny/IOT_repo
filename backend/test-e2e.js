'use strict';
// End-to-end test of the admin system WITHOUT hardware or a Firebase project:
// the real HTTPS/WSS gateway (server.js, security.js, bridge.js, actions.js,
// domain.js), real HTTP requests and WebSockets, a simulated console on /device
// (console-simulator.js), and in-memory doubles for Firebase Auth and the
// Realtime Database. Needs openssl (for a throw-away localhost certificate).
const assert = require('node:assert/strict');
const {test} = require('node:test');
const https = require('node:https');
const fs = require('node:fs'), os = require('node:os'), path = require('node:path');
const {execFileSync} = require('node:child_process');
const WebSocket = require('ws');
const {createGateway} = require('./server');
const {createDomain} = require('./domain');
const {bootstrap} = require('./bootstrap');
const {ConsoleSimulator} = require('./console-simulator');

/* ---------- in-memory Realtime Database (same double as test-domain.js) ---------- */
function memoryDb() {
  const root = {};
  let counter = 0;
  function ref(p = '') {
    const keys = p.split('/').filter(Boolean);
    const value = () => structuredClone(keys.reduce((n,k) => n?.[k],root) ?? null);
    let min = '', max = '\uffff', before = null, limit = Infinity, first = false, child = null;
    return {
      async set(data) {
        const obj = keys.slice(0,-1).reduce((v,k) => v[k] ||= {}, root);
        if (data === null) delete obj[keys.at(-1)]; else obj[keys.at(-1)] = structuredClone(data);
      },
      async update(data) { for (const [k,v] of Object.entries(data)) await ref(p+'/'+k).set(v); },
      push() { return ref(p+'/'+String(++counter).padStart(6,'0')); },
      async transaction(fn) {
        fn(null);
        const result = fn(value());
        if (result !== undefined) await this.set(result);
        return {committed:result!==undefined};
      },
      orderByKey() { return this; }, orderByChild(c) { child = c; return this; },
      startAt(k) { min = k; return this; }, endAt(k) { max = k; return this; }, endBefore(k) { before = k; return this; },
      limitToLast(n) { limit = n; return this; }, limitToFirst(n) { limit = n; first = true; return this; },
      async get() {
        const v = value();
        if (limit === Infinity && before === null) return {val:() => v};
        if (child) {
          const rows = Object.entries(v || {}).filter(([,r]) => r[child] <= max).sort(([,a],[,b]) => a[child]-b[child]);
          return {val:() => Object.fromEntries(first ? rows.slice(0,limit) : rows.slice(-limit))};
        }
        const chunk = Object.entries(v || {}).sort().filter(([k]) => k>=min && k<=max && (before===null || k<before));
        return {val:() => Object.fromEntries(first ? chunk.slice(0,limit) : chunk.slice(-limit))};
      }
    };
  }
  return {ref, root};
}

/* ---------- Firebase Auth + Identity Toolkit doubles ---------- */
function fakeFirebase(clock) {
  const users = {}, passwords = {}, tokens = new Map();
  let seq = 0;
  const issue = uid => {
    const t = 'tok-'+(++seq);
    tokens.set(t,{uid, exp:Math.floor(clock()/1000)+3600, auth_time:Math.floor(clock()/1000), issued:clock()});
    return t;
  };
  const auth = {
    async getUser(uid) { if (!users[uid]) throw Object.assign(new Error('x'),{code:'auth/user-not-found'}); return users[uid]; },
    async createUser({uid,password,...f}) { users[uid] = {...f}; passwords[f.email] = password; },
    async updateUser(uid,f) { Object.assign(users[uid],f); if (f.password) passwords[users[uid].email] = f.password; },
    async deleteUser(uid) { delete users[uid]; },
    async revokeRefreshTokens(uid) { users[uid].revokedAt = clock(); },
    async verifyIdToken(t) {
      const row = tokens.get(t);
      if (!row) throw new Error('bad token');
      const u = users[row.uid];
      if (!u || u.disabled || (u.revokedAt && row.issued < u.revokedAt)) throw new Error('revoked');
      return row;
    }
  };
  const post = async (url,{body}) => {
    const b = JSON.parse(body);
    if (url.includes('sendOobCode')) return {ok:true, json:async () => ({})};
    const uid = Object.keys(users).find(k => users[k].email === b.email);
    if (!uid || passwords[b.email] !== b.password || users[uid].disabled) return {ok:false, json:async () => ({})};
    return {ok:true, json:async () => ({idToken:issue(uid)})};
  };
  // What "Set or reset password" + the email link would do.
  const setPassword = (email,pw) => { passwords[email] = pw; };
  return {auth, post, users, setPassword, issue};
}

/* ---------- harness ---------- */
async function start(t) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(),'escape-e2e-'));
  t.after(() => fs.rmSync(dir,{recursive:true,force:true}));
  execFileSync('openssl',['req','-x509','-newkey','ec','-pkeyopt','ec_paramgen_curve:prime256v1','-nodes','-days','1',
    '-subj','/CN=localhost','-addext','subjectAltName=DNS:localhost','-keyout',path.join(dir,'key.pem'),'-out',path.join(dir,'cert.pem')],{stdio:'ignore'});
  const cert = fs.readFileSync(path.join(dir,'cert.pem')), key = fs.readFileSync(path.join(dir,'key.pem'));
  let offset = 0;
  const realNow = Date.now.bind(Date);
  t.mock.method(Date,'now',() => realNow() + offset);
  const clock = () => Date.now();
  const db = memoryDb(), fb = fakeFirebase(clock);
  // First admin and the console's device account, exactly as in Documentation/admin_management.md §5.
  fb.users.adminuid = {email:'admin@test.example', displayName:'Alice'};
  fb.users.boxuid = {email:'console@test.example'};
  await bootstrap({db,auth:fb.auth},'adminuid','boxuid','Alice');
  fb.setPassword('admin@test.example','admin-pass-1');
  // Probe for a free port, then bind the gateway to it (origin must name the port).
  const port = await new Promise(r => { const s = require('node:net').createServer().listen(0,'127.0.0.1',() => { const p = s.address().port; s.close(() => r(p)); }); });
  const origin = 'https://localhost:'+port;
  const server = createGateway({auth:fb.auth, db, domain:createDomain({auth:fb.auth,db}), origin, apiKey:'test-key', tls:{cert,key}, post:fb.post});
  await new Promise(r => server.listen(port,'127.0.0.1',r));
  const sockets = new Set();
  server.on('connection',s => { sockets.add(s); s.on('close',() => sockets.delete(s)); });
  server.on('secureConnection',s => { sockets.add(s); s.on('close',() => sockets.delete(s)); });
  const clients = [];
  const deviceToken = fb.issue('boxuid');
  const sim = new ConsoleSimulator({url:'wss://localhost:'+port+'/device', ca:cert, token:async () => deviceToken,
    directory:() => db.root.playerDirectory || null, settingsVersion:() => db.root.gameSettings?.version || 0});
  await sim.connect();
  const beat = setInterval(() => sim.sendState(),1000);
  t.after(() => new Promise(r => {               // tear down even after a failed assertion
    clearInterval(beat);
    sim.ws?.terminate();
    for (const c of clients) c.terminate();
    for (const s of sockets) s.destroy();
    server.close(() => r());
  }));

  function request(method, pathname, body, {cookie, headers = {}} = {}) {
    return new Promise((resolve,reject) => {
      const data = body === undefined ? undefined : JSON.stringify(body);
      const req = https.request({host:'localhost', port, path:pathname, method, ca:cert,
        headers:{...(data ? {'Content-Type':'application/json','Content-Length':Buffer.byteLength(data)} : {}),
          Origin:origin, ...(cookie ? {Cookie:cookie} : {}), ...headers}}, res => {
        let text = '';
        res.on('data',c => text += c);
        res.on('end',() => { let json; try { json = JSON.parse(text); } catch {}
          resolve({status:res.statusCode, headers:res.headers, json, text}); });
      });
      req.on('error',reject);
      if (data) req.write(data);
      req.end();
    });
  }
  async function signIn(email,password) {
    const r = await request('POST','/api/login',{email,password});
    if (r.status !== 200) return {status:r.status, error:r.json?.error};
    const cookie = r.headers['set-cookie'][0].split(';')[0];
    const act = (op,fields={}) => request('POST','/api/action',{op,...fields},{cookie}).then(x => ({status:x.status, ...x.json}));
    return {status:200, account:r.json, cookie, setCookie:r.headers['set-cookie'][0], act,
      reauth:pw => request('POST','/api/reauth',{password:pw},{cookie}).then(x => ({status:x.status, ...x.json}))};
  }
  function live(cookie) {
    return new Promise((resolve) => {
      const ws = new WebSocket('wss://localhost:'+port+'/ws',{ca:cert, headers:{Origin:origin, Cookie:cookie}});
      clients.push(ws);
      const msgs = [];
      let id = 0;
      ws.on('message',raw => { if (process.env.DEBUG_E2E) console.log('BROWSER<-',String(raw).slice(0,160)); msgs.push(JSON.parse(raw)); });
      ws.on('close',code => { ws.closedWith = code; resolve({ws,msgs,closed:code}); });
      ws.on('open',() => resolve({ws,msgs,
        lastState:() => msgs.filter(m => m.type === 'state').at(-1),
        async command(cmd,extra={}) {
          const myId = ++id + 1000*msgs.length;
          sim.sendState();                               // the console's latest state reaches the gateway first
          await new Promise(r => setTimeout(r,150));     // (separate sockets: no ordering between them)
          ws.send(JSON.stringify({type:'command',cmd,id:myId,...extra}));
          for (let i = 0; i < 100; i++) {
            const a = msgs.find(m => m.type === 'ack' && m.id === myId);
            if (a) { await new Promise(r => setTimeout(r,50)); return a; }
            await new Promise(r => setTimeout(r,20));
          }
          throw new Error('no ack for '+cmd);
        }}));
    });
  }
  const until = async (fn,ms=3000) => { for (let i=0;i<ms/20;i++) { const v = await fn(); if (v) return v; await new Promise(r=>setTimeout(r,20)); } return fn(); };
  return {db, fb, sim, request, signIn, live, until, origin, advance:ms => { offset += ms; }};
}

test('admin system end to end: accounts, roles, players and cards, game control, Wi-Fi, history, audit', {timeout:60000}, async t => {
  const g = await start(t);
  const {db, fb, sim, request, signIn, live, until} = g;
  const report = (name) => t.diagnostic('PASS '+name);

  /* 1. Transport and sign-in */
  const page = await request('GET','/settings.html');
  assert.equal(page.status,200);
  assert.match(page.headers['content-security-policy'],/frame-ancestors 'none'/);
  assert.equal((await request('POST','/api/action',{op:'me'},{headers:{Origin:'https://evil.example'}})).status,403);
  assert.equal((await request('POST','/api/login',{email:'admin@test.example',password:'nope'})).status,401);
  const admin = await signIn('admin@test.example','admin-pass-1');
  assert.equal(admin.status,200);
  assert.equal(admin.account.role,'admin');
  assert.match(admin.setCookie,/HttpOnly/); assert.match(admin.setCookie,/Secure/); assert.match(admin.setCookie,/SameSite=Strict/);
  assert.equal((await request('POST','/api/action',{op:'me'})).status,401);       // no cookie
  report('HTTPS headers, CSRF origin check, sign-in, cookie flags');

  /* 2. New player with a card scanned on the (simulated) console */
  assert.equal((await admin.act('scan',{id:''})).ok,true);
  assert.equal(sim.tapCard('04A1B2C3'),'captured');
  assert.equal((await admin.act('scanStatus')).captured,true);
  const created = await admin.act('create',{name:'Dana',level:1,version:0});
  assert.equal(created.ok,true,JSON.stringify(created));
  const dana = Object.keys(db.root.playerDirectory.profiles)[0];
  assert.equal(db.root.playerDirectory.cards['04A1B2C3'],dana);
  await admin.act('scan',{id:''}); sim.tapCard('04D5E6F7');
  assert.equal((await admin.act('create',{name:'Nour',level:2,version:1})).ok,true);
  const nour = Object.keys(db.root.playerDirectory.profiles).find(id => id !== dana);
  await admin.act('scan',{id:''}); sim.tapCard('04A1B2C3');                           // Dana's card again
  assert.equal((await admin.act('scanStatus')).duplicate,true);
  assert.equal((await admin.act('create',{name:'Copy',level:1,version:2})).status,409);
  await admin.act('cancelScan');
  report('player creation with console card scan; duplicate card refused');

  /* 3. Accounts: facilitator (assigned to Dana) and a player linked to Nour */
  let users = await admin.act('users');
  assert.equal((await admin.act('userCreate',{role:'facilitator',name:'Tom',email:'tom@test.example',
    assigned:[dana],permissions:['players','sessions'],version:users.version})).status,400);   // confirm required
  users = await admin.act('users');
  assert.equal((await admin.act('userCreate',{role:'facilitator',name:'Tom',email:'tom@test.example',
    assigned:[dana],permissions:['players','sessions'],version:users.version,confirm:true})).ok,true);
  users = await admin.act('users');
  assert.equal((await admin.act('userCreate',{role:'player',name:'Pat',email:'pat@test.example',
    playerId:nour,version:users.version,confirm:true})).ok,true);
  fb.setPassword('tom@test.example','tom-pass-1'); fb.setPassword('pat@test.example','pat-pass-1');
  const tom = await signIn('tom@test.example','tom-pass-1');
  const pat = await signIn('pat@test.example','pat-pass-1');
  assert.equal(tom.account.role,'facilitator'); assert.equal(pat.account.role,'player');
  report('account creation (with confirmation) and sign-in per role');

  /* 4. Roles beyond the UI */
  for (const who of [tom,pat]) {
    for (const op of ['users','settings','audit','userCreate','userDelete','historyDelete','settingsSave',
                      'wifiStatus','wifiConnect','wifiForget','wifiHotspot'])
      assert.equal((await who.act(op,{confirm:true,ssid:'x',password:'12345678',on:true})).status,403,op);
    assert.equal((await who.act('scan',{id:''})).status,403);                          // new player: admin only
  }
  assert.deepEqual((await tom.act('players')).players.map(p => p.id),[dana]);
  assert.deepEqual((await pat.act('players')).players.map(p => p.id),[nour]);
  assert.equal((await tom.act('disable',{id:nour,version:2,confirm:true})).status,403);
  assert.equal((await tom.act('delete',{id:dana,version:2,confirm:true})).status,403);
  report('facilitator and player refused for every admin operation (HTTP API, not just UI)');

  /* 5. Live game control over the WebSocket */
  const patLive = await live(pat.cookie);
  await until(() => patLive.ws.closedWith);
  assert.equal(patLive.ws.closedWith,4403);                                          // players never watch or control
  const adminLive = await live(admin.cookie), tomLive = await live(tom.cookie);
  assert.equal(sim.tapCard('04D5E6F7'),'identified');                               // Nour (not Tom's player)
  await until(() => tomLive.lastState()?.state === 'IDLE');
  assert.equal(tomLive.lastState().playerId,null);                                   // Tom sees a blank console
  assert.equal((await tomLive.command('START')).ok,false);
  // Difficulty before the game: any facilitator with sessions, 1-3 only.
  assert.equal((await tomLive.command('LEVEL',{level:5})).reason,'INVALID_LEVEL');
  assert.equal((await tomLive.command('LEVEL',{level:2})).ok,true);
  assert.deepEqual([sim.game.level,sim.game.mazeSize,sim.game.maze.length,sim.game.timeLimit],[2,9,81,480]);
  assert.equal((await adminLive.command('LEVEL',{level:3})).ok,true);
  await until(() => adminLive.lastState()?.mazeSize === 11);
  assert.equal(adminLive.lastState().maze,sim.game.maze);                           // the board the website draws
  const start1 = await adminLive.command('START');
  assert.equal(start1.ok,true,JSON.stringify(start1));
  assert.equal(sim.game.state,'RUNNING');
  assert.equal((await tomLive.command('PAUSE')).ok,false);                          // someone else's running game
  assert.equal((await adminLive.command('LEVEL',{level:1})).reason,'INVALID_STATE'); // never during a game
  assert.equal(sim.game.level,3);
  assert.equal((await adminLive.command('RESET')).reason,'CONFIRM_REQUIRED');
  assert.equal(sim.game.state,'RUNNING');
  sim.endGame('SUCCESS');
  assert.equal((await tomLive.command('RESET',{confirm:true})).ok,true);           // ended game: any facilitator with sessions
  assert.equal(sim.game.state,'IDLE');
  assert.equal(sim.tapCard('04A1B2C3'),'identified');                               // Dana (Tom's player)
  await until(() => tomLive.lastState()?.playerId === dana);
  assert.equal((await tomLive.command('START')).ok,true);
  assert.equal((await tomLive.command('PAUSE')).ok,true);
  assert.equal(sim.game.state,'PAUSED');
  assert.equal((await tomLive.command('RESET',{confirm:true})).ok,true);
  report('live control: difficulty before the game only, scope per player, reset confirmation, facilitator reset of ended game, player refused');

  /* 6. Wi-Fi through the console link, with step-up */
  assert.equal((await admin.act('wifiStatus')).ssid,'SimNet');
  assert.equal((await admin.act('wifiConnect',{ssid:'Lab-2G',password:'12345678'})).status,400);   // no confirm
  g.advance(6*60000);                                                                 // password older than 5 minutes
  const stale = await admin.act('wifiConnect',{ssid:'Lab-2G',password:'12345678',confirm:true});
  assert.equal(stale.status,403); assert.equal(stale.reauth,true);
  assert.equal((await admin.reauth('wrong')).status,403);
  assert.equal((await admin.reauth('admin-pass-1')).ok,true);
  assert.equal((await admin.act('wifiConnect',{ssid:'Lab-2G',password:'12345678',confirm:true})).ok,true);
  assert.equal(sim.wifi.ssid,'Lab-2G');
  sim.tapCard('04A1B2C3'); await adminLive.command('START');
  assert.equal((await admin.act('wifiForget',{confirm:true})).status,409);           // "Finish game first" from the console
  await adminLive.command('RESET',{confirm:true});
  report('Wi-Fi: admin only, confirmation, password step-up, refused during a game');

  /* 7. Game settings and history */
  assert.equal((await admin.act('settingsSave',{standard:200,advanced:150,expert:100,version:0,confirm:true})).ok,true);
  db.root.sessions = {
    'S-0A1B2C3D-000001':{sessionId:'S-0A1B2C3D-000001',playerId:dana,playerName:'Dana',puzzle:'maze',mode:'movement',level:1,mazeSize:5,result:'SUCCESS',durationSec:90,moves:20,wallHits:2,pauses:0,endedAt:Date.now()-60000},
    'S-0A1B2C3D-000002':{sessionId:'S-0A1B2C3D-000002',playerId:nour,playerName:'Nour',puzzle:'maze',mode:'movement',level:2,mazeSize:5,result:'TIMEOUT',durationSec:240,moves:31,wallHits:7,pauses:1,endedAt:Date.now()}};
  assert.deepEqual((await tom.act('history')).sessions.map(s => s.playerName),['Dana']);
  assert.deepEqual((await pat.act('history')).sessions.map(s => s.playerName),['Nour']);
  assert.equal((await admin.act('history')).sessions.length,2);
  assert.equal((await admin.act('historyDelete',{sessionId:'S-0A1B2C3D-000002',confirm:true})).ok,true);   // reauth still fresh
  assert.equal(db.root.sessions['S-0A1B2C3D-000002'],undefined);
  assert(db.root.sessionTombstones['S-0A1B2C3D-000002']);
  report('timers; history scoped per role; admin history deletion with tombstone');

  /* 8. Offline events uploaded by the console */
  sim.uploadOfflineAudit([{kind:'code_wrong',cmd:'',ok:false},{kind:'code_ok',cmd:'',ok:true},{kind:'command',cmd:'RESET',ok:true}]);
  await until(() => sim.offline.length === 0);
  assert.equal(sim.offline.length,0);
  report('offline audit events stored and acknowledged');

  /* 9. Audit log */
  const all = [];
  for (let page = await admin.act('audit'); ; page = await admin.act('audit',{before:page.before})) {
    all.push(...page.entries);
    if (!page.before) break;
  }
  const ops = new Set(all.map(e => e.op));
  for (const op of ['login.ok','login.fail','userCreate','create','START','RESET','wifiConnect','reauth.fail','reauth.ok',
                    'historyDelete','settingsSave','device.connect','offline.code_wrong','offline.command'])
    assert(ops.has(op),'audit has '+op);
  assert(all.some(e => e.op === 'START' && e.status === 'applied'));                 // the console's ack
  assert(all.some(e => e.op === 'PAUSE' && e.status === 'denied' && e.reason === 'ACCESS_DENIED'));
  assert(all.some(e => e.source === 'offline'));
  assert(!/test\.example|pass-1|04A1B2C3|04D5E6F7/.test(JSON.stringify(all)));
  report('audit: sign-ins, changes, command outcomes, offline events; no emails, passwords or card numbers');

  /* 9b. Touchscreen sessions (typed on the console, held by the gateway) */
  assert.equal((await sim.touch({op:'login',email:'admin@test.example',password:'wrong'})).error,'Sign-in failed');
  const touchAdmin = await sim.touch({op:'login',email:'admin@test.example',password:'admin-pass-1'});
  assert.equal(touchAdmin.role,'admin');
  assert(Array.isArray((await sim.touch({op:'users'})).users));
  g.advance(6*60000);
  const touchStale = await sim.touch({op:'historyDelete',sessionId:'S-0A1B2C3D-000001',confirm:true});
  assert.equal(touchStale.expired,true);                                             // step-up on the touchscreen = sign in again
  sim.touchLogout(); await new Promise(r => setTimeout(r,100));
  const touchTom = await sim.touch({op:'login',email:'tom@test.example',password:'tom-pass-1'});
  assert.equal(touchTom.role,'facilitator');
  assert.equal((await sim.touch({op:'users'})).error,'Access denied');
  assert.equal((await sim.touch({op:'wifiStatus'})).error,'Access denied');
  sim.touchLogout(); await new Promise(r => setTimeout(r,100));
  assert(admin.status === 200 && (await admin.act('me')).role === 'admin');            // web session still fine
  report('touchscreen: sign-in, admin pages, facilitator refused, step-up forces a new sign-in');

  /* 10. Revocation and idle timeout */
  assert.equal((await admin.reauth('admin-pass-1')).ok,true);                        // the touch test aged the password
  users = await admin.act('users');
  const tomRow = users.users.find(u => u.email === 'tom@test.example');
  assert.equal((await admin.act('userSave',{...tomRow,active:false,version:users.version,confirm:true})).ok,true);
  assert.equal((await tom.act('players')).status,401);                               // signed out at once
  assert.equal((await signIn('tom@test.example','tom-pass-1')).status,401);
  users = await admin.act('users');
  const adminRow = users.users.find(u => u.role === 'admin');
  assert.equal((await admin.act('userSave',{...adminRow,active:false,version:users.version,confirm:true})).status,409); // last admin
  g.advance(16*60000);
  assert.equal((await admin.act('users')).status,401);                               // 15-minute admin idle timeout
  report('disabled account loses access immediately; last admin protected; idle timeout');
  for (const c of [adminLive,tomLive]) c.ws.close();
});
