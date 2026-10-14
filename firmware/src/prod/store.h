#pragma once

#include "types.h"
#include "drift.h"

class Store {
 public:
  bool begin();
  bool saveDrift();
  void syncDriftGeometry();
  DriftRecord drift;
  uint32_t drift_unsaved = 0;
  void load();
  bool saveSettings(const Settings& s);
  bool persistSettings();
  bool saveCal(const CalRecord& c);
  bool saveTable(bool loaded, const LoadTable& t);
  bool eraseTables();
  bool eraseCal();
  bool factoryErase();
  bool clearStaWifi();

  bool networking_active = false; // Boot-latched; changes take effect after restart.
  Settings settings;
  Settings pending;
  CalRecord cal;
  LoadTable empty_table;
  LoadTable loaded_table;
  uint8_t dirty_settings = 0;
  char reject[48] = "";

  bool somReady() const;
  bool tablesArmed() const;
  const LoadTable* armedTable() const;
  void markTablesStale();
  void copyPendingFromLive();
  int32_t derivedStepsPerInch() const;
  int32_t springWindupCounts() const;
  uint32_t springInrushSkipMs() const;
};

extern Store store;

inline void Store::syncDriftGeometry() {
  uint32_t hash = 2166136261u;
  auto mix = [&](uint32_t v) { hash = (hash ^ v) * 16777619u; };
  mix(cal.close_edge_counts); mix(cal.open_release_offset); mix(cal.close_release_offset);
  mix(cal.seated_counts); mix(cal.open_marker_ok); mix(cal.close_marker_ok);
  mix(cal.open_release_ok); mix(cal.close_release_ok); mix(cal.direction_ok);
  mix(settings.pwm_min_duty); mix(settings.pwm_max_duty); mix(settings.pwm_creep_duty);
  mix(settings.move_accel_ms); mix(settings.move_decel_ms); mix(settings.switch_debounce_ms);
  mix(settings.direction_invert); mix(settings.close_limit_to_seated); mix(settings.open_limit_to_open);
  if (drift.version != 1 || drift.signature != hash) {
    drift = DriftRecord{}; drift.signature = hash; drift_unsaved = 20;
  }
}
