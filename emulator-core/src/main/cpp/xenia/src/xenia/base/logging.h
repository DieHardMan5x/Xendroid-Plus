/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2021 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_LOGGING_H_
#define XENIA_BASE_LOGGING_H_

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

#if !defined(XENIA_BASE_LOGGING_PURE_SINK_LOGIC_ONLY)
#include "third_party/fmt/include/fmt/format.h"
#include "third_party/fmt/include/fmt/std.h"
#include "xenia/base/string.h"
#endif

namespace xe {

#define XE_OPTION_ENABLE_LOGGING 1

// Log level is a general indication of the importance of a given log line.
//
// While log levels are named, they are a rough correlation of what the log line
// may be related to. These names should not be taken as fact as what a given
// log line from any log level actually is.
enum class LogLevel {
  Disabled = -1,
  Error = 0,
  Warning,
  Info,
  Debug,
  Trace,
};

// bitmasks!
namespace LogSrc {
enum : uint32_t {
  Uncategorized = 0,
  Kernel = 1,
  Apu = 2,
  Cpu = 4,
  Gpu = 8,
  Network = 16
};
}

// Writes to the descriptor, past stdio. Async-signal-safe.
inline void WriteLogToFd(int fd, const char* data, size_t size) noexcept {
  while (size) {
#if defined(_WIN32)
    const int written = ::_write(fd, data, static_cast<unsigned int>(size));
#else
    const ssize_t written = ::write(fd, data, size);
    if (written < 0 && errno == EINTR) {
      continue;
    }
#endif
    if (written <= 0) {
      break;
    }
    data += written;
    size -= static_cast<size_t>(written);
  }
}

// Lock-free-I/O 16 KiB double-buffered log batcher.
// Writers append into active_buf_ under buf_mutex_ (~50 ns, memory only) and
// swap active_buf_ <-> flush_buf_ before executing sink I/O strictly OUTSIDE
// buf_mutex_ (serialized by io_mutex_). Lock order is always io_mutex_ ->
// buf_mutex_, preventing deadlock and keeping concurrent writers unblocked
// during flash I/O stalls.
class BatchedLogDoubleBuffer {
 public:
  static constexpr size_t kBatchSize = 16 * 1024;  // 16 KiB

  using WriteCallback = std::function<void(const char* data, size_t size)>;
  using FlushCallback = std::function<void()>;

  BatchedLogDoubleBuffer(WriteCallback write_cb, FlushCallback flush_cb)
      : write_cb_(std::move(write_cb)), flush_cb_(std::move(flush_cb)) {
    active_buf_ = storage_a_;
    flush_buf_ = storage_b_;
    crash_active_buf_.store(active_buf_, std::memory_order_release);
    crash_flush_buf_.store(flush_buf_, std::memory_order_release);
  }

  BatchedLogDoubleBuffer(const BatchedLogDoubleBuffer&) = delete;
  BatchedLogDoubleBuffer& operator=(const BatchedLogDoubleBuffer&) = delete;

