# Game history & player progress

**Where:** Dashboard → *Account & settings* → **Game history** (`settings.html`, through the HTTPS gateway; same sign-in and roles as before).

**What it shows** (real data from Firebase `/sessions/<sessionId>`, nothing simulated):
- Filters: player (by name), result, from/to date.
- Totals: games, success rate, best completion time (player and date), average moves / wall hits / finishing time.
- Progress charts over the games in play order (up to the latest 200): completion time per game (hollow ring = time ran out, plotted at the time limit) and moves vs wall hits per game. Hover or use the arrow keys for each game's values.
- Per-player table (games, success rate, best time) when more than one player is in view.
- The game list: date, player, game type (maze · movement · level), duration, moves, wall hits, pauses, result. Admins can still delete a session.

**Who sees what** is unchanged: admins see everything, facilitators only their assigned players (`sessions` permission), players only their own games. Enforced in `backend/domain.js` (`history`, `historyStats`).

**Offline games and duplicates:** each game is stored once under its sessionId. The console keeps unsent results in NVS (up to 5, `game_results.h`) and uploads them when it is back online; re-uploading the same game replaces it with identical data (the database rules reject a change of `endedAt`), and deleted sessions are tombstoned. The history view refreshes every 30 s, so a synchronized offline game appears by itself. Games with no clock time (`endedAt` null, e.g. played before the console ever had internet time) are counted, but drop out when a date filter is set.

**Tests:** `cd backend && npm test` (new: *history statistics…*) and `node --test tools/test_website.js` (after `npm install --prefix tools/.web-test --ignore-scripts --no-save jsdom@27`, see setup.md) (history tiles, charts, filters, escaping).
