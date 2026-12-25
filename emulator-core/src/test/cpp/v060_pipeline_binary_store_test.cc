// Host test of the file of the pipelines' binaries (vulkan_pipeline_binary):
// the production store on real files, and the production order of the calls to
// the driver with a stand-in for it.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "xenia/gpu/vulkan/vulkan_pipeline_binary_store.h"

#if !defined(_WIN32)
#include <sys/mman.h>
#include <sys/wait.h>
#endif

namespace fs = std::filesystem;
namespace pbs = xe::gpu::vulkan::pipeline_binary_store;

namespace {

std::atomic<int> g_failed{0};

#define CHECK(condition)                                                    \
  do {                                                                      \
    if (!(condition)) {                                                     \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                   #condition);                                             \
      ++g_failed;                                                           \
    }                                                                       \
  } while (0)

using Bytes = std::vector<uint8_t>;

fs::path g_directory;

pbs::Key MakeKey(uint32_t id) {
  uint8_t bytes[20] = {};
  std::memcpy(bytes, &id, sizeof(id));
  bytes[19] = 0xA5;
  return pbs::Key::From(bytes, sizeof(bytes));
}

// Of pipeline `id`: one to three binaries, of odd sizes, that differ in all.
std::vector<Bytes> MakeBinaries(uint32_t id, uint32_t version = 0) {
  std::vector<Bytes> binaries(1 + id % 3);
  for (size_t i = 0; i < binaries.size(); ++i) {
    binaries[i].resize(37 + (id * 13 + i * 101) % 300);
    for (size_t j = 0; j < binaries[i].size(); ++j) {
      binaries[i][j] = uint8_t(id * 7 + i * 31 + j + version * 91);
    }
  }
  return binaries;
}

pbs::RecordBuilder MakeRecord(uint32_t id, uint32_t version = 0) {
  pbs::RecordBuilder builder;
  const std::vector<Bytes> binaries = MakeBinaries(id, version);
  for (size_t i = 0; i < binaries.size(); ++i) {
    // The driver may need less than it said.
    CHECK(builder.Add(binaries[i].size() + i,
                      [&](uint8_t* data, size_t& size, pbs::Key& key) {
                        size = binaries[i].size();
                        std::memcpy(data, binaries[i].data(), size);
                        key = MakeKey(id * 16 + uint32_t(i));
                        return true;
                      }));
  }
  return builder;
}

bool Matches(const pbs::StoredPipeline& stored, uint32_t id,
             uint32_t version = 0) {
  const std::vector<Bytes> binaries = MakeBinaries(id, version);
  if (stored.binaries.size() != binaries.size()) return false;
  for (size_t i = 0; i < binaries.size(); ++i) {
    const auto& binary = stored.binaries[i];
    if (binary.key != MakeKey(id * 16 + uint32_t(i)) ||
        binary.size != binaries[i].size() ||
        std::memcmp(binary.data, binaries[i].data(), binary.size)) {
      return false;
    }
    // Drivers read words straight from it.
    if ((binary.data - stored.record->data()) % 16) {
      return false;
    }
  }
  return true;
}

bool Has(pbs::Store& store, uint32_t id, uint32_t version = 0) {
  pbs::StoredPipeline stored;
  return store.Load(MakeKey(id), stored) && Matches(stored, id, version);
}

pbs::Header MakeHeader() {
  pbs::Header header;
  header.vendor_id = 0x5143;
  header.device_id = 0x44050A00;
  header.driver_version = 26;
  header.pipeline_version = 1234;
  std::memset(header.cache_uuid, 0x5A, sizeof(header.cache_uuid));
  header.global_key = MakeKey(0xFFFF);
  return header;
}

struct Run {
  std::string description;
  std::vector<std::string> warnings;
  std::mutex mutex;
  pbs::Store::Options options;
  std::shared_ptr<pbs::Store> store;

  std::shared_ptr<pbs::Store>& Start(const fs::path& path,
                                     const pbs::Header& header = MakeHeader()) {
    options.warn = [this](const std::string& message) {
      std::lock_guard<std::mutex> lock(mutex);
      warnings.push_back(message);
    };
    store = pbs::Store::Open(path, header, options, description);
    return store;
  }
  size_t warning_count() {
    std::lock_guard<std::mutex> lock(mutex);
    return warnings.size();
  }
};

// Whether it came true, so that a defect fails the test instead of hanging it.
template <typename Condition>
bool WaitFor(Condition&& condition) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!condition()) {
    if (std::chrono::steady_clock::now() > end) return false;
    std::this_thread::yield();
  }
  return true;
}

