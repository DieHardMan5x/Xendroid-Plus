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

#include "xenia/base/host_frame_time.h"

namespace xe {
namespace cpu {
namespace backend {
namespace a64 {

// spin_park_mode.
inline constexpr int32_t kSpinParkOff = 0;
inline constexpr int32_t kSpinParkAlways = 1;
inline constexpr int32_t kSpinParkMeasure = 2;
inline constexpr int32_t kSpinParkAutomatic = 3;

// Whether to compile the call to the wait helper into a function: always for
// the ones in spin_park_guest_functions (listed), as the helper reads the mode.
constexpr bool NeedsSpinParkHelper(bool listed, int32_t mode) {
  return listed || mode == kSpinParkAutomatic;
}

// Whether the helper follows a function's waits or leaves it to spin. Functions
// that aren't listed have it after running in the automatic mode, and
// kSpinParkAlways isn't for them.
constexpr bool IsSpinParkWaitTracked(bool listed, int32_t mode) {
  return mode == kSpinParkMeasure || mode == kSpinParkAutomatic ||
         (listed && mode == kSpinParkAlways);
}

struct SpinParkPoll {
  // First poll of a wait.
  bool begins = false;
  // And the end of the wait before it, in ended_function.
  bool ended = false;
  uint32_t ended_function = 0;
  uint64_t ended_ns = 0;
};

// Follows a guest thread's polls. start_ns, last_ns and wait_function are the
// thread's, zero before its first one.
inline SpinParkPoll NoteSpinParkPoll(uint32_t function, int64_t now_ns,
                                     int64_t& start_ns, int64_t& last_ns,
                                     uint32_t& wait_function) {
  // Without polls for longer than this, it's another wait.
  constexpr int64_t kGapNs = 1'000'000;
  SpinParkPoll poll;
  if (function != wait_function || now_ns < last_ns ||
      now_ns - last_ns > kGapNs) {
    poll.begins = true;
    if (wait_function && last_ns) {
      poll.ended = true;
      poll.ended_function = wait_function;
      poll.ended_ns = uint64_t(last_ns - start_ns);
    }
    wait_function = function;
    start_ns = now_ns;
  }
  last_ns = now_ns;
  return poll;
}

enum class SpinParkFunctionMode : uint8_t {
  kObserving,
  kParked,
  // Short waits: parking them only adds latency.
  kExcluded,
  // Parking them slowed frames: observed for longer before the next try.
  kRolledBack,
};

inline const char* GetSpinParkFunctionModeName(SpinParkFunctionMode mode) {
  switch (mode) {
    case SpinParkFunctionMode::kParked:
      return "parked";
    case SpinParkFunctionMode::kExcluded:
      return "excluded";
    case SpinParkFunctionMode::kRolledBack:
      return "rolled back";
    default:
      return "observing";
  }
}

struct SpinParkFunctionState {
  SpinParkFunctionMode mode = SpinParkFunctionMode::kObserving;
  // Waits that ended in the current window, and their time.
  uint64_t waits = 0;
  uint64_t wait_ns = 0;
  // Windows in a row with long waits while observing, with slow frames while
  // parked.
  uint32_t streak = 0;
  // Mean frame time in the last windows before it was parked, 0 if it never
  // was, and GetHostFrameTimeTotals when they began.
  uint64_t baseline_frame_ns = 0;
  uint64_t baseline_frame_totals = 0;
  uint32_t parked_windows = 0;
  // Mean frame time in the last of them.
  uint64_t parked_frame_ns = 0;
  // Times frames got slower as soon as it was parked, less the times they did
  // later.
  uint32_t times_slower = 0;
};

// Decides, for spin_park_mode 3, which functions' waits are worth parking. In
// windows of a second:
// - A function whose waits average under 30 us is left alone for good, unless
//   it has been parked. Those are lock and job queue spins, and parking them
//   slowed Forza Horizon from 24 to 2 FPS.
// - One whose waits average over 150 us, fewer than 500 per second, in 3
//   windows in a row, is parked.
// - It spins again after 2 windows in a row with frames over 5% slower than
//   before being parked (in a single one, that's as likely a hitch). If those
//   are the first 2, it's the parking that slows them: the next try takes twice
//   as many windows. Later, it's another scene: the next try takes half as
//   many, not the 3 of the first one, as scenes that alternate every few
//   seconds hide that parking slows them.
// - After 30 windows it spins again anyway, and the next try takes 3. The frame
//   time to compare with gets old, and a lighter scene would hide that parking
//   slows it.
// The windows no frame ended in don't count.
class SpinParkAutoTuner {
 public:
  void Reset() { *this = SpinParkAutoTuner(); }

  void RecordEpisode(uint32_t function, uint64_t duration_ns) {
    SpinParkFunctionState& state = functions_[function];
    ++state.waits;
    state.wait_ns += duration_ns;
  }

  // How long a wait spins before being parked, less from thermal status
  // MODERATE on.
  static constexpr int64_t EffectiveParkAfterNs(int thermal_status) {
    return thermal_status >= 2 ? 25'000 : 50'000;
  }

