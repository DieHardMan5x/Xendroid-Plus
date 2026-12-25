// Host test of what happens to a title's VkPipelineCache over the runs of a
// game: the production store writes real files, a stand-in for the driver keeps
// the entries. One byte here is 1 KB on a device.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "xenia/gpu/vulkan/vulkan_pipeline_cache_budget.h"

namespace fs = std::filesystem;
namespace pcb = xe::gpu::vulkan::pipeline_cache_budget;
namespace pcf = xe::gpu::vulkan::pipeline_cache_file;

namespace {

int g_failed = 0;

#define CHECK(condition)                                                    \
  do {                                                                      \
    if (!(condition)) {                                                     \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                   #condition);                                             \
      ++g_failed;                                                           \
    }                                                                       \
  } while (0)

#define CHECK_EQ(actual, expected)                                      \
  do {                                                                  \
    const auto a = (actual);                                            \
    const decltype(a) e = (expected);                                   \
    if (a != e) {                                                       \
      std::fprintf(stderr, "%s:%d: %s is %llu, expected %llu\n",        \
                   __FILE__, __LINE__, #actual, (unsigned long long)a,  \
                   (unsigned long long)e);                              \
      ++g_failed;                                                       \
    }                                                                   \
  } while (0)

constexpr uint64_t kGiB = uint64_t(1) << 30;
// An 8 GB phone has some 7.4 GB for the system.
constexpr uint64_t kBudget = pcb::MaxBytes(kGiB * 74 / 10) >> 10;
constexpr uint64_t kLimit = pcb::HardMaxBytes(kBudget);

pcf::Identity MakeDriver(uint8_t seed) {
  pcf::Identity identity;
  identity.vendor_id = 0x5143;
  identity.device_id = 0x44050000u + seed;
  std::memset(identity.uuid, seed, sizeof(identity.uuid));
  return identity;
}

// The driver's side: a pipeline is compiled unless its entry is there, entries
// are only ever added, and the data is all of them behind the Vulkan header.
class DriverCache {
 public:
  explicit DriverCache(const std::vector<uint8_t>& data) {
    for (size_t at = pcf::kVulkanHeaderSize; at + 8 <= data.size();) {
      const uint32_t size = pcf::ReadU32(data.data() + at + 4);
      entries_.emplace(pcf::ReadU32(data.data() + at), size);
      at += size;
    }
  }

  bool Create(uint32_t key, uint32_t bytes) {
    return entries_.emplace(key, bytes).second;
  }

  std::vector<uint8_t> Data(const pcf::Identity& identity) const {
    std::vector<uint8_t> data(pcf::kVulkanHeaderSize);
    const uint32_t header[4] = {uint32_t(pcf::kVulkanHeaderSize), 1,
                                identity.vendor_id, identity.device_id};
    std::memcpy(data.data(), header, sizeof(header));
    std::memcpy(data.data() + 16, identity.uuid, sizeof(identity.uuid));
    for (const auto& [key, bytes] : entries_) {
      const size_t at = data.size();
      data.resize(at + bytes);
      std::memcpy(data.data() + at, &key, 4);
      std::memcpy(data.data() + at + 4, &bytes, 4);
    }
    return data;
  }

  size_t CountOf(uint32_t shaders) const {
    size_t count = 0;
    for (const auto& entry : entries_) count += entry.first >> 20 == shaders;
    return count;
  }
  size_t size() const { return entries_.size(); }

 private:
  std::map<uint32_t, uint32_t> entries_;
};

struct Run {
  uint32_t version = 1;     // of the stored pipelines
  uint32_t shaders = 1;     // what they are translated to
  uint32_t pipelines = 0;   // of the game, all needed again in each run
  uint32_t bytes = 16;      // of each entry
  uint32_t killed_at = 0;   // no final save after this many, 0 for a full run
  uint32_t save_every = 256;
  uint8_t driver = 1;
};

class Title {
 public:
  explicit Title(const char* name) : folder_(Root() / name) {
    fs::create_directories(folder_);
  }

  static fs::path Root() {
    static const fs::path root =
        fs::temp_directory_path() /
        ("xendroid-cache-budget-" +
         std::to_string(
             std::chrono::steady_clock::now().time_since_epoch().count()));
    return root;
  }

