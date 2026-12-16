/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Developers. All rights reserved.                      *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_DELAYED_DISPATCH_QUEUE_H_
#define XENIA_KERNEL_DELAYED_DISPATCH_QUEUE_H_

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <list>
#include <vector>

namespace xe {
namespace kernel {

// Non-blocking min-heap of deferred XAM overlapped completions waiting for
// their guest-scaled deadline from issue time (has207/xenia-edge a31f5419e).
struct DelayedDispatchItem {
  std::chrono::steady_clock::time_point deadline;
  uint64_t seq = 0;
  uint32_t overlapped_ptr = 0;
  uint64_t request_id = 0;
  std::function<void()> fn;
};

struct DelayedDispatchMinHeapCompare {
  bool operator()(const DelayedDispatchItem& a,
                  const DelayedDispatchItem& b) const {
    if (a.deadline != b.deadline) {
      return a.deadline > b.deadline;
    }
    return a.seq > b.seq;
  }
};

class DelayedDispatchQueue {
 public:
  void Push(std::chrono::steady_clock::time_point deadline,
            uint32_t overlapped_ptr, uint64_t request_id,
            std::function<void()> fn) {
    heap_.push_back(DelayedDispatchItem{deadline, ++next_seq_, overlapped_ptr,
                                        request_id, std::move(fn)});
    std::push_heap(heap_.begin(), heap_.end(),
                   DelayedDispatchMinHeapCompare{});
  }

  bool TryPopReady(std::chrono::steady_clock::time_point now, bool flush,
                   std::function<void()>& out_fn) {
    if (heap_.empty()) {
      return false;
    }
    if (!flush && heap_.front().deadline > now) {
      return false;
    }
    std::pop_heap(heap_.begin(), heap_.end(), DelayedDispatchMinHeapCompare{});
    out_fn = std::move(heap_.back().fn);
    heap_.pop_back();
    return true;
  }

  bool PromoteToImmediate(uint32_t overlapped_ptr, uint64_t request_id,
                          std::list<std::function<void()>>& dispatch_queue) {
    for (size_t i = 0; i < heap_.size(); ++i) {
      if (heap_[i].overlapped_ptr == overlapped_ptr &&
          heap_[i].request_id == request_id) {
        dispatch_queue.push_back(std::move(heap_[i].fn));
        heap_[i] = std::move(heap_.back());
        heap_.pop_back();
        std::make_heap(heap_.begin(), heap_.end(),
                       DelayedDispatchMinHeapCompare{});
        return true;
      }
    }
    return false;
  }

  std::chrono::steady_clock::time_point NextDeadline() const {
    return heap_.front().deadline;
  }

  bool empty() const { return heap_.empty(); }
  size_t size() const { return heap_.size(); }
  void clear() { heap_.clear(); }

 private:
  std::vector<DelayedDispatchItem> heap_;
  uint64_t next_seq_ = 0;
};

}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_DELAYED_DISPATCH_QUEUE_H_
