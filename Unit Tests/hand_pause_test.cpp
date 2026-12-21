// Host test for ESP32/hand_pause.h: what a lost hand-unit link does to the game.
//   g++ -std=c++17 -Wall -Wextra -I ESP32 "Unit Tests/hand_pause_test.cpp" -o /tmp/hp && /tmp/hp
#include <cassert>
#include <cstdio>
#include "hand_pause.h"

enum class GameState { IDLE, RUNNING, PAUSED, WAIT_READY, ENDED };

int main() {
  // 1. Lost while running: paused at once; back: WAIT_READY; only a NEW press continues.
  {
    HandPause<GameState> h; GameState s = GameState::RUNNING;
    assert(h.lost(s) && s == GameState::PAUSED && h.paused);
    assert(h.up(s, 0xAB, 50000) && s == GameState::WAIT_READY);
    assert(!h.pressFresh(0xAB, 49000));                     // made before the reconnection (resend)
    assert(!h.pressFresh(0xAB, 50000));                     // the reconnecting message itself
    assert(h.pressFresh(0xAB, 50200));                      // a real new press
    assert(h.pressFresh(0xAB, 10));                         // gate opened: later presses are not filtered
    h.clear(); assert(!h.paused);
  }
  // 2. A facilitator's PAUSE is not resumed by the link coming back.
  {
    HandPause<GameState> h; GameState s = GameState::PAUSED;
    assert(!h.lost(s) && s == GameState::PAUSED && !h.paused);
    assert(!h.up(s, 1, 100) && s == GameState::PAUSED);
  }
  // 3. Lost in WAIT_READY: stays there; the press must come after the link is back.
  {
    HandPause<GameState> h; GameState s = GameState::WAIT_READY;
    assert(!h.lost(s) && s == GameState::WAIT_READY && h.paused);
    assert(!h.up(s, 7, 900) && s == GameState::WAIT_READY);
    assert(!h.pressFresh(7, 800) && h.pressFresh(7, 901));
  }
  // 4. Idle / ended games are not touched.
  {
    HandPause<GameState> h; GameState s = GameState::IDLE;
    assert(!h.lost(s) && s == GameState::IDLE);
    s = GameState::ENDED; assert(!h.lost(s) && s == GameState::ENDED);
  }
  // 5. The hand unit restarted during the outage (new bootId, uptime from 0): its presses are new.
  {
    HandPause<GameState> h; GameState s = GameState::RUNNING;
    h.lost(s); h.up(s, 0x22, 300);
    assert(h.pressFresh(0x33, 5));
  }
  // 6. Uptime wraps after ~49 days: compared with wrap-around arithmetic.
  {
    HandPause<GameState> h; GameState s = GameState::RUNNING;
    h.lost(s); h.up(s, 9, 0xFFFFFF00u);
    assert(!h.pressFresh(9, 0xFFFFFE00u) && h.pressFresh(9, 0x00000100u));
  }
  std::puts("hand_pause: all checks passed");
}
