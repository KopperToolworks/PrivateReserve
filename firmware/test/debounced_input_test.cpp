#include <assert.h>
#include "prod/debounced_input.h"

int main() {
  DebouncedInput input;
  for (uint32_t t = 0; t < 100; ++t) assert(!input.update(false, t, 25));
  for (uint32_t t = 100; t < 125; ++t) assert(!input.update(true, t, 25));
  assert(input.update(true, 125, 25));
  assert(input.pressed);
  // Fast idle polling must allow a continuous hold, with no repeated edges.
  for (uint32_t t = 126; t < 1000; ++t) {
    assert(!input.update(true, t, 25));
    assert(input.pressed);
  }
  assert(!input.update(false, 1000, 25));
  assert(!input.update(true, 1005, 25)); // Release bounce.
  assert(!input.update(false, 1010, 25));
  assert(!input.update(false, 1034, 25));
  assert(input.update(false, 1035, 25));
  assert(!input.pressed);
  DebouncedInput wrap;
  assert(!wrap.update(true, UINT32_MAX - 10, 25));
  assert(!wrap.update(true, 13, 25));
  assert(wrap.update(true, 14, 25));
}
