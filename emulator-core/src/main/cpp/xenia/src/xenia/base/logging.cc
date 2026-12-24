/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/base/logging.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>

#include "third_party/disruptorplus/include/disruptorplus/multi_threaded_claim_strategy.hpp"
#include "third_party/disruptorplus/include/disruptorplus/ring_buffer.hpp"
#include "third_party/disruptorplus/include/disruptorplus/sequence_barrier.hpp"
#include "third_party/disruptorplus/include/disruptorplus/spin_wait_strategy.hpp"
#include "xenia/base/assert.h"
#include "xenia/base/atomic.h"
#include "xenia/base/console.h"
#include "xenia/base/cvar.h"
#include "xenia/base/debugging.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/literals.h"
#include "xenia/base/math.h"
#include "xenia/base/memory.h"
#include "xenia/base/platform.h"
#include "xenia/base/ring_buffer.h"
#include "xenia/base/string.h"
#include "xenia/base/system.h"
#include "xenia/base/threading.h"

// TODO(benvanik): generic API? logging_win.cc?
#if XE_PLATFORM_ANDROID || XE_PLATFORM_xendroid
#include <android/log.h>
#elif XE_PLATFORM_WIN32
// For MessageBox:
#include "xenia/base/platform_win.h"
#endif  // XE_PLATFORM

#include "third_party/fmt/include/fmt/format.h"

#if XE_PLATFORM_ANDROID || XE_PLATFORM_xendroid
DEFINE_bool(log_to_logcat, true, "Write log output to Android Logcat.",
            "Logging");
// The log file has everything. Repeating the info lines, some 97% of it, would
// cost up to a thousand system calls per second and double the session archives.
DEFINE_int32(log_to_logcat_level, 1,
             "Maximum level written to Android Logcat. (0=error, 1=warning, "
             "2=info, 3=debug)",
             "Logging");
#endif  // XE_PLATFORM_ANDROID || XE_PLATFORM_xendroid
#if !XE_PLATFORM_ANDROID
DEFINE_path(log_file, "", "Logs are written to the given file", "Logging");
DEFINE_transient_bool(log_append, false,
                      "Append to existing log file instead of overwriting. "
                      "Used for title-to-title launches.",
                      "Logging");
DEFINE_bool(log_to_stdout, true, "Write log output to stdout", "Logging");
DEFINE_bool(log_to_debugprint, false, "Dump the log to DebugPrint.", "Logging");
// Consumed by the Android app layer (session log shelving), defined here so it
// round-trips through the config like any other Logging setting.
DEFINE_uint32(log_sessions_keep, 4,
              "Number of past sessions whose logs (xenia log + logcat) are "
              "kept as zips in <storage>/logs, rotated at session start.",
              "Logging");
#endif  // !XE_PLATFORM_ANDROID
DEFINE_bool(flush_log, true, "Flush log file after each log line batch.",
            "Logging");

DEFINE_uint32(log_mask, 0,
              "Disables specific categorizes for more granular debug logging. "
              "Kernel = 1, Apu = 2, Cpu = 4, Gpu = 8, Network = 16.",
              "Logging");

DEFINE_int32(
    log_level, 2,
    "Maximum level to be logged. (0=error, 1=warning, 2=info, 3=debug)",
    "Logging");

namespace dp = disruptorplus;
using namespace xe::literals;
using namespace std::chrono_literals;

