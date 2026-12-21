// Native C++20 unit test for Entrega 4 (Post-13/12 RB / VFetch / ResScale
// pack: e4254f50f, e78d140f8, b9a1c0b7e, a26136021, 49a63c978, a5a0d29ea,
// cf9e44bbb).

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "xenia/gpu/gpu_rb_vfetch_helpers.h"

using namespace xe::gpu;
using namespace xe::gpu::rb_vfetch;

namespace {

std::string ReadSourceFile(const char* rel_path) {
  std::ifstream f(rel_path);
  assert(f.is_open() && "Failed to open source file");
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

float BitsToFloat(uint32_t u) {
  float f = 0.0f;
  std::memcpy(&f, &u, sizeof(f));
  return f;
}

uint32_t CountLeadingZeros32(uint32_t v) {
  uint32_t n = 0;
  if (v <= 0x0000FFFFu) {
    n += 16;
    v <<= 16;
  }
  if (v <= 0x00FFFFFFu) {
    n += 8;
    v <<= 8;
  }
  if (v <= 0x0FFFFFFFu) {
    n += 4;
    v <<= 4;
  }
  if (v <= 0x3FFFFFFFu) {
    n += 2;
    v <<= 2;
  }
  if (v <= 0x7FFFFFFFu) {
    n += 1;
  }
  return n;
}

// Reference evaluator mirroring SpirvShaderTranslator::NormalizedToFloat
// using the exact production rb_vfetch::GetNormalizedMagnitudeBits and
// rb_vfetch::ComputeNormalizedRepeatParams helpers.
float EvalSpirvNormalizedToFloat(uint32_t raw_value, uint32_t width,
                                 bool is_signed, bool is_signed_no_zero) {
  const uint32_t bits =
      GetNormalizedMagnitudeBits(width, is_signed, is_signed_no_zero);
  uint32_t mag_max = 0, msb_max = 0, exp_bias = 0, repeat_mult = 0,
           repeat_shift = 0;
  ComputeNormalizedRepeatParams(bits, mag_max, msb_max, exp_bias, repeat_mult,
                                repeat_shift);

  uint32_t magnitude = raw_value;
  uint32_t sign = 0;
  if (is_signed) {
    const int32_t sval = static_cast<int32_t>(raw_value);
    sign = raw_value & 0x80000000u;
    if (is_signed_no_zero) {
      const int32_t sign_mask = sval >> 31;
      const uint32_t flipped = static_cast<uint32_t>(sval ^ sign_mask);
      magnitude = (flipped << 1) | 1u;
    } else {
      magnitude = sval < 0 ? (0u - raw_value) : raw_value;
    }
  }

  uint32_t result = 0;
  if (magnitude >= mag_max) {
    result = 0x3F800000u;
  } else if (magnitude != 0) {
    const uint32_t msb = 31u - CountLeadingZeros32(magnitude);
    const uint32_t normalized = magnitude << (msb_max - msb);
    result = ((msb + exp_bias) << 23) +
             ((normalized * repeat_mult) + (normalized >> repeat_shift));
  }
  result |= sign;
  return BitsToFloat(result);
}

float Eval7e3TruncatedAlpha(float alpha) {
  if (std::isnan(alpha)) {
    return 0.0f;
  }
  const float clamped = std::clamp(alpha, 0.0f, 1.0f);
  return std::floor(clamped * kSevenE3AlphaSteps) * kSevenE3AlphaStepInv;
}

void PackCfPair(uint32_t cf0_w0, uint32_t cf0_w1, uint32_t cf1_w0,
                uint32_t cf1_w1, uint32_t* out3) {
  out3[0] = cf0_w0;
  out3[1] = (cf0_w1 & 0xFFFFu) | (cf1_w0 << 16);
  out3[2] = (cf1_w0 >> 16) | (cf1_w1 << 16);
}

void MakeExecCf(uint32_t addr, uint32_t count, uint32_t seq, bool is_end,
                uint32_t& w0_out, uint32_t& w1_out) {
  w0_out = (addr & 0xFFFu) | ((count & 0x7u) << 12) | ((seq & 0xFFFu) << 16);
  const uint32_t opc = is_end ? 2u : 1u;  // kExecEnd : kExec
  w1_out = (opc & 0xFu) << 12;
}

void MakeAluMovVector(uint32_t dst_reg, uint32_t dst_mask, uint32_t src_reg,
                      uint32_t src_swiz, uint32_t* out3) {
  // Vector op kMax(2) with src1 == src2 gives mov; scalar kRetainPrev(50).
  out3[0] = (dst_reg & 0x3Fu) | ((dst_mask & 0xFu) << 16) | (50u << 26);
  out3[1] = (src_swiz & 0xFFu) << 16 | ((src_swiz & 0xFFu) << 8);
  out3[2] = (src_reg & 0xFFu) << 16 | (src_reg & 0xFFu) << 8 |
            (2u << 24) | (1u << 30) | (1u << 31);  // src1_sel=1, src2_sel=1
}

void MakeVertexFetch(uint32_t src_reg, uint32_t src_swiz, uint32_t dst_reg,
                     uint32_t stride, uint32_t* out3) {
  // FetchOpcode::kVertexFetch = 0.
  out3[0] = (0u & 0x1Fu) | ((src_reg & 0x3Fu) << 5) |
            ((dst_reg & 0x3Fu) << 12) | ((src_swiz & 0x3u) << 30);
  out3[1] = 0u;
  out3[2] = stride & 0xFFu;
}

void MakeTextureFetch2D(uint32_t src_reg, uint32_t src_swiz, uint32_t dst_reg,
                        uint32_t* out3) {
  // FetchOpcode::kTextureFetch = 1; src_swiz sits at bits 26:31 of word 0;
  // FetchOpDimension::k2D = 1 sits at bits 14:15 of word 2.
  out3[0] = 1u | ((src_reg & 0x3Fu) << 5) | ((dst_reg & 0x3Fu) << 12) |
            ((src_swiz & 0x3Fu) << 26);
  out3[1] = 0u;
  out3[2] = 1u << 14;
}

void TestNormalizedVertexFetchModes() {
  // 1) Unsigned normalized: 0 -> 0.0f, 2^w - 1 -> 1.0f, truncated toward zero.
  assert(EvalSpirvNormalizedToFloat(0u, 8, false, false) == 0.0f);
  assert(EvalSpirvNormalizedToFloat(255u, 8, false, false) == 1.0f);
  const float u2_1 = EvalSpirvNormalizedToFloat(1u, 2, false, false);
  assert(u2_1 > 0.3333f && u2_1 <= 1.0f / 3.0f);
  for (uint32_t k = 0; k <= 255; ++k) {
    const float v = EvalSpirvNormalizedToFloat(k, 8, false, false);
    assert(static_cast<double>(v) <= static_cast<double>(k) / 255.0);
    assert(static_cast<double>(v) >= static_cast<double>(k) / 255.0 - 1e-6);
  }
  assert(EvalSpirvNormalizedToFloat(UINT32_MAX, 32, false, false) == 1.0f);

  // 2) Signed kZeroClampMinusOne: -2^(w-1) and -(2^(w-1)-1) -> -1.0f, 0 -> 0.0f.
  assert(EvalSpirvNormalizedToFloat(static_cast<uint32_t>(-128), 8, true,
                                    false) == -1.0f);
  assert(EvalSpirvNormalizedToFloat(static_cast<uint32_t>(-127), 8, true,
                                    false) == -1.0f);
  assert(EvalSpirvNormalizedToFloat(0u, 8, true, false) == 0.0f);
  assert(EvalSpirvNormalizedToFloat(127u, 8, true, false) == 1.0f);
  assert(EvalSpirvNormalizedToFloat(static_cast<uint32_t>(-32768), 16, true,
                                    false) == -1.0f);
  assert(EvalSpirvNormalizedToFloat(32767u, 16, true, false) == 1.0f);
  assert(EvalSpirvNormalizedToFloat(static_cast<uint32_t>(INT32_MIN), 32, true,
                                    false) == -1.0f);
  assert(EvalSpirvNormalizedToFloat(static_cast<uint32_t>(INT32_MAX), 32, true,
                                    false) == 1.0f);

  // 3) Signed kNoZero: (2*v + 1) / (2^w - 1), no zero representation.
  // 2-bit: -2 -> -1.0f, -1 -> -1/3, 0 -> +1/3, 1 -> +1.0f.
  assert(EvalSpirvNormalizedToFloat(static_cast<uint32_t>(-2), 2, true, true) ==
         -1.0f);
  const float nz2_m1 =
      EvalSpirvNormalizedToFloat(static_cast<uint32_t>(-1), 2, true, true);
  const float nz2_0 = EvalSpirvNormalizedToFloat(0u, 2, true, true);
  assert(nz2_m1 < 0.0f && std::fabs(nz2_m1 + 1.0f / 3.0f) < 1e-6f);
  assert(nz2_0 > 0.0f && std::fabs(nz2_0 - 1.0f / 3.0f) < 1e-6f);
  assert(EvalSpirvNormalizedToFloat(1u, 2, true, true) == 1.0f);

  // 8-bit kNoZero: -128 -> -1.0f, -1 -> -1/255, 0 -> +1/255, 127 -> +1.0f.
  assert(EvalSpirvNormalizedToFloat(static_cast<uint32_t>(-128), 8, true,
                                    true) == -1.0f);
  assert(EvalSpirvNormalizedToFloat(127u, 8, true, true) == 1.0f);
  for (int32_t v = -128; v <= 127; ++v) {
    const float f =
        EvalSpirvNormalizedToFloat(static_cast<uint32_t>(v), 8, true, true);
    assert(f != 0.0f);
    const double exact = (2.0 * static_cast<double>(v) + 1.0) / 255.0;
    assert(std::fabs(static_cast<double>(f) - exact) < 1e-6);
  }

  // 16-bit and 32-bit kNoZero endpoints & non-zero around 0/-1.
  assert(EvalSpirvNormalizedToFloat(static_cast<uint32_t>(-32768), 16, true,
                                    true) == -1.0f);
  assert(EvalSpirvNormalizedToFloat(32767u, 16, true, true) == 1.0f);
  assert(EvalSpirvNormalizedToFloat(0u, 16, true, true) > 0.0f);
  assert(EvalSpirvNormalizedToFloat(static_cast<uint32_t>(-1), 16, true, true) <
         0.0f);
  assert(EvalSpirvNormalizedToFloat(static_cast<uint32_t>(INT32_MIN), 32, true,
                                    true) == -1.0f);
  assert(EvalSpirvNormalizedToFloat(static_cast<uint32_t>(INT32_MAX), 32, true,
                                    true) == 1.0f);
  assert(EvalSpirvNormalizedToFloat(0u, 32, true, true) > 0.0f);
  assert(EvalSpirvNormalizedToFloat(static_cast<uint32_t>(-1), 32, true, true) <
         0.0f);

  uint32_t mag_max = 0, msb_max = 0, exp_bias = 0, mult = 0, shift = 0;
  ComputeNormalizedRepeatParams(10, mag_max, msb_max, exp_bias, mult, shift);
  assert(mag_max == 1023u);
  assert(msb_max == 9u);
  assert(exp_bias == 116u);
  assert(mult == ((1u << 14) | (1u << 4)));
  assert(shift == 6u);
}

void Test7e3AlphaTruncationAndRawResolve() {
  assert(kSevenE3MaxRgb == 31.875f);
  assert(kSevenE3AlphaSteps == 3.0f);
  assert(3.0f * kSevenE3AlphaStepInv == 1.0f);

  // 7e3 2-bit alpha truncation: [0, 1/3, 2/3, 1].
  assert(Eval7e3TruncatedAlpha(-0.5f) == 0.0f);
  assert(Eval7e3TruncatedAlpha(0.0f) == 0.0f);
  assert(Eval7e3TruncatedAlpha(0.33f) == 0.0f);
  assert(std::fabs(Eval7e3TruncatedAlpha(0.34f) - 1.0f / 3.0f) < 1e-6f);
  assert(std::fabs(Eval7e3TruncatedAlpha(0.50f) - 1.0f / 3.0f) < 1e-6f);
  assert(std::fabs(Eval7e3TruncatedAlpha(0.66f) - 1.0f / 3.0f) < 1e-6f);
  assert(std::fabs(Eval7e3TruncatedAlpha(0.67f) - 2.0f / 3.0f) < 1e-6f);
  assert(std::fabs(Eval7e3TruncatedAlpha(0.99f) - 2.0f / 3.0f) < 1e-6f);
  assert(Eval7e3TruncatedAlpha(1.0f) == 1.0f);
  assert(Eval7e3TruncatedAlpha(2.0f) == 1.0f);
  assert(Eval7e3TruncatedAlpha(BitsToFloat(0x7FC00000u)) == 0.0f);

  // Raw resolve copy helper used in draw_util.cc.
  assert(ShouldUseRawResolveCopy(/*kRaw=*/3u, 32u, false));
  assert(ShouldUseRawResolveCopy(3u, 64u, true));
  assert(!ShouldUseRawResolveCopy(3u, 16u, false));
  assert(!ShouldUseRawResolveCopy(0u, 32u, false));
}

void TestScaleParameters() {
  assert(kGuestPixelCenterHalfOffset == 0.5f);
  assert(kHostPixelTexelFractionTolerance == 1.0f / 64.0f);
  assert(ComputeScaledAxisInv(2u) == 0.5f);
  assert(std::fabs(ComputeScaledAxisInv(3u) - (1.0f / 3.0f)) < 1e-7f);
}

void TestUcodeBackwardAnalysis() {
  // Assemble minimal Xenos PS ucode:
  // Slot 0..1: CF EXEC addr=2 count=3 sequence=0b00_01_00 (ALU, fetch, fetch)
  // Slot 2: ALU mov r2.x, r1.y  (propagates r2.x -> r1.y)
  // Slot 3: VFETCH r3, r2.x, stride=1  (marks r2.x -> traces back to r1.y!)
  // Slot 4: TFETCH2D r4, r0.xy (traces back to r0.xy for param_gen = r0)
  std::vector<uint32_t> ucode(5 * 3, 0);
  uint32_t cf0_w0 = 0, cf0_w1 = 0;
  MakeExecCf(/*addr=*/2, /*count=*/3, /*seq=*/(1u << 2) | (1u << 4),
             /*is_end=*/true, cf0_w0, cf0_w1);
  PackCfPair(cf0_w0, cf0_w1, 0u, 0u, &ucode[0]);

  MakeAluMovVector(/*dst_reg=*/2, /*dst_mask=*/0b0001u, /*src_reg=*/1,
                   /*src_swiz=*/0x01u, &ucode[2 * 3]);
  MakeVertexFetch(/*src_reg=*/2, /*src_swiz=*/0, /*dst_reg=*/3, /*stride=*/1,
                  &ucode[3 * 3]);
  MakeTextureFetch2D(/*src_reg=*/0, /*src_swiz=*/0x04u, /*dst_reg=*/4,
                     &ucode[4 * 3]);

  std::array<uint8_t, 64> vfetch_entry{};
  const bool found_vf = AnalyzePixelShaderVertexFetchInterpolators(
      ucode.data(), ucode.size(), vfetch_entry);
  assert(found_vf);
  assert((vfetch_entry[1] & 0b0010u) != 0);
  assert((vfetch_entry[1] & 0b1101u) == 0);
  assert(vfetch_entry[0] == 0u);

  const uint32_t tf_axes = AnalyzeTextureFetchCoordinatePositionAxes(
      ucode.data(), ucode.size(), /*tfetch_addr=*/4, /*param_gen=*/0);
  assert(tf_axes == 0b11u);
  assert(HasHostPixelTextureFetchCoord(ucode.data(), ucode.size(), 0, 2, 2));
}

void TestSourceContracts() {
  const std::string rtc_h = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/render_target_cache.h");
  const std::string vrtc_h = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/vulkan/"
      "vulkan_render_target_cache.h");
  const std::string vrtc_cc = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/vulkan/"
      "vulkan_render_target_cache.cc");
  const std::string tr_h = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/"
      "spirv_shader_translator.h");
  const std::string fetch_cc = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/"
      "spirv_shader_translator_fetch.cc");
  const std::string tr_cc = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/"
      "spirv_shader_translator.cc");
  const std::string rb_cc = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/"
      "spirv_shader_translator_rb.cc");
  const std::string du_cc = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/draw_util.cc");

  assert(rtc_h.find("IsTransferValueConverted7e3And8888") ==
         std::string::npos);
  assert(vrtc_h.find("IsTransferValueConverted7e3And8888") ==
         std::string::npos);
  assert(vrtc_cc.find("new_transfer_shader_key.value_convert = 0;") !=
         std::string::npos);

  // kNoZero signed repeating fraction mode wired in NormalizedToFloat.
  assert(tr_h.find("SignedRepeatingFractionMode signed_rf_mode") !=
         std::string::npos);
  assert(fetch_cc.find("SignedRepeatingFractionMode::kNoZero") !=
         std::string::npos);
  assert(fetch_cc.find("rb_vfetch::GetNormalizedMagnitudeBits") !=
         std::string::npos);
  assert(fetch_cc.find("rb_vfetch::ComputeNormalizedRepeatParams") !=
         std::string::npos);

  // 7e3 alpha truncation wired in both Host RT and FSI paths.
  assert(rb_cc.find("rb_vfetch::kSevenE3MaxRgb") != std::string::npos);
  assert(rb_cc.find("rb_vfetch::kSevenE3AlphaSteps") != std::string::npos);
  assert(rb_cc.find("rb_vfetch::kSevenE3AlphaStepInv") != std::string::npos);

  // PixelCenter & HostPixelAxes wired in translator.
  assert(tr_cc.find("IsGuestPixelCenterVertexFetchNeeded") !=
         std::string::npos);
  assert(tr_cc.find("rb_vfetch::kGuestPixelCenterHalfOffset") !=
         std::string::npos);
  assert(tr_cc.find("rb_vfetch::ComputeScaledAxisInv") != std::string::npos);
  assert(fetch_cc.find("host_pixel_axes") != std::string::npos);
  assert(fetch_cc.find("rb_vfetch::kHostPixelTexelFractionTolerance") !=
         std::string::npos);

  // Raw resolve copy wired in draw_util.cc.
  assert(du_cc.find("rb_vfetch::ShouldUseRawResolveCopy") !=
         std::string::npos);
}

}  // namespace

int main() {
  TestNormalizedVertexFetchModes();
  Test7e3AlphaTruncationAndRawResolve();
  TestScaleParameters();
  TestUcodeBackwardAnalysis();
  TestSourceContracts();
  return 0;
}
