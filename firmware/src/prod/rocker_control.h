#pragma once
#include <stdint.h>

// Receives debounced switch levels. A held gesture owns its release, whereas
// a same-direction stop press must never turn into a second movement command.
class RockerControl {
 public:
  enum class Action { None, Open, Close, Stop, FastStop, ConflictStop };
  static constexpr uint32_t kHoldMs = 400;
  void reset(bool open, bool close) {
    last_open_ = open;
    last_close_ = close;
    release_stops_ = false;
    conflict_latched_ = open && close;
  }
  Action update(bool open, bool close, bool enabled, bool moving,
                bool moving_open, uint32_t now) {
    const bool open_edge = open && !last_open_;
    const bool close_edge = close && !last_close_;
    last_open_ = open;
    last_close_ = close;
    if (!enabled) { release_stops_ = false; return Action::None; }
    if (open && close) {
      release_stops_ = false;
      const bool first = !conflict_latched_;
      conflict_latched_ = true;
      return first ? Action::ConflictStop : Action::None;
    }
    if (conflict_latched_) {
      if (!open && !close) conflict_latched_ = false;
      release_stops_ = false;
      return Action::None;
    }
    if (open_edge || close_edge) {
      held_open_ = open_edge;
      pressed_at_ = now;
      release_stops_ = !(moving && moving_open == held_open_);
      if (!release_stops_) return Action::FastStop;
      return held_open_ ? Action::Open : Action::Close;
    }
    if (release_stops_ && !(held_open_ ? open : close)) {
      release_stops_ = false;
      if (now - pressed_at_ >= kHoldMs) return Action::Stop;
    }
    return Action::None;
  }
 private:
  bool last_open_ = false, last_close_ = false;
  bool release_stops_ = false, held_open_ = false;
  bool conflict_latched_ = false;
  uint32_t pressed_at_ = 0;
};
