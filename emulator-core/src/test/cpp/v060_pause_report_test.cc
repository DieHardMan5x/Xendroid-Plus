// SPDX-License-Identifier: BSD-3-Clause
// What CommandProcessor::Pause logs when the command processor's thread does
// not get to the pause in time: where that thread is stuck. The thread here
// runs the waits of the Vulkan backend (submission_waits.h, over the submit
// worker's own ring), on a GPU and a submit worker that don't answer until the
// test lets them, and then the pause, as Pause makes it do. The packet that
// waits by itself, PM4_WAIT_REG_MEM, is in v060_pm4_drain_test.cc.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wattributes"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunknown-pragmas"
#pragma GCC diagnostic ignored "-Wunused-function"
#if !defined(__clang__) && __GNUC__ >= 14
#pragma GCC diagnostic ignored "-Wtemplate-id-cdtor"
#endif
#include "xenia/base/threading.h"
#pragma GCC diagnostic pop
#include "xenia/gpu/command_processor_telemetry.h"
#include "xenia/gpu/vulkan/submission_waits.h"
#include "xenia/gpu/vulkan/vulkan_submit_worker.h"

namespace {

using namespace xe::gpu;
using namespace xe::gpu::vulkan;

int failures = 0;

#define CHECK_EQ(actual, expected)                                      \
  do {                                                                  \
    const std::string actual_value = (actual);                          \
    const std::string expected_value = (expected);                      \
    if (actual_value != expected_value) {                               \
      ++failures;                                                       \
      std::fprintf(stderr, "line %d:\n  is       \"%s\"\n  expected \"%s\"\n", \
                   __LINE__, actual_value.c_str(), expected_value.c_str()); \
    }                                                                   \
  } while (0)

#define CHECK_TRUE(expression)                                    \
  do {                                                            \
    if (!(expression)) {                                          \
      ++failures;                                                 \
      std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); \
    }                                                             \
  } while (0)

// The command processor's thread, running one thing before it can get to the
// pause.
class Worker {
 public:
  explicit Worker(std::function<void(Worker&)> work)
      : thread_([this, work = std::move(work)] {
          work(*this);
          pause_fence_.Signal();
        }) {}
  ~Worker() { thread_.join(); }

  // What the pause says once it gives up waiting for the thread, or nothing if
  // the thread got there. Gives the thread the time to get to where it is
  // expected to be stuck.
  std::string Pause(const std::string& expected,
                    const HostSubmissionProgress& progress = {}) {
    std::string report;
    for (uint32_t i = 0; i < 500 && report != expected; ++i) {
      if (pause_fence_.WaitFor(std::chrono::milliseconds(10))) {
        return {};
      }
      report = DescribeBlockedWorker(telemetry.Snapshot(), progress);
    }
    return report;
  }

  bool ReachesPause() {
    return pause_fence_.WaitFor(std::chrono::milliseconds(10000));
  }

  AtomicBlockingPacketTelemetry telemetry;

 private:
  xe::threading::Fence pause_fence_;
  std::thread thread_;
};

// With the functions of VulkanGPUCompletionTimeline that the waits need, and a
// submit worker and a GPU that get to what the test says.
class Timeline {
 public:
  uint64_t GetCompletedSubmissionFromLastUpdate() const { return completed_; }
  uint64_t GetSubmittedSubmission() const { return submitted_; }
  bool WaitUntilSubmitted(uint64_t submission) {
    std::unique_lock<std::mutex> lock(mutex_);
    cond_.wait(lock, [&] { return submitted_ >= submission; });
    return true;
  }
  bool AwaitSubmissionAndUpdateCompleted(uint64_t submission) {
    std::unique_lock<std::mutex> lock(mutex_);
    cond_.wait(lock, [&] { return gpu_completed_ >= submission; });
    completed_ = gpu_completed_;
    return true;
  }
  void Submit(uint64_t submission) { Reach(submitted_, submission); }
  void CompleteOnGpu(uint64_t submission) { Reach(gpu_completed_, submission); }

 private:
  void Reach(std::atomic<uint64_t>& progress, uint64_t submission) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      progress = submission;
    }
    cond_.notify_all();
  }

  uint64_t completed_ = 5;
  std::mutex mutex_;
  std::condition_variable cond_;
  std::atomic<uint64_t> submitted_{7};
  std::atomic<uint64_t> gpu_completed_{5};
};

constexpr HostSubmissionProgress kProgress = {
    .recording = 10, .submitted = 7, .completed = 5};
#define PROGRESS "recording=10 submitted=7 completed=5"

