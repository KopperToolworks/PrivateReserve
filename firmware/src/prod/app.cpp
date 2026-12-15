#include "motion_trace.h"
#include "app.h"

#include "config.h"
#include "ec11_calibration.h"

#include <WiFi.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr int kJogDutyPctMin = 5;
constexpr int kJogDutyPctMax = 25;
constexpr int kJogStepEditMinMs = 200;
constexpr int kJogStepEditMaxMs = 1000;
constexpr int kJogStepEditIncMs = 50;
constexpr int kJogStepEditMinCounts = 16;
constexpr int kJogStepEditMaxCounts = 512;
constexpr int kJogStepEditIncCounts = 16;
constexpr uint32_t kSeatedInrushMs = 400;
constexpr uint32_t kSeatedCurrentHoldMs = 150;
constexpr uint32_t kSeatedAfterMarkerMs = 2500;
constexpr float kSeatedDecayAmps = 0.15f;
constexpr int32_t kMarkerBackoffCounts = 1600;
constexpr int32_t kMarkerClearanceCounts = 40;
constexpr int32_t kKeyBumpSpread = 40;
constexpr int32_t kKeyBumpMinDev = 50;
constexpr uint8_t kKeyBumpSamples = 10;  // 20 ms readings held still

bool isJogScreen(Screen s) {
  return s == Screen::DiagJog || s == Screen::DiagJogCounts ||
         s == Screen::DiagRunLimit || s == Screen::DiagReference;
}

int dutyToPct(uint16_t duty) {
  return static_cast<int>(
      (static_cast<uint32_t>(duty) * 100u + (kPwmMaxDuty / 2u)) / kPwmMaxDuty);
}

uint16_t pctToDuty(int pct) {
  if (pct < kJogDutyPctMin) {
    pct = kJogDutyPctMin;
  }
  if (pct > kJogDutyPctMax) {
    pct = kJogDutyPctMax;
  }
  return static_cast<uint16_t>(
      (static_cast<uint32_t>(pct) * kPwmMaxDuty + 50u) / 100u);
}

float clampf(float v, float lo, float hi) {
  if (v < lo) {
    return lo;
  }
  if (v > hi) {
    return hi;
  }
  return v;
}

void copy(char* dst, size_t n, const char* s) {
  strncpy(dst, s ? s : "", n - 1);
  dst[n - 1] = 0;
}

uint16_t adcMv(uint16_t adc) {
  return static_cast<uint16_t>((static_cast<uint32_t>(adc) * 3300u) / 4095u);
}
}  // namespace

App app;

void App::begin(BottleKeySensor* key) {
  key_ = key;
  last_activity_ = millis();
  if (store.cal.bottle_key_ok) {
    key_->loadLevels(store.settings.bottle_key_absent_adc,
                     store.settings.bottle_key_present_adc);
  }
  goStatus();
}

void App::setDisplayOn(bool on) {
  display_on_ = on;
  // Blank/wake toggles backlight only. Panel power (GPIO15) stays up after
  // setup so we avoid a multi-hundred-ms ST7789 re-init on every wake — that
  // blocked the loop long enough for a held knob to read as HOLD (back).
  digitalWrite(kBacklightPin, on ? HIGH : LOW);
}

void App::notifySetupComplete() {
  last_activity_ = millis();
}

uint32_t App::displayRemainMs() const {
  const uint32_t to = store.settings.display_timeout_ms;
  if (to == 0 || screen_ != Screen::Status) {
    return to;
  }
  const uint32_t elapsed = millis() - last_activity_;
  return elapsed >= to ? 0 : to - elapsed;
}

void App::wake() {
  last_activity_ = millis();
  if (!display_on_) {
    setDisplayOn(true);
    goStatus();
    // Waking often starts with the same press that turned the backlight on.
    // Restart the hold timer so that slow work does not become HOLD (back).
    const bool sw = digitalRead(pins::kRotarySw) ==
                    (kRotarySwitchActiveLow ? LOW : HIGH);
    if (sw) {
      sw_down_ms_ = millis();
      sw_hold_sent_ = false;
    }
  }
}

void App::maybeBlank(uint32_t now) {
  // Needs-setup / PositionUnknown is the Status screen, not a prompt.
  // Only a latched Fault phase, a live move, or a non-Status screen
  // should hold the panel on.
  if (screen_ != Screen::Status || door.running() ||
      door.phase() == DoorPhase::Fault) {
    last_activity_ = now;
    return;
  }
  if (store.settings.display_timeout_ms == 0) {
    return;
  }
  if (now - last_activity_ >= store.settings.display_timeout_ms) {
    setDisplayOn(false);
  }
}

void App::addRotary(int32_t steps) {
  rotary_raw_ += steps;
  const bool sw_down = digitalRead(pins::kRotarySw) ==
                       (kRotarySwitchActiveLow ? LOW : HIGH);
  const int32_t next =
      (rotary_raw_ * kEc11DetentScaleNumerator) / kEc11DetentScaleDenominator;
  if (sw_down) {
    detents_ = next;
    return;
  }
  const int32_t d = next - detents_;
  detents_ = next;
  if (d) {
    handle(Cmd::Turn, d > 0 ? 1 : -1);
  }
}

void App::noteMenuTurn(Screen s0, uint8_t c0) {
  if (screen_ == s0 && cursor_ == c0) {
    return;
  }
  prev_screen_ = s0;
  prev_cursor_ = c0;
  last_turn_ms_ = millis();
}

void App::revertRecentTurn() {
  if (last_turn_ms_ == 0) {
    return;
  }
  if (millis() - last_turn_ms_ >= kEc11PressRevertMs) {
    return;
  }
  screen_ = prev_screen_;
  cursor_ = prev_cursor_;
  last_turn_ms_ = 0;
}

void App::go(Screen s) {
  const bool enter_key_diag =
      s == Screen::DiagBottleKey && screen_ != Screen::DiagBottleKey;
  if (screen_ == Screen::DiagReference && s != screen_) door.cancel();
  if (screen_ == Screen::CalSeated && s != Screen::CalSeated) {
    door.cancel();
    seated_active_ = false;
    seated_candidate_ = false;
  }
  if (screen_ == Screen::CalStroke && s != screen_) {
    if (stroke_move_) door.cancel();
    stroke_move_ = false;
    stroke_edit_ = false;
  }
  if (s == Screen::CalStroke || s == Screen::CalDrift) calNote[0] = 0;
  if (s == Screen::CalStroke && stroke_measurement_ <= 0)
    stroke_measurement_ = store.settings.stroke_inches > 0.1f ? store.settings.stroke_inches : 32.0f;
  if (isJogScreen(screen_) && !isJogScreen(s)) {
    persistJogSettings();
  }
#if defined(AS5600_UART_BRIDGE)
  if (screen_ == Screen::DiagUartBridge && s != Screen::DiagUartBridge) {
    clearBridgeGraph();
  }
#endif
  if (screen_ == Screen::CalDriftRun && s != screen_) {
    if (drift_active_) door.cancel();
    drift_active_ = drift_ready_ = false;
  }
  clearDiagInject();
  screen_ = s;
  if (enter_key_diag) {
    resetKeyLog();
  }
  cursor_ = 0;
  scroll_ = 0;
  confirm_hits_ = 0;
  last_activity_ = millis();
  last_turn_ms_ = 0;
  ignore_[0] = 0;
  if (s == Screen::Status) {
    if (owner_ != MotorOwner::Som && key_) {
      last_key_ = key_->state();
      last_open_rocker_ = open_rocker;
      last_close_rocker_ = close_rocker;
    }
    owner_ = MotorOwner::Som;
  } else if (isJogScreen(s)) {
    owner_ = MotorOwner::Jog;
    jog_set_dirty_ = false;
    if (s == Screen::DiagJogCounts) {
      if (!door.jogByCounts() && door.running()) {
        door.cancel();
      }
      door.pollEncoder();
    }
  } else if (s == Screen::DiagObstTest) {
    owner_ = MotorOwner::ObstTest;
  } else if (s >= Screen::CalPathClear && s <= Screen::CalDriftStats) {
    owner_ = MotorOwner::Cal;
  } else if (s == Screen::CalMenu || s == Screen::DiagMenu ||
             s == Screen::SetMenu || s == Screen::ModeMenu ||
             s == Screen::Docs) {
    if (!door.running()) {
      if (owner_ != MotorOwner::Som && key_) {
        last_key_ = key_->state();
        last_open_rocker_ = open_rocker;
        last_close_rocker_ = close_rocker;
      }
      owner_ = MotorOwner::Som;
    }
  }
  if (s == Screen::CalSpringTakeup && !spring_pulse_running_) {
    pending_float_ = store.cal.spring_windup_ok ? store.cal.spring_windup_inches
                                                : 0.5f;
    spring_pulse_delta_ = -1;
  }
}

void App::goStatus() {
  owner_ = MotorOwner::Som;
  go(Screen::Status);
}

bool App::somBlocked() const {
  return !store.somReady() || (!door.positionTrusted() && !door.departureReady()) ||
         door.referencing() ||
         door.phase() == DoorPhase::Fault;
}

void App::jump(Screen s) {
  door.inhibitBootReference();
  if (door.referencing()) door.cancel();
  go(s);
}

void App::handle(Cmd cmd, int32_t arg, const char* text) {
  door.inhibitBootReference();
  if (door.referencing() && cmd != Cmd::Press && cmd != Cmd::Hold) return;
  wake();
  if (cmd == Cmd::JogBeat) {
    if (screen_ == Screen::DiagJog) {
      if (arg < 0) {
        door.startJog(Travel::Open);
      } else if (arg > 0) {
        door.startJog(Travel::Close);
      }
    } else if (screen_ == Screen::DiagJogCounts) {
      if (arg < 0) {
        door.startJogCounts(Travel::Open);
      } else if (arg > 0) {
        door.startJogCounts(Travel::Close);
      }
    }
    return;
  }
  if (cmd == Cmd::WebText && text) {
    if (strcmp(text, "ssid") == 0 && arg == 0) {
      return;
    }
    // arg unused; text is "ssid=..." or handled by web.cpp via pending
    (void)arg;
  }
  if (cmd == Cmd::Turn) {
    onTurn(arg);
  } else if (cmd == Cmd::Press) {
    onPress();
  } else if (cmd == Cmd::Hold) {
    onHold();
  }
}

void App::persistJogSettings() {
  if (!jog_set_dirty_ || !door.idle()) {
    return;
  }
  store.pending.pwm_jog_duty = store.settings.pwm_jog_duty;
  store.pending.jog_step_ms = store.settings.jog_step_ms;
  store.pending.jog_step_counts = store.settings.jog_step_counts;
  store.persistSettings();
  jog_set_dirty_ = false;
}

void App::nudgeJogSetting(int32_t dir) {
  if (cursor_ == 1) {
    int pct = dutyToPct(store.settings.pwm_jog_duty) + static_cast<int>(dir);
    store.settings.pwm_jog_duty = pctToDuty(pct);
  } else if (screen_ == Screen::DiagJogCounts) {
    int32_t c = store.settings.jog_step_counts + dir * kJogStepEditIncCounts;
    if (c < kJogStepEditMinCounts) {
      c = kJogStepEditMinCounts;
    }
    if (c > kJogStepEditMaxCounts) {
      c = kJogStepEditMaxCounts;
    }
    store.settings.jog_step_counts = c;
  } else {
    int32_t ms = static_cast<int32_t>(store.settings.jog_step_ms) +
                 dir * kJogStepEditIncMs;
    if (ms < kJogStepEditMinMs) {
      ms = kJogStepEditMinMs;
    }
    if (ms > kJogStepEditMaxMs) {
      ms = kJogStepEditMaxMs;
    }
    store.settings.jog_step_ms = static_cast<uint32_t>(ms);
  }
  jog_set_dirty_ = true;
}

void App::cancelProc() {
  if (screen_ == Screen::CalSeated) {
    // A confirmed seating stall is an expected measurement endpoint. Rejecting
    // the candidate must acknowledge it just as accepting the candidate does.
    // Other faults remain latched for explicit acknowledgement in Status.
    if (seated_candidate_ && seated_by_stall_ && door.fault() == FaultId::MotionStall) {
      door.acknowledgeFault();
      if (door.fault() == FaultId::MotionStall) {
        copy(calNote, sizeof(calNote), "wait for current decay; HOLD to cancel");
        return;
      }
    }
    seated_active_ = seated_candidate_ = seated_backoff_ = seated_reference_ = false;
    seated_powered_ = seated_marker_seen_ = seated_by_stall_ = false;
    probe_phase_ = ProbePhase::Idle;
  }
  persistJogSettings();
  door.cancel();
  spring_pulse_running_ = false;
  learn_active_ = learn_ready_ = false;
  drift_active_ = drift_ready_ = false;
  owner_ = MotorOwner::Som;
  if (screen_ >= Screen::CalMenu && screen_ <= Screen::CalReview) {
    go(Screen::CalMenu);
  } else if (isJogScreen(screen_) || screen_ == Screen::DiagObstTest) {
    go(Screen::DiagMenu);
  }
  copy(ignore_, sizeof(ignore_), "cancelled");
}

