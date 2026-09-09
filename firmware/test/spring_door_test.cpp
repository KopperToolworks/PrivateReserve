#include "support/door_fixture.h"

int main() {
  setupDoor();
  assert(door.startSpringTakeup());
  reachPoweredPhase();
  const uint32_t powered_at = test_ms;
  while (door.running()) tick();
  assert(test_ms - powered_at == kSpringTakeupPulseMs);
  assert(door.idle() && door.duty() == 0 && door.springTakeupComplete());

  setupDoor();
  assert(door.startSpringTakeup());
  reachPoweredPhase();
  door.cancel();
  tick();
  assert(door.idle() && door.duty() == 0 && !door.springTakeupComplete());

  setupDoor();
  assert(door.startSpringTakeup());
  reachPoweredPhase();
  test_encoder_ok = false;
  tick();
  assert(door.fault() == FaultId::SensorFault && door.duty() == 0);
  assert(!door.springTakeupComplete());

  setupDoor();
  assert(door.startSpringTakeup());
  reachPoweredPhase();
  test_pins[pins::kLimitUpper] = LOW;
  for (int n = 0; n < 20; ++n) tick();
  assert(door.idle() && door.duty() == 0 && !door.springTakeupComplete());

  setupDoor();
  assert(door.startSpringTakeup());
  reachPoweredPhase();
  for (int n = 0; n < 60; ++n) tick(false);
  assert(door.fault() == FaultId::MotionStall && door.duty() == 0);
  assert(!door.springTakeupComplete());

  setupDoor();
  assert(door.startSpringTakeup());
  reachPoweredPhase();
  test_adc = 3000;
  for (int n = 0; n < 40; ++n) tick();
  assert(door.fault() == FaultId::HardOvercurrent && door.duty() == 0);
  assert(!door.springTakeupComplete());

  setupDoor();
  store.settings.move_timeout_ms = 400;
  assert(door.startSpringTakeup());
  reachPoweredPhase();
  for (int n = 0; n < 50; ++n) tick();
  assert(door.fault() == FaultId::MoveTimeout && door.duty() == 0);
  assert(!door.springTakeupComplete());

  setupDoor();
  door.setOpenMarkForce(true);
  assert(!door.startSpringTakeup() && door.duty() == 0);

  setupDoor();
  assert(door.startSpringTakeup());
  door.setOpenMarkForce(true); // Switch changes during relay setup.
  tick();
  assert(door.idle() && door.duty() == 0 && !door.springTakeupComplete());

  setupDoor();
  store.cal.stroke_ok = false;
  assert(!door.startSpringTakeup() && door.duty() == 0);
}
