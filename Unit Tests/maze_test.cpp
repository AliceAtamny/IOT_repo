// Host test for ESP32/maze.h: every level's maze is the right size, solvable,
// walls agree on both sides, the border is closed, and mazes differ.
//   g++ -std=c++17 -Wall -Wextra -I ESP32 "Unit Tests/maze_test.cpp" -o /tmp/maze-test && /tmp/maze-test
#include <cassert>
#include <cstdio>
#include <random>
#include <set>
#include <string>
#include "maze.h"

int main() {
  std::mt19937 rng(1234);
  auto rnd = [&] { return (uint32_t)rng(); };
  const uint8_t expectN[4] = {0, 3, 5, 7};
  for (int level = 1; level <= 3; level++) {
    std::set<std::string> distinct;
    const uint8_t n = maze::sizeForLevel(level);
    assert(n == expectN[level]);
    for (int round = 0; round < 500; round++) {
      maze::Maze m;
      maze::generate(m, n, rnd);
      assert(m.n == n);
      for (uint8_t y = 0; y < n; y++) for (uint8_t x = 0; x < n; x++) {
        if (x == 0) assert(m.wall(x, y, maze::LEFT));
        if (y == 0) assert(m.wall(x, y, maze::UP));
        if (x == n - 1) assert(m.wall(x, y, maze::RIGHT));
        if (y == n - 1) assert(m.wall(x, y, maze::DOWN));
        if (x + 1 < n) assert(m.wall(x, y, maze::RIGHT) == m.wall(x + 1, y, maze::LEFT));
        if (y + 1 < n) assert(m.wall(x, y, maze::DOWN) == m.wall(x, y + 1, maze::UP));
      }
      // A perfect maze on n*n cells has exactly n*n - 1 open passages.
      int open = 0;
      for (uint8_t y = 0; y < n; y++) for (uint8_t x = 0; x < n; x++) {
        if (x + 1 < n && !m.wall(x, y, maze::RIGHT)) open++;
        if (y + 1 < n && !m.wall(x, y, maze::DOWN)) open++;
      }
      assert(open == n * n - 1);
      const int path = maze::shortestPath(m);
      assert(path >= 2 * (n - 1));                       // solvable, never shorter than the straight line
      char code[maze::CODE_SIZE];
      maze::encode(m, code);
      assert(std::string(code).size() == size_t(n) * n);
      distinct.insert(code);
    }
    assert(distinct.size() > (n == 3 ? 10u : 450u));     // random; this search makes only 14 different 3x3 mazes
    std::printf("level %d (%s): %ux%u, 500 mazes solvable, %zu different\n", level, maze::levelName(level), n, n, distinct.size());
  }
  assert(!maze::validLevel(0) && maze::validLevel(1) && maze::validLevel(3) && !maze::validLevel(4));
  assert(maze::DEFAULT_SECONDS[0] == 600 && maze::DEFAULT_SECONDS[1] == 480 && maze::DEFAULT_SECONDS[2] == 360);
  std::puts("maze: all checks passed");
}
