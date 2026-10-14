#include "store.h"

#include <Preferences.h>
#include <cstring>
#include <vector>
#include <cstdio>

#if __has_include("wifi_secrets.h")
#include "wifi_secrets.h"
#define PR_HAS_WIFI_SECRETS 1
#else
#define PR_HAS_WIFI_SECRETS 0
#endif

Store store;

namespace {
Preferences nvs;
constexpr const char* kNs = "prsv";

bool saveBlob(const char* key, const void* data, size_t length, char* error, size_t cap) {
  if (nvs.getBytesLength(key) == length) {
    std::vector<uint8_t> old(length);
    if (nvs.getBytes(key, old.data(), length) == length && !memcmp(old.data(), data, length)) {
      error[0] = 0; return true;
    }
  }
  if (nvs.putBytes(key, data, length) != length) {
    snprintf(error, cap, "%s write failed; free entries %u", key, unsigned(nvs.freeEntries()));
    return false;
  }
  error[0] = 0; return true;
}

void clearTable(LoadTable& t) {
  t = LoadTable{};
}
}  // namespace

void Store::copyPendingFromLive() { pending = settings; }

int32_t Store::derivedStepsPerInch() const {
  if (cal.stroke_ok && settings.stroke_inches > 0.1f &&
      cal.seated_ok && cal.seated_counts != 0) {
    const int64_t span = cal.seated_counts < 0
                             ? -int64_t(cal.seated_counts)
                             : int64_t(cal.seated_counts);
    return static_cast<int32_t>(
        static_cast<float>(span) / settings.stroke_inches + 0.5f);
  }
  return cal.steps_per_inch;
}

int32_t Store::springWindupCounts() const {
  if (!cal.spring_windup_ok) {
    return 0;
  }
  if (cal.spring_windup_counts > 0) {
    return cal.spring_windup_counts;
  }
  const int32_t spi = derivedStepsPerInch();
  if (spi <= 0 || cal.spring_windup_inches <= 0.01f) {
    return 0;
  }
  return static_cast<int32_t>(cal.spring_windup_inches *
                                  static_cast<float>(spi) +
                              0.5f);
}

uint32_t Store::springInrushSkipMs() const {
  uint32_t ms = settings.obstruction_inrush_skip_ms;
  if (!cal.spring_windup_ok || cal.spring_windup_inches <= 0.01f) {
    return ms;
  }
  // Conservative: ~0.5 in/s at creep — spring slack clears before envelope.
  const float t_s = cal.spring_windup_inches / 0.5f;
  const uint32_t spring_ms = static_cast<uint32_t>(t_s * 1000.0f + 0.5f);
  return spring_ms > ms ? spring_ms : ms;
}

bool Store::tablesArmed() const {
  return cal.table_empty_ok && !cal.table_empty_stale &&
         empty_table.profile_tag == kLoadProfileTag;
}

bool Store::somReady() const {
  return cal.open_marker_ok && cal.close_marker_ok && cal.direction_ok &&
         tablesArmed();
}

const LoadTable* Store::armedTable() const {
  if (!tablesArmed()) {
    return nullptr;
  }
  return cal.table_loaded_ok && !cal.table_loaded_stale && loaded_table.profile_tag == kLoadProfileTag
             ? &loaded_table : &empty_table;
}

void Store::markTablesStale() {
  if (cal.table_empty_ok) {
    cal.table_empty_stale = true;
  }
  if (cal.table_loaded_ok) {
    cal.table_loaded_stale = true;
  }
}