fs::path NewPath(const char* name) {
  const fs::path path = g_directory / name;
  fs::remove(path);
  return path;
}

void Fill(const fs::path& path, uint32_t first, uint32_t count) {
  Run run;
  if (!run.Start(path)) {
    CHECK(false);
    return;
  }
  for (uint32_t id = first; id < first + count; ++id) {
    CHECK(run.store->Enqueue(MakeKey(id), MakeRecord(id)));
  }
}

Bytes ReadAll(const fs::path& path) {
  Bytes bytes(size_t(fs::file_size(path)));
  FILE* file = std::fopen(path.string().c_str(), "rb");
  CHECK(file && std::fread(bytes.data(), 1, bytes.size(), file) == bytes.size());
  if (file) std::fclose(file);
  return bytes;
}

void WriteAll(const fs::path& path, const uint8_t* data, size_t size) {
  FILE* file = std::fopen(path.string().c_str(), "wb");
  CHECK(file && std::fwrite(data, 1, size, file) == size);
  if (file) std::fclose(file);
}

void TestWritesAndReadsBack() {
  const fs::path path = NewPath("basic.pbin");
  {
    Run run;
    CHECK(run.Start(path) != nullptr);
    CHECK(run.description == "new");
    CHECK(!Has(*run.store, 1));
    for (uint32_t id = 0; id < 40; ++id) {
      CHECK(run.store->Enqueue(MakeKey(id), MakeRecord(id)));
      // On its way to the file or already there, all the same.
      CHECK(Has(*run.store, id));
      CHECK(!run.store->CanStore(MakeKey(id)));
    }
    // Closing writes what is queued.
    run.store->Close();
    CHECK(run.store->GetStats().stored == 40);
    CHECK(run.store->GetStats().dropped == 0);
    // A thread that still creates a pipeline with the store of the last title.
    CHECK(Has(*run.store, 3));
    CHECK(!run.store->CanStore(MakeKey(100)));
    CHECK(!run.store->Enqueue(MakeKey(100), MakeRecord(100)));
    CHECK(run.store->GetStats().dropped == 1);
    CHECK(run.warning_count() == 0);
  }
  Run run;
  CHECK(run.Start(path) != nullptr);
  for (uint32_t id = 0; id < 40; ++id) CHECK(Has(*run.store, id));
  CHECK(!Has(*run.store, 40));
  CHECK(run.store->GetStats().entries == 40);
  CHECK(run.store->GetStats().file_bytes == fs::file_size(path));
}

void TestCutAtEachByte() {
  const fs::path path = NewPath("cut.pbin");
  Fill(path, 0, 3);
  const size_t before = size_t(fs::file_size(path));
  Fill(path, 3, 1);
  const Bytes whole = ReadAll(path);
  CHECK(whole.size() > before);
  for (size_t size = before; size < whole.size(); ++size) {
    WriteAll(path, whole.data(), size);
    {
      Run run;
      CHECK(run.Start(path) != nullptr);
      CHECK(Has(*run.store, 0) && Has(*run.store, 1) && Has(*run.store, 2));
      CHECK(!Has(*run.store, 3));
      CHECK(fs::file_size(path) == before);
      CHECK(run.store->Enqueue(MakeKey(3), MakeRecord(3)));
    }
    CHECK(ReadAll(path) == whole);
  }
  // In the header of the file: started again.
  for (size_t size = 0; size < pbs::kFileHeaderSize; ++size) {
    WriteAll(path, whole.data(), size);
    Run run;
    CHECK(run.Start(path) != nullptr);
    CHECK(run.store->GetStats().entries == 0);
    CHECK(fs::file_size(path) == pbs::kFileHeaderSize);
  }
}

void TestDamagedRecords() {
  const fs::path path = NewPath("damaged.pbin");
  Fill(path, 0, 2);
  const size_t third = size_t(fs::file_size(path));
  Fill(path, 2, 1);
  const size_t fourth = size_t(fs::file_size(path));
  Fill(path, 3, 1);
  const Bytes whole = ReadAll(path);
  for (size_t at = third; at < fourth; ++at) {
    Bytes damaged = whole;
    damaged[at] ^= 0x10;
    WriteAll(path, damaged.data(), damaged.size());
    {
      Run run;
      CHECK(run.Start(path) != nullptr);
      CHECK(Has(*run.store, 0) && Has(*run.store, 1));
      // Never given to the driver, and stored again.
      pbs::StoredPipeline stored;
      CHECK(!run.store->Load(MakeKey(2), stored));
      // The next one is found even if the sizes are not to be trusted.
      const bool payload = at >= third + pbs::kRecordHeaderSize;
      CHECK(Has(*run.store, 3));
      CHECK(fs::file_size(path) == whole.size());
      CHECK((run.description.find(", " + std::to_string(fourth - third) +
                                  " bytes of damaged records skipped") !=
             std::string::npos) == !payload);
      CHECK(run.store->CanStore(MakeKey(2)));
      CHECK(run.store->Enqueue(MakeKey(2), MakeRecord(2)));
    }
    Run run;
    CHECK(run.Start(path) != nullptr);
    CHECK(Has(*run.store, 2));
  }
}

