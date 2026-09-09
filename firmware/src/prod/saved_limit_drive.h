#pragma once
#include <stdint.h>

class SavedLimitDeceleration {
 public:
  void reset() { start_distance_ = 0; fraction_ = 1.0f; }

  uint16_t limit(int64_t remaining, float counts_per_second, uint32_t duration_ms,
                 uint16_t low, uint16_t high) {
    if (duration_ms == 0) return high;
    if (remaining <= 0) return 0;
    if (start_distance_ == 0) {
      // Use current speed to choose the entry point, then retain that distance.
      const float estimate = counts_per_second * (duration_ms / 1000.0f);
      const float approach = estimate > 114.0f ? estimate : 114.0f;
      if (remaining > approach) return high;
      start_distance_ = remaining;
    }
    float ratio = static_cast<float>(remaining) / start_distance_;
    if (ratio > 1.0f) ratio = 1.0f;
    const float curve = ratio * ratio * (3.0f - 2.0f * ratio);
    if (curve < fraction_) fraction_ = curve;
    return static_cast<uint16_t>(low + (high - low) * fraction_ + 0.5f);
  }

 private:
  int64_t start_distance_ = 0;
  float fraction_ = 1.0f;
};
