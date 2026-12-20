'use strict';
// Gateway configuration: environment variables, optionally from backend/.env.
// Values are never printed. Relative paths are resolved against this folder,
// so the same .env works on Windows and macOS. Run `npm run check` to verify.
const fs = require('node:fs');
const path = require('node:path');

const DIR = __dirname;
const PLACEHOLDER = /^(|YOUR_.*|.*\.example|changeme|<.*>)$/i;

// Values from the real environment win over .env (Node >= 22: process.loadEnvFile).
function loadEnv(file = path.join(DIR, '.env')) {
  if (!fs.existsSync(file)) return false;
  const before = {...process.env};
  process.loadEnvFile(file);
  for (const [k, v] of Object.entries(before)) process.env[k] = v;
  return true;
}

function resolvePath(p) { return p ? (path.isAbsolute(p) ? p : path.resolve(DIR, p)) : p; }

// Returns {ok, problems[], config}. `need` lists what the caller uses.
function readConfig(need = ['server']) {
  const env = process.env, problems = [];
  const has = k => env[k] !== undefined && !PLACEHOLDER.test(String(env[k]).trim());
  const url = env.FIREBASE_DATABASE_URL;
  if (!has('FIREBASE_DATABASE_URL')) problems.push('FIREBASE_DATABASE_URL is missing (Firebase console > Realtime Database, the https://... address).');
  else if (!/^https:\/\/[a-z0-9-]+(-default-rtdb)?(\.[a-z0-9-]+)*\.(firebaseio\.com|firebasedatabase\.app)\/?$/.test(url))
    problems.push('FIREBASE_DATABASE_URL does not look like a Realtime Database address (https://<project>-default-rtdb.<region>.firebasedatabase.app).');
  if (env.FIREBASE_AUTH_EMULATOR_HOST || env.FIREBASE_DATABASE_EMULATOR_HOST)
    problems.push('An emulator variable (FIREBASE_*_EMULATOR_HOST) is set: unset it for the real gateway.');

  // firebase-admin "application default credentials": a service-account file
  // (GOOGLE_APPLICATION_CREDENTIALS) or `gcloud auth application-default login`.
  const cred = resolvePath(env.GOOGLE_APPLICATION_CREDENTIALS);
  if (cred) {
    process.env.GOOGLE_APPLICATION_CREDENTIALS = cred;
    if (!fs.existsSync(cred)) problems.push('GOOGLE_APPLICATION_CREDENTIALS points to a file that does not exist on this computer.');
    else {
      try {
        const j = JSON.parse(fs.readFileSync(cred, 'utf8'));
        if (!['service_account', 'authorized_user'].includes(j.type)) problems.push('GOOGLE_APPLICATION_CREDENTIALS is not a service-account key file.');
        else if (j.type === 'service_account' && url && j.project_id && !url.includes(j.project_id))
          problems.push('The service-account key belongs to project "' + j.project_id + '", but FIREBASE_DATABASE_URL is another project.');
      } catch { problems.push('GOOGLE_APPLICATION_CREDENTIALS is not valid JSON.'); }
    }
  } else {
    const home = process.env.APPDATA ? path.join(process.env.APPDATA, 'gcloud') : path.join(require('node:os').homedir(), '.config', 'gcloud');
    if (!fs.existsSync(path.join(home, 'application_default_credentials.json')))
      problems.push('No Google credentials: set GOOGLE_APPLICATION_CREDENTIALS to the service-account key file (kept OUTSIDE the repository), or run `gcloud auth application-default login`.');
  }

  if (need.includes('server')) {
    if (!has('FIREBASE_API_KEY')) problems.push('FIREBASE_API_KEY is missing (Firebase console > Project settings > Web API key).');
    if (!has('ADMIN_ORIGIN') || !/^https:\/\/[^/]+$/.test(env.ADMIN_ORIGIN || ''))
      problems.push('ADMIN_ORIGIN must be the gateway address, like https://escape.example.org (no path, no trailing slash).');
    for (const k of ['TLS_CERT', 'TLS_KEY']) {
      if (!has(k)) problems.push(k + ' is missing (path to the HTTPS certificate / private key files).');
      else if (!fs.existsSync(resolvePath(env[k]))) problems.push(k + ' points to a file that does not exist on this computer.');
    }
    if (env.PORT && !(Number.isInteger(Number(env.PORT)) && Number(env.PORT) > 0 && Number(env.PORT) < 65536))
      problems.push('PORT must be a number between 1 and 65535.');
  }
  const [major] = process.versions.node.split('.').map(Number);
  if (major < 22) problems.push('Node.js ' + process.versions.node + ' is too old: install Node.js 22 LTS or newer.');
  return {
    ok: !problems.length, problems,
    config: {databaseURL: url, apiKey: env.FIREBASE_API_KEY, origin: env.ADMIN_ORIGIN,
      tlsCert: resolvePath(env.TLS_CERT), tlsKey: resolvePath(env.TLS_KEY), port: Number(env.PORT || 443)}
  };
}

function requireConfig(need) {
  const r = readConfig(need);
  if (!r.ok) {
    console.error('Gateway configuration is incomplete:\n  - ' + r.problems.join('\n  - ') +
      '\nSee Documentation/setup.md. Copy backend/.env.example to backend/.env and fill it in.');
    process.exit(1);
  }
  return r.config;
}

if (require.main === module) {                  // npm run check
  const found = loadEnv();
  const r = readConfig(process.argv.includes('--bootstrap') ? ['bootstrap'] : ['server']);
  console.log(found ? 'Read backend/.env' : 'No backend/.env (using environment variables only)');
  if (r.ok) console.log('OK: gateway configuration complete (values not shown).');
  else { console.log('Problems:\n  - ' + r.problems.join('\n  - ')); process.exitCode = 1; }
}
module.exports = {loadEnv, readConfig, requireConfig};
