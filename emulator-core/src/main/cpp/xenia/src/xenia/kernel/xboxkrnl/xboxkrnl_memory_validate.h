/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XBOXKRNL_XBOXKRNL_MEMORY_VALIDATE_H_
#define XENIA_KERNEL_XBOXKRNL_XBOXKRNL_MEMORY_VALIDATE_H_

#include <cstdint>

namespace xe {
namespace kernel {
namespace xboxkrnl {
namespace memory_validate {

inline constexpr uint32_t kXdkPageNoAccess = 0x00000001u;
inline constexpr uint32_t kXdkPageReadOnly = 0x00000002u;
inline constexpr uint32_t kXdkPageReadWrite = 0x00000004u;
inline constexpr uint32_t kXdkPageExecute = 0x00000010u;
inline constexpr uint32_t kXdkPageExecuteRead = 0x00000020u;
inline constexpr uint32_t kXdkPageExecuteReadWrite = 0x00000040u;
inline constexpr uint32_t kXdkPageNoCache = 0x00000200u;
inline constexpr uint32_t kXdkPageWriteCombine = 0x00000400u;
inline constexpr uint32_t kXdkMemLargePages = 0x20000000u;
inline constexpr uint32_t kXdkMem16MbPages = 0x80000000u;

inline constexpr uint32_t kHostMemProtectRead = 1u << 0;
inline constexpr uint32_t kHostMemProtectWrite = 1u << 1;
inline constexpr uint32_t kHostMemProtectNoCache = 1u << 2;
inline constexpr uint32_t kHostMemProtectWriteCombine = 1u << 3;

inline constexpr uint32_t kAllowedPhysicalAccessBits =
    kXdkPageReadOnly | kXdkPageReadWrite | kXdkPageExecuteRead |
    kXdkPageExecuteReadWrite;

inline constexpr uint32_t kAllowedPhysicalProtectMask =
    kAllowedPhysicalAccessBits | kXdkPageNoCache | kXdkPageWriteCombine |
    kXdkMemLargePages | kXdkMem16MbPages;

inline constexpr bool IsValidMmAllocatePhysicalProtect(
    uint32_t protect_bits) noexcept {
  return (protect_bits & kAllowedPhysicalAccessBits) != 0 &&
         (protect_bits & ~kAllowedPhysicalProtectMask) == 0;
}

inline constexpr uint32_t FromXdkProtectFlagsPure(uint32_t protect) noexcept {
  uint32_t result = 0;
  if ((protect & kXdkPageReadWrite) || (protect & kXdkPageExecuteReadWrite)) {
    result = kHostMemProtectRead | kHostMemProtectWrite;
  } else if ((protect & kXdkPageReadOnly) || (protect & kXdkPageExecuteRead)) {
    result = kHostMemProtectRead;
  }
  if (protect & kXdkPageNoCache) {
    result |= kHostMemProtectNoCache;
  }
  if (protect & kXdkPageWriteCombine) {
    result |= kHostMemProtectWriteCombine;
  }
  return result;
}

}  // namespace memory_validate
}  // namespace xboxkrnl
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XBOXKRNL_XBOXKRNL_MEMORY_VALIDATE_H_
