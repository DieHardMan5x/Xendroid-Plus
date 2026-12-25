/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Developers. All rights reserved.                      *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_CONTENT_CREATOR_UTIL_H_
#define XENIA_KERNEL_XAM_CONTENT_CREATOR_UTIL_H_

#include <cstdint>

namespace xe {
namespace kernel {
namespace xam {

inline uint64_t ResolveContentCreatorXuid(uint32_t content_type,
                                          uint32_t saved_game_type,
                                          uint8_t first_filename_byte,
                                          uint8_t shared_content_bit,
                                          uint64_t caller_xuid) noexcept {
  // User always creates saves and shared content is XUID 0's.
  if (content_type == saved_game_type &&
      !(first_filename_byte & shared_content_bit)) {
    return caller_xuid;
  }
  return 0;
}

inline uint32_t EvaluateIsCreatorFlag(uint64_t creator_xuid,
                                      uint64_t caller_xuid) noexcept {
  return (creator_xuid == caller_xuid) ? 1u : 0u;
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_CONTENT_CREATOR_UTIL_H_
