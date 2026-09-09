#pragma once

#include <stdint.h>

// Bench travel measurement: relay direction need not match encoder polarity.
class CountJog {
 public:
  void begin(int64_t position, uint32_t now) {
    start_ = position;
    furthest_ = progress_mark_ = 0;
    started_ = progress_at_ = now;
  }

  int64_t advance(int64_t position, uint32_t now) {
    const int64_t delta = position - start_;
    const int64_t distance = delta < 0 ? -delta : delta;
    if (distance <= furthest_) return 0;
    const int64_t progress = distance - furthest_;
    furthest_ = distance;
    if (furthest_ >= progress_mark_ + 4) {
      progress_mark_ = furthest_;
      progress_at_ = now;
    }
    return progress;
  }

  bool stalled(uint32_t now) const { return now - progress_at_ >= 500; }
  bool timedOut(uint32_t now) const { return now - started_ >= 10000; }

 private:
  int64_t start_ = 0, furthest_ = 0, progress_mark_ = 0;
  uint32_t started_ = 0, progress_at_ = 0;
};
