#pragma once

#include <cmath>
#include <stdint.h>

// Time-based acceleration and distance-based Hermite braking. The marker itself always cuts PWM; the approach floor keeps enough
// duty to reach it despite small calibration errors.
class RunLimitProfile {
 public:
  void begin(uint32_t now, uint32_t accel_ms, uint32_t decel_ms,
             uint16_t start, uint16_t peak, uint16_t creep) {
    start_ms_ = now;
    accel_ms_ = accel_ms;
    decel_ms_ = decel_ms;
    peak_ = peak;
    start_ = start < peak ? start : peak;
    creep_ = creep < peak ? creep : peak;
    braking_ = false;
  }

  uint16_t duty(uint32_t now, int64_t remaining, float counts_per_second,
                int32_t tolerance, uint16_t current) {
    // The Hermite curve's mean is halfway between its endpoints. Estimate
    // approach speed using the duty ratio, then integrate the speed ramp.
    // v_now * duration assumed full speed throughout braking and therefore
    // began too early, leaving a long constant-creep tail.
    const uint16_t floor = creep_ < current ? creep_ : current;
    const float end_ratio = current ? float(floor) / current : 1.0f;
    const float mean_speed = std::fabs(counts_per_second) * (1.0f + end_ratio) * 0.5f;
    const float distance = mean_speed * decel_ms_ / 1000.0f * 0.75f;
    const float margin = tolerance > 0 ? tolerance : 0;
    if (!braking_ && remaining <= distance + margin) {
      braking_ = true;
      brake_remaining_ = remaining;
      brake_margin_ = tolerance > 0 ? tolerance : 0;
      brake_from_ = current;
    }
    if (braking_) {
      // A short move may encounter the braking zone during acceleration.
      // Never increase PWM when beginning a deceleration.
      const uint16_t floor = creep_ < brake_from_ ? creep_ : brake_from_;
      // Finish at the marker margin even when actual motor speed differs
      // from the PWM-ratio estimate. Never raise duty again during braking.
      const int64_t span = brake_remaining_ - brake_margin_;
      float t = (!decel_ms_ || span <= 0) ? 1.0f :
                float(brake_remaining_ - remaining) / float(span);
      if (t < 0) t = 0;
      if (t > 1) t = 1;
      const float s = t * t * (3.0f - 2.0f * t);
      const uint16_t next = uint16_t(brake_from_ + s * (float(floor) - brake_from_) + 0.5f);
      return next < current ? next : current;
    }
    return ramp(now - start_ms_, accel_ms_, start_, peak_);
  }

  bool braking() const { return braking_; }
  static int64_t remaining(int32_t position, int32_t close_edge, bool opening) {
    const int64_t sign = close_edge < 0 ? -1 : 1;
    return opening ? sign * position : sign * (int64_t(close_edge) - position);
  }

 private:
  static uint16_t ramp(uint32_t elapsed, uint32_t duration, uint16_t from,
                       uint16_t to) {
    if (!duration || elapsed >= duration) return to;
    const float t = float(elapsed) / duration;
    const float s = t * t * (3.0f - 2.0f * t);
    return uint16_t(from + s * (float(to) - from) + 0.5f);
  }
  uint32_t start_ms_ = 0, accel_ms_ = 0, decel_ms_ = 0;
  int64_t brake_remaining_ = 0, brake_margin_ = 0;
  uint16_t start_ = 0, peak_ = 0, creep_ = 0, brake_from_ = 0;
  bool braking_ = false;
};