void TestSearchAfterDamage() {
  const fs::path path = NewPath("search.pbin");
  Fill(path, 0, 2);
  const size_t third = size_t(fs::file_size(path));
  // Larger than what is read at a time, so that the header of the next record
  // is looked for in each position there is, across two reads too.
  for (size_t extra = 0; extra < 12; ++extra) {
    const size_t large = (size_t(128) << 10) - 256 + extra * pbs::kDataAlignment;
    fs::remove(path);
    Fill(path, 0, 2);
    {
      Run run;
      CHECK(run.Start(path) != nullptr);
      pbs::RecordBuilder builder;
      CHECK(builder.Add(large, [](uint8_t* data, size_t& size, pbs::Key& key) {
        std::memset(data, 0x58, size);
        key = MakeKey(1);
        return true;
      }));
      CHECK(run.store->Enqueue(MakeKey(2), std::move(builder)));
    }
    const size_t fourth = size_t(fs::file_size(path));
    Fill(path, 3, 3);
    Bytes bytes = ReadAll(path);
    bytes[third] ^= 1;
    WriteAll(path, bytes.data(), bytes.size());
    {
      Run run;
      CHECK(run.Start(path) != nullptr);
      CHECK(run.store->GetStats().entries == 5);
      for (uint32_t id : {0u, 1u, 3u, 4u, 5u}) CHECK(Has(*run.store, id));
    }
    // A cut end goes as ever, and only that.
    WriteAll(path, bytes.data(), bytes.size() - 1);
    {
      Run run;
      CHECK(run.Start(path) != nullptr);
      CHECK(run.store->GetStats().entries == 4);
      CHECK(Has(*run.store, 4) && !Has(*run.store, 5));
      CHECK(run.description.find("dropped from the end") != std::string::npos);
    }
    // What was skipped goes with the replaced records.
    WriteAll(path, bytes.data(), bytes.size());
    {
      Run run;
      run.options.min_dead_bytes = large;
      CHECK(run.Start(path) != nullptr);
      CHECK(run.description.find("compacted") != std::string::npos);
      CHECK(run.description.find("damaged records skipped") !=
            std::string::npos);
      CHECK(fs::file_size(path) == bytes.size() - (fourth - third));
      CHECK(Has(*run.store, 1) && Has(*run.store, 5));
    }
    // Not looked for without an end.
    WriteAll(path, bytes.data(), bytes.size());
    Run run;
    run.options.max_search_bytes = large / 2;
    CHECK(run.Start(path) != nullptr);
    CHECK(run.store->GetStats().entries == 2);
    CHECK(fs::file_size(path) == third);
  }
  // Two damaged headers, one after the other and apart.
  fs::remove(path);
  std::vector<size_t> starts;
  for (uint32_t id = 0; id < 8; ++id) {
    Fill(path, id, 1);
    starts.push_back(size_t(fs::file_size(path)));
  }
  Bytes bytes = ReadAll(path);
  for (size_t id : {2, 3, 5}) bytes[starts[id - 1] + 20] ^= 0x80;
  WriteAll(path, bytes.data(), bytes.size());
  Run run;
  CHECK(run.Start(path) != nullptr);
  CHECK(run.store->GetStats().entries == 5);
  for (uint32_t id : {0u, 1u, 4u, 6u, 7u}) CHECK(Has(*run.store, id));
  CHECK(run.description.find(", " +
                             std::to_string(starts[3] - starts[1] + starts[5] -
                                            starts[4]) +
                             " bytes of damaged records skipped") !=
        std::string::npos);
  // Many damaged records with whole ones between them: all of these are found
  // without reading much more than the file.
  const fs::path many_path = NewPath("many.pbin");
  constexpr uint32_t kMany = 200;
  std::vector<size_t> ends;
  for (uint32_t id = 0; id < kMany; ++id) {
    Fill(many_path, id, 1);
    ends.push_back(size_t(fs::file_size(many_path)));
  }
  bytes = ReadAll(many_path);
  for (uint32_t id = 1; id < kMany; id += 2) bytes[ends[id - 1] + 20] ^= 0x80;
  WriteAll(many_path, bytes.data(), bytes.size());
  Run many;
  many.options.max_search_bytes = size_t(1) << 20;
  CHECK(many.Start(many_path) != nullptr);
  for (uint32_t id = 0; id < kMany; ++id) {
    CHECK(Has(*many.store, id) == !(id & 1));
  }
}

