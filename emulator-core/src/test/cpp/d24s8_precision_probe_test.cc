// Pure C++20 unit & source-contract tests for Xendroid+ 0.6.0 A2:
// Safe-boundary one-shot live auto-promotion of kD24S8 EDRAM aliasing to
// VK_FORMAT_D32_SFLOAT_S8_UINT without mid-render-pass RT destruction.

#include "xenia/gpu/vulkan/d24s8_precision_probe.h"

#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace xe::gpu::vulkan;

std::string ReadFileText(const std::string& path) {
  std::ifstream ifs(path);
  assert(ifs.is_open() && "Failed to open source file for contract test");
  std::ostringstream oss;
  oss << ifs.rdbuf();
  return oss.str();
}

void TestPromotionDecisionPolicy() {
  // Triggers only on a PARTIAL PASS GPU (passed_unorm24_24bit=true,
  // passed_bit_exact_aliasing=false) when vulkan_depth_unorm24 and auto
  // fallback are enabled, user did not explicitly force unorm24, session is
  // currently on D24_UNORM_S8_UINT, and promotion has not already run.
  assert(ShouldScheduleLiveD24S8AliasingPromotion(
      /*passed_unorm24_24bit=*/true,
      /*passed_bit_exact_aliasing=*/false,
      /*cvar_vulkan_depth_unorm24=*/true,
      /*auto_aliasing_fallback_enabled=*/true,
      /*user_explicitly_forced_unorm24=*/false,
      /*currently_using_unorm24=*/true,
      /*already_promoted=*/false));

  // D16 / failed 24-bit probe -> never promote (already D32S8).
  assert(!ShouldScheduleLiveD24S8AliasingPromotion(false, false, true, true,
                                                   false, true, false));
  // Full bit-exact GPU -> no promotion needed.
  assert(!ShouldScheduleLiveD24S8AliasingPromotion(true, true, true, true,
                                                   false, true, false));
  // vulkan_depth_unorm24 disabled -> no promotion needed.
  assert(!ShouldScheduleLiveD24S8AliasingPromotion(true, false, false, true,
                                                   false, true, false));
  // Auto fallback cvar disabled -> never promote.
  assert(!ShouldScheduleLiveD24S8AliasingPromotion(true, false, true, false,
                                                   false, true, false));
  // Explicit per-game or CLI override -> respect user choice.
  assert(!ShouldScheduleLiveD24S8AliasingPromotion(true, false, true, true,
                                                   true, true, false));
  // Already on D32_SFLOAT_S8 -> no promotion needed.
  assert(!ShouldScheduleLiveD24S8AliasingPromotion(true, false, true, true,
                                                   false, false, false));
  // 1x per session guard -> never promote twice.
  assert(!ShouldScheduleLiveD24S8AliasingPromotion(true, false, true, true,
                                                   false, true, true));
}

void TestLatchOneShotPromotion() {
  D24S8FormatLatch latch;
  assert(!latch.IsLocked());
  assert(!latch.IsPromotedToD32SfloatS8());

  // Calling PromoteToD32SfloatS8Once() before latching D24_UNORM_S8 locks
  // directly to kD32SfloatS8Promoted and returns false (no existing D24S8 RTs
  // to invalidate).
  assert(!latch.PromoteToD32SfloatS8Once());
  assert(latch.IsLocked());
  assert(latch.IsPromotedToD32SfloatS8());
  assert(!latch.LatchOrGet(true));

  // Reset, then latch D32_SFLOAT_S8 directly -> promotion is a no-op.
  latch.Reset();
  assert(!latch.LatchOrGet(false));
  assert(!latch.PromoteToD32SfloatS8Once());
  assert(!latch.IsPromotedToD32SfloatS8());

  // Reset, latch D24_UNORM_S8, then promote once to D32_SFLOAT_S8.
  latch.Reset();
  assert(latch.LatchOrGet(true));
  assert(latch.IsLocked());
  assert(!latch.IsPromotedToD32SfloatS8());
  assert(latch.PeekOrEvaluate(true));

  assert(latch.PromoteToD32SfloatS8Once());
  assert(latch.IsLocked());
  assert(latch.IsPromotedToD32SfloatS8());
  assert(!latch.LatchOrGet(true));
  assert(!latch.PeekOrEvaluate(true));

  // Second promotion attempt MUST return false (1x per session).
  assert(!latch.PromoteToD32SfloatS8Once());
  assert(latch.IsPromotedToD32SfloatS8());

  // Reset clears promotion cleanly for next title/session.
  latch.Reset();
  assert(!latch.IsLocked());
  assert(!latch.IsPromotedToD32SfloatS8());
}

