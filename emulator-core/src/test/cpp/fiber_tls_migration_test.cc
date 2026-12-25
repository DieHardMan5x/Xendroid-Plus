// What a fiber needs to survive a change of host thread (#187), other than the
// scheduler's part, which guest_scheduler_fiber_test runs:
// 1. The choice of its dispatch CPU.
// 2. Multi-threaded stress test on xe::xe_global_mutex /
//    xe::global_critical_region (lock, try_lock, recursive lock, unlock,
//    is_held_by_current_thread) clean under ThreadSanitizer.
// 3. Source-contract checks for XE_NOINLINE on TLS getters and the fast Linux
//    mutex methods: a compiler that inlines one keeps the thread pointer of the
//    previous host thread, which no test here can see.

#define XENIA_KERNEL_GUEST_SCHEDULER_PURE_LOGIC_ONLY 1
#include "xenia/base/mutex.h"
#include "xenia/kernel/guest_scheduler.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool ok, const char* msg) {
  if (!ok) {
    std::fprintf(stderr, "fiber_tls_migration_test FAILED: %s\n", msg);
    ++g_failures;
  }
}

void TestCpuSelection() {
  using xe::kernel::MustEvacuateCpu;
  using xe::kernel::SelectPinnedTargetCpu;
  using xe::kernel::ShouldDeferCpuMigration;
  Check(!ShouldDeferCpuMigration(0) && ShouldDeferCpuMigration(1) &&
            ShouldDeferCpuMigration(2),
        "any pin defers a migration");
  Check(SelectPinnedTargetCpu(0, 1, 4) == 4,
        "an unpinned fiber goes to the CPU its affinity names");
  Check(SelectPinnedTargetCpu(1, 1, 4) == 1 &&
            SelectPinnedTargetCpu(2, 0, 5) == 0,
        "a pinned one stays on its CPU");
  Check(SelectPinnedTargetCpu(1, -1, 3) == 3,
        "but not before it has one");
  Check(MustEvacuateCpu(1, 0, 5) && MustEvacuateCpu(2, 5, 0),
        "a pinned fiber leaves a CPU that is not its own as soon as it can");
  Check(!MustEvacuateCpu(1, 3, 3), "but not its own");
  Check(!MustEvacuateCpu(0, 0, 5) && !MustEvacuateCpu(1, -1, 5),
        "one that is not pinned moves at once");
}

void TestGlobalMutexMultiThreadTsan() {
  xe::xe_global_mutex mtx;
  Check(!mtx.is_held_by_current_thread(),
        "unlocked xe_global_mutex is not held by current thread");

  // Verify basic recursive lock / try_lock / is_held_by_current_thread and
  // cross-thread contention on try_lock().
  mtx.lock();
  Check(mtx.is_held_by_current_thread(),
        "locked xe_global_mutex is held by current thread");
  Check(mtx.try_lock(), "recursive try_lock succeeds on owner thread");
  {
    std::atomic<bool> other_try_ok{true};
    std::atomic<bool> other_held{true};
    std::thread probe([&]() {
      other_held.store(mtx.is_held_by_current_thread());
      other_try_ok.store(mtx.try_lock());
      if (other_try_ok.load()) {
        mtx.unlock();
      }
    });
    probe.join();
    Check(!other_held.load(),
          "is_held_by_current_thread is false on non-owner thread");
    Check(!other_try_ok.load(),
          "try_lock fails on non-owner thread while locked");
  }
  mtx.unlock();
  Check(mtx.is_held_by_current_thread(),
        "still held after popping inner recursive lock");
  mtx.unlock();
  Check(!mtx.is_held_by_current_thread(),
        "released after popping outer recursive lock");

  // Multi-thread TSan stress test (both dedicated mtx and
  // global_critical_region::mutex()).
  constexpr int kThreads = 8;
  constexpr int kIters = 4000;
  uint64_t counter_a = 0;
  uint64_t counter_b = 0;
  std::atomic<int> mismatch_count{0};

  std::vector<std::thread> workers;
  workers.reserve(kThreads);
  for (int t = 0; t < kThreads; ++t) {
    workers.emplace_back([&, t]() {
      for (int i = 0; i < kIters; ++i) {
        if ((i & 3) == 0 && mtx.try_lock()) {
          Check(mtx.is_held_by_current_thread(),
                "try_lock owner check in stress loop");
          mtx.lock();  // recursive
          if (counter_a != counter_b) {
            mismatch_count.fetch_add(1, std::memory_order_relaxed);
          }
          counter_a += 1;
          counter_b += 1;
          mtx.unlock();
          mtx.unlock();
        } else {
          mtx.lock();
          if ((i & 1) == (t & 1)) {
            mtx.lock();  // recursive depth 2
            ++counter_a;
            ++counter_b;
            mtx.unlock();
          } else {
            ++counter_a;
            ++counter_b;
          }
          mtx.unlock();
        }
      }
    });
  }
  for (auto& w : workers) {
    w.join();
  }
  Check(mismatch_count.load() == 0,
        "xe_global_mutex preserved mutual exclusion under contention");
  Check(counter_a == uint64_t(kThreads) * uint64_t(kIters) &&
            counter_b == counter_a,
        "xe_global_mutex stress counter totals match");

  // Exercise xe::global_critical_region::Acquire() and
  // is_held_by_current_thread() across multiple threads.
  uint64_t gcr_counter = 0;
  std::vector<std::thread> gcr_workers;
  for (int t = 0; t < 4; ++t) {
    gcr_workers.emplace_back([&]() {
      for (int i = 0; i < 2000; ++i) {
        auto lock = xe::global_critical_region::Acquire();
        if (!xe::global_critical_region::is_held_by_current_thread()) {
          mismatch_count.fetch_add(1, std::memory_order_relaxed);
        }
        ++gcr_counter;
      }
    });
  }
  for (auto& w : gcr_workers) {
    w.join();
  }
  Check(mismatch_count.load() == 0 && gcr_counter == 8000,
        "global_critical_region multi-thread Acquire/is_held check");
}

