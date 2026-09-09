#include <assert.h>
#include <initializer_list>
#include "prod/count_jog.h"

int main() {
  CountJog jog;
  for (int sign : {1, -1}) {
    jog.begin(4000, 0);
    int64_t remaining = 128;
    remaining -= jog.advance(4000 + sign * 64, 100);
    assert(remaining == 64);
    assert(jog.advance(4000 + sign * 64, 110) == 0); // Repeated UART sample.
    assert(jog.advance(4000 + sign * 60, 120) == 0); // Backtrack / jitter.
    assert(jog.advance(4000 + sign * 64, 130) == 0);
    remaining -= jog.advance(4000 + sign * 128, 200);
    assert(remaining == 0); // Includes positive raw-angle wrap, unwrapped.
  }
  jog.begin(4128, 200); // Restart baseline after relay reversal.
  assert(jog.advance(4096, 250) == 32);
  assert(!jog.stalled(749));
  assert(jog.stalled(750));
  jog.begin(0, 0);
  for (uint32_t t = 100; t <= 10000; t += 100) {
    jog.advance(t, t);
    assert(!jog.stalled(t));
  }
  assert(jog.timedOut(10000));
  jog.begin(0, UINT32_MAX - 200);
  assert(!jog.stalled(298));
  assert(jog.stalled(299));
}
