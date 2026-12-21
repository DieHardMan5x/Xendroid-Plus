// SPDX-License-Identifier: BSD-3-Clause
// Native C++20 unit & source-contract tests for Xendroid+ 0.6.0 C6 Part 2:
// PrimeCoreArbiter (60-frame hysteresis + full-speed lock >= 97% target FPS)
// and SpinParkAutoTuner (per-function >150us promotion, <30us Forza exclusion,
// ADPF thermal 50us -> 25us coupling, and >5% frametime rollback).

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "xenia/base/cpu_topology.h"
#include "xenia/base/prime_core_arbiter.h"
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

xe::HostCpuTopology MakeTriClusterTopology() {
  xe::HostCpuTopology topo;
  topo.total_cpus = 8;
  topo.allowed_mask = 0xFFu;
  topo.little_mask = 0x0Fu;  // cpu0..3
  topo.big_mask = 0x70u;     // cpu4..6
  topo.prime_mask = 0x80u;   // cpu7
  return topo;
}

xe::HostCpuTopology MakeNoPrimeTopology() {
  xe::HostCpuTopology topo;
  topo.total_cpus = 8;
  topo.allowed_mask = 0xFFu;
  topo.little_mask = 0x0Fu;
  topo.big_mask = 0xF0u;
  topo.prime_mask = 0x00u;
  return topo;
}

void TestPrimeCoreArbiterHysteresisAndFullSpeedLock() {
  const xe::HostCpuTopology topo = MakeTriClusterTopology();
  xe::PrimeCoreArbiter arbiter;

  // Frame 1: GPU heavier -> initial assignment goes to GPU CommandProcessor.
  {
    xe::PrimeArbiterInput in{60.0, 42.0, 14'000'000, 6'000'000};
    auto d = arbiter.EvaluateFrame(topo, in);
    V060_C6P2_CHECK(d.owner == xe::PrimeOwner::kGpuCommandProcessor);
    V060_C6P2_CHECK(d.changed);
    V060_C6P2_CHECK(!d.full_speed_locked);
    V060_C6P2_CHECK(d.gpu_affinity_mask == (0x70u | 0x80u));
    V060_C6P2_CHECK(d.guest_main_affinity_mask == 0x70u);
  }

  // Frames 1..59 with Guest heavier while below 97% target FPS: must NOT flip.
  for (uint32_t i = 1; i <= 59; ++i) {
    xe::PrimeArbiterInput in{60.0, 45.0, 5'000'000, 15'000'000};
    auto d = arbiter.EvaluateFrame(topo, in);
    V060_C6P2_CHECK(d.owner == xe::PrimeOwner::kGpuCommandProcessor);
    V060_C6P2_CHECK(!d.changed);
    V060_C6P2_CHECK(d.candidate_streak == i);
  }

  // Frame 60: hysteresis satisfied -> migrates Prime to Guest Main Thread.
  {
    xe::PrimeArbiterInput in{60.0, 45.0, 5'000'000, 15'000'000};
    auto d = arbiter.EvaluateFrame(topo, in);
    V060_C6P2_CHECK(d.owner == xe::PrimeOwner::kGuestMainThread);
    V060_C6P2_CHECK(d.changed);
    V060_C6P2_CHECK(d.candidate_streak == 0);
    V060_C6P2_CHECK(d.guest_main_affinity_mask == (0x70u | 0x80u));
    V060_C6P2_CHECK(d.gpu_affinity_mask == 0x70u);
  }

  // At >= 97% target FPS (58.2 / 60.0), even 120 frames of GPU dominance must
  // keep the current owner locked (zero ping-pong).
  for (uint32_t i = 0; i < 120; ++i) {
    xe::PrimeArbiterInput in{60.0, 58.5, 14'000'000, 2'000'000};
    auto d = arbiter.EvaluateFrame(topo, in);
    V060_C6P2_CHECK(d.full_speed_locked);
    V060_C6P2_CHECK(d.owner == xe::PrimeOwner::kGuestMainThread);
    V060_C6P2_CHECK(!d.changed);
    V060_C6P2_CHECK(d.candidate_streak == 0);
  }

  // Alternating spikes within 1.08x margin must not build a migration streak.
  for (uint32_t i = 0; i < 40; ++i) {
    xe::PrimeArbiterInput in{60.0, 50.0, 10'400'000, 10'000'000};
    auto d = arbiter.EvaluateFrame(topo, in);
    V060_C6P2_CHECK(d.owner == xe::PrimeOwner::kGuestMainThread);
    V060_C6P2_CHECK(d.candidate_streak == 0);
  }

  // Topology without Prime core keeps both masks on performance_mask().
  {
    const xe::HostCpuTopology uniform_perf = MakeNoPrimeTopology();
    uint64_t gpu_mask = 0;
    uint64_t guest_mask = 0;
    xe::PrimeCoreArbiter::ComputeMasks(
        uniform_perf, xe::PrimeOwner::kGpuCommandProcessor, &gpu_mask,
        &guest_mask);
    V060_C6P2_CHECK(gpu_mask == 0xF0u);
    V060_C6P2_CHECK(guest_mask == 0xF0u);
  }

  // Verify PublishPrimeAffinityMasks -> SelectPrimeAware* integration.
  xe::PublishPrimeAffinityMasks(0x70u, 0xF0u, xe::PrimeOwner::kGuestMainThread);
  V060_C6P2_CHECK(xe::SelectPrimeAwareGpuMask(topo) == 0x70u);
  V060_C6P2_CHECK(xe::SelectPrimeAwareGuestMainMask(topo) == 0xF0u);
  xe::PublishPrimeAffinityMasks(0u, 0u, xe::PrimeOwner::kNone);
}

