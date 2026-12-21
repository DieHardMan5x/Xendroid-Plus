/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XBOXKRNL_FPU_SAVE_POOL_H_
#define XENIA_KERNEL_XBOXKRNL_FPU_SAVE_POOL_H_

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <vector>

namespace xe {
namespace kernel {
namespace xboxkrnl {

inline constexpr uint32_t kFpuSaveCookieMagic = 0x46530000u;  // 'FS' << 16
inline constexpr size_t kMaxFloatingPointSaveSlots = 256;

struct FloatingPointSaveSlot {
  bool in_use = false;
  uint32_t cookie = 0;
  uint32_t guest_addr = 0;
  uint32_t thread_tag = 0;
  uint32_t fpscr_value = 0;
  std::array<uint64_t, 32> f_bits = {};
};

class FloatingPointSavePool {
 public:
  bool Save(uint32_t guest_addr, uint32_t thread_tag, uint32_t fpscr_value,
            const double* f_regs, uint32_t* out_cookie,
            const std::function<bool(uint32_t)>& is_thread_alive = {}) {
    if (guest_addr == 0 || !f_regs || !out_cookie) {
      return false;
    }

    std::unique_lock<std::mutex> lock(mutex_);
    size_t slot_idx = FindFreeOrGrowLocked();

    if (slot_idx == slots_.size() && is_thread_alive) {
      // Snapshot active thread tags without holding mutex_ while querying the
      // kernel thread registry to avoid any lock-order inversion.
      std::vector<uint32_t> candidate_tags;
      candidate_tags.reserve(slots_.size());
      for (const auto& s : slots_) {
        if (s.in_use && std::find(candidate_tags.begin(), candidate_tags.end(),
                                  s.thread_tag) == candidate_tags.end()) {
          candidate_tags.push_back(s.thread_tag);
        }
      }
      lock.unlock();

      std::vector<uint32_t> dead_tags;
      for (uint32_t tag : candidate_tags) {
        if (!is_thread_alive(tag)) {
          dead_tags.push_back(tag);
        }
      }

      lock.lock();
      if (!dead_tags.empty()) {
        for (auto& s : slots_) {
          if (s.in_use && std::find(dead_tags.begin(), dead_tags.end(),
                                    s.thread_tag) != dead_tags.end()) {
            s = FloatingPointSaveSlot{};
          }
        }
      }
      slot_idx = FindFreeOrGrowLocked();
    }

    if (slot_idx == slots_.size()) {
      // Reclaim oldest slot from the same thread if a live thread leaked saves.
      for (size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].in_use && slots_[i].thread_tag == thread_tag) {
          slot_idx = i;
          break;
        }
      }
      if (slot_idx == slots_.size()) {
        return false;
      }
    }

    uint32_t gen = next_gen_++;
    if ((gen & 0xFFu) == 0) {
      gen = next_gen_++;
    }
    const uint32_t cookie = kFpuSaveCookieMagic | ((gen & 0xFFu) << 8) |
                            static_cast<uint32_t>(slot_idx & 0xFFu);

    FloatingPointSaveSlot& slot = slots_[slot_idx];
    slot.in_use = true;
    slot.cookie = cookie;
    slot.guest_addr = guest_addr;
    slot.thread_tag = thread_tag;
    slot.fpscr_value = fpscr_value;
    for (size_t i = 0; i < 32; ++i) {
      std::memcpy(&slot.f_bits[i], &f_regs[i], sizeof(uint64_t));
    }
    *out_cookie = cookie;
    return true;
  }

  bool Restore(uint32_t guest_addr, uint32_t thread_tag, uint32_t cookie,
               uint32_t* out_fpscr_value, double* out_f_regs) {
    if (guest_addr == 0 || !out_fpscr_value || !out_f_regs) {
      return false;
    }
    if ((cookie & 0xFFFF0000u) != kFpuSaveCookieMagic) {
      return false;
    }
    const size_t slot_idx = static_cast<size_t>(cookie & 0xFFu);

    FloatingPointSaveSlot restored;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (slot_idx >= slots_.size()) {
        return false;
      }
      FloatingPointSaveSlot& slot = slots_[slot_idx];
      if (!slot.in_use || slot.cookie != cookie ||
          slot.guest_addr != guest_addr || slot.thread_tag != thread_tag) {
        return false;
      }
      restored = slot;
      slot = FloatingPointSaveSlot{};
    }

    for (size_t i = 0; i < 32; ++i) {
      std::memcpy(&out_f_regs[i], &restored.f_bits[i], sizeof(double));
    }
    *out_fpscr_value = restored.fpscr_value;
    return true;
  }

  size_t ReleaseForThread(uint32_t thread_tag) {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t released = 0;
    for (auto& slot : slots_) {
      if (slot.in_use && slot.thread_tag == thread_tag) {
        slot = FloatingPointSaveSlot{};
        ++released;
      }
    }
    return released;
  }

  void Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    slots_.clear();
    next_gen_ = 1;
  }

  size_t ActiveSlotCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t count = 0;
    for (const auto& slot : slots_) {
      if (slot.in_use) {
        ++count;
      }
    }
    return count;
  }

 private:
  size_t FindFreeOrGrowLocked() {
    for (size_t i = 0; i < slots_.size(); ++i) {
      if (!slots_[i].in_use) {
        return i;
      }
    }
    if (slots_.size() < kMaxFloatingPointSaveSlots) {
      const size_t idx = slots_.size();
      slots_.emplace_back();
      return idx;
    }
    return slots_.size();
  }

  mutable std::mutex mutex_;
  std::vector<FloatingPointSaveSlot> slots_;
  uint32_t next_gen_ = 1;
};

inline FloatingPointSavePool& GlobalFloatingPointSavePool() {
  static FloatingPointSavePool pool;
  return pool;
}

inline size_t ReleaseFloatingPointSaveSlotsForThread(uint32_t thread_tag) {
  return GlobalFloatingPointSavePool().ReleaseForThread(thread_tag);
}

inline void ResetFloatingPointSaveSlots() {
  GlobalFloatingPointSavePool().Reset();
}

}  // namespace xboxkrnl
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XBOXKRNL_FPU_SAVE_POOL_H_
