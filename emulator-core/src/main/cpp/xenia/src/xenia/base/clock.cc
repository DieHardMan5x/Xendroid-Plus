/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2019 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/base/clock.h"

#include <mutex>

#include "xenia/base/assert.h"
#include "xenia/base/math.h"
#include "xenia/base/mutex.h"

#if defined(_WIN32)

#include "xenia/base/platform_win.h"

#endif

DEFINE_bool(clock_no_scaling, false,
            "Disable scaling code. Time management and locking is bypassed. "
            "Guest system time is directly pulled from host.",
            "CPU");
DEFINE_bool(clock_source_raw, false,
            "On x64, Use the RDTSC instruction as the time source. Requires "
            "invariant TSC. "
            "On a64, Use the CNTVCT_EL0 register as the time source",
            "CPU");

namespace xe {

// Time scalar applied to all time operations.
double guest_time_scalar_ = 1.0;
// Tick frequency of guest.
uint64_t guest_tick_frequency_ = Clock::host_tick_frequency_platform();
// Base FILETIME of the guest system from app start.
uint64_t guest_system_time_base_ = Clock::QueryHostSystemTime();
// Guest ticks over host ticks. Its rate is the combined time and frequency ratio
// between host and guest, computed by ComputeGuestTickRatio.
static GuestTickLine guest_tick_line_(
    GuestTickLine::Anchor{Clock::QueryHostTickCount()});
// Refcounted hold state: guest time progression is frozen whenever count > 0.
GuestTimeHoldRefCounter guest_time_hold_counter_;
uint64_t held_host_system_time_ = 0;
#if XE_ARCH_AMD64
// The count as of the last read by any thread, for GetGuestTickCountPointer.
static std::atomic<uint64_t> published_guest_tick_count_{0};
#endif

using tick_mutex_type = std::mutex;

// Serializes the changes of guest_tick_line_ and of the values above. Reading
// the guest tick count does not take it.
static tick_mutex_type tick_mutex_;

static std::pair<uint64_t, uint64_t> ComputeGuestTickRatio(
    uint64_t guest_freq, double time_scalar) {
  auto frac = std::make_pair(guest_freq, Clock::QueryHostTickFrequency());
  if (time_scalar > 1.0) {
    frac.first *= static_cast<uint64_t>(time_scalar * 10.0);
    frac.second *= 10;
  } else {
    frac.first *= 10;
    frac.second *= static_cast<uint64_t>(10.0 / time_scalar);
  }
  reduce_fraction(frac);
  return frac;
}

static void SetGuestTickRate(uint64_t frequency, double time_scalar) {
  const auto ratio = ComputeGuestTickRatio(frequency, time_scalar);
  std::lock_guard<tick_mutex_type> lock(tick_mutex_);
  GuestTickLine::Writer line(guest_tick_line_);
  line.anchor.MoveTo(Clock::QueryHostTickCount());
  if (frequency != guest_tick_frequency_) {
    // The count so far is in ticks of the previous frequency.
    line.anchor.guest =
        ClockMulDiv64(line.anchor.guest, frequency, guest_tick_frequency_);
  }
  line.anchor.numerator = ratio.first;
  line.anchor.denominator = ratio.second;
  guest_tick_frequency_ = frequency;
  guest_time_scalar_ = time_scalar;
}

static uint64_t CurrentGuestTickCount() {
  // Before the anchor is loaded, see GuestTickLine::Load.
  const uint64_t host_tick_count = Clock::QueryHostTickCount();
  const GuestTickLine::Anchor anchor = guest_tick_line_.Load();
  if (cvars::clock_no_scaling) {
    return ClockMulDiv64(anchor.held ? anchor.host : host_tick_count,
                         anchor.numerator, anchor.denominator);
  }
  return anchor.GuestTicksAt(host_tick_count);
}

// Offset of the current guest system file time relative to the guest base time.
inline uint64_t QueryGuestSystemTimeOffset() {
  if (cvars::clock_no_scaling) {
    std::lock_guard<tick_mutex_type> lock(tick_mutex_);
    const uint64_t sys_time = guest_time_hold_counter_.is_held()
                                  ? held_host_system_time_
                                  : Clock::QueryHostSystemTime();
    return sys_time - guest_system_time_base_;
  }

  auto guest_tick_count = CurrentGuestTickCount();

  uint64_t numerator = 10000000;  // 100ns/10MHz resolution
  uint64_t denominator = guest_tick_frequency_;
  reduce_fraction(numerator, denominator);

  return ClockMulDiv64(guest_tick_count, numerator, denominator);
}
uint64_t Clock::QueryHostTickFrequency() {
#if XE_CLOCK_RAW_AVAILABLE
  if (cvars::clock_source_raw) {
    return host_tick_frequency_raw();
  }
#endif
  return host_tick_frequency_platform();
}
uint64_t Clock::QueryHostTickCount() {
#if XE_CLOCK_RAW_AVAILABLE
  if (cvars::clock_source_raw) {
    return host_tick_count_raw();
  }
#endif
  return host_tick_count_platform();
}

double Clock::guest_time_scalar() { return guest_time_scalar_; }

void Clock::set_guest_time_scalar(double scalar) {
  if (cvars::clock_no_scaling) {
    return;
  }

  SetGuestTickRate(guest_tick_frequency_, scalar);
}

std::pair<uint64_t, uint64_t> Clock::guest_tick_ratio() {
  const GuestTickLine::Anchor anchor = guest_tick_line_.Load();
  return {anchor.numerator, anchor.denominator};
}

uint64_t Clock::guest_tick_frequency() { return guest_tick_frequency_; }

void Clock::set_guest_tick_frequency(uint64_t frequency) {
  SetGuestTickRate(frequency, guest_time_scalar_);
}

uint64_t Clock::QueryGuestTickCount() {
  const uint64_t guest_tick_count = CurrentGuestTickCount();
#if XE_ARCH_AMD64
  published_guest_tick_count_.store(guest_tick_count,
                                    std::memory_order_relaxed);
#endif
  return guest_tick_count;
}

#if XE_ARCH_AMD64
uint64_t* Clock::GetGuestTickCountPointer() {
  static_assert(sizeof(published_guest_tick_count_) == sizeof(uint64_t));
  return reinterpret_cast<uint64_t*>(&published_guest_tick_count_);
}
#endif

uint64_t Clock::QueryGuestSystemTime() {
  if (cvars::clock_no_scaling) {
    std::lock_guard<tick_mutex_type> lock(tick_mutex_);
    return guest_time_hold_counter_.is_held() ? held_host_system_time_
                                              : Clock::QueryHostSystemTime();
  }

  auto guest_system_time_offset = QueryGuestSystemTimeOffset();
  return guest_system_time_base_ + guest_system_time_offset;
}

uint64_t Clock::QueryGuestInterruptTime() {
  return Clock::QueryHostInterruptTime();
}

uint32_t Clock::QueryGuestUptimeMillis() {
  return static_cast<uint32_t>(
      std::min<uint64_t>(QueryGuestSystemTimeOffset() / 10000,
                         std::numeric_limits<uint32_t>::max()));
}

void Clock::SetGuestSystemTime(uint64_t system_time) {
  if (cvars::clock_no_scaling) {
    // Time is fixed to host time.
    return;
  }

  // Query the filetime offset to calculate a new base time.
  auto guest_system_time_offset = QueryGuestSystemTimeOffset();
  guest_system_time_base_ = system_time - guest_system_time_offset;
}

void Clock::HoldGuestTime(bool hold) {
  const uint64_t host_system_time = Clock::QueryHostSystemTime();
  std::lock_guard<tick_mutex_type> lock(tick_mutex_);
  if (hold ? !guest_time_hold_counter_.Acquire()
           : !guest_time_hold_counter_.Release()) {
    return;
  }
  {
    GuestTickLine::Writer line(guest_tick_line_);
    line.anchor.MoveTo(Clock::QueryHostTickCount());
    line.anchor.held = hold;
  }
  if (cvars::clock_no_scaling) {
    if (hold) {
      held_host_system_time_ = host_system_time;
    } else if (host_system_time > held_host_system_time_) {
      guest_system_time_base_ += host_system_time - held_host_system_time_;
    }
  }
}

int32_t Clock::GuestTimeHoldCount() { return guest_time_hold_counter_.count(); }

bool Clock::is_guest_time_held() { return guest_time_hold_counter_.is_held(); }

uint64_t Clock::GuestTimeHoldEpoch() {
  return guest_time_hold_counter_.hold_epoch();
}

Clock::SavedState Clock::SaveState() {
  const uint64_t host_sys = Clock::QueryHostSystemTime();
  std::lock_guard<tick_mutex_type> lock(tick_mutex_);
  SavedState out;
  out.time_scalar = guest_time_scalar_;
  out.tick_frequency = guest_tick_frequency_;
  out.system_time_base = guest_system_time_base_;
  out.guest_tick_count = CurrentGuestTickCount();
  if (cvars::clock_no_scaling) {
    const uint64_t eff_sys =
        guest_time_hold_counter_.is_held() ? held_host_system_time_ : host_sys;
    uint64_t num = 10000000;
    uint64_t den = guest_tick_frequency_;
    reduce_fraction(num, den);
    const uint64_t sys_offset = ClockMulDiv64(out.guest_tick_count, num, den);
    out.system_time_base = eff_sys > sys_offset ? (eff_sys - sys_offset) : 0;
  }
  return out;
}

void Clock::RestoreState(const SavedState& state) {
  const uint64_t host_sys = Clock::QueryHostSystemTime();
  const double scalar = state.time_scalar > 0.0 ? state.time_scalar : 1.0;
  const uint64_t freq = state.tick_frequency ? state.tick_frequency : 50000000;
  const auto ratio = ComputeGuestTickRatio(freq, scalar);
  std::lock_guard<tick_mutex_type> lock(tick_mutex_);
  GuestTickLine::Writer line(guest_tick_line_);
  guest_time_scalar_ = scalar;
  guest_tick_frequency_ = freq;
  guest_system_time_base_ = state.system_time_base;
  held_host_system_time_ = host_sys;
  line.anchor.host = Clock::QueryHostTickCount();
  line.anchor.guest = state.guest_tick_count;
  line.anchor.numerator = ratio.first;
  line.anchor.denominator = ratio.second;
}

uint32_t Clock::ScaleGuestDurationMillis(uint32_t guest_ms) {
  if (cvars::clock_no_scaling) {
    return guest_ms;
  }

  constexpr uint64_t max = std::numeric_limits<uint32_t>::max();

  if (guest_ms >= max) {
    return max;
  } else if (!guest_ms) {
    return 0;
  }
  uint64_t scaled_ms = static_cast<uint64_t>(
      (static_cast<uint64_t>(guest_ms) * guest_time_scalar_));
  return static_cast<uint32_t>(std::min(scaled_ms, max));
}

int64_t Clock::ScaleGuestDurationFileTime(int64_t guest_file_time) {
  if (cvars::clock_no_scaling) {
    return static_cast<uint64_t>(guest_file_time);
  }

  if (!guest_file_time) {
    return 0;
  } else if (guest_file_time > 0) {
    // Absolute time.
    uint64_t guest_time = Clock::QueryGuestSystemTime();
    int64_t relative_time = guest_file_time - static_cast<int64_t>(guest_time);
    int64_t scaled_time =
        static_cast<int64_t>(relative_time * guest_time_scalar_);
    return static_cast<int64_t>(guest_time) + scaled_time;
  } else {
    // Relative time.
    uint64_t scaled_file_time = static_cast<uint64_t>(
        (static_cast<uint64_t>(guest_file_time) * guest_time_scalar_));
    // TODO(benvanik): check for overflow?
    return scaled_file_time;
  }
}

void Clock::ScaleGuestDurationTimeval(int32_t* tv_sec, int32_t* tv_usec) {
  if (cvars::clock_no_scaling) {
    return;
  }

  uint64_t scaled_sec = static_cast<uint64_t>(static_cast<uint64_t>(*tv_sec) *
                                              guest_time_scalar_);
  uint64_t scaled_usec = static_cast<uint64_t>(static_cast<uint64_t>(*tv_usec) *
                                               guest_time_scalar_);
  if (scaled_usec > std::numeric_limits<uint32_t>::max()) {
    uint64_t overflow_sec = scaled_usec / 1000000;
    scaled_usec -= overflow_sec * 1000000;
    scaled_sec += overflow_sec;
  }
  *tv_sec = int32_t(scaled_sec);
  *tv_usec = int32_t(scaled_usec);
}

}  // namespace xe