std::string ReadFileText(const std::string& path) {
  std::ifstream ifs(path, std::ios::binary);
  Check(ifs.is_open(), "open source file for contract test");
  if (!ifs.is_open()) {
    return {};
  }
  std::ostringstream oss;
  oss << ifs.rdbuf();
  std::string out = oss.str();
  out.erase(std::remove(out.begin(), out.end(), '\r'), out.end());
  return out;
}

void TestSourceContracts(const std::string& cpp_root) {
  const std::string xenia_src = cpp_root + "/xenia/src/xenia";

  const std::string mutex_h = ReadFileText(xenia_src + "/base/mutex.h");
  Check(mutex_h.find("XE_NOINLINE void lock_slow();") != std::string::npos,
        "mutex.h marks lock_slow XE_NOINLINE");
  Check(mutex_h.find("XE_NOINLINE void lock();") != std::string::npos,
        "mutex.h marks lock XE_NOINLINE");
  Check(mutex_h.find("XE_NOINLINE bool try_lock();") != std::string::npos,
        "mutex.h marks try_lock XE_NOINLINE");
  Check(mutex_h.find("XE_NOINLINE bool is_held_by_current_thread() const;") !=
            std::string::npos,
        "mutex.h marks is_held_by_current_thread XE_NOINLINE");

  const std::string mutex_cc = ReadFileText(xenia_src + "/base/mutex.cc");
  Check(mutex_cc.find("XE_NOINLINE pid_t gettid()") != std::string::npos,
        "mutex.cc marks gettid XE_NOINLINE");

  const std::string xthread_h = ReadFileText(xenia_src + "/kernel/xthread.h");
  Check(xthread_h.find("XE_NOINLINE static XThread* GetCurrentThread();") !=
            std::string::npos,
        "xthread.h marks GetCurrentThread XE_NOINLINE");
  Check(
      xthread_h.find("XE_NOINLINE static XThread* GetCurrentFiberThread();") !=
          std::string::npos,
      "xthread.h marks GetCurrentFiberThread XE_NOINLINE");

  const std::string thread_state_h =
      ReadFileText(xenia_src + "/cpu/thread_state.h");
  Check(thread_state_h.find("XE_NOINLINE static ThreadState* Get();") !=
            std::string::npos,
        "thread_state.h marks ThreadState::Get XE_NOINLINE");

  const std::string gs_h =
      ReadFileText(xenia_src + "/kernel/guest_scheduler.h");
  Check(gs_h.find(
            "XE_NOINLINE static bool CurrentThreadIsBlockingCallWorker();") !=
            std::string::npos,
        "guest_scheduler.h marks CurrentThreadIsBlockingCallWorker XE_NOINLINE");

  const std::string gs_cc =
      ReadFileText(xenia_src + "/kernel/guest_scheduler.cc");
  Check(gs_cc.find("XE_NOINLINE int CurrentDispatchCpu()") != std::string::npos,
        "guest_scheduler.cc reads t_current_cpu via XE_NOINLINE helper");

  const std::string ks_cc = ReadFileText(xenia_src + "/kernel/kernel_state.cc");
  Check(ks_cc.find("XThread::ScopedHostCpuPin cpu_pin(") != std::string::npos,
        "kernel_state.cc pins RunBlockingIo with ScopedHostCpuPin");
}

}  // namespace

int main(int argc, char** argv) {
  TestCpuSelection();
  TestGlobalMutexMultiThreadTsan();
  if (argc >= 2 && argv[1] && argv[1][0] != '\0') {
    TestSourceContracts(argv[1]);
  }
  if (g_failures == 0) {
    std::printf("fiber_tls_migration_test: ALL PASSED\n");
  }
  return g_failures == 0 ? 0 : 1;
}
