// v0.6.0: the last lines of the log when the process ends on purpose (FlushLog,
// then quick_exit) and when it crashes. logging.cc, ring_buffer.cc and, where
// there are signals, exception_handler_posix.cc are the production files; only
// their operating system helpers and the cvars are the test's.

#include "v060_test_cvars.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <thread>

#include "xenia/base/logging.cc"
#include "xenia/base/ring_buffer.cc"
#if !defined(_WIN32)
#include "xenia/base/exception_handler_posix.cc"

#include <sys/wait.h>
#endif

#define FLUSH_CHECK(condition)                                     \
  do {                                                             \
    if (!(condition)) {                                            \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, \
                   #condition);                                    \
      std::exit(1);                                                \
    }                                                              \
  } while (0)

namespace xe {

bool has_console_attached() { return true; }
void ShowSimpleMessageBox(SimpleMessageBoxType, std::string_view) {}

namespace debugging::internal {
void DebugPrint(const char*) {}
}  // namespace debugging::internal

namespace filesystem {
std::filesystem::path GetExecutableFolder() { return "."; }
bool CreateParentFolder(const std::filesystem::path&) { return true; }
FILE* OpenFile(const std::filesystem::path& path, const std::string_view mode) {
  return std::fopen(path.string().c_str(), std::string(mode).c_str());
}
}  // namespace filesystem

namespace threading {

class HostThread final : public Thread {
 public:
  explicit HostThread(std::function<void()> routine)
      : thread_(std::move(routine)) {}
  uint32_t system_id() const override { return 0; }
  int32_t priority() override { return 0; }
  void set_priority(int32_t) override {}
  uint64_t affinity_mask() override { return 0; }
  void set_affinity_mask(uint64_t) override {}
  void QueueUserCallback(std::function<void()>) override {}
  bool Resume(uint32_t*) override { return false; }
  bool Suspend(uint32_t*) override { return false; }
  void Terminate(int) override {}
  void Join() { thread_.join(); }

 protected:
  void* native_handle() const override { return nullptr; }

 private:
  std::thread thread_;
};

std::unique_ptr<Thread> Thread::Create(CreationParameters,
                                       std::function<void()> start_routine) {
  return std::make_unique<HostThread>(std::move(start_routine));
}

WaitResult Wait(WaitHandle* handle, bool, std::chrono::milliseconds) {
  static_cast<HostThread*>(handle)->Join();
  return WaitResult::kSuccess;
}

void Sleep(std::chrono::microseconds duration) {
  std::this_thread::sleep_for(duration);
}

uint32_t current_thread_system_id() {
  static std::atomic<uint32_t> last_id{0};
  static thread_local const uint32_t id = ++last_id;
  return id;
}
uint32_t current_thread_id() { return current_thread_system_id(); }

bool Fiber::IsStackOverflowFault(const void*) { return false; }

}  // namespace threading
}  // namespace xe

namespace {

// Within the ring (32768 blocks of 256 bytes) and too many for the writer
// thread to get through in a few milliseconds.
constexpr int kLines = 30000;

std::filesystem::path LogPath() {
  return std::filesystem::temp_directory_path() / "v060_log_flush_test.log";
}

void StartLog(bool flush_log) {
  std::filesystem::remove(LogPath());
  cvars::log_file = LogPath();
  cvars::log_to_stdout = false;
  cvars::flush_log = flush_log;
  xe::InitializeLogging("test");
}

void LogLines(int count) {
  const std::string padding(150, '.');
  for (int i = 0; i < count; ++i) {
    XELOGI("line {} {}", i, padding);
  }
}

// Every line once, in order, and nothing cut.
void CheckLines(int count) {
  std::ifstream file(LogPath());
  std::string line;
  for (int i = 0; i < count; ++i) {
    FLUSH_CHECK(std::getline(file, line));
    if (line.find(" line " + std::to_string(i) + " ") == std::string::npos ||
        line.back() != '.') {
      std::fprintf(stderr, "FAIL: line %d of %d is \"%s\"\n", i, count,
                   line.c_str());
      std::exit(1);
    }
  }
  FLUSH_CHECK(!std::getline(file, line));
}

// What precedes a quick_exit.
void TestFlushLogWritesEveryLine() {
  for (const bool flush_log : {true, false}) {
    StartLog(flush_log);
    LogLines(kLines);
    xe::FlushLog();
    CheckLines(kLines);
    xe::ShutdownLogging();
  }
}

// What the fault handler calls, with no lock and no allocation.
void TestFlushBeforeAbortWritesEveryLine() {
  for (const bool flush_log : {true, false}) {
    StartLog(flush_log);
    LogLines(1000);
    xe::FlushAllLogsBeforeAbort();
    CheckLines(1000);
    xe::ShutdownLogging();
  }
}

#if !defined(_WIN32)
int fault_hook_calls = 0;

// A thread crashes right after logging: the process dies of the signal, with
// everything it logged in the file.
void TestCrashKeepsTheLastLines() {
  for (const bool flush_log : {true, false}) {
    std::fflush(nullptr);
    const pid_t child = fork();
    FLUSH_CHECK(child >= 0);
    if (!child) {
      StartLog(flush_log);
      xe::ExceptionHandler::Install([](xe::Exception*, void*) { return false; },
                                    nullptr);
      LogLines(1000);
      *reinterpret_cast<volatile int*>(uintptr_t(0x10)) = 1;
      std::_Exit(0);
    }
    int status = 0;
    FLUSH_CHECK(waitpid(child, &status, 0) == child);
    FLUSH_CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV);
    CheckLines(1000);
  }
}
#endif

}  // namespace

int main() {
#if !defined(_WIN32)
  // First: a process that forks may not have a writer thread of its own.
  TestCrashKeepsTheLastLines();
#endif
  TestFlushLogWritesEveryLine();
  TestFlushBeforeAbortWritesEveryLine();
  std::filesystem::remove(LogPath());
  std::printf("v060_log_flush_test: PASS\n");
  return 0;
}
