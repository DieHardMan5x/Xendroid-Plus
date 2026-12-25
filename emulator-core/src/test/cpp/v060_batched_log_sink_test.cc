// SPDX-License-Identifier: BSD-3-Clause
// Native C++20 unit tests for Xendroid+ 0.6.0: the double-buffered 16 KiB
// FileLogSink (zero mutex hold during I/O, Error bypass, async-signal-safe
// EmergencyFlushToFd), and the Logcat messages made from the text of the log.

#define XENIA_BASE_LOGGING_PURE_SINK_LOGIC_ONLY 1
#include "xenia/base/logging.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;

#define V060_LOG_CHECK(cond)                                            \
  do {                                                                  \
    if (!(cond)) {                                                      \
      std::fprintf(stderr,                                              \
                   "v060_batched_log_sink_test failed (%s:%d): %s\n",   \
                   __FILE__, __LINE__, #cond);                          \
      std::abort();                                                     \
    }                                                                   \
  } while (false)

std::string ReadText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  V060_LOG_CHECK(in.is_open());
  std::ostringstream ss;
  ss << in.rdbuf();
  std::string s = ss.str();
  s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
  return s;
}

void TestBatchThresholdAndErrorImmediateFlush() {
  std::string sink_output;
  int write_calls = 0;
  int flush_calls = 0;

  xe::BatchedLogDoubleBuffer batcher(
      [&](const char* data, size_t size) {
        ++write_calls;
        sink_output.append(data, size);
      },
      [&]() { ++flush_calls; });

  // Small info lines stay buffered below 16 KiB.
  const std::string line(100, 'A');
  for (int i = 0; i < 10; ++i) {
    batcher.Write(line.data(), line.size(), /*immediate_flush=*/false);
  }
  V060_LOG_CHECK(write_calls == 0);
  V060_LOG_CHECK(flush_calls == 0);
  V060_LOG_CHECK(batcher.buffered_bytes() == 1000);

  // Error line bypasses batching and flushes both buffered info + error + fflush.
  const std::string err = "!> fatal error\n";
  batcher.Write(err.data(), err.size(), /*immediate_flush=*/true);
  V060_LOG_CHECK(write_calls == 2);
  V060_LOG_CHECK(flush_calls == 1);
  V060_LOG_CHECK(batcher.buffered_bytes() == 0);
  V060_LOG_CHECK(sink_output.size() == 1000 + err.size());
  V060_LOG_CHECK(sink_output.ends_with(err));

  // Filling past 16 KiB auto-flushes without calling Flush().
  const std::string chunk(4096, 'B');
  for (int i = 0; i < 4; ++i) {
    batcher.Write(chunk.data(), chunk.size(), false);
  }
  V060_LOG_CHECK(write_calls == 3);
  V060_LOG_CHECK(batcher.buffered_bytes() == 0);

  // Oversized write (> 16 KiB) preserves order with buffered data.
  const std::string pre = "PRE";
  const std::string huge(20000, 'Z');
  batcher.Write(pre.data(), pre.size(), false);
  batcher.Write(huge.data(), huge.size(), false);
  batcher.Flush();
  V060_LOG_CHECK(sink_output.find("PRE" + huge) != std::string::npos);
}

