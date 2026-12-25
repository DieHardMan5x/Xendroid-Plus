/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_COMMAND_PROCESSOR_TELEMETRY_H_
#define XENIA_GPU_COMMAND_PROCESSOR_TELEMETRY_H_

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>

namespace xe {
namespace gpu {

// What the host makes a thread wait for.
enum class HostWait : uint8_t {
  kNone,
  // The GPU, to complete a submission.
  kGpu,
  // The submit worker, to hand a submission to the queue.
  kSubmitWorker,
  // The submit worker, to be done with all it was given.
  kSubmitWorkerIdle,
  // The submit worker, to free a command buffer to record into.
  kSubmitWorkerBuffer,
  // Graphics pipelines, to be created.
  kPipelines,
  // The queue, to take a submission.
  kQueue,
  // The presenter, to take a frame.
  kPresenter,
  // The guest's interrupt callback, to return.
  kGuestInterrupt,

  kCount,
};

// What the thread needs it for. Bits, as one may be within another.
enum HostWaitReason : uint32_t {
  // No more than a few frames in flight.
  kHostWaitReasonFrameLimit = 1u << 0,
  kHostWaitReasonResolveReadback = 1u << 1,
  kHostWaitReasonMemexportReadback = 1u << 2,
  // An occlusion query result.
  kHostWaitReasonQuery = 1u << 3,
  // Guest fences and interrupts held until the GPU has done what they are for.
  kHostWaitReasonGuestSignal = 1u << 4,
  kHostWaitReasonPause = 1u << 5,
};
constexpr uint32_t kHostWaitReasonCount = 6;

inline const char* GetHostWaitName(HostWait wait) noexcept {
  switch (wait) {
    case HostWait::kGpu:
      return "gpu";
    case HostWait::kSubmitWorker:
      return "submit_worker";
    case HostWait::kSubmitWorkerIdle:
      return "submit_worker_idle";
    case HostWait::kSubmitWorkerBuffer:
      return "submit_worker_buffer";
    case HostWait::kPipelines:
      return "pipelines";
    case HostWait::kQueue:
      return "queue";
    case HostWait::kPresenter:
      return "presenter";
    case HostWait::kGuestInterrupt:
      return "guest_interrupt";
    default:
      return "none";
  }
}

inline const char* GetHostWaitReasonName(HostWaitReason reason) noexcept {
  switch (reason) {
    case kHostWaitReasonFrameLimit:
      return "frame_limit";
    case kHostWaitReasonResolveReadback:
      return "resolve_readback";
    case kHostWaitReasonMemexportReadback:
      return "memexport_readback";
    case kHostWaitReasonQuery:
      return "query";
    case kHostWaitReasonGuestSignal:
      return "guest_signal";
    case kHostWaitReasonPause:
      return "pause";
  }
  return "";
}

// The host wait one thread is in, for the others to read. Lock-free: written by
// that thread alone, only around what may block (HostWaitScope).
class HostWaitState {
 public:
  static constexpr uint64_t kMaxSubmission = (uint64_t(1) << 48) - 1;

  struct Value {
    HostWait wait = HostWait::kNone;
    // HostWaitReason bits.
    uint32_t reasons = 0;
    // 0 if the wait is not for one.
    uint64_t submission = 0;
  };

  Value Load() const noexcept {
    const uint64_t word = word_.load(std::memory_order_acquire);
    Value value;
    value.wait = HostWait(uint8_t(word));
    value.reasons = uint32_t(word >> kReasonsShift) & 0xFFu;
    value.submission = word >> kSubmissionShift;
    return value;
  }

 private:
  friend class HostWaitScope;
  // A single word, for the parts read to always be of the same wait.
  static constexpr uint32_t kReasonsShift = 8;
  static constexpr uint64_t kReasonsMask = uint64_t(0xFF) << kReasonsShift;
  static constexpr uint32_t kSubmissionShift = 16;
  static_assert(kHostWaitReasonCount <= 8);
  static_assert(std::atomic<uint64_t>::is_always_lock_free);
  std::atomic<uint64_t> word_{0};
};

// Until the end of the scope, the thread the state is of is in this wait, or
// waits for this reason, within whatever is around the scope.
class HostWaitScope {
 public:
  HostWaitScope(HostWaitState& state, HostWait wait,
                uint64_t submission = 0) noexcept
      : state_(state), outer_(state.word_.load(std::memory_order_relaxed)) {
    state_.word_.store((outer_ & HostWaitState::kReasonsMask) |
                           uint64_t(uint8_t(wait)) |
                           (submission << HostWaitState::kSubmissionShift),
                       std::memory_order_release);
  }
  HostWaitScope(HostWaitState& state, HostWaitReason reason) noexcept
      : state_(state), outer_(state.word_.load(std::memory_order_relaxed)) {
    state_.word_.store(
        outer_ | (uint64_t(reason) << HostWaitState::kReasonsShift),
        std::memory_order_release);
  }
  ~HostWaitScope() { state_.word_.store(outer_, std::memory_order_release); }
  HostWaitScope(const HostWaitScope&) = delete;
  HostWaitScope& operator=(const HostWaitScope&) = delete;

