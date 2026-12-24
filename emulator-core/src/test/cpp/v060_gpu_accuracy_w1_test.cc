// Pure C++20 unit & source-contract tests for Xendroid+ 0.6.0 Wave 1 GPU
// accuracy quick wins:
// - f60b85d0c: RegisterFile placement-new, and the reset values it brings
// - d8572d792: Reverse dp4/dp3/dp2add summation ((w+z)+y)+x
// - d4406a27a: Clamp MipMinLevel to MipMaxLevel when MipMinLevel > MipMaxLevel
// - 4044b6c46: Swap ONE_MINUS_DST blends on 16-bit remapped targets
// - 96ae4318c: Fractional VkViewport origin gated by viewportSubPixelBits >= 4
// - cbefe2b6e: Keep latest aliased color RT when PS writes on every path
// - 1904cc0c2: Hardware RTZ in PS behind allow_ps_hw_rtz + VulkanCapabilityTier
//              max_spirv_version cap

#include "xenia/gpu/gpu_accuracy_helpers.h"
#include "xenia/gpu/vulkan/vulkan_driver_quirks.h"
#include "xenia/ui/vulkan/vulkan_capability_tier.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wattributes"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-function"
#include "xenia/gpu/register_file.cc"
#pragma GCC diagnostic pop

#include <algorithm>
#include <bitset>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <new>
#include <sstream>
#include <string>

