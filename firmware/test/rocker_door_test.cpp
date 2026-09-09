#include "support/door_fixture.h"

void beginOpen() {
  setupDoor();
  store.settings.move_accel_ms = 400;
  store.settings.move_decel_ms = 600;
  door.requestRocker(Travel::Open);
  for (int i = 0; i < 150 && door.phase() != DoorPhase::Cruise; ++i) tick();
  assert(door.phase() == DoorPhase::Cruise);
}
void expectRampStop(uint32_t duration) {
  const uint32_t started = test_ms;
  uint16_t last = door.duty();
  while (door.running() && test_ms - started < duration + 100) {
    tick();
    assert(door.duty() <= last);
    last = door.duty();
  }
  assert(door.idle() && door.duty() == 0);
  assert(test_ms - started == duration);
}
int main() {
  beginOpen();
  door.requestControlledStop(false);
  expectRampStop(600);
  beginOpen();
  door.requestRocker(Travel::Open);
  expectRampStop(300);

  // Stopping partway through acceleration must never increase PWM.
  setupDoor();
  door.requestRocker(Travel::Open);
  while (door.duty() == 0) tick();
  assert(door.duty() < store.settings.pwm_max_duty);
  door.requestControlledStop(true);
  expectRampStop(store.settings.move_decel_ms / 2);

  beginOpen();
  const bool relay_before = door.k1Open();
  door.requestRocker(Travel::Close);
  const uint32_t reversing = test_ms;
  uint16_t previous = door.duty();
  while (door.phase() == DoorPhase::RampDown) {
    tick();
    assert(door.duty() <= previous);
    assert(door.k1Open() == relay_before);
    previous = door.duty();
  }
  assert(test_ms - reversing == 600);
  assert(door.phase() == DoorPhase::DecayWait && door.duty() == 0);
  test_adc = 2080; // Current above 0.15 A, below the hard-current threshold.
  for (int i = 0; i < 20; ++i) {
    tick();
    assert(door.phase() == DoorPhase::DecayWait);
    assert(door.k1Open() == relay_before && door.duty() == 0);
  }
  test_adc = 2048;
  while (door.direction() != Travel::Close) {
    tick();
    assert(door.duty() == 0);
  }
  while (door.duty() == 0) tick();
  assert(door.phase() == DoorPhase::RampUp);
  assert(door.duty() <= store.settings.pwm_min_duty + 1);

  // Releasing a held reversal cancels restart, both during ramp and blanking.
  beginOpen();
  door.requestRocker(Travel::Close);
  for (int i = 0; i < 20; ++i) tick();
  door.requestControlledStop(false);
  expectRampStop(400);
  assert(door.direction() == Travel::Open);
  beginOpen();
  door.requestRocker(Travel::Close);
  while (door.phase() == DoorPhase::RampDown) tick();
  door.requestControlledStop(false);
  for (int i = 0; i < 80; ++i) tick();
  assert(door.idle() && door.direction() == Travel::Open && door.duty() == 0);

  // A fault or physical limit during deceleration removes the pending reversal.
  beginOpen();
  door.requestRocker(Travel::Close);
  test_encoder_ok = false;
  tick();
  assert(door.fault() == FaultId::SensorFault && door.duty() == 0);
  test_encoder_ok = true;
  door.acknowledgeFault();
  for (int i = 0; i < 100; ++i) tick();
  assert(door.idle() && door.direction() == Travel::Open);
  beginOpen();
  door.requestRocker(Travel::Close);
  door.setOpenMarkForce(true);
  tick();
  assert(door.idle() && door.duty() == 0 && door.direction() == Travel::Open);
}
