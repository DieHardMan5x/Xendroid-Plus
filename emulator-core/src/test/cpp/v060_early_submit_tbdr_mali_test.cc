// Native C++20 unit test for Entrega 2 (49f7b298d + ARMSX2 1d39ca93c + A5
// Mali/PanVK): TBDR pass-boundary early submit gate, SubmitWorker in-flight
// suppression, adaptive draw threshold, Mali <= 30/s cap, and PanVK quirks.

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>

#define XENIA_GPU_DRAW_CUTS_PURE_LOGIC_ONLY
#include "xenia/gpu/vulkan/vulkan_command_processor.h"

#include "xenia/gpu/vulkan/tbdr_early_submit.h"
#include "xenia/gpu/vulkan/vulkan_driver_quirks.h"

using namespace xe::gpu::vulkan;

namespace {

std::string ReadSourceFile(const char* rel_path) {
  std::ifstream f(rel_path);
  assert(f.is_open() && "Failed to open source file");
  std::ostringstream ss;
  ss << f.rdbuf();
  std::string source = ss.str();
  source.erase(std::remove(source.begin(), source.end(), '\r'), source.end());
  return source;
}

// From the signature to the closing brace in the first column.
std::string FunctionBody(const std::string& source, const char* signature) {
  const size_t start = source.find(signature);
  assert(start != std::string::npos);
  const size_t end = source.find("\n}\n", start);
  assert(end != std::string::npos);
  return source.substr(start, end - start);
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

void TestWaitIsOwedToUnfinishedDraws() {
  AdaptiveEarlySubmitPacer pacer;
  pacer.OnFrameEnd(2000u);
  pacer.RecordSubmitCostUs(500.0);
  pacer.RecordSubmission(7u, 1200u);
  pacer.RecordSubmission(8u, 800u);
  assert(pacer.UnfinishedDraws(6u, 8u) == 2000u);
  assert(pacer.UnfinishedDraws(7u, 8u) == 800u);
  assert(pacer.UnfinishedDraws(8u, 8u) == 0u);
  // Never recorded.
  assert(pacer.UnfinishedDraws(8u, 9u) == 0u);

  // 50 ms for 2000 draws is 25 us a draw: sqrt(2000 * 500 / 25) = 200.
  pacer.RecordWaitUs(50000.0, pacer.UnfinishedDraws(6u, 8u));
  assert(pacer.CurrentThresholdDraws() == 200u);

  // A wait with next to no draws unfinished is for a resolve, a copy or the
  // fence itself. No spacing of the draws shortens it, so it doesn't ask for
  // closer submissions.
  pacer.RecordWaitUs(4000.0, 3u);
  assert(pacer.CurrentThresholdDraws() == 200u);
  AdaptiveEarlySubmitPacer only_own_work;
  only_own_work.OnFrameEnd(2000u);
  only_own_work.RecordSubmitCostUs(500.0);
  only_own_work.RecordWaitUs(4000.0, 3u);
  assert(!only_own_work.HasWaitPressure());
  assert(only_own_work.CurrentThresholdDraws() == kEarlySubmitMaxDraws);

  // What a submission was recorded with is kept for as many as can be in
  // flight, and the slot of an old one isn't mistaken for it.
  const uint64_t later = 7u + AdaptiveEarlySubmitPacer::kSubmissionHistorySize;
  pacer.RecordSubmission(later, 50u);
  assert(pacer.UnfinishedDraws(6u, 8u) == 800u);
  assert(pacer.UnfinishedDraws(later - 1u, later) == 50u);

  // Frames without a wait let the price of one fade.
  for (uint32_t i = 0; i < 64u; ++i) {
    pacer.OnFrameEnd(2000u);
  }
  assert(!pacer.HasWaitPressure());
}

TbdrEarlySubmitInput ReadyInput(uint32_t draws, uint32_t threshold_draws) {
  TbdrEarlySubmitInput in{};
  in.submission_open = true;
  in.can_end_immediately = true;
  in.draws_since_submission = draws;
  in.threshold_draws = threshold_draws;
  in.now_ns = 100'000'000ULL;
  return in;
}

// vulkan_mid_frame_submission_draws and vulkan_drained_submission_draws bound
// how much of a frame the GPU gets at once. Neither the queue nor the pass has a
// say: 11.8 -> 19.6 fps in Need for Speed: Most Wanted after a drain is with the
// passes split, and 15.3 fps with the submissions 100 draws further apart.
void TestDrawLimitDependsOnNeitherQueueNorPass() {
  TbdrEarlySubmitInput in = ReadyInput(1300u, 1300u);
  in.in_flight_submissions = 5u;
  in.in_render_pass = true;
  assert(EvaluateEarlySubmit(in) == EarlySubmitDecision::kSuppress);
  assert(ShouldSubmitAtDrawLimit(in));

  // Every draw past the limit, not one in 16.
  in.draws_since_submission = 1301u;
  assert(ShouldSubmitAtDrawLimit(in));
  in.draws_since_submission = 1299u;
  assert(!ShouldSubmitAtDrawLimit(in));
  // 0 - one submission a frame.
  in.threshold_draws = 0u;
  assert(!ShouldSubmitAtDrawLimit(in));

  in = ReadyInput(1300u, 1300u);
  in.submission_open = false;
  assert(!ShouldSubmitAtDrawLimit(in));
  in = ReadyInput(1300u, 1300u);
  in.scratch_buffer_used = true;
  assert(!ShouldSubmitAtDrawLimit(in));
  in = ReadyInput(1300u, 1300u);
  in.can_end_immediately = false;
  assert(!ShouldSubmitAtDrawLimit(in));

  // The 30 a second of Mali and PanVK hold for it too.
  in = ReadyInput(1300u, 1300u);
  in.is_mali_or_panvk = true;
  in.last_mid_frame_submit_ns = in.now_ns - 10'000'000ULL;
  assert(!ShouldSubmitAtDrawLimit(in));
  in.last_mid_frame_submit_ns = in.now_ns - 40'000'000ULL;
  assert(ShouldSubmitAtDrawLimit(in));
}

// One second of a game that kicks 12 primary buffers a frame at 60 fps, a swap
// after the last: its submissions in the middle of a frame, and those of the
// buffers with something for the CPU to read (one a frame, or none).
struct KickedSecond {
  uint32_t submissions = 0;
  uint32_t read_by_cpu = 0;
};
KickedSecond PlayKickedSecond(bool is_mali_or_panvk, bool cpu_reads) {
  constexpr uint32_t kBuffers = 12u;
  constexpr uint32_t kFrames = 60u;
  KickedSecond second;
  TbdrEarlySubmitInput in;
  in.is_mali_or_panvk = is_mali_or_panvk;
  for (uint32_t i = 0; i < kFrames * kBuffers; ++i) {
    in.now_ns =
        5'000'000'000ULL + i * (1'000'000'000ULL / (kFrames * kBuffers));
    const uint32_t buffer = i % kBuffers;
    if (buffer == kBuffers - 1u) {
      in.submission_open = false;  // Ended by the swap.
      assert(!ShouldSubmitAtPrimaryBufferEnd(in, cpu_reads));
      continue;
    }
    in.submission_open = true;
    const bool has_output_for_cpu = cpu_reads && buffer == 5u;
    if (ShouldSubmitAtPrimaryBufferEnd(in, has_output_for_cpu)) {
      in.last_mid_frame_submit_ns = in.now_ns;
      ++second.submissions;
      second.read_by_cpu += has_output_for_cpu;
    }
  }
  return second;
}

// vulkan_strict_zpd_submission_draws: the guest waits for the results of its
// queries, so a full queue doesn't hold it back, but a pass isn't split for it.
void TestStrictZpdSubmitWaitsForPassNotQueue() {
  TbdrEarlySubmitInput in = ReadyInput(100u, 100u);
  in.in_flight_submissions = 5u;
  assert(EvaluateStrictZpdSubmit(in) == EarlySubmitDecision::kSubmitNow);
  in.in_render_pass = true;
  assert(EvaluateStrictZpdSubmit(in) == EarlySubmitDecision::kArmPending);

  in.draws_since_submission = 99u;
  assert(EvaluateStrictZpdSubmit(in) == EarlySubmitDecision::kSuppress);
  in = ReadyInput(100u, 0u);
  assert(EvaluateStrictZpdSubmit(in) == EarlySubmitDecision::kSuppress);
  in = ReadyInput(100u, 100u);
  in.scratch_buffer_used = true;
  assert(EvaluateStrictZpdSubmit(in) == EarlySubmitDecision::kSuppress);
}

void TestPrimaryBufferEnd() {
  // Mali and PanVK: 30 a second here too, the rest waits for the next one.
  KickedSecond second = PlayKickedSecond(true, false);
  assert(second.submissions > 0u);
  assert(second.submissions <= kMaliPanvkMaxMidFrameSubmitsPerSec);
  // But never what the CPU reads: the ring may stay empty until it has it.
  second = PlayKickedSecond(true, true);
  assert(second.read_by_cpu == 60u);
  assert(second.submissions <= 60u + kMaliPanvkMaxMidFrameSubmitsPerSec);

  // The others submit every buffer, whatever is in it.
  assert(PlayKickedSecond(false, false).submissions == 60u * 11u);
  assert(PlayKickedSecond(false, true).submissions == 60u * 11u);

  // Where the submission can't be ended, the CPU doesn't change that.
  for (int reason = 0; reason < 2; ++reason) {
    TbdrEarlySubmitInput in = ReadyInput(128u, 0u);
    assert(ShouldSubmitAtPrimaryBufferEnd(in, true));
    (reason ? in.scratch_buffer_used : in.can_end_immediately) = reason != 0;
    assert(!ShouldSubmitAtPrimaryBufferEnd(in, true));
    assert(!ShouldSubmitAtPrimaryBufferEnd(in, false));
  }
}

// The completed submission is only known as of the last query of the fences.
void TestFencesAreQueriedOnlyWhenTheQueueDecides() {
  TbdrEarlySubmitInput in = ReadyInput(128u, 96u);
  in.in_render_pass = true;
  in.in_flight_submissions = 2u;
  assert(ShouldPollForEarlySubmit(in, /*poll_allowed=*/true));
  assert(!ShouldPollForEarlySubmit(in, /*poll_allowed=*/false));
  // Already known to be starved.
  in.in_flight_submissions = 1u;
  assert(!ShouldPollForEarlySubmit(in, true));
  // Ruled out by something else, so the answer wouldn't matter.
  in = ReadyInput(129u, 96u);
  in.in_flight_submissions = 2u;
  assert(!ShouldPollForEarlySubmit(in, true));
  in = ReadyInput(80u, 96u);
  in.in_flight_submissions = 2u;
  assert(!ShouldPollForEarlySubmit(in, true));
  in = ReadyInput(128u, 96u);
  in.in_flight_submissions = 2u;
  in.can_end_immediately = false;
  assert(!ShouldPollForEarlySubmit(in, true));

  // Querying a pending fence blocks until it retires with Turnip on kgsl, so
  // there it's only done when asked for.
  assert(IsFenceStatusQueryBlocking(kVkDriverIdMesaTurnip));
  assert(!IsFenceStatusQueryBlocking(kVkDriverIdMesaPanvk));
  assert(!IsFenceStatusQueryBlocking(8u));  // Qualcomm proprietary.
  assert(!IsFenceStatusQueryBlocking(9u));  // Arm proprietary.
  assert(IsEarlySubmitPollAllowed(-1, false));
  assert(!IsEarlySubmitPollAllowed(-1, true));
  assert(!IsEarlySubmitPollAllowed(0, false));
  assert(IsEarlySubmitPollAllowed(1, true));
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

  // 6) What was armed goes out as soon as the pass is over, the scratch buffer
  // is free and ending the submission is safe.
  TbdrEarlySubmitInput armed = ReadyInput(128u, 96u);
  assert(ShouldFlushArmedEarlySubmit(true, armed));
  assert(!ShouldFlushArmedEarlySubmit(false, armed));
  armed.in_render_pass = true;
  assert(!ShouldFlushArmedEarlySubmit(true, armed));
  armed = ReadyInput(128u, 96u);
  armed.scratch_buffer_used = true;
  assert(!ShouldFlushArmedEarlySubmit(true, armed));
  armed = ReadyInput(128u, 96u);
  armed.can_end_immediately = false;
  assert(!ShouldFlushArmedEarlySubmit(true, armed));
  armed = ReadyInput(128u, 96u);
  armed.submission_open = false;
  assert(!ShouldFlushArmedEarlySubmit(true, armed));
  armed = ReadyInput(128u, 96u);
  armed.is_mali_or_panvk = true;
  armed.last_mid_frame_submit_ns = armed.now_ns - 10'000'000ULL;
  assert(!ShouldFlushArmedEarlySubmit(true, armed));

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
  // The G310 and the G510 are v10 as well: GPU_PROD_ID_MAKE(10, 4) and (10, 3)
  // in drivers/gpu/drm/panthor/panthor_hw.c of Linux.
  assert(!IsPanvkPreV10OrPreCsf("Mali-G310", "Mesa 25.0 panvk", false));
  assert(!IsPanvkPreV10OrPreCsf("Mali-G510", "Mesa 25.0 panvk", false));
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
  assert(cp_cc.find("EndSubmissionIfGpuStarved") != std::string::npos);
  assert(cp_cc.find("FlushPendingEarlySubmitIfSafe") != std::string::npos);
  assert(cp_cc.find("mali_quirks.allow_push_descriptor") != std::string::npos);

  // Whoever ends a pass goes on recording outside it (clearing the counter of
  // an occlusion query, the dispatches of a memory export batch), so the end of
  // a pass must not end the submission. The next draw does, before its setup.
  const std::string end_render_pass =
      FunctionBody(cp_cc, "void VulkanCommandProcessor::EndRenderPass() {");
  assert(end_render_pass.find("in_render_pass_ = false;") != std::string::npos);
  assert(end_render_pass.find("EarlySubmit") == std::string::npos);
  assert(end_render_pass.find("EndSubmission") == std::string::npos);

  // The limit of draws ends the submission where it's reached, and the cap on
  // render passes isn't waited out by a submit armed for the end of the pass.
  const std::string issue_draw_body =
      FunctionBody(cp_cc, "bool VulkanCommandProcessor::IssueDraw(");
  const size_t limit_pos = issue_draw_body.find("ShouldSubmitAtDrawLimit(");
  assert(limit_pos != std::string::npos);
  assert(issue_draw_body.find("EndSubmission(false);", limit_pos) !=
         std::string::npos);
  assert(issue_draw_body.find("MaybeSplitSubmissionForRenderPasses();") !=
         std::string::npos);
  assert(issue_draw_body.find("!early_submit_pending_") == std::string::npos);

  // How many submissions the limit of draws after a drain is for, as told to
  // the user.
  const size_t drained_draws_pos =
      cp_cc.find("    vulkan_drained_submission_draws, ");
  assert(drained_draws_pos != std::string::npos);
  assert(cp_cc
             .substr(drained_draws_pos,
                     cp_cc.find("\"GPU\");", drained_draws_pos) -
                         drained_draws_pos)
             .find("for the first " +
                   std::to_string(
                       xe::gpu::draw_cuts::kDrainedSubmissionPrimeWindow) +
                   " submissions after") != std::string::npos);

  // The end of a primary buffer keeps to the 30 a second of Mali, except for
  // each kind of output the guest's CPU gets from a submission.
  const std::string primary_buffer_end = FunctionBody(
      cp_cc, "void VulkanCommandProcessor::OnPrimaryBufferEnd() {");
  assert(primary_buffer_end.find("ShouldSubmitAtPrimaryBufferEnd(") !=
         std::string::npos);
  assert(primary_buffer_end.find("SubmissionHasOutputForCpu()") !=
         std::string::npos);
  const std::string output_for_cpu = FunctionBody(
      cp_cc,
      "bool VulkanCommandProcessor::SubmissionHasOutputForCpu() const {");
  for (const char* output :
       {"uma_readbacks_in_submission_", "memexport_readbacks_in_submission_",
        "memexport_last_submission_", "submission_work_.resolves",
        "has_pending_resolve_batch()", "zpd_pending_retire_handle_",
        "viz_pending_resolves_"}) {
    assert(output_for_cpu.find(output) != std::string::npos);
  }
  // The cap on render passes is what drivers can take: no rate holds it back.
  const std::string pass_cap = FunctionBody(
      cp_cc,
      "void VulkanCommandProcessor::MaybeSplitSubmissionForRenderPasses() {");
  assert(pass_cap.find("ShouldSplitSubmissionForRenderPasses(") !=
         std::string::npos);
  assert(pass_cap.find("GetEarlySubmitInput(") == std::string::npos);

  // A wait is owed to the draws it waited for, not to those recorded since.
  const std::string check_completion = FunctionBody(
      cp_cc,
      "void VulkanCommandProcessor::CheckSubmissionCompletionAndDeviceLoss(");
  assert(check_completion.find("RecordWaitUs(") != std::string::npos);
  assert(check_completion.find("draws_since_submission_") == std::string::npos);

  // The fences are queried before a full queue rules an early submit out.
  const std::string starved = FunctionBody(
      cp_cc, "void VulkanCommandProcessor::EndSubmissionIfGpuStarved() {");
  const size_t poll_pos = starved.find("PollCompletedSubmissionUpTo(");
  const size_t evaluate_pos = starved.find("EvaluateEarlySubmit(");
  assert(poll_pos != std::string::npos);
  assert(evaluate_pos != std::string::npos);
  assert(poll_pos < evaluate_pos);

  // P1-1: Within IssueDraw, FlushPendingEarlySubmitIfSafe must run only at the
  // start (outside render pass, before UseSampler / render_target_cache_->Update
  // / ConfigureShaderObjects / ConfigurePipeline) and never after pipeline or
  // shader-object configuration.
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
  const size_t use_sampler_pos = issue_draw.find("UseSampler(");
  const size_t rtc_update_pos = issue_draw.find("render_target_cache_->Update(");
  const size_t cfg_so_pos = issue_draw.find("ConfigureShaderObjects(");
  const size_t cfg_pso_pos = issue_draw.find("ConfigurePipeline(");
  assert(early_guard_pos != std::string::npos);
  assert(flush_pos != std::string::npos);
  assert(use_sampler_pos != std::string::npos);
  assert(rtc_update_pos != std::string::npos);
  assert(cfg_so_pos != std::string::npos);
  assert(cfg_pso_pos != std::string::npos);
  assert(early_guard_pos < flush_pos);
  assert(flush_pos < use_sampler_pos);
  assert(flush_pos < rtc_update_pos);
  assert(flush_pos < cfg_so_pos);
  assert(flush_pos < cfg_pso_pos);
  assert(issue_draw.find("FlushPendingEarlySubmitIfSafe", flush_pos + 1) ==
         std::string::npos);
  assert(issue_draw.find("if (early_submit_pending_)") == std::string::npos);
}

}  // namespace

int main() {
  TestAdaptiveThresholdFormula();
  TestWaitIsOwedToUnfinishedDraws();
  TestDrawLimitDependsOnNeitherQueueNorPass();
  TestStrictZpdSubmitWaitsForPassNotQueue();
  TestPrimaryBufferEnd();
  TestFencesAreQueriedOnlyWhenTheQueueDecides();
  TestTbdrPassBoundaryGateAndRateCap();
  TestMaliPanvkQuirksClassification();
  TestSourceContracts();
  return 0;
}
