/* Copyright (C) 2026 BBHEN (BlueBerryHEN) */

#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>

namespace bbhen::shellui {

/**
 * Coordinates the post-inject NPXS40002 (HomeUI) reload so it never tears down
 * the ReactNative scene while controller input is active or mid-transition,
 * and neutralizes GamePad input during the brief reload critical section.
 */
class HomeReloadGuard {
public:
  static constexpr int64_t kMinSettleAfterRequestMs = 400;
  static constexpr int64_t kInputQuietWindowMs = 650;
  static constexpr int64_t kMaxWaitShortQuietMs = 150;
  static constexpr int64_t kMaxWaitForQuietMs = 10000;
  static constexpr int64_t kPostReloadSuppressMs = 300;
  static constexpr float kAnalogDeadzone = 0.20f;

  void request_reload(int64_t now_ms) {
    requested_at_ms_.store(now_ms, std::memory_order_release);
    pending_.store(true, std::memory_order_release);
  }

  void note_input(bool has_activity, int64_t now_ms) {
    const bool was_active =
        input_active_.exchange(has_activity, std::memory_order_acq_rel);
    if (has_activity || was_active) {
      // Measure quiet window from the end of activity (including release).
      last_input_ms_.store(now_ms, std::memory_order_release);
    }
  }

  bool is_pending() const {
    return pending_.load(std::memory_order_acquire);
  }

  bool should_execute_reload(int64_t now_ms) {
    if (!pending_.load(std::memory_order_acquire)) {
      return false;
    }

    const int64_t req_ms = requested_at_ms_.load(std::memory_order_acquire);
    if ((now_ms - req_ms) < kMinSettleAfterRequestMs) {
      return false;
    }

    if (input_active_.load(std::memory_order_acquire)) {
      return false;
    }

    const int64_t last_ms = last_input_ms_.load(std::memory_order_acquire);
    if (last_ms > 0) {
      const int64_t quiet_for = now_ms - last_ms;
      const int64_t waited_for = now_ms - req_ms;
      const int64_t required_quiet =
          (waited_for >= kMaxWaitForQuietMs) ? kMaxWaitShortQuietMs
                                            : kInputQuietWindowMs;
      if (quiet_for < required_quiet) {
        return false;
      }
    }

    return pending_.exchange(false, std::memory_order_acq_rel);
  }

  void begin_reload() {
    reloading_.store(true, std::memory_order_release);
  }

  void end_reload(int64_t now_ms) {
    reload_finished_ms_.store(now_ms, std::memory_order_release);
    reloading_.store(false, std::memory_order_release);
  }

  bool should_suppress_input(int64_t now_ms) const {
    if (reloading_.load(std::memory_order_acquire)) {
      return true;
    }
    const int64_t finished_ms =
        reload_finished_ms_.load(std::memory_order_acquire);
    if (finished_ms > 0 && (now_ms - finished_ms) < kPostReloadSuppressMs) {
      return true;
    }
    return false;
  }

  static bool is_gamepad_active(uint32_t buttons, uint32_t buttons_down,
                                uint32_t buttons_up, float lx, float ly,
                                float rx, float ry) {
    if (buttons != 0 || buttons_down != 0 || buttons_up != 0) {
      return true;
    }
    return std::fabs(lx) > kAnalogDeadzone || std::fabs(ly) > kAnalogDeadzone ||
           std::fabs(rx) > kAnalogDeadzone || std::fabs(ry) > kAnalogDeadzone;
  }

private:
  std::atomic<bool> pending_{false};
  std::atomic<bool> input_active_{false};
  std::atomic<bool> reloading_{false};
  std::atomic<int64_t> requested_at_ms_{0};
  std::atomic<int64_t> last_input_ms_{0};
  std::atomic<int64_t> reload_finished_ms_{0};
};

} // namespace bbhen::shellui
