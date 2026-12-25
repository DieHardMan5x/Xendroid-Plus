/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_RESOLVE_PAGE_BITMAP_H_
#define XENIA_GPU_RESOLVE_PAGE_BITMAP_H_

#include <algorithm>
#include <bit>
#include <cstdint>

namespace xe {
namespace gpu {

// Shared 2-level 4 KiB page bitmap helpers (L1 = 32-page words, L2 = 64-block
// uint64 summary) used by TextureCache for complementary scaled_resolve_pages_
// and native_resolve_pages_ tracking (xenia-edge 830e3acf7).
inline constexpr uint32_t kResolveBitmapDefaultBufferSize =
    512u * 1024u * 1024u;
inline constexpr uint32_t kResolveBitmapL1Words =
    kResolveBitmapDefaultBufferSize >> (12 + 5);
inline constexpr uint32_t kResolveBitmapL2Words =
    kResolveBitmapDefaultBufferSize >> (12 + 5 + 6);

inline bool IsRangeInResolvePageBitmap(
    const uint32_t* pages, const uint64_t* pages_l2, uint32_t start_unscaled,
    uint32_t length_unscaled,
    uint32_t buffer_size = kResolveBitmapDefaultBufferSize) noexcept {
  if (!pages || !pages_l2) {
    return false;
  }
  start_unscaled = std::min(start_unscaled, buffer_size);
  length_unscaled = std::min(length_unscaled, buffer_size - start_unscaled);
  if (!length_unscaled) {
    return false;
  }
  const uint32_t page_first = start_unscaled >> 12;
  const uint32_t page_last = (start_unscaled + length_unscaled - 1) >> 12;
  const uint32_t block_first = page_first >> 5;
  const uint32_t block_last = page_last >> 5;
  const uint32_t l2_block_first = block_first >> 6;
  const uint32_t l2_block_last = block_last >> 6;
  for (uint32_t i = l2_block_first; i <= l2_block_last; ++i) {
    uint64_t l2_block = pages_l2[i];
    if (i == l2_block_first) {
      l2_block &= ~((UINT64_C(1) << (block_first & 63)) - 1);
    }
    if (i == l2_block_last && (block_last & 63) != 63) {
      l2_block &= (UINT64_C(1) << ((block_last & 63) + 1)) - 1;
    }
    while (l2_block) {
      const uint32_t rel = static_cast<uint32_t>(std::countr_zero(l2_block));
      l2_block &= ~(UINT64_C(1) << rel);
      const uint32_t block_index = (i << 6) + rel;
      uint32_t check_bits = UINT32_MAX;
      if (block_index == block_first) {
        check_bits &= ~((UINT32_C(1) << (page_first & 31)) - 1);
      }
      if (block_index == block_last && (page_last & 31) != 31) {
        check_bits &= (UINT32_C(1) << ((page_last & 31) + 1)) - 1;
      }
      if (pages[block_index] & check_bits) {
        return true;
      }
    }
  }
  return false;
}

inline void ClearRangeInResolvePageBitmap(uint32_t* pages, uint64_t* pages_l2,
                                          uint32_t address_first,
                                          uint32_t address_last) noexcept {
  if (!pages || !pages_l2) {
    return;
  }
  const uint32_t resolve_page_first = address_first >> 12;
  const uint32_t resolve_page_last = address_last >> 12;
  const uint32_t resolve_block_first = resolve_page_first >> 5;
  const uint32_t resolve_block_last = resolve_page_last >> 5;
  const uint32_t resolve_l2_block_first = resolve_block_first >> 6;
  const uint32_t resolve_l2_block_last = resolve_block_last >> 6;
  for (uint32_t i = resolve_l2_block_first; i <= resolve_l2_block_last; ++i) {
    uint64_t resolve_l2_block = pages_l2[i];
    if (i == resolve_l2_block_first) {
      resolve_l2_block &= ~((UINT64_C(1) << (resolve_block_first & 63)) - 1);
    }
    if (i == resolve_l2_block_last && (resolve_block_last & 63) != 63) {
      resolve_l2_block &= (UINT64_C(1) << ((resolve_block_last & 63) + 1)) - 1;
    }
    while (resolve_l2_block) {
      const uint32_t rel =
          static_cast<uint32_t>(std::countr_zero(resolve_l2_block));
      resolve_l2_block &= ~(UINT64_C(1) << rel);
      const uint32_t resolve_block_index = (i << 6) + rel;
      uint32_t resolve_keep_bits = 0;
      if (resolve_block_index == resolve_block_first) {
        resolve_keep_bits |= (UINT32_C(1) << (resolve_page_first & 31)) - 1;
      }
      if (resolve_block_index == resolve_block_last &&
          (resolve_page_last & 31) != 31) {
        resolve_keep_bits |=
            ~((UINT32_C(1) << ((resolve_page_last & 31) + 1)) - 1);
      }
      pages[resolve_block_index] &= resolve_keep_bits;
      if (pages[resolve_block_index] == 0) {
        pages_l2[i] &= ~(UINT64_C(1) << rel);
      }
    }
  }
}

inline void MarkResolveRangeInBitmaps(uint32_t* scaled_pages,
                                      uint64_t* scaled_pages_l2,
                                      uint32_t* native_pages,
                                      uint64_t* native_pages_l2,
                                      uint32_t start_unscaled,
                                      uint32_t length_unscaled,
                                      bool resolution_scaled) noexcept {
  if (!scaled_pages || !scaled_pages_l2 || !native_pages || !native_pages_l2 ||
      !length_unscaled) {
    return;
  }
  const uint32_t page_first = start_unscaled >> 12;
  const uint32_t page_last = (start_unscaled + length_unscaled - 1) >> 12;
  const uint32_t block_first = page_first >> 5;
  const uint32_t block_last = page_last >> 5;
  for (uint32_t i = block_first; i <= block_last; ++i) {
    uint32_t add_bits = UINT32_MAX;
    if (i == block_first) {
      add_bits &= ~((UINT32_C(1) << (page_first & 31)) - 1);
    }
    if (i == block_last && (page_last & 31) != 31) {
      add_bits &= (UINT32_C(1) << ((page_last & 31) + 1)) - 1;
    }
    if (resolution_scaled) {
      scaled_pages[i] |= add_bits;
      scaled_pages_l2[i >> 6] |= UINT64_C(1) << (i & 63);
      native_pages[i] &= ~add_bits;
      if (!native_pages[i]) {
        native_pages_l2[i >> 6] &= ~(UINT64_C(1) << (i & 63));
      }
    } else {
      scaled_pages[i] &= ~add_bits;
      if (!scaled_pages[i]) {
        scaled_pages_l2[i >> 6] &= ~(UINT64_C(1) << (i & 63));
      }
      native_pages[i] |= add_bits;
      native_pages_l2[i >> 6] |= UINT64_C(1) << (i & 63);
    }
  }
}

inline bool ShouldUseScaledResolveFromBitmaps(
    const uint32_t* scaled_pages, const uint64_t* scaled_pages_l2,
    const uint32_t* native_pages, const uint64_t* native_pages_l2,
    uint32_t base_start, uint32_t base_length, uint32_t mip_start,
    uint32_t mip_length,
    uint32_t buffer_size = kResolveBitmapDefaultBufferSize) noexcept {
  const bool has_scaled =
      (base_length && IsRangeInResolvePageBitmap(scaled_pages, scaled_pages_l2,
                                                 base_start, base_length,
                                                 buffer_size)) ||
      (mip_length && IsRangeInResolvePageBitmap(scaled_pages, scaled_pages_l2,
                                                mip_start, mip_length,
                                                buffer_size));
  if (!has_scaled) {
    return false;
  }
  const bool has_native =
      (base_length && IsRangeInResolvePageBitmap(native_pages, native_pages_l2,
                                                 base_start, base_length,
                                                 buffer_size)) ||
      (mip_length && IsRangeInResolvePageBitmap(native_pages, native_pages_l2,
                                                mip_start, mip_length,
                                                buffer_size));
  return !has_native;
}

}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_RESOLVE_PAGE_BITMAP_H_