void TestOtherHeaderStartsAgain() {
  const fs::path path = NewPath("header.pbin");
  std::vector<pbs::Header> others(6, MakeHeader());
  others[0].vendor_id ^= 1;
  others[1].device_id ^= 1;
  others[2].driver_version ^= 1;
  others[3].pipeline_version ^= 1;
  others[4].cache_uuid[15] ^= 1;
  others[5].global_key = MakeKey(0xFFFE);
  for (const pbs::Header& other : others) {
    fs::remove(path);
    Fill(path, 0, 5);
    Run run;
    CHECK(run.Start(path, other) != nullptr);
    CHECK(run.description == "of another driver or version, started again");
    CHECK(!Has(*run.store, 0));
    CHECK(fs::file_size(path) == pbs::kFileHeaderSize);
  }
}

void TestRepeatedKeyAndCompaction() {
  const fs::path path = NewPath("repeated.pbin");
  Fill(path, 0, 8);
  const uint64_t once = fs::file_size(path);
  {
    Run run;
    CHECK(run.Start(path) != nullptr);
    CHECK(!run.store->Enqueue(MakeKey(1), MakeRecord(1)));
    // The driver does not take them: replaced.
    for (uint32_t id = 0; id < 3; ++id) {
      run.store->NoteRefused(MakeKey(id));
      CHECK(!Has(*run.store, id));
      CHECK(run.store->Enqueue(MakeKey(id), MakeRecord(id, 1)));
      CHECK(Has(*run.store, id, 1));
    }
  }
  const uint64_t with_dead = fs::file_size(path);
  CHECK(with_dead > once);
  {
    // Too little to be worth it by default.
    Run run;
    CHECK(run.Start(path) != nullptr);
    CHECK(fs::file_size(path) == with_dead);
    CHECK(Has(*run.store, 0, 1) && Has(*run.store, 7));
  }
  Run run;
  run.options.min_dead_bytes = 1;
  CHECK(run.Start(path) != nullptr);
  CHECK(run.description.find("compacted") != std::string::npos);
  CHECK(fs::file_size(path) == once);
  CHECK(!fs::exists(path.string() + ".tmp"));
  for (uint32_t id = 0; id < 8; ++id) CHECK(Has(*run.store, id, id < 3));
  CHECK(run.store->Enqueue(MakeKey(8), MakeRecord(8)));
  run.store->Close();
  CHECK(Has(*run.store, 8));
}

void TestLimit() {
  const fs::path path = NewPath("limit.pbin");
  const auto fill_to_limit = [&](Run& run, uint32_t first) {
    run.options.max_bytes = 6000;
    CHECK(run.Start(path) != nullptr);
    for (uint32_t id = first; id < first + 60; ++id) {
      if (run.store->CanStore(MakeKey(id))) {
        run.store->Enqueue(MakeKey(id), MakeRecord(id));
      }
    }
    run.store->Close();
    CHECK(fs::file_size(path) <= 6000);
  };
  Fill(path, 0, 4);
  {
    // Over several runs: what the first left may be of no use any more.
    Run run;
    fill_to_limit(run, 100);
    CHECK(run.warning_count() == 1);
    CHECK(Has(*run.store, 0) && Has(*run.store, 100));
    CHECK(!run.store->CanStore(MakeKey(200)));
  }
  {
    Run run;
    fill_to_limit(run, 100);
    CHECK(run.description ==
          "full of what earlier runs left, started again");
    CHECK(!Has(*run.store, 0) && Has(*run.store, 100));
    CHECK(run.warning_count() == 1);
  }
  const uint64_t full = fs::file_size(path);
  for (int i = 0; i < 2; ++i) {
    // All of one run: stays, and nothing is taken out of the driver for it.
    Run run;
    fill_to_limit(run, 300);
    CHECK(Has(*run.store, 100));
    CHECK(run.store->GetStats().stored == 0);
    CHECK(run.store->GetStats().dropped == 0);
    CHECK(run.warning_count() == 0);
    CHECK(fs::file_size(path) == full);
  }
  // A smaller limit than the file has.
  Run run;
  run.options.max_bytes = 1000;
  fs::remove(path);
  Fill(path, 0, 20);
  const uint64_t bigger = fs::file_size(path);
  CHECK(bigger > 1000);
  CHECK(run.Start(path) != nullptr);
  run.store->Enqueue(MakeKey(50), MakeRecord(50));
  run.store->Close();
  CHECK(fs::file_size(path) == bigger);
}

