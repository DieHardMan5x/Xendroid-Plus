/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_VULKAN_SUBMISSION_WAITS_H_
#define XENIA_GPU_VULKAN_SUBMISSION_WAITS_H_

#include <cstddef>
#include <cstdint>

#include "xenia/gpu/command_processor_telemetry.h"

// The waits of the command processor's thread for its submissions, each known
// to whoever waits for that thread (CommandProcessor::Pause). Timeline is
// ui::vulkan::VulkanGPUCompletionTimeline and Ring is
// submit_worker::SpscSlotRing, templates for the tests to need no device.

namespace xe {
namespace gpu {
namespace vulkan {
namespace submission_waits {

// Until the submit worker has handed the submission to the queue.
template <typename Timeline>
bool AwaitSubmitted(Timeline& timeline, uint64_t submission,
                    HostWaitState& state) {
  HostWaitScope wait(state, HostWait::kSubmitWorker, submission);
  return timeline.WaitUntilSubmitted(submission);
}

// Until the GPU has completed the submission.
template <typename Timeline>
bool AwaitCompleted(Timeline& timeline, uint64_t submission,
                    HostWaitState& state) {
  if (timeline.GetCompletedSubmissionFromLastUpdate() >= submission) {
    // Not a wait.
    return timeline.AwaitSubmissionAndUpdateCompleted(submission);
  }
  if (timeline.GetSubmittedSubmission() < submission) {
    // The timeline would wait for this too, but it is not the GPU's fault.
    AwaitSubmitted(timeline, submission, state);
  }
  HostWaitScope wait(state, HostWait::kGpu, submission);
  return timeline.AwaitSubmissionAndUpdateCompleted(submission);
}

// Until the submit worker has a command buffer to spare.
template <typename Ring>
bool AcquireWritableSlot(Ring& ring, size_t& slot_index_out,
                         HostWaitState& state) {
  HostWaitScope wait(state, HostWait::kSubmitWorkerBuffer);
  return ring.AcquireWritableSlot(slot_index_out);
}

// Until the submit worker has nothing left to do.
template <typename Ring>
void AwaitIdle(Ring& ring, HostWaitState& state) {
  HostWaitScope wait(state, HostWait::kSubmitWorkerIdle);
  ring.WaitUntilIdle();
}

}  // namespace submission_waits
}  // namespace vulkan
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_VULKAN_SUBMISSION_WAITS_H_
