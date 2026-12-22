'use strict';
// Console simulator: stands in for the ESP32 console on the gateway's /device
// link, so the admin system can be tested without hardware. It follows the
// firmware's gateway protocol and checks (ESP32/gateway_commands.h,
// admin_auth.h, player_admin.h, wifi_settings_web.h) closely enough for
// end-to-end tests; it is NOT the firmware and proves nothing about it.
//
// Used by backend/test-e2e.js. Can also be run by hand against a real gateway
// (see the end of this file).
const WebSocket = require('ws');
const {randomUUID} = require('node:crypto');
const mazes = require('./maze');

const GAME_STATES = new Set(['IDLE','RUNNING','PAUSED','WAIT_READY','ENDED']);

function controls(actor,role,scope,current) {
  if (!actor || typeof scope !== 'string' || scope !== (current || '')) return false;
  return role === 'admin' || (!!current && role === 'facilitator');
}

class ConsoleSimulator {
  // url: wss://host/device. token(): a Firebase ID token of the device account.
  // directory(): {revision, profiles, cards} as the console would have synced it.
  constructor({url, token, install = '0A1B2C3D', ca, directory = () => null, settingsVersion = () => 0, log = () => {}}) {
    Object.assign(this,{url,token,install,ca,directory,settingsVersion,log});
    this.lastSeq = 0; this.counter = 0; this.scan = null; this.touchId = 0;
    this.pendingTouch = new Map(); this.offline = []; this.received = [];
    this.wifi = {ssid:'SimNet', connected:true, hotspot:false};
    this.game = {state:'IDLE', playerId:null, playerName:null, sessionId:null, result:null, resultSaved:null,
      timeLimit:600, timeLeft:600, moves:0, wallHits:0, ...mazes.forLevel(1)};
  }
  connect() {
    return new Promise((resolve,reject) => {
      const ws = this.ws = new WebSocket(this.url,{ca:this.ca, perMessageDeflate:false});
      ws.on('error',reject);
      ws.on('close',code => { this.open = false; this.closedWith = code; if (process.env.DEBUG_E2E) console.log('SIM closed',code); });
      ws.on('open',async () => ws.send(JSON.stringify({type:'auth',token:await this.token(),install:this.install})));
      ws.on('message',raw => {
        const m = JSON.parse(raw);
        if (process.env.DEBUG_E2E) console.log('SIM<-',String(raw).slice(0,120));
        this.received.push(m);
        if (m.type === 'ready') { this.open = true; this.sendState(); return resolve(this); }
        this.handle(m);
      });
    });
  }
  close() { this.ws?.close(); }
  send(msg) { if (process.env.DEBUG_E2E && msg.type !== 'state') console.log('SIM->',JSON.stringify(msg).slice(0,160)); if (this.ws?.readyState === 1) this.ws.send(JSON.stringify(msg)); }
  stateMessage() {
    const d = this.directory() || {};
    return {type:'state', ...this.game, robotX:0, robotY:0, tilt:'NONE',
      handConnected:true, firebaseConnected:true, revision:d.revision || 0, settingsVersion:this.settingsVersion()};
  }
  sendState() { this.send(this.stateMessage()); }
  emitGame(msg) { this.send({...msg, scope:this.game.playerId || ''}); }

  /* ---- what the console's hardware would do ---- */
  tapCard(uid) {
    if (this.game.state !== 'IDLE') return 'ignored';
    if (this.scan) {                                   // a registration owns the reader
      if (!this.scan.card) {
        const d = this.directory() || {};
        this.scan.duplicate = !!d.cards?.[uid];
        if (!this.scan.duplicate) this.scan.card = uid;
      }
      return 'captured';
    }
    const d = this.directory() || {};
    const id = d.cards?.[uid], p = id && d.profiles?.[id];
    if (p && p.active) {
      Object.assign(this.game,{playerId:id, playerName:p.name});
      this.emitGame({type:'event', event:'PLAYER_IDENTIFIED'});
    } else {
      Object.assign(this.game,{playerId:null, playerName:null});
      this.emitGame({type:'event', event:'CARD_UNKNOWN'});
    }
    this.sendState();
    return p && p.active ? 'identified' : 'unknown';
  }
  endGame(result = 'SUCCESS') {
    Object.assign(this.game,{state:'ENDED', result, resultSaved:false});
    this.emitGame({type:'event', event: result === 'SUCCESS' ? 'GOAL_REACHED' : 'TIME_UP'});
    this.sendState();
  }
  touch(body) {
    const id = ++this.touchId;
    this.send({type:'touch', id, body});
    return new Promise(resolve => this.pendingTouch.set(id,resolve));
  }
  // Like panel::logout(): the gateway sends no reply.
  touchLogout() { this.send({type:'touch', id:++this.touchId, body:{op:'logout'}}); }
  uploadOfflineAudit(entries) { this.offline = entries; this.send({type:'offlineAudit', entries}); }

