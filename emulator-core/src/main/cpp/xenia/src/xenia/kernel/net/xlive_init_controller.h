/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_NET_XLIVE_INIT_CONTROLLER_H_
#define XENIA_KERNEL_NET_XLIVE_INIT_CONTROLLER_H_

#include <atomic>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace xe {
namespace kernel {
namespace net {

/**
 * Normalizes a raw `api_address` / `api_list` configuration string by selecting
 * the first comma-separated segment, trimming ASCII whitespace, falling back to
 * `fallback` when empty, and ensuring a trailing `'/'`. Never mutates caller storage.
 */
inline std::string NormalizeApiAddress(std::string_view raw,
                                       std::string_view fallback) {
  const size_t comma = raw.find(',');
  std::string_view first =
      (comma == std::string_view::npos) ? raw : raw.substr(0, comma);

  auto is_space = [](unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
  };
  while (!first.empty() && is_space(static_cast<unsigned char>(first.front()))) {
    first.remove_prefix(1);
  }
  while (!first.empty() && is_space(static_cast<unsigned char>(first.back()))) {
    first.remove_suffix(1);
  }

  std::string out = first.empty() ? std::string(fallback) : std::string(first);
  if (!out.empty() && out.back() != '/') {
    out.push_back('/');
  }
  return out;
}

/**
 * Thread-safe coordinator for asynchronous XLiveAPI initialization,
 * transient cancellation (e.g. Offline mode / title switch), and permanent
 * shutdown teardown.
 */
class XLiveInitController {
 public:
  XLiveInitController() = default;
  XLiveInitController(const XLiveInitController&) = delete;
  XLiveInitController& operator=(const XLiveInitController&) = delete;

  ~XLiveInitController() {
    Stop(true, []() {});
  }

  bool IsShutdownRequested() const {
    return shutdown_requested_.load(std::memory_order_acquire);
  }

  bool IsCancelled() const {
    return shutdown_requested_.load(std::memory_order_acquire) ||
           init_cancel_requested_.load(std::memory_order_acquire);
  }

  bool IsInitInProgress() const {
    return init_in_progress_.load(std::memory_order_acquire);
  }

  template <typename Fn>
  bool StartAsync(Fn&& fn) {
    if (shutdown_requested_.load(std::memory_order_acquire) ||
        init_in_progress_.load(std::memory_order_acquire)) {
      return false;
    }

    std::lock_guard<std::mutex> lock(thread_mutex_);
    if (shutdown_requested_.load(std::memory_order_acquire) ||
        init_in_progress_.load(std::memory_order_acquire)) {
      return false;
    }
    if (init_thread_.joinable() &&
        init_thread_.get_id() != std::this_thread::get_id()) {
      init_thread_.join();
    }

    init_cancel_requested_.store(false, std::memory_order_release);
    init_in_progress_.store(true, std::memory_order_release);
    try {
      init_thread_ = std::thread([this, task = std::forward<Fn>(fn)]() mutable {
        struct ScopeReset {
          std::atomic<bool>& flag;
          ~ScopeReset() { flag.store(false, std::memory_order_release); }
        } reset{init_in_progress_};
        task();
      });
    } catch (...) {
      init_in_progress_.store(false, std::memory_order_release);
      throw;
    }
    return true;
  }

  template <typename CancelFn>
  void Stop(bool permanent_shutdown, CancelFn&& on_cancel) {
    if (permanent_shutdown) {
      shutdown_requested_.store(true, std::memory_order_release);
    } else {
      init_cancel_requested_.store(true, std::memory_order_release);
    }

    if (init_in_progress_.load(std::memory_order_acquire)) {
      on_cancel();
    }

    std::lock_guard<std::mutex> lock(thread_mutex_);
    if (init_thread_.joinable() &&
        init_thread_.get_id() != std::this_thread::get_id()) {
      if (!permanent_shutdown) {
        init_cancel_requested_.store(true, std::memory_order_release);
      }
      if (init_in_progress_.load(std::memory_order_acquire)) {
        on_cancel();
      }
      init_thread_.join();
    }

    if (!permanent_shutdown) {
      init_cancel_requested_.store(false, std::memory_order_release);
    }
  }

 private:
  std::atomic<bool> shutdown_requested_{false};
  std::atomic<bool> init_cancel_requested_{false};
  std::atomic<bool> init_in_progress_{false};
  std::mutex thread_mutex_;
  std::thread init_thread_;
};

}  // namespace net
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_NET_XLIVE_INIT_CONTROLLER_H_
