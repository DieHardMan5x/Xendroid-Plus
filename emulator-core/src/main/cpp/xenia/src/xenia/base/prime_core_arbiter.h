/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_PRIME_CORE_ARBITER_H_
#define XENIA_BASE_PRIME_CORE_ARBITER_H_

#include <atomic>
#include <cstdint>

#include "xenia/base/cpu_topology.h"

namespace xe {

enum class PrimeOwner : uint8_t {
  kNone = 0,
  kGuestMainThread = 1,
  kGpuCommandProcessor = 2,
};

struct PrimeArbiterConfig {
  // Consecutive frames a challenger must out-demand the current Prime owner
  // before ownership migrates (prevents ping-pong).
  uint32_t hysteresis_frames = 60;
  // When achieved FPS >= target_fps * full_speed_lock_ratio (97%), lock the
  // current Prime owner so full-speed titles never suffer migration jitter.
  double full_speed_lock_ratio = 0.97;
  // Minimum relative busy-time margin required for a challenger to build streak.
  double switch_margin_ratio = 1.08;
};

struct PrimeArbiterInput {
  double target_fps = 60.0;
  double achieved_fps = 0.0;
  uint64_t gpu_busy_ns = 0;
  uint64_t guest_busy_ns = 0;
};

struct PrimeArbiterDecision {
  PrimeOwner owner = PrimeOwner::kNone;
  bool changed = false;
  bool full_speed_locked = false;
  uint32_t candidate_streak = 0;
  uint64_t gpu_affinity_mask = 0;
  uint64_t guest_main_affinity_mask = 0;
};

// Pure-logic Prime Core Arbiter (C6 Part 2): arbitrates the Prime core between
// the GPU CommandProcessor thread and the Guest Main Thread using 60-frame
// hysteresis and a full-speed lock (>= 97% target FPS).
class PrimeCoreArbiter {
 public:
  explicit PrimeCoreArbiter(PrimeArbiterConfig config = {}) noexcept
      : config_(config) {}

  void Reset() noexcept {
    owner_ = PrimeOwner::kNone;
    candidate_ = PrimeOwner::kNone;
    candidate_streak_ = 0;
  }

  PrimeOwner owner() const noexcept { return owner_; }
  uint32_t candidate_streak() const noexcept { return candidate_streak_; }
  const PrimeArbiterConfig& config() const noexcept { return config_; }

  static void ComputeMasks(const HostCpuTopology& topology, PrimeOwner owner,
                           uint64_t* out_gpu_mask,
                           uint64_t* out_guest_main_mask) noexcept {
    if (!topology.valid()) {
      if (out_gpu_mask) *out_gpu_mask = 0;
      if (out_guest_main_mask) *out_guest_main_mask = 0;
      return;
    }
    const uint64_t perf_mask = topology.performance_mask();
    const uint64_t prime = topology.prime_mask & topology.allowed_mask;
    if (prime == 0) {
      if (out_gpu_mask) *out_gpu_mask = perf_mask;
      if (out_guest_main_mask) *out_guest_main_mask = perf_mask;
      return;
    }

    const uint64_t big_only = topology.big_mask & topology.allowed_mask;
    const uint64_t non_prime = (big_only != 0) ? big_only : perf_mask;

    uint64_t gpu_mask = perf_mask;
    uint64_t guest_mask = perf_mask;
    if (owner == PrimeOwner::kGpuCommandProcessor) {
      gpu_mask = perf_mask;
      guest_mask = non_prime;
    } else if (owner == PrimeOwner::kGuestMainThread) {
      guest_mask = perf_mask;
      gpu_mask = non_prime;
    }
    if (out_gpu_mask) {
      *out_gpu_mask = SanitizeAffinityMask(gpu_mask, topology.allowed_mask);
    }
    if (out_guest_main_mask) {
      *out_guest_main_mask =
          SanitizeAffinityMask(guest_mask, topology.allowed_mask);
    }
  }