void App::onHold() {
  if (door.referencing()) { door.cancel(); return; }
  if (screen_ == Screen::ReferenceConfirm) { goStatus(); return; }
  // Menu access must remain available when a live condition prevents ACK.
  // Navigating away from Status does not acknowledge or clear the motor fault.
  switch (screen_) {
    case Screen::Status:
      go(Screen::ModeMenu);
      break;
    case Screen::ModeMenu:
      goStatus();
      break;
    case Screen::DiagMenu:
    case Screen::CalMenu:
    case Screen::SetMenu:
      goStatus();
      break;
    case Screen::Docs:
      go(Screen::ModeMenu);
      break;
    case Screen::DiagJog:
    case Screen::DiagJogCounts:
    case Screen::DiagRunLimit:
    case Screen::DiagReference:
    case Screen::DiagObstTest:
      cancelProc();
      break;
    case Screen::SetEdit:
    case Screen::SetConfirm:
      go(Screen::SetMenu);
      break;
    case Screen::SetReview:
      store.copyPendingFromLive();
      setting_dirty_ = false;
      go(Screen::SetMenu);
      break;
    case Screen::CalPathClear:
    case Screen::CalCurrentZero:
    case Screen::CalJitter:
    case Screen::CalBottleKey:
    case Screen::CalDirection:
    case Screen::CalOpenMarker:
    case Screen::CalCloseMarker:
    case Screen::CalSeated:
    case Screen::CalStroke:
    case Screen::CalSpringTakeup:
    case Screen::CalLearnEmpty:
    case Screen::CalLearnLoaded:
      cancelProc();
      break;
    case Screen::CalDrift:
    case Screen::CalDriftRun:
    case Screen::CalDriftStats:
      cancelProc();
      break;
    case Screen::CalReview:
      go(Screen::CalMenu);
      break;
    default:
      if (screen_ >= Screen::DiagBottleKey && screen_ <= Screen::DiagReference) {
        go(Screen::DiagMenu);
      } else if (screen_ >= Screen::SetMotion &&
                 screen_ <= Screen::SetWifiCleared) {
        go(Screen::SetMenu);
      } else {
        goStatus();
      }
      break;
  }
}

void App::startStage(Screen s) {
  close_reference_saved_ = false;
  if (s == Screen::CalSeated) {
    seated_stop_reason_[0] = 0;
    seated_current_stop_ = false;
    if (const char* why = seatedStartBlock()) {
      door.cancel();
      go(Screen::CalSeated);
      seated_active_ = seated_candidate_ = false;
      seated_marker_seen_ = false;
      copy(calNote, sizeof(calNote), why);
      return;
    }
  }
  path_ok_[0] = path_ok_[1] = path_ok_[2] = false;
  probe_n_ = 0;
  probe_spread_ = 0;
  probe_phase_ = ProbePhase::Idle;
  key_capture_ = 0;
  resetKeyBump();
  learn_run_ = 0;
  stage_t0_ = millis();
  jitter_min_ = door.position();
  jitter_max_ = door.position();
  cal_target_ = s;
  const bool moves = s == Screen::CalDirection || s == Screen::CalOpenMarker ||
                     s == Screen::CalCloseMarker || s == Screen::CalSeated ||
                     s == Screen::CalSpringTakeup ||
                     s == Screen::CalLearnEmpty || s == Screen::CalLearnLoaded || s == Screen::CalDriftRun;
  if (moves) {
    go(Screen::CalPathClear);
    return;
  }
  go(s);
}

void App::onTurn(int32_t n) {
  if (n == 0) {
    return;
  }
  const Screen s0 = screen_;
  const uint8_t c0 = cursor_;
  const int dir = n > 0 ? 1 : -1;

  if (screen_ == Screen::DiagJog) {
    if (cursor_ == 1 || cursor_ == 2) {
      nudgeJogSetting(dir);
      return;
    }
    door.startJog(dir > 0 ? Travel::Close : Travel::Open);
    return;
  }
  if (screen_ == Screen::DiagReference) {
    if (!door.running()) cursor_ = (cursor_ + (dir > 0 ? 1 : 3)) % 4;
    confirm_hits_ = 0;
    return;
  }
  if (screen_ == Screen::DiagRunLimit) {
    if (door.running()) {
      return;
    }
    int i = static_cast<int>(cursor_) + dir;
    if (i < 0) {
      i = 1;
    }
    if (i > 1) {
      i = 0;
    }
    cursor_ = static_cast<uint8_t>(i);
    noteMenuTurn(s0, c0);
    return;
  }
  if (screen_ == Screen::DiagJogCounts) {
    if (cursor_ == 1 || cursor_ == 2) {
      nudgeJogSetting(dir);
      return;
    }
    if (!door.startJogCounts(dir > 0 ? Travel::Close : Travel::Open)) {
      copy(ignore_, sizeof(ignore_), door.lastHint());
    }
    return;
  }
  if (screen_ == Screen::SetEdit) {
    applyEdit(dir);
    return;
  }
  if (screen_ == Screen::CalStroke) {
    if (stroke_move_) return;
    if (stroke_edit_) {
      const int ticks = static_cast<int>(stroke_measurement_ * 16.0f + 0.5f);
      int whole = ticks / 16;
      int fraction = ticks % 16;
      if (stroke_edit_ == 1) whole = std::max(10, std::min(96, whole + dir));
      else fraction = std::max(0, std::min(15, fraction + dir));
      if (whole == 96) fraction = 0;
      stroke_measurement_ = whole + fraction / 16.0f;
    } else {
      cursor_ = static_cast<uint8_t>((int(cursor_) + (dir > 0 ? 1 : 3)) % 4);
    }
    return;
  }
  if (screen_ == Screen::CalSpringTakeup) {
    pending_float_ = clampf(pending_float_ + dir * 0.0625f, 0.0625f, 2.0f);
    return;
  }
  if (screen_ == Screen::CalPathClear) {
    int i = cursor_ + dir;
    if (i < 0) {
      i = 0;
    }
    if (i > 2) {
      i = 2;
    }
    cursor_ = static_cast<uint8_t>(i);
    noteMenuTurn(s0, c0);
    return;
  }
  if (screen_ == Screen::DiagTableClose && dir) {
    go(Screen::DiagTableOpen);
    noteMenuTurn(s0, c0);
    return;
  }
  if (screen_ == Screen::DiagTableOpen && dir) {
    go(Screen::DiagTableClose);
    noteMenuTurn(s0, c0);
    return;
  }
  if (screen_ == Screen::DiagLimits || screen_ == Screen::DiagRockers ||
      screen_ == Screen::DiagBottleKey) {
    if (last_turn_ms_ != 0 &&
        millis() - last_turn_ms_ < kEc11TwoChoiceSettleMs) {
      return;
    }
    int i = static_cast<int>(cursor_) + dir;
    if (i < 0) {
      i = 0;
    }
    const int hi = screen_ == Screen::DiagLimits ? 2 : 1;
    if (i > hi) {
      i = hi;
    }
    cursor_ = static_cast<uint8_t>(i);
    if (cursor_ != c0) {
      confirm_hits_ = 0;
    }
    noteMenuTurn(s0, c0);
    last_turn_ms_ = millis();
    prev_screen_ = s0;
    prev_cursor_ = c0;
    return;
  }

  auto wrap = [&](uint8_t count) {
    int i = static_cast<int>(cursor_) + dir;
    if (i < 0) {
      i = count - 1;
    }
    if (i >= count) {
      i = 0;
    }
    cursor_ = static_cast<uint8_t>(i);
  };

  switch (screen_) {
    case Screen::ModeMenu:
      wrap(5);
      break;
    case Screen::DiagMenu:
#if defined(AS5600_UART_BRIDGE)
      wrap(16);
#else
      wrap(15);
#endif
      break;
#if defined(AS5600_UART_BRIDGE)
    case Screen::DiagUartBridge:
      wrap(5);
      break;
#endif
    case Screen::CalDrift:
      wrap(7);
      break;
    case Screen::SetNetwork:
      wrap(2);
      break;
    case Screen::CalMenu:
      wrap(12);
      break;
    case Screen::SetMenu:
      wrap(8);
      break;
    case Screen::SetMotion:
      wrap(6);
      break;
    case Screen::SetTravel:
      wrap(6);
      break;
    case Screen::SetObstruction:
      wrap(5);
      break;
    case Screen::SetTriggers:
      wrap(3);
      break;
    case Screen::SetDisplay:
      wrap(3);
      break;
    case Screen::SetService:
      wrap(5);
      break;
    case Screen::SetReview:
      wrap(1);
      break;
    default:
      break;
  }
#if defined(AS5600_UART_BRIDGE)
  if (screen_ == Screen::DiagUartBridge && c0 != cursor_ && bridge_graph_cmd_ >= 0 &&
      cursor_ != static_cast<uint8_t>(bridge_graph_cmd_)) {
    clearBridgeGraph();
  }
#endif
  if (cursor_ != c0) {
    confirm_hits_ = 0;
  }
  noteMenuTurn(s0, c0);
}

void App::applyEdit(int32_t dir) {
  auto stepI = [&](int32_t lo, int32_t hi, int32_t st) {
    pending_int_ += dir * st;
    if (pending_int_ < lo) {
      pending_int_ = lo;
    }
    if (pending_int_ > hi) {
      pending_int_ = hi;
    }
  };
  switch (edit_field_) {
    case EditField::CruiseDuty:
      stepI(128, 768, 8);
      break;
    case EditField::MinDuty:
      stepI(32, 256, 8);
      break;
    case EditField::CreepDuty:
    case EditField::JogDuty:
      stepI(48, 256, 8);
      break;
    case EditField::AccelMs:
    case EditField::CruiseMs:
    case EditField::DecelMs:
      stepI(500, 8000, 100);
      break;
    case EditField::DisplayTimeoutMin:
      stepI(1, 60, 1);
      break;
    case EditField::HoldMinMs:
      stepI(200, 1200, 50);
      break;
    case EditField::HoldMaxMs:
      stepI(600, 4000, 100);
      break;
    case EditField::SwitchDebounce:
      stepI(5, 80, 5);
      break;
    case EditField::JoinTimeoutMs:
      stepI(3000, 30000, 1000);
      break;
    case EditField::InrushSkip:
      stepI(100, 1500, 50);
      break;
    case EditField::SnugAmpsX100:
      stepI(50, 250, 5);
      break;
    case EditField::TravelCap:
      stepI(40, 800, 10);
      break;
    case EditField::ProbeTol:
      stepI(8, 200, 2);
      break;
    case EditField::ResyncDrift:
      stepI(10, 400, 5);
      break;
    case EditField::Polarity:
      pending_int_ = pending_int_ ? 0 : 1;
      break;
    default:
      break;
  }
}

void App::acceptEdit() {
  Settings& p = store.pending;
  bool invalidates = false;
  switch (edit_field_) {
    case EditField::CruiseDuty:
      if (p.pwm_max_duty != static_cast<uint16_t>(pending_int_)) {
        invalidates = true;
      }
      p.pwm_max_duty = static_cast<uint16_t>(pending_int_);
      go(invalidates ? Screen::SetConfirm : Screen::SetMotion);
      break;
    case EditField::MinDuty:
      p.pwm_min_duty = static_cast<uint16_t>(pending_int_);
      go(Screen::SetMotion);
      break;
    case EditField::CreepDuty:
      p.pwm_creep_duty = static_cast<uint16_t>(pending_int_);
      go(Screen::SetMotion);
      break;
    case EditField::JogDuty:
      p.pwm_jog_duty = static_cast<uint16_t>(pending_int_);
      go(Screen::SetMotion);
      break;
    case EditField::AccelMs:
      if (p.move_accel_ms != static_cast<uint32_t>(pending_int_)) {
        invalidates = true;
      }
      p.move_accel_ms = static_cast<uint32_t>(pending_int_);
      go(invalidates ? Screen::SetConfirm : Screen::SetMotion);
      break;
    case EditField::CruiseMs:
      if (p.move_cruise_ms != static_cast<uint32_t>(pending_int_)) {
        invalidates = true;
      }
      p.move_cruise_ms = static_cast<uint32_t>(pending_int_);
      go(invalidates ? Screen::SetConfirm : Screen::SetMotion);
      break;
    case EditField::DecelMs:
      if (p.move_decel_ms != static_cast<uint32_t>(pending_int_)) {
        invalidates = true;
      }
      p.move_decel_ms = static_cast<uint32_t>(pending_int_);
      go(invalidates ? Screen::SetConfirm : Screen::SetMotion);
      break;
    case EditField::DisplayTimeoutMin:
      p.display_timeout_ms = static_cast<uint32_t>(pending_int_) * 60000u;
      go(Screen::SetDisplay);
      break;
    case EditField::HoldMinMs:
      p.ec11_hold_min_ms = static_cast<uint32_t>(pending_int_);
      if (p.ec11_hold_max_ms < p.ec11_hold_min_ms) {
        p.ec11_hold_max_ms = p.ec11_hold_min_ms;
      }
      go(Screen::SetDisplay);
      break;
    case EditField::HoldMaxMs:
      p.ec11_hold_max_ms = static_cast<uint32_t>(pending_int_);
      if (p.ec11_hold_max_ms < p.ec11_hold_min_ms) {
        p.ec11_hold_max_ms = p.ec11_hold_min_ms;
      }
      go(Screen::SetDisplay);
      break;
    case EditField::SwitchDebounce:
      p.switch_debounce_ms = static_cast<uint32_t>(pending_int_);
      go(Screen::SetTriggers);
      break;
    case EditField::JoinTimeoutMs:
      p.wifi_sta_timeout_ms = static_cast<uint32_t>(pending_int_);
      go(Screen::SetNetwork);
      break;
    case EditField::InrushSkip:
      p.obstruction_inrush_skip_ms = static_cast<uint32_t>(pending_int_);
      go(Screen::SetObstruction);
      break;
    case EditField::SnugAmpsX100:
      p.snug_amps = pending_int_ / 100.0f;
      go(Screen::SetObstruction);
      break;
    case EditField::TravelCap:
      p.travel_cap_counts = pending_int_;
      go(Screen::SetTravel);
      break;
    case EditField::ProbeTol:
      p.marker_probe_tolerance_counts = pending_int_;
      go(Screen::SetTravel);
      break;
    case EditField::ResyncDrift:
      p.as5600_resync_drift_counts = pending_int_;
      go(Screen::SetTravel);
      break;
    case EditField::Polarity:
      p.trigger_absent_opens = pending_int_ != 0;
      last_key_ = key_->state();
      go(Screen::SetTriggers);
      break;
    default:
      go(Screen::SetMenu);
      break;
  }
  setting_dirty_ = true;
}

void App::saveSettings() {
  if (door.running()) {
    go(Screen::SetBlocked);
    return;
  }
  const bool profile_changed =
      store.pending.pwm_max_duty != store.settings.pwm_max_duty ||
      store.pending.move_accel_ms != store.settings.move_accel_ms ||
      store.pending.move_decel_ms != store.settings.move_decel_ms;
  const bool polarity_changed = store.pending.trigger_absent_opens !=
                                store.settings.trigger_absent_opens;
  store.saveSettings(store.pending);
  if (polarity_changed && key_) last_key_ = key_->state();
  if (profile_changed) {
    store.markTablesStale();
    store.saveCal(store.cal);
  }
  setting_dirty_ = false;
  go(Screen::SetMenu);
}

