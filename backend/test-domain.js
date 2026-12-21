'use strict';
const assert = require('node:assert/strict');
const {test} = require('node:test');
const {randomUUID} = require('node:crypto');
const {initializeApp,deleteApp} = require('firebase-admin/app');
const {getDatabase} = require('firebase-admin/database');
const {createDomain} = require('./domain');
const {bootstrap} = require('./bootstrap');

// Tiny deterministic doubles for offline runs. The same scenarios can be
// run against an actual RTDB emulator with FIREBASE_DATABASE_EMULATOR_HOST.
function memoryDb() {
  const root = {};
  let counter = 0;
  function ref(path = '') {
    const keys = path.split('/').filter(Boolean);
    const value = () => structuredClone(keys.reduce((node,k) => node?.[k],root) ?? null);
    let min = '', max = '\uffff', before = null, limit = Infinity, first = false, child = null;
    return {
      async set(data) {
        const obj = keys.slice(0,-1).reduce((v,k) => v[k] ||= {}, root);
        if (data === null) delete obj[keys.at(-1)];
        else obj[keys.at(-1)] = structuredClone(data);
      },
      async update(data) {
        for (const [k,v] of Object.entries(data)) await ref(path+'/'+k).set(v);
      },
      push() { return ref(path+'/'+String(++counter).padStart(5,'0')); },
      async transaction(fn) {
        fn(null); // SDK can invoke on an initially empty cache
        const result = fn(value());
        if (result !== undefined) await this.set(result);
        return {committed:result!==undefined};
      },
      orderByKey() { return this; },
      orderByChild(c) { child = c; return this; },
      startAt(k) { min = k; return this; },
      endAt(k) { max = k; return this; },
      endBefore(k) { before = k; return this; },
      limitToLast(n) { limit = n; return this; },
      limitToFirst(n) { limit = n; first = true; return this; },
      async get() {
        const v = value();
        if (limit === Infinity && before === null) return {val:() => v};
        if (child) {
          const rows = Object.entries(v || {}).filter(([,r]) => r[child] >= (min || -Infinity) && r[child] <= max)
            .sort(([,a],[,b]) => a[child] - b[child]);
          return {val:() => Object.fromEntries(first ? rows.slice(0,limit) : rows.slice(-limit))};
        }
        const chunk = Object.entries(v || {}).sort().filter(([k]) => k>=min && k<=max && (before === null || k < before));
        return {val:() => Object.fromEntries(first ? chunk.slice(0,limit) : chunk.slice(-limit))};
      }
    };
  }
  return {ref};
}

async function setup(db=memoryDb()) {
  const users = {owner:{email:'owner@example.org'},box:{email:'device@example.org'}};
  const auth = {
    async getUser(uid) { return users[uid] || Promise.reject({code:'auth/user-not-found'}); },
    async createUser({uid,password,...fields}) {
      assert(password.length>30);
      users[uid] = fields;
    },
    async updateUser(uid, fields) { Object.assign(users[uid],fields); },
    async revokeRefreshTokens(uid) { assert(users[uid]); },
    async deleteUser(uid) { delete users[uid]; }
  };
  await bootstrap({db,auth},'owner','box','Admin');
  const api = createDomain({db,auth});
  const root = (op,fields={},ctx) => api.run('owner',{op,confirm:true,...fields},ctx);
  const list = async () => (await root('users')).users;
  async function add(role,name,params) {
    const {version} = await root('users');
    await root('userCreate',{role,name,email:name+'@example.org',version,...params});
    return (await list()).find(u => u.name === name);
  }
  return {api,root,add,list,db,auth};
}

