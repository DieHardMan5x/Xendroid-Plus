// What guest_scheduler.cc uses of the rest of the emulator, for
// guest_scheduler_fiber_test.cc to run the production scheduler on this
// machine. The scheduler, its fibers, the global mutex and the event state
// machine are the production ones. The headers next to this one stand in for
// those of the same path and include it.
#ifndef GUEST_SCHEDULER_STUBS_H_
#define GUEST_SCHEDULER_STUBS_H_

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "xenia/base/platform.h"
#include "xenia/base/threading.h"

namespace xe {
namespace cpu {

struct StackFrame {
  enum class Type { kHost, kGuest };
  Type type = Type::kHost;
  uint64_t host_pc = 0;
  uint32_t guest_pc = 0;
  struct {
    char name[256];
  } host_symbol = {};
};

class StackWalker {
 public:
  size_t CaptureStackTrace(uint64_t*, size_t, size_t, uint64_t*) { return 0; }
  bool ResolveStack(uint64_t*, StackFrame*, size_t) { return false; }
};

namespace backend {

extern void (*preempt_yield_handler)(void* raw_context);
extern bool (*spin_backoff_yield_handler)(void* raw_context);

class CodeCache {
 public:
  uint32_t active_emitters() const { return 0; }
  uint64_t compilation_epoch() const { return 0; }
};

class Backend {
 public:
  CodeCache* code_cache() { return &code_cache_; }

 private:
  CodeCache code_cache_;
};

}  // namespace backend

class Processor {
 public:
  StackWalker* stack_walker() { return nullptr; }
  backend::Backend* backend() { return &backend_; }

 private:
  backend::Backend backend_;
};

namespace ppc {

struct PPCContext {
  uint64_t r[32] = {};
  uint64_t lr = 0;
  // Written by other threads while the guest code polls it, like the byte the
  // JIT tests at each safepoint.
  std::atomic<uint8_t> preempt_requested{0};
  uint32_t last_safepoint_pc = 0;
  const void* yield_fast_state = nullptr;
  void* kpcr = nullptr;

  template <typename T>
  T TranslateVirtualGPR(uint64_t) const {
    return reinterpret_cast<T>(kpcr);
  }
};

}  // namespace ppc

class ThreadState {
 public:
  ppc::PPCContext* context() { return &context_; }

 private:
  ppc::PPCContext context_;
};

}  // namespace cpu

class Emulator {
 public:
  bool is_paused() const { return false; }
  cpu::Processor* processor() { return &processor_; }

 private:
  cpu::Processor processor_;
};

namespace kernel {

class GuestScheduler;
class XThread;

class KernelState {
 public:
  Emulator* emulator() { return &emulator_; }
  cpu::Processor* processor() { return emulator_.processor(); }
  GuestScheduler* guest_scheduler() { return guest_scheduler_; }
  void set_guest_scheduler(GuestScheduler* scheduler) {
    guest_scheduler_ = scheduler;
  }
  uint32_t GetBackgroundProcessors() const { return 0; }

 private:
  Emulator emulator_;
  GuestScheduler* guest_scheduler_ = nullptr;
};

class XObject {
 public:
  enum class Type { Event, Semaphore, Mutant, Thread, Timer, Other };

  explicit XObject(Type type) : type_(type) {}
  virtual ~XObject() = default;

  Type type() const { return type_; }
  uint32_t cooperative_signal_epoch() const {
    return cooperative_signal_epoch_.load();
  }
  virtual bool wake_single_waiter_on_signal() const { return false; }
  virtual XThread* CooperativePreferredWaiter() const { return nullptr; }

  struct SignalRecord {
    uint64_t seq;
    uint32_t handle;
    uint32_t signaler_thread;
    uint32_t signaler_lr;
    uint32_t uptime_ms;
    uint8_t type;
  };
  static std::vector<SignalRecord> RecentCooperativeSignals(size_t) {
    return {};
  }
  static void AbandonCooperativeWait(XThread* thread);