void App::onPress() {
  if (door.referencing()) { door.cancel(); return; }
  if (screen_ == Screen::ReferenceConfirm) {
    door.startReference();
    goStatus();
    return;
  }
  if (screen_ == Screen::Status) {
    if (door.phase() == DoorPhase::Fault &&
        door.fault() != FaultId::PositionUnknown) {
      door.acknowledgeFault();
      return;
    }
    go(Screen::ModeMenu);
    return;
  }

  auto openEdit = [&](EditField f, int32_t v) {
    edit_field_ = f;
    pending_int_ = v;
    go(Screen::SetEdit);
  };

  switch (screen_) {
    case Screen::ModeMenu:
      if (cursor_ == 0) {
        goStatus();
      } else if (cursor_ == 1) {
        go(Screen::DiagMenu);
      } else if (cursor_ == 2) {
        go(Screen::CalMenu);
      } else if (cursor_ == 3) {
        if (door.running()) {
          go(Screen::SetBlocked);
        } else {
          go(Screen::SetMenu);
        }
      } else {
        go(Screen::Docs);
      }
      break;
    case Screen::DiagMenu: {
#if defined(AS5600_UART_BRIDGE)
      static const Screen kDiag[] = {
          Screen::DiagBottleKey, Screen::DiagShaft,     Screen::DiagUartBridge,
          Screen::DiagLimits,    Screen::DiagRockers,   Screen::DiagCurrent,
          Screen::DiagPwm,       Screen::DiagJog,       Screen::DiagJogCounts,
          Screen::DiagRunLimit,  Screen::DiagObstTest,  Screen::DiagTableClose,
          Screen::DiagEc11,      Screen::DiagNetwork,   Screen::DiagCalStatus, Screen::DiagReference};
#else
      static const Screen kDiag[] = {
          Screen::DiagBottleKey, Screen::DiagShaft,     Screen::DiagLimits,
          Screen::DiagRockers,   Screen::DiagCurrent,   Screen::DiagPwm,
          Screen::DiagJog,       Screen::DiagJogCounts, Screen::DiagRunLimit,
          Screen::DiagObstTest,
          Screen::DiagTableClose, Screen::DiagEc11,     Screen::DiagNetwork,
          Screen::DiagCalStatus, Screen::DiagReference};
#endif
      go(kDiag[cursor_]);
      if (isJogScreen(kDiag[cursor_])) {
        owner_ = MotorOwner::Jog;
      }
      if (kDiag[cursor_] == Screen::DiagObstTest) {
        owner_ = MotorOwner::ObstTest;
      }
      break;
    }
    case Screen::DiagBottleKey:
      if (cursor_ == 0) {
        pulseKey();
      } else if (!door.running()) {
        recaptureKey();
      }
      break;
    case Screen::DiagLimits:
      if (cursor_ == 2) {
        if (door.limitBenchNo()) {
          door.setLimitBenchNo(false);
          confirm_hits_ = 0;
        } else if (++confirm_hits_ >= 2) {
          door.setLimitBenchNo(true);
          confirm_hits_ = 0;
        }
      } else if (cursor_ == 0) {
        confirm_hits_ = 0;
        door.setCloseMarkForce(!door.closeMarkForced());
      } else {
        confirm_hits_ = 0;
        door.setOpenMarkForce(!door.openMarkForced());
      }
      break;
    case Screen::DiagRockers:
      pulseRocker(cursor_ == 0);
      break;
#if defined(AS5600_UART_BRIDGE)
    case Screen::DiagUartBridge:
      if (cursor_ < 5) {
        sendBridgeCmd(cursor_);
      }
      break;
#endif
    case Screen::DiagCurrent:
      if (door.idle()) {
        door.captureZero();
        store.cal.current_zero_v = door.zeroVolts();
        store.cal.current_zero_ok = true;
      }
      break;
    case Screen::DiagObstTest:
      if (door.idle()) {
        owner_ = MotorOwner::ObstTest;
        door.requestClose();
      } else {
        door.requestOpen();
      }
      break;
    case Screen::DiagJog:
    case Screen::DiagJogCounts:
      if (!door.idle()) {
        door.cancel();
        break;
      }
      persistJogSettings();
      cursor_ = static_cast<uint8_t>((cursor_ + 1) % 3);
      break;
    case Screen::DiagReference:
      if (door.running()) { door.cancel(); confirm_hits_ = 0; break; }
      if (door.fault() != FaultId::None && door.fault() != FaultId::PositionUnknown) {
        door.acknowledgeFault(); confirm_hits_ = 0; break;
      }
      if (cursor_ < 2) {
        if (!door.startReferenceJog(cursor_ == 0 ? Travel::Open : Travel::Close))
          copy(ignore_, sizeof(ignore_), door.lastHint());
        else ignore_[0] = 0;
      } else if (++confirm_hits_ >= 2) {
        confirm_hits_ = 0;
        if (!(cursor_ == 2 ? door.prepareBootPosition() : door.startReference()))
          copy(ignore_, sizeof(ignore_), "reference prerequisites missing");
        else ignore_[0] = 0;
      }
      break;
    case Screen::DiagRunLimit:
      if (!door.idle()) {
        door.cancel();
        break;
      }
      if (!door.startRunToLimit(cursor_ == 0 ? Travel::Open : Travel::Close)) {
        copy(ignore_, sizeof(ignore_), door.lastHint());
      } else {
        ignore_[0] = 0;
      }
      break;
    case Screen::DiagEc11:
      detents_ = 0;
      rotary_raw_ = 0;
      break;
    case Screen::CalMenu:
      if (cursor_ == 11) {
        go(Screen::CalReview);
      } else if (cursor_ == 10) {
        go(Screen::CalDrift);
      } else {
        static const Screen kCal[] = {
            Screen::CalCurrentZero, Screen::CalDirection, Screen::CalOpenMarker,
            Screen::CalCloseMarker, Screen::CalSeated,    Screen::CalStroke,
            Screen::CalSpringTakeup, Screen::CalLearnEmpty,
            Screen::CalLearnLoaded,  Screen::CalBottleKey};
        if ((cursor_ == 6 || cursor_ == 7 || cursor_ == 8) &&
            !store.cal.stroke_ok) {
          copy(ignore_, sizeof(ignore_), "need stroke first");
          break;
        }
        // Spring take-up is optional; uncalibrated operation uses the
        // configured inrush delay without an additional spring allowance.
        startStage(kCal[cursor_]);
      }
      break;
    case Screen::CalPathClear:
      path_ok_[cursor_] = !path_ok_[cursor_];
      if (path_ok_[0] && path_ok_[1] && path_ok_[2]) {
        if (cal_target_ == Screen::CalSeated) {
          if (const char* why = seatedStartBlock()) {
            path_ok_[0] = path_ok_[1] = path_ok_[2] = false;
            door.cancel();
            go(Screen::CalSeated);
            seated_active_ = seated_candidate_ = false;
            seated_marker_seen_ = false;
            copy(calNote, sizeof(calNote), why);
            break;
          }
          seated_active_ = true;
          seated_backoff_ = door.closeMark();
          seated_reference_ = !door.positionTrusted();
          seated_powered_ = seated_marker_seen_ = seated_high_ = false;
          seated_candidate_ = false;
          seated_best_position_ = door.position();
          copy(calNote, sizeof(calNote), "waiting for closing creep");
        }
        go(cal_target_);
        stage_t0_ = millis();
        if (cal_target_ == Screen::CalOpenMarker ||
            cal_target_ == Screen::CalCloseMarker) {
          close_reference_saved_ = cal_target_ == Screen::CalCloseMarker &&
              !door.positionTrusted() && !door.limitBenchNo();
          if (close_reference_saved_) {
            if (!store.cal.open_marker_ok || !store.cal.close_marker_ok ||
                !store.cal.close_edge_counts) {
              copy(calNote, sizeof(calNote), "no saved geometry - calibrate OPEN first");
              break;
            }
            close_reference_counts_ = store.cal.close_edge_counts;
          }
          startMarkerProbe(cal_target_ == Screen::CalOpenMarker);
        } else if (cal_target_ == Screen::CalStroke) {
          if (!store.cal.seated_ok || !store.cal.seated_counts ||
              !store.cal.open_marker_ok || !store.cal.close_marker_ok ||
              !store.cal.direction_ok || !store.cal.current_zero_ok || door.limitBenchNo() ||
              door.bothMarks() || door.openMarkForced() || door.closeMarkForced() ||
              !door.magnetOk() || !door.idle() ||
              door.phase() == DoorPhase::Fault) {
            copy(calNote, sizeof(calNote), "check seated calibration, sensor and switches");
            break;
          }
          stroke_ready_ = false;
          stroke_probe_ = door.openMark();
          if (stroke_probe_) {
            probe_n_ = 0; probe_spread_ = 0;
            startMarkerProbe(true);
          }
          else if (!door.startRunToLimit(Travel::Open)) {
            copy(calNote, sizeof(calNote), door.lastHint());
            break;
          }
          stroke_move_ = door.running();
          copy(calNote, sizeof(calNote), "moving to OPEN measurement edge");
        } else if (cal_target_ == Screen::CalDirection) {
          door.startCreep(Travel::Open);
          door.holdCreep();
        } else if (cal_target_ == Screen::CalSeated) {
          if (seated_backoff_) {
            startMarkerProbe(false);
          } else {
            door.startCreep(Travel::Close);
            door.holdCreep();
          }
        } else if (cal_target_ == Screen::CalSpringTakeup) {
          spring_pulse_start_ = door.position();
          spring_pulse_running_ = true;
          spring_pulse_delta_ = -1;
          pending_float_ = store.cal.spring_windup_ok
                               ? store.cal.spring_windup_inches
                               : 0.5f;
          door.startCalPulse(Travel::Open, kSpringWindupDuty,
                             kSpringWindupPulseMs);
          go(Screen::CalSpringTakeup);
        } else if (cal_target_ == Screen::CalLearnEmpty ||
                   cal_target_ == Screen::CalLearnLoaded) {
          beginLearn();
        } else if (cal_target_ == Screen::CalDriftRun) {
          beginDrift();
        }
      }
      break;
    case Screen::CalCurrentZero:
      door.captureZero();
      store.cal.current_zero_v = door.zeroVolts();
      store.cal.current_zero_ok = true;
      go(Screen::CalJitter);
      stage_t0_ = millis();
      jitter_min_ = door.position();
      jitter_max_ = door.position();
      break;
    case Screen::CalJitter: {
      const int32_t pp = jitter_max_ - jitter_min_;
      store.cal.jitter_pp = pp < 1 ? 1 : pp;
      store.settings.as5600_jitter_counts = store.cal.jitter_pp;
      store.settings.as5600_min_progress_counts =
          store.cal.jitter_pp * 2 + 2;
      store.cal.jitter_ok = true;
      go(Screen::CalMenu);
      break;
    }
    case Screen::CalBottleKey:
      recaptureKey();
      if (key_capture_ == 0) {
        go(Screen::CalMenu);
      }
      break;
    case Screen::CalDirection:
      store.cal.direction_ok = true;
      door.cancel();
      go(Screen::CalMenu);
      break;
    case Screen::CalSeated:
      if (!seated_candidate_) break;
      if (!door.positionTrusted() || !door.magnetOk()) {
        seated_candidate_ = false;
        copy(calNote, sizeof(calNote), "reference lost - repeat calibration");
        break;
      }
      if (seated_by_stall_ && door.fault() == FaultId::MotionStall) {
        door.acknowledgeFault();
      }
      if (!door.idle() || fabsf(door.amps()) >= kSeatedDecayAmps) {
        copy(calNote, sizeof(calNote), "wait for current decay / clear fault");
        break;
      }
      store.cal.seated_counts = seated_candidate_counts_;
      copy(store.cal.seated_method, sizeof(store.cal.seated_method),
           seated_by_stall_ ? "stall" : "current");
      store.cal.seated_ok = true;
      copy(calNote, sizeof(calNote), "seated accepted - Review to save");
      go(Screen::CalMenu);
      break;
    case Screen::CalStroke: {
      if (stroke_move_) {
        door.cancel(); stroke_move_ = false; stroke_ready_ = false;
        copy(calNote, sizeof(calNote), "measurement move stopped");
        break;
      }
      if (stroke_edit_) { stroke_edit_ = stroke_edit_ == 1 ? 2 : 0; break; }
      if (cursor_ == 0) {
        stroke_gap_ = !stroke_gap_;
        break;
      }
      if (cursor_ == 2) {
        stroke_measurement_ = static_cast<int>(stroke_measurement_ * 16.0f + 0.5f) / 16.0f;
        stroke_edit_ = 1;
        break;
      }
      if (!store.cal.seated_ok || !store.cal.seated_counts) {
        copy(ignore_, sizeof(ignore_), "complete Closed seated first");
        break;
      }
      if (cursor_ == 1) {
        cal_target_ = Screen::CalStroke;
        path_ok_[0] = path_ok_[1] = path_ok_[2] = false;
        go(Screen::CalPathClear);
        break;
      }
      store.pending.stroke_inches = stroke_measurement_ / (stroke_gap_ ? 2.0f : 1.0f);
      store.settings.stroke_inches = store.pending.stroke_inches;
      store.cal.stroke_ok = store.settings.stroke_inches > 0.1f;
      store.cal.steps_per_inch = store.derivedStepsPerInch();
      store.cal.spring_windup_ok = false;
      store.markTablesStale();
      go(Screen::CalMenu);
      break;
    }
    case Screen::CalSpringTakeup: {
      if (spring_pulse_running_ || door.running()) {
        copy(ignore_, sizeof(ignore_), "wait for pulse");
        break;
      }
      const int32_t spi = store.derivedStepsPerInch();
      const float prev = store.cal.spring_windup_inches;
      store.cal.spring_windup_inches = pending_float_;
      store.cal.spring_windup_duty = kSpringWindupDuty;
      store.cal.spring_windup_counts =
          spi > 0 ? static_cast<int32_t>(pending_float_ * spi + 0.5f) : 0;
      store.cal.spring_windup_ok =
          pending_float_ > 0.01f && store.cal.stroke_ok && spi > 0;
      if (store.cal.spring_windup_ok &&
          fabsf(prev - pending_float_) > 0.01f) {
        store.markTablesStale();
      }
      go(Screen::CalMenu);
      break;
    }
    case Screen::CalLearnEmpty:
    case Screen::CalLearnLoaded: {
      if (!learn_ready_ || !door.idle()) break;
      if (fabsf(door.amps()) >= kSeatedDecayAmps) {
        copy(calNote, sizeof(calNote), "wait for current decay before saving"); break;
      }
      const bool loaded = screen_ == Screen::CalLearnLoaded;
      CalRecord next = store.cal;
      // Persist invalidation first: interruption must not arm a partial save.
      if (loaded) store.cal.table_loaded_stale = true;
      else { store.cal.table_empty_stale = true; store.cal.table_loaded_stale = true; }
      const char* failed = nullptr;
      if (!store.saveCal(store.cal)) failed = "cal flags";
      else if (!store.saveSettings(store.settings)) failed = "settings";
      else if (!store.saveTable(loaded, learn_acc_)) failed = loaded ? "loaded table" : "empty table";
      if (failed) {
        snprintf(calNote, sizeof(calNote), "save failed: %s; retry", failed); break;
      }
      if (loaded) { next.table_loaded_ok = true; next.table_loaded_stale = false; }
      else {
        next.table_empty_ok = true; next.table_empty_stale = false;
        next.table_loaded_stale = true;
      }
      next.profile_cruise = store.settings.pwm_max_duty;
      next.profile_accel = store.settings.move_accel_ms;
      next.profile_cruise_ms = store.settings.move_cruise_ms;
      next.profile_decel = store.settings.move_decel_ms;
      const CalRecord disabled = store.cal;
      if (!store.saveCal(next)) {
        store.cal = disabled;
        copy(calNote, sizeof(calNote), "save failed - table disabled; retry"); break;
      }
      learn_ready_ = false;
      go(Screen::CalMenu);
      break;
    }
    case Screen::CalDrift:
      if (cursor_ == 0) startStage(Screen::CalDriftRun);
      else if (cursor_ < 5 || cursor_ == 6) {
        drift_stats_page_ = cursor_ == 6 ? 4 : cursor_ - 1; go(Screen::CalDriftStats);
      } else {
        const int32_t proposed = driftSuggestion();
        if (!door.idle() || fabsf(door.amps()) >= kSeatedDecayAmps) break;
        if (!proposed || proposed > store.settings.as5600_resync_drift_counts) {
          copy(calNote, sizeof(calNote), "need baseline / review larger limit manually"); break;
        }
        const Settings previous = store.settings;
        Settings next = previous; next.as5600_resync_drift_counts = proposed;
        if (!store.saveSettings(next)) {
          store.settings = store.pending = previous;
          copy(calNote, sizeof(calNote), "window save failed - retry");
        } else copy(calNote, sizeof(calNote), "reviewed window saved");
      }
      break;
    case Screen::CalDriftStats:
      go(Screen::CalDrift); break;
    case Screen::CalDriftRun:
      if (drift_active_) { door.cancel(); drift_active_ = false;
        copy(calNote, sizeof(calNote), "cancelled - baseline unchanged"); break; }
      if (drift_ready_ && door.idle() && fabsf(door.amps()) < kSeatedDecayAmps) {
        const DriftRecord previous = store.drift;
        store.drift.baseline[0] = drift_candidate_[0];
        store.drift.baseline[1] = drift_candidate_[1];
        store.drift.baseline_ok = true;
        if (!store.saveDrift()) { store.drift = previous;
          copy(calNote, sizeof(calNote), "baseline save failed - retry"); break; }
        drift_ready_ = false; go(Screen::CalDrift);
        copy(calNote, sizeof(calNote), "baseline saved; review window separately");
      }
      break;
    case Screen::CalReview:
      if (door.running()) {
        copy(ignore_, sizeof(ignore_), "motor running");
        break;
      }
      store.saveSettings(store.settings);
      store.saveCal(store.cal);
      go(Screen::CalMenu);
      break;
    case Screen::SetMenu: {
      static const Screen kSet[] = {
          Screen::SetMotion,       Screen::SetTravel, Screen::SetObstruction,
          Screen::SetTriggers,     Screen::SetDisplay, Screen::SetNetwork,
          Screen::SetService,      Screen::SetReview};
      if (cursor_ == 7 && door.running()) {
        go(Screen::SetBlocked);
      } else {
        go(kSet[cursor_]);
      }
      break;
    }
    case Screen::SetMotion:
      if (cursor_ == 0) {
        openEdit(EditField::CruiseDuty, store.pending.pwm_max_duty);
      } else if (cursor_ == 1) {
        openEdit(EditField::MinDuty, store.pending.pwm_min_duty);
      } else if (cursor_ == 2) {
        openEdit(EditField::CreepDuty, store.pending.pwm_creep_duty);
      } else if (cursor_ == 3) {
        openEdit(EditField::JogDuty, store.pending.pwm_jog_duty);
      } else if (cursor_ == 4) {
        openEdit(EditField::AccelMs, store.pending.move_accel_ms);
      } else {
        openEdit(EditField::DecelMs, store.pending.move_decel_ms);
      }
      break;
    case Screen::SetTravel:
      if (cursor_ == 0) {
        openEdit(EditField::TravelCap, store.settings.travel_cap_counts);
      } else if (cursor_ == 1) {
        openEdit(EditField::ProbeTol,
                 store.settings.marker_probe_tolerance_counts);
      } else if (cursor_ == 2) {
        openEdit(EditField::ResyncDrift,
                 store.settings.as5600_resync_drift_counts);
      } else {
        go(Screen::SetDerived);
      }
      break;
    case Screen::SetObstruction:
      if (cursor_ == 0) {
        openEdit(EditField::InrushSkip,
                 store.pending.obstruction_inrush_skip_ms);
      } else if (cursor_ == 1) {
        openEdit(EditField::SnugAmpsX100,
                 static_cast<int>(store.pending.snug_amps * 100 + 0.5f));
      } else {
        go(Screen::SetDerived);
      }
      break;
    case Screen::SetTriggers:
      if (cursor_ == 0) {
        openEdit(EditField::Polarity, store.pending.trigger_absent_opens ? 1 : 0);
      } else if (cursor_ == 1) {
        openEdit(EditField::SwitchDebounce, store.pending.switch_debounce_ms);
      }
      break;
    case Screen::SetDisplay:
      if (cursor_ == 0) {
        openEdit(EditField::DisplayTimeoutMin,
                 store.pending.display_timeout_ms / 60000);
      } else if (cursor_ == 1) {
        openEdit(EditField::HoldMinMs,
                 static_cast<int32_t>(store.pending.ec11_hold_min_ms));
      } else {
        openEdit(EditField::HoldMaxMs,
                 static_cast<int32_t>(store.pending.ec11_hold_max_ms));
      }
      break;
    case Screen::SetNetwork:
      if (cursor_ == 0) {
        store.pending.networking_disabled = store.pending.networking_disabled == 1 ? 0 : 1;
        setting_dirty_ = true;
      } else openEdit(EditField::JoinTimeoutMs, store.pending.wifi_sta_timeout_ms);
      break;
    case Screen::SetEdit:
      acceptEdit();
      break;
    case Screen::SetConfirm:
      go(Screen::SetReview);
      break;
    case Screen::SetReview:
      saveSettings();
      break;
    case Screen::SetService:
      if (++confirm_hits_ < 2) {
        break;
      }
      confirm_hits_ = 0;
      if (door.running()) {
        go(Screen::SetBlocked);
        break;
      }
      if (cursor_ == 0) {
        store.eraseTables();
      } else if (cursor_ == 1) {
        Settings keep = store.settings;
        const CalRecord c = store.cal;
        store.settings = Settings{};
        store.settings.wifi_sta_ssid[0] = 0;
        strncpy(store.settings.wifi_ap_ssid, keep.wifi_ap_ssid,
                sizeof(store.settings.wifi_ap_ssid) - 1);
        strncpy(store.settings.wifi_sta_ssid, keep.wifi_sta_ssid,
                sizeof(store.settings.wifi_sta_ssid) - 1);
        strncpy(store.settings.wifi_sta_password, keep.wifi_sta_password,
                sizeof(store.settings.wifi_sta_password) - 1);
        strncpy(store.settings.wifi_ap_password, keep.wifi_ap_password,
                sizeof(store.settings.wifi_ap_password) - 1);
        store.saveSettings(store.settings);
        store.cal = c;
      } else if (cursor_ == 2) {
        store.eraseCal();
      } else if (cursor_ == 3) {
        store.clearStaWifi();
        setting_dirty_ = false;
        go(Screen::SetWifiCleared);
        break;
      } else {
        door.cancel();
        ESP.restart();
      }
      go(Screen::SetMenu);
      break;
    case Screen::Docs:
      break;
    case Screen::SetWifiCleared:
      if (door.running()) {
        go(Screen::SetBlocked);
        break;
      }
      door.cancel();
      ESP.restart();
      break;
    default:
      break;
  }
}

