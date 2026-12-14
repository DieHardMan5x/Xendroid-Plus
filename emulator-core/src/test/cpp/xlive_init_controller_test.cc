#include "xenia/kernel/net/xlive_init_controller.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using xe::kernel::net::NormalizeApiAddress;
using xe::kernel::net::XLiveInitController;

void TestAsyncStartAndIdempotency() {
  XLiveInitController controller;
  assert(!controller.IsShutdownRequested());
  assert(!controller.IsCancelled());
  assert(!controller.IsInitInProgress());

  // Stop(false) while idle (before any StartAsync) must not fire on_cancel.
  std::atomic<int> idle_cancels{0};
  controller.Stop(false, [&]() {
    idle_cancels.fetch_add(1, std::memory_order_relaxed);
  });
  assert(idle_cancels.load(std::memory_order_relaxed) == 0);
  assert(!controller.IsCancelled());

  std::mutex mu;
  std::condition_variable cv;
  bool worker_started = false;
  bool allow_finish = false;
  std::atomic<int> run_count{0};

  const auto t0 = std::chrono::steady_clock::now();
  const bool started = controller.StartAsync([&]() {
    run_count.fetch_add(1, std::memory_order_relaxed);
    {
      std::lock_guard<std::mutex> lk(mu);
      worker_started = true;
    }
    cv.notify_all();

    std::unique_lock<std::mutex> lk(mu);
    cv.wait(lk, [&]() { return allow_finish; });
  });
  assert(started);

  {
    std::unique_lock<std::mutex> lk(mu);
    cv.wait(lk, [&]() { return worker_started; });
  }
  assert(controller.IsInitInProgress());

  // Duplicate StartAsync while init is running must return false immediately
  // without blocking on the in-flight worker.
  const auto dup_t0 = std::chrono::steady_clock::now();
  const bool duplicate = controller.StartAsync([&]() {
    run_count.fetch_add(1, std::memory_order_relaxed);
  });
  const auto dup_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - dup_t0)
                          .count();
  assert(!duplicate);
  assert(dup_ms < 50);

  {
    std::lock_guard<std::mutex> lk(mu);
    allow_finish = true;
  }
  cv.notify_all();

  const auto wait_t0 = std::chrono::steady_clock::now();
  while (controller.IsInitInProgress()) {
    const auto waited_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - wait_t0)
            .count();
    assert(waited_ms < 500);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }

  // Stop(false) after the worker finished cleanly (idle again) must also not
  // invoke on_cancel.
  controller.Stop(false, [&]() {
    idle_cancels.fetch_add(1, std::memory_order_relaxed);
  });
  assert(idle_cancels.load(std::memory_order_relaxed) == 0);
  assert(!controller.IsInitInProgress());
  assert(!controller.IsCancelled());
  assert(!controller.IsShutdownRequested());
  assert(run_count.load(std::memory_order_relaxed) == 1);
  (void)t0;
}

void TestIdlePermanentStopSkipsCancelCallback() {
  XLiveInitController controller;
  std::atomic<int> cancel_callbacks{0};
  controller.Stop(true, [&]() {
    cancel_callbacks.fetch_add(1, std::memory_order_relaxed);
  });
  assert(cancel_callbacks.load(std::memory_order_relaxed) == 0);
  assert(controller.IsShutdownRequested());
  assert(!controller.StartAsync([]() {}));
}

void TestTransientStopAllowsReconnectAndPermanentStopBlocksRestart() {
  XLiveInitController controller;

  std::mutex mu;
  std::condition_variable cv;
  bool worker_entered = false;
  std::atomic<int> cancel_callbacks{0};
  std::atomic<int> runs{0};

  // Start worker waiting on controller.IsCancelled() + cv.
  assert(controller.StartAsync([&]() {
    runs.fetch_add(1, std::memory_order_relaxed);
    {
      std::lock_guard<std::mutex> lk(mu);
      worker_entered = true;
    }
    cv.notify_all();

    std::unique_lock<std::mutex> lk(mu);
    cv.wait(lk, [&]() { return controller.IsCancelled(); });
  }));

  {
    std::unique_lock<std::mutex> lk(mu);
    cv.wait(lk, [&]() { return worker_entered; });
  }

  // Transient stop (e.g., SelectNetworkMode(OFFLINE) or ResetTitleState):
  // cancels, joins, and resets transient cancel flag so reconnect succeeds.
  const auto stop_t0 = std::chrono::steady_clock::now();
  controller.Stop(false, [&]() {
    cancel_callbacks.fetch_add(1, std::memory_order_relaxed);
    {
      std::lock_guard<std::mutex> lk(mu);
    }
    cv.notify_all();
  });
  const auto stop_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - stop_t0)
                           .count();
  assert(stop_ms < 500);
  const int cancels_after_transient =
      cancel_callbacks.load(std::memory_order_relaxed);
  assert(cancels_after_transient >= 1);
  assert(!controller.IsCancelled());
  assert(!controller.IsShutdownRequested());

  // Reconnect must now succeed!
  worker_entered = false;
  assert(controller.StartAsync([&]() {
    runs.fetch_add(1, std::memory_order_relaxed);
    {
      std::lock_guard<std::mutex> lk(mu);
      worker_entered = true;
    }
    cv.notify_all();

    std::unique_lock<std::mutex> lk(mu);
    cv.wait(lk, [&]() { return controller.IsCancelled(); });
  }));

  {
    std::unique_lock<std::mutex> lk(mu);
    cv.wait(lk, [&]() { return worker_entered; });
  }

  // Permanent shutdown: cancels, joins, and forbids further StartAsync calls.
  const auto shut_t0 = std::chrono::steady_clock::now();
  controller.Stop(true, [&]() {
    cancel_callbacks.fetch_add(1, std::memory_order_relaxed);
    {
      std::lock_guard<std::mutex> lk(mu);
    }
    cv.notify_all();
  });
  const auto shut_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - shut_t0)
                           .count();
  assert(shut_ms < 500);
  assert(cancel_callbacks.load(std::memory_order_relaxed) >
         cancels_after_transient);
  assert(controller.IsShutdownRequested());
  assert(controller.IsCancelled());
  assert(!controller.StartAsync(
      [&]() { runs.fetch_add(1, std::memory_order_relaxed); }));
  assert(runs.load(std::memory_order_relaxed) == 2);
}

