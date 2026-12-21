'use strict';
// Gateway layer: sign-in, step-up, idle timeout, role checks on actions and
// commands, audit of outcomes, device registration and offline audit upload.
// Plain doubles, no network and no Firebase project.
const assert = require('node:assert/strict');
const {test} = require('node:test');
const {createSecurity,emailTag,ADMIN_IDLE_MS} = require('./security');
const {createActions} = require('./actions');
const {createBridge,failure} = require('./bridge');

const PASSWORDS = {'admin@example.org':'right-admin','tutor@example.org':'right-tutor','pat@example.org':'right-pat'};
const ACCOUNTS = {
  admin:{uid:'admin',email:'admin@example.org',role:'admin',permissions:[],assigned:[],epoch:1},
  tutor:{uid:'tutor',email:'tutor@example.org',role:'facilitator',permissions:['sessions','players'],assigned:['P-AAAAAAAAAAAAAAAAAAAA'],epoch:1},
  pat:{uid:'pat',email:'pat@example.org',role:'player',permissions:[],assigned:[],playerId:'P-AAAAAAAAAAAAAAAAAAAA',epoch:1}
};
const uidOf = email => Object.values(ACCOUNTS).find(a => a.email === email)?.uid;

function world() {
  const log = [];
  let tokenSeq = 0, clock = Date.now();
  const tokens = new Map();
  const audit = async (uid,op,target,extra={}) => {
    const row = {uid,op,target,status:extra.status||'authorized',source:extra.source,reason:extra.reason,eventAt:extra.eventAt};
    log.push(row);
    return {update: async patch => Object.assign(row,patch)};
  };
  const domain = {
    audit,
    async access(uid) { if (!ACCOUNTS[uid]) throw Object.assign(new Error('no'),{status:403}); return {...ACCOUNTS[uid]}; },
    async run(uid,b) { return {ok:true,op:b.op}; },
    registered: [],
    async registerDevice(uid,install) {
      if (!/^[0-9A-F]{8}$/.test(install || '')) throw Object.assign(new Error('Access denied'),{status:403});
      this.registered.push([uid,install]);
    }
  };
  const auth = {
    async verifyIdToken(t) {
      const row = tokens.get(t);
      if (!row) throw new Error('bad token');
      return row;
    }
  };
  const post = async (url,{body}) => {
    const {email,password} = JSON.parse(body);
    if (url.includes('sendOobCode')) return {ok:true,json:async () => ({})};
    if (PASSWORDS[email] !== password) return {ok:false,json:async () => ({})};
    const idToken = 't'+(++tokenSeq);
    tokens.set(idToken,{uid:uidOf(email),exp:Math.floor(clock/1000)+3600,auth_time:Math.floor(clock/1000)});
    return {ok:true,json:async () => ({idToken})};
  };
  const security = createSecurity({auth,db:null,domain,apiKey:'k',post});
  return {security,domain,log,tokens,advance:ms => { clock += ms; },now:() => clock};
}

test('sign-in is audited without emails or passwords; touchscreen has its own per-console limit', async t => {
  const w = world();
  t.mock.method(Date,'now',() => w.now());
  await assert.rejects(w.security.login({email:'admin@example.org',password:'wrong'},'1.2.3.4'),{status:401});
  const ok = await w.security.login({email:'admin@example.org',password:'right-admin'},'1.2.3.4');
  assert(ok.key);
  assert.deepEqual(w.log.map(r => [r.op,r.status,r.source]),[['login.fail','denied','web'],['login.ok','applied','web']]);
  assert.equal(w.log[0].target,emailTag('admin@example.org'));
  assert(!/example\.org|right-admin|wrong/.test(JSON.stringify(w.log)));
  // 8 wrong passwords per email in 5 minutes, even through the touchscreen.
  for (let i = 0; i < 8; i++)
    await assert.rejects(w.security.login({email:'tutor@example.org',password:'x'},'touch'),{status:401});
  await assert.rejects(w.security.login({email:'tutor@example.org',password:'right-tutor'},'touch'),{status:429});
  // Other staff can still sign in at the same console (shared 'touch' source).
  assert((await w.security.login({email:'pat@example.org',password:'right-pat'},'touch')).key);
  assert(w.log.filter(r => r.source === 'touch').length >= 9);
  w.security.logout(ok.key,'1.2.3.4');
  assert.equal(w.log.at(-1).op,'logout');
});