void TestThreads() {
  const fs::path path = NewPath("threads.pbin");
  constexpr uint32_t kCount = 1500;
  {
    Run run;
    CHECK(run.Start(path) != nullptr);
    pbs::Store& store = *run.store;
    std::atomic<uint32_t> added{0};
    std::vector<std::thread> threads;
    for (uint32_t t = 0; t < 2; ++t) {
      // Two threads compiling the same pipelines at times.
      threads.emplace_back([&, t]() {
        for (uint32_t id = t; id < kCount; id += id % 5 ? 1 : 2) {
          if (store.CanStore(MakeKey(id)) &&
              store.Enqueue(MakeKey(id), MakeRecord(id))) {
            ++added;
          }
        }
      });
      threads.emplace_back([&, t]() {
        for (uint32_t i = 0; i < kCount * 2; ++i) {
          const uint32_t id = (i * 31 + t) % kCount;
          pbs::StoredPipeline stored;
          if (store.Load(MakeKey(id), stored)) CHECK(Matches(stored, id));
          if (!(i % 64)) store.GetStats();
        }
      });
    }
    // The title goes away under them.
    threads.emplace_back([&]() {
      CHECK(WaitFor([&]() { return store.GetStats().entries >= kCount / 2; }));
      store.Close();
    });
    for (std::thread& thread : threads) thread.join();
    const pbs::Store::Stats stats = store.GetStats();
    CHECK(stats.stored == added);
    CHECK(stats.entries == added);
  }
  Run run;
  CHECK(run.Start(path) != nullptr);
  const size_t entries = run.store->GetStats().entries;
  CHECK(entries >= kCount / 2);
  size_t found = 0;
  for (uint32_t id = 0; id < kCount; ++id) found += Has(*run.store, id);
  CHECK(found == entries);
}

// A disk with room for so many bytes in all: a write takes what fits.
class SmallDisk : public pbs::File {
 public:
  explicit SmallDisk(uint64_t room) : room_(room) {}
  bool WriteAt(uint64_t offset, const uint8_t* data, size_t size) override {
    if (offset + size <= room_) return File::WriteAt(offset, data, size);
    if (offset < room_) File::WriteAt(offset, data, size_t(room_ - offset));
    return false;
  }

 private:
  uint64_t room_;
};

void TestFullDisk() {
  const fs::path path = NewPath("full.pbin");
  Fill(path, 0, 5);
  const uint64_t before = fs::file_size(path);
  {
    Run run;
    run.options.make_file = [&]() {
      return std::make_unique<SmallDisk>(before + 100);
    };
    CHECK(run.Start(path) != nullptr);
    CHECK(run.store->Enqueue(MakeKey(5), MakeRecord(5)));
    // Taken or not, as the writer may have failed by now: dropped all the same.
    run.store->Enqueue(MakeKey(6), MakeRecord(6));
    CHECK(WaitFor([&]() { return !run.store->CanStore(MakeKey(7)); }));
    // The rest of the game goes on with what is there.
    CHECK(Has(*run.store, 4));
    run.store->Close();
    CHECK(!Has(*run.store, 5));
    CHECK(run.store->GetStats().dropped == 2);
    CHECK(run.warning_count() == 1);
    CHECK(fs::file_size(path) == before);
  }
  Run again;
  CHECK(again.Start(path) != nullptr);
  CHECK(again.store->GetStats().entries == 5);
  // Not even the header fits, or there is no folder: no store, no crash.
  Run none;
  none.options.make_file = []() { return std::make_unique<SmallDisk>(10); };
  CHECK(none.Start(NewPath("none.pbin")) == nullptr);
  CHECK(!none.description.empty());
  Run nowhere;
  CHECK(nowhere.Start(g_directory / "missing" / "x.pbin") == nullptr);
}