void TestIoExecutesOutsideBufferMutex() {
  // Block Thread A inside write_cb (simulating slow Android flash stall) and
  // verify Thread B can still append to active_buf_ WITHOUT blocking!
  std::atomic<bool> entered_io{false};
  std::atomic<bool> release_io{false};
  std::atomic<bool> concurrent_write_completed{false};
  std::string captured;
  std::mutex cap_mu;

  xe::BatchedLogDoubleBuffer batcher(
      [&](const char* data, size_t size) {
        if (!entered_io.exchange(true, std::memory_order_acq_rel)) {
          while (!release_io.load(std::memory_order_acquire)) {
            std::this_thread::yield();
          }
        }
        std::lock_guard<std::mutex> lk(cap_mu);
        captured.append(data, size);
      },
      []() {});

  // Trigger initial flush in Thread A.
  const std::string seed = "SEED_BATCH\n";
  batcher.Write(seed.data(), seed.size(), false);
  std::thread flusher([&]() { batcher.Flush(); });

  while (!entered_io.load(std::memory_order_acquire)) {
    std::this_thread::yield();
  }

  // While Thread A is stalled inside write_cb, Thread B MUST complete Write()!
  const std::string fast_msg = "CONCURRENT_WHILE_IO_STALLED\n";
  std::thread writer([&]() {
    batcher.Write(fast_msg.data(), fast_msg.size(), false);
    concurrent_write_completed.store(true, std::memory_order_release);
  });

  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (!concurrent_write_completed.load(std::memory_order_acquire) &&
         std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  const bool completed_during_io =
      concurrent_write_completed.load(std::memory_order_acquire);

  release_io.store(true, std::memory_order_release);
  writer.join();
  flusher.join();
  batcher.Flush();

  V060_LOG_CHECK(completed_during_io);
  V060_LOG_CHECK(captured.find(seed) != std::string::npos);
  V060_LOG_CHECK(captured.find(fast_msg) != std::string::npos);
}

void TestMultiThreadedStress() {
  std::string output;
  std::mutex out_mu;
  xe::BatchedLogDoubleBuffer batcher(
      [&](const char* data, size_t size) {
        std::lock_guard<std::mutex> lk(out_mu);
        output.append(data, size);
      },
      []() {});

  constexpr int kThreads = 8;
  constexpr int kLinesPerThread = 400;
  std::vector<std::thread> threads;
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&, t]() {
      for (int i = 0; i < kLinesPerThread; ++i) {
        std::string line =
            "T" + std::to_string(t) + ":L" + std::to_string(i) + "\n";
        const bool is_err = (i % 97 == 0);
        batcher.Write(line.data(), line.size(), is_err);
      }
    });
  }
  for (auto& th : threads) th.join();
  batcher.Flush();

  size_t line_count = 0;
  for (char c : output) {
    if (c == '\n') ++line_count;
  }
  V060_LOG_CHECK(line_count == kThreads * kLinesPerThread);
}

void TestEmergencyFlushToFd() {
  const fs::path tmp =
      fs::temp_directory_path() / "v060_batched_log_emergency_test.log";
  FILE* f = std::fopen(tmp.string().c_str(), "wb");
  V060_LOG_CHECK(f != nullptr);
#if defined(_WIN32)
  const int fd = ::_fileno(f);
#else
  const int fd = ::fileno(f);
#endif
  V060_LOG_CHECK(fd >= 0);

  xe::BatchedLogDoubleBuffer batcher(
      [f](const char* data, size_t size) { std::fwrite(data, 1, size, f); },
      [f]() { std::fflush(f); });

  const std::string pending = "CRASH_CONTEXT_MUST_SURVIVE_ABORT\n";
  batcher.Write(pending.data(), pending.size(), false);
  V060_LOG_CHECK(batcher.buffered_bytes() == pending.size());

  // Simulate signal handler / abort path calling EmergencyFlushToFd directly.
  batcher.EmergencyFlushToFd(fd);
  V060_LOG_CHECK(batcher.buffered_bytes() == 0);
  std::fclose(f);

  const std::string disk = ReadText(tmp);
  std::error_code ec;
  fs::remove(tmp, ec);
  V060_LOG_CHECK(disk == pending);
}

// An open file, and what is in it.
struct TestFile {
  const fs::path path =
      fs::temp_directory_path() / "v060_batched_log_emergency_test.log";
  FILE* const file = std::fopen(path.string().c_str(), "wb");
#if defined(_WIN32)
  const int fd = ::_fileno(file);
#else
  const int fd = ::fileno(file);
#endif

