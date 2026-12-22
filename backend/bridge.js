'use strict';
const {check,may}=require('./security');
const {createActions}=require('./actions');
const {randomInt}=require('node:crypto');

function failure(e) {
  if (!(Number.isInteger(e?.status) && e.status>=400 && e.status<500)) return {error:'Service unavailable. Retry later'};
  const body={error:e.message,expired:e.status===401};
  if (e.reauth) body.reauth=true;
  if (typeof e.code==='string') body.code=e.code;
  return body;
}
// Offline events the console may report after reconnecting (offline_mode.h).
const OFFLINE_KINDS=new Set(['code_ok','code_wrong','locked','command','wifi']);
const OFFLINE_CMDS=new Set(['','START','PAUSE','RESUME','RESET','CONNECT','LEVEL','SET_TIME']);
function send(ws,msg) {
  check(ws?.readyState===1 && ws.bufferedAmount<32768,503,'Disconnected');
  ws.send(JSON.stringify(msg));
}
function createBridge({security,domain,db}) {
  const clients=new Map(), pending=new Map();
  let device=null, state=null, seq=0;
  const current=()=> device && Date.now()-device.seen<6500 ? state : null;
  const box={
    db,current,
    async command(data) {
      check(current(),503);
      send(device.ws,{type:'command',...data,seq:++seq});
    },
    call(op,data,grant) {
      return new Promise((resolve,reject)=>{
        check(device && pending.size<8,503);
        const id=++seq;
        send(device.ws,{type:'request',seq:id,op,...data,...grant});
        const timer=setTimeout(()=>{ pending.delete(id); reject(new Error('timeout')); },5000);
        pending.set(id,{resolve,reject,timer});
      });
    },
    invalidate() {
      state=null;
      if (device) { try {send(device.ws,{type:'refresh',seq:++seq});} catch {device.ws.terminate();} }
    }
  };
  const {action,command,commandResult,release}=createActions({security,domain,box});
  const record=(uid,op,target,extra)=>domain.audit ? domain.audit(uid,op,target,extra).catch(()=>{}) : Promise.resolve();
  let lastPrune=0;
  function logout(key,source) {
    if (!key) return;
    release(key);
    security.logout(key,source);
    for (const c of clients.values()) if (c.key===key) c.ws.close(4401);
  }
  async function browser(ws,key) {
    const a=await security.authorize(key);
    check(a.role==='admin'||(a.role==='facilitator' && a.permissions.includes('sessions')));
    const route=randomInt(1,0xffffffff);
    check(ws.readyState===1 && clients.size<12 && !clients.has(route));
    const c={ws,key,route,last:null,chain:Promise.resolve(),queued:0};
    clients.set(route,c);
    ws.on('close',()=>clients.delete(route));
    ws.on('message',(raw,binary)=>{
      if (binary || raw.length>512 || c.command) return ws.close(4403);
      let m;
      try {m=JSON.parse(raw);} catch {return ws.close(4403);}
      c.command=true;
      command(key,m,route).catch(e=>{
        if (e.status===401) return ws.close(4401);
        if (ws.readyState===1) send(ws,{type:'ack',id:Number.isInteger(m?.id)?m.id:-1,
          cmd:typeof m?.cmd==='string'?m.cmd.slice(0,12):'',ok:false,reason:failure(e).error});
      }).finally(()=>{c.command=false;}).catch(()=>ws.terminate());
    });
    if (current()) forward(c,state,state.playerId);
  }
  function forward(c,msg,scope) {
    // Serialize checks so slow Auth responses cannot reorder events or acknowledgments.
    if (++c.queued>12) return c.ws.close(1013);
    c.chain=c.chain.then(async()=>{
      if (c.ws.readyState!==1) return;
      const a=await security.authorize(c.key);
      if (a.role!=='admin' && !(a.role==='facilitator' && a.permissions.includes('sessions'))) return c.ws.close(4403);
      // An ack goes only to the browser that sent the command (route) and holds no
      // player data. Its scope is the player AFTER the command, so a facilitator's
      // RESET of an ended game would otherwise never be acknowledged.
      if (msg.type!=='ack' && !may(a,'sessions',scope)) {
        if (c.last || msg.type==='state') { c.last=null; send(c.ws,{type:'state',state:'IDLE',playerId:null,playerName:null,
          sessionId:null,result:null,resultSaved:null,level:1,mazeSize:7,maze:null,robotX:0,robotY:0,goalX:6,goalY:6,
          moves:0,wallHits:0,timeLimit:600,timeLeft:600,tilt:'NONE',handConnected:false,firebaseConnected:false}); }
        return;
      }
      const {revision,settingsVersion,route,scope:ignored,cardId,...safe}=msg;
      if (a.role!=='admin') {
        if (msg.event==='RESULT_SAVED' && (state?.sessionId!==msg.sessionId || !scope)) return;
        if (safe.state==='IDLE') {safe.sessionId=null;safe.result=null;safe.resultSaved=null;}
      }
      c.last=scope;
      send(c.ws,safe);
    }).catch(()=>c.ws.close(4401)).finally(()=>{c.queued--;});
  }
  function closeDevice(d) {
    if (d!==device) return;
    record(d.uid,'device.disconnect','',{status:'applied',source:'device'});
    device=null; state=null;
    logout(d.key);
    for (const p of pending.values()) {clearTimeout(p.timer); p.reject(new Error('offline'));}
    pending.clear();
    for (const c of clients.values()) c.ws.close(1013);
  }
  async function touch(d,m) {
    const b=m.body;
    if (b?.op==='logout') {logout(d.key,'touch'); d.key=null; d.serial++; return;}
    check(!d.busy && Number.isSafeInteger(m.id) && b);
    d.busy=true;
    const serial=d.serial;
    let response;
    try {
      if (b.op==='login') {
        logout(d.key); d.key=null;
        const login=await security.login(b,'touch');
        if (device!==d || d.serial!==serial) return logout(login.key);
        d.key=login.key;
        response=login.account;
      } else if (b.op==='playerLogin') response=await security.playerLogin(b,'touch');
      else response=await action(d.key,b,'touch');
    } catch(e) {
      // The touchscreen re-enters the password by signing in again.
      response=e?.reauth ? {error:'Sign in again to confirm this change',expired:true} : failure(e);
    }
    finally {d.busy=false;}
    if (d===device && d.serial===serial) {
      if (Buffer.byteLength(JSON.stringify(response))>7500) response={error:'Response too large'};
      send(d.ws,{type:'touchResult',id:m.id,body:response});
    }
  }
  function attachDevice(ws) {
    const d={ws,seen:Date.now(),serial:0};
    const timeout=setTimeout(()=>{if(d!==device) ws.terminate();},10000);
    ws.on('close',()=>{clearTimeout(timeout);closeDevice(d);});
    ws.on('message',async(raw,binary)=>{
      try {
        check(!binary);
        const m=JSON.parse(raw);
        if (m.type==='auth') {
          check(!device && !d.token);
          d.token=m.token;
          d.uid=await security.device(d.token);
          try { await domain.registerDevice(d.uid,m.install); }
          catch (e) { await record(d.uid,'device.install_conflict',typeof m.install==='string'?m.install:'',{status:'denied',source:'device'}); throw e; }
          check(!device && ws.readyState===1);
          device=d; clearTimeout(timeout); seq=0;
          await record(d.uid,'device.connect',m.install,{status:'applied',source:'device'});
          return send(ws,{type:'ready'});
        }
        check(d===device);
        if (m.type==='touch') return await touch(d,m);
        if (m.type==='offlineAudit') {
          // Events from offline mode, kept in the console's flash until stored here.
          const list=Array.isArray(m.entries) ? m.entries.slice(0,32) : [];
          for (const e of list) {
            if (!e || !OFFLINE_KINDS.has(e.kind)) continue;
            await record(d.uid,'offline.'+e.kind,OFFLINE_CMDS.has(e.cmd)?e.cmd:'',
              {status:e.ok===false?'denied':'applied',source:'offline',
               eventAt:Number.isSafeInteger(e.at)&&e.at>1700000000000?e.at:undefined});
          }
          return send(ws,{type:'auditSaved',n:list.length});
        }
        if (m.type==='reply') {
          const p=pending.get(m.seq);
          if (!p) return;
          clearTimeout(p.timer); pending.delete(m.seq);
          return m.body.error ? p.reject(Object.assign(new Error(m.body.error),{status:409})) : p.resolve(m.body);
        }
        check(['state','event','ack'].includes(m.type));
        if (m.type==='state') {state=m;d.seen=Date.now();}
        if (m.type==='ack') commandResult(m.route,m.id,m.ok,m.reason).catch(()=>{});
        for (const c of clients.values()) {
          if (m.type==='ack' && m.route!==c.route) continue;
          forward(c,m,m.type==='state' ? m.playerId : m.scope);
        }
      } catch {ws.close(4403);}
    });
  }
  async function tick() {
    security.sweep();
    const d=device;
    if (!d || d.checking) return;
    d.checking=true;
    try {
      if (Date.now()-d.seen>20000) return d.ws.terminate();
      await security.device(d.token);
      if (Date.now()-lastPrune>86400000 && domain.pruneAudit) {
        lastPrune=Date.now();
        domain.pruneAudit().catch(()=>{});
      }
      const key=d.key;
      if (key) {
        try {await security.authorize(key,{active:false});}
        catch {
          if (d.key===key) {logout(key); d.key=null; d.serial++;send(d.ws,{type:'lock'});}
        }
      }
    } catch {d.ws.terminate();}
    finally {d.checking=false;}
  }
  return {browser,attachDevice,action,logout,tick};
}
module.exports={createBridge,failure};
