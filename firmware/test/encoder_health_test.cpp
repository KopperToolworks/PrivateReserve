#include <assert.h>
#include "prod/encoder_health.h"

int main() {
  // A detected weak magnet is usable for NO bench calibration only.
  assert(encoderMotionHealthy(true, true, true, false, true, true));
  assert(!encoderMotionHealthy(true, true, true, false, false, true));
  assert(!encoderMotionHealthy(true, true, true, false, true, false));
  // Neither bench mode nor calibration can excuse stale data or a missing magnet.
  assert(!encoderMotionHealthy(false, true, true, false, true, true));
  assert(!encoderMotionHealthy(true, false, true, false, true, true));
  assert(!encoderMotionHealthy(true, true, false, true, true, true));
  assert(!encoderMotionHealthy(true, true, true, true, true, true));
  assert(encoderMotionHealthy(true, true, false, false, false, false));
}
