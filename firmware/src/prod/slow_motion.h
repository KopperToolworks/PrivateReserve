#pragma once
#include <algorithm>
#include <cmath>
#include <stdint.h>

// Per-move reference; never persisted or learned downward during an approach.
// Independent encoder windows avoid treating individual UART frames as speed.
class SlowMotion {
 public:
  void reset() { *this = SlowMotion{}; }
  bool update(uint32_t now, int32_t count, int sign, uint16_t duty,
              bool eligible, bool learn, int32_t jitter) {
    if (!eligible || !duty) { reset(); return false; }
    if (!started_) {
      started_ = true; time_ = now; count_ = count; min_duty_ = duty;
      learn_window_ = learn; return false;
    }
    min_duty_ = std::min(min_duty_, duty);
    learn_window_ = learn_window_ && learn;
    const uint32_t dt = now - time_;
    if (dt < 100) return false;
    if (dt > 250) { reset(); return false; } // No inference across missing updates.
    const int64_t progress = (int64_t(count) - count_) * sign;
    measured_ = float(progress) * 1000.f / dt;
    const float normalized = measured_ / min_duty_;
    const bool learn_this = learn_window_;
    time_ = now; count_ = count;
    const uint16_t window_duty = min_duty_;
    min_duty_ = duty; learn_window_ = learn;
    if (!ready_) {
      if (!learn_this || progress < std::max<int32_t>(32, jitter * 4)) {
        samples_ = 0; sum_ = 0; return false;
      }
      if (samples_ && (normalized < mean_ * .8f || normalized > mean_ * 1.2f)) {
        samples_ = 0; sum_ = 0;
      }
      sum_ += normalized; ++samples_; mean_ = sum_ / samples_;
      if (samples_ >= 6) { ready_ = true; reference_ = mean_; }
      return false;
    }
    expected_ = reference_ * window_duty;
    // Require enough expected travel to distinguish slowing from encoder noise.
    if (expected_ * dt / 1000.f > std::max<int32_t>(16, jitter * 2) &&
        measured_ < expected_ * .55f) {
      slow_ms_ += dt;
    } else slow_ms_ = 0;
    return slow_ms_ >= 200;
  }
  bool ready() const { return ready_; }
  float measured() const { return measured_; }
  float expected() const { return expected_; }
 private:
  bool started_ = false, ready_ = false, learn_window_ = false;
  uint32_t time_ = 0, slow_ms_ = 0;
  int32_t count_ = 0;
  uint16_t min_duty_ = 0;
  unsigned samples_ = 0;
  float sum_ = 0, mean_ = 0, reference_ = 0, measured_ = 0, expected_ = 0;
};
