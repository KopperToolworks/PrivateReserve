#pragma once

#include "door.h"
#include "types.h"

#include "bottle_key.h"

class App {
 public:
  void begin(BottleKeySensor* key);
  void notifySetupComplete();
  void update();
  void handle(Cmd cmd, int32_t arg, const char* text = nullptr);
  void jump(Screen s);
  void compose();
  const View& view() const { return view_; }
  Screen screen() const { return screen_; }
  bool displayOn() const { return display_on_; }
  void setDisplayOn(bool on);
  const char* netLabel() const { return net_label_; }
  bool staUp() const { return sta_up_; }
  bool apUp() const { return ap_up_; }
  const char* mdnsName() const { return "private-reserve"; }
  int32_t rotaryDetents() const { return detents_; }
  int32_t rotaryRaw() const { return rotary_raw_; }
  void addRotary(int32_t steps);
  const uint16_t* hallHist() const { return hall_hist_; }
  const uint16_t* ampHist() const { return amp_hist_; }
  uint8_t histCount() const { return hist_count_; }
  uint8_t histChronoIndex(uint8_t i) const {
    const uint8_t start =
        static_cast<uint8_t>((hist_head_ + kHistLen - hist_count_) % kHistLen);
    return static_cast<uint8_t>((start + i) % kHistLen);
  }
#if defined(AS5600_UART_BRIDGE)
  bool bridgeStreamRunning() const { return bridge_stream_running_; }
  int8_t bridgeGraphCmd() const { return bridge_graph_cmd_; }
  const uint16_t* bridgeStreamHist() const { return bridge_stream_hist_; }
  uint8_t bridgeStreamHistCount() const { return bridge_stream_hist_count_; }
  uint8_t bridgeStreamHistChronoIndex(uint8_t i) const {
    const uint8_t start = static_cast<uint8_t>(
        (bridge_stream_hist_head_ + kHistLen - bridge_stream_hist_count_) %
        kHistLen);
    return static_cast<uint8_t>((start + i) % kHistLen);
  }
  uint8_t bridgeStreamSnapStatus(uint8_t i) const {
    return bridge_stream_snap_status_[bridgeStreamHistChronoIndex(i)];
  }
#endif
  BottleKeySensor* key() { return key_; }
  uint32_t displayRemainMs() const;
  const char* lastIgnore() const { return ignore_; }
  EditField editField() const { return edit_field_; }
  MotorOwner owner() const { return owner_; }
  uint8_t pathChecks() const {
    return (path_ok_[0] ? 1 : 0) | (path_ok_[1] ? 2 : 0) | (path_ok_[2] ? 4 : 0);
  }
  int pendingInt() const { return pending_int_; }
  float pendingFloat() const { return pending_float_; }
  uint8_t cursor() const { return cursor_; }
  uint8_t learnRun() const { return learn_run_; }
  uint8_t probeN() const { return probe_n_; }
  int32_t probeSpread() const { return probe_spread_; }
  char calNote[48] = "";
  uint32_t key_present_ms = 0;
  uint32_t last_key_edge_ms = 0;
  uint32_t last_open_edge_ms = 0;
  uint32_t last_close_edge_ms = 0;
  uint16_t open_edges = 0;
  uint16_t close_edges = 0;
  bool open_rocker = false;
  bool close_rocker = false;
  uint32_t last_press_ms = 0;

