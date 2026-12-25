/**
 ******************************************************************************
 * XenDroid: file of the binaries of a title's pipelines, one record each.    *
 ******************************************************************************
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_VULKAN_VULKAN_PIPELINE_BINARY_STORE_H_
#define XENIA_GPU_VULKAN_VULKAN_PIPELINE_BINARY_STORE_H_

// Header-only and Vulkan-free so the host tests can exercise it directly.
//
// VK_KHR_pipeline_binary hands out the compiled pipelines one by one, so unlike
// the VkPipelineCache blob nothing has to be rewritten to add one, and nothing
// but an index has to stay in memory.
//
// File layout (version 1, little-endian), only ever appended to:
//   header, 128 bytes      what the binaries depend on, see Header; a file with
//                          another header is started again
//   records                64 bytes of header (sizes, pipeline key, hashes) and
//                          the payload: for each binary of the pipeline, in the
//                          order of the driver, 48 bytes (sizes and binary key)
//                          and the data, padded to 16 bytes
//
// A process killed while writing leaves a cut last record: only that one is
// dropped. A damaged record header hides where the next record is: it is looked
// for, and what is in between is skipped. The hash of a payload is checked when
// it is read, not at the start.

#include <fcntl.h>
#include <sys/stat.h>
#if defined(_WIN32)
#include <io.h>
#include <share.h>
#else
#include <cerrno>
#include <sys/file.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "xenia/base/xxhash.h"

namespace xe {
namespace gpu {
namespace vulkan {
namespace pipeline_binary_store {

constexpr size_t kMaxKeySize = 32;  // VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR
constexpr size_t kFileHeaderSize = 128;
constexpr size_t kRecordHeaderSize = 64;
constexpr size_t kBinaryHeaderSize = 48;
constexpr size_t kDataAlignment = 16;
constexpr size_t kMaxRecordSize = size_t(64) << 20;
constexpr uint32_t kMaxBinaries = 256;
constexpr uint32_t kFormatVersion = 1;
constexpr char kMagic[8] = {'X', 'D', 'P', 'B', 'I', 'N', 0, 1};
constexpr uint32_t kRecordMagic = 0x52425058;  // "XPBR"
// Failures of the driver in a row before the store is left alone.
constexpr uint32_t kMaxDriverFailures = 4;

// Whether what the driver has is enough for vulkan_pipeline_binary.
enum class Support {
  kUsable,
  kNoExtension,
  kNoMaintenance5,
  kNoFeature,
  // The driver says that its own cache does better than binaries kept by the
  // application.
  kPrefersInternalCache,
};

constexpr Support GetSupport(bool extension, bool maintenance5, bool feature,
                             bool prefers_internal_cache) {
  if (!extension) return Support::kNoExtension;
  if (!maintenance5) return Support::kNoMaintenance5;
  if (!feature) return Support::kNoFeature;
  if (prefers_internal_cache) return Support::kPrefersInternalCache;
  return Support::kUsable;
}

constexpr const char* SupportName(Support support) {
  switch (support) {
    case Support::kUsable: return "enabled";
    case Support::kNoExtension: return "unavailable (no VK_KHR_pipeline_binary)";
    case Support::kNoMaintenance5: return "unavailable (no VK_KHR_maintenance5)";
    case Support::kNoFeature: return "unavailable (pipelineBinaries is off)";
    case Support::kPrefersInternalCache:
      return "not used (the driver prefers its internal cache)";
  }
  return "unknown";
}

// Of a pipeline or of one of its binaries.
struct Key {
  uint32_t size = 0;
  uint8_t data[kMaxKeySize] = {};

  static Key From(const uint8_t* bytes, uint32_t size) {
    Key key;
    // A size of 0 is not a valid key.
    if (size <= kMaxKeySize) {
      key.size = size;
      std::memcpy(key.data, bytes, size);
    }
    return key;
  }
  bool operator==(const Key& other) const {
    return size == other.size && !std::memcmp(data, other.data, kMaxKeySize);
  }
  bool operator!=(const Key& other) const { return !(*this == other); }

  struct Hasher {
    size_t operator()(const Key& key) const {
      return size_t(XXH3_64bits(key.data, sizeof(key.data)));
    }
  };
};

// What the binaries of a file depend on.
struct Header {
  uint32_t vendor_id = 0;
  uint32_t device_id = 0;
  uint32_t driver_version = 0;
  // Of the stored pipelines and of what their shaders are translated to.
  uint32_t pipeline_version = 0;
  uint8_t cache_uuid[16] = {};
  // vkGetPipelineKeyKHR without a pipeline.
  Key global_key;
};

inline void PutU32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, sizeof(v)); }
inline void PutU64(uint8_t* p, uint64_t v) { std::memcpy(p, &v, sizeof(v)); }
inline uint32_t GetU32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, sizeof(v));
  return v;
}
inline uint64_t GetU64(const uint8_t* p) {
  uint64_t v;
  std::memcpy(&v, p, sizeof(v));
  return v;
}

// The same rule as for the VkPipelineCache (vulkan_pipeline_cache_budget.h),
// for a file that has reached its limit.
enum class Limit : uint32_t {
  kNotReached = 0,
  // Filled over several runs, so maybe with pipelines that are not used any
  // more: the next run starts it again.
  kStartAgain = 1,
  // Filled by one run: starting again would lead right back here.
  kAllInUse = 2,
};

constexpr Limit WhenLimitReached(bool started_empty, Limit previous) {
  return started_empty || previous == Limit::kAllInUse ? Limit::kAllInUse
                                                       : Limit::kStartAgain;
}

// Positional access, so that the threads creating pipelines can read while the
// writer appends. Virtual for the tests (a full disk, another process that comes
// at the wrong time).
class File {
 public:
  File() = default;
  File(const File&) = delete;
  File& operator=(const File&) = delete;
  virtual ~File() { Close(); }

  bool Open(const std::filesystem::path& path) {
    Close();
#if defined(_WIN32)
    fd_ = _wsopen(path.c_str(), _O_RDWR | _O_CREAT | _O_BINARY | _O_NOINHERIT,
                  _SH_DENYNO, _S_IREAD | _S_IWRITE);
#else
    fd_ = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
#endif
    return fd_ >= 0;
  }

  void Close() {
    if (fd_ < 0) return;
#if defined(_WIN32)
    _close(fd_);
#else
    close(fd_);
#endif
    fd_ = -1;
  }

  bool is_open() const { return fd_ >= 0; }

  // Whether the path still leads to this file, and not to one that has replaced
  // it since it was opened.
  bool IsAt(const std::filesystem::path& path) const {
#if defined(_WIN32)
    // An open file is not replaced.
    return true;
#else
    struct stat own, there;
    return fstat(fd_, &own) == 0 && stat(path.c_str(), &there) == 0 &&
           own.st_dev == there.st_dev && own.st_ino == there.st_ino;
#endif
  }

  // Only one process may write. False only if another one has the file.
  virtual bool TryLock() {
#if defined(_WIN32)
    return true;
#else
    // A file system without locks is no reason not to write.
    return flock(fd_, LOCK_EX | LOCK_NB) == 0 || errno != EWOULDBLOCK;
#endif
  }
  void Unlock() {
#if !defined(_WIN32)
    if (fd_ >= 0) flock(fd_, LOCK_UN);
#endif
  }

  uint64_t Size() const {
#if defined(_WIN32)
    const int64_t size = _filelengthi64(fd_);
    return size > 0 ? uint64_t(size) : 0;
#else
    struct stat info;
    return fstat(fd_, &info) == 0 ? uint64_t(info.st_size) : 0;
#endif
  }

  bool ReadAt(uint64_t offset, uint8_t* data, size_t size) {
#if defined(_WIN32)
    std::lock_guard<std::mutex> lock(position_mutex_);
    if (_lseeki64(fd_, int64_t(offset), SEEK_SET) < 0) return false;
#endif
    while (size) {
#if defined(_WIN32)
      const int64_t done =
          _read(fd_, data, unsigned(std::min(size, size_t(1) << 30)));
#else
      const int64_t done = pread(fd_, data, size, off_t(offset));
      if (done < 0 && errno == EINTR) continue;
#endif
      if (done <= 0) return false;
      offset += uint64_t(done);
      data += done;
      size -= size_t(done);
    }
    return true;
  }

  // May have written a part of the data if it returns false.
  virtual bool WriteAt(uint64_t offset, const uint8_t* data, size_t size) {
#if defined(_WIN32)
    std::lock_guard<std::mutex> lock(position_mutex_);
    if (_lseeki64(fd_, int64_t(offset), SEEK_SET) < 0) return false;
#endif
    while (size) {
#if defined(_WIN32)
      const int64_t done =
          _write(fd_, data, unsigned(std::min(size, size_t(1) << 30)));
#else
      const int64_t done = pwrite(fd_, data, size, off_t(offset));
      if (done < 0 && errno == EINTR) continue;
#endif
      if (done <= 0) return false;
      offset += uint64_t(done);
      data += done;
      size -= size_t(done);
    }
    return true;
  }

  bool Truncate(uint64_t size) {
#if defined(_WIN32)
    std::lock_guard<std::mutex> lock(position_mutex_);
    return _chsize_s(fd_, int64_t(size)) == 0;
#else
    return ftruncate(fd_, off_t(size)) == 0;
#endif
  }

 private:
  int fd_ = -1;
#if defined(_WIN32)
  std::mutex position_mutex_;
#endif
};

// The binaries of one pipeline on their way to the file.
class RecordBuilder {
 public:
  RecordBuilder() : bytes_(kRecordHeaderSize) {}

  // Adds a binary of up to `size` bytes. fill(uint8_t* data, size_t& size,
  // Key& key) writes it straight into the record, false if it could not.
  template <typename Fill>
  bool Add(size_t size, Fill&& fill) {
    const size_t start = bytes_.size();
    if (!size || size > kMaxRecordSize || count_ >= kMaxBinaries ||
        start + kBinaryHeaderSize + size + kDataAlignment > kMaxRecordSize) {
      return false;
    }
    bytes_.resize(start + kBinaryHeaderSize + size);
    Key key;
    size_t written = size;
    if (!fill(bytes_.data() + start + kBinaryHeaderSize, written, key) ||
        !written || written > size || !key.size || key.size > kMaxKeySize) {
      bytes_.resize(start);
      return false;
    }
    bytes_.resize(start + kBinaryHeaderSize +
                  (written + kDataAlignment - 1) / kDataAlignment *
                      kDataAlignment);
    uint8_t* const header = bytes_.data() + start;
    PutU32(header, key.size);
    PutU32(header + 4, uint32_t(written));
    std::memcpy(header + 8, key.data, kMaxKeySize);
    ++count_;
    return true;
  }

  uint32_t count() const { return count_; }

  // The whole record, ready to be written.
  std::vector<uint8_t> Finish(const Key& pipeline_key) && {
    uint8_t* const header = bytes_.data();
    PutU32(header, kRecordMagic);
    PutU32(header + 4, uint32_t(bytes_.size() - kRecordHeaderSize));
    PutU32(header + 8, count_);
    PutU32(header + 12, pipeline_key.size);
    std::memcpy(header + 16, pipeline_key.data, kMaxKeySize);
    PutU64(header + 48, XXH3_64bits(header + kRecordHeaderSize,
                                    bytes_.size() - kRecordHeaderSize));
    PutU64(header + 56, XXH3_64bits(header, 56));
    return std::move(bytes_);
  }

 private:
  std::vector<uint8_t> bytes_;
  uint32_t count_ = 0;
};

// The binaries of one pipeline, in the order the driver gave them.
struct StoredPipeline {
  struct Binary {
    Key key;
    const uint8_t* data = nullptr;
    size_t size = 0;
  };
  std::vector<Binary> binaries;
  // What the binaries point into.
  std::shared_ptr<const std::vector<uint8_t>> record;
};

// The size of the whole record, 0 if this is not the header of one.
inline size_t ReadRecordHeader(const uint8_t* header, Key& key) {
  if (GetU32(header) != kRecordMagic ||
      GetU64(header + 56) != XXH3_64bits(header, 56)) {
    return 0;
  }
  const size_t payload = GetU32(header + 4);
  key = Key::From(header + 16, GetU32(header + 12));
  if (!key.size || !payload || payload > kMaxRecordSize) return 0;
  return kRecordHeaderSize + payload;
}

// Fills `out` from a whole record, false if anything about it is wrong: the
// driver never gets data that is not what it gave.
inline bool ParseRecord(std::shared_ptr<const std::vector<uint8_t>> record,
                        const Key& key, StoredPipeline& out) {
  const std::vector<uint8_t>& bytes = *record;
  Key record_key;
  if (bytes.size() < kRecordHeaderSize ||
      ReadRecordHeader(bytes.data(), record_key) != bytes.size() ||
      record_key != key ||
      GetU64(bytes.data() + 48) !=
          XXH3_64bits(bytes.data() + kRecordHeaderSize,
                      bytes.size() - kRecordHeaderSize)) {
    return false;
  }
  const uint32_t count = GetU32(bytes.data() + 8);
  if (!count || count > kMaxBinaries) return false;
  out.binaries.clear();
  out.binaries.reserve(count);
  size_t offset = kRecordHeaderSize;
  for (uint32_t i = 0; i < count; ++i) {
    if (bytes.size() - offset < kBinaryHeaderSize) return false;
    const uint8_t* const header = bytes.data() + offset;
    offset += kBinaryHeaderSize;
    StoredPipeline::Binary binary;
    binary.key = Key::From(header + 8, GetU32(header));
    binary.size = GetU32(header + 4);
    binary.data = bytes.data() + offset;
    const size_t padded =
        (binary.size + kDataAlignment - 1) / kDataAlignment * kDataAlignment;
    if (!binary.key.size || !binary.size || bytes.size() - offset < padded) {
      return false;
    }
    offset += padded;
    out.binaries.push_back(binary);
  }
  if (offset != bytes.size()) return false;
  out.record = std::move(record);
  return true;
}

// The file of one title for one run. Load, CanStore and Enqueue are called from
// all the threads creating pipelines and never wait for the disk to write; one
// thread of the store appends.
class Store {
 public:
  struct Options {
    uint64_t max_bytes = uint64_t(512) << 20;
    // Of the records waiting to be written. More are dropped, not waited for.
    size_t max_queue_bytes = size_t(16) << 20;
    // Replaced records are left out of the file at the start of a run when they
    // take this much, and a quarter of it.
    uint64_t min_dead_bytes = uint64_t(1) << 20;
    // How much is read, in all, to find the records after damaged ones: a file
    // full of garbage must not hold up the start of the title. A bit more than
    // the largest record.
    uint64_t max_search_bytes = kMaxRecordSize + (size_t(1) << 20);
    // Runs first on the writer thread (its priority).
    std::function<void()> writer_init;
    // Why the store has stopped taking or giving pipelines, once for each
    // reason. From any thread.
    std::function<void(const std::string&)> warn;
    // For the tests, a File by default.
    std::function<std::unique_ptr<File>()> make_file;
  };

  struct Stats {
    size_t entries = 0;
    uint64_t file_bytes = 0;
    uint64_t loaded = 0;
    uint64_t stored = 0;
    // Compiled without the VkPipelineCache and not stored either.
    uint64_t dropped = 0;
  };

  // Null with the reason in `description` if there is no way to use the file.
  static std::shared_ptr<Store> Open(const std::filesystem::path& path,
                                     const Header& header, Options options,
                                     std::string& description) {
    std::shared_ptr<Store> store(new Store(path, header, std::move(options)));
    if (!store->OpenFile(description)) return nullptr;
    // Nothing reads the file yet, the title is only starting.
    if (store->writable_ &&
        store->dead_bytes_ >= std::max(store->options_.min_dead_bytes,
                                       store->end_ / 4)) {
      const std::string opened = description;
      const bool compacted = store->Compact();
      if (!(store->file_->is_open() ? store->ReadFile(description)
                                    : store->OpenFile(description))) {
        return nullptr;
      }
      if (compacted) {
        // What was damaged is only in the first description.
        description = opened + "; compacted to " + description;
      }
    }
    if (store->writable_) {
      store->writer_ = std::thread([raw = store.get()]() { raw->Write(); });
    }
    return store;
  }

  Store(const Store&) = delete;
  Store& operator=(const Store&) = delete;
  ~Store() { Close(); }

  // Writes what is queued and lets go of the file for the next owner. Threads
  // still creating pipelines may go on using the store: they can read, and what
  // they add is dropped.
  void Close() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      closing_ = true;
    }
    wake_.notify_one();
    if (writer_.joinable()) {
      writer_.join();
      file_->Unlock();
    }
  }

  // The binaries of a pipeline, false if it is not there or not readable.
  bool Load(const Key& key, StoredPipeline& out) {
    Entry entry;
    std::shared_ptr<const std::vector<uint8_t>> record;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (disabled_) return false;
      const auto pending = pending_.find(key);
      if (pending != pending_.end()) {
        record = pending->second;
      } else {
        const auto it = index_.find(key);
        if (it == index_.end()) return false;
        entry = it->second;
      }
    }
    if (!record) {
      auto bytes = std::make_shared<std::vector<uint8_t>>(entry.size);
      if (file_->ReadAt(entry.offset, bytes->data(), bytes->size())) {
        record = std::move(bytes);
      }
    }
    if (record && ParseRecord(std::move(record), key, out)) return true;
    // To be compiled and stored again.
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = index_.find(key);
    if (it != index_.end() && it->second.offset == entry.offset) {
      index_.erase(it);
    }
    return false;
  }

  // Whether Enqueue would take this pipeline: getting the binaries out of the
  // driver costs time, and needs the pipeline created without the
  // VkPipelineCache.
  bool CanStore(const Key& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    return CanStoreLocked(key) && queued_bytes_ < options_.max_queue_bytes;
  }

  // Never waits: with the queue full the pipeline is dropped, and stored by the
  // run that compiles it again.
  bool Enqueue(const Key& key, RecordBuilder&& builder) {
    if (!builder.count() || !key.size) return false;
    auto record = std::make_shared<const std::vector<uint8_t>>(
        std::move(builder).Finish(key));
    {
      std::lock_guard<std::mutex> lock(mutex_);
      // Two threads have compiled the same one.
      if (index_.count(key) || pending_.count(key)) return false;
      if (!CanStoreLocked(key) ||
          record->size() > options_.max_queue_bytes - queued_bytes_) {
        ++stats_.dropped;
        return false;
      }
      queued_bytes_ += record->size();
      pending_.emplace(key, std::move(record));
      queue_.push_back(key);
    }
    wake_.notify_one();
    return true;
  }

  // The driver took the binaries of a stored pipeline.
  void NoteLoaded() {
    refused_in_a_row_.store(0, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(mutex_);
    ++stats_.loaded;
  }
  // It did not: they are stored again, unless it is not just about this one.
  void NoteRefused(const Key& key) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      index_.erase(key);
    }
    if (refused_in_a_row_.fetch_add(1, std::memory_order_relaxed) + 1 ==
        kMaxDriverFailures) {
      {
        std::lock_guard<std::mutex> lock(mutex_);
        disabled_ = true;
      }
      Warn("the driver refuses the stored binaries, not used in this run");
    }
  }
  // Compiled to be stored, but the driver did not give its binaries.
  void NoteDropped() {
    std::lock_guard<std::mutex> lock(mutex_);
    ++stats_.dropped;
  }
  // Whether the driver gave the binaries of a pipeline it was asked them for.
  void NoteCaptured(bool success) {
    if (success) {
      capture_failures_in_a_row_.store(0, std::memory_order_relaxed);
    } else if (capture_failures_in_a_row_.fetch_add(
                   1, std::memory_order_relaxed) +
                   1 ==
               kMaxDriverFailures) {
      {
        std::lock_guard<std::mutex> lock(mutex_);
        failed_ = true;
      }
      Warn(
          "the driver does not give the binaries of its pipelines, no more is "
          "stored in this run");
    }
  }

  Stats GetStats() {
    std::lock_guard<std::mutex> lock(mutex_);
    Stats stats = stats_;
    stats.entries = index_.size() + pending_.size();
    stats.file_bytes = end_;
    return stats;
  }

  // Of another process, which goes on adding to the file.
  bool read_only() const { return !writable_; }

 private:
  struct Entry {
    uint64_t offset = 0;
    size_t size = 0;
  };

  Store(std::filesystem::path path, const Header& header, Options options)
      : path_(std::move(path)), options_(std::move(options)) {
    uint8_t* const p = header_;
    std::memcpy(p, kMagic, sizeof(kMagic));
    PutU32(p + 8, uint32_t(kFileHeaderSize));
    PutU32(p + 12, kFormatVersion);
    PutU32(p + 16, header.vendor_id);
    PutU32(p + 20, header.device_id);
    PutU32(p + 24, header.driver_version);
    PutU32(p + 28, header.pipeline_version);
    std::memcpy(p + 32, header.cache_uuid, sizeof(header.cache_uuid));
    PutU32(p + 48, header.global_key.size);
    std::memcpy(p + 52, header.global_key.data, kMaxKeySize);
    PutU64(p + kHeaderHashOffset, XXH3_64bits(p, kHeaderHashOffset));
  }

  std::unique_ptr<File> MakeFile() const {
    return options_.make_file ? options_.make_file() : std::make_unique<File>();
  }

  // Before there is a writer or a reader.
  bool OpenFile(std::string& description) {
    // The process that had the file may have replaced it (Compact) after it was
    // opened here and before it was locked: what is written to the old one is
    // lost. Not again and again, that is a file system without stable inodes.
    for (int attempt = 0; attempt < 4; ++attempt) {
      file_ = MakeFile();
      if (!file_->Open(path_)) {
        description = "could not open the file";
        return false;
      }
      writable_ = file_->TryLock();
      if (file_->IsAt(path_)) break;
    }
    return ReadFile(description);
  }

  // Of the file as it is open.
  bool ReadFile(std::string& description) {
    index_.clear();
    dead_bytes_ = 0;
    const uint64_t size = file_->Size();
    uint8_t header[kFileHeaderSize];
    const bool own = size >= kFileHeaderSize &&
                     file_->ReadAt(0, header, sizeof(header)) &&
                     !std::memcmp(header, header_, kLimitOffset);
    limit_ = own ? Limit(GetU32(header + kLimitOffset)) : Limit::kNotReached;
    if (!own || limit_ == Limit::kStartAgain) {
      if (!writable_) {
        description = "another process is starting the file again";
        return false;
      }
      limit_ = Limit::kNotReached;
      if (!file_->Truncate(0) ||
          !file_->WriteAt(0, header_, sizeof(header_))) {
        file_->Truncate(0);
        description = "could not write to the file";
        return false;
      }
      end_ = kFileHeaderSize;
      description = !size ? "new"
                    : own ? "full of what earlier runs left, started again"
                          : "of another driver or version, started again";
    } else {
      const uint64_t skipped = Scan(size);
      description = std::to_string(index_.size()) + " pipelines in " +
                    std::to_string(end_) + " bytes";
      if (skipped) {
        description += ", " + std::to_string(skipped) +
                       " bytes of damaged records skipped";
      }
      if (end_ != size) {
        description += ", " + std::to_string(size - end_) +
                       " bytes without a whole record dropped from the end";
        // If this fails the next record goes over them all the same.
        if (writable_) file_->Truncate(end_);
      }
      if (!writable_) description += ", in use by another process: only read";
    }
    started_empty_ = index_.empty();
    full_ = limit_ == Limit::kAllInUse;
    return true;
  }

  // Indexes the records from their headers alone. Returns how many bytes before
  // the last whole record are not of any.
  uint64_t Scan(uint64_t size) {
    uint64_t skipped = 0;
    uint64_t search_left = options_.max_search_bytes;
    uint64_t offset = end_ = kFileHeaderSize;
    uint8_t header[kRecordHeaderSize];
    while (size - offset >= kRecordHeaderSize &&
           file_->ReadAt(offset, header, sizeof(header))) {
      Key key;
      const size_t record_size = ReadRecordHeader(header, key);
      if (!record_size) {
        offset = FindRecord(offset + kDataAlignment, size, search_left);
        if (!offset) break;
        continue;
      }
      // Cut while it was being written, so the last one.
      if (record_size > size - offset) break;
      Entry& entry = index_[key];
      dead_bytes_ += entry.size + (offset - end_);
      skipped += offset - end_;
      entry.offset = offset;
      entry.size = record_size;
      offset += record_size;
      end_ = offset;
    }
    return skipped;
  }

  // The first record header at `offset` or after it, 0 if there is none or it
  // takes reading more than `left` bytes. Takes what it reads from them.
  uint64_t FindRecord(uint64_t offset, uint64_t size, uint64_t& left) {
    std::vector<uint8_t> chunk;
    // The next record is often near: many damaged ones must not use up `left`
    // with what is read past each.
    size_t chunk_size = kSearchChunkSize / 16;
    while (size - offset >= kRecordHeaderSize && left >= kRecordHeaderSize) {
      chunk.resize(size_t(
          std::min({uint64_t(chunk_size), size - offset, left})));
      chunk_size = std::min(chunk_size * 4, kSearchChunkSize);
      if (!file_->ReadAt(offset, chunk.data(), chunk.size())) return 0;
      left -= chunk.size();
      size_t at = 0;
      for (; chunk.size() - at >= kRecordHeaderSize; at += kDataAlignment) {
        Key key;
        if (ReadRecordHeader(chunk.data() + at, key)) return offset + at;
      }
      // The next chunk starts with the header that did not fit in this one.
      offset += at;
    }
    return 0;
  }

  // Leaves the replaced and the damaged records out. The old file stays if
  // anything fails. No other process gets to write in between: the old file is
  // locked until the new one, locked too, has its name.
  bool Compact() {
    std::filesystem::path temp_path = path_;
    temp_path += ".tmp";
    std::vector<Entry> entries;
    entries.reserve(index_.size());
    for (const auto& pair : index_) entries.push_back(pair.second);
    std::sort(
        entries.begin(), entries.end(),
        [](const Entry& a, const Entry& b) { return a.offset < b.offset; });
    std::error_code ec;
    std::filesystem::remove(temp_path, ec);
    std::unique_ptr<File> temp = MakeFile();
    bool ok = temp->Open(temp_path) && temp->TryLock() &&
              temp->WriteAt(0, header_, sizeof(header_));
    uint64_t end = kFileHeaderSize;
    std::vector<uint8_t> record;
    for (const Entry& entry : entries) {
      if (!ok) break;
      record.resize(entry.size);
      ok = file_->ReadAt(entry.offset, record.data(), record.size()) &&
           temp->WriteAt(end, record.data(), record.size());
      end += entry.size;
    }
#if defined(_WIN32)
    // Windows does not rename open files.
    temp->Close();
    file_->Close();
#endif
    if (ok) {
      std::filesystem::rename(temp_path, path_, ec);
      ok = !ec;
    }
    if (!ok) std::filesystem::remove(temp_path, ec);
#if !defined(_WIN32)
    if (ok) file_ = std::move(temp);
#endif
    return ok;
  }

  bool CanStoreLocked(const Key& key) const {
    return writable_ && !closing_ && !disabled_ && !failed_ && !full_ &&
           !index_.count(key) && !pending_.count(key);
  }

  void Warn(const std::string& message) const {
    if (options_.warn) options_.warn(message);
  }

  // The writer thread, the only one to touch the file other than to read.
  void Write() {
    if (options_.writer_init) options_.writer_init();
    std::unique_lock<std::mutex> lock(mutex_);
    while (true) {
      wake_.wait(lock, [this]() { return closing_ || !queue_.empty(); });
      if (queue_.empty()) return;
      const Key key = queue_.front();
      queue_.pop_front();
      const std::shared_ptr<const std::vector<uint8_t>> record =
          pending_.find(key)->second;
      const uint64_t offset = end_;
      bool write = !failed_ && !full_ && !disabled_;
      bool reached_limit = false;
      bool failed = false;
      if (write && offset + record->size() > options_.max_bytes) {
        write = false;
        reached_limit = true;
        full_ = true;
      }
      lock.unlock();
      if (reached_limit) {
        uint8_t limit[4];
        limit_ = WhenLimitReached(started_empty_, limit_);
        PutU32(limit, uint32_t(limit_));
        file_->WriteAt(kLimitOffset, limit, sizeof(limit));
        Warn("the file is at its limit of " +
             std::to_string(options_.max_bytes) + " bytes; " +
             (limit_ == Limit::kAllInUse ? "all of it in use, it stays as it is"
                                         : "the next run starts it again"));
      }
      if (write && !file_->WriteAt(offset, record->data(), record->size())) {
        failed = true;
        file_->Truncate(offset);
        Warn("could not write (disk full?), no more is stored in this run");
      }
      lock.lock();
      // Indexed only once it is all there, so that no thread reads half of it.
      if (write && !failed) {
        index_[key] = {offset, record->size()};
        end_ = offset + record->size();
        ++stats_.stored;
      } else {
        ++stats_.dropped;
        failed_ |= failed;
      }
      queued_bytes_ -= record->size();
      pending_.erase(key);
    }
  }

  static constexpr size_t kHeaderHashOffset = 112;
  // Written in place, so not covered by the hash.
  static constexpr size_t kLimitOffset = 120;
  static constexpr size_t kSearchChunkSize = size_t(64) << 10;

  const std::filesystem::path path_;
  const Options options_;
  uint8_t header_[kFileHeaderSize] = {};

  // Set before any other thread has the store.
  std::unique_ptr<File> file_;
  std::thread writer_;
  bool writable_ = false;
  bool started_empty_ = false;
  uint64_t dead_bytes_ = 0;

  // Of the writer thread once it runs.
  Limit limit_ = Limit::kNotReached;

  std::atomic<uint32_t> refused_in_a_row_{0};
  std::atomic<uint32_t> capture_failures_in_a_row_{0};

  std::mutex mutex_;
  std::condition_variable wake_;
  // Some 100 bytes for each pipeline, the binaries stay in the file.
  std::unordered_map<Key, Entry, Key::Hasher> index_;
  std::unordered_map<Key, std::shared_ptr<const std::vector<uint8_t>>,
                     Key::Hasher>
      pending_;
  std::deque<Key> queue_;
  size_t queued_bytes_ = 0;
  uint64_t end_ = 0;
  Stats stats_;
  bool closing_ = false;
  // Neither read nor added to any more.
  bool disabled_ = false;
  // Not added to any more.
  bool failed_ = false;
  bool full_ = false;
};

enum class DriverResult {
  kCreated,
  kRefused,
  // Nothing wrong with the binaries.
  kOutOfMemory,
};

enum class CreatedFrom {
  // Not created here: to be created as without the store.
  kNothing,
  kStoredBinaries,
  // Compiled without the VkPipelineCache, with its binaries on their way to the
  // file or, if there was no way to get them there, dropped.
  kCompiler,
};

// Creates a pipeline from its stored binaries, or compiles it and stores them.
// A failure of any kind leaves it to the caller to create it the usual way.
//
// Driver, for one pipeline:
//   bool GetKey(Key& key)
//   DriverResult CreateFromBinaries(const StoredPipeline& stored)
//   bool CreateCapturing()               keeping its binaries to be read
//   bool ReadBinaries(RecordBuilder& builder)
//   void ReleaseCaptured()               after ReadBinaries, whatever it says
template <typename Driver>
CreatedFrom CreatePipeline(Store& store, Driver& driver) {
  Key key;
  if (!driver.GetKey(key) || !key.size) return CreatedFrom::kNothing;
  StoredPipeline stored;
  if (store.Load(key, stored)) {
    switch (driver.CreateFromBinaries(stored)) {
      case DriverResult::kCreated:
        store.NoteLoaded();
        return CreatedFrom::kStoredBinaries;
      case DriverResult::kRefused:
        store.NoteRefused(key);
        break;
      case DriverResult::kOutOfMemory:
        return CreatedFrom::kNothing;
    }
  }
  if (!store.CanStore(key)) return CreatedFrom::kNothing;
  if (!driver.CreateCapturing()) {
    store.NoteCaptured(false);
    return CreatedFrom::kNothing;
  }
  RecordBuilder builder;
  const bool read = driver.ReadBinaries(builder) && builder.count();
  // Before another thread gets to see the pipeline.
  driver.ReleaseCaptured();
  store.NoteCaptured(read);
  if (read) {
    store.Enqueue(key, std::move(builder));
  } else {
    store.NoteDropped();
  }
  return CreatedFrom::kCompiler;
}

}  // namespace pipeline_binary_store
}  // namespace vulkan
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_VULKAN_VULKAN_PIPELINE_BINARY_STORE_H_
