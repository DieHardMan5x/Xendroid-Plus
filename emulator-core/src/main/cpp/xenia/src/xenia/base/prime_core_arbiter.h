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

#include <algorithm>
#include <bit>
#include <cstdint>

#include "xenia/base/cpu_topology.h"

namespace xe {

enum class PrimeOwner : uint8_t {
  kNone,
  // The GPU Commands thread.
  kGpuCommands,
  // The guest CPU threads.
  kGuestCpu,
};

struct PrimeArbiterInput {
  double target_fps = 60.0;
  double fps = 0.0;
  // CPU time the frame took on the GPU Commands thread (GpuBusyNs) and on the
  // busiest guest CPU thread.
  uint64_t gpu_busy_ns = 0;
  uint64_t guest_busy_ns = 0;
};

struct PrimeArbiterDecision {
  PrimeOwner owner = PrimeOwner::kNone;
  bool changed = false;
  bool full_speed_locked = false;
  uint32_t candidate_streak = 0;
  uint64_t gpu_affinity_mask = 0;
  uint64_t guest_affinity_mask = 0;
};

// On a CPU with a single Prime core, decides which side gets it, the GPU
// Commands thread or the guest CPU threads, by which has more work per frame.
// The other side is kept off it. Until there is a clear answer, nobody is.
class PrimeCoreArbiter {
 public:
  // Frames in a row a side must have more work for to get the core.
  static constexpr uint32_t kHysteresisFrames = 60;
  // How much more. The guest's CPU time includes its spin-waits for the GPU.
  static constexpr double kMargin = 1.08;
  // From this part of the target frame rate on, nothing changes.
  static constexpr double kFullSpeedRatio = 0.97;

  // Whether there is one Prime core to share, and a Big one for who doesn't get
  // it.
  static bool Applies(const HostCpuTopology& topology) {
    return std::popcount(topology.prime_mask & topology.allowed_mask) == 1 &&
           (topology.big_mask & topology.allowed_mask) != 0;
  }

  // The GPU Commands thread's work in a frame. Its CPU time includes polling for
  // the guest (wait_ns), and the rest of the frame includes blocking in the
  // driver, so the least of the two is the closest.
  static uint64_t GpuBusyNs(uint64_t cpu_ns, uint64_t frame_ns,
                            uint64_t wait_ns) {
    return std::min(cpu_ns, frame_ns - std::min(wait_ns, frame_ns));
  }

  static void ComputeMasks(const HostCpuTopology& topology, PrimeOwner owner,
                           uint64_t* out_gpu_mask, uint64_t* out_guest_mask) {
    uint64_t gpu_mask = topology.allowed_mask;
    uint64_t guest_mask = topology.allowed_mask;
    if (owner == PrimeOwner::kGpuCommands) {
      gpu_mask = topology.performance_mask();
      guest_mask &= ~topology.prime_mask;
    } else if (owner == PrimeOwner::kGuestCpu) {
      gpu_mask &= topology.big_mask;
    }
    *out_gpu_mask = gpu_mask;
    *out_guest_mask = guest_mask;
  }

  PrimeOwner owner() const { return owner_; }

  void Reset() { *this = PrimeCoreArbiter(); }

  PrimeArbiterDecision EvaluateFrame(const HostCpuTopology& topology,
                                     const PrimeArbiterInput& input) {
    PrimeArbiterDecision decision;
    decision.full_speed_locked =
        input.target_fps > 0.0 &&
        input.fps >= input.target_fps * kFullSpeedRatio;
    PrimeOwner candidate = owner_;
    if (!decision.full_speed_locked) {
      const double gpu_busy = double(input.gpu_busy_ns);
      const double guest_busy = double(input.guest_busy_ns);
      if (gpu_busy > guest_busy * kMargin) {
        candidate = PrimeOwner::kGpuCommands;
      } else if (guest_busy > gpu_busy * kMargin) {
        candidate = PrimeOwner::kGuestCpu;
      }
    }
    if (candidate == owner_) {
      candidate_streak_ = 0;
    } else {
      candidate_streak_ = candidate == candidate_ ? candidate_streak_ + 1 : 1;
      if (candidate_streak_ >= kHysteresisFrames) {
        owner_ = candidate;
        candidate_streak_ = 0;
        decision.changed = true;
      }
    }
    candidate_ = candidate;
    decision.owner = owner_;
    decision.candidate_streak = candidate_streak_;
    ComputeMasks(topology, owner_, &decision.gpu_affinity_mask,
                 &decision.guest_affinity_mask);
    return decision;
  }

 private:
  PrimeOwner owner_ = PrimeOwner::kNone;
  PrimeOwner candidate_ = PrimeOwner::kNone;
  uint32_t candidate_streak_ = 0;
};

}  // namespace xe

#endif  // XENIA_BASE_PRIME_CORE_ARBITER_H_