async function exercise(db) {
  const {api,root,add,list,auth} = await setup(db);
  await assert.rejects(api.access('box'),{status:403});
  await assert.rejects(api.access('../owner'),{status:403});
  await assert.rejects(root('userDelete',{version:1,uid:'owner'}),{status:409});
  await assert.rejects(root('create',{version:0,name:'Faked',level:1,card:'ABCDEF01'}),{status:400});
  await root('create',{version:0,name:'Dana',level:1},{card:'ABCDEF01'});
  await assert.rejects(root('create',{version:1,name:'Copy',level:1},{card:'ABCDEF01'}),{status:409});
  await root('create',{version:1,name:'Nour',level:2},{card:'EFAA0011'});
  const players = (await root('players')).players;
  const id = players.find(p => p.name === 'Dana').id;
  const other = players.find(p => p.name === 'Nour').id;
  const f = await add('facilitator','Tutor',{assigned:[id],permissions:['players','sessions']});
  const p = await add('player','Pat',{playerId:id});
  const scoped = (uid,op,fields={}) => api.run(uid,{op,confirm:true,...fields});
  for (const u of [p.uid,f.uid]) {
    assert.deepEqual((await scoped(u,'players')).players.map(x => x.id),[id]);
    for (const op of ['userCreate','userDelete','userSave','users','historyDelete','audit','settingsSave'])
      await assert.rejects(scoped(u,op),{status:403});
    await assert.rejects(scoped(u,'disable',{id:other,version:2}),{status:403});
    await assert.rejects(scoped(u,'delete',{id,version:2}),{status:403});
    await assert.rejects(scoped(u,'history',{playerId:other}),{status:403});
  }
  await assert.rejects(scoped(p.uid,'save',{id,name:'Eve',level:3,version:2}),{status:403});
  await assert.rejects(add('player','Other',{playerId:id}),{status:409});
  await assert.rejects(add('facilitator','Actor',{permissions:['admin']}),{status:400});
  await assert.rejects(root('disable',{id,version:2,confirm:false}),{status:400});
  await scoped(f.uid,'save',{id,name:'Denise',level:3,version:2});
  await assert.rejects(root('disable',{id,version:2}),{status:409});
  await scoped(f.uid,'disable',{id,version:3});
  await assert.rejects(api.access(p.uid),{status:403});
  await scoped(f.uid,'enable',{id,version:4});
  await root('save',{id,name:'Denise',level:3,version:5},{card:'AABBCCDD'});
  assert.equal((await db.ref('playerDirectory/cards/ABCDEF01').get()).val(),null);
  await root('revoke',{id,version:6});
  assert.equal((await db.ref('playerDirectory/cards/AABBCCDD').get()).val(),null);
  await assert.rejects(root('delete',{id,version:7}),{status:409});
  const sessions = {};
  for (let i=1;i<=43;i++) {
    const sessionId = 'S-'+String(i).padStart(6,'0');
    sessions[sessionId]={sessionId,playerId:i<=10?id:other,result:i%2?'SUCCESS':'TIMEOUT'};
  }
  await db.ref('sessions').set(sessions);
  const page = await scoped(f.uid,'history');
  assert.equal(page.sessions.length,5);
  assert(page.sessions.every(s => s.playerId === id));
  const next = await scoped(p.uid,'history',{cursor:page.cursor});
  assert.equal(next.sessions.length,5);
  assert(!next.sessions.some(s=>page.sessions.some(t=>s.sessionId===t.sessionId)));
  assert((await scoped(f.uid,'history',{result:'SUCCESS'})).sessions.every(s=>s.result==='SUCCESS'));
  await root('historyDelete',{sessionId:page.cursor});
  assert.equal((await db.ref('sessions/'+page.cursor).get()).val(),null);
  assert((await db.ref('sessionTombstones/'+page.cursor).get()).val());
  await root('userSave',{...p,active:false,version:(await root('users')).version});
  assert(auth && (await auth.getUser(p.uid)).disabled);
  await assert.rejects(api.access(p.uid),{status:403});
  await assert.rejects(scoped(f.uid,'enable',{id,version:8}),{status:409});
  await root('userSave',{...p,active:true,version:(await root('users')).version});
  await root('enable',{id,version:8});
  await assert.rejects(api.run(p.uid,{op:'me'},{epoch:p.epoch}),{status:403});
  await root('userDelete',{uid:p.uid,version:(await root('users')).version});
  assert(!(await list()).some(u=>u.uid===p.uid));
  await assert.rejects(api.access(p.uid),{status:403});
  assert((await db.ref('sessions/S-000001').get()).val());
  await root('settingsSave',{version:0,standard:120,advanced:90,expert:45});
  await assert.rejects(root('settingsSave',{version:1,standard:120,advanced:90,expert:0}),{status:400});
  assert.equal((await root('settings')).standard,120);
  const audit = await root('audit');
  assert.equal(audit.entries.length,20);
  assert(audit.before);
  const older = await root('audit',{before:audit.before});
  assert(older.entries.length > 0);
  assert(!older.entries.some(e => audit.entries.some(n => n.key === e.key)));
  assert(older.entries.every(e => e.key < audit.before));
  await assert.rejects(root('audit',{before:'../x'}),{status:400});
  for (const page of [audit.entries, older.entries])
    assert(!/ABCDEF01|AABBCCDD|@example|password/i.test(JSON.stringify(page)));
  assert(audit.entries.every(e => e.source === undefined || ['web','touch','offline','device'].includes(e.source)));
  // Account creation needs confirmation too (it can grant admin).
  await assert.rejects(api.run('owner',{op:'userCreate',role:'admin',name:'Sneaky',email:'s@example.org',
    version:(await root('users')).version}),{status:400});
}