namespace {

using namespace xe::gpu::vulkan;
using namespace xe::ui::vulkan;

std::string ReadFileText(const std::string& path) {
  std::ifstream ifs(path);
  assert(ifs.is_open() && "Failed to open source file for contract test");
  std::ostringstream oss;
  oss << ifs.rdbuf();
  return oss.str();
}

// What a title reads of the registers nothing has written yet: the registers
// are constructed in raw memory, which GraphicsSystem::Setup once left at 0.
void TestRegisterResetValues() {
  using namespace xe::gpu;
  alignas(RegisterFile) static uint8_t memory[sizeof(RegisterFile)];
  std::memset(memory, 0xCD, sizeof(memory));
  const RegisterFile& regs = *new (memory) RegisterFile();

  // The guard band: clipping at twice the viewport, discarding at its edges.
  assert(regs.Get<float>(XE_GPU_REG_PA_CL_GB_VERT_CLIP_ADJ) == 2.0f);
  assert(regs.Get<float>(XE_GPU_REG_PA_CL_GB_HORZ_CLIP_ADJ) == 2.0f);
  assert(regs.Get<float>(XE_GPU_REG_PA_CL_GB_VERT_DISC_ADJ) == 1.0f);
  assert(regs.Get<float>(XE_GPU_REG_PA_CL_GB_HORZ_DISC_ADJ) == 1.0f);

  // The rest of what is not 0, by address: of the hardware, not of whatever the
  // register table calls it.
  const struct {
    uint32_t index;
    uint32_t value;
  } kOthers[] = {
      {0x200F, 0x20002000},  // PA_SC_SCREEN_SCISSOR_BR, 8192 x 8192
      {0x2100, 0x0000FFFF},  // VGT_MAX_VTX_INDX
      {0x2103, 0x0000FFFF},  // VGT_MULTI_PRIM_IB_RESET_INDX
      {0x210C, 0x00FFFF00},  // RB_STENCILREFMASK_BF, all bits, reference 0
      {0x2280, 0x00080008},  // PA_SU_POINT_SIZE, half extents of 0.5
      {0x2281, 0x04000010},  // PA_SU_POINT_MINMAX, 1 to 64
      {0x2282, 0x00000008},  // PA_SU_LINE_CNTL, half a width of 1
      {0x2288, 0x0000000E},  // VGT_HOS_REUSE_DEPTH
      {0x2300, 0x00000400},  // PA_SC_LINE_CNTL
      {0x2312, 0x0000FFFF},  // PA_SC_AA_MASK, every sample
      {0x2316, 0x0000000E},  // VGT_VERTEX_REUSE_BLOCK_CNTL
      {0x2317, 0x00000010},  // VGT_OUT_DEALLOC_CNTL
  };
  std::bitset<RegisterFile::kRegisterCount> not_zero;
  for (const auto& other : kOthers) {
    if (regs[other.index] != other.value) {
      std::fprintf(stderr, "Register %04X resets to %08X, expected %08X\n",
                   other.index, regs[other.index], other.value);
    }
    assert(regs[other.index] == other.value);
    not_zero.set(other.index);
  }
  for (uint32_t index = 0x2303; index <= 0x2306; ++index) {
    not_zero.set(index);
  }

  // Including the tessellation levels, see RegisterFile::RegisterFile.
  for (uint32_t index = 0; index < RegisterFile::kRegisterCount; ++index) {
    if (!not_zero[index] && regs[index]) {
      std::fprintf(stderr, "Register %04X resets to %08X, expected 0\n", index,
                   regs[index]);
      assert(false);
    }
  }
}

void TestReverseDotProductSymmetry() {
  // With reverse summation ((w + z) + y) + x, swapping z and w products yields
  // bit-identical results (needed between depth prepass and lighting pass when
  // Z/W dot terms are permuted, BF2 ground spots), whereas forward ((x+y)+z)+w
  // can diverge by 1 ULP!
  const float x = 1.0f;
  const float y = 1e-7f;
  const float z = 1e-7f;
  const float w = 0.0f;

  auto dp4_rev = [](float a, float b, float c, float d) -> float {
    float acc = d;
    acc = acc + c;
    acc = acc + b;
    acc = acc + a;
    return acc;
  };
  auto dp4_fwd = [](float a, float b, float c, float d) -> float {
    float acc = a;
    acc = acc + b;
    acc = acc + c;
    acc = acc + d;
    return acc;
  };
  // Reverse: (w+z)+y+x == (z+w)+y+x bit-identically.
  assert(dp4_rev(x, y, z, w) == dp4_rev(x, y, w, z));
  // And for x=1, y=2^-24, z=2^-24, w=0: reverse accumulates 2^-24+2^-24=2^-23
  // before adding 1.0, whereas forward loses both 2^-24 terms into 1.0!
  const float tiny = 0x1.0p-24f;
  assert(dp4_rev(1.0f, tiny, tiny, 0.0f) == 1.0f + 0x1.0p-23f);
  assert(dp4_rev(1.0f, tiny, 0.0f, tiny) == 1.0f + 0x1.0p-23f);
  assert(dp4_fwd(1.0f, tiny, tiny, 0.0f) == 1.0f);
}

void TestInvertedMipRangeClamp() {
  auto compute_mips = [](uint32_t fetch_min, uint32_t fetch_max,
                         uint32_t size_max, bool has_mip_page) {
    uint32_t mip_min = 0, mip_max = 0;
    if (has_mip_page) {
      mip_max = std::min(fetch_max, size_max);
      mip_min = xe::gpu::ClampMipMinToMax(fetch_min, mip_max);
    }
    return std::pair<uint32_t, uint32_t>{mip_min, mip_max};
  };
  // Inverted range (min=5 > max=2) clamps min down to max (reads level 2).
  assert((compute_mips(5, 2, 6, true) == std::pair{2u, 2u}));
  // Inverted range with max=0 clamps to level 0.
  assert((compute_mips(4, 0, 6, true) == std::pair{0u, 0u}));
  // Normal range preserved.
  assert((compute_mips(1, 4, 6, true) == std::pair{1u, 4u}));
  // Size-clamped max also clamps min.
  assert((compute_mips(7, 9, 4, true) == std::pair{4u, 4u}));
  // No mip page -> (0, 0).
  assert((compute_mips(3, 5, 6, false) == std::pair{0u, 0u}));
}

void TestRemapped16BitBlendSwap() {
  enum class BF { kOne, kZero, kOneMinusSrcColor, kOneMinusDstColor,
                  kOneMinusSrcAlpha, kOneMinusDstAlpha };
  enum class Op { kAdd, kSubtract };
  struct RTBlend {
    BF src_c, dst_c;
    Op op_c;
    BF src_a, dst_a;
    Op op_a;
  };
  auto rewrite = [](RTBlend b, bool is_remapped_16bit) {
    if (xe::gpu::ShouldRewriteRemapped16BitAddBlend(
            is_remapped_16bit, Op::kAdd, BF::kOne, BF::kOneMinusDstColor, b.op_c,
            b.src_c, b.dst_c)) {
      b.src_c = BF::kOne;
      b.dst_c = BF::kOneMinusSrcColor;
    }
    if (xe::gpu::ShouldRewriteRemapped16BitAddBlend(
            is_remapped_16bit, Op::kAdd, BF::kOne, BF::kOneMinusDstAlpha, b.op_a,
            b.src_a, b.dst_a)) {
      b.src_a = BF::kOne;
      b.dst_a = BF::kOneMinusSrcAlpha;
    }
    return b;
  };

  // Remapped 16-bit target swaps s*(1-d)+d -> s+d*(1-s).
  RTBlend swapped = rewrite(
      {BF::kOneMinusDstColor, BF::kOne, Op::kAdd,
       BF::kOneMinusDstAlpha, BF::kOne, Op::kAdd},
      true);
  assert(swapped.src_c == BF::kOne && swapped.dst_c == BF::kOneMinusSrcColor);
  assert(swapped.src_a == BF::kOne && swapped.dst_a == BF::kOneMinusSrcAlpha);

  // Non-remapped target or non-Add op or color-slot ONE_MINUS_DST_ALPHA stay untouched.
  RTBlend untouched_nr = rewrite(
      {BF::kOneMinusDstColor, BF::kOne, Op::kAdd,
       BF::kOneMinusDstAlpha, BF::kOne, Op::kAdd},
      false);
  assert(untouched_nr.src_c == BF::kOneMinusDstColor);
  RTBlend untouched_sub = rewrite(
      {BF::kOneMinusDstColor, BF::kOne, Op::kSubtract,
       BF::kOneMinusDstAlpha, BF::kOne, Op::kSubtract},
      true);
  assert(untouched_sub.src_c == BF::kOneMinusDstColor);
  RTBlend untouched_alpha_in_color = rewrite(
      {BF::kOneMinusDstAlpha, BF::kOne, Op::kAdd,
       BF::kOne, BF::kZero, Op::kAdd},
      true);
  assert(untouched_alpha_in_color.src_c == BF::kOneMinusDstAlpha);

  // Numerical check: with negative SNORM dst (-0.25) and positive src (0.5),
  // clamping blend factor (1-d) to [-1,1] corrupts s*(1-d)+d, whereas s+d*(1-s)
  // keeps (1-s) in [0,1] and matches the true algebraic sum s+d-s*d!
  const float s = 0.5f, d = -0.25f;
  const float exact = s * (1.0f - d) + d;
  const float clamped_orig = s * std::clamp(1.0f - d, -1.0f, 1.0f) + d;
  const float clamped_swap = s + d * std::clamp(1.0f - s, -1.0f, 1.0f);
  assert(std::fabs(clamped_orig - exact) > 0.1f);
  assert(std::fabs(clamped_swap - exact) < 1e-6f);
}

void TestFractionalViewportOrigin() {
  struct VPResult {
    int32_t offset;
    uint32_t extent;
    float frac;
    float ndc_scale;
    float ndc_offset;
  };
  auto compute_axis = [](float offset_axis, float scale_axis, uint32_t max_u,
                         uint32_t res_scale, bool fractional_origin) -> VPResult {
    const float scale_abs = std::fabs(scale_axis);
    const float max_f = float(max_u);
    const int32_t a1 = int32_t(std::floor(std::clamp(offset_axis + scale_abs, 0.0f, max_f)));
    const int32_t a0 = int32_t(std::floor(std::clamp(offset_axis - scale_abs, float(a1) - max_f, max_f)));
    const uint32_t ext = a1 > 0 ? uint32_t(a1 - a0) : 0u;
    float frac_out = 0.0f;
    float ndc_scale = 1.0f;
    float ndc_offset = 0.0f;
    if (ext) {
      const float ext_f = float(ext);
      ndc_scale = scale_axis * 2.0f / ext_f;
      float delta = offset_axis - (float(a0) + ext_f * 0.5f);
      frac_out = xe::gpu::ExtractFractionalViewportOriginOffset(
          fractional_origin, a0, max_f, res_scale, delta);
      ndc_offset = delta * 2.0f / ext_f;
    }
    return {a0 * int32_t(res_scale), ext * res_scale, frac_out, ndc_scale, ndc_offset};
  };

  // 1280px viewport with D3D9 +0.5 half-pixel offset (viewportSubPixelBits >= 4):
  // frac absorbs 0.5 and ndc_offset becomes exact 0.0 (no clip-edge dropout!).
  const auto vp_1x = compute_axis(640.5f, 640.0f, 4096, 1, true);
  assert(vp_1x.offset == 0 && vp_1x.extent == 1280);
  assert(std::fabs(vp_1x.frac - 0.5f) < 1e-6f);
  assert(std::fabs(vp_1x.ndc_offset) < 1e-6f);
  assert(std::fabs(vp_1x.ndc_scale - 1.0f) < 1e-6f);

  // Quarter-pixel depth restore (640.25) at 2x scale -> frac = 0.5 host px, ndc_offset = 0.
  const auto vp_2x = compute_axis(640.25f, 640.0f, 4096, 2, true);
  assert(vp_2x.offset == 0 && vp_2x.extent == 2560);
  assert(std::fabs(vp_2x.frac - 0.5f) < 1e-6f);
  assert(std::fabs(vp_2x.ndc_offset) < 1e-6f);

  // When viewportSubPixelBits < 4 (fractional_origin = false): frac stays 0
  // and offset stays in ndc_offset.
  const auto vp_legacy = compute_axis(640.5f, 640.0f, 4096, 1, false);
  assert(vp_legacy.frac == 0.0f);
  assert(std::fabs(vp_legacy.ndc_offset - (1.0f / 1280.0f)) < 1e-6f);
}

void TestAliasedColorTargetResolution() {
  using xe::gpu::ResolveAliasedColorRenderTargetsMaskFromBases;
  const uint32_t aliased[4] = {0, 0, 100, 200};
  // Dead Rising: RT0 & RT1 alias at base 0, PS writes both unconditionally -> keep RT1.
  assert(ResolveAliasedColorRenderTargetsMaskFromBases(0x00FFu, aliased,
                                                       0b0011u) == 0x00F0u);
  // Halo 3 (4D5307E6): RT0 & RT1 alias at base 0, conditional PS -> keep RT0.
  assert(ResolveAliasedColorRenderTargetsMaskFromBases(0x00FFu, aliased,
                                                       0b0000u) == 0x000Fu);
  // Diamond CFG where only RT1 is guaranteed on every path -> keep RT1.
  assert(ResolveAliasedColorRenderTargetsMaskFromBases(0x00FFu, aliased,
                                                       0b0010u) == 0x00F0u);
  // Disjoint EDRAM bases keep all active targets intact.
  const uint32_t disjoint[4] = {0, 100, 200, 300};
  assert(ResolveAliasedColorRenderTargetsMaskFromBases(0x00FFu, disjoint,
                                                       0b0011u) == 0x00FFu);
}

void TestPsHardwareRtzAndCapabilityTier() {
  // 1904cc0c2 driver quirk matrix.
  assert(ShouldAllowPsHardwareRtz(kVkDriverIdMesaTurnip, kVendorIdQualcomm,
                                  "turnip Mesa driver", "Mesa 25.0", true));
  assert(ShouldAllowPsHardwareRtz(kVkDriverIdMesaPanvk, kVendorIdArm,
                                  "panvk", "Mesa 25.0", true));
  assert(ShouldAllowPsHardwareRtz(kVkDriverIdArmProprietary, kVendorIdArm,
                                  "ARM", "r47p0-01eac0", true));
  assert(ShouldAllowPsHardwareRtz(kVkDriverIdArmProprietary, kVendorIdArm,
                                  "ARM", "r54p1-00eac0", true));
  // Mali proprietary < r47p0 or unknown version -> disabled.
  assert(!ShouldAllowPsHardwareRtz(kVkDriverIdArmProprietary, kVendorIdArm,
                                   "ARM", "r40p0-00eac0", true));
  assert(!ShouldAllowPsHardwareRtz(kVkDriverIdArmProprietary, kVendorIdArm,
                                   "ARM", "unknown", true));
  // Missing hardware feature -> always false.
  assert(!ShouldAllowPsHardwareRtz(kVkDriverIdMesaTurnip, kVendorIdQualcomm,
                                   "turnip", "Mesa 25.0", false));

  // VulkanCapabilityTier SPIR-V ceiling check (W1A + W1B handshake).
  VulkanCapabilityTierInput tier11{};
  tier11.instance_api_version = kVulkanApi13;
  tier11.physical_device_api_version = kVulkanApi13;
  tier11.force_api_1_1 = true;
  tier11.has_spirv_1_4 = false;
  const auto p11 = ComputeVulkanCapabilityTier(tier11);
  assert(p11.tier == VulkanCapabilityTier::kTier11Minimal);
  assert(p11.max_spirv_version == SpirvTargetVersion::kSpirv13);

  VulkanCapabilityTierInput tier13{};
  tier13.instance_api_version = kVulkanApi13;
  tier13.physical_device_api_version = kVulkanApi13;
  const auto p13 = ComputeVulkanCapabilityTier(tier13);
  assert(p13.tier == VulkanCapabilityTier::kTier13Modern);
  assert(p13.max_spirv_version == SpirvTargetVersion::kSpirv15);
}

void TestSourceContracts(const std::string& cpp_root) {
  const std::string gs_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/graphics_system.cc");
  const std::string alu_cc = ReadFileText(
      cpp_root + "/xenia/src/xenia/gpu/spirv_shader_translator_alu.cc");
  const std::string spv_h = ReadFileText(
      cpp_root + "/xenia/src/xenia/gpu/spirv_shader_translator.h");
  const std::string spv_cc = ReadFileText(
      cpp_root + "/xenia/src/xenia/gpu/spirv_shader_translator.cc");
  const std::string tex_info_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/texture_info.cc");
  const std::string tex_util_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/texture_util.cc");
  const std::string vpc_cc = ReadFileText(
      cpp_root + "/xenia/src/xenia/gpu/vulkan/vulkan_pipeline_cache.cc");
  const std::string draw_util_h =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/draw_util.h");
  const std::string draw_util_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/draw_util.cc");
  const std::string vcp_cc = ReadFileText(
      cpp_root + "/xenia/src/xenia/gpu/vulkan/vulkan_command_processor.cc");

  // f60b85d0c: placement-new RegisterFile.
  assert(gs_cc.find("new (register_file_mem) RegisterFile()") !=
         std::string::npos);
  // d8572d792: reverse dp4/dp3/dp2add loop.
  assert(alu_cc.find("for (uint32_t i = component_count; i-- > 0;)") !=
         std::string::npos);
  // d4406a27a: ClampMipMinToMax wired in texture_info & texture_util.
  assert(tex_info_cc.find("ClampMipMinToMax(") != std::string::npos);
  assert(tex_util_cc.find("ClampMipMinToMax(") != std::string::npos);
  // 4044b6c46: ShouldRewriteRemapped16BitAddBlend wired in vulkan_pipeline_cache.
  assert(vpc_cc.find("ShouldRewriteRemapped16BitAddBlend(") != std::string::npos);
  // 96ae4318c: ExtractFractionalViewportOriginOffset + viewportSubPixelBits >= 4.
  assert(draw_util_h.find("float xy_offset_fraction[2];") != std::string::npos);
  assert(draw_util_cc.find("ExtractFractionalViewportOriginOffset(") !=
         std::string::npos);
  assert(vcp_cc.find("viewportSubPixelBits") != std::string::npos);
  assert(vcp_cc.find("viewport_info.xy_offset_fraction[0]") !=
         std::string::npos);
  // cbefe2b6e: aliased color target resolution.
  assert(draw_util_h.find("ComputeColorTargetsWrittenOnEveryPath(") !=
         std::string::npos);
  assert(draw_util_h.find("ResolveAliasedColorRenderTargetsMask(") !=
         std::string::npos);
  assert(draw_util_cc.find("ResolveAliasedColorRenderTargetsMaskFromBases(") !=
         std::string::npos);
  assert(vcp_cc.find("ResolveAliasedColorRenderTargetsMask(") !=
         std::string::npos);
  // 1904cc0c2 + VulkanCapabilityTier SPIR-V cap.
  assert(spv_h.find("bool allow_ps_hw_rtz = false;") != std::string::npos);
  assert(spv_cc.find("ShouldAllowPsHardwareRtz(") != std::string::npos);
  assert(spv_cc.find("capability_profile().max_spirv_version") !=
         std::string::npos);
  assert(alu_cc.find("features_.allow_ps_hw_rtz") != std::string::npos);
}

}  // namespace

int main(int argc, char** argv) {
  TestRegisterResetValues();
  TestReverseDotProductSymmetry();
  TestInvertedMipRangeClamp();
  TestRemapped16BitBlendSwap();
  TestFractionalViewportOrigin();
  TestAliasedColorTargetResolution();
  TestPsHardwareRtzAndCapabilityTier();
  if (argc > 1) {
    TestSourceContracts(argv[1]);
  }
  std::printf("v060_gpu_accuracy_w1_test: PASS\n");
  return 0;
}