uint8_t App::markerProbeNeed() const {
  return door.limitBenchNo() || screen_ == Screen::CalStroke ? 1 : 3;
}

void App::startMarkerProbe(bool open_end) {
  const bool marked = open_end ? door.openMark() : door.closeMark();
  // Normal calibration must approach a released switch, including on entry.
  probe_phase_ = marked && !door.limitBenchNo() ? ProbePhase::Backoff
                                               : ProbePhase::Seek;
  probe_backoff_start_ = door.position();
  probe_backoff_ms_ = millis();
  probe_released_ = false;
  const bool opening = probe_phase_ == ProbePhase::Backoff ? !open_end : open_end;
  copy(calNote, sizeof(calNote), probe_phase_ == ProbePhase::Backoff
                                    ? "seeking switch release" : "seeking marker");
  door.startCreep(opening ? Travel::Open : Travel::Close);
}

void App::updateMarkerProbe(bool open_end) {
  if (probe_phase_ == ProbePhase::Idle) return;
  if (!open_end && !close_reference_saved_ &&
      !(screen_ == Screen::CalSeated && seated_reference_) &&
      !door.limitBenchNo() && !door.positionTrusted()) {
    door.cancel();
    probe_phase_ = ProbePhase::Idle;
    copy(calNote, sizeof(calNote), "reference lost - repeat CLOSE calibration");
    return;
  }
  if (!door.running()) {
    probe_phase_ = ProbePhase::Idle;
    copy(calNote, sizeof(calNote), door.phase() == DoorPhase::Fault
                                      ? faultName(door.fault()) : "stopped - repeat calibration");
    return;
  }
  if (probe_phase_ == ProbePhase::Backoff && millis() - probe_backoff_ms_ >= 5000) {
    door.cancel();
    probe_phase_ = ProbePhase::Idle;
    copy(calNote, sizeof(calNote), "release/clearance timeout - repeat");
    return;
  }
  // Blanking and relay settling are not new approaches or engagements.
  if (door.phase() != DoorPhase::Calibrating || !door.duty()) return;
  const bool marked = open_end ? door.openMark() : door.closeMark();
  if (probe_phase_ == ProbePhase::Backoff) {
    const int64_t travel = std::abs(int64_t(door.position()) - probe_backoff_start_);
    auto stopProbe = [&](const char* why) {
      door.cancel();
      probe_phase_ = ProbePhase::Idle;
      copy(calNote, sizeof(calNote), why);
    };
    if (marked) {
      probe_released_ = false;
      if (travel >= kMarkerBackoffCounts) {
        stopProbe("marker not released: 1600 count cap");
      }
      return;
    }
    if (!probe_released_) {
      if (travel > kMarkerBackoffCounts) {
        stopProbe("release beyond 1600 count cap");
        return;
      }
      probe_released_ = true;
      probe_release_position_ = door.position();
      copy(calNote, sizeof(calNote), "clearing released switch: 40 counts");
    }
    if (travel > kMarkerBackoffCounts + kMarkerClearanceCounts) {
      stopProbe("clearance beyond 1640 count cap");
      return;
    }
    if (std::abs(int64_t(door.position()) - probe_release_position_) < kMarkerClearanceCounts) return;
    door.cancel();
    probe_phase_ = ProbePhase::Seek;
    copy(calNote, sizeof(calNote), "reapproaching marker");
    door.startCreep(open_end ? Travel::Open : Travel::Close);
    return;
  }
  if (!marked) return;
  probe_edge_[probe_n_++] = door.position();
  door.cancel();
  if (probe_n_ >= markerProbeNeed()) {
    probe_phase_ = ProbePhase::Idle;
    finishProbe(open_end);
  } else {
    startMarkerProbe(open_end);
  }
}

void App::finishProbe(bool open_end) {
  const uint8_t need = markerProbeNeed();
  if (probe_n_ < need) {
    return;
  }
  int32_t mn = probe_edge_[0], mx = probe_edge_[0];
  int64_t sum = 0;
  for (uint8_t i = 0; i < probe_n_; ++i) {
    if (probe_edge_[i] < mn) {
      mn = probe_edge_[i];
    }
    if (probe_edge_[i] > mx) {
      mx = probe_edge_[i];
    }
    sum += probe_edge_[i];
  }
  probe_spread_ = mx - mn;
  if (probe_spread_ > store.settings.marker_probe_tolerance_counts) {
    copy(calNote, sizeof(calNote), "spread too wide - repeat");
    probe_n_ = 0;
    return;
  }
  if (screen_ == Screen::CalStroke) {
    door.setOriginHere();
    door.cancel();
    stroke_move_ = false;
    stroke_ready_ = true;
    copy(calNote, sizeof(calNote), "OPEN edge ready - measure now");
    return;
  }
  const int32_t mean = static_cast<int32_t>(sum / probe_n_);
  // The final accepted probe pairs a debounced release with its return press.
  // Capture the local offset before changing the encoder's coordinate origin.
  const int64_t release_offset = int64_t(probe_release_position_) - door.position();
  const bool release_valid = probe_released_ && !door.limitBenchNo() &&
      !door.openMarkForced() && !door.closeMarkForced() &&
      std::abs(release_offset) <= kMarkerBackoffCounts;
  if (open_end) {
    door.setOriginHere();
    store.cal.open_marker_ok = true;
    store.cal.open_release_ok = release_valid;
    store.cal.open_release_offset = release_valid ? static_cast<int32_t>(release_offset) : 0;
    store.cal.close_release_ok = false;
    store.cal.open_spread = probe_spread_;
    (void)mean;
  } else {
    if (!close_reference_saved_ && !door.limitBenchNo() && !door.positionTrusted()) {
      door.cancel();
      copy(calNote, sizeof(calNote), "reference lost - repeat CLOSE calibration");
      return;
    }
    if (close_reference_saved_) {
      door.setKnownPosition(close_reference_counts_);
    } else {
      store.cal.close_edge_counts = door.position();
    }
    store.cal.close_release_ok = release_valid;
    store.cal.close_release_offset = release_valid ? static_cast<int32_t>(release_offset) : 0;
    store.cal.close_marker_ok = true;
    store.cal.close_spread = probe_spread_;
  }
  door.cancel();
  go(Screen::CalMenu);
}