// A disk that does not answer until it is told to.
struct Gate {
  std::mutex mutex;
  std::condition_variable condition;
  bool open = true;
  void Set(bool value) {
    std::lock_guard<std::mutex> lock(mutex);
    open = value;
    condition.notify_all();
  }
};
class SlowDisk : public pbs::File {
 public:
  explicit SlowDisk(Gate& gate) : gate_(gate) {}
  bool WriteAt(uint64_t offset, const uint8_t* data, size_t size) override {
    std::unique_lock<std::mutex> lock(gate_.mutex);
    gate_.condition.wait(lock, [this]() { return gate_.open; });
    return File::WriteAt(offset, data, size);
  }

 private:
  Gate& gate_;
};

void TestFullQueueDrops() {
  Gate gate;
  Run run;
  run.options.max_queue_bytes = 4000;
  run.options.make_file = [&]() { return std::make_unique<SlowDisk>(gate); };
  const fs::path path = NewPath("queue.pbin");
  CHECK(run.Start(path) != nullptr);
  gate.Set(false);
  // Would never come back if any of it waited for the disk.
  uint32_t taken = 0;
  for (uint32_t id = 0; id < 100; ++id) {
    if (run.store->Enqueue(MakeKey(id), MakeRecord(id))) {
      ++taken;
      CHECK(Has(*run.store, id));
    }
  }
  CHECK(taken > 0 && taken < 20);
  CHECK(run.store->GetStats().dropped == 100 - taken);
  gate.Set(true);
  CHECK(WaitFor([&]() { return run.store->GetStats().stored == taken; }));
  // There is room again.
  CHECK(run.store->CanStore(MakeKey(99)));
  CHECK(run.store->Enqueue(MakeKey(99), MakeRecord(99)));
}

void TestOneWriter() {
#if !defined(_WIN32)
  const fs::path path = NewPath("lock.pbin");
  Fill(path, 0, 3);
  Run first, second;
  CHECK(first.Start(path) != nullptr);
  // The process of the last game has not died yet.
  CHECK(second.Start(path) != nullptr);
  CHECK(!first.store->read_only() && second.store->read_only());
  CHECK(Has(*second.store, 2));
  CHECK(!second.store->CanStore(MakeKey(9)));
  CHECK(!second.store->Enqueue(MakeKey(9), MakeRecord(9)));
  pbs::Header other = MakeHeader();
  other.driver_version = 1;
  Run third;
  CHECK(third.Start(path, other) == nullptr);
  CHECK(Has(*first.store, 2));
  // Closed, though a thread may still hold on to it.
  first.store->Close();
  CHECK(second.Start(path) != nullptr);
  CHECK(!second.store->read_only());
#endif
}

#if !defined(_WIN32)
// Between the two processes of a test.
struct Shared {
  std::atomic<int> step{0};
  std::atomic<int> taken{0};
  std::atomic<bool> trying{false};
  std::atomic<bool> stop{false};
};

// Runs `child` in a process of its own and `parent` in this one, which has no
// other threads now.
template <typename Child, typename Parent>
void WithProcess(Child&& child, Parent&& parent) {
  void* const memory = mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE,
                            MAP_SHARED | MAP_ANONYMOUS, -1, 0);
  CHECK(memory != MAP_FAILED);
  if (memory == MAP_FAILED) return;
  Shared& shared = *new (memory) Shared;
  const pid_t pid = fork();
  if (!pid) {
    g_failed = 0;
    child(shared);
    _exit(g_failed ? 1 : 0);
  }
  CHECK(pid > 0);
  if (pid > 0) {
    parent(shared);
    shared.stop = true;
    int status = -1;
    CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WIFEXITED(status) && !WEXITSTATUS(status));
  }
  munmap(memory, sizeof(Shared));
}

// A file with enough replaced records to be compacted.
Bytes MakeWithReplaced(const fs::path& path) {
  Fill(path, 0, 8);
  Run run;
  CHECK(run.Start(path) != nullptr);
  for (uint32_t id = 0; id < 3; ++id) {
    run.store->NoteRefused(MakeKey(id));
    CHECK(run.store->Enqueue(MakeKey(id), MakeRecord(id, 1)));
  }
  run.store->Close();
  return ReadAll(path);
}

// Stops between opening the file and asking for the lock.
class LateLock : public pbs::File {
 public:
  explicit LateLock(Shared& shared) : shared_(shared) {}
  bool TryLock() override {
    int before = 0;
    if (shared_.step.compare_exchange_strong(before, 1)) {
      CHECK(WaitFor([this]() { return shared_.step == 2; }));
    }
    return File::TryLock();
  }

 private:
  Shared& shared_;
};

