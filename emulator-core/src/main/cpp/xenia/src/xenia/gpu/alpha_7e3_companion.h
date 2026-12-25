/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_ALPHA_7E3_COMPANION_H_
#define XENIA_GPU_ALPHA_7E3_COMPANION_H_

#include <algorithm>
#include <cstdint>

#include "xenia/base/math.h"
#include "xenia/gpu/xenos.h"

// The alpha of the 7e3 render targets has 2 bits on the console, which every
// blend rounds its result to, but their host images are float16. With
// vulkan_7e3_alpha_companion, each has a second, 2-bit image, blending only the
// alpha at the color location 4 + index, and the one drawn to last is copied to
// the other when it's needed there (has207/xenia-edge e43f102a8). Pure logic of
// that, without the objects of the host.

namespace xe {
namespace gpu {
namespace alpha_7e3 {

inline constexpr uint32_t kMaxColorAttachments =
    2 * xenos::kMaxColorRenderTargets;

inline constexpr uint32_t GetCompanionLocation(uint32_t color_target_index) {
  return xenos::kMaxColorRenderTargets + color_target_index;
}

inline constexpr bool Is7e3(xenos::ColorRenderTargetFormat format) {
  return format == xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT ||
         format ==
             xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT_AS_16_16_16_16;
}

// Which of the two images has an alpha the other lacks.
enum class Newer : uint8_t {
  kNeither,
  kFloat16,
  kCompanion,
};

class State {
 public:
  Newer newer() const { return newer_; }

  // Before a draw with the companion in the render pass: whether the companion
  // must take all the float16 alpha, which the draw may blend with.
  bool CompanionNeedsCopy(bool alpha_written) const {
    return alpha_written && newer_ == Newer::kFloat16;
  }
  // Before reading the float16 image, or drawing without the companion.
  bool Float16NeedsCopy() const { return newer_ == Newer::kCompanion; }
  // Whether what's written to the float16 image outside its draws, such as by
  // transfers and clears, must be written to the companion too.
  bool CompanionFollows() const { return newer_ != Newer::kFloat16; }

  // The companion was created, or doesn't have the alpha of its render target.
  void OnCompanionInvalidated() { newer_ = Newer::kFloat16; }
  void OnCopyToCompanion(bool all, bool succeeded) {
    if (!succeeded) {
      newer_ = Newer::kFloat16;
    } else if (all) {
      newer_ = Newer::kNeither;
    }
  }
  void OnCopyToFloat16(bool all, bool succeeded) {
    // If failed, the float16 alpha is all that's left.
    if (all || !succeeded) {
      newer_ = Newer::kNeither;
    }
  }
  void OnDraw(bool with_companion, bool alpha_written) {
    if (!with_companion) {
      // Even if the draw doesn't write the alpha, clears before it in the same
      // render pass may.
      newer_ = Newer::kFloat16;
    } else if (alpha_written) {
      newer_ = Newer::kCompanion;
    }
  }

