/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XBOXKRNL_XBOXKRNL_IO_HELPERS_H_
#define XENIA_KERNEL_XBOXKRNL_XBOXKRNL_IO_HELPERS_H_

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace xe {
namespace kernel {
namespace xboxkrnl {
namespace io_helpers {

inline constexpr uint8_t kXctdMagic[4] = {0x0F, 0xF5, 0x12, 0xED};

inline constexpr uint32_t kIoStatusSuccess = 0x00000000u;
inline constexpr uint32_t kIoStatusAccessDenied = 0xC0000022u;
inline constexpr uint32_t kIoStatusDirectoryNotEmpty = 0xC0000101u;

inline bool IsXctdCompressionHeader(const uint8_t* bytes,
                                      size_t length) noexcept {
  return bytes && length >= sizeof(kXctdMagic) &&
         std::memcmp(bytes, kXctdMagic, sizeof(kXctdMagic)) == 0;
}

// Portable guest-path leaf extraction honoring both '\\' and '/' on POSIX hosts.
inline std::string_view FindGuestPathLeaf(
    std::string_view guest_path) noexcept {
  const size_t pos = guest_path.find_last_of("\\/");
  if (pos == std::string_view::npos) {
    return guest_path;
  }
  return guest_path.substr(pos + 1);
}

inline constexpr uint32_t ValidateDeleteOnCloseDisposition(
    bool delete_on_close, bool is_read_only, bool is_directory,
    bool dir_has_children) noexcept {
  if (delete_on_close) {
    if (is_read_only) {
      return kIoStatusAccessDenied;
    }
    if (is_directory && dir_has_children) {
      return kIoStatusDirectoryNotEmpty;
    }
  }
  return kIoStatusSuccess;
}

inline bool ShouldQueryAndCacheXctdHeader(bool has_read_access,
                                          bool is_directory,
                                          uint64_t file_size) noexcept {
  return has_read_access && !is_directory && file_size >= sizeof(kXctdMagic);
}

// Whether a root directory field names an open directory. 0 and 0xFFFFFFFD
// (ObDosDevices) do not: the name that comes with them is a full path.
inline constexpr bool IsRootDirectoryHandle(uint32_t root_directory) noexcept {
  return root_directory != 0 && root_directory != 0xFFFFFFFDu;
}

struct RenameRelativeParts {
  bool from_device_root = false;
  std::string_view rel_target;
  std::string_view base;
  std::string_view leaf;
};

inline RenameRelativeParts SplitRenameRelativeGuestPath(
    std::string_view target_name) noexcept {
  RenameRelativeParts out;
  out.from_device_root =
      !target_name.empty() &&
      (target_name.front() == '\\' || target_name.front() == '/');
  std::string_view rel(target_name);
  while (!rel.empty() && (rel.front() == '\\' || rel.front() == '/')) {
    rel.remove_prefix(1);
  }
  out.rel_target = rel;
  const size_t sep = rel.find_last_of("\\/");
  if (sep == std::string_view::npos) {
    out.base = std::string_view{};
    out.leaf = rel;
  } else {
    out.base = rel.substr(0, sep);
    out.leaf = rel.substr(sep + 1);
  }
  return out;
}

}  // namespace io_helpers
}  // namespace xboxkrnl
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XBOXKRNL_XBOXKRNL_IO_HELPERS_H_
