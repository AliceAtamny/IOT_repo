#pragma once
/* =====================================================================
 * maze.h · IoT Escape Box · difficulty levels and random mazes
 * Group 6 · used by EscapeBoxConsole (and the website's identical rules)
 *
 *   Level 1 (Easy)    7 x 7 maze   (default time: 10 min)
 *   Level 2 (Medium)  9 x 9 maze   (default time:  8 min)
 *   Level 3 (Hard)   11 x 11 maze  (default time:  6 min)
 * Times are the admin's game timers (gameSettings), whose defaults these are.
 *
 * generate() makes a "perfect" maze with a depth-first search: every cell is
 * reachable from every other one by exactly one path, so the reactor in the
 * bottom-right corner can always be reached from the start (0,0).
 * Each cell stores its walls as bits; encode() writes one hex digit per cell
 * (row by row): bit 1 = wall UP, 2 = RIGHT, 4 = DOWN, 8 = LEFT. The `state`
 * message carries it as "maze", so the website draws the same maze.
 * No Arduino dependency: tested on the PC (Unit Tests/maze_test.cpp).
 * ===================================================================== */
#include <stdint.h>
#include <string.h>

namespace maze {
constexpr uint8_t MAX_N = 11;
constexpr uint8_t UP = 1, RIGHT = 2, DOWN = 4, LEFT = 8;
constexpr uint16_t DEFAULT_SECONDS[3] = {600, 480, 360};
constexpr size_t CODE_SIZE = MAX_N * MAX_N + 1;       // encoded maze + terminating 0

inline bool validLevel(int level) { return level >= 1 && level <= 3; }
inline uint8_t sizeForLevel(uint8_t level) { return level == 3 ? 11 : level == 2 ? 9 : 7; }
inline const char *levelName(uint8_t level) { return level == 3 ? "Hard" : level == 2 ? "Medium" : "Easy"; }

struct Maze {
  uint8_t n = 0;
  uint8_t cells[MAX_N * MAX_N] = {};
  bool wall(uint8_t x, uint8_t y, uint8_t side) const {
    return x >= n || y >= n || (cells[y * n + x] & side);
  }
};

/* rnd(): any function returning a random uint32_t (esp_random on the console). */
template <class Rnd>
inline void generate(Maze &m, uint8_t n, Rnd rnd) {
  if (n < 2) n = 2;
  if (n > MAX_N) n = MAX_N;
  m.n = n;
  const uint8_t total = n * n;
  for (uint8_t i = 0; i < total; i++) m.cells[i] = UP | RIGHT | DOWN | LEFT;
  bool seen[MAX_N * MAX_N] = {};
  uint8_t stack[MAX_N * MAX_N];
  uint8_t top = 0;
  stack[top++] = 0;                                    // start: top-left
  seen[0] = true;
  while (top) {
    const uint8_t cur = stack[top - 1], x = cur % n, y = cur / n;
    uint8_t next[4], side[4], count = 0;
    if (y > 0 && !seen[cur - n])     { next[count] = cur - n; side[count++] = UP; }
    if (x + 1 < n && !seen[cur + 1]) { next[count] = cur + 1; side[count++] = RIGHT; }
    if (y + 1 < n && !seen[cur + n]) { next[count] = cur + n; side[count++] = DOWN; }
    if (x > 0 && !seen[cur - 1])     { next[count] = cur - 1; side[count++] = LEFT; }
    if (!count) { top--; continue; }                   // dead end: back up
    const uint8_t k = rnd() % count, to = next[k], s = side[k];
    const uint8_t opposite = s == UP ? DOWN : s == DOWN ? UP : s == LEFT ? RIGHT : LEFT;
    m.cells[cur] &= ~s;                                // open the passage on both sides
    m.cells[to] &= ~opposite;
    seen[to] = true;
    stack[top++] = to;
  }
}

/* One hex digit per cell; out must hold n*n+1 characters. */
inline void encode(const Maze &m, char *out) {
  static const char DIGITS[] = "0123456789ABCDEF";
  const uint8_t total = m.n * m.n;
  for (uint8_t i = 0; i < total; i++) out[i] = DIGITS[m.cells[i] & 15];
  out[total] = 0;
}

/* Moves needed from (0,0) to (n-1,n-1), or -1 if the reactor cannot be reached. */
inline int shortestPath(const Maze &m) {
  const uint8_t n = m.n, total = n * n;
  int16_t dist[MAX_N * MAX_N];
  for (uint8_t i = 0; i < total; i++) dist[i] = -1;
  uint8_t queue[MAX_N * MAX_N], head = 0, tail = 0;
  queue[tail++] = 0; dist[0] = 0;
  while (head < tail) {
    const uint8_t c = queue[head++], x = c % n, y = c / n;
    const struct { uint8_t side; int dx, dy; } steps[4] = {{UP, 0, -1}, {RIGHT, 1, 0}, {DOWN, 0, 1}, {LEFT, -1, 0}};
    for (const auto &s : steps) {
      if (m.wall(x, y, s.side)) continue;
      const int nx = x + s.dx, ny = y + s.dy;
      if (nx < 0 || ny < 0 || nx >= n || ny >= n) continue;
      const uint8_t t = ny * n + nx;
      if (dist[t] < 0) { dist[t] = dist[c] + 1; queue[tail++] = t; }
    }
  }
  return dist[total - 1];
}
}  // namespace maze
