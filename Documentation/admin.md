# Managed Escape Box

> **How this fits the current code (merged 22 Dec 2026).** This is Nour's managed-console design: the `gateway/` server and the console's `MANAGED_BOX` build (`card_registration.h`, `gateway_channel.h`, `Website/registration.js`). It is kept alongside the default build, which is unchanged: `ESCAPE_CLOUD` (website on Firebase Hosting, see [website_hosting.md](website_hosting.md)) or `ESCAPE_GATEWAY` with the `backend/` server ([admin_management.md](admin_management.md)). Card registration, roles and Wi-Fi changes exist there too. Nour's Wi-Fi connect retries (`WIFI_CONNECT_TRIES` in `wifi_manager.h`) are part of every build. Her rules file was not merged: `Documentation/firebase_rules.json` stays the cloud rules. `gateway/` tests: `cd gateway && npm ci && npm test`.


This guide supersedes the PIN, direct browser WS, BOOT bypass and HTTP settings instructions for EscapeBoxConsole. Test sketches and the browser simulator are isolated development tools. Do not deploy the old binary or test sketches on the managed network.

## Access

| Operation | Admin | Facilitator | Player |
|---|---|---|---|
| Profile and results | All | Self and assigned players | Self |
| Live state | All | Assigned players | Self |
| Rename player | Yes | Assigned only with edit enabled | No |
| Start, pause, resume, reset | Yes | Assigned only with sessions enabled | No |
| Accounts, assignments, roles, permission flags, cards | Yes | No | No |
| Difficulty, base time, Wi-Fi, touch pairing, delete result | Yes | No | No |

Both facilitator flags start off. Changing a role clears card and assignment links and resets permissions. Deactivation blocks new access and retains history. Account deletion retains results, including recorded names. History deletion is a separate confirmation. Card IDs identify players for gameplay only. Neither a UID nor a card is an admin login. New games use a stable random player ID. Old results keyed by NFC UID stay visible to admins. Never infer their ownership from a reused card.

## Initial deployment