  PrimeArbiterDecision EvaluateFrame(const HostCpuTopology& topology,
                                     const PrimeArbiterInput& input) noexcept {
    PrimeArbiterDecision decision;
    if (!topology.valid()) {
      return decision;
    }

    const uint32_t hysteresis =
        config_.hysteresis_frames > 0 ? config_.hysteresis_frames : 1u;

    const bool full_speed_locked =
        input.target_fps > 0.0 &&
        input.achieved_fps >= input.target_fps * config_.full_speed_lock_ratio;
    decision.full_speed_locked = full_speed_locked;

    PrimeOwner desired = owner_;
    const double gpu_busy = static_cast<double>(input.gpu_busy_ns);
    const double guest_busy = static_cast<double>(input.guest_busy_ns);
    if (gpu_busy > guest_busy * config_.switch_margin_ratio) {
      desired = PrimeOwner::kGpuCommandProcessor;
    } else if (guest_busy > gpu_busy * config_.switch_margin_ratio) {
      desired = PrimeOwner::kGuestMainThread;
    } else if (desired == PrimeOwner::kNone) {
      desired = (input.gpu_busy_ns > input.guest_busy_ns)
                    ? PrimeOwner::kGpuCommandProcessor
                    : PrimeOwner::kGuestMainThread;
    }

    if (owner_ == PrimeOwner::kNone) {
      owner_ = desired;
      candidate_ = desired;
      candidate_streak_ = 0;
      decision.changed = true;
    } else if (full_speed_locked) {
      // Lock the current owner at full speed (>= 97% target FPS).
      candidate_ = owner_;
      candidate_streak_ = 0;
    } else if (desired == owner_) {
      candidate_ = owner_;
      candidate_streak_ = 0;
    } else {
      if (candidate_ == desired) {
        ++candidate_streak_;
      } else {
        candidate_ = desired;
        candidate_streak_ = 1;
      }
      if (candidate_streak_ >= hysteresis) {
        owner_ = desired;
        candidate_ = desired;
        candidate_streak_ = 0;
        decision.changed = true;
      }
    }

    decision.owner = owner_;
    decision.candidate_streak = candidate_streak_;
    ComputeMasks(topology, owner_, &decision.gpu_affinity_mask,
                 &decision.guest_main_affinity_mask);
    return decision;
  }

 private:
  PrimeArbiterConfig config_;
  PrimeOwner owner_ = PrimeOwner::kNone;
  PrimeOwner candidate_ = PrimeOwner::kNone;
  uint32_t candidate_streak_ = 0;
};

namespace detail {
inline std::atomic<uint64_t> g_published_gpu_affinity_mask{0};
inline std::atomic<uint64_t> g_published_guest_main_affinity_mask{0};
inline std::atomic<uint8_t> g_published_prime_owner{
    static_cast<uint8_t>(PrimeOwner::kNone)};
inline std::atomic<uint64_t> g_latest_host_frametime_ns{0};
}  // namespace detail

inline void PublishPrimeAffinityMasks(uint64_t gpu_mask,
                                      uint64_t guest_main_mask,
                                      PrimeOwner owner) noexcept {
  detail::g_published_gpu_affinity_mask.store(gpu_mask,
                                              std::memory_order_release);
  detail::g_published_guest_main_affinity_mask.store(guest_main_mask,
                                                     std::memory_order_release);
  detail::g_published_prime_owner.store(static_cast<uint8_t>(owner),
                                        std::memory_order_release);
}

inline uint64_t GetPublishedGpuAffinityMask() noexcept {
  return detail::g_published_gpu_affinity_mask.load(std::memory_order_acquire);
}

inline uint64_t GetPublishedGuestMainAffinityMask() noexcept {
  return detail::g_published_guest_main_affinity_mask.load(
      std::memory_order_acquire);
}

inline PrimeOwner GetPublishedPrimeOwner() noexcept {
  return static_cast<PrimeOwner>(
      detail::g_published_prime_owner.load(std::memory_order_acquire));
}

inline void PublishLatestHostFrameTimeNs(uint64_t frametime_ns) noexcept {
  detail::g_latest_host_frametime_ns.store(frametime_ns,
                                           std::memory_order_release);
}

inline uint64_t GetLatestHostFrameTimeNs() noexcept {
  return detail::g_latest_host_frametime_ns.load(std::memory_order_acquire);
}

}  // namespace xe

#endif  // XENIA_BASE_PRIME_CORE_ARBITER_H_