  bool ShouldPark(uint32_t function) const {
    return GetState(function).mode == SpinParkFunctionMode::kParked;
  }

  SpinParkFunctionState GetState(uint32_t function) const {
    const auto it = functions_.find(function);
    return it != functions_.end() ? it->second : SpinParkFunctionState();
  }

  // Closes the window if it has lasted a second, returning whether it did, and
  // calls on_change(function, state) for each function whose mode changes.
  // frame_totals is GetHostFrameTimeTotals now.
  template <
      typename OnChange = void (*)(uint32_t, const SpinParkFunctionState&)>
  bool TickWindow(
      int64_t now_ns, uint64_t frame_totals,
      OnChange on_change = [](uint32_t, const SpinParkFunctionState&) {}) {
    const int64_t elapsed_ns = now_ns - window_start_ns_;
    if (window_start_ns_ && elapsed_ns < kWindowNs) {
      return false;
    }
    const bool closes = window_start_ns_ != 0;
    if (closes) {
      for (auto& [function, state] : functions_) {
        const SpinParkFunctionMode previous_mode = state.mode;
        EvaluateWindow(state, elapsed_ns, frame_totals);
        if (state.mode != previous_mode) {
          on_change(function, state);
        }
        state.waits = 0;
        state.wait_ns = 0;
      }
    }
    window_start_ns_ = now_ns;
    window_frame_totals_ = frame_totals;
    return closes;
  }

 private:
  static constexpr int64_t kWindowNs = 1'000'000'000;
  static constexpr uint64_t kShortWaitNs = 30'000;
  static constexpr uint64_t kShortWaitMinCount = 4;
  static constexpr uint64_t kLongWaitNs = 150'000;
  static constexpr double kLongWaitMaxPerSecond = 500.0;
  static constexpr uint32_t kParkWindows = 3;
  static constexpr uint32_t kSlowWindows = 2;
  static constexpr uint32_t kMaxParkedWindows = 30;
  // Up to 13 minutes between tries.
  static constexpr uint32_t kMaxTimesSlower = 8;

  void EvaluateWindow(SpinParkFunctionState& state, int64_t elapsed_ns,
                      uint64_t frame_totals) const {
    if (state.mode == SpinParkFunctionMode::kObserving ||
        state.mode == SpinParkFunctionMode::kRolledBack) {
      if (!state.baseline_frame_ns && state.waits >= kShortWaitMinCount &&
          state.wait_ns < state.waits * kShortWaitNs) {
        state.mode = SpinParkFunctionMode::kExcluded;
        return;
      }
      if (state.wait_ns <= state.waits * kLongWaitNs ||
          double(state.waits) * 1e9 / double(elapsed_ns) >=
              kLongWaitMaxPerSecond) {
        state.streak = 0;
        return;
      }
      const uint32_t park_windows = kParkWindows << state.times_slower;
      if (state.streak++ == park_windows - kParkWindows) {
        state.baseline_frame_totals = window_frame_totals_;
      }
      if (state.streak < park_windows) {
        return;
      }
      // Without a frame time to compare with, parking couldn't be undone.
      const uint64_t frame_ns =
          MeanHostFrameTimeNs(state.baseline_frame_totals, frame_totals);
      if (!frame_ns) {
        return;
      }
      state.mode = SpinParkFunctionMode::kParked;
      state.streak = 0;
      state.baseline_frame_ns = frame_ns;
      state.parked_windows = 0;
    } else if (state.mode == SpinParkFunctionMode::kParked) {
      const uint64_t frame_ns =
          MeanHostFrameTimeNs(window_frame_totals_, frame_totals);
      if (!frame_ns) {
        // No frame ended in it: loading, or frames longer than a window.
        return;
      }
      state.parked_frame_ns = frame_ns;
      ++state.parked_windows;
      const bool slower = frame_ns * 100 > state.baseline_frame_ns * 105;
      state.streak = slower ? state.streak + 1 : 0;
      if (state.streak < kSlowWindows &&
          state.parked_windows < kMaxParkedWindows) {
        return;
      }
      if (state.streak == state.parked_windows) {
        state.mode = SpinParkFunctionMode::kRolledBack;
        state.times_slower = std::min(state.times_slower + 1, kMaxTimesSlower);
      } else {
        state.mode = SpinParkFunctionMode::kObserving;
        if (state.parked_windows >= kMaxParkedWindows) {
          state.times_slower = 0;
        } else if (state.times_slower) {
          --state.times_slower;
        }
      }
      state.streak = 0;
    }
  }

  int64_t window_start_ns_ = 0;
  uint64_t window_frame_totals_ = 0;
  std::unordered_map<uint32_t, SpinParkFunctionState> functions_;
};

// Forgets what was learned, when a title ends.
void ResetSpinParkAutoTuner();

}  // namespace a64
}  // namespace backend
}  // namespace cpu
}  // namespace xe

#endif  // XENIA_CPU_BACKEND_A64_SPIN_PARK_AUTOTUNER_H_
