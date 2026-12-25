// Runs the production guest_scheduler.cc: its dispatch threads, its fibers and
// its watchdog, with C++ lambdas as the guest code. Only the objects around the
// scheduler are stand-ins (stubs_guest_scheduler/).
//
// The rules checked here come from issues #187, #245 and #272: a fiber inside a
// host call must resume on the host thread it blocked on, as the compiler keeps
// the thread pointer in a register across the call, and yet a change of its
// affinity meanwhile must not leave it behind a thread of the old CPU that
// never gives it up.

#include "guest_scheduler_stubs.h"
#include "xenia/base/clock.h"
#include "xenia/base/logging.h"
#include "xenia/kernel/guest_scheduler.h"
#include "xenia/kernel/kernel_flags.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <thread>

using namespace std::chrono_literals;
using xe::kernel::GuestScheduler;
using xe::kernel::KernelState;
using xe::kernel::XEventCooperativeState;
using xe::kernel::XObject;
using xe::kernel::XThread;

// kernel_flags.cc.
DEFINE_bool(guest_scheduler, true, "", "Kernel");
DEFINE_uint32(guest_scheduler_quantum_us, 1000, "", "Kernel");

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "guest_scheduler_fiber_test FAILED: %s\n", what);
    ++g_failures;
  }
}

std::mutex g_log_mutex;
std::vector<std::string> g_log;

size_t CountLogLines(const char* text) {
  std::lock_guard<std::mutex> lock(g_log_mutex);
  return std::count_if(g_log.begin(), g_log.end(), [&](const std::string& s) {
    return s.find(text) != std::string::npos;
  });
}

void ClearLog() {
  std::lock_guard<std::mutex> lock(g_log_mutex);
  g_log.clear();
}

uint64_t SteadyNs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}

}  // namespace

// The parts of xenia-base the scheduler links against, on the C++ library.

namespace xe {

void FatalError(std::string_view message) {
  std::fprintf(stderr, "FatalError: %.*s\n", int(message.size()),
               message.data());
  std::abort();
}

namespace logging {
uint32_t GetFrameNumber() { return 1; }
void TestLogLine(char level, std::string line) {
  std::lock_guard<std::mutex> lock(g_log_mutex);
  g_log.push_back(std::string(1, level) + "> " + line);
}
}  // namespace logging

uint64_t Clock::host_tick_frequency_platform() { return 1'000'000'000; }
uint64_t Clock::host_tick_count_platform() { return SteadyNs(); }
#if XE_CLOCK_RAW_AVAILABLE
uint64_t Clock::host_tick_count_raw() { return SteadyNs(); }
#endif
uint64_t Clock::QueryHostUptimeMillis() { return SteadyNs() / 1'000'000; }
int32_t Clock::GuestTimeHoldCount() { return 0; }

namespace threading {
namespace {

class Waitable {
 public:
  virtual ~Waitable() = default;

  WaitResult WaitFor(std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(mutex_);
    auto signaled = [this]() { return signaled_; };
    if (timeout == std::chrono::milliseconds::max()) {
      cv_.wait(lock, signaled);
    } else if (!cv_.wait_for(lock, timeout, signaled)) {
      return WaitResult::kTimeout;
    }
    if (auto_reset_) {
      signaled_ = false;
    }
    return WaitResult::kSuccess;
  }

  void Signal() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      signaled_ = true;
    }
    cv_.notify_all();
  }

 protected:
  explicit Waitable(bool auto_reset) : auto_reset_(auto_reset) {}

  std::mutex mutex_;
  std::condition_variable cv_;
  const bool auto_reset_;
  bool signaled_ = false;
};

class TestEvent final : public Event, public Waitable {
 public:
  TestEvent() : Waitable(true) {}
  void* native_handle() const override { return nullptr; }
  void Set() override { Signal(); }
  void Reset() override {
    std::lock_guard<std::mutex> lock(mutex_);
    signaled_ = false;
  }
  void Pulse() override { std::abort(); }
  EventInfo Query() override { std::abort(); }
#if XE_PLATFORM_WIN32
  void SetBoostPriority() override { Set(); }
#endif
};

std::atomic<uint32_t> g_next_system_id{1};
thread_local uint32_t t_system_id = 0;

class TestThread final : public Thread, public Waitable {
 public:
  explicit TestThread(std::function<void()> routine) : Waitable(false) {
    thread_ = std::thread([this, routine = std::move(routine)]() {
      routine();
      Signal();
    });
  }
  ~TestThread() override { thread_.join(); }

  void* native_handle() const override { return nullptr; }
  uint32_t system_id() const override { return 0; }
  int32_t priority() override { return 0; }
  void set_priority(int32_t) override {}
  uint64_t affinity_mask() override { return 0; }
  void set_affinity_mask(uint64_t) override {}
  void QueueUserCallback(std::function<void()>) override { std::abort(); }
  bool Resume(uint32_t*) override { return false; }
  bool Suspend(uint32_t*) override { return false; }
  void Terminate(int) override { std::abort(); }

 private:
  std::thread thread_;
};

}  // namespace

std::unique_ptr<Event> Event::CreateAutoResetEvent(bool initial_state) {
  auto event = std::make_unique<TestEvent>();
  if (initial_state) {
    event->Set();
  }
  return event;
}

std::unique_ptr<Thread> Thread::Create(CreationParameters,
                                       std::function<void()> start_routine) {
  return std::make_unique<TestThread>(std::move(start_routine));
}

WaitResult Wait(WaitHandle* wait_handle, bool,
                std::chrono::milliseconds timeout) {
  return dynamic_cast<Waitable*>(wait_handle)->WaitFor(timeout);
}

XE_NOINLINE uint32_t current_thread_system_id() {
  if (!t_system_id) {
    t_system_id = g_next_system_id.fetch_add(1);
  }
  return t_system_id;
}

void MaybeYield() { std::this_thread::yield(); }
void Sleep(std::chrono::microseconds duration) {
  std::this_thread::sleep_for(duration);
}
void NanoSleep(int64_t ns) {
  std::this_thread::sleep_for(std::chrono::nanoseconds(ns));
}
void PreciseSleep(std::chrono::nanoseconds duration) {
  std::this_thread::sleep_for(duration);
}

}  // namespace threading