  /* ---- messages from the gateway ---- */
  handle(m) {
    if (m.type === 'touchResult') { this.pendingTouch.get(m.id)?.(m.body); this.pendingTouch.delete(m.id); return; }
    if (m.type === 'auditSaved') { this.offline = this.offline.slice(m.n); return; }
    if (m.type === 'lock') return;
    if (!(Number.isSafeInteger(m.seq) && m.seq > this.lastSeq)) return;      // grants::sequence
    this.lastSeq = m.seq;
    if (m.type === 'refresh') return;
    if (!m.actor || m.actor.length > 128) return;
    if (m.type === 'request') return this.send({type:'reply', seq:m.seq, body:this.request(m)});
    if (m.type === 'command') return this.command(m);
  }
  request(m) {
    const idleOrEnded = ['IDLE','ENDED'].includes(this.game.state);
    if (m.op.startsWith('wifi')) {
      if (m.role !== 'admin') return {error:'Admin required'};
      if (!idleOrEnded && !['wifiStatus','wifiNetworks'].includes(m.op)) return {error:'Finish game first'};
      switch (m.op) {
        case 'wifiStatus': return {state:this.wifi.connected ? 'connected' : 'trying', connected:this.wifi.connected,
          ssid:this.wifi.ssid, savedSsid:this.wifi.ssid, ip:'192.168.1.50', rssi:-48, channel:6, hotspot:this.wifi.hotspot};
        case 'wifiNetworks': return {scanning:false, ageSec:1, networks:[{ssid:'SimNet',rssi:-48,channel:6,secure:true},
          {ssid:'Lab-2G',rssi:-70,channel:11,secure:true}]};
        case 'wifiScan': case 'wifiCancel': return {ok:true};
        case 'wifiConnect':
          if (m.confirm !== true) return {error:'Denied'};
          if (!m.ssid || (m.password && m.password.length < 8)) return {error:'Invalid network or password'};
          this.wifi.ssid = m.ssid; return {ok:true};
        case 'wifiForget': return m.confirm === true ? (this.wifi.ssid = 'Recovery', {ok:true}) : {error:'Denied'};
        case 'wifiHotspot': return m.confirm === true ? (this.wifi.hotspot = !!m.on, {ok:true}) : {error:'Denied'};
        default: return {error:'Denied'};
      }
    }
    // players::scanner
    const mine = this.scan && this.scan.token === m.token && this.scan.actor === m.actor;
    if (m.op === 'cancelScan' && mine) { this.scan = null; return {ok:true}; }
    if (this.game.state !== 'IDLE' || !m.token) return {error:'Check IDLE, storage and reader'};
    if (m.op === 'scanStatus' && mine && controls(m.actor,m.role,m.scope,this.scan.target))
      return {card:this.scan.card || '', duplicate:!!this.scan.duplicate};
    const d = this.directory() || {};
    const target = m.id || '';
    if (m.op === 'scan' && controls(m.actor,m.role,m.scope,target) && (!target || d.profiles?.[target])) {
      if (this.scan && this.scan.actor !== m.actor) return {error:'Scanner busy'};
      this.scan = {token:m.token, actor:m.actor, target, card:'', duplicate:false};
      return {ok:true};
    }
    return {error:'Scan expired or denied'};
  }
  command(m) {
    const g = this.game, c = {id:m.id, route:m.route, cmd:m.cmd};
    const ack = reason => this.emitGame({type:'ack', id:c.id, route:c.route, cmd:c.cmd, ok:!reason, ...(reason ? {reason} : {})});
    const resetIdle = m.cmd === 'RESET' && m.anyScope === true && ['IDLE','ENDED'].includes(g.state) &&
      !!m.actor && ['admin','facilitator'].includes(m.role);
    const levelOk = m.cmd === 'LEVEL' && [1,2,3].includes(m.level) && !!m.actor && ['admin','facilitator'].includes(m.role);
    const timeOk = m.cmd === 'SET_TIME' && g.state === 'IDLE' && m.anyScope === true && !!m.actor && ['admin','facilitator'].includes(m.role);
    const d = this.directory() || {};
    if (!m.route || !(Number.isSafeInteger(m.id) && m.id >= 0) || !(resetIdle || levelOk || timeOk || controls(m.actor,m.role,m.scope,g.playerId)) ||
        (m.session || '') !== (g.sessionId || '') || (m.cmd === 'RESET' && m.confirm !== true) ||
        (m.cmd === 'START' && (m.revision !== (d.revision || 0) || m.settingsVersion !== this.settingsVersion())))
      return ack('ACCESS_DENIED');
    switch (m.cmd) {                                   // handleCommand in EscapeBoxConsole.ino
      case 'START':
        if (g.state !== 'IDLE') return ack('INVALID_STATE');
        if (!g.playerId) return ack('NO_PLAYER');
        Object.assign(g,{state:'RUNNING', sessionId:'S-'+this.install+'-'+String(++this.counter).padStart(6,'0'), result:null, resultSaved:null});
        break;
      case 'PAUSE': if (g.state !== 'RUNNING') return ack('INVALID_STATE'); g.state = 'PAUSED'; break;
      case 'RESUME': if (g.state !== 'PAUSED') return ack('INVALID_STATE'); g.state = 'WAIT_READY'; break;
      case 'SET_TIME':                                 // time of the next game; RESET brings the usual time back
        if (g.state !== 'IDLE') return ack('INVALID_STATE');
        if (!(m.seconds >= 30 && m.seconds <= 3600)) return ack('INVALID_TIME');
        this.chosenTime = g.timeLimit = g.timeLeft = m.seconds;
        break;
      case 'RESET': {
        this.chosenTime = 0;
        const usual = mazes.DEFAULT_SECONDS[g.level - 1];
        Object.assign(g,{state:'IDLE', playerId:null, playerName:null, timeLimit:usual, timeLeft:usual}, mazes.forLevel(g.level));
        break;
      }
      case 'LEVEL':                                    // only before a game starts
        if (g.state !== 'IDLE') return ack('INVALID_STATE');
        Object.assign(g, mazes.forLevel(m.level), {timeLimit:this.chosenTime || mazes.DEFAULT_SECONDS[m.level - 1]});
        g.timeLeft = g.timeLimit;
        break;
    }
    ack(null);
    this.sendState();
  }
}
module.exports = {ConsoleSimulator, controls, GAME_STATES};

