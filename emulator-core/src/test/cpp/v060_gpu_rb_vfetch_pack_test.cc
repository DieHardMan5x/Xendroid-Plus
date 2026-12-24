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

// The production formula of SpirvShaderTranslator::Quantize7e3Alpha in floats.
// The shaders generated with it are executed in v060_color_output_test.cc.
uint32_t Eval7e3PackedAlpha(float alpha, bool is_blended) {
  struct {
    float Add(float a, float b) const { return a + b; }
    float Multiply(float a, float b) const { return a * b; }
    float Floor(float a) const { return std::floor(a); }
    float Min(float a, float b) const { return std::min(a, b); }
  } arithmetic;
  // Clamped before that, with NaN to 0.
  const float clamped =
      std::isnan(alpha) ? 0.0f : std::clamp(alpha, 0.0f, 1.0f);
  return static_cast<uint32_t>(
      QuantizeSevenE3Alpha(arithmetic, clamped, is_blended));
}

// What the translated shaders calculate with these is checked, for every format,
// in v060_shader_fetch_test.cc.
void TestNormalizedVertexFetchParameters() {
  assert(GetNormalizedMagnitudeBits(10u, false) == 10u);
  assert(GetNormalizedMagnitudeBits(10u, true) == 9u);
  uint32_t mag_max = 0, msb_max = 0, exp_bias = 0, mult = 0, shift = 0;
  ComputeNormalizedRepeatParams(10, mag_max, msb_max, exp_bias, mult, shift);
  assert(mag_max == 1023u);
  assert(msb_max == 9u);
  assert(exp_bias == 116u);
  assert(mult == ((1u << 14) | (1u << 4)));
  assert(shift == 6u);
}

void Test7e3AlphaPacking() {
  assert(kSevenE3MaxRgb == 31.875f);
  assert(kSevenE3AlphaSteps == 3.0f);

  // A blended alpha is truncated to 10 bits, and is the upper 2 bits of that
  // plus 1.
  assert(Eval7e3PackedAlpha(-0.5f, true) == 0);
  assert(Eval7e3PackedAlpha(0.0f, true) == 0);
  assert(Eval7e3PackedAlpha(0.24f, true) == 0);
  assert(Eval7e3PackedAlpha(0.25f, true) == 1);
  assert(Eval7e3PackedAlpha(0.33f, true) == 1);
  assert(Eval7e3PackedAlpha(0.49f, true) == 1);
  assert(Eval7e3PackedAlpha(0.50f, true) == 2);
  assert(Eval7e3PackedAlpha(0.74f, true) == 2);
  assert(Eval7e3PackedAlpha(0.75f, true) == 3);
  assert(Eval7e3PackedAlpha(1.0f, true) == 3);
  assert(Eval7e3PackedAlpha(2.0f, true) == 3);
  assert(Eval7e3PackedAlpha(BitsToFloat(0x7FC00000u), true) == 0);
  // The thresholds, for all the 10-bit values.
  for (uint32_t i = 0; i < 1024; ++i) {
    // Slightly more, as i / 1023 may be rounded down.
    const float alpha = (static_cast<float>(i) + 0.01f) / 1023.0f;
    assert(Eval7e3PackedAlpha(alpha, true) == std::min((i + 1) >> 8, 3u));
  }
  // The 2-bit alpha stays when 0 is added to it.
  for (uint32_t i = 0; i < 4; ++i) {
    assert(Eval7e3PackedAlpha(static_cast<float>(i) / 3.0f, true) == i);
  }

  // An alpha written without blending is rounded to the nearest, half up.
  assert(Eval7e3PackedAlpha(0.0f, false) == 0);
  assert(Eval7e3PackedAlpha(0.16f, false) == 0);
  assert(Eval7e3PackedAlpha(0.17f, false) == 1);
  assert(Eval7e3PackedAlpha(0.49f, false) == 1);
  assert(Eval7e3PackedAlpha(0.50f, false) == 2);
  assert(Eval7e3PackedAlpha(0.83f, false) == 2);
  assert(Eval7e3PackedAlpha(0.84f, false) == 3);
  assert(Eval7e3PackedAlpha(1.0f, false) == 3);
  assert(Eval7e3PackedAlpha(2.0f, false) == 3);
  assert(Eval7e3PackedAlpha(BitsToFloat(0x7FC00000u), false) == 0);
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
  const std::string fetch_cc = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/"
      "spirv_shader_translator_fetch.cc");
  const std::string tr_cc = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/"
      "spirv_shader_translator.cc");
  const std::string du_cc = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/draw_util.cc");

  // An 8_8_8_8 render target reusing 7e3 tiles in place is decoded when the
  // draw blends over it. Without the 7e3 companion image (e43f102a8), which is
  // optional, that's the only thing keeping HDR data from showing as colored
  // garbage there.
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

  assert(fetch_cc.find("rb_vfetch::GetNormalizedMagnitudeBits") !=
         std::string::npos);
  assert(fetch_cc.find("rb_vfetch::ComputeNormalizedRepeatParams") !=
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
  TestNormalizedVertexFetchParameters();
  Test7e3AlphaPacking();
  TestRawResolveCopy();
  TestScaleParameters();
  TestSourceContracts();
  return 0;
}
