// PC unit tests of the hand unit's pure logic and of the console-side tracker.
//   ./run_tests.sh      (needs only g++)
#include <cstdint>
#include <cstring>
#include <random>
#include <vector>

#include "minitest.h"

#include "../HandUnit/ButtonGesture.cpp"
#include "../HandUnit/TiltFilter.h"
#include "../HandUnit/TiltStepDetector.cpp"
#include "../../ESP32/HandReceiverTest/HandLinkTracker.cpp"

// ------------------------------------------------------------- helpers ------
struct Run { std::vector<HandDir> steps; };

// Feed a constant (pitch, roll) for ms milliseconds at 100 Hz.
static void hold(TiltStepDetector& d, float p, float r, uint32_t ms, uint32_t& t, Run& out) {
  for (uint32_t i = 0; i < ms; i += 10) {
    HandDir s = d.update(p, r, t);
    if (s != HAND_DIR_NONE) out.steps.push_back(s);
    t += 10;
  }
}

static TiltStepDetector armed(uint32_t& t) {
  TiltStepDetector d;
  d.reset(t);
  Run ignore;
  hold(d, 0, 0, 300, t, ignore);   // rest -> ARMED
  return d;
}

// --------------------------------------------------------- tilt to step -----
static void test_one_step_per_tilt_even_when_held() {
  uint32_t t = 0; Run r;
  TiltStepDetector d = armed(t);
  hold(d, 30, 0, 3000, t, r);          // held forward for 3 s
  CHECK_EQ(r.steps.size(), 1);
  CHECK_EQ(r.steps[0], HAND_DIR_UP);
}

static void test_four_directions() {
  uint32_t t = 0; Run r;
  TiltStepDetector d = armed(t);
  hold(d, 30, 0, 300, t, r);  hold(d, 0, 0, 300, t, r);
  hold(d, -30, 0, 300, t, r); hold(d, 0, 0, 300, t, r);
  hold(d, 0, -30, 300, t, r); hold(d, 0, 0, 300, t, r);
  hold(d, 0, 30, 300, t, r);  hold(d, 0, 0, 300, t, r);
  CHECK_EQ(r.steps.size(), 4);
  if (r.steps.size() == 4) {
    CHECK_EQ(r.steps[0], HAND_DIR_UP);
    CHECK_EQ(r.steps[1], HAND_DIR_DOWN);
    CHECK_EQ(r.steps[2], HAND_DIR_LEFT);
    CHECK_EQ(r.steps[3], HAND_DIR_RIGHT);
  }
}

static void test_no_second_step_without_centre() {
  uint32_t t = 0; Run r;
  TiltStepDetector d = armed(t);
  hold(d, 30, 0, 300, t, r);
  hold(d, 14, 0, 500, t, r);    // back into the dead band only (exit = 10)
  hold(d, 30, 0, 300, t, r);    // tilt again
  CHECK_EQ(r.steps.size(), 1);
  hold(d, 0, 0, 300, t, r);     // now really back to the centre
  hold(d, 30, 0, 300, t, r);
  CHECK_EQ(r.steps.size(), 2);
}

static void test_short_bump_is_ignored() {
  uint32_t t = 0; Run r;
  TiltStepDetector d = armed(t);
  hold(d, 35, 0, 50, t, r);     // 50 ms < hold 80 ms
  hold(d, 0, 0, 300, t, r);
  CHECK_EQ(r.steps.size(), 0);
}

static void test_centre_must_last() {
  uint32_t t = 0; Run r;
  TiltStepDetector d = armed(t);
  hold(d, 30, 0, 300, t, r);
  hold(d, 0, 0, 60, t, r);      // touched the centre for 60 ms only (< 150)
  hold(d, 30, 0, 300, t, r);
  CHECK_EQ(r.steps.size(), 1);
}

static void test_diagonal_is_ignored() {
  uint32_t t = 0; Run r;
  TiltStepDetector d = armed(t);
  hold(d, 25, 23, 500, t, r);   // both axes past ENTER, difference 2 < dominance 6
  CHECK_EQ(r.steps.size(), 0);
  hold(d, 32, 18, 300, t, r);   // clear winner: pitch
  CHECK_EQ(r.steps.size(), 1);
}

