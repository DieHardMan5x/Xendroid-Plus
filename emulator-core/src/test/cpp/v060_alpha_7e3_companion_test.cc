// The decisions about the 2-bit alpha companions of the 7e3 render targets
// (vulkan_7e3_alpha_companion, has207/xenia-edge e43f102a8), used by the Vulkan
// render target and pipeline caches: which of the two images has the current
// alpha, whether the device can have companions, where they're attached, how
// they're blended, and which rows a resolve needs copied back. What the shaders
// give to the companions is checked in v060_color_output_test.cc.

#include "v060_test_cvars.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>

#include "xenia/gpu/alpha_7e3_companion.h"
#include "xenia/gpu/vulkan/vulkan_blend_state.h"
#include "v060_alpha_7e3_console.h"

namespace {

namespace alpha_7e3 = xe::gpu::alpha_7e3;
using alpha_7e3::Newer;
using alpha_7e3::Rows;
using alpha_7e3::State;
using alpha_7e3::Support;
using xe::gpu::xenos::ColorRenderTargetFormat;

int g_failures = 0;

#define CHECK(condition)                                                  \
  do {                                                                    \
    if (!(condition)) {                                                   \
      std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                                       \
    }                                                                     \
  } while (0)

// The images of a render target of two rows of tiles, holding numbers instead
// of alpha, driven by the production state machine the way the render target
// cache does it.
class Target {
 public:
  static constexpr uint32_t kRowCount = 2;
  static constexpr uint32_t kAllRows = (1 << kRowCount) - 1;

  void Draw(int alpha, bool with_companion, uint32_t rows = kAllRows,
            bool copy_works = true) {
    const bool alpha_written = alpha >= 0;
    if (with_companion && state_.CompanionNeedsCopy(alpha_written)) {
      if (copy_works) {
        Copy(float16_, companion_, kAllRows);
      }
      state_.OnCopyToCompanion(true, copy_works);
      with_companion = copy_works;
    }
    if (!with_companion) {
      UpdateFloat16(kAllRows);
    }
    if (alpha_written) {
      // The float16 image doesn't round.
      Fill(float16_, rows, with_companion ? alpha + 1000 : alpha);
      if (with_companion) {
        Fill(companion_, rows, alpha);
      }
      Fill(current_, rows, alpha);
    }
    state_.OnDraw(with_companion, alpha_written);
  }

  // A transfer to it, or a clear, outside its draws.
  void Write(int alpha, uint32_t rows = kAllRows, bool copy_works = true) {
    Fill(float16_, rows, alpha);
    Fill(current_, rows, alpha);
    if (state_.CompanionFollows()) {
      if (copy_works) {
        Copy(float16_, companion_, rows);
      }
      state_.OnCopyToCompanion(false, copy_works);
    }
  }

  // Whether a resolve, a dump or a transfer from it gets the current alpha.
  bool Read(uint32_t rows = kAllRows) {
    UpdateFloat16(rows);
    for (uint32_t i = 0; i < kRowCount; ++i) {
      if ((rows & (1 << i)) && float16_[i] != current_[i]) {
        return false;
      }
    }
    return true;
  }

 private:
  using Image = int[kRowCount];

  static void Fill(Image& image, uint32_t rows, int alpha) {
    for (uint32_t i = 0; i < kRowCount; ++i) {
      if (rows & (1 << i)) {
        image[i] = alpha;
      }
    }
  }
  static void Copy(const Image& from, Image& to, uint32_t rows) {
    for (uint32_t i = 0; i < kRowCount; ++i) {
      if (rows & (1 << i)) {
        to[i] = from[i];
      }
    }
  }
  void UpdateFloat16(uint32_t rows) {
    if (state_.Float16NeedsCopy()) {
      Copy(companion_, float16_, rows);
      state_.OnCopyToFloat16(rows == kAllRows, true);
    }
  }