namespace cpu::backend {
void (*preempt_yield_handler)(void* raw_context) = nullptr;
bool (*spin_backoff_yield_handler)(void* raw_context) = nullptr;
}  // namespace cpu::backend

namespace kernel {

namespace {
thread_local XThread* t_current_thread = nullptr;
}  // namespace

XThread* XThread::GetCurrentThread() { return t_current_thread; }
XThread* XThread::GetCurrentFiberThread() { return t_current_thread; }
void XThread::SetCurrentThread(XThread* thread) { t_current_thread = thread; }

XThread::XThread(KernelState* kernel_state, uint32_t thread_id,
                 std::string name, int32_t priority, uint8_t guest_cpu,
                 std::function<void()> entry)
    : XObject(Type::Thread),
      kernel_state_(kernel_state),
      thread_id_(thread_id),
      name_(std::move(name)),
      priority_(priority),
      base_priority_(priority) {
  kthread_.current_cpu = guest_cpu;
  thread_state_.context()->kpcr = &kpcr_;
  xe::threading::Fiber::CreationParameters params;
  params.stack_size = 256 * 1024;
  // The end of XThread::Exit for a fiber.
  fiber_ = xe::threading::Fiber::Create(
      params, [this, entry = std::move(entry)]() {
        entry();
        kthread_.thread_state = KTHREAD_STATE_TERMINATED;
        kernel_state_->guest_scheduler()->NotifyThreadExited(this);
        kernel_state_->guest_scheduler()->YieldToScheduler();
      });
}

void XThread::SetActiveCpu(uint8_t guest_cpu) {
  const uint8_t previous_cpu = kthread_.current_cpu.exchange(guest_cpu);
  if (guest_cpu != previous_cpu) {
    kernel_state_->guest_scheduler()->MigrateForAffinity(this);
  }
}

void XThread::PushHostCpuPin() {
  kernel_state_->guest_scheduler()->PushHostCpuPin(this);
}
void XThread::PopHostCpuPin() {
  kernel_state_->guest_scheduler()->PopHostCpuPin(this);
}

void XObject::AbandonCooperativeWait(XThread* thread) {
  thread->set_cooperative_wait_object(nullptr);
  thread->clear_cooperative_wait_shape();
}

}  // namespace kernel
}  // namespace xe

