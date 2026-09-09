#include <assert.h>
#include "prod/shaft_jog.h"

int main() {
  ShaftJog jog;
  // A slow ramp may not move immediately; protections resume after startup.
  jog.target = 1000;
  jog.begin(0, 1, 0, 30000, 3000);
  assert(jog.update(0, 500) == ShaftJog::Result::Moving);
  assert(jog.update(0, 2999) == ShaftJog::Result::Moving);
  assert(jog.update(0, 3000) == ShaftJog::Result::Stalled);
  jog.begin(0, 1, 0, 30000, 3000);
  assert(jog.update(10, 2900) == ShaftJog::Result::Moving);
  assert(jog.update(10, 3000) == ShaftJog::Result::Moving);
  assert(jog.update(10, 3400) == ShaftJog::Result::Stalled);
  jog.begin(0, 1, 0, 30000, 3000);
  assert(jog.update(-20, 100) == ShaftJog::Result::WrongDirection);
  jog.begin(0, 1, 0, 30000, 3000);
  assert(jog.update(1000, 100) == ShaftJog::Result::Reached);
  // Saved-limit runs use an absolute target and a longer bounded run time.
  jog.target = -4096;
  jog.begin(0, -1, 0, 30000);
  assert(jog.update(-100, 100) == ShaftJog::Result::Moving);
  for (uint32_t t = 200; t <= 3000; t += 100)
    assert(jog.update(-static_cast<int64_t>(t), t) == ShaftJog::Result::Moving);
  assert(jog.update(-4100, 3100) == ShaftJog::Result::Reached);
  jog.target = 0;
  jog.begin(-4096, 1, 0, 30000);
  assert(jog.update(-4000, 100) == ShaftJog::Result::Moving);
  assert(jog.update(3, 200) == ShaftJog::Result::Reached);
  jog.target = 100000;
  jog.begin(0, 1, 0, 30000);
  for (uint32_t t = 100; t < 30000; t += 100)
    assert(jog.update(t, t) == ShaftJog::Result::Moving);
  assert(jog.update(30000, 30000) == ShaftJog::Result::Timeout);
  // CLOSE must move toward decreasing counts, OPEN toward increasing counts.
  assert(ShaftJog::kCloseEncoderSign == -1);
  jog.adjust(1000, -1, false);
  jog.begin(1000, ShaftJog::kCloseEncoderSign, 0);
  assert(jog.update(950, 100) == ShaftJog::Result::Moving);
  assert(jog.update(886, 200) == ShaftJog::Result::Reached);
  jog.adjust(1000, 1, false);
  jog.begin(1000, -ShaftJog::kCloseEncoderSign, 0);
  assert(jog.update(1050, 100) == ShaftJog::Result::Moving);
  assert(jog.update(1114, 200) == ShaftJog::Result::Reached);
  jog.begin(1000, -ShaftJog::kCloseEncoderSign, 0);
  assert(jog.update(980, 100) == ShaftJog::Result::WrongDirection);
  assert(jog.adjust(4000, 1, false) == 1);
  assert(jog.target == 4114);  // Cross the 4095 -> 0 angle wrap, unwrapped.
  jog.begin(4000, 1, 0);
  assert(jog.update(4096, 100) == ShaftJog::Result::Moving);
  assert(jog.update(4120, 150) == ShaftJog::Result::Reached);
  jog.stop(4120);
  assert(jog.target == 4120);

  assert(jog.adjust(4120, -1, false) == -1);
  assert(jog.target == 4006);
  jog.begin(4120, -1, 0);
  assert(jog.update(4020, 100) == ShaftJog::Result::Moving);
  assert(jog.update(4000, 150) == ShaftJog::Result::Reached);

  jog.adjust(0, 1, false);
  jog.begin(0, 1, 0);
  assert(jog.update(-17, 50) == ShaftJog::Result::WrongDirection);
  jog.begin(0, 1, 0);
  assert(jog.update(0, 499) == ShaftJog::Result::Moving);
  assert(jog.update(0, 500) == ShaftJog::Result::Stalled);
  jog.begin(0, 1, 0);
  for (int i = 1; i < 20; ++i)
    assert(jog.update(i * 4, i * 100) == ShaftJog::Result::Moving);
  assert(jog.update(80, 2000) == ShaftJog::Result::Timeout);

  jog.adjust(0, 3, false);  // Batched wheel detents must not be lost.
  assert(jog.target == 342);
  assert(jog.adjust(50, -1, true) == 1);
  assert(jog.target == 228);  // Subtract from target, not current position.
  assert(jog.adjust(50, -2, true) == -1);
  assert(jog.target == 0);
  jog.begin(50, -1, 100);
  assert(jog.update(-2, 200) == ShaftJog::Result::Reached);
  jog.stop(-2);
  jog.adjust(-2, 1, false);
  assert(jog.target == 112);  // New move starts at stopped position.

  jog.adjust(0, 100, false);
  assert(jog.target == 2048);
  jog.adjust(0, -100, false);
  assert(jog.target == -2048);
  jog.begin(0, -1, UINT32_MAX - 200);
  assert(jog.update(0, 300) == ShaftJog::Result::Stalled);
}
