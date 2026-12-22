'use strict';
// One-time setup for the website on Firebase Hosting (run on a trusted computer
// with the service-account key, like bootstrap.js). Safe to run again.
//
//   npm run cloud-setup -- [--create] ADMIN_EMAIL FACILITATOR_EMAIL DEVICE_EMAIL
//
// Without --create the three accounts must already exist in Firebase console >
// Authentication. With --create, missing accounts are made with a random
// password that nobody sees:
//   - admin and facilitator: Firebase emails a link to set the password;
//   - device: the password is saved to ~/escape-gateway-keys/device_account.json
//     (only your user can read it) for tools/provision_device.py --from-file.
// Existing accounts and their passwords are never changed.
// It writes:
//   /access/users/<admin uid>        role admin, active
//   /access/users/<facilitator uid>  role facilitator, active
//   /devices/<device uid>            active
//   Website/site_config.js           the two emails, for the sign-in page
// Nothing else is changed: other accounts, players and history stay as they are.
const fs = require('node:fs');
const path = require('node:path');
const {applicationDefault,initializeApp,deleteApp} = require('firebase-admin/app');
const {getAuth} = require('firebase-admin/auth');
const {getDatabase} = require('firebase-admin/database');
const os = require('node:os');
const {randomBytes} = require('node:crypto');

async function sendPasswordLink(apiKey, email, post = fetch) {
  const res = await post('https://identitytoolkit.googleapis.com/v1/accounts:sendOobCode?key=' + encodeURIComponent(apiKey),
    {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({requestType:'PASSWORD_RESET', email})});
  if (!res.ok) throw Error('Could not send the password link to ' + email);
}

// Creates the missing accounts. Returns what was done, never a password.
async function createMissing({auth, apiKey, keysDir = path.join(os.homedir(),'escape-gateway-keys'), post}, adminEmail, facilitatorEmail, deviceEmail) {
  const done = [];
  for (const [email,kind] of [[adminEmail,'admin'],[facilitatorEmail,'facilitator'],[deviceEmail,'device']]) {
    const exists = await auth.getUserByEmail(email).then(() => true, e => { if (e.code === 'auth/user-not-found') return false; throw e; });
    if (exists) { done.push(kind + ': exists, unchanged'); continue; }
    const password = randomBytes(24).toString('base64url');
    await auth.createUser({email, password, emailVerified:false, displayName:kind === 'device' ? 'Console' : kind[0].toUpperCase() + kind.slice(1)});
    if (kind === 'device') {
      fs.mkdirSync(keysDir,{recursive:true, mode:0o700});
      const file = path.join(keysDir,'device_account.json');
      fs.writeFileSync(file, JSON.stringify({email, password}) + '\n', {mode:0o600});
      fs.chmodSync(file,0o600);
      done.push('device: created, password saved to ' + file);
    } else {
      await sendPasswordLink(apiKey, email, post);
      done.push(kind + ': created, password link emailed to ' + email);
    }
  }
  return done;
}

async function cloudSetup({auth,db,root = path.join(__dirname,'..')}, adminEmail, facilitatorEmail, deviceEmail) {
  const emails = [adminEmail,facilitatorEmail,deviceEmail];
  if (emails.some(e => typeof e !== 'string' || !/^[^@\s]+@[^@\s]+\.[^@\s]+$/.test(e)) || new Set(emails.map(e => e.toLowerCase())).size !== 3)
    throw Error('Give three different email addresses: admin, facilitator, device');
  const [admin,facilitator,device] = await Promise.all(emails.map(e => auth.getUserByEmail(e).catch(() => {
    throw Error('No account '+e+' in Firebase Authentication. Create it first (Authentication > Users > Add user).');
  })));
  for (const u of [admin,facilitator,device]) if (u.disabled) throw Error(u.email+' is disabled in Firebase Authentication');
  const now = Date.now();
  const row = (u,role,name) => ({name,email:u.email.toLowerCase(),role,active:true,epoch:now});
  await db.ref().update({
    ['access/users/'+admin.uid]: row(admin,'admin','Admin'),
    ['access/users/'+facilitator.uid]: row(facilitator,'facilitator','Facilitator'),
    ['devices/'+device.uid+'/active']: true
  });
  if ((await db.ref('access/users/'+device.uid).get()).exists())
    throw Error('The device account is also a staff account in /access/users. Use a separate device account.');
  const config = '/* Written by backend/cloud_setup.js. Account emails only, never passwords. */\n' +
    'window.ESCAPE_SITE = ' + JSON.stringify({facilitatorEmail:facilitator.email,adminEmail:admin.email},null,2) + ';\n';
  fs.writeFileSync(path.join(root,'Website','site_config.js'),config);
  await db.ref('audit').push({at:now,uid:admin.uid,op:'cloud.setup',target:'',status:'applied',source:'web'});
  return {admin:admin.uid,facilitator:facilitator.uid,device:device.uid};
}

async function main() {
  const {loadEnv,requireConfig} = require('./config');
  loadEnv();
  const {databaseURL} = requireConfig(['bootstrap']);
  const args = process.argv.slice(2), create = args[0] === '--create';
  if (create) args.shift();
  if (args.length !== 3) {
    console.error('Run: npm run cloud-setup -- [--create] ADMIN_EMAIL FACILITATOR_EMAIL DEVICE_EMAIL');
    process.exitCode = 1;
    return;
  }
  const app = initializeApp({credential:applicationDefault(),databaseURL});
  try {
    if (create) {
      if (!process.env.FIREBASE_API_KEY) throw Error('FIREBASE_API_KEY is missing in backend/.env');
      for (const line of await createMissing({auth:getAuth(app), apiKey:process.env.FIREBASE_API_KEY}, ...args)) console.log('  ' + line);
    }
    await cloudSetup({auth:getAuth(app),db:getDatabase(app)},...args);
    console.log('Done: roles set, console registered, Website/site_config.js written.');
    console.log('Next: firebase deploy --only hosting,database   (see Documentation/website_hosting.md)');
  } finally { await deleteApp(app); }
}
if (require.main === module) main().catch(err => { console.error('Setup failed:',err.message); process.exitCode = 1; });
module.exports = {cloudSetup, createMissing};