bool Store::begin() {
  nvs.end();
  if (!nvs.begin(kNs, false, "prsv_nvs")) {
    snprintf(reject, sizeof(reject), "application NVS unavailable; USB migration");
    return false;
  }
  if (!nvs.getBool("migrated", false)) {
    Preferences legacy;
    // Opening RW permits a fresh installation with no old namespace. No old
    // records are modified, erased or migrated in place.
    if (!legacy.begin(kNs, false)) {
      snprintf(reject, sizeof(reject), "legacy NVS unavailable; migration stopped");
      return false;
    }
    const char* blobs[] = {"set", "cal", "tempty", "tload", "drift"};
    for (const char* key : blobs) {
      if (!legacy.isKey(key)) {
        if (nvs.isKey(key) && !nvs.remove(key)) return false;
        continue;
      }
      const size_t length = legacy.getBytesLength(key);
      if (!length || length > 8192) {
        snprintf(reject, sizeof(reject), "migration: invalid %s size", key); return false;
      }
      std::vector<uint8_t> bytes(length), verify(length);
      if (legacy.getBytes(key, bytes.data(), length) != length ||
          nvs.putBytes(key, bytes.data(), length) != length ||
          nvs.getBytes(key, verify.data(), length) != length || bytes != verify) {
        snprintf(reject, sizeof(reject), "migration: %s copy/verify failed", key); return false;
      }
    }
    for (const char* key : {"creep15", "move60"}) {
      const bool value = legacy.getBool(key, false);
      if (!nvs.putBool(key, value) || nvs.getBool(key, !value) != value) {
        snprintf(reject, sizeof(reject), "migration: %s flag failed", key); return false;
      }
    }
    // Commit last. Interrupted copies restart from the untouched legacy source.
    if (!nvs.putBool("migrated", true) || !nvs.getBool("migrated", false)) {
      snprintf(reject, sizeof(reject), "migration commit failed"); return false;
    }
  }
  load();
  reject[0] = 0;
  return true;
}

void Store::load() {
  settings = Settings{};
#if PR_HAS_WIFI_SECRETS
  if (kWifiSsid[0] != '\0' && strcmp(kWifiSsid, "YOUR_SSID") != 0) {
    strncpy(settings.wifi_sta_ssid, kWifiSsid, sizeof(settings.wifi_sta_ssid) - 1);
    strncpy(settings.wifi_sta_password, kWifiPassword,
            sizeof(settings.wifi_sta_password) - 1);
  }
#endif
  nvs.getBytes("set", &settings, sizeof(settings));
  // Upgrade the old bench creep default once, preserving custom settings and
  // allowing an operator to deliberately select 96 again after this upgrade.
  if (!nvs.getBool("creep15", false)) {
    if (settings.pwm_creep_duty != 96) {
      nvs.putBool("creep15", true);
    } else {
      settings.pwm_creep_duty = Settings{}.pwm_creep_duty;
      if (persistSettings()) {
        nvs.putBool("creep15", true);
      }
    }
  }
  // Installed-load marker seeks can exceed the old 30-second default.
  // Migrate once so later operator changes remain authoritative.
  if (!nvs.getBool("move60", false)) {
    if (settings.move_timeout_ms != 30000) {
      nvs.putBool("move60", true);
    } else {
      settings.move_timeout_ms = Settings{}.move_timeout_ms;
      if (persistSettings()) {
        nvs.putBool("move60", true);
      }
    }
  }
  if (strcmp(settings.wifi_ap_password, "reservebench1") == 0) {
    strncpy(settings.wifi_ap_password, "reserved",
            sizeof(settings.wifi_ap_password) - 1);
    settings.wifi_ap_password[sizeof(settings.wifi_ap_password) - 1] = 0;
    persistSettings();
  }
  cal = CalRecord{};
  nvs.getBytes("cal", &cal, sizeof(cal));
  nvs.getBytes("tempty", &empty_table, sizeof(empty_table));
  nvs.getBytes("tload", &loaded_table, sizeof(loaded_table));
  if (settings.ec11_hold_min_ms < 150 || settings.ec11_hold_min_ms > 3000) {
    settings.ec11_hold_min_ms = kEc11HoldMinMs;
  }
  if (settings.ec11_hold_max_ms < settings.ec11_hold_min_ms ||
      settings.ec11_hold_max_ms > 8000) {
    settings.ec11_hold_max_ms = kEc11HoldMaxMs;
  }
  if (settings.jog_step_ms < 200 || settings.jog_step_ms > 1000) {
    settings.jog_step_ms = 400;
  }
  if (settings.switch_debounce_ms > 500) {
    settings.switch_debounce_ms = 25;
  }
  if (settings.display_timeout_ms > 0 &&
      settings.display_timeout_ms < 10000) {
    settings.display_timeout_ms = 300000;
  }
  if (settings.door_pace > 100) {
    settings.door_pace = 50;
  }
  if (cal.format != 3 && cal.format != 4 && cal.format != 5 && cal.format != 6) {
    cal = CalRecord{};
    clearTable(empty_table);
    clearTable(loaded_table);
  }
  if (cal.format < 6) {
    cal.open_release_ok = cal.close_release_ok = false;
    cal.open_release_offset = cal.close_release_offset = 0;
    cal.format = 6;
  }
  if (cal.table_empty_ok && empty_table.profile_tag != kLoadProfileTag)
    cal.table_empty_stale = true;
  if (cal.table_loaded_ok && loaded_table.profile_tag != kLoadProfileTag)
    cal.table_loaded_stale = true;
  drift = DriftRecord{};
  if (nvs.getBytes("drift", &drift, sizeof(drift)) != sizeof(drift) ||
      drift.version != 1 || drift.recent[0].size > 50 || drift.recent[1].size > 50 ||
      drift.recent[0].next >= 50 || drift.recent[1].next >= 50) drift = DriftRecord{};
  for (const auto& baseline : drift.baseline) {
    if (baseline.n > 20 || !std::isfinite(baseline.mean) || !std::isfinite(baseline.m2) || baseline.m2 < 0) {
      drift = DriftRecord{}; break;
    }
  }
  syncDriftGeometry();
  pending = settings;
}