const char* App::learnStartBlock() const {
  if (door.limitBenchNo() || door.openMarkForced() || door.closeMarkForced() || door.bothMarks())
    return "check physical marker inputs";
  if (!door.idle()) return "stop / acknowledge fault first";
  if (!store.cal.current_zero_ok || !store.cal.jitter_ok || !store.cal.direction_ok)
    return "calibrate baselines and direction first";
  if (!store.cal.stroke_ok || !store.cal.open_marker_ok || !store.cal.close_marker_ok ||
      !store.cal.close_edge_counts) return "calibrate markers and stroke first";
  if (!door.magnetOk()) return "healthy encoder required";
  const int sign = store.cal.close_edge_counts > 0 ? 1 : -1;
  const int64_t span = std::abs(int64_t(store.cal.close_edge_counts));
  const int64_t open_release = int64_t(store.cal.open_release_offset) * sign;
  const int64_t close_release = -int64_t(store.cal.close_release_offset) * sign;
  if (!store.cal.open_release_ok || !store.cal.close_release_ok ||
      open_release < 0 || close_release < 0 || open_release > 1600 || close_release > 1600 ||
      open_release >= span || close_release >= span)
    return "calibrate both release edges first";
  if (!door.positionTrusted() && !door.departureReady())
    return "establish position in Diagnostics first";
  if (!door.runLimitProfileReady()) return "wait for stable encoder";
  if (!store.settings.move_timeout_ms || !store.settings.pwm_min_duty ||
      store.settings.pwm_max_duty > kPwmMaxDuty ||
      store.settings.pwm_max_duty < store.settings.pwm_min_duty ||
      store.settings.pwm_creep_duty > store.settings.pwm_max_duty ||
      store.settings.pwm_creep_duty < store.settings.pwm_min_duty)
    return "check motion settings";
  if (screen_ == Screen::CalLearnLoaded && !store.tablesArmed())
    return "calibrate empty table first";
  return nullptr;
}

void App::stopLearn(const char* why) {
  door.cancel();
  learn_active_ = learn_ready_ = false;
  drift_active_ = drift_ready_ = false;
  copy(calNote, sizeof(calNote), why);
}

bool App::launchLearn(Travel dir) {
  learn_dir_ = dir;
  learn_released_ = false;
  learn_start_counts_ = door.encoderCounts();
  learn_departure_ms_ = millis();
  learn_pass_span_ = std::abs(int64_t(store.cal.close_edge_counts));
  if (!learn_preparing_ && !(dir == Travel::Close ? door.openMark() : door.closeMark())) {
    stopLearn("source already clear - re-reference"); return false;
  }
  if (!learn_preparing_)
    copy(calNote, sizeof(calNote), dir == Travel::Close
         ? "depart OPEN - waiting for release" : "depart CLOSE - waiting for release");
  memset(learn_seen_, 0, sizeof(learn_seen_));
  learn_sample_ms_ = millis();
  if (!door.startRunToLimit(dir) || !door.running()) {
    stopLearn(door.lastHint());
    return false;
  }
  return true;
}

void App::beginLearn() {
  learn_bound_stop_ = false;
  learn_active_ = learn_ready_ = false;
  drift_active_ = drift_ready_ = false;
  if (const char* why = learnStartBlock()) { stopLearn(why); return; }
  memset(bin_n_, 0, sizeof(bin_n_));
  memset(bin_sum_, 0, sizeof(bin_sum_));
  memset(bin_sum2_, 0, sizeof(bin_sum2_));
  memset(bin_peak_, 0, sizeof(bin_peak_));
  memset(learn_coverage_, 0, sizeof(learn_coverage_));
  learn_acc_ = LoadTable{};
  learn_run_ = 0;
  learn_active_ = learn_preparing_ = true;
  learn_pause_ms_ = 0;
  copy(calNote, sizeof(calNote), "positioning - samples excluded");
  // Even an already-active OPEN switch is not necessarily its press edge.
  // Depart it and return before counting the first full measured traversal.
  launchLearn(door.openMark() ? Travel::Close : Travel::Open);
}

void App::updateLearn() {
  if ((screen_ != Screen::CalLearnEmpty && screen_ != Screen::CalLearnLoaded) ||
      !learn_active_) return;
  if (door.fault() != FaultId::None && door.fault() != FaultId::PositionUnknown) {
    stopLearn(faultName(door.fault())); return;
  }
  if (door.limitBenchNo() || door.openMarkForced() || door.closeMarkForced() ||
      door.bothMarks() || !door.magnetOk()) {
    stopLearn("sensor / physical marker input lost"); return;
  }
  if (learn_pause_ms_) {
    if (door.running()) { stopLearn("unexpected motion during pause"); return; }
    if (millis() - learn_pause_ms_ < 750) return;
    learn_pause_ms_ = 0;
    launchLearn(learn_dir_ == Travel::Close ? Travel::Open : Travel::Close);
    return;
  }
  const bool source = learn_dir_ == Travel::Close ? door.openMark() : door.closeMark();
  const bool target = learn_dir_ == Travel::Close ? door.closeMark() : door.openMark();
  // Preparation may start past a marker (for example at seated CLOSE).
  // A bounded arrival at a real edge restores the reference even when the
  // diagnostic approach rejected the old position estimate on arrival.
  if (!door.positionTrusted() && !door.referencing() &&
      !(door.idle() && target && (learn_preparing_ || learn_released_))) {
    stopLearn("position reference lost"); return;
  }
  const int sign = (store.cal.close_edge_counts > 0 ? 1 : -1) *
                   (learn_dir_ == Travel::Close ? 1 : -1);
  int64_t progress = (int64_t(door.encoderCounts()) - learn_start_counts_) * sign;
  const int64_t span = std::abs(int64_t(store.cal.close_edge_counts));
  const int64_t tolerance = std::max<int32_t>(40, store.settings.marker_probe_tolerance_counts);
  if (!learn_preparing_ && !learn_released_) {
    // Bound the entire departure before resetting its counter at release.
    if (progress > 1600) { stopLearn("source release travel cap"); return; }
    if (millis() - learn_departure_ms_ > 5000) { stopLearn("source release timeout"); return; }
    if (!source) {
      if (!door.duty() || door.phase() != DoorPhase::RunLimit || progress <= 0 || target) {
        stopLearn("release without departure motion"); return;
      }
      const int32_t coordinate = learn_dir_ == Travel::Close
          ? store.cal.open_release_offset
          : store.cal.close_edge_counts + store.cal.close_release_offset;
      const int32_t destination = learn_dir_ == Travel::Close ? store.cal.close_edge_counts : 0;
      learn_pass_span_ = (int64_t(destination) - coordinate) * sign;
      door.setKnownPosition(coordinate);
      learn_start_counts_ = door.encoderCounts();
      progress = 0;
      learn_released_ = true;
      copy(calNote, sizeof(calNote), "release referenced - measuring to marker");
    } else if (!door.running()) {
      stopLearn("stopped before source release"); return;
    }
  } else if (learn_preparing_) {
    if (!source) learn_released_ = true;
    if (source && progress > 1600) { stopLearn("source marker failed to release"); return; }
  } else if (source) {
    stopLearn("source switch re-tripped"); return;
  }
  // Full-speed travel through the spring coupling is not a slow probe's
  // repeatability measurement. Round 0.5% up to whole encoder counts.
  const int64_t travel_tolerance = std::max(tolerance, (learn_pass_span_ + 199) / 200);
  const int64_t upper_bound = !learn_preparing_ && !learn_released_ ? 1600
      : learn_pass_span_ + travel_tolerance + (learn_preparing_ ? 1600 : 0);
  if (progress < -tolerance || progress > upper_bound) {
    learn_bound_stop_ = true;
    learn_stop_progress_ = progress;
    learn_stop_span_ = learn_pass_span_;
    learn_stop_bound_ = progress < -tolerance ? -tolerance : upper_bound;
    learn_stop_open_ = door.openMark();
    learn_stop_close_ = door.closeMark();
    stopLearn(progress < -tolerance ? "encoder moved backward" : "saved travel cap exceeded");
    return;
  }
  if (!door.running()) {
    if (!door.idle() || !target || !learn_released_ || progress <= 0) {
      stopLearn("stopped before destination marker"); return;
    }
    if (!learn_preparing_ && std::abs(progress - learn_pass_span_) > travel_tolerance) {
      learn_bound_stop_ = true;
      learn_stop_progress_ = progress;
      learn_stop_span_ = learn_pass_span_;
      learn_stop_bound_ = progress < learn_pass_span_ ? learn_pass_span_ - travel_tolerance
                                                    : learn_pass_span_ + travel_tolerance;
      learn_stop_open_ = door.openMark();
      learn_stop_close_ = door.closeMark();
      stopLearn("release-to-marker span mismatch"); return;
    }
    door.setKnownPosition(learn_dir_ == Travel::Open ? 0 : store.cal.close_edge_counts);
    if (learn_preparing_) {
      if (learn_dir_ == Travel::Open) {
        learn_preparing_ = false;
        copy(calNote, sizeof(calNote), "OPEN edge found; starting measured passes");
      }
    } else {
      // Require contiguous coverage of the central 80% on EVERY pass.
      // Departure regions excluded by inrush remain explicitly unlearned.
      for (int b = kBinCount / 10; b < kBinCount - kBinCount / 10; ++b) {
        if (!learn_seen_[b]) { stopLearn("incomplete coverage - run discarded"); return; }
      }
      ++learn_run_;
      if (learn_run_ == 6) {
        for (int d = 0; d < 2; ++d) {
          LoadBin* dst = d == 0 ? learn_acc_.close : learn_acc_.open;
          for (int b = 0; b < kBinCount; ++b) {
            if (bin_n_[d][b] < 3) continue;
            const float mean = bin_sum_[d][b] / bin_n_[d][b];
            const float var = bin_sum2_[d][b] / bin_n_[d][b] - mean * mean;
            dst[b].mean = mean;
            dst[b].sigma = sqrtf(std::max(0.0f, var));
            dst[b].peak = bin_peak_[d][b];
            dst[b].trip = std::max(dst[b].peak * 1.2f,
                                  std::max(mean + 6 * dst[b].sigma, mean + 0.15f));
            if (!std::isfinite(dst[b].trip) || dst[b].trip >= kOvercurrentTripAmps) {
              stopLearn("baseline too high for safe threshold"); return;
            }
            dst[b].valid = true;
            ++learn_coverage_[d];
          }
        }
        learn_acc_.runs = 3;
        learn_acc_.profile_tag = kLoadProfileTag;
        learn_active_ = false;
        learn_ready_ = true;
        copy(calNote, sizeof(calNote), "3 passes each way; PRESS saves table");
        return;
      }
      snprintf(calNote, sizeof(calNote), "%u of 6 traversals complete", learn_run_);
    }
    learn_pause_ms_ = millis();
    return;
  }
  if (learn_preparing_ || !learn_released_ || door.referencing()) return;
  if (door.phase() == DoorPhase::RunLimit && door.direction() != learn_dir_) {
    stopLearn("unexpected direction - run discarded"); return;
  }
  if (door.phase() != DoorPhase::RunLimit || !door.duty() || source || target ||
      door.pwmOnMs() < store.springInrushSkipMs() || millis() - learn_sample_ms_ < 20) return;
  learn_sample_ms_ = millis();
  const int64_t pos = int64_t(door.position()) * (store.cal.close_edge_counts > 0 ? 1 : -1);
  const int32_t windup = store.springWindupCounts();
  if (pos < 0 || pos > span ||
      (learn_dir_ == Travel::Close ? pos < windup : span - pos < windup)) return;
  const int b = door.binIndex();
  const int d = learn_dir_ == Travel::Close ? 0 : 1;
  const float a = fabsf(door.amps());
  if (!std::isfinite(a)) { stopLearn("invalid current sample"); return; }
  ++bin_n_[d][b];
  bin_sum_[d][b] += a;
  bin_sum2_[d][b] += a * a;
  bin_peak_[d][b] = std::max(bin_peak_[d][b], a);
  learn_seen_[b] = true;
}

const char* App::seatedStartBlock() const {
  if (door.limitBenchNo()) return "disable NO bench switch mode first";
  if (door.phase() == DoorPhase::Fault) return "acknowledge fault in Status first";
  if (!door.idle()) return "stop the motor first";
  if (!store.cal.current_zero_ok || !store.cal.jitter_ok)
    return "calibrate current zero and jitter first";
  if (!store.cal.direction_ok) return "verify motor direction first";
  if (!store.cal.open_marker_ok || !store.cal.close_marker_ok ||
      !store.cal.close_edge_counts) return "calibrate both markers first";
  if (!door.positionTrusted() && !door.closeMark())
    return "establish position in Diagnostics first";
  if (!door.magnetOk()) return "healthy encoder required";
  if (door.bothMarks() || door.openMarkForced() || door.closeMarkForced())
    return "check physical marker inputs";
  if (store.settings.pwm_creep_duty < store.settings.pwm_min_duty ||
      !store.settings.pwm_creep_duty || store.settings.pwm_creep_duty > kPwmMaxDuty)
    return "creep must allow stall detection";
  if (!std::isfinite(store.settings.snug_amps) || store.settings.snug_amps <= 0 ||
      store.settings.snug_amps >= kOvercurrentTripAmps)
    return "snug current must be below hard trip";
  return nullptr;
}

