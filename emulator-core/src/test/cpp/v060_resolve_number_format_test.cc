// Pure C++20 unit & source-contract tests for Xendroid+ 0.6.0 A1:
// On-demand lazy accurate resolve compute shaders & default-enabled
// integer/signed resolve packing and texture fetch number formats.

#include "xenia/gpu/resolve_accuracy_policy.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

namespace {

using xe::gpu::draw_util::DoesResolveNeedAccurateNumberFormatShaderRaw;
using xe::gpu::draw_util::kResolveAccuracyColorFormat8888Gamma;
using xe::gpu::draw_util::kResolveAccuracyNumberFloat;
using xe::gpu::draw_util::kResolveAccuracyNumberUnsignedRepeatingFraction;

constexpr uint32_t kFormat8888 = 0u;
constexpr uint32_t kFormat8888Gamma = kResolveAccuracyColorFormat8888Gamma;
constexpr uint32_t kFormat16_16_16_16 = 5u;
constexpr uint32_t kFormat16_16Float = 6u;
constexpr uint32_t kFormat2_10_10_10Float = 3u;

constexpr uint32_t kNumUrf = kResolveAccuracyNumberUnsignedRepeatingFraction;
constexpr uint32_t kNumSrf = 1u;
constexpr uint32_t kNumUInt = 2u;
constexpr uint32_t kNumSInt = 3u;
constexpr uint32_t kNumUFrac = 4u;
constexpr uint32_t kNumSFrac = 5u;
constexpr uint32_t kNumFloat = kResolveAccuracyNumberFloat;

std::string ReadFileText(const std::string& path) {
  std::ifstream ifs(path);
  assert(ifs.is_open() && "Failed to open source file for contract test");
  std::ostringstream oss;
  oss << ifs.rdbuf();
  return oss.str();
}

void TestLazyAccurateSelectionMatrix() {
  // Fast-path: ordinary unsigned-repeating-fraction and float resolves stay
  // on lean fast-format shaders even when auto_accurate is enabled.
  assert(!DoesResolveNeedAccurateNumberFormatShaderRaw(
      false, kFormat8888, false, kNumUrf, 0, false, true));
  assert(!DoesResolveNeedAccurateNumberFormatShaderRaw(
      false, kFormat16_16Float, false, kNumFloat, 0, false, true));
  assert(!DoesResolveNeedAccurateNumberFormatShaderRaw(
      false, kFormat2_10_10_10Float, false, kNumUrf, 2, false, true));

  // Depth resolves never need accurate color number-format shaders unless forced.
  assert(!DoesResolveNeedAccurateNumberFormatShaderRaw(
      true, kFormat8888, true, kNumUInt, 0, false, true));
  assert(DoesResolveNeedAccurateNumberFormatShaderRaw(
      true, kFormat8888, false, kNumUrf, 0, true, false));

  // Signed / integer / fractional number formats trigger on-demand ACCURATE
  // compute shaders (Sleeping Dogs, Crysis, MW2 HDR / integer resolves).
  for (uint32_t fmt : {kNumSrf, kNumUInt, kNumSInt, kNumUFrac, kNumSFrac}) {
    assert(DoesResolveNeedAccurateNumberFormatShaderRaw(
        false, kFormat16_16_16_16, false, fmt, 0, false, true));
    assert(!DoesResolveNeedAccurateNumberFormatShaderRaw(
        false, kFormat16_16_16_16, false, fmt, 0, false, false));
  }

  // PWL gamma decode triggers ACCURATE only for k_8_8_8_8_GAMMA.
  assert(DoesResolveNeedAccurateNumberFormatShaderRaw(
      false, kFormat8888Gamma, true, kNumUrf, 0, false, true));
  assert(!DoesResolveNeedAccurateNumberFormatShaderRaw(
      false, kFormat8888, true, kNumUrf, 0, false, true));

  // Explicit force_accurate override always selects ACCURATE.
  assert(DoesResolveNeedAccurateNumberFormatShaderRaw(
      false, kFormat8888, false, kNumUrf, 0, true, false));
}

void TestSourceContracts(const std::string& cpp_root) {
  const std::string gpu_flags_h =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/gpu_flags.h");
  const std::string gpu_flags_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/gpu_flags.cc");
  const std::string draw_util_h =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/draw_util.h");
  const std::string draw_util_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/draw_util.cc");
  const std::string tex_cache_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/texture_cache.cc");
  const std::string vrtc_h = ReadFileText(
      cpp_root + "/xenia/src/xenia/gpu/vulkan/vulkan_render_target_cache.h");
  const std::string vrtc_cc = ReadFileText(
      cpp_root + "/xenia/src/xenia/gpu/vulkan/vulkan_render_target_cache.cc");

  assert(gpu_flags_h.find("DECLARE_bool(accurate_resolve_number_formats_auto);") !=
         std::string::npos);
  assert(gpu_flags_cc.find("accurate_resolve_number_formats_auto, true,") !=
         std::string::npos);

  assert(draw_util_h.find("resolve_accuracy_policy.h") != std::string::npos);
  assert(draw_util_cc.find("resolve_copy_dest_number_packing, true,") !=
         std::string::npos);
  assert(draw_util_cc.find("UPDATE_from_bool(resolve_copy_dest_number_packing,") !=
         std::string::npos);
  assert(draw_util_cc.find("accurate_resolve_number_formats_auto") !=
         std::string::npos);

  assert(tex_cache_cc.find("texture_integer_num_format, true,") !=
         std::string::npos);
  assert(tex_cache_cc.find("UPDATE_from_bool(texture_integer_num_format,") !=
         std::string::npos);

  // Lazy ACCURATE pipeline slots + fast-format default preserved.
  assert(vrtc_h.find("resolve_copy_accurate_pipelines_") != std::string::npos);
  assert(vrtc_h.find("resolve_copy_accurate_native_pipelines_") !=
         std::string::npos);
  assert(vrtc_h.find("GetResolveCopyPipeline(") != std::string::npos);
  assert(vrtc_cc.find("DoesResolveNeedAccurateNumberFormatShader(") !=
         std::string::npos);
  assert(vrtc_cc.find("kResolveCopyShadersFastFormats") != std::string::npos);
  assert(vrtc_cc.find("resolve_copy_accurate_pipelines_[idx]") !=
         std::string::npos);
  assert(vrtc_cc.find("resolve_copy_accurate_native_pipelines_[idx]") !=
         std::string::npos);
}

}  // namespace

int main(int argc, char** argv) {
  TestLazyAccurateSelectionMatrix();
  if (argc > 1) {
    TestSourceContracts(argv[1]);
  }
  std::printf("v060_resolve_number_format_test: PASS\n");
  return 0;
}