test('sensitive admin operations need a recent password; reauth renews it', async t => {
  const w = world();
  t.mock.method(Date,'now',() => w.now());
  const calls = [];
  const box = {call: async (op,args,grant) => { calls.push([op,args,grant]); return {ok:true}; }, invalidate(){}, current:() => null};
  const {action} = createActions({domain:w.domain,security:w.security,box});
  const {key} = await w.security.login({email:'admin@example.org',password:'right-admin'},'ip');
  assert.equal((await action(key,{op:'userCreate',confirm:true})).ok,true);   // just signed in
  w.advance(6*60000);
  await assert.rejects(action(key,{op:'historyDelete',sessionId:'S-000001',confirm:true}),e => e.status===403 && e.reauth===true);
  await assert.rejects(action(key,{op:'wifiForget',confirm:true}),e => e.reauth===true);
  assert.equal(failure(Object.assign(new Error('x'),{status:403,reauth:true})).reauth,true);
  await assert.rejects(w.security.reauth(key,{password:'nope'},'ip'),{status:403});
  assert.equal(w.log.at(-1).op,'reauth.fail');
  await w.security.reauth(key,{password:'right-admin'},'ip');
  await action(key,{op:'wifiForget',confirm:true});
  assert.equal(calls.at(-1)[0],'wifiForget');
  const wifiLog = w.log.filter(r => r.op === 'wifiForget');
  assert.deepEqual(wifiLog.map(r => r.status),['applied']);
  // Admin sessions end after 15 minutes without activity.
  w.advance(ADMIN_IDLE_MS + 1000);
  await assert.rejects(action(key,{op:'users'}),{status:401});
});

test('roles are enforced on actions, whatever the UI shows', async t => {
  const w = world();
  t.mock.method(Date,'now',() => w.now());
  const box = {call: async () => ({ok:true}), invalidate(){}, current:() => null};
  const {action} = createActions({domain:w.domain,security:w.security,box});
  const tutor = (await w.security.login({email:'tutor@example.org',password:'right-tutor'},'a')).key;
  const pat = (await w.security.login({email:'pat@example.org',password:'right-pat'},'b')).key;
  for (const key of [tutor,pat]) {
    for (const op of ['wifiStatus','wifiConnect','wifiForget','wifiHotspot','userCreate','userDelete','historyDelete'])
      await assert.rejects(action(key,{op,confirm:true,ssid:'x',password:'12345678',on:true}),{status:403});
    await assert.rejects(action(key,{op:'scan',id:''}),{status:403});        // new players: admins only
  }
  await assert.rejects(action(pat,{op:'scan',id:'P-AAAAAAAAAAAAAAAAAAAA'}),{status:403});
  await assert.rejects(action(tutor,{op:'scan',id:'P-BBBBBBBBBBBBBBBBBBBB'}),{status:403});
  const admin = (await w.security.login({email:'admin@example.org',password:'right-admin'},'c')).key;
  await assert.rejects(action(admin,{op:'wifiConnect',ssid:'Lab',password:'12345678'}),{status:400});  // no confirm
  await assert.rejects(action(admin,{op:'save',card:'ABCDEF01'}),{status:400});                        // never a card from a browser
});

