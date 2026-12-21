// SPDX-License-Identifier: BSD-3-Clause
// Native C++20 unit & source-contract tests for Xendroid+ 0.6.0:
// - A7 (DC-DOA4 decoupled ThrottlePresentation in <= 2 ms interruptible slices)
// - Issue #244 (Effective VBlank Hz when guest_display_refresh_cap == false)
// - Post-13/12 GPUs: RBBM_PERFCOUNTER0/1 (0fc6e0b68), DC_LUT_AUTOFILL & flip
//   pending clear (47fcd118e), and ReadVIZQueryStatus default-off guard (250e02169).

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "xenia/gpu/presentation_throttle.h"

namespace {

namespace fs = std::filesystem;

#define V060_CP_CHECK(cond)                                              \
  do {                                                                   \
    if (!(cond)) {                                                       \
      std::fprintf(stderr,                                               \
                   "v060_cp_throttle_vblank_test failed (%s:%d): %s\n",  \
                   __FILE__, __LINE__, #cond);                           \
      std::abort();                                                      \
    }                                                                    \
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
  V060_CP_CHECK(false && "Could not locate worktree root");
  return {};
}

std::string ReadText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  V060_CP_CHECK(in.is_open());
  std::ostringstream ss;
  ss << in.rdbuf();
  std::string s = ss.str();
  s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
  return s;
}

void TestEffectiveVblankAndThrottleHz() {
  using xe::gpu::ComputeEffectiveThrottleHz;
  using xe::gpu::ComputeEffectiveVblankHz;

  // When guest_display_refresh_cap == true, guest vblank keeps base 60/50 Hz.
  V060_CP_CHECK(ComputeEffectiveVblankHz(60, true, 0, false) == 60);
  V060_CP_CHECK(ComputeEffectiveVblankHz(50, true, 120, false) == 50);

  // Issue #244: when !guest_display_refresh_cap && framerate_limit > 0, pace
  // at framerate_limit instead of 1000 Hz!
  V060_CP_CHECK(ComputeEffectiveVblankHz(60, false, 60, false) == 60);
  V060_CP_CHECK(ComputeEffectiveVblankHz(60, false, 120, false) == 120);
  V060_CP_CHECK(ComputeEffectiveVblankHz(60, false, 30, false) == 30);

  // smart_30fps_lock keeps guest at 60 Hz when framerate_limit < 60.
  V060_CP_CHECK(ComputeEffectiveVblankHz(60, false, 30, true) == 60);
  V060_CP_CHECK(ComputeEffectiveThrottleHz(30, true) == 60);
  V060_CP_CHECK(ComputeEffectiveThrottleHz(45, true) == 60);
  V060_CP_CHECK(ComputeEffectiveThrottleHz(60, true) == 60);
  V060_CP_CHECK(ComputeEffectiveThrottleHz(120, true) == 120);

  // Unlimited fallback (0) only when !refresh_cap && framerate_limit == 0.
  V060_CP_CHECK(ComputeEffectiveVblankHz(60, false, 0, false) == 0);
  V060_CP_CHECK(ComputeEffectiveVblankHz(60, false, 0, true) == 0);
}

void TestInterruptibleThrottleSlices() {
  using xe::gpu::kMaxThrottleSleepSliceMs;
  using xe::gpu::PlanThrottleWaitSlice;
  using xe::gpu::ThrottleSliceAction;

  constexpr uint64_t kTickFreq = 50'000'000ULL;  // 50 MHz Xbox 360 timebase
  constexpr uint64_t kFrameTicks = kTickFreq / 60ULL;

  // 1) Long wait (full frame): sleep slice MUST be capped at <= 2 ms.
  {
    const auto d = PlanThrottleWaitSlice(0, kFrameTicks, kTickFreq,
                                         /*worker_running=*/true,
                                         /*paused=*/false,
                                         /*yield_requested=*/false);
    V060_CP_CHECK(d.action == ThrottleSliceAction::kSleepSlice);
    V060_CP_CHECK(d.sleep_ms <= kMaxThrottleSleepSliceMs);
    V060_CP_CHECK(d.sleep_ns <= uint64_t(kMaxThrottleSleepSliceMs) * 1'000'000ULL);
  }

  // 2) Sub-ms remainder (400 us): kSubMsYield with sleep_ms == 0.
  {
    const uint64_t rem_400us_ticks = (kTickFreq * 400ULL) / 1'000'000ULL;
    const auto d = PlanThrottleWaitSlice(kFrameTicks - rem_400us_ticks,
                                         kFrameTicks, kTickFreq, true, false,
                                         false);
    V060_CP_CHECK(d.action == ThrottleSliceAction::kSubMsYield);
    V060_CP_CHECK(d.sleep_ms == 0);
    V060_CP_CHECK(d.sleep_ns > 0 && d.sleep_ns < 1'000'000ULL);
  }

  // 3) Target reached: kDone.
  {
    const auto d = PlanThrottleWaitSlice(kFrameTicks, kFrameTicks, kTickFreq,
                                         true, false, false);
    V060_CP_CHECK(d.action == ThrottleSliceAction::kDone);
  }

  // 4) Pause / shutdown / mark-pause yield immediately interrupts wait.
  V060_CP_CHECK(
      PlanThrottleWaitSlice(0, kFrameTicks, kTickFreq, false, false, false)
          .action == ThrottleSliceAction::kInterrupt);
  V060_CP_CHECK(
      PlanThrottleWaitSlice(0, kFrameTicks, kTickFreq, true, true, false)
          .action == ThrottleSliceAction::kInterrupt);
  V060_CP_CHECK(
      PlanThrottleWaitSlice(0, kFrameTicks, kTickFreq, true, false, true)
          .action == ThrottleSliceAction::kInterrupt);
}

void TestRbbmPerfCountersAndDisplayController() {
  using xe::gpu::ApplyDcLutAutofillWrite;
  using xe::gpu::ClearD1GrphUpdatePending;
  using xe::gpu::kDcLutAutofillDoneBit;
  using xe::gpu::RbbmPerfCounterState;

  RbbmPerfCounterState perf;
  constexpr uint64_t kTickFreq = 50'000'000ULL;  // 50 MHz -> 10x slower than 500 MHz GPU

  perf.WriteSelect(0, 0, 1'000'000ULL);
  // Advance 10 seconds = 500M guest ticks -> 5,000,000,000 GPU cycles (wraps 32-bit).
  const uint64_t later = 1'000'000ULL + 10ULL * kTickFreq;
  const uint64_t cycles = perf.SampleCycles(0, later, kTickFreq);
  V060_CP_CHECK(cycles == 5'000'000'000ULL);
  V060_CP_CHECK(perf.ReadLow(0, later, kTickFreq) ==
                static_cast<uint32_t>(5'000'000'000ULL & 0xFFFFFFFFULL));
  V060_CP_CHECK(perf.ReadHi(0, later, kTickFreq) ==
                static_cast<uint32_t>(5'000'000'000ULL >> 32));

  // Counter 1 base offset write & advance 2 ms = 1,000,000 GPU cycles.
  perf.WriteLow(1, 0xFFFFFFF0u, 100ULL);
  perf.WriteHi(1, 0x00000001u, 100ULL);
  const uint64_t after_2ms = 100ULL + (kTickFreq / 500ULL);  // 2 ms
  V060_CP_CHECK(perf.SampleCycles(1, after_2ms, kTickFreq) ==
                (0x1FFFFFFF0ULL + 1'000'000ULL));

  // DC_LUT_AUTOFILL & D1GRPH_UPDATE pending bit clearing (47fcd118e).
  V060_CP_CHECK((ApplyDcLutAutofillWrite(0x1u) & kDcLutAutofillDoneBit) != 0);
  V060_CP_CHECK((ApplyDcLutAutofillWrite(0x1u) & 0x1u) == 0);
  V060_CP_CHECK(ApplyDcLutAutofillWrite(0x0u) == 0x0u);
  V060_CP_CHECK(ClearD1GrphUpdatePending(0x00010001u) == 0x00010000u);
}

void TestGpuIntegrationContracts() {
  const fs::path root = ResolveWorktreeRoot();
  const std::string gs_cc = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/graphics_system.cc");
  const std::string cp_cc = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/command_processor.cc");
  const std::string pm4_h = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/"
      "pm4_command_processor_implement.h");

  // #244 + 0fc6e0b68 + 47fcd118e in graphics_system.cc
  V060_CP_CHECK(gs_cc.find("ComputeEffectiveVblankHz") != std::string::npos);
  V060_CP_CHECK(gs_cc.find("ReadGpuRegisterIndex") != std::string::npos);
  V060_CP_CHECK(gs_cc.find("OnGpuRegisterWritten") != std::string::npos);

  // A7 + 250e02169 in command_processor.cc and pm4_command_processor_implement.h
  V060_CP_CHECK(cp_cc.find("PlanThrottleWaitSlice") != std::string::npos);
  V060_CP_CHECK(cp_cc.find("pending_presentation_throttle_") !=
                std::string::npos);
  V060_CP_CHECK(pm4_h.find("pending_presentation_throttle_ = true") !=
                std::string::npos);
  V060_CP_CHECK(cp_cc.find("ReadVIZQueryStatus") != std::string::npos);
  V060_CP_CHECK(pm4_h.find("ReadVIZQueryStatus") != std::string::npos);
  V060_CP_CHECK(cp_cc.find("occlusion_query_viz, false") !=
                std::string::npos);
}

}  // namespace

int main() {
  TestEffectiveVblankAndThrottleHz();
  TestInterruptibleThrottleSlices();
  TestRbbmPerfCountersAndDisplayController();
  TestGpuIntegrationContracts();
  std::printf("v060_cp_throttle_vblank_test: PASS\n");
  return 0;
}