void TestNormalizeApiAddressThreadSafety() {
  constexpr std::string_view kFallback = "192.168.0.1:36000/";
  assert(NormalizeApiAddress("https://xenia-netplay-2a0298c0e3f4.herokuapp.com",
                             kFallback) ==
         "https://xenia-netplay-2a0298c0e3f4.herokuapp.com/");
  assert(NormalizeApiAddress("  https://example.org/api/ , https://other/ ",
                             kFallback) == "https://example.org/api/");
  assert(NormalizeApiAddress("  , https://second/ ", kFallback) == kFallback);
  assert(NormalizeApiAddress("", "http://127.0.0.1:8080") ==
         "http://127.0.0.1:8080/");

  std::vector<std::thread> threads;
  threads.reserve(16);
  for (int t = 0; t < 16; ++t) {
    threads.emplace_back([t, kFallback]() {
      const std::string raw =
          (t % 2 == 0)
              ? " https://host-a.example/sub , https://host-b.example/ "
              : "10.0.0.5:36000";
      const std::string expected =
          (t % 2 == 0) ? "https://host-a.example/sub/" : "10.0.0.5:36000/";
      for (int i = 0; i < 1000; ++i) {
        assert(NormalizeApiAddress(raw, kFallback) == expected);
      }
    });
  }
  for (auto& th : threads) {
    th.join();
  }
}

void TestConcurrentStartAsyncAndStopRace() {
  for (int i = 0; i < 150; ++i) {
    XLiveInitController controller;
    std::mutex mu;
    std::condition_variable cv;
    auto cancel_waiter = [&]() {
      {
        std::lock_guard<std::mutex> lk(mu);
      }
      cv.notify_all();
    };

    std::thread t_start([&]() {
      controller.StartAsync([&]() {
        std::unique_lock<std::mutex> lk(mu);
        cv.wait(lk, [&]() { return controller.IsCancelled(); });
      });
    });
    std::thread t_stop([&]() { controller.Stop(false, cancel_waiter); });
    t_start.join();
    t_stop.join();

    // If t_start won the mutex after t_stop(false) exited idle, stop cleanly.
    controller.Stop(false, cancel_waiter);
    assert(!controller.IsInitInProgress());
    assert(!controller.IsCancelled());
  }

  // Concurrent StartAsync vs permanent Stop(true).
  {
    XLiveInitController controller;
    std::mutex mu;
    std::condition_variable cv;
    auto cancel_waiter = [&]() {
      {
        std::lock_guard<std::mutex> lk(mu);
      }
      cv.notify_all();
    };

    std::thread t_start([&]() {
      controller.StartAsync([&]() {
        std::unique_lock<std::mutex> lk(mu);
        cv.wait(lk, [&]() { return controller.IsCancelled(); });
      });
    });
    std::thread t_stop([&]() { controller.Stop(true, cancel_waiter); });
    t_start.join();
    t_stop.join();
    assert(controller.IsShutdownRequested());
    assert(!controller.IsInitInProgress());
  }
}

}  // namespace

int main() {
  TestAsyncStartAndIdempotency();
  TestTransientStopAllowsReconnectAndPermanentStopBlocksRestart();
  TestIdlePermanentStopSkipsCancelCallback();
  TestConcurrentStartAsyncAndStopRace();
  TestNormalizeApiAddressThreadSafety();
  std::puts("xlive_init_controller_test: PASS");
  return 0;
}
