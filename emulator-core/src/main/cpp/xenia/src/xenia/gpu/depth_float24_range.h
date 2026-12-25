/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_DEPTH_FLOAT24_RANGE_H_
#define XENIA_GPU_DEPTH_FLOAT24_RANGE_H_

#include <cstdint>

namespace xe {
namespace gpu {
namespace depth_float24 {

// CompareFunction numeric values matching xenos::CompareFunction (0..7).
inline constexpr uint32_t kCompareNever = 0u;
inline constexpr uint32_t kCompareLess = 1u;
inline constexpr uint32_t kCompareEqual = 2u;
inline constexpr uint32_t kCompareLessEqual = 3u;
inline constexpr uint32_t kCompareGreater = 4u;
inline constexpr uint32_t kCompareNotEqual = 5u;
inline constexpr uint32_t kCompareGreaterEqual = 6u;
inline constexpr uint32_t kCompareAlways = 7u;

// Whether a draw unconditionally overwrites depth everywhere without testing
// and without discarding pixels (alpha test / alpha-to-coverage / kill),
// restoring full host depth precision.
inline constexpr bool IsDepthOverwrittenByDraw(bool z_enable,
                                               bool z_write_enable,
                                               uint32_t zfunc,
                                               bool alpha_test_or_kill) {
  return z_enable && z_write_enable && zfunc == kCompareAlways &&
         !alpha_test_or_kill;
}

// Under truncation (!depth_float24_round), trunc(z) <= z guarantees that
// kLess and kGreaterEqual against a float24 depth buffer pass for the exact
// same samples without converting in the pixel shader, preserving Early-Z/LRZ.
inline constexpr bool IsDepthTestFloat24PrecisionIndependent(
    bool depth_float24_round, uint32_t zfunc) {
  return !depth_float24_round &&
         (zfunc == kCompareGreaterEqual || zfunc == kCompareLess);
}

struct RangeEvaluation {
  // True when transfers must load the guest's depth everywhere rather than
  // keeping higher host precision.
  bool load_guest_depth_everywhere = false;
  // True when the pixel / depth-only shader must convert depth to float24 for
  // this draw.
  bool convert_in_pixel_shader = false;
};

// Evaluates per-range float24 depth precision (5385dc6f3 + 94f5defc1) for a
// kD24FS8 draw.
inline constexpr RangeEvaluation EvaluateRangeDepthFloat24(
    bool range_float24_guest_precision, bool depth_overwritten,
    bool depth_float24_round, uint32_t zfunc, bool conversion_supported) {
  if (!conversion_supported || depth_overwritten ||
      !range_float24_guest_precision) {
    return {false, false};
  }
  const bool precision_independent =
      IsDepthTestFloat24PrecisionIndependent(depth_float24_round, zfunc);
  return {true, !precision_independent};
}

// Whether an EDRAM ownership transfer into a kD24FS8 depth target introduces
// guest-precision float24 data because the depth bits came from a non-kD24FS8
// source (such as color or unorm24).
inline constexpr bool ShouldTransferMarkFloat24GuestPrecision(
    bool host_depth_encoding_different, bool has_resolve_clear_cutout,
    bool dest_is_d24fs8, bool depth_bits_target_is_d24fs8) {
  return host_depth_encoding_different && !has_resolve_clear_cutout &&
         dest_is_d24fs8 && !depth_bits_target_is_d24fs8;
}

// Combined per-draw decision (global depth_float24_convert_in_pixel_shader OR
// per-range float24_guest_precision). Note: callers using global mode still
// apply ShouldConvertDepthToFloat24ForDepthState for global depth-state skips.
inline constexpr bool ShouldRangeDrawConvertDepthToFloat24(
    bool range_draw_converted, bool depth_test_enable,
    bool depth_float24_round, uint32_t zfunc) {
  return range_draw_converted && depth_test_enable &&
         !IsDepthTestFloat24PrecisionIndependent(depth_float24_round, zfunc);
}

}  // namespace depth_float24
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_DEPTH_FLOAT24_RANGE_H_
