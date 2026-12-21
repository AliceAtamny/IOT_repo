'use strict';
const assert = require('node:assert/strict');
const {test} = require('node:test');
const fs = require('node:fs'), os = require('node:os'), path = require('node:path');
const {cloudSetup} = require('./cloud_setup');

function memoryDb() {
  const root = {};
  const ref = p => ({
    async update(o) { for (const [k,v] of Object.entries(o)) { const ks = k.split('/'); let n = root;
      for (const x of ks.slice(0,-1)) n = n[x] ||= {}; n[ks.at(-1)] = v; } },
    async get() { const v = p.split('/').filter(Boolean).reduce((n,k) => n?.[k], root); return {exists: () => v !== undefined, val: () => v}; },
    push() { return {set: async v => { (root.audit ||= {})['k'+Object.keys(root.audit || {}).length] = v; }}; }
  });
  ref.root = root;
  return {ref:p => ({...ref(p), push: (v) => { (root.audit ||= {})['k'+Object.keys(root.audit).length] = v; return Promise.resolve(); }}), root};
}
test('cloud setup: roles, console registration, site config; existing data untouched', async t => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(),'cloud-setup-'));
  t.after(() => fs.rmSync(dir,{recursive:true,force:true}));
  fs.mkdirSync(path.join(dir,'Website'));
  const users = {a:{uid:'a',email:'Admin@Example.org'}, f:{uid:'f',email:'fac@example.org'}, d:{uid:'d',email:'box@example.org'}};
  const auth = {async getUserByEmail(e) { const u = Object.values(users).find(x => x.email.toLowerCase() === e.toLowerCase()); if (!u) throw Error('none'); return u; }};
  const db = memoryDb();
  db.root.access = {users:{other:{role:'facilitator', active:true}}};
  db.root.sessions = {'S-000001':{}};
  await assert.rejects(cloudSetup({auth,db,root:dir},'admin@example.org','admin@example.org','box@example.org'),/three different/);
  await assert.rejects(cloudSetup({auth,db,root:dir},'admin@example.org','nobody@example.org','box@example.org'),/No account/);
  const r = await cloudSetup({auth,db,root:dir},'admin@example.org','fac@example.org','box@example.org');
  assert.deepEqual(r,{admin:'a',facilitator:'f',device:'d'});
  assert.equal(db.root.access.users.a.role,'admin');
  assert.equal(db.root.access.users.f.role,'facilitator');
  assert.equal(db.root.access.users.other.role,'facilitator');                    // untouched
  assert.equal(db.root.devices.d.active,true);
  assert(db.root.sessions['S-000001']);
  const config = fs.readFileSync(path.join(dir,'Website','site_config.js'),'utf8');
  assert.match(config,/fac@example\.org/); assert.match(config,/Admin@Example\.org/);
  assert(!/password/i.test(config.replace('never passwords','')));
});

test('cloud setup --create: only missing accounts, links emailed, device password only in a private file', async t => {
  const {createMissing} = require('./cloud_setup');
  const dir = fs.mkdtempSync(path.join(os.tmpdir(),'cloud-keys-'));
  t.after(() => fs.rmSync(dir,{recursive:true,force:true}));
  const users = {'admin@example.org':{uid:'a'}};
  const created = [], links = [];
  const auth = {
    async getUserByEmail(e) { if (users[e]) return users[e]; throw Object.assign(Error('none'),{code:'auth/user-not-found'}); },
    async createUser(u) { created.push(u.email); users[u.email] = {uid:'n'+created.length, password:u.password}; }
  };
  const post = async (url,{body}) => { links.push(JSON.parse(body).email); assert.match(url,/sendOobCode\?key=K$/); return {ok:true}; };
  const out = await createMissing({auth, apiKey:'K', keysDir:path.join(dir,'keys'), post},
    'admin@example.org','admin+facilitator@example.org','admin+console@example.org');
  assert.deepEqual(created,['admin+facilitator@example.org','admin+console@example.org']);   // the existing admin untouched
  assert.deepEqual(links,['admin+facilitator@example.org']);
  const file = path.join(dir,'keys','device_account.json');
  const saved = JSON.parse(fs.readFileSync(file,'utf8'));
  assert.equal(saved.email,'admin+console@example.org');
  assert(saved.password.length >= 30);
  assert.equal(fs.statSync(file).mode & 0o777, 0o600);
  assert(!out.join(' ').includes(saved.password));                     // never printed
});