  void Write(const char* data, size_t size, bool immediate_flush) {
    if (!data || size == 0) {
      if (immediate_flush) {
        Flush();
      }
      return;
    }

    // Fast path: non-error small write that fits into active_buf_.
    // Never acquires io_mutex_ unless the 16 KiB batch fills up (and even then
    // uses try_lock so writers do not stall behind an in-flight flash write).
    if (!immediate_flush && size <= kBatchSize) {
      bool fits = false;
      bool reached_threshold = false;
      {
        std::lock_guard<std::mutex> buf_lock(buf_mutex_);
        const size_t cur = active_len_.load(std::memory_order_relaxed);
        if (cur + size <= kBatchSize) {
          std::memcpy(active_buf_ + cur, data, size);
          const size_t next = cur + size;
          active_len_.store(next, std::memory_order_release);
          fits = true;
          reached_threshold = (next >= kBatchSize);
        }
      }
      if (fits) {
        if (reached_threshold) {
          TryDrainNonBlocking();
        }
        return;
      }
    }

    // Slow path: Error immediate flush, payload > kBatchSize, or active_buf_
    // has insufficient room. Acquire io_mutex_ -> buf_mutex_ and perform I/O
    // strictly outside buf_mutex_.
    std::lock_guard<std::mutex> io_lock(io_mutex_);
    if (!immediate_flush && size <= kBatchSize) {
      // Re-check in case another flusher drained active_buf_ while we waited.
      std::lock_guard<std::mutex> buf_lock(buf_mutex_);
      const size_t cur = active_len_.load(std::memory_order_relaxed);
      if (cur + size <= kBatchSize) {
        std::memcpy(active_buf_ + cur, data, size);
        active_len_.store(cur + size, std::memory_order_release);
        return;
      }
    }

    DrainLocked(/*call_flush_cb=*/false);

    if (immediate_flush || size >= kBatchSize) {
      if (write_cb_) {
        write_cb_(data, size);
      }
      if (immediate_flush && flush_cb_) {
        flush_cb_();
      }
      return;
    }

    // Store the remaining small payload into the freshly swapped active_buf_.
    {
      std::lock_guard<std::mutex> buf_lock(buf_mutex_);
      const size_t cur = active_len_.load(std::memory_order_relaxed);
      if (cur + size <= kBatchSize) {
        std::memcpy(active_buf_ + cur, data, size);
        active_len_.store(cur + size, std::memory_order_release);
        return;
      }
    }
    // Concurrent writers filled active_buf_ again while we were writing; drain
    // once more and write payload directly.
    DrainLocked(/*call_flush_cb=*/false);
    if (write_cb_) {
      write_cb_(data, size);
    }
  }

  void Flush() {
    std::lock_guard<std::mutex> io_lock(io_mutex_);
    DrainLocked(/*call_flush_cb=*/true);
  }

  // Async-signal-safe / crash-safe drain to a raw OS file descriptor.
  // Takes NO mutexes and performs NO heap allocations.
  void EmergencyFlushToFd(int fd) noexcept {
    if (fd < 0) {
      return;
    }
    const int saved_errno = errno;
    // Another thread may be writing flush_buf_ right now, and its lines would be
    // written twice. Not for long: it may also be this thread, or a stuck one.
    for (int ms = 0; ms < kEmergencyIoWaitMs &&
                     crash_flush_len_.load(std::memory_order_acquire);
         ++ms) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    const size_t flush_len = std::min(
        crash_flush_len_.exchange(0, std::memory_order_acq_rel), kBatchSize);
    const char* fbuf = crash_flush_buf_.load(std::memory_order_acquire);
    if (fbuf && flush_len > 0) {
      WriteLogToFd(fd, fbuf, flush_len);
    }

    const size_t act_len = std::min(
        active_len_.exchange(0, std::memory_order_acq_rel), kBatchSize);
    const char* abuf = crash_active_buf_.load(std::memory_order_acquire);
    if (abuf && act_len > 0) {
      WriteLogToFd(fd, abuf, act_len);
    }
    errno = saved_errno;
  }

  size_t buffered_bytes() const noexcept {
    return active_len_.load(std::memory_order_acquire);
  }

 private:
  static constexpr int kEmergencyIoWaitMs = 50;

  void TryDrainNonBlocking() {
    if (!io_mutex_.try_lock()) {
      return;
    }
    std::lock_guard<std::mutex> io_lock(io_mutex_, std::adopt_lock);
    DrainLocked(/*call_flush_cb=*/false);
  }

  void DrainLocked(bool call_flush_cb) {
    for (;;) {
      size_t to_write = 0;
      {
        std::lock_guard<std::mutex> buf_lock(buf_mutex_);
        to_write = active_len_.exchange(0, std::memory_order_acq_rel);
        if (to_write > 0) {
          std::swap(active_buf_, flush_buf_);
          crash_active_buf_.store(active_buf_, std::memory_order_release);
          crash_flush_buf_.store(flush_buf_, std::memory_order_release);
          crash_flush_len_.store(to_write, std::memory_order_release);
        }
      }
      if (to_write == 0) {
        break;
      }
      // Execute blocking sink I/O strictly OUTSIDE buf_mutex_.
      if (write_cb_) {
        write_cb_(flush_buf_, to_write);
      }
      crash_flush_len_.store(0, std::memory_order_release);
      // If active_buf_ did not refill to threshold while we wrote, we are done.
      if (!call_flush_cb &&
          active_len_.load(std::memory_order_acquire) < kBatchSize) {
        break;
      }
    }
    if (call_flush_cb && flush_cb_) {
      flush_cb_();
    }
  }

