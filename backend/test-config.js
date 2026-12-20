'use strict';
// Configuration checks used by server.js/bootstrap.js (no network, no Firebase).
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const {loadEnv, readConfig} = require('./config');

const KEYS = ['FIREBASE_DATABASE_URL', 'FIREBASE_API_KEY', 'ADMIN_ORIGIN', 'TLS_CERT', 'TLS_KEY', 'PORT',
  'GOOGLE_APPLICATION_CREDENTIALS', 'FIREBASE_AUTH_EMULATOR_HOST', 'FIREBASE_DATABASE_EMULATOR_HOST'];
function clean() { const saved = {}; for (const k of KEYS) { saved[k] = process.env[k]; delete process.env[k]; } return saved; }
function restore(saved) { for (const k of KEYS) { if (saved[k] === undefined) delete process.env[k]; else process.env[k] = saved[k]; } }

function fixture() {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'escape-cfg-'));
  fs.writeFileSync(path.join(dir, 'sa.json'), JSON.stringify({type: 'service_account', project_id: 'demo-escape'}));
  fs.writeFileSync(path.join(dir, 'cert.pem'), 'x');
  fs.writeFileSync(path.join(dir, 'key.pem'), 'x');
  return dir;
}

test('the example file is incomplete on purpose and is rejected', () => {
  const saved = clean();
  try {
    loadEnv(path.join(__dirname, '.env.example'));
    const r = readConfig(['server']);
    assert.equal(r.ok, false);
    assert.ok(r.problems.some(p => p.startsWith('FIREBASE_API_KEY')));
    assert.ok(r.problems.some(p => p.includes('GOOGLE_APPLICATION_CREDENTIALS')));
  } finally { restore(saved); }
});

test('a complete .env passes, relative paths resolve, and no value appears in messages', () => {
  const saved = clean(), dir = fixture();
  try {
    const env = path.join(dir, '.env');
    const rel = p => path.relative(__dirname, path.join(dir, p)).split(path.sep).join('/');   // forward slashes, as on Windows
    fs.writeFileSync(env, [
      'FIREBASE_DATABASE_URL=https://demo-escape-default-rtdb.europe-west1.firebasedatabase.app',
      'FIREBASE_API_KEY=SECRET-API-KEY-VALUE',
      'ADMIN_ORIGIN=https://escape.example.org',
      'GOOGLE_APPLICATION_CREDENTIALS=' + rel('sa.json'),
      'TLS_CERT=' + rel('cert.pem'), 'TLS_KEY=' + path.join(dir, 'key.pem'), 'PORT=8443'].join('\n'));
    assert.equal(loadEnv(env), true);
    const r = readConfig(['server']);
    assert.deepEqual(r.problems, []);
    assert.equal(r.config.port, 8443);
    assert.equal(r.config.tlsCert, path.join(dir, 'cert.pem'));
    assert.ok(path.isAbsolute(process.env.GOOGLE_APPLICATION_CREDENTIALS));

    process.env.FIREBASE_DATABASE_URL = 'https://other-project-default-rtdb.firebaseio.com';
    process.env.ADMIN_ORIGIN = 'https://escape.example.org/';
    process.env.FIREBASE_AUTH_EMULATOR_HOST = '127.0.0.1:9099';
    const bad = readConfig(['server']);
    assert.ok(bad.problems.some(p => p.includes('another project')));
    assert.ok(bad.problems.some(p => p.startsWith('ADMIN_ORIGIN')));
    assert.ok(bad.problems.some(p => p.includes('emulator')));
    assert.ok(!bad.problems.join(' ').includes('SECRET-API-KEY-VALUE'));
  } finally { restore(saved); fs.rmSync(dir, {recursive: true, force: true}); }
});

test('real environment variables win over backend/.env', () => {
  const saved = clean(), dir = fixture();
  try {
    const env = path.join(dir, '.env');
    fs.writeFileSync(env, 'PORT=1111\nFIREBASE_API_KEY=from-file\n');
    process.env.PORT = '2222';
    loadEnv(env);
    assert.equal(process.env.PORT, '2222');
    assert.equal(process.env.FIREBASE_API_KEY, 'from-file');
  } finally { restore(saved); fs.rmSync(dir, {recursive: true, force: true}); }
});

test('bootstrap needs only the database and credentials', () => {
  const saved = clean(), dir = fixture();
  try {
    process.env.FIREBASE_DATABASE_URL = 'https://demo-escape-default-rtdb.europe-west1.firebasedatabase.app';
    process.env.GOOGLE_APPLICATION_CREDENTIALS = path.join(dir, 'sa.json');
    assert.deepEqual(readConfig(['bootstrap']).problems, []);
    assert.equal(readConfig(['server']).ok, false);
  } finally { restore(saved); fs.rmSync(dir, {recursive: true, force: true}); }
});
