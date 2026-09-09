#include <assert.h>
#include "prod/saved_limit_drive.h"

int main() {
  SavedLimitDeceleration profile;
  assert(profile.limit(1000, 100, 3000, 50, 150) == 150);
  assert(profile.limit(300, 100, 3000, 50, 150) == 150);
  // Falling speed must not cancel deceleration or shorten its distance.
  assert(profile.limit(150, 10, 3000, 50, 150) == 100);
  assert(profile.limit(200, 10, 3000, 50, 150) == 100); // Backtracking.
  uint16_t last = 100;
  for (int remaining = 149; remaining > 0; --remaining) {
    const uint16_t duty = profile.limit(remaining, 0, 3000, 50, 150);
    assert(duty <= last && duty >= 50);
    last = duty;
  }
  assert(profile.limit(0, 0, 3000, 50, 150) == 0);
  assert(profile.limit(-1, 0, 3000, 50, 150) == 0);
  profile.reset();
  assert(profile.limit(300, 100, 3000, 50, 150) == 150);
  profile.reset();
  assert(profile.limit(100, 0, 3000, 50, 150) == 150);
  assert(profile.limit(50, 0, 3000, 50, 150) == 100);
  profile.reset();
  assert(profile.limit(50, 0, 0, 50, 150) == 150);
}
