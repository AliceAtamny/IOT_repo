# Player management

## One-time installation

Player management goes through the HTTPS gateway with an account. There is no admin PIN. Roles, step-up and the audit log are described in [admin_management.md](admin_management.md).

1. Publish [firebase_rules.json](firebase_rules.json). Only the gateway writes `/playerDirectory`; consoles read it. Test against a staging project first.
2. Provision and register the console ([admin_management.md](admin_management.md) §6).
3. Run `python3 tools/build_website.py` from the repository root. Compile and upload EscapeBoxConsole with the Minimal SPIFFS partition scheme. Keep NVS intact.
4. Connect the PN532 as used by EscapeBoxConsole (I²C SDA 25, SCL 26). Use the Seeed Studio PN532 library and the pin assignments in console_pins.h. Verify wiring before powering the system.
5. Sign in at `https://<gateway>/settings.html` and open Players. On the console, hold the display for three seconds, sign in and select Players. New players and deletions need an admin; a facilitator with the `players` permission can edit, disable, enable, revoke and replace cards of assigned players.

## Operation

**Website on Firebase Hosting:** a facilitator or admin can also add a player from the dashboard after an unregistered chip is tapped; see [website_hosting.md](website_hosting.md). The rest of this section describes the gateway build.

Reset to IDLE before managing players. Choose New player, enter a name, scan an unassigned card and confirm. On the web press Scan card first. The touchscreen begins scanning after name entry. Use 1–18 ASCII characters including a letter or digit. Spaces, periods, underscores, apostrophes and hyphens are supported. Scans expire after 45 seconds. No UID field is accepted for assignment. Serial test inputs never enroll cards.

Select a player by name and ID. On the touchscreen use Prev and Next. Edit the name, change the timer preset or scan a replacement, then confirm. Revoke removes the mapping for the selected player, even if the card was lost. Deactivation preserves its reservation. Delete removes the profile and mapping, leaving sessions intact. Previously removed cards can be explicitly enrolled again. Registration and edits require no further firmware upload.

## Login on the console: chip or username and password

Before a game the console asks **Chip** or **Password**. Holding a known chip near the reader also works directly on that screen. *Password* opens the on-screen keyboard for the username, then the password. The gateway checks them (touch operation `playerLogin`), so this needs the gateway; offline, use the chip. After an error the console goes back to the Chip / Password screen: every message stays 5 seconds. *Back* (with an arrow) on the username, password and chip screens also returns there. An unknown chip does the same 5 seconds after it leaves the reader. After a password login chips are ignored until *Change player* or Reset.

The **username** is the player's name in `/playerDirectory` (upper/lower case ignored) or the email of the player's account. The console looks the name up in its own copy of the directory right after it is typed: an unknown name never reaches the password page. If two players share a name, use the email.

| Answer | Code | Screen |
|---|---|---|
| No such player (also for staff accounts) | `UNKNOWN_PLAYER` | Player not found |
| Player exists, password wrong | `WRONG_PASSWORD` | Wrong password |
| Player exists without an account | `NO_LOGIN` | No password yet |
| Name shared by several players | `NAME_NOT_UNIQUE` | Name used twice |
| Profile or account inactive | `PLAYER_INACTIVE` | Player not active |

**Website on Firebase Hosting (no gateway, `ESCAPE_CLOUD`):** the same screens. The password is the one entered in *New chip scanned* when the player was added, and the username is the name only (no email). The console reads the salted hash in `/playerLogins/<id>` and compares it itself (`ESP32/player_password.h`), so this needs the internet. Five wrong passwords in a row lock password login for a minute. The rest of this section is about the gateway.

To add a player without a chip: *Players* → New player → name → **Create without card**. Then *Users* → new account with role Player linked to that profile, and *Send password link*. Until the player sets a password through that link, every password is wrong. The login only identifies the player: it opens no session and grants no rights. Attempts are limited (30 per minute per console, 8 per account in 5 minutes) and audited as `player.login.ok` / `player.login.fail`. The console names the reason on purpose, so someone standing at it can learn which player names exist.

## Data and consistency

The console stores up to 16 profiles in a single versioned NVS blob (players/v1). The limit bounds RAM and flash write size. A single Firebase PUT replaces the complete directory atomically. An empty directory has a revision only.

```json
{
  "playerDirectory": {
    "revision": 1,
    "profiles": {
      "P-1234567890ABCDEF1234": { "name": "Dana", "active": true, "difficulty": 1 }
    },
    "cards": { "04A1B2C3": "P-1234567890ABCDEF1234" }
  }
}
```

IDs contain 80 random bits. Names need not be unique. Each assigned card is one key and the console enforces at most one card per profile. Difficulty 1, 2 and 3 allow 300, 240 and 180 seconds respectively on the same maze. Session records keep the permanent ID, name at play time and level. Legacy sessions recorded with UID-based IDs remain unchanged. No historical ownership is inferred from a reused card.

The existing WebSocket state and events report identification, name and timer. Directory changes are `POST /api/action` operations on the gateway (`players`, `create`, `save`, `enable`, `disable`, `revoke`, `delete`, `scan`, `scanStatus`, `cancelScan`). Commands carry the editor's directory version and a scan token when needed. The loop applies edits and publishes a ticket result. Reload after a missed response. Changes invalidate idle identification. Active sessions retain their original identity and timer.

The console checks the directory roughly every 30 seconds when idle and retries failures after 10 seconds using the shared Firebase client. The last copy it read stays in NVS, so cancelled cards stay rejected offline and after a reboot. A console cannot know about revocations made while it was offline until it synchronizes. The gateway is the only writer: every change advances `revision` by one, and the console ignores a cloud copy with a lower revision than its own. A copy left from an older firmware with local edits (`dirty` or `conflict` in NVS) blocks identification and is saved under `legacy` in NVS; the next cloud copy with the same or a higher revision replaces it. There is no manual Keep local / Keep cloud choice. Session history is separate.

## Verification

Run the native test from the repository root with ArduinoJson 7 installed.

```sh
g++ -std=c++17 -Wall -Wextra -I"$HOME/Documents/Arduino/libraries/ArduinoJson/src" "Unit Tests/player_store_test.cpp" -o /tmp/player-store-test
/tmp/player-store-test
node --check Website/settings.js
node --check Website/script.js
```

For a physical acceptance test use two spare cards and a staging database.

1. Verify that no session, a player account and a facilitator without `players` are refused (403) for every change. Check that BOOT only opens the sign-in screen.
2. Register A from the browser. Verify an expired scan cannot be confirmed. Try the same card for B and check rejection, then register B on the touchscreen with a second card.
3. Start and end a session for A. Record the session ID and player ID. Reset, rename A and change difficulty. Verify the new timer and unchanged ID on the dashboard. Check the previous Firebase record still contains the previous name.
4. Deactivate B. Verify its card cannot identify or be assigned to A. Revoke B's card and scan it as A's replacement. Verify A's original card no longer works.
5. Disconnect Wi-Fi, restart and identify A offline. Revoke A's new card from the touchscreen and restart offline. Check both cards are rejected. Reconnect and verify mappings and revision in Firebase. Delete a profile and verify previous sessions remain.
6. Edit from two browser tabs and verify a stale edit is rejected ("Changed elsewhere").
7. Test rules with unauthenticated and unrelated accounts, stale revisions, malformed IDs, invalid levels and dangling card references. Verify normal session uploads, pause/resume, resets and Wi-Fi setup still work.