namespace {

// What the JIT emits at every backward branch and call: test the byte, and on
// the cold path clear it and enter the scheduler.
XE_NOINLINE void Safepoint() {
  auto* context = XThread::GetCurrentThread()->thread_state()->context();
  if (context->preempt_requested.load(std::memory_order_relaxed)) {
    context->preempt_requested = 0;
    xe::cpu::backend::preempt_yield_handler(context);
  }
}

XE_NOINLINE uint32_t HostThread() {
  return xe::threading::current_thread_system_id();
}

// An event as XEvent implements it for fibers: the production state machine, a
// queue of waiters and the epoch the scheduler gates on, waited on by the loop
// of CooperativeWait in xobject.cc.
class GuestEvent : public XObject {
 public:
  GuestEvent(GuestScheduler* scheduler, bool manual_reset)
      : XObject(Type::Event), scheduler_(scheduler) {
    state_.ResetTo(manual_reset, false);
  }

  bool wake_single_waiter_on_signal() const override {
    return !state_.manual_reset;
  }
  XThread* CooperativePreferredWaiter() const override {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_.manual_reset || waiters_.empty() ? nullptr : waiters_.front();
  }

  void Set() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      state_.OnSet(state_.manual_reset ? 0 : waiters_.size());
    }
    Wake();
  }

  // False on a timeout.
  bool Wait(uint64_t timeout_ms = 0) {
    XThread* self = XThread::GetCurrentFiberThread();
    const uint64_t deadline =
        timeout_ms ? xe::Clock::QueryHostUptimeMillis() + timeout_ms : 0;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      waiters_.push_back(self);
    }
    self->set_cooperative_wait_object(this);
    self->set_cooperative_wait_shape(XThread::CooperativeWaitKind::kSingle,
                                     nullptr, 0);
    bool acquired = false;
    while (true) {
      const uint32_t epoch = cooperative_signal_epoch();
      if (TryAcquire(self)) {
        acquired = true;
        break;
      }
      if (deadline && xe::Clock::QueryHostUptimeMillis() >= deadline) {
        break;
      }
      scheduler_->BlockCurrentThread(deadline, epoch, false);
    }
    self->clear_cooperative_wait_shape();
    self->set_cooperative_wait_object(nullptr);
    bool wake_next = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      waiters_.erase(std::find(waiters_.begin(), waiters_.end(), self));
      if (!state_.manual_reset) {
        wake_next =
            state_.OnCooperativeWaitEnd(waiters_.size()).wake_next_waiter;
      }
    }
    if (wake_next) {
      Wake();
    }
    return acquired;
  }

 private:
  bool TryAcquire(XThread* self) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!state_.manual_reset && waiters_.front() != self) {
      return false;
    }
    return state_
               .TryCooperativePollLocked(/*scheduler_enabled=*/true,
                                         /*host_waiter_count=*/0,
                                         waiters_.size(),
                                         /*caller_in_waiters=*/true)
               .outcome ==
           XEventCooperativeState::CooperativePollOutcome::kAcquired;
  }

  void Wake() {
    cooperative_signal_epoch_.fetch_add(1);
    scheduler_->WakeForSignal(this);
  }

  GuestScheduler* scheduler_;
  mutable std::mutex mutex_;
  std::deque<XThread*> waiters_;
  XEventCooperativeState state_;
};

// A scheduler and the threads running on it.
class World {
 public:
  World() : scheduler_(&kernel_state_) {
    kernel_state_.set_guest_scheduler(&scheduler_);
    scheduler_.EnsureStarted();
  }
  ~World() {
    stop = true;
    scheduler_.Shutdown();
  }

  GuestScheduler& scheduler() { return scheduler_; }

  XThread* Start(const char* name, int priority, int guest_cpu,
                 std::function<void()> entry) {
    threads_.push_back(std::make_unique<XThread>(
        &kernel_state_, uint32_t(threads_.size() + 1), name, priority,
        uint8_t(guest_cpu), std::move(entry)));
    scheduler_.MarkReady(threads_.back().get());
    return threads_.back().get();
  }

  // A thread that waits for something another one produces by polling memory,
  // as the main thread of Metal Gear Rising does. Counts its turns.
  XThread* StartSpinner(int priority, int guest_cpu) {
    return Start("Spinner", priority, guest_cpu, [this]() {
      while (!stop) {
        spins.fetch_add(1, std::memory_order_relaxed);
        Safepoint();
      }
    });
  }

  // Lives until the threads that wait on it are gone.
  GuestEvent& NewEvent() {
    events_.push_back(std::make_unique<GuestEvent>(&scheduler_, false));
    return *events_.back();
  }

