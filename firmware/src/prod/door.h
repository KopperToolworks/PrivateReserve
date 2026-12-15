#pragma once

#include "as5600.h"
#include "store.h"
#include "types.h"
#include "run_limit_profile.h"
#include "slow_motion.h"

class Door {
 public:
  void begin(As5600Sensor* enc);
  void update();

  bool recovering() const { return recovery_; }
  bool relieving() const { return recovery_ && recovery_short_; }
  const char* obstructionDetail() const { return obstruction_detail_; }
  bool idle() const { return phase_ == DoorPhase::Idle; }
  bool running() const {
    return phase_ != DoorPhase::Idle && phase_ != DoorPhase::Fault;
  }
  DoorPhase phase() const { return phase_; }
  FaultId fault() const { return fault_; }
  FaultId lastEvent() const { return last_event_; }
  Travel direction() const { return dir_; }
  uint16_t duty() const { return duty_; }
  float amps() const { return amps_; }
  uint16_t currentAdc() const { return current_adc_; }
  float zeroVolts() const { return zero_v_; }
  int32_t position() const { return trusted_ ? counts_ - origin_ : counts_; }
  int32_t encoderCounts() const { return counts_; }
  bool positionTrusted() const { return trusted_; }
  bool magnetOk() const;
  bool busOk() const;
  const char* linkLabel() const;
  const char* magnetLabel() const;
  uint8_t agc() const;
  uint16_t magnitude() const;
  uint16_t rawAngle() const;
#if defined(AS5600_UART_BRIDGE)
  uint32_t linkAgeMs() const;
  uint32_t streamFrameMs() const;
  bool bridgeBusy() const;
  bool bridgeReplyReady() const;
  const as5600_link::BridgeReply& bridgeReply() const;
  void clearBridgeReply();
  bool sendBridgeCommand(as5600_link::BridgeCmd cmd, uint8_t req_id,
                         uint16_t arg_ms = as5600_link::kJitterDefaultMs);
#endif
  float revPerSec() const { return rps_; }
  bool k1Open() const { return dir_ == Travel::Open; }
  bool openMark() const { return open_mark_ || force_open_; }
  bool closeMark() const { return close_mark_ || force_close_; }
  bool bothMarks() const { return openMark() && closeMark(); }
  bool openMarkForced() const { return force_open_; }
  bool closeMarkForced() const { return force_close_; }
  void setOpenMarkForce(bool on) { force_open_ = on; }
  void setCloseMarkForce(bool on) { force_close_ = on; }
  void clearMarkForce() { force_open_ = false; force_close_ = false; }
  // RAM only. NO switches on the limit terminals until reboot.
  bool limitBenchNo() const { return limit_bench_no_; }
  void setLimitBenchNo(bool on);
  int binIndex() const;
  float binTrip() const;
  const LoadBin* binNow() const;
  uint32_t phaseElapsedMs() const;
  uint32_t pwmOnMs() const { return pwm_on_ms_; }
  int32_t unwrapDelta() const { return last_delta_; }
  const char* lastHint() const { return hint_; }
  // Drift verification only: bounded RAM allowance, never a saved setting.
  void setDriftVerification(bool enabled) { drift_verification_ = enabled; }
  bool driftVerification() const { return drift_verification_; }
  int32_t driftVerificationExtra() const;
  int32_t effectiveTravelCap() const;
  int32_t effectiveDriftLimit() const;

  // Saved marker geometry is persistent; a freshly observed edge restores RAM position.
  void inhibitBootReference() { boot_reference_pending_ = false; }
  bool referenceReady() const;
  bool startReference();
  bool prepareBootPosition();
  bool departureReady() const;
  bool departurePending() const { return departure_pending_; }
  bool startReferenceJog(Travel dir);
  bool referencing() const { return reference_stage_ != 0; }
  const char* referenceLabel() const;
  void requestOpen();
  void requestClose();
  void cancel();
  void acknowledgeFault();
  bool operatorAttentionFault() const;
  bool acknowledgeOperatorFault();
  void startJog(Travel dir);
  bool startJogCounts(Travel dir);
  bool startRunToLimit(Travel dir);
  bool runLimitProfileReady() const;
  bool runLimitProfileActive() const { return runToLimitActive() && run_limit_profile_; }
  bool runLimitBraking() const { return runLimitProfileActive() && limit_profile_.braking(); }
  bool runLimitReferenceMissed() const { return run_limit_reference_missed_; }
  uint32_t jogRemainingMs() const { return jog_remaining_ms_; }
  int32_t jogRemainingCounts() const { return jog_remaining_counts_; }
  bool jogByCounts() const { return jog_by_counts_; }
  void startCreep(Travel dir);
  void holdCreep();
  void startCalPulse(Travel dir, uint16_t duty, uint32_t ms);
  bool calPulseActive() const { return cal_pulse_ms_ > 0; }
  void stopMotionKeepK1();
  void captureZero();
  void setOriginHere();
  void setKnownPosition(int32_t coordinate);
  void setTrusted(bool v) { trusted_ = v; }
  void sampleJitter(int32_t& min_c, int32_t& max_c);
  void pollEncoder();

