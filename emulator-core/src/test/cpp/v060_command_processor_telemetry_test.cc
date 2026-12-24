// Pure C++20 unit & source-contract tests for Xendroid+ 0.6.0 A6 & A8:
// - A6: Graceful VK_ERROR_DEVICE_LOST exit code/report, Adreno 8xx/Turnip
//   resolve burst cap (default 24), FH2 quirk cleanup.
// - A8: Lock-free 5-atomic CommandProcessor WAIT_REG_MEM telemetry,
//   ReadVIZQueryStatus (250e02169) with occlusion_query_viz=false, and
//   gpu_skip_type2_nop_runs integration with pm4_nop_skipper.h. What the log of
//   a pause that times out makes of it is in v060_pause_report_test.cc.

#include "xenia/gpu/command_processor_telemetry.h"
#include "xenia/gpu/pm4_nop_skipper.h"
#include "xenia/gpu/vulkan/vulkan_driver_quirks.h"
#include "xenia/gpu/vulkan/vulkan_submit_worker.h"

#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace xe::gpu;
using namespace xe::gpu::vulkan;
using xe::gpu::vulkan::submit_worker::SubmissionTimelineState;

std::string ReadFileText(const std::string& path) {
  std::ifstream ifs(path);
  assert(ifs.is_open() && "Failed to open source file for contract test");
  std::ostringstream oss;
  oss << ifs.rdbuf();
  return oss.str();
}

void TestAdreno8xxResolveBurstCap() {
  // Auto (-1): Turnip + Adreno 830/825/840 gets 24 resolves per submission.
  assert(IsAdreno8xxDeviceName("Turnip Adreno (TM) 830"));
  assert(IsAdreno8xxDeviceName("Adreno 825"));
  assert(IsAdreno8xxDeviceName("Qualcomm A840"));
  assert(!IsAdreno8xxDeviceName("Turnip Adreno (TM) 750"));
  assert(!IsAdreno8xxDeviceName("Mali-G715"));
  assert(!IsAdreno8xxDeviceName(nullptr));

  assert(EffectiveSubmissionMaxResolves(kVkDriverIdMesaTurnip,
                                        "Turnip Adreno (TM) 830", -1) == 24u);
  assert(EffectiveSubmissionMaxResolves(kVkDriverIdMesaTurnip,
                                        "Turnip Adreno (TM) 750", -1) == 0u);
  assert(EffectiveSubmissionMaxResolves(kVkDriverIdQualcommProprietary,
                                        "Adreno (TM) 830", -1) == 0u);
  // Explicit cvar overrides auto policy.
  assert(EffectiveSubmissionMaxResolves(kVkDriverIdMesaTurnip,
                                        "Turnip Adreno (TM) 830", 0) == 0u);
  assert(EffectiveSubmissionMaxResolves(kVkDriverIdMesaTurnip,
                                        "Turnip Adreno (TM) 830", 16) == 16u);
  assert(EffectiveSubmissionMaxResolves(kVkDriverIdArmProprietary,
                                        "Mali-G720", 32) == 32u);
}

void TestSubmissionTimelineDeviceLost() {
  SubmissionTimelineState timeline;
  assert(!timeline.HasError());
  assert(!timeline.IsDeviceLost());
  assert(timeline.failed_submission() == 0u);

  timeline.MarkSubmissionFailed(/*submission_index=*/42u, /*err_code=*/-4);
  assert(timeline.HasError());
  assert(timeline.IsDeviceLost());
  assert(timeline.failed_submission() == 42u);
  assert(timeline.error_code() == -4);
  // WaitUntilSubmitted must wake immediately and return false on error.
  assert(!timeline.WaitUntilSubmitted(42u));

  timeline.ResetError();
  assert(!timeline.HasError());
  assert(!timeline.IsDeviceLost());
  assert(timeline.failed_submission() == 0u);

  // Non-device-lost error (-1 = VK_ERROR_OUT_OF_HOST_MEMORY) is not DeviceLost.
  timeline.MarkSubmissionFailed(50u, -1);
  assert(timeline.HasError());
  assert(!timeline.IsDeviceLost());
  assert(timeline.failed_submission() == 50u);
}

