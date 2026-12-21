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

namespace xe {
namespace gpu {

inline constexpr uint32_t kMaxThrottleSleepSliceMs = 2;

// GPU register dword indices (addr & 0xFFFF) / 4.
inline constexpr uint32_t kRegRbbmPerfCounter0Select = 0x0395u;
inline constexpr uint32_t kRegRbbmPerfCounter1Select = 0x0396u;
inline constexpr uint32_t kRegRbbmPerfCounter0Low = 0x0397u;
inline constexpr uint32_t kRegRbbmPerfCounter0Hi = 0x0398u;
inline constexpr uint32_t kRegRbbmPerfCounter1Low = 0x0399u;
inline constexpr uint32_t kRegRbbmPerfCounter1Hi = 0x039Au;

inline constexpr uint32_t kRegD1GrphPrimarySurfaceAddress = 0x1844u;
inline constexpr uint32_t kRegD1GrphUpdate = 0x1851u;
inline constexpr uint32_t kRegD1GrphFlipControl = 0x1852u;
inline constexpr uint32_t kRegDcLutAutofill = 0x1928u;

inline constexpr uint32_t kD1GrphUpdatePendingBit = 0x00000001u;
inline constexpr uint32_t kDcLutAutofillStartBit = 0x00000001u;
inline constexpr uint32_t kDcLutAutofillDoneBit = 0x00000002u;

inline constexpr uint64_t kXenosGpuClockHz = 500000000ull;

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
//   to keep guest at 60 Hz when limit < 60), instead of firing at 1000 Hz.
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
  return ComputeEffectiveThrottleHz(framerate_limit, smart_30fps_lock);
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

// Models RBBM_PERFCOUNTER0/1 500 MHz GPU clock counting (0fc6e0b68).
struct RbbmPerfCounterState {
  uint32_t select[2] = {0, 0};
  uint64_t anchor_ticks[2] = {0, 0};
  uint64_t base_cycles[2] = {0, 0};
  bool initialized = false;

  void EnsureInitialized(uint64_t now_ticks) noexcept {
    if (!initialized) {
      anchor_ticks[0] = now_ticks;
      anchor_ticks[1] = now_ticks;
      initialized = true;
    }
  }

  void Reset(uint64_t now_ticks = 0) noexcept {
    select[0] = 0;
    select[1] = 0;
    base_cycles[0] = 0;
    base_cycles[1] = 0;
    anchor_ticks[0] = now_ticks;
    anchor_ticks[1] = now_ticks;
    initialized = (now_ticks != 0);
  }

  void WriteSelect(size_t index, uint32_t value, uint64_t now_ticks) noexcept {
    if (index >= 2) return;
    EnsureInitialized(now_ticks);
    select[index] = value;
    base_cycles[index] = 0;
    anchor_ticks[index] = now_ticks;
  }

  void WriteLow(size_t index, uint32_t value, uint64_t now_ticks) noexcept {
    if (index >= 2) return;
    EnsureInitialized(now_ticks);
    base_cycles[index] =
        (base_cycles[index] & ~UINT64_C(0xFFFFFFFF)) | value;
    anchor_ticks[index] = now_ticks;
  }

  void WriteHi(size_t index, uint32_t value, uint64_t now_ticks) noexcept {
    if (index >= 2) return;
    EnsureInitialized(now_ticks);
    base_cycles[index] = (base_cycles[index] & UINT64_C(0xFFFFFFFF)) |
                         (static_cast<uint64_t>(value) << 32);
    anchor_ticks[index] = now_ticks;
  }

  uint64_t SampleCycles(size_t index, uint64_t now_ticks,
                        uint64_t tick_freq) const noexcept {
    if (index >= 2) return 0;
    if (!initialized || tick_freq == 0 || now_ticks <= anchor_ticks[index]) {
      return base_cycles[index];
    }
    const uint64_t elapsed_ticks = now_ticks - anchor_ticks[index];
    const uint64_t secs = elapsed_ticks / tick_freq;
    const uint64_t rem = elapsed_ticks % tick_freq;
    uint64_t rem_cycles = 0;
    if (rem <= (UINT64_MAX / kXenosGpuClockHz)) {
      rem_cycles = (rem * kXenosGpuClockHz) / tick_freq;
    } else {
      rem_cycles = static_cast<uint64_t>(
          (static_cast<long double>(rem) *
           static_cast<long double>(kXenosGpuClockHz)) /
          static_cast<long double>(tick_freq));
    }
    return base_cycles[index] + secs * kXenosGpuClockHz + rem_cycles;
  }

  uint32_t ReadLow(size_t index, uint64_t now_ticks,
                   uint64_t tick_freq) const noexcept {
    return static_cast<uint32_t>(
        SampleCycles(index, now_ticks, tick_freq) & UINT64_C(0xFFFFFFFF));
  }

  uint32_t ReadHi(size_t index, uint64_t now_ticks,
                  uint64_t tick_freq) const noexcept {
    return static_cast<uint32_t>(
        (SampleCycles(index, now_ticks, tick_freq) >> 32) &
        UINT64_C(0xFFFFFFFF));
  }

  static constexpr bool IsPerfCounterReg(uint32_t reg_index) noexcept {
    return reg_index >= kRegRbbmPerfCounter0Select &&
           reg_index <= kRegRbbmPerfCounter1Hi;
  }
};

// Pure helper for DC_LUT_AUTOFILL and D1GRPH_UPDATE/D1GRPH_FLIP_CONTROL
// status bits (47fcd118e).
constexpr uint32_t ApplyDcLutAutofillWrite(uint32_t value) noexcept {
  if ((value & kDcLutAutofillStartBit) != 0) {
    return (value & ~kDcLutAutofillStartBit) | kDcLutAutofillDoneBit;
  }
  return value;
}

constexpr uint32_t ClearD1GrphUpdatePending(uint32_t value) noexcept {
  return value & ~kD1GrphUpdatePendingBit;
}

}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_PRESENTATION_THROTTLE_H_
