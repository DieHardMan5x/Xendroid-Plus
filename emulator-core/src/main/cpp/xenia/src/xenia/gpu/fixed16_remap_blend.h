/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_FIXED16_REMAP_BLEND_H_
#define XENIA_GPU_FIXED16_REMAP_BLEND_H_

#include <cstdint>

#include "xenia/gpu/gpu_accuracy_helpers.h"
#include "xenia/gpu/registers.h"
#include "xenia/gpu/xenos.h"

// Host render targets store the -32...32 of the 16-bit fixed formats remapped
// to the -1...1 of SNORM (snorm16_render_target_full_range) by scaling the
// pixel shader output. Blending also takes that output as a factor, where the
// remap makes it 32 times too small. Pure logic for undoing that, for
// snorm16_full_range_blending (has207/xenia-edge 84cebe4e0 and f5540028d).

namespace xe {
namespace gpu {
namespace fixed16_remap {

// From the guest value to the one stored on the host, and back. -32 is folded
// into -32767/1024.
inline constexpr float kRemap = 1024.0f / 32767.0f;
inline constexpr float kUndoRemap = 32767.0f / 1024.0f;

// Whether the alpha in the pixel shader output needs the remap the color has.
// An alpha the target doesn't store is only a blend factor.
inline constexpr bool IsAlphaRemapped(xenos::ColorRenderTargetFormat format,
                                      uint32_t rt_write_mask) {
  return format == xenos::ColorRenderTargetFormat::k_16_16_16_16 &&
         (rt_write_mask & 0b1000) != 0;
}

inline constexpr bool IsMinMax(xenos::BlendOp op) {
  return op == xenos::BlendOp::kMin || op == xenos::BlendOp::kMax;
}

// Whether the host blending of a remapped target takes the source color or
// alpha as a factor.
inline constexpr bool BlendEquationTakesSource(xenos::BlendOp op,
                                               xenos::BlendFactor src_factor,
                                               xenos::BlendFactor dst_factor,
                                               bool is_alpha) {
  // The factors of the host's MIN and MAX are ignored.
  if (IsMinMax(op)) {
    return false;
  }
  constexpr auto is_source = [](xenos::BlendFactor factor) {
    return factor == xenos::BlendFactor::kSrcColor ||
           factor == xenos::BlendFactor::kOneMinusSrcColor ||
           factor == xenos::BlendFactor::kSrcAlpha ||
           factor == xenos::BlendFactor::kOneMinusSrcAlpha;
  };
  if (is_source(src_factor) || is_source(dst_factor)) {
    return true;
  }
  // The pipeline cache turns s * (1 - d) + d into s + d * (1 - s) for these
  // targets. In the alpha equation, a color factor is the alpha one.
  return ShouldRewriteRemapped16BitAddBlend(
             true, xenos::BlendOp::kAdd, xenos::BlendFactor::kOne,
             xenos::BlendFactor::kOneMinusDstColor, op, src_factor,
             dst_factor) ||
         (is_alpha && ShouldRewriteRemapped16BitAddBlend(
                          true, xenos::BlendOp::kAdd, xenos::BlendFactor::kOne,
                          xenos::BlendFactor::kOneMinusDstAlpha, op, src_factor,
                          dst_factor));
}

struct RemappedOutputs {
  bool color;
  bool alpha;
};

// Which parts of the pixel shader output are to be remapped. A source factor
// taking the destination, which is stored remapped, needs the source without
// the remap for their product to be in the stored units.
inline RemappedOutputs GetRemappedOutputs(xenos::ColorRenderTargetFormat format,
                                          reg::RB_BLENDCONTROL blend_control,
                                          uint32_t rt_write_mask) {
  const bool has_alpha =
      format == xenos::ColorRenderTargetFormat::k_16_16_16_16;
  const auto takes_destination = [has_alpha](xenos::BlendOp op,
                                             xenos::BlendFactor factor,
                                             bool is_alpha) {
    if (IsMinMax(op)) {
      return false;
    }
    // In the alpha equation, a color factor is the alpha one.
    if (factor == xenos::BlendFactor::kDstAlpha ||
        (is_alpha && factor == xenos::BlendFactor::kDstColor)) {
      return has_alpha;
    }
    return factor == xenos::BlendFactor::kDstColor;
  };
  return {!takes_destination(blend_control.color_comb_fcn,
                             blend_control.color_srcblend, false),
          IsAlphaRemapped(format, rt_write_mask) &&
              !takes_destination(blend_control.alpha_comb_fcn,
                                 blend_control.alpha_srcblend, true)};
}

// Whether the pixel shader needs a second output for render target 0, with the
// source without the remap, for the blend factors to take the source from. The
// host allows that only if it's the only target written.
inline bool NeedsDualSourceBlend(uint32_t normalized_color_mask,
                                 reg::RB_BLENDCONTROL blend_control) {
  if (!(normalized_color_mask & 0b1111) || (normalized_color_mask >> 4)) {
    return false;
  }
  return BlendEquationTakesSource(blend_control.color_comb_fcn,
                                  blend_control.color_srcblend,
                                  blend_control.color_destblend, false) ||
         BlendEquationTakesSource(blend_control.alpha_comb_fcn,
                                  blend_control.alpha_srcblend,
                                  blend_control.alpha_destblend, true);
}

}  // namespace fixed16_remap
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_FIXED16_REMAP_BLEND_H_
