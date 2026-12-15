#include "door.h"
#include "encoder_health.h"
#include "travel_limit.h"

#include "config.h"

#include <algorithm>
#include <cmath>
#include <esp_task_wdt.h>

namespace {
constexpr uint8_t kPwmCh = 0;
constexpr int32_t kReferenceReleaseCounts = 1600;
constexpr int32_t kReferenceClearanceCounts = 40;
constexpr uint32_t kDepartureClearMs = 100;
constexpr int32_t kReferenceCoastAllowance = 800;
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
  boot_reference_t_ = millis();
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

void Door::setOriginHere() { setKnownPosition(0); }

void Door::setKnownPosition(int32_t coordinate) {
  origin_ = counts_ - coordinate;
  if (runLimitProfileActive()) {
    // A freshly observed release edge changes the coordinate reference,
    // not the encoder's motion direction or the active acceleration curve.
    run_limit_best_remaining_ = RunLimitProfile::remaining(
        coordinate, store.cal.close_edge_counts, dir_ == Travel::Open);
    run_limit_reference_missed_ = false;
  }
  departure_pending_ = false;
  boot_reference_pending_ = false;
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
  if (recovery_ && recovery_short_) d = std::min<uint16_t>(d, std::min<uint16_t>(153, store.settings.pwm_creep_duty));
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

void Door::rejectDrift(FaultId fault) {
  if (drift_motion_) {
    ++store.drift.rejected; ++store.drift_unsaved;
    store.drift.last_fault = static_cast<uint8_t>(fault);
    store.drift.last_rejected = drift_error_;
  }
  drift_motion_ = drift_release_wait_ = drift_released_ = drift_arrived_ = false;
}

void Door::setPhase(DoorPhase p) {
  if (p != DoorPhase::Cruise) slow_motion_.reset();
  if (p == DoorPhase::Idle && inCreepOrSnug() && trusted_ &&
      (dir_ == Travel::Open ? openMark() : closeMark())) obstruction_count_ = 0;
  if (p == DoorPhase::Idle && inCreepOrSnug() && drift_motion_ && drift_arrived_) {
    store.drift.record(dir_ == Travel::Open, drift_error_);
    ++store.drift_unsaved;
    drift_motion_ = drift_arrived_ = drift_released_ = false;
  }
  phase_ = p;
  phase_t_ = millis();
}

void Door::latch(FaultId id) {
  drift_verification_ = false;
  // A healthy normal-motion/recovery stall is operator attention. Deliberate
  // calibration and diagnostic stalls must not be acknowledged by a rocker.
  operator_stall_ = id == FaultId::MotionStall && magnetOk() && trusted_ &&
      (recovery_ || (!referencing() && !runToLimitActive() &&
       (phase_ == DoorPhase::RampUp || phase_ == DoorPhase::Cruise ||
        phase_ == DoorPhase::RampDown || inCreepOrSnug())));
  recovery_ = false;
  rejectDrift(id);
  reference_stage_ = 0;
  departure_run_limit_ = false;
  reference_jog_ = false;
  boot_reference_pending_ = false;
  if (runToLimitActive() && run_limit_reference_missed_) trusted_ = false;
  applyDuty(0);
  fault_ = id;
  snprintf(hint_, sizeof(hint_), "%s", faultName(id));
  last_event_ = id;
  setPhase(DoorPhase::Fault);
  reversed_this_chain_ = false;
  next_is_run_limit_ = false;
}

const LoadTable* Door::table() const { return store.armedTable(); }

int Door::binIndex() const {
  const int64_t span = std::abs(int64_t(store.cal.close_edge_counts));
  if (span == 0 || !trusted_) {
    return 0;
  }
  int64_t p = int64_t(position()) * (store.cal.close_edge_counts > 0 ? 1 : -1);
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
    encoder_stable_window_ = false;
    trusted_ = false;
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
  if (!encoderMotionHealthy(busOk(), enc_->magnetDetected(),
                            enc_->magnetTooWeak(), enc_->magnetTooStrong(),
                            limit_bench_no_, running() && next_is_cal_)) {
    encoder_stable_window_ = false;
    trusted_ = false;
    if (countJogActive()) {
      abortCountJog("magnet lost");
      return;
    }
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
    encoder_stable_window_ = false;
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
  if (duty_ == 0 && std::abs(d) <= dead) {
    d = 0;
  }
  last_delta_ = d;
  counts_ += d;
  last_raw_ = raw;
  rps_acc_ += d;
  const uint32_t now = millis();
  if (!magnetOk()) {
    encoder_stable_window_ = false;
  } else if (!encoder_stable_window_) {
    encoder_stable_window_ = true;
    encoder_stable_since_ = now;
  }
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
  rejectDrift(reverse && last_event_ == FaultId::LearnedObstructionClose ? last_event_ : FaultId::None);
  normal_profile_ = trusted_ && store.cal.open_marker_ok && store.cal.close_marker_ok &&
                    store.cal.close_edge_counts != 0;
  boot_reference_pending_ = false;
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
  } else {
    // A commanded turnaround is not a straight marker approach. The arrival
    // may still correct position, but it must not raise RE-SYNC DRIFT.
    reversed_this_chain_ = true;
    resync_done_ = false;
  }
  enterBlank(dir);
}

bool Door::referenceReady() const {
  return store.cal.open_marker_ok && store.cal.close_marker_ok &&
      store.cal.close_edge_counts != 0 && store.cal.direction_ok &&
      store.cal.current_zero_ok && store.cal.jitter_ok &&
      !limit_bench_no_ && !force_open_ && !force_close_ &&
      store.settings.pwm_creep_duty > 0 && store.settings.pwm_min_duty <= 153 &&
      store.settings.pwm_creep_duty >= store.settings.pwm_min_duty &&
      magnetOk() && encoder_stable_window_ &&
      millis() - encoder_stable_since_ >= 300;
}

const char* Door::referenceLabel() const {
  if (reference_stage_ == 5)
    return reference_open_ ? "Departing OPEN; finding release" : "Departing CLOSE; finding release";
  if (reference_stage_ == 1)
    return reference_open_ ? "Releasing OPEN; then return" : "Releasing CLOSE; then return";
  if (reference_stage_ == 4)
    return "Clearing released switch";
  if (reference_stage_ == 3)
    return reference_open_ ? "Stopping; return to OPEN" : "Stopping; return to CLOSE";
  return reference_open_ ? "Seeking open marker edge" : "Seeking close marker edge";
}

bool Door::prepareBootPosition() {
  boot_reference_pending_ = false;
  if (!idle() || (fault_ != FaultId::None && fault_ != FaultId::PositionUnknown)) return false;
  trusted_ = false;
  departure_pending_ = false;
  if (bothMarks()) { latch(FaultId::LimitHit); return false; }
  if (openMark() || closeMark()) {
    departure_pending_ = true;
    fault_ = FaultId::PositionUnknown;
    snprintf(hint_, sizeof(hint_), "at %s; reference on departure", openMark() ? "OPEN" : "CLOSE");
    return true;
  }
  return startReference();
}

bool Door::departureReady() const {
  if (!departure_pending_ || trusted_ || !referenceReady() || bothMarks()) return false;
  const auto& c = store.cal;
  const int sign = c.close_edge_counts > 0 ? 1 : -1;
  const int64_t span = std::abs(int64_t(c.close_edge_counts));
  const int64_t offset = openMark() ? int64_t(c.open_release_offset) * sign
                                   : -int64_t(c.close_release_offset) * sign;
  return (openMark() ? c.open_release_ok : closeMark() && c.close_release_ok) &&
         offset >= 0 && offset <= kReferenceReleaseCounts && offset < span;
}

bool Door::startDeparture(Travel dir, bool run_limit) {
  if (!idle() || (fault_ != FaultId::None && fault_ != FaultId::PositionUnknown)) return false;
  if ((dir == Travel::Open && openMark()) || (dir == Travel::Close && closeMark())) {
    snprintf(hint_, sizeof(hint_), "already at requested endpoint");
    return false;
  }
  if (!departureReady()) {
    snprintf(hint_, sizeof(hint_), "calibrate release edge / check encoder");
    return false;
  }
  reference_open_ = openMark();
  startCreep(dir);
  if (!running()) return false;
  if (!run_limit) {
    store.syncDriftGeometry();
    drift_motion_ = true; drift_error_ = 0;
    drift_arrived_ = drift_released_ = drift_release_wait_ = false;
    resync_done_ = false;
  }
  departure_clear_candidate_ = false;
  reference_stage_ = 5;
  reference_from_active_ = true;
  departure_run_limit_ = run_limit;
  departure_pending_ = false;
  reference_t_ = millis();
  reference_start_ = reference_initial_ = counts_;
  reference_best_ = 0;
  reference_bound_ = kReferenceReleaseCounts;
  return true;
}

bool Door::startReferenceJog(Travel dir) {
  if (!idle() || !magnetOk() || limit_bench_no_ || force_open_ || force_close_ ||
      !store.cal.current_zero_ok || store.settings.pwm_creep_duty == 0 ||
      store.settings.pwm_min_duty > 153 || bothMarks() ||
      (fault_ != FaultId::None && fault_ != FaultId::PositionUnknown) ||
      (dir == Travel::Open ? openMark() : closeMark())) {
    snprintf(hint_, sizeof(hint_), "jog blocked: switch, sensor or fault");
    return false;
  }
  departure_pending_ = false;
  // Positioning is deliberately unreferenced, as after a power loss.
  trusted_ = false;
  startCalPulse(dir, std::min<uint16_t>(153, store.settings.pwm_creep_duty), jogStepMs());
  reference_jog_ = running();
  return reference_jog_;
}

bool Door::startReference() {
  departure_pending_ = false;
  boot_reference_pending_ = false;
  if (!idle() || !referenceReady() ||
      (fault_ != FaultId::None && fault_ != FaultId::PositionUnknown)) return false;
  if (bothMarks()) {
    latch(FaultId::LimitHit);
    snprintf(hint_, sizeof(hint_), "both markers active");
    return false;
  }
  trusted_ = false;
  fault_ = FaultId::PositionUnknown;
  const bool active = openMark() || closeMark();
  // Latch the endpoint once. Releasing it must never change the destination.
  reference_open_ = openMark() || !active;
  reference_from_active_ = active;
  const Travel toward = reference_open_ ? Travel::Open : Travel::Close;
  startCreep(active ? (reference_open_ ? Travel::Close : Travel::Open) : toward);
  if (!running()) return false;
  reference_stage_ = active ? 1 : 2;
  reference_t_ = millis();
  reference_start_ = reference_initial_ = counts_;
  reference_best_ = 0;
  reference_bound_ = active ? kReferenceReleaseCounts : std::abs(int64_t(store.cal.close_edge_counts));
  snprintf(hint_, sizeof(hint_), "referencing position");
  return true;
}

void Door::updateReference(uint32_t now) {
  if (!referencing()) return;
  if (bothMarks()) {
    latch(FaultId::LimitHit);
    return;
  }
  if (!referenceReady()) {
    latch(FaultId::SensorFault);
    snprintf(hint_, sizeof(hint_), "reference sensor/settings invalid");
    return;
  }
  if (now - reference_t_ >= (reference_from_active_ ? 5000u : 150000u)) {
    const char* stage = (reference_stage_ == 1 || reference_stage_ == 5) ? "release" :
                        reference_stage_ == 4 ? "clearance" :
                        reference_stage_ == 3 ? "reversal" : "seek edge";
    latch(FaultId::MoveTimeout);
    snprintf(hint_, sizeof(hint_), "%s: %u s reference timeout", stage,
             reference_from_active_ ? 5u : 150u);
    return;
  }
  const bool target = reference_open_ ? openMark() : closeMark();
  const bool other = reference_open_ ? closeMark() : openMark();
  if (other) {
    latch(FaultId::LimitHit);
    snprintf(hint_, sizeof(hint_), "unexpected opposite marker");
    return;
  }
  if (reference_stage_ == 3) {
    // The shaft can coast in the release direction while PWM is off and K1
    // waits for current decay. Bound that motion, but do not interpret it as
    // wrong-direction motion for the return leg before the relay has settled.
    if (std::abs(int64_t(counts_) - reference_initial_) >
        kReferenceReleaseCounts + kReferenceCoastAllowance) {
      latch(FaultId::TravelLimitExceeded);
      snprintf(hint_, sizeof(hint_), "reference coast exceeded bound");
      return;
    }
    if (target) {
      latch(FaultId::SensorFault);
      snprintf(hint_, sizeof(hint_), "switch re-engaged before return");
      return;
    }
    if (phase_ != DoorPhase::Calibrating) return;
    reference_start_ = counts_;
    reference_bound_ = std::abs(int64_t(counts_) - reference_initial_) + 800;
    reference_best_ = 0;
    reference_stage_ = 2;
  }
  // Position sign follows the saved, signed open-to-close calibration span.
  const bool releasing = reference_stage_ == 1 || reference_stage_ == 4 || reference_stage_ == 5;
  const Travel moving = releasing
      ? (reference_open_ ? Travel::Close : Travel::Open)
      : (reference_open_ ? Travel::Open : Travel::Close);
  const int sign = (store.cal.close_edge_counts > 0 ? 1 : -1) *
                   (moving == Travel::Close ? 1 : -1);
  const int64_t progress = (int64_t(counts_) - reference_start_) * sign;
  const int32_t tolerance = std::max<int32_t>(8, store.settings.marker_probe_tolerance_counts);
  if (progress < reference_best_ - tolerance) {
    latch(FaultId::SensorFault);
    snprintf(hint_, sizeof(hint_), "encoder direction mismatch");
    return;
  }
  reference_best_ = std::max(reference_best_, progress);
  if (progress > reference_bound_) {
    latch(FaultId::TravelLimitExceeded);
    snprintf(hint_, sizeof(hint_), "%s %ld/%ld cnt; %s %s",
             releasing ? "backoff" : "seek",
             static_cast<long>(progress), static_cast<long>(reference_bound_),
             reference_open_ ? "OPEN" : "CLOSE", target ? "TRIPPED" : "CLEAR");
    return;
  }
  if (reference_stage_ == 5 && target) departure_clear_candidate_ = false;
  if (reference_stage_ == 5 && !target) {
    if (phase_ != DoorPhase::Calibrating || !duty_ || progress <= 0) {
      latch(FaultId::SensorFault);
      snprintf(hint_, sizeof(hint_), "release before departure motion");
      return;
    }
    if (!departure_clear_candidate_) {
      departure_clear_candidate_ = true;
      departure_release_counts_ = counts_;
      departure_release_ms_ = now;
    }
    if (now - departure_release_ms_ < kDepartureClearMs ||
        (int64_t(counts_) - departure_release_counts_) * sign < kReferenceClearanceCounts) return;
    const auto& c = store.cal;
    const int32_t coordinate = reference_open_ ? c.open_release_offset
        : c.close_edge_counts + c.close_release_offset;
    // Anchor the captured edge, preserving travel during clearance.
    origin_ = departure_release_counts_ - coordinate;
    trusted_ = true;
    fault_ = FaultId::None;
    reference_stage_ = 0;
    next_is_cal_ = false;
    cal_pulse_ms_ = 0;
    if (!departure_run_limit_) drift_released_ = true;
    if (departure_run_limit_) {
      departure_run_limit_ = false;
      next_is_run_limit_ = run_limit_profile_ = true;
      run_limit_reference_missed_ = false;
      run_limit_best_remaining_ = RunLimitProfile::remaining(position(), c.close_edge_counts, dir_ == Travel::Open);
      limit_profile_.begin(now, store.settings.move_accel_ms, store.settings.move_decel_ms,
                           duty_, store.settings.pwm_max_duty, store.settings.pwm_creep_duty);
      setPhase(DoorPhase::RunLimit);
    } else {
      ramp_start_duty_ = duty_;
      normal_profile_ = true;
      limit_profile_.begin(now, store.settings.move_accel_ms, store.settings.move_decel_ms,
                           duty_, store.settings.pwm_max_duty, store.settings.pwm_creep_duty);
      setPhase(DoorPhase::RampUp);
    }
    snprintf(hint_, sizeof(hint_), "position established on release");
    return;
  }
  // Observe the latched switch continuously, including PWM-off intervals.
  if (reference_stage_ == 1 && !target) {
    reference_release_ = counts_;
    reference_bound_ = kReferenceReleaseCounts + kReferenceClearanceCounts;
    reference_stage_ = 4;
  } else if (reference_stage_ == 4) {
    if (target) {
      // A bouncing switch must release again before clearance is measured.
      reference_stage_ = 1;
      reference_bound_ = kReferenceReleaseCounts;
    } else if ((int64_t(counts_) - reference_release_) * sign >= kReferenceClearanceCounts) {
      applyDuty(0);
      reference_stage_ = 3;
      enterBlank(reference_open_ ? Travel::Open : Travel::Close);
      return; // Clearance completed at the bound is a valid reversal.
    }
  } else if (reference_stage_ == 2 && target) {
    if (reference_from_active_ && (progress <= 0 || duty_ == 0)) {
      latch(FaultId::SensorFault);
      snprintf(hint_, sizeof(hint_), "switch edge before return motion");
      return;
    }
    if (reference_from_active_) {
      const int64_t offset = int64_t(reference_release_) - counts_;
      const int64_t inward = offset * (store.cal.close_edge_counts > 0 ? 1 : -1) * (reference_open_ ? 1 : -1);
      if (inward >= 0 && inward <= kReferenceReleaseCounts &&
          inward < std::abs(int64_t(store.cal.close_edge_counts))) {
        if (reference_open_) { store.cal.open_release_offset = offset; store.cal.open_release_ok = true; }
        else { store.cal.close_release_offset = offset; store.cal.close_release_ok = true; }
      }
    }
    stopMotionKeepK1();
    origin_ = reference_open_ ? counts_ : counts_ - store.cal.close_edge_counts;
    trusted_ = true;
    fault_ = FaultId::None;
    snprintf(hint_, sizeof(hint_), "position referenced");
  }
  if (referencing() && progress >= reference_bound_) {
    latch(FaultId::TravelLimitExceeded);
    snprintf(hint_, sizeof(hint_), "%s %ld/%ld cnt; %s %s",
             releasing ? "backoff" : "seek",
             static_cast<long>(progress), static_cast<long>(reference_bound_),
             reference_open_ ? "OPEN" : "CLOSE", target ? "TRIPPED" : "CLEAR");
  }
}

void Door::requestMotion(Travel dir) {
  if (recovery_) return;
  if (referencing()) return;
  if (!trusted_) {
    startDeparture(dir, false);
    return;
  }
  if (phase_ == DoorPhase::Fault) return;
  const bool reverse = running();
  startMove(dir, reverse);
  store.syncDriftGeometry();
  drift_motion_ = !reverse && !limit_bench_no_ && !force_open_ && !force_close_ &&
      !bothMarks() && (dir == Travel::Close ? openMark() && store.cal.open_release_ok
                                            : closeMark() && store.cal.close_release_ok);
  drift_release_wait_ = drift_motion_;
  departure_clear_candidate_ = false;
  drift_start_ = counts_; drift_start_ms_ = millis();
  drift_error_ = 0;
}
void Door::requestOpen() { requestMotion(Travel::Open); }
void Door::requestClose() { requestMotion(Travel::Close); }

void Door::cancel() {
  if (recovery_) latch(recovery_event_);
  else stopMotionKeepK1();
}

void Door::stopMotionKeepK1() {
  drift_verification_ = false;
  recovery_ = false;
  rejectDrift(FaultId::None);
  reference_stage_ = 0;
  departure_run_limit_ = false;
  reference_jog_ = false;
  boot_reference_pending_ = false;
  if (runToLimitActive() && run_limit_reference_missed_) trusted_ = false;
  applyDuty(0);
  jog_remaining_ms_ = 0;
  jog_remaining_counts_ = 0;
  jog_by_counts_ = false;
  next_is_jog_ = false;
  next_is_run_limit_ = false;
  cal_duty_ = 0;
  cal_pulse_ms_ = 0;
  if (phase_ != DoorPhase::Fault) {
    setPhase(DoorPhase::Idle);
  }
  reversed_this_chain_ = false;
}

bool Door::operatorAttentionFault() const {
  if (phase_ != DoorPhase::Fault) return false;
  return fault_ == FaultId::LearnedObstructionClose ||
      fault_ == FaultId::ObstructionWhileOpening ||
      fault_ == FaultId::RepeatedObstructionClose ||
      fault_ == FaultId::SeatingBlocked ||
      (fault_ == FaultId::MotionStall && operator_stall_);
}

bool Door::acknowledgeOperatorFault() {
  // Accessible acknowledgement for every latched fault, once live blockers
  // have cleared. Acknowledgement never energizes the motor.
  if (phase_ != DoorPhase::Fault || recovery_ || duty_ != 0 ||
      std::fabs(amps_) >= kDecayAmps || !magnetOk() ||
      !encoder_stable_window_ || millis() - encoder_stable_since_ < 300 ||
      bothMarks() || force_open_ || force_close_ || limit_bench_no_) return false;
  switch (fault_) {
    case FaultId::SensorFault:
    case FaultId::ReSyncDrift:
    case FaultId::TravelLimitExceeded:
    case FaultId::LimitHit:
    case FaultId::MoveTimeout:
      trusted_ = false; // Revalidate position; never bless stale counts on ACK.
      break;
    default: break;
  }
  acknowledgeFault();
  if (idle() && !trusted_) departure_pending_ = openMark() || closeMark();
  return idle();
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
  obstruction_count_ = 0;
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
  if (recovery_) return;
  queueJog(dir, jogStepMs(), 0, false);
}

bool Door::startJogCounts(Travel dir) {
  if (recovery_) return false;
  if (!magnetOk()) {
    snprintf(hint_, sizeof(hint_), "encoder not healthy");
    return false;
  }
  queueJog(dir, 0, jogStepCounts(), true);
  return true;
}

bool Door::runLimitProfileReady() const {
  const bool reference = trusted_ ||
      (openMark() && !force_open_) || (closeMark() && !force_close_);
  return encoder_stable_window_ && millis() - encoder_stable_since_ >= 300 &&
      magnetOk() && reference && !bothMarks() && !force_open_ && !force_close_ &&
      store.cal.open_marker_ok && store.cal.close_marker_ok &&
      store.cal.close_edge_counts != 0;
}

bool Door::startRunToLimit(Travel dir) {
  if (recovery_) return false;
  if (!trusted_ && departure_pending_) return startDeparture(dir, true);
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
  run_limit_profile_ = runLimitProfileReady();
  run_limit_reference_missed_ = false;
  if (run_limit_profile_ && (openMark() || closeMark())) {
    // A physical calibrated marker supplies a reference after reboot or jog.
    origin_ = openMark() ? counts_ : counts_ - store.cal.close_edge_counts;
    trusted_ = true;
    if (fault_ == FaultId::PositionUnknown) fault_ = FaultId::None;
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

void Door::startCreep(Travel dir) {
  if (recovery_) return;
  if (phase_ == DoorPhase::Fault && fault_ != FaultId::PositionUnknown) {
    return;
  }
  next_is_cal_ = true;
  next_is_jog_ = false;
  startMove(dir, running());
  next_is_cal_ = true;
}

void Door::holdCreep() {
  // Only maintain an already-started calibration move. A refused/faulted
  // start must never energize PWM in the previously selected direction.
  if (phase_ != DoorPhase::Calibrating || !next_is_cal_) {
    return;
  }
  cal_duty_ = 0;
  cal_pulse_ms_ = 0;
  setPhase(DoorPhase::Calibrating);
  applyDuty(store.settings.pwm_creep_duty);
}

void Door::startCalPulse(Travel dir, uint16_t duty, uint32_t ms) {
  if (recovery_) return;
  if (phase_ == DoorPhase::Fault && fault_ != FaultId::PositionUnknown) {
    return;
  }
  clearFaultForJog();
  last_event_ = FaultId::None;
  next_is_cal_ = true;
  next_is_jog_ = false;
  next_is_run_limit_ = false;
  jog_by_counts_ = false;
  cal_duty_ = duty;
  cal_pulse_ms_ = ms;
  reversed_this_chain_ = false;
  resync_done_ = false;
  move_t0_ = millis();
  enterBlank(dir);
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
  if ((phase_ == DoorPhase::CreepClose || phase_ == DoorPhase::Snug) && !recovery_) {
    return;
  }
  if (phase_ == DoorPhase::Jog || phase_ == DoorPhase::Calibrating) {
    return;
  }
  if (pwm_on_ms_ < store.springInrushSkipMs()) {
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
      handleObstruction(true);
    }
  } else {
    env_hold_ = false;
  }
}

// Coordinates below are normalized so increasing always means closing.
int64_t Door::seatedTarget() const {
  const auto& c = store.cal;
  const int sign = c.close_edge_counts < 0 ? -1 : 1;
  const int64_t edge = std::abs(int64_t(c.close_edge_counts));
  const int64_t seated = int64_t(c.seated_counts) * sign;
  if (c.seated_ok && c.close_marker_ok && edge > 0 && seated > edge &&
      seated <= edge + store.settings.travel_cap_counts) return seated;
  return edge + store.settings.close_limit_to_seated;
}

bool Door::inCalibratedSeatingRange() const {
  const auto& c = store.cal;
  if (!trusted_ || !resync_done_ || dir_ != Travel::Close ||
      (phase_ != DoorPhase::CreepClose && phase_ != DoorPhase::Snug) ||
      !c.seated_ok || !c.close_marker_ok || !closeMark() || openMark() ||
      limit_bench_no_ || force_open_ || force_close_ || !magnetOk()) return false;
  const int sign = c.close_edge_counts < 0 ? -1 : 1;
  const int64_t edge = std::abs(int64_t(c.close_edge_counts));
  const int64_t seat = int64_t(c.seated_counts) * sign;
  const int64_t pos = int64_t(position()) * sign;
  if (!edge || seat <= edge || seat > edge + store.settings.travel_cap_counts) return false;
  // Seating resistance is expected throughout the short post-marker range.
  // Keep only the upper overshoot allowance narrow and bounded by travel cap.
  const int64_t tolerance = std::min<int64_t>(std::max<int32_t>(8,
      store.settings.marker_probe_tolerance_counts), std::max<int64_t>(1, (seat - edge) / 4));
  return !recovery_ && pos >= edge &&
      pos <= std::min(edge + store.settings.travel_cap_counts, seat + tolerance);
}

void Door::checkStall(uint32_t now) {
  const uint16_t minimum = (recovery_ && recovery_short_) || phase_ == DoorPhase::CreepClose || phase_ == DoorPhase::Snug
      ? std::min<uint16_t>(153, store.settings.pwm_min_duty) : store.settings.pwm_min_duty;
  if (duty_ < minimum) {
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
  // Calibration/reference creep has its own settling/candidate timing.
  const uint32_t stall_window = phase_ == DoorPhase::Calibrating
      ? kCalibrationMotionWatchdogMs
      : (!recovery_ && !referencing() && !runToLimitActive() &&
         (phase_ == DoorPhase::RampUp || phase_ == DoorPhase::Cruise ||
          phase_ == DoorPhase::RampDown || inCreepOrSnug()))
          ? kNormalMotionWatchdogMs : kMotionWatchdogMs;
  if (now - stall_t_ >= stall_window) {
    if (!recovery_ && inCalibratedSeatingRange()) {
      applyDuty(0);
      setPhase(DoorPhase::Idle);
      reversed_this_chain_ = false;
      snprintf(hint_, sizeof(hint_), "seated: stopped after close marker");
      return;
    }
    if (recovery_ || (!referencing() && !runToLimitActive() &&
        (phase_ == DoorPhase::RampUp || phase_ == DoorPhase::Cruise ||
         phase_ == DoorPhase::RampDown || inCreepOrSnug()))) {
      char reason[64];
      snprintf(reason, sizeof(reason), "stall %lums seat=%ld", (unsigned long)(now-stall_t_),
               long(store.cal.seated_counts));
      handleObstruction(false, reason);
    }
    else latch(FaultId::MotionStall);
  }
}

void Door::checkSlowMotion(uint32_t now) {
  const bool eligible = trusted_ && magnetOk() && !referencing() &&
      !runToLimitActive() && !limit_bench_no_ && !force_open_ && !force_close_ &&
      !(recovery_ && recovery_short_) && !drift_release_wait_ && store.cal.close_edge_counts &&
      (phase_ == DoorPhase::RampUp || phase_ == DoorPhase::Cruise) &&
      !(dir_ == Travel::Open ? openMark() : closeMark());
  const bool learn = phase_ == DoorPhase::Cruise &&
      duty_ >= uint32_t(store.settings.pwm_max_duty) * 9 / 10 &&
      (!normal_profile_ || !limit_profile_.braking());
  const int sign = (store.cal.close_edge_counts > 0 ? 1 : -1) *
      (dir_ == Travel::Close ? 1 : -1);
  if (slow_motion_.update(now, counts_, sign, duty_, eligible, learn,
                          store.settings.as5600_min_progress_counts)) {
    char reason[64];
    snprintf(reason, sizeof(reason), "slow %.0f/%.0fcps", double(slow_motion_.measured()),
             double(slow_motion_.expected()));
    handleObstruction(false, reason);
    slow_motion_.reset();
  }
}

bool Door::normalClosing() const {
  return !recovery_ && !referencing() && !runToLimitActive() &&
      dir_ == Travel::Close && (phase_ == DoorPhase::RampUp ||
      phase_ == DoorPhase::Cruise || phase_ == DoorPhase::RampDown ||
      phase_ == DoorPhase::CreepClose || phase_ == DoorPhase::Snug);
}

void Door::handleObstruction(bool current, const char* reason) {
  const Travel blocked = dir_;
  snprintf(obstruction_detail_, sizeof(obstruction_detail_),
      "%s %s pos=%ld I=%.2f limit=%.2f",
      blocked == Travel::Open ? "OPEN" : "CLOSE",
      reason ? reason : current ? "current" : "stall", long(position()),
      double(amps_), double(binTrip()));
  // Relief is the final attempt. Never bounce again if it is obstructed.
  if (obstruction_count_ >= 2 || (recovery_ && recovery_short_)) {
    latch(FaultId::RepeatedObstructionClose);
    return;
  }
  if (!trusted_ || !magnetOk() || bothMarks() || limit_bench_no_ || force_open_ || force_close_ ||
      !store.cal.open_marker_ok || !store.cal.close_marker_ok || !store.cal.close_edge_counts) {
    latch(FaultId::SensorFault); return;
  }
  ++obstruction_count_;
  const bool second = obstruction_count_ == 2;
  const Travel away = blocked == Travel::Open ? Travel::Close : Travel::Open;
  const int sign = store.cal.close_edge_counts > 0 ? 1 : -1;
  const int64_t span = std::abs(int64_t(store.cal.close_edge_counts));
  const int64_t pos = int64_t(position()) * sign;
  int64_t target = away == Travel::Open ? 0 : span;
  if (second) {
    // Convert measured seated stroke to counts without rounding up. Without a
    // valid inch calibration, do not invent a six-inch distance.
    const double inches = store.settings.stroke_inches;
    const double seated = std::abs(int64_t(store.cal.seated_counts));
    if (!store.cal.stroke_ok || !store.cal.seated_ok || !std::isfinite(inches) ||
        inches <= 0.1 || seated <= 0 || store.settings.pwm_creep_duty == 0 ||
        store.settings.pwm_creep_duty < std::min<uint16_t>(153, store.settings.pwm_min_duty)) {
      latch(FaultId::RepeatedObstructionClose);
      snprintf(hint_, sizeof(hint_), "no calibrated relief distance/duty");
      return;
    }
    const int64_t six_inches = static_cast<int64_t>(std::min<double>(span, seated * 6.0 / inches));
    // Stop at the near-end marker, without entering seating/end overtravel.
    const int64_t room = away == Travel::Open ? pos : span - pos;
    const int64_t distance = std::min(six_inches, room);
    if (distance <= 0 || (away == Travel::Open ? openMark() : closeMark())) {
      latch(FaultId::RepeatedObstructionClose);
      return;
    }
    target = pos + (away == Travel::Close ? distance : -distance);
  }
  recovery_event_ = second ? FaultId::RepeatedObstructionClose :
      blocked == Travel::Open ? FaultId::ObstructionWhileOpening : FaultId::LearnedObstructionClose;
  rejectDrift(recovery_event_);
  startMove(away, true); // PWM off, current decay, blanking, relay settle.
  recovery_ = true;
  recovery_short_ = second;
  recovery_direction_ = away;
  recovery_target_ = target;
  recovery_powered_ = false;
  recovery_start_ = counts_; recovery_ms_ = millis();
  move_t0_ = recovery_ms_; resync_done_ = false; env_hold_ = false;
  last_event_ = recovery_event_;
  snprintf(hint_, sizeof(hint_), "%s toward %s", second ? "relief up to 6 in" : "reversing",
           away == Travel::Open ? "OPEN" : "CLOSE");
}

int32_t Door::driftVerificationExtra() const {
  return drift_verification_ ? static_cast<int32_t>(
      std::min<int64_t>(512, std::abs(int64_t(store.cal.close_edge_counts)) / 20)) : 0;
}

int32_t Door::effectiveTravelCap() const {
  return static_cast<int32_t>(std::min<int64_t>(INT32_MAX,
      int64_t(std::max<int32_t>(0, store.settings.travel_cap_counts)) + driftVerificationExtra()));
}

int32_t Door::effectiveDriftLimit() const {
  return static_cast<int32_t>(std::min<int64_t>(INT32_MAX,
      int64_t(std::max<int32_t>(0, store.settings.as5600_resync_drift_counts)) + driftVerificationExtra()));
}

bool Door::updateRecovery(uint32_t now) {
  if (!recovery_) return false;
  const int sign = store.cal.close_edge_counts > 0 ? 1 : -1;
  const bool waiting = phase_ == DoorPhase::DecayWait || phase_ == DoorPhase::PwmBlank || phase_ == DoorPhase::RelaySettle;
  if (!waiting && !recovery_powered_) {
    recovery_start_ = counts_; recovery_powered_ = true;
  }
  const int64_t distance = (int64_t(counts_) - recovery_start_) * sign *
      (recovery_direction_ == Travel::Close ? 1 : -1);
  const int64_t bound = std::abs(int64_t(store.cal.close_edge_counts)) + effectiveTravelCap();
  if (!waiting && distance < -std::max<int32_t>(8, store.settings.marker_probe_tolerance_counts)) {
    latch(FaultId::TravelLimitExceeded);
    snprintf(hint_, sizeof(hint_), "recovery wrong way %ld counts", long(distance));
    return true;
  }
  if (std::abs(distance) > bound) {
    latch(FaultId::TravelLimitExceeded);
    snprintf(hint_, sizeof(hint_), "recovery travel %ld / %ld", long(std::abs(distance)), long(bound));
    return true;
  }
  if (now - recovery_ms_ >= store.settings.move_timeout_ms) {
    latch(FaultId::MoveTimeout); return true;
  }
  if (waiting) return false;
  const bool marker = recovery_direction_ == Travel::Open ? openMark() : closeMark();
  const int64_t pos = int64_t(position()) * sign;
  const bool relief_done = recovery_short_ &&
      (recovery_direction_ == Travel::Open ? pos <= recovery_target_ : pos >= recovery_target_);
  if (marker || relief_done) {
    if (marker && !recovery_short_) {
      setKnownPosition(recovery_direction_ == Travel::Open ? 0 : store.cal.close_edge_counts);
      obstruction_count_ = 0;
    }
    latch(recovery_event_);
    return true;
  }
  return false;
}

void Door::checkTravelCap() {
  if (!trusted_ || !store.cal.open_marker_ok || !store.cal.close_marker_ok) {
    return;
  }
  const int32_t cap = effectiveTravelCap();
  if (travelLimitExceeded(position(), store.cal.close_edge_counts,
                          cap,
                          dir_ == Travel::Open,
                          phase_ == DoorPhase::Calibrating)) {
    latch(FaultId::TravelLimitExceeded);
    snprintf(hint_, sizeof(hint_), "%s travel pos=%ld cap=%ld",
             dir_ == Travel::Open ? "OPEN" : "CLOSE", long(position()), long(cap));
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
          last_delta_ = 0;
          stall_t_ = now;
          stall_pos_ = counts_;
          pwm_on_ms_ = 0;
          setPhase(DoorPhase::Jog);
          applyDuty(s.pwm_jog_duty);
          break;
        }
        if (next_is_run_limit_) {
          pwm_on_ms_ = 0;
          setPhase(DoorPhase::RunLimit);
          if (run_limit_profile_) {
            // Creep is the measured reliable duty under load. Starting below
            // it can stall before the acceleration ramp reaches useful PWM.
            uint16_t start = s.pwm_min_duty > s.pwm_creep_duty
                                 ? s.pwm_min_duty : s.pwm_creep_duty;
            if (start > s.pwm_max_duty) start = s.pwm_max_duty;
            limit_profile_.begin(now, s.move_accel_ms, s.move_decel_ms,
                                 start, s.pwm_max_duty, s.pwm_creep_duty);
            run_limit_best_remaining_ = RunLimitProfile::remaining(
                position(), store.cal.close_edge_counts, dir_ == Travel::Open);
            rps_acc_ = 0;
            rps_ = 0;
            rps_t_ = now;
            stall_t_ = now;
            stall_pos_ = counts_;
            applyDuty(start);
          } else {
            applyDuty(s.pwm_jog_duty);
          }
          break;
        }
        if (next_is_cal_) {
          setPhase(DoorPhase::Calibrating);
          applyDuty(referencing() ? smoothDuty(phaseElapsedMs(), 300, 0,
              std::min<uint16_t>(153, s.pwm_creep_duty)) :
              (cal_duty_ > 0 ? cal_duty_ : s.pwm_creep_duty));
          pwm_on_ms_ = 0;
          stall_t_ = now;
          stall_pos_ = counts_;
          break;
        }
        ramp_start_duty_ = s.pwm_min_duty;
        if (normal_profile_) {
          ramp_start_duty_ = std::min(s.pwm_max_duty, std::max(s.pwm_min_duty, s.pwm_creep_duty));
          limit_profile_.begin(now, s.move_accel_ms, s.move_decel_ms,
                               ramp_start_duty_, s.pwm_max_duty, s.pwm_creep_duty);
          rps_acc_ = 0; rps_ = 0; rps_t_ = now;
          applyDuty(ramp_start_duty_);
        }
        setPhase(DoorPhase::RampUp);
        pwm_on_ms_ = 0;
        stall_t_ = now;
        stall_pos_ = counts_;
      }
      break;
    }

    case DoorPhase::RampUp:
      applyDuty(normal_profile_ ? limit_profile_.duty(now,
          RunLimitProfile::remaining(position(), store.cal.close_edge_counts, dir_ == Travel::Open),
          rps_ * 4096.0f, s.marker_probe_tolerance_counts, duty_)
          : smoothDuty(elapsed, s.move_accel_ms, ramp_start_duty_, s.pwm_max_duty));
      pwm_on_ms_ += kControlLoopMs;
      if (elapsed >= s.move_accel_ms) {
        setPhase(DoorPhase::Cruise);
      }
      break;

    case DoorPhase::Cruise:
      applyDuty(normal_profile_ ? limit_profile_.duty(now,
          RunLimitProfile::remaining(position(), store.cal.close_edge_counts, dir_ == Travel::Open),
          rps_ * 4096.0f, s.marker_probe_tolerance_counts, duty_) : s.pwm_max_duty);
      pwm_on_ms_ += kControlLoopMs;
      break;

    case DoorPhase::RampDown: {
      const uint16_t d =
          smoothDuty(elapsed, s.move_decel_ms, s.pwm_max_duty, 0);
      applyDuty(d);
      if (elapsed >= s.move_decel_ms) {
        applyDuty(0);
        setPhase(DoorPhase::Idle);
        reversed_this_chain_ = false;
      }
      break;
    }

    case DoorPhase::CreepClose:
    case DoorPhase::Snug:
      applyDuty(std::min<uint16_t>(153, s.pwm_creep_duty));
      pwm_on_ms_ += dt;
      if (trusted_ && int64_t(position()) * (store.cal.close_edge_counts > 0 ? 1 : -1) >= seatedTarget()) {
        if (inCalibratedSeatingRange()) { applyDuty(0); setPhase(DoorPhase::Idle); }
        else {
          char reason[64];
          snprintf(reason, sizeof(reason), "seat position target=%ld saved=%ld",
                   long(seatedTarget()), long(store.cal.seated_counts));
          handleObstruction(false, reason);
        }
        break;
      }
      if (std::fabs(amps_) >= s.snug_amps) {
        if (!env_hold_) { env_hold_ = true; env_t_ = now; }
        else if (now - env_t_ >= kOvercurrentHoldMs) {
          if (inCalibratedSeatingRange()) { applyDuty(0); setPhase(DoorPhase::Idle); }
          else handleObstruction(true);
        }
      } else env_hold_ = false;
      if (normalClosing() && now - seating_ms_ >= 2500) handleObstruction(false, "seat timeout");
      break;

    case DoorPhase::CreepOpen:
      applyDuty(s.pwm_creep_duty);
      pwm_on_ms_ += kControlLoopMs;
      if (trusted_ && int64_t(position()) * (store.cal.close_edge_counts > 0 ? 1 : -1) < -int64_t(s.open_limit_to_open)) {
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
      if (jog_by_counts_) {
        int32_t progress = last_delta_;
        if (dir_ == Travel::Open) {
          progress = -progress;
        }
        if (progress < 0) {
          progress = 0;
        }
        if (jog_remaining_counts_ <= progress) {
          stopMotionKeepK1();
          break;
        }
        jog_remaining_counts_ -= progress;
        applyDuty(s.pwm_jog_duty);
        pwm_on_ms_ += dt;
        break;
      }
      if (jog_remaining_ms_ <= dt) {
        stopMotionKeepK1();
        break;
      }
      jog_remaining_ms_ -= dt;
      applyDuty(s.pwm_jog_duty);
      pwm_on_ms_ += dt;
      break;

    case DoorPhase::RunLimit:
      if (run_limit_profile_ && run_limit_reference_missed_) {
        // The saved marker was only an approach estimate. Keep seeking the
        // real switch at no more than creep, with encoder/current/timeout
        // monitoring still active. Never accelerate again during this seek.
        applyDuty(duty_ < s.pwm_creep_duty ? duty_ : s.pwm_creep_duty);
      } else if (run_limit_profile_) {
        applyDuty(limit_profile_.duty(now,
            RunLimitProfile::remaining(position(), store.cal.close_edge_counts,
                                       dir_ == Travel::Open),
            rps_ * 4096.0f, s.marker_probe_tolerance_counts, duty_));
      } else {
        applyDuty(s.pwm_jog_duty);
      }
      pwm_on_ms_ += dt;
      break;

    case DoorPhase::Calibrating:
      if (cal_pulse_ms_ > 0) {
        if (cal_pulse_ms_ <= dt) {
          cal_pulse_ms_ = 0;
          cal_duty_ = 0;
          stopMotionKeepK1();
          break;
        }
        cal_pulse_ms_ -= dt;
      }
      applyDuty(referencing() ? smoothDuty(phaseElapsedMs(), 300, 0,
              std::min<uint16_t>(153, s.pwm_creep_duty)) :
              (cal_duty_ > 0 ? cal_duty_ : s.pwm_creep_duty));
      pwm_on_ms_ += dt;
      break;

    default:
      break;
  }

  if (running() && phase_ != DoorPhase::Jog &&
      !referencing() &&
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
  if (sensorFreeJog() || (runToLimitActive() && !run_limit_profile_)) {
    skip_enc_ = true;
    encoder_stable_window_ = false;
    if (duty_ != 0) trusted_ = false;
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

  if (boot_reference_pending_) {
    // Network/display initialization may take seconds before the first update.
    // Start the observation window when inputs are actually being sampled.
    if (!boot_reference_clock_started_) {
      boot_reference_clock_started_ = true;
      boot_reference_t_ = now;
    }
    if (!idle() || trusted_) boot_reference_pending_ = false;
    else if (now - boot_reference_t_ >= 1000) {
      // Decide once, after debouncing. No delayed surprise motion if a sensor
      // is unavailable or calibration is incomplete at startup.
      boot_reference_pending_ = false;
      prepareBootPosition();
    }
  }
  if (reference_jog_) {
    if (!magnetOk()) { latch(FaultId::SensorFault); return; }
    if (bothMarks()) { latch(FaultId::LimitHit); return; }
    if (pending_dir_ == Travel::Open ? openMark() : closeMark()) {
      stopMotionKeepK1();
      return;
    }
  }
  if (referencing()) {
    updateReference(now);
    if (!running()) return;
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

  if (recovery_ && (phase_ == DoorPhase::DecayWait || phase_ == DoorPhase::PwmBlank ||
      phase_ == DoorPhase::RelaySettle) && updateRecovery(now)) return;

  if (running() && !sensorFreeJog() && phase_ != DoorPhase::DecayWait &&
      phase_ != DoorPhase::PwmBlank && phase_ != DoorPhase::RelaySettle) {
    checkHardCurrent(millis());
    if (phase_ == DoorPhase::Fault) {
      return;
    }
    if (recovery_) {
      if (updateRecovery(now)) return;
      checkEnvelope(millis());
      if (phase_ == DoorPhase::Fault || phase_ == DoorPhase::DecayWait) return;
      checkSlowMotion(millis());
      if (phase_ == DoorPhase::Fault || phase_ == DoorPhase::DecayWait) return;
      checkStall(millis());
      if (phase_ == DoorPhase::Fault || phase_ == DoorPhase::DecayWait) return;
      checkTravelCap();
      if (phase_ == DoorPhase::Fault) return;
      advance(millis(), dt);
      return;
    }
    if (runToLimitActive()) {
      const bool dest_open = dir_ == Travel::Open && openMark();
      const bool dest_close = dir_ == Travel::Close && closeMark();
      if (dest_open || dest_close) {
        stopMotionKeepK1();
        return;
      }
      if (run_limit_profile_) {
        const int64_t remaining = RunLimitProfile::remaining(
            position(), store.cal.close_edge_counts, dir_ == Travel::Open);
        const int32_t tolerance = store.settings.marker_probe_tolerance_counts > 8
                                     ? store.settings.marker_probe_tolerance_counts : 8;
        if (remaining > run_limit_best_remaining_ + tolerance) {
          trusted_ = false;
          latch(FaultId::SensorFault);
          snprintf(hint_, sizeof(hint_), "encoder direction mismatch");
          return;
        }
        if (remaining < run_limit_best_remaining_) run_limit_best_remaining_ = remaining;
        if (remaining < -int64_t(tolerance)) {
          run_limit_reference_missed_ = true;
        }
        checkStall(millis());
        if (phase_ == DoorPhase::Fault) return;
        // Unlike automatic operation, this diagnostic seeks the physical
        // switch. Saved bounds guide deceleration, not termination: bench or
        // stale calibration may put the real marker farther away.
      }
    } else {
      if (drift_release_wait_) {
        const int sign = (store.cal.close_edge_counts > 0 ? 1 : -1) * (dir_ == Travel::Close ? 1 : -1);
        const int64_t progress = (int64_t(counts_) - drift_start_) * sign;
        if (progress < -std::max<int32_t>(8, store.settings.marker_probe_tolerance_counts) ||
            progress > kReferenceReleaseCounts || millis() - drift_start_ms_ >= 5000) {
          latch(FaultId::TravelLimitExceeded);
          snprintf(hint_, sizeof(hint_), "departure release bound exceeded"); return;
        }
        if (dir_ == Travel::Close ? openMark() : closeMark()) {
          // Re-engagement inside the bounded departure phase restarts clearance.
          departure_clear_candidate_ = false;
        } else {
          if (!duty_ || progress <= 0) { latch(FaultId::SensorFault); return; }
          if (!departure_clear_candidate_) {
            departure_clear_candidate_ = true;
            departure_release_counts_ = counts_;
            departure_release_ms_ = now;
          }
          if (now - departure_release_ms_ >= kDepartureClearMs &&
              (int64_t(counts_) - departure_release_counts_) * sign >= kReferenceClearanceCounts) {
            const int32_t coordinate = dir_ == Travel::Close ? store.cal.open_release_offset :
                store.cal.close_edge_counts + store.cal.close_release_offset;
            setKnownPosition(coordinate + (counts_ - departure_release_counts_));
            drift_release_wait_ = false; drift_released_ = true;
          }
        }
      }
      if (drift_motion_ && drift_released_ && !drift_arrived_ &&
          (dir_ == Travel::Close ? openMark() : closeMark())) {
        const long distance = long((int64_t(counts_) - departure_release_counts_) *
            (store.cal.close_edge_counts > 0 ? 1 : -1) * (dir_ == Travel::Close ? 1 : -1));
        const unsigned long elapsed = now - departure_release_ms_;
        latch(FaultId::LimitHit);
        snprintf(hint_, sizeof(hint_), "%s rehit ->%s %ldc %lums",
                 dir_ == Travel::Close ? "O" : "C", dir_ == Travel::Close ? "C" : "O",
                 distance, elapsed);
        return;
      }
      checkEnvelope(millis());
      if (phase_ == DoorPhase::DecayWait) return; // Obstruction reversal just started.
      if (phase_ == DoorPhase::Fault) {
        return;
      }
      checkSlowMotion(millis());
      if (phase_ == DoorPhase::DecayWait || phase_ == DoorPhase::Fault) return;
      checkStall(millis());
      if (phase_ == DoorPhase::DecayWait) return;
      if (idle() || phase_ == DoorPhase::Fault) {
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
      if (phase_ != DoorPhase::Calibrating && phase_ != DoorPhase::Jog) {
      if (dest_open && !inCreepOrSnug()) {
        if (trusted_ && store.cal.open_marker_ok && !resync_done_) {
          const int32_t drift = position() - 0;
          store.cal.drift_open = drift;
          drift_error_ = drift;
          drift_arrived_ = drift_motion_ && drift_released_;
          const int32_t allowed = effectiveDriftLimit();
          if (std::abs(int64_t(drift)) > allowed && !reversed_this_chain_) {
            latch(FaultId::ReSyncDrift);
            snprintf(hint_, sizeof(hint_), "drift %ld / allowed %ld counts", long(drift),
                     long(allowed));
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
          drift_error_ = drift;
          drift_arrived_ = drift_motion_ && drift_released_;
          const int32_t allowed = effectiveDriftLimit();
          if (std::abs(int64_t(drift)) > allowed && !reversed_this_chain_) {
            latch(FaultId::ReSyncDrift);
            snprintf(hint_, sizeof(hint_), "drift %ld / allowed %ld counts", long(drift),
                     long(allowed));
            return;
          }
          origin_ = counts_ - store.cal.close_edge_counts;
          resync_done_ = true;
        }
        seating_ms_ = now; env_hold_ = false;
        setPhase(DoorPhase::CreepClose);
      }
    }
    }
  }

  advance(millis(), dt);

}