void App::captureSeated(bool by_stall) {
  seated_candidate_counts_ = door.position();
  seated_by_stall_ = by_stall;
  seated_candidate_ = true;
  seated_active_ = false;
  door.cancel(); // PWM off; a stall fault stays latched until confirmation.
  copy(calNote, sizeof(calNote), "check door seated; PRESS accepts");
}

void App::updateSeated() {
  const bool was_active = seated_active_;
  updateSeatedMotion();
  if (was_active && !seated_active_) {
    copy(seated_stop_reason_, sizeof(seated_stop_reason_),
         seated_candidate_ ? (seated_by_stall_ ? "encoder stalled" : "snug current limit")
                           : calNote);
    if (door.fault() == FaultId::HardOvercurrent) {
      seated_current_stop_ = true;
      seated_stop_limit_ = kOvercurrentTripAmps;
    }
    if (seated_current_stop_) seated_stop_amps_ = fabsf(door.amps());
  }
}

void App::updateSeatedMotion() {
  if (seated_candidate_ && (!door.positionTrusted() || !door.magnetOk())) {
    seated_candidate_ = false;
    copy(calNote, sizeof(calNote), "reference lost - repeat calibration");
  }
  if (!seated_active_) return;
  if (door.phase() == DoorPhase::Fault) {
    if (door.fault() == FaultId::MotionStall && seated_powered_ &&
        seated_marker_seen_ && door.direction() == Travel::Close &&
        door.positionTrusted() && door.magnetOk()) {
      captureSeated(true);
    } else {
      seated_active_ = false;
      copy(calNote, sizeof(calNote), door.fault() == FaultId::SensorFault
                                       ? door.lastHint() : faultName(door.fault()));
    }
    return;
  }
  if ((!door.positionTrusted() && !seated_reference_) || !door.magnetOk()) {
    door.cancel();
    seated_active_ = false;
    copy(calNote, sizeof(calNote), "reference lost - repeat calibration");
    return;
  }
  if (door.limitBenchNo() || door.openMarkForced() || door.closeMarkForced() ||
      door.bothMarks()) {
    door.cancel();
    seated_active_ = false;
    copy(calNote, sizeof(calNote), "check physical marker inputs - not accepted");
    return;
  }
  if (seated_backoff_) {
    // Share the marker probe's release, clearance, timeout and travel bounds.
    updateMarkerProbe(false);
    if (seated_reference_ && !door.positionTrusted() && probe_released_ &&
        probe_phase_ != ProbePhase::Idle && store.cal.close_release_ok) {
      const int64_t sign = store.cal.close_edge_counts < 0 ? -1 : 1;
      const int64_t release = -sign * int64_t(store.cal.close_release_offset);
      if (release >= 0 && release <= kMarkerBackoffCounts &&
          release < std::abs(int64_t(store.cal.close_edge_counts))) {
        const int32_t before = door.position();
        // Preserve motion since the captured release edge and all probe deltas.
        door.setKnownPosition(store.cal.close_edge_counts + store.cal.close_release_offset +
                              (before - probe_release_position_));
        const int32_t shift = door.position() - before;
        probe_backoff_start_ += shift;
        probe_release_position_ += shift;
      }
    }
    if (probe_phase_ == ProbePhase::Idle) {
      seated_active_ = false;
    } else if (probe_phase_ == ProbePhase::Seek) {
      probe_phase_ = ProbePhase::Idle;
      seated_backoff_ = false;
      seated_return_start_ = door.position();
      seated_return_bound_ = std::abs(int64_t(door.position()) - probe_backoff_start_) + 800;
      seated_return_ms_ = millis();
      seated_best_position_ = door.position();
      door.holdCreep(); // Continue beyond the fresh CLOSE edge to seat.
    }
    return;
  }
  if (seated_reference_ &&
      (millis() - seated_return_ms_ >= 5000 ||
       std::abs(int64_t(door.position()) - seated_return_start_) > seated_return_bound_)) {
    door.cancel();
    seated_active_ = false;
    copy(calNote, sizeof(calNote), "CLOSE reference return limit - not accepted");
    return;
  }
  // running() includes PWM blanking and relay settle; those cannot seat a door.
  if (door.phase() != DoorPhase::Calibrating || !door.duty()) return;
  const uint32_t now = millis();
  const int64_t sign = store.cal.close_edge_counts < 0 ? -1 : 1;
  const int32_t tolerance = store.settings.as5600_min_progress_counts > 8
                               ? store.settings.as5600_min_progress_counts : 8;
  if (!seated_powered_) seated_best_position_ = door.position();
  if (door.direction() != Travel::Close ||
      sign * (int64_t(door.position()) - seated_best_position_) < -tolerance) {
    door.cancel();
    door.setTrusted(false);
    seated_active_ = false;
    copy(calNote, sizeof(calNote), "wrong direction - repeat direction check");
    return;
  }
  if (sign * (int64_t(door.position()) - seated_best_position_) > 0)
    seated_best_position_ = door.position();
  if (!seated_powered_) {
    seated_powered_ = true;
    seated_powered_ms_ = now;
    copy(calNote, sizeof(calNote), "seeking close marker");
  }
  if (door.closeMark() && !door.closeMarkForced() && !seated_marker_seen_) {
    if (seated_reference_) {
      door.setKnownPosition(store.cal.close_edge_counts);
      seated_best_position_ = door.position();
      seated_reference_ = false;
    }
    seated_marker_seen_ = true;
    seated_marker_ms_ = now;
    copy(calNote, sizeof(calNote), "monitoring seating after close marker");
  }
  if (!seated_marker_seen_ && door.positionTrusted() && sign * int64_t(door.position()) >
      sign * int64_t(store.cal.close_edge_counts) +
          std::max<int32_t>(0, store.settings.travel_cap_counts)) {
    door.cancel();
    seated_active_ = false;
    copy(calNote, sizeof(calNote), "close marker travel cap - not accepted");
    return;
  }
  if (seated_marker_seen_ && now - seated_marker_ms_ >= kSeatedAfterMarkerMs) {
    door.cancel();
    seated_active_ = false;
    copy(calNote, sizeof(calNote), "seat timeout after marker - not accepted");
    return;
  }
  const bool high = now - seated_powered_ms_ >= kSeatedInrushMs &&
      fabsf(door.amps()) >= store.settings.snug_amps;
  if (!high) {
    seated_high_ = false;
  } else if (!seated_high_) {
    seated_high_ = true;
    seated_high_ms_ = now;
  } else if (now - seated_high_ms_ >= kSeatedCurrentHoldMs) {
    seated_current_stop_ = true;
    seated_stop_limit_ = store.settings.snug_amps;
    if (seated_marker_seen_) {
      captureSeated(false);
    } else {
      door.cancel();
      seated_active_ = false;
      copy(calNote, sizeof(calNote), "current before close marker - not accepted");
    }
  }
}

void App::updateCal() {
  if (screen_ == Screen::CalStroke && stroke_move_) {
    if (stroke_probe_) updateMarkerProbe(true);
    if (stroke_move_ && !door.running()) {
      stroke_move_ = false;
      stroke_ready_ = !stroke_probe_ && door.idle() && door.openMark() &&
          !door.bothMarks() && door.magnetOk() && door.positionTrusted();
      if (stroke_ready_) door.setOriginHere();
      copy(calNote, sizeof(calNote), stroke_ready_ ? "OPEN edge ready - measure now" :
          (door.phase() == DoorPhase::Fault ? faultName(door.fault()) : "move incomplete - check OPEN"));
    }
  }
  if (screen_ == Screen::CalJitter && door.idle()) {
    door.sampleJitter(jitter_min_, jitter_max_);
  }
  if (screen_ == Screen::CalOpenMarker) updateMarkerProbe(true);
  if (screen_ == Screen::CalCloseMarker) updateMarkerProbe(false);
  if (screen_ == Screen::CalSeated) updateSeated();
  if (screen_ == Screen::CalDirection && door.running()) {
    door.holdCreep();
    if (millis() - stage_t0_ > 1200) {
      door.cancel();
    }
  }
  if (screen_ == Screen::CalSpringTakeup && spring_pulse_running_ &&
      door.idle()) {
    spring_pulse_running_ = false;
    int32_t d = door.position() - spring_pulse_start_;
    if (d < 0) {
      d = -d;
    }
    spring_pulse_delta_ = d;
    const int32_t spi = store.derivedStepsPerInch();
    if (spi > 0 && d > 0) {
      pending_float_ = static_cast<float>(d) / static_cast<float>(spi);
    }
  }
  updateLearn();
  updateDrift();
}

void App::clearDiagInject() {
  sim_open_until_ = 0;
  sim_close_until_ = 0;
  sim_key_on_ = false;
  door.clearMarkForce();
  if (key_) {
    last_key_ = key_->state();
  }
  last_open_rocker_ = open_rocker;
  last_close_rocker_ = close_rocker;
  key_capture_ = 0;
  resetKeyBump();
}

void App::pulseRocker(bool open) {
  const uint32_t now = millis();
  uint32_t hold = store.settings.switch_debounce_ms + 50;
  if (hold < 80) {
    hold = 80;
  }
  if (open) {
    sim_open_until_ = now + hold;
  } else {
    sim_close_until_ = now + hold;
  }
}

void App::pulseKey() {
  const BottleKeySensor::State cur = effectiveKey();
  sim_key_on_ = true;
  sim_key_ = cur == BottleKeySensor::State::Present
                 ? BottleKeySensor::State::Absent
                 : BottleKeySensor::State::Present;
}

void App::resetKeyBump() {
  key_bump_fill_ = 0;
  key_bump_n_ = 0;
  key_bump_ready_ = false;
  key_bump_level_ = 0;
  calNote[0] = 0;
}

void App::watchKeyBump() {
  if (screen_ != Screen::CalBottleKey || key_capture_ != 1) {
    return;
  }
  const int32_t adc = key_->rawAdc();
  key_bump_[key_bump_fill_] = static_cast<uint16_t>(adc);
  key_bump_fill_ = static_cast<uint8_t>((key_bump_fill_ + 1) % kKeyBumpSamples);
  if (key_bump_n_ < kKeyBumpSamples) {
    key_bump_n_++;
  }
  if (key_bump_n_ < kKeyBumpSamples) {
    return;
  }
  int32_t lo = 4095;
  int32_t hi = 0;
  int32_t sum = 0;
  for (uint8_t i = 0; i < kKeyBumpSamples; ++i) {
    const int32_t s = key_bump_[i];
    if (s < lo) {
      lo = s;
    }
    if (s > hi) {
      hi = s;
    }
    sum += s;
  }
  if (hi - lo > kKeyBumpSpread) {
    return;
  }
  const int32_t mean = sum / kKeyBumpSamples;
  const int32_t rest = key_->absentLevel();
  const int32_t dev = mean > rest ? mean - rest : rest - mean;
  if (dev <= kKeyBumpMinDev) {
    return;
  }
  key_bump_level_ = static_cast<uint16_t>(mean);
  key_bump_ready_ = true;
  calNote[0] = 0;
}

void App::recaptureKey() {
  if (key_capture_ == 0) {
    key_->captureAbsent();
    key_capture_ = 1;
    resetKeyBump();
    calNote[0] = 0;
    return;
  }
  if (screen_ == Screen::CalBottleKey) {
    uint16_t level = 0;
    bool have = false;
    if (key_bump_ready_) {
      level = key_bump_level_;
      have = true;
    } else {
      const int adc = key_->rawAdc();
      const int rest = key_->absentLevel();
      const int dev = adc > rest ? adc - rest : rest - adc;
      if (dev > kKeyBumpMinDev) {
        level = static_cast<uint16_t>(adc);
        have = true;
      }
    }
    if (!have) {
      copy(calNote, sizeof(calNote), "hold magnet, then PRESS");
      return;
    }
    key_->acceptPresent(level);
  } else {
    key_->capturePresent();
  }
  store.settings.bottle_key_absent_adc = key_->absentLevel();
  store.settings.bottle_key_present_adc = key_->presentLevel();
  store.cal.bottle_key_ok = true;
  key_capture_ = 0;
}

BottleKeySensor::State App::effectiveKey() const {
  if (sim_key_on_) {
    return sim_key_;
  }
  return key_->state();
}

void App::noteKeyEdge() {
  if (!key_ || screen_ != Screen::DiagBottleKey) {
    return;
  }
  const BottleKeySensor::State ks = effectiveKey();
  if (ks == BottleKeySensor::State::Unknown || ks == last_key_ ||
      last_key_ == BottleKeySensor::State::Unknown) {
    return;
  }
  KeyLogEntry& e = key_log_[key_log_head_];
  e.ms = millis();
  e.adc = key_->rawAdc();
  e.state = ks;
  e.sim = sim_key_on_;
  key_log_head_ = static_cast<uint8_t>((key_log_head_ + 1) % kKeyLogLen);
  if (key_log_n_ < kKeyLogLen) {
    key_log_n_++;
  }
  last_key_edge_ms = e.ms;
}

void App::resetKeyLog() {
  key_log_n_ = 0;
  key_log_head_ = 0;
}

