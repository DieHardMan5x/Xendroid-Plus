// Native C++20 unit test for Entrega 3 (5385dc6f3 + 94f5defc1): Float24 Depth
// Per-Range tracking + Early-Z Skip (GEQUAL/LESS under truncation).

#include <cassert>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>

#include "xenia/gpu/depth_float24_range.h"

using namespace xe::gpu::depth_float24;

namespace {

std::string ReadSourceFile(const char* rel_path) {
  std::ifstream f(rel_path);
  assert(f.is_open() && "Failed to open source file");
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

void TestTransferMarksFloat24GuestPrecision() {
  // Color or unorm24 source transferred to kD24FS8 sets guest precision.
  assert(ShouldTransferMarkFloat24GuestPrecision(
      /*host_depth_encoding_different=*/true,
      /*has_resolve_clear_cutout=*/false,
      /*dest_is_d24fs8=*/true,
      /*depth_bits_target_is_d24fs8=*/false));

  // Same-format kD24FS8 -> kD24FS8 does NOT force guest precision.
  assert(!ShouldTransferMarkFloat24GuestPrecision(true, false, true, true));

  // Resolve clear cutout stays exact, does not mark guest precision.
  assert(!ShouldTransferMarkFloat24GuestPrecision(true, true, true, false));

  // When host depth encoding matches (global PS float24), not needed.
  assert(!ShouldTransferMarkFloat24GuestPrecision(false, false, true, false));
}

void TestEarlyZSkipAndRangeEvaluation() {
  // Clear / overwrite (z_enable && z_write && kAlways && !alpha_test_or_kill)
  // drops guest precision.
  assert(IsDepthOverwrittenByDraw(true, true, kCompareAlways, false));
  // Alpha test, alpha-to-coverage, or pixel shader kill leaves pixels
  // potentially discarded, so depth is NOT unconditionally overwritten.
  assert(!IsDepthOverwrittenByDraw(true, true, kCompareAlways,
                                   /*alpha_test_or_kill=*/true));
  auto eval = EvaluateRangeDepthFloat24(true, /*depth_overwritten=*/true,
                                        /*depth_float24_round=*/false,
                                        kCompareAlways, true);
  assert(!eval.load_guest_depth_everywhere && !eval.convert_in_pixel_shader);

  // When alpha_test_or_kill=true prevents depth_overwritten on kAlways,
  // range_float24_guest_precision remains active and converts in PS.
  const bool overwritten_with_kill =
      IsDepthOverwrittenByDraw(true, true, kCompareAlways, true);
  assert(!overwritten_with_kill);
  eval = EvaluateRangeDepthFloat24(true, overwritten_with_kill, false,
                                   kCompareAlways, true);
  assert(eval.load_guest_depth_everywhere && eval.convert_in_pixel_shader);

  // Without sampleRateShading, per-range PS conversion cannot run.
  eval = EvaluateRangeDepthFloat24(true, false, false, kCompareEqual,
                                   /*conversion_supported=*/false);
  assert(!eval.load_guest_depth_everywhere && !eval.convert_in_pixel_shader);

  // Under truncation (!round), kGreaterEqual and kLess skip PS conversion so
  // TBDR Early-Z / LRZ stays enabled while still loading guest depth.
  eval = EvaluateRangeDepthFloat24(true, false, false, kCompareGreaterEqual,
                                   true);
  assert(eval.load_guest_depth_everywhere && !eval.convert_in_pixel_shader);

  eval = EvaluateRangeDepthFloat24(true, false, false, kCompareLess, true);
  assert(eval.load_guest_depth_everywhere && !eval.convert_in_pixel_shader);

  // Under rounding, kLess and kGreaterEqual still convert in PS.
  eval = EvaluateRangeDepthFloat24(true, false, /*depth_float24_round=*/true,
                                   kCompareGreaterEqual, true);
  assert(eval.load_guest_depth_everywhere && eval.convert_in_pixel_shader);

  // kEqual / kNotEqual / kLessEqual always convert when guest precision active.
  for (uint32_t op : {kCompareEqual, kCompareNotEqual, kCompareLessEqual}) {
    eval = EvaluateRangeDepthFloat24(true, false, false, op, true);
    assert(eval.load_guest_depth_everywhere && eval.convert_in_pixel_shader);
  }

  // ShouldRangeDrawConvertDepthToFloat24 requires depth_test_enable too.
  assert(!ShouldRangeDrawConvertDepthToFloat24(true, /*depth_test_enable=*/false,
                                               false, kCompareEqual));
  assert(!ShouldRangeDrawConvertDepthToFloat24(true, true, false,
                                               kCompareGreaterEqual));
  assert(ShouldRangeDrawConvertDepthToFloat24(true, true, false, kCompareEqual));
}

void TestSourceContracts() {
  const std::string rtc_h = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/render_target_cache.h");
  const std::string rtc_cc = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/render_target_cache.cc");
  const std::string vrtc_h = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/vulkan/"
      "vulkan_render_target_cache.h");
  const std::string vpc_h = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/vulkan/"
      "vulkan_pipeline_cache.h");
  const std::string gsc_cc = ReadSourceFile(
      "emulator-core/src/main/cpp/xenia/src/xenia/gpu/"
      "guest_spirv_shader_cache.cc");

  assert(rtc_h.find("float24_guest_precision") != std::string::npos);
  assert(rtc_h.find("IsDrawDepthFloat24Converted") != std::string::npos);
  assert(rtc_cc.find("depth_float24_range.h") != std::string::npos);
  assert(rtc_cc.find("alpha_test_or_kill") != std::string::npos);
  assert(vrtc_h.find("IsDepthFloat24ConversionSupported") != std::string::npos);
  assert(vrtc_h.find("IsTransferValueConverted7e3And8888") ==
         std::string::npos);
  assert(vpc_h.find("depth_float24_convert : 1") != std::string::npos);
  assert(vpc_h.find("kVersion = 0x20261216") != std::string::npos);
  assert(gsc_cc.find("ShouldRangeDrawConvertDepthToFloat24") !=
         std::string::npos);
}

}  // namespace

int main() {
  TestTransferMarksFloat24GuestPrecision();
  TestEarlyZSkipAndRangeEvaluation();
  TestSourceContracts();
  return 0;
}
