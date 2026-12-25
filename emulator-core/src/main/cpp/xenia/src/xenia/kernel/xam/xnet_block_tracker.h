/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Developers. All rights reserved.                      *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_XNET_BLOCK_TRACKER_H_
#define XENIA_KERNEL_XAM_XNET_BLOCK_TRACKER_H_

#include <cstdint>
#include <mutex>
#include <unordered_map>

namespace xe {
namespace kernel {
namespace xam {

// Unified tracking of SystemHeapAlloc blocks handed out by XNet/XAuth APIs
// (XNDNS, XNQOS, XAM_RELYING_PARTY_TOKEN) to prevent double-free or invalid
// SystemHeapFree on foreign/already-freed guest addresses (has207/xenia-edge
// b9ef15107).
enum class XNetBlockKind : uint8_t {
  kDns = 0,
  kQos = 1,
  kToken = 2,
};

class XNetBlockTracker {
 public:
  void Track(uint32_t guest_address, XNetBlockKind kind) {
    if (!guest_address) {
      return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    blocks_[guest_address] = kind;
  }

  bool Untrack(uint32_t guest_address, XNetBlockKind kind) {
    if (!guest_address) {
      return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = blocks_.find(guest_address);
    if (it == blocks_.end() || it->second != kind) {
      return false;
    }
    blocks_.erase(it);
    return true;
  }

  bool IsTracked(uint32_t guest_address, XNetBlockKind kind) const {
    if (!guest_address) {
      return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = blocks_.find(guest_address);
    return it != blocks_.end() && it->second == kind;
  }

  void Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    blocks_.clear();
  }

 private:
  mutable std::mutex mutex_;
  std::unordered_map<uint32_t, XNetBlockKind> blocks_;
};

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_XNET_BLOCK_TRACKER_H_
