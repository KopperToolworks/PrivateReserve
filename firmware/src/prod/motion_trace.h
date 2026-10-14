#pragma once
#include <stdint.h>
#include <stddef.h>

// Observational only: no motor commands, storage writes, or control thresholds.
class MotionTrace {
 public:
  static constexpr size_t kCapacity = 3000;
  struct Sample {
    uint32_t ms;
    int32_t counts;
    float counts_per_second;
    float amps;
    uint16_t pwm;
    uint8_t phase, fault, direction, flags;
  };
  enum class State { Idle, Armed, Recording, Frozen };
  // flags: OPEN=1, CLOSE=2, encoder healthy=4, position trusted=8,
  // speed valid=16, forced/bench switches=32.
  void arm() { state_ = State::Armed; size_ = 0; reason_ = "waiting for move"; baseline_ = false; }
  void freeze(const char* reason = "manual") { state_ = State::Frozen; reason_ = reason; }
  State state() const { return state_; }
  size_t size() const { return size_; }
  const Sample& sample(size_t i) const { return samples_[i]; }
  const char* reason() const { return reason_; }
  const char* label() const {
    switch (state_) {
      case State::Idle: return "idle";
      case State::Armed: return "armed";
      case State::Recording: return "recording";
      default: return "frozen";
    }
  }
  void update(uint32_t now, int32_t count, float amps, uint16_t pwm,
              uint8_t phase, uint8_t fault, uint8_t direction, uint8_t flags, bool running) {
    if (state_ == State::Armed) {
      if (!running) return;
      state_ = State::Recording;
      start_ = now; tail_ = false; reason_ = "recording";
    }
    if (state_ != State::Recording) return;
    if (!running && !tail_) { tail_ = true; stopped_ = now; }
    // A new move is included in the same capture, and resets the settling tail.
    if (running) tail_ = false;
    const bool event = baseline_ && ((pwm == 0) != (last_pwm_ == 0) || fault != last_fault_);
    if (!baseline_ || now - last_ms_ >= 20 || event) {
      const uint32_t dt = now - last_ms_;
      const bool healthy = (flags & 4) != 0;
      const bool speed_valid = baseline_ && healthy && last_healthy_ && !invalid_since_ && dt > 0;
      Sample& s = samples_[size_++];
      s = {now - start_, count,
           speed_valid ? float(int64_t(count) - last_count_) * 1000.0f / dt : 0.0f,
           amps, pwm, phase, fault, direction, uint8_t(flags | (speed_valid ? 16 : 0))};
      baseline_ = true; last_ms_ = now; last_count_ = count;
      last_pwm_ = pwm; last_fault_ = fault; last_healthy_ = healthy; invalid_since_ = false;
      if (size_ == kCapacity) { freeze("buffer full"); return; }
    }
    if (!(flags & 4)) invalid_since_ = true;
    if (tail_ && now - stopped_ >= 3000) freeze("3 seconds after stop");
  }
 private:
  Sample samples_[kCapacity] = {};
  size_t size_ = 0;
  State state_ = State::Idle;
  const char* reason_ = "not armed";
  uint32_t start_ = 0, last_ms_ = 0, stopped_ = 0;
  int32_t last_count_ = 0;
  uint16_t last_pwm_ = 0;
  uint8_t last_fault_ = 0;
  bool baseline_ = false, tail_ = false, last_healthy_ = false, invalid_since_ = false;
};
extern MotionTrace motionTrace;
