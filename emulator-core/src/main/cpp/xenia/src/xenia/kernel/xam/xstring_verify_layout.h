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
#include <cstring>

#include "xenia/base/byte_order.h"

namespace xe {
namespace kernel {
namespace xam {

// STRING_VERIFY_RESPONSE packs a 16-bit count and the 32-bit guest address of
// the results into 6 bytes, without padding between them. One HRESULT for each
// string follows (has207/xenia-edge dbf239118).
inline constexpr uint32_t kStringVerifyResponseSize = 6;

inline constexpr uint32_t GetStringVerifyResultsSize(
    uint16_t num_strings) noexcept {
  return kStringVerifyResponseSize + num_strings * uint32_t(sizeof(uint32_t));
}

// Accepts every string. `results`, at the guest address results_address, must
// have GetStringVerifyResultsSize(num_strings) bytes.
inline void WriteStringVerifyResponse(uint8_t* results,
                                      uint32_t results_address,
                                      uint16_t num_strings) noexcept {
  std::memset(results, 0, GetStringVerifyResultsSize(num_strings));
  const xe::be<uint16_t> count(num_strings);
  const xe::be<uint32_t> address(results_address + kStringVerifyResponseSize);
  std::memcpy(results, &count, sizeof(count));
  std::memcpy(results + sizeof(count), &address, sizeof(address));
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_XSTRING_VERIFY_LAYOUT_H_