namespace xe {

class Logger;

Logger* logger_ = nullptr;

// How long the end of the process may wait for the writer thread, which is
// normally done within a few milliseconds.
static constexpr std::chrono::milliseconds kFlushLogTimeout{1000};
static constexpr std::chrono::milliseconds kFlushLogBeforeAbortTimeout{250};

// Present-frame counter, advanced once per guest present. Stamped into each
// log line at emit time.
std::atomic<uint32_t> global_frame_number_{0};

struct LogLine {
  size_t buffer_length;
  uint32_t thread_id;
  uint32_t frame_number;
  int8_t log_level;
  uint8_t _pad_0;
  bool terminate;
  char prefix_char;
};

thread_local char thread_log_buffer_[64_KiB];

namespace {

constexpr size_t kMaxCrashSinks = 8;
std::atomic<FileLogSink*> g_crash_file_sinks[kMaxCrashSinks] = {};

void RegisterCrashFileSink(FileLogSink* sink) noexcept {
  for (size_t i = 0; i < kMaxCrashSinks; ++i) {
    FileLogSink* expected = nullptr;
    if (g_crash_file_sinks[i].compare_exchange_strong(
            expected, sink, std::memory_order_acq_rel,
            std::memory_order_relaxed)) {
      return;
    }
  }
}

void UnregisterCrashFileSink(FileLogSink* sink) noexcept {
  for (size_t i = 0; i < kMaxCrashSinks; ++i) {
    FileLogSink* expected = sink;
    if (g_crash_file_sinks[i].compare_exchange_strong(
            expected, nullptr, std::memory_order_acq_rel,
            std::memory_order_relaxed)) {
      return;
    }
  }
}

int FileDescriptorFromStream(FILE* file) noexcept {
  if (!file) {
    return -1;
  }
#if defined(_WIN32)
  return ::_fileno(file);
#else
  return ::fileno(file);
#endif
}

}  // namespace

FileLogSink::FileLogSink(FILE* file, bool own_file)
    : file_(file),
      owns_file_(own_file),
      fd_(FileDescriptorFromStream(file)),
      batcher_(
          [file, fd = own_file ? FileDescriptorFromStream(file) : -1](
              const char* data, size_t size) {
            if (fd >= 0) {
              // Not left in the buffer of stdio, where a crash would lose it.
              WriteLogToFd(fd, data, size);
            } else if (file && data && size) {
              std::fwrite(data, 1, size, file);
            }
          },
          [file]() {
            if (file) {
              std::fflush(file);
            }
          }) {
  RegisterCrashFileSink(this);
}

FileLogSink::~FileLogSink() {
  UnregisterCrashFileSink(this);
  batcher_.Flush();
  if (file_) {
    fflush(file_);
    if (owns_file_) {
      fclose(file_);
    }
  }
}

void FileLogSink::Write(const char* buf, size_t size) {
  if (!file_) {
    return;
  }
  const bool looks_like_error =
      size >= 2 && (buf[0] == '!' || buf[0] == 'x') && buf[1] == '>';
  batcher_.Write(buf, size, looks_like_error);
}

void FileLogSink::WriteWithLevel(const char* buf, size_t size, LogLevel level) {
  if (!file_) {
    return;
  }
  batcher_.Write(buf, size, level == LogLevel::Error);
}

void FileLogSink::Flush() {
  if (file_) {
    batcher_.Flush();
  }
}

void FileLogSink::EmergencyFlushBeforeAbort() noexcept {
  batcher_.EmergencyFlushToFd(fd_);
}

void DebugPrintLogSink::Write(const char* buf, size_t size) {
  debugging::DebugPrint("{}", std::string_view(buf, size));
}

#if XE_PLATFORM_ANDROID || XE_PLATFORM_xendroid
class AndroidLogSink final : public LogSink {
 public:
  explicit AndroidLogSink(const std::string_view tag)
      : tag_(tag),
        lines_(cvars::log_to_logcat_level,
               [this](int priority, std::string_view text) {
                 __android_log_print(priority, tag_.c_str(), "%.*s",
                                     int(text.size()), text.data());
               }) {}

  void Write(const char* buf, size_t size) override { lines_.Write(buf, size); }
  // Every complete line is out already.
  void Flush() override {}

 private:
  const std::string tag_;
  LogcatLineWriter lines_;
};
#endif  // XE_PLATFORM_ANDROID || XE_PLATFORM_xendroid

class Logger {
 public:
  explicit Logger(const std::string_view app_name)
      : wait_strategy_(),
        claim_strategy_(kBlockCount, wait_strategy_),
        consumed_(wait_strategy_) {
    claim_strategy_.add_claim_barrier(consumed_);

    write_thread_ =
        xe::threading::Thread::Create({}, [this]() { WriteThread(); });
    assert_not_null(write_thread_);
    write_thread_->set_name("Logging Writer");
  }

  ~Logger() {
    AppendLine(0, '\0', nullptr, 0, true);  // append a terminator
    xe::threading::Wait(write_thread_.get(), true);
  }

  void AddLogSink(std::unique_ptr<LogSink>&& sink) {
    sinks_.push_back(std::move(sink));
  }

