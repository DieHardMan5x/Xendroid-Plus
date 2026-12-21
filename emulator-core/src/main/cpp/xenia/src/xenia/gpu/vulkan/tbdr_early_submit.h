/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Developers. All rights reserved.                      *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_VULKAN_TBDR_EARLY_SUBMIT_H_
#define XENIA_GPU_VULKAN_TBDR_EARLY_SUBMIT_H_

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace xe {
namespace gpu {
namespace vulkan {

// TBDR-aware Pass-Boundary Early Submit (49f7b298d + ARMSX2 1d39ca93c + A5).
// Never splits an active render pass on TBDR GPUs (Adreno/Mali/Xclipse).
// Instead, arms `early_submit_pending_` and flushes at the next natural pass
// boundary when the submission queue is not saturated and Mali/PanVK rate caps
// permit.
static constexpr uint32_t kEarlySubmitMinDraws = 96u;
static constexpr uint32_t kEarlySubmitMaxDraws = 512u;
static constexpr uint32_t kEarlySubmitDefaultDraws = 128u;
static constexpr uint32_t kEarlySubmitDrawsPerCheck = 16u;
static constexpr uint64_t kEarlySubmitMaxInFlight = 2u;
static constexpr uint64_t kMaliPanvkMaxMidFrameSubmitsPerSec = 30u;
static constexpr uint64_t kMaliPanvkMinMidFrameSubmitIntervalNs =
    1'000'000'000ull / kMaliPanvkMaxMidFrameSubmitsPerSec;

// Closed-form spacing inspired by ARMSX2 1d39ca93c:
//   N = clamp(sqrt(D * k_submit_us / w_wait_us), 96, 512)
// where D is the moving average of draws per frame, k_submit_us is the CPU
// submit/replay cost per kick in microseconds, and w_wait_us is the average
// stall wait owed per unfinished draw in microseconds.
inline uint32_t ComputeAdaptiveEarlySubmitThreshold(uint32_t frame_draws_avg,
                                                    double k_submit_us,
                                                    double w_wait_us) {
  if (frame_draws_avg == 0u || k_submit_us <= 0.0) {
    return kEarlySubmitDefaultDraws;
  }
  if (w_wait_us <= 0.0) {
    return kEarlySubmitMaxDraws;
  }
  const double raw =
      std::sqrt((static_cast<double>(frame_draws_avg) * k_submit_us) /
                w_wait_us);
  if (!std::isfinite(raw)) {
    return kEarlySubmitMaxDraws;
  }
  const double clamped = std::clamp(raw, static_cast<double>(kEarlySubmitMinDraws),
                                    static_cast<double>(kEarlySubmitMaxDraws));
  return static_cast<uint32_t>(clamped);
}

class AdaptiveEarlySubmitPacer {
 public:
  void Reset() {
    frame_draws_ema_ = 0u;
    submit_cost_ema_us_ = 0.0;
    wait_per_draw_ema_us_ = 0.0;
    had_wait_in_frame_ = false;
  }

  void OnFrameEnd(uint32_t frame_draws) {
    if (frame_draws > 0u) {
      frame_draws_ema_ = frame_draws_ema_
                             ? static_cast<uint32_t>(
                                   (uint64_t(frame_draws_ema_) * 3u +
                                    frame_draws) /
                                   4u)
                             : frame_draws;
    }
    if (!had_wait_in_frame_ && wait_per_draw_ema_us_ > 0.0) {
      wait_per_draw_ema_us_ *= 0.75;
      if (wait_per_draw_ema_us_ < 0.01) {
        wait_per_draw_ema_us_ = 0.0;
      }
    }
    had_wait_in_frame_ = false;
  }

  void RecordSubmitCostUs(double submit_us) {
    if (submit_us <= 0.0) {
      return;
    }
    submit_cost_ema_us_ = submit_cost_ema_us_ > 0.0
                              ? (submit_cost_ema_us_ * 0.875 + submit_us * 0.125)
                              : submit_us;
  }

  void RecordWaitUs(double wait_us, uint32_t unfinished_draws) {
    if (wait_us <= 0.0 || unfinished_draws == 0u) {
      return;
    }
    had_wait_in_frame_ = true;
    const double sample = wait_us / static_cast<double>(unfinished_draws);
    wait_per_draw_ema_us_ =
        wait_per_draw_ema_us_ > 0.0
            ? (wait_per_draw_ema_us_ * 0.875 + sample * 0.125)
            : sample;
  }

  uint32_t CurrentThresholdDraws() const {
    return ComputeAdaptiveEarlySubmitThreshold(
        frame_draws_ema_, submit_cost_ema_us_, wait_per_draw_ema_us_);
  }

  bool HasWaitPressure() const { return wait_per_draw_ema_us_ > 0.0; }
  uint32_t frame_draws_ema() const { return frame_draws_ema_; }
  double submit_cost_ema_us() const { return submit_cost_ema_us_; }
  double wait_per_draw_ema_us() const { return wait_per_draw_ema_us_; }

 private:
  uint32_t frame_draws_ema_ = 0u;
  double submit_cost_ema_us_ = 0.0;
  double wait_per_draw_ema_us_ = 0.0;
  bool had_wait_in_frame_ = false;
};

struct TbdrEarlySubmitInput {
  bool submission_open = false;
  bool in_render_pass = false;
  bool scratch_buffer_used = false;
  bool can_end_immediately = true;
  uint32_t draws_since_submission = 0u;
  uint32_t threshold_draws = kEarlySubmitDefaultDraws;
  uint64_t in_flight_submissions = 0u;
  bool is_mali_or_panvk = false;
  uint64_t now_ns = 0u;
  uint64_t last_mid_frame_submit_ns = 0u;
  bool check_stride = true;
  bool in_resolve_coalesce = false;
};

enum class EarlySubmitDecision {
  kSuppress,
  kArmPending,
  kSubmitNow,
};

inline bool IsMaliPanvkMidFrameSubmitRateCapped(bool is_mali_or_panvk,
                                                uint64_t now_ns,
                                                uint64_t last_submit_ns) {
  if (!is_mali_or_panvk || last_submit_ns == 0u || now_ns <= last_submit_ns) {
    return false;
  }
  return (now_ns - last_submit_ns) < kMaliPanvkMinMidFrameSubmitIntervalNs;
}

inline EarlySubmitDecision EvaluateEarlySubmit(const TbdrEarlySubmitInput& in) {
  if (!in.submission_open || in.scratch_buffer_used ||
      !in.can_end_immediately || in.in_resolve_coalesce) {
    return EarlySubmitDecision::kSuppress;
  }
  if (in.in_flight_submissions >= kEarlySubmitMaxInFlight) {
    return EarlySubmitDecision::kSuppress;
  }
  if (in.draws_since_submission < in.threshold_draws) {
    return EarlySubmitDecision::kSuppress;
  }
  if (in.check_stride &&
      (in.draws_since_submission % kEarlySubmitDrawsPerCheck) != 0u) {
    return EarlySubmitDecision::kSuppress;
  }
  if (IsMaliPanvkMidFrameSubmitRateCapped(in.is_mali_or_panvk, in.now_ns,
                                          in.last_mid_frame_submit_ns)) {
    return EarlySubmitDecision::kSuppress;
  }
  if (in.in_render_pass) {
    return EarlySubmitDecision::kArmPending;
  }
  return EarlySubmitDecision::kSubmitNow;
}

inline bool ShouldFlushArmedEarlySubmit(
    bool early_submit_pending, bool submission_open, bool in_render_pass,
    bool scratch_buffer_used, bool can_end_immediately,
    uint64_t in_flight_submissions, bool is_mali_or_panvk, uint64_t now_ns,
    uint64_t last_mid_frame_submit_ns, bool in_resolve_coalesce = false) {
  if (!early_submit_pending || !submission_open || in_render_pass ||
      scratch_buffer_used || !can_end_immediately || in_resolve_coalesce) {
    return false;
  }
  if (in_flight_submissions >= kEarlySubmitMaxInFlight) {
    return false;
  }
  if (IsMaliPanvkMidFrameSubmitRateCapped(is_mali_or_panvk, now_ns,
                                          last_mid_frame_submit_ns)) {
    return false;
  }
  return true;
}

}  // namespace vulkan
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_VULKAN_TBDR_EARLY_SUBMIT_H_