 private:
  HostWaitState& state_;
  const uint64_t outer_;
};

// The submission being recorded, 0 if the backend does not tell, and the last
// ones handed to the queue and completed by the GPU.
struct HostSubmissionProgress {
  uint64_t recording = 0;
  uint64_t submitted = 0;
  uint64_t completed = 0;
};

// A8 (v0.6.0): Lock-free snapshot of the currently blocking PM4 packet (zero
// cost in hot draw path — written only when entering a wait/fence loop).
struct BlockingPacketTelemetry {
  // Of the command processor's thread, and of the submit worker's.
  HostWaitState::Value host_wait;
  HostWaitState::Value submit_worker_wait;
  uint32_t opcode = 0;
  uint32_t wait_reg_mem_addr = 0;
  uint32_t wait_reg_mem_ref = 0;
  uint32_t wait_reg_mem_mask = 0;
  uint32_t wait_reg_mem_last_val = 0;
};

struct AtomicBlockingPacketTelemetry {
  HostWaitState host_wait;
  HostWaitState submit_worker_wait;
  std::atomic<uint32_t> active_opcode{0};
  std::atomic<uint32_t> wait_reg_mem_addr{0};
  std::atomic<uint32_t> wait_reg_mem_ref{0};
  std::atomic<uint32_t> wait_reg_mem_mask{0};
  std::atomic<uint32_t> wait_reg_mem_last_val{0};

  void ArmWaitRegMem(uint32_t opcode, uint32_t poll_addr, uint32_t ref,
                     uint32_t mask, uint32_t last_val) noexcept {
    wait_reg_mem_addr.store(poll_addr, std::memory_order_relaxed);
    wait_reg_mem_ref.store(ref, std::memory_order_relaxed);
    wait_reg_mem_mask.store(mask, std::memory_order_relaxed);
    wait_reg_mem_last_val.store(last_val, std::memory_order_relaxed);
    active_opcode.store(opcode, std::memory_order_release);
  }

  void UpdateWaitRegMemLastVal(uint32_t last_val) noexcept {
    wait_reg_mem_last_val.store(last_val, std::memory_order_relaxed);
  }

  void Clear() noexcept {
    active_opcode.store(0, std::memory_order_release);
  }

  BlockingPacketTelemetry Snapshot() const noexcept {
    BlockingPacketTelemetry out;
    out.host_wait = host_wait.Load();
    out.submit_worker_wait = submit_worker_wait.Load();
    out.opcode = active_opcode.load(std::memory_order_acquire);
    out.wait_reg_mem_addr = wait_reg_mem_addr.load(std::memory_order_relaxed);
    out.wait_reg_mem_ref = wait_reg_mem_ref.load(std::memory_order_relaxed);
    out.wait_reg_mem_mask = wait_reg_mem_mask.load(std::memory_order_relaxed);
    out.wait_reg_mem_last_val =
        wait_reg_mem_last_val.load(std::memory_order_relaxed);
    return out;
  }
};

// Where the command processor's thread is stuck, for the log of a thread that
// gave up waiting for it:
//   blocked_on=gpu submission=7 for=resolve_readback
//   recording=9 submitted=7 completed=6
// blocked_on is the wait, or the packet if it waits by itself, or none if the
// thread is busy (or in a wait that is not known here). submit_worker_on is the
// wait the submit worker is in, which may be what holds everything up.
inline std::string DescribeBlockedWorker(
    const BlockingPacketTelemetry& telemetry,
    const HostSubmissionProgress& progress) {
  char text[160];
  std::string out;
  auto append_wait = [&](const char* key, const HostWaitState::Value& value,
                         const char* name) {
    out += key;
    out += name;
    if (value.submission) {
      std::snprintf(text, sizeof(text), " submission=%llu",
                    static_cast<unsigned long long>(value.submission));
      out += text;
    }
    const char* separator = " for=";
    for (uint32_t i = 0; i < kHostWaitReasonCount; ++i) {
      if (value.reasons & (1u << i)) {
        out += separator;
        out += GetHostWaitReasonName(HostWaitReason(1u << i));
        separator = ",";
      }
    }
  };
  append_wait("blocked_on=", telemetry.host_wait,
              telemetry.host_wait.wait == HostWait::kNone && telemetry.opcode
                  ? "packet"
                  : GetHostWaitName(telemetry.host_wait.wait));
  if (telemetry.opcode) {
    std::snprintf(text, sizeof(text),
                  " blocking_opcode=0x%02X wrm_addr=0x%08X wrm_ref=0x%08X "
                  "wrm_mask=0x%08X wrm_last_val=0x%08X",
                  telemetry.opcode, telemetry.wait_reg_mem_addr,
                  telemetry.wait_reg_mem_ref, telemetry.wait_reg_mem_mask,
                  telemetry.wait_reg_mem_last_val);
    out += text;
  }
  if (progress.recording) {
    std::snprintf(text, sizeof(text),
                  " recording=%llu submitted=%llu completed=%llu",
                  static_cast<unsigned long long>(progress.recording),
                  static_cast<unsigned long long>(progress.submitted),
                  static_cast<unsigned long long>(progress.completed));
    out += text;
  }
  if (telemetry.submit_worker_wait.wait != HostWait::kNone) {
    append_wait(" submit_worker_on=", telemetry.submit_worker_wait,
                GetHostWaitName(telemetry.submit_worker_wait.wait));
  }
  return out;
}

}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_COMMAND_PROCESSOR_TELEMETRY_H_
