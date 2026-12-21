// Native C++20 unit test for Entrega 1 (c2f5f84db): Texel Hash Compare before
// Texture Reload + SubpageTracker / GPU-written / Hot-Texture cooldown gating.

#include <cassert>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "xenia/gpu/texel_hash_compare.h"

using namespace xe::gpu;

namespace {

std::string ReadSourceFile(const char* rel_path) {
  std::ifstream f(rel_path);
  assert(f.is_open() && "Failed to open source file");
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

void TestMergeTexelRunsStackAndLimit() {
  // 1) Adjacent runs coalesce and stay inline (<= 16 runs).
  SmallTexelRunVector<kInlineTexelRunCapacity> runs;
  runs.emplace_back(4096u, 256u);
  runs.emplace_back(1024u, 512u);
  runs.emplace_back(4352u, 768u);
  runs.emplace_back(1536u, 512u);
  MergeTexelRuns(runs);
  assert(!runs.is_using_heap());
  assert(runs.size() == 2);
  assert(runs[0].first == 1024u && runs[0].second == 1024u);
  assert(runs[1].first == 4096u && runs[1].second == 1024u);

  // 2) Spills cleanly to heap above 16 merged runs, and shrinks back when
  // merged <= 16.
  SmallTexelRunVector<kInlineTexelRunCapacity> many;
  for (uint32_t i = 0; i < 32; ++i) {
    many.emplace_back(i * 4096u, 512u);
  }
  assert(many.is_using_heap());
  MergeTexelRuns(many);
  assert(many.is_using_heap());
  assert(many.size() == 32);

  // Adjacent non-overlapping 32 runs coalesce down to 1 -> shrinks back inline!
  SmallTexelRunVector<kInlineTexelRunCapacity> coalesced;
  for (uint32_t i = 0; i < 32; ++i) {
    coalesced.emplace_back(i * 256u, 256u);
  }
  assert(coalesced.is_using_heap());
  MergeTexelRuns(coalesced);
  assert(!coalesced.is_using_heap());
  assert(coalesced.size() == 1);
  assert(coalesced[0].first == 0u && coalesced[0].second == 32u * 256u);

  // 3) Check kMaxRunsToMerge constant.
  static_assert(kMaxRunsToMerge == 2048);
  static_assert(kMaxHashCompareBytes == 256 * 1024);
}

void TestHotTextureDetectorCooldown() {
  HotTextureDetector detector;
  assert(!detector.IsInCooldown(1));

  // Two consecutive misses do not trigger cooldown yet (< 3).
  detector.RecordMiss(10);
  detector.RecordMiss(11);
  assert(detector.consecutive_misses == 2);
  assert(!detector.IsInCooldown(12));

  // Hit resets consecutive misses before threshold.
  detector.RecordHit();
  assert(detector.consecutive_misses == 0);

  // 3 consecutive misses trigger 60-frame cooldown.
  detector.RecordMiss(20);
  detector.RecordMiss(21);
  detector.RecordMiss(22);
  assert(detector.consecutive_misses == 0);
  assert(detector.cooldown_until_frame == 22 + kHotTextureCooldownFrames);
  assert(detector.IsInCooldown(22));
  assert(detector.IsInCooldown(81));
  assert(!detector.IsInCooldown(82));
}

void TestDecideTexelHashComparePolicy() {
  HotTextureDetector detector;

  // GPU-written bypasses immediately without hashing.
  auto d = DecideTexelHashCompare(/*comparable=*/true, /*size_bytes=*/4096,
                                  /*gpu_written=*/true, /*scaled_resolve=*/false,
                                  /*subpage_proved_unchanged=*/false, detector,
                                  10);
  assert(d == TexelCompareDecision::kForceReloadNotComparable);

  // Subpage tracker proving no host-page upload avoids double-hashing.
  d = DecideTexelHashCompare(true, 4096, false, false,
                             /*subpage_proved_unchanged=*/true, detector, 10);
  assert(d == TexelCompareDecision::kSkipReloadSubpageUnchanged);

  // Size limit > kMaxHashCompareBytes (256 KiB) bypasses hashing.
  d = DecideTexelHashCompare(true, kMaxHashCompareBytes + 1, false, false, false,
                             detector, 10);
  assert(d == TexelCompareDecision::kForceReloadExceedsMaxBytes);

  // Exact cap (256 KiB) is allowed.
  d = DecideTexelHashCompare(true, kMaxHashCompareBytes, false, false, false,
                             detector, 10);
  assert(d == TexelCompareDecision::kCompareTexels);

  // Hot texture cooldown bypasses hashing.
  detector.RecordMiss(20);
  detector.RecordMiss(21);
  detector.RecordMiss(22);
  d = DecideTexelHashCompare(true, 16384, false, false, false, detector, 50);
  assert(d == TexelCompareDecision::kForceReloadHotCooldown);
  d = DecideTexelHashCompare(true, 16384, false, false, false, detector, 82);
  assert(d == TexelCompareDecision::kCompareTexels);
}

void TestSourceContracts() {
  const std::string sm_h = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/shared_memory.h");
  const std::string sm_cc = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/shared_memory.cc");
  const std::string tc_h = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/texture_cache.h");
  const std::string tc_cc = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/texture_cache.cc");

  assert(sm_h.find("IsSubpageRangeUnchangedSince") != std::string::npos);
  assert(sm_h.find("WasRangeWrittenByGpuSince") != std::string::npos);
  assert(sm_cc.find("SharedMemory::IsSubpageRangeUnchangedSince") !=
         std::string::npos);

  assert(tc_h.find("texel_hash_compare.h") != std::string::npos);
  assert(tc_h.find("HotTextureDetector") != std::string::npos);
  assert(tc_cc.find("PrepareContentLoad") != std::string::npos);
  assert(tc_cc.find("DecideTexelHashCompare") != std::string::npos);
  assert(tc_cc.find("kMaxRunsToMerge") != std::string::npos);
}

}  // namespace

int main() {
  TestMergeTexelRunsStackAndLimit();
  TestHotTextureDetectorCooldown();
  TestDecideTexelHashComparePolicy();
  TestSourceContracts();
  return 0;
}