  void FlushAllSinks() {
    for (const auto& sink : sinks_) {
      sink->Flush();
    }
  }

  // Waits until the sinks have been given every line logged before the call.
  // False if they have not in that time: a line may be half written by a thread
  // that no longer runs, or this may be the writer thread. Async-signal-safe.
  bool WaitForWriter(std::chrono::milliseconds timeout) const noexcept {
    if (xe::threading::current_thread_system_id() ==
        write_thread_id_.load(std::memory_order_acquire)) {
      return false;
    }
    const dp::sequence_t last = last_appended_.load(std::memory_order_acquire);
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (dp::difference(consumed_.last_published(), last) < 0) {
      if (std::chrono::steady_clock::now() >= deadline) {
        return false;
      }
      xe::threading::Sleep(std::chrono::milliseconds(1));
    }
    return true;
  }

 private:
  static constexpr size_t kBufferSize = 8_MiB;
  uint8_t buffer_[kBufferSize] = {};

  static constexpr size_t kBlockSize = 256;
  static constexpr size_t kBlockCount = kBufferSize / kBlockSize;
  static constexpr size_t kBlockIndexMask = kBlockCount - 1;

  static const size_t kClaimStrategyFootprint =
      sizeof(std::atomic<dp::sequence_t>[kBlockCount]);

  static size_t BlockOffset(dp::sequence_t sequence) {
    return (sequence & kBlockIndexMask) * kBlockSize;
  }

  static size_t BlockCount(size_t byte_size) {
    return (byte_size + (kBlockSize - 1)) / kBlockSize;
  }

  dp::spin_wait_strategy wait_strategy_;
  dp::multi_threaded_claim_strategy<dp::spin_wait_strategy> claim_strategy_;
  dp::sequence_barrier<dp::spin_wait_strategy> consumed_;
  // The last block of the newest line in the ring.
  std::atomic<dp::sequence_t> last_appended_{static_cast<dp::sequence_t>(-1)};
  std::atomic<uint32_t> write_thread_id_{0};

  std::vector<std::unique_ptr<LogSink>> sinks_;

  std::unique_ptr<xe::threading::Thread> write_thread_;

  void Write(const char* buf, size_t size, LogLevel level = LogLevel::Info) {
    for (const auto& sink : sinks_) {
      sink->WriteWithLevel(buf, size, level);
    }
  }