// Another process has opened the file when this one compacts it, and gets the
// lock of the replaced file after that.
void TestCompactedUnderAnotherProcess() {
  const fs::path path = NewPath("replaced.pbin");
  MakeWithReplaced(path);
  WithProcess(
      [&](Shared& shared) {
        Run run;
        run.options.make_file = [&]() {
          return std::make_unique<LateLock>(shared);
        };
        CHECK(run.Start(path) != nullptr);
        CHECK(!run.store->read_only());
        CHECK(Has(*run.store, 0, 1) && Has(*run.store, 50));
        CHECK(run.store->Enqueue(MakeKey(60), MakeRecord(60)));
        run.store->Close();
      },
      [&](Shared& shared) {
        CHECK(WaitFor([&]() { return shared.step == 1; }));
        {
          Run run;
          run.options.min_dead_bytes = 1;
          CHECK(run.Start(path) != nullptr);
          CHECK(run.description.find("compacted") != std::string::npos);
          CHECK(run.store->Enqueue(MakeKey(50), MakeRecord(50)));
        }
        shared.step = 2;
      });
  Run run;
  CHECK(run.Start(path) != nullptr);
  CHECK(Has(*run.store, 0, 1) && Has(*run.store, 7));
  CHECK(Has(*run.store, 50) && Has(*run.store, 60));
}

// Says when the lock is there.
class NotedLock : public pbs::File {
 public:
  NotedLock(Shared& shared, int step) : shared_(shared), step_(step) {}
  bool TryLock() override {
    const bool locked = File::TryLock();
    if (locked) shared_.step = step_;
    return locked;
  }

 private:
  Shared& shared_;
  const int step_;
};

// Another process that never stops trying to get the file while it is compacted.
void TestLockedThroughoutCompaction() {
  const fs::path path = NewPath("throughout.pbin");
  const Bytes bytes = MakeWithReplaced(path);
  WithProcess(
      [&](Shared& shared) {
        while (!shared.stop) {
          shared.trying = true;
          if (const int step = shared.step) {
            pbs::File file;
            if (file.Open(path) && file.TryLock() && file.IsAt(path) &&
                shared.step == step) {
              ++shared.taken;
            }
          }
          shared.trying = false;
        }
      },
      [&](Shared& shared) {
        for (int round = 1; round <= 300; ++round) {
          WriteAll(path, bytes.data(), bytes.size());
          Run run;
          run.options.min_dead_bytes = 1;
          run.options.make_file = [&, round]() {
            return std::make_unique<NotedLock>(shared, round);
          };
          CHECK(run.Start(path) != nullptr);
          CHECK(!run.store->read_only());
          CHECK(run.description.find("compacted") != std::string::npos);
          shared.step = 0;
          CHECK(WaitFor([&]() { return !shared.trying; }));
        }
        CHECK(shared.taken == 0);
      });
}
#endif

// What the driver does with one pipeline, and what it was asked.
struct FakeDriver {
  uint32_t id = 0;
  bool has_key = true;
  pbs::DriverResult from_binaries = pbs::DriverResult::kCreated;
  bool compiles = true;
  bool gives_binaries = true;

  std::string calls;

  bool GetKey(pbs::Key& key) {
    calls += 'k';
    if (has_key) key = MakeKey(id);
    return has_key;
  }
  pbs::DriverResult CreateFromBinaries(const pbs::StoredPipeline& stored) {
    calls += 'b';
    CHECK(Matches(stored, id));
    return from_binaries;
  }
  bool CreateCapturing() {
    calls += 'c';
    return compiles;
  }
  bool ReadBinaries(pbs::RecordBuilder& builder) {
    calls += 'r';
    if (gives_binaries) builder = MakeRecord(id);
    return gives_binaries;
  }
  void ReleaseCaptured() { calls += 'x'; }
};

