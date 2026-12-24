// The 2-bit alpha of a 7e3 render target after blending on the console, and in the
// 2-bit companion image on the host, for v060_alpha_7e3_companion_test.cc and
// v060_color_output_test.cc.

#ifndef V060_ALPHA_7E3_CONSOLE_H_
#define V060_ALPHA_7E3_CONSOLE_H_

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "third_party/Vulkan-Headers/include/vulkan/vulkan_core.h"

namespace alpha_7e3_console {

// The source alpha is in the 16-bit fixed point, 1024 for 1, and so is the
// 2-bit destination when it's read. Xenia Edge publishes only the steps found
// for the companion, not this arithmetic: it's the one in integers giving all of
// the results of those steps, with the exceptions the comments there list.
inline uint32_t Blend(VkBlendFactor src_factor, VkBlendFactor dst_factor,
                      VkBlendOp op, uint32_t src, uint32_t dst_2) {
  constexpr uint32_t kDestination[] = {0, 341, 683, 1024};
  const uint32_t dst = kDestination[dst_2];
  const uint32_t src_term =
      src_factor == VK_BLEND_FACTOR_SRC_ALPHA ? (src * src + 128) >> 10 : src;
  uint32_t dst_term = 0;
  if (dst_factor == VK_BLEND_FACTOR_ONE) {
    dst_term = dst;
  } else if (dst_factor == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA) {
    dst_term = ((1024 - src) * dst + 512) >> 10;
  }
  uint32_t result = src_term + dst_term;
  if (op == VK_BLEND_OP_MIN) {
    result = std::min(src_term, dst_term);
  } else if (op == VK_BLEND_OP_MAX) {
    result = std::max(src_term, dst_term);
  }
  return std::min(result, UINT32_C(1023)) >> 8;
}

// In thirds, before the rounding to the 2 bits.
template <typename BlendState>
double BlendOnHost(bool blend_enable, const BlendState& blend, double src,
                   uint32_t dst_2, double constant) {
  src = std::clamp(src, 0.0, 1.0);
  const double dst = dst_2 / 3.0;
  if (!blend_enable) {
    return src * 3.0;
  }
  const auto factor = [&](VkBlendFactor f) {
    switch (f) {
      case VK_BLEND_FACTOR_ZERO:
        return 0.0;
      case VK_BLEND_FACTOR_ONE:
        return 1.0;
      case VK_BLEND_FACTOR_SRC_ALPHA:
        return src;
      case VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA:
        return 1.0 - src;
      case VK_BLEND_FACTOR_DST_ALPHA:
        return dst;
      case VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA:
        return 1.0 - dst;
      case VK_BLEND_FACTOR_CONSTANT_ALPHA:
        return constant;
      default:
        return double(NAN);
    }
  };
  switch (blend.alphaBlendOp) {
    case VK_BLEND_OP_ADD:
      return std::clamp(src * factor(blend.srcAlphaBlendFactor) +
                            dst * factor(blend.dstAlphaBlendFactor),
                        0.0, 1.0) *
             3.0;
    case VK_BLEND_OP_MIN:
      return std::min(src, dst) * 3.0;
    case VK_BLEND_OP_MAX:
      return std::max(src, dst) * 3.0;
    default:
      return double(NAN);
  }
}

// The ways of blending with the truncated result in the companion.
struct Case {
  const char* name;
  bool blend_enable;
  VkBlendFactor src_factor;
  VkBlendFactor dst_factor;
  VkBlendOp op;
  bool constant_used;
};
inline constexpr Case kCases[] = {
    {"unblended", false, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO,
     VK_BLEND_OP_ADD, false},
    {"1, 0", true, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD,
     false},
    {"src, 1 - src", true, VK_BLEND_FACTOR_SRC_ALPHA,
     VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, false},
    {"src, 1 - src, constant used", true, VK_BLEND_FACTOR_SRC_ALPHA,
     VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, true},
    {"1, 1 - src", true, VK_BLEND_FACTOR_ONE,
     VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, false},
    {"src, 0", true, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ZERO,
     VK_BLEND_OP_ADD, false},
    {"min", true, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_MIN,
     false},
    {"max", true, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_MAX,
     false},
};

// Where no source of the companion gives all the results.
inline uint32_t GetKnownDifference(const Case& blend_case, uint32_t src,
                                   uint32_t dst_2, uint32_t console) {
  if (blend_case.constant_used && !dst_2 && src >= 724 && src <= 792) {
    return 1;
  }
  if (blend_case.op == VK_BLEND_OP_ADD &&
      blend_case.src_factor == VK_BLEND_FACTOR_ONE &&
      blend_case.dst_factor == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA &&
      dst_2 == 2 && (src == 254 || src == 255)) {
    return 2;
  }
  return console;
}

}  // namespace alpha_7e3_console

#endif  // V060_ALPHA_7E3_CONSOLE_H_