/* ---- By hand, against a real gateway (no hardware) ----
 *   cd backend && node console-simulator.js
 * Uses FIREBASE_API_KEY, FIREBASE_DATABASE_URL and ADMIN_ORIGIN from backend/.env,
 * the gateway CA at ~/escape-gateway-keys/ca.crt, and asks for the DEVICE
 * account's email and password (typed hidden, never stored). The device must be
 * registered (devices/<uid>/active = true). Then type:
 *   card <UID>        tap a card (8 or 14 hex characters)
 *   end success|timeout
 *   status
 *   quit
 */
if (require.main === module) (async () => {
  const fs = require('node:fs'), path = require('node:path'), os = require('node:os');
  const readline = require('node:readline');
  require('./config').loadEnv();
  const {FIREBASE_API_KEY:key, FIREBASE_DATABASE_URL:dbUrl, ADMIN_ORIGIN:origin} = process.env;
  if (!key || !dbUrl || !origin) throw Error('backend/.env needs FIREBASE_API_KEY, FIREBASE_DATABASE_URL and ADMIN_ORIGIN');
  const ca = fs.readFileSync(path.join(os.homedir(),'escape-gateway-keys','ca.crt'));
  const rl = readline.createInterface({input:process.stdin, output:process.stdout});
  const ask = (q, hidden) => new Promise(r => {
    if (hidden) rl._writeToOutput = s => rl.output.write(s.includes(q) ? s : '*');
    rl.question(q, a => { rl._writeToOutput = s => rl.output.write(s); if (hidden) rl.output.write('\n'); r(a); });
  });
  const email = (await ask('Device account email: ')).trim();
  const password = await ask('Device account password: ', true);
  let token = '', directory = null;
  async function signIn() {
    const res = await fetch('https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key='+encodeURIComponent(key),
      {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({email,password,returnSecureToken:true})});
    if (!res.ok) throw Error('Device sign-in failed');
    token = (await res.json()).idToken;
  }
  async function sync() {
    const res = await fetch(dbUrl.replace(/\/$/,'')+'/playerDirectory.json?auth='+encodeURIComponent(token));
    if (res.ok) directory = await res.json();
  }
  await signIn(); await sync();
  setInterval(() => signIn().then(sync).catch(e => console.log(e.message)), 30*60000).unref();
  setInterval(() => sync().catch(() => {}), 30000).unref();
  const sim = new ConsoleSimulator({url:origin.replace('https:','wss:')+'/device', token:async () => token, ca,
    install:randomUUID().replace(/-/g,'').slice(0,8).toUpperCase(), directory:() => directory});
  await sim.connect();
  console.log('Connected to the gateway as a simulated console. Commands: card <UID>, end success|timeout, status, quit');
  setInterval(() => sim.sendState(), 2000).unref();
  rl.on('line', line => {
    const [cmd,arg] = line.trim().split(/\s+/);
    if (cmd === 'card' && /^[0-9A-Fa-f]{8}([0-9A-Fa-f]{6})?$/.test(arg || '')) console.log(sim.tapCard(arg.toUpperCase()));
    else if (cmd === 'end') { sim.endGame(arg === 'timeout' ? 'TIMEOUT' : 'SUCCESS'); console.log('ended'); }
    else if (cmd === 'status') console.log(sim.game, 'Wi-Fi:', sim.wifi.ssid);
    else if (cmd === 'quit') { sim.close(); process.exit(0); }
    else console.log('Commands: card <UID>, end success|timeout, status, quit');
  });
})().catch(e => { console.error(e.message); process.exit(1); });
