/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_CLOCK_H_
#define XENIA_BASE_CLOCK_H_

#include <atomic>
#include <cstdint>
#include <thread>

namespace xe {

// Atomic refcounted hold counter for guest time progression.
// Supports nested holds (e.g. Emulator::Pause() overlapping with synchronous
// Vulkan pipeline compilation waits) without ever resuming while an outer hold
// is active, and guards against underflow on redundant releases (e.g.
// Emulator::Shutdown() calling HoldGuestTime(false) when already unheld).
class GuestTimeHoldRefCounter {
 public:
  // Increments the hold count. Returns true only on the 0 -> 1 transition
  // (when guest time actually freezes).
  bool Acquire() {
    if (count_.fetch_add(1, std::memory_order_acq_rel) == 0) {
      hold_epoch_.fetch_add(1, std::memory_order_release);
      return true;
    }
    return false;
  }

  // Decrements the hold count if > 0. Returns true only on the 1 -> 0
  // transition (when guest time actually resumes). Never underflows below 0.
  bool Release() {
    int32_t current = count_.load(std::memory_order_acquire);
    while (current > 0) {
      if (count_.compare_exchange_weak(current, current - 1,
                                       std::memory_order_acq_rel,
                                       std::memory_order_acquire)) {
        return current == 1;
      }
    }
    return false;
  }

  int32_t count() const { return count_.load(std::memory_order_acquire); }
  bool is_held() const { return count_.load(std::memory_order_acquire) > 0; }
  uint64_t hold_epoch() const {
    return hold_epoch_.load(std::memory_order_acquire);
  }

 private:
  std::atomic<int32_t> count_{0};
  std::atomic<uint64_t> hold_epoch_{0};
};

// Overflow-safe floor((value * num) / den) with saturation to UINT64_MAX.
// Prevents 64-bit multiplication wrap when scaling CLOCK_MONOTONIC nanoseconds
// or ARM64 CNTVCT_EL0 ticks by guest tick ratios / FILETIME ratios.
inline uint64_t ClockMulDiv64(uint64_t value, uint64_t num, uint64_t den) {
  if (den == 0u) {
    return 0u;
  }
  if (num == den) {
    return value;
  }
#if defined(__SIZEOF_INT128__)
  // One hardware division when the product fits in 64 bits, rather than the
  // library's 128-bit one.
  uint64_t prod64;
  if (!__builtin_mul_overflow(value, num, &prod64)) {
    return prod64 / den;
  }
  const unsigned __int128 prod = static_cast<unsigned __int128>(value) *
                                 static_cast<unsigned __int128>(num);
  const unsigned __int128 quot = prod / static_cast<unsigned __int128>(den);
  return quot > UINT64_MAX ? UINT64_MAX : static_cast<uint64_t>(quot);
#else
  const uint64_t a_lo = value & 0xFFFFFFFFull;
  const uint64_t a_hi = value >> 32;
  const uint64_t b_lo = num & 0xFFFFFFFFull;
  const uint64_t b_hi = num >> 32;
  const uint64_t p0 = a_lo * b_lo;
  const uint64_t p1 = a_lo * b_hi;
  const uint64_t p2 = a_hi * b_lo;
  const uint64_t p3 = a_hi * b_hi;
  const uint64_t mid =
      (p0 >> 32) + (p1 & 0xFFFFFFFFull) + (p2 & 0xFFFFFFFFull);
  const uint64_t hi = p3 + (p1 >> 32) + (p2 >> 32) + (mid >> 32);
  const uint64_t lo = (mid << 32) | (p0 & 0xFFFFFFFFull);
  if (hi >= den) {
    return UINT64_MAX;
  }
  uint64_t rem = hi;
  uint64_t quot = 0;
  for (int i = 63; i >= 0; --i) {
    const uint64_t top_bit = rem >> 63;
    rem = (rem << 1) | ((lo >> i) & 1ull);
    if (top_bit || rem >= den) {
      rem -= den;
      quot |= (uint64_t(1) << i);
    }
  }
  return quot;
#endif
}

// Guest tick count as a line over the host tick count, which every guest thread
// reads without a lock:
//
//   guest = anchor.guest + (host - anchor.host) * numerator / denominator
//
// Only a change of the line itself (rate, hold, restored state) moves the
// anchor. Advancing it at every read would drop the remainder of every
// conversion, which slows the guest clock down as reads get more frequent, and
// would count an interval twice when a thread is preempted between sampling the
// host clock and storing its sample.
class GuestTickLine {
 public:
  struct Anchor {
    uint64_t host = 0;
    uint64_t guest = 0;
    uint64_t numerator = 1;
    uint64_t denominator = 1;
    bool held = false;