void App::pollTriggers() {
  noteKeyEdge();
  const bool open_edge = open_rocker && !last_open_rocker_;
  const bool close_edge = close_rocker && !last_close_rocker_;
  last_open_rocker_ = open_rocker;
  last_close_rocker_ = close_rocker;
  if (door.recovering()) {
    last_key_ = effectiveKey(); return;
  }
  if (door.phase() == DoorPhase::Fault) {
    // Consume every input edge, including rejected acknowledgements. A held
    // rocker must not acknowledge later merely because the condition clears.
    last_key_ = effectiveKey();
    if ((open_edge || close_edge) && !(open_rocker && close_rocker) &&
        door.acknowledgeOperatorFault()) {
      goStatus();
      rocker_retry_pending_ = true;
      copy(ignore_, sizeof(ignore_), "acknowledged; release then press to retry");
    }
    return;
  }
  if (owner_ != MotorOwner::Som) {
    last_key_ = effectiveKey(); return;
  }
  if (rocker_retry_pending_) {
    last_key_ = effectiveKey();
    if (!(open_edge || close_edge) || (open_rocker && close_rocker)) return;
    // Calibration prerequisites still apply. Never queue a delayed restart.
    if (!store.somReady()) return;
    if (!door.positionTrusted() && !door.departureReady()) {
      if (door.startReference()) rocker_retry_pending_ = false;
      return;
    }
    rocker_retry_pending_ = false;
  }
  if (somBlocked()) {
    last_key_ = effectiveKey(); return;
  }

  const BottleKeySensor::State ks = effectiveKey();
  bool key_open = false;
  bool key_close = false;
  if (ks != last_key_ && ks != BottleKeySensor::State::Unknown &&
      screen_ != Screen::DiagBottleKey) {
    last_key_edge_ms = millis();
    const bool present = ks == BottleKeySensor::State::Present;
    const bool absent_opens = store.settings.trigger_absent_opens;
    if (absent_opens) {
      key_open = !present;
      key_close = present;
    } else {
      key_open = present;
      key_close = !present;
    }
  }
  last_key_ = ks;

  bool want_open = false;
  bool want_close = false;
  if (open_edge && close_edge) {
    want_open = true;
  } else if (open_edge) {
    want_open = true;
  } else if (close_edge) {
    want_close = true;
  } else if (key_open) {
    want_open = true;
  } else if (key_close) {
    want_close = true;
  }

  if (want_open) {
    if (door.direction() == Travel::Open && door.running()) {
      copy(ignore_, sizeof(ignore_), "already opening");
      return;
    }
    if (door.openMark() && door.idle()) {
      copy(ignore_, sizeof(ignore_), "at limit");
      return;
    }
    door.requestOpen();
  } else if (want_close) {
    if (door.direction() == Travel::Close && door.running()) {
      copy(ignore_, sizeof(ignore_), "already closing");
      return;
    }
    if (door.closeMark() && door.idle() && door.positionTrusted() &&
        door.position() >= store.cal.seated_counts - 30) {
      copy(ignore_, sizeof(ignore_), "at limit");
      return;
    }
    door.requestClose();
  }
}

void App::pollMomentary(bool down, bool& last, uint32_t& edge_ms,
                        uint32_t& down_ms, bool& hold_sent, bool revert_turn) {
  const uint32_t now = millis();
  const uint32_t db = store.settings.switch_debounce_ms;
  uint32_t hold_min = store.settings.ec11_hold_min_ms;
  uint32_t hold_max = store.settings.ec11_hold_max_ms;
  if (hold_min < 150) {
    hold_min = kEc11HoldMinMs;
  }
  if (hold_max < hold_min) {
    hold_max = kEc11HoldMaxMs;
  }

  if (down != last) {
    if (now - edge_ms < db) {
      return;
    }
    last = down;
    edge_ms = now;
    if (down) {
      down_ms = now;
      hold_sent = false;
      if (revert_turn) {
        revertRecentTurn();
      }
    } else if (!hold_sent) {
      const uint32_t held = now - down_ms;
      last_press_ms = held;
      if (revert_turn) {
        revertRecentTurn();
      }
      if (held >= hold_min) {
        handle(Cmd::Hold, 0);
      } else {
        handle(Cmd::Press, 0);
      }
    }
    return;
  }

  edge_ms = now;
  if (down && !hold_sent) {
    const uint32_t held = now - down_ms;
    if (held >= hold_min) {
      last_press_ms = held;
      if (revert_turn) {
        revertRecentTurn();
      }
      handle(Cmd::Hold, 0);
      hold_sent = true;
    }
  }
}

void App::pollInputs() {
  const uint32_t now = millis();
  const uint32_t db = store.settings.switch_debounce_ms;
  const bool sw = digitalRead(pins::kRotarySw) ==
                  (kRotarySwitchActiveLow ? LOW : HIGH);
  pollMomentary(sw, last_sw_, sw_change_ms_, sw_down_ms_, sw_hold_sent_, true);
  const bool user = digitalRead(pins::kUserButton) == LOW;
  pollMomentary(user, last_user_, user_change_ms_, user_down_ms_,
                user_hold_sent_, false);

  const bool oraw =
      digitalRead(pins::kOpenButton) == (kTriggerActiveLow ? LOW : HIGH);
  const bool craw =
      digitalRead(pins::kCloseButton) == (kTriggerActiveLow ? LOW : HIGH);
  if (oraw != open_raw_ || craw != close_raw_) {
    if (now - rocker_change_ms_ >= db) {
      if (oraw && !open_rocker) {
        open_edges++;
        last_open_edge_ms = now;
      }
      if (craw && !close_rocker) {
        close_edges++;
        last_close_edge_ms = now;
      }
      open_rocker = oraw;
      close_rocker = craw;
      open_raw_ = oraw;
      close_raw_ = craw;
      rocker_change_ms_ = now;
    }
  } else {
    rocker_change_ms_ = now;
  }
  if (now >= sim_open_until_) {
    open_rocker = open_raw_;
  } else {
    if (!open_rocker) {
      open_edges++;
      last_open_edge_ms = now;
    }
    open_rocker = true;
  }
  if (now >= sim_close_until_) {
    close_rocker = close_raw_;
  } else {
    if (!close_rocker) {
      close_edges++;
      last_close_edge_ms = now;
    }
    close_rocker = true;
  }

  if (effectiveKey() == BottleKeySensor::State::Present) {
    if (key_present_ms == 0) {
      key_present_ms = now;
    }
  } else {
    key_present_ms = 0;
  }
}

void App::pushHist() {
  hall_hist_[hist_head_] = key_->rawAdc();
  const float a = fabsf(door.amps());
  uint16_t ca = static_cast<uint16_t>(a * 100.0f + 0.5f);
  if (ca > 400) {
    ca = 400;
  }
  amp_hist_[hist_head_] = ca;
  hist_head_ = (hist_head_ + 1) % kHistLen;
  if (hist_count_ < kHistLen) {
    hist_count_++;
  }
}

MotionTrace motionTrace;

void App::update() {
  const uint32_t now = millis();
  pollInputs();
  if (door.idle() && fabsf(door.amps()) < kSeatedDecayAmps) {
    store.syncDriftGeometry();
    if (store.drift_unsaved >= 20 && now - drift_save_ms_ >= 60000) {
      drift_save_ms_ = now;
      drift_save_failed_ = !store.saveDrift();
    }
  }
  if (now - last_ctrl_ms_ >= kControlLoopMs) {
    last_ctrl_ms_ = now;
    const uint32_t samples_before_key = key_->sampleCount();
    key_->update();
    if (key_->sampleCount() != samples_before_key) {
      watchKeyBump();
    }
    pollTriggers();
    updateCal();
    maybeBlank(now);
  }
  motionTrace.update(now, door.encoderCounts(), door.amps(), door.duty(),
      uint8_t(door.phase()), uint8_t(door.fault()), uint8_t(door.direction()),
      (door.openMark() ? 1 : 0) | (door.closeMark() ? 2 : 0) |
      (door.magnetOk() ? 4 : 0) | (door.positionTrusted() ? 8 : 0) |
      ((door.limitBenchNo() || door.openMarkForced() || door.closeMarkForced()) ? 32 : 0),
      door.running());
  if (now - last_hist_ms_ >= 200) {
    last_hist_ms_ = now;
    pushHist();
  }
#if defined(AS5600_UART_BRIDGE)
  updateBridgeStream();
#endif
  if (!store.networking_active) {
    sta_up_ = ap_up_ = false;
    copy(net_label_, sizeof(net_label_), "NETWORK OFF");
    return;
  }
  sta_up_ = WiFi.status() == WL_CONNECTED;
  ap_up_ = WiFi.getMode() == WIFI_AP || WiFi.getMode() == WIFI_AP_STA;
  if (sta_up_) {
    snprintf(net_label_, sizeof(net_label_), "STA %s",
             WiFi.localIP().toString().c_str());
  } else if (ap_up_) {
    char ap[33];
    strncpy(ap, store.settings.wifi_ap_ssid, sizeof(ap) - 1);
    ap[sizeof(ap) - 1] = 0;
    snprintf(net_label_, sizeof(net_label_), "AP %s", ap);
  } else {
    copy(net_label_, sizeof(net_label_), "net down");
  }
}

void App::listItem(uint8_t i, const char* label, const char* value, uint8_t pip,
                   bool sel) {
  if (i >= kMenuCapacity) {
    return;
  }
  copy(view_.items[i].label, sizeof(view_.items[i].label), label);
  copy(view_.items[i].value, sizeof(view_.items[i].value), value);
  view_.items[i].pip = pip;
  view_.items[i].sel = sel;
}

uint8_t App::compactMenu(uint8_t total) {
  if (total > kMenuCapacity) total = kMenuCapacity;
  uint8_t vis = kMenuVisible;
  if (vis > kMenuCapacity) {
    vis = kMenuCapacity;
  }
  if (total <= vis) {
    view_.nitems = total;
    return 0;
  }
  uint8_t start = 0;
  if (cursor_ >= vis) {
    start = cursor_ - vis + 1;
  }
  if (start + vis > total) {
    start = total - vis;
  }
  for (uint8_t i = 0; i < vis; ++i) {
    view_.items[i] = view_.items[start + i];
  }
  view_.nitems = vis;
  return start;
}

void App::row(uint8_t i, const char* k, const char* v, bool dim, bool sel) {
  if (i >= 6) {
    return;
  }
  copy(view_.rows[i].k, sizeof(view_.rows[i].k), k);
  copy(view_.rows[i].v, sizeof(view_.rows[i].v), v);
  view_.rows[i].dim = dim ? 1 : 0;
  view_.rows[i].sel = sel ? 1 : 0;
}

void App::ftr2(const char* a, const char* b) {
  copy(view_.ftr[0], sizeof(view_.ftr[0]), a);
  copy(view_.ftr[1], sizeof(view_.ftr[1]), b);
  view_.nftr = 2;
}

void App::ftr3(const char* a, const char* b, const char* c) {
  copy(view_.ftr[0], sizeof(view_.ftr[0]), a);
  copy(view_.ftr[1], sizeof(view_.ftr[1]), b);
  copy(view_.ftr[2], sizeof(view_.ftr[2]), c);
  view_.nftr = 3;
}

void App::pin(const char* parts, const char* lv) {
  copy(view_.pin_parts, sizeof(view_.pin_parts), parts);
  copy(view_.pin_lv, sizeof(view_.pin_lv), lv);
  view_.show_pin = true;
}

const char* App::actionWord() const {
  if (door.phase() == DoorPhase::Fault) {
    return faultName(door.fault());
  }
  if (door.fault() == FaultId::PositionUnknown && door.idle()) {
    return "POSITION UNKNOWN";
  }
  switch (door.phase()) {
    case DoorPhase::Idle:
      if (door.closeMark()) {
        return "CLOSED";
      }
      if (door.openMark()) {
        return "OPEN";
      }
      return "IDLE";
    case DoorPhase::RampUp:
    case DoorPhase::Cruise:
    case DoorPhase::RampDown:
    case DoorPhase::CreepOpen:
      return door.direction() == Travel::Open ? "OPENING" : "CLOSING";
    case DoorPhase::CreepClose:
    case DoorPhase::Snug:
      return "SNUG";
    case DoorPhase::Jog:
      return "JOG";
    case DoorPhase::RunLimit:
      return door.direction() == Travel::Open ? "OPENING" : "CLOSING";
      return "CAL";
    default:
      return phaseName(door.phase());
  }
}

char App::actionClass() const {
  if (door.phase() == DoorPhase::Fault ||
      (door.fault() == FaultId::PositionUnknown && door.idle())) {
    return 'f';
  }
  if (door.running()) {
    return 'm';
  }
  return ' ';
}

#if defined(AS5600_UART_BRIDGE)
namespace {
constexpr uint32_t kBridgeStreamGapMs = 250;
constexpr uint8_t kSnapStatusTimeout = 0xFE;
constexpr uint8_t kSnapStatusFail = 0xFD;
}  // namespace

void App::pushBridgeStreamHist(uint16_t value, uint8_t snap_status) {
  bridge_stream_hist_[bridge_stream_hist_head_] = value;
  bridge_stream_snap_status_[bridge_stream_hist_head_] = snap_status;
  bridge_stream_hist_head_ =
      static_cast<uint8_t>((bridge_stream_hist_head_ + 1) % kHistLen);
  if (bridge_stream_hist_count_ < kHistLen) {
    bridge_stream_hist_count_++;
  }
}

void App::sendBridgeStreamSample() {
  if (!bridge_stream_running_ || door.bridgeBusy()) {
    return;
  }
  as5600_link::BridgeCmd cmd = as5600_link::BridgeCmd::Ping;
  switch (bridge_graph_cmd_) {
    case 0:
      cmd = as5600_link::BridgeCmd::Ping;
      break;
    case 1:
      cmd = as5600_link::BridgeCmd::Snap;
      break;
    default:
      return;
  }
  bridge_req_id_ = static_cast<uint8_t>((bridge_req_id_ + 1) & 0xFF);
  if (bridge_req_id_ == 0) {
    bridge_req_id_ = 1;
  }
  door.clearBridgeReply();
  if (!door.sendBridgeCommand(cmd, bridge_req_id_)) {
    copy(ignore_, sizeof(ignore_), "bridge busy");
    bridge_stream_waiting_ = false;
    return;
  }
  bridge_stream_waiting_ = true;
}