 private:
  void pollInputs();
  void pollMomentary(bool down, bool& last, uint32_t& edge_ms,
                     uint32_t& down_ms, bool& hold_sent, bool revert_turn);
  void pollTriggers();
  void noteKeyEdge();
  void resetKeyLog();
  bool rocker_retry_pending_ = false;
  void clearDiagInject();
  void pulseRocker(bool open);
  void pulseKey();
  void recaptureKey();
  void resetKeyBump();
  void watchKeyBump();
  BottleKeySensor::State effectiveKey() const;
  void onTurn(int32_t n);
  void noteMenuTurn(Screen s0, uint8_t c0);
  void revertRecentTurn();
  void onPress();
  void onHold();
  void go(Screen s);
  void goStatus();
  void startStage(Screen s);
  void cancelProc();
  void persistJogSettings();
  void nudgeJogSetting(int32_t dir);
  void updateCal();
  bool stroke_gap_ = false;
  uint8_t stroke_edit_ = 0; // 0: menu, 1: whole inches, 2: sixteenths
  bool stroke_move_ = false;
  bool stroke_probe_ = false;
  bool stroke_ready_ = false;
  float stroke_measurement_ = 0;
  const char* seatedStartBlock() const;
  void updateSeated();
  void updateSeatedMotion();
  void captureSeated(bool by_stall);
  void updateDrift();
  void beginDrift();
  int32_t driftSuggestion() const;
  bool drift_active_ = false, drift_ready_ = false, drift_wait_ = false, drift_prep_ = false;
  uint8_t drift_runs_ = 0, drift_stats_page_ = 0;
  uint32_t drift_reject_seen_ = 0, drift_seen_ = 0, drift_pause_ = 0, drift_save_ms_ = 0;
  bool drift_save_failed_ = false;
  Travel drift_dir_ = Travel::Open;
  DriftSummary drift_candidate_[2];
  void updateLearn();
  void beginLearn();
  void stopLearn(const char* why);
  bool launchLearn(Travel dir);
  const char* learnStartBlock() const;
  void finishProbe(bool open_end);
  void startMarkerProbe(bool open_end);
  bool close_reference_saved_ = false;
  int32_t close_reference_counts_ = 0;
  void updateMarkerProbe(bool open_end);
  uint8_t markerProbeNeed() const;
  void applyEdit(int32_t n);
  void acceptEdit();
  void saveSettings();
  void composeStatus();
  void composeDiag();
  void composeCal();
  void composeSet();
  void composeDocs();
  void listItem(uint8_t i, const char* label, const char* value, uint8_t pip,
                bool sel);
  uint8_t compactMenu(uint8_t total);
  void row(uint8_t i, const char* k, const char* v, bool dim = false,
           bool sel = false);
  void ftr2(const char* a, const char* b);
  void ftr3(const char* a, const char* b, const char* c);
  void pin(const char* parts, const char* lv);
#if defined(AS5600_UART_BRIDGE)
  void sendBridgeCmd(uint8_t idx);
  void formatBridgeHero(char* out, size_t len) const;
  void startBridgeStream(int8_t cmd_idx);
  void pauseBridgeStream();
  void clearBridgeGraph();
  void updateBridgeStream();
  void sampleBridgeDeltaStream();
  void sendBridgeStreamSample();
  void pushBridgeStreamHist(uint16_t value, uint8_t snap_status);
#endif
  const char* actionWord() const;
  char actionClass() const;
  bool somBlocked() const;
  void pushHist();
  void maybeBlank(uint32_t now);
  void wake();

