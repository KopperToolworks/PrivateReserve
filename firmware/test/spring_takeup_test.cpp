#include <assert.h>
#include <limits>
#include "prod/spring_takeup.h"

int main() {
  assert(markerCountsPerInch(20480, 32) == 640);
  assert(markerCountsPerInch(-20480, 32) == 640);
  assert(markerCountsPerInch(0, 32) == 0);
  assert(markerCountsPerInch(1000, 0) == 0);
  assert(markerCountsPerInch(1000, std::numeric_limits<float>::quiet_NaN()) == 0);
  assert(springTakeupCounts(0.5f, 640) == 320);
  assert(springTakeupCounts(1.0f / 16, 640) == 40);
  assert(springTakeupCounts(0, 640) == 0); // A rigid coupling can measure zero.
  assert(springTakeupCounts(0.5f, 0) == -1);
  assert(springTakeupCounts(3, 640) == -1);
  assert(springTakeupCounts(std::numeric_limits<float>::infinity(), 640) == -1);
  SpringTakeupPulse pulse;
  pulse.begin();
  // Relay waiting time is not part of the powered pulse.
  assert(!pulse.expired(9000));
  assert(!pulse.expired(10499));
  assert(pulse.expired(10500));
  assert(pulse.complete && !pulse.active);
  pulse.begin();
  assert(!pulse.expired(12000));
  pulse.stop(); // Button, limit, and fault cancellation cannot count as success.
  assert(!pulse.expired(14000));
  assert(!pulse.complete);
  pulse.begin();
  assert(!pulse.expired(UINT32_MAX - 100));
  assert(!pulse.expired(1398));
  assert(pulse.expired(1399));
}