  alignas(64) char storage_a_[kBatchSize] = {};
  alignas(64) char storage_b_[kBatchSize] = {};
  char* active_buf_ = nullptr;
  char* flush_buf_ = nullptr;
  std::atomic<size_t> active_len_{0};
  std::atomic<char*> crash_active_buf_{nullptr};
  std::atomic<char*> crash_flush_buf_{nullptr};
  std::atomic<size_t> crash_flush_len_{0};

  std::mutex io_mutex_;
  std::mutex buf_mutex_;
  WriteCallback write_cb_;
  FlushCallback flush_cb_;
};

// Consecutive duplicate line suppressor for LogcatLineWriter.
// Collapses identical back-to-back lines (ignoring the dynamic "f:0000000 TID"
// prefix) into "... (repeated N times)".
class LogLineDeduplicator {
 public:
  static constexpr uint32_t kDefaultPeriodicFlushCount = 256;

  explicit LogLineDeduplicator(
      uint32_t periodic_flush_count = kDefaultPeriodicFlushCount)
      : periodic_flush_count_(periodic_flush_count) {}

  // Extracts the canonical message body after Xenia's "<c>> f:0000000 00000000 "
  // prefix when present; otherwise returns the full line.
  static std::string_view ExtractCanonicalKey(std::string_view line) noexcept {
    if (line.size() >= 10 && line[1] == '>' && line[2] == ' ' &&
        line[3] == 'f' && line[4] == ':') {
      const size_t sp1 = line.find(' ', 5);
      if (sp1 != std::string_view::npos && sp1 + 1 < line.size()) {
        const size_t sp2 = line.find(' ', sp1 + 1);
        if (sp2 != std::string_view::npos && sp2 + 1 <= line.size()) {
          return line.substr(sp2 + 1);
        }
      }
    }
    return line;
  }

  template <typename EmitFn>
  void Submit(int priority, std::string_view line, EmitFn&& emit) {
    const std::string_view key = ExtractCanonicalKey(line);
    if (has_last_ && priority == last_priority_ && key == last_key_) {
      ++repeat_count_;
      if (periodic_flush_count_ > 0 && repeat_count_ >= periodic_flush_count_) {
        EmitRepeatSummary(emit);
      }
      return;
    }
    if (repeat_count_ > 0) {
      EmitRepeatSummary(emit);
    }
    emit(priority, line);
    last_priority_ = priority;
    last_key_.assign(key.data(), key.size());
    has_last_ = true;
  }

  template <typename EmitFn>
  void FlushPending(EmitFn&& emit) {
    if (repeat_count_ > 0) {
      EmitRepeatSummary(emit);
    }
  }

  void Reset() {
    has_last_ = false;
    repeat_count_ = 0;
    last_key_.clear();
  }

  uint32_t pending_repeat_count() const noexcept { return repeat_count_; }

 private:
  template <typename EmitFn>
  void EmitRepeatSummary(EmitFn&& emit) {
    char summary[64];
    const int n = std::snprintf(summary, sizeof(summary),
                                "... (repeated %u times)", repeat_count_);
    repeat_count_ = 0;
    if (n > 0) {
      emit(last_priority_,
           std::string_view(summary, static_cast<size_t>(n)));
    }
  }

  uint32_t periodic_flush_count_ = kDefaultPeriodicFlushCount;
  bool has_last_ = false;
  int last_priority_ = 0;
  uint32_t repeat_count_ = 0;
  std::string last_key_;
};

// Turns the text of the log into Logcat messages: one per line, with the
// priority of its level and consecutive repeats collapsed. Not synchronized,
// only the log's writer thread uses it.
class LogcatLineWriter {
 public:
  // As in android_LogPriority.
  enum Priority : int {
    kDebug = 3,
    kInfo = 4,
    kWarning = 5,
    kError = 6,
    kFatal = 7,
  };

