#include "MotionSensor.h"

#include <Wire.h>

// MPU6500 registers
static const uint8_t REG_SMPLRT_DIV = 0x19;
static const uint8_t REG_CONFIG = 0x1A;
static const uint8_t REG_GYRO_CONFIG = 0x1B;
static const uint8_t REG_ACCEL_CONFIG = 0x1C;
static const uint8_t REG_ACCEL_CONFIG2 = 0x1D;
static const uint8_t REG_ACCEL_XOUT_H = 0x3B;
static const uint8_t REG_PWR_MGMT_1 = 0x6B;
static const uint8_t REG_WHO_AM_I = 0x75;

static const float ACC_LSB_PER_G = 16384.0f;   // +-2 g
static const float GYRO_LSB_PER_DPS = 131.0f;  // +-250 deg/s

bool MotionSensor::writeReg(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

bool MotionSensor::readRegs(uint8_t reg, uint8_t* buf, uint8_t n) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((uint8_t)MPU_ADDR, n) != n) return false;
  for (uint8_t i = 0; i < n; i++) buf[i] = Wire.read();
  return true;
}

#if HAND_SENSOR_NUNCHUK
bool MotionSensor::initChip() {
  Wire.beginTransmission(NUNCHUK_ADDR); Wire.write(0xF0); Wire.write(0x55);
  if (Wire.endTransmission() != 0) return false;
  delay(1);
  Wire.beginTransmission(NUNCHUK_ADDR); Wire.write(0xFB); Wire.write(0x00);
  if (Wire.endTransmission() != 0) return false;
  delay(1);
  Wire.beginTransmission(NUNCHUK_ADDR); Wire.write(0x00);
  if (Wire.endTransmission() != 0) return false;
  who_ = NUNCHUK_ADDR;
  filter_.restart();
  return true;
}
#else
bool MotionSensor::initChip() {
  if (!readRegs(REG_WHO_AM_I, &who_, 1)) return false;
  if (who_ != 0x70) {
    Serial.printf("[imu] WHO_AM_I = 0x%02X (MPU6500 is 0x70). Trying it anyway.\n", who_);
  }
  if (!writeReg(REG_PWR_MGMT_1, 0x80)) return false;   // reset
  delay(100);                                          // once, at init only
  bool good = writeReg(REG_PWR_MGMT_1, 0x01)           // wake, PLL clock
              && writeReg(REG_CONFIG, 0x03)            // gyro low-pass 41 Hz
              && writeReg(REG_SMPLRT_DIV, 9)           // 1 kHz / (1+9) = 100 Hz
              && writeReg(REG_GYRO_CONFIG, 0x00)       // +-250 deg/s
              && writeReg(REG_ACCEL_CONFIG, 0x00)      // +-2 g
              && writeReg(REG_ACCEL_CONFIG2, 0x03);    // accel low-pass 41 Hz
  filter_.restart();
  return good;
}
#endif

bool MotionSensor::begin() {
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(I2C_FREQ_HZ);
  Wire.setTimeOut(20);   // a missing sensor must never block the loop for long
#if HAND_SENSOR_NUNCHUK
  filter_.setAlpha(NUNCHUK_FILTER_ALPHA);
  ok_ = initChip();
  lastRetryMs_ = millis();
  Serial.printf("[imu] Nunchuk %s (addr 0x%02X) - used as the tilt sensor\n", ok_ ? "found" : "NOT FOUND", NUNCHUK_ADDR);
#else
  filter_.setAlpha(FILTER_ALPHA);
  ok_ = initChip();
  lastRetryMs_ = millis();
  Serial.printf("[imu] MPU6500 %s (addr 0x%02X, id 0x%02X)\n", ok_ ? "found" : "NOT FOUND",
                MPU_ADDR, who_);
#endif
  return ok_;
}