 private:
  bool drift_verification_ = false;
  void updateReference(uint32_t now);
  void rejectDrift(FaultId fault);
  bool drift_motion_ = false, drift_release_wait_ = false, drift_released_ = false;
  bool drift_arrived_ = false;
  int32_t drift_error_ = 0, drift_start_ = 0;
  uint32_t drift_start_ms_ = 0;
  bool departure_clear_candidate_ = false;
  int32_t departure_release_counts_ = 0;
  uint32_t departure_release_ms_ = 0;

  void applyDuty(uint16_t d);
  void setRelay(Travel dir);
  void setPhase(DoorPhase p);
  void latch(FaultId id);
  void startMove(Travel dir, bool reverse);
  void enterBlank(Travel next);
  float readAmps();
  void unwrap();
  void debounceMarks();
  void checkHardCurrent(uint32_t now);
  void checkEnvelope(uint32_t now);
  void checkStall(uint32_t now);
  bool normalClosing() const;
  void handleObstruction(bool current, const char* reason = nullptr);
  bool updateRecovery(uint32_t now);
  bool recovery_ = false, recovery_short_ = false, recovery_powered_ = false;
  uint8_t obstruction_count_ = 0;
  Travel recovery_direction_ = Travel::Open;
  FaultId recovery_event_ = FaultId::LearnedObstructionClose;
  int64_t recovery_target_ = 0;
  int32_t recovery_start_ = 0;
  uint32_t recovery_ms_ = 0, seating_ms_ = 0;
  char obstruction_detail_[112] = "";
  int64_t seatedTarget() const;
  bool inCalibratedSeatingRange() const;
  void checkTravelCap();
  void advance(uint32_t now, uint32_t dt);
  bool sensorFreeJog() const;
  bool runToLimitActive() const;
  bool countJogActive() const;
  Travel jogCommandDir() const;
  void clearFaultForJog();
  void abortCountJog(const char* why);
  uint32_t jogStepMs() const;
  int32_t jogStepCounts() const;
  void queueJog(Travel dir, uint32_t step_ms, int32_t step_counts, bool by_counts);
  uint16_t smoothDuty(uint32_t elapsed, uint32_t dur, uint16_t from,
                      uint16_t to) const;
  bool inCreepOrSnug() const;
  const LoadTable* table() const;

  bool boot_reference_pending_ = true;
  bool boot_reference_clock_started_ = false;
  uint32_t boot_reference_t_ = 0;
  uint8_t reference_stage_ = 0; // 1: release; 2: seek; 3: reverse; 4: release clearance
  bool reference_from_active_ = false;
  bool departure_pending_ = false;
  bool departure_run_limit_ = false;
  uint16_t ramp_start_duty_ = 0;
  bool normal_profile_ = false;
  SlowMotion slow_motion_;
  void checkSlowMotion(uint32_t now);
  bool startDeparture(Travel dir, bool run_limit);
  void requestMotion(Travel dir);
  bool reference_jog_ = false;
  int32_t reference_initial_ = 0;
  int32_t reference_release_ = 0;
  bool reference_open_ = false;
  uint32_t reference_t_ = 0;
  int32_t reference_start_ = 0;
  int64_t reference_best_ = 0;
  int64_t reference_bound_ = 0;
  As5600Sensor* enc_ = nullptr;
  DoorPhase phase_ = DoorPhase::Idle;
  bool operator_stall_ = false;
  FaultId fault_ = FaultId::None;
  FaultId last_event_ = FaultId::None;
  Travel dir_ = Travel::Close;
  Travel pending_dir_ = Travel::Close;
  uint16_t duty_ = 0;
  float amps_ = 0;
  uint16_t current_adc_ = 0;
  float zero_v_ = 1.65f;
  int32_t counts_ = 0;
  int32_t origin_ = 0;
  bool trusted_ = false;
  uint16_t last_raw_ = 0;
  int32_t last_delta_ = 0;
  float rps_ = 0;
  int32_t rps_acc_ = 0;
  uint32_t rps_t_ = 0;
  bool open_mark_ = false;
  bool close_mark_ = false;
  bool force_open_ = false;
  bool force_close_ = false;
  bool limit_bench_no_ = false;
  bool open_pending_ = false;
  bool close_pending_ = false;
  uint8_t open_n_ = 0;
  uint8_t close_n_ = 0;
  uint32_t phase_t_ = 0;
  uint32_t pwm_on_ms_ = 0;
  uint32_t move_t0_ = 0;
  uint32_t oc_t_ = 0;
  uint32_t env_t_ = 0;
  uint32_t stall_t_ = 0;
  int32_t stall_pos_ = 0;
  uint32_t jog_remaining_ms_ = 0;
  int32_t jog_remaining_counts_ = 0;
  bool jog_by_counts_ = false;
  bool skip_enc_ = false;
  uint32_t last_ms_ = 0;
  bool oc_hold_ = false;
  bool env_hold_ = false;
  bool reversed_this_chain_ = false;
  bool resync_done_ = false;
  bool current_tick_ = false;
  bool next_is_cal_ = false;
  bool next_is_jog_ = false;
  bool next_is_run_limit_ = false;
  bool run_limit_profile_ = false;
  bool run_limit_reference_missed_ = false;
  bool encoder_stable_window_ = false;
  uint32_t encoder_stable_since_ = 0;
  RunLimitProfile limit_profile_;
  int64_t run_limit_best_remaining_ = 0;
  uint16_t cal_duty_ = 0;
  uint32_t cal_pulse_ms_ = 0;
  char hint_[40] = "";
};

extern Door door;