  using EmitCallback =
      std::function<void(int priority, std::string_view text)>;

  // "Log message text may be truncated to less than an implementation-specific
  // limit (1023 bytes)" - android/log.h.
  static constexpr size_t kMaxTextLength = 1023;

  // max_level is a LogLevel: the lines above it are left out.
  LogcatLineWriter(int max_level, EmitCallback emit)
      : min_priority_(std::clamp(kError - max_level, int(kDebug), int(kError))),
        emit_(std::move(emit)) {}

  ~LogcatLineWriter() {
    if (text_length_) {
      EmitText();
    }
    dedup_.FlushPending(emit_);
  }

  LogcatLineWriter(const LogcatLineWriter&) = delete;
  LogcatLineWriter& operator=(const LogcatLineWriter&) = delete;

  void Write(const char* data, size_t size) {
    while (size) {
      const void* newline = std::memchr(data, '\n', size);
      size_t line_remaining =
          newline ? size_t(static_cast<const char*>(newline) - data) : size;
      size -= line_remaining;
      while (line_remaining) {
        const size_t count =
            std::min(line_remaining, kMaxTextLength - text_length_);
        std::memcpy(text_ + text_length_, data, count);
        data += count;
        line_remaining -= count;
        text_length_ += count;
        if (text_length_ >= kMaxTextLength) {
          EmitText();
          // The next message belongs to the same line.
          is_line_continuation_ = true;
        }
      }
      if (newline) {
        // A line that ended exactly at the limit is already out. A blank one,
        // as a separator, is not to be lost.
        if (text_length_ || !is_line_continuation_) {
          EmitText();
        }
        is_line_continuation_ = false;
        ++data;
        --size;
      }
    }
  }

 private:
  static int GetPriority(char prefix_char) {
    switch (prefix_char) {
      case 'd':
      case 'A':
      case 'G':
        return kDebug;
      case 'w':
        return kWarning;
      case '!':
        return kError;
      case 'x':
        return kFatal;
      default:
        return kInfo;
    }
  }

  void EmitText() {
    // Only the first line of a message has the prefix, the others go with it.
    if (!is_line_continuation_ && text_length_ >= 3 && text_[1] == '>' &&
        text_[2] == ' ') {
      priority_ = GetPriority(text_[0]);
    }
    if (priority_ >= min_priority_) {
      // Logcat skips messages with no text.
      if (!text_length_) {
        text_[text_length_++] = ' ';
      }
      const std::string_view text(text_, text_length_);
      if (is_line_continuation_) {
        dedup_.FlushPending(emit_);
        dedup_.Reset();
        emit_(priority_, text);
      } else {
        dedup_.Submit(priority_, text, emit_);
      }
    }
    text_length_ = 0;
  }

  const int min_priority_;
  const EmitCallback emit_;
  LogLineDeduplicator dedup_;
  int priority_ = kInfo;
  bool is_line_continuation_ = false;
  size_t text_length_ = 0;
  char text_[kMaxTextLength];
};

#if !defined(XENIA_BASE_LOGGING_PURE_SINK_LOGIC_ONLY)

class LogSink {
 public:
  virtual ~LogSink() = default;

  virtual void Write(const char* buf, size_t size) = 0;
  virtual void WriteWithLevel(const char* buf, size_t size, LogLevel level) {
    Write(buf, size);
    if (level == LogLevel::Error) {
      Flush();
    }
  }
  virtual void Flush() = 0;
  // Optional async-signal-safe flush invoked by FlushAllLogsBeforeAbort().
  virtual void EmergencyFlushBeforeAbort() noexcept {}
};

class FileLogSink final : public LogSink {
 public:
  explicit FileLogSink(FILE* file, bool own_file);
  ~FileLogSink() override;

  void Write(const char* buf, size_t size) override;
  void WriteWithLevel(const char* buf, size_t size, LogLevel level) override;
  void Flush() override;
  void EmergencyFlushBeforeAbort() noexcept override;

