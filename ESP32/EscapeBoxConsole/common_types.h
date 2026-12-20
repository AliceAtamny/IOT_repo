// =============================================================================
//  common_types.h  -  shared types between the console modules
//
//  This is the CONTRACT between the sub-missions (see docs/WORK_SPLIT.md):
//   - the input layer produces InputEvent values,
//   - every puzzle implements the Puzzle interface,
//   - the game core starts puzzles with a PuzzleConfig and reads a PuzzleResult.
//  Change it only after agreeing with the team, because every module uses it.
// =============================================================================
#pragma once
#include <stdint.h>

// ---------------------------------------------------------------- colours ----
// Every colour has its own symbol (story 1 / story 11), for colour-blind players.
enum PuzzleColor : uint8_t {
  COLOR_RED = 0,     // circle
  COLOR_GREEN = 1,   // triangle
  COLOR_BLUE = 2,    // square
  COLOR_YELLOW = 3,  // diamond
  COLOR_COUNT = 4,
  COLOR_NONE = 0xFF
};

// ----------------------------------------------------------- input events ----
// Produced by InputManager from the buttons, the Nunchuk or the Serial mock.
// The hand module (movement sessions) will add its own events later.
enum class InputEvent : uint8_t {
  None = 0,
  Color0,       // red button
  Color1,       // green button
  Color2,       // blue button
  Color3,       // yellow button
  Confirm,      // Start / Confirm button (short press), Nunchuk C
  Undo,         // Confirm button long press (puzzles may also map NavDown to undo)
  Hint,         // Hint button
  NavLeft,      // Nunchuk joystick / thinking-mode navigation
  NavRight,
  NavUp,
  NavDown,
  Select,       // Nunchuk Z: "use the thing under the cursor"
};

inline bool isColorEvent(InputEvent e) {
  return e >= InputEvent::Color0 && e <= InputEvent::Color3;
}
inline uint8_t colorOfEvent(InputEvent e) {
  return static_cast<uint8_t>(e) - static_cast<uint8_t>(InputEvent::Color0);
}
const char* inputEventName(InputEvent e);

// ------------------------------------------------------- session / puzzle ----
enum class SessionMode : uint8_t { Thinking = 0, Movement = 1, Combined = 2 };

struct PuzzleConfig {
  uint8_t level = 1;                       // 1..3 (story 7)
  SessionMode mode = SessionMode::Thinking;
  uint32_t seed = 0;                       // 0 = pick a random seed
};

enum class PuzzleStatus : uint8_t { Idle, Running, Paused, Solved };

// What a puzzle reports back to the game core (for scoring, adaptive
// difficulty, Firebase upload).
struct PuzzleResult {
  bool solved = false;
  uint8_t level = 1;
  uint16_t attempts = 0;        // submitted attempts / moves
  uint16_t hintsUsed = 0;
  uint16_t invalidInputs = 0;   // rejected actions (story 16)
  uint32_t activeTimeMs = 0;    // time spent playing, pauses excluded
};

// Every puzzle (access code, maze, power routing) implements this, so the
// game core can run them in any order without knowing their details.
class Puzzle {
 public:
  virtual ~Puzzle() {}
  virtual const char* name() const = 0;
  virtual void start(const PuzzleConfig& cfg, uint32_t nowMs) = 0;
  virtual void handleInput(InputEvent e, uint32_t nowMs) = 0;
  virtual void update(uint32_t nowMs) = 0;   // call every loop(), non-blocking
  virtual void pause(uint32_t nowMs) = 0;    // freezes input and the active time
  virtual void resume(uint32_t nowMs) = 0;
  virtual PuzzleStatus status() const = 0;
  virtual PuzzleResult result(uint32_t nowMs) const = 0;
  // Time since the player last made progress, used by the hint system to
  // offer a hint when the player seems stuck (story 8).
  virtual uint32_t msSinceProgress(uint32_t nowMs) const = 0;
};
