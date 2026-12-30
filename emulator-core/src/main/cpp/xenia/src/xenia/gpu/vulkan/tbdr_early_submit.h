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
#include <array>
#include <cmath>
#include <cstdint>

namespace xe {
namespace gpu {
namespace vulkan {

// TBDR-aware Pass-Boundary Early Submit (49f7b298d + ARMSX2 1d39ca93c + A5).
// A submission ended because the GPU is about to run out of work never splits
// an active render pass on TBDR GPUs (Adreno/Mali/Xclipse). It arms
// `early_submit_pending_` instead, and the first draw to begin outside a pass
// ends it. The limits of draws a submission (ShouldSubmitAtDrawLimit) don't wait
// for that. On Mali and PanVK, both keep to a number of submissions a second,
// and so do the ends of primary buffers (ShouldSubmitAtPrimaryBufferEnd).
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
// submit/replay cost per kick in microseconds, and w_wait_us is the stall wait
// owed to each draw the GPU had not finished when the wait began, in
// microseconds.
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
  // More submissions than are ever awaited at once.
  static constexpr uint64_t kSubmissionHistorySize = 256u;

  void Reset() { *this = AdaptiveEarlySubmitPacer(); }

  void OnFrameEnd(uint32_t frame_draws) {
    if (frame_draws > 0u) {
      frame_draws_ema_ = frame_draws_ema_
                             ? static_cast<uint32_t>(
                                   (uint64_t(frame_draws_ema_) * 3u +
                                    frame_draws) /
                                   4u)
                             : frame_draws;
    }
    if (!had_wait_in_frame_ && wait_us_ > 0.0) {
      wait_us_ *= 0.75;
      if (wait_per_draw_us() < 0.01) {
        wait_us_ = 0.0;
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

  // The draws a submission was ended with.
  void RecordSubmission(uint64_t submission, uint32_t draws) {
    submission_draws_[submission % kSubmissionHistorySize] = {submission,
                                                              draws};
  }

  // The draws of the submissions after `completed`, up to `awaited`. `completed`
  // as of the last query of the fences is enough: too many draws make a wait
  // cheaper for each of them, and the submissions further apart.
  uint32_t UnfinishedDraws(uint64_t completed, uint64_t awaited) const {
    uint32_t draws = 0u;
    for (const SubmissionDraws& entry : submission_draws_) {
      if (entry.submission > completed && entry.submission <= awaited) {
        draws += entry.draws;
      }
    }
    return draws;
  }

  // A blocking wait and the draws unfinished when it began. The wait is owed to
  // the draws only where at least half of the closest spacing of submissions was
  // unfinished. With fewer, it's for work of its own (a resolve, a copy, the
  // round trip of the fence), which no earlier submission moves ahead of it: it
  // adds its draws, and not its time, so it doesn't buy submissions that can't
  // shorten it (NoteReadbackWait in ARMSX2 1d39ca93c).
  void RecordWaitUs(double wait_us, uint32_t unfinished_draws) {
    if (wait_us <= 0.0) {
      return;
    }
    const bool is_owed_to_draws = unfinished_draws >= kEarlySubmitMinDraws / 2u;
    wait_us_ = wait_us_ * 0.875 + (is_owed_to_draws ? wait_us : 0.0);
    wait_draws_ = wait_draws_ * 0.875 + static_cast<double>(unfinished_draws);
    had_wait_in_frame_ |= is_owed_to_draws;
  }

  uint32_t CurrentThresholdDraws() const {
    return ComputeAdaptiveEarlySubmitThreshold(
        frame_draws_ema_, submit_cost_ema_us_, wait_per_draw_us());
  }

  bool HasWaitPressure() const { return wait_us_ > 0.0; }
  uint32_t frame_draws_ema() const { return frame_draws_ema_; }
  double submit_cost_ema_us() const { return submit_cost_ema_us_; }
  double wait_per_draw_us() const {
    return wait_draws_ > 0.0 ? wait_us_ / wait_draws_ : 0.0;
  }

 private:
  struct SubmissionDraws {
    uint64_t submission = 0u;
    uint32_t draws = 0u;
  };

  uint32_t frame_draws_ema_ = 0u;
  double submit_cost_ema_us_ = 0.0;
  // Moving sums over the waits, an eighth to the newest: the time owed to draws,
  // and the draws.
  double wait_us_ = 0.0;
  double wait_draws_ = 0.0;
  bool had_wait_in_frame_ = false;
  std::array<SubmissionDraws, kSubmissionHistorySize> submission_draws_{};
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

// What ending a submission in the middle of a frame needs, whatever for.
inline bool CanSubmitMidFrame(const TbdrEarlySubmitInput& in) {
  return in.submission_open && !in.scratch_buffer_used &&
         in.can_end_immediately &&
         !IsMaliPanvkMidFrameSubmitRateCapped(in.is_mali_or_panvk, in.now_ns,
                                              in.last_mid_frame_submit_ns);
}

// Whether the submission has the draws it may have at most (`threshold_draws`,
// 0 for no limit): vulkan_mid_frame_submission_draws, or, for a few submissions
// after the GPU was drained, vulkan_drained_submission_draws.
inline bool ShouldSubmitAtDrawLimit(const TbdrEarlySubmitInput& in) {
  return in.threshold_draws && in.draws_since_submission >= in.threshold_draws &&
         CanSubmitMidFrame(in);
}

// How to end the submission that has `threshold_draws` draws or more so the GPU
// gets to its strict ZPD queries early. The guest is waiting for them, so it
// doesn't matter how much the GPU still has to do.
inline EarlySubmitDecision EvaluateStrictZpdSubmit(
    const TbdrEarlySubmitInput& in) {
  if (!ShouldSubmitAtDrawLimit(in)) {
    return EarlySubmitDecision::kSuppress;
  }
  return in.in_render_pass ? EarlySubmitDecision::kArmPending
                           : EarlySubmitDecision::kSubmitNow;
}

// Whether to end the submission at the end of a primary buffer. What the
// guest's CPU gets from it can't wait for the next one: the ring may stay empty
// until the CPU has it. The rest can, and does on Mali and PanVK.
inline bool ShouldSubmitAtPrimaryBufferEnd(const TbdrEarlySubmitInput& in,
                                           bool has_output_for_cpu) {
  TbdrEarlySubmitInput input = in;
  input.is_mali_or_panvk &= !has_output_for_cpu;
  return CanSubmitMidFrame(input);
}

// Whether to end the submission because the GPU is about to run out of work.
inline EarlySubmitDecision EvaluateEarlySubmit(const TbdrEarlySubmitInput& in) {
  if (in.draws_since_submission < in.threshold_draws ||
      in.draws_since_submission % kEarlySubmitDrawsPerCheck ||
      in.in_flight_submissions >= kEarlySubmitMaxInFlight ||
      !CanSubmitMidFrame(in)) {
    return EarlySubmitDecision::kSuppress;
  }
  return in.in_render_pass ? EarlySubmitDecision::kArmPending
                           : EarlySubmitDecision::kSubmitNow;
}

// `in_flight_submissions` is as of the last query of the fences, and nothing
// makes one between two draws. Whether it alone keeps the submission from being
// ended, which makes the fences worth a query (PollCompletedSubmission in
// 49f7b298d).
inline bool ShouldPollForEarlySubmit(const TbdrEarlySubmitInput& in,
                                     bool poll_allowed) {
  if (!poll_allowed || in.in_flight_submissions < kEarlySubmitMaxInFlight) {
    return false;
  }
  TbdrEarlySubmitInput starved = in;
  starved.in_flight_submissions = 0u;
  return EvaluateEarlySubmit(starved) != EarlySubmitDecision::kSuppress;
}

// vulkan_early_submit_fence_poll: negative for where the query doesn't block.
inline bool IsEarlySubmitPollAllowed(int32_t setting, bool fence_query_blocks) {
  return setting < 0 ? !fence_query_blocks : setting != 0;
}

// The queue was looked at when arming, and only gets shorter until the
// submission is ended.
inline bool ShouldFlushArmedEarlySubmit(bool early_submit_pending,
                                        const TbdrEarlySubmitInput& in) {
  return early_submit_pending && !in.in_render_pass && CanSubmitMidFrame(in);
}

}  // namespace vulkan
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_VULKAN_TBDR_EARLY_SUBMIT_H_