    uint64_t GuestTicksAt(uint64_t host_now) const {
      // A sample older than the anchor comes from a read that raced with its
      // change, or from another clock source.
      if (held || host_now <= host) {
        return guest;
      }
      return guest + ClockMulDiv64(host_now - host, numerator, denominator);
    }

    void MoveTo(uint64_t host_now) {
      guest = GuestTicksAt(host_now);
      host = host_now;
    }
  };

  explicit GuestTickLine(const Anchor& anchor) { StoreFields(anchor); }

  // The host clock must be sampled before this call. With a sample taken after
  // it, a thread could compute a time past the one another thread has held the
  // clock at in between, and then see it go back.
  Anchor Load() const {
    while (true) {
      const uint32_t sequence = sequence_.load(std::memory_order_acquire);
      if (!(sequence & 1)) {
        const Anchor anchor = LoadFields();
        std::atomic_thread_fence(std::memory_order_acquire);
        if (sequence_.load(std::memory_order_relaxed) == sequence) {
          return anchor;
        }
      }
      std::this_thread::yield();
    }
  }

  // Exclusive access to the anchor, published at destruction. The caller
  // serializes writers, and samples the host clock while this is alive: readers
  // wait by then, so none computes a later time from the previous anchor.
  class Writer {
   public:
    explicit Writer(GuestTickLine& line)
        : anchor(line.LoadFields()), line_(line) {
      line_.sequence_.fetch_add(1, std::memory_order_relaxed);
      std::atomic_thread_fence(std::memory_order_seq_cst);
    }
    ~Writer() {
      line_.StoreFields(anchor);
      line_.sequence_.fetch_add(1, std::memory_order_release);
    }
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    Anchor anchor;

   private:
    GuestTickLine& line_;
  };

 private:
  Anchor LoadFields() const {
    Anchor anchor;
    anchor.host = host_.load(std::memory_order_relaxed);
    anchor.guest = guest_.load(std::memory_order_relaxed);
    anchor.numerator = numerator_.load(std::memory_order_relaxed);
    anchor.denominator = denominator_.load(std::memory_order_relaxed);
    anchor.held = held_.load(std::memory_order_relaxed);
    return anchor;
  }

  void StoreFields(const Anchor& anchor) {
    host_.store(anchor.host, std::memory_order_relaxed);
    guest_.store(anchor.guest, std::memory_order_relaxed);
    numerator_.store(anchor.numerator, std::memory_order_relaxed);
    denominator_.store(anchor.denominator, std::memory_order_relaxed);
    held_.store(anchor.held, std::memory_order_relaxed);
  }

  // On a cache line of its own: written a few times a session, read by every
  // core on every guest time base read.
  alignas(64) std::atomic<uint32_t> sequence_{0};
  std::atomic<bool> held_{false};
  std::atomic<uint64_t> host_{0};
  std::atomic<uint64_t> guest_{0};
  std::atomic<uint64_t> numerator_{1};
  std::atomic<uint64_t> denominator_{1};
};

// Tracks active-guest wait slices for infinite host-wait deadlock tripwires
// (XObject::Wait / XObject::WaitMultiple). Suppresses false-positive deadlock
// warnings whenever guest time was held (emulator paused for XSAV, cooldown,
// or pipeline compilation) at the start, end, or any point during the slice.
class HostWaitTripwireTracker {
 public:
  struct SliceStart {
    bool held = false;
    uint64_t hold_epoch = 0;
  };

  explicit HostWaitTripwireTracker(int slice_seconds = 30)
      : slice_seconds_(slice_seconds > 0 ? slice_seconds : 30) {}

  SliceStart BeginSlice(bool is_held, uint64_t hold_epoch) const {
    return SliceStart{is_held, hold_epoch};
  }

  bool OnSliceTimeout(const SliceStart& start, bool is_held_now,
                      uint64_t hold_epoch_now) {
    if (start.held || is_held_now || hold_epoch_now != start.hold_epoch) {
      waited_seconds_ = 0;
      return false;
    }
    waited_seconds_ += slice_seconds_;
    return true;
  }

  int waited_seconds() const { return waited_seconds_; }

 private:
  int slice_seconds_ = 30;
  int waited_seconds_ = 0;
};

}  // namespace xe

#if !defined(XENIA_BASE_CLOCK_PURE_LOGIC_ONLY)

#include <chrono>
#include <utility>

#include "xenia/base/cvar.h"
#include "xenia/base/platform.h"

