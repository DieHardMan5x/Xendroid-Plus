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

// xenos.h brings base/math.h, which is not clean with -Wall.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-function"
#include "xenia/gpu/gpu_rb_vfetch_helpers.h"
#include "xenia/gpu/xenos.h"
#pragma GCC diagnostic pop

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

// Like SpirvShaderTranslator::FSI_ClampAndPackColor for k_2_10_10_10_FLOAT.
uint32_t Eval7e3PackedAlpha(float alpha) {
  if (std::isnan(alpha)) {
    return 0;
  }
  const float clamped = std::clamp(alpha, 0.0f, 1.0f);
  return static_cast<uint32_t>(std::floor(clamped * kSevenE3AlphaSteps));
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

void Test7e3AlphaTruncation() {
  assert(kSevenE3MaxRgb == 31.875f);
  assert(kSevenE3AlphaSteps == 3.0f);

  // 7e3 2-bit alpha truncation: [0, 1/3, 2/3, 1].
  assert(Eval7e3PackedAlpha(-0.5f) == 0);
  assert(Eval7e3PackedAlpha(0.0f) == 0);
  assert(Eval7e3PackedAlpha(0.33f) == 0);
  assert(Eval7e3PackedAlpha(0.34f) == 1);
  assert(Eval7e3PackedAlpha(0.50f) == 1);
  assert(Eval7e3PackedAlpha(0.66f) == 1);
  assert(Eval7e3PackedAlpha(0.67f) == 2);
  assert(Eval7e3PackedAlpha(0.99f) == 2);
  assert(Eval7e3PackedAlpha(1.0f) == 3);
  assert(Eval7e3PackedAlpha(2.0f) == 3);
  assert(Eval7e3PackedAlpha(BitsToFloat(0x7FC00000u)) == 0);
}

void TestRawResolveCopy() {
  using xe::gpu::xenos::CopyCommand;
  // Only the raw command, and only into a destination of the same size.
  assert(ShouldUseRawResolveCopy(CopyCommand::kRaw, 32u, false));
  assert(ShouldUseRawResolveCopy(CopyCommand::kRaw, 64u, true));
  assert(!ShouldUseRawResolveCopy(CopyCommand::kRaw, 64u, false));
  assert(!ShouldUseRawResolveCopy(CopyCommand::kRaw, 32u, true));
  assert(!ShouldUseRawResolveCopy(CopyCommand::kRaw, 16u, false));
  assert(!ShouldUseRawResolveCopy(CopyCommand::kConvert, 32u, false));
  assert(!ShouldUseRawResolveCopy(CopyCommand::kConvertTo1111, 32u, false));
  assert(!ShouldUseRawResolveCopy(CopyCommand::kNull, 32u, false));
}

void TestScaleParameters() {
  assert(kGuestPixelCenterHalfOffset == 0.5f);
  assert(kHostPixelTexelFractionTolerance == 1.0f / 64.0f);
  assert(ComputeScaledAxisInv(2u) == 0.5f);
  assert(std::fabs(ComputeScaledAxisInv(3u) - (1.0f / 3.0f)) < 1e-7f);
}

void TestSourceContracts() {
  const std::string rtc_h = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/render_target_cache.h");
  const std::string rtc_cc = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/render_target_cache.cc");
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

  // An 8_8_8_8 render target reusing 7e3 tiles in place is decoded when the
  // draw blends over it. Without the 7e3 companion image (e43f102a8), that's
  // the only thing keeping HDR data from showing as colored garbage there.
  assert(rtc_h.find("IsTransferValueConverted7e3And8888") !=
         std::string::npos);
  assert(rtc_cc.find("value_convert_7e3_8888_reuse, true,") !=
         std::string::npos);
  assert(vrtc_cc.find("IsTransferValueConverted7e3And8888(source_rt_key, "
                      "dest_rt_key)") != std::string::npos);
  assert(vrtc_cc.find("value_convert = 0;") == std::string::npos);
  for (const char* settings_file :
       {"SettingCatalog.kt", "SettingDescriptions.kt", "SettingsSchema.kt"}) {
    assert(ReadSourceFile((std::string("app/src/main/java/xendroid/compose/"
                                       "settings/") +
                           settings_file)
                              .c_str())
               .find("value_convert_7e3_8888_reuse") != std::string::npos);
  }

  // kNoZero signed repeating fraction mode wired in NormalizedToFloat.
  assert(tr_h.find("SignedRepeatingFractionMode signed_rf_mode") !=
         std::string::npos);
  assert(fetch_cc.find("SignedRepeatingFractionMode::kNoZero") !=
         std::string::npos);
  assert(fetch_cc.find("rb_vfetch::GetNormalizedMagnitudeBits") !=
         std::string::npos);
  assert(fetch_cc.find("rb_vfetch::ComputeNormalizedRepeatParams") !=
         std::string::npos);

  // 7e3 alpha is truncated to 2 bits only when packing the result of blending
  // for the EDRAM. On the host render target path, the shader output is also
  // the source of blending, whose alpha factors take it before truncation.
  assert(rb_cc.find("rb_vfetch::kSevenE3MaxRgb") != std::string::npos);
  const size_t alpha_steps_pos = rb_cc.find("rb_vfetch::kSevenE3AlphaSteps");
  assert(alpha_steps_pos != std::string::npos);
  assert(alpha_steps_pos >
         rb_cc.find("SpirvShaderTranslator::FSI_ClampAndPackColor("));
  assert(rb_cc.find("rb_vfetch::kSevenE3AlphaSteps", alpha_steps_pos + 1) ==
         std::string::npos);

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
  Test7e3AlphaTruncation();
  TestRawResolveCopy();
  TestScaleParameters();
  TestSourceContracts();
  return 0;
}
