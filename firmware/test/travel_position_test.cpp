#include <assert.h>
#include "prod/travel_position.h"

int main() {
  for (int32_t position = 0; position <= 4096; position += 256) {
    assert(travelPositionPercent(position, 4096) == position * 100 / 4096);
    assert(travelPositionPercent(-position, -4096) == position * 100 / 4096);
  }
  assert(travelPositionPercent(-1, 0) == 0);
  assert(travelPositionPercent(-500, 1000) == 0);
  assert(travelPositionPercent(500, -1000) == 0);
  assert(travelPositionPercent(1500, 1000) == 100);
  assert(travelPositionPercent(-1500, -1000) == 100);
  assert(travelPositionPercent(INT32_MAX / 2, INT32_MAX) == 49);
  assert(travelPositionPercent(INT32_MIN / 2, INT32_MIN) == 50);
}
