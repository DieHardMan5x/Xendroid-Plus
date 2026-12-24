/**
 ******************************************************************************
 * XenDroid: how big a title's VkPipelineCache may get.                       *
 ******************************************************************************
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_VULKAN_VULKAN_PIPELINE_CACHE_BUDGET_H_
#define XENIA_GPU_VULKAN_VULKAN_PIPELINE_CACHE_BUDGET_H_

// A VkPipelineCache only grows: there is no call to list or drop its entries,
// so the pipelines of older versions of the emulator stay in the file for good.
// A fixed cap that stops the saving once reached keeps exactly those and throws
// the new ones away: Gears of War 3 started from the same 45 MB every time and
// compiled its 8000 pipelines again (#274, and the same in #231 and #243). The
// 48 MiB of that cap were set when the libraries still kept their link-time IR,
// which made 200 MB files take 2 GB of the heap (#207); without it an entry
// costs what the pipeline needs anyway, 12 to 26 KB for each one.
//
// So everything in use is always saved, and a file that may hold entries nobody
// asks for is started again once it is over the budget. It is stamped with the
// version that filled it, so that a game that really needs more than the budget
// is not started again each time.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "xenia/gpu/vulkan/vulkan_pipeline_cache_file.h"

namespace xe {
namespace gpu {
namespace vulkan {
namespace pipeline_cache_budget {

// Budget of one title: 1/32 of the memory of the device, as the driver keeps
// each entry of the file in the heap. Pass 0 when the memory is not known.
constexpr uint64_t MaxBytes(uint64_t physical_memory_bytes) {
  return std::clamp(physical_memory_bytes / 32, uint64_t(128) << 20,
                    uint64_t(256) << 20);
}

// Nothing bigger is loaded or written, in use or not: both take a buffer of the
// size of the file.
constexpr uint64_t HardMaxBytes(uint64_t max_bytes) { return max_bytes * 2; }

// Whether a file that other versions of the emulator have written to is dropped
// at the start of the title. With no stored pipeline left (their format has
// changed), half of the budget is enough: the new ones need the other half.
constexpr bool ShouldStartAgain(uint64_t file_bytes, size_t stored_pipelines,
                                uint64_t max_bytes) {
  return file_bytes > (stored_pipelines ? max_bytes : max_bytes / 2);
}

// Each save writes the whole file: spaced so that a big one is not written
// faster than 2.5 MB/s, what the old cap came to in play (48 MiB every 20 s).
constexpr uint64_t SaveIntervalMs(uint64_t base_ms, uint64_t cache_bytes) {
  return std::max(base_ms, cache_bytes / 2500);
}

// The file of one title for one run. Not thread-safe, like the store it wraps.
class BudgetedStore {
 public:
  // version: of the stored pipelines; it goes up when what the shaders are
  // translated to changes, which is what makes entries useless.
  BudgetedStore(std::filesystem::path main_path,
                const pipeline_cache_file::Identity& identity,
                uint64_t max_bytes, uint32_t version)
      : store_(main_path, identity, HardMaxBytes(max_bytes)),
        // "<stem>.<driver>.vk.ver", as each driver has a file of its own.
        stamp_path_(pipeline_cache_file::ArchivePath(main_path, identity)
                        .replace_extension(".ver")),
        max_bytes_(max_bytes),
        version_(version) {}

  // Data to seed vkCreatePipelineCache with, empty to start from nothing.
  std::vector<uint8_t> LoadForCreate(size_t stored_pipelines,
                                     std::string& description) {
    std::vector<uint8_t> data = store_.LoadForCreate(description);
    const Stamp stamp = ReadStamp();
    own_ = stamp == Stamp::kOwn || stamp == Stamp::kOwnFull;
    full_ = stamp == Stamp::kOwnFull;
    if (!data.empty() &&
        (stamp == Stamp::kStartAgain ||
         (!own_ &&
          ShouldStartAgain(data.size(), stored_pipelines, max_bytes_)))) {
      description += "; " + std::to_string(data.size()) +
                     " bytes with entries of other versions, started again";
      std::vector<uint8_t>().swap(data);
    }
    started_empty_ = data.empty();
    if (started_empty_) {
      own_ = true;
      full_ = false;
    }
    stamped_ = own_ && !started_empty_;
    // Unless it came from the archive of this driver, to be moved back.
    std::error_code ec;
    if (!started_empty_ &&
        std::filesystem::file_size(store_.main_path(), ec) ==
            data.size() + pipeline_cache_file::kEnvelopeSize) {
      saved_bytes_ = data.size();
    }
    return data;
  }

  // Whether a cache of this size is to be saved. Over the limit it is not: the
  // first time, sees to it that the next runs go on saving and describes how.
  bool ShouldSave(uint64_t cache_bytes, std::string& description) {
    description.clear();
    // It only grows, so there is nothing new in one of the same size.
    if (cache_bytes == saved_bytes_) {
      return false;
    }
    if (cache_bytes <= store_.max_bytes()) {
      return true;
    }
    if (!out_of_room_) {
      out_of_room_ = true;
      description = std::to_string(cache_bytes) + " bytes is over the " +
                    std::to_string(store_.max_bytes()) + " byte limit; ";
      if (started_empty_ || full_) {
        // This run or an earlier one of this version made every entry: they are
        // in use, and starting again would lead right back here.
        WriteStamp(Stamp::kOwnFull);
        description += "all of it in use, the file stays as it is";
      } else {
        WriteStamp(Stamp::kStartAgain);
        description += "the next run starts it again";
      }
    }
    return false;
  }

  bool Save(const uint8_t* data, size_t size, std::string& description) {
    if (!store_.Save(data, size, description)) {
      return false;
    }
    // After the file, never before: the stamp vouches for its contents.
    if (own_ && !stamped_) {
      stamped_ = WriteStamp(Stamp::kOwn);
    }
    saved_bytes_ = size;
    return true;
  }

  uint64_t max_bytes() const { return max_bytes_; }

 private:
  enum class Stamp {
    kNone,        // no file, or of another version
    kOwn,         // every entry is of this version
    kOwnFull,     // the same, and this version alone needs more than the limit
    kStartAgain,  // the last run could not save, and not for lack of a budget
  };

  Stamp ReadStamp() const {
    std::string stamp(32, '\0');
    FILE* file = std::fopen(stamp_path_.string().c_str(), "rb");
    stamp.resize(file ? std::fread(stamp.data(), 1, stamp.size(), file) : 0);
    if (file) std::fclose(file);
    if (stamp == StampText(Stamp::kOwn)) return Stamp::kOwn;
    if (stamp == StampText(Stamp::kOwnFull)) return Stamp::kOwnFull;
    if (stamp == StampText(Stamp::kStartAgain)) return Stamp::kStartAgain;
    return Stamp::kNone;
  }

  bool WriteStamp(Stamp stamp) const {
    FILE* file = std::fopen(stamp_path_.string().c_str(), "wb");
    if (!file) return false;
    const std::string text = StampText(stamp);
    const bool written =
        std::fwrite(text.data(), 1, text.size(), file) == text.size();
    return std::fclose(file) == 0 && written;
  }

  std::string StampText(Stamp stamp) const {
    if (stamp == Stamp::kStartAgain) return "start again\n";
    return std::to_string(version_) +
           (stamp == Stamp::kOwnFull ? " full\n" : "\n");
  }

  pipeline_cache_file::Store store_;
  std::filesystem::path stamp_path_;
  uint64_t max_bytes_;
  uint32_t version_;
  // Of the data in the main file, 0 if that is not of this driver.
  uint64_t saved_bytes_ = 0;
  // Every entry is of this version, and this version is known to need more than
  // the limit.
  bool own_ = false;
  bool full_ = false;
  bool started_empty_ = false;
  bool stamped_ = false;
  bool out_of_room_ = false;
};

}  // namespace pipeline_cache_budget
}  // namespace vulkan
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_VULKAN_VULKAN_PIPELINE_CACHE_BUDGET_H_