#define CHECK_PAUSE(worker, expected, ...) \
  CHECK_EQ((worker).Pause(expected, ##__VA_ARGS__), expected)

void TestGpuHung() {
  Timeline timeline;
  Worker worker([&](Worker& self) {
    HostWaitScope reason(self.telemetry.host_wait,
                         kHostWaitReasonResolveReadback);
    submission_waits::AwaitCompleted(timeline, 7, self.telemetry.host_wait);
  });
  CHECK_PAUSE(worker,
              "blocked_on=gpu submission=7 for=resolve_readback " PROGRESS,
              kProgress);
  timeline.CompleteOnGpu(7);
  CHECK_TRUE(worker.ReachesPause());
  CHECK_EQ(DescribeBlockedWorker(worker.telemetry.Snapshot(), kProgress),
           "blocked_on=none " PROGRESS);
}

// The GPU can't be what holds up what it has not been given yet.
void TestGpuWaitStillWithSubmitWorker() {
  Timeline timeline;
  Worker worker([&](Worker& self) {
    HostWaitScope reason(self.telemetry.host_wait, kHostWaitReasonQuery);
    submission_waits::AwaitCompleted(timeline, 9, self.telemetry.host_wait);
  });
  CHECK_PAUSE(worker, "blocked_on=submit_worker submission=9 for=query");
  timeline.Submit(9);
  CHECK_PAUSE(worker, "blocked_on=gpu submission=9 for=query");
  timeline.CompleteOnGpu(9);
  CHECK_TRUE(worker.ReachesPause());
}

// Nothing to wait for: what is completed already is not a wait.
void TestGpuDone() {
  struct DoneTimeline {
    const HostWaitState& state;
    bool armed = false;
    uint64_t GetCompletedSubmissionFromLastUpdate() const { return 5; }
    uint64_t GetSubmittedSubmission() const { return 5; }
    bool WaitUntilSubmitted(uint64_t) { return true; }
    bool AwaitSubmissionAndUpdateCompleted(uint64_t) {
      armed = state.Load().wait != HostWait::kNone;
      return true;
    }
  };
  AtomicBlockingPacketTelemetry telemetry;
  DoneTimeline timeline{telemetry.host_wait};
  CHECK_TRUE(
      submission_waits::AwaitCompleted(timeline, 5, telemetry.host_wait));
  CHECK_TRUE(!timeline.armed);
}

// The submission is with the submit worker, stuck in turn.
void TestSubmitWorkerStuck() {
  submit_worker::SubmissionTimelineState timeline;
  Worker worker([&](Worker& self) {
    submission_waits::AwaitSubmitted(timeline, 9, self.telemetry.host_wait);
  });
  {
    // Of the submit worker's thread, which the test is here.
    HostWaitScope wait(worker.telemetry.submit_worker_wait,
                       HostWait::kPipelines, 8);
    CHECK_PAUSE(worker,
                "blocked_on=submit_worker submission=9 " PROGRESS
                " submit_worker_on=pipelines submission=8",
                kProgress);
  }
  CHECK_PAUSE(worker, "blocked_on=submit_worker submission=9 " PROGRESS,
              kProgress);
  timeline.MarkSubmitted(9);
  CHECK_TRUE(worker.ReachesPause());
}

// No command buffer left to record into: the submit worker has them all.
void TestSubmitRingFull() {
  submit_worker::SpscSlotRing<> ring;
  for (size_t i = 0; i < ring.capacity(); ++i) {
    size_t slot;
    CHECK_TRUE(ring.AcquireWritableSlot(slot));
    ring.CommitWritableSlot();
  }
  std::atomic<bool> acquired{false};
  Worker worker([&](Worker& self) {
    size_t slot;
    acquired = submission_waits::AcquireWritableSlot(ring, slot,
                                                     self.telemetry.host_wait);
  });
  CHECK_PAUSE(worker, "blocked_on=submit_worker_buffer");
  ring.ReleaseReadableSlot();
  CHECK_TRUE(worker.ReachesPause());
  CHECK_TRUE(acquired);
}

// The pause itself waits: for the submit worker to be done.
void TestPauseDrainsSubmitWorker() {
  submit_worker::SpscSlotRing<> ring;
  size_t slot;
  CHECK_TRUE(ring.AcquireWritableSlot(slot));
  ring.CommitWritableSlot();
  Worker worker([&](Worker& self) {
    HostWaitScope reason(self.telemetry.host_wait, kHostWaitReasonPause);
    submission_waits::AwaitIdle(ring, self.telemetry.host_wait);
  });
  CHECK_PAUSE(worker, "blocked_on=submit_worker_idle for=pause");
  ring.ReleaseReadableSlot();
  ring.MarkWorkerChunkComplete();
  CHECK_TRUE(worker.ReachesPause());
}

// Waits within waits: the innermost one is where the thread is, and everything
// around it is what that is for.
void TestNested() {
  AtomicBlockingPacketTelemetry telemetry;
  auto describe = [&] {
    return DescribeBlockedWorker(telemetry.Snapshot(), {});
  };
  CHECK_EQ(describe(), "blocked_on=none");
  {
    HostWaitScope pause(telemetry.host_wait, kHostWaitReasonPause);
    CHECK_EQ(describe(), "blocked_on=none for=pause");
    {
      HostWaitScope signal(telemetry.host_wait, kHostWaitReasonGuestSignal);
      HostWaitScope memexport(telemetry.host_wait,
                              kHostWaitReasonMemexportReadback);
      HostWaitScope gpu(telemetry.host_wait, HostWait::kGpu, 1234);
      CHECK_EQ(describe(),
               "blocked_on=gpu submission=1234 "
               "for=memexport_readback,guest_signal,pause");
      {
        HostWaitScope pipelines(telemetry.host_wait, HostWait::kPipelines);
        CHECK_EQ(describe(),
                 "blocked_on=pipelines "
                 "for=memexport_readback,guest_signal,pause");
      }
      CHECK_EQ(describe(),
               "blocked_on=gpu submission=1234 "
               "for=memexport_readback,guest_signal,pause");
    }
    CHECK_EQ(describe(), "blocked_on=none for=pause");
  }
  CHECK_EQ(describe(), "blocked_on=none");
}

// A packet that waits, alone and while the host waits for what it needs.
void TestPacket() {
  AtomicBlockingPacketTelemetry telemetry;
  auto describe = [&] {
    return DescribeBlockedWorker(telemetry.Snapshot(), {});
  };
  telemetry.ArmWaitRegMem(0x3C, 0x00102030, 1, 0xFFFFFFFF, 0);
  CHECK_EQ(describe(),
           "blocked_on=packet blocking_opcode=0x3C wrm_addr=0x00102030 "
           "wrm_ref=0x00000001 wrm_mask=0xFFFFFFFF wrm_last_val=0x00000000");
  {
    HostWaitScope query(telemetry.host_wait, kHostWaitReasonQuery);
    HostWaitScope gpu(telemetry.host_wait, HostWait::kGpu, 3);
    CHECK_EQ(describe(),
             "blocked_on=gpu submission=3 for=query blocking_opcode=0x3C "
             "wrm_addr=0x00102030 wrm_ref=0x00000001 wrm_mask=0xFFFFFFFF "
             "wrm_last_val=0x00000000");
  }
  telemetry.Clear();
  CHECK_EQ(describe(), "blocked_on=none");
}

// Every wait has a name of its own, and so has every reason.
void TestNames() {
  AtomicBlockingPacketTelemetry telemetry;
  std::string seen = "|";
  for (uint32_t i = 1; i < uint32_t(HostWait::kCount); ++i) {
    // The longest submission there can be, next to every reason.
    HostWaitScope wait(telemetry.host_wait, HostWait(i),
                       HostWaitState::kMaxSubmission);
    const HostWaitState::Value value = telemetry.host_wait.Load();
    CHECK_TRUE(value.wait == HostWait(i));
    CHECK_TRUE(value.submission == HostWaitState::kMaxSubmission);
    const std::string name = GetHostWaitName(value.wait);
    CHECK_TRUE(!name.empty() && name != "none");
    CHECK_TRUE(seen.find("|" + name + "|") == std::string::npos);
    seen += name + "|";
  }
  for (uint32_t i = 0; i < kHostWaitReasonCount; ++i) {
    HostWaitScope wait(telemetry.host_wait, HostWait::kGuestInterrupt,
                       HostWaitState::kMaxSubmission);
    HostWaitScope reason(telemetry.host_wait, HostWaitReason(1u << i));
    const HostWaitState::Value value = telemetry.host_wait.Load();
    CHECK_TRUE(value.wait == HostWait::kGuestInterrupt);
    CHECK_TRUE(value.reasons == 1u << i);
    CHECK_TRUE(value.submission == HostWaitState::kMaxSubmission);
    const std::string name = GetHostWaitReasonName(HostWaitReason(1u << i));
    CHECK_TRUE(!name.empty());
    CHECK_TRUE(seen.find("|" + name + "|") == std::string::npos);
    seen += name + "|";
  }
}

}  // namespace

int main() {
  TestGpuHung();
  TestGpuWaitStillWithSubmitWorker();
  TestGpuDone();
  TestSubmitWorkerStuck();
  TestSubmitRingFull();
  TestPauseDrainsSubmitWorker();
  TestNested();
  TestPacket();
  TestNames();
  if (failures) {
    std::fprintf(stderr, "v060_pause_report_test: %d failed\n", failures);
    return 1;
  }
  std::printf("v060_pause_report_test: PASS\n");
  return 0;
}