 protected:
  std::atomic<uint32_t> cooperative_signal_epoch_{0};

 private:
  Type type_;
};

enum : uint8_t {
  KTHREAD_STATE_INITIALIZED = 0,
  KTHREAD_STATE_READY = 1,
  KTHREAD_STATE_RUNNING = 2,
  KTHREAD_STATE_STANDBY = 3,
  KTHREAD_STATE_TERMINATED = 4,
  KTHREAD_STATE_WAITING = 5,
};
constexpr uint32_t X_CREATE_SUSPENDED = 0x00000004;

struct X_KTHREAD {
  uint8_t thread_state;
  std::atomic<uint8_t> current_cpu;
};

struct X_KPCR {
  std::atomic<uint8_t> current_irql;
};

class XThread : public XObject {
 public:
  // |entry| is the guest code. It runs on the thread's fiber and reaches
  // safepoints by calling Safepoint() of the test.
  XThread(KernelState* kernel_state, uint32_t thread_id, std::string name,
          int32_t priority, uint8_t guest_cpu, std::function<void()> entry);

  XE_NOINLINE static XThread* GetCurrentThread();
  XE_NOINLINE static XThread* GetCurrentFiberThread();
  XE_NOINLINE static void SetCurrentThread(XThread* thread);

  KernelState* kernel_state() const { return kernel_state_; }
  uint32_t thread_id() const { return thread_id_; }
  const std::string& thread_name() const { return name_; }
  cpu::ThreadState* thread_state() { return &thread_state_; }
  template <typename T>
  T* guest_object() {
    return &kthread_;
  }

  int32_t priority() const { return priority_.load(); }
  void set_priority(int32_t priority) { priority_ = priority; }
  // As XThread::OnQuantumEnd: down to the base, not at all in real time.
  void OnQuantumEnd() {
    ++quantum_ends_;
    if (priority_.load() < 18 && priority_.load() > base_priority_) {
      --priority_;
    }
  }
  uint32_t quantum_ends() const { return quantum_ends_.load(); }

  // XThread::SetActiveCpu, what KeSetAffinityThread comes down to.
  void SetActiveCpu(uint8_t guest_cpu);

  struct CreationParams {
    uint32_t creation_flags = 0;
  };
  const CreationParams* creation_params() const { return &creation_params_; }
  uint32_t suspend_count() const { return suspend_count_.load(); }
  std::atomic<uint32_t>& suspend_count_ref() { return suspend_count_; }
  bool HasPendingUserApc() const { return false; }

  xe::threading::Fiber* fiber() const { return fiber_.get(); }
  xe::threading::Fiber* dispatch_fiber() const { return fiber_.get(); }

  struct UserMode {
    bool in_user_code = false;
  };
  UserMode* user_mode() const { return nullptr; }
  void SaveInterruptedUserCr() {}
  void RestoreInterruptedUserCr() {}

  void ReclaimExited() { reclaimed_ = true; }
  bool reclaimed() const { return reclaimed_.load(); }

  enum class CooperativeWaitKind : uint8_t {
    kNone = 0,
    kSingle,
    kMultiAny,
    kMultiAll,
    kDelay,
    kFence,
  };
  void set_cooperative_wait_shape(CooperativeWaitKind kind, const uint32_t*,
                                  uint32_t) {
    scheduler_links_.wait_kind = static_cast<uint8_t>(kind);
  }
  void clear_cooperative_wait_shape() {
    scheduler_links_.wait_kind = 0;
    scheduler_links_.wait_gate_count = 0;
  }
  uint32_t cooperative_wait_set_epoch() const {
    uint32_t sum = 0;
    for (uint8_t i = 0; i < scheduler_links_.wait_gate_count; ++i) {
      sum += scheduler_links_.wait_gate_objects[i]->cooperative_signal_epoch();
    }
    return sum;
  }
  uint8_t cooperative_wait_set_count() const {
    return scheduler_links_.wait_gate_count;
  }
  XObject* cooperative_wait_object() const {
    return cooperative_wait_object_.load(std::memory_order_acquire);
  }
  void set_cooperative_wait_object(XObject* object) {
    cooperative_wait_object_.store(object, std::memory_order_release);
  }

