#pragma once

#include <stdint.h>

// The open marker is zero; the closed marker may be on either side of zero.
// Calibration establishes new bounds, so old bounds cannot constrain its seek.
inline bool travelLimitExceeded(int32_t position, int32_t closed_span,
                                int32_t margin, bool opening,
                                bool calibrating) {
  if (calibrating || closed_span == 0) return false;
  const int64_t sign = closed_span < 0 ? -1 : 1;
  const int64_t progress = sign * position;
  const int64_t span = sign * closed_span;
  const int64_t cap = margin > 0 ? margin : 0;
  return opening ? progress < -cap : progress > span + cap;
}
