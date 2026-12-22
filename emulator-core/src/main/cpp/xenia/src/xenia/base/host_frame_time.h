/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_HOST_FRAME_TIME_H_
#define XENIA_BASE_HOST_FRAME_TIME_H_

#include <atomic>
#include <cstdint>

namespace xe {

namespace detail {
// Frames in the low 20 bits, their microseconds above: one atomic, so a reader
// never gets one without the other.
inline std::atomic<uint64_t> host_frame_time_totals{0};
}  // namespace detail

// The command processor adds each frame's swap-to-swap time.
inline void PublishHostFrameTime(uint64_t frame_ns) {
  detail::host_frame_time_totals.fetch_add(((frame_ns / 1000) << 20) + 1,
                                           std::memory_order_relaxed);
}

inline uint64_t GetHostFrameTimeTotals() {
  return detail::host_frame_time_totals.load(std::memory_order_relaxed);
}

// Mean time of the frames between two GetHostFrameTimeTotals (up to a million
// frames apart), 0 if there were none.
inline uint64_t MeanHostFrameTimeNs(uint64_t since, uint64_t until) {
  const uint64_t totals = until - since;
  const uint64_t frames = totals & 0xFFFFF;
  return frames ? (totals >> 20) * 1000 / frames : 0;
}

}  // namespace xe

#endif  // XENIA_BASE_HOST_FRAME_TIME_H_