  void WriteThread() {
    write_thread_id_.store(xe::threading::current_thread_system_id(),
                           std::memory_order_release);
    RingBuffer rb(buffer_, kBufferSize);

    size_t idle_loops = 0;

    dp::sequence_t next_sequence = 0;
    dp::sequence_t last_sequence = -1;

    size_t desired_count = 1;
    while (true) {
      // We want one block to find out how many blocks we need or we know how
      // many blocks needed for at least one log line.
      auto next_range = dp::sequence_range(next_sequence, desired_count);

#if XE_PLATFORM_xendroid
      // The spin wait strategy never blocks: while the log is idle it yields
      // to the scheduler without end (~6% of a core on a POCO F7). Nothing
      // needs the lines sooner than a couple of milliseconds (FatalError still
      // writes everything, through the terminator ShutdownLogging appends), so
      // poll with sleeps.
      while (dp::difference(claim_strategy_.wait_until_published(
                                next_range.last(), last_sequence,
                                std::chrono::steady_clock::now()),
                            next_range.last()) < 0) {
        xe::threading::Sleep(std::chrono::milliseconds(2));
      }
#else
      claim_strategy_.wait_until_published(next_range.last(), last_sequence);
#endif

      size_t read_count = 0;
      auto available_range = next_range;
      auto available_count = available_range.size();

      rb.set_write_offset(BlockOffset(available_range.end()));

      bool terminate = false;
      for (size_t i = available_range.first(); i != available_range.end();) {
        rb.set_read_offset(BlockOffset(i));

        LogLine line;
        rb.Read(&line, sizeof(line));

        auto needed_count = BlockCount(sizeof(LogLine) + line.buffer_length);
        if (read_count + needed_count > available_count) {
          // More blocks are needed for a complete line.
          desired_count = needed_count;
          break;
        } else {
          // Enough blocks to read this log line, advance by that many.
          read_count += needed_count;
          i += needed_count;

          const bool is_error_line =
              (line.log_level == static_cast<int8_t>(LogLevel::Error)) ||
              line.prefix_char == '!' || line.prefix_char == 'x';
          if (line.prefix_char) {
            // <type>> f:<frame> <thread id>
            char prefix[32];
            auto result = fmt::format_to_n(
                prefix, sizeof(prefix), "{}> f:{:07} {:08X} ", line.prefix_char,
                line.frame_number, line.thread_id);
            Write(prefix, result.size, LogLevel::Info);
          }

          if (line.buffer_length) {
            // Get access to the line data - which may be split in the ring
            // buffer - and write it out in parts.
            auto line_range = rb.BeginRead(line.buffer_length);
            Write(reinterpret_cast<const char*>(line_range.first),
                  line_range.first_length, LogLevel::Info);
            if (line_range.second_length) {
              Write(reinterpret_cast<const char*>(line_range.second),
                    line_range.second_length, LogLevel::Info);
            }

            // Always ensure there is a newline.
            char last_char =
                line_range.second
                    ? line_range.second[line_range.second_length - 1]
                    : line_range.first[line_range.first_length - 1];
            if (last_char != '\n') {
              constexpr char suffix[1] = {'\n'};
              Write(suffix, 1,
                    is_error_line ? LogLevel::Error : LogLevel::Info);
            } else if (is_error_line) {
              FlushAllSinks();
            }

            rb.EndRead(std::move(line_range));
          } else {
            // Always ensure there is a newline.
            constexpr char suffix[1] = {'\n'};
            Write(suffix, 1, is_error_line ? LogLevel::Error : LogLevel::Info);
          }

          if (line.terminate) {
            terminate = true;
            break;
          }
        }
      }

      if (terminate) {
        break;
      }

      if (read_count) {
        // Advance by the number of blocks we read.
        auto read_range = dp::sequence_range(next_sequence, read_count);
        next_sequence = read_range.end();
        last_sequence = read_range.last();
        consumed_.publish(last_sequence);

        desired_count = 1;

        if (cvars::flush_log) {
          FlushAllSinks();
        }

        idle_loops = 0;
      } else {
        if (idle_loops >= 1000) {
          // Introduce a waiting period.
          xe::threading::Sleep(std::chrono::milliseconds(50));
        } else {
          idle_loops++;
        }
      }
    }
  }

