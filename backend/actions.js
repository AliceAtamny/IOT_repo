'use strict';
const {randomInt} = require('node:crypto');
const {check,may} = require('./security');
const wifiOps = new Set(['wifiStatus','wifiNetworks','wifiScan','wifiConnect','wifiHotspot','wifiCancel','wifiForget']);
const profileOps = new Set(['create','save','enable','disable','revoke','delete']);
// Operations that need the admin's password entered within the last few minutes.
const stepUpOps = new Set(['userCreate','userSave','userDelete','historyDelete','wifiConnect','wifiForget','wifiHotspot']);
const SOURCES = new Set(['web','touch']);

// Only the authenticated device supplies NFC data. An enrollment belongs to one
// session, one player and one connection, including between capture and commit.
function createActions({domain,security,box}) {
  let scan = null;
  const sent = new Map();          // "<route>:<id>" -> audit entry of a command awaiting the console's ack
  function release(key) {
    if (scan && scan.key === key) {
      const old = scan;
      scan = null;
      box.call('cancelScan', {token:old.token},old.grant).catch(()=>{});
    }
  }
  async function action(key,b,source='web') {
    const a = await security.authorize(key);
    security.limit('actions:'+a.uid,180);
    const from = SOURCES.has(source) ? source : 'web';
    const {op} = b;
    check(typeof op === 'string' && !Object.hasOwn(b,'card') && !Object.hasOwn(b,'uidCard'),400,'Invalid request');
    if (stepUpOps.has(op)) { check(a.role === 'admin'); security.stepUp(a); }
    const grant = {role:a.role, actor:a.uid};
    if (wifiOps.has(op)) {
      check(a.role === 'admin');
      const args = {};
      if (['wifiConnect','wifiForget','wifiHotspot'].includes(op)) check(b.confirm===true,400,'Confirm first');
      if (op==='wifiConnect') {
        check(typeof b.ssid==='string' && typeof b.password==='string' &&
          !/[\x00-\x1f]/.test(b.ssid+b.password) && b.ssid && Buffer.byteLength(b.ssid)<=32 &&
          (!b.password || (Buffer.byteLength(b.password)>=8 && Buffer.byteLength(b.password)<=63)),400,'Check network name and password');
        args.ssid=b.ssid; args.password=b.password;
      }
      if (op==='wifiHotspot') { check(typeof b.on==='boolean',400,'Expected on or off'); args.on=b.on; }
      if (!['wifiStatus','wifiNetworks'].includes(op)) {
        const log = await domain.audit(a.uid,op,'console',{status:'requested',source:from});
        try { const reply = await box.call(op,{...args,confirm:b.confirm===true},grant); await log?.update({status:'applied'}); return reply; }
        catch (e) { await log?.update({status:'failed'}); throw e; }
      }
      return box.call(op,{...args,confirm:b.confirm===true},grant);
    }
    if (op==='scan') {
      const id = b.id || '';
      check(typeof id==='string' && may(a,'players',id));
      check(!scan || scan.until<Date.now() || scan.key===key,409,'Scanner busy');
      const job = {key,id,grant,token:randomInt(1,0xffffffff),until:Date.now()+45000};
      scan=job;
      try {
        await domain.audit(a.uid,op,id || 'new',{source:from});
        await box.call('scan',{id,token:job.token},{...grant,scope:id});
        return {ok:true};
      } catch (e) { if (scan===job) scan=null; throw e; }
    }
    if (op==='cancelScan') { release(key); return {ok:true}; }
    let card;
    const job=scan;
    if (op==='scanStatus' || (profileOps.has(op) && (b.useScan===true || (op==='create' && b.noCard!==true)))) {
      check(job && job.key===key && job.until>Date.now() && may(a,'players',job.id),409,'Scan expired. Scan again');
      const reply=await box.call('scanStatus',{token:job.token},{...grant,scope:job.id});
      check(job===scan && job.until>Date.now(),409,'Scan expired');
      if (op==='scanStatus') return {captured:!!reply.card,duplicate:!!reply.duplicate};
      check((op==='create'||op==='save') && (b.id||'')===job.id && typeof reply.card==='string' &&
        /^(?:[A-F0-9]{8}|[A-F0-9]{14})$/.test(reply.card),409,'Scan an unassigned card');
      card=reply.card;
    }
    // The domain rechecks current access and resource versions inside its writer queue.
    const response = await domain.run(a.uid,b,{card,epoch:a.epoch,source:from});
    if (card && job===scan) release(key);
    if (profileOps.has(op) || ['settingsSave','userCreate','userSave','userDelete'].includes(op)) box.invalidate();
    return response;
  }
  // Reset of a console that is IDLE or ENDED does not touch a running game, so
  // any facilitator with the sessions permission may do it, whichever player
  // was identified (G14). Start, Pause and Resume stay scoped to assigned players.
  // The difficulty of the next game (LEVEL 1-3) is set before any player is
  // scoped, so it needs the sessions permission but no assigned player. The
  // console accepts it only while IDLE, so a running game never changes.
  // The same holds for the next game's time (SET_TIME).
  function resetsAny(a,cmd,state) {
    return ((cmd==='RESET' && ['IDLE','ENDED'].includes(state.state)) || cmd==='LEVEL' || (cmd==='SET_TIME' && state.state==='IDLE')) &&
      (a.role==='admin' || (a.role==='facilitator' && a.permissions.includes('sessions')));
  }
  async function command(key,msg,route) {
    const a = await security.authorize(key);
    security.limit('command:'+a.uid,45);
    check(msg.type==='command' && Number.isSafeInteger(msg.id) && msg.id>=0 && msg.id<=2147483647 &&
      ['START','RESET','PAUSE','RESUME','LEVEL','SET_TIME'].includes(msg.cmd),400,'UNKNOWN_COMMAND');
    check(msg.cmd!=='RESET' || msg.confirm===true,400,'CONFIRM_REQUIRED');
    check(msg.cmd!=='LEVEL' || [1,2,3].includes(msg.level),400,'INVALID_LEVEL');
    check(msg.cmd!=='SET_TIME' || (Number.isInteger(msg.seconds) && msg.seconds>=30 && msg.seconds<=3600),400,'INVALID_TIME');
    const state=box.current();
    check(state);
    const anyScope = resetsAny(a,msg.cmd,state);
    const target=state.playerId || '';
    if (!(anyScope || may(a,'sessions',state.playerId))) {
      // Refused here, before the console: still part of the record (G6).
      await domain.audit(a.uid,msg.cmd,state.sessionId || 'console',{status:'denied',reason:'ACCESS_DENIED',source:'web'});
      check(false);
    }
    if (msg.cmd==='START') {
      check(target,409,'NO_PLAYER');
      const d=(await box.db.ref('playerDirectory').get()).val();
      const settings=(await box.db.ref('gameSettings/version').get()).val() || 0;
      check(d?.revision===state.revision && d.profiles?.[target]?.active===true &&
        settings===state.settingsVersion,409,'SYNC_REQUIRED');
    }
    const log = await domain.audit(a.uid,msg.cmd,state.sessionId || target || 'console',{status:'requested',source:'web'});
    if (log) {
      if (sent.size >= 64) sent.delete(sent.keys().next().value);
      sent.set(route+':'+msg.id,{log,at:Date.now()});
    }
    await box.command({cmd:msg.cmd,id:msg.id,role:a.role,actor:a.uid,route,scope:target,
      session:state.sessionId||'',revision:state.revision,settingsVersion:state.settingsVersion,
      confirm:msg.confirm===true,anyScope,...(msg.cmd==='LEVEL' && {level:msg.level}),...(msg.cmd==='SET_TIME' && {seconds:msg.seconds})});
  }
  // The console's ack decides the final audit status of a command.
  async function commandResult(route,id,ok,reason) {
    const k = route+':'+id, entry = sent.get(k);
    if (!entry) return;
    sent.delete(k);
    await entry.log.update(ok===true ? {status:'applied'} :
      {status:'denied', reason:typeof reason==='string' ? reason.replace(/[^A-Za-z0-9_ .:-]/g,'').slice(0,64) : 'denied'});
  }
  return {action,command,commandResult,release};
}
module.exports = {createActions};