test('admin, assigned facilitator, player, scan provenance, history, sessions and revocation', () => exercise(memoryDb()));
test('history statistics: scope, filters, best time, success rate, late uploads without duplicates', async () => {
  const db = memoryDb();
  const {api,root,add} = await setup(db);
  await root('create',{version:0,name:'Dana',level:1},{card:'ABCDEF01'});
  await root('create',{version:1,name:'Nour',level:1},{card:'EFAA0011'});
  const players = (await root('players')).players;
  const dana = players.find(p => p.name === 'Dana').id, nour = players.find(p => p.name === 'Nour').id;
  const f = await add('facilitator','Tutor',{assigned:[dana],permissions:['sessions']});
  const day = 86400000, t0 = Date.UTC(2026,11,1);
  const game = (n,playerId,playerName,result,durationSec,endedAt) => ({sessionId:'S-'+String(n).padStart(6,'0'),playerId,playerName,
    puzzle:'maze',mode:'movement',level:1,mazeSize:5,result,durationSec,moves:10+n,wallHits:n%3,pauses:0,...(endedAt===null?{}:{endedAt})});
  const rows = [game(1,dana,'Dana','TIMEOUT',300,t0), game(2,dana,'Dana','SUCCESS',140,t0+day), game(3,nour,'Nour','SUCCESS',90,t0+day),
                game(4,dana,'Dana','SUCCESS',95,t0+3*day), game(5,dana,'Dana','SUCCESS',120,null)];
  for (const r of rows) await db.ref('sessions/'+r.sessionId).set(r);
  const stats = (uid,f2={}) => api.run(uid,{op:'historyStats',...f2});

  const all = await stats('owner');
  assert.equal(all.totalGames,5);
  assert.equal(all.successes,4);
  assert.equal(all.successRate,0.8);
  assert.deepEqual([all.bestTime.durationSec,all.bestTime.playerName],[90,'Nour']);
  assert.deepEqual(all.series.map(s => s.sessionId),['S-000001','S-000002','S-000003','S-000004','S-000005']);   // play order
  assert.equal(all.players.length,2);

  const mine = await stats(f.uid);                         // the facilitator sees only Dana
  assert.equal(mine.totalGames,4);
  assert(mine.series.every(s => s.playerName === 'Dana'));
  assert.equal(mine.bestTime.durationSec,95);
  await assert.rejects(stats(f.uid,{playerId:nour}),{status:403});

  const ranged = await stats('owner',{from:t0+day,to:t0+2*day});
  assert.deepEqual(ranged.series.map(s => s.sessionId),['S-000002','S-000003']);   // no-clock game excluded by a date filter
  const list = await api.run('owner',{op:'history',from:t0+day,to:t0+2*day});
  assert.deepEqual(list.sessions.map(s => s.sessionId),['S-000003','S-000002']);
  await assert.rejects(stats('owner',{from:5,to:1}),{status:400});
  await assert.rejects(stats('owner',{from:'yesterday'}),{status:400});

  // An offline game uploaded later (and once more after a reset) is one game.
  const late = game(6,dana,'Dana','SUCCESS',80,t0+4*day);
  await db.ref('sessions/'+late.sessionId).set(late);
  await db.ref('sessions/'+late.sessionId).set(late);
  const after = await stats('owner',{playerId:dana});
  assert.equal(after.totalGames,5);
  assert.equal(after.bestTime.durationSec,80);
  assert.equal(after.series.filter(s => s.sessionId === 'S-000006').length,1);

  const empty = await stats('owner',{result:'SUCCESS',from:t0+30*day});
  assert.deepEqual([empty.totalGames,empty.successRate,empty.bestTime],[0,null,null]);
});
test('session IDs: new and old formats, several consoles, key paging, play order', async () => {
  const db = memoryDb();
  const {api,root} = await setup(db);
  await root('create',{version:0,name:'Dana',level:1},{card:'ABCDEF01'});
  const dana = (await root('players')).players[0].id;
  const t0 = Date.UTC(2026,11,1), all = {};
  const put = (id,n,endedAt) => { all[id] = {sessionId:id,playerId:dana,playerName:'Dana',puzzle:'maze',mode:'movement',level:1,mazeSize:5,
    result:n%2?'SUCCESS':'TIMEOUT',durationSec:60+n%200,moves:n%50,wallHits:n%7,pauses:0,...(endedAt===null?{}:{endedAt})}; };
  for (let n=1;n<=37;n++) put('S-'+String(n).padStart(6,'0'),n,t0+n*1000);                     // history before this change
  const installs = ['0A1B2C3D','7F00FF01','C0FFEE42'];                                              // three consoles / a flash erase
  installs.forEach((inst,k) => { for (let n=1;n<=133;n++) put('S-'+inst+'-'+String(n).padStart(6,'0'),n,n===50?null:t0+1e6*(k+1)+n*1000); });
  await db.ref('sessions').set(all);
  const total = Object.keys(all).length;                                                            // 437: more than two key pages

  const st = await api.run('owner',{op:'historyStats'});
  assert.equal(st.totalGames,total);
  const ids = st.series.map(x => x.sessionId);
  assert.equal(new Set(ids).size,ids.length);
  assert.equal(ids.at(-1),'S-C0FFEE42-000133');                                                     // newest game last
  const i49 = ids.indexOf('S-C0FFEE42-000049'), i50 = ids.indexOf('S-C0FFEE42-000050');
  assert.equal(i50,i49+1);                                                                          // no-clock game stays in sequence

  const seen = new Set();
  let cursor, pages = 0;
  do {
    const page = await api.run('owner',{op:'history',...(cursor?{cursor}:{})});
    for (const x of page.sessions) { assert(!seen.has(x.sessionId),'listed twice: '+x.sessionId); seen.add(x.sessionId); }
    cursor = page.cursor; pages++;
  } while (cursor && pages < 200);
  assert.equal(seen.size,total);
  assert.equal([...seen][0],'S-C0FFEE42-000133');
  await assert.rejects(api.run('owner',{op:'history',cursor:'S-C0FFEE42-999999'}),{status:409});
  await assert.rejects(api.run('owner',{op:'history',cursor:'S-c0ffee42-000001'}),{status:400});

  await root('historyDelete',{sessionId:'S-7F00FF01-000002'});
  assert.equal((await db.ref('sessions/S-7F00FF01-000002').get()).val(),null);
  assert((await db.ref('sessionTombstones/S-7F00FF01-000002').get()).val());
  await assert.rejects(root('historyDelete',{sessionId:'S-7F00FF01-00002'}),{status:400});
  assert.equal((await api.run('owner',{op:'historyStats'})).totalGames,total-1);
  assert.equal((await db.ref('sessions/S-000001').get()).val().sessionId,'S-000001');            // old history untouched
});
test('audit: source and reason kept, emails rejected, retention removes only old entries', async () => {
  const {api,db} = await setup();
  const ref = await api.audit('owner','login.fail','0123456789abcdef',{status:'denied',source:'touch',reason:'bad password'});
  const row = (await ref.get()).val();
  assert.equal(row.source,'touch'); assert.equal(row.status,'denied'); assert.equal(row.reason,'bad password');
  const tagged = (await (await api.audit('owner','reset.request','someone@example.org')).get()).val();
  assert.equal(tagged.target,'');                                   // an email never becomes a target
  await db.ref('audit/00000-old').set({at:Date.now()-200*86400000,uid:'owner',op:'x',target:'',status:'applied'});
  assert.equal(await api.pruneAudit(),1);
  assert.equal((await db.ref('audit/00000-old').get()).val(),null);
  assert((await ref.get()).val());
});

