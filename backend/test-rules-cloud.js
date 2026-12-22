'use strict';
// Firebase Realtime Database RULES for the website on Firebase Hosting
// (Documentation/firebase_rules.json), against Google's database emulator.
// Skipped unless the emulator runs. From backend/ (Java 11+ needed):
//   npx -y firebase-tools@13 emulators:exec --only database --project demo-escape "node --test test-rules-cloud.js"
const assert = require('node:assert/strict');
const {test} = require('node:test');
const {randomUUID} = require('node:crypto');
const {initializeApp,deleteApp} = require('firebase-admin/app');
const {getDatabase,ServerValue} = require('firebase-admin/database');

const host = process.env.FIREBASE_DATABASE_EMULATOR_HOST;
test('cloud-mode rules: facilitator, admin, console, strangers', {skip:!host}, async t => {
  const ns = 'demo-escape-' + randomUUID().slice(0,8);
  const loaded = await fetch('http://' + host + '/.settings/rules.json?ns=' + ns, {method:'PUT', headers:{Authorization:'Bearer owner'},
    body:JSON.stringify(require('../Documentation/firebase_rules.json'))});
  assert.equal(loaded.status, 200, await loaded.text());
  const as = uid => {
    const app = initializeApp({projectId:ns, databaseURL:'http://' + host + '?ns=' + ns,
      ...(uid === undefined ? {} : {databaseAuthVariableOverride: uid ? {uid} : null})}, ns + String(uid));
    t.after(() => deleteApp(app));
    return getDatabase(app);
  };
  const owner = as(), fac = as('facuid'), admin = as('adminuid'), box = as('boxuid'), anon = as(null), stranger = as('stranger');
  const P = 'P-AAAAAAAAAAAAAAAAAAAA', Q = 'P-BBBBBBBBBBBBBBBBBBBB';
  await owner.ref().set({
    access:{users:{adminuid:{role:'admin', active:true, name:'Admin'}, facuid:{role:'facilitator', active:true, name:'Facilitator'},
      olduid:{role:'facilitator', active:false}}},
    devices:{boxuid:{active:true}},
    playerDirectory:{revision:1, profiles:{[P]:{name:'Dana', active:true, difficulty:1}}, cards:{'04A1B2C3':P}},
    gameSettings:{standard:300, advanced:240, expert:180, version:1},
    console:{state:{state:'IDLE'}}
  });
  const ok = p => p;                                            // resolves
  const denied = p => assert.rejects(p, /permission.denied/i);
  const cmd = (by, role, extra = {}) => ({kind:'command', cmd:'START', id:1, by, role, at:ServerValue.TIMESTAMP, ...extra});

  // Strangers and signed-out visitors see nothing and can send nothing.
  for (const db of [anon, stranger, as('olduid')]) {
    for (const path of ['console/state','console/inbox','playerDirectory','gameSettings','sessions','audit','access/users/adminuid'])
      await denied(db.ref(path).get());
    await denied(db.ref('console/inbox').push(cmd('stranger','facilitator')));
  }

  // Facilitator: runs games, reads state and history, nothing else.
  await ok(fac.ref('console/state').get());
  await ok(fac.ref('sessions').get());
  await ok(fac.ref('playerDirectory').get());
  await ok(fac.ref('access/users/facuid').get());
  await denied(fac.ref('access/users/adminuid').get());
  await ok(fac.ref('console/inbox').push(cmd('facuid','facilitator')));
  await denied(fac.ref('console/inbox').push(cmd('adminuid','facilitator')));            // someone else's uid
  await denied(fac.ref('console/inbox').push(cmd('facuid','admin')));                     // claims admin
  await denied(fac.ref('console/inbox').push({...cmd('facuid','facilitator'), at:Date.now()}));   // not the server time
  await denied(fac.ref('console/inbox').push(cmd('facuid','facilitator',{cmd:'RESET'})));        // no confirmation
  await ok(fac.ref('console/inbox').push(cmd('facuid','facilitator',{cmd:'RESET', confirm:true})));
  await ok(fac.ref('console/inbox').push(cmd('facuid','facilitator',{cmd:'LEVEL', level:3})));         // difficulty 1-3
  await denied(fac.ref('console/inbox').push(cmd('facuid','facilitator',{cmd:'LEVEL', level:4})));
  await denied(fac.ref('console/inbox').push(cmd('facuid','facilitator',{cmd:'LEVEL'})));
  await ok(fac.ref('console/inbox').push(cmd('facuid','facilitator',{cmd:'SET_TIME', seconds:420})));
  for (const seconds of [29, 3601, 90.5, '420', null])
    await denied(fac.ref('console/inbox').push(cmd('facuid','facilitator',{cmd:'SET_TIME', seconds})));
  await denied(fac.ref('console/inbox').push({kind:'request', op:'wifiConnect', by:'facuid', role:'facilitator', at:ServerValue.TIMESTAMP}));
  await denied(fac.ref('console/inbox').get());
  await ok(fac.ref('console/scan').get());                                                 // an unregistered chip
  for (const op of ['scan','cancelScan','wifiStatus'])
    await denied(fac.ref('console/inbox').push({kind:'request', op, by:'facuid', role:'facilitator', at:ServerValue.TIMESTAMP}));
  await denied(fac.ref('playerDirectory/revision').set(2));
  await denied(fac.ref('gameSettings').set({standard:60, advanced:60, expert:60, version:2}));
  await denied(fac.ref('audit').get());
  await ok(fac.ref('audit').push({at:ServerValue.TIMESTAMP, uid:'facuid', op:'START', target:'console', status:'applied', source:'web'}));
  await denied(fac.ref('audit').push({at:ServerValue.TIMESTAMP, uid:'adminuid', op:'START', target:'', status:'applied'}));
  await denied(fac.ref('devices/boxuid/active').set(false));

  // Console: reads and clears the inbox, answers, publishes state and the scan.
  const inbox = (await box.ref('console/inbox').get()).val();
  assert.equal(Object.keys(inbox).length, 2);
  const [k1] = Object.keys(inbox);
  await denied(box.ref('console/inbox').push(cmd('boxuid','facilitator')));
  await ok(box.ref().update({['console/inbox/' + k1]:null, ['console/outbox/' + k1]:{type:'ack', ok:true, by:'facuid', at:ServerValue.TIMESTAMP},
    'console/state':{state:'RUNNING', updatedAt:ServerValue.TIMESTAMP}, 'console/scan':{token:5, by:'adminuid', card:'04D5E6F7', at:ServerValue.TIMESTAMP}}));
  await ok(fac.ref('console/outbox/' + k1).get());
  await ok(fac.ref('console/outbox/' + k1).remove());
  await ok(box.ref('console/outbox/x1').set({type:'ack', by:'adminuid'}));
  await denied(fac.ref('console/outbox/x1').remove());                                    // someone else's reply
  await denied(box.ref('audit').get());
  await ok(box.ref('audit/D1').set({at:ServerValue.TIMESTAMP, uid:'boxuid', op:'offline.command', target:'RESET', status:'applied', source:'offline'}));
  const S = 'S-0A1B2C3D-000001';
  const rec = {sessionId:S, playerId:P, playerName:'Dana', puzzle:'maze', mode:'movement', level:1, mazeSize:5,
    result:'SUCCESS', durationSec:90, moves:20, wallHits:2, pauses:0, endedAt:1765645200000};
  await ok(box.ref('sessions/' + S).set(rec));
  await denied(box.ref('sessions/' + S).set({...rec, moves:1}));
  await denied(fac.ref('sessions/' + S).set(rec));

  // An unregistered chip: a facilitator adds exactly one new player with it, nothing else.
  const N = 'P-CCCCCCCCCCCCCCCCCCCC', M = 'P-DDDDDDDDDDDDDDDDDDDD', C = '04FFEE01';
  const row = {name:'Maya', active:true, difficulty:2};
  const add = (id = N, card = C, revision = 2) => ({['profiles/' + id]:row, ['cards/' + card]:id, revision});
  const tap = (extra = {}) => box.ref('console/scan').set({unknown:true, card:C, at:ServerValue.TIMESTAMP, ...extra});
  await denied(fac.ref('playerDirectory').update(add(N, '04D5E6F7')));                     // a card an admin is scanning
  await ok(tap({at:Date.now() - 400000}));
  await denied(fac.ref('playerDirectory').update(add()));                                  // tapped too long ago
  await ok(tap());
  for (const db of [anon, stranger, box]) await denied(db.ref('playerDirectory').update(add()));
  await denied(fac.ref('playerDirectory').update(add(N, '04FFEE09')));                     // not the tapped chip
  await denied(fac.ref('playerDirectory').update(add(N, C, 3)));                           // skipped a revision
  await denied(fac.ref('playerDirectory').update({['cards/' + C]:P, revision:2}));         // the chip for an existing player
  await denied(fac.ref('playerDirectory').update({...add(), ['profiles/' + P]:{...row, name:'Changed'}}));
  await denied(fac.ref('playerDirectory').update({...add(), ['profiles/' + P]:null}));
  await denied(fac.ref('playerDirectory').update({...add(), ['cards/04A1B2C3']:null}));
  await denied(fac.ref('playerDirectory').update({...add(), ['profiles/' + M]:row}));      // a second player
  await denied(fac.ref('playerDirectory').update({['profiles/' + N]:row, revision:2}));    // a player without the chip
  await denied(fac.ref('playerDirectory/revision').set(2));
  // The password hash: only together with the new player, readable only by the console.
  const login = {salt:'A'.repeat(32), hash:'B'.repeat(64), rounds:10000};
  const full = (id = N, l = login) => ({...Object.fromEntries(Object.entries(add()).map(([k,v]) => ['playerDirectory/' + k, v])), ['playerLogins/' + id]:l});
  await denied(fac.ref('playerLogins/' + P).set(login));                                   // an existing player's password
  await denied(fac.ref('playerLogins/' + N).set(login));                                   // no such player
  await denied(fac.ref().update(full(P)));
  await denied(fac.ref().update(full(N, {...login, password:'plain'})));
  await ok(fac.ref().update(full()));
  await denied(fac.ref('playerLogins/' + N).set(login));
  await denied(fac.ref('playerLogins/' + N).remove());
  for (const db of [anon, stranger, fac, admin]) await denied(db.ref('playerLogins/' + N).get());
  await ok(box.ref('playerLogins/' + N).get());
  await denied(box.ref('playerLogins/' + N).set(login));
  await ok(admin.ref('playerLogins/' + N).remove());
  await denied(fac.ref('playerDirectory').update(add(M, C, 3)));                           // the chip is taken now
  await denied(fac.ref('playerDirectory/profiles/' + N + '/name').set('Changed'));
  await ok(fac.ref('console/inbox').push({kind:'request', op:'refresh', by:'facuid', role:'facilitator', at:ServerValue.TIMESTAMP}));
  await ok(owner.ref('playerDirectory').update({['profiles/' + N]:null, ['cards/' + C]:null, revision:1}));
  await ok(box.ref('console/scan').set({token:5, by:'adminuid', card:'04D5E6F7', at:ServerValue.TIMESTAMP}));

  // Admin: directory, timers, Wi-Fi, history deletion, audit.
  await ok(admin.ref('console/inbox').push({kind:'request', op:'wifiConnect', ssid:'Lab', password:'12345678', confirm:true,
    by:'adminuid', role:'admin', at:ServerValue.TIMESTAMP}));
  await ok(admin.ref('console/scan').get());
  const dir = (await admin.ref('playerDirectory').get()).val();
  await denied(admin.ref('playerDirectory').set({...dir, revision:3}));                    // skipped a revision
  await denied(admin.ref('playerDirectory').set({...dir, revision:2, profiles:{...dir.profiles, [Q]:{name:'Nour', active:true, difficulty:2}},
    cards:{...dir.cards, '01020304':Q}}));                                               // a card the console did not read
  await ok(admin.ref('playerDirectory').set({...dir, revision:2, profiles:{...dir.profiles, [Q]:{name:'Nour', active:true, difficulty:2}},
    cards:{...dir.cards, '04D5E6F7':Q}}));                                               // the card in /console/scan
  await denied(admin.ref('playerDirectory/profiles/' + P + '/difficulty').set(7));
  await denied(admin.ref('gameSettings').set({standard:10, advanced:240, expert:180, version:2}));
  await ok(admin.ref('gameSettings').set({standard:200, advanced:240, expert:180, version:2}));
  await denied(admin.ref('sessions/' + S).remove());                                       // no tombstone
  await ok(admin.ref().update({['sessions/' + S]:null, ['sessionTombstones/' + S]:ServerValue.TIMESTAMP}));
  await denied(box.ref('sessions/' + S).set(rec));                                         // deleted games never come back
  await ok(admin.ref('audit').get());
  const someAudit = Object.keys((await admin.ref('audit').get()).val())[0];
  await denied(admin.ref('audit/' + someAudit).remove());                                  // younger than 180 days
  await denied(admin.ref('access/users/facuid/role').set('admin'));                        // roles only via the service account
});
