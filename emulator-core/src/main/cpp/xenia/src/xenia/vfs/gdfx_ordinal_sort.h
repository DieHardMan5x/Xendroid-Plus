/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Developers. All rights reserved.                      *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_VFS_GDFX_ORDINAL_SORT_H_
#define XENIA_VFS_GDFX_ORDINAL_SORT_H_

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace xe {
namespace vfs {

// Sort GDFX directory entries in ascending directory-table ordinal order
// (matching Xbox 360 NtQueryDirectoryFile listing order, has207/xenia-edge
// e3f15839f).
template <typename EntryPtr>
inline void SortGdfxEntriesByOrdinal(
    std::vector<std::pair<uint32_t, EntryPtr>>& ordered_entries) {
  std::sort(ordered_entries.begin(), ordered_entries.end(),
            [](const auto& a, const auto& b) { return a.first < b.first; });
}

}  // namespace vfs
}  // namespace xe

#endif  // XENIA_VFS_GDFX_ORDINAL_SORT_H_
