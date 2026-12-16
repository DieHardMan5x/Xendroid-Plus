/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_NET_SESSION_HEARTBEAT_SCHEDULER_H_
#define XENIA_KERNEL_NET_SESSION_HEARTBEAT_SCHEDULER_H_

#include <algorithm>
#include <cstdint>
#include <mutex>

namespace xe {
namespace kernel {
namespace net {

// Pause-aware 5-minute hosted session heartbeat scheduler with exponential
// backoff on network failure and immediate fire upon resume from Android
// background/pause (AdrianCassar/xenia-canary af2b62c23).
class SessionHeartbeatScheduler {
 public:
  static constexpr uint32_t kSteadyIntervalSeconds = 300;
  static constexpr uint32_t kInitialBackoffSeconds = 30;
  static constexpr uint32_t kMaxBackoffSeconds = 300;

  static uint32_t BackoffSecondsForFailures(uint32_t consecutive_failures) {
    if (consecutive_failures == 0) {
      return kSteadyIntervalSeconds;
    }
    const uint32_t shift = std::min(consecutive_failures - 1, uint32_t{4});
    return std::min(kInitialBackoffSeconds << shift, kMaxBackoffSeconds);
  }

  bool ShouldSend(uint32_t tick_seconds, bool is_paused,
                  bool connected_to_server, bool has_hosted_live_session) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!connected_to_server) {
      ResetLocked();
      return false;
    }
    if (is_paused) {
      paused_ = true;
      return false;
    }
    const bool resumed_from_pause = paused_;
    paused_ = false;
    if (!has_hosted_live_session) {
      elapsed_seconds_ = 0;
      consecutive_failures_ = 0;
      has_sent_once_ = false;
      return false;
    }
    if (resumed_from_pause || !has_sent_once_) {
      elapsed_seconds_ = 0;
      return true;
    }
    elapsed_seconds_ += tick_seconds;
    const uint32_t required = BackoffSecondsForFailures(consecutive_failures_);
    if (elapsed_seconds_ >= required) {
      elapsed_seconds_ = 0;
      return true;
    }
    return false;
  }

  void RecordResult(bool ok) {
    std::lock_guard<std::mutex> lock(mutex_);
    has_sent_once_ = true;
    elapsed_seconds_ = 0;
    if (ok) {
      consecutive_failures_ = 0;
    } else if (consecutive_failures_ < 32) {
      ++consecutive_failures_;
    }
  }

  void Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    ResetLocked();
  }

 private:
  void ResetLocked() {
    elapsed_seconds_ = 0;
    consecutive_failures_ = 0;
    paused_ = false;
    has_sent_once_ = false;
  }

  std::mutex mutex_;
  uint32_t elapsed_seconds_ = 0;
  uint32_t consecutive_failures_ = 0;
  bool paused_ = false;
  bool has_sent_once_ = false;
};

}  // namespace net
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_NET_SESSION_HEARTBEAT_SCHEDULER_H_