void TestLatchPromotionConcurrency() {
  constexpr int kRounds = 1000;
  constexpr int kThreads = 8;
  D24S8FormatLatch latch;
  for (int r = 0; r < kRounds; ++r) {
    latch.Reset();
    assert(latch.LatchOrGet(true));
    std::atomic<int> ready{0};
    std::atomic<bool> go{false};
    std::atomic<int> winners{0};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
      threads.emplace_back([&]() {
        ready.fetch_add(1, std::memory_order_acq_rel);
        while (!go.load(std::memory_order_acquire)) {
          std::this_thread::yield();
        }
        if (latch.PromoteToD32SfloatS8Once()) {
          winners.fetch_add(1, std::memory_order_acq_rel);
        }
        assert(!latch.LatchOrGet(true));
        assert(latch.IsPromotedToD32SfloatS8());
      });
    }
    while (ready.load(std::memory_order_acquire) < kThreads) {
      std::this_thread::yield();
    }
    go.store(true, std::memory_order_release);
    for (auto& th : threads) {
      th.join();
    }
    assert(winners.load(std::memory_order_acquire) == 1);
  }
}

void TestSourceContracts(const std::string& cpp_root) {
  const std::string vrtc_h = ReadFileText(
      cpp_root + "/xenia/src/xenia/gpu/vulkan/vulkan_render_target_cache.h");
  const std::string vrtc_cc = ReadFileText(
      cpp_root + "/xenia/src/xenia/gpu/vulkan/vulkan_render_target_cache.cc");
  const std::string vpc_h = ReadFileText(
      cpp_root + "/xenia/src/xenia/gpu/vulkan/vulkan_pipeline_cache.h");
  const std::string vpc_cc = ReadFileText(
      cpp_root + "/xenia/src/xenia/gpu/vulkan/vulkan_pipeline_cache.cc");
  const std::string vcp_h = ReadFileText(
      cpp_root + "/xenia/src/xenia/gpu/vulkan/vulkan_command_processor.h");
  const std::string vcp_cc = ReadFileText(
      cpp_root + "/xenia/src/xenia/gpu/vulkan/vulkan_command_processor.cc");

  assert(vrtc_h.find("DECLARE_bool(vulkan_depth_unorm24_auto_aliasing_fallback);") !=
         std::string::npos);
  assert(vrtc_cc.find("vulkan_depth_unorm24_auto_aliasing_fallback, true,") !=
         std::string::npos);
  assert(vrtc_h.find("HasPendingDepthUnorm24AliasingPromotion()") !=
         std::string::npos);
  assert(vrtc_h.find("ApplyPendingDepthUnorm24AliasingPromotion()") !=
         std::string::npos);
  assert(vrtc_cc.find("ShouldScheduleLiveD24S8AliasingPromotion(") !=
         std::string::npos);
  assert(vrtc_cc.find("PromoteToD32SfloatS8Once()") != std::string::npos);
  assert(vrtc_cc.find("from_game_config()") != std::string::npos);

  assert(vpc_h.find("void InvalidateDepthUnorm24Pipelines();") !=
         std::string::npos);
  assert(vpc_cc.find("void VulkanPipelineCache::InvalidateDepthUnorm24Pipelines()") !=
         std::string::npos);
  // Onda 2 (5385dc6f3 + 94f5defc1): PipelineDescription::kVersion bumped once
  // for depth_float24_convert.
  assert(vpc_h.find("kVersion = 0x20261216") != std::string::npos);

  // Safe boundary check in EndSubmission: never recreate RTs mid-render-pass.
  assert(vcp_h.find("ApplyPendingDepthUnorm24AliasingPromotion()") !=
         std::string::npos);
  assert(vcp_cc.find("!submission_open_ && !in_render_pass_ && !scratch_buffer_used_") !=
         std::string::npos);
  assert(vcp_cc.find("pipeline_cache_->InvalidateDepthUnorm24Pipelines()") !=
         std::string::npos);
}

}  // namespace

int main(int argc, char** argv) {
  TestPromotionDecisionPolicy();
  TestLatchOneShotPromotion();
  TestLatchPromotionConcurrency();
  if (argc > 1) {
    TestSourceContracts(argv[1]);
  }
  std::printf("d24s8_precision_probe_test: PASS\n");
  return 0;
}