void TestPm4NopSkipperContract() {
  auto to_be = [](uint32_t host_word) -> uint32_t {
    return ((host_word & 0x000000FFu) << 24) |
           ((host_word & 0x0000FF00u) << 8) |
           ((host_word & 0x00FF0000u) >> 8) |
           ((host_word & 0xFF000000u) >> 24);
  };
  // 10 Type-2 NOPs / zeros followed by a Type-3 packet.
  std::vector<uint32_t> stream;
  for (int i = 0; i < 6; ++i) {
    stream.push_back(to_be(0x80000000u));
  }
  for (int i = 0; i < 4; ++i) {
    stream.push_back(to_be(0x00000000u));
  }
  stream.push_back(to_be(0xC0001000u));  // Type-3 NOP

  const size_t stream_bytes = stream.size() * sizeof(uint32_t);
  const Pm4NopSkipDecision skipped = PlanType2OrZeroNopSkip(
      stream.data(), stream_bytes, /*linear_bytes_to_wrap=*/400,
      /*cvar_enabled=*/true, /*trace_writer_open=*/false,
      /*disasm_enabled=*/false);
  assert(!skipped.bypassed);
  assert(skipped.words_to_skip == 10u);

  // Respects linear wrap / RPTR writeback stride cap (16 bytes = 4 words).
  const Pm4NopSkipDecision capped = PlanType2OrZeroNopSkip(
      stream.data(), stream_bytes, /*linear_bytes_to_wrap=*/16,
      /*cvar_enabled=*/true, /*trace_writer_open=*/false,
      /*disasm_enabled=*/false);
  assert(!capped.bypassed);
  assert(capped.words_to_skip == 4u);

  // Bypassed when tracing, disasm, or cvar disabled.
  assert(PlanType2OrZeroNopSkip(stream.data(), stream_bytes, 400, true, true,
                                false)
             .bypassed);
  assert(PlanType2OrZeroNopSkip(stream.data(), stream_bytes, 400, true, false,
                                true)
             .bypassed);
  assert(PlanType2OrZeroNopSkip(stream.data(), stream_bytes, 400, false, false,
                                false)
             .bypassed);

  const uint32_t synthetic =
      EncodeSyntheticSkippedNopPacket(skipped.words_to_skip);
  assert((synthetic >> 30) == 2u);
  assert((synthetic & 0x3FFFFFFFu) == 10u);
}

void TestLockFreeBlockingPacketTelemetry() {
  AtomicBlockingPacketTelemetry t;
  // Simulate entering !matched WAIT_REG_MEM spin then clearing on exit.
  t.ArmWaitRegMem(/*opcode=*/0x3Cu, /*poll_addr=*/0x00102030u, /*ref=*/1u,
                  /*mask=*/0xFFFFFFFFu, /*last_val=*/0u);
  auto snap = t.Snapshot();
  assert(snap.opcode == 0x3Cu);
  assert(snap.wait_reg_mem_addr == 0x00102030u);
  assert(snap.wait_reg_mem_ref == 1u);
  assert(snap.wait_reg_mem_mask == 0xFFFFFFFFu);
  assert(snap.wait_reg_mem_last_val == 0u);
  t.UpdateWaitRegMemLastVal(0x1234u);
  assert(t.Snapshot().wait_reg_mem_last_val == 0x1234u);
  t.Clear();
  assert(t.Snapshot().opcode == 0u);
}

// Every such call is within a HostWaitScope opened before it in the function.
void AssertWaitsAreArmed(const std::string& source, const std::string& call) {
  size_t position = source.find(call);
  assert(position != std::string::npos);
  for (; position != std::string::npos;
       position = source.find(call, position + 1)) {
    const size_t scope = source.rfind("HostWaitScope", position);
    const size_t previous_function = source.rfind("\n}", position);
    const bool armed = scope != std::string::npos &&
                       (previous_function == std::string::npos ||
                        scope > previous_function);
    if (!armed) {
      std::fprintf(stderr, "Not known to be a wait: %s\n",
                   source.substr(position, 200).c_str());
    }
    assert(armed);
  }
}

