// Native C++20 unit test for Entrega 2 (49f7b298d + ARMSX2 1d39ca93c + A5
// Mali/PanVK): TBDR pass-boundary early submit gate, SubmitWorker in-flight
// suppression, adaptive draw threshold, Mali <= 30/s cap, and PanVK quirks.

#include <cassert>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>

#include "xenia/gpu/vulkan/tbdr_early_submit.h"
#include "xenia/gpu/vulkan/vulkan_driver_quirks.h"

using namespace xe::gpu::vulkan;

namespace {

std::string ReadSourceFile(const char* rel_path) {
  std::ifstream f(rel_path);
  assert(f.is_open() && "Failed to open source file");
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

void TestAdaptiveThresholdFormula() {
  // Clamped lower bound: small D * k / w -> 96.
  assert(ComputeAdaptiveEarlySubmitThreshold(50u, 100.0, 2000.0) ==
         kEarlySubmitMinDraws);
  // Clamped upper bound: huge D * k / w -> 512 (sqrt(5000*2000/10) = 1000).
  assert(ComputeAdaptiveEarlySubmitThreshold(5000u, 2000.0, 10.0) ==
         kEarlySubmitMaxDraws);
  // Midpoint: sqrt(2000 * 500 / 25) = sqrt(40000) = 200.
  assert(ComputeAdaptiveEarlySubmitThreshold(2000u, 500.0, 25.0) == 200u);

  AdaptiveEarlySubmitPacer pacer;
  assert(pacer.CurrentThresholdDraws() == kEarlySubmitDefaultDraws);
  pacer.OnFrameEnd(2000u);
  pacer.RecordSubmitCostUs(500.0);
  pacer.RecordWaitUs(2500.0, 100u);  // wait_per_draw = 25 us
  assert(pacer.CurrentThresholdDraws() == 200u);
}

void TestTbdrPassBoundaryGateAndRateCap() {
  TbdrEarlySubmitInput in{};
  in.submission_open = true;
  in.can_end_immediately = true;
  in.draws_since_submission = 128u;
  in.threshold_draws = 96u;
  in.in_flight_submissions = 0u;
  in.is_mali_or_panvk = false;
  in.now_ns = 100'000'000ULL;
  in.last_mid_frame_submit_ns = 0u;

  // 1) Never EndSubmission(false) when inside render pass -> arms pending.
  in.in_render_pass = true;
  assert(EvaluateEarlySubmit(in) == EarlySubmitDecision::kArmPending);

  // 2) Never EndSubmission(false) when scratch buffer is active -> suppresses.
  in.in_render_pass = false;
  in.scratch_buffer_used = true;
  assert(EvaluateEarlySubmit(in) == EarlySubmitDecision::kSuppress);

  // 3) Never EndSubmission(false) when !CanEndSubmissionImmediately -> suppresses.
  in.scratch_buffer_used = false;
  in.can_end_immediately = false;
  assert(EvaluateEarlySubmit(in) == EarlySubmitDecision::kSuppress);
  in.can_end_immediately = true;

  // 4) Suppress when SubmitWorker in-flight >= 2.
  in.in_flight_submissions = 2u;
  assert(EvaluateEarlySubmit(in) == EarlySubmitDecision::kSuppress);

  // 5) Submit now when safe & below in-flight limit.
  in.in_flight_submissions = 1u;
  assert(EvaluateEarlySubmit(in) == EarlySubmitDecision::kSubmitNow);

  // 6) Armed pending flush waits until render pass closes + scratch clear +
  // safe + queue < 2.
  assert(!ShouldFlushArmedEarlySubmit(true, true, /*in_rp=*/true, false, true,
                                      0u, false, 100'000'000ULL, 0u));
  assert(!ShouldFlushArmedEarlySubmit(true, true, false, /*scratch=*/true, true,
                                      0u, false, 100'000'000ULL, 0u));
  assert(!ShouldFlushArmedEarlySubmit(true, true, false, false, /*can=*/false,
                                      0u, false, 100'000'000ULL, 0u));
  assert(!ShouldFlushArmedEarlySubmit(true, true, false, false, true,
                                      /*in_flight=*/2u, false, 100'000'000ULL,
                                      0u));
  assert(ShouldFlushArmedEarlySubmit(true, true, false, false, true, 1u, false,
                                     100'000'000ULL, 0u));

  // 7) Mali/PanVK mid-frame submit cap <= 30/s (33.33ms interval).
  const uint64_t t0 = 1'000'000'000ULL;
  in.is_mali_or_panvk = true;
  in.last_mid_frame_submit_ns = t0;
  in.now_ns = t0 + 10'000'000ULL;
  in.in_flight_submissions = 0u;
  in.draws_since_submission = 256u;
  assert(IsMaliPanvkMidFrameSubmitRateCapped(true, in.now_ns, t0));
  assert(EvaluateEarlySubmit(in) == EarlySubmitDecision::kSuppress);

  in.now_ns = t0 + 40'000'000ULL;
  assert(!IsMaliPanvkMidFrameSubmitRateCapped(true, in.now_ns, t0));
  assert(EvaluateEarlySubmit(in) == EarlySubmitDecision::kSubmitNow);

  // Non-Mali is not capped by the Mali 30/s limit.
  assert(!IsMaliPanvkMidFrameSubmitRateCapped(false, t0 + 1'000'000ULL, t0));
}

void TestMaliPanvkQuirksClassification() {
  // Pre-v10 / pre-CSF PanVK detection (Job Manager or Bifrost/v9 tokens).
  assert(IsPanvkPreV10OrPreCsf("Mali-G77", "Mesa 24.1 panvk", true));
  assert(IsPanvkPreV10OrPreCsf("Mali-G57", "panvk v7", false));
  // Modern PanVK v10+ CSF GPUs (G710, G715, Immortalis, etc.).
  assert(!IsPanvkPreV10OrPreCsf("Mali-G710", "Mesa 25.0 panvk", false));
  assert(!IsPanvkPreV10OrPreCsf("Immortalis-G715", "Mesa panvk CSF", false));

  // Pre-v10 PanVK disables push descriptors and normalizes mixed load ops.
  const MaliDriverQuirks q_pre = ComputeMaliQuirks(
      /*is_arm_proprietary=*/false, /*is_panvk=*/true, 0u, 0u,
      /*is_job_manager=*/false, /*is_panvk_pre_v10_or_pre_csf=*/true,
      /*panvk_safe_quirks_override=*/false);
  assert(!q_pre.allow_push_descriptor);
  assert(q_pre.normalize_mixed_load_ops);

  // PanVK v10+ CSF allows push descriptors unless diagnostic override is set.
  const MaliDriverQuirks q_csf =
      ComputeMaliQuirks(false, true, 0u, 0u, false, false, false);
  assert(q_csf.allow_push_descriptor);
  assert(!q_csf.normalize_mixed_load_ops);

  const MaliDriverQuirks q_override = ComputeMaliQuirks(
      false, true, 0u, 0u, false, false, /*panvk_safe_quirks_override=*/true);
  assert(!q_override.allow_push_descriptor);
  assert(q_override.normalize_mixed_load_ops);
}

void TestSourceContracts() {
  const std::string cp_h = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/vulkan/"
      "vulkan_command_processor.h");
  const std::string cp_cc = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/vulkan/"
      "vulkan_command_processor.cc");
  assert(cp_h.find("starved_early_submits") != std::string::npos);
  assert(cp_h.find("early_submit_pending_") != std::string::npos);
  assert(cp_h.find("inside_issue_draw_") != std::string::npos);
  assert(cp_cc.find("EndSubmissionIfGpuStarved") != std::string::npos);
  assert(cp_cc.find("FlushPendingEarlySubmitIfSafe") != std::string::npos);
  assert(cp_cc.find("mali_quirks.allow_push_descriptor") != std::string::npos);
  assert(cp_cc.find("!inside_issue_draw_") != std::string::npos);

