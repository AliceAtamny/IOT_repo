# The website on Firebase Hosting (always on)

**Group 6 · IoT Escape Box.** The website runs on Firebase Hosting at
`https://<project>.web.app`. It works whenever the console is on and has
internet: no laptop and no gateway. This is the default build (`ESCAPE_CLOUD`).

## Who can do what

| | Facilitator (shared password) | Admin (Admin button + admin password) |
|---|---|---|
| Live dashboard: Start, Pause, Resume | yes | yes |
| Reset (always asks to confirm) | yes | yes |
| Game history and statistics | yes | yes |
| Add the player of an unregistered chip (dashboard) | yes | yes |
| Players: new player + card, edit, disable, revoke, delete | – | yes |
| Game timers | – | yes |
| Console Wi-Fi | – | yes |
| Delete a history game | – | yes |
| Audit log, password links | – | yes |

- **Sign-in page** (`/settings.html`): enter the facilitator password and select
  *Facilitator sign-in*, or the admin password and *Admin*.
- **Switch to admin**: a facilitator page has a *Switch to admin* button that asks
  for the admin password. Admin mode stays on in that browser until *Sign out*.
- **Who enforces it:** the Firebase rules (`firebase_rules.json`). The page only
  hides what a role cannot do; the rules refuse it even if someone edits the page.
  The console checks every command again.
- Every action is in the audit log with the account that did it. With one shared
  facilitator account, the log shows "Facilitator", not which person.

**New player from an unregistered chip:** before a game, the player taps a chip
that has no player. The console shows *New chip · Ask the facilitator to add
you* and nothing can be entered there. On the dashboard, *New chip scanned*
opens for every signed-in facilitator and admin: enter a name and a password (4
to 32 characters), choose the difficulty and select *Add player*. Names must be
different, because the name is the username. When the page says so, the player
taps the chip again to play. The scan is valid for 5 minutes; tapping the chip
again renews it. The rules let a facilitator add only a new player with the chip
the console just read, never change or delete an existing one. A chip of a
disabled player is not offered: an admin enables that player in *Account &
settings → Players*.

**Player sign-in on the console:** the screen asks *Chip* or *Password*. The
username is the player's name (upper and lower case do not matter); the password
is the one entered when the player was added. Players added in another way have
no password and use the chip. Five wrong passwords in a row lock password login
for a minute. The password is never stored: `/playerLogins/<id>` holds a salted
PBKDF2-SHA256 hash that only the console can read. Checking it needs the
internet; offline, use the chip. A forgotten password cannot be shown or changed
yet: the player uses the chip, or an admin deletes and re-adds the player.

## Difficulty (levels 1–3)

On the dashboard, the facilitator picks **Easy** (7×7 maze, 10 min), **Medium**
(9×9, 8 min) or **Hard** (11×11, 6 min) under *Controls* before pressing Start.
The console then makes a new random maze that can always be solved, shows the
level on its screen, and sends the maze to every open dashboard. The picker is
locked from Start until Reset; the console also refuses a `LEVEL` command
during a game. Each saved session keeps its `level` and `mazeSize`.
A player's profile difficulty is the default level when they log in, unless the
facilitator already picked one. The minutes are the admin's game timers
(*Game settings*, defaults 600 / 480 / 360 s): if the database still holds the
old 300 / 240 / 180, change them there.

## How the console and the website talk

```
Browser ──push──▶ /console/inbox/<id>   (rules: signed-in staff, stamped with uid, role, server time)
Console ──reads, deletes, answers──▶ /console/outbox/<id>  ──▶ that browser
Console ──every change / 5 s──▶ /console/state             ──▶ every signed-in page
```

Commands older than 30 s are refused, so nothing queued while the console was
off runs later. Without internet the console switches to offline mode after
30 s ([offline_mode.md](offline_mode.md)).

## One-time setup

You need Node.js 22, Java 11+ (only for the rules test), and access to the
Firebase project.

1. **Accounts.** Firebase console → Authentication → Users → *Add user*, three times:
   - the admin (an email you read, and the admin password),
   - the facilitator (the shared facilitator password),
   - the console's device account (password of 16+ characters).
2. **Roles and site settings.** With the service-account key set up as in
   [setup.md](setup.md) §6:
   ```
   cd backend
   npm ci
   npm run cloud-setup -- ADMIN_EMAIL FACILITATOR_EMAIL DEVICE_EMAIL
   ```
   This writes the two roles, registers the console and creates
   `Website/site_config.js` (the two emails, never passwords; git-ignored).
3. **Test the rules** (recommended, needs Java):
   ```
   cd backend
   npx -y firebase-tools@13 emulators:exec --only database --project demo-escape "node --test test-rules-cloud.js"
   ```
4. **Deploy** from the repository root:
   ```
   npx -y firebase-tools@13 login
   npx -y firebase-tools@13 use --add          # choose your project
   npx -y firebase-tools@13 deploy --only hosting,database
   ```
   It prints the address, for example `https://escape-box-6.web.app`.
5. **Console.** In `ESP32/secrets_local.h` set `SITE_URL` to that address.
   Run `python3 tools/build_website.py`, upload `EscapeBoxConsole`, and provision
   it over USB with the device account (`tools/provision_device.py`). The bottom
   line of the screen shows *Website online* once it is connected.

Deploy again (step 4) after changing anything in `Website/` or the rules.

## Tests

| Command | What it checks |
|---|---|
| `node --test tools/test_cloud.js` | the real pages and `Website/cloud.js` with an in-memory Firebase and a simulated console: sign-in, Admin switch, every admin operation, live control, stale commands, audit |
| `cd backend && node --test test-rules-cloud.js` (inside the emulator, step 3) | the rules: strangers, facilitator, admin and console, path by path |
| `cd backend && npm test` | gateway mode, kept as an alternative |

The simulated console follows `ESP32/cloud_commands.h` but is not the firmware.
On the hardware, check: a command from the website moves the game within about
1 s; Reset asks to confirm; a facilitator sees no Players, Wi-Fi or Audit pages;
unplugging the router puts the console in offline mode after 30 s.

## Gateway mode (optional)

The laptop gateway (`backend/`, [admin_management.md](admin_management.md)) still
works: build the console with `#define ESCAPE_GATEWAY 1` instead of
`ESCAPE_CLOUD` and publish `firebase_rules_gateway.json`. It offers personal
accounts, per-facilitator player assignments and the touchscreen admin pages,
but only while the gateway runs.
