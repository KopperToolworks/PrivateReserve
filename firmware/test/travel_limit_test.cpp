#include <assert.h>
#include <stdint.h>
#include <initializer_list>
#include "prod/travel_limit.h"

int main() {
  for (int sign : {1, -1}) {
    const int32_t span = sign * 483;
    // The same physical positions must behave identically for either polarity.
    for (int32_t p : {0, 100, 483}) {
      assert(!travelLimitExceeded(sign * p, span, 220, true, false));
      assert(!travelLimitExceeded(sign * p, span, 220, false, false));
    }
    assert(!travelLimitExceeded(sign * -220, span, 220, true, false));
    assert(travelLimitExceeded(sign * -221, span, 220, true, false));
    assert(!travelLimitExceeded(sign * 703, span, 220, false, false));
    assert(travelLimitExceeded(sign * 704, span, 220, false, false));
    // Recovery toward the span remains possible outside the opposite end.
    assert(!travelLimitExceeded(sign * -221, span, 220, false, false));
    assert(!travelLimitExceeded(sign * 704, span, 220, true, false));
    // Recalibration can seek past either obsolete bound, without erasing it.
    assert(!travelLimitExceeded(sign * -1000, span, 220, true, true));
    assert(!travelLimitExceeded(sign * 1000, span, 220, false, true));
  }
  assert(!travelLimitExceeded(1000, 0, 220, false, false));
  assert(!travelLimitExceeded(INT32_MIN, INT32_MIN, 220, false, false));
  assert(travelLimitExceeded(INT32_MAX, INT32_MIN, 220, true, false));
}