void TestSourceContracts(const std::string& cpp_root) {
  const std::string gs_h =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/graphics_system.h");
  const std::string gs_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/graphics_system.cc");
  const std::string cp_h =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/command_processor.h");
  const std::string cp_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/command_processor.cc");
  const std::string pm4_h = ReadFileText(
      cpp_root + "/xenia/src/xenia/gpu/pm4_command_processor_implement.h");
  const std::string vcp_cc = ReadFileText(
      cpp_root + "/xenia/src/xenia/gpu/vulkan/vulkan_command_processor.cc");
  const std::string vpc_cc = ReadFileText(
      cpp_root + "/xenia/src/xenia/gpu/vulkan/vulkan_pipeline_cache.cc");
  const std::string quirks_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/game_quirks.cc");
  const std::string gpu_flags_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/gpu_flags.cc");

  // A6: Graceful device lost exit (no FatalError/SIGABRT) + structured report.
  assert(gs_h.find("kExitCodeGpuDeviceLost = 86") != std::string::npos);
  assert(gs_cc.find("FlushAllLogsBeforeAbort()") != std::string::npos);
  assert(gs_cc.find("std::_Exit(kExitCodeGpuDeviceLost)") != std::string::npos);
  assert(vcp_cc.find("WriteDeviceLostDiagnosticReport(") != std::string::npos);
  assert(vcp_cc.find("vulkan_submission_max_resolves") != std::string::npos);
  assert(vcp_cc.find("ResolveBurstSplitGuard") != std::string::npos);

  // A6: Forza Horizon 2 (0x4D530AA4) must no longer set spirv_ps_relaxed_math
  // or host_alpha_to_coverage.
  const size_t fh2_pos = quirks_cc.find("0x4D530AA4");
  assert(fh2_pos != std::string::npos);
  const size_t fh2_end = quirks_cc.find("},", fh2_pos);
  assert(fh2_end != std::string::npos);
  const std::string fh2_block = quirks_cc.substr(fh2_pos, fh2_end - fh2_pos);
  assert(fh2_block.find("spirv_ps_relaxed_math") == std::string::npos);
  assert(fh2_block.find("host_alpha_to_coverage") == std::string::npos);

  // A8: 5 lock-free atomics via AtomicBlockingPacketTelemetry + Pause dump +
  // ReadVIZQueryStatus + occlusion_query_viz kept false + gpu_skip_type2_nop_runs wired.
  assert(cp_h.find("blocking_packet_telemetry_") != std::string::npos);
  // In the periodic report of the frames.
  assert(cp_cc.find("s.nop_skips.skipped_words / f") != std::string::npos);
  assert(cp_h.find("ReadVIZQueryStatus(") != std::string::npos);
  assert(cp_cc.find("SnapshotBlockingPacketTelemetry()") != std::string::npos);
  assert(cp_cc.find("DescribeBlockedWorker(") != std::string::npos);
  assert(pm4_h.find("blocking_packet_telemetry_.ArmWaitRegMem(") !=
         std::string::npos);
  // Whatever may keep the command processor's thread or the submit worker from
  // going on is known to the log of a pause that times out.
  AssertWaitsAreArmed(vcp_cc, "completion_timeline_.WaitUntilSubmitted(");
  AssertWaitsAreArmed(vcp_cc, "completion_timeline_.PollPendingFences(");
  AssertWaitsAreArmed(vcp_cc, "completion_timeline_.AcquireFenceAndSubmit(");
  AssertWaitsAreArmed(vcp_cc, "completion_timeline_.SubmitReservedSubmission(");
  AssertWaitsAreArmed(vcp_cc, "presenter->RefreshGuestOutput(");
  AssertWaitsAreArmed(cp_cc, "graphics_system_->DispatchInterruptCallback(");
  AssertWaitsAreArmed(vpc_cc, "xe::threading::Wait(creation_completion_event_");
  AssertWaitsAreArmed(vpc_cc, "creation_done_cond_.wait");
  // Only through submission_waits.h, which arms them.
  assert(vcp_cc.find(".AwaitSubmissionAndUpdateCompleted(") ==
         std::string::npos);
  assert(vcp_cc.find("submit_ring_.AcquireWritableSlot(") == std::string::npos);
  assert(vcp_cc.find("submit_ring_.WaitUntilIdle(") == std::string::npos);
  assert(pm4_h.find("PlanType2OrZeroNopSkip(") != std::string::npos);
  assert(pm4_h.find("gpu_skip_type2_nop_runs") != std::string::npos);
  assert(pm4_h.find("ReadVIZQueryStatus(reg_addr)") != std::string::npos);
  assert(cp_cc.find("occlusion_query_viz, false,") != std::string::npos);
  assert(gpu_flags_cc.find("gpu_skip_type2_nop_runs, true,") !=
         std::string::npos);
}

}  // namespace

int main(int argc, char** argv) {
  TestAdreno8xxResolveBurstCap();
  TestSubmissionTimelineDeviceLost();
  TestPm4NopSkipperContract();
  TestLockFreeBlockingPacketTelemetry();
  if (argc > 1) {
    TestSourceContracts(argv[1]);
  }
  std::printf("v060_command_processor_telemetry_test: PASS\n");
  return 0;
}
