'use strict';
// In-memory stand-in for the Firebase v8 web SDK (auth + Realtime Database),
// for tools/test_cloud.js. It does NOT evaluate the security rules: the rules
// are tested against Google's emulator (backend/test-rules-cloud.js).
function createFakeFirebase({users = {}, clock = () => Date.now()} = {}) {
  const root = {};
  const listeners = new Set();
  let pushCount = 0;
  const parts = p => String(p || '').split('/').filter(Boolean);
  const get = p => structuredClone(parts(p).reduce((n,k) => (n && typeof n === 'object') ? n[k] : undefined, root) ?? null);
  const resolve = v => {
    if (v && typeof v === 'object') {
      if (v['.sv'] === 'timestamp') return clock();
      const out = Array.isArray(v) ? [] : {};
      for (const [k,x] of Object.entries(v)) { const r = resolve(x); if (r !== null && r !== undefined) out[k] = r; }
      return Object.keys(out).length ? out : null;
    }
    return v === undefined ? null : v;
  };
  function write(p, value) {
    const keys = parts(p), v = resolve(structuredClone(value));
    if (!keys.length) { for (const k of Object.keys(root)) delete root[k]; if (v) Object.assign(root,v); return; }
    let node = root;
    for (const k of keys.slice(0,-1)) node = (node[k] && typeof node[k] === 'object') ? node[k] : (node[k] = {});
    if (v === null) delete node[keys.at(-1)]; else node[keys.at(-1)] = v;
    prune(root);
  }
  function prune(n) {
    for (const [k,v] of Object.entries(n)) if (v && typeof v === 'object') { prune(v); if (!Object.keys(v).length) delete n[k]; }
  }
  function notify() { for (const l of [...listeners]) l.fire(); }
  function snapshot(key, val) {
    return {key, val: () => structuredClone(val), exists: () => val !== null,
      forEach(fn) { for (const [k,v] of Object.entries(val || {})) if (fn(snapshot(k,v)) === true) return true; return false; }};
  }
  function ref(path = '', q = {}) {
    const key = parts(path).at(-1) || null;
    const self = {
      key,
      child: c => ref(parts(path).concat(parts(c)).join('/')),
      push(value) {
        const k = String(clock()).padStart(14,'0') + '-' + String(++pushCount).padStart(6,'0');
        const r = ref(parts(path).concat(k).join('/'));
        if (value !== undefined) { const p = r.set(value); r.then = p.then.bind(p); }
        return r;
      },
      async set(value) { write(path, value); notify(); },
      async update(obj) {
        for (const [k,v] of Object.entries(obj)) write(parts(path).concat(parts(k)).join('/'), v);
        notify();
      },
      async remove() { write(path, null); notify(); },
      async transaction(fn) {
        const r = fn(get(path));
        if (r === undefined) return {committed:false, snapshot:snapshot(key,get(path))};
        write(path, r); notify();
        return {committed:true, snapshot:snapshot(key,get(path))};
      },
      orderByKey: () => ref(path,{...q, by:'key'}),
      orderByChild: c => ref(path,{...q, by:c}),
      startAt: (v,k) => ref(path,{...q, start:[v,k]}),
      endAt: (v,k) => ref(path,{...q, end:[v,k]}),
      limitToLast: n => ref(path,{...q, last:n}),
      async once() { return snapshot(key, query()); },
      on(ev, cb) {
        const l = {cb, last:undefined, fire() { const v = query(); const s = JSON.stringify(v); if (s !== this.last) { this.last = s; cb(snapshot(key,v)); } }};
        l.path = path; listeners.add(l); cb.__l = l; setTimeout(() => l.fire(), 0);
        return cb;
      },
      off(ev, cb) { if (cb && cb.__l) listeners.delete(cb.__l); }
    };
    function query() {
      if (path === '.info/connected') return true;
      if (path === '.info/serverTimeOffset') return 0;
      const v = get(path);
      if (!q.by || !v || typeof v !== 'object') return v;
      // [key, value, sort value]; ties on the sort value are broken by key, as in RTDB.
      let rows = Object.entries(v).map(([k,x]) => [k, x, q.by === 'key' ? k : x?.[q.by]]);
      const before = (a,b) => a[2] < b[2] || (a[2] === b[2] && a[0] < b[0]);
      rows.sort((a,b) => before(a,b) ? -1 : before(b,a) ? 1 : 0);
      const bound = ([val,key]) => q.by === 'key' ? [val, null, val] : [key ?? null, null, val];
      if (q.start) { const s = bound(q.start); rows = rows.filter(r => r[2] > s[2] || (r[2] === s[2] && (s[0] === null || r[0] >= s[0]))); }
      if (q.end) { const e = bound(q.end); rows = rows.filter(r => r[2] < e[2] || (r[2] === e[2] && (e[0] === null || r[0] <= e[0]))); }
      if (q.last) rows = rows.slice(-q.last);
      return Object.fromEntries(rows.map(r => [r[0], r[1]]));
    }
    return self;
  }
  const authState = {user:null, cbs:[]};
  const auth = {
    get currentUser() { return authState.user; },
    onAuthStateChanged(cb) { authState.cbs.push(cb); setTimeout(() => cb(authState.user), 0); },
    async signInWithEmailAndPassword(email, password) {
      const u = Object.entries(users).find(([,x]) => x.email === email && x.password === password);
      if (!u) throw Object.assign(new Error('auth/wrong-password'),{code:'auth/wrong-password'});
      authState.user = {uid:u[0], email};
      authState.cbs.forEach(cb => cb(authState.user));
    },
    async signOut() { authState.user = null; authState.cbs.forEach(cb => cb(null)); },
    async sendPasswordResetEmail(email) { auth.resets.push(email); },
    resets: []
  };
  const database = () => ({ref: p => ref(p)});
  database.ServerValue = {TIMESTAMP:{'.sv':'timestamp'}};
  const firebase = {apps:[{}], auth: () => auth, database};
  return {firebase, root, ref, auth, write: (p,v) => { write(p,v); notify(); }, get};
}
module.exports = {createFakeFirebase};
