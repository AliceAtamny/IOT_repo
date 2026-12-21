'use strict';
// Same rules as ESP32/maze.h, for the simulators and tests (no hardware).
// Level 1 Easy 7x7, 2 Medium 9x9, 3 Hard 11x11. A perfect maze (depth-first
// search) is always solvable. encode(): one hex digit per cell, row by row,
// bit 1 = wall UP, 2 = RIGHT, 4 = DOWN, 8 = LEFT.
const UP = 1, RIGHT = 2, DOWN = 4, LEFT = 8;
const sizeForLevel = level => level === 3 ? 11 : level === 2 ? 9 : 7;
const DEFAULT_SECONDS = [600, 480, 360];

function generate(n, rnd = () => Math.floor(Math.random() * 0x100000000)) {
  const cells = new Array(n * n).fill(UP | RIGHT | DOWN | LEFT), seen = new Array(n * n).fill(false);
  const stack = [0]; seen[0] = true;
  while (stack.length) {
    const cur = stack[stack.length - 1], x = cur % n, y = Math.floor(cur / n), next = [];
    if (y > 0 && !seen[cur - n]) next.push([cur - n, UP, DOWN]);
    if (x + 1 < n && !seen[cur + 1]) next.push([cur + 1, RIGHT, LEFT]);
    if (y + 1 < n && !seen[cur + n]) next.push([cur + n, DOWN, UP]);
    if (x > 0 && !seen[cur - 1]) next.push([cur - 1, LEFT, RIGHT]);
    if (!next.length) { stack.pop(); continue; }
    const [to, side, opposite] = next[rnd() % next.length];
    cells[cur] &= ~side; cells[to] &= ~opposite; seen[to] = true; stack.push(to);
  }
  return cells.map(c => c.toString(16).toUpperCase()).join('');
}
function forLevel(level) {
  const n = sizeForLevel(level);
  return {level, mazeSize:n, maze:generate(n), goalX:n - 1, goalY:n - 1};
}
module.exports = {UP, RIGHT, DOWN, LEFT, sizeForLevel, DEFAULT_SECONDS, generate, forLevel};
