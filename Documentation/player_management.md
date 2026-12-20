# Player management

## One-time installation

1. Check that the Firebase Authentication UID in [firebase_rules.json](firebase_rules.json) matches the console account. Merge the playerDirectory branch into the deployed Realtime Database rules, preserving any unrelated deployed rules. Test against a staging project first.
2. Configure the existing local secrets and change the default admin PIN. Use a trusted network. The console's existing HTTP server sends the PIN in the X-Admin-Pin header without transport encryption. Do not expose port 80 to the internet.
3. Run `python3 tools/build_website.py` from the repository root. Compile and upload EscapeBoxConsole with the Minimal SPIFFS partition scheme. Keep NVS intact. See [Wi-Fi setup](wifi_configuration.md).
4. Connect the PN532 as used by EscapeBoxConsole (I²C SDA 25, SCL 26). Use the Seeed Studio PN532 library and the pin assignments in console_pins.h. Verify wiring before powering the system.
5. Open Settings on the dashboard and enter the PIN. On the console, hold the display for three seconds, enter the PIN and select Players. The physical BOOT setup shortcut still requires a PIN for Players.

## Operation

Reset to IDLE before managing players. Choose New player, enter a name, scan an unassigned card and confirm. On the web press Scan card first. The touchscreen begins scanning after name entry. Use 1–18 ASCII characters including a letter or digit. Spaces, periods, underscores, apostrophes and hyphens are supported. Scans expire after 45 seconds. No UID field is accepted for assignment. Serial test inputs never enroll cards.

Select a player by name and ID. On the touchscreen use Prev and Next. Edit the name, change the timer preset or scan a replacement, then confirm. Revoke removes the mapping for the selected player, even if the card was lost. Deactivation preserves its reservation. Delete removes the profile and mapping, leaving sessions intact. Previously removed cards can be explicitly enrolled again. Registration and edits require no further firmware upload.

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

The existing WebSocket state and events report identification, name and timer. PIN-protected GET and POST /api/players follow the settings API. Commands carry the editor's directory version and a scan token when needed. The loop applies edits and publishes a ticket result. Reload after a missed response. Changes invalidate idle identification. Active sessions retain their original identity and timer.

The console checks the directory roughly every 30 seconds when idle and retries failures after 10 seconds using the shared Firebase client. Offline edits persist across reboot. A console cannot know about another device's revocations until synchronization. Rules require revision 1 on creation and exactly one increment thereafter. A conflicting remote edit with local changes blocks identification until an administrator selects a complete copy. **Keep local replaces the entire cloud directory. Keep cloud discards all pending local edits.** Back up both copies before making that decision. Review any discarded revocations before returning to play. Session history is separate. Changes to the cloud must always advance revision. A rollback to an older revision is rejected.

## Verification

Run the native test from the repository root with ArduinoJson 7 installed.

```sh
g++ -std=c++17 -Wall -Wextra -I"$HOME/Documents/Arduino/libraries/ArduinoJson/src" "Unit Tests/player_store_test.cpp" -o /tmp/player-store-test
/tmp/player-store-test
node --check Website/settings.js
node --check Website/script.js
```

For a physical acceptance test use two spare cards and a staging database.

1. Verify a missing or wrong PIN denies API access. Check the physical BOOT route cannot open Players without the PIN.
2. Register A from the browser. Verify an expired scan cannot be confirmed. Try the same card for B and check rejection, then register B on the touchscreen with a second card.
3. Start and end a session for A. Record the session ID and player ID. Reset, rename A and change difficulty. Verify the new timer and unchanged ID on the dashboard. Check the previous Firebase record still contains the previous name.
4. Deactivate B. Verify its card cannot identify or be assigned to A. Revoke B's card and scan it as A's replacement. Verify A's original card no longer works.
5. Disconnect Wi-Fi, restart and identify A offline. Revoke A's new card from the touchscreen and restart offline. Check both cards are rejected. Reconnect and verify mappings and revision in Firebase. Delete a profile and verify previous sessions remain.
6. Edit from two browser tabs and verify a stale edit is rejected. For a cloud conflict make a local offline change and separately advance the staging directory revision with different data. Reconnect, confirm identification is blocked and test each resolution on separate runs.
7. Test rules with unauthenticated and unrelated accounts, stale revisions, malformed IDs, invalid levels and dangling card references. Verify normal session uploads, pause/resume, resets and Wi-Fi setup still work.
