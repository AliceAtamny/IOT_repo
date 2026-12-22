# Administration and access control

**Group 6 · IoT Escape Box** · how accounts, roles and the console are protected.
> **The default is now the website on Firebase Hosting** ([website_hosting.md](website_hosting.md)):
> always on, a shared facilitator password and an Admin button. This document
> describes the alternative gateway build (`ESCAPE_GATEWAY`, laptop gateway),
> with personal accounts and per-facilitator assignments.

This is the reference for the gateway build (`ESCAPE_GATEWAY`). Older documents that mention an admin PIN or
`X-Admin-Pin` describe a design that no longer exists.

## 1. How the parts trust each other

| Link | Protection |
|---|---|
| Browser → gateway (`https://<gateway>`) | HTTPS. Session in an HttpOnly, `SameSite=Strict` cookie. Every request re-checks the Firebase token (with revocation), the account in `/access/users` and its `epoch`. |
| Touchscreen → gateway | The email and password typed on the console go over the console's TLS connection. The gateway holds the session; the console never holds a role. |
| Gateway → console | Outbound TLS from the console to `/device`, pinned to `ADMIN_CA_PEM`. Each command carries `role`, `actor` and `scope`; the console checks them again (`admin_auth.h`, `gateway_commands.h`). |
| Gateway → Firebase | `firebase-admin` (service account). All human reads and writes go this way. |
| Console → Firebase | Its own device account (USB provisioning). The rules accept it only if `devices/<uid>/active` is `true`, it is not a human account, and session IDs start with its registered prefix. |
| Offline | Access point + 6-digit code, both shown only on the console screen after holding BOOT 3 s ([offline_mode.md](offline_mode.md)). |

The console has **no open listener** in normal operation. A build without
`ESCAPE_GATEWAY` stops with `#error`, and `tools/check_setup.py` fails on it.

## 2. Roles and permissions

| Capability | Admin | Facilitator | Player |
|---|---|---|---|
| Watch the live game | all | `sessions`, assigned players | – |
| Start, Pause, Resume | all | `sessions`, assigned player identified | – |
| Reset | any state | `sessions`; any player when the console is IDLE or ENDED, otherwise assigned player only | – |
| Player list | all | assigned (`players` or `sessions`) | own profile |
| New player + card | yes | – | – |
| Rename, level, replace card, enable, disable, revoke | yes | `players`, assigned | – |
| Delete player profile | yes | – | – |
| Accounts and roles | yes (last active admin protected) | – | – |
| Game timers | yes | – | – |
| Console Wi-Fi | yes | – | – |
| History and statistics | all | `sessions`, assigned | own games |
| Delete a history session | yes | – | – |
| Audit log | yes | – | – |

Enforced in `backend/actions.js`, `backend/domain.js` and `backend/security.js`,
and again on the console for commands, card scans and Wi-Fi.

## 3. Confirmation and re-authentication

- Every change needs `confirm:true` (the page shows a confirmation first), including
  account creation. Only a new player profile is confirmed by its card scan.
- **Step-up:** creating, changing or deleting accounts, deleting history, and
  changing the console's Wi-Fi need the admin's password entered in the last
  5 minutes. The page asks for it and retries once. On the touchscreen, sign in again.
- Admin sessions end after **15 minutes without activity** (and at most 45 minutes).
  An open live dashboard counts as activity.
- Reset over the WebSocket needs `confirm:true`, also in offline mode.

## 4. Audit log (`/audit`)

Recorded, with `source` (`web`, `touch`, `offline`, `device`):

