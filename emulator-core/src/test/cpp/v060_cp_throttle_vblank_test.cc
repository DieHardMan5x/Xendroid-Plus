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

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wattributes"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-function"
#include "xenia/gpu/presentation_throttle.h"
#include "xenia/gpu/register_side_effects.h"
#pragma GCC diagnostic pop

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

  // Never slower than the console's own rate, though. The limit itself is up to
  // the presentation throttle: at 30 vblanks per second a game that waits for
  // two of them would drop to 15 fps, and one that counts them to half speed.
  V060_CP_CHECK(ComputeEffectiveVblankHz(60, false, 30, false) == 60);
  V060_CP_CHECK(ComputeEffectiveVblankHz(60, false, 45, false) == 60);
  V060_CP_CHECK(ComputeEffectiveVblankHz(50, false, 30, false) == 50);
  V060_CP_CHECK(ComputeEffectiveThrottleHz(30, false) == 30);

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

void TestDeferredSwapThrottle() {
  xe::gpu::DeferredSwapThrottle throttle;
  std::string log;
  const auto publish = [&](uint32_t read_index) {
    log += "publish " + std::to_string(read_index) + ";";
  };
  const auto wait = [&] { log += "wait;"; };

  // A swap owes one wait: to the end of the burst...
  throttle.AfterDrain(wait);
  throttle.BeginPrimaryPacket(3);
  throttle.BeforeSwap(publish, wait);
  throttle.AfterSwap();
  throttle.EndPrimaryDrain();
  V060_CP_CHECK(log.empty());
  throttle.AfterDrain(wait);
  throttle.AfterDrain(wait);
  V060_CP_CHECK(log == "wait;");

  // ...or to the next swap, with what the ring is done with published first.
  log.clear();
  throttle.BeginPrimaryPacket(0);
  throttle.BeforeSwap(publish, wait);
  throttle.AfterSwap();
  throttle.BeginPrimaryPacket(12);
  throttle.BeforeSwap(publish, wait);
  V060_CP_CHECK(log == "publish 12;wait;");
  throttle.AfterSwap();
  throttle.EndPrimaryDrain();

  // Outside a drain there is no read pointer.
  log.clear();
  throttle.BeforeSwap(publish, wait);
  V060_CP_CHECK(log == "wait;");
  throttle.AfterSwap();

  log.clear();
  throttle.Reset();
  throttle.BeforeSwap(publish, wait);
  throttle.AfterDrain(wait);
  V060_CP_CHECK(log.empty());
}