 private:
  FILE* file_;
  bool owns_file_;
  int fd_ = -1;
  BatchedLogDoubleBuffer batcher_;
};

class DebugPrintLogSink final : public LogSink {
 public:
  DebugPrintLogSink() = default;

  void Write(const char* buf, size_t size) override;
  void Flush() override {}
};

// Initializes the logging system and any outputs requested.
// Must be called on startup.
void InitializeLogging(const std::string_view app_name);
void ShutdownLogging();

// Writes everything logged so far to all the sinks, and flushes them.
// Useful before quick_exit() to ensure logs are written.
void FlushLog();

// The same for the log files only, straight to their descriptors, with no mutex
// and no malloc: safe to call from signal handlers or immediately before
// std::abort(). Takes a fraction of a second when the writer thread is stuck.
void FlushAllLogsBeforeAbort() noexcept;

namespace logging {

constexpr char kPrefixCharError = '!';
constexpr char kPrefixCharWarning = 'w';
constexpr char kPrefixCharInfo = 'i';
constexpr char kPrefixCharDebug = 'd';

void ToggleLogLevel();
bool ShouldLog(LogLevel log_level,
               uint32_t log_mask = xe::LogSrc::Uncategorized);

// Advances the present-frame counter shown in the log prefix.
// Called once per guest present (VdSwap).
void IncrementFrameNumber();
// The same counter, for anything needing a cheap "is the guest still
// presenting frames" signal (the guest scheduler's no-progress detector).
uint32_t GetFrameNumber();
namespace internal {

uint32_t GetLogLevel();
std::pair<char*, size_t> GetThreadBuffer();

XE_NOALIAS
void AppendLogLine(LogLevel log_level, const char prefix_char, size_t written);

}  // namespace internal
// technically, noalias is incorrect here, these functions do in fact alias
// global memory, but msvc will not optimize the calls away, and the global
// memory modified by the calls is limited to internal logging variables, so it
// might as well be noalias
template <typename... Args>
XE_NOALIAS XE_NOINLINE XE_COLD static void AppendLogLineFormat_Impl(
    LogLevel log_level, const char prefix_char, std::string_view format,
    const Args&... args) noexcept {
  auto target = internal::GetThreadBuffer();
  auto result = fmt::format_to_n(target.first, target.second,
                                 fmt::runtime(format), args...);
  internal::AppendLogLine(log_level, prefix_char, result.size);
}

// Appends a line to the log with {fmt}-style formatting.
// chrispy: inline the initial check, outline the append. the append should
// happen rarely for end users
template <typename... Args>
XE_FORCEINLINE static void AppendLogLineFormat(uint32_t log_src_mask,
                                               LogLevel log_level,
                                               const char prefix_char,
                                               std::string_view format,
                                               const Args&... args) noexcept {
  if (!ShouldLog(log_level, log_src_mask)) {
    return;
  }
  AppendLogLineFormat_Impl(log_level, prefix_char, format, args...);
}

// Appends a line to the log.
void AppendLogLine(LogLevel log_level, const char prefix_char,
                   const std::string_view str,
                   uint32_t log_mask = LogSrc::Uncategorized);

template <LogLevel ll>
struct LoggerBatch {
  char* thrd_buf;       // current position in thread buffer
  size_t thrd_buf_rem;  // num left in thrd buffer
  size_t total_size;

  void reset() {
    auto target = logging::internal::GetThreadBuffer();

    thrd_buf = target.first;
    thrd_buf_rem = target.second;
    total_size = 0;
  }

  LoggerBatch() { reset(); }
  template <size_t fmtlen, typename... Ts>
  void operator()(const char (&fmt)[fmtlen], Ts&&... args) {
    auto tmpres =
        fmt::format_to_n(thrd_buf, thrd_buf_rem, fmt::runtime(fmt), args...);
    thrd_buf_rem -= tmpres.size;
    thrd_buf = tmpres.out;
    total_size += tmpres.size;
  }

