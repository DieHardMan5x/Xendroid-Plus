/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_VULKAN_VULKAN_BLEND_STATE_H_
#define XENIA_GPU_VULKAN_VULKAN_BLEND_STATE_H_

// The same configuration of the headers as in xenia/ui/vulkan/vulkan_api.h,
// which can't be included here, as this also is for host tests.
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#ifndef VK_ENABLE_BETA_EXTENSIONS
#define VK_ENABLE_BETA_EXTENSIONS
#endif
#include "third_party/Vulkan-Headers/include/vulkan/vulkan_core.h"
#include "xenia/gpu/alpha_7e3_companion.h"

// Blend state changes shared by the static state of the pipelines and the
// dynamic state (VK_EXT_extended_dynamic_state3 and VK_EXT_shader_object).

namespace xe {
namespace gpu {
namespace vulkan {

// The factor taking the source from the output of the pixel shader at index 1
// instead of index 0.
inline constexpr VkBlendFactor GetDualSourceBlendFactor(VkBlendFactor factor) {
  switch (factor) {
    case VK_BLEND_FACTOR_SRC_COLOR:
      return VK_BLEND_FACTOR_SRC1_COLOR;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR:
      return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
    case VK_BLEND_FACTOR_SRC_ALPHA:
      return VK_BLEND_FACTOR_SRC1_ALPHA;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA:
      return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
    default:
      return factor;
  }
}

// For both VkPipelineColorBlendAttachmentState and VkColorBlendEquationEXT.
template <typename BlendState>
constexpr void MakeBlendDualSource(BlendState& blend) {
  blend.srcColorBlendFactor =
      GetDualSourceBlendFactor(blend.srcColorBlendFactor);
  blend.dstColorBlendFactor =
      GetDualSourceBlendFactor(blend.dstColorBlendFactor);
  blend.srcAlphaBlendFactor =
      GetDualSourceBlendFactor(blend.srcAlphaBlendFactor);
  blend.dstAlphaBlendFactor =
      GetDualSourceBlendFactor(blend.dstAlphaBlendFactor);
}

// Undoes MakeBlendDualSource, for a pixel shader without the output at index 1
// (a placeholder) drawing with the dynamic state of the guest's one. The guest
// itself has no factors taking the source from index 1.
template <typename BlendState>
constexpr void MakeBlendSingleSource(BlendState& blend) {
  for (VkBlendFactor* factor :
       {&blend.srcColorBlendFactor, &blend.dstColorBlendFactor,
        &blend.srcAlphaBlendFactor, &blend.dstAlphaBlendFactor}) {
    for (VkBlendFactor index_0_factor :
         {VK_BLEND_FACTOR_SRC_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR,
          VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA}) {
      if (*factor == GetDualSourceBlendFactor(index_0_factor)) {
        *factor = index_0_factor;
        break;
      }
    }
  }
}

// For an attachment where only the alpha is written, like another one's (the
// 2-bit companions of the 7e3 render targets), without factors for the color.
template <typename BlendState>
constexpr void MakeBlendAlphaOnly(BlendState& blend) {
  blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
  blend.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
  blend.colorBlendOp = VK_BLEND_OP_ADD;
}

// Whether the constant is a factor. All the attachments have the same one. MIN
// and MAX have no factors.
template <typename BlendState>
constexpr bool IsBlendingWithConstant(const BlendState& blend) {
  const auto is_constant = [](VkBlendFactor factor) {
    return factor == VK_BLEND_FACTOR_CONSTANT_COLOR ||
           factor == VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR ||
           factor == VK_BLEND_FACTOR_CONSTANT_ALPHA ||
           factor == VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
  };
  return is_constant(blend.srcColorBlendFactor) ||
         is_constant(blend.dstColorBlendFactor) ||
         is_constant(blend.srcAlphaBlendFactor) ||
         is_constant(blend.dstAlphaBlendFactor);
}

// How the 2-bit companion of a 7e3 render target blending the alpha like this
// gives the truncated result. Doesn't depend on the write mask, which may be
// known only when drawing.
template <typename BlendState>
constexpr alpha_7e3::CompanionBlend GetAlpha7e3CompanionBlend(
    bool blend_enable, const BlendState& blend, bool is_constant_used) {
  using alpha_7e3::CompanionBlend;
  if (!blend_enable) {
    return CompanionBlend::kTruncated;
  }
  // A color factor is the same as the alpha one for the alpha.
  const VkBlendFactor src = blend.srcAlphaBlendFactor;
  const VkBlendFactor dst = blend.dstAlphaBlendFactor;
  const bool is_src_alpha = src == VK_BLEND_FACTOR_SRC_ALPHA ||
                            src == VK_BLEND_FACTOR_SRC_COLOR;
  switch (blend.alphaBlendOp) {
    case VK_BLEND_OP_ADD:
      if (dst == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA ||
          dst == VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR) {
        if (is_src_alpha) {
          return is_constant_used ? CompanionBlend::kSrcAlpha
                                  : CompanionBlend::kSrcAlphaConstant;
        }
        if (src == VK_BLEND_FACTOR_ONE) {
          return CompanionBlend::kPremultiplied;
        }
      } else if (dst == VK_BLEND_FACTOR_ZERO) {
        if (is_src_alpha) {
          return CompanionBlend::kSrcAlphaOnly;
        }
        if (src == VK_BLEND_FACTOR_ONE) {
          return CompanionBlend::kTruncated;
        }
      }
      break;
    case VK_BLEND_OP_MIN:
    case VK_BLEND_OP_MAX:
      // The factors are ignored here, but not on the console. With the source
      // alpha factor, the shader may have applied it already, and the factor is
      // 1 here then.
      if (src == VK_BLEND_FACTOR_ONE && dst == VK_BLEND_FACTOR_ONE) {
        return CompanionBlend::kTruncated;
      }
      break;
    default:
      break;
  }
  return CompanionBlend::kGuest;
}

// The blending of a companion, from that of its render target.
template <typename BlendState>
constexpr void MakeAlpha7e3CompanionBlend(
    BlendState& blend, alpha_7e3::CompanionBlend companion_blend) {
  MakeBlendAlphaOnly(blend);
  switch (companion_blend) {
    case alpha_7e3::CompanionBlend::kSrcAlpha:
    case alpha_7e3::CompanionBlend::kSrcAlphaOnly:
      blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
      break;
    case alpha_7e3::CompanionBlend::kSrcAlphaConstant:
      blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
      blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_CONSTANT_ALPHA;
      break;
    case alpha_7e3::CompanionBlend::kPremultiplied:
      blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_DST_ALPHA;
      break;
    default:
      break;
  }
}

}  // namespace vulkan
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_VULKAN_VULKAN_BLEND_STATE_H_
