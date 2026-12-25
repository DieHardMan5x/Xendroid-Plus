// The UI thread of the Android build, with real threads: the production loop
// (xe_android_app_context.h) over the production WindowedAppContext.
//
// #271 and #272: a title with a plugin never started. The UI thread launches the
// title and waits for the thread that loads the plugin; that thread told the
// window that patches were applied, and waited for the UI thread to hear it.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "xe_android_app_context.h"

namespace {

using namespace std::chrono_literals;

#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      std::fprintf(stderr, "v060_ui_loop_test failed (%s:%d): %s\n",   \
                   __FILE__, __LINE__, #cond);                         \
      std::_Exit(1);                                                   \
    }                                                                  \
  } while (false)

// A deadlock has to fail the test, not hang it.
class Watchdog {
 public:
  explicit Watchdog(const char* what)
      : thread_([this, what] {
          std::unique_lock<std::mutex> lock(mutex_);
          if (!cond_.wait_for(lock, 10s, [this] { return done_; })) {
            std::fprintf(stderr, "v060_ui_loop_test: deadlock in %s\n", what);
            std::_Exit(1);
          }
        }) {}
  ~Watchdog() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      done_ = true;
    }
    cond_.notify_all();
    thread_.join();
  }

 private:
  std::mutex mutex_;
  std::condition_variable cond_;
  bool done_ = false;
  std::thread thread_;
};

// main_thr of the app: a thread that owns the context and runs its loop.
class UiThread {
 public:
  explicit UiThread(std::function<void(bool)> on_paint = nullptr) {
    std::promise<AndroidWindowedAppContext*> ready;
    std::future<AndroidWindowedAppContext*> context = ready.get_future();
    thread_ = std::thread([this, &ready, on_paint] {
      AndroidWindowedAppContext own;
      own.on_paint = on_paint;
      ready.set_value(&own);
      own.main_loop();
      loop_ended_.set_value();
      // As in the app, the context outlives its loop.
      released_.get_future().wait();
    });
    context_ = context.get();
  }
  ~UiThread() {
    Quit();
    released_.set_value();
    thread_.join();
  }
  AndroidWindowedAppContext& context() { return *context_; }
  // Returns once the loop has ended.
  void Quit() {
    if (quit_) return;
    quit_ = true;
    context_->RequestDeferredQuit();
    loop_ended_.get_future().wait();
  }

 private:
  AndroidWindowedAppContext* context_ = nullptr;
  std::promise<void> loop_ended_;
  std::promise<void> released_;
  std::thread thread_;
  bool quit_ = false;
};

// The order things happened in, from any thread.
class Events {
 public:
  void Add(const std::string& event) {
    std::lock_guard<std::mutex> lock(mutex_);
    list_.push_back(event);
  }
  std::vector<std::string> Get() {
    std::lock_guard<std::mutex> lock(mutex_);
    return list_;
  }

 private:
  std::mutex mutex_;
  std::vector<std::string> list_;
};

using Order = std::vector<std::string>;

// The launch of a title with a plugin, as in Emulator::CompleteLaunch.
void TestUiThreadWaitsForAThreadThatQueues() {
  Watchdog watchdog("the launch of a title with a plugin");
  UiThread ui;
  Events events;
  std::atomic<bool> title_updated_in_ui_thread{false};

  // emu_thr: waits for the launch to be over.
  const bool launched = ui.context().CallInUIThreadSynchronous([&] {
    std::thread plugin_loader([&] {
      // on_patch_apply, for the plugin's module.
      CHECK(ui.context().CallInUIThread([&] {
        title_updated_in_ui_thread = ui.context().IsInUIThread();
        events.Add("title updated");
      }));
      events.Add("plugin loaded");
    });
    plugin_loader.join();
    events.Add("title launched");
  });
  CHECK(launched);

  ui.Quit();
  CHECK(title_updated_in_ui_thread);
  CHECK((events.Get() ==
         Order{"plugin loaded", "title launched", "title updated"}));
}

// The shader storage of the title: the UI thread says it's being loaded, and
// "GPU Commands" that it's done, however soon.
void TestAThreadsMessagesArriveInOrder() {
  Watchdog watchdog("the messages of the GPU thread");
  UiThread ui;
  Events events;
  ui.context().CallInUIThreadSynchronous([&] {
    // Already in the UI thread: at once.
    ui.context().CallInUIThread([&] { events.Add("loading"); });
    std::thread gpu_commands([&] {
      ui.context().CallInUIThread([&] { events.Add("half"); });
      ui.context().CallInUIThread([&] { events.Add("done"); });
    });
    gpu_commands.join();
    events.Add("launched");
  });
  ui.Quit();
  CHECK((events.Get() == Order{"loading", "launched", "half", "done"}));
}

// What the boot relies on: emu_thr goes on with the title launched.
void TestSynchronousCallWaits() {
  Watchdog watchdog("a synchronous call");
  UiThread ui;
  for (int i = 0; i < 50; ++i) {
    bool done = false;
    CHECK(ui.context().CallInUIThreadSynchronous([&] {
      CHECK(ui.context().IsInUIThread());
      std::this_thread::sleep_for(2ms);
      done = true;
    }));
    CHECK(done);
  }
}

// WindowedAppContext allows this from any thread, the UI one included.
void TestUiThreadDefersToItself() {
  Watchdog watchdog("a function the UI thread defers to itself");
  UiThread ui;
  Events events;
  ui.context().CallInUIThreadSynchronous([&] {
    CHECK(ui.context().CallInUIThreadDeferred([&] { events.Add("deferred"); }));
    events.Add("caller");
  });
  ui.Quit();
  CHECK((events.Get() == Order{"caller", "deferred"}));
}

