#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

// Stored separately from geometry/settings. Signed, pre-resync marker errors.
struct DriftSummary {
  uint32_t n = 0;
  double mean = 0, m2 = 0;
  int32_t low = 0, high = 0, last = 0;
  void add(int32_t x) {
    if (!n) low = high = x;
    low = std::min(low, x); high = std::max(high, x); last = x;
    const double delta = x - mean;
    ++n; mean += delta / n; m2 += delta * (x - mean);
  }
  double sigma() const { return n > 1 ? std::sqrt(std::max(0.0, m2 / (n - 1))) : 0; }
  int32_t suggestion(int32_t floor) const {
    return static_cast<int32_t>(std::min(2147483647.0,
        std::ceil(std::max(double(floor), std::max(std::fabs(double(low)),
        std::max(std::fabs(double(high)), std::fabs(mean) + 3 * sigma()))))));
  }
};
struct DriftWindow {
  int32_t values[50] = {};
  uint8_t size = 0, next = 0;
  void add(int32_t x) { values[next] = x; next = (next + 1) % 50; if (size < 50) ++size; }
  DriftSummary summary() const {
    DriftSummary s;
    for (int i = 0; i < size; ++i) s.add(values[(next + 50 - size + i) % 50]);
    return s;
  }
};
struct DriftRecord {
  uint32_t version = 1, signature = 0;
  DriftSummary baseline[2]; // OPEN, CLOSE; only changed by explicit acceptance.
  DriftWindow recent[2];
  uint32_t completed = 0, rejected = 0;
  int32_t last_rejected = 0;
  uint8_t last_fault = 0;
  bool baseline_ok = false;
  void record(bool open, int32_t error) { recent[open ? 0 : 1].add(error); ++completed; }
};