 public:
  void AppendLine(uint32_t thread_id, const char prefix_char,
                  const char* buffer_data, size_t buffer_length,
                  bool terminate = false, LogLevel log_level = LogLevel::Info) {
    size_t count = BlockCount(sizeof(LogLine) + buffer_length);

    auto range = claim_strategy_.claim(count);
    assert_true(range.size() == count);

    RingBuffer rb(buffer_, kBufferSize);
    rb.set_write_offset(BlockOffset(range.first()));
    rb.set_read_offset(BlockOffset(range.end()));

    LogLine line = {};
    line.buffer_length = buffer_length;
    line.thread_id = thread_id;
    line.frame_number = global_frame_number_.load(std::memory_order_relaxed);
    line.log_level = static_cast<int8_t>(log_level);
    line.prefix_char = prefix_char;
    line.terminate = terminate;

    rb.Write(&line, sizeof(LogLine));
    if (buffer_length) {
      rb.Write(buffer_data, buffer_length);
    }

    claim_strategy_.publish(range);

    dp::sequence_t last = last_appended_.load(std::memory_order_relaxed);
    while (dp::difference(range.last(), last) > 0 &&
           !last_appended_.compare_exchange_weak(last, range.last(),
                                                 std::memory_order_release,
                                                 std::memory_order_relaxed)) {
    }
  }
};

void InitializeLogging(const std::string_view app_name) {
  auto mem = memory::AlignedAlloc<Logger>(0x10);
  logger_ = new (mem) Logger(app_name);

#if XE_PLATFORM_ANDROID || XE_PLATFORM_xendroid
  // TODO(Triang3l): Enable file logging, but not by default as logs may be
  // huge.
  if (cvars::log_to_logcat) {
    logger_->AddLogSink(std::make_unique<AndroidLogSink>(app_name));
  }
#endif  // XE_PLATFORM_ANDROID || XE_PLATFORM_xendroid
#if !XE_PLATFORM_ANDROID
  {
    FILE* log_file = nullptr;
    const char* file_mode = cvars::log_append ? "at" : "wt";
    if (cvars::log_file.empty()) {
      std::string file_name = fmt::format("{}.log", app_name);
      auto file_path = xe::filesystem::GetExecutableFolder() / file_name;
      log_file = xe::filesystem::OpenFile(file_path, file_mode);
    } else {
      xe::filesystem::CreateParentFolder(cvars::log_file);
      log_file = xe::filesystem::OpenFile(cvars::log_file, file_mode);
    }
    logger_->AddLogSink(std::make_unique<FileLogSink>(log_file, true));
  }

  if (cvars::log_to_stdout) {
    logger_->AddLogSink(std::make_unique<FileLogSink>(stdout, false));
  }

  if (cvars::log_to_debugprint) {
    logger_->AddLogSink(std::make_unique<DebugPrintLogSink>());
  }
#endif  // !XE_PLATFORM_ANDROID
}

void ShutdownLogging() {
  Logger* logger = logger_;
  logger_ = nullptr;

  logger->~Logger();
  memory::AlignedFree(logger);
}

void FlushLog() {
  if (!logger_) {
    return;
  }
  logger_->WaitForWriter(kFlushLogTimeout);
  // Force flush all sinks
  logger_->FlushAllSinks();
}

void FlushAllLogsBeforeAbort() noexcept {
  const int saved_errno = errno;
  // The newest lines may not have left the ring yet.
  if (const Logger* logger = logger_) {
    logger->WaitForWriter(kFlushLogBeforeAbortTimeout);
  }
  for (size_t i = 0; i < kMaxCrashSinks; ++i) {
    FileLogSink* sink = g_crash_file_sinks[i].load(std::memory_order_acquire);
    if (sink) {
      sink->EmergencyFlushBeforeAbort();
    }
  }
  errno = saved_errno;
}

static int g_saved_loglevel = static_cast<int>(LogLevel::Disabled);
void logging::ToggleLogLevel() {
  auto swap = g_saved_loglevel;

  g_saved_loglevel = cvars::log_level;
  cvars::log_level = swap;
}

bool logging::ShouldLog(LogLevel log_level, uint32_t log_mask) {
  return static_cast<int32_t>(log_level) <= cvars::log_level &&
         (log_mask & cvars::log_mask) == 0;
}

uint32_t logging::GetFrameNumber() {
  return global_frame_number_.load(std::memory_order_relaxed);
}

void logging::IncrementFrameNumber() {
  global_frame_number_.fetch_add(1, std::memory_order_relaxed);
}

uint32_t logging::internal::GetLogLevel() { return cvars::log_level; }

std::pair<char*, size_t> logging::internal::GetThreadBuffer() {
  return {thread_log_buffer_, sizeof(thread_log_buffer_)};
}
XE_NOALIAS
void logging::internal::AppendLogLine(LogLevel log_level,
                                      const char prefix_char, size_t written) {
  if (!logger_ || !ShouldLog(log_level) || !written) {
    return;
  }
  logger_->AppendLine(xe::threading::current_thread_id(), prefix_char,
                      thread_log_buffer_, written, false, log_level);
}

void logging::AppendLogLine(LogLevel log_level, const char prefix_char,
                            const std::string_view str, uint32_t log_mask) {
  if (!logger_ || !ShouldLog(log_level, log_mask) || !str.size()) {
    return;
  }
  logger_->AppendLine(xe::threading::current_thread_id(), prefix_char,
                      str.data(), str.size(), false, log_level);
}

void FatalError(const std::string_view str) {
  logging::AppendLogLine(LogLevel::Error, 'x', str);

  if (!xe::has_console_attached()) {
    ShowSimpleMessageBox(SimpleMessageBoxType::Error, str);
  }

  ShutdownLogging();
  FlushAllLogsBeforeAbort();

#if XE_PLATFORM_ANDROID||XE_PLATFORM_xendroid
  // Throw an error that can be reported to the developers via the store.
  std::abort();
#else
  // skip static destructors so they can't race with worker threads still
  // running and corrupt the heap, at_quick_exit handlers will take care
  // of necessary cleanup (e.g. /dev/shm/xenia* files on linux )
  std::quick_exit(EXIT_FAILURE);
#endif  // XE_PLATFORM_ANDROID
}

}  // namespace xe
