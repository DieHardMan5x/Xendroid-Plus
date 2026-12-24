// v0.6.0 guest clock: xenia/base/clock.cc itself, over a host clock the test
// controls. Covers the time the guest used to lose at every read (the remainder
// of the host to guest conversion) and to gain when a thread was preempted
// between sampling the host clock and storing the sample, plus holds, rate
// changes, save states and lock-free reads from several threads.

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <thread>
#include <utility>
#include <vector>

#include "xenia/base/clock.h"

#define CLOCK_CHECK(condition)                                         \
  do {                                                                 \
    if (!(condition)) {                                                \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,     \
                   #condition);                                        \
      std::exit(1);                                                    \
    }                                                                  \
  } while (0)

namespace {

constexpr uint64_t kHostFrequency = 1000000000ull;
constexpr uint64_t kRawFrequency = 19200000ull;
constexpr uint64_t kGuestFrequency = 50000000ull;
constexpr uint64_t kSystemTime = 132000000000000000ull;

std::atomic<uint64_t> host_ticks{1000000};
std::atomic<uint64_t> raw_ticks{5000};
std::atomic<uint64_t> host_system_time{kSystemTime};
// Added to the host clock by every sample, for the test with threads.
std::atomic<uint64_t> ticks_per_sample{0};
// Runs between a sample of the host clock and its use: another thread getting
// the CPU there.
std::function<void()> on_sample;

uint64_t Sample(std::atomic<uint64_t>& clock) {
  const uint64_t step = ticks_per_sample.load(std::memory_order_relaxed);
  if (step) {
    return clock.fetch_add(step);
  }
  const uint64_t sample = clock.load();
  if (on_sample) {
    std::exchange(on_sample, nullptr)();
  }
  return sample;
}

}  // namespace

namespace xe {

uint64_t Clock::host_tick_frequency_platform() { return kHostFrequency; }
uint64_t Clock::host_tick_count_platform() { return Sample(host_ticks); }
uint64_t Clock::host_tick_frequency_raw() { return kRawFrequency; }
uint64_t Clock::host_tick_count_raw() { return Sample(raw_ticks); }
uint64_t Clock::QueryHostSystemTime() { return host_system_time.load(); }
uint64_t Clock::QueryHostUptimeMillis() { return host_ticks.load() / 1000000; }
uint64_t Clock::QueryHostInterruptTime() { return host_ticks.load() / 100; }

}  // namespace xe

using xe::Clock;

