#include <assert.h>
#include <cstddef>
#include <Preferences.h>
#include "prod/store.h"
#include "prod/spring_takeup.h"

std::map<std::string, std::vector<uint8_t>> test_nvs;

int main() {
  Settings settings;
  settings.stroke_inches = 32;
  CalRecord cal;
  cal.direction_ok = cal.open_marker_ok = cal.close_marker_ok = cal.stroke_ok = true;
  cal.close_edge_counts = -20480;
  cal.table_empty_ok = true;
  Preferences fake;
  fake.putBytes("set", &settings, sizeof(settings));
  // A real legacy blob ends immediately before the appended spring fields.
  fake.putBytes("cal", &cal, offsetof(CalRecord, spring_windup_ok));
  store.load();
  assert(store.cal.open_marker_ok && store.cal.close_marker_ok);
  assert(store.cal.close_edge_counts == -20480);
  assert(!store.cal.stroke_ok && !store.cal.spring_windup_ok);
  assert(store.cal.table_empty_stale);
  store.cal.stroke_ok = true;
  assert(store.derivedStepsPerInch() == 640);
  store.cal.spring_windup_ok = true;
  store.cal.spring_windup_inches = 0.5f;
  store.cal.spring_windup_counts = 320;
  store.cal.spring_windup_duty = kSpringTakeupDuty;
  assert(store.saveCal(store.cal));
  store.cal = CalRecord{};
  store.load();
  assert(store.cal.spring_windup_ok && store.cal.spring_windup_counts == 320);
  assert(store.cal.spring_windup_inches == 0.5f);
  store.cal.spring_windup_duty = 123;
  store.saveCal(store.cal);
  store.load();
  assert(!store.cal.spring_windup_ok && store.cal.table_empty_stale);
}
