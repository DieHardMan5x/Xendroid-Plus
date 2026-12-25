// SPDX-License-Identifier: BSD-3-Clause
// Native C++20 unit & source-contract tests for Xendroid+ 0.6.0 C6 Part 2:
// PrimeCoreArbiter (who may use the only Prime core, the GPU Commands thread or
// the guest CPU threads) and SpinParkAutoTuner (spin_park_mode 3).

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <sched.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <atomic>
#include <thread>
#endif

#include "xenia/base/cpu_topology.h"
#include "xenia/base/host_frame_time.h"
#include "xenia/base/prime_core_arbiter.h"
#include "xenia/base/thread_cpu_time.h"
#include "xenia/cpu/backend/a64/spin_park_autotuner.h"

namespace {

namespace fs = std::filesystem;

#define V060_C6P2_CHECK(cond)                                                 \
  do {                                                                        \
    if (!(cond)) {                                                            \
      std::fprintf(stderr,                                                    \
                   "v060_spin_park_prime_arbiter_test failed (%s:%d): %s\n",  \
                   __FILE__, __LINE__, #cond);                                \
      std::abort();                                                           \
    }                                                                         \
  } while (false)

fs::path ResolveWorktreeRoot() {
  fs::path cur = fs::path(__FILE__).parent_path();
  for (int i = 0; i < 8; ++i) {
    if (fs::exists(cur / "emulator-core" / "src" / "main" / "cpp")) {
      return cur;
    }
    if (!cur.has_parent_path()) break;
    cur = cur.parent_path();
  }
  V060_C6P2_CHECK(false && "Could not locate worktree root");
  return {};
}

std::string ReadText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  V060_C6P2_CHECK(in.is_open());
  std::ostringstream ss;
  ss << in.rdbuf();
  std::string s = ss.str();
  s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
  return s;
}

bool Has(const std::string& text, const char* needle) {
  return text.find(needle) != std::string::npos;
}

xe::HostCpuTopology MakeTopology(uint64_t little, uint64_t big,
                                 uint64_t prime) {
  xe::HostCpuTopology topo;
  topo.total_cpus = 8;
  topo.allowed_mask = little | big | prime;
  topo.little_mask = little;
  topo.big_mask = big;
  topo.prime_mask = prime;
  return topo;
}

// 1+3+4: cpu0..3 Little, cpu4..6 Big, cpu7 Prime.
const xe::HostCpuTopology kTriCluster = MakeTopology(0x0F, 0x70, 0x80);

void TestPrimeCoreMasks() {
  using xe::PrimeCoreArbiter;
  using xe::PrimeOwner;
  uint64_t gpu_mask = 0;
  uint64_t guest_mask = 0;

  // The GPU Commands thread owns the Prime core: every guest CPU thread is kept
  // off it, but may still use the Little cores (there are six of them, mostly
  // idle, and three Big cores).
  PrimeCoreArbiter::ComputeMasks(kTriCluster, PrimeOwner::kGpuCommands,
                                 &gpu_mask, &guest_mask);
  V060_C6P2_CHECK(gpu_mask == 0xF0u);
  V060_C6P2_CHECK(guest_mask == 0x7Fu);

  // The guest owns it: the GPU Commands thread moves to the Big cores and the
  // guest CPU threads are free.
  PrimeCoreArbiter::ComputeMasks(kTriCluster, PrimeOwner::kGuestCpu, &gpu_mask,
                                 &guest_mask);
  V060_C6P2_CHECK(gpu_mask == 0x70u);
  V060_C6P2_CHECK(guest_mask == 0xFFu);

  // Nobody does: nothing is restricted.
  PrimeCoreArbiter::ComputeMasks(kTriCluster, PrimeOwner::kNone, &gpu_mask,
                                 &guest_mask);
  V060_C6P2_CHECK(gpu_mask == 0xFFu);
  V060_C6P2_CHECK(guest_mask == 0xFFu);

  // There is something to arbitrate only with exactly one Prime core: with two
  // (2+6), each side can have its own.
  V060_C6P2_CHECK(PrimeCoreArbiter::Applies(kTriCluster));
  V060_C6P2_CHECK(!PrimeCoreArbiter::Applies(MakeTopology(0x0F, 0xF0, 0)));
  V060_C6P2_CHECK(!PrimeCoreArbiter::Applies(MakeTopology(0, 0x3F, 0xC0)));
  V060_C6P2_CHECK(!PrimeCoreArbiter::Applies(MakeTopology(0, 0, 0x80)));
  V060_C6P2_CHECK(!PrimeCoreArbiter::Applies(xe::HostCpuTopology{}));
}

void TestPrimeCoreArbiterHysteresisAndFullSpeedLock() {
  using xe::PrimeOwner;
  xe::PrimeCoreArbiter arbiter;

  // One frame proves nothing: the core stays free for all until one side has
  // had more work for 60 of them.
  const xe::PrimeArbiterInput gpu_heavy{60.0, 42.0, 14'000'000, 6'000'000};
  for (uint32_t i = 1; i <= 59; ++i) {
    auto d = arbiter.EvaluateFrame(kTriCluster, gpu_heavy);
    V060_C6P2_CHECK(d.owner == PrimeOwner::kNone);
    V060_C6P2_CHECK(!d.changed);
    V060_C6P2_CHECK(d.candidate_streak == i);
    V060_C6P2_CHECK(d.gpu_affinity_mask == 0xFFu);
    V060_C6P2_CHECK(d.guest_affinity_mask == 0xFFu);
  }
  {
    auto d = arbiter.EvaluateFrame(kTriCluster, gpu_heavy);
    V060_C6P2_CHECK(d.owner == PrimeOwner::kGpuCommands);
    V060_C6P2_CHECK(d.changed);
    V060_C6P2_CHECK(!d.full_speed_locked);
    V060_C6P2_CHECK(d.gpu_affinity_mask == 0xF0u);
    V060_C6P2_CHECK(d.guest_affinity_mask == 0x7Fu);
  }

  // The same to take it from its owner, and one frame against it starts over.
  const xe::PrimeArbiterInput guest_heavy{60.0, 45.0, 5'000'000, 15'000'000};
  for (uint32_t i = 1; i <= 59; ++i) {
    auto d = arbiter.EvaluateFrame(kTriCluster, guest_heavy);
    V060_C6P2_CHECK(d.owner == PrimeOwner::kGpuCommands);
    V060_C6P2_CHECK(!d.changed);
    V060_C6P2_CHECK(d.candidate_streak == i);
  }
  V060_C6P2_CHECK(
      arbiter.EvaluateFrame(kTriCluster, gpu_heavy).candidate_streak == 0);
  for (uint32_t i = 1; i <= 59; ++i) {
    V060_C6P2_CHECK(
        !arbiter.EvaluateFrame(kTriCluster, guest_heavy).changed);
  }
  {
    auto d = arbiter.EvaluateFrame(kTriCluster, guest_heavy);
    V060_C6P2_CHECK(d.owner == PrimeOwner::kGuestCpu);
    V060_C6P2_CHECK(d.changed);
    V060_C6P2_CHECK(d.candidate_streak == 0);
    V060_C6P2_CHECK(d.gpu_affinity_mask == 0x70u);
    V060_C6P2_CHECK(d.guest_affinity_mask == 0xFFu);
  }

  // At 97% of the target or more the owner stays, whatever the load.
  for (uint32_t i = 0; i < 120; ++i) {
    xe::PrimeArbiterInput in{60.0, 58.5, 14'000'000, 2'000'000};
    auto d = arbiter.EvaluateFrame(kTriCluster, in);
    V060_C6P2_CHECK(d.full_speed_locked);
    V060_C6P2_CHECK(d.owner == PrimeOwner::kGuestCpu);
    V060_C6P2_CHECK(!d.changed);
    V060_C6P2_CHECK(d.candidate_streak == 0);
  }

  // Within the 8% margin no streak builds up.
  for (uint32_t i = 0; i < 40; ++i) {
    xe::PrimeArbiterInput in{60.0, 50.0, 10'400'000, 10'000'000};
    auto d = arbiter.EvaluateFrame(kTriCluster, in);
    V060_C6P2_CHECK(d.owner == PrimeOwner::kGuestCpu);
    V060_C6P2_CHECK(d.candidate_streak == 0);
  }
}

#if defined(__linux__)
void TestAffinityOfTheCallingThreadIsNotTheProcess() {
  // Threads are kept off cores and let back on them, by themselves too. One
  // that took its own mask for the process's could never go back.
  const uint64_t allowed = xe::QueryProcessAllowedCpuMask();
  V060_C6P2_CHECK(allowed != 0);
  std::thread([allowed] {
    cpu_set_t one;
    CPU_ZERO(&one);
    CPU_SET(__builtin_ctzll(allowed), &one);
    V060_C6P2_CHECK(sched_setaffinity(0, sizeof(one), &one) == 0);
    V060_C6P2_CHECK(xe::QueryProcessAllowedCpuMask() == allowed);
  }).join();
}

void TestThreadCpuTime() {
  std::atomic<uint32_t> tid{0};
  std::atomic<bool> burn{true};
  std::atomic<bool> stop{false};
  std::thread worker([&] {
    tid = static_cast<uint32_t>(syscall(SYS_gettid));
    while (burn) {
    }
    while (!stop) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  });
  while (!tid || xe::ThreadCpuTimeNs(tid) < 20'000'000) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  burn = false;
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  // Asleep, it uses next to none.
  const uint64_t before = xe::ThreadCpuTimeNs(tid);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  V060_C6P2_CHECK(xe::ThreadCpuTimeNs(tid) - before < 20'000'000);
  stop = true;
  worker.join();
  // Ended.
  V060_C6P2_CHECK(xe::ThreadCpuTimeNs(tid) == 0);
  V060_C6P2_CHECK(xe::ThreadCpuTimeNs(0) == 0);
}
#endif

void TestGpuCommandsBusyTime() {
  using xe::PrimeCoreArbiter;
  // Blocked on a fence most of a 33 ms frame: only its CPU time counts.
  V060_C6P2_CHECK(PrimeCoreArbiter::GpuBusyNs(10'000'000, 33'000'000, 0) ==
                  10'000'000);
  // Spinning on an empty ring for 12 ms burns CPU, but is not work.
  V060_C6P2_CHECK(PrimeCoreArbiter::GpuBusyNs(33'000'000, 33'000'000,
                                              12'000'000) == 21'000'000);
  V060_C6P2_CHECK(PrimeCoreArbiter::GpuBusyNs(5'000'000, 16'000'000,
                                              20'000'000) == 0);
}

void TestHostFrameTimeMean() {
  const uint64_t since = xe::GetHostFrameTimeTotals();
  V060_C6P2_CHECK(xe::MeanHostFrameTimeNs(since, since) == 0);
  xe::PublishHostFrameTime(20'000'000);
  xe::PublishHostFrameTime(20'000'000);
  xe::PublishHostFrameTime(20'000'000);
  xe::PublishHostFrameTime(40'000'000);
  const uint64_t until = xe::GetHostFrameTimeTotals();
  V060_C6P2_CHECK(xe::MeanHostFrameTimeNs(since, until) == 25'000'000);
  // Frames before the first reading do not count.
  xe::PublishHostFrameTime(30'000'000);
  V060_C6P2_CHECK(xe::MeanHostFrameTimeNs(
                      until, xe::GetHostFrameTimeTotals()) == 30'000'000);
}

// Presents `count` frames of `frame_ns`.
void Present(uint32_t count, uint64_t frame_ns) {
  for (uint32_t i = 0; i < count; ++i) {
    xe::PublishHostFrameTime(frame_ns);
  }
}

constexpr uint32_t kGpuWaitFn = 0x82104000u;
constexpr uint32_t kShortSpinFn = 0x82208000u;
constexpr int64_t kOneSec = 1'000'000'000LL;

// Runs the tuner until kGpuWaitFn is parked, at 20 ms per frame. Returns the
// second it is at.
int ParkGpuWait(xe::cpu::backend::a64::SpinParkAutoTuner& tuner) {
  using xe::cpu::backend::a64::SpinParkFunctionMode;
  V060_C6P2_CHECK(
      !tuner.TickWindow(1 * kOneSec, xe::GetHostFrameTimeTotals()));
  for (int second = 2; second <= 4; ++second) {
    V060_C6P2_CHECK(!tuner.ShouldPark(kGpuWaitFn));
    // 20 waits of 220 us, above 150 us and far below 500 per second.
    for (int i = 0; i < 20; ++i) {
      tuner.RecordEpisode(kGpuWaitFn, 220'000);
    }
    // 50 lock spins of 12 us: parking those slowed Forza Horizon to 2 fps.
    for (int i = 0; i < 50; ++i) {
      tuner.RecordEpisode(kShortSpinFn, 12'000);
    }
    Present(50, 20'000'000);
    V060_C6P2_CHECK(
        tuner.TickWindow(second * kOneSec, xe::GetHostFrameTimeTotals()));
  }
  V060_C6P2_CHECK(tuner.ShouldPark(kGpuWaitFn));
  V060_C6P2_CHECK(tuner.GetState(kGpuWaitFn).mode ==
                  SpinParkFunctionMode::kParked);
  V060_C6P2_CHECK(tuner.GetState(kGpuWaitFn).baseline_frame_ns == 20'000'000);
  V060_C6P2_CHECK(tuner.GetState(kShortSpinFn).mode ==
                  SpinParkFunctionMode::kExcluded);
  V060_C6P2_CHECK(!tuner.ShouldPark(kShortSpinFn));
  return 4;
}

void TestSpinParkAutoTuner() {
  using xe::cpu::backend::a64::SpinParkAutoTuner;
  using xe::cpu::backend::a64::SpinParkFunctionMode;

  SpinParkAutoTuner tuner;
  // 50 us of spinning before a park, 25 us from thermal status MODERATE on.
  V060_C6P2_CHECK(tuner.EffectiveParkAfterNs(0) == 50'000);
  V060_C6P2_CHECK(tuner.EffectiveParkAfterNs(1) == 50'000);
  V060_C6P2_CHECK(tuner.EffectiveParkAfterNs(2) == 25'000);

  int second = ParkGpuWait(tuner);
  auto tick = [&](uint32_t frames, uint64_t frame_ns, uint32_t hiccups = 0) {
    Present(frames, frame_ns);
    Present(hiccups, 120'000'000);
    V060_C6P2_CHECK(
        tuner.TickWindow(++second * kOneSec, xe::GetHostFrameTimeTotals()));
  };

  // 3% slower is within the 5%.
  tick(48, 20'600'000);
  V060_C6P2_CHECK(tuner.ShouldPark(kGpuWaitFn));

  // One frame of 120 ms (a shader compiled, a file read) says nothing about the
  // parks, though it slows the mean of its window by more than 5%.
  tick(44, 20'000'000, 1);
  V060_C6P2_CHECK(tuner.ShouldPark(kGpuWaitFn));
  tick(50, 20'000'000);
  V060_C6P2_CHECK(tuner.ShouldPark(kGpuWaitFn));

  // 7.5% slower window after window does.
  tick(46, 21'500'000);
  V060_C6P2_CHECK(tuner.ShouldPark(kGpuWaitFn));
  tick(46, 21'500'000);
  V060_C6P2_CHECK(!tuner.ShouldPark(kGpuWaitFn));

  tuner.Reset();
  V060_C6P2_CHECK(tuner.GetState(kGpuWaitFn).mode ==
                  SpinParkFunctionMode::kObserving);
  V060_C6P2_CHECK(tuner.GetState(kShortSpinFn).mode ==
                  SpinParkFunctionMode::kObserving);

  // Every change is reported, for the log.
  std::vector<std::pair<uint32_t, SpinParkFunctionMode>> changes;
  V060_C6P2_CHECK(!tuner.TickWindow(kOneSec, xe::GetHostFrameTimeTotals()));
  for (int i = 0; i < 4; ++i) {
    tuner.RecordEpisode(kShortSpinFn, 12'000);
  }
  V060_C6P2_CHECK(tuner.TickWindow(
      2 * kOneSec, xe::GetHostFrameTimeTotals(),
      [&](uint32_t function, const auto& state) {
        changes.emplace_back(function, state.mode);
        // With what it was decided on.
        V060_C6P2_CHECK(state.waits == 4 && state.wait_ns == 48'000);
      }));
  V060_C6P2_CHECK(changes.size() == 1);
  V060_C6P2_CHECK(changes[0].first == kShortSpinFn);
  V060_C6P2_CHECK(changes[0].second == SpinParkFunctionMode::kExcluded);
}

void TestSpinParkRollsBackFromFramesLongerThanAWindow() {
  // The worse the frames get, the fewer windows one ends in. A window without
  // any says nothing, so it must not count as one with frames as fast as
  // before.
  xe::cpu::backend::a64::SpinParkAutoTuner tuner;
  int second = ParkGpuWait(tuner);
  auto tick = [&](uint32_t frames, uint64_t frame_ns) {
    Present(frames, frame_ns);
    V060_C6P2_CHECK(
        tuner.TickWindow(++second * kOneSec, xe::GetHostFrameTimeTotals()));
  };
  tick(0, 0);
  tick(1, 2'000'000'000);
  V060_C6P2_CHECK(tuner.ShouldPark(kGpuWaitFn));
  tick(0, 0);
  tick(1, 2'000'000'000);
  V060_C6P2_CHECK(!tuner.ShouldPark(kGpuWaitFn));
}

// Plays `seconds` of a title that waits for the GPU 20 times in each, its
// frames taking parked_ns while the wait is parked and spinning_ns while it
// spins, give or take noise_percent from one second to another. Returns for how
// many it was parked.
int Play(xe::cpu::backend::a64::SpinParkAutoTuner& tuner, int& second,
         int seconds, uint64_t spinning_ns, uint64_t parked_ns,
         uint32_t noise_percent = 0, uint64_t wait_ns = 220'000) {
  static std::minstd_rand random;
  int parked_seconds = 0;
  for (int i = 0; i < seconds; ++i) {
    const bool parked = tuner.ShouldPark(kGpuWaitFn);
    parked_seconds += parked;
    for (int wait = 0; wait < 20; ++wait) {
      tuner.RecordEpisode(kGpuWaitFn, wait_ns);
    }
    const uint64_t frame_ns =
        (parked ? parked_ns : spinning_ns) *
        (100 - noise_percent + random() % (2 * noise_percent + 1)) / 100;
    Present(uint32_t(kOneSec / frame_ns), frame_ns);
    V060_C6P2_CHECK(
        tuner.TickWindow(++second * kOneSec, xe::GetHostFrameTimeTotals()));
  }
  return parked_seconds;
}

void TestSpinParkStopsWhenItSlowsFrames() {
  using xe::cpu::backend::a64::SpinParkFunctionMode;
  xe::cpu::backend::a64::SpinParkAutoTuner tuner;
  int second = ParkGpuWait(tuner);
  // Parking makes frames 25% slower: a few seconds of that, and ever more
  // seldom.
  V060_C6P2_CHECK(Play(tuner, second, 60, 20'000'000, 25'000'000) <= 10);
  V060_C6P2_CHECK(tuner.GetState(kGpuWaitFn).mode ==
                  SpinParkFunctionMode::kRolledBack);
  V060_C6P2_CHECK(Play(tuner, second, 1800, 20'000'000, 25'000'000) <= 10);
}

void TestSpinParkSurvivesAHeavierScene() {
  // Parked in a menu at 50 fps. The game runs at 30 fps, parked or not: that's
  // not the parking's doing, so it goes on.
  xe::cpu::backend::a64::SpinParkAutoTuner tuner;
  int second = ParkGpuWait(tuner);
  Play(tuner, second, 10, 33'000'000, 33'000'000);
  V060_C6P2_CHECK(Play(tuner, second, 600, 33'000'000, 33'000'000) >= 500);
  // And back in the menu.
  V060_C6P2_CHECK(Play(tuner, second, 600, 20'000'000, 20'000'000) >= 500);
}

void TestSpinParkNoticesSlowerFramesInALighterScene() {
  // Parked in a loading screen at 10 fps. The game runs at 30 fps, and at 22
  // with the wait parked: faster than the loading, and still to be undone.
  xe::cpu::backend::a64::SpinParkAutoTuner tuner;
  V060_C6P2_CHECK(!tuner.TickWindow(kOneSec, xe::GetHostFrameTimeTotals()));
  int second = 1;
  Play(tuner, second, 4, 100'000'000, 100'000'000);
  V060_C6P2_CHECK(tuner.ShouldPark(kGpuWaitFn));
  Play(tuner, second, 60, 33'000'000, 45'000'000);
  V060_C6P2_CHECK(Play(tuner, second, 600, 33'000'000, 45'000'000) <= 15);
}

void TestSpinParkInUnevenFrames() {
  // Frame times that change by up to 10% from one second to another, as in most
  // games. Parking that changes nothing (and spares the CPU) goes on most of
  // the time, and parking that slows frames by 15% is still found out.
  xe::cpu::backend::a64::SpinParkAutoTuner neutral;
  int second = ParkGpuWait(neutral);
  V060_C6P2_CHECK(
      Play(neutral, second, 3600, 33'000'000, 33'000'000, 10) >= 2000);
  V060_C6P2_CHECK(
      Play(neutral, second, 3600, 33'000'000, 33'000'000, 10) >= 2000);

  xe::cpu::backend::a64::SpinParkAutoTuner harmful;
  second = ParkGpuWait(harmful);
  V060_C6P2_CHECK(
      Play(harmful, second, 3600, 33'000'000, 38'000'000, 10) <= 360);
}

void TestSpinParkInAlternatingScenes() {
  // Scenes of 5 seconds at 40 and 25 fps. The frame time to compare with, taken
  // in the slower one, hides in the other that parking slows it by 30%, and
  // going back to the slower one looks like a change of scene.
  auto play = [](uint64_t parked_percent) {
    xe::cpu::backend::a64::SpinParkAutoTuner tuner;
    int second = ParkGpuWait(tuner);
    int parked_seconds = 0;
    for (int i = 0; i < 180; ++i) {
      for (uint64_t frame_ns : {25'000'000, 40'000'000}) {
        parked_seconds += Play(tuner, second, 5, frame_ns,
                               frame_ns * parked_percent / 100);
      }
    }
    return parked_seconds;
  };
  V060_C6P2_CHECK(play(130) <= 180);
  // Parking that changes nothing still goes on for most of the time.
  V060_C6P2_CHECK(play(100) >= 1000);
}

void TestSpinParkComesBackAfterShortWaits() {
  // The wait of a function already parked gets short when the GPU has little to
  // do. It is not a lock, so once the waits are long again it is parked again.
  xe::cpu::backend::a64::SpinParkAutoTuner tuner;
  int second = ParkGpuWait(tuner);
  Play(tuner, second, 120, 20'000'000, 20'000'000, 0, 10'000);
  V060_C6P2_CHECK(Play(tuner, second, 60, 20'000'000, 20'000'000) >= 40);
}

void TestSpinParkNeedsABaseline() {
  // Nothing presented (loading): without a frame time to compare with, the park
  // could not be rolled back, so it waits for one.
  xe::cpu::backend::a64::SpinParkAutoTuner tuner;
  V060_C6P2_CHECK(!tuner.TickWindow(kOneSec, xe::GetHostFrameTimeTotals()));
  int second = 1;
  for (int i = 0; i < 5; ++i) {
    tuner.RecordEpisode(kGpuWaitFn, 220'000);
    V060_C6P2_CHECK(
        tuner.TickWindow(++second * kOneSec, xe::GetHostFrameTimeTotals()));
    V060_C6P2_CHECK(!tuner.ShouldPark(kGpuWaitFn));
  }
  tuner.RecordEpisode(kGpuWaitFn, 220'000);
  Present(30, 33'000'000);
  V060_C6P2_CHECK(
      tuner.TickWindow(++second * kOneSec, xe::GetHostFrameTimeTotals()));
  V060_C6P2_CHECK(tuner.ShouldPark(kGpuWaitFn));
  V060_C6P2_CHECK(tuner.GetState(kGpuWaitFn).baseline_frame_ns == 33'000'000);
}

void TestSpinParkEpisodes() {
  using xe::cpu::backend::a64::NoteSpinParkPoll;
  int64_t start_ns = 0;
  int64_t last_ns = 0;
  uint32_t function = 0;

  // The first poll of a thread begins an episode and ends none.
  auto poll = NoteSpinParkPoll(kGpuWaitFn, 10'000'000, start_ns, last_ns,
                               function);
  V060_C6P2_CHECK(poll.begins && !poll.ended);
  V060_C6P2_CHECK(start_ns == 10'000'000);
  // Polled every 20 us for 220 us: one episode.
  for (int64_t t = 10'020'000; t <= 10'220'000; t += 20'000) {
    poll = NoteSpinParkPoll(kGpuWaitFn, t, start_ns, last_ns, function);
    V060_C6P2_CHECK(!poll.begins && !poll.ended);
  }
  // The next wait of the thread is in another function, 5 ms later. The 220 us
  // belong to the function that waited them, not to this one.
  poll = NoteSpinParkPoll(kShortSpinFn, 15'000'000, start_ns, last_ns,
                          function);
  V060_C6P2_CHECK(poll.begins && poll.ended);
  V060_C6P2_CHECK(poll.ended_function == kGpuWaitFn);
  V060_C6P2_CHECK(poll.ended_ns == 220'000);

  // Another function within the gap is another wait too: its time must not grow
  // the first one's.
  NoteSpinParkPoll(kShortSpinFn, 15'012'000, start_ns, last_ns, function);
  poll = NoteSpinParkPoll(kGpuWaitFn, 15'100'000, start_ns, last_ns, function);
  V060_C6P2_CHECK(poll.begins && poll.ended);
  V060_C6P2_CHECK(poll.ended_function == kShortSpinFn);
  V060_C6P2_CHECK(poll.ended_ns == 12'000);

  // A save state from before a reboot: the host clock is behind the saved
  // times, so it is a new wait and not one that lasts until the clock catches
  // up.
  poll = NoteSpinParkPoll(kGpuWaitFn, 1'000'000, start_ns, last_ns, function);
  V060_C6P2_CHECK(poll.begins);
  V060_C6P2_CHECK(start_ns == 1'000'000 && last_ns == 1'000'000);
}

void TestSpinParkModes() {
  using namespace xe::cpu::backend::a64;
  // 0 keeps meaning "spin as usual" for the configurations that saved it.
  V060_C6P2_CHECK(kSpinParkOff == 0);
  V060_C6P2_CHECK(kSpinParkAlways == 1);
  V060_C6P2_CHECK(kSpinParkMeasure == 2);
  V060_C6P2_CHECK(kSpinParkAutomatic == 3);

  // A listed function always gets the helper (the mode is read at run time),
  // the others only for the automatic mode, which finds the waits by itself.
  V060_C6P2_CHECK(NeedsSpinParkHelper(true, kSpinParkOff));
  V060_C6P2_CHECK(!NeedsSpinParkHelper(false, kSpinParkOff));
  V060_C6P2_CHECK(!NeedsSpinParkHelper(false, kSpinParkAlways));
  V060_C6P2_CHECK(!NeedsSpinParkHelper(false, kSpinParkMeasure));
  V060_C6P2_CHECK(NeedsSpinParkHelper(false, kSpinParkAutomatic));

  // Mode 1 parks the listed functions only, also when the others got the helper
  // because the automatic mode was on when they were translated.
  V060_C6P2_CHECK(!IsSpinParkWaitTracked(true, kSpinParkOff));
  V060_C6P2_CHECK(IsSpinParkWaitTracked(true, kSpinParkAlways));
  V060_C6P2_CHECK(!IsSpinParkWaitTracked(false, kSpinParkAlways));
  V060_C6P2_CHECK(IsSpinParkWaitTracked(false, kSpinParkMeasure));
  V060_C6P2_CHECK(IsSpinParkWaitTracked(false, kSpinParkAutomatic));
  V060_C6P2_CHECK(!IsSpinParkWaitTracked(true, -1));
  V060_C6P2_CHECK(!IsSpinParkWaitTracked(true, 4));
}

void TestIntegrationContracts() {
  const fs::path src =
      ResolveWorktreeRoot() / "emulator-core/src/main/cpp/xenia/src/xenia";
  const std::string topo_h = ReadText(src / "base/cpu_topology.h");
  const std::string xthread_cc = ReadText(src / "kernel/xthread.cc");
  const std::string sched_h = ReadText(src / "kernel/guest_scheduler.h");
  const std::string sched_cc = ReadText(src / "kernel/guest_scheduler.cc");
  const std::string cp_cc = ReadText(src / "gpu/command_processor.cc");
  const std::string a64_mem =
      ReadText(src / "cpu/backend/a64/a64_seq_memory.cc");
  const std::string a64_backend =
      ReadText(src / "cpu/backend/a64/a64_backend.cc");
  const std::string emu_cc = ReadText(src / "emulator.cc");

  // The arbiter has a switch of its own. ignore_thread_affinities is about the
  // affinities the game asks for, and is on by default.
  V060_C6P2_CHECK(Has(cp_cc, "prime_core_arbiter, false"));
  V060_C6P2_CHECK(!Has(cp_cc, "ignore_thread_affinities"));
  V060_C6P2_CHECK(Has(cp_cc, "debug.xendroid.prime_core_arbiter"));
  // It moves the threads that really run the guest: the dispatch threads of the
  // guest scheduler, since a guest thread is a fiber without a thread_.
  V060_C6P2_CHECK(Has(cp_cc, "SetDispatchAffinity("));
  V060_C6P2_CHECK(Has(cp_cc, "TakeBusiestDispatchCpuNs()"));
  V060_C6P2_CHECK(Has(sched_h, "void SetDispatchAffinity(uint64_t mask);"));
  V060_C6P2_CHECK(Has(sched_cc, "ThreadCpuTimeNs("));
  V060_C6P2_CHECK(!Has(xthread_cc, "PrimeAware"));
  V060_C6P2_CHECK(!Has(topo_h, "PrimeAware"));

  // The waits of the GPU Commands thread are timed for the arbiter too.
  const size_t wait_begin = cp_cc.find("CommandProcessor::FrameWaitBegin()");
  V060_C6P2_CHECK(wait_begin != std::string::npos);
  V060_C6P2_CHECK(cp_cc.substr(wait_begin, 260).find("prime_core_arbiter") !=
                  std::string::npos);

  // The tuner is fed by the helper, per thread and per function.
  V060_C6P2_CHECK(Has(a64_mem, "NoteSpinParkPoll("));
  V060_C6P2_CHECK(Has(a64_mem, "spin_park_episode_function"));
  V060_C6P2_CHECK(Has(a64_mem, "NeedsSpinParkHelper("));
  V060_C6P2_CHECK(Has(a64_mem, "IsSpinParkWaitTracked("));
  V060_C6P2_CHECK(Has(a64_mem, "GetHostFrameTimeTotals()"));
  V060_C6P2_CHECK(Has(a64_backend, "bctx->spin_park_episode_function = 0;"));
  V060_C6P2_CHECK(Has(emu_cc, "ResetSpinParkAutoTuner"));
  V060_C6P2_CHECK(Has(cp_cc, "PublishHostFrameTime("));
  // The property reaches every mode, before the title's code is translated.
  V060_C6P2_CHECK(Has(cp_cc, "value[0] >= '0' && value[0] <= '3'"));
  const size_t worker = cp_cc.find("void CommandProcessor::WorkerThreadMain()");
  V060_C6P2_CHECK(worker != std::string::npos);
  V060_C6P2_CHECK(cp_cc.find("PollSpinParkProperty();", worker) !=
                  std::string::npos);
}

}  // namespace

int main() {
  TestPrimeCoreMasks();
  TestPrimeCoreArbiterHysteresisAndFullSpeedLock();
#if defined(__linux__)
  TestAffinityOfTheCallingThreadIsNotTheProcess();
  TestThreadCpuTime();
#endif
  TestGpuCommandsBusyTime();
  TestHostFrameTimeMean();
  TestSpinParkAutoTuner();
  TestSpinParkRollsBackFromFramesLongerThanAWindow();
  TestSpinParkStopsWhenItSlowsFrames();
  TestSpinParkSurvivesAHeavierScene();
  TestSpinParkNoticesSlowerFramesInALighterScene();
  TestSpinParkInUnevenFrames();
  TestSpinParkInAlternatingScenes();
  TestSpinParkComesBackAfterShortWaits();
  TestSpinParkNeedsABaseline();
  TestSpinParkEpisodes();
  TestSpinParkModes();
  TestIntegrationContracts();
  std::printf("v060_spin_park_prime_arbiter_test: PASS\n");
  return 0;
}
