/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_THREAD_CPU_TIME_H_
#define XENIA_BASE_THREAD_CPU_TIME_H_

#include <cstdint>

#if defined(__linux__)
#include <time.h>
#endif

namespace xe {

// CPU time used so far by a thread of this process, by its system id
// (threading::current_thread_system_id). 0 if it has ended, or where there is
// no such clock.
inline uint64_t ThreadCpuTimeNs(uint32_t system_thread_id) {
#if defined(__linux__)
  if (system_thread_id) {
    // The clock pthread_getcpuclockid gives, without needing a pthread_t.
    const clockid_t clock = static_cast<clockid_t>((~system_thread_id << 3) | 6);
    timespec time;
    if (clock_gettime(clock, &time) == 0) {
      return uint64_t(time.tv_sec) * 1'000'000'000 + uint64_t(time.tv_nsec);
    }
  }
#endif
  return 0;
}

}  // namespace xe

#endif  // XENIA_BASE_THREAD_CPU_TIME_H_
