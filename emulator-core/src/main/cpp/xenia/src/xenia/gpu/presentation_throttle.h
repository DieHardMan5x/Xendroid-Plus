/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_PRESENTATION_THROTTLE_H_
#define XENIA_GPU_PRESENTATION_THROTTLE_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace xe {
namespace gpu {

inline constexpr uint32_t kMaxThrottleSleepSliceMs = 2;

enum class ThrottleSliceAction : uint8_t {
  kDone = 0,
  kInterrupt = 1,
  kSleepSlice = 2,
  kSubMsYield = 3,
};

struct ThrottleSliceDecision {
  ThrottleSliceAction action = ThrottleSliceAction::kDone;
  uint64_t sleep_ns = 0;
  uint32_t sleep_ms = 0;
};

// Computes effective host swap throttle Hz from framerate_limit +
// smart_30fps_lock. Returns 0 when unlimited.
constexpr uint32_t ComputeEffectiveThrottleHz(
    uint32_t framerate_limit, bool smart_30fps_lock) noexcept {
  if (framerate_limit == 0) {
    return 0;
  }
  if (smart_30fps_lock && framerate_limit < 60) {
    return 60;
  }
  return framerate_limit;
}

// Computes effective guest VBlank Hz for GraphicsSystem (#244):
// - When guest_display_refresh_cap == true: keeps base_vblank_hz (50/60 Hz).
// - When guest_display_refresh_cap == false && framerate_limit > 0:
//   paces guest VBlank at effective throttle Hz (respecting smart_30fps_lock
//   to keep guest at 60 Hz when limit < 60), instead of firing at 1000 Hz, but
//   never below base_vblank_hz: titles count vblanks and wait for whole numbers
//   of them, so at 30 Hz one that waits for two would present 15 frames per
//   second. ThrottlePresentation alone enforces a lower limit.
// - When guest_display_refresh_cap == false && framerate_limit == 0:
//   returns 0 (unlimited 1 ms fallback).
constexpr uint32_t ComputeEffectiveVblankHz(uint32_t base_vblank_hz,
                                            bool refresh_cap_enabled,
                                            uint32_t framerate_limit,
                                            bool smart_30fps_lock) noexcept {
  if (refresh_cap_enabled) {
    return base_vblank_hz;
  }
  if (framerate_limit == 0) {
    return 0;
  }
  return std::max(base_vblank_hz, ComputeEffectiveThrottleHz(framerate_limit,
                                                             smart_30fps_lock));
}

// Plans a single interruptible wait slice (<= 2 ms) for ThrottlePresentation()
// (A7 / DC-DOA4) so pause, shutdown, and pending CP work are never starved by
// a monolithic 16-33 ms sleep.
inline ThrottleSliceDecision PlanThrottleWaitSlice(
    uint64_t now_ticks, uint64_t target_ticks, uint64_t tick_freq,
    bool worker_running, bool paused, bool yield_requested) noexcept {
  if (!worker_running || paused || yield_requested) {
    return {ThrottleSliceAction::kInterrupt, 0, 0};
  }
  if (now_ticks >= target_ticks || tick_freq == 0) {
    return {ThrottleSliceAction::kDone, 0, 0};
  }
  const uint64_t remaining_ticks = target_ticks - now_ticks;
  uint64_t remaining_ns = 0;
  if (remaining_ticks <= (UINT64_MAX / 1000000000ull)) {
    remaining_ns = (remaining_ticks * 1000000000ull) / tick_freq;
  } else {
    remaining_ns = static_cast<uint64_t>(
        (static_cast<long double>(remaining_ticks) * 1000000000.0L) /
        static_cast<long double>(tick_freq));
  }
  if (remaining_ns == 0) {
    return {ThrottleSliceAction::kDone, 0, 0};
  }
  constexpr uint64_t kMaxSliceNs =
      static_cast<uint64_t>(kMaxThrottleSleepSliceMs) * 1000000ull;
  if (remaining_ns >= 1000000ull) {
    const uint64_t slice_ns = std::min(remaining_ns, kMaxSliceNs);
    const uint32_t sleep_ms = static_cast<uint32_t>(slice_ns / 1000000ull);
    return {ThrottleSliceAction::kSleepSlice, slice_ns, sleep_ms};
  }
  return {ThrottleSliceAction::kSubMsYield, remaining_ns, 0};
}

// When the frame rate limit's wait for a PM4_XE_SWAP is taken (A7 / DC-DOA4).
// Not in the packet: the guest waits for the packets behind the swap and for
// their ring buffer space. The wait is owed until the burst is drained and its
// final read pointer published, or until the next swap if the same burst has
// one: nothing of that frame may be presented, or timed by the vblank probe,
// before the interval of the one before it is over.
class DeferredSwapThrottle {
 public:
  // The packet at this dword of the primary ring buffer is about to be
  // executed, so everything before it is done. A swap can't tell from the
  // command processor's reader: Direct3D only puts indirect buffers in the
  // ring, and inside one the reader is the indirect buffer's.
  void BeginPrimaryPacket(uint32_t read_index) noexcept {
    primary_read_index_ = read_index;
  }
  // Outside a drain (trace playback) a swap has no read pointer to publish.
  void EndPrimaryDrain() noexcept { primary_read_index_ = kNotDraining; }

  // Before anything a PM4_XE_SWAP does. publish(read_index) shows the guest the
  // ring buffer space already done with, so it doesn't also wait for that.
  template <typename Publish, typename Wait>
  void BeforeSwap(Publish&& publish, Wait&& wait) {
    if (!std::exchange(owed_, false)) {
      return;
    }
    if (primary_read_index_ != kNotDraining) {
      publish(primary_read_index_);
    }
    wait();
  }
  void AfterSwap() noexcept { owed_ = true; }
  // After the burst's final read pointer is published.
  template <typename Wait>
  void AfterDrain(Wait&& wait) {
    if (std::exchange(owed_, false)) {
      wait();
    }
  }
  // Nothing is owed for a frame presented before a pause or a restored state.
  void Reset() noexcept { owed_ = false; }

 private:
  static constexpr uint32_t kNotDraining = UINT32_MAX;
  uint32_t primary_read_index_ = kNotDraining;
  bool owed_ = false;
};

}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_PRESENTATION_THROTTLE_H_