test('device install prefixes: registered once per console, prefix history kept', async () => {
  const {api,db} = await setup();
  await api.registerDevice('box','0A1B2C3D');
  assert.equal((await db.ref('devices/box/prefix').get()).val(),'S-0A1B2C3D-');
  await api.registerDevice('box','0A1B2C3D');                       // reconnect: unchanged
  assert.equal((await db.ref('devices/box/previousPrefix').get()).val(),null);
  await api.registerDevice('box','FFEE0011');                       // renewed after a conflict
  assert.equal((await db.ref('devices/box/prefix').get()).val(),'S-FFEE0011-');
  assert.equal((await db.ref('devices/box/previousPrefix').get()).val(),'S-0A1B2C3D-');
  await db.ref('devices/other').set({active:true});
  await assert.rejects(api.registerDevice('other','0A1B2C3D'),{status:409});   // another console's install
  await assert.rejects(api.registerDevice('box','not-hex'),{status:403});
  await db.ref('devices/gone').set({active:false});
  await assert.rejects(api.registerDevice('gone','12345678'),{status:403});
});

test('concurrent stale changes cannot remove the last enabled admin', async () => {
  const {root,add,list} = await setup();
  const second = await add('admin','Peer');
  const {version} = await root('users');
  const results = await Promise.allSettled([second.uid,'owner'].map(uid=>root('userDelete',{uid,version})));
  assert.equal(results.filter(r=>r.status==='fulfilled').length,1);
  const remaining = (await list()).filter(u=>u.active && u.role==='admin');
  assert.equal(remaining.length,1);
});
test('failed Firebase Auth change leaves account disabled and retryable', async () => {
  const {auth,api,root,add} = await setup();
  const f = await add('facilitator','Tutor');
  const update = auth.updateUser;
  auth.updateUser = async () => {throw Error('failed');};
  await assert.rejects(root('userSave',{...f,active:false,version:(await root('users')).version}),{status:409});
  await assert.rejects(api.access(f.uid),{status:403});
  auth.updateUser = update;
  await root('userSave',{...f,active:true,version:(await root('users')).version});
  assert.equal((await api.access(f.uid)).active,true);
});
test('bootstrap cannot replace an existing admin or reactivate a revoked device', async () => {
  const {auth,db} = await setup();
  await assert.rejects(bootstrap({auth,db},'box','owner','New Admin'));
  await db.ref('devices/box/active').set(false);
  await assert.rejects(bootstrap({auth,db},'owner','box','Admin'));
  assert.equal((await db.ref('devices/box/active').get()).val(),false);
});