 private:
  Newer newer_ = Newer::kFloat16;
};

struct Requirements {
  bool requested = false;
  // Not emulating the EDRAM in the pixel shaders.
  bool host_render_targets = false;
  // Not using render_target_7e3_as_r11g11b10.
  bool has_float16_alpha = false;
  uint32_t max_color_attachments = 0;
  uint32_t max_fragment_output_attachments = 0;
  bool independent_blend = false;
  // For copying every sample.
  bool sample_rate_shading = false;
};

enum class Support : uint8_t {
  kSupported,
  kNotRequested,
  kNoHostRenderTargets,
  kNoFloat16Alpha,
  kColorAttachments,
  kIndependentBlend,
  kSampleRateShading,
};

inline constexpr Support GetSupport(const Requirements& requirements) {
  if (!requirements.requested) {
    return Support::kNotRequested;
  }
  if (!requirements.host_render_targets) {
    return Support::kNoHostRenderTargets;
  }
  if (!requirements.has_float16_alpha) {
    return Support::kNoFloat16Alpha;
  }
  if (requirements.max_color_attachments < kMaxColorAttachments ||
      requirements.max_fragment_output_attachments < kMaxColorAttachments) {
    return Support::kColorAttachments;
  }
  if (!requirements.independent_blend) {
    return Support::kIndependentBlend;
  }
  if (!requirements.sample_rate_shading) {
    return Support::kSampleRateShading;
  }
  return Support::kSupported;
}

// To warn that the companions were requested, but can't be used, or null.
inline constexpr const char* GetUnsupportedReason(Support support) {
  switch (support) {
    case Support::kNoFloat16Alpha:
      return "render_target_7e3_as_r11g11b10 is used";
    case Support::kColorAttachments:
      return "the device has fewer than 8 color attachments";
    case Support::kIndependentBlend:
      return "the device doesn't support independentBlend";
    case Support::kSampleRateShading:
      return "the device doesn't support sampleRateShading";
    default:
      return nullptr;
  }
}

// The 7e3 ones of the color render targets in a render pass.
inline constexpr uint32_t GetCompanions(
    uint32_t color_targets_used, const xenos::ColorRenderTargetFormat (
                                     &formats)[xenos::kMaxColorRenderTargets]) {
  uint32_t companions = 0;
  for (uint32_t i = 0; i < xenos::kMaxColorRenderTargets; ++i) {
    if ((color_targets_used & (UINT32_C(1) << i)) && Is7e3(formats[i])) {
      companions |= UINT32_C(1) << i;
    }
  }
  return companions;
}

// Those of the companions' render targets where the color is converted to 7e3
// before blending, not only the result of it. The other 7e3 format blends with
// more precision.
inline constexpr uint32_t GetConvertedBeforeBlending(
    uint32_t companions, const xenos::ColorRenderTargetFormat (
                             &formats)[xenos::kMaxColorRenderTargets]) {
  for (uint32_t i = 0; i < xenos::kMaxColorRenderTargets; ++i) {
    if (formats[i] != xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT) {
      companions &= ~(UINT32_C(1) << i);
    }
  }
  return companions;
}

// With the attachments which are unused before the last one.
inline uint32_t GetColorAttachmentCount(uint32_t color_targets_used,
                                        uint32_t companions) {
  return 32 - xe::lzcnt(color_targets_used |
                        (companions << xenos::kMaxColorRenderTargets));
}

// Only the alpha, where the pixel shader has an output for the companion.
inline constexpr uint32_t GetCompanionWriteMask(uint32_t target_write_mask,
                                                uint32_t shader_companions,
                                                uint32_t color_target_index) {
  return (shader_companions & (UINT32_C(1) << color_target_index))
             ? target_write_mask & 0b1000
             : 0;
}

// The render backend truncates the blended alpha of a 7e3 render target to the 2
// bits, but the 2-bit companion rounds the result of its own blending to the
// nearest. For these ways of blending the alpha of the render target, the shader
// gives the companion another source, and its blending is different, so the
// rounded result is the truncated one over every destination alpha
// (has207/xenia-edge b9a1c0b7e, 1cc40fc13).
enum class CompanionBlend : uint32_t {
  // The blending and the source alpha of the render target.
  kGuest,
  // Source alpha * source alpha + (1 - source alpha) * destination alpha as
  // 1 * source + (1 - source) * destination. No source gives the results of the
  // source alphas 724 to 792 of 1024 in k_2_10_10_10_FLOAT_AS_16_16_16_16,
  // which are 1 instead of 2 over the destination alpha 0.
  kSrcAlpha,
  // The same as (1 - destination) * source + constant * destination with
  // kCompanionBlendConstant, which gives all the results. For draws not
  // blending with the constant themselves.
  kSrcAlphaConstant,
  // 1 * source alpha + (1 - source alpha) * destination alpha as 1 * source +
  // destination * destination. No source gives the results of the source alphas
  // 254 and 255 of 1024 in k_2_10_10_10_FLOAT_AS_16_16_16_16, which are 2
  // instead of 3 over the destination alpha 2 / 3.
  kPremultiplied,
  // The source alpha as it is: MIN or MAX of it and the destination alpha, or
  // 1 * source alpha + 0 * destination alpha (not in Xenia Edge, where without
  // blending, only the exact conversion of the colors truncates it).
  kTruncated,
  // Source alpha * source alpha + 0 * destination alpha as 1 * source.
  kSrcAlphaOnly,
};

// SystemConstants::color_unorm_max has the CompanionBlend of the render target
// here, and the bits are not used for the 7e3 formats otherwise.
inline constexpr uint32_t kCompanionBlendShift = 28;
inline constexpr uint32_t kCompanionBlendBits = 3;

// For the companions of all the render targets in one value, 0 if all of them
// are kGuest.
inline constexpr uint32_t PackCompanionBlend(CompanionBlend blend,
                                             uint32_t color_target_index) {
  return uint32_t(blend) << (kCompanionBlendBits * color_target_index);
}
inline constexpr CompanionBlend UnpackCompanionBlend(
    uint32_t companion_blends, uint32_t color_target_index) {
  return CompanionBlend(
      (companion_blends >> (kCompanionBlendBits * color_target_index)) &
      ((UINT32_C(1) << kCompanionBlendBits) - 1));
}

// The alpha of the blend constants for kSrcAlphaConstant.
inline constexpr float kCompanionBlendConstant = 0.95f;
inline constexpr float GetBlendConstantAlpha(uint32_t companion_blends,
                                             float guest_alpha) {
  for (uint32_t i = 0; i < xenos::kMaxColorRenderTargets; ++i) {
    if (UnpackCompanionBlend(companion_blends, i) ==
        CompanionBlend::kSrcAlphaConstant) {
      return kCompanionBlendConstant;
    }
  }
  return guest_alpha;
}

// The source the shader gives to the companion for a CompanionBlend: below the
// first step, and in each step from its source alpha up. The source alpha is in
// the 16-bit fixed point of k_2_10_10_10_FLOAT_AS_16_16_16_16, 1024 for 1, or
// in the thirds of k_2_10_10_10_FLOAT, which the same steps convert.
struct CompanionSources {
  CompanionBlend blend;
  float lowest;
  uint32_t step_count;
  struct Step {
    uint32_t alpha_fixed;
    float source;
    // The lowest float32 alpha rounded to the fixed point of the step, half up,
    // as without vulkan_exact_render_target_colors, the alpha isn't converted
    // to the fixed point before this.
    constexpr float GetAlpha() const {
      return (float(alpha_fixed) - 0.5f) / 1024.0f;
    }
  } steps[6];
};
inline constexpr CompanionSources kCompanionSources[] = {
    {CompanionBlend::kSrcAlpha,
     0.0f,
     5,
     {{512, 1.0f / 5.0f},
      {623, 1.0f / 3.0f},
      {793, 2.0f / 3.0f},
      {854, 4.0f / 5.0f},
      {887, 1.0f}}},
    {CompanionBlend::kSrcAlphaConstant,
     0.0f,
     6,
     {{512, 0.21f},
      {623, 0.38f},
      {724, 0.525f},
      {793, 0.715f},
      {854, 0.81f},
      {887, 1.0f}}},
    {CompanionBlend::kPremultiplied,
     1.0f / 9.0f,
     4,
     {{256, 4.0f / 9.0f},
      {512, 11.0f / 18.0f},
      {640, 7.0f / 9.0f},
      {768, 1.0f}}},
    {CompanionBlend::kTruncated,
     0.0f,
     3,
     {{256, 1.0f / 3.0f}, {512, 2.0f / 3.0f}, {768, 1.0f}}},
    {CompanionBlend::kSrcAlphaOnly,
     0.0f,
     3,
     {{512, 1.0f / 3.0f}, {724, 2.0f / 3.0f}, {887, 1.0f}}},
};

// Rows of tiles in a render target, end exclusive.
struct Rows {
  uint32_t first = 0;
  uint32_t end = 0;
};

// Of all the tiles from the start, relative to the base of the render target
// before the end of the EDRAM.
inline constexpr Rows GetRowsOfTiles(uint32_t local_start, uint32_t tile_count,
                                     uint32_t pitch_tiles,
                                     uint32_t offset_tiles) {
  if (!tile_count || !pitch_tiles) {
    return Rows{};
  }
  local_start &= xenos::kEdramTileCount - 1;
  if (local_start + tile_count > xenos::kEdramTileCount) {
    // Both the end and the beginning of the render target.
    return Rows{0, UINT32_MAX};
  }
  local_start += offset_tiles;
  return Rows{local_start / pitch_tiles,
              (local_start + tile_count + (pitch_tiles - 1)) / pitch_tiles};
}

// Including those between the two, for reading all of them at once.
inline constexpr Rows GetRowsOfBoth(const Rows& rows_0, const Rows& rows_1) {
  if (rows_0.first >= rows_0.end) {
    return rows_1;
  }
  if (rows_1.first >= rows_1.end) {
    return rows_0;
  }
  return Rows{std::min(rows_0.first, rows_1.first),
              std::max(rows_0.end, rows_1.end)};
}

// What a transfer reads from the EDRAM range in a render target.
inline constexpr Rows GetTransferredRows(uint32_t start_tiles,
                                         uint32_t end_tiles,
                                         uint32_t base_tiles,
                                         uint32_t pitch_tiles) {
  return GetRowsOfTiles(start_tiles - base_tiles, end_tiles - start_tiles,
                        pitch_tiles, 0);
}

// What a resolve reads, as in RenderTargetCache::ResolveCopyDumpRectangle.
struct DumpedTiles {
  uint32_t dump_base = 0;
  uint32_t dump_pitch = 0;
  uint32_t row_first = 0;
  uint32_t rows = 0;
  uint32_t row_first_start = 0;
  uint32_t row_last_end = 0;
};

// Including the tiles between the rows of the resolve if they're shorter than
// its pitch. The offset is for the bands of merge_tiling_bands.
inline constexpr Rows GetDumpedRows(const DumpedTiles& tiles,
                                    uint32_t base_tiles, uint32_t pitch_tiles,
                                    uint32_t band_offset_tiles) {
  if (!tiles.rows) {
    return Rows{};
  }
  const uint32_t start =
      tiles.row_first * tiles.dump_pitch + tiles.row_first_start;
  const uint32_t end = (tiles.row_first + tiles.rows - 1) * tiles.dump_pitch +
                       tiles.row_last_end;
  return GetRowsOfTiles(tiles.dump_base + start - base_tiles, end - start,
                        pitch_tiles, band_offset_tiles);
}

struct PixelRows {
  uint32_t y = 0;
  uint32_t height = 0;
  // Everything the image has.
  bool is_all = false;
};

inline constexpr PixelRows GetPixelRows(Rows rows, uint32_t tile_height_pixels,
                                        uint32_t image_height_pixels) {
  const uint64_t y = uint64_t(rows.first) * tile_height_pixels;
  const uint64_t end = std::min(uint64_t(rows.end) * tile_height_pixels,
                                uint64_t(image_height_pixels));
  if (y >= end) {
    return PixelRows{};
  }
  return PixelRows{uint32_t(y), uint32_t(end - y),
                   !y && end == image_height_pixels};
}

}  // namespace alpha_7e3
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_ALPHA_7E3_COMPANION_H_