  // The fields of XThread::SchedulerLinks, with its initial values. A field
  // the scheduler starts to use must be added here for the test to build.
  struct SchedulerLinks {
    XThread* ready_next = nullptr;
    int cpu = -1;
    int queued_prio = 0;
    bool queued = false;
    bool blocked = false;
    bool suspended = false;
    bool running = false;
    bool preempted = false;
    bool repoll_preempt = false;
    bool has_run = false;
    uint64_t ready_since_tick = 0;
    uint32_t unyielded_quanta = 0;
    bool starved_out_logged = false;
    std::atomic<bool> terminate_pending{false};
    uint64_t quantum_deadline_tick = 0;
    bool wait_gated = false;
    bool wait_alertable = false;
    uint32_t wait_epoch = 0;
    bool wake_withheld = false;
    uint64_t wait_deadline_ms = 0;
    uint8_t wait_kind = 0;
    uint8_t wait_handle_count = 0;
    uint32_t wait_handles[8] = {};
    XObject* wait_gate_objects[8] = {};
    uint8_t wait_gate_count = 0;
    uint32_t preempt_defers_irql = 0;
    bool forced_preempt_logged = false;
    uint32_t preempt_defers_lock = 0;
    uint32_t empty_yield_streak = 0;
    uint64_t empty_yield_tick = 0;
    uint32_t host_cpu_pin_depth = 0;
  };
  SchedulerLinks& scheduler_links() { return scheduler_links_; }

  enum class CheckpointYieldKind : uint32_t {
    kNone = 0,
    kPreemptOrSpinYield = 1,
  };
  enum class CheckpointWaitReturnKind : uint32_t {
    kNtStatus = 0,
    kVoid = 2,
  };
  class ScopedCheckpointYield {
   public:
    ScopedCheckpointYield(XThread*, CheckpointYieldKind,
                          CheckpointWaitReturnKind) {}
    ~ScopedCheckpointYield() {}
  };

  bool IsCheckpointable() const { return uncheckpointable_depth_.load() == 0; }
  class ScopedUncheckpointableYield {
   public:
    explicit ScopedUncheckpointableYield(XThread* thread) : thread_(thread) {
      ++thread_->uncheckpointable_depth_;
    }
    ~ScopedUncheckpointableYield() { --thread_->uncheckpointable_depth_; }

   private:
    XThread* thread_;
  };

  void PushHostCpuPin();
  void PopHostCpuPin();
  class ScopedHostCpuPin {
   public:
    explicit ScopedHostCpuPin(XThread* thread) : thread_(thread) {
      thread_->PushHostCpuPin();
    }
    ~ScopedHostCpuPin() { thread_->PopHostCpuPin(); }

   private:
    XThread* thread_;
  };

 private:
  KernelState* kernel_state_;
  uint32_t thread_id_;
  std::string name_;
  cpu::ThreadState thread_state_;
  X_KTHREAD kthread_ = {};
  X_KPCR kpcr_ = {};
  std::atomic<int32_t> priority_;
  const int32_t base_priority_;
  std::atomic<uint32_t> quantum_ends_{0};
  CreationParams creation_params_;
  std::atomic<uint32_t> suspend_count_{0};
  std::atomic<uint32_t> uncheckpointable_depth_{0};
  std::atomic<bool> reclaimed_{false};
  std::atomic<XObject*> cooperative_wait_object_{nullptr};
  SchedulerLinks scheduler_links_;
  std::unique_ptr<xe::threading::Fiber> fiber_;
};

}  // namespace kernel
}  // namespace xe

#endif  // GUEST_SCHEDULER_STUBS_H_
