/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_REGISTER_SIDE_EFFECTS_H_
#define XENIA_GPU_REGISTER_SIDE_EFFECTS_H_

#include <cstdint>

#include "xenia/gpu/registers.h"

namespace xe {
namespace gpu {

// The clock RBBM_PERFCOUNTER0 and 1 count with select 0, under CP_PERFMON_CNTL:
// 0 resets the count, 1 starts it, anything else holds it. Ten GPU clocks per
// guest time base tick, 498.75 MHz.
class PerfmonClock {
 public:
  void WriteControl(uint32_t value, uint64_t guest_tick) {
    clocks_ = value ? GetClocks(guest_tick) : 0;
    start_tick_ = guest_tick;
    counting_ = value == 1;
  }

  uint64_t GetClocks(uint64_t guest_tick) const {
    return clocks_ + (counting_ ? (guest_tick - start_tick_) * 10 : 0);
  }

 private:
  bool counting_ = false;
  // The clocks counted up to start_tick_.
  uint64_t clocks_ = 0;
  uint64_t start_tick_ = 0;
};

// The linear ramp DC_LUT_AUTOFILL writes to the 256-entry table, only to the
// channels that the DC_LUT_WRITE_EN_MASK value enables.
inline void FillLinearGammaRamp(reg::DC_LUT_30_COLOR (&table)[256],
                                uint32_t write_enable_mask) {
  for (uint32_t i = 0; i < 256; ++i) {
    const uint32_t value = i * 0x3FF / 0xFF;
    if (write_enable_mask & 0b001) {
      table[i].color_10_blue = value;
    }
    if (write_enable_mask & 0b010) {
      table[i].color_10_green = value;
    }
    if (write_enable_mask & 0b100) {
      table[i].color_10_red = value;
    }
  }
}

}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_REGISTER_SIDE_EFFECTS_H_
