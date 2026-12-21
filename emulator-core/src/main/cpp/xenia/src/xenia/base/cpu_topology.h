/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_CPU_TOPOLOGY_H_
#define XENIA_BASE_CPU_TOPOLOGY_H_

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace xe {

// Maximum logical CPUs represented in a 64-bit affinity bitmask.
inline constexpr uint32_t kMaxTopologyCpus = 64;

struct CpuCoreInfo {
  uint32_t cpu_id = 0;        // 0..63
  uint32_t max_freq_khz = 0;  // /sys/devices/system/cpu/cpuX/cpufreq/cpuinfo_max_freq
  uint32_t capacity = 0;      // /sys/devices/system/cpu/cpuX/cpu_capacity (0..1024)
  bool allowed = true;        // Set when present in sched_getaffinity(0)
};

enum class HostThreadAffinityRole : uint8_t {
  // Main guest Xenon hardware threads (0..5): prefer Prime | Big cluster.
  kGuestMain = 0,
  // Background / auxiliary workers (shader compile, I/O, network):
  // prefer Little cluster, falling back to Big on all-big SoCs.
  kSecondaryWorker = 1,
};

struct HostCpuTopology {
  uint32_t total_cpus = 0;
  uint64_t allowed_mask = 0;
  uint64_t prime_mask = 0;
  uint64_t big_mask = 0;
  uint64_t little_mask = 0;

  // Cluster mask for latency-critical emulation threads (Prime | Big, falling
  // back to allowed_mask if neither is populated).
  uint64_t performance_mask() const noexcept {
    const uint64_t perf = (prime_mask | big_mask) & allowed_mask;
    return perf != 0 ? perf : allowed_mask;
  }

  // Cluster mask for background/secondary workers (Little, falling back to
  // Big on all-big SoCs like Oryon 2+6, then allowed_mask).
  uint64_t background_mask() const noexcept {
    const uint64_t little = little_mask & allowed_mask;
    if (little != 0) {
      return little;
    }
    const uint64_t big = big_mask & allowed_mask;
    if (big != 0) {
      return big;
    }
    return allowed_mask;
  }

  bool is_heterogeneous() const noexcept {
    const int clusters = (prime_mask != 0 ? 1 : 0) + (big_mask != 0 ? 1 : 0) +
                         (little_mask != 0 ? 1 : 0);
    return clusters >= 2;
  }

  bool valid() const noexcept { return allowed_mask != 0; }
};

// Callback reading a sysfs file into *out_text. Returns true on success.
using SysfsReadCallback =
    std::function<bool(std::string_view path, std::string* out_text)>;

// Strict exception-free unsigned decimal parser using std::from_chars.
// Trims leading/trailing ASCII whitespace; rejects empty, negative, overflow,
// or trailing non-whitespace characters.
bool ParseUint32Strict(std::string_view text, uint32_t* out_value) noexcept;

// Strict exception-free hexadecimal integer parser (optional "0x"/"0X" prefix)
// using std::from_chars.
bool ParseHexUint32Strict(std::string_view text, uint32_t* out_value) noexcept;

// Parses a Linux sysfs CPU list (e.g. "0-7", "0-3,6-7", "0,2,4-5") into a
// 64-bit CPU bitmask (CPUs >= 64 are ignored). Returns true if at least one
// valid CPU index was parsed without syntax errors.
bool ParseCpuListMask(std::string_view text, uint64_t* out_mask) noexcept;

// Pure classifier: groups cores into PrimeMask / BigMask / LittleMask using
// (cpu_capacity, cpuinfo_max_freq) and intersects all masks with allowed_mask.
// Handles 1+3+4, 1+3+2+2, 2+6 all-big (Oryon), 4+4 big.LITTLE, 8 uniform, and
// partial/denied sysfs cleanly without throwing exceptions.
HostCpuTopology ClassifyCpuTopology(const std::vector<CpuCoreInfo>& cores,
                                    uint64_t allowed_mask) noexcept;

// Pure sysfs parser using an injectable file-reader callback (testable without
// Linux /sys access). Reads cpufreq/cpuinfo_max_freq and cpu_capacity for each
// CPU bit present in allowed_mask (or discovered via /sys/.../possible when
// allowed_mask == 0).
HostCpuTopology ParseCpuTopologyFromSysfs(
    const SysfsReadCallback& read_file, uint64_t allowed_mask,
    uint32_t max_cpus = kMaxTopologyCpus);

// Selects a safe host CPU cluster mask for the given thread role.
// Always returns a non-zero subset of topology.allowed_mask when valid().
uint64_t SelectClusterAffinityMask(const HostCpuTopology& topology,
                                   HostThreadAffinityRole role) noexcept;

// Intersects requested_mask with allowed_mask; falls back to allowed_mask if
// the intersection is empty so sched_setaffinity never receives an empty or
// cgroup-disallowed mask.
uint64_t SanitizeAffinityMask(uint64_t requested_mask,
                              uint64_t allowed_mask) noexcept;

// Queries the calling process's currently allowed CPU mask (sched_getaffinity
// on Linux/Android; logical processor bitmask fallback on non-Linux hosts).
uint64_t QueryProcessAllowedCpuMask() noexcept;

// Reads /sys/devices/system/cpu/cpu<core_idx>/cpufreq/cpuinfo_max_freq safely
// using std::from_chars and returns MHz (0 on error or denied sysfs).
int ReadCpuMaxMhzFromSysfs(int core_idx) noexcept;

// Process-wide cached host CPU topology (probed once from sysfs +
// sched_getaffinity).
const HostCpuTopology& GetHostCpuTopology() noexcept;

// Prime-aware affinity helpers (C6 Part 2): return the performance mask when
// the role holds the Prime core, or the non-Prime Big mask otherwise.
uint64_t SelectPrimeAwareGuestMainMask(const HostCpuTopology& topology) noexcept;
uint64_t SelectPrimeAwareGpuMask(const HostCpuTopology& topology) noexcept;

}  // namespace xe

#endif  // XENIA_BASE_CPU_TOPOLOGY_H_