static void test_tilted_at_start_makes_no_step() {
  uint32_t t = 0; Run r;
  TiltStepDetector d;
  d.reset(t);
  hold(d, 40, 0, 1000, t, r);   // powered up with the hand already tilted
  CHECK_EQ(r.steps.size(), 0);
  hold(d, 0, 0, 300, t, r);
  hold(d, 40, 0, 300, t, r);
  CHECK_EQ(r.steps.size(), 1);
}

static void test_shaking_around_threshold_gives_one_step() {
  uint32_t t = 0; Run r;
  TiltStepDetector d = armed(t);
  std::mt19937 rng(7);
  std::normal_distribution<float> n(0, 4);   // tremor, 4 degrees sd
  for (int i = 0; i < 300; i++) {            // 3 s hovering around 21 degrees
    HandDir s = d.update(21 + n(rng), n(rng) * 0.5f, t);
    if (s != HAND_DIR_NONE) r.steps.push_back(s);
    t += 10;
  }
  CHECK_EQ(r.steps.size(), 1);
}

static void test_rest_noise_gives_no_step() {
  uint32_t t = 0; Run r;
  TiltStepDetector d = armed(t);
  std::mt19937 rng(11);
  std::normal_distribution<float> n(0, 3);
  for (int i = 0; i < 6000; i++) {           // 60 s at rest with 3 degree noise
    HandDir s = d.update(n(rng), n(rng), t);
    if (s != HAND_DIR_NONE) r.steps.push_back(s);
    t += 10;
  }
  CHECK_EQ(r.steps.size(), 0);
}

static void test_nan_is_safe() {
  uint32_t t = 0; Run r;
  TiltStepDetector d = armed(t);
  hold(d, NAN, NAN, 200, t, r);
  CHECK_EQ(r.steps.size(), 0);
  hold(d, 30, 0, 300, t, r);
  CHECK_EQ(r.steps.size(), 1);
}

static void test_millis_wraparound() {
  uint32_t t = 0xFFFFFF00u; Run r;   // millis() rolls over after 49.7 days
  TiltStepDetector d = armed(t);
  hold(d, 30, 0, 600, t, r);
  CHECK_EQ(r.steps.size(), 1);
}

// --------------------------------------------------------------- button -----
static int feedButton(ButtonGesture& b, bool down, uint32_t ms, uint32_t& t, int& confirms, int& recals) {
  for (uint32_t i = 0; i < ms; i++) {
    auto g = b.update(down, t++);
    if (g == ButtonGesture::Gesture::Confirm) confirms++;
    if (g == ButtonGesture::Gesture::Recalibrate) recals++;
  }
  return 0;
}

static void test_button_one_press_one_confirm() {
  ButtonGesture b(30, 1000, 3000);
  uint32_t t = 0; int c = 0, rc = 0;
  feedButton(b, false, 100, t, c, rc);
  // bouncy press
  for (int i = 0; i < 6; i++) { feedButton(b, true, 2, t, c, rc); feedButton(b, false, 2, t, c, rc); }
  feedButton(b, true, 200, t, c, rc);
  for (int i = 0; i < 6; i++) { feedButton(b, false, 2, t, c, rc); feedButton(b, true, 2, t, c, rc); }
  feedButton(b, false, 200, t, c, rc);
  CHECK_EQ(c, 1);
  CHECK_EQ(rc, 0);
}

static void test_button_long_hold_recalibrates_only() {
  ButtonGesture b(30, 1000, 3000);
  uint32_t t = 0; int c = 0, rc = 0;
  feedButton(b, true, 5000, t, c, rc);
  feedButton(b, false, 200, t, c, rc);
  CHECK_EQ(c, 0);
  CHECK_EQ(rc, 1);
}

static void test_button_middle_hold_does_nothing() {
  ButtonGesture b(30, 1000, 3000);
  uint32_t t = 0; int c = 0, rc = 0;
  feedButton(b, true, 2000, t, c, rc);
  feedButton(b, false, 200, t, c, rc);
  CHECK_EQ(c, 0);
  CHECK_EQ(rc, 0);
}

static void test_button_glitch_ignored() {
  ButtonGesture b(30, 1000, 3000);
  uint32_t t = 0; int c = 0, rc = 0;
  feedButton(b, true, 10, t, c, rc);    // 10 ms spike < debounce
  feedButton(b, false, 200, t, c, rc);
  CHECK_EQ(c, 0);
}

