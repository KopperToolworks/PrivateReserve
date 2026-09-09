#include "door.h"

#include "config.h"
#include "saved_limit_drive.h"
#include "encoder_health.h"
#include "travel_limit.h"

#include <cmath>
#include <esp_task_wdt.h>

namespace {
constexpr uint8_t kPwmCh = 0;
constexpr float kDecayAmps = 0.15f;
constexpr uint32_t kDecayMinMs = 50;
constexpr uint32_t kJogStepMinMs = 200;
constexpr uint32_t kJogStepMaxMs = 1000;
constexpr uint32_t kJogQueueMaxMs = 4000;
constexpr int32_t kJogStepMinCounts = 16;
constexpr int32_t kJogStepMaxCounts = 512;
constexpr int32_t kJogQueueMaxCounts = 2048;

float clampf(float v, float lo, float hi) {
  if (v < lo) {
    return lo;
  }
  if (v > hi) {
    return hi;
  }
  return v;
}

float hermite(float t) {
  t = clampf(t, 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}
}  // namespace

Door door;

void Door::begin(As5600Sensor* enc) {
  enc_ = enc;
  pinMode(pins::kPwm, OUTPUT);
  digitalWrite(pins::kPwm, LOW);
  pinMode(pins::kLimitUpper, INPUT_PULLUP);
  pinMode(pins::kLimitLower, INPUT_PULLUP);
  pinMode(pins::kDirectionRelay, OUTPUT);
  setRelay(Travel::Close);
  ledcSetup(kPwmCh, kPwmFrequencyHz, kPwmResolutionBits);
  ledcAttachPin(pins::kPwm, kPwmCh);
  applyDuty(0);
  analogSetAttenuation(ADC_11db);
  analogSetPinAttenuation(pins::kCurrentSense, ADC_11db);
  analogReadResolution(12);
  esp_task_wdt_init(kWatchdogTimeoutSec, true);
  esp_task_wdt_add(nullptr);
  delay(kAcs712CalDelayMs);
  captureZero();
  debounceMarks();
  if (enc_ && enc_->ok()) {
    last_raw_ = enc_->rawAngle();
  }
  if (!store.somReady()) {
    fault_ = FaultId::PositionUnknown;
  } else {
    fault_ = FaultId::PositionUnknown;
    trusted_ = false;
  }
  phase_ = DoorPhase::Idle;
}

bool Door::magnetOk() const {
  return enc_ && enc_->ok() && enc_->magnetDetected() && !enc_->magnetTooWeak() &&
         !enc_->magnetTooStrong();
}

bool Door::busOk() const {
  return enc_ && enc_->ok();
}

const char* Door::linkLabel() const {
  return enc_ ? enc_->linkLabel() : "none";
}

const char* Door::magnetLabel() const {
  if (!busOk()) {
    return "unread";
  }
  if (!enc_->magnetDetected()) {
    return "lost";
  }
  if (enc_->magnetTooStrong()) {
    return "too strong";
  }
  if (enc_->magnetTooWeak()) {
    return "too weak";
  }
  return "detected";
}

uint8_t Door::agc() const {
  return enc_ ? enc_->agc() : 0;
}

uint16_t Door::magnitude() const {
  return enc_ ? enc_->magnitude() : 0;
}

uint16_t Door::rawAngle() const {
  return enc_ ? enc_->rawAngle() : 0;
}

#if defined(AS5600_UART_BRIDGE)
uint32_t Door::linkAgeMs() const {
  return enc_ ? enc_->linkAgeMs() : UINT32_MAX;
}

uint32_t Door::streamFrameMs() const {
  return enc_ ? enc_->streamFrameMs() : 0;
}

bool Door::bridgeBusy() const { return enc_ && enc_->bridgeBusy(); }

bool Door::bridgeReplyReady() const {
  return enc_ && enc_->bridgeReplyReady();
}

const as5600_link::BridgeReply& Door::bridgeReply() const {
  static as5600_link::BridgeReply empty;
  return enc_ ? enc_->bridgeReply() : empty;
}

void Door::clearBridgeReply() {
  if (enc_) {
    enc_->clearBridgeReply();
  }
}

bool Door::sendBridgeCommand(as5600_link::BridgeCmd cmd, uint8_t req_id,
                             uint16_t arg_ms) {
  return enc_ && enc_->sendBridgeCommand(cmd, req_id, arg_ms);
}
#endif

void Door::captureZero() {
  uint32_t sum = 0;
  for (uint8_t i = 0; i < kAcs712AdcSamples; ++i) {
    sum += analogRead(pins::kCurrentSense);
    delayMicroseconds(200);
  }
  const float avg = static_cast<float>(sum) / kAcs712AdcSamples;
  zero_v_ = (avg / 4095.0f) * 3.3f;
  current_adc_ = static_cast<uint16_t>(avg + 0.5f);
}

void Door::setOriginHere() {
  origin_ = counts_;
  trusted_ = true;
  if (fault_ == FaultId::PositionUnknown) {
    fault_ = FaultId::None;
  }
}

void Door::sampleJitter(int32_t& min_c, int32_t& max_c) {
  const int32_t p = counts_;
  if (p < min_c) {
    min_c = p;
  }
  if (p > max_c) {
    max_c = p;
  }
}

void Door::pollEncoder() {
  skip_enc_ = false;
  unwrap();
}

void Door::applyDuty(uint16_t d) {
  duty_ = d;
  const uint16_t ledc =
      kPwmInvertDuty ? static_cast<uint16_t>(kPwmMaxDuty - d) : d;
  ledcWrite(kPwmCh, ledc);
  if (d == 0) {
    pwm_on_ms_ = 0;
  }
}

void Door::setRelay(Travel dir) {
  if (duty_ != 0) {
    applyDuty(0);
  }
  dir_ = dir;
  bool open = dir == Travel::Open;
  if (store.settings.direction_invert) {
    open = !open;
  }
  const bool level = kDirectionRelayOpenHigh ? open : !open;
  digitalWrite(pins::kDirectionRelay, level ? HIGH : LOW);
}

void Door::setPhase(DoorPhase p) {
  phase_ = p;
  phase_t_ = millis();
}

void Door::latch(FaultId id) {
  reverse_after_stop_ = rocker_motion_ = false;
  spring_pulse_.stop();
  applyDuty(0);
  shaft_jog_ = false;
  fault_ = id;
  last_event_ = id;
  setPhase(DoorPhase::Fault);
  reversed_this_chain_ = false;
  next_is_run_limit_ = false;
}

const LoadTable* Door::table() const { return store.armedTable(); }

int Door::binIndex() const {
  const int32_t span = store.cal.close_edge_counts;
  if (span <= 0 || !trusted_) {
    return 0;
  }
  int32_t p = position();
  if (p < 0) {
    p = 0;
  }
  if (p > span) {
    p = span;
  }
  int b = static_cast<int>((static_cast<int64_t>(p) * (kBinCount - 1)) / span);
  if (inCreepOrSnug() && dir_ == Travel::Close) {
    b = kBinCount - 1;
  }
  if (b < 0) {
    b = 0;
  }
  if (b >= kBinCount) {
    b = kBinCount - 1;
  }
  return b;
}

const LoadBin* Door::binNow() const {
  const LoadTable* t = table();
  if (!t) {
    return nullptr;
  }
  const int b = binIndex();
  return dir_ == Travel::Close ? &t->close[b] : &t->open[b];
}

float Door::binTrip() const {
  const LoadBin* b = binNow();
  if (!b || !b->valid) {
    return kOvercurrentTripAmps;
  }
  return b->trip;
}

bool Door::inCreepOrSnug() const {
  return phase_ == DoorPhase::CreepClose || phase_ == DoorPhase::Snug ||
         phase_ == DoorPhase::CreepOpen;
}

uint32_t Door::phaseElapsedMs() const { return millis() - phase_t_; }

float Door::readAmps() {
  uint32_t sum = 0;
  for (uint8_t i = 0; i < kAcs712AdcSamples; ++i) {
    sum += analogRead(pins::kCurrentSense);
    delayMicroseconds(200);
  }
  const float avg = static_cast<float>(sum) / kAcs712AdcSamples;
  current_adc_ = static_cast<uint16_t>(avg + 0.5f);
  const float v_adc = (avg / 4095.0f) * 3.3f;
  const float module =
      (v_adc - zero_v_) / kAcs712DividerRatio + kAcs712ModuleZeroVolts;
  return (module - kAcs712ModuleZeroVolts) / (kAcs712MvPerAmp / 1000.0f);
}

void Door::unwrap() {
  if (!enc_ || !enc_->update()) {
    if (runToLimitActive()) {
      // Limit-only motion can continue, but lost travel cannot be reconstructed.
      trusted_ = false;
      if (run_saved_) {
        stopMotionKeepK1();
        snprintf(hint_, sizeof(hint_), "encoder readings lost");
      }
      return;
    }
    if (countJogActive()) {
      abortCountJog("encoder unread");
      return;
    }
    if (running() && !sensorFreeJog()) {
      latch(FaultId::SensorFault);
      snprintf(hint_, sizeof(hint_), "encoder readings lost");
    }
    return;
  }
  // Diagnostic position jogs require fresh readings, regardless of magnet flags.
  const bool healthy = encoderMotionHealthy(
      busOk(), enc_->magnetDetected(), enc_->magnetTooWeak(),
      enc_->magnetTooStrong(), limit_bench_no_, running() && next_is_cal_);
  if (!healthy && !encoder_diagnostics_ && !countJogActive() &&
      !runToLimitActive()) {
    if (running() && !sensorFreeJog()) {
      latch(FaultId::SensorFault);
      snprintf(hint_, sizeof(hint_), "magnet %s", magnetLabel());
    }
    return;
  }
  const uint16_t raw = enc_->rawAngle();
  int32_t d = static_cast<int32_t>(raw) - static_cast<int32_t>(last_raw_);
  if (d > 2048) {
    d -= 4096;
  } else if (d < -2048) {
    d += 4096;
  }
  if (d > 2048 || d < -2048) {
    trusted_ = false;
    if (countJogActive()) {
      abortCountJog("encoder jump");
      last_raw_ = raw;
      return;
    }
    if (running() && !sensorFreeJog()) {
      latch(FaultId::SensorFault);
      snprintf(hint_, sizeof(hint_), "encoder jump");
    }
    last_raw_ = raw;
    return;
  }
  const int dead = store.settings.as5600_jitter_counts;
  if (!encoder_diagnostics_ && duty_ == 0 && std::abs(d) <= dead) {
    d = 0;
  }
  last_delta_ = d;
  counts_ += d;
  last_raw_ = raw;
  rps_acc_ += d;
  const uint32_t now = millis();
  if (now - rps_t_ >= 200) {
    rps_ = (static_cast<float>(rps_acc_) / 4096.0f) * (1000.0f / (now - rps_t_));
    rps_acc_ = 0;
    rps_t_ = now;
  }
}

void Door::setLimitBenchNo(bool on) {
  if (limit_bench_no_ == on) {
    return;
  }
  limit_bench_no_ = on;
  const bool active_low = kLimitActiveLow || limit_bench_no_;
  open_mark_ =
      digitalRead(pins::kLimitUpper) == (active_low ? LOW : HIGH);
  close_mark_ =
      digitalRead(pins::kLimitLower) == (active_low ? LOW : HIGH);
  open_n_ = 0;
  close_n_ = 0;
  open_pending_ = open_mark_;
  close_pending_ = close_mark_;
  if (phase_ == DoorPhase::Fault && fault_ == FaultId::LimitHit &&
      !bothMarks()) {
    fault_ = trusted_ ? FaultId::None : FaultId::PositionUnknown;
    setPhase(DoorPhase::Idle);
  }
}

void Door::debounceMarks() {
  const bool active_low = kLimitActiveLow || limit_bench_no_;
  const bool raw_open =
      digitalRead(pins::kLimitUpper) == (active_low ? LOW : HIGH);
  const bool raw_close =
      digitalRead(pins::kLimitLower) == (active_low ? LOW : HIGH);
  auto step = [](bool raw, bool& stable, bool& pending, uint8_t& n) {
    if (raw == stable) {
      n = 0;
      return;
    }
    if (raw == pending) {
      if (++n >= kLimitDebounceCount) {
        stable = raw;
        n = 0;
      }
    } else {
      pending = raw;
      n = 1;
    }
  };
  step(raw_open, open_mark_, open_pending_, open_n_);
  step(raw_close, close_mark_, close_pending_, close_n_);
}

void Door::enterBlank(Travel next) {
  pending_dir_ = next;
  applyDuty(0);
  setPhase(DoorPhase::DecayWait);
}

void Door::startMove(Travel dir, bool reverse) {
  reverse_after_stop_ = rocker_motion_ = false;
  spring_pulse_.stop();
  shaft_jog_ = false;
  next_is_cal_ = false;
  next_is_jog_ = false;
  next_is_run_limit_ = false;
  jog_by_counts_ = false;
  if (bothMarks()) {
    latch(FaultId::LimitHit);
    snprintf(hint_, sizeof(hint_), "both markers active");
    return;
  }
  if (!reverse) {
    reversed_this_chain_ = false;
    resync_done_ = false;
    move_t0_ = millis();
  }
  enterBlank(dir);
}

void Door::requestOpen() { startMove(Travel::Open, running()); }
void Door::requestClose() { startMove(Travel::Close, running()); }

void Door::beginControlledStop(bool fast, bool reverse, Travel next) {
  uint32_t duration = store.settings.move_decel_ms;
  if (fast) duration /= 2;
  if (phase_ == DoorPhase::RampDown) {
    const uint32_t elapsed = phaseElapsedMs();
    const uint32_t remaining = elapsed < stop_duration_ms_ ? stop_duration_ms_ - elapsed : 0;
    if (remaining < duration) duration = remaining;
  }
  reverse_after_stop_ = reverse;
  stop_next_ = next;
  rocker_motion_ = true;
  stop_start_duty_ = duty_;
  stop_duration_ms_ = duration;
  if (duty_ == 0 || duration == 0) {
    if (reverse) {
      startMove(next, false);
      rocker_motion_ = true;
    } else {
      stopMotionKeepK1();
    }
    return;
  }
  setPhase(DoorPhase::RampDown);
}

void Door::requestControlledStop(bool fast) {
  if (running()) beginControlledStop(fast, false, dir_);
}

void Door::requestRocker(Travel dir) {
  if (phase_ == DoorPhase::Fault) return;
  if (running()) {
    if (commandDirection() == dir) requestControlledStop(true);
    else beginControlledStop(false, true, dir);
    return;
  }
  if ((dir == Travel::Open && openMark()) ||
      (dir == Travel::Close && closeMark())) {
    snprintf(hint_, sizeof(hint_), "at limit");
    return;
  }
  startMove(dir, false);
  rocker_motion_ = running();
}

void Door::cancel() { stopMotionKeepK1(); }

void Door::stopMotionKeepK1() {
  reverse_after_stop_ = rocker_motion_ = false;
  spring_pulse_.stop();
  applyDuty(0);
  shaft_control_.stop(counts_);
  jog_remaining_ms_ = 0;
  jog_remaining_counts_ = 0;
  jog_by_counts_ = false;
  next_is_jog_ = false;
  shaft_jog_ = false;
  next_is_run_limit_ = false;
  if (phase_ != DoorPhase::Fault) {
    setPhase(DoorPhase::Idle);
  }
  reversed_this_chain_ = false;
}

void Door::acknowledgeFault() {
  if (phase_ != DoorPhase::Fault && fault_ != FaultId::PositionUnknown) {
    return;
  }
  if (std::fabs(amps_) >= kDecayAmps) {
    snprintf(hint_, sizeof(hint_), "current still high");
    return;
  }
  if (fault_ == FaultId::LimitHit && bothMarks()) {
    snprintf(hint_, sizeof(hint_), "both markers still active");
    return;
  }
  if (fault_ == FaultId::PositionUnknown) {
    return;
  }
  fault_ = trusted_ ? FaultId::None : FaultId::PositionUnknown;
  setPhase(DoorPhase::Idle);
  applyDuty(0);
}

bool Door::sensorFreeJog() const {
  return !jog_by_counts_ && (next_is_jog_ || phase_ == DoorPhase::Jog);
}

bool Door::runToLimitActive() const {
  return next_is_run_limit_ || phase_ == DoorPhase::RunLimit;
}

bool Door::countJogActive() const {
  return jog_by_counts_ &&
         (next_is_jog_ || phase_ == DoorPhase::Jog ||
          phase_ == DoorPhase::DecayWait || phase_ == DoorPhase::PwmBlank ||
          phase_ == DoorPhase::RelaySettle);
}

Travel Door::jogCommandDir() const {
  if (phase_ == DoorPhase::DecayWait || phase_ == DoorPhase::PwmBlank ||
      phase_ == DoorPhase::RelaySettle) {
    return pending_dir_;
  }
  return dir_;
}

uint32_t Door::jogStepMs() const {
  uint32_t step = store.settings.jog_step_ms;
  if (step < kJogStepMinMs) {
    step = kJogStepMinMs;
  }
  if (step > kJogStepMaxMs) {
    step = kJogStepMaxMs;
  }
  return step;
}

void Door::clearFaultForJog() {
  if (phase_ != DoorPhase::Fault) {
    return;
  }
  applyDuty(0);
  if (fault_ != FaultId::PositionUnknown) {
    fault_ = trusted_ ? FaultId::None : FaultId::PositionUnknown;
  }
  setPhase(DoorPhase::Idle);
}

int32_t Door::jogStepCounts() const {
  int32_t step = store.settings.jog_step_counts;
  if (step < kJogStepMinCounts) {
    step = kJogStepMinCounts;
  }
  if (step > kJogStepMaxCounts) {
    step = kJogStepMaxCounts;
  }
  return step;
}

void Door::abortCountJog(const char* why) {
  snprintf(hint_, sizeof(hint_), "%s", why);
  stopMotionKeepK1();
}

void Door::queueJog(Travel dir, uint32_t step_ms, int32_t step_counts,
                    bool by_counts) {
  clearFaultForJog();
  last_event_ = FaultId::None;
  next_is_cal_ = false;
  next_is_run_limit_ = false;

  const bool same_kind = next_is_jog_ || phase_ == DoorPhase::Jog ||
                         phase_ == DoorPhase::DecayWait ||
                         phase_ == DoorPhase::PwmBlank ||
                         phase_ == DoorPhase::RelaySettle;
  if (same_kind && jog_by_counts_ != by_counts) {
    return;
  }

  if (same_kind && (next_is_jog_ || phase_ == DoorPhase::Jog ||
                    phase_ == DoorPhase::DecayWait ||
                    phase_ == DoorPhase::PwmBlank ||
                    phase_ == DoorPhase::RelaySettle)) {
    if (jogCommandDir() == dir) {
      if (by_counts) {
        jog_remaining_counts_ += step_counts;
        if (jog_remaining_counts_ > kJogQueueMaxCounts) {
          jog_remaining_counts_ = kJogQueueMaxCounts;
        }
      } else {
        jog_remaining_ms_ += step_ms;
        if (jog_remaining_ms_ > kJogQueueMaxMs) {
          jog_remaining_ms_ = kJogQueueMaxMs;
        }
      }
      return;
    }
    if (by_counts) {
      if (jog_remaining_counts_ > step_counts) {
        jog_remaining_counts_ -= step_counts;
        return;
      }
      jog_remaining_counts_ = step_counts;
    } else {
      if (jog_remaining_ms_ > step_ms) {
        jog_remaining_ms_ -= step_ms;
        return;
      }
      jog_remaining_ms_ = step_ms;
    }
    jog_by_counts_ = by_counts;
    next_is_jog_ = true;
    enterBlank(dir);
    return;
  }

  jog_by_counts_ = by_counts;
  jog_remaining_ms_ = by_counts ? 0 : step_ms;
  jog_remaining_counts_ = by_counts ? step_counts : 0;
  next_is_jog_ = true;
  enterBlank(dir);
}

void Door::startJog(Travel dir) {
  shaft_jog_ = false;
  queueJog(dir, jogStepMs(), 0, false);
}

bool Door::startJogCounts(Travel dir) {
  shaft_jog_ = false;
  if (!busOk()) {
    snprintf(hint_, sizeof(hint_), "encoder unread");
    return false;
  }
  queueJog(dir, 0, jogStepCounts(), true);
  return true;
}

uint16_t Door::jogDuty() const {
  return shaft_jog_ ? static_cast<uint16_t>((kPwmMaxDuty * 15u + 50u) / 100u)
                    : store.settings.pwm_jog_duty;
}

bool Door::startShaftJog(int32_t detents) {
  if (!encoder_diagnostics_ || detents == 0) return false;
  if (!busOk()) {
    if (shaftJogActive()) stopMotionKeepK1();
    snprintf(hint_, sizeof(hint_), "encoder unread");
    return false;
  }
  if (running() && !shaftJogActive()) {
    snprintf(hint_, sizeof(hint_), "motor busy");
    return false;
  }
  const bool active = shaftJogActive();
  const Travel previous_dir = jogCommandDir();
  if (!active) {
    stopMotionKeepK1();
    clearFaultForJog();
  }
  const int sign = shaft_control_.adjust(counts_, detents, active);
  if (sign == 0) {
    stopMotionKeepK1();
    snprintf(hint_, sizeof(hint_), "at target");
    return true;
  }
  const Travel dir = sign == ShaftJog::kCloseEncoderSign ? Travel::Close
                                                       : Travel::Open;
  shaft_jog_ = true;
  hint_[0] = 0;
  jog_by_counts_ = true;
  next_is_jog_ = true;
  next_is_cal_ = next_is_run_limit_ = false;
  if (!active || previous_dir != dir) enterBlank(dir);
  return true;
}

bool Door::startRunToLimit(Travel dir) {
  run_saved_ = false;
  shaft_jog_ = false;
  clearFaultForJog();
  last_event_ = FaultId::None;
  next_is_cal_ = false;
  next_is_jog_ = false;
  jog_by_counts_ = false;
  if (bothMarks()) {
    latch(FaultId::LimitHit);
    snprintf(hint_, sizeof(hint_), "both markers active");
    return false;
  }
  if (dir == Travel::Open && openMark()) {
    snprintf(hint_, sizeof(hint_), "already at open marker");
    return false;
  }
  if (dir == Travel::Close && closeMark()) {
    snprintf(hint_, sizeof(hint_), "already at close marker");
    return false;
  }
  next_is_run_limit_ = true;
  if (!running()) {
    reversed_this_chain_ = false;
    resync_done_ = false;
    move_t0_ = millis();
  }
  enterBlank(dir);
  return true;
}

bool Door::startRunToSavedLimit(bool open) {
  if (running()) {
    snprintf(hint_, sizeof(hint_), "motor busy");
    return false;
  }
  clearFaultForJog();
  if (!trusted_ || !store.cal.open_marker_ok || !store.cal.close_marker_ok ||
      store.cal.close_edge_counts == 0 || !busOk()) {
    snprintf(hint_, sizeof(hint_), "calibrate position first");
    return false;
  }
  const int64_t target = static_cast<int64_t>(origin_) +
                         (open ? 0 : store.cal.close_edge_counts);
  const int64_t delta = target - counts_;
  if (delta >= -2 && delta <= 2) {
    snprintf(hint_, sizeof(hint_), "already at saved limit");
    return false;
  }
  const int sign = delta > 0 ? 1 : -1;
  const Travel dir = sign == ShaftJog::kCloseEncoderSign ? Travel::Close : Travel::Open;
  if (!startRunToLimit(dir)) return false;
  run_saved_ = true;
  saved_run_sign_ = sign;
  shaft_control_.target = target;
  hint_[0] = 0;
  return true;
}

uint16_t Door::runLimitDuty(uint32_t now) {
  if (!run_saved_) return store.settings.pwm_jog_duty;
  const int64_t remaining = (shaft_control_.target - counts_) * saved_run_sign_;
  const uint16_t cap = (kPwmMaxDuty * 15u + 50u) / 100u;
  const uint16_t cruise = store.settings.pwm_jog_duty < cap
                              ? store.settings.pwm_jog_duty : cap;
  const uint16_t low = (kPwmMaxDuty * 5u + 50u) / 100u;
  const uint16_t floor = low < cruise ? low : cruise;
  const uint16_t accelerating = smoothDuty(now - phase_t_, store.settings.move_accel_ms,
                                          floor, cruise);
  const uint16_t decelerating = saved_deceleration_.limit(
      remaining, std::fabs(rps_) * 4096.0f, store.settings.move_decel_ms, floor, cruise);
  return accelerating < decelerating ? accelerating : decelerating;
}

void Door::startCreep(Travel dir) {
  if (phase_ == DoorPhase::Fault && fault_ != FaultId::PositionUnknown) {
    return;
  }
  next_is_cal_ = true;
  next_is_jog_ = false;
  startMove(dir, running());
  next_is_cal_ = true;
}

void Door::holdCreep() {
  if (phase_ == DoorPhase::Fault || phase_ == DoorPhase::Idle ||
      phase_ == DoorPhase::RelaySettle ||
      phase_ == DoorPhase::PwmBlank || phase_ == DoorPhase::DecayWait) {
    return;
  }
  setPhase(DoorPhase::Calibrating);
  applyDuty(calibrationDuty());
}

uint16_t Door::calibrationDuty() const {
  return spring_pulse_.active ? kSpringTakeupDuty : store.settings.pwm_creep_duty;
}

bool Door::startSpringTakeup() {
  spring_pulse_.reset();
  if (!idle() || !trusted_ || !store.cal.direction_ok ||
      store.derivedStepsPerInch() <= 0) {
    snprintf(hint_, sizeof(hint_), "need idle, direction, markers, stroke");
    return false;
  }
  if (!enc_ || !enc_->update() ||
      !encoderMotionHealthy(busOk(), enc_->magnetDetected(),
                            enc_->magnetTooWeak(), enc_->magnetTooStrong(),
                            limit_bench_no_, true)) {
    snprintf(hint_, sizeof(hint_), "encoder not ready");
    return false;
  }
  if (openMark() || bothMarks()) {
    snprintf(hint_, sizeof(hint_), "move clear of open marker first");
    return false;
  }
  startCreep(Travel::Open);
  if (!running()) return false;
  spring_pulse_.begin();
  hint_[0] = 0;
  return true;
}

void Door::checkHardCurrent(uint32_t now) {
  if (std::fabs(amps_) >= kOvercurrentTripAmps) {
    if (!oc_hold_) {
      oc_hold_ = true;
      oc_t_ = now;
    } else if (now - oc_t_ >= kOvercurrentHoldMs) {
      latch(FaultId::HardOvercurrent);
    }
  } else {
    oc_hold_ = false;
  }
}

void Door::checkEnvelope(uint32_t now) {
  if (inCreepOrSnug()) {
    return;
  }
  if (phase_ == DoorPhase::Jog || phase_ == DoorPhase::Calibrating) {
    return;
  }
  if (pwm_on_ms_ < store.settings.obstruction_inrush_skip_ms) {
    return;
  }
  const LoadBin* b = binNow();
  if (!b || !b->valid) {
    return;
  }
  if (std::fabs(amps_) >= b->trip) {
    if (!env_hold_) {
      env_hold_ = true;
      env_t_ = now;
    } else if (now - env_t_ >= kOvercurrentHoldMs) {
      env_hold_ = false;
      if (dir_ == Travel::Open) {
        latch(FaultId::ObstructionWhileOpening);
        return;
      }
      if (phase_ == DoorPhase::RampDown) {
        // An obstruction while stopping must not restart a queued reversal.
        latch(FaultId::LearnedObstructionClose);
        return;
      }
      if (reversed_this_chain_) {
        latch(FaultId::RepeatedObstructionClose);
        return;
      }
      last_event_ = FaultId::LearnedObstructionClose;
      reversed_this_chain_ = true;
      startMove(Travel::Open, true);
    }
  } else {
    env_hold_ = false;
  }
}

void Door::checkStall(uint32_t now) {
  if (duty_ < store.settings.pwm_min_duty) {
    stall_t_ = now;
    stall_pos_ = counts_;
    return;
  }
  const int32_t need = store.settings.as5600_min_progress_counts;
  if (std::abs(counts_ - stall_pos_) > need) {
    stall_t_ = now;
    stall_pos_ = counts_;
    return;
  }
  if (now - stall_t_ >= kMotionWatchdogMs) {
    latch(FaultId::MotionStall);
  }
}

void Door::checkTravelCap() {
  if (!trusted_ || !store.cal.open_marker_ok || !store.cal.close_marker_ok) {
    return;
  }
  if (travelLimitExceeded(position(), store.cal.close_edge_counts,
                          store.settings.travel_cap_counts,
                          dir_ == Travel::Open,
                          phase_ == DoorPhase::Calibrating && !spring_pulse_.active)) {
    latch(FaultId::TravelLimitExceeded);
  }
}

uint16_t Door::smoothDuty(uint32_t elapsed, uint32_t dur, uint16_t from,
                          uint16_t to) const {
  if (dur == 0) {
    return to;
  }
  const float s = hermite(static_cast<float>(elapsed) / static_cast<float>(dur));
  const float v = static_cast<float>(from) +
                  s * (static_cast<float>(to) - static_cast<float>(from));
  return static_cast<uint16_t>(v + 0.5f);
}

void Door::advance(uint32_t now, uint32_t dt) {
  const Settings& s = store.settings;
  const uint32_t elapsed = now - phase_t_;

  switch (phase_) {
    case DoorPhase::DecayWait:
      if (elapsed < kDecayMinMs) {
        return;
      }
      if (std::fabs(amps_) > kDecayAmps) {
        if (elapsed <= s.current_decay_timeout_ms) {
          return;
        }
        if (!next_is_jog_) {
          latch(FaultId::CurrentDecayTimeout);
          return;
        }
        // Jog cannot depend on the ACS712. After the timeout, K1 still
        // waits for blank-before; it does not move in this phase.
      }
      setPhase(DoorPhase::PwmBlank);
      break;

    case DoorPhase::PwmBlank:
      if (elapsed >= s.pwm_blank_before_dir_ms) {
        setRelay(pending_dir_);
        setPhase(DoorPhase::RelaySettle);
      }
      break;

    case DoorPhase::RelaySettle: {
      const uint32_t after =
          s.pwm_blank_after_dir_ms > s.relay_settle_ms ? s.pwm_blank_after_dir_ms
                                                       : s.relay_settle_ms;
      if (elapsed >= after) {
        if (next_is_jog_) {
          if (shaft_jog_) {
            const int sign = pending_dir_ == Travel::Close
                                 ? ShaftJog::kCloseEncoderSign
                                 : -ShaftJog::kCloseEncoderSign;
            // Coasting during relay blanking may already have reached the target.
            if ((shaft_control_.target - counts_) * sign <= 2) {
              stopMotionKeepK1();
              snprintf(hint_, sizeof(hint_), "at target");
              break;
            }
            shaft_control_.begin(counts_, sign, now);
          } else if (jog_by_counts_) {
            count_control_.begin(counts_, now);
          }
          last_delta_ = 0;
          stall_t_ = now;
          stall_pos_ = counts_;
          pwm_on_ms_ = 0;
          setPhase(DoorPhase::Jog);
          applyDuty(jogDuty());
          break;
        }
        if (next_is_run_limit_) {
          if (run_saved_) {
            if ((shaft_control_.target - counts_) * saved_run_sign_ <= 2) {
              stopMotionKeepK1();
              snprintf(hint_, sizeof(hint_), "saved limit reached");
              break;
            }
            shaft_control_.begin(counts_, saved_run_sign_, now, 30000,
                                 store.settings.move_accel_ms);
            saved_deceleration_.reset();
            rps_ = 0;
            rps_acc_ = 0;
            rps_t_ = now;
          }
          pwm_on_ms_ = 0;
          setPhase(DoorPhase::RunLimit);
          applyDuty(runLimitDuty(now));
          break;
        }
        if (next_is_cal_) {
          setPhase(DoorPhase::Calibrating);
          spring_pulse_.expired(now);  // Start pulse clock after relay settling.
          applyDuty(calibrationDuty());
          pwm_on_ms_ = 0;
          stall_t_ = now;
          stall_pos_ = counts_;
          break;
        }
        setPhase(DoorPhase::RampUp);
        pwm_on_ms_ = 0;
        stall_t_ = now;
        stall_pos_ = counts_;
      }
      break;
    }

    case DoorPhase::RampUp:
      applyDuty(smoothDuty(elapsed, s.move_accel_ms, s.pwm_min_duty,
                           s.pwm_max_duty));
      pwm_on_ms_ += kControlLoopMs;
      if (elapsed >= s.move_accel_ms) {
        setPhase(DoorPhase::Cruise);
      }
      break;

    case DoorPhase::Cruise:
      applyDuty(s.pwm_max_duty);
      pwm_on_ms_ += kControlLoopMs;
      break;

    case DoorPhase::RampDown: {
      const uint16_t d =
          smoothDuty(elapsed, stop_duration_ms_, stop_start_duty_, 0);
      applyDuty(d);
      if (elapsed >= stop_duration_ms_) {
        applyDuty(0);
        if (reverse_after_stop_) {
          const Travel next = stop_next_;
          startMove(next, false); // Current decay, blanking, K1 settle, acceleration.
          rocker_motion_ = true;
        } else {
          stopMotionKeepK1();
        }
      }
      break;
    }

    case DoorPhase::CreepClose:
      applyDuty(s.pwm_creep_duty);
      pwm_on_ms_ += kControlLoopMs;
      if (std::fabs(amps_) >= s.snug_amps) {
        setPhase(DoorPhase::Snug);
      }
      if (trusted_ &&
          position() > store.cal.close_edge_counts + s.close_limit_to_seated) {
        applyDuty(0);
        setPhase(DoorPhase::Idle);
        reversed_this_chain_ = false;
      }
      break;

    case DoorPhase::Snug:
      applyDuty(s.pwm_creep_duty);
      if (elapsed > 1500 ||
          (trusted_ &&
           position() > store.cal.close_edge_counts + s.close_limit_to_seated)) {
        applyDuty(0);
        setPhase(DoorPhase::Idle);
        reversed_this_chain_ = false;
      }
      break;

    case DoorPhase::CreepOpen:
      applyDuty(s.pwm_creep_duty);
      pwm_on_ms_ += kControlLoopMs;
      if (trusted_ && position() < -s.open_limit_to_open) {
        applyDuty(0);
        setPhase(DoorPhase::Idle);
        reversed_this_chain_ = false;
      }
      if (elapsed > 2500) {
        applyDuty(0);
        setPhase(DoorPhase::Idle);
        reversed_this_chain_ = false;
      }
      break;

    case DoorPhase::Jog:
      if (shaft_jog_) {
        const auto result = shaft_control_.update(counts_, now);
        if (result != ShaftJog::Result::Moving) {
          const char* reason = result == ShaftJog::Result::Reached ? "at target" :
              result == ShaftJog::Result::WrongDirection ? "wrong direction" :
              result == ShaftJog::Result::Stalled ? "no encoder progress" : "jog time limit";
          stopMotionKeepK1();
          snprintf(hint_, sizeof(hint_), "%s", reason);
          break;
        }
        applyDuty(jogDuty());
        pwm_on_ms_ += dt;
        break;
      }
      if (jog_by_counts_) {
        const int64_t progress = count_control_.advance(counts_, now);
        if (jog_remaining_counts_ <= progress) {
          stopMotionKeepK1();
          snprintf(hint_, sizeof(hint_), "step complete");
          break;
        }
        if (count_control_.stalled(now) || count_control_.timedOut(now)) {
          abortCountJog(count_control_.stalled(now) ? "no encoder progress"
                                                   : "jog time limit");
          break;
        }
        jog_remaining_counts_ -= static_cast<int32_t>(progress);
        applyDuty(jogDuty());
        pwm_on_ms_ += dt;
        break;
      }
      if (jog_remaining_ms_ <= dt) {
        stopMotionKeepK1();
        break;
      }
      jog_remaining_ms_ -= dt;
      applyDuty(jogDuty());
      pwm_on_ms_ += dt;
      break;

    case DoorPhase::RunLimit:
      if (run_saved_) {
        const auto result = shaft_control_.update(counts_, now);
        if (result != ShaftJog::Result::Moving) {
          const char* reason = result == ShaftJog::Result::Reached ? "saved limit reached" :
              result == ShaftJog::Result::WrongDirection ? "wrong direction" :
              result == ShaftJog::Result::Stalled ? "no encoder progress" : "run time limit";
          stopMotionKeepK1();
          snprintf(hint_, sizeof(hint_), "%s", reason);
          break;
        }
      }
      applyDuty(runLimitDuty(now));
      pwm_on_ms_ += dt;
      break;

    case DoorPhase::Calibrating:
      if (spring_pulse_.expired(now)) {
        stopMotionKeepK1();
        snprintf(hint_, sizeof(hint_), "pulse complete - measure spring flex");
        break;
      }
      applyDuty(calibrationDuty());
      pwm_on_ms_ += kControlLoopMs;
      break;

    default:
      break;
  }

  // Jog sequences have their own limits. Include relay blanking and settling
  // in this exclusion so a previous normal move's timer cannot stop a jog.
  if (running() && !next_is_jog_ && phase_ != DoorPhase::Jog &&
      now - move_t0_ > s.move_timeout_ms && move_t0_ != 0) {
    latch(FaultId::MoveTimeout);
  }
}

void Door::update() {
  esp_task_wdt_reset();
  const uint32_t now = millis();
  uint32_t dt = last_ms_ == 0 ? kControlLoopMs : now - last_ms_;
  last_ms_ = now;
  if (dt < 1) {
    dt = 1;
  }
  if (dt > 200) {
    dt = 200;
  }
  if (sensorFreeJog()) {
    skip_enc_ = true;
  } else if (skip_enc_) {
    if (enc_ && enc_->update()) {
      last_raw_ = enc_->rawAngle();
    }
    skip_enc_ = false;
  } else {
    unwrap();
  }
  debounceMarks();
  current_tick_ = !current_tick_;
  if (current_tick_) {
    amps_ = readAmps();
  }

  if (phase_ == DoorPhase::Fault) {
    applyDuty(0);
    return;
  }

  if (bothMarks() && (running() || idle()) && !sensorFreeJog()) {
    if (running()) {
      latch(FaultId::LimitHit);
      snprintf(hint_, sizeof(hint_), "both markers active");
      return;
    }
  }

  // Also check while blanking/settling, before the first powered pulse tick.
  if (rocker_motion_) {
    const Travel moving = (phase_ == DoorPhase::DecayWait ||
                           phase_ == DoorPhase::PwmBlank ||
                           phase_ == DoorPhase::RelaySettle) ? pending_dir_ : dir_;
    if ((moving == Travel::Open && openMark()) ||
        (moving == Travel::Close && closeMark())) {
      stopMotionKeepK1();
      snprintf(hint_, sizeof(hint_), "physical limit reached");
      return;
    }
  }
  if (spring_pulse_.active && openMark()) {
    stopMotionKeepK1();
    snprintf(hint_, sizeof(hint_), "pulse interrupted by open marker");
    return;
  }

  if (running() && !sensorFreeJog() && phase_ != DoorPhase::DecayWait &&
      phase_ != DoorPhase::PwmBlank && phase_ != DoorPhase::RelaySettle) {
    checkHardCurrent(millis());
    if (phase_ == DoorPhase::Fault) {
      return;
    }
    if (runToLimitActive()) {
      const bool dest_open = dir_ == Travel::Open && openMark();
      const bool dest_close = dir_ == Travel::Close && closeMark();
      if (dest_open || dest_close) {
        stopMotionKeepK1();
        snprintf(hint_, sizeof(hint_), "physical limit reached");
        return;
      }
    } else {
      checkEnvelope(millis());
      if (phase_ == DoorPhase::Fault) {
        return;
      }
      checkStall(millis());
      if (phase_ == DoorPhase::Fault) {
        return;
      }
      if (phase_ != DoorPhase::Jog) {
        checkTravelCap();
        if (phase_ == DoorPhase::Fault) {
          return;
        }
      }

      const bool dest_open = dir_ == Travel::Open && openMark();
      const bool dest_close = dir_ == Travel::Close && closeMark();
      if (phase_ != DoorPhase::Calibrating && phase_ != DoorPhase::Jog &&
          phase_ != DoorPhase::RampDown) {
      if (dest_open && !inCreepOrSnug()) {
        if (trusted_ && store.cal.open_marker_ok && !resync_done_) {
          const int32_t drift = position() - 0;
          store.cal.drift_open = drift;
          if (std::abs(drift) > store.settings.as5600_resync_drift_counts) {
            latch(FaultId::ReSyncDrift);
            return;
          }
          origin_ = counts_;
          resync_done_ = true;
        }
        setPhase(DoorPhase::CreepOpen);
      } else if (dest_close && !inCreepOrSnug()) {
        if (trusted_ && store.cal.close_marker_ok && !resync_done_) {
          const int32_t drift = position() - store.cal.close_edge_counts;
          store.cal.drift_close = drift;
          if (std::abs(drift) > store.settings.as5600_resync_drift_counts) {
            latch(FaultId::ReSyncDrift);
            return;
          }
          origin_ = counts_ - store.cal.close_edge_counts;
          resync_done_ = true;
        }
        setPhase(DoorPhase::CreepClose);
      }
    }
    }
  }

  advance(millis(), dt);
}