  fs::path file() const { return folder_ / "4D5308AB.vk.bin"; }
  fs::path stamp(uint8_t driver) const {
    return pcf::ArchivePath(file(), MakeDriver(driver))
        .replace_extension(".ver");
  }

  // What an emulator without the budget left behind.
  void WriteOldFile(uint32_t pipelines, uint32_t bytes) {
    DriverCache cache({});
    for (uint32_t i = 0; i < pipelines; ++i) cache.Create(i, bytes);
    const auto data = cache.Data(MakeDriver(1));
    std::string log;
    pcf::Store store(file(), MakeDriver(1));
    CHECK(store.Save(data.data(), data.size(), log));
  }

  // Runs the game as VulkanPipelineCache does, and returns how many pipelines
  // were compiled.
  uint32_t Play(const Run& run) {
    if (storage_version_ != run.version) stored_ = 0;
    storage_version_ = run.version;
    const pcf::Identity identity = MakeDriver(run.driver);
    pcb::BudgetedStore store(file(), identity, kBudget, run.version);
    std::string log;
    DriverCache cache(store.LoadForCreate(stored_, log));
    const auto save = [&] {
      const auto data = cache.Data(identity);
      if (store.ShouldSave(data.size(), log)) {
        CHECK(store.Save(data.data(), data.size(), log));
      }
    };
    uint32_t compiled = 0;
    const uint32_t count = run.killed_at ? run.killed_at : run.pipelines;
    for (uint32_t i = 0; i < count; ++i) {
      compiled += cache.Create((run.shaders << 20) | i, run.bytes);
      if ((i + 1) % run.save_every == 0) save();
    }
    if (!run.killed_at) save();
    stored_ = std::max(stored_, size_t(count));
    CHECK(!fs::exists(file()) || fs::file_size(file()) <= kLimit + 64);
    return compiled;
  }

  DriverCache OnDisk(uint8_t driver = 1) const {
    return DriverCache(pcf::Load(file(), MakeDriver(driver)).payload);
  }