// ---------------------------------------------------------- tilt filter -----
static ImuSample gravityAt(float pitchDeg, float rollDeg) {
  // Accelerometer reading of a board pitched then rolled (see TiltFilter.h).
  const float p = pitchDeg / 57.2957795f, r = rollDeg / 57.2957795f;
  ImuSample s{};
  s.ax = -sinf(p);
  s.ay = cosf(p) * sinf(r);
  s.az = cosf(p) * cosf(r);
  return s;
}

static void test_filter_static_angles() {
  TiltFilter f;
  for (int i = 0; i < 200; i++) f.update(gravityAt(25, -10), 0.01f);
  CHECK_NEAR(f.pitch(), 25, 0.5);
  CHECK_NEAR(f.roll(), -10, 0.5);
}

static void test_filter_rest_and_mounting() {
  TiltFilter f;
  f.setRest(5, 3);
  for (int i = 0; i < 200; i++) f.update(gravityAt(5, 3), 0.01f);
  CHECK_NEAR(f.pitch(), 0, 0.3);
  CHECK_NEAR(f.roll(), 0, 0.3);
  for (int i = 0; i < 200; i++) f.update(gravityAt(25, 3), 0.01f);
  CHECK_NEAR(f.pitch(), 20, 0.5);
  Mounting m; m.swapAxes = true; m.invertRoll = true;
  f.setMounting(m);
  CHECK_NEAR(f.pitch(), 0, 0.5);
  CHECK_NEAR(f.roll(), -20, 0.5);
}

static void test_filter_ignores_a_shake() {
  // A 50 ms jolt of sideways acceleration barely moves the filtered angle.
  TiltFilter f;
  for (int i = 0; i < 100; i++) f.update(gravityAt(0, 0), 0.01f);
  ImuSample jolt = gravityAt(0, 0);
  jolt.ax = -0.8f;                       // would read as ~39 degrees pitch alone
  for (int i = 0; i < 5; i++) f.update(jolt, 0.01f);
  CHECK(fabsf(f.pitch()) < 10);
}

static void test_filter_follows_gyro_and_gravity() {
  // Real rotation to 30 degrees in 0.3 s: gyro says 100 deg/s, gravity agrees.
  TiltFilter f;
  for (int i = 0; i < 100; i++) f.update(gravityAt(0, 0), 0.01f);
  for (int i = 1; i <= 30; i++) {
    ImuSample s = gravityAt(i * 1.0f, 0);
    s.gy = 100;
    f.update(s, 0.01f);
  }
  CHECK_NEAR(f.pitch(), 30, 2);
}

// ------------------------------------------------------------- protocol -----
static HandMsg mk(uint8_t type, uint8_t dir, uint32_t seq, uint32_t boot = 0xABCD) {
  HandMsg m{};
  m.magic = HAND_PROTOCOL_MAGIC; m.version = HAND_PROTOCOL_VERSION; m.group = HAND_GROUP_ID;
  m.type = type; m.dir = dir; m.seq = seq; m.bootId = boot;
  return m;
}

static void test_protocol_validation() {
  HandMsg m = mk(HAND_MSG_STEP, HAND_DIR_LEFT, 1);
  CHECK(handMsgValid((uint8_t*)&m, sizeof m));
  CHECK(!handMsgValid((uint8_t*)&m, sizeof m - 1));
  HandMsg bad = m; bad.magic = 0; CHECK(!handMsgValid((uint8_t*)&bad, sizeof bad));
  bad = m; bad.group = 7; CHECK(!handMsgValid((uint8_t*)&bad, sizeof bad));
  bad = m; bad.version = 2; CHECK(!handMsgValid((uint8_t*)&bad, sizeof bad));
  bad = m; bad.dir = HAND_DIR_NONE; CHECK(!handMsgValid((uint8_t*)&bad, sizeof bad));
  bad = m; bad.type = 9; CHECK(!handMsgValid((uint8_t*)&bad, sizeof bad));
  bad = m; bad.seq = 0; CHECK(!handMsgValid((uint8_t*)&bad, sizeof bad));
  CHECK(!handMsgValid(nullptr, 28));
  CHECK_EQ(sizeof(HandMsg), 28);
}