// Optional integration test, with Java 21 and Google's downloadable
// firebase-database-emulator-v4.11.2.jar. No Firebase project required.
//   java -jar firebase-database-emulator-v4.11.2.jar --host 127.0.0.1 --port 19100
// In a second terminal, from backend/ after npm ci:
//   FIREBASE_DATABASE_EMULATOR_HOST=127.0.0.1:19100 node --test test-domain.js
// Expected permission_denied warnings exercise rejected operations.
// Ctrl+C stops the emulator. The test never targets a production namespace.
const host = process.env.FIREBASE_DATABASE_EMULATOR_HOST;
test('real RTDB SDK, transactions and merged rules in a temporary local namespace', {skip:!host}, async t => {
  assert.match(host,/^127\.0\.0\.1:\d+$/);
  const ns = 'demo-escape-'+randomUUID().slice(0,8);
  const loaded = await fetch('http://'+host+'/.settings/rules.json?ns='+ns,{
    method:'PUT',headers:{Authorization:'Bearer owner'},
    body:JSON.stringify(require('../Documentation/firebase_rules_gateway.json'))
  });
  assert.equal(loaded.status,200,await loaded.text());
  function as(uid) {
    const app = initializeApp({projectId:ns,databaseURL:'https://'+ns+'.firebaseio.com',
      ...(uid===undefined?{}:{databaseAuthVariableOverride:uid?{uid}:null})},ns+String(uid));
    t.after(()=>deleteApp(app));
    return getDatabase(app);
  }
  const db = as(), device = as('box');
  await exercise(db);
  for (const uid of [null,'owner','intruder']) {
    const client = as(uid);
    for (const path of ['devices','audit','access','sessions','gameSettings','playerDirectory','installOwners','sessionTombstones'])
      await assert.rejects(client.ref(path).get(),/permission.denied/i);
    await assert.rejects(client.ref('access/users/owner/role').set('admin'),/permission.denied/i);
  }
  assert((await device.ref('playerDirectory').get()).val());
  assert((await device.ref('gameSettings').get()).val());
  await assert.rejects(device.ref('sessions').get(),/permission.denied/i);
  await assert.rejects(device.ref('playerDirectory/revision').set(100),/permission.denied/i);
  const sample = {sessionId:'S-123456',playerId:'P-ABCDEF12345678901234',playerName:"O'Reilly",
    level:2,mazeSize:5,puzzle:'maze',mode:'movement',result:'SUCCESS',durationSec:15,moves:3,wallHits:1,pauses:0};
  const dst = device.ref('sessions/'+sample.sessionId);
  await assert.rejects(dst.set(sample),/permission.denied/i);        // legacy IDs only for flagged consoles
  await db.ref('devices/box/legacy').set(true);
  // New-format IDs only under the console's registered prefix (G11).
  const fresh = {...sample,sessionId:'S-0A1B2C3D-000001'};
  await assert.rejects(device.ref('sessions/'+fresh.sessionId).set(fresh),/permission.denied/i);
  await db.ref('devices/box/prefix').set('S-0A1B2C3D-');
  await device.ref('sessions/'+fresh.sessionId).set(fresh);
  assert.deepEqual((await device.ref('sessions/'+fresh.sessionId).get()).val(),fresh);
  const foreign = {...sample,sessionId:'S-99999999-000001'};
  await assert.rejects(device.ref('sessions/'+foreign.sessionId).set(foreign),/permission.denied/i);
  await db.ref('devices/box2').set({active:true,prefix:'S-99999999-'});
  const other = as('box2');
  await assert.rejects(other.ref('sessions/'+fresh.sessionId).get(),/permission.denied/i);
  await assert.rejects(other.ref('sessions/S-0A1B2C3D-000002').set({...sample,sessionId:'S-0A1B2C3D-000002'}),/permission.denied/i);
  await db.ref('devices/box/previousPrefix').set('S-0A1B2C3D-');
  await db.ref('devices/box/prefix').set('S-11112222-');
  const older = {...sample,sessionId:'S-0A1B2C3D-000003'};
  await device.ref('sessions/'+older.sessionId).set(older);          // queued under the previous prefix
  await dst.set(sample);
  await dst.set(sample);
  assert.deepEqual((await dst.get()).val(),sample);
  await assert.rejects(dst.set({...sample,level:1}),/permission.denied/i);
  await assert.rejects(dst.update({endedAt:1}),/permission.denied/i);
  await assert.rejects(dst.remove(),/permission.denied/i);
  await db.ref().update({'sessions/S-123456':null,'sessionTombstones/S-123456':1});
  await assert.rejects(dst.set(sample),/permission.denied/i);
  await db.ref('devices/box/active').set(false);
  await assert.rejects(device.ref('gameSettings').get(),/permission.denied/i);
});

