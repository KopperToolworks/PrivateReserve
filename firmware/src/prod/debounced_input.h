#pragma once
#include <stdint.h>

class DebouncedInput {
 public:
  bool update(bool raw, uint32_t now, uint32_t delay_ms) {
    if (raw != candidate_) {
      candidate_ = raw;
      changed_at_ = now;
    }
    if (candidate_ != pressed && now - changed_at_ >= delay_ms) {
      pressed = candidate_;
      return true;
    }
    return false;
  }
  bool pressed = false;
 private:
  bool candidate_ = false;
  uint32_t changed_at_ = 0;
};
