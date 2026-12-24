/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_NET_P2P_ROUND_TRIP_H_
#define XENIA_KERNEL_NET_P2P_ROUND_TRIP_H_

#include <cstdint>
#include <optional>

namespace xe {
namespace kernel {
namespace net {

// The round trip to one P2P peer: it gets a stamp of our clock and sends it
// back. Every time here is in microseconds of that clock.
class P2pRoundTrip {
 public:
  static constexpr uint64_t kPingInterval = 1'000'000;
  // The last answer says nothing of a peer that has been quiet for longer.
  static constexpr uint64_t kValidFor = 5'000'000;
  static constexpr uint64_t kLongest = 10'000'000;

  // Whether a ping goes out now: one per interval, however often it is asked.
  bool TakeTurn(uint64_t now) {
    if (pinged_at_ && now - *pinged_at_ < kPingInterval) {
      return false;
    }
    pinged_at_ = now;
    return true;
  }

  void OnPong(uint64_t stamp, uint64_t now) {
    // The peer may send anything. A stamp of the future wraps around.
    const uint64_t round_trip = now - stamp;
    if (round_trip > kLongest) {
      return;
    }
    round_trip_ = round_trip;
    answered_at_ = now;
  }

  // Nothing while the peer hasn't answered: it may be of a version that can't.
  std::optional<uint32_t> Milliseconds(uint64_t now) const {
    if (!answered_at_ || now - *answered_at_ > kValidFor) {
      return std::nullopt;
    }
    return static_cast<uint32_t>((round_trip_ + 500) / 1000);
  }

 private:
  std::optional<uint64_t> pinged_at_;
  std::optional<uint64_t> answered_at_;
  uint64_t round_trip_ = 0;
};

}  // namespace net
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_NET_P2P_ROUND_TRIP_H_
