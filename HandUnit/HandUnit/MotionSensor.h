// =============================================================================
//  MotionSensor.h  -  MPU6500 on I2C (register level, like MPU6500_test.ino)
//
//  Reads accelerometer + gyroscope at 100 Hz without blocking, feeds the
//  TiltFilter and handles the edge cases:
//   - sensor missing at power-up or unplugged later: ok() = false, it keeps
//     retrying every MPU_RETRY_MS and recovers by itself;
//   - wrong chip ID: reported, but still used if it answers like an MPU (the
//     MPU6050 / MPU9250 register map is the same).
//  Calibration ("rest position") is non-blocking: startCalibration(), then
//  update() collects CALIBRATION_MS of samples. If the hand moved too much
//  it reports Failed and the caller can try again.
// =============================================================================
#pragma once
#include <Arduino.h>

#include "TiltFilter.h"
#include "hand_config.h"

class MotionSensor {
 public:
  enum class CalResult : uint8_t { None, Done, Failed };

  bool begin();                 // true if the MPU answered
  // Call every loop(). Returns true when a new filtered sample is ready.
  bool update(uint32_t nowMs);

  bool ok() const { return ok_; }
  uint8_t whoAmI() const { return who_; }
  float pitch() const { return filter_.pitch(); }
  float roll() const { return filter_.roll(); }
  const ImuSample& raw() const { return last_; }
  TiltFilter& filter() { return filter_; }

  void startCalibration(uint32_t nowMs);
  bool calibrating() const { return calActive_; }
  // Returns Done / Failed once when a calibration ends, otherwise None.
  CalResult takeCalibrationResult();
  float lastCalSpreadDeg() const { return calSpread_; }

 private:
  bool initChip();
  bool readSample(ImuSample& s);
  bool writeReg(uint8_t reg, uint8_t val);
  bool readRegs(uint8_t reg, uint8_t* buf, uint8_t n);

  TiltFilter filter_;
  ImuSample last_{};
  bool ok_ = false;
  uint8_t who_ = 0;
  uint32_t lastSampleMs_ = 0, lastRetryMs_ = 0;
  uint8_t failStreak_ = 0;

  bool calActive_ = false;
  CalResult calResult_ = CalResult::None;
  uint32_t calStartMs_ = 0;
  uint16_t calN_ = 0;
  float calSumP_ = 0, calSumR_ = 0, calSumGx_ = 0, calSumGy_ = 0;
  float calMinP_ = 0, calMaxP_ = 0, calMinR_ = 0, calMaxR_ = 0, calSpread_ = 0;
};