  void submit(char prefix_char) {
    logging::internal::AppendLogLine(ll, prefix_char, total_size);
  }
};

}  // namespace logging

// Logs a fatal error and aborts the program.
[[noreturn]] void FatalError(const std::string_view str);

}  // namespace xe

#if XE_OPTION_ENABLE_LOGGING

template <typename... Args>
XE_COLD void XELOGE(std::string_view format, const Args&... args) {
  xe::logging::AppendLogLineFormat(
      xe::LogSrc::Uncategorized, xe::LogLevel::Error,
      xe::logging::kPrefixCharError, format, args...);
}

template <typename... Args>
XE_COLD void XELOGW(std::string_view format, const Args&... args) {
  xe::logging::AppendLogLineFormat(
      xe::LogSrc::Uncategorized, xe::LogLevel::Warning,
      xe::logging::kPrefixCharWarning, format, args...);
}

template <typename... Args>
void XELOGI(std::string_view format, const Args&... args) {
  xe::logging::AppendLogLineFormat(
      xe::LogSrc::Uncategorized, xe::LogLevel::Info,
      xe::logging::kPrefixCharInfo, format, args...);
}

template <typename... Args>
void XELOGD(std::string_view format, const Args&... args) {
  xe::logging::AppendLogLineFormat(
      xe::LogSrc::Uncategorized, xe::LogLevel::Debug,
      xe::logging::kPrefixCharDebug, format, args...);
}

template <typename... Args>
void XELOGCPU(std::string_view format, const Args&... args) {
  xe::logging::AppendLogLineFormat(xe::LogSrc::Cpu, xe::LogLevel::Info, 'C',
                                   format, args...);
}

template <typename... Args>
void XELOGAPU(std::string_view format, const Args&... args) {
  xe::logging::AppendLogLineFormat(xe::LogSrc::Apu, xe::LogLevel::Debug, 'A',
                                   format, args...);
}

template <typename... Args>
void XELOGGPU(std::string_view format, const Args&... args) {
  xe::logging::AppendLogLineFormat(xe::LogSrc::Gpu, xe::LogLevel::Debug, 'G',
                                   format, args...);
}

template <typename... Args>
void XELOGKERNEL(std::string_view format, const Args&... args) {
  xe::logging::AppendLogLineFormat(xe::LogSrc::Kernel, xe::LogLevel::Info, 'K',
                                   format, args...);
}

template <typename... Args>
void XELOGFS(std::string_view format, const Args&... args) {
  xe::logging::AppendLogLineFormat(xe::LogSrc::Uncategorized,
                                   xe::LogLevel::Info, 'F', format, args...);
}

template <typename... Args>
void XELOGNET(std::string_view format, const Args&... args) {
  xe::logging::AppendLogLineFormat(xe::LogSrc::Network, xe::LogLevel::Info, 'N',
                                   format, args...);
}

template <typename... Args>
void XELOGNETD(std::string_view format, const Args&... args) {
  xe::logging::AppendLogLineFormat(xe::LogSrc::Network, xe::LogLevel::Debug,
                                   'N', format, args...);
}

#else

#define __XELOGDUMMY \
  do {               \
  } while (false)

#define XELOGE(...) __XELOGDUMMY
#define XELOGW(...) __XELOGDUMMY
#define XELOGI(...) __XELOGDUMMY
#define XELOGD(...) __XELOGDUMMY
#define XELOGCPU(...) __XELOGDUMMY
#define XELOGAPU(...) __XELOGDUMMY
#define XELOGGPU(...) __XELOGDUMMY
#define XELOGKERNEL(...) __XELOGDUMMY
#define XELOGFS(...) __XELOGDUMMY
#define XELOGNET(...) __XELOGDUMMY
#define XELOGNETD(...) __XELOGDUMMY

#endif  // ENABLE_LOGGING

#endif  // !defined(XENIA_BASE_LOGGING_PURE_SINK_LOGIC_ONLY)

#if defined(XENIA_BASE_LOGGING_PURE_SINK_LOGIC_ONLY)
}  // namespace xe
#endif

#endif  // XENIA_BASE_LOGGING_H_
