'use strict';
const {randomBytes,createHash} = require('node:crypto');

// Admin sessions end after this long without an action (G7).
const ADMIN_IDLE_MS = 15 * 60000;
// Sensitive admin operations need a password entered this recently (G7).
const STEP_UP_SECONDS = 300;
// Audit entries never hold an email: a short one-way tag links attempts on one address.
const emailTag = email => createHash('sha256').update(String(email).trim().toLowerCase()).digest('hex').slice(0,16);
const sourceOf = source => source === 'touch' ? 'touch' : 'web';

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
  const record = (uid, op, target, extra) =>
    domain.audit ? domain.audit(uid, op, target, extra).catch(() => {}) : Promise.resolve();
  const sessions = new Map();
  const limit = rateLimiter();
  const invalid = () => check(false, 401, 'Sign in again');
  async function identityCall(method, data) {
    const url = 'https://identitytoolkit.googleapis.com/v1/accounts:' + method +
      '?key=' + encodeURIComponent(apiKey);
    const res = await post(url, {method:'POST', headers:{'Content-Type':'application/json'},
      body:JSON.stringify(data), redirect:'error', signal:AbortSignal.timeout(8000)});
    return {ok:res.ok, body:res.ok ? await res.json() : await res.json().catch(() => ({}))};
  }
  async function identity(method, data) {
    const {ok, body} = await identityCall(method, data);
    return ok ? body : null;
  }
  async function login(body, source) {
    // The touchscreen is one shared source: a higher per-console limit, while the
    // per-email limit below still stops password guessing (G13).
    limit('login:'+source, source === 'touch' ? 30 : 8);
    check(typeof body.email === 'string' && body.email.length <= 254 &&
      typeof body.password === 'string' && body.password.length > 0 && body.password.length <= 256,400,'Enter email and password');
    const email = body.email.trim().toLowerCase();
    limit('email:'+email, 8, 300000);
    const result = await identity('signInWithPassword', {email, password:body.password, returnSecureToken:true});
    let token, account;
    try {
      check(result?.idToken,401,'Sign-in failed');
      token = await auth.verifyIdToken(result.idToken, true);
      account = await domain.access(token.uid);
    } catch {
      await record(token?.uid || 'anonymous','login.fail',emailTag(email),{status:'denied',source:sourceOf(source)});
      check(false,401,'Sign-in failed');
    }
    const key = opaque();
    check(sessions.size < 128,503,'Server busy');
    sessions.set(key,{token:result.idToken, uid:token.uid, epoch:account.epoch, seen:Date.now(),
      until:Math.min(token.exp * 1000,Date.now()+2700000)});
    await record(token.uid,'login.ok',account.role,{status:'applied',source:sourceOf(source)});
    return {key, account};
  }
  // A player signs in at the console without a card. It only identifies the
  // player for the next game: no session is created and no rights are granted.
  // Unlike login(), the answer says whether the name or the password was wrong
  // (e.code). Staff accounts are reported as unknown players.
  async function playerLogin(body, source) {
    limit('login:'+source, source === 'touch' ? 30 : 8);
    check(typeof body.username === 'string' && body.username.trim() && body.username.length <= 64 &&
      typeof body.password === 'string' && body.password.length > 0 && body.password.length <= 256,400,'Enter username and password');
    const username = body.username.trim(), from = sourceOf(source);
    const deny = async (status, code, message, target = '', uid = 'anonymous') => {
      await record(uid,'player.login.fail',target,{status:'denied',source:from,reason:code});
      throw Object.assign(new Error(message),{status,code});
    };
    const found = await domain.findPlayers(username);
    if (!found.length) await deny(404,'UNKNOWN_PLAYER','No player with this username',emailTag(username));
    if (found.length > 1) await deny(409,'NAME_NOT_UNIQUE','Several players have this name. Use your email');
    const {id, active, account} = found[0];
    if (!active || (account && !account.active)) await deny(403,'PLAYER_INACTIVE','This player is not active',id);
    if (!account) await deny(403,'NO_LOGIN','This player has no password login yet',id);
    limit('email:'+account.email, 8, 300000);
    const {ok, body:reply} = await identityCall('signInWithPassword',
      {email:account.email, password:body.password, returnSecureToken:true});
    if (!ok) {
      const reason = String(reply?.error?.message || '').split(/[ :]/)[0];
      if (reason === 'INVALID_LOGIN_CREDENTIALS' || reason === 'INVALID_PASSWORD')
        await deny(403,'WRONG_PASSWORD','Wrong password',id,account.uid);
      if (reason === 'EMAIL_NOT_FOUND') await deny(403,'NO_LOGIN','This player has no password login yet',id);
      if (reason === 'USER_DISABLED') await deny(403,'PLAYER_INACTIVE','This player is not active',id);
      check(!reason.startsWith('TOO_MANY_ATTEMPTS'),429,'Too many requests. Try again later');
      throw new Error('Password check unavailable');        // never reported as a wrong password
    }
    const token = await auth.verifyIdToken(reply.idToken, true);
    check(token.uid === account.uid);
    const fresh = await domain.access(token.uid);           // account and profile are still active
    check(fresh.role === 'player' && fresh.playerId === id);
    await record(token.uid,'player.login.ok',id,{status:'applied',source:from});
    return {player:{id}};
  }
  // Re-enter the password of the signed-in account: a fresh token makes the
  // session eligible for sensitive operations for STEP_UP_SECONDS.
  async function reauth(key, body, source) {
    limit('reauth:'+source, 8);
    const a = await authorize(key);
    check(typeof body.password === 'string' && body.password.length > 0 && body.password.length <= 256,400,'Enter your password');
    limit('email:'+a.email, 8, 300000);
    const result = await identity('signInWithPassword', {email:a.email, password:body.password, returnSecureToken:true});
    let token;
    try {
      check(result?.idToken);
      token = await auth.verifyIdToken(result.idToken, true);
      check(token.uid === a.uid);
    } catch {
      await record(a.uid,'reauth.fail','',{status:'denied',source:sourceOf(source)});
      check(false,403,'Password not accepted');
    }
    const s = sessions.get(key);
    check(s && s.uid === a.uid,401,'Sign in again');
    Object.assign(s,{token:result.idToken, seen:Date.now(), until:Math.min(token.exp * 1000,Date.now()+2700000)});
    await record(a.uid,'reauth.ok','',{status:'applied',source:sourceOf(source)});
    return {ok:true};
  }
  // Throws 403 with reauth:true unless the password was entered recently.
  function stepUp(a) {
    if (!(Number.isFinite(a.authTime) && Date.now()/1000 - a.authTime <= STEP_UP_SECONDS))
      throw Object.assign(new Error('Re-enter your password to confirm this change'),{status:403,reauth:true});
  }
  async function reset(body, source) {
    limit('reset:'+source, 4, 300000);
    check(typeof body.email === 'string' && body.email.length <= 254,400,'Enter email');
    await record('anonymous','reset.request',emailTag(body.email),{status:'requested',source:sourceOf(source)});
    await identity('sendOobCode',{requestType:'PASSWORD_RESET',email:body.email.trim()});
    return {ok:true};
  }
  // active:false = a background check (live game updates) that does not count
  // as activity for the admin idle timeout.
  async function authorize(key, {active = true} = {}) {
    const s = sessions.get(key);
    if (!s || Date.now() >= s.until) { sessions.delete(key); invalid(); }
    try {
      const token = await auth.verifyIdToken(s.token, true);
      const a = await domain.access(token.uid);
      if (s !== sessions.get(key) || s.uid !== token.uid || s.epoch !== a.epoch) invalid();
      if (a.role === 'admin' && Date.now() - (s.seen || 0) > ADMIN_IDLE_MS) invalid();
      if (active) s.seen = Date.now();
      return {...a, authTime: token.auth_time};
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
  function logout(key, source) {
    const s = sessions.get(key);
    if (s) record(s.uid,'logout','',{status:'applied',source:sourceOf(source)});
    sessions.delete(key);
  }
  return {login,playerLogin,reauth,stepUp,reset,authorize,device,limit,sweep,logout};
}
module.exports = {check,may,createSecurity,emailTag,ADMIN_IDLE_MS,STEP_UP_SECONDS};
