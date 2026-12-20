'use strict';
const {randomBytes} = require('node:crypto');

const opaque = () => randomBytes(32).toString('hex');
function check(condition, status = 403, message = 'Access denied') {
  if (!condition) throw Object.assign(new Error(message), {status});
}
function may(a, permission, id) {
  return a.role === 'admin' || (a.role === 'facilitator' &&
    a.permissions.includes(permission) && !!id && a.assigned.includes(id));
}
function rateLimiter() {
  const buckets = new Map();
  return (key, max, ms = 60000) => {
    const now = Date.now();
    if (buckets.size >= 2048) {
      for (const [k, b] of buckets) if (b.until <= now) buckets.delete(k);
      check(buckets.has(key) || buckets.size < 2048, 429, 'Try again later');
    }
    let b = buckets.get(key);
    if (!b || b.until <= now) buckets.set(key, b = {until:now+ms, count:0});
    check(++b.count <= max, 429, 'Too many requests. Try again later');
  };
}
function createSecurity({auth, db, domain, apiKey, post = fetch}) {
  const sessions = new Map();
  const limit = rateLimiter();
  const invalid = () => check(false, 401, 'Sign in again');
  async function identity(method, data) {
    const url = 'https://identitytoolkit.googleapis.com/v1/accounts:' + method +
      '?key=' + encodeURIComponent(apiKey);
    const res = await post(url, {method:'POST', headers:{'Content-Type':'application/json'},
      body:JSON.stringify(data), redirect:'error', signal:AbortSignal.timeout(8000)});
    if (!res.ok) return null;
    return res.json();
  }
  async function login(body, source) {
    limit('login:'+source, 8);
    check(typeof body.email === 'string' && body.email.length <= 254 &&
      typeof body.password === 'string' && body.password.length > 0 && body.password.length <= 256,400,'Enter email and password');
    const email = body.email.trim().toLowerCase();
    limit('email:'+email, 8, 300000);
    const result = await identity('signInWithPassword', {email, password:body.password, returnSecureToken:true});
    check(result?.idToken,401,'Sign-in failed');
    let token, account;
    try {
      token = await auth.verifyIdToken(result.idToken, true);
      account = await domain.access(token.uid);
    } catch { check(false,401,'Sign-in failed'); }
    const key = opaque();
    check(sessions.size < 128,503,'Server busy');
    sessions.set(key,{token:result.idToken, uid:token.uid, epoch:account.epoch,
      until:Math.min(token.exp * 1000,Date.now()+2700000)});
    return {key, account};
  }
  async function reset(body, source) {
    limit('reset:'+source, 4, 300000);
    check(typeof body.email === 'string' && body.email.length <= 254,400,'Enter email');
    await identity('sendOobCode',{requestType:'PASSWORD_RESET',email:body.email.trim()});
    return {ok:true};
  }
  async function authorize(key) {
    const s = sessions.get(key);
    if (!s || Date.now() >= s.until) { sessions.delete(key); invalid(); }
    try {
      const token = await auth.verifyIdToken(s.token, true);
      const a = await domain.access(token.uid);
      if (s !== sessions.get(key) || s.uid !== token.uid || s.epoch !== a.epoch) invalid();
      return a;
    } catch {
      sessions.delete(key);
      invalid();
    }
  }
  async function device(token) {
    check(typeof token === 'string' && token.length <= 4096);
    const {uid,exp} = await auth.verifyIdToken(token, true);
    check(/^[A-Za-z0-9_-]{1,128}$/.test(uid));
    const [allowed,human] = await Promise.all([
      db.ref('devices/'+uid+'/active').get(),db.ref('access/users/'+uid).get()
    ]);
    check(!human.val());
    check(allowed.val() === true && exp*1000>Date.now());
    return uid;
  }
  function sweep() {
    for (const [k,v] of sessions) if (v.until <= Date.now()) sessions.delete(k);
  }
  return {login,reset,authorize,device,limit,sweep,logout:key=>sessions.delete(key)};
}
module.exports = {check,may,createSecurity};
