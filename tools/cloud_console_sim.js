'use strict';
// Simulated console for cloud mode (website on Firebase Hosting). It follows
// ESP32/cloud_commands.h against a database handle with ref()/write()/get()
// (tools/fake_firebase.js). For tests only: it is not the firmware.
const mazes = require('../backend/maze');
function controls(actor, role, scope, current) {
  if (!actor || typeof scope !== 'string' || scope !== (current || '')) return false;
  return role === 'admin' || (!!current && role === 'facilitator');
}
class CloudConsoleSim {
  constructor(fb, {uid = 'boxuid', clock = () => Date.now()} = {}) {
    Object.assign(this, {fb, uid, clock});
    this.game = {state:'IDLE', playerId:null, playerName:null, sessionId:null, result:null, resultSaved:null,
      timeLimit:600, timeLeft:600, moves:0, wallHits:0, robotX:0, robotY:0, ...mazes.forLevel(1)};
    this.scan = null; this.eventSeq = 0; this.lastEvent = null; this.counter = 0;
    this.wifi = {ssid:'SimNet', hotspot:false};
  }
  dir() { return this.fb.get('playerDirectory') || {}; }
  settingsVersion() { return (this.fb.get('gameSettings') || {}).version || 0; }
  publish() {
    const d = this.dir();
    this.fb.write('console/state', {...this.game, tilt:'NONE', handConnected:true,
      firebaseConnected:true, revision:d.revision || 0, settingsVersion:this.settingsVersion(),
      updatedAt:{'.sv':'timestamp'}, ...(this.lastEvent ? {lastEvent:{seq:this.eventSeq, ...this.lastEvent}} : {})});
  }
  event(event) { this.eventSeq++; this.lastEvent = {event}; }
  tapCard(card) {
    if (this.game.state !== 'IDLE') return 'ignored';
    if (this.scan) {
      if (!this.scan.card) {
        this.scan.duplicate = !!this.dir().cards?.[card];
        if (!this.scan.duplicate) this.scan.card = card;
        this.fb.write('console/scan', {token:this.scan.token, by:this.scan.actor, duplicate:this.scan.duplicate,
          ...(this.scan.card ? {card:this.scan.card} : {}), at:{'.sv':'timestamp'}});
      }
      return 'captured';
    }
    const d = this.dir(), id = d.cards?.[card], p = id && d.profiles?.[id];
    if (p && p.active) { Object.assign(this.game,{playerId:id, playerName:p.name}); this.event('PLAYER_IDENTIFIED'); }
    else {
      Object.assign(this.game,{playerId:null, playerName:null});
      this.event('CARD_UNKNOWN');
      if (!id) this.fb.write('console/scan', {unknown:true, card, at:{'.sv':'timestamp'}});   // players::noteUnknown
    }
    this.publish();
    return p && p.active ? 'identified' : 'unknown';
  }
  // Password login on the touchscreen (player_login.inc.h, player_password.h).
  passwordLogin(name, password) {
    const [id, p] = Object.entries(this.dir().profiles || {}).find(([,x]) => x.name.toLowerCase() === name.toLowerCase()) || [];
    if (!id) return 'UNKNOWN_PLAYER';
    if (!p.active) return 'PLAYER_INACTIVE';
    const login = this.fb.get('playerLogins/' + id);
    if (!login) return 'NO_LOGIN';
    const hash = require('node:crypto').pbkdf2Sync(password, Buffer.from(login.salt,'hex'), login.rounds, 32, 'sha256');
    if (hash.toString('hex').toUpperCase() !== login.hash) return 'WRONG_PASSWORD';
    Object.assign(this.game,{playerId:id, playerName:p.name}); this.event('PLAYER_IDENTIFIED'); this.publish();
    return 'identified';
  }
  endGame(result = 'SUCCESS') {
    Object.assign(this.game,{state:'ENDED', result, resultSaved:false});
    this.event(result === 'SUCCESS' ? 'GOAL_REACHED' : 'TIME_UP');
    this.publish();
  }
  reply(key, by, body) { this.fb.write('console/outbox/'+key, {...body, by, at:{'.sv':'timestamp'}}); }
  // One poll of /console/inbox, as cloud::onInbox.
  poll() {
    const inbox = this.fb.get('console/inbox') || {};
    for (const key of Object.keys(inbox).sort()) {
      const e = inbox[key];
      this.fb.write('console/inbox/'+key, null);
      const now = this.clock();
      if (!e.at || e.at + 30000 < now || e.at > now + 60000) {
        this.reply(key, e.by, {type:'ack', cmd:e.cmd || e.op || '', id:e.id ?? -1, ok:false, reason:'EXPIRED'});
        continue;
      }
      if (e.kind === 'command') this.command(key, e);
      else if (e.kind === 'request') this.request(key, e);
    }
    const chip = this.fb.get('console/scan');          // players::expireUnknown
    if (chip?.unknown && (this.game.state !== 'IDLE' || this.dir().cards?.[chip.card] || chip.at + 300000 < this.clock()))
      this.fb.write('console/scan', null);
    this.publish();
    return Object.keys(inbox).length;
  }
  command(key, e) {
    const g = this.game, d = this.dir();
    const ack = reason => this.reply(key, e.by, {type:'ack', cmd:e.cmd, id:e.id, ok:!reason, ...(reason ? {reason} : {})});
    const idleOrEnded = ['IDLE','ENDED'].includes(g.state);
    const resetIdle = e.cmd === 'RESET' && idleOrEnded && !!e.by && ['admin','facilitator'].includes(e.role);
    const levelOk = e.cmd === 'LEVEL' && [1,2,3].includes(e.level) && !!e.by && ['admin','facilitator'].includes(e.role);
    const timeOk = e.cmd === 'SET_TIME' && g.state === 'IDLE' && !!e.by && ['admin','facilitator'].includes(e.role);
    const syncOk = e.cmd !== 'START' || (e.revision === (d.revision || 0) && e.settingsVersion === this.settingsVersion());
    if (!(Number.isSafeInteger(e.id) && e.id >= 0) || !(resetIdle || levelOk || timeOk || controls(e.by, e.role, e.scope || '', g.playerId)) ||
        (e.session || '') !== (g.sessionId || '') || (e.cmd === 'RESET' && e.confirm !== true) || !syncOk)
      return ack(!syncOk ? 'SYNC_REQUIRED' : 'ACCESS_DENIED');
    switch (e.cmd) {
      case 'START':
        if (g.state !== 'IDLE') return ack('INVALID_STATE');
        if (!g.playerId) return ack('NO_PLAYER');
        Object.assign(g,{state:'RUNNING', sessionId:'S-0A1B2C3D-'+String(++this.counter).padStart(6,'0'), result:null, resultSaved:null});
        break;
      case 'PAUSE': if (g.state !== 'RUNNING') return ack('INVALID_STATE'); g.state = 'PAUSED'; break;
      case 'RESUME': if (g.state !== 'PAUSED') return ack('INVALID_STATE'); g.state = 'WAIT_READY'; break;
      case 'SET_TIME':                                 // time of the next game; RESET brings the usual time back
        if (g.state !== 'IDLE') return ack('INVALID_STATE');
        if (!(e.seconds >= 30 && e.seconds <= 3600)) return ack('INVALID_TIME');
        this.chosenTime = g.timeLimit = g.timeLeft = e.seconds;
        break;
      case 'RESET': {
        this.chosenTime = 0;
        const usual = mazes.DEFAULT_SECONDS[g.level - 1];
        Object.assign(g,{state:'IDLE', playerId:null, playerName:null, timeLimit:usual, timeLeft:usual}, mazes.forLevel(g.level));
        break;
      }
      case 'LEVEL':                                    // grants::setsLevel + IDLE only (EscapeBoxConsole.ino)
        if (g.state !== 'IDLE') return ack('INVALID_STATE');
        Object.assign(g, mazes.forLevel(e.level), {timeLimit:this.chosenTime || mazes.DEFAULT_SECONDS[e.level - 1]});
        g.timeLeft = g.timeLimit;
        break;
      default: return ack('UNKNOWN_COMMAND');
    }
    ack(null);
  }
  request(key, e) {
    const out = (body) => this.reply(key, e.by, body);
    const admin = e.role === 'admin', idleOrEnded = ['IDLE','ENDED'].includes(this.game.state);
    if (e.op.startsWith('wifi')) {
      if (!admin) return out({error:'Admin required'});
      if (!idleOrEnded && !['wifiStatus','wifiNetworks'].includes(e.op)) return out({error:'Finish game first'});
      if (e.op === 'wifiStatus') return out({state:'connected', connected:true, ssid:this.wifi.ssid, savedSsid:this.wifi.ssid, hotspot:this.wifi.hotspot, rssi:-50, channel:6});
      if (e.op === 'wifiNetworks') return out({scanning:false, networks:[{ssid:'SimNet',rssi:-50,channel:6,secure:true}]});
      if (e.op === 'wifiConnect') { if (e.confirm !== true) return out({error:'Denied'}); this.wifi.ssid = e.ssid; return out({ok:true}); }
      if (e.op === 'wifiForget') { if (e.confirm !== true) return out({error:'Denied'}); this.wifi.ssid = 'Recovery'; return out({ok:true}); }
      if (e.op === 'wifiHotspot') { if (e.confirm !== true) return out({error:'Denied'}); this.wifi.hotspot = !!e.on; return out({ok:true}); }
      return out({ok:true});
    }
    if (['scan','cancelScan'].includes(e.op)) {
      if (!admin) return out({error:'Admin required'});
      const mine = this.scan && this.scan.token === e.token && this.scan.actor === e.by;
      if (e.op === 'cancelScan') { if (mine) { this.scan = null; this.fb.write('console/scan', null); } return out({ok:true}); }
      if (this.game.state !== 'IDLE' || !e.token) return out({error:'Check IDLE, storage and reader'});
      const target = e.id || '';
      if (!controls(e.by, e.role, e.scope || '', target) || (target && !this.dir().profiles?.[target])) return out({error:'Scan expired or denied'});
      if (this.scan && this.scan.actor !== e.by) return out({error:'Scanner busy'});
      this.scan = {token:e.token, actor:e.by, target, card:'', duplicate:false};
      return out({ok:true});
    }
    if (e.op === 'refresh') return out(admin || e.role === 'facilitator' ? {ok:true} : {error:'Sign-in required'});
    return out({error:'Unknown request'});
  }
  // Offline events uploaded after reconnecting (offlineAuditEmit).
  uploadOfflineAudit(entries) {
    entries.forEach((e,i) => this.fb.write('audit/D0A1B2C3D-'+i+'-'+this.clock(), {uid:this.uid, op:'offline.'+e.kind, target:e.cmd || '',
      status:e.ok === false ? 'denied' : 'applied', source:'offline', at:{'.sv':'timestamp'}}));
  }
}
module.exports = {CloudConsoleSim, controls};
