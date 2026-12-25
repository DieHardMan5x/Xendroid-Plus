/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_GPU_ACCURACY_HELPERS_H_
#define XENIA_GPU_GPU_ACCURACY_HELPERS_H_

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace xe {
namespace gpu {

// d4406a27a: When MipMinLevel > MipMaxLevel, Xenos clamps LOD to MipMaxLevel
// rather than expanding MipMaxLevel upward.
inline constexpr uint32_t ClampMipMinToMax(uint32_t fetch_mip_min,
                                           uint32_t mip_max_level) noexcept {
  return std::min(fetch_mip_min, mip_max_level);
}

// 96ae4318c: Applies [0, 1) fractional pixel offset into post-clip host
// VkViewport xy_offset_fraction while adjusting delta_unscaled before
// ndc_offset computation.
inline float ExtractFractionalViewportOriginOffset(
    bool apply_fractional_origin, int32_t axis_0_int,
    float axis_max_unscaled_float, uint32_t axis_resolution_scale,
    float& delta_unscaled_inout) noexcept {
  if (!apply_fractional_origin) {
    return 0.0f;
  }
  const float frac = delta_unscaled_inout - std::floor(delta_unscaled_inout);
  if (frac > 0.0f && frac < 1.0f &&
      float(axis_0_int) + frac <= axis_max_unscaled_float) {
    delta_unscaled_inout -= frac;
    return frac * float(axis_resolution_scale);
  }
  return 0.0f;
}

// 4044b6c46: Predicate + pure value helper for rewriting additive
// s*(1-d) + d*1 on remapped 16-bit SNORM render targets to s*1 + d*(1-s).
template <typename BlendFactorT, typename BlendOpT>
inline constexpr bool ShouldRewriteRemapped16BitAddBlend(
    bool is_remapped_16bit, BlendOpT add_op, BlendFactorT one_factor,
    BlendFactorT one_minus_dst_factor, BlendOpT op, BlendFactorT src,
    BlendFactorT dst) noexcept {
  return is_remapped_16bit && op == add_op && src == one_minus_dst_factor &&
         dst == one_factor;
}

// cbefe2b6e: Among aliased active color render targets sharing the same EDRAM
// base, keep the highest-index target written on every shader path; if none is
// unconditional in the group, keep the lowest-index target.
inline uint32_t ResolveAliasedColorRenderTargetsMaskFromBases(
    uint32_t normalized_color_mask, const uint32_t edram_bases[4],
    uint32_t writes_color_targets_on_every_path) noexcept {
  uint32_t active_rts = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    if (normalized_color_mask & (uint32_t(0b1111) << (4 * i))) {
      active_rts |= uint32_t(1) << i;
    }
  }
  if ((active_rts & (active_rts - 1)) == 0) {
    return normalized_color_mask;
  }

  uint32_t resolved_mask = normalized_color_mask;
  uint32_t handled = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    if (!(active_rts & (uint32_t(1) << i)) || (handled & (uint32_t(1) << i))) {
      continue;
    }
    uint32_t group = uint32_t(1) << i;
    for (uint32_t j = i + 1; j < 4; ++j) {
      if ((active_rts & (uint32_t(1) << j)) && edram_bases[j] == edram_bases[i]) {
        group |= uint32_t(1) << j;
      }
    }
    handled |= group;
    if ((group & (group - 1)) == 0) {
      continue;
    }
    uint32_t winner = i;
    const uint32_t unconditional_in_group =
        group & writes_color_targets_on_every_path;
    if (unconditional_in_group) {
      for (uint32_t k = 4; k-- > 0;) {
        if (unconditional_in_group & (uint32_t(1) << k)) {
          winner = k;
          break;
        }
      }
    }
    const uint32_t drop = group & ~(uint32_t(1) << winner);
    for (uint32_t k = 0; k < 4; ++k) {
      if (drop & (uint32_t(1) << k)) {
        resolved_mask &= ~(uint32_t(0b1111) << (4 * k));
      }
    }
  }
  return resolved_mask;
}

}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_GPU_ACCURACY_HELPERS_H_