void TestQuitRunsWhatIsQueuedAndRefusesTheRest() {
  Watchdog watchdog("the end of the loop");
  UiThread ui;
  Events events;
  ui.context().CallInUIThreadSynchronous([&] {
    ui.context().CallInUIThreadDeferred([&] { events.Add("queued"); });
  });
  ui.Quit();
  CHECK((events.Get() == Order{"queued"}));
  // The app's surface calls still come after a boot that failed.
  CHECK(!ui.context().CallInUIThread([&] { events.Add("late"); }));
  CHECK(!ui.context().CallInUIThreadSynchronous([&] { events.Add("late"); }));
  ui.context().request_paint();
  CHECK((events.Get() == Order{"queued"}));
}

void TestPaint() {
  Watchdog watchdog("painting");
  std::atomic<int> paints{0};
  std::atomic<int> forced{0};
  AndroidWindowedAppContext* context = nullptr;
  UiThread ui([&](bool force) {
    // A paint that asks for another, as an open dialog does.
    if (paints.fetch_add(1) == 0) context->request_paint(true);
    if (force) forced.fetch_add(1);
  });
  context = &ui.context();
  context->request_paint();
  while (paints.load() < 2) std::this_thread::sleep_for(1ms);
  CHECK(forced.load() == 1);
}

// The title can close, in the app or by loading another one, before the UI
// thread gets to what a guest thread queued: that would read a graphics system
// that another thread is destroying.
void TestNothingReadsSubsystemsThatAreGone() {
  Watchdog watchdog("the end of the subsystems");
  UiThread ui;
  Events events;
  AndroidWindowedAppContext& context = ui.context();

  // Before they exist.
  context.CallInUIThreadWithSubsystems([&] { events.Add("too early"); });
  context.CallInUIThreadSynchronous([] {});
  context.set_subsystems_usable(true);
  context.CallInUIThreadWithSubsystems([&] { events.Add("title updated"); });
  context.CallInUIThreadSynchronous([] {});

  // Queued with the title running, reached with it closed.
  std::promise<void> title_closed;
  std::promise<void> ui_busy;
  context.CallInUIThread([&] {
    ui_busy.set_value();
    title_closed.get_future().wait();
  });
  ui_busy.get_future().wait();
  context.CallInUIThreadWithSubsystems([&] { events.Add("too late"); });
  context.set_subsystems_usable(false);
  title_closed.set_value();
  context.CallInUIThreadSynchronous([] {});
  CHECK((events.Get() == Order{"title updated"}));

  // One already running is waited for.
  for (int i = 0; i < 200; ++i) {
    std::atomic<bool> subsystems_alive{true};
    std::atomic<bool> running{false};
    context.set_subsystems_usable(true);
    context.CallInUIThreadWithSubsystems([&] {
      running = true;
      for (int read = 0; read < 20; ++read) {
        CHECK(subsystems_alive);
        std::this_thread::yield();
      }
    });
    while (i % 2 && !running) std::this_thread::yield();
    context.set_subsystems_usable(false);
    subsystems_alive = false;
    context.CallInUIThreadSynchronous([] {});
  }
}

// The app's menu and HUD read the subsystems from threads of their own, while a
// title that loads another one destroys them.
void TestAnAppThreadIsWaitedFor() {
  Watchdog watchdog("an app thread's read");
  UiThread ui;
  AndroidWindowedAppContext& context = ui.context();

  bool ran = false;
  CHECK(!context.RunWithSubsystems([&] { ran = true; }));
  CHECK(!ran);

  for (int i = 0; i < 200; ++i) {
    std::atomic<bool> subsystems_alive{true};
    std::atomic<bool> running{false};
    context.set_subsystems_usable(true);
    std::thread app_thread([&] {
      context.RunWithSubsystems([&] {
        running = true;
        for (int read = 0; read < 20; ++read) {
          CHECK(subsystems_alive);
          std::this_thread::yield();
        }
      });
    });
    while (i % 2 && !running) std::this_thread::yield();
    context.set_subsystems_usable(false);
    subsystems_alive = false;
    app_thread.join();
  }
  CHECK(!context.RunWithSubsystems([&] { ran = true; }));
  CHECK(!ran);

  // A slow one, as the router's answer in the HUD, holds neither another app
  // thread nor the UI thread, and the end waits for them all.
  context.set_subsystems_usable(true);
  std::atomic<int> inside{0};
  std::atomic<int> finished{0};
  std::promise<void> release;
  std::shared_future<void> released = release.get_future().share();
  auto read = [&] {
    ++inside;
    released.wait();
    std::this_thread::sleep_for(20ms);
    ++finished;
  };
  std::thread first([&] { CHECK(context.RunWithSubsystems(read)); });
  std::thread second([&] { CHECK(context.RunWithSubsystems(read)); });
  context.CallInUIThreadWithSubsystems(read);
  while (inside < 3) std::this_thread::yield();
  // Opened again meanwhile, as the first boot does: that waits for none of them.
  context.set_subsystems_usable(true);
  CHECK(finished == 0);
  release.set_value();
  context.set_subsystems_usable(false);
  CHECK(finished == 3);
  first.join();
  second.join();
}

}  // namespace

int main() {
  TestSynchronousCallWaits();
  TestPaint();
  TestUiThreadWaitsForAThreadThatQueues();
  TestAThreadsMessagesArriveInOrder();
  TestUiThreadDefersToItself();
  TestQuitRunsWhatIsQueuedAndRefusesTheRest();
  TestNothingReadsSubsystemsThatAreGone();
  TestAnAppThreadIsWaitedFor();
  std::printf("v060_ui_loop_test: PASS\n");
  return 0;
}