  // Guest code that loops until the thread is on another CPU.
  void RunUntilMovedFrom(uint32_t host_thread) {
    while (!stop && HostThread() == host_thread) {
      Safepoint();
    }
  }

  bool WaitUntil(const std::function<bool()>& condition,
                 std::chrono::milliseconds timeout = 2000ms) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!condition()) {
      if (std::chrono::steady_clock::now() >= deadline) {
        return false;
      }
      std::this_thread::sleep_for(1ms);
    }
    return true;
  }

  bool IsParked(XThread* thread) {
    return thread->guest_object<xe::kernel::X_KTHREAD>()->thread_state ==
           xe::kernel::KTHREAD_STATE_WAITING;
  }

  std::atomic<bool> stop{false};
  std::atomic<uint64_t> spins{0};

 private:
  KernelState kernel_state_;
  GuestScheduler scheduler_;
  std::vector<std::unique_ptr<GuestEvent>> events_;
  std::vector<std::unique_ptr<XThread>> threads_;
};

// A worker asleep on the CPU where the main thread later spins, moved to an
// idle CPU meanwhile. |move_when_ready| moves it once it is awake, but still
// waiting for its turn.
void TestAffinityChangedDuringWait(int spinner_priority, bool move_when_ready) {
  World world;
  GuestEvent& event = world.NewEvent();
  std::atomic<uint32_t> host_before{0}, host_after{0}, host_moved{0};
  std::atomic<bool> bystander_ran{false};
  XThread* worker = world.Start("Worker", 11, 0, [&]() {
    host_before = HostThread();
    event.Wait();
    // Still in the kernel, on the register that holds the thread pointer.
    host_after = HostThread();
    world.RunUntilMovedFrom(host_before);
    host_moved = HostThread();
  });
  Check(world.WaitUntil([&]() { return world.IsParked(worker); }),
        "worker falls asleep");
  world.StartSpinner(spinner_priority, 0);
  Check(world.WaitUntil([&]() { return world.spins > 1000; }), "spinner runs");
  // Behind the spinner by its priority, which is where it has to stay.
  world.Start("Bystander", 8, 0, [&]() { bystander_ran = true; });
  std::this_thread::sleep_for(20ms);
  if (move_when_ready) {
    event.Set();
    std::this_thread::sleep_for(5ms);
    Check(!host_after, "a lower priority thread waits for its turn");
    worker->SetActiveCpu(5);
  } else {
    worker->SetActiveCpu(5);
    event.Set();
  }
  Check(world.WaitUntil([&]() { return host_after != 0; }),
        "a worker moved to an idle CPU does not wait for the spinner");
  Check(world.WaitUntil([&]() { return host_moved != 0; }),
        "worker reaches its new CPU");
  if (host_after) {
    Check(host_after == host_before,
          "the wait returns on the host thread it was entered on");
  }
  Check(worker->quantum_ends() == 0, "moving does not end the slice");
  const uint64_t spins = world.spins;
  Check(world.WaitUntil([&]() { return world.spins > spins + 1000; }),
        "spinner keeps running");
  Check(!bystander_ran || spinner_priority >= 18,
        "nobody else overtakes the spinner");
}

// A host call that waits more than once, as KernelState::RunBlockingIo does.
void TestAffinityChangedDuringHostCall() {
  World world;
  GuestEvent& event = world.NewEvent();
  std::atomic<uint32_t> host_before{0}, host_after{0}, host_moved{0};
  std::atomic<int> waits{0};
  XThread* worker = world.Start("Worker", 11, 0, [&]() {
    {
      XThread::ScopedHostCpuPin pin(XThread::GetCurrentThread());
      host_before = HostThread();
      event.Wait();
      ++waits;
      event.Wait();
      ++waits;
      host_after = HostThread();
    }
    world.RunUntilMovedFrom(host_before);
    host_moved = HostThread();
  });
  Check(world.WaitUntil([&]() { return world.IsParked(worker); }),
        "worker falls asleep");
  world.StartSpinner(13, 0);
  Check(world.WaitUntil([&]() { return world.spins > 1000; }), "spinner runs");
  worker->SetActiveCpu(5);
  event.Set();
  Check(world.WaitUntil([&]() { return waits == 1; }), "first wait returns");
  Check(world.WaitUntil([&]() { return world.IsParked(worker); }),
        "worker falls asleep again");
  event.Set();
  Check(world.WaitUntil([&]() { return host_moved != 0; }),
        "worker reaches its new CPU");
  Check(host_after == host_before, "but not before the host call returns");
}

