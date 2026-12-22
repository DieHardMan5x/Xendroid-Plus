/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Developers. All rights reserved.                      *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_TEXEL_HASH_COMPARE_H_
#define XENIA_GPU_TEXEL_HASH_COMPARE_H_

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace xe {
namespace gpu {

// Mobile-hardened bounds for c2f5f84db texel hash comparison:
// - Cap comparison at 256 KiB so streaming/video textures are not hashed on
//   ARM64 CPU memory bandwidth.
// - Hot-texture cooldown: after 3 consecutive misses, skip hashing for 60
//   frames.
// - SmallRunVector stores up to 16 runs on the stack/inline and caps merged
//   runs at 2048 to prevent heap/sort churn.
static constexpr uint32_t kMaxHashCompareBytes = 256 * 1024;
static constexpr uint32_t kHotTextureMissThreshold = 3;
static constexpr uint32_t kHotTextureCooldownFrames = 60;
static constexpr size_t kInlineTexelRunCapacity = 16;
static constexpr size_t kMaxRunsToMerge = 2048;

using TexelRun = std::pair<uint32_t, uint32_t>;

template <size_t InlineCapacity = kInlineTexelRunCapacity>
class SmallTexelRunVector {
 public:
  SmallTexelRunVector() = default;

  bool empty() const { return size_ == 0; }
  size_t size() const { return size_; }

  TexelRun* data() { return using_heap_ ? heap_.data() : inline_.data(); }
  const TexelRun* data() const {
    return using_heap_ ? heap_.data() : inline_.data();
  }

  TexelRun* begin() { return data(); }
  const TexelRun* begin() const { return data(); }
  TexelRun* end() { return data() + size_; }
  const TexelRun* end() const { return data() + size_; }

  TexelRun& operator[](size_t index) { return data()[index]; }
  const TexelRun& operator[](size_t index) const { return data()[index]; }

  bool is_using_heap() const { return using_heap_; }

  void clear() {
    size_ = 0;
    heap_.clear();
    using_heap_ = false;
  }

  void push_back(const TexelRun& run) { emplace_back(run.first, run.second); }

  void emplace_back(uint32_t offset, uint32_t length) {
    if (!using_heap_) {
      if (size_ < InlineCapacity) {
        inline_[size_++] = TexelRun(offset, length);
        return;
      }
      heap_.reserve(InlineCapacity * 2);
      heap_.assign(inline_.begin(), inline_.begin() + size_);
      using_heap_ = true;
    }
    heap_.emplace_back(offset, length);
    size_ = heap_.size();
  }

  void resize(size_t new_size) {
    if (using_heap_) {
      heap_.resize(new_size);
    }
    size_ = new_size;
  }

  void shrink_to_fit() {
    if (!using_heap_) {
      return;
    }
    if (size_ <= InlineCapacity) {
      for (size_t i = 0; i < size_; ++i) {
        inline_[i] = heap_[i];
      }
      heap_.clear();
      heap_.shrink_to_fit();
      using_heap_ = false;
    } else {
      heap_.shrink_to_fit();
    }
  }

 private:
  std::array<TexelRun, InlineCapacity> inline_{};
  std::vector<TexelRun> heap_;
  size_t size_ = 0;
  bool using_heap_ = false;
};

template <size_t InlineCapacity>
inline void MergeTexelRuns(SmallTexelRunVector<InlineCapacity>& runs) {
  if (runs.empty()) {
    return;
  }
  std::sort(runs.begin(), runs.end());
  size_t run_count = 0;
  for (const TexelRun& run : runs) {
    if (run_count) {
      TexelRun& run_last = runs[run_count - 1];
      if (run_last.first + run_last.second >= run.first) {
        run_last.second =
            std::max(run_last.second, run.first + run.second - run_last.first);
        continue;
      }
    }
    runs[run_count++] = run;
  }
  runs.resize(run_count);
  runs.shrink_to_fit();
}

struct HotTextureDetector {
  uint32_t consecutive_misses = 0;
  uint64_t cooldown_until_frame = 0;

  bool IsInCooldown(uint64_t current_frame) const {
    return current_frame < cooldown_until_frame;
  }

  void RecordHit() {
    consecutive_misses = 0;
    cooldown_until_frame = 0;
  }

  void RecordMiss(uint64_t current_frame) {
    if (++consecutive_misses >= kHotTextureMissThreshold) {
      cooldown_until_frame = current_frame + kHotTextureCooldownFrames;
      consecutive_misses = 0;
    }
  }

  void Reset() {
    consecutive_misses = 0;
    cooldown_until_frame = 0;
  }
};

// What is known of the texels in the host copy of the base or the mips of a
// texture, to tell if the guest memory still holds the same ones.
struct TexelContentState {
  // Byte ranges holding the texels in the guest memory, relative to the base or
  // the mip address.
  SmallTexelRunVector<kInlineTexelRunCapacity> runs;
  bool are_runs_built = false;
  uint64_t hash = 0;
  uint64_t hash_pending = 0;
  uint64_t gpu_write_count = 0;
  uint64_t cpu_upload_count = 0;
  HotTextureDetector hot_detector;
  // Whether the host copy was loaded from the guest memory.
  bool loaded = false;
  bool is_hash_valid = false;
  bool is_hash_pending = false;

  // The host copy was loaded from the guest memory. A pending hash is of the
  // texels the load read.
  void CompleteLoad(uint64_t new_gpu_write_count,
                    uint64_t new_cpu_upload_count) {
    loaded = true;
    gpu_write_count = new_gpu_write_count;
    cpu_upload_count = new_cpu_upload_count;
    if (is_hash_pending) {
      hash = hash_pending;
      is_hash_valid = true;
      is_hash_pending = false;
    }
  }

  // The host copy isn't what was loaded from the guest memory anymore, or can't
  // be relied on to be. The next write to the memory has to reload it, even one
  // of the same bytes as before.
  void ForgetTexels() {
    loaded = false;
    is_hash_valid = false;
    is_hash_pending = false;
  }
};

enum class TexelCompareDecision {
  kSkipReloadSubpageUnchanged,
  kForceReloadNotComparable,
  kForceReloadExceedsMaxBytes,
  kForceReloadHotCooldown,
  kCompareTexels,
};

inline TexelCompareDecision DecideTexelHashCompare(
    bool comparable, uint32_t size_bytes, bool gpu_written, bool scaled_resolve,
    bool subpage_proved_unchanged, const HotTextureDetector& hot_detector,
    uint64_t current_frame,
    uint32_t max_compare_bytes = kMaxHashCompareBytes) {
  if (!comparable || gpu_written || scaled_resolve || size_bytes == 0) {
    return TexelCompareDecision::kForceReloadNotComparable;
  }
  if (subpage_proved_unchanged) {
    return TexelCompareDecision::kSkipReloadSubpageUnchanged;
  }
  if (size_bytes > max_compare_bytes) {
    return TexelCompareDecision::kForceReloadExceedsMaxBytes;
  }
  if (hot_detector.IsInCooldown(current_frame)) {
    return TexelCompareDecision::kForceReloadHotCooldown;
  }
  return TexelCompareDecision::kCompareTexels;
}

}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_TEXEL_HASH_COMPARE_H_
