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

// A resolve copied into the image, or a restored save state, leaves the hash of
// what the CPU had loaded before. The guest writing the same bytes again has to
// reload them.
void TestReplacedTexelsAreNotCompared() {
  TexelContentState content;
  assert(!content.loaded);
  content.runs.emplace_back(0u, 4096u);
  content.are_runs_built = true;
  content.hash_pending = 0xA;
  content.is_hash_pending = true;
  content.CompleteLoad(/*new_gpu_write_count=*/3, /*new_cpu_upload_count=*/5);
  assert(content.loaded && content.is_hash_valid && !content.is_hash_pending);
  assert(content.hash == 0xA);
  assert(content.gpu_write_count == 3 && content.cpu_upload_count == 5);
  assert(DecideTexelHashCompare(content.loaded, 4096, false, false, false,
                                content.hot_detector, 10) ==
         TexelCompareDecision::kCompareTexels);

  content.hot_detector.RecordMiss(7);
  content.is_hash_pending = true;
  content.ForgetTexels();
  assert(!content.loaded && !content.is_hash_valid && !content.is_hash_pending);
  assert(DecideTexelHashCompare(content.loaded, 4096, false, false, false,
                                content.hot_detector, 10) ==
         TexelCompareDecision::kForceReloadNotComparable);
  // Where the texels are in the memory, and how often they change, still hold.
  assert(content.are_runs_built && content.runs.size() == 1);
  assert(content.hot_detector.consecutive_misses == 1);

  // Without a hash of its texels, a load only tells that they were loaded.
  content.CompleteLoad(4, 6);
  assert(content.loaded && !content.is_hash_valid);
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
  assert(tc_h.find("TexelContentState content_[2];") != std::string::npos);
  assert(tc_cc.find("PrepareContentLoad") != std::string::npos);
  assert(tc_cc.find("DecideTexelHashCompare") != std::string::npos);
  assert(tc_cc.find("kMaxRunsToMerge") != std::string::npos);

  // A resolve copied into the image replaces what was loaded from the guest
  // memory, and so does restoring a save state.
  const size_t link_start =
      tc_cc.find("bool TextureCache::Texture::CompleteResolveLinkLevel(");
  assert(link_start != std::string::npos);
  const std::string link =
      tc_cc.substr(link_start, tc_cc.find("\n}\n", link_start) - link_start);
  const size_t watch_pos = link.rfind("MakeUpToDateAndWatch(");
  const size_t forget_pos = link.find("ForgetTexels()");
  assert(watch_pos != std::string::npos);
  assert(forget_pos != std::string::npos);
  // After it, as completing the load is what marks the texels as loaded.
  assert(watch_pos < forget_pos);
  const size_t invalidate_start =
      tc_cc.find("void TextureCache::InvalidateAllTextureHashesAndData()");
  assert(invalidate_start != std::string::npos);
  const std::string invalidate = tc_cc.substr(
      invalidate_start, tc_cc.find("\n}\n", invalidate_start) -
                            invalidate_start);
  assert(invalidate.find("ForgetTexels()") != std::string::npos ||
         invalidate.find("ForgetLoadedTexels(") != std::string::npos);
}

}  // namespace

int main() {
  TestMergeTexelRunsStackAndLimit();
  TestHotTextureDetectorCooldown();
  TestDecideTexelHashComparePolicy();
  TestReplacedTexelsAreNotCompared();
  TestSourceContracts();
  return 0;
}