// -------------------------------------------------- console-side tracker -----
static void test_tracker_events_and_duplicates() {
  HandLinkTracker tr(1000);
  CHECK(tr.onMessage(mk(HAND_MSG_HEARTBEAT, 0, 1), 0) == InputEvent::None);
  CHECK(tr.takeLinkChange() == HandLinkTracker::LinkChange::Connected);
  CHECK(tr.onMessage(mk(HAND_MSG_STEP, HAND_DIR_UP, 2), 10) == InputEvent::NavUp);
  CHECK(tr.onMessage(mk(HAND_MSG_STEP, HAND_DIR_UP, 2), 20) == InputEvent::None);   // resend
  CHECK(tr.onMessage(mk(HAND_MSG_PRESS, 0, 3), 30) == InputEvent::Confirm);
  CHECK(tr.onMessage(mk(HAND_MSG_STEP, HAND_DIR_RIGHT, 4), 40) == InputEvent::NavRight);
  CHECK(tr.onMessage(mk(HAND_MSG_STEP, HAND_DIR_DOWN, 5), 40) == InputEvent::NavDown);
  CHECK(tr.onMessage(mk(HAND_MSG_STEP, HAND_DIR_LEFT, 6), 40) == InputEvent::NavLeft);
  CHECK(tr.onMessage(mk(HAND_MSG_STEP, HAND_DIR_LEFT, 3), 50) == InputEvent::None);  // old, late
  CHECK_EQ(tr.stats().duplicates, 2);
  CHECK_EQ(tr.stats().steps, 4);
  CHECK_EQ(tr.stats().presses, 1);
  CHECK_EQ(tr.stats().missing, 0);
}

static void test_tracker_gaps_loss_and_reconnect() {
  HandLinkTracker tr(1000);
  tr.onMessage(mk(HAND_MSG_HEARTBEAT, 0, 1), 0);
  tr.onMessage(mk(HAND_MSG_HEARTBEAT, 0, 4), 600);     // 2 missing while up
  CHECK_EQ(tr.stats().missing, 2);
  CHECK_EQ(tr.stats().missingWhileUp, 2);
  tr.takeLinkChange();
  tr.update(1500);
  CHECK(tr.connected());
  tr.update(1600);                                      // 1000 ms of silence
  CHECK(!tr.connected());
  CHECK(tr.takeLinkChange() == HandLinkTracker::LinkChange::Lost);
  tr.onMessage(mk(HAND_MSG_HEARTBEAT, 0, 20), 5000);    // back after a dropout
  CHECK(tr.takeLinkChange() == HandLinkTracker::LinkChange::Connected);
  CHECK_EQ(tr.stats().missing, 2 + 15);
  CHECK_EQ(tr.stats().missingWhileUp, 2);               // the dropout is counted apart
  CHECK_EQ(tr.stats().reconnects, 1);
  CHECK_EQ(tr.stats().linkLosses, 1);
}

static void test_tracker_hand_restart() {
  HandLinkTracker tr(1000);
  tr.onMessage(mk(HAND_MSG_HEARTBEAT, 0, 500, 0x1111), 0);
  // hand unit rebooted: new bootId, seq starts at 1 again -> must NOT be a duplicate
  CHECK(tr.onMessage(mk(HAND_MSG_STEP, HAND_DIR_UP, 1, 0x2222), 100) == InputEvent::NavUp);
  CHECK_EQ(tr.stats().handRestarts, 1);
  CHECK_EQ(tr.stats().duplicates, 0);
}

int main() {
  std::printf("== hand unit + receiver logic tests ==\n");
  RUN(test_one_step_per_tilt_even_when_held);
  RUN(test_four_directions);
  RUN(test_no_second_step_without_centre);
  RUN(test_short_bump_is_ignored);
  RUN(test_centre_must_last);
  RUN(test_diagonal_is_ignored);
  RUN(test_tilted_at_start_makes_no_step);
  RUN(test_shaking_around_threshold_gives_one_step);
  RUN(test_rest_noise_gives_no_step);
  RUN(test_nan_is_safe);
  RUN(test_millis_wraparound);
  RUN(test_button_one_press_one_confirm);
  RUN(test_button_long_hold_recalibrates_only);
  RUN(test_button_middle_hold_does_nothing);
  RUN(test_button_glitch_ignored);
  RUN(test_filter_static_angles);
  RUN(test_filter_rest_and_mounting);
  RUN(test_filter_ignores_a_shake);
  RUN(test_filter_follows_gyro_and_gravity);
  RUN(test_protocol_validation);
  RUN(test_tracker_events_and_duplicates);
  RUN(test_tracker_gaps_loss_and_reconnect);
  RUN(test_tracker_hand_restart);
  return TEST_SUMMARY();
}
