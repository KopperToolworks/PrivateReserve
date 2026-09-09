#pragma once
#include <assert.h>
#include "prod/door.h"
#include "config.h"

uint32_t test_ms = 1000;
int test_pins[64];
int test_adc = 2048;
uint16_t test_duty = 0;
uint16_t test_raw = 2000;
bool test_encoder_ok = true;
Store store;
bool Store::somReady() const { return false; }
const LoadTable* Store::armedTable() const { return nullptr; }
int32_t Store::derivedStepsPerInch() const {
  return cal.stroke_ok && cal.open_marker_ok && cal.close_marker_ok
      ? markerCountsPerInch(cal.close_edge_counts, settings.stroke_inches) : 0;
}
bool As5600Sensor::update() {
  ok_ = test_encoder_ok;
  raw_angle_ = test_raw;
  status_ = 0x20;
  return ok_;
}

As5600Sensor encoder;
void tick(bool progress = true) {
  test_ms += 10;
  if (progress && door.duty()) test_raw = (test_raw - 1) & 4095;
  door.update();
}
void setupDoor() {
  door = Door{};
  store = Store{};
  test_ms = 1000;
  test_adc = 2048;
  test_encoder_ok = true;
  test_raw = 2000;
  for (auto& pin : test_pins) pin = HIGH;
  encoder.update();
  door.begin(&encoder);
  door.setLimitBenchNo(true);
  door.setOriginHere();
  store.cal.direction_ok = store.cal.open_marker_ok = store.cal.close_marker_ok = true;
  store.cal.stroke_ok = true;
  store.cal.close_edge_counts = 10000;
  store.settings.stroke_inches = 32;
  // Move manually into the span, away from both end markers.
  test_raw = 3000;
  tick(false);
}
void reachPoweredPhase() {
  for (int n = 0; n < 100 && door.phase() != DoorPhase::Calibrating; ++n) {
    assert(door.duty() == 0);
    tick();
  }
  assert(door.phase() == DoorPhase::Calibrating);
  assert(door.duty() == kSpringTakeupDuty);
}