void App::sampleBridgeDeltaStream() {
  if (!door.busOk()) {
    return;
  }
  const uint32_t frame_ms = door.streamFrameMs();
  if (frame_ms == 0 || frame_ms == bridge_delta_last_frame_ms_) {
    return;
  }
  bridge_delta_last_frame_ms_ = frame_ms;

  const uint16_t raw = door.rawAngle();
  if (!bridge_delta_have_last_) {
    bridge_stream_last_raw_ = raw;
    bridge_delta_have_last_ = true;
    return;
  }

  int32_t d = static_cast<int32_t>(raw) -
              static_cast<int32_t>(bridge_stream_last_raw_);
  if (d > 2048) {
    d -= 4096;
  }
  if (d < -2048) {
    d += 4096;
  }
  bridge_stream_last_raw_ = raw;

  uint8_t meta = 0;
  uint16_t sample = 0;
  if (d > 0) {
    meta = 1;
    sample = static_cast<uint16_t>(d);
  } else if (d < 0) {
    meta = 2;
    sample = static_cast<uint16_t>(-d);
  }
  pushBridgeStreamHist(sample, meta);
}

void App::startBridgeStream(int8_t cmd_idx) {
  bridge_graph_cmd_ = cmd_idx;
  bridge_stream_running_ = true;
  bridge_stream_waiting_ = false;
  bridge_stream_hist_head_ = 0;
  bridge_stream_hist_count_ = 0;
  bridge_stream_last_agc_ = 0;
  bridge_stream_last_raw_ = 0;
  bridge_delta_last_frame_ms_ = 0;
  bridge_delta_have_last_ = false;
  bridge_stream_next_ms_ = 0;
  door.clearBridgeReply();
}

void App::pauseBridgeStream() {
  bridge_stream_running_ = false;
  bridge_stream_waiting_ = false;
}

void App::clearBridgeGraph() {
  bridge_graph_cmd_ = -1;
  bridge_stream_running_ = false;
  bridge_stream_waiting_ = false;
  bridge_stream_hist_head_ = 0;
  bridge_stream_hist_count_ = 0;
  bridge_stream_last_agc_ = 0;
  bridge_stream_last_raw_ = 0;
  bridge_delta_last_frame_ms_ = 0;
  bridge_delta_have_last_ = false;
}

void App::updateBridgeStream() {
  if (!bridge_stream_running_ || bridge_graph_cmd_ < 0 ||
      screen_ != Screen::DiagUartBridge) {
    return;
  }

  if (bridge_graph_cmd_ == 2) {
    sampleBridgeDeltaStream();
    return;
  }

  if (bridge_stream_waiting_ && !door.bridgeBusy() && door.bridgeReplyReady()) {
    const as5600_link::BridgeReply& r = door.bridgeReply();
    if (bridge_graph_cmd_ == 0) {
      uint16_t sample = 0;
      uint8_t snap_status = kSnapStatusFail;
      if (r.type == as5600_link::kReplyPong ||
          (r.type == as5600_link::kReplyNack && r.nack_code == 0xFF)) {
        sample = static_cast<uint16_t>(r.rtt_ms > 0xFFFF ? 0xFFFF : r.rtt_ms);
        snap_status = r.type == as5600_link::kReplyPong ? 0 : kSnapStatusTimeout;
      }
      pushBridgeStreamHist(sample, snap_status);
    } else if (bridge_graph_cmd_ == 1) {
      if (r.type == as5600_link::kReplySnap) {
        bridge_stream_last_agc_ = r.snap_agc;
        bridge_stream_last_raw_ = r.snap_raw;
        pushBridgeStreamHist(r.snap_magnitude, r.snap_status);
      } else if (r.type == as5600_link::kReplyNack && r.nack_code == 0xFF) {
        pushBridgeStreamHist(0, kSnapStatusTimeout);
      } else {
        pushBridgeStreamHist(0, kSnapStatusFail);
      }
    }
    bridge_stream_waiting_ = false;
    bridge_stream_next_ms_ = millis() + kBridgeStreamGapMs;
  }

  if (!bridge_stream_waiting_ && !door.bridgeBusy() &&
      millis() >= bridge_stream_next_ms_) {
    sendBridgeStreamSample();
  }
}

void App::sendBridgeCmd(uint8_t idx) {
  if (idx > 4) {
    return;
  }
  if (idx == 0 || idx == 1 || idx == 2) {
    if (bridge_stream_running_ && bridge_graph_cmd_ == static_cast<int8_t>(idx)) {
      pauseBridgeStream();
      return;
    }
    startBridgeStream(static_cast<int8_t>(idx));
    return;
  }
  clearBridgeGraph();
  if (door.bridgeBusy()) {
    return;
  }
  bridge_req_id_ = static_cast<uint8_t>((bridge_req_id_ + 1) & 0xFF);
  if (bridge_req_id_ == 0) {
    bridge_req_id_ = 1;
  }
  door.clearBridgeReply();
  as5600_link::BridgeCmd cmd = as5600_link::BridgeCmd::Jitter;
  uint16_t arg_ms = as5600_link::kJitterDefaultMs;
  if (idx == 4) {
    cmd = as5600_link::BridgeCmd::Scan;
    arg_ms = 0;
  }
  if (!door.sendBridgeCommand(cmd, bridge_req_id_, arg_ms)) {
    copy(ignore_, sizeof(ignore_), "bridge busy");
  }
}

void App::formatBridgeHero(char* out, size_t len) const {
  if (bridge_stream_running_ && door.bridgeBusy()) {
    copy(out, len, "WAIT");
    return;
  }
  if (bridge_graph_cmd_ == 0 && bridge_stream_hist_count_ > 0) {
    const uint16_t latest =
        bridge_stream_hist_[bridgeStreamHistChronoIndex(
            bridge_stream_hist_count_ - 1)];
    if (latest >= as5600_link::kCmdTimeoutMs) {
      copy(out, len, "TIMEOUT");
    } else {
      snprintf(out, len, "RTT %u ms", latest);
    }
    return;
  }
  if (bridge_graph_cmd_ == 1 && bridge_stream_hist_count_ > 0) {
    const uint8_t status = bridge_stream_snap_status_[bridgeStreamHistChronoIndex(
        bridge_stream_hist_count_ - 1)];
    if (status == kSnapStatusTimeout) {
      copy(out, len, "TIMEOUT");
    } else if (status == kSnapStatusFail) {
      copy(out, len, "FAIL");
    } else {
      copy(out, len, as5600_link::magnetStatusLabel(status));
    }
    return;
  }
  if (bridge_graph_cmd_ == 2 && bridge_stream_hist_count_ > 0) {
    const uint8_t idx = bridgeStreamHistChronoIndex(bridge_stream_hist_count_ - 1);
    const uint16_t abs_d = bridge_stream_hist_[idx];
    const uint8_t sign = bridge_stream_snap_status_[idx];
    if (sign == 1) {
      snprintf(out, len, "+%u cnt", abs_d);
    } else if (sign == 2) {
      snprintf(out, len, "-%u cnt", abs_d);
    } else {
      copy(out, len, "0 cnt");
    }
    return;
  }
  if (door.bridgeBusy()) {
    copy(out, len, "WAIT");
    return;
  }
  if (!door.bridgeReplyReady()) {
    copy(out, len, "READY");
    return;
  }
  const as5600_link::BridgeReply& r = door.bridgeReply();
  switch (r.type) {
    case as5600_link::kReplyPong:
      snprintf(out, len, "RTT %lu ms",
               static_cast<unsigned long>(r.rtt_ms));
      break;
    case as5600_link::kReplySnap:
      copy(out, len, as5600_link::magnetStatusLabel(r.snap_status));
      break;
    case as5600_link::kReplyJitter:
      snprintf(out, len, "+/- %u cnt", r.jitter_pp);
      break;
    case as5600_link::kReplyScan: {
      if (r.scan_count == 0) {
        copy(out, len, "none found");
        break;
      }
      size_t n = 0;
      for (uint8_t i = 0; i < r.scan_count && n + 6 < len; ++i) {
        n += static_cast<size_t>(
            snprintf(out + n, len - n, "%s0x%X", i ? " " : "", r.scan_addrs[i]));
      }
      break;
    }
    case as5600_link::kReplyNack:
      if (r.nack_code == 0xFF) {
        copy(out, len, "TIMEOUT");
      } else if (r.nack_code == as5600_link::kNackBusy) {
        copy(out, len, "BUSY");
      } else if (r.nack_code == as5600_link::kNackI2c) {
        copy(out, len, "I2C FAIL");
      } else {
        copy(out, len, "NACK");
      }
      break;
    default:
      copy(out, len, "UNKNOWN");
      break;
  }
}
#endif

void App::compose() {
  memset(&view_, 0, sizeof(view_));
  view_.screen = screen_;
  view_.amps = fabsf(door.amps());
  view_.trip = door.binTrip();
  view_.pos_known = door.positionTrusted();
  view_.counts = door.position();
  view_.open_mark = door.openMark();
  view_.close_mark = door.closeMark();
  view_.moving = door.running();
  view_.fault_knob = door.phase() == DoorPhase::Fault;
  if (view_.pos_known && store.cal.close_edge_counts > 0) {
    int pct = static_cast<int>(
        (100L * door.position()) / store.cal.close_edge_counts);
    if (pct < 0) {
      pct = 0;
    }
    if (pct > 100) {
      pct = 100;
    }
    view_.pos_pct = pct;
  }
  view_.net_ap = !sta_up_ && ap_up_;
  copy(view_.hdr_net, sizeof(view_.hdr_net), net_label_);

  if (screen_ == Screen::ReferenceConfirm) {
    copy(view_.hdr_mode, sizeof(view_.hdr_mode), "REFERENCE POSITION");
    view_.hero = View::Hero::Action;
    copy(view_.hero_big, sizeof(view_.hero_big), "PATH CLEAR?");
    copy(view_.hero_sub, sizeof(view_.hero_sub),
         "Seek OPEN; active switch backs off and returns");
    ftr2("PRESS start", "HOLD cancel");
  } else if (screen_ == Screen::Status || screen_ == Screen::ModeMenu) {
    composeStatus();
  } else if (screen_ == Screen::Docs) {
    composeDocs();
  } else if (screen_ >= Screen::DiagMenu && screen_ <= Screen::DiagReference) {
    composeDiag();
  } else if (screen_ >= Screen::CalMenu && screen_ <= Screen::CalReview) {
    composeCal();
  } else {
    composeSet();
  }
}

int32_t App::driftSuggestion() const {
  if (!store.drift.baseline_ok || store.drift.baseline[0].n < 10 ||
      store.drift.baseline[1].n < 10) return 0;
  const int32_t floor = std::max<int32_t>(40, store.settings.marker_probe_tolerance_counts);
  int32_t proposed = std::max(store.drift.baseline[0].suggestion(floor),
                              store.drift.baseline[1].suggestion(floor));
  for (const auto& window : store.drift.recent) {
    const auto recent = window.summary();
    if (recent.n >= 30) proposed = std::max(proposed, recent.suggestion(floor));
  }
  return proposed;
}

void App::beginDrift() {
  door.setDriftVerification(false);
  drift_active_ = drift_ready_ = false; drift_runs_ = 0;
  drift_candidate_[0] = DriftSummary{}; drift_candidate_[1] = DriftSummary{};
  store.syncDriftGeometry();
  if (door.limitBenchNo() || door.openMarkForced() || door.closeMarkForced() ||
      door.bothMarks() || !door.idle() || !door.magnetOk() || !store.tablesArmed() ||
      !store.cal.seated_ok || !store.cal.stroke_ok || !store.cal.open_release_ok ||
      !store.cal.close_release_ok || !store.cal.direction_ok ||
      !store.cal.current_zero_ok || !store.cal.jitter_ok ||
      (!door.positionTrusted() && !door.departureReady()) ||
      (door.fault() != FaultId::None && door.fault() != FaultId::PositionUnknown)) {
    copy(calNote, sizeof(calNote), "need geometry, seated, table and healthy sensor"); return;
  }
  drift_prep_ = !door.openMark() && !door.closeMark();
  drift_dir_ = door.openMark() ? Travel::Close : Travel::Open;
  drift_seen_ = store.drift.completed;
  drift_reject_seen_ = store.drift.rejected;
  door.setDriftVerification(true);
  drift_active_ = drift_wait_ = true;
  drift_pause_ = millis() - 10000u;
  copy(calNote, sizeof(calNote), "normal motion; 10 s rests; PRESS stops");
}

void App::updateDrift() {
  if (screen_ != Screen::CalDriftRun || !drift_active_) return;
  if (door.recovering()) { copy(calNote, sizeof(calNote), door.lastHint()); return; }
  last_activity_ = millis();
  auto stop = [&](const char* why) {
    door.cancel(); drift_active_ = drift_ready_ = false;
    copy(calNote, sizeof(calNote), why);
  };
  if (door.fault() != FaultId::None && door.fault() != FaultId::PositionUnknown) {
    char why[48]; copy(why, sizeof(why), door.lastHint()); stop(why); return;
  }
  if (store.drift.rejected != drift_reject_seen_) {
    stop("move interrupted / obstruction; not saved"); return;
  }
  if (drift_wait_) {
    if (!door.idle()) { stop("unexpected motion during rest"); return; }
    if (millis() - drift_pause_ < 10000 || fabsf(door.amps()) >= kSeatedDecayAmps) return;
    drift_seen_ = store.drift.completed;
    if (drift_dir_ == Travel::Open) door.requestOpen(); else door.requestClose();
    if (!door.running()) { stop("move blocked - check position and switches"); return; }
    drift_wait_ = false;
    return;
  }
  if (door.running()) return;
  if (!door.idle() || !(drift_dir_ == Travel::Open ? door.openMark() : door.closeMark())) {
    stop("endpoint move incomplete"); return;
  }
  if (drift_prep_) drift_prep_ = false;
  else {
    if (store.drift.completed != drift_seen_ + 1) { stop("no valid release-to-marker sample"); return; }
    const int index = drift_dir_ == Travel::Open ? 0 : 1;
    drift_candidate_[index].add(store.drift.recent[index].summary().last);
    ++drift_runs_;
  }
  if (drift_runs_ == 20) {
    door.setDriftVerification(false);
    drift_active_ = false; drift_ready_ = true;
    copy(calNote, sizeof(calNote), "PRESS saves baseline; window unchanged"); return;
  }
  drift_dir_ = drift_dir_ == Travel::Open ? Travel::Close : Travel::Open;
  drift_wait_ = true; drift_pause_ = millis();
}
