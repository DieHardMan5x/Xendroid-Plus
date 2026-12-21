/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/base/cpu_topology.h"
#include "xenia/base/prime_core_arbiter.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#if defined(__linux__) || defined(__ANDROID__)
#include <sched.h>
#include <unistd.h>
#endif

namespace xe {

namespace {

bool IsAsciiSpace(char c) noexcept {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' ||
         c == '\v';
}

std::string_view TrimAscii(std::string_view s) noexcept {
  while (!s.empty() && IsAsciiSpace(s.front())) {
    s.remove_prefix(1);
  }
  while (!s.empty() && IsAsciiSpace(s.back())) {
    s.remove_suffix(1);
  }
  return s;
}

bool ReadSmallTextFile(std::string_view path, std::string* out_text) {
  if (!out_text || path.empty()) {
    return false;
  }
  out_text->clear();
  std::string path_str(path);
  std::ifstream in(path_str, std::ios::in | std::ios::binary);
  if (!in.is_open()) {
    return false;
  }
  char buf[256];
  in.read(buf, sizeof(buf));
  const std::streamsize n = in.gcount();
  if (n <= 0) {
    return false;
  }
  out_text->assign(buf, static_cast<size_t>(n));
  return true;
}

uint64_t BitMaskForCount(uint32_t count) noexcept {
  if (count == 0) {
    return 0;
  }
  if (count >= 64) {
    return ~uint64_t(0);
  }
  return (uint64_t(1) << count) - 1;
}

uint32_t PopCount64(uint64_t v) noexcept {
  uint32_t n = 0;
  while (v) {
    v &= (v - 1);
    ++n;
  }
  return n;
}

struct ScoredCore {
  uint32_t cpu_id = 0;
  uint32_t capacity = 0;
  uint32_t max_freq_khz = 0;
  uint32_t score = 0;  // 0..1000 normalized performance score
};

struct PerformanceTier {
  uint64_t mask = 0;
  uint32_t count = 0;
  uint32_t rep_score = 0;
  uint32_t rep_capacity = 0;
  uint32_t rep_freq_khz = 0;
};

}  // namespace

bool ParseUint32Strict(std::string_view text, uint32_t* out_value) noexcept {
  if (!out_value) {
    return false;
  }
  text = TrimAscii(text);
  if (text.empty()) {
    return false;
  }
  uint32_t value = 0;
  const char* begin = text.data();
  const char* end = text.data() + text.size();
  const auto res = std::from_chars(begin, end, value, 10);
  if (res.ec != std::errc() || res.ptr != end) {
    return false;
  }
  *out_value = value;
  return true;
}

bool ParseHexUint32Strict(std::string_view text,
                          uint32_t* out_value) noexcept {
  if (!out_value) {
    return false;
  }
  text = TrimAscii(text);
  if (text.size() >= 2 && text[0] == '0' &&
      (text[1] == 'x' || text[1] == 'X')) {
    text.remove_prefix(2);
  }
  if (text.empty()) {
    return false;
  }
  uint32_t value = 0;
  const char* begin = text.data();
  const char* end = text.data() + text.size();
  const auto res = std::from_chars(begin, end, value, 16);
  if (res.ec != std::errc() || res.ptr != end) {
    return false;
  }
  *out_value = value;
  return true;
}

bool ParseCpuListMask(std::string_view text, uint64_t* out_mask) noexcept {
  if (!out_mask) {
    return false;
  }
  *out_mask = 0;
  text = TrimAscii(text);
  if (text.empty()) {
    return false;
  }
  uint64_t mask = 0;
  bool any_parsed = false;
  size_t pos = 0;
  while (pos < text.size()) {
    const size_t comma = text.find(',', pos);
    const std::string_view token =
        TrimAscii(comma == std::string_view::npos
                      ? text.substr(pos)
                      : text.substr(pos, comma - pos));
    if (token.empty()) {
      return false;
    }
    const size_t dash = token.find('-');
    if (dash == std::string_view::npos) {
      uint32_t cpu = 0;
      if (!ParseUint32Strict(token, &cpu)) {
        return false;
      }
      if (cpu < kMaxTopologyCpus) {
        mask |= (uint64_t(1) << cpu);
      }
      any_parsed = true;
    } else {
      uint32_t lo = 0;
      uint32_t hi = 0;
      if (!ParseUint32Strict(token.substr(0, dash), &lo) ||
          !ParseUint32Strict(token.substr(dash + 1), &hi) || lo > hi) {
        return false;
      }
      const uint32_t capped_hi = std::min<uint32_t>(hi, kMaxTopologyCpus - 1);
      for (uint32_t c = lo; c <= capped_hi; ++c) {
        mask |= (uint64_t(1) << c);
      }
      any_parsed = true;
    }
    if (comma == std::string_view::npos) {
      break;
    }
    pos = comma + 1;
  }
  if (!any_parsed) {
    return false;
  }
  *out_mask = mask;
  return true;
}

HostCpuTopology ClassifyCpuTopology(const std::vector<CpuCoreInfo>& cores,
                                    uint64_t allowed_mask) noexcept {
  HostCpuTopology topo;

  // Determine effective allowed_mask.
  uint64_t discovered_mask = 0;
  for (const CpuCoreInfo& c : cores) {
    if (c.cpu_id < kMaxTopologyCpus) {
      discovered_mask |= (uint64_t(1) << c.cpu_id);
    }
  }
  if (allowed_mask == 0) {
    for (const CpuCoreInfo& c : cores) {
      if (c.cpu_id < kMaxTopologyCpus && c.allowed) {
        allowed_mask |= (uint64_t(1) << c.cpu_id);
      }
    }
  }
  topo.allowed_mask = allowed_mask;
  topo.total_cpus = PopCount64(discovered_mask | allowed_mask);

  if (allowed_mask == 0) {
    return topo;
  }

  // Gather per-CPU metrics for all known cores (up to 64) so classification
  // preserves cluster identities even when a subset is masked by cgroup/thermal
  // (then intersect every cluster mask with allowed_mask).
  uint32_t cap_by_cpu[kMaxTopologyCpus] = {};
  uint32_t freq_by_cpu[kMaxTopologyCpus] = {};
  uint64_t present_mask = allowed_mask;
  for (const CpuCoreInfo& c : cores) {
    if (c.cpu_id >= kMaxTopologyCpus) {
      continue;
    }
    present_mask |= (uint64_t(1) << c.cpu_id);
    if (c.capacity > cap_by_cpu[c.cpu_id]) {
      cap_by_cpu[c.cpu_id] = c.capacity;
    }
    if (c.max_freq_khz > freq_by_cpu[c.cpu_id]) {
      freq_by_cpu[c.cpu_id] = c.max_freq_khz;
    }
  }

  uint32_t max_cap = 0;
  uint32_t min_cap = UINT32_MAX;
  uint32_t max_freq = 0;
  uint32_t min_freq = UINT32_MAX;
  uint32_t cap_valid_count = 0;
  uint32_t freq_valid_count = 0;
  uint32_t any_metric_count = 0;
  uint64_t unknown_allowed_mask = 0;

  for (uint32_t cpu = 0; cpu < kMaxTopologyCpus; ++cpu) {
    if ((present_mask & (uint64_t(1) << cpu)) == 0) {
      continue;
    }
    const uint32_t cap = cap_by_cpu[cpu];
    const uint32_t freq = freq_by_cpu[cpu];
    if (cap == 0 && freq == 0) {
      if ((allowed_mask & (uint64_t(1) << cpu)) != 0) {
        unknown_allowed_mask |= (uint64_t(1) << cpu);
      }
      continue;
    }
    ++any_metric_count;
    if (cap > 0) {
      ++cap_valid_count;
      max_cap = std::max(max_cap, cap);
      min_cap = std::min(min_cap, cap);
    }
    if (freq > 0) {
      ++freq_valid_count;
      max_freq = std::max(max_freq, freq);
      min_freq = std::min(min_freq, freq);
    }
  }

  // If sysfs gave no usable metrics at all, fall back cleanly to uniform Big.
  if (any_metric_count == 0) {
    topo.big_mask = allowed_mask;
    return topo;
  }

  // Decide whether capacity varies meaningfully across the measured cores.
  const bool all_measured_have_cap =
      (cap_valid_count == any_metric_count) && (max_cap > 0);
  const bool all_measured_have_freq =
      (freq_valid_count == any_metric_count) && (max_freq > 0);
  const bool cap_varies =
      all_measured_have_cap && ((max_cap - min_cap) * 100u > max_cap * 5u);
  const bool freq_varies =
      all_measured_have_freq && ((max_freq - min_freq) * 100u > max_freq * 5u);

  std::vector<ScoredCore> scored;
  scored.reserve(any_metric_count);
  for (uint32_t cpu = 0; cpu < kMaxTopologyCpus; ++cpu) {
    if ((present_mask & (uint64_t(1) << cpu)) == 0) {
      continue;
    }
    const uint32_t cap = cap_by_cpu[cpu];
    const uint32_t freq = freq_by_cpu[cpu];
    if (cap == 0 && freq == 0) {
      continue;
    }
    uint32_t score = 1000;
    if (all_measured_have_cap && all_measured_have_freq) {
      const uint32_t cap_norm =
          static_cast<uint32_t>((uint64_t(cap) * 1000u) / max_cap);
      const uint32_t freq_norm =
          static_cast<uint32_t>((uint64_t(freq) * 1000u) / max_freq);
      if (cap_varies && freq_varies) {
        score = (cap_norm * 7u + freq_norm * 3u) / 10u;
      } else if (cap_varies) {
        score = cap_norm;
      } else if (freq_varies) {
        score = freq_norm;
      } else {
        score = 1000u;
      }
    } else if (all_measured_have_cap) {
      score = static_cast<uint32_t>((uint64_t(cap) * 1000u) / max_cap);
    } else if (all_measured_have_freq) {
      score = static_cast<uint32_t>((uint64_t(freq) * 1000u) / max_freq);
    } else {
      // Partial mixed availability (some cores have only cap, some only freq).
      if (cap > 0 && max_cap > 0) {
        score = static_cast<uint32_t>((uint64_t(cap) * 1000u) / max_cap);
      } else if (freq > 0 && max_freq > 0) {
        score = static_cast<uint32_t>((uint64_t(freq) * 1000u) / max_freq);
      }
    }
    scored.push_back(ScoredCore{cpu, cap, freq, score});
  }

  // Sort descending by score (then capacity, then frequency, then cpu_id).
  std::sort(scored.begin(), scored.end(),
            [](const ScoredCore& a, const ScoredCore& b) {
              if (a.score != b.score) return a.score > b.score;
              if (a.capacity != b.capacity) return a.capacity > b.capacity;
              if (a.max_freq_khz != b.max_freq_khz) {
                return a.max_freq_khz > b.max_freq_khz;
              }
              return a.cpu_id < b.cpu_id;
            });

  // Group into distinct performance tiers (gap > 5% = 50 points starts a new
  // tier).
  constexpr uint32_t kTierGapThreshold = 50u;
  std::vector<PerformanceTier> tiers;
  for (const ScoredCore& sc : scored) {
    if (tiers.empty() ||
        (tiers.back().rep_score > sc.score &&
         (tiers.back().rep_score - sc.score) > kTierGapThreshold)) {
      PerformanceTier tier;
      tier.mask = uint64_t(1) << sc.cpu_id;
      tier.count = 1;
      tier.rep_score = sc.score;
      tier.rep_capacity = sc.capacity;
      tier.rep_freq_khz = sc.max_freq_khz;
      tiers.push_back(tier);
    } else {
      PerformanceTier& back = tiers.back();
      back.mask |= (uint64_t(1) << sc.cpu_id);
      ++back.count;
    }
  }

  if (tiers.size() <= 1) {
    // Uniform topology (e.g. 8 identical cores).
    topo.big_mask = allowed_mask;
    return topo;
  }

  if (tiers.size() == 2) {
    const PerformanceTier& top = tiers[0];
    const PerformanceTier& bottom = tiers[1];
    // Distinguish 2-tier All-Big SoCs (e.g. Snapdragon 8 Elite 2+6 Oryon where
    // the 6 secondary cores run ~3.53 GHz / capacity ~800-840) from classic
    // big.LITTLE (e.g. 4+4 A76+A55 or 2+6 A76+A55 where LITTLE capacity is
    // <= 55% or frequency < 2.6 GHz).
    bool is_all_big = false;
    if (top.count <= 2) {
      if (top.rep_capacity > 0 && bottom.rep_capacity > 0) {
        const uint32_t cap_pct = static_cast<uint32_t>(
            (uint64_t(bottom.rep_capacity) * 100u) / top.rep_capacity);
        const bool freq_ok =
            (top.rep_freq_khz == 0 || bottom.rep_freq_khz == 0) ||
            (bottom.rep_freq_khz >= 2600000u &&
             (uint64_t(bottom.rep_freq_khz) * 100u) / top.rep_freq_khz >= 72u);
        is_all_big = (cap_pct >= 72u) && freq_ok;
      } else if (top.rep_freq_khz > 0 && bottom.rep_freq_khz > 0) {
        const uint32_t freq_pct = static_cast<uint32_t>(
            (uint64_t(bottom.rep_freq_khz) * 100u) / top.rep_freq_khz);
        is_all_big = (freq_pct >= 75u) && (bottom.rep_freq_khz >= 2600000u);
      }
    }

    if (is_all_big) {
      topo.prime_mask = top.mask & allowed_mask;
      topo.big_mask = (bottom.mask | unknown_allowed_mask) & allowed_mask;
      topo.little_mask = 0;
    } else {
      topo.prime_mask = 0;
      topo.big_mask = (top.mask | unknown_allowed_mask) & allowed_mask;
      topo.little_mask = bottom.mask & allowed_mask;
    }
    return topo;
  }

  // 3 or more tiers (e.g. 1+3+4, 1+3+2+2, 1+2+3+4):
  // Highest tier -> Prime, Lowest tier -> Little, all middle tiers -> Big.
  // Any allowed core whose sysfs metrics were unreadable is placed into Big
  // conservatively so it is never dropped from performance_mask().
  topo.prime_mask = tiers.front().mask & allowed_mask;
  topo.little_mask = tiers.back().mask & allowed_mask;
  uint64_t mid_mask = unknown_allowed_mask;
  for (size_t i = 1; i + 1 < tiers.size(); ++i) {
    mid_mask |= tiers[i].mask;
  }
  topo.big_mask = mid_mask & allowed_mask;
  return topo;
}

HostCpuTopology ParseCpuTopologyFromSysfs(const SysfsReadCallback& read_file,
                                          uint64_t allowed_mask,
                                          uint32_t max_cpus) {
  const uint32_t cpu_limit = std::min<uint32_t>(max_cpus, kMaxTopologyCpus);
  uint64_t probe_mask = allowed_mask;

  // Also check /sys/devices/system/cpu/possible (or online) when available so
  // cluster classification sees the full SoC even if allowed_mask is cgroup-
  // restricted.
  if (read_file) {
    std::string list_text;
    uint64_t sysfs_mask = 0;
    if (read_file("/sys/devices/system/cpu/possible", &list_text) &&
        ParseCpuListMask(list_text, &sysfs_mask)) {
      probe_mask |= sysfs_mask;
    } else if (read_file("/sys/devices/system/cpu/online", &list_text) &&
               ParseCpuListMask(list_text, &sysfs_mask)) {
      probe_mask |= sysfs_mask;
    }
  }

  if (cpu_limit < kMaxTopologyCpus) {
    probe_mask &= BitMaskForCount(cpu_limit);
    allowed_mask &= BitMaskForCount(cpu_limit);
  }

  std::vector<CpuCoreInfo> cores;
  if (probe_mask == 0) {
    return HostCpuTopology{};
  }

  char path_buf[128];
  std::string text;
  for (uint32_t cpu = 0; cpu < cpu_limit; ++cpu) {
    const uint64_t bit = uint64_t(1) << cpu;
    if ((probe_mask & bit) == 0) {
      continue;
    }
    CpuCoreInfo info;
    info.cpu_id = cpu;
    info.allowed = (allowed_mask == 0) ? true : ((allowed_mask & bit) != 0);

    if (read_file) {
      std::snprintf(path_buf, sizeof(path_buf),
                    "/sys/devices/system/cpu/cpu%u/cpufreq/cpuinfo_max_freq",
                    cpu);
      if (read_file(path_buf, &text)) {
        uint32_t khz = 0;
        if (ParseUint32Strict(text, &khz)) {
          info.max_freq_khz = khz;
        }
      }

      std::snprintf(path_buf, sizeof(path_buf),
                    "/sys/devices/system/cpu/cpu%u/cpu_capacity", cpu);
      if (read_file(path_buf, &text)) {
        uint32_t cap = 0;
        if (ParseUint32Strict(text, &cap)) {
          info.capacity = cap;
        }
      }
    }

    cores.push_back(info);
  }

  const uint64_t effective_allowed =
      allowed_mask != 0 ? allowed_mask : probe_mask;
  return ClassifyCpuTopology(cores, effective_allowed);
}

uint64_t SelectClusterAffinityMask(const HostCpuTopology& topology,
                                   HostThreadAffinityRole role) noexcept {
  if (!topology.valid()) {
    return 0;
  }
  uint64_t desired = 0;
  switch (role) {
    case HostThreadAffinityRole::kGuestMain:
      desired = topology.performance_mask();
      break;
    case HostThreadAffinityRole::kSecondaryWorker:
      desired = topology.background_mask();
      break;
  }
  return SanitizeAffinityMask(desired, topology.allowed_mask);
}

uint64_t SanitizeAffinityMask(uint64_t requested_mask,
                              uint64_t allowed_mask) noexcept {
  if (allowed_mask == 0) {
    return requested_mask;
  }
  const uint64_t effective = requested_mask & allowed_mask;
  return effective != 0 ? effective : allowed_mask;
}

uint64_t QueryProcessAllowedCpuMask() noexcept {
#if defined(__linux__) || defined(__ANDROID__)
  cpu_set_t cpu_set;
  CPU_ZERO(&cpu_set);
  if (sched_getaffinity(0, sizeof(cpu_set_t), &cpu_set) == 0) {
    uint64_t mask = 0;
    const uint32_t limit =
        static_cast<uint32_t>(std::min<int>(CPU_SETSIZE, kMaxTopologyCpus));
    for (uint32_t i = 0; i < limit; ++i) {
      if (CPU_ISSET(i, &cpu_set)) {
        mask |= (uint64_t(1) << i);
      }
    }
    if (mask != 0) {
      return mask;
    }
  }
  const long nproc = sysconf(_SC_NPROCESSORS_ONLN);
  if (nproc > 0) {
    return BitMaskForCount(
        static_cast<uint32_t>(std::min<long>(nproc, kMaxTopologyCpus)));
  }
#endif
  const unsigned int hc = std::thread::hardware_concurrency();
  return BitMaskForCount(
      hc > 0 ? std::min<uint32_t>(hc, kMaxTopologyCpus) : 1u);
}

int ReadCpuMaxMhzFromSysfs(int core_idx) noexcept {
  if (core_idx < 0 || static_cast<uint32_t>(core_idx) >= kMaxTopologyCpus) {
    return 0;
  }
  char path_buf[128];
  std::snprintf(path_buf, sizeof(path_buf),
                "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq",
                core_idx);
  std::string text;
  if (!ReadSmallTextFile(path_buf, &text)) {
    return 0;
  }
  uint32_t khz = 0;
  if (!ParseUint32Strict(text, &khz)) {
    return 0;
  }
  return static_cast<int>(khz / 1000u);
}

const HostCpuTopology& GetHostCpuTopology() noexcept {
  static const HostCpuTopology kTopology = []() {
    const uint64_t allowed = QueryProcessAllowedCpuMask();
    return ParseCpuTopologyFromSysfs(ReadSmallTextFile, allowed,
                                     kMaxTopologyCpus);
  }();
  return kTopology;
}

uint64_t SelectPrimeAwareGuestMainMask(
    const HostCpuTopology& topology) noexcept {
  const uint64_t published = GetPublishedGuestMainAffinityMask();
  if (published != 0) {
    return SanitizeAffinityMask(published, topology.allowed_mask);
  }
  return SelectClusterAffinityMask(topology,
                                     HostThreadAffinityRole::kGuestMain);
}

uint64_t SelectPrimeAwareGpuMask(const HostCpuTopology& topology) noexcept {
  const uint64_t published = GetPublishedGpuAffinityMask();
  if (published != 0) {
    return SanitizeAffinityMask(published, topology.allowed_mask);
  }
  return SelectClusterAffinityMask(topology,
                                     HostThreadAffinityRole::kGuestMain);
}

}  // namespace xe
