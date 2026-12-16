/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Developers. All rights reserved.                      *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_XSTRING_VERIFY_LAYOUT_H_
#define XENIA_KERNEL_XAM_XSTRING_VERIFY_LAYOUT_H_

#include <cstdint>

namespace xe {
namespace kernel {
namespace xam {

// Xbox 360 STRING_VERIFY_RESPONSE uses natural 4-byte alignment (8 bytes total:
// uint16_t wNumStrings at +0x00, 2-byte pad at +0x02, uint32_t pStringResult
// at +0x04), followed by num_strings big-endian HRESULTs at +0x08
// (has207/xenia-edge dbf239118).
struct StringVerifyResponseRawLayout {
  uint16_t num_strings;
  uint16_t padding;
  uint32_t string_result_ptr;
};
static_assert(sizeof(StringVerifyResponseRawLayout) == 8);

inline constexpr uint32_t ComputeStringVerifyRequiredBufferSize(
    uint16_t num_strings) noexcept {
  return static_cast<uint32_t>(sizeof(StringVerifyResponseRawLayout)) +
         static_cast<uint32_t>(num_strings) * sizeof(uint32_t);
}

inline constexpr uint32_t ComputeStringVerifyResultArrayOffset() noexcept {
  return static_cast<uint32_t>(sizeof(StringVerifyResponseRawLayout));
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_XSTRING_VERIFY_LAYOUT_H_