  State state_;
  Image float16_ = {};
  // Undefined initially.
  Image companion_ = {-1, -1};
  Image current_ = {};
};

void TestStateTransitions() {
  State state;
  // A new companion has nothing.
  CHECK(state.newer() == Newer::kFloat16);
  CHECK(!state.Float16NeedsCopy());
  CHECK(!state.CompanionFollows());
  // Blending needs the destination alpha, but only if the alpha is written.
  CHECK(!state.CompanionNeedsCopy(false));
  CHECK(state.CompanionNeedsCopy(true));
  state.OnDraw(true, false);
  CHECK(state.newer() == Newer::kFloat16);

  state.OnCopyToCompanion(true, true);
  CHECK(state.newer() == Newer::kNeither);
  CHECK(!state.CompanionNeedsCopy(true));
  CHECK(!state.Float16NeedsCopy());
  CHECK(state.CompanionFollows());

  state.OnDraw(true, true);
  CHECK(state.newer() == Newer::kCompanion);
  CHECK(!state.CompanionNeedsCopy(true));
  CHECK(state.Float16NeedsCopy());
  CHECK(state.CompanionFollows());
  // Drawing only RGB doesn't make the float16 alpha current.
  state.OnDraw(true, false);
  CHECK(state.newer() == Newer::kCompanion);

  // Only some of the rows - the companion still is newer in the others.
  state.OnCopyToFloat16(false, true);
  CHECK(state.newer() == Newer::kCompanion);
  state.OnCopyToFloat16(true, true);
  CHECK(state.newer() == Newer::kNeither);

  // What's transferred to a part of the float16 image, with the rest only in
  // the companion.
  state.OnDraw(true, true);
  state.OnCopyToCompanion(false, true);
  CHECK(state.newer() == Newer::kCompanion);

  // Without the companion in the render pass, nothing there reaches it, also
  // the clears before a draw writing only RGB.
  state.OnCopyToFloat16(true, true);
  state.OnDraw(false, false);
  CHECK(state.newer() == Newer::kFloat16);
  CHECK(state.CompanionNeedsCopy(true));

  // Failures leave what there is in the float16 image.
  state.OnCopyToCompanion(true, true);
  state.OnCopyToCompanion(false, false);
  CHECK(state.newer() == Newer::kFloat16);
  state.OnCopyToCompanion(true, true);
  state.OnDraw(true, true);
  state.OnCopyToFloat16(false, false);
  CHECK(state.newer() == Newer::kNeither);

  // A replaced companion.
  state.OnCompanionInvalidated();
  CHECK(state.newer() == Newer::kFloat16);
}

void TestReadsGetTheCurrentAlpha() {
  // Every sequence of 6 of these operations.
  constexpr uint32_t kOperationCount = 9;
  constexpr uint32_t kLength = 6;
  uint32_t sequence_count = 1;
  for (uint32_t i = 0; i < kLength; ++i) {
    sequence_count *= kOperationCount;
  }
  uint32_t wrong_count = 0;
  for (uint32_t sequence = 0; sequence < sequence_count; ++sequence) {
    Target target;
    uint32_t remaining = sequence;
    for (uint32_t i = 0; i < kLength; ++i) {
      const int alpha = int(i) + 1;
      switch (remaining % kOperationCount) {
        case 0:
          target.Draw(alpha, true);
          break;
        case 1:
          target.Draw(-1, true);
          break;
        case 2:
          target.Draw(alpha, true, 0b01);
          break;
        case 3:
          target.Draw(alpha, false, 0b10);
          break;
        case 4:
          target.Draw(alpha, true, Target::kAllRows, false);
          break;
        case 5:
          target.Write(alpha);
          break;
        case 6:
          target.Write(alpha, 0b10);
          break;
        case 7:
          wrong_count += !target.Read();
          break;
        case 8:
          wrong_count += !target.Read(0b01);
          break;
      }
      remaining /= kOperationCount;
    }
    wrong_count += !target.Read();
  }
  CHECK(wrong_count == 0);
}

void TestSupport() {
  alpha_7e3::Requirements requirements;
  requirements.requested = true;
  requirements.host_render_targets = true;
  requirements.has_float16_alpha = true;
  requirements.max_color_attachments = 8;
  requirements.max_fragment_output_attachments = 8;
  requirements.independent_blend = true;
  requirements.sample_rate_shading = true;
  CHECK(alpha_7e3::GetSupport(requirements) == Support::kSupported);
  CHECK(alpha_7e3::GetUnsupportedReason(Support::kSupported) == nullptr);

  // Off without a warning if not asked for, or if there's no float16 alpha to
  // correct as the EDRAM is emulated in the shaders.
  auto is_silent = [](Support support) {
    return support != Support::kSupported &&
           alpha_7e3::GetUnsupportedReason(support) == nullptr;
  };
  auto is_warned = [](Support support) {
    return support != Support::kSupported &&
           alpha_7e3::GetUnsupportedReason(support) != nullptr;
  };
  alpha_7e3::Requirements changed = requirements;
  changed.requested = false;
  CHECK(is_silent(alpha_7e3::GetSupport(changed)));
  changed = requirements;
  changed.host_render_targets = false;
  CHECK(is_silent(alpha_7e3::GetSupport(changed)));
  changed = requirements;
  changed.has_float16_alpha = false;
  CHECK(is_warned(alpha_7e3::GetSupport(changed)));
  changed = requirements;
  changed.max_color_attachments = 7;
  CHECK(is_warned(alpha_7e3::GetSupport(changed)));
  changed = requirements;
  changed.max_fragment_output_attachments = 4;
  CHECK(is_warned(alpha_7e3::GetSupport(changed)));
  changed = requirements;
  changed.independent_blend = false;
  CHECK(is_warned(alpha_7e3::GetSupport(changed)));
  changed = requirements;
  changed.sample_rate_shading = false;
  CHECK(is_warned(alpha_7e3::GetSupport(changed)));
}

void TestAttachments() {
  CHECK(alpha_7e3::Is7e3(ColorRenderTargetFormat::k_2_10_10_10_FLOAT));
  CHECK(alpha_7e3::Is7e3(
      ColorRenderTargetFormat::k_2_10_10_10_FLOAT_AS_16_16_16_16));
  CHECK(!alpha_7e3::Is7e3(ColorRenderTargetFormat::k_2_10_10_10));
  CHECK(
      !alpha_7e3::Is7e3(ColorRenderTargetFormat::k_2_10_10_10_AS_10_10_10_10));
  CHECK(!alpha_7e3::Is7e3(ColorRenderTargetFormat::k_16_16_16_16_FLOAT));

  const ColorRenderTargetFormat formats[] = {
      ColorRenderTargetFormat::k_2_10_10_10_FLOAT,
      ColorRenderTargetFormat::k_8_8_8_8,
      ColorRenderTargetFormat::k_2_10_10_10_FLOAT_AS_16_16_16_16,
      ColorRenderTargetFormat::k_2_10_10_10_FLOAT,
  };
  // Only the 7e3 targets which are in the render pass.
  CHECK(alpha_7e3::GetCompanions(0b1111, formats) == 0b1101);
  CHECK(alpha_7e3::GetCompanions(0b0111, formats) == 0b0101);
  CHECK(alpha_7e3::GetCompanions(0b0010, formats) == 0);
  CHECK(alpha_7e3::GetCompanions(0, formats) == 0);
  CHECK(alpha_7e3::GetConvertedBeforeBlending(0b1101, formats) == 0b1001);
  CHECK(alpha_7e3::GetConvertedBeforeBlending(0b0101, formats) == 0b0001);
  CHECK(alpha_7e3::GetConvertedBeforeBlending(0, formats) == 0);

  // As before without companions, and with them, they are at 4 + index, with
  // unused attachments between them and the last render target.
  CHECK(alpha_7e3::GetColorAttachmentCount(0, 0) == 0);
  CHECK(alpha_7e3::GetColorAttachmentCount(0b0001, 0) == 1);
  CHECK(alpha_7e3::GetColorAttachmentCount(0b0101, 0) == 3);
  CHECK(alpha_7e3::GetColorAttachmentCount(0b1111, 0) == 4);
  CHECK(alpha_7e3::GetColorAttachmentCount(0b0001, 0b0001) == 5);
  CHECK(alpha_7e3::GetColorAttachmentCount(0b1111, 0b0100) == 7);
  CHECK(alpha_7e3::GetColorAttachmentCount(0b1111, 0b1101) == 8);
  CHECK(alpha_7e3::GetCompanionLocation(0) == 4);
  CHECK(alpha_7e3::GetCompanionLocation(3) == 7);
}

void TestBlending() {
  VkPipelineColorBlendAttachmentState target = {};
  target.blendEnable = VK_TRUE;
  target.srcColorBlendFactor = VK_BLEND_FACTOR_DST_ALPHA;
  target.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
  target.colorBlendOp = VK_BLEND_OP_REVERSE_SUBTRACT;
  target.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
  target.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  target.alphaBlendOp = VK_BLEND_OP_MAX;
  target.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

  VkPipelineColorBlendAttachmentState companion = target;
  xe::gpu::vulkan::MakeBlendAlphaOnly(companion);
  CHECK(companion.blendEnable == VK_TRUE);
  // Only the alpha is blended, like in the render target.
  CHECK(companion.srcColorBlendFactor == VK_BLEND_FACTOR_ONE);
  CHECK(companion.dstColorBlendFactor == VK_BLEND_FACTOR_ZERO);
  CHECK(companion.colorBlendOp == VK_BLEND_OP_ADD);
  CHECK(companion.srcAlphaBlendFactor == target.srcAlphaBlendFactor);
  CHECK(companion.dstAlphaBlendFactor == target.dstAlphaBlendFactor);
  CHECK(companion.alphaBlendOp == target.alphaBlendOp);

  // And is written if it's written there, and the shader gives it.
  CHECK(alpha_7e3::GetCompanionWriteMask(0xF, 0b0001, 0) == 0b1000);
  CHECK(alpha_7e3::GetCompanionWriteMask(0x7, 0b0001, 0) == 0);
  CHECK(alpha_7e3::GetCompanionWriteMask(0xF, 0b0001, 1) == 0);
  CHECK(alpha_7e3::GetCompanionWriteMask(0x8, 0b0110, 2) == 0b1000);
  CHECK(alpha_7e3::GetCompanionWriteMask(0xF, 0, 0) == 0);
  static_assert(VK_COLOR_COMPONENT_A_BIT == 0b1000);
}

using alpha_7e3::CompanionBlend;

VkColorBlendEquationEXT AlphaEquation(VkBlendFactor src, VkBlendFactor dst,
                                      VkBlendOp op) {
  return {VK_BLEND_FACTOR_SRC_ALPHA,
          VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
          VK_BLEND_OP_ADD,
          src,
          dst,
          op};
}

void TestCompanionBlendDerivation() {
  const auto derive = [](VkBlendFactor src, VkBlendFactor dst, VkBlendOp op,
                         bool constant_used = false) {
    return xe::gpu::vulkan::GetAlpha7e3CompanionBlend(
        true, AlphaEquation(src, dst, op), constant_used);
  };
  constexpr VkBlendFactor kFactors[] = {VK_BLEND_FACTOR_ZERO,
                                        VK_BLEND_FACTOR_ONE,
                                        VK_BLEND_FACTOR_SRC_COLOR,
                                        VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR,
                                        VK_BLEND_FACTOR_DST_COLOR,
                                        VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR,
                                        VK_BLEND_FACTOR_SRC_ALPHA,
                                        VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                                        VK_BLEND_FACTOR_DST_ALPHA,
                                        VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA,
                                        VK_BLEND_FACTOR_CONSTANT_ALPHA,
                                        VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA,
                                        VK_BLEND_FACTOR_SRC_ALPHA_SATURATE};
  // Every combination: only the ones the companion can redo aren't the guest's.
  uint32_t not_guest = 0;
  for (VkBlendFactor src : kFactors) {
    for (VkBlendFactor dst : kFactors) {
      for (VkBlendOp op : {VK_BLEND_OP_ADD, VK_BLEND_OP_SUBTRACT,
                           VK_BLEND_OP_REVERSE_SUBTRACT, VK_BLEND_OP_MIN,
                           VK_BLEND_OP_MAX}) {
        const CompanionBlend blend = derive(src, dst, op);
        not_guest += blend != CompanionBlend::kGuest;
        // Untouched if it's the guest's, apart from the color.
        VkColorBlendEquationEXT equation = AlphaEquation(src, dst, op);
        xe::gpu::vulkan::MakeAlpha7e3CompanionBlend(equation, blend);
        CHECK(equation.srcColorBlendFactor == VK_BLEND_FACTOR_ONE);
        CHECK(equation.dstColorBlendFactor == VK_BLEND_FACTOR_ZERO);
        CHECK(equation.alphaBlendOp == op);
        if (blend == CompanionBlend::kGuest) {
          CHECK(equation.srcAlphaBlendFactor == src);
          CHECK(equation.dstAlphaBlendFactor == dst);
        }
      }
    }
  }
  // Source alpha as 2 factors with 2 for the destination, or with 0, 1 with
  // those 2, or with 0, and MIN and MAX.
  CHECK(not_guest == 4 + 2 + 2 + 1 + 2);
  const VkBlendFactor kSrc = VK_BLEND_FACTOR_SRC_ALPHA;
  const VkBlendFactor kInvSrc = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  const VkBlendFactor kOne = VK_BLEND_FACTOR_ONE;
  const VkBlendFactor kZero = VK_BLEND_FACTOR_ZERO;
  CHECK(derive(kSrc, kInvSrc, VK_BLEND_OP_ADD) ==
        CompanionBlend::kSrcAlphaConstant);
  CHECK(derive(kSrc, kInvSrc, VK_BLEND_OP_ADD, true) ==
        CompanionBlend::kSrcAlpha);
  CHECK(derive(kOne, kInvSrc, VK_BLEND_OP_ADD) ==
        CompanionBlend::kPremultiplied);
  CHECK(derive(kSrc, kZero, VK_BLEND_OP_ADD) == CompanionBlend::kSrcAlphaOnly);
  CHECK(derive(kOne, kZero, VK_BLEND_OP_ADD) == CompanionBlend::kTruncated);
  CHECK(derive(kOne, kOne, VK_BLEND_OP_MAX) == CompanionBlend::kTruncated);
  CHECK(xe::gpu::vulkan::GetAlpha7e3CompanionBlend(
            false, AlphaEquation(kOne, kZero, VK_BLEND_OP_ADD), false) ==
        CompanionBlend::kTruncated);

  // The constant, of any attachment, for the color or the alpha.
  VkColorBlendEquationEXT equation =
      AlphaEquation(kSrc, kInvSrc, VK_BLEND_OP_ADD);
  CHECK(!xe::gpu::vulkan::IsBlendingWithConstant(equation));
  equation.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
  CHECK(xe::gpu::vulkan::IsBlendingWithConstant(equation));
  equation = AlphaEquation(VK_BLEND_FACTOR_CONSTANT_ALPHA, kOne,
                           VK_BLEND_OP_ADD);
  CHECK(xe::gpu::vulkan::IsBlendingWithConstant(equation));

  // The packing, and the constant only when a companion takes it.
  uint32_t blends = 0;
  CHECK(alpha_7e3::GetBlendConstantAlpha(blends, 0.25f) == 0.25f);
  blends |= alpha_7e3::PackCompanionBlend(CompanionBlend::kSrcAlphaOnly, 0);
  blends |= alpha_7e3::PackCompanionBlend(CompanionBlend::kPremultiplied, 2);
  CHECK(alpha_7e3::GetBlendConstantAlpha(blends, 0.25f) == 0.25f);
  blends |= alpha_7e3::PackCompanionBlend(CompanionBlend::kSrcAlphaConstant, 3);
  CHECK(alpha_7e3::GetBlendConstantAlpha(blends, 0.25f) ==
        alpha_7e3::kCompanionBlendConstant);
  CHECK(alpha_7e3::UnpackCompanionBlend(blends, 0) ==
        CompanionBlend::kSrcAlphaOnly);
  CHECK(alpha_7e3::UnpackCompanionBlend(blends, 1) == CompanionBlend::kGuest);
  CHECK(alpha_7e3::UnpackCompanionBlend(blends, 2) ==
        CompanionBlend::kPremultiplied);
  CHECK(alpha_7e3::UnpackCompanionBlend(blends, 3) ==
        CompanionBlend::kSrcAlphaConstant);
}

// Every source alpha over every destination alpha. That the shader gives the
// sources of the table is checked in v060_color_output_test.cc.
void TestCompanionBlendResults() {
  namespace console = alpha_7e3_console;
  double margin = 1.0;
  for (const console::Case& blend_case : console::kCases) {
    VkColorBlendEquationEXT equation = AlphaEquation(
        blend_case.src_factor, blend_case.dst_factor, blend_case.op);
    const CompanionBlend blend = xe::gpu::vulkan::GetAlpha7e3CompanionBlend(
        blend_case.blend_enable, equation, blend_case.constant_used);
    const auto* sources =
        std::find_if(std::begin(alpha_7e3::kCompanionSources),
                     std::end(alpha_7e3::kCompanionSources),
                     [&](const alpha_7e3::CompanionSources& candidate) {
                       return candidate.blend == blend;
                     });
    CHECK(sources != std::end(alpha_7e3::kCompanionSources));
    if (sources == std::end(alpha_7e3::kCompanionSources)) {
      continue;
    }
    xe::gpu::vulkan::MakeAlpha7e3CompanionBlend(equation, blend);
    uint32_t differences = 0;
    for (uint32_t src = 0; src <= 1024; ++src) {
      double source = sources->lowest;
      for (uint32_t i = 0; i < sources->step_count; ++i) {
        if (src >= sources->steps[i].alpha_fixed) {
          source = sources->steps[i].source;
        }
      }
      for (uint32_t dst = 0; dst <= 3; ++dst) {
        const uint32_t expected = console::Blend(
            blend_case.src_factor, blend_case.dst_factor, blend_case.op, src,
            dst);
        const double result =
            console::BlendOnHost(blend_case.blend_enable, equation, source, dst,
                                 alpha_7e3::kCompanionBlendConstant);
        const uint32_t rounded = uint32_t(std::floor(result + 0.5));
        differences += rounded != expected;
        margin = std::min(
            margin, std::abs(result - std::floor(result) - 0.5));
        if (rounded !=
            console::GetKnownDifference(blend_case, src, dst, expected)) {
          std::printf("%s: %u of 1024 over %u: %u, not %u\n", blend_case.name,
                      src, dst, rounded, expected);
          ++g_failures;
        }
      }
    }
    CHECK(differences ==
          (blend_case.constant_used                                  ? 69u
           : blend == CompanionBlend::kPremultiplied ? 2u
                                                                     : 0u));
  }
  // The host blends and rounds with a finite precision.
  CHECK(margin > 0.05);
}

void TestDumpedRows() {
  // 1280 pixels without multisampling: 16 tiles of 80x16 samples, at tile 32.
  alpha_7e3::DumpedTiles tiles;
  tiles.dump_base = 32;
  tiles.dump_pitch = 16;
  tiles.row_first = 0;
  tiles.rows = 45;
  tiles.row_first_start = 0;
  tiles.row_last_end = 16;
  Rows rows = alpha_7e3::GetDumpedRows(tiles, 32, 16, 0);
  CHECK(rows.first == 0 && rows.end == 45);
  // The bottom of the render target, from the middle of a row to the middle of
  // another.
  tiles.row_first = 10;
  tiles.rows = 3;
  tiles.row_first_start = 5;
  tiles.row_last_end = 2;
  rows = alpha_7e3::GetDumpedRows(tiles, 32, 16, 0);
  CHECK(rows.first == 10 && rows.end == 13);
  // The resolve begins in the middle of the render target.
  tiles.dump_base = 32 + 16 * 4;
  rows = alpha_7e3::GetDumpedRows(tiles, 32, 16, 0);
  CHECK(rows.first == 14 && rows.end == 17);

  // With another pitch, tiles 7 to 7 + 2 * 20 + 3 of the render target.
  tiles.dump_base = 100 + 7;
  tiles.dump_pitch = 20;
  tiles.row_first = 0;
  tiles.rows = 3;
  tiles.row_first_start = 0;
  tiles.row_last_end = 3;
  rows = alpha_7e3::GetDumpedRows(tiles, 100, 8, 0);
  CHECK(rows.first == 0 && rows.end == 7);

  // merge_tiling_bands: the second band is lower in the same render target,
  // beyond as much as the EDRAM has.
  tiles.dump_base = 0;
  tiles.dump_pitch = 32;
  tiles.rows = 45;
  tiles.row_last_end = 32;
  rows = alpha_7e3::GetDumpedRows(tiles, 0, 32, 45 * 32);
  CHECK(rows.first == 45 && rows.end == 90);

  // The render target continues from the end of the EDRAM to its beginning:
  // tiles 2040 to 2055, in the order of addressing.
  tiles.dump_base = 2040;
  tiles.dump_pitch = 8;
  tiles.rows = 2;
  tiles.row_last_end = 8;
  rows = alpha_7e3::GetDumpedRows(tiles, 2032, 8, 0);
  CHECK(rows.first == 1 && rows.end == 3);
  // Resolved from the beginning of the EDRAM.
  tiles.dump_base = 0;
  rows = alpha_7e3::GetDumpedRows(tiles, 2032, 8, 0);
  CHECK(rows.first == 2 && rows.end == 4);
  // The resolve goes over the end of the EDRAM to a render target after it.
  tiles.dump_base = 2040;
  tiles.row_first = 1;
  tiles.rows = 2;
  rows = alpha_7e3::GetDumpedRows(tiles, 0, 8, 0);
  CHECK(rows.first == 0 && rows.end == 2);
  // From the end of a render target as large as the EDRAM to its beginning.
  tiles.dump_base = 0;
  tiles.dump_pitch = 16;
  tiles.row_first = 0;
  tiles.rows = 128;
  tiles.row_last_end = 16;
  rows = alpha_7e3::GetDumpedRows(tiles, 16, 16, 0);
  CHECK(rows.first == 0 && rows.end >= 128);

  // Nothing.
  tiles.rows = 0;
  rows = alpha_7e3::GetDumpedRows(tiles, 16, 16, 0);
  CHECK(rows.first >= rows.end);
}

void TestRowsOfBoth() {
  // The dispatches of a direct resolve, in any order.
  Rows rows = alpha_7e3::GetRowsOfBoth(Rows{4, 10}, Rows{0, 1});
  CHECK(rows.first == 0 && rows.end == 10);
  rows = alpha_7e3::GetRowsOfBoth(Rows{0, 1}, Rows{4, 10});
  CHECK(rows.first == 0 && rows.end == 10);
  rows = alpha_7e3::GetRowsOfBoth(Rows{0, UINT32_MAX}, Rows{3, 5});
  CHECK(rows.first == 0 && rows.end == UINT32_MAX);
  // Nothing in one of them.
  rows = alpha_7e3::GetRowsOfBoth(Rows{}, Rows{3, 5});
  CHECK(rows.first == 3 && rows.end == 5);
  rows = alpha_7e3::GetRowsOfBoth(Rows{3, 5}, Rows{});
  CHECK(rows.first == 3 && rows.end == 5);
  rows = alpha_7e3::GetRowsOfBoth(Rows{}, Rows{});
  CHECK(rows.first >= rows.end);
}

void TestTransferredRows() {
  Rows rows = alpha_7e3::GetTransferredRows(32, 32 + 16 * 45, 32, 16);
  CHECK(rows.first == 0 && rows.end == 45);
  rows = alpha_7e3::GetTransferredRows(32 + 17, 32 + 33, 32, 16);
  CHECK(rows.first == 1 && rows.end == 3);
  // After the end of the EDRAM.
  rows = alpha_7e3::GetTransferredRows(0, 8, 2032, 8);
  CHECK(rows.first == 2 && rows.end == 3);
  rows = alpha_7e3::GetTransferredRows(5, 5, 0, 8);
  CHECK(rows.first >= rows.end);
}

void TestRowRectangles() {
  // 4x MSAA: a tile is 40x8 pixels. 2 tiles wide, 720 rows allocated.
  alpha_7e3::PixelRows pixels = alpha_7e3::GetPixelRows(Rows{1, 3}, 8, 720);
  CHECK(pixels.y == 8 && pixels.height == 16 && !pixels.is_all);
  pixels = alpha_7e3::GetPixelRows(Rows{0, 90}, 8, 720);
  CHECK(pixels.y == 0 && pixels.height == 720 && pixels.is_all);
  // The rows which aren't allocated were never drawn to.
  pixels = alpha_7e3::GetPixelRows(Rows{88, 256}, 8, 720);
  CHECK(pixels.y == 704 && pixels.height == 16 && !pixels.is_all);
  pixels = alpha_7e3::GetPixelRows(Rows{0, 256}, 8, 721);
  CHECK(pixels.y == 0 && pixels.height == 721 && pixels.is_all);
  pixels = alpha_7e3::GetPixelRows(Rows{90, 91}, 8, 720);
  CHECK(pixels.height == 0 && !pixels.is_all);
  pixels = alpha_7e3::GetPixelRows(Rows{0, UINT32_MAX}, 16, 8192);
  CHECK(pixels.y == 0 && pixels.height == 8192 && pixels.is_all);
  pixels = alpha_7e3::GetPixelRows(Rows{3, 3}, 16, 8192);
  CHECK(pixels.height == 0 && !pixels.is_all);
}

}  // namespace

int main() {
  TestStateTransitions();
  TestReadsGetTheCurrentAlpha();
  TestSupport();
  TestAttachments();
  TestBlending();
  TestCompanionBlendDerivation();
  TestCompanionBlendResults();
  TestDumpedRows();
  TestRowsOfBoth();
  TestTransferredRows();
  TestRowRectangles();
  if (g_failures) {
    std::printf("v060_alpha_7e3_companion_test: %d failures\n", g_failures);
    return 1;
  }
  std::printf("v060_alpha_7e3_companion_test: ok\n");
  return 0;
}