namespace {

void Boot(double time_scalar = 1.0) {
  Clock::set_guest_tick_frequency(kGuestFrequency);
  Clock::set_guest_time_scalar(time_scalar);
}

// What the elapsed host ticks are worth, give or take the guest tick a reading
// may be part way through.
bool IsElapsed(uint64_t guest, uint64_t host, uint64_t num, uint64_t den) {
  const uint64_t expected = xe::ClockMulDiv64(host, num, den);
  return guest >= expected - (expected ? 1 : 0) && guest <= expected + 1;
}

void TestReadsDoNotSlowTheClockDown() {
  Boot();
  for (const uint64_t step : {7ull, 50ull, 99ull, 105ull, 1000003ull}) {
    const uint64_t host_start = host_ticks;
    const uint64_t guest_start = Clock::QueryGuestTickCount();
    for (int i = 0; i < 200000; ++i) {
      host_ticks += step;
      Clock::QueryGuestTickCount();
    }
    CLOCK_CHECK(IsElapsed(Clock::QueryGuestTickCount() - guest_start,
                          host_ticks - host_start, 1, 20));
  }
}

void TestPreemptedReadDoesNotCountTwice() {
  Boot();
  const uint64_t host_start = host_ticks;
  const uint64_t guest_start = Clock::QueryGuestTickCount();
  for (int i = 0; i < 100; ++i) {
    uint64_t other_thread = 0;
    on_sample = [&other_thread] {
      host_ticks += 4000000;
      other_thread = Clock::QueryGuestTickCount();
    };
    const uint64_t preempted = Clock::QueryGuestTickCount();
    CLOCK_CHECK(preempted <= other_thread);
    CLOCK_CHECK(Clock::QueryGuestTickCount() == other_thread);
  }
  CLOCK_CHECK(IsElapsed(Clock::QueryGuestTickCount() - guest_start,
                        host_ticks - host_start, 1, 20));
}

void TestHold() {
  Boot();
  const uint64_t start = Clock::QueryGuestTickCount();
  host_ticks += 2000;
  Clock::HoldGuestTime(true);
  const uint64_t held = Clock::QueryGuestTickCount();
  CLOCK_CHECK(IsElapsed(held - start, 2000, 1, 20));
  host_ticks += 1000000;
  CLOCK_CHECK(Clock::QueryGuestTickCount() == held);
  // A nested hold (a pipeline compiled while paused) does not end the outer one.
  Clock::HoldGuestTime(true);
  Clock::HoldGuestTime(false);
  host_ticks += 1000000;
  CLOCK_CHECK(Clock::is_guest_time_held());
  CLOCK_CHECK(Clock::QueryGuestTickCount() == held);
  Clock::HoldGuestTime(false);
  CLOCK_CHECK(Clock::QueryGuestTickCount() == held);
  host_ticks += 4000;
  CLOCK_CHECK(IsElapsed(Clock::QueryGuestTickCount() - held, 4000, 1, 20));
  // A release too many changes nothing.
  Clock::HoldGuestTime(false);
  CLOCK_CHECK(Clock::GuestTimeHoldCount() == 0);
  CLOCK_CHECK(IsElapsed(Clock::QueryGuestTickCount() - held, 4000, 1, 20));
}

void TestRateChanges() {
  Boot();
  const uint64_t start = Clock::QueryGuestTickCount();
  // The time before a change of the scalar passed at the previous rate.
  host_ticks += 20000;
  Clock::set_guest_time_scalar(2.0);
  const uint64_t before_double = Clock::QueryGuestTickCount();
  CLOCK_CHECK(IsElapsed(before_double - start, 20000, 1, 20));
  host_ticks += 20000;
  CLOCK_CHECK(
      IsElapsed(Clock::QueryGuestTickCount() - before_double, 20000, 1, 10));
  Clock::set_guest_time_scalar(1.0);
  CLOCK_CHECK(Clock::guest_tick_ratio() == std::make_pair(1ull, 20ull) ||
              (Clock::guest_tick_ratio().first == 1 &&
               Clock::guest_tick_ratio().second == 20));

  // The guest's own time is kept when the unit it is counted in changes.
  host_ticks += 5000000000ull;
  const uint32_t uptime = Clock::QueryGuestUptimeMillis();
  Clock::set_guest_tick_frequency(25000000);
  CLOCK_CHECK(Clock::QueryGuestUptimeMillis() + 1 >= uptime &&
              Clock::QueryGuestUptimeMillis() <= uptime + 1);
  Clock::set_guest_tick_frequency(kGuestFrequency);
}

void TestSaveState() {
  Boot();
  host_ticks += 123456;
  Clock::HoldGuestTime(true);
  const Clock::SavedState saved = Clock::SaveState();
  CLOCK_CHECK(saved.guest_tick_count == Clock::QueryGuestTickCount());
  const uint64_t system_time = Clock::QueryGuestSystemTime();
  Clock::HoldGuestTime(false);
  host_ticks += 900000000;
  CLOCK_CHECK(Clock::QueryGuestTickCount() > saved.guest_tick_count);

  // Restored while paused, as the emulator does: time resumes with the hold.
  Clock::HoldGuestTime(true);
  Clock::RestoreState(saved);
  host_ticks += 70000;
  CLOCK_CHECK(Clock::QueryGuestTickCount() == saved.guest_tick_count);
  CLOCK_CHECK(Clock::QueryGuestSystemTime() == system_time);
  Clock::HoldGuestTime(false);
  host_ticks += 4000;
  CLOCK_CHECK(IsElapsed(Clock::QueryGuestTickCount() - saved.guest_tick_count,
                        4000, 1, 20));
}

void TestRawSource() {
  Boot();
  const uint64_t before = Clock::QueryGuestTickCount();
  cvars::clock_source_raw = true;
  // Its samples are far below the anchor's: the clock waits for the new rate
  // instead of wrapping around.
  CLOCK_CHECK(Clock::QueryGuestTickCount() == before);
  Boot();
  CLOCK_CHECK(Clock::QueryGuestTickCount() == before);
  const uint64_t raw_start = raw_ticks;
  for (int i = 0; i < 200000; ++i) {
    raw_ticks += 1 + i % 3;
    Clock::QueryGuestTickCount();
  }
  CLOCK_CHECK(IsElapsed(Clock::QueryGuestTickCount() - before,
                        raw_ticks - raw_start, 125, 48));
  cvars::clock_source_raw = false;
  Boot();
}

void TestNoScaling() {
  Boot();
  cvars::clock_no_scaling = true;
  CLOCK_CHECK(Clock::QueryGuestTickCount() == host_ticks / 20);
  Clock::HoldGuestTime(true);
  const uint64_t held = Clock::QueryGuestTickCount();
  const uint64_t held_system_time = Clock::QueryGuestSystemTime();
  host_ticks += 5000000;
  host_system_time += 50000;
  CLOCK_CHECK(Clock::QueryGuestTickCount() == held);
  CLOCK_CHECK(Clock::QueryGuestSystemTime() == held_system_time);
  const Clock::SavedState saved = Clock::SaveState();
  CLOCK_CHECK(saved.guest_tick_count == held);
  Clock::HoldGuestTime(false);
  CLOCK_CHECK(Clock::QueryGuestTickCount() == host_ticks / 20);
  cvars::clock_no_scaling = false;
}

void TestMulDivBoundary() {
#if defined(__SIZEOF_INT128__)
  uint64_t state = 0x9E3779B97F4A7C15ull;
  const auto next = [&state] {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
  };
  for (int i = 0; i < 200000; ++i) {
    // Products from well under 64 bits to well over them.
    const uint64_t value = next() >> (next() % 64);
    const uint64_t num = next() >> (next() % 64);
    const uint64_t den = (next() >> (next() % 64)) | 1;
    const unsigned __int128 wide = static_cast<unsigned __int128>(value) * num;
    const unsigned __int128 quotient = wide / den;
    CLOCK_CHECK(xe::ClockMulDiv64(value, num, den) ==
                (quotient > UINT64_MAX ? UINT64_MAX : uint64_t(quotient)));
  }
#endif
}

void TestThreadsNeverSeeTimeGoBack() {
  Boot();
  ticks_per_sample = 21;
  std::atomic<bool> stop{false};
  // The highest count any finished read has returned: a read started after it
  // must not return less, whichever thread it is on.
  std::atomic<uint64_t> highest{0};
  std::atomic<uint64_t> reads{0};
  std::vector<std::thread> readers;
  for (int i = 0; i < 4; ++i) {
    readers.emplace_back([&] {
      while (!stop.load(std::memory_order_relaxed)) {
        const uint64_t floor = highest.load();
        const uint64_t now = Clock::QueryGuestTickCount();
        CLOCK_CHECK(now >= floor);
        uint64_t current = highest.load();
        while (current < now && !highest.compare_exchange_weak(current, now)) {
        }
        reads.fetch_add(1, std::memory_order_relaxed);
      }
    });
  }
  for (int i = 0; i < 20000; ++i) {
    Clock::HoldGuestTime(true);
    const uint64_t held = Clock::QueryGuestTickCount();
    CLOCK_CHECK(Clock::QueryGuestTickCount() == held);
    Clock::HoldGuestTime(false);
    Clock::set_guest_time_scalar(i & 1 ? 1.0 : 2.0);
  }
  while (reads.load() < 100000) {
    std::this_thread::yield();
  }
  stop = true;
  for (std::thread& reader : readers) {
    reader.join();
  }
  ticks_per_sample = 0;
}

}  // namespace

int main() {
  TestReadsDoNotSlowTheClockDown();
  TestPreemptedReadDoesNotCountTwice();
  TestHold();
  TestRateChanges();
  TestSaveState();
  TestRawSource();
  TestNoScaling();
  TestMulDivBoundary();
  TestThreadsNeverSeeTimeGoBack();
  std::puts("v060_guest_clock_test: ok");
  return 0;
}
