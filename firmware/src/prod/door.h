#pragma once

#include "as5600.h"
#include "store.h"
#include "types.h"
#include "shaft_jog.h"
#include "count_jog.h"
#include "saved_limit_drive.h"
#include "spring_takeup.h"

class Door {
 public:
  void begin(As5600Sensor* enc);
  void update();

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

  void requestOpen();
  void requestClose();
  void requestRocker(Travel dir);
  void requestControlledStop(bool fast);
  bool rockerMotion() const { return rocker_motion_; }
  Travel commandDirection() const {
    return reverse_after_stop_ ? stop_next_ :
        (phase_ == DoorPhase::DecayWait || phase_ == DoorPhase::PwmBlank ||
         phase_ == DoorPhase::RelaySettle) ? pending_dir_ : dir_;
  }
  void cancel();
  void acknowledgeFault();
  void startJog(Travel dir);
  bool startJogCounts(Travel dir);
  bool startShaftJog(int32_t detents);
  int64_t shaftJogTarget() const {
    return shaftJogActive() ? shaft_control_.target - (trusted_ ? origin_ : 0)
                            : position();
  }
  void setEncoderDiagnostics(bool enabled) { encoder_diagnostics_ = enabled; }
  bool shaftJogActive() const { return shaft_jog_ && countJogActive(); }
  bool startRunToLimit(Travel dir);
  bool startRunToSavedLimit(bool open);
  uint32_t jogRemainingMs() const { return jog_remaining_ms_; }
  int32_t jogRemainingCounts() const { return jog_remaining_counts_; }
  bool jogByCounts() const { return jog_by_counts_; }
  void startCreep(Travel dir);
  bool startSpringTakeup();
  bool springTakeupComplete() const { return spring_pulse_.complete; }
  void holdCreep();
  void stopMotionKeepK1();
  void captureZero();
  void setOriginHere();
  void setTrusted(bool v) { trusted_ = v; }
  void sampleJitter(int32_t& min_c, int32_t& max_c);
  void pollEncoder();

 private:
  void beginControlledStop(bool fast, bool reverse, Travel next);
  bool rocker_motion_ = false;
  bool reverse_after_stop_ = false;
  Travel stop_next_ = Travel::Open;
  uint16_t stop_start_duty_ = 0;
  uint32_t stop_duration_ms_ = 0;
  SpringTakeupPulse spring_pulse_;
  uint16_t calibrationDuty() const;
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

  As5600Sensor* enc_ = nullptr;
  DoorPhase phase_ = DoorPhase::Idle;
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
  bool shaft_jog_ = false;
  bool encoder_diagnostics_ = false;
  ShaftJog shaft_control_;
  CountJog count_control_;
  uint16_t jogDuty() const;
  uint16_t runLimitDuty(uint32_t now);
  SavedLimitDeceleration saved_deceleration_;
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
  bool run_saved_ = false;
  int saved_run_sign_ = 1;
  char hint_[40] = "";
};

extern Door door;
