#pragma once

#include <stdint.h>

// Bench position steps, in unwrapped AS5600 counts (4096 per revolution).
class ShaftJog {
 public:
  static constexpr int32_t kStep = 114;  // 10.02 degrees
  // This bench assembly decreases encoder counts when commanded CLOSE.
  static constexpr int kCloseEncoderSign = -1;
  enum class Result { Moving, Reached, WrongDirection, Stalled, Timeout };

  int adjust(int64_t current, int32_t detents, bool active) {
    if (!active) target = current;
    target += static_cast<int64_t>(detents) * kStep;
    if (target > current + 2048) target = current + 2048;
    if (target < current - 2048) target = current - 2048;
    return target > current ? 1 : target < current ? -1 : 0;
  }
  void begin(int64_t current, int direction, uint32_t now, uint32_t max_ms = 2000,
             uint32_t startup_ms = 0) {
    start_ = current;
    direction_ = direction;
    best_ = 0;
    started_ = progress_at_ = now;
    max_ms_ = max_ms;
    startup_ms_ = startup_ms;
  }
  Result update(int64_t current, uint32_t now) {
    if ((target - current) * direction_ <= 2) return Result::Reached;
    const int64_t progress = (current - start_) * direction_;
    if (progress < -16 || progress < best_ - 16) return Result::WrongDirection;
    if (progress >= best_ + 4) {
      best_ = progress;
      progress_at_ = now;
    }
    if (now - started_ >= max_ms_) return Result::Timeout;
    if (now - started_ >= startup_ms_ && now - progress_at_ >= 500)
      return Result::Stalled;
    return Result::Moving;
  }
  void stop(int64_t current) { target = current; }
  int64_t target = 0;

 private:
  int64_t start_ = 0, best_ = 0;
  int direction_ = 1;
  uint32_t started_ = 0, progress_at_ = 0;
  uint32_t max_ms_ = 2000;
  uint32_t startup_ms_ = 0;
};