  BottleKeySensor* key_ = nullptr;
  View view_;
  Screen screen_ = Screen::Status;
  Screen return_to_ = Screen::Status;
  Screen cal_target_ = Screen::CalCurrentZero;
  MotorOwner owner_ = MotorOwner::Som;
  uint8_t cursor_ = 0;
  uint8_t scroll_ = 0;
  uint8_t prev_cursor_ = 0;
  Screen prev_screen_ = Screen::Status;
  uint32_t last_turn_ms_ = 0;
  bool display_on_ = true;
  uint32_t last_activity_ = 0;
  char net_label_[32] = "AP ...";
  bool sta_up_ = false;
  bool ap_up_ = false;
  int32_t rotary_raw_ = 0;
  int32_t detents_ = 0;
  int32_t rotary_acc_ = 0;
  uint16_t hall_hist_[kHistLen] = {};
  uint16_t amp_hist_[kHistLen] = {};
  uint8_t hist_head_ = 0;
  uint8_t hist_count_ = 0;
  char ignore_[48] = "";
  EditField edit_field_ = EditField::None;
  int pending_int_ = 0;
  float pending_float_ = 0;
  uint8_t confirm_hits_ = 0;
  bool path_ok_[3] = {false, false, false};
  uint8_t probe_n_ = 0;
  int32_t probe_edge_[6] = {};
  int32_t probe_spread_ = 0;
  enum class ProbePhase : uint8_t { Idle, Seek, Backoff };
  ProbePhase probe_phase_ = ProbePhase::Idle;
  int32_t probe_backoff_start_ = 0;
  int32_t probe_release_position_ = 0;
  uint32_t probe_backoff_ms_ = 0;
  bool probe_released_ = false;
  int32_t jitter_min_ = 0;
  int32_t jitter_max_ = 0;
  uint32_t stage_t0_ = 0;
  bool seated_active_ = false;
  bool seated_backoff_ = false;
  bool seated_reference_ = false;
  int32_t seated_return_start_ = 0;
  int64_t seated_return_bound_ = 0;
  uint32_t seated_return_ms_ = 0;
  bool seated_current_stop_ = false;
  float seated_stop_amps_ = 0;
  float seated_stop_limit_ = 0;
  char seated_stop_reason_[80] = {};
  bool seated_powered_ = false;
  bool seated_marker_seen_ = false;
  bool seated_high_ = false;
  bool seated_candidate_ = false;
  bool seated_by_stall_ = false;
  uint32_t seated_marker_ms_ = 0;
  uint32_t seated_powered_ms_ = 0;
  uint32_t seated_high_ms_ = 0;
  int32_t seated_candidate_counts_ = 0;
  int32_t seated_best_position_ = 0;
  uint8_t key_capture_ = 0;
  struct KeyLogEntry {
    uint32_t ms = 0;
    uint16_t adc = 0;
    BottleKeySensor::State state = BottleKeySensor::State::Unknown;
    bool sim = false;
  };
  static constexpr uint8_t kKeyLogLen = 6;
  KeyLogEntry key_log_[kKeyLogLen] = {};
  uint8_t key_log_n_ = 0;
  uint8_t key_log_head_ = 0;
  uint8_t key_bump_fill_ = 0;
  uint8_t key_bump_n_ = 0;
  bool key_bump_ready_ = false;
  uint16_t key_bump_level_ = 0;
  uint16_t key_bump_[10] = {};
  uint8_t learn_run_ = 0;
  Travel learn_dir_ = Travel::Close;
  bool spring_pulse_running_ = false;
  int32_t spring_pulse_start_ = 0;
  int32_t spring_pulse_delta_ = -1;
  bool learn_active_ = false;
  bool learn_preparing_ = false;
  bool learn_ready_ = false;
  bool learn_released_ = false;
  bool learn_bound_stop_ = false;
  int64_t learn_stop_progress_ = 0;
  int64_t learn_stop_span_ = 0;
  int64_t learn_stop_bound_ = 0;
  bool learn_stop_open_ = false;
  bool learn_stop_close_ = false;
  int32_t learn_start_counts_ = 0;
  int64_t learn_pass_span_ = 0;
  uint32_t learn_departure_ms_ = 0;
  uint32_t learn_sample_ms_ = 0;
  uint32_t learn_pause_ms_ = 0;
  uint32_t bin_n_[2][kBinCount] = {};
  float bin_sum_[2][kBinCount] = {};
  float bin_sum2_[2][kBinCount] = {};
  float bin_peak_[2][kBinCount] = {};
  bool learn_seen_[kBinCount] = {};
  uint8_t learn_coverage_[2] = {};
  LoadTable learn_acc_;
  bool setting_dirty_ = false;
  bool last_open_rocker_ = false;
  bool last_close_rocker_ = false;
  BottleKeySensor::State last_key_ = BottleKeySensor::State::Unknown;
  bool last_sw_ = false;
  uint32_t sw_change_ms_ = 0;
  uint32_t sw_down_ms_ = 0;
  bool sw_hold_sent_ = false;
  bool last_user_ = false;
  uint32_t user_change_ms_ = 0;
  uint32_t user_down_ms_ = 0;
  bool user_hold_sent_ = false;
  uint32_t rocker_change_ms_ = 0;
  bool open_raw_ = false;
  bool close_raw_ = false;
  uint32_t last_ctrl_ms_ = 0;
  uint32_t last_hist_ms_ = 0;
  uint32_t sim_open_until_ = 0;
  uint32_t sim_close_until_ = 0;
  bool sim_key_on_ = false;
  BottleKeySensor::State sim_key_ = BottleKeySensor::State::Absent;
  bool jog_set_dirty_ = false;
#if defined(AS5600_UART_BRIDGE)
  uint8_t bridge_req_id_ = 0;
  int8_t bridge_graph_cmd_ = -1;
  bool bridge_stream_running_ = false;
  bool bridge_stream_waiting_ = false;
  uint32_t bridge_stream_next_ms_ = 0;
  uint16_t bridge_stream_hist_[kHistLen] = {};
  uint8_t bridge_stream_snap_status_[kHistLen] = {};
  uint8_t bridge_stream_hist_head_ = 0;
  uint8_t bridge_stream_hist_count_ = 0;
  uint16_t bridge_stream_last_agc_ = 0;
  uint16_t bridge_stream_last_raw_ = 0;
  uint32_t bridge_delta_last_frame_ms_ = 0;
  bool bridge_delta_have_last_ = false;
#endif
};

extern App app;
