/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_FLOAT16_UNORM_VIEW_H_
#define XENIA_GPU_FLOAT16_UNORM_VIEW_H_

#include <cstdint>

#include "xenia/gpu/registers.h"
#include "xenia/gpu/xenos.h"

// The Xenos float16 has no infinity or NaN, exponent 31 is an ordinary one with
// values up to 131008. The host float16 can't store those, and rounds
// differently between drivers. With vulkan_exact_render_target_colors, draws
// that write a 16-bit float render target without blending attach it through a
// 16-bit unorm view, and the pixel shader gives it the Xenos float16 bits
// divided by 65535 (has207/xenia-edge ffb1ba0eb). Pure logic of that, without
// the objects of the host.

namespace xe {
namespace gpu {
namespace float16_unorm {

// How the 4-bit color formats of a render pass key tell that a render target is
// attached through the unorm view: with values the guest has no color format
// for. The key has no free bits.
inline constexpr xenos::ColorRenderTargetFormat kView_16_16 =
    xenos::ColorRenderTargetFormat(8);
inline constexpr xenos::ColorRenderTargetFormat kView_16_16_16_16 =
    xenos::ColorRenderTargetFormat(9);

inline constexpr bool IsUnormView(xenos::ColorRenderTargetFormat view_format) {
  return view_format == kView_16_16 || view_format == kView_16_16_16_16;
}

// The unorm view of a render target of the guest format, or the same format if
// it has none.
inline constexpr xenos::ColorRenderTargetFormat GetUnormView(
    xenos::ColorRenderTargetFormat format) {
  switch (format) {
    case xenos::ColorRenderTargetFormat::k_16_16_FLOAT:
      return kView_16_16;
    case xenos::ColorRenderTargetFormat::k_16_16_16_16_FLOAT:
      return kView_16_16_16_16;
    default:
      return format;
  }
}

// 1 * source + 0 * destination for both the color and the alpha.
inline constexpr bool IsBlendingDisabled(uint32_t rb_blendcontrol) {
  return (rb_blendcontrol & UINT32_C(0x1FFF1FFF)) == UINT32_C(0x00010001);
}

// The view a draw needs for a render target of the guest format.
// previous_view_format is the one in the same slot of the previous render pass.
// A draw not writing the render target keeps it, as changing the view restarts
// the render pass, which is a store and a load of the tiles of a mobile GPU.
// is_alpha_for_coverage is whether the host's alpha to coverage takes the alpha
// from the output of the pixel shader for this render target, which is not the
// alpha with the unorm view (and is 0 for k_16_16_FLOAT).
inline constexpr xenos::ColorRenderTargetFormat GetDrawViewFormat(
    xenos::ColorRenderTargetFormat format, uint32_t rt_write_mask,
    uint32_t rb_blendcontrol,
    xenos::ColorRenderTargetFormat previous_view_format,
    bool is_alpha_for_coverage) {
  if (is_alpha_for_coverage) {
    return format;
  }
  const xenos::ColorRenderTargetFormat unorm_view = GetUnormView(format);
  if (!rt_write_mask) {
    return previous_view_format == unorm_view ? unorm_view : format;
  }
  return IsBlendingDisabled(rb_blendcontrol) ? unorm_view : format;
}

}  // namespace float16_unorm
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_FLOAT16_UNORM_VIEW_H_