test('commands: confirmation, scope, facilitator reset of an idle or ended console, ack outcome audited', async t => {
  const w = world();
  t.mock.method(Date,'now',() => w.now());
  let state = {state:'ENDED',playerId:'P-BBBBBBBBBBBBBBBBBBBB',sessionId:'S-0A1B2C3D-000001',revision:1,settingsVersion:0};
  const sent = [];
  const box = {current:() => state, command: async c => { sent.push(c); }, call: async () => ({}), invalidate(){}};
  const {command,commandResult} = createActions({domain:w.domain,security:w.security,box});
  const tutor = (await w.security.login({email:'tutor@example.org',password:'right-tutor'},'a')).key;
  const pat = (await w.security.login({email:'pat@example.org',password:'right-pat'},'b')).key;
  const msg = (cmd,extra={}) => ({type:'command',cmd,id:sent.length+1,...extra});
  await assert.rejects(command(tutor,msg('RESET'),7),{message:'CONFIRM_REQUIRED'});
  await command(tutor,msg('RESET',{confirm:true}),7);                       // unassigned player, game ENDED: allowed
  assert.equal(sent.at(-1).anyScope,true);
  state = {...state,state:'IDLE',playerId:''};
  await command(tutor,msg('RESET',{confirm:true}),7);                       // idle, nobody identified
  await command(tutor,msg('SET_TIME',{seconds:420}),7);                     // the next game's time: same rule
  assert.deepEqual([sent.at(-1).seconds,sent.at(-1).anyScope],[420,true]);
  for (const seconds of [29,3601,90.5,'420',undefined])
    await assert.rejects(command(tutor,msg('SET_TIME',{seconds}),7),{message:'INVALID_TIME'});
  state = {...state,state:'RUNNING',playerId:'P-BBBBBBBBBBBBBBBBBBBB'};
  await assert.rejects(command(tutor,msg('RESET',{confirm:true}),7),{status:403});   // someone else's running game
  await assert.rejects(command(tutor,msg('PAUSE'),7),{status:403});
  await assert.rejects(command(pat,msg('RESET',{confirm:true}),8),{status:403});      // players never control
  state = {...state,playerId:'P-AAAAAAAAAAAAAAAAAAAA'};
  await command(tutor,msg('PAUSE'),7);
  assert.equal(sent.at(-1).anyScope,false);
  await commandResult(7,sent.at(-1).id,false,'INVALID_STATE');
  const last = w.log.filter(r => r.op === 'PAUSE').at(-1);
  assert.deepEqual([last.status,last.reason],['denied','INVALID_STATE']);
  await command(tutor,msg('PAUSE'),7);
  await commandResult(7,sent.at(-1).id,true);
  assert.equal(w.log.filter(r => r.op === 'PAUSE').at(-1).status,'applied');
});

function fakeSocket() {
  const handlers = {}, out = [];
  return {readyState:1,bufferedAmount:0,out,closed:null,
    on(ev,fn) { handlers[ev] = fn; },
    send(text) { out.push(JSON.parse(text)); },
    close(code) { this.closed = code; this.readyState = 3; },
    terminate() { this.readyState = 3; },
    async emit(msg) { await handlers.message(JSON.stringify(msg),false); }};
}

test('device: install ID registered on connect; offline events stored with their source', async () => {
  const w = world();
  const security = {...w.security, device: async token => { assert.equal(token,'dev-token'); return 'box'; }};
  const bridge = createBridge({security,domain:w.domain,db:null});
  const ws = fakeSocket();
  bridge.attachDevice(ws);
  await ws.emit({type:'auth',token:'dev-token',install:'0A1B2C3D'});
  assert.deepEqual(ws.out.at(-1),{type:'ready'});
  assert.deepEqual(w.domain.registered,[['box','0A1B2C3D']]);
  assert(w.log.some(r => r.op === 'device.connect'));
  await ws.emit({type:'offlineAudit',entries:[
    {kind:'code_wrong',cmd:'',ok:false,at:1765645200000},
    {kind:'command',cmd:'RESET',ok:true},
    {kind:'evil',cmd:'DROP',ok:true},
    {kind:'wifi',cmd:'CONNECT',ok:true}]});
  assert.deepEqual(ws.out.at(-1),{type:'auditSaved',n:4});
  const offline = w.log.filter(r => r.source === 'offline');
  assert.deepEqual(offline.map(r => [r.op,r.target,r.status]),
    [['offline.code_wrong','','denied'],['offline.command','RESET','applied'],['offline.wifi','CONNECT','applied']]);
  assert.equal(offline[0].eventAt,1765645200000);
  // A console without an install ID is refused.
  const w2 = world();
  const b2 = createBridge({security:{...w2.security,device:async () => 'box'},domain:w2.domain,db:null});
  const ws2 = fakeSocket();
  b2.attachDevice(ws2);
  await ws2.emit({type:'auth',token:'x'});
  assert.equal(ws2.closed,4403);
  assert(w2.log.some(r => r.op === 'device.install_conflict'));
});

