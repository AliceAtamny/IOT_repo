'use strict';
// One-time setup for the website on Firebase Hosting (run on a trusted computer
// with the service-account key, like bootstrap.js). Safe to run again.
//
//   npm run cloud-setup -- ADMIN_EMAIL FACILITATOR_EMAIL DEVICE_EMAIL
//
// The three accounts must already exist in Firebase console > Authentication,
// with the passwords you chose (Admin and the shared Facilitator password; the
// device's password goes to the console with tools/provision_device.py).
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
  if (process.argv.length !== 5) {
    console.error('Run: npm run cloud-setup -- ADMIN_EMAIL FACILITATOR_EMAIL DEVICE_EMAIL');
    process.exitCode = 1;
    return;
  }
  const app = initializeApp({credential:applicationDefault(),databaseURL});
  try {
    await cloudSetup({auth:getAuth(app),db:getDatabase(app)},...process.argv.slice(2));
    console.log('Done: roles set, console registered, Website/site_config.js written.');
    console.log('Next: firebase deploy --only hosting,database   (see Documentation/website_hosting.md)');
  } finally { await deleteApp(app); }
}
if (require.main === module) main().catch(err => { console.error('Setup failed:',err.message); process.exitCode = 1; });
module.exports = {cloudSetup};
