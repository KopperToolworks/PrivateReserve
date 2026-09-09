#pragma once

#include <stdint.h>

// Position is relative to the open marker (zero). The closed span is signed.
inline uint8_t travelPositionPercent(int32_t position, int32_t closed_span) {
  if (closed_span == 0) return 0;
  const int64_t pct = (static_cast<int64_t>(position) * 100) / closed_span;
  return pct < 0 ? 0 : pct > 100 ? 100 : static_cast<uint8_t>(pct);
}
