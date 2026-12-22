/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_GPU_RB_VFETCH_HELPERS_H_
#define XENIA_GPU_GPU_RB_VFETCH_HELPERS_H_

#include <cstdint>

#include "xenia/gpu/xenos.h"

namespace xe {
namespace gpu {
namespace rb_vfetch {

// -----------------------------------------------------------------------------
// 1. Exact Normalized Vertex Fetch (49a63c978 + kNoZero signed RF mode).
// -----------------------------------------------------------------------------

// Returns the magnitude bit width used by NormalizedToFloat: signed
// kZeroClampMinusOne normalizes a (width - 1)-bit magnitude against
// 2^(width - 1) - 1, while unsigned and signed kNoZero normalize a width-bit
// magnitude (|2*v + 1| for kNoZero) against 2^width - 1.
inline constexpr uint32_t GetNormalizedMagnitudeBits(uint32_t width,
                                                     bool is_signed,
                                                     bool is_signed_no_zero) {
  return (is_signed && !is_signed_no_zero) ? (width - 1u) : width;
}

// Pre-computes bit-exact mantissa repeat parameters for NormalizedToFloat.
inline constexpr void ComputeNormalizedRepeatParams(
    uint32_t bits, uint32_t& magnitude_max_out, uint32_t& msb_max_out,
    uint32_t& exponent_bias_out, uint32_t& repeat_multiplier_out,
    uint32_t& repeat_shift_out) {
  magnitude_max_out = UINT32_MAX >> (32u - bits);
  msb_max_out = bits - 1u;
  exponent_bias_out = 126u - bits;
  int32_t shift = 24 - int32_t(bits);
  repeat_multiplier_out = 0;
  for (; shift >= 0; shift -= int32_t(bits)) {
    repeat_multiplier_out |= UINT32_C(1) << shift;
  }
  repeat_shift_out = uint32_t(-shift);
}

// -----------------------------------------------------------------------------
// 2. 7e3 Packing & Raw Resolve Copy (e4254f50f).
// -----------------------------------------------------------------------------

inline constexpr float kSevenE3MaxRgb = 31.875f;
inline constexpr float kSevenE3AlphaSteps = 3.0f;

// A raw copy takes the EDRAM bits as they are, like a depth copy, into a
// destination of the same size (e4254f50f).
inline constexpr bool ShouldUseRawResolveCopy(xenos::CopyCommand copy_command,
                                              uint32_t dest_bits_per_pixel,
                                              bool source_is_64bpp) {
  return copy_command == xenos::CopyCommand::kRaw &&
         dest_bits_per_pixel == (source_is_64bpp ? 64u : 32u);
}

// -----------------------------------------------------------------------------
// 3. Resolution Scale Texel Fraction & Guest Pixel Center Parameters
//    (cf9e44bbb + a5a0d29ea).
// -----------------------------------------------------------------------------

inline constexpr float kGuestPixelCenterHalfOffset = 0.5f;
inline constexpr float kHostPixelTexelFractionTolerance = 1.0f / 64.0f;

inline constexpr float ComputeScaledAxisInv(uint32_t axis_scale) {
  return 1.0f / static_cast<float>(axis_scale);
}

}  // namespace rb_vfetch
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_GPU_RB_VFETCH_HELPERS_H_