#if HAND_SENSOR_NUNCHUK
bool MotionSensor::readSample(ImuSample& s) {
  uint8_t b[6];
  if (Wire.requestFrom((uint8_t)NUNCHUK_ADDR, (uint8_t)6) != 6) return false;
  bool allFF = true;
  for (uint8_t i = 0; i < 6; i++) { b[i] = Wire.read(); if (b[i] != 0xFF) allFF = false; }
  Wire.beginTransmission(NUNCHUK_ADDR); Wire.write(0x00);
  if (Wire.endTransmission() != 0 || allFF) return false;
  const float nx = (((uint16_t)b[2] << 2) | ((b[5] >> 2) & 0x03)) - NUNCHUK_ZERO;
  const float ny = (((uint16_t)b[3] << 2) | ((b[5] >> 4) & 0x03)) - NUNCHUK_ZERO;
  const float nz = (((uint16_t)b[4] << 2) | ((b[5] >> 6) & 0x03)) - NUNCHUK_ZERO;
  s.ax = ny / NUNCHUK_COUNTS_PER_G;
  s.ay = -nx / NUNCHUK_COUNTS_PER_G;
  s.az = nz / NUNCHUK_COUNTS_PER_G;
  s.gx = s.gy = s.gz = 0;
  return true;
}
#else
bool MotionSensor::readSample(ImuSample& s) {
  uint8_t b[14];
  if (!readRegs(REG_ACCEL_XOUT_H, b, 14)) return false;
  auto i16 = [&](int i) { return (int16_t)((b[i] << 8) | b[i + 1]); };
  s.ax = i16(0) / ACC_LSB_PER_G;
  s.ay = i16(2) / ACC_LSB_PER_G;
  s.az = i16(4) / ACC_LSB_PER_G;
  // b[6..7] = temperature, not used
  s.gx = i16(8) / GYRO_LSB_PER_DPS;
  s.gy = i16(10) / GYRO_LSB_PER_DPS;
  s.gz = i16(12) / GYRO_LSB_PER_DPS;
  // All zeros or all 0xFF means a dead bus, not a real reading.
  const bool allZero = s.ax == 0 && s.ay == 0 && s.az == 0;
  const bool allFF = b[0] == 0xFF && b[1] == 0xFF && b[2] == 0xFF && b[3] == 0xFF;
  return !(allZero || allFF);
}
#endif

bool MotionSensor::update(uint32_t nowMs) {
  if (!ok_) {
    if (nowMs - lastRetryMs_ >= MPU_RETRY_MS) {
      lastRetryMs_ = nowMs;
      ok_ = initChip();
      if (ok_) Serial.println("[imu] sensor is back");
    }
    return false;
  }
  if (nowMs - lastSampleMs_ < MPU_SAMPLE_MS) return false;
  const float dt = lastSampleMs_ ? (nowMs - lastSampleMs_) / 1000.0f : 0.0f;
  lastSampleMs_ = nowMs;

  ImuSample s;
  if (!readSample(s)) {
    if (++failStreak_ >= 5) {    // 5 bad reads in a row = unplugged
      ok_ = false;
      failStreak_ = 0;
      lastRetryMs_ = nowMs;
      calActive_ = false;
      Serial.println("[imu] sensor LOST (check SDA 21 / SCL 22 / power)");
    }
    return false;
  }
  failStreak_ = 0;
  last_ = s;
  filter_.update(s, dt);

  if (calActive_) {
    const float p = filter_.sensorPitch(), r = filter_.sensorRoll();
    if (calN_ == 0) { calMinP_ = calMaxP_ = p; calMinR_ = calMaxR_ = r; }
    calMinP_ = min(calMinP_, p); calMaxP_ = max(calMaxP_, p);
    calMinR_ = min(calMinR_, r); calMaxR_ = max(calMaxR_, r);
    calSumP_ += p; calSumR_ += r; calSumGx_ += s.gx; calSumGy_ += s.gy;
    calN_++;
    if (nowMs - calStartMs_ >= CALIBRATION_MS && calN_ > 10) {
      calActive_ = false;
      calSpread_ = max(calMaxP_ - calMinP_, calMaxR_ - calMinR_);
      if (calSpread_ > CALIBRATION_MAX_SPREAD) {
        calResult_ = CalResult::Failed;
      } else {
        filter_.setRest(calSumP_ / calN_, calSumR_ / calN_);
        filter_.setGyroBias(calSumGx_ / calN_, calSumGy_ / calN_);
        calResult_ = CalResult::Done;
      }
    }
  }
  return true;
}

void MotionSensor::startCalibration(uint32_t nowMs) {
  calActive_ = true;
  calResult_ = CalResult::None;
  calStartMs_ = nowMs;
  calN_ = 0;
  calSumP_ = calSumR_ = calSumGx_ = calSumGy_ = 0;
}

MotionSensor::CalResult MotionSensor::takeCalibrationResult() {
  CalResult r = calResult_;
  calResult_ = CalResult::None;
  return r;
}