void TestCreatePipeline() {
  const fs::path path = NewPath("create.pbin");
  const auto create = [](pbs::Store& store, FakeDriver driver, uint32_t id,
                         const char* calls) {
    driver.id = id;
    const pbs::CreatedFrom from = pbs::CreatePipeline(store, driver);
    if (driver.calls != calls) {
      std::fprintf(stderr, "pipeline %u: calls %s, expected %s\n", id,
                   driver.calls.c_str(), calls);
      ++g_failed;
    }
    return from;
  };
  FakeDriver good, no_key, refuses, out_of_memory, broken, keeps;
  no_key.has_key = false;
  refuses.from_binaries = pbs::DriverResult::kRefused;
  out_of_memory.from_binaries = pbs::DriverResult::kOutOfMemory;
  broken.compiles = false;
  keeps.gives_binaries = false;
  {
    Run run;
    CHECK(run.Start(path) != nullptr);
    pbs::Store& store = *run.store;
    CHECK(create(store, no_key, 1, "k") == pbs::CreatedFrom::kNothing);
    for (uint32_t id = 0; id < 10; ++id) {
      CHECK(create(store, good, id, "kcrx") == pbs::CreatedFrom::kCompiler);
    }
    CHECK(create(store, good, 3, "kb") == pbs::CreatedFrom::kStoredBinaries);
    CHECK(create(store, broken, 20, "kc") == pbs::CreatedFrom::kNothing);
    // The pipeline is good all the same, and what was kept is let go of.
    CHECK(store.GetStats().dropped == 0);
    CHECK(create(store, keeps, 21, "kcrx") == pbs::CreatedFrom::kCompiler);
    CHECK(store.GetStats().dropped == 1);
    CHECK(create(store, good, 21, "kcrx") == pbs::CreatedFrom::kCompiler);
  }
  {
    Run run;
    CHECK(run.Start(path) != nullptr);
    pbs::Store& store = *run.store;
    CHECK(create(store, good, 3, "kb") == pbs::CreatedFrom::kStoredBinaries);
    CHECK(create(store, out_of_memory, 4, "kb") == pbs::CreatedFrom::kNothing);
    CHECK(create(store, good, 4, "kb") == pbs::CreatedFrom::kStoredBinaries);
    // Not taken: compiled and stored again.
    CHECK(create(store, refuses, 5, "kbcrx") == pbs::CreatedFrom::kCompiler);
    CHECK(create(store, good, 5, "kb") == pbs::CreatedFrom::kStoredBinaries);
    CHECK(run.warning_count() == 0);
    // None is: the store is left alone, and the pipelines to the caller.
    for (uint32_t id = 6; id < 9; ++id) {
      CHECK(create(store, refuses, id, "kbcrx") == pbs::CreatedFrom::kCompiler);
    }
    CHECK(create(store, refuses, 9, "kb") == pbs::CreatedFrom::kNothing);
    CHECK(run.warning_count() == 1);
    CHECK(create(store, good, 3, "k") == pbs::CreatedFrom::kNothing);
    CHECK(create(store, good, 50, "k") == pbs::CreatedFrom::kNothing);
  }
  Run run;
  CHECK(run.Start(path) != nullptr);
  pbs::Store& store = *run.store;
  // Gives nothing: no more pipelines are compiled for it, the stored ones stay.
  for (uint32_t id = 60; id < 64; ++id) {
    CHECK(create(store, keeps, id, "kcrx") == pbs::CreatedFrom::kCompiler);
  }
  CHECK(run.warning_count() == 1);
  CHECK(store.GetStats().dropped == 4);
  CHECK(create(store, keeps, 64, "k") == pbs::CreatedFrom::kNothing);
  CHECK(store.GetStats().dropped == 4);
  CHECK(create(store, good, 3, "kb") == pbs::CreatedFrom::kStoredBinaries);
}

void TestSupport() {
  using pbs::GetSupport;
  using pbs::Support;
  CHECK(GetSupport(true, true, true, false) == Support::kUsable);
  CHECK(GetSupport(false, true, true, false) == Support::kNoExtension);
  CHECK(GetSupport(true, false, true, false) == Support::kNoMaintenance5);
  CHECK(GetSupport(true, true, false, false) == Support::kNoFeature);
  CHECK(GetSupport(true, true, true, true) == Support::kPrefersInternalCache);
}

}  // namespace

int main() {
  g_directory = fs::temp_directory_path() /
                ("pipeline_binary_store_" +
                 std::to_string(std::chrono::steady_clock::now()
                                    .time_since_epoch()
                                    .count()));
  fs::create_directories(g_directory);
  TestWritesAndReadsBack();
  TestCutAtEachByte();
  TestDamagedRecords();
  TestSearchAfterDamage();
  TestOtherHeaderStartsAgain();
  TestRepeatedKeyAndCompaction();
  TestLimit();
  TestThreads();
  TestFullDisk();
  TestFullQueueDrops();
  TestOneWriter();
#if !defined(_WIN32)
  TestCompactedUnderAnotherProcess();
  TestLockedThroughoutCompaction();
#endif
  TestCreatePipeline();
  TestSupport();
  std::error_code ec;
  fs::remove_all(g_directory, ec);
  if (g_failed) {
    std::fprintf(stderr, "v060_pipeline_binary_store_test: %d failed\n",
                 g_failed.load());
    return 1;
  }
  std::printf("v060_pipeline_binary_store_test: PASS\n");
  return 0;
}