 private:
  fs::path folder_;
  size_t stored_ = 0;
  uint32_t storage_version_ = 0;
};

// #274: 45 MB of entries from before, and 8000 pipelines that share nothing
// with them.
void TestGearsOfWar3() {
  Title title("gears3");
  title.WriteOldFile(2800, 16);
  const Run run = {.pipelines = 7985};
  CHECK_EQ(title.Play(run), 7985u);
  CHECK_EQ(title.Play(run), 0u);
  CHECK_EQ(title.Play(run), 0u);
}

// The same on a device where both do not fit: the old entries go in the next
// run, and the game is compiled once more.
void TestOldEntriesOverTheBudget() {
  Title title("old entries");
  title.WriteOldFile(uint32_t(kBudget * 45 / 100 / 16), 16);
  const Run run = {.pipelines = uint32_t(kBudget * 60 / 100 / 16)};
  CHECK_EQ(title.Play(run), run.pipelines);
  CHECK_EQ(title.Play(run), run.pipelines);
  CHECK_EQ(title.OnDisk().size(), size_t(run.pipelines));
  CHECK_EQ(title.Play(run), 0u);
}

// A version after the other, each with other shaders: the file does not grow
// for ever, and no version compiles the game a third time.
void TestNewVersions() {
  Title title("versions");
  size_t biggest = 0;
  for (uint32_t version = 1; version <= 12; ++version) {
    const Run run = {.version = version, .shaders = version, .pipelines = 6000};
    uint32_t compiled = 0;
    for (int i = 0; i < 4; ++i) compiled += title.Play(run);
    CHECK(compiled <= 2 * 6000);
    CHECK_EQ(title.Play(run), 0u);
    CHECK_EQ(title.OnDisk().CountOf(version), size_t(6000));
    biggest = std::max(biggest, title.OnDisk().size());
  }
  CHECK(biggest * 16 <= kBudget + 6000 * 16);
}

// The format of the stored pipelines has changed: with nothing to build again
// at the start, a big old file goes at once and the game compiles only once.
void TestNewFormatStartsAgainAtOnce() {
  Title title("format");
  const Run old_run = {.version = 1, .shaders = 1, .pipelines = 9000};
  CHECK_EQ(title.Play(old_run), 9000u);
  const Run new_run = {.version = 2, .shaders = 2, .pipelines = 9000};
  CHECK_EQ(title.Play(new_run), 9000u);
  CHECK_EQ(title.OnDisk().size(), size_t(9000));
  CHECK_EQ(title.Play(new_run), 0u);
}

// In use, a cache over the budget is kept: starting it again at each run would
// compile the whole game each time.
void TestGameOverTheBudget() {
  Title title("over budget");
  title.WriteOldFile(2800, 16);
  const Run run = {.pipelines = uint32_t(kBudget * 3 / 2 / 64), .bytes = 64};
  uint32_t compiled = 0;
  for (int i = 0; i < 3; ++i) compiled += title.Play(run);
  CHECK(compiled <= 2 * run.pipelines);
  for (int i = 0; i < 4; ++i) CHECK_EQ(title.Play(run), 0u);
}

// Not even the limit is enough: what fits is still not compiled again.
void TestGameOverTheLimit() {
  Title title("over limit");
  title.WriteOldFile(2800, 16);
  const Run run = {.pipelines = uint32_t(kLimit * 3 / 2 / 64), .bytes = 64};
  uint32_t compiled = 0;
  for (int i = 0; i < 3; ++i) compiled += title.Play(run);
  CHECK(compiled <= 3 * run.pipelines);
  for (int i = 0; i < 4; ++i) {
    const uint32_t again = title.Play(run);
    CHECK(again > 0 && again < run.pipelines / 2);
  }
}

// Entries of other settings pile up without a new version: at the limit the
// next run starts the file again instead of never saving any more.
void TestSettingsPileUp() {
  Title title("settings");
  const uint32_t fit = uint32_t(kLimit / (6000 * 16));
  for (uint32_t shaders = 1; shaders <= fit; ++shaders) {
    CHECK_EQ(title.Play({.shaders = shaders, .pipelines = 6000}), 6000u);
  }
  const Run run = {.shaders = fit + 1, .pipelines = 6000};
  uint32_t compiled = 0;
  for (int i = 0; i < 2; ++i) compiled += title.Play(run);
  CHECK(compiled <= 2 * 6000);
  for (int i = 0; i < 3; ++i) CHECK_EQ(title.Play(run), 0u);
  CHECK_EQ(title.OnDisk().size(), size_t(6000));
}

// The limit is passed between two saves, and what is on the disk is still under
// the budget.
void TestPastTheLimitBetweenSaves() {
  Title title("between saves");
  const Run small = {.pipelines = 6000};
  CHECK_EQ(title.Play(small), 6000u);
  const Run run = {.shaders = 2,
                   .pipelines = uint32_t(kLimit * 9 / 10 / 64),
                   .bytes = 64,
                   .save_every = 1u << 30};
  CHECK_EQ(title.Play(run), run.pipelines);
  CHECK_EQ(title.OnDisk().size(), size_t(6000));
  CHECK_EQ(title.Play(run), run.pipelines);
  CHECK_EQ(title.Play(run), 0u);
}

// Android ends the process at any time: each run goes on from the last one,
// also when the first of them started the file again.
void TestKilledRuns() {
  Title title("killed");
  title.WriteOldFile(uint32_t(kBudget / 16) + 1000, 16);
  uint32_t compiled = 0;
  const uint32_t pipelines = uint32_t(kBudget * 5 / 4 / 64);
  for (uint32_t end = 512; end < pipelines; end += 512) {
    compiled +=
        title.Play({.pipelines = pipelines, .bytes = 64, .killed_at = end});
  }
  compiled += title.Play({.pipelines = pipelines, .bytes = 64});
  // The file of the old version was over the budget, with nothing stored yet.
  CHECK_EQ(compiled, pipelines);
  CHECK_EQ(title.Play({.pipelines = pipelines, .bytes = 64}), 0u);
}

// Each driver has its own file, and dropping one leaves the other alone.
void TestDrivers() {
  Title title("drivers");
  const Run first = {.pipelines = 3000};
  Run second = {.pipelines = 3000};
  second.driver = 2;
  CHECK_EQ(title.Play(first), 3000u);
  CHECK_EQ(title.Play(second), 3000u);
  CHECK_EQ(title.Play(first), 0u);
  CHECK_EQ(title.Play(second), 0u);
  // The second driver goes over the limit with other settings: its file is
  // started again in the next run, not the one of the first driver.
  Run more = second;
  more.pipelines = 9000;
  for (uint32_t bytes = 0; bytes < kLimit; bytes += 9000 * 16) {
    ++more.shaders;
    CHECK_EQ(title.Play(more), 9000u);
  }
  CHECK_EQ(title.Play(first), 0u);
  CHECK_EQ(title.Play(second), 3000u);
  CHECK_EQ(title.Play(second), 0u);
  CHECK_EQ(title.Play(first), 0u);
}

// A run that compiles nothing leaves the file alone: it may be 200 MB.
void TestNothingNewIsNotWritten() {
  Title title("nothing new");
  const Run run = {.pipelines = 3000};
  CHECK_EQ(title.Play(run), 3000u);
  const auto long_ago =
      fs::last_write_time(title.file()) - std::chrono::hours(48);
  fs::last_write_time(title.file(), long_ago);
  CHECK_EQ(title.Play(run), 0u);
  CHECK(fs::last_write_time(title.file()) == long_ago);
  const Run more = {.pipelines = 3001};
  CHECK_EQ(title.Play(more), 1u);
  CHECK(fs::last_write_time(title.file()) != long_ago);
  CHECK_EQ(title.OnDisk().size(), size_t(3001));
}

// A damaged stamp only loses the information that the file is of this version.
void TestDamagedStamp() {
  Title title("stamp");
  const Run run = {.pipelines = 3000};
  CHECK_EQ(title.Play(run), 3000u);
  CHECK(fs::exists(title.stamp(1)));
  for (const char* text : {"", "1", "11\n", "full\n", "\x01\x02\x03\x04"}) {
    std::FILE* file = std::fopen(title.stamp(1).string().c_str(), "wb");
    std::fputs(text, file);
    std::fclose(file);
    CHECK_EQ(title.Play(run), 0u);
  }
}

void TestNumbers() {
  constexpr uint64_t kMiB = uint64_t(1) << 20;
  // Never less than any Android driver had, nor more than a desktop.
  static_assert(pcb::MaxBytes(0) == 128 * kMiB);
  static_assert(pcb::MaxBytes(4 * kGiB) == 128 * kMiB);
  static_assert(pcb::MaxBytes(6 * kGiB) == 192 * kMiB);
  static_assert(pcb::MaxBytes(16 * kGiB) == 256 * kMiB);
  // A small file is saved as before, a big one no faster than 2.5 MB/s.
  static_assert(pcb::SaveIntervalMs(5000, 0) == 5000);
  static_assert(pcb::SaveIntervalMs(5000, 10'000'000) == 5000);
  static_assert(pcb::SaveIntervalMs(5000, 50'000'000) == 20000);
  static_assert(pcb::SaveIntervalMs(20000, 50'000'000) == 20000);
  static_assert(pcb::SaveIntervalMs(20000, 250'000'000) == 100000);
}

}  // namespace

int main() {
  TestGearsOfWar3();
  TestOldEntriesOverTheBudget();
  TestNewVersions();
  TestNewFormatStartsAgainAtOnce();
  TestGameOverTheBudget();
  TestGameOverTheLimit();
  TestSettingsPileUp();
  TestPastTheLimitBetweenSaves();
  TestKilledRuns();
  TestDrivers();
  TestNothingNewIsNotWritten();
  TestDamagedStamp();
  TestNumbers();
  std::error_code ec;
  fs::remove_all(Title::Root(), ec);
  if (g_failed) {
    std::fprintf(stderr, "v060_pipeline_cache_budget_test: %d failed\n",
                 g_failed);
    return 1;
  }
  std::puts("v060_pipeline_cache_budget_test: PASS");
  return 0;
}