  std::string CloseAndRead() {
    std::fclose(file);
    const std::string text = ReadText(path);
    fs::remove(path);
    return text;
  }
};

// Another thread is writing a batch when this one crashes: its lines come out
// once, and before the newer ones.
void TestEmergencyFlushDuringAnotherThreadsWrite() {
  TestFile file;
  std::atomic<bool> writing{false};
  xe::BatchedLogDoubleBuffer batcher(
      [&](const char* data, size_t size) {
        writing = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        xe::WriteLogToFd(file.fd, data, size);
      },
      []() {});
  batcher.Write("older\n", 6, false);
  std::thread writer([&]() { batcher.Flush(); });
  while (!writing) {
    std::this_thread::yield();
  }
  batcher.Write("newer\n", 6, false);
  batcher.EmergencyFlushToFd(file.fd);
  writer.join();
  V060_LOG_CHECK(file.CloseAndRead() == "older\nnewer\n");
}

// The crash is in the write itself: nothing else will finish it.
void TestEmergencyFlushInsideTheWrite() {
  TestFile file;
  xe::BatchedLogDoubleBuffer* crashed = nullptr;
  xe::BatchedLogDoubleBuffer batcher(
      [&](const char*, size_t) {
        errno = ENOENT;
        crashed->EmergencyFlushToFd(file.fd);
        V060_LOG_CHECK(errno == ENOENT);
      },
      []() {});
  crashed = &batcher;
  batcher.Write("a batch\n", 8, false);
  const auto start = std::chrono::steady_clock::now();
  batcher.Flush();
  V060_LOG_CHECK(std::chrono::steady_clock::now() - start <
                 std::chrono::seconds(5));
  V060_LOG_CHECK(file.CloseAndRead() == "a batch\n");
}

using LogcatMessages = std::vector<std::pair<int, std::string>>;

// What Logcat gets for the text, in pieces of the given size.
LogcatMessages ToLogcat(int max_level, std::string_view text,
                        size_t piece = SIZE_MAX) {
  LogcatMessages messages;
  {
    xe::LogcatLineWriter writer(
        max_level, [&](int priority, std::string_view message) {
          messages.emplace_back(priority, message);
        });
    while (!text.empty()) {
      const std::string_view next = text.substr(0, piece);
      writer.Write(next.data(), next.size());
      text.remove_prefix(next.size());
    }
  }
  return messages;
}

void TestLogcatMessages() {
  const std::string_view log =
      "i> f:0000001 0000000A Starting\n"
      "w> f:0000001 0000000A Not implemented\n"
      "w> f:0000002 0000000B Not implemented\n"
      "i> f:0000002 0000000A Loading\n"
      "w> f:0000003 0000000A Not implemented\n"
      "!> f:0000003 0000000A Crash:\n"
      "  r0 = 0\n"
      "\n"
      "d> f:0000003 0000000A Detail\n"
      "G> f:0000003 0000000A Draw\n"
      "x> f:0000004 0000000A Fatal\n";
  // Warnings and errors only, each message with all of its lines. The info line
  // in the middle does not split the repeats: Logcat does not have it.
  const LogcatMessages warnings = {
      {5, "w> f:0000001 0000000A Not implemented"},
      {5, "... (repeated 2 times)"},
      {6, "!> f:0000003 0000000A Crash:"},
      {6, "  r0 = 0"},
      {6, " "},
      {7, "x> f:0000004 0000000A Fatal"},
  };
  V060_LOG_CHECK(ToLogcat(1, log) == warnings);
  // The writer thread passes the prefix, the text and the newline on their own.
  V060_LOG_CHECK(ToLogcat(1, log, 1) == warnings);

  const LogcatMessages errors = ToLogcat(0, log);
  V060_LOG_CHECK(errors.size() == 4 && errors[0].first == 6);
  const LogcatMessages info = ToLogcat(2, log);
  V060_LOG_CHECK(info.size() == 9 && info[0].first == 4);
  const LogcatMessages everything = ToLogcat(3, log);
  V060_LOG_CHECK(everything.size() == 11 && everything[8].first == 3 &&
                 everything[9].first == 3);
}