  // P1-1: Within IssueDraw, FlushPendingEarlySubmitIfSafe must run only at the
  // start (outside render pass, before ScopedBoolFlagGuard issue_draw_guard,
  // UseSampler / render_target_cache_->Update / ConfigureShaderObjects /
  // ConfigurePipeline) and never after pipeline or shader-object configuration.
  const size_t issue_draw_start =
      cp_cc.find("bool VulkanCommandProcessor::IssueDraw(");
  assert(issue_draw_start != std::string::npos);
  const size_t issue_draw_end =
      cp_cc.find("bool VulkanCommandProcessor::FlushPendingEarlySubmitIfSafe(",
                 issue_draw_start);
  assert(issue_draw_end != std::string::npos);
  const std::string issue_draw =
      cp_cc.substr(issue_draw_start, issue_draw_end - issue_draw_start);

  const size_t early_guard_pos =
      issue_draw.find("if (early_submit_pending_ && !in_render_pass_)");
  const size_t flush_pos = issue_draw.find("FlushPendingEarlySubmitIfSafe()");
  const size_t draw_guard_pos =
      issue_draw.find("ScopedBoolFlagGuard issue_draw_guard(inside_issue_draw_)");
  const size_t use_sampler_pos = issue_draw.find("UseSampler(");
  const size_t rtc_update_pos = issue_draw.find("render_target_cache_->Update(");
  const size_t cfg_so_pos = issue_draw.find("ConfigureShaderObjects(");
  const size_t cfg_pso_pos = issue_draw.find("ConfigurePipeline(");
  assert(early_guard_pos != std::string::npos);
  assert(flush_pos != std::string::npos);
  assert(draw_guard_pos != std::string::npos);
  assert(use_sampler_pos != std::string::npos);
  assert(rtc_update_pos != std::string::npos);
  assert(cfg_so_pos != std::string::npos);
  assert(cfg_pso_pos != std::string::npos);
  assert(early_guard_pos < flush_pos);
  assert(flush_pos < draw_guard_pos);
  assert(draw_guard_pos < use_sampler_pos);
  assert(draw_guard_pos < rtc_update_pos);
  assert(draw_guard_pos < cfg_so_pos);
  assert(draw_guard_pos < cfg_pso_pos);
  assert(issue_draw.find("FlushPendingEarlySubmitIfSafe", cfg_so_pos) ==
         std::string::npos);
  assert(issue_draw.find("FlushPendingEarlySubmitIfSafe", cfg_pso_pos) ==
         std::string::npos);
  assert(issue_draw.find("if (early_submit_pending_)") == std::string::npos);
}

}  // namespace

int main() {
  TestAdaptiveThresholdFormula();
  TestTbdrPassBoundaryGateAndRateCap();
  TestMaliPanvkQuirksClassification();
  TestSourceContracts();
  return 0;
}