// Moved away and back while asleep: nothing to evacuate, so the priority order
// of its CPU holds.
void TestAffinityRestoredDuringWait() {
  World world;
  GuestEvent& event = world.NewEvent();
  std::atomic<bool> ran{false};
  XThread* worker = world.Start("Worker", 11, 0, [&]() {
    event.Wait();
    ran = true;
  });
  Check(world.WaitUntil([&]() { return world.IsParked(worker); }),
        "worker falls asleep");
  world.StartSpinner(13, 0);
  Check(world.WaitUntil([&]() { return world.spins > 1000; }), "spinner runs");
  worker->SetActiveCpu(5);
  worker->SetActiveCpu(0);
  event.Set();
  std::this_thread::sleep_for(50ms);
  Check(!ran, "a thread back on its CPU does not jump the queue");
  world.stop = true;
  Check(world.WaitUntil([&]() { return ran.load(); }),
        "and runs when the CPU is free");
}

// A running thread moves itself, and a thread of higher priority takes the CPU
// before its next safepoint.
void TestAffinityChangedWhileRunning() {
  World world;
  GuestEvent& go = world.NewEvent();
  std::atomic<uint32_t> host_before{0}, host_moved{0};
  XThread* spinner = world.Start("Spinner", 13, 0, [&]() {
    go.Wait();
    while (!world.stop) {
      ++world.spins;
      Safepoint();
    }
  });
  Check(world.WaitUntil([&]() { return world.IsParked(spinner); }),
        "spinner falls asleep");
  world.Start("Worker", 11, 0, [&]() {
    host_before = HostThread();
    XThread::GetCurrentThread()->SetActiveCpu(5);
    go.Set();
    world.RunUntilMovedFrom(host_before);
    host_moved = HostThread();
  });
  Check(world.WaitUntil([&]() { return world.spins > 1000; }), "spinner runs");
  Check(world.WaitUntil([&]() { return host_moved != 0; }),
        "a thread that moved itself is not left behind the spinner");
}

// A host spin loop on what a thread of the old CPU has yet to do. Going first
// because it is leaving would keep that thread from ever doing it.
void TestSpinYieldAfterMove() {
  World world;
  std::atomic<bool> spinning{false};
  std::atomic<bool> released{false};
  std::atomic<bool> finished{false};
  world.Start("Waiter", 13, 0, [&]() {
    XThread::GetCurrentThread()->SetActiveCpu(5);
    while (!released && !world.stop) {
      spinning = true;
      GuestScheduler::SpinYield();
    }
    finished = released.load();
  });
  Check(world.WaitUntil([&]() { return spinning.load(); }), "waiter spins");
  world.Start("Holder", 8, 0, [&]() { released = true; });
  Check(world.WaitUntil([&]() { return finished.load(); }),
        "a spinning thread lets the one it waits for run");
}

// Pause() must not return with a thread halfway through a kernel call, which a
// save state cannot hold, not even one whose CPU changes as it is called.
void TestPauseWaitsForMovedThread() {
  for (int round = 0; round < 20; ++round) {
    World world;
    std::atomic<bool> inside{false};
    std::atomic<bool> leave{false};
    XThread* worker = world.Start("Worker", 11, 0, [&]() {
      {
        // A guest callback called by the kernel, preempted at its safepoints.
        XThread::ScopedUncheckpointableYield nested(
            XThread::GetCurrentThread());
        inside = true;
        while (!leave && !world.stop) {
          Safepoint();
        }
      }
      while (!world.stop) {
        Safepoint();
      }
    });
    Check(world.WaitUntil([&]() { return inside.load(); }), "callback runs");
    std::thread mover([&]() {
      const uint64_t start = SteadyNs();
      for (uint64_t i = 1; i <= 100; ++i) {
        worker->SetActiveCpu(uint8_t(i % 6));
        while (SteadyNs() - start < i * 200'000) {
          std::this_thread::yield();
        }
      }
      leave = true;
    });
    world.scheduler().Pause();
    Check(worker->IsCheckpointable(), "the paused thread is out of the call");
    world.scheduler().Resume();
    mover.join();
  }
}

