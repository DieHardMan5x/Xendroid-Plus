// SPDX-License-Identifier: WTFPL
// The UI thread of the Android build: main_thr runs main_loop(), and the other
// threads give it work. No Android header here, so the host tests run this very
// loop (v060_ui_loop_test.cc).

#ifndef XENDROID_XE_ANDROID_APP_CONTEXT_H_
#define XENDROID_XE_ANDROID_APP_CONTEXT_H_

#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <utility>

#include "xenia/ui/windowed_app_context.h"

class AndroidWindowedAppContext final : public xe::ui::WindowedAppContext {
public:
    // Paints, in the UI thread. Set before main_loop().
    std::function<void(bool force)> on_paint;

    // Never waits, as on the other platforms: the UI thread may be waiting for
    // the very thread that calls this, as it does for the one that loads a
    // title's plugins (#271, #272). What needs the function done calls
    // CallInUIThreadSynchronous.
    void NotifyUILoopOfPendingFunctions() override {
        Post(kEventExecutePendingFunctions);
    }

    // CallInUIThread for a function that reads the emulator's subsystems. It can
    // run long after it was queued, with the title closed since: it's dropped
    // then.
    void CallInUIThreadWithSubsystems(std::function<void()> function) {
        CallInUIThread([this, function = std::move(function)] {
            std::shared_lock<std::shared_mutex> lock(subsystems_mutex_);
            if (subsystems_usable_) function();
        });
    }
    // For the app's own threads: runs the function here and now, or returns
    // false with the subsystems gone. The function must neither wait for the UI
    // thread nor call this again: set_subsystems_usable may be waiting in between.
    template <typename Function>
    bool RunWithSubsystems(Function&& function) {
        std::shared_lock<std::shared_mutex> lock(subsystems_mutex_);
        if (!subsystems_usable_) return false;
        function();
        return true;
    }
    // Set to false before the subsystems go away: once it returns, no function
    // of the two above is running, and none will. Opening twice, as the first
    // boot does, waits for no reader.
    void set_subsystems_usable(bool usable) {
        if (usable) {
            std::shared_lock<std::shared_mutex> lock(subsystems_mutex_);
            if (subsystems_usable_) return;
        }
        std::unique_lock<std::shared_mutex> lock(subsystems_mutex_);
        subsystems_usable_ = usable;
    }

    void PlatformQuitFromUIThread() override {
        Post(kEventQuit);
        if (IsInUIThread()) return;
        std::unique_lock<std::mutex> lock(mutex_);
        loop_exited_cond_.wait(lock, [this] { return loop_exited_; });
    }

    void setup_ui_thr_id(std::thread::id id) { ui_thread_id_ = id; }

    // Never waits: the GPU thread calls this from Presenter::PaintAndPresent
    // while it holds paint_mode_mutex_, which the UI thread takes to paint.
    void request_paint(bool force = false) {
        Post(kEventPaint | (force ? kEventForcePaint : 0));
    }

    void main_loop() {
        assert(IsInUIThread());
        while (!HasQuitFromUIThread()) {
            // Taken first, then done with the mutex free: the work posts more.
            uint32_t events;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                events = pending_events_;
                pending_events_ = 0;
            }
            if (!events) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            if (events & kEventExecutePendingFunctions) {
                ExecutePendingFunctionsFromUIThread();
            }
            if ((events & kEventPaint) && on_paint) {
                on_paint((events & kEventForcePaint) != 0);
            }
            if (events & kEventQuit) {
                // Runs what is still queued, a CallInUIThreadSynchronous that
                // someone waits for included, and refuses anything more.
                QuitFromUIThread();
                break;
            }
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            loop_exited_ = true;
        }
        loop_exited_cond_.notify_all();
    }

private:
    static constexpr uint32_t kEventExecutePendingFunctions = 1u << 0;
    static constexpr uint32_t kEventQuit = 1u << 1;
    static constexpr uint32_t kEventPaint = 1u << 2;
    static constexpr uint32_t kEventForcePaint = 1u << 3;

    void Post(uint32_t events) {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_events_ |= events;
    }

    std::mutex mutex_;
    uint32_t pending_events_ = 0;
    bool loop_exited_ = false;
    std::condition_variable loop_exited_cond_;

    std::shared_mutex subsystems_mutex_;
    bool subsystems_usable_ = false;
};

#endif  // XENDROID_XE_ANDROID_APP_CONTEXT_H_
