/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_COMMAND_PROCESSOR_TELEMETRY_H_
#define XENIA_GPU_COMMAND_PROCESSOR_TELEMETRY_H_

#include <atomic>
#include <cstdint>

namespace xe {
namespace gpu {

// A8 (v0.6.0): Lock-free snapshot of the currently blocking PM4 packet (zero
// cost in hot draw path — written only when entering a wait/fence loop).
struct BlockingPacketTelemetry {
  uint32_t opcode = 0;
  uint32_t wait_reg_mem_addr = 0;
  uint32_t wait_reg_mem_ref = 0;
  uint32_t wait_reg_mem_mask = 0;
  uint32_t wait_reg_mem_last_val = 0;
};

struct AtomicBlockingPacketTelemetry {
  std::atomic<uint32_t> active_opcode{0};
  std::atomic<uint32_t> wait_reg_mem_addr{0};
  std::atomic<uint32_t> wait_reg_mem_ref{0};
  std::atomic<uint32_t> wait_reg_mem_mask{0};
  std::atomic<uint32_t> wait_reg_mem_last_val{0};

  void ArmWaitRegMem(uint32_t opcode, uint32_t poll_addr, uint32_t ref,
                     uint32_t mask, uint32_t last_val) noexcept {
    wait_reg_mem_addr.store(poll_addr, std::memory_order_relaxed);
    wait_reg_mem_ref.store(ref, std::memory_order_relaxed);
    wait_reg_mem_mask.store(mask, std::memory_order_relaxed);
    wait_reg_mem_last_val.store(last_val, std::memory_order_relaxed);
    active_opcode.store(opcode, std::memory_order_release);
  }

  void UpdateWaitRegMemLastVal(uint32_t last_val) noexcept {
    wait_reg_mem_last_val.store(last_val, std::memory_order_relaxed);
  }

  void Clear() noexcept {
    active_opcode.store(0, std::memory_order_release);
  }

  BlockingPacketTelemetry Snapshot() const noexcept {
    BlockingPacketTelemetry out;
    out.opcode = active_opcode.load(std::memory_order_acquire);
    out.wait_reg_mem_addr = wait_reg_mem_addr.load(std::memory_order_relaxed);
    out.wait_reg_mem_ref = wait_reg_mem_ref.load(std::memory_order_relaxed);
    out.wait_reg_mem_mask = wait_reg_mem_mask.load(std::memory_order_relaxed);
    out.wait_reg_mem_last_val =
        wait_reg_mem_last_val.load(std::memory_order_relaxed);
    return out;
  }
};

}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_COMMAND_PROCESSOR_TELEMETRY_H_
