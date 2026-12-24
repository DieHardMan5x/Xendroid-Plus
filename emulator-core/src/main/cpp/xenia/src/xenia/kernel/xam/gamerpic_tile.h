/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Emulator. All rights reserved.                        *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_GAMERPIC_TILE_H_
#define XENIA_KERNEL_XAM_GAMERPIC_TILE_H_

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "xenia/kernel/title_id_utils.h"

namespace xe {
namespace kernel {
namespace xam {

// The title, big picture and small picture IDs a gamer picture key names.
using GamerTileIds = std::array<uint32_t, 3>;

inline constexpr GamerTileIds kDefaultGamerTileIds = {kDashboardID, 0x00020000,
                                                      0x00010000};

// Wider than any texture the GPU takes; bounds what a title's stride allocates.
inline constexpr uint32_t kMaxGamerTileStride = 0x8000;

// Each ID is an 8 character hex field at a fixed offset that ends at a null, so
// a short or non-hex key still parses.
inline GamerTileIds ParseGamerTileKey(std::u16string_view key) {
  GamerTileIds ids = {};
  for (size_t i = 0; i < ids.size(); ++i) {
    std::string field;
    for (size_t j = i * 8; j < std::min(key.size(), i * 8 + 8) && key[j]; ++j) {
      field.push_back(key[j] < 0x80 ? char(key[j]) : '?');
    }
    ids[i] = uint32_t(std::strtoul(field.c_str(), nullptr, 16));
  }
  return ids;
}

// The picture |image_id| of |title_id|, from the first of |slots| profiles whose
// picture key names it. |get_key| gives a slot's key, if it has a profile and a
// key; |get_icon| its big or small picture. An avatar key names the default one.
template <typename GetKey, typename GetIcon>
std::span<const uint8_t> FindGamerPictureByImageId(uint32_t title_id,
                                                   uint64_t image_id,
                                                   uint32_t slots,
                                                   GetKey get_key,
                                                   GetIcon get_icon) {
  for (uint32_t slot = 0; slot < slots; ++slot) {
    const std::optional<std::u16string> key = get_key(slot);
    if (!key) {
      continue;
    }
    GamerTileIds ids = ParseGamerTileKey(*key);
    if (IsGamerPictureAvatar(ids[0])) {
      ids = kDefaultGamerTileIds;
    }
    if (ids[0] != title_id || (image_id != ids[1] && image_id != ids[2])) {
      continue;
    }
    const std::span<const uint8_t> picture =
        get_icon(slot, image_id != ids[1]);
    if (!picture.empty()) {
      return picture;
    }
  }
  return {};
}

// Writes an R8G8B8A8 picture as A8R8G8B8 into the |rows| * |stride| bytes of
// |texture|. The picture's size comes from a file and the texture's from the
// title, so what doesn't fit is left out.
inline void WriteGamerTileTexture(const uint8_t* rgba, size_t width,
                                  size_t height, uint8_t* texture,
                                  size_t stride, size_t rows) {
  std::memset(texture, 0, stride * rows);
  const size_t columns = std::min(width, stride / 4);
  for (size_t y = 0; y < std::min(height, rows); ++y) {
    const uint8_t* source = rgba + y * width * 4;
    uint8_t* destination = texture + y * stride;
    for (size_t x = 0; x < columns; ++x, source += 4, destination += 4) {
      destination[0] = source[3];
      destination[1] = source[0];
      destination[2] = source[1];
      destination[3] = source[2];
    }
  }
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_GAMERPIC_TILE_H_
