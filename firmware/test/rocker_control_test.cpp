#include <assert.h>
#include "prod/rocker_control.h"

int main() {
  using A = RockerControl::Action;
  RockerControl r;
  assert(r.update(true, false, true, false, false, 100) == A::Open);
  assert(r.update(false, false, true, true, true, 499) == A::None);
  // A new same-direction press stops, regardless of how long it stays down.
  assert(r.update(true, false, true, true, true, 600) == A::FastStop);
  assert(r.update(true, false, true, false, true, 1200) == A::None);
  assert(r.update(false, false, true, false, true, 1300) == A::None);
  assert(r.update(false, true, true, false, true, 1400) == A::Close);
  assert(r.update(false, true, true, true, false, 1800) == A::None);
  assert(r.update(false, false, true, true, false, 1801) == A::Stop);
  // Opposite-direction commands share the same tap/hold semantics.
  assert(r.update(true, false, true, true, false, 2000) == A::Open);
  assert(r.update(false, false, true, true, true, 2100) == A::None);
  assert(r.update(false, true, true, true, true, 2200) == A::Close);
  assert(r.update(false, false, true, true, false, 2600) == A::Stop);
  // Conflicting inputs stop; clearing one does not restart from a held level.
  assert(r.update(true, true, true, true, true, 3000) == A::ConflictStop);
  assert(r.update(true, true, true, false, true, 3100) == A::None);
  assert(r.update(true, false, true, false, true, 3200) == A::None);
  assert(r.update(false, true, true, false, true, 3250) == A::None);
  assert(r.update(false, false, true, false, true, 3300) == A::None);
  assert(r.update(true, false, false, false, true, 3400) == A::None);
  assert(r.update(true, false, true, false, true, 3500) == A::None);
  r.reset(false, false);
  assert(r.update(true, false, true, false, true, UINT32_MAX - 100) == A::Open);
  assert(r.update(false, false, true, true, true, 299) == A::Stop);
}