| Event | Status |
|---|---|
| `login.ok`, `login.fail`, `logout`, `reauth.ok`, `reauth.fail`, `reset.request` | applied / denied / requested |
| Every account, profile, timer, history and Wi-Fi change | requested → applied / failed |
| Game commands (START, PAUSE, RESUME, RESET, SET_TIME) | requested → applied / denied (+ the console's reason) |
| `device.connect`, `device.disconnect`, `device.install_conflict` | applied / denied |
| `offline.code_ok`, `offline.code_wrong`, `offline.locked`, `offline.command`, `offline.wifi` | uploaded when the console is back online; `eventAt` = when it happened (if the console had the time) |

Entries never hold an email, a password or a card number: a failed sign-in shows
a 16-character tag of the email instead. Admins page through the log in
*Account & settings → Audit log*. Entries older than **180 days** are deleted
by the gateway once a day.

## 5. Initial setup (once per Firebase project)

1. Firebase console → Authentication: create the first admin's account and the
   console's device account (password 16+ characters). Note both UIDs.
2. Publish `Documentation/firebase_rules.json` (Realtime Database → Rules).
   Test it first in the emulator: see `backend/test-domain.js`.
3. On the gateway computer: `cd backend`, `npm ci`, then
   `npm run bootstrap -- <ADMIN_UID> <DEVICE_UID> "Admin name"`. It refuses to run
   on a database that already has accounts. Running it again with the same UIDs
   does nothing.
4. Provision the console over USB (section 6), start the gateway (`npm start`),
   and sign in at `https://<gateway>/settings.html` with *Set or reset password*.
5. Create the other accounts in *Users*, then send each one a password link.

**Locked out of every admin account?** The gateway never lets the last active
admin be removed, so this only happens if passwords are lost. Use *Set or reset
password*. If the account itself is gone, a person with the service account edits
`/access/users/<uid>` (`role:"admin"`, `active:true`) in the Firebase console.

## 6. Consoles

- **First setup:** `python3 tools/provision_device.py <PORT>`. Writes the device
  account and a recovery Wi-Fi network into the board's flash. A provisioned
  board refuses a second enrollment.
- **Register the board:** an admin adds `devices/<device UID>/active = true` in
  the database (the bootstrap does this for the first console).
- **Session-ID prefix:** when the console connects, the gateway records its
  install ID (`S-<install>-`) under `devices/<uid>/prefix` and in
  `installOwners`. Firebase then accepts results only under that prefix (or the
  previous one, after a session-ID conflict). Two consoles can never claim the
  same prefix. Results queued before the first gateway connection wait until it.
- **Flash erased / board replaced:** provision again. If the gateway logs
  `device.install_conflict`, delete that install's entry in `installOwners`
  after checking that the old console is gone.
- **Old IDs (`S-000123`):** only accepted from a console with
  `devices/<uid>/legacy = true`. Leave it unset for new consoles.
- **Retire a console:** set `devices/<uid>/active` to `false` and disable its
  Auth account. The gateway drops it within 10 s.

## 7. Moving the box to another network

The console's Wi-Fi is normally changed by an admin in *Account & settings →
Wi-Fi* (password confirmation required). When the gateway cannot be
reached (new site), use one of:

1. **USB (preferred):** `python3 tools/provision_device.py <PORT> --update-wifi`.
   Asks for the board's device password, then the new network. Only between games;
   3 wrong passwords lock it for a minute.
2. **Offline dashboard:** hold BOOT 3 s, join `EscapeBox-Offline`, open
   `http://192.168.4.1/`, enter the code, then *Console Wi-Fi*. Only between games.
   Logged and uploaded to the audit log later.

In both cases the console tries the new network and keeps the old one if it fails.

## 8. Secrets

`ESP32/secrets_local.h`, `backend/.env`, service-account keys and `.pem` files are
git-ignored. Enable the pre-commit check once per clone:

```
git config core.hooksPath tools/git-hooks
```

It refuses commits with stale sketch-folder copies or a secrets file. If a
secret was ever committed, change it at its source (Firebase account password,
Wi-Fi password, service-account key) before anything else.

## 9. Testing without hardware

- `cd backend && npm test` runs `test-e2e.js`: the real HTTPS/WSS gateway, a
  simulated console on `/device` (`backend/console-simulator.js`) and in-memory
  Firebase doubles. It signs in as admin, facilitator and player and checks
  accounts, player creation with a card scan, live control, Wi-Fi, history,
  the touchscreen, the audit log and the timeouts. No Firebase project or
  hardware is used. It needs `openssl` for a throw-away certificate.
- Against your real gateway (still no hardware): `cd backend && node console-simulator.js`.
  It signs in with the **device** account (typed hidden) and acts as the console.
  Type `card <UID>` to tap a card, `end success`, `status`, `quit`. The simulator
  follows the console's protocol and checks; it is not the firmware, so the
  hardware tests in [offline_mode.md](offline_mode.md) and
  [wifi_configuration.md](wifi_configuration.md) are still needed.