#if XE_ARCH_AMD64 || XE_ARCH_ARM64
#define XE_CLOCK_RAW_AVAILABLE 1
#endif

DECLARE_bool(clock_no_scaling);
DECLARE_bool(clock_source_raw);

namespace xe {

// chrono APIs in xenia/base/chrono.h are preferred

class Clock {
 public:
  // Host ticks-per-second. Generally QueryHostTickFrequency should be used.
  // Either from platform suplied time source or from hardware directly.
  static uint64_t host_tick_frequency_platform();
#if XE_CLOCK_RAW_AVAILABLE
  XE_NOINLINE
  static uint64_t host_tick_frequency_raw();
#endif
  // Host tick count. Generally QueryHostTickCount() should be used.
  static uint64_t host_tick_count_platform();
#if XE_CLOCK_RAW_AVAILABLE
  // chrispy: the way msvc was ordering the branches was causing rdtsc to be
  // speculatively executed each time the branch history was lost
  XE_NOINLINE
  static uint64_t host_tick_count_raw();
#endif

  // Queries the host tick frequency.
  static uint64_t QueryHostTickFrequency();
  // Queries the current host tick count.
  static uint64_t QueryHostTickCount();
  // Host time, in FILETIME format.
  static uint64_t QueryHostSystemTime();
  // Queries the milliseconds since the host began.
  static uint64_t QueryHostUptimeMillis();

  static uint64_t QueryHostInterruptTime();

  // Guest time scalar.
  static double guest_time_scalar();
  // Sets the guest time scalar, adjusting tick and wall clock speed.
  // Ex: 1x=normal, 2x=double speed, 1/2x=half speed.
  static void set_guest_time_scalar(double scalar);
  // Get the tick ration between host and guest including time scaling if set.
  static std::pair<uint64_t, uint64_t> guest_tick_ratio();
  // Guest ticks-per-second.
  static uint64_t guest_tick_frequency();
  // Sets the guest ticks-per-second.
  static void set_guest_tick_frequency(uint64_t frequency);

  // Queries the current guest tick count, accounting for frequency adjustment
  // and scaling.
  static uint64_t QueryGuestTickCount();

#if XE_ARCH_AMD64
  // The count as of the last QueryGuestTickCount by any thread, which x64 code
  // compiled with --inline_loadclock reads instead of calling it.
  static uint64_t* GetGuestTickCountPointer();
#endif
  // Queries the guest time, in FILETIME format, accounting for scaling.
  static uint64_t QueryGuestSystemTime();
  // Queries the milliseconds since the guest began, accounting for scaling.
  static uint32_t QueryGuestUptimeMillis();

  static uint64_t QueryGuestInterruptTime();

  // Sets the system time of the guest.
  static void SetGuestSystemTime(uint64_t system_time);

  // Freezes or resumes guest tick/system time progression via an atomic
  // reference count so nested holds (pause + pipeline compilation waits) never
  // unpause the emulator prematurely.
  static void HoldGuestTime(bool hold);
  static int32_t GuestTimeHoldCount();
  static bool is_guest_time_held();
  static uint64_t GuestTimeHoldEpoch();

  class ScopedGuestTimeHold {
   public:
    explicit ScopedGuestTimeHold(bool active = true) : active_(active) {
      if (active_) {
        Clock::HoldGuestTime(true);
      }
    }
    ~ScopedGuestTimeHold() {
      if (active_) {
        Clock::HoldGuestTime(false);
      }
    }
    ScopedGuestTimeHold(const ScopedGuestTimeHold&) = delete;
    ScopedGuestTimeHold& operator=(const ScopedGuestTimeHold&) = delete;

   private:
    bool active_;
  };

  // Scales a time duration in milliseconds, from guest time.
  static uint32_t ScaleGuestDurationMillis(uint32_t guest_ms);
  // Scales a time duration in 100ns ticks like FILETIME, from guest time.
  static int64_t ScaleGuestDurationFileTime(int64_t guest_file_time);
  // Scales a time duration represented as a timeval, from guest time.
  static void ScaleGuestDurationTimeval(int32_t* tv_sec, int32_t* tv_usec);

  struct SavedState {
    double time_scalar = 1.0;
    uint64_t tick_frequency = 50000000;
    uint64_t system_time_base = 0;
    uint64_t guest_tick_count = 0;
  };
  static SavedState SaveState();
  static void RestoreState(const SavedState& state);
};

}  // namespace xe

#endif  // !defined(XENIA_BASE_CLOCK_PURE_LOGIC_ONLY)

#endif  // XENIA_BASE_CLOCK_H_
