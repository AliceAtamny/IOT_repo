'use strict';

// Run once with Application Default Credentials on a trusted machine.
// Both accounts must already exist in Firebase Authentication.
const {applicationDefault,initializeApp,deleteApp} = require('firebase-admin/app');
const {getAuth} = require('firebase-admin/auth');
const {getDatabase} = require('firebase-admin/database');
const {change,validUid,validEmail,validName} = require('./domain');

async function bootstrap({auth,db}, uid, deviceUid, name) {
  if (!validUid(uid) || !validUid(deviceUid) || uid === deviceUid || !validName(name))
    throw Error('Supply distinct admin and device UIDs, and an admin name of 1-18 characters');
  const [human,device] = await Promise.all([auth.getUser(uid),auth.getUser(deviceUid)]);
  if (human.disabled || device.disabled || !validEmail(human.email) || !device.email)
    throw Error('Both accounts must be enabled and have email addresses');
  const at = Date.now();
  const event = db.ref('audit').push();
  await event.set({at,uid,op:'bootstrap',target:deviceUid,status:'requested'});
  await change(db.ref('access'), a => {
    if (a.initialDevice === deviceUid && a.initialAdmin === uid) return a; // retry after interrupted setup
    if (Object.keys(a).length) throw Error('Already initialized');
    return {initialAdmin:uid,initialDevice:deviceUid,version:1,users:{
      [uid]:{name,email:human.email,role:'admin',active:true,epoch:at}
    }};
  });
  await change(db.ref('devices'), devices => {
    if (Object.keys(devices).length) {
      if (Object.keys(devices).length === 1 && devices[deviceUid]?.active === true) return devices;
      throw Error('Device already provisioned or revoked');
    }
    return {[deviceUid]:{active:true}};
  });
  await event.update({status:'applied'});
}

async function main() {
  const {loadEnv,requireConfig} = require('./config');
  loadEnv();
  const {databaseURL} = requireConfig(['bootstrap']);
  if (process.argv.length !== 5) {
    console.error('Run: npm run bootstrap -- ADMIN_UID DEVICE_UID "Admin name"');
    process.exitCode = 1;
    return;
  }
  const app = initializeApp({credential:applicationDefault(),databaseURL});
  try {
    await bootstrap({auth:getAuth(app),db:getDatabase(app)},...process.argv.slice(2));
    console.log('Bootstrap complete. No existing roles, profiles or sessions were replaced.');
  } finally { await deleteApp(app); }
}
if (require.main === module) main().catch(err => {
  console.error('Bootstrap failed',err.code || err.message);
  process.exitCode = 1;
});
module.exports = {bootstrap};