void TestSpinParkAutoTuner() {
  using xe::cpu::backend::a64::SpinParkAutoTuner;
  using xe::cpu::backend::a64::SpinParkFunctionMode;

  SpinParkAutoTuner tuner;
  constexpr uint32_t kGpuWaitFn = 0x82104000u;
  constexpr uint32_t kForzaShortSpinFn = 0x82208000u;
  constexpr int64_t kOneSec = 1'000'000'000LL;

  // Baseline thermal checks: 50 us normal, 25 us when thermal >= MODERATE (2).
  V060_C6P2_CHECK(tuner.EffectiveParkAfterNs(0) == 50'000);
  V060_C6P2_CHECK(tuner.EffectiveParkAfterNs(1) == 50'000);
  V060_C6P2_CHECK(tuner.EffectiveParkAfterNs(2) == 25'000);
  V060_C6P2_CHECK(tuner.EffectiveParkAfterNs(3) == 25'000);

  // Establish window t0.
  V060_C6P2_CHECK(!tuner.TickWindow(1 * kOneSec, 16'600'000, 0));

  // Window 1 & 2: short spins (<30 us, Forza style) + long wait (>150 us, <500 ep/s).
  for (int w = 2; w <= 4; ++w) {
    // 20 episodes * 220 us = 4.4 ms (<500 ep/s, avg 220 us > 150 us)
    for (int i = 0; i < 20; ++i) {
      tuner.RecordEpisode(kGpuWaitFn, 220'000);
    }
    // 50 episodes * 12 us = 600 us (short spin < 30 us -> excluded!)
    for (int i = 0; i < 50; ++i) {
      tuner.RecordEpisode(kForzaShortSpinFn, 12'000);
    }

    V060_C6P2_CHECK(tuner.TickWindow(int64_t(w) * kOneSec, 20'000'000, 0));
    V060_C6P2_CHECK(tuner.GetState(kForzaShortSpinFn).mode ==
                    SpinParkFunctionMode::kExcluded);
    V060_C6P2_CHECK(!tuner.ShouldPark(kForzaShortSpinFn));

    if (w < 4) {
      // Must NOT promote before 3 consecutive 1 s windows.
      V060_C6P2_CHECK(!tuner.ShouldPark(kGpuWaitFn));
      V060_C6P2_CHECK(tuner.GetState(kGpuWaitFn).mode ==
                      SpinParkFunctionMode::kObserving);
    } else {
      // Promoted on 3rd consecutive window with baseline frametime recorded.
      V060_C6P2_CHECK(tuner.ShouldPark(kGpuWaitFn));
      V060_C6P2_CHECK(tuner.GetState(kGpuWaitFn).mode ==
                      SpinParkFunctionMode::kParked);
      V060_C6P2_CHECK(tuner.GetState(kGpuWaitFn).baseline_frametime_ns ==
                      20'000'000);
    }
  }

  // Slight frametime fluctuation (+3% <= +5%): stays parked.
  V060_C6P2_CHECK(tuner.TickWindow(5 * kOneSec, 20'600'000, 2));
  V060_C6P2_CHECK(tuner.ShouldPark(kGpuWaitFn));

  // Instant rollback if frametime regresses > 5% (20 ms -> 21.5 ms = +7.5%).
  V060_C6P2_CHECK(tuner.TickWindow(6 * kOneSec, 21'500'000, 2));
  V060_C6P2_CHECK(!tuner.ShouldPark(kGpuWaitFn));
  V060_C6P2_CHECK(tuner.GetState(kGpuWaitFn).mode ==
                  SpinParkFunctionMode::kRolledBack);

  // Session reset clears all learned per-function state cleanly.
  tuner.Reset();
  V060_C6P2_CHECK(tuner.GetState(kGpuWaitFn).mode ==
                  SpinParkFunctionMode::kObserving);
  V060_C6P2_CHECK(tuner.GetState(kForzaShortSpinFn).mode ==
                  SpinParkFunctionMode::kObserving);
}

void TestIntegrationContracts() {
  const fs::path root = ResolveWorktreeRoot();
  const std::string topo_h = ReadText(
      root / "emulator-core/src/main/cpp/xenia/src/xenia/base/cpu_topology.h");
  const std::string topo_cc = ReadText(
      root / "emulator-core/src/main/cpp/xenia/src/xenia/base/cpu_topology.cc");
  const std::string xthread_cc = ReadText(
      root / "emulator-core/src/main/cpp/xenia/src/xenia/kernel/xthread.cc");
  const std::string a64_mem = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/cpu/backend/a64/"
      "a64_seq_memory.cc");
  const std::string autotuner_h = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/cpu/backend/a64/"
      "spin_park_autotuner.h");
  const std::string emu_cc = ReadText(
      root / "emulator-core/src/main/cpp/xenia/src/xenia/emulator.cc");
  const std::string cp_cc = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/command_processor.cc");

  V060_C6P2_CHECK(topo_h.find("SelectPrimeAwareGuestMainMask") !=
                  std::string::npos);
  V060_C6P2_CHECK(topo_h.find("SelectPrimeAwareGpuMask") != std::string::npos);
  V060_C6P2_CHECK(topo_cc.find("GetPublishedGuestMainAffinityMask") !=
                  std::string::npos);
  V060_C6P2_CHECK(xthread_cc.find("SelectPrimeAwareGuestMainMask") !=
                  std::string::npos);
  V060_C6P2_CHECK(a64_mem.find("SpinParkAutoTuner") != std::string::npos);
  V060_C6P2_CHECK(a64_mem.find("ResetSpinParkAutoTuner") != std::string::npos);
  V060_C6P2_CHECK(autotuner_h.find("ResetSpinParkAutoTuner") !=
                  std::string::npos);
  V060_C6P2_CHECK(emu_cc.find("ResetSpinParkAutoTuner") != std::string::npos);
  V060_C6P2_CHECK(a64_mem.find("ReadAndroidThermalStatus") !=
                  std::string::npos);
  V060_C6P2_CHECK(a64_mem.find("GetLatestHostFrameTimeNs") !=
                  std::string::npos);
  V060_C6P2_CHECK(cp_cc.find("prime_core_arbiter_.EvaluateFrame") !=
                  std::string::npos);
  V060_C6P2_CHECK(cp_cc.find("PublishPrimeAffinityMasks") != std::string::npos);
  V060_C6P2_CHECK(cp_cc.find("PublishLatestHostFrameTimeNs") !=
                  std::string::npos);
}

}  // namespace

int main() {
  TestPrimeCoreArbiterHysteresisAndFullSpeedLock();
  TestSpinParkAutoTuner();
  TestIntegrationContracts();
  std::printf("v060_spin_park_prime_arbiter_test: PASS\n");
  return 0;
}
