// =============================================================================
//  TiltFilter.h  -  raw MPU6500 values -> pitch and roll in degrees
//
//  Pure maths, unit tested on the PC.
//   - Accelerometer: gives the tilt from gravity (correct on average, noisy
//     when the hand moves).
//   - Gyroscope: smooth and fast, but drifts.
//   - Complementary filter: angle = a*(angle + gyro*dt) + (1-a)*accelAngle
//     takes the best of both (a = FILTER_ALPHA, 0.96).
//  Then the mounting is applied (swap / invert axes) and the rest position
//  measured by calibration is subtracted, so 0,0 = the player's own rest.
// =============================================================================
#pragma once
#include <math.h>
#include <stdint.h>

struct ImuSample {
  float ax, ay, az;   // g
  float gx, gy, gz;   // degrees per second
};

struct Mounting {
  bool swapAxes = false;
  bool invertPitch = false;
  bool invertRoll = false;
};

class TiltFilter {
 public:
  void setAlpha(float a) { alpha_ = a; }
  void setMounting(const Mounting& m) { mount_ = m; }
  const Mounting& mounting() const { return mount_; }
  void setRest(float pitch0, float roll0) { pitch0_ = pitch0; roll0_ = roll0; }
  void setGyroBias(float bx, float by) { gbx_ = bx; gby_ = by; }
  float restPitch() const { return pitch0_; }
  float restRoll() const { return roll0_; }
  float gyroBiasX() const { return gbx_; }
  float gyroBiasY() const { return gby_; }

  static float accelPitch(const ImuSample& s) {
    return atan2f(-s.ax, sqrtf(s.ay * s.ay + s.az * s.az)) * 57.2957795f;
  }
  static float accelRoll(const ImuSample& s) {
    return atan2f(s.ay, s.az) * 57.2957795f;
  }

  // dtS = seconds since the previous sample.
  void update(const ImuSample& s, float dtS) {
    const float ap = accelPitch(s), ar = accelRoll(s);
    if (!started_ || dtS <= 0.0f || dtS > 0.5f) {   // first sample or a long gap: trust gravity
      pitch_ = ap;
      roll_ = ar;
      started_ = true;
      return;
    }
    pitch_ = alpha_ * (pitch_ + (s.gy - gby_) * dtS) + (1.0f - alpha_) * ap;
    roll_ = alpha_ * (roll_ + (s.gx - gbx_) * dtS) + (1.0f - alpha_) * ar;
  }
  void restart() { started_ = false; }

  // Filtered angles of the sensor itself (before mounting and rest).
  float sensorPitch() const { return pitch_; }
  float sensorRoll() const { return roll_; }

  // Angles the game uses: mounting applied, rest subtracted.
  float pitch() const { return mapped(true); }
  float roll() const { return mapped(false); }

 private:
  float mapped(bool wantPitch) const {
    float p = pitch_ - pitch0_, r = roll_ - roll0_;
    if (mount_.swapAxes) { float t = p; p = r; r = t; }
    if (mount_.invertPitch) p = -p;
    if (mount_.invertRoll) r = -r;
    return wantPitch ? p : r;
  }

  float alpha_ = 0.96f;
  Mounting mount_;
  float pitch_ = 0, roll_ = 0, pitch0_ = 0, roll0_ = 0, gbx_ = 0, gby_ = 0;
  bool started_ = false;
};
