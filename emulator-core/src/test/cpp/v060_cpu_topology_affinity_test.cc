// SPDX-License-Identifier: BSD-3-Clause
// Native C++20 unit & source-contract tests for Xendroid+ 0.6.0 C6 Part 1:
// HostCpuTopology classification, exception-free sysfs parsing, cgroup/thermal
// affinity sanitization, and cluster-mask selection.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "xenia/base/cpu_topology.h"

namespace {

namespace fs = std::filesystem;

#define V060_CPU_CHECK(cond)                                                 \
  do {                                                                       \
    if (!(cond)) {                                                           \
      std::fprintf(stderr,                                                   \
                   "v060_cpu_topology_affinity_test failed (%s:%d): %s\n",   \
                   __FILE__, __LINE__, #cond);                               \
      std::abort();                                                          \
    }                                                                        \
  } while (false)

std::string ReadText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  V060_CPU_CHECK(in.is_open());
  std::ostringstream ss;
  ss << in.rdbuf();
  std::string s = ss.str();
  s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
  return s;
}

void TestStrictParsers() {
  uint32_t u = 0;
  V060_CPU_CHECK(xe::ParseUint32Strict("3187200\n", &u) && u == 3187200u);
  V060_CPU_CHECK(xe::ParseUint32Strict("  1024 \r\n", &u) && u == 1024u);
  V060_CPU_CHECK(xe::ParseUint32Strict("0", &u) && u == 0u);
  V060_CPU_CHECK(!xe::ParseUint32Strict("", &u));
  V060_CPU_CHECK(!xe::ParseUint32Strict("   \n", &u));
  V060_CPU_CHECK(!xe::ParseUint32Strict("-1", &u));
  V060_CPU_CHECK(!xe::ParseUint32Strict("123abc", &u));
  V060_CPU_CHECK(!xe::ParseUint32Strict("999999999999999", &u));

  V060_CPU_CHECK(xe::ParseHexUint32Strict("0x41\n", &u) && u == 0x41u);
  V060_CPU_CHECK(xe::ParseHexUint32Strict("0Xd82", &u) && u == 0xD82u);
  V060_CPU_CHECK(xe::ParseHexUint32Strict("d4e", &u) && u == 0xD4Eu);
  V060_CPU_CHECK(!xe::ParseHexUint32Strict("", &u));
  V060_CPU_CHECK(!xe::ParseHexUint32Strict("0x", &u));
  V060_CPU_CHECK(!xe::ParseHexUint32Strict("0xZZ", &u));

  uint64_t mask = 0;
  V060_CPU_CHECK(xe::ParseCpuListMask("0-7\n", &mask) && mask == 0xFFull);
  V060_CPU_CHECK(xe::ParseCpuListMask("0-3,6-7", &mask) && mask == 0xCFull);
  V060_CPU_CHECK(xe::ParseCpuListMask("0,2,4-5", &mask) && mask == 0x35ull);
  V060_CPU_CHECK(xe::ParseCpuListMask("0-127", &mask) && mask == ~uint64_t(0));
  V060_CPU_CHECK(!xe::ParseCpuListMask("", &mask));
  V060_CPU_CHECK(!xe::ParseCpuListMask("5-2", &mask));
  V060_CPU_CHECK(!xe::ParseCpuListMask("0,,2", &mask));
  V060_CPU_CHECK(!xe::ParseCpuListMask("abc", &mask));
}

void TestTopology1Plus3Plus4() {
  // Snapdragon 8 Gen 2 / 8 Gen 3 classic 1+3+4 layout:
  // cpu0..3 LITTLE, cpu4..6 BIG, cpu7 PRIME.
  std::unordered_map<std::string, std::string> sysfs;
  sysfs["/sys/devices/system/cpu/possible"] = "0-7\n";
  for (int i = 0; i < 4; ++i) {
    sysfs["/sys/devices/system/cpu/cpu" + std::to_string(i) +
          "/cpufreq/cpuinfo_max_freq"] = "2016000\n";
    sysfs["/sys/devices/system/cpu/cpu" + std::to_string(i) + "/cpu_capacity"] =
        "320\n";
  }
  for (int i = 4; i < 7; ++i) {
    sysfs["/sys/devices/system/cpu/cpu" + std::to_string(i) +
          "/cpufreq/cpuinfo_max_freq"] = "2803200\n";
    sysfs["/sys/devices/system/cpu/cpu" + std::to_string(i) + "/cpu_capacity"] =
        "820\n";
  }
  sysfs["/sys/devices/system/cpu/cpu7/cpufreq/cpuinfo_max_freq"] = "3187200\n";
  sysfs["/sys/devices/system/cpu/cpu7/cpu_capacity"] = "1024\n";

  auto reader = [&](std::string_view path, std::string* out) -> bool {
    auto it = sysfs.find(std::string(path));
    if (it == sysfs.end()) return false;
    *out = it->second;
    return true;
  };

  const auto topo = xe::ParseCpuTopologyFromSysfs(reader, 0xFFull);
  V060_CPU_CHECK(topo.valid());
  V060_CPU_CHECK(topo.total_cpus == 8);
  V060_CPU_CHECK(topo.is_heterogeneous());
  V060_CPU_CHECK(topo.prime_mask == 0x80ull);
  V060_CPU_CHECK(topo.big_mask == 0x70ull);
  V060_CPU_CHECK(topo.little_mask == 0x0Full);
  V060_CPU_CHECK(
      xe::SelectClusterAffinityMask(topo, xe::HostThreadAffinityRole::kGuestMain) ==
      0xF0ull);
  V060_CPU_CHECK(xe::SelectClusterAffinityMask(
                     topo, xe::HostThreadAffinityRole::kSecondaryWorker) ==
                 0x0Full);

  // Thermal offline of Prime core (cpu7 removed from allowed_mask).
  const auto thermal = xe::ParseCpuTopologyFromSysfs(reader, 0x7Full);
  V060_CPU_CHECK(thermal.prime_mask == 0ull);
  V060_CPU_CHECK(thermal.big_mask == 0x70ull);
  V060_CPU_CHECK(thermal.little_mask == 0x0Full);
  V060_CPU_CHECK(xe::SelectClusterAffinityMask(
                     thermal, xe::HostThreadAffinityRole::kGuestMain) ==
                 0x70ull);

  // Restricted cgroup cpuset containing only LITTLE cores (0x0F): must fall
  // back safely to allowed_mask (0x0F), never 0 and never disallowed bits.
  const auto cgroup_little = xe::ParseCpuTopologyFromSysfs(reader, 0x0Full);
  V060_CPU_CHECK(cgroup_little.allowed_mask == 0x0Full);
  V060_CPU_CHECK(xe::SelectClusterAffinityMask(
                     cgroup_little, xe::HostThreadAffinityRole::kGuestMain) ==
                 0x0Full);
}

void TestTopology4Cluster1Plus3Plus2Plus2() {
  // Snapdragon 8 Gen 3 (1x X4 + 3x A720@3.15 + 2x A720@2.96 + 2x A520@2.27).
  std::vector<xe::CpuCoreInfo> cores = {
      {0, 2265600, 380, true}, {1, 2265600, 380, true},
      {2, 2956800, 760, true}, {3, 2956800, 760, true},
      {4, 3148800, 860, true}, {5, 3148800, 860, true}, {6, 3148800, 860, true},
      {7, 3302400, 1024, true},
  };
  const auto topo = xe::ClassifyCpuTopology(cores, 0xFFull);
  V060_CPU_CHECK(topo.prime_mask == 0x80ull);
  V060_CPU_CHECK(topo.big_mask == 0x7Cull);
  V060_CPU_CHECK(topo.little_mask == 0x03ull);
  V060_CPU_CHECK(
      xe::SelectClusterAffinityMask(topo, xe::HostThreadAffinityRole::kGuestMain) ==
      0xFCull);
}

void TestTopology2Plus6OryonAllBig() {
  // Snapdragon 8 Elite (Oryon 2+6 all-big: 6x @ 3.53 GHz + 2x @ 4.32 GHz).
  std::vector<xe::CpuCoreInfo> cores;
  for (uint32_t i = 0; i < 6; ++i) {
    cores.push_back({i, 3532800, 820, true});
  }
  cores.push_back({6, 4320000, 1024, true});
  cores.push_back({7, 4320000, 1024, true});

  const auto topo = xe::ClassifyCpuTopology(cores, 0xFFull);
  V060_CPU_CHECK(topo.prime_mask == 0xC0ull);
  V060_CPU_CHECK(topo.big_mask == 0x3Full);
  V060_CPU_CHECK(topo.little_mask == 0ull);
  V060_CPU_CHECK(
      xe::SelectClusterAffinityMask(topo, xe::HostThreadAffinityRole::kGuestMain) ==
      0xFFull);
  // Secondary workers on all-big SoC fall back cleanly to BigMask (0x3F),
  // leaving the 2 Prime cores uncluttered.
  V060_CPU_CHECK(xe::SelectClusterAffinityMask(
                     topo, xe::HostThreadAffinityRole::kSecondaryWorker) ==
                 0x3Full);

  // Also test freq-only Oryon 2+6 (when cpu_capacity is absent).
  for (auto& c : cores) c.capacity = 0;
  const auto freq_only = xe::ClassifyCpuTopology(cores, 0xFFull);
  V060_CPU_CHECK(freq_only.prime_mask == 0xC0ull);
  V060_CPU_CHECK(freq_only.big_mask == 0x3Full);
  V060_CPU_CHECK(freq_only.little_mask == 0ull);
}

void TestTopology4Plus4AndMidrange2Plus6() {
  // 4+4 big.LITTLE (4x A55 @ 1.8 GHz + 4x A76 @ 2.4 GHz).
  std::vector<xe::CpuCoreInfo> cores44;
  for (uint32_t i = 0; i < 4; ++i) cores44.push_back({i, 1800000, 450, true});
  for (uint32_t i = 4; i < 8; ++i) cores44.push_back({i, 2400000, 1024, true});
  const auto topo44 = xe::ClassifyCpuTopology(cores44, 0xFFull);
  V060_CPU_CHECK(topo44.prime_mask == 0ull);
  V060_CPU_CHECK(topo44.big_mask == 0xF0ull);
  V060_CPU_CHECK(topo44.little_mask == 0x0Full);
  V060_CPU_CHECK(xe::SelectClusterAffinityMask(
                     topo44, xe::HostThreadAffinityRole::kGuestMain) ==
                 0xF0ull);
  V060_CPU_CHECK(xe::SelectClusterAffinityMask(
                     topo44, xe::HostThreadAffinityRole::kSecondaryWorker) ==
                 0x0Full);

  // Midrange 2+6 big.LITTLE (6x A55 @ 1.8 GHz + 2x A76 @ 2.2 GHz): must NOT
  // be misclassified as all-big Oryon!
  std::vector<xe::CpuCoreInfo> cores26;
  for (uint32_t i = 0; i < 6; ++i) cores26.push_back({i, 1800000, 450, true});
  for (uint32_t i = 6; i < 8; ++i) cores26.push_back({i, 2200000, 1024, true});
  const auto topo26 = xe::ClassifyCpuTopology(cores26, 0xFFull);
  V060_CPU_CHECK(topo26.prime_mask == 0ull);
  V060_CPU_CHECK(topo26.big_mask == 0xC0ull);
  V060_CPU_CHECK(topo26.little_mask == 0x3Full);
}

void TestUniformAndSysfsDeniedAndPartial() {
  // 8 uniform cores.
  std::vector<xe::CpuCoreInfo> uniform;
  for (uint32_t i = 0; i < 8; ++i) uniform.push_back({i, 2600000, 1024, true});
  const auto u_topo = xe::ClassifyCpuTopology(uniform, 0xFFull);
  V060_CPU_CHECK(!u_topo.is_heterogeneous());
  V060_CPU_CHECK(u_topo.prime_mask == 0ull);
  V060_CPU_CHECK(u_topo.big_mask == 0xFFull);
  V060_CPU_CHECK(u_topo.little_mask == 0ull);
  V060_CPU_CHECK(xe::SelectClusterAffinityMask(
                     u_topo, xe::HostThreadAffinityRole::kGuestMain) ==
                 0xFFull);

  // Sysfs completely denied by SELinux (every read returns false).
  auto denied_reader = [](std::string_view, std::string*) -> bool {
    return false;
  };
  const auto denied = xe::ParseCpuTopologyFromSysfs(denied_reader, 0xFFull);
  V060_CPU_CHECK(denied.valid());
  V060_CPU_CHECK(denied.big_mask == 0xFFull);
  V060_CPU_CHECK(denied.prime_mask == 0ull);
  V060_CPU_CHECK(denied.little_mask == 0ull);
  V060_CPU_CHECK(xe::SelectClusterAffinityMask(
                     denied, xe::HostThreadAffinityRole::kGuestMain) ==
                 0xFFull);

  // Partial sysfs: cpu7 unreadable (0/0), cpu0..3 LITTLE, cpu4..6 BIG.
  // cpu7 must conservatively stay in BigMask so performance_mask includes it.
  std::vector<xe::CpuCoreInfo> partial = {
      {0, 1800000, 400, true}, {1, 1800000, 400, true},
      {2, 1800000, 400, true}, {3, 1800000, 400, true},
      {4, 2800000, 900, true}, {5, 2800000, 900, true},
      {6, 2800000, 900, true}, {7, 0, 0, true},
  };
  const auto p_topo = xe::ClassifyCpuTopology(partial, 0xFFull);
  V060_CPU_CHECK((p_topo.performance_mask() & (1ull << 7)) != 0);
  V060_CPU_CHECK((p_topo.little_mask & 0x0Full) == 0x0Full);

  // SanitizeAffinityMask invariants.
  V060_CPU_CHECK(xe::SanitizeAffinityMask(0xF0ull, 0x7Full) == 0x70ull);
  V060_CPU_CHECK(xe::SanitizeAffinityMask(0x80ull, 0x0Full) == 0x0Full);
  V060_CPU_CHECK(xe::SanitizeAffinityMask(0x00ull, 0xFFull) == 0xFFull);
}

void TestSourceContracts(const fs::path& cpp_dir) {
  const std::string cpuinfo_cpp = ReadText(cpp_dir / "cpuinfo.cpp");
  V060_CPU_CHECK(cpuinfo_cpp.find("std::stoi") == std::string::npos);
  V060_CPU_CHECK(cpuinfo_cpp.find("ReadCpuMaxMhzFromSysfs") !=
                 std::string::npos);

  const std::string thr_posix =
      ReadText(cpp_dir / "xenia/src/xenia/base/threading_posix.cc");
  const size_t set_aff = thr_posix.find("void set_affinity_mask(uint64_t mask)");
  V060_CPU_CHECK(set_aff != std::string::npos);
  const size_t prio = thr_posix.find("int priority() const", set_aff);
  V060_CPU_CHECK(prio != std::string::npos);
  const std::string set_aff_body = thr_posix.substr(set_aff, prio - set_aff);
  V060_CPU_CHECK(set_aff_body.find("assert_always()") == std::string::npos);
  V060_CPU_CHECK(set_aff_body.find("SanitizeAffinityMask") !=
                 std::string::npos);
  V060_CPU_CHECK(set_aff_body.find("XELOGW") != std::string::npos);

  const std::string xthread_cc =
      ReadText(cpp_dir / "xenia/src/xenia/kernel/xthread.cc");
  V060_CPU_CHECK(xthread_cc.find("uint64_t(1) << cpu_index") ==
                 std::string::npos);
  V060_CPU_CHECK(xthread_cc.find("SelectClusterAffinityMask") !=
                 std::string::npos);
  V060_CPU_CHECK(xthread_cc.find("cvars::ignore_thread_affinities") !=
                 std::string::npos);
}

}  // namespace

int main(int argc, char** argv) {
  TestStrictParsers();
  TestTopology1Plus3Plus4();
  TestTopology4Cluster1Plus3Plus2Plus2();
  TestTopology2Plus6OryonAllBig();
  TestTopology4Plus4AndMidrange2Plus6();
  TestUniformAndSysfsDeniedAndPartial();
  if (argc >= 2 && argv[1] && argv[1][0] != '\0') {
    TestSourceContracts(fs::path(argv[1]));
  }
  std::printf("v060_cpu_topology_affinity_test: PASS\n");
  return 0;
}
