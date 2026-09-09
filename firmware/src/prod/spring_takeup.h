#pragma once

#include <stdint.h>
#include <cmath>
#include <limits.h>

constexpr uint16_t kSpringTakeupDuty = 256;  // 25% of 10-bit PWM.
constexpr uint32_t kSpringTakeupPulseMs = 1500;

inline int32_t markerCountsPerInch(int32_t span, float inches) {
  if (!std::isfinite(inches) || inches <= 0.1f || span == 0) return 0;
  const double counts = std::fabs(static_cast<double>(span)) / inches;
  return counts >= INT32_MAX ? INT32_MAX : static_cast<int32_t>(counts + 0.5);
}

inline int32_t springTakeupCounts(float inches, int32_t counts_per_inch) {
  if (!std::isfinite(inches) || inches < 0 || inches > 2 || counts_per_inch <= 0)
    return -1;
  const double counts = static_cast<double>(inches) * counts_per_inch;
  return counts > INT32_MAX ? -1 : static_cast<int32_t>(counts + 0.5);
}

class SpringTakeupPulse {
 public:
  void reset() { active = started = complete = false; }
  void begin() { reset(); active = true; }
  void stop() { active = false; }
  bool expired(uint32_t now) {
    if (!active) return false;
    if (!started) { started = true; start_ms = now; }
    if (now - start_ms < kSpringTakeupPulseMs) return false;
    complete = true;
    active = false;
    return true;
  }
  bool active = false;
  bool complete = false;
 private:
  bool started = false;
  uint32_t start_ms = 0;
};