bool Store::saveSettings(const Settings& s) {
  settings = s;
  pending = s;
  return persistSettings();
}

bool Store::persistSettings() {
  return saveBlob("set", &settings, sizeof(settings), reject, sizeof(reject));
}

bool Store::saveCal(const CalRecord& c) {
  cal = c;
  return saveBlob("cal", &cal, sizeof(cal), reject, sizeof(reject));
}

bool Store::saveTable(bool loaded, const LoadTable& t) {
  if (!saveBlob(loaded ? "tload" : "tempty", &t, sizeof(t), reject, sizeof(reject)))
    return false;
  if (loaded) loaded_table = t;
  else empty_table = t;
  return true;
}

bool Store::eraseTables() {
  clearTable(empty_table);
  clearTable(loaded_table);
  cal.table_empty_ok = false;
  cal.table_loaded_ok = false;
  cal.table_empty_stale = false;
  cal.table_loaded_stale = false;
  nvs.remove("tempty");
  nvs.remove("tload");
  return saveCal(cal);
}

bool Store::eraseCal() {
  cal = CalRecord{};
  clearTable(empty_table);
  clearTable(loaded_table);
  nvs.remove("cal");
  nvs.remove("drift");
  drift = DriftRecord{}; drift_unsaved = 0;
  nvs.remove("tempty");
  nvs.remove("tload");
  return true;
}

bool Store::clearStaWifi() {
  memset(settings.wifi_sta_ssid, 0, sizeof(settings.wifi_sta_ssid));
  memset(settings.wifi_sta_password, 0, sizeof(settings.wifi_sta_password));
  return saveSettings(settings);
}

bool Store::factoryErase() {
  if (!nvs.clear() || !nvs.putBool("migrated", true)) return false;
  settings = Settings{};
  pending = settings;
  eraseCal();
  return true;
}

bool Store::saveDrift() {
  if (!saveBlob("drift", &drift, sizeof(drift), reject, sizeof(reject))) return false;
  drift_unsaved = 0;
  return true;
}
