// Blending of the 16-bit fixed render targets stored on the host remapped to
// SNORM (snorm16_full_range_blending, has207/xenia-edge 84cebe4e0 and
// f5540028d): which draws need the source without the remap as the blend factor
// (xenia/gpu/fixed16_remap_blend.h), and which blend factors take it on Vulkan
// (xenia/gpu/vulkan/vulkan_blend_state.h). What the pixel shader writes is
// checked in v060_color_output_test.cc.

#include "v060_test_cvars.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "xenia/gpu/fixed16_remap_blend.h"
#include "xenia/gpu/vulkan/vulkan_blend_state.h"

namespace {

using xe::gpu::fixed16_remap::IsAlphaRemapped;
using xe::gpu::fixed16_remap::NeedsDualSourceBlend;
using xe::gpu::reg::RB_BLENDCONTROL;
using xe::gpu::xenos::BlendFactor;
using xe::gpu::xenos::BlendOp;
using xe::gpu::xenos::ColorRenderTargetFormat;

int g_failures = 0;

#define CHECK(condition)                                                  \
  do {                                                                    \
    if (!(condition)) {                                                   \
      std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                                       \
    }                                                                     \
  } while (0)

RB_BLENDCONTROL Blend(BlendFactor color_src, BlendFactor color_dst,
                      BlendOp color_op = BlendOp::kAdd,
                      BlendFactor alpha_src = BlendFactor::kOne,
                      BlendFactor alpha_dst = BlendFactor::kZero,
                      BlendOp alpha_op = BlendOp::kAdd) {
  RB_BLENDCONTROL blend;
  blend.value = 0;
  blend.color_srcblend = color_src;
  blend.color_destblend = color_dst;
  blend.color_comb_fcn = color_op;
  blend.alpha_srcblend = alpha_src;
  blend.alpha_destblend = alpha_dst;
  blend.alpha_comb_fcn = alpha_op;
  return blend;
}

RB_BLENDCONTROL AlphaBlend(BlendFactor src, BlendFactor dst,
                           BlendOp op = BlendOp::kAdd) {
  return Blend(BlendFactor::kOne, BlendFactor::kZero, BlendOp::kAdd, src, dst,
               op);
}

void TestAlphaRemap() {
  // Only the alpha which the target stores is remapped.
  CHECK(IsAlphaRemapped(ColorRenderTargetFormat::k_16_16_16_16, 0b1111));
  CHECK(IsAlphaRemapped(ColorRenderTargetFormat::k_16_16_16_16, 0b1000));
  CHECK(!IsAlphaRemapped(ColorRenderTargetFormat::k_16_16_16_16, 0b0111));
  CHECK(!IsAlphaRemapped(ColorRenderTargetFormat::k_16_16_16_16, 0));
  // No alpha, though the components not in the format are in the write mask.
  CHECK(!IsAlphaRemapped(ColorRenderTargetFormat::k_16_16, 0b1111));
}

void TestRemappedOutputs() {
  const auto remapped = [](RB_BLENDCONTROL blend, uint32_t write_mask = 0b1111,
                           ColorRenderTargetFormat format =
                               ColorRenderTargetFormat::k_16_16_16_16) {
    const xe::gpu::fixed16_remap::RemappedOutputs outputs =
        xe::gpu::fixed16_remap::GetRemappedOutputs(format, blend, write_mask);
    return uint32_t(outputs.color) | (uint32_t(outputs.alpha) << 1);
  };
  constexpr uint32_t kNone = 0b00, kColor = 0b01, kAlpha = 0b10, kBoth = 0b11;
  // Not multiplied by the destination.
  CHECK(remapped(Blend(BlendFactor::kOne, BlendFactor::kZero)) == kBoth);
  CHECK(remapped(Blend(BlendFactor::kSrcAlpha, BlendFactor::kDstColor)) ==
        kBoth);
  CHECK(remapped(Blend(BlendFactor::kOne, BlendFactor::kZero), 0b0111) ==
        kColor);
  // Remapped destination * source as it is, separately for the color and the
  // alpha.
  CHECK(remapped(Blend(BlendFactor::kDstColor, BlendFactor::kZero)) == kAlpha);
  CHECK(remapped(Blend(BlendFactor::kDstAlpha, BlendFactor::kOne)) == kAlpha);
  CHECK(remapped(AlphaBlend(BlendFactor::kDstAlpha, BlendFactor::kZero)) ==
        kColor);
  // The alpha one, in the alpha equation.
  CHECK(remapped(AlphaBlend(BlendFactor::kDstColor, BlendFactor::kZero)) ==
        kColor);
  CHECK(remapped(Blend(BlendFactor::kDstColor, BlendFactor::kZero,
                       BlendOp::kAdd, BlendFactor::kDstAlpha)) == kNone);
  // MIN and MAX have no factors.
  CHECK(remapped(Blend(BlendFactor::kDstColor, BlendFactor::kDstColor,
                       BlendOp::kMin)) == kBoth);
  // The destination alpha of 16_16 is 1, and it stores no alpha.
  CHECK(remapped(Blend(BlendFactor::kDstAlpha, BlendFactor::kZero), 0b0011,
                 ColorRenderTargetFormat::k_16_16) == kColor);
  CHECK(remapped(Blend(BlendFactor::kDstColor, BlendFactor::kZero), 0b0011,
                 ColorRenderTargetFormat::k_16_16) == kNone);
}

void TestSourceFactors() {
  for (BlendFactor source :
       {BlendFactor::kSrcColor, BlendFactor::kOneMinusSrcColor,
        BlendFactor::kSrcAlpha, BlendFactor::kOneMinusSrcAlpha}) {
    CHECK(NeedsDualSourceBlend(0xF, Blend(source, BlendFactor::kZero)));
    CHECK(NeedsDualSourceBlend(0xF, Blend(BlendFactor::kOne, source)));
    CHECK(NeedsDualSourceBlend(
        0xF, Blend(BlendFactor::kOne, source, BlendOp::kRevSubtract)));
    CHECK(NeedsDualSourceBlend(0xF, AlphaBlend(source, BlendFactor::kZero)));
    CHECK(NeedsDualSourceBlend(0xF, AlphaBlend(BlendFactor::kOne, source)));
    // MIN and MAX have no factors on the host.
    CHECK(!NeedsDualSourceBlend(
        0xF, Blend(source, BlendFactor::kOne, BlendOp::kMin)));
    CHECK(!NeedsDualSourceBlend(
        0xF, Blend(source, BlendFactor::kOne, BlendOp::kMax)));
    CHECK(!NeedsDualSourceBlend(
        0xF, AlphaBlend(source, BlendFactor::kOne, BlendOp::kMax)));
  }
  for (BlendFactor other :
       {BlendFactor::kZero, BlendFactor::kOne, BlendFactor::kDstColor,
        BlendFactor::kDstAlpha, BlendFactor::kConstantColor,
        BlendFactor::kOneMinusConstantAlpha}) {
    CHECK(!NeedsDualSourceBlend(0xF, Blend(other, other)));
    CHECK(!NeedsDualSourceBlend(0xF, AlphaBlend(other, other)));
  }
}

void TestRewrittenAdditiveBlend() {
  // s * (1 - d) + d becomes s + d * (1 - s) for these targets.
  CHECK(NeedsDualSourceBlend(
      0xF, Blend(BlendFactor::kOneMinusDstColor, BlendFactor::kOne)));
  CHECK(NeedsDualSourceBlend(
      0xF, AlphaBlend(BlendFactor::kOneMinusDstAlpha, BlendFactor::kOne)));
  CHECK(NeedsDualSourceBlend(
      0xF, AlphaBlend(BlendFactor::kOneMinusDstColor, BlendFactor::kOne)));
  // Not the same operation.
  CHECK(!NeedsDualSourceBlend(
      0xF, Blend(BlendFactor::kOneMinusDstAlpha, BlendFactor::kOne)));
  CHECK(!NeedsDualSourceBlend(
      0xF, Blend(BlendFactor::kOneMinusDstColor, BlendFactor::kZero)));
  CHECK(
      !NeedsDualSourceBlend(0xF, Blend(BlendFactor::kOneMinusDstColor,
                                       BlendFactor::kOne, BlendOp::kSubtract)));
}

void TestOnlyRenderTarget0() {
  const RB_BLENDCONTROL blend =
      Blend(BlendFactor::kSrcAlpha, BlendFactor::kOneMinusSrcAlpha);
  CHECK(NeedsDualSourceBlend(0x0007, blend));
  CHECK(!NeedsDualSourceBlend(0x0000, blend));
  // Dual-source blending is limited to one output.
  CHECK(!NeedsDualSourceBlend(0x00FF, blend));
  CHECK(!NeedsDualSourceBlend(0x100F, blend));
  CHECK(!NeedsDualSourceBlend(0x00F0, blend));
}

void TestVulkanFactors() {
  VkPipelineColorBlendAttachmentState pipeline_blend = {};
  pipeline_blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
  pipeline_blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  pipeline_blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
  pipeline_blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_DST_ALPHA;
  xe::gpu::vulkan::MakeBlendDualSource(pipeline_blend);
  CHECK(pipeline_blend.srcColorBlendFactor == VK_BLEND_FACTOR_SRC1_ALPHA);
  CHECK(pipeline_blend.dstColorBlendFactor ==
        VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA);
  CHECK(pipeline_blend.srcAlphaBlendFactor == VK_BLEND_FACTOR_ONE);
  CHECK(pipeline_blend.dstAlphaBlendFactor == VK_BLEND_FACTOR_DST_ALPHA);

  VkColorBlendEquationEXT dynamic_blend = {};
  dynamic_blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
  dynamic_blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
  dynamic_blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_CONSTANT_ALPHA;
  dynamic_blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
  xe::gpu::vulkan::MakeBlendDualSource(dynamic_blend);
  CHECK(dynamic_blend.srcColorBlendFactor == VK_BLEND_FACTOR_SRC1_COLOR);
  CHECK(dynamic_blend.dstColorBlendFactor ==
        VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR);
  CHECK(dynamic_blend.srcAlphaBlendFactor == VK_BLEND_FACTOR_CONSTANT_ALPHA);
  CHECK(dynamic_blend.dstAlphaBlendFactor == VK_BLEND_FACTOR_ZERO);

  // For the placeholder shaders, every guest equation as it was.
  for (uint32_t i = VK_BLEND_FACTOR_ZERO;
       i <= VK_BLEND_FACTOR_SRC_ALPHA_SATURATE; ++i) {
    for (uint32_t j = VK_BLEND_FACTOR_ZERO;
         j <= VK_BLEND_FACTOR_SRC_ALPHA_SATURATE; ++j) {
      VkColorBlendEquationEXT blend = {};
      blend.srcColorBlendFactor = blend.dstAlphaBlendFactor = VkBlendFactor(i);
      blend.dstColorBlendFactor = blend.srcAlphaBlendFactor = VkBlendFactor(j);
      for (bool dual_source : {false, true}) {
        VkColorBlendEquationEXT single_source_blend = blend;
        if (dual_source) {
          xe::gpu::vulkan::MakeBlendDualSource(single_source_blend);
        }
        xe::gpu::vulkan::MakeBlendSingleSource(single_source_blend);
        CHECK(!std::memcmp(&single_source_blend, &blend, sizeof(blend)));
      }
    }
  }
}

}  // namespace

int main() {
  TestAlphaRemap();
  TestRemappedOutputs();
  TestSourceFactors();
  TestRewrittenAdditiveBlend();
  TestOnlyRenderTarget0();
  TestVulkanFactors();
  if (g_failures) {
    std::printf("v060_fixed16_remap_blend_test: %d failures\n", g_failures);
    return 1;
  }
  std::printf("v060_fixed16_remap_blend_test: ok\n");
  return 0;
}