test('players without a card; a typed username finds the right player',async()=>{
  const {api,root,add,db} = await setup();
  await assert.rejects(root('create',{version:0,name:'Dana',level:1}),{status:400});
  await assert.rejects(root('create',{version:0,name:'Dana',level:1,noCard:true,confirm:false}),{status:400});
  await root('create',{version:0,name:'Dana',level:1,noCard:true});
  await root('create',{version:1,name:'Noam',level:2,noCard:true});
  await root('create',{version:2,name:'Noam',level:1},{card:'ABCDEF01'});
  assert.deepEqual((await db.ref('playerDirectory/cards').get()).val(),
    {ABCDEF01:(await root('players')).players.find(p => p.assigned).id});
  const dana = (await root('players')).players.find(p => p.name === 'Dana');
  assert.equal(dana.assigned,false);
  assert.equal((await api.findPlayers('dana'))[0].account,null);
  const pat = await add('player','Pat',{playerId:dana.id});
  for (const name of ['Dana',' dana ','PAT','pat@example.org']) {
    const found = await api.findPlayers(name);
    assert.deepEqual(found.map(p => [p.id,p.account.uid]),[[dana.id,pat.uid]],name);
  }
  assert.equal((await api.findPlayers('Noam')).length,2);
  for (const name of ['Nobody','Admin','owner@example.org','__proto__','constructor'])
    assert.deepEqual(await api.findPlayers(name),[],name);
});