1. Back up Auth and Realtime Database. Drain existing result uploads before upgrading. Use a staging project first. Enable Email/Password, configure the password reset email and authorized domains. Create a verified human administrator and a separate dedicated device account. Record both Auth UIDs. Give the device no human role. Rotate any previously shared credentials. Use a private network and allow only the gateway host to connect to the console port.
2. Install Node 22 or 24 on one trusted host. Run `npm ci --prefix gateway`. Use one gateway process per database and one console. The process serializes mutations and holds session state in memory. Multiple writers, load-balanced instances and external role edits are unsupported. Supply Application Default Credentials with Firebase Auth user management and RTDB access on the host only. Keep key files outside the checkout and web root.
3. Set gateway environment variables `DATABASE_URL` (full RTDB HTTPS URL), `DEVICE_UID`, `FIREBASE_API_KEY` (project Web API key), `ORIGIN` (exact public HTTPS origin without trailing slash), `CONSOLE_WS` (private ws://host/ws), and optionally `PORT` (default 8080). Reserve the console address or provide stable DNS on every target network. Synchronize clocks. Never log cookies, Authorization, request bodies, bridge values, tokens, passwords or pairing codes.
4. Publish the [complete merged rules](firebase_rules.json) in Realtime Database Rules. Run `node gateway/server.js bootstrap <verified-human-uid>` once, replacing the placeholder. The transaction refuses an existing management tree. It seeds the first admin, device binding, sequence and audit entry. It leaves sessions intact. Start with `npm start --prefix gateway`. Proxy HTTPS and WSS /ws to the loopback listener. Preserve Origin, cookies and WebSocket upgrade headers. Enforce TLS, HSTS, login rate limits, body and connection limits at the proxy. Keep the listener private.
5. Provision the initial 2.4 GHz network and dedicated device Firebase sign-in in the ignored ESP32/secrets_local.h using the example. No Admin SDK credential, human password or role belongs on the device. Protect flash and NVS with device encryption and secure boot before production. Run `python tools/build_website.py` from the root to synchronize sketch headers. Build ESP32/EscapeBoxConsole with the existing libraries, ArduinoJson 7, ESP32Async ESPAsyncWebServer with Basic auth and binary WS support, Arduino ESP32 with mbedTLS GCM, and the Huge APP partition. Flash the newly built sketch once. Confirm Wi-Fi, NTP, Firebase and gateway connectivity.
6. Open /settings.html on the HTTPS origin. Sign in, choose Create player, enter email and display name, then confirm. The recipient sets a password through Firebase email. Send password reset resends it. Before promotion to Admin, the recipient must sign in and have verified email. They can use People, their own profile, then Verify my email. Use People to rename, change roles, enable facilitator permissions, assign players and register the uppercase hexadecimal UID shown on an unknown scan. Card accepts 4, 7 or 10 bytes without separators. Replacing and revoking use separate confirmations. Use Next to see additional actions.
7. For touch administration choose Touchscreen code on the web, confirm, hold the idle or ended display for three seconds, calibrate if prompted, and enter the eight digits within 60 seconds. Five attempts maximum. The code is single use. Touch access lasts at most two minutes, with a 30-second local idle timeout. Lock exits. Wi-Fi requests reuse the existing connection manager. Check actual reconnection before leaving the original network. The panel reports a request, not a successful association. Keep the original network recoverable if connectivity fails. There is no offline PIN override.
8. Set base time between 30 and 3600 seconds. Difficulty divides this by 1, 2 or 3, rounded down, on the next card scan. Routine changes use the panels without rebuilding. Use the dashboard link for live controls. Sign out on shared browsers. Web sessions expire after 45 minutes or earlier on Auth rejection.

## Add Player by NFC

1. Deploy the updated gateway and Website together. Synchronize the sketch headers, build and flash EscapeBoxConsole once. Keep the existing PN532 wiring, ILI9341 pins and Firebase rules. Use an idle console with the gateway and Firebase online.
2. Sign in as Admin at /settings.html and expand Add Player. Enter 1?23 printable ASCII characters for Player Name. Select Starting Level 1?3 and Session Mode. Start on scan reserves a game on the next tap. Wait for operator identifies the player and waits for the existing START command. Both modes retain the movement maze. Starting Level overrides global difficulty for this profile. Base time is still shared.
3. Choose Scan Card. The screen should say ?Please scan your card?. Present one 4-, 7- or 10-byte UID to the PN532 within 30 seconds. Remove it when the UID appears on the website. Save Player within 60 seconds. Wait for confirmation of both Firebase and console storage. The gateway ignores browser-supplied UIDs and accepts only the scan associated with this connection.
4. Check management/users/{id} for cardOnly, name, card, startingLevel, sessionMode, version, active and role. This is a gameplay profile without an Auth login. Use Create player for email accounts. People supports rename, facilitator assignment, card changes, deactivation and deletion. An inactive account still reserves its card until revoked.
5. Verify the matching management/cardSync/{id} job disappears after the ESP32 reads back the profile in the players NVS namespace and acknowledges the revision. If Firebase succeeded but local storage failed, check free NVS space and reconnect the console while idle. The gateway retries pending jobs, including removal after deactivation, deletion or revocation. Never register again on an ambiguous save. Check People first. Cached profiles cannot authorize offline access.
6. Tap the card again. Verify level, player name, timer and session start. Finish or reset, then repeat in the other mode. Reboot and repeat. Attempt the same UID on a new profile, cancel a scan, let a scan expire and disconnect during scanning. Check that no extra profile appears, another browser cannot consume the UID, and the TFT returns to idle. Test a card held on the reader through Save to confirm it needs a fresh presentation.
7. Run npm test --prefix gateway with Node 24 for gateway and simulated encrypted device tests. Compile gateway/card_registration_test.cpp with g++ -std=c++14 and run the executable to exercise the firmware timer and card suppression independently.

## Storage and synchronization

| RTDB path | Contents and access |
|---|---|
| management/users/{id} | Auth uid, id, name, email, role, active, version, optional facilitator ID, card, sessions and edit flags |
| management/device, management/sequence | Dedicated Auth UID and transactional production session counter |
| management/cardSync/{id} | Pending NVS sync revision, server only |
| management/game | seconds, level, version |
| management/audit/{randomId} | at in Unix ms, by stable ID, op and target. Server-only. Command entries record authorization, not physical completion. |
| bridge | Boot-only WS handshake and channel keys, device writes and gateway reads. Restrict backups and console access. |
| grants/{sessionId} | Player ID authorized at START, used for immutable creation and read-back |
| sessions/{S-nnnnnn} | Existing result fields, including playerId, playerName, level, result, durationSec, moves, wallHits, pauses and optional endedAt |
| deletedSessions/{sessionId} | True after explicit deletion. Blocks resurrection. |
| unit_tests/{uid} | Existing per-user test data |

Human clients have no direct production RTDB access. The trusted service checks a revocation-aware Firebase ID token, active profile and scope. The browser uses an HttpOnly Secure SameSite cookie, same-origin JSON and WSS. The private ESP32 WS carries the existing game JSON inside authenticated AES-GCM binary frames with direction and timestamp counters. The clock tolerance is 15 seconds. The boot key is randomized and delivered through Firebase TLS. The console checks expected player and session before running a command. A lost gateway connection requires a fresh scan for START. The simulator remains available with ?sim.

Offline authority is limited to finishing the already authorized game. No new logins, elevated edits or starts are queued. Pending results use a five-record NVS queue with automatic retry and exact read-back. NVS failure falls back to RAM. Conflicting records are retained for investigation and never overwritten. Confirmed deletion wins. A full queue prevents further starts. Test key S-000000 and S-9xxxxx are reserved for the existing Firebase and result test sketches. Sequence gaps after refused or interrupted starts are normal.

Profile versions and one-use menu actions reject stale edits. Refresh before retrying. Auth and RTDB cannot commit atomically together. After a service interruption check both the profile and Auth record, retry invitations or activation, and reconcile orphaned Auth records through trusted operations. A missing or inactive profile denies gateway access. History filtering and directory reads run on the host and currently load whole collections. Plan pagination before large deployments.

## Verification checklist

1. Run `npm test --prefix gateway` and `bash HandUnit/test/run_tests.sh`. Check browser scripts with `node --check Website/script.js` and `node --check Website/settings.js`.
2. In staging, validate rules with signed-out, human and device identities. Deny root reads, profile writes, direct human session access, device role edits and unreserved result writes. Check per-UID test isolation, device bridge publication, granted result creation, read-back, overwrite rejection and tombstones. Verify the old data count and sample records.
3. Try a second bootstrap, then demotion, deactivation and deletion of the only admin. All must fail. Create two players and a facilitator. Test each permission independently, including unassigned profiles and results. Test a second verified admin before removing the first. Check the audit after each write.
4. Open two browser sessions. Change an assignment in one and submit a stale action in the other. Expect denial. Replay a confirmation and try a wrong Origin, missing cookie, revoked token, fabricated admin command and direct plaintext WS. Verify denial and no data changes. Check logout and expiration.
5. On hardware test calibration, wrong and expired codes, one-use pairing, keyboard masking, pagination, confirmation cancellation and auto-lock. Scan an unknown UID, register it, try duplicate assignment, replace and revoke it. Confirm the old card fails and old results keep their original owner.
6. Run START, PAUSE, RESUME, physical confirmation and RESET with assigned and unassigned accounts. Verify level timing and results. Disconnect during play, finish, reboot and reconnect. Check exactly one matching result. Interrupt acknowledgment after commit, then test replay and deletion while pending. Check NVS capacity, heap, touch responsiveness and reconnection timing.
7. Test both Wi-Fi panels with a wrong password and then another reachable network. Confirm fallback or reconnection, restored WSS, and absence of credentials in serial output, logs and static assets. Test history filters, cancel deletion, then confirm deletion of a disposable result and verify the audit and tombstone.
