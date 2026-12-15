#include "bottle_key.h"

#include "adc_util.h"
#include "config.h"

void BottleKeySensor::begin() {
  pinMode(pins::kHallAnalog, ANALOG);
  analogReadResolution(12);
  analogSetPinAttenuation(pins::kHallAnalog, ADC_11db);
  sample_count_ = 0;
  absent_adc_ = kHallAdcMin;
  present_adc_ = kHallAdcMax;
  last_read_ms_ = millis() - adcReadIntervalMs();
  state_ = State::Unknown;
  recomputeThresholds();
  update();
}

uint32_t BottleKeySensor::adcReadIntervalMs() const {
  if (kEnableWebPortal && isAdc2Pin(pins::kHallAnalog)) {
    return kWebSampleMs;
  }
  return 20; // 50 Hz; eight ADC samples must not run on every loop iteration.
}

uint16_t BottleKeySensor::readAdc() {
  return readAnalogPin(pins::kHallAnalog, kHallAdcSamples);
}

void BottleKeySensor::recomputeThresholds() {
  const int32_t gap = present_adc_ > absent_adc_
                          ? static_cast<int32_t>(present_adc_ - absent_adc_)
                          : static_cast<int32_t>(absent_adc_ - present_adc_);
  calibrated_ = gap > 50;
  if (!calibrated_) {
    enter_adc_ = 0;
    exit_adc_ = 0;
    enter_dev_ = 0;
    exit_dev_ = 0;
    return;
  }

  // Enter at about 60% of the captured span from rest. Leave at about 40%.
  // The same distances apply above and below the absent level.
  const int32_t enter_offset =
      static_cast<int32_t>(gap * (0.5f + kHallDeviationFraction));
  const int32_t exit_offset =
      static_cast<int32_t>(gap * (0.5f - kHallDeviationFraction));
  enter_dev_ = static_cast<uint16_t>(enter_offset);
  exit_dev_ = static_cast<uint16_t>(exit_offset);
  const int32_t sign = present_adc_ > absent_adc_ ? 1 : -1;
  const int32_t enter = static_cast<int32_t>(absent_adc_) + sign * enter_offset;
  const int32_t exit = static_cast<int32_t>(absent_adc_) + sign * exit_offset;
  enter_adc_ = static_cast<uint16_t>(enter < 0 ? 0 : (enter > 4095 ? 4095 : enter));
  exit_adc_ = static_cast<uint16_t>(exit < 0 ? 0 : (exit > 4095 ? 4095 : exit));
}

void BottleKeySensor::classify() {
  if (!calibrated_) {
    state_ = State::Unknown;
    return;
  }

  const int32_t dev = last_adc_ > absent_adc_
                          ? static_cast<int32_t>(last_adc_ - absent_adc_)
                          : static_cast<int32_t>(absent_adc_ - last_adc_);
  if (state_ != State::Present) {
    state_ = dev >= enter_dev_ ? State::Present : State::Absent;
    return;
  }
  if (dev <= exit_dev_) {
    state_ = State::Absent;
  }
}

void BottleKeySensor::update() {
  const uint32_t now_ms = millis();
  const uint32_t interval = adcReadIntervalMs();
  if (interval > 0 && (now_ms - last_read_ms_) < interval) {
    return;
  }
  last_read_ms_ = now_ms;
  last_adc_ = readAdc();
  ++sample_count_;
  classify();
}

void BottleKeySensor::captureAbsent() {
  last_read_ms_ = millis() - adcReadIntervalMs();
  update();
  absent_adc_ = last_adc_;
  recomputeThresholds();
  classify();
  Serial.print(F("[bottle-key] absent adc="));
  Serial.println(absent_adc_);
}

void BottleKeySensor::loadLevels(uint16_t absent_adc, uint16_t present_adc) {
  absent_adc_ = absent_adc;
  present_adc_ = present_adc;
  recomputeThresholds();
  classify();
}

void BottleKeySensor::capturePresent() {
  last_read_ms_ = millis() - adcReadIntervalMs();
  update();
  acceptPresent(last_adc_);
}

void BottleKeySensor::acceptPresent(uint16_t adc) {
  present_adc_ = adc;
  recomputeThresholds();
  classify();
  Serial.print(F("[bottle-key] present adc="));
  Serial.println(present_adc_);
}