void TestPerfmonClock() {
  xe::gpu::PerfmonClock clock;
  // Stopped until CP_PERFMON_CNTL is 1.
  V060_CP_CHECK(clock.GetClocks(5'000) == 0);
  clock.WriteControl(1, 1'000);
  // Ten GPU clocks per tick of the guest time base: 498.75 MHz.
  V060_CP_CHECK(clock.GetClocks(1'000 + 49'875'000) == 498'750'000);
  // Past 32 bits, for the HI registers.
  V060_CP_CHECK(clock.GetClocks(1'000 + 498'750'000) == 4'987'500'000ull);
  // Any value but 0 and 1 holds the count.
  clock.WriteControl(2, 2'000);
  V060_CP_CHECK(clock.GetClocks(9'000'000) == 10'000);
  // 1 goes on from there, and once more changes nothing.
  clock.WriteControl(1, 9'000'000);
  clock.WriteControl(1, 9'000'050);
  V060_CP_CHECK(clock.GetClocks(9'000'100) == 11'000);
  // 0 stops and zeroes it.
  clock.WriteControl(0, 9'000'200);
  V060_CP_CHECK(clock.GetClocks(10'000'000) == 0);
}

void TestGammaRampAutofill() {
  namespace reg = xe::gpu::reg;
  reg::DC_LUT_30_COLOR table[256];
  for (reg::DC_LUT_30_COLOR& entry : table) {
    entry.value = 0;
  }
  // Only the channels that DC_LUT_WRITE_EN_MASK enables: green here.
  xe::gpu::FillLinearGammaRamp(table, 0b010);
  V060_CP_CHECK(table[0].color_10_green == 0);
  V060_CP_CHECK(table[128].color_10_green == 128 * 0x3FF / 0xFF);
  V060_CP_CHECK(table[255].color_10_green == 0x3FF);
  V060_CP_CHECK(table[255].color_10_red == 0);
  V060_CP_CHECK(table[255].color_10_blue == 0);
  xe::gpu::FillLinearGammaRamp(table, 0b111);
  for (uint32_t i = 0; i < 256; ++i) {
    const uint32_t value = i * 0x3FF / 0xFF;
    V060_CP_CHECK(table[i].color_10_red == value);
    V060_CP_CHECK(table[i].color_10_green == value);
    V060_CP_CHECK(table[i].color_10_blue == value);
  }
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

  const std::string vk_cc = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/vulkan/"
      "vulkan_command_processor.cc");
  auto has = [](const std::string& text, const char* needle) {
    return text.find(needle) != std::string::npos;
  };

  // #244 in graphics_system.cc.
  V060_CP_CHECK(has(gs_cc, "ComputeEffectiveVblankHz"));

  // 0fc6e0b68: the CPU, PM4_REG_TO_MEM and a register range written at once all
  // reach the same clock.
  V060_CP_CHECK(has(gs_cc, "return ReadPerfCounter(r);"));
  V060_CP_CHECK(has(gs_cc, "case XE_GPU_REG_CP_PERFMON_CNTL:"));
  V060_CP_CHECK(has(cp_cc, "graphics_system_->WritePerfmonControl(value);"));
  V060_CP_CHECK(has(cp_cc, "(index == XE_GPU_REG_CP_PERFMON_CNTL)"));
  V060_CP_CHECK(has(pm4_h, "graphics_system_->ReadPerfCounter(reg_addr)"));
  const size_t bulk = vk_cc.find("void VulkanCommandProcessor::WriteRegistersFromMem(");
  const size_t before = vk_cc.find("do_range(XE_GPU_REG_CP_PERFMON_CNTL, regular)", bulk);
  const size_t after = vk_cc.find("do_range(XE_GPU_REG_SCRATCH_REG0, regular)", bulk);
  V060_CP_CHECK(bulk != std::string::npos && before != std::string::npos);
  V060_CP_CHECK(after != std::string::npos && before < after);
  // A restored state goes on counting if it was.
  const size_t restore = gs_cc.find("bool GraphicsSystem::Restore(");
  V060_CP_CHECK(restore != std::string::npos);
  V060_CP_CHECK(gs_cc.find("WritePerfmonControl(", restore) !=
                std::string::npos);

  // 47fcd118e: the flip bit clears, and "filled" is only said of a ramp that is
  // going to be.
  V060_CP_CHECK(has(gs_cc, "case XE_GPU_REG_D1CRTC_DOUBLE_BUFFER_CONTROL:"));
  V060_CP_CHECK(has(gs_cc, "case XE_GPU_REG_DC_LUT_AUTOFILL:"));
  V060_CP_CHECK(has(gs_cc, "AutofillGammaRamp256EntryTable(write_enable_mask)"));
  V060_CP_CHECK(has(cp_cc, "FillLinearGammaRamp(gamma_ramp_256_entry_table_"));

  // A7: v060_pm4_drain_test.cc runs the packets. The rest is the worker's: the
  // wait after the burst's final read pointer, and none after a pause or a
  // restored state for the frame before it.
  V060_CP_CHECK(cp_cc.find("PlanThrottleWaitSlice") != std::string::npos);
  const size_t drain = cp_cc.find("read_ptr_index_ = ExecutePrimaryBuffer(");
  const size_t final_read_pointer =
      cp_cc.find("NotifyGuestGpuProgress();", drain);
  const size_t wait = cp_cc.find("swap_throttle_.AfterDrain(", drain);
  V060_CP_CHECK(drain != std::string::npos && wait != std::string::npos);
  V060_CP_CHECK(final_read_pointer < wait);
  const size_t reset =
      cp_cc.find("void CommandProcessor::ResetFrameStatsAfterResume()");
  V060_CP_CHECK(reset != std::string::npos);
  V060_CP_CHECK(cp_cc.find("swap_throttle_.Reset();", reset) <
                cp_cc.find("\n}\n", reset));
  // 250e02169.
  V060_CP_CHECK(cp_cc.find("ReadVIZQueryStatus") != std::string::npos);
  V060_CP_CHECK(pm4_h.find("ReadVIZQueryStatus") != std::string::npos);
  V060_CP_CHECK(cp_cc.find("occlusion_query_viz, false") !=
                std::string::npos);
}

}  // namespace

int main() {
  TestEffectiveVblankAndThrottleHz();
  TestInterruptibleThrottleSlices();
  TestDeferredSwapThrottle();
  TestPerfmonClock();
  TestGammaRampAutofill();
  TestGpuIntegrationContracts();
  std::printf("v060_cp_throttle_vblank_test: PASS\n");
  return 0;
}