// Threads of all priorities that signal each other and change CPUs at random.
// Every signal must be consumed, and every wait return where it was entered.
void TestStress() {
  constexpr int kThreads = 24;
  World world;
  std::vector<GuestEvent*> events;
  std::vector<XThread*> threads;
  std::atomic<uint64_t> waits{0}, moved_in_wait{0};
  std::atomic<int> finished{0};
  for (int i = 0; i < kThreads; ++i) {
    events.push_back(&world.NewEvent());
  }
  // Pairs that hand a token back and forth, so a lost wake stops one.
  for (int i = 0; i < kThreads; ++i) {
    threads.push_back(world.Start("Stress", 8 + i % 12, i % 6, [&, i]() {
      std::minstd_rand random(uint32_t(i + 1));
      const int peer = i ^ 1;
      if (i & 1) {
        events[peer]->Set();
      }
      for (int n = 0; n < 400; ++n) {
        const uint32_t host = HostThread();
        events[i]->Wait();
        if (HostThread() != host) {
          ++moved_in_wait;
        }
        ++waits;
        for (uint32_t work = random() % 200; work; --work) {
          Safepoint();
        }
        if (random() % 4 == 0) {
          XThread::GetCurrentThread()->SetActiveCpu(uint8_t(random() % 6));
        }
        events[peer]->Set();
      }
      ++finished;
    }));
  }
  std::minstd_rand random(99);
  Check(world.WaitUntil(
            [&]() {
              threads[random() % kThreads]->SetActiveCpu(uint8_t(random() % 6));
              return finished == kThreads;
            },
            20000ms),
        "every thread of the stress test finishes");
  Check(moved_in_wait == 0, "no wait returns on another host thread");
  Check(waits == uint64_t(kThreads) * 400, "every signal is consumed");
}

// One signal wakes one waiter of an auto-reset event. The others stay asleep,
// which the missed wake report must not count as wakes they lost.
void TestNoFalseLostWakeReport() {
  ClearLog();
  World world;
  GuestEvent& event = world.NewEvent();
  std::atomic<uint64_t> consumed{0};
  for (int i = 0; i < 6; ++i) {
    world.Start("Pool", 10, i, [&]() {
      while (!world.stop) {
        if (event.Wait(5000)) {
          ++consumed;
        }
      }
    });
  }
  uint64_t signaled = 0;
  const auto end = std::chrono::steady_clock::now() + 5500ms;
  uint64_t slow = 0;
  while (std::chrono::steady_clock::now() < end) {
    event.Set();
    ++signaled;
    const auto sent = std::chrono::steady_clock::now();
    while (consumed < signaled) {
      if (std::chrono::steady_clock::now() - sent > 40ms) {
        ++slow;
        break;
      }
      std::this_thread::yield();
    }
    std::this_thread::sleep_for(500us);
  }
  Check(world.WaitUntil([&]() { return consumed == signaled; }),
        "every signal wakes a pool thread");
  Check(slow <= 2, "and wakes it at once");
  Check(CountLogLines("wakes are being lost") == 0,
        "no lost wake is reported when none is lost");
}

}  // namespace

int main(int argc, char** argv) {
  struct {
    const char* name;
    std::function<void()> run;
  } const tests[] = {
      {"wait-move", []() { TestAffinityChangedDuringWait(13, false); }},
      {"wait-ready-move", []() { TestAffinityChangedDuringWait(13, true); }},
      // No thread outranks this spinner.
      {"wait-move-31", []() { TestAffinityChangedDuringWait(31, false); }},
      {"host-call", TestAffinityChangedDuringHostCall},
      {"wait-restore", TestAffinityRestoredDuringWait},
      {"running-move", TestAffinityChangedWhileRunning},
      {"spin-yield", TestSpinYieldAfterMove},
      {"pause", TestPauseWaitsForMovedThread},
      {"stress", TestStress},
      {"lost-wakes", TestNoFalseLostWakeReport},
  };
  for (const auto& test : tests) {
    if (argc > 1 && std::strcmp(argv[1], test.name) != 0) {
      continue;
    }
    const int failures = g_failures;
    const uint64_t start = SteadyNs();
    test.run();
    std::printf("%-16s %s (%d ms)\n", test.name,
                g_failures == failures ? "ok" : "FAILED",
                int((SteadyNs() - start) / 1'000'000));
    std::fflush(stdout);
  }
  if (g_failures) {
    return 1;
  }
  std::printf("guest_scheduler_fiber_test passed\n");
  return 0;
}
