/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_RESOLVE_ACCURACY_POLICY_H_
#define XENIA_GPU_RESOLVE_ACCURACY_POLICY_H_

#include <cstdint>

namespace xe {
namespace gpu {
namespace draw_util {

inline constexpr uint32_t kResolveAccuracyColorFormat8888Gamma = 1u;
inline constexpr uint32_t kResolveAccuracyNumberUnsignedRepeatingFraction = 0u;
inline constexpr uint32_t kResolveAccuracyNumberFloat = 7u;

// Pure header-only policy evaluated by draw_util::
// DoesResolveNeedAccurateNumberFormatShader (and exercised directly by host
// unit tests without pulling xenia/base/memory.h static helpers).
inline constexpr bool DoesResolveNeedAccurateNumberFormatShaderRaw(
    bool is_depth, uint32_t source_format, bool decode_pwl_gamma,
    uint32_t copy_dest_number, int32_t exp_bias, bool force_accurate,
    bool auto_accurate) noexcept {
  if (force_accurate) {
    return true;
  }
  if (!auto_accurate || is_depth) {
    return false;
  }
  if (decode_pwl_gamma &&
      source_format == kResolveAccuracyColorFormat8888Gamma) {
    return true;
  }
  if (copy_dest_number != kResolveAccuracyNumberUnsignedRepeatingFraction &&
      copy_dest_number != kResolveAccuracyNumberFloat) {
    return true;
  }
  (void)exp_bias;
  return false;
}

}  // namespace draw_util
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_RESOLVE_ACCURACY_POLICY_H_