test('player login on the console: unknown player, wrong password and service faults differ', async t => {
  const w = world();
  t.mock.method(Date,'now',() => w.now());
  const PID = ACCOUNTS.pat.playerId;
  const pat = {id:PID,name:'Pat',active:true,account:{uid:'pat',email:'pat@example.org',name:'Pat',active:true}};
  let rows = {pat:[pat],
    twins:[pat,{...pat,id:'P-BBBBBBBBBBBBBBBBBBBB'}],
    nologin:[{...pat,account:null}], off:[{...pat,active:false}]};
  w.domain.findPlayers = async name => rows[name.toLowerCase()] || [];
  let answer = null;
  const post = async (url,{body}) => {
    if (answer) return answer;
    const {email,password} = JSON.parse(body);
    if (PASSWORDS[email] !== password)
      return {ok:false,json:async () => ({error:{message:'INVALID_LOGIN_CREDENTIALS'}})};
    w.tokens.set('player',{uid:uidOf(email),exp:w.now()/1000+3600,auth_time:w.now()/1000});
    return {ok:true,json:async () => ({idToken:'player'})};
  };
  const auth = {verifyIdToken:async token => w.tokens.get(token)};
  const security = createSecurity({auth,db:null,domain:w.domain,apiKey:'k',post});
  security.device = async () => 'box';
  const bridge = createBridge({security,domain:w.domain,db:null});
  const ws = fakeSocket();
  bridge.attachDevice(ws);
  await ws.emit({type:'auth',token:'x',install:'0A1B2C3D'});
  let id = 0;
  const login = async (username,password) => {
    await ws.emit({type:'touch',id:++id,body:{op:'playerLogin',username,password}});
    const m = ws.out.at(-1);
    assert.equal(m.id,id);
    assert(!m.body.expired);
    return m.body;
  };
  assert.deepEqual(await login('Pat','right-pat'),{player:{id:PID}});
  assert.equal((await login('Pat','nope')).code,'WRONG_PASSWORD');
  assert.equal((await login('Ghost','right-pat')).code,'UNKNOWN_PLAYER');
  assert.equal((await login('twins','right-pat')).code,'NAME_NOT_UNIQUE');
  assert.equal((await login('nologin','x')).code,'NO_LOGIN');
  assert.equal((await login('off','right-pat')).code,'PLAYER_INACTIVE');
  assert.match((await login('','x')).error,/Enter username/);
  answer = {ok:false,json:async () => { throw new Error('html'); }};
  const fault = await login('Pat','right-pat');
  assert.equal(fault.code,undefined);
  assert.match(fault.error,/unavailable/);
  answer = null;
  // The login opens no session: the console still cannot use account functions.
  await ws.emit({type:'touch',id:++id,body:{op:'players'}});
  assert.equal(ws.out.at(-1).body.expired,true);
  const text = JSON.stringify(w.log);
  assert(!/right-pat|example\.org|Ghost/.test(text));
  assert(w.log.some(r => r.op === 'player.login.ok' && r.target === PID && r.source === 'touch'));
  assert(w.log.some(r => r.op === 'player.login.fail' && r.reason === 'WRONG_PASSWORD'));
  for (let i = 0; i < 5; i++) await login('Pat','nope');
  assert.match((await login('Pat','right-pat')).error,/Too many/);        // guessing is limited per account
});

test('create without a card skips the scan; a plain create still needs one', async t => {
  const w = world();
  t.mock.method(Date,'now',() => w.now());
  const box = {call:async () => ({ok:true}), invalidate(){}, current:() => null};
  const {action} = createActions({domain:w.domain,security:w.security,box});
  const {key} = await w.security.login({email:'admin@example.org',password:'right-admin'},'ip');
  await assert.rejects(action(key,{op:'create',name:'Dana',level:1}),{status:409});
  assert.equal((await action(key,{op:'create',name:'Dana',level:1,noCard:true,confirm:true})).ok,true);
});