void TestLogcatLongLines() {
  const std::string start = "w> f:0000001 0000000A ";
  constexpr size_t kMax = xe::LogcatLineWriter::kMaxTextLength;
  // Exactly the limit: one message, and no blank one for its newline.
  const std::string exact = start + std::string(kMax - start.size(), 'x');
  V060_LOG_CHECK(ToLogcat(1, exact + "\n") == (LogcatMessages{{5, exact}}));
  // Longer: in parts, which are not taken for repeats of each other.
  const std::string part(kMax, 'x');
  V060_LOG_CHECK(ToLogcat(1, exact + part + part + "end\n" + start + "next\n") ==
                 (LogcatMessages{{5, exact},
                                 {5, part},
                                 {5, part},
                                 {5, "end"},
                                 {5, start + "next"}}));
}

void TestAndroidLogDedup() {
  std::vector<std::pair<int, std::string>> emitted;
  auto emit = [&](int prio, std::string_view text) {
    emitted.emplace_back(prio, std::string(text));
  };

  xe::LogLineDeduplicator dedup(/*periodic_flush_count=*/5);

  // Consecutive identical lines across different frame numbers collapse.
  dedup.Submit(5, "w> f:0000100 00001A2B KeSaveFloatingPointState stub", emit);
  dedup.Submit(5, "w> f:0000101 00001A2B KeSaveFloatingPointState stub", emit);
  dedup.Submit(5, "w> f:0000102 00001A2B KeSaveFloatingPointState stub", emit);
  V060_LOG_CHECK(emitted.size() == 1);
  V060_LOG_CHECK(dedup.pending_repeat_count() == 2);

  // Different line flushes "... (repeated 2 times)" first, then emits new line.
  dedup.Submit(4, "i> f:0000103 00001A2B Frame presented", emit);
  V060_LOG_CHECK(emitted.size() == 3);
  V060_LOG_CHECK(emitted[1].first == 5);
  V060_LOG_CHECK(emitted[1].second == "... (repeated 2 times)");
  V060_LOG_CHECK(emitted[2].first == 4);
  V060_LOG_CHECK(emitted[2].second == "i> f:0000103 00001A2B Frame presented");

  // Same message body at a DIFFERENT priority does NOT collapse.
  dedup.Submit(6, "!> f:0000104 00001A2B Frame presented", emit);
  V060_LOG_CHECK(emitted.size() == 4);
  V060_LOG_CHECK(emitted[3].first == 6);

  // Periodic flush triggers after 5 consecutive repeats.
  for (int i = 0; i < 5; ++i) {
    dedup.Submit(6, "!> f:0000105 00001A2B Frame presented", emit);
  }
  V060_LOG_CHECK(emitted.size() == 5);
  V060_LOG_CHECK(emitted[4].second == "... (repeated 5 times)");
  V060_LOG_CHECK(dedup.pending_repeat_count() == 0);

  // Trailing repeat flushed on shutdown.
  dedup.Submit(6, "!> f:0000106 00001A2B Frame presented", emit);
  dedup.FlushPending(emit);
  V060_LOG_CHECK(emitted.size() == 6);
  V060_LOG_CHECK(emitted[5].second == "... (repeated 1 times)");
}

}  // namespace

int main() {
  TestBatchThresholdAndErrorImmediateFlush();
  TestIoExecutesOutsideBufferMutex();
  TestMultiThreadedStress();
  TestEmergencyFlushToFd();
  TestEmergencyFlushDuringAnotherThreadsWrite();
  TestEmergencyFlushInsideTheWrite();
  TestLogcatMessages();
  TestLogcatLongLines();
  TestAndroidLogDedup();
  std::printf("v060_batched_log_sink_test: PASS\n");
  return 0;
}
