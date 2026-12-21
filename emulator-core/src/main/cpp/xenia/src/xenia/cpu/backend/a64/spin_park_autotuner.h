/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_CPU_BACKEND_A64_SPIN_PARK_AUTOTUNER_H_
#define XENIA_CPU_BACKEND_A64_SPIN_PARK_AUTOTUNER_H_

#include <algorithm>
#include <cstdint>
#include <unordered_map>

namespace xe {
namespace cpu {
namespace backend {
namespace a64 {

struct SpinParkAutoTunerConfig {
  int64_t window_ns = 1'000'000'000LL;         // 1 s telemetry window
  double long_episode_min_us = 150.0;          // > 150 us average wait
  double long_episode_max_rate_hz = 500.0;     // < 500 episodes/s
  uint32_t promote_consecutive_windows = 3;    // 3 consecutive 1 s windows
  double short_episode_exclude_us = 30.0;      // < 30 us auto-excluded (Forza)
  uint32_t short_episode_min_samples = 4;      // avoid 1-sample noise
  int64_t default_park_after_ns = 50'000;      // 50 us normal threshold
  int64_t thermal_park_after_ns = 25'000;      // 25 us when thermal >= MODERATE
  int thermal_moderate_level = 2;              // ADEVICE_THERMAL_STATUS_MODERATE
  double frametime_regression_ratio = 1.05;    // > 5% frametime regression
};

enum class SpinParkFunctionMode : uint8_t {
  kObserving = 0,
  kParked = 1,
  kExcluded = 2,
  kRolledBack = 3,
};

struct SpinParkFunctionState {
  SpinParkFunctionMode mode = SpinParkFunctionMode::kObserving;
  uint32_t consecutive_long_windows = 0;
  uint64_t window_episodes = 0;
  uint64_t window_episode_ns = 0;
  uint64_t baseline_frametime_ns = 0;
  uint64_t last_frametime_ns = 0;
};

// Pure-logic per-function adaptive auto-tuner for spin_park_mode (C6 Part 2):
// - Promotes functions with long wait episodes (> 150 us and < 500 ep/s)
//   after 3 consecutive 1 s windows.
// - Auto-excludes short lock/queue spins (< 30 us, Forza Horizon pattern).
// - Lowers park-after threshold from 50 us to 25 us under ADPF thermal status
//   >= MODERATE.
// - Immediately rolls back to spin if frametime regresses > 5% after promotion.
class SpinParkAutoTuner {
 public:
  explicit SpinParkAutoTuner(SpinParkAutoTunerConfig config = {}) noexcept
      : config_(config) {}

  void Reset() {
    functions_.clear();
    last_window_tick_ns_ = 0;
  }

  const SpinParkAutoTunerConfig& config() const noexcept { return config_; }

  void RecordEpisode(uint32_t guest_address, uint64_t duration_ns) {
    if (guest_address == 0) {
      return;
    }
    auto& state = functions_[guest_address];
    ++state.window_episodes;
    state.window_episode_ns += duration_ns;
  }

  int64_t EffectiveParkAfterNs(int thermal_status) const noexcept {
    return thermal_status >= config_.thermal_moderate_level
               ? config_.thermal_park_after_ns
               : config_.default_park_after_ns;
  }

  bool ShouldPark(uint32_t guest_address) const noexcept {
    if (guest_address == 0) {
      return false;
    }
    auto it = functions_.find(guest_address);
    return it != functions_.end() &&
           it->second.mode == SpinParkFunctionMode::kParked;
  }

  SpinParkFunctionState GetState(uint32_t guest_address) const noexcept {
    auto it = functions_.find(guest_address);
    if (it == functions_.end()) {
      return SpinParkFunctionState{};
    }
    return it->second;
  }

  // Evaluates all tracked functions once a >= 1 s window has elapsed.
  // Returns true if a window evaluation actually ran.
  bool TickWindow(int64_t now_ns, uint64_t current_frametime_ns,
                  int /*thermal_status*/) {
    if (last_window_tick_ns_ == 0) {
      last_window_tick_ns_ = now_ns;
      return false;
    }
    const int64_t elapsed_ns = now_ns - last_window_tick_ns_;
    if (elapsed_ns < config_.window_ns) {
      return false;
    }
    const double window_sec = static_cast<double>(elapsed_ns) * 1e-9;
    last_window_tick_ns_ = now_ns;

    for (auto& kv : functions_) {
      SpinParkFunctionState& st = kv.second;
      const uint64_t episodes = st.window_episodes;
      const uint64_t episode_ns = st.window_episode_ns;
      st.window_episodes = 0;
      st.window_episode_ns = 0;

      // Instantaneous rollback check whenever parked and frametime is valid.
      if (st.mode == SpinParkFunctionMode::kParked &&
          st.baseline_frametime_ns > 0 && current_frametime_ns > 0) {
        const double limit = static_cast<double>(st.baseline_frametime_ns) *
                             config_.frametime_regression_ratio;
        if (static_cast<double>(current_frametime_ns) > limit) {
          st.mode = SpinParkFunctionMode::kRolledBack;
          st.consecutive_long_windows = 0;
          st.last_frametime_ns = current_frametime_ns;
          continue;
        }
      }

      if (st.mode == SpinParkFunctionMode::kExcluded ||
          st.mode == SpinParkFunctionMode::kRolledBack) {
        if (current_frametime_ns > 0) {
          st.last_frametime_ns = current_frametime_ns;
        }
        continue;
      }

      if (episodes == 0) {
        if (st.mode == SpinParkFunctionMode::kObserving) {
          st.consecutive_long_windows = 0;
        }
        if (current_frametime_ns > 0) {
          st.last_frametime_ns = current_frametime_ns;
        }
        continue;
      }

      const double avg_us =
          (static_cast<double>(episode_ns) / static_cast<double>(episodes)) *
          1e-3;
      const double eps_per_sec = static_cast<double>(episodes) / window_sec;

      if (episodes >= config_.short_episode_min_samples &&
          avg_us < config_.short_episode_exclude_us) {
        st.mode = SpinParkFunctionMode::kExcluded;
        st.consecutive_long_windows = 0;
        if (current_frametime_ns > 0) {
          st.last_frametime_ns = current_frametime_ns;
        }
        continue;
      }

      if (st.mode == SpinParkFunctionMode::kObserving) {
        if (avg_us > config_.long_episode_min_us &&
            eps_per_sec < config_.long_episode_max_rate_hz) {
          ++st.consecutive_long_windows;
          if (st.consecutive_long_windows >=
              config_.promote_consecutive_windows) {
            st.mode = SpinParkFunctionMode::kParked;
            st.baseline_frametime_ns = current_frametime_ns > 0
                                           ? current_frametime_ns
                                           : st.last_frametime_ns;
          }
        } else {
          st.consecutive_long_windows = 0;
        }
      }

      if (current_frametime_ns > 0) {
        st.last_frametime_ns = current_frametime_ns;
      }
    }
    return true;
  }

 private:
  SpinParkAutoTunerConfig config_;
  int64_t last_window_tick_ns_ = 0;
  std::unordered_map<uint32_t, SpinParkFunctionState> functions_;
};

// Resets the global A64 SpinParkAutoTuner session state (called on title
// termination/teardown so learned per-function state never leaks across games).
void ResetSpinParkAutoTuner();

}  // namespace a64
}  // namespace backend
}  // namespace cpu
}  // namespace xe

#endif  // XENIA_CPU_BACKEND_A64_SPIN_PARK_AUTOTUNER_H_
