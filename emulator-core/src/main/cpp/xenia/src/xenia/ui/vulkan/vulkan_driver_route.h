/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_VULKAN_VULKAN_DRIVER_ROUTE_H_
#define XENIA_UI_VULKAN_VULKAN_DRIVER_ROUTE_H_

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace xe {
namespace ui {
namespace vulkan {

// How the Vulkan driver of a start is loaded.
enum class DriverRoute {
  // libvulkan.so of the system, with the vendor's driver.
  kSystem,
  // libvulkan.so of the system in a namespace where adrenotools puts the
  // selected driver in place of the vendor's.
  kAdrenotools,
  // The selected Mesa driver without the system's loader (Arm Mali only).
  kMesaIcd,
};

enum class GpuVendor { kAdreno, kXclipse, kMali, kOther };

// What an instance made through adrenotools turned out to be.
enum class AdrenotoolsResult {
  kNotTried,
  // The selected driver, by what the driver itself tells.
  kLoaded,
  // It has a GPU, but nothing tells that the driver is the selected one: the
  // system's loader goes on with the vendor's when it refuses a driver.
  kOtherDriver,
  // No instance, or one without a GPU. A game can't start on it.
  kFailed,
};

struct DriverRouteInputs {
  // A driver file is selected, and it exists.
  bool driver_selected = false;
  // vulkan_mali_direct_icd.
  bool option_enabled = false;
  GpuVendor gpu_vendor = GpuVendor::kOther;
  bool driver_is_panvk = false;
  // DriverFileFacts::exports_hal_module.
  bool exports_hal_module = false;
  AdrenotoolsResult adrenotools = AdrenotoolsResult::kNotTried;
  // The direct route was tried in this start and can't be used.
  bool direct_icd_failed = false;
  // IsDirectIcdApproved, or the start is the check that approves.
  bool direct_icd_approved = false;
};

// The next route to try, or the one to stay on if it's the one that was tried
// last. The direct one needs all of: the option on, a Mali GPU, a PanVK driver
// that adrenotools can't load, and the approval. Without the approval, a game
// still has to start, so what adrenotools can't load gives way to the driver of
// the system.
constexpr DriverRoute ResolveDriverRoute(const DriverRouteInputs& inputs) {
  if (!inputs.driver_selected) {
    return DriverRoute::kSystem;
  }
  if (!inputs.option_enabled || inputs.gpu_vendor != GpuVendor::kMali ||
      !inputs.driver_is_panvk) {
    return inputs.adrenotools == AdrenotoolsResult::kFailed
               ? DriverRoute::kSystem
               : DriverRoute::kAdrenotools;
  }
  if (inputs.adrenotools == AdrenotoolsResult::kLoaded) {
    return DriverRoute::kAdrenotools;
  }
  // Without the HAL module, the system's loader can never use the file, and on
  // some devices it crashes with it: not even tried.
  if (inputs.adrenotools == AdrenotoolsResult::kNotTried &&
      inputs.exports_hal_module) {
    return DriverRoute::kAdrenotools;
  }
  if (inputs.direct_icd_approved) {
    return inputs.direct_icd_failed ? DriverRoute::kSystem
                                    : DriverRoute::kMesaIcd;
  }
  return inputs.adrenotools == AdrenotoolsResult::kOtherDriver
             ? DriverRoute::kAdrenotools
             : DriverRoute::kSystem;
}

// A driver that crashes when it's opened would take the game with it on every
// start, so the direct route is only for files that have shown a frame in the
// check of the app, which runs in a process of its own (DriverProbeActivity).
enum class DirectIcdApproval {
  kRequired,
  // Only for that check.
  kWaivedForProbe,
};

// The app writes the approval next to the driver library.
inline constexpr std::string_view kDirectIcdApprovalSuffix = ".direct_ok";

// Whether `text`, the whole approval file, is for this library file on this
// kernel (uname). Any difference counts as no approval: another driver or a
// system update has to be checked again.
inline bool IsDirectIcdApproved(std::string_view text, uint64_t library_size,
                                int64_t library_mtime_seconds,
                                std::string_view kernel_release) {
  return !kernel_release.empty() &&
         text == "v1 " + std::to_string(library_size) + " " +
                     std::to_string(library_mtime_seconds) + " " +
                     std::string(kernel_release) + "\n";
}

// From the device nodes of the kernel drivers, as CustomDrivers.kt does. The
// SoC says nothing: Exynos has both Xclipse and Mali (1280, 1380) models.
constexpr GpuVendor ClassifyGpuVendor(bool has_kgsl, bool has_xclipse,
                                      bool has_mali) {
  return has_kgsl      ? GpuVendor::kAdreno
         : has_xclipse ? GpuVendor::kXclipse
         : has_mali    ? GpuVendor::kMali
                       : GpuVendor::kOther;
}

// What a driver file tells about itself without running any of its code.
struct DriverFileFacts {
  bool is_elf64 = false;
  bool is_panvk = false;
  // HAL_MODULE_INFO_SYM. The system's loader, and so adrenotools, only takes
  // drivers that export it; without it, the loader may even call nullptr.
  bool exports_hal_module = false;
  // DT_NEEDED.
  std::vector<std::string> needed;

  bool Needs(std::string_view library) const {
    for (const std::string& name : needed) {
      if (name == library) {
        return true;
      }
    }
    return false;
  }
};

namespace driver_route_internal {

template <typename T>
bool ReadAt(std::string_view file, uint64_t offset, T& out) {
  if (offset > file.size() || file.size() - offset < sizeof(T)) {
    return false;
  }
  std::memcpy(&out, file.data() + offset, sizeof(T));
  return true;
}

inline std::string_view StringAt(std::string_view file, uint64_t table_offset,
                                 uint64_t table_size, uint64_t index) {
  if (table_offset > file.size() ||
      table_size > file.size() - table_offset || index >= table_size) {
    return {};
  }
  const std::string_view table = file.substr(table_offset, table_size);
  const size_t end = table.find('\0', index);
  return end == std::string_view::npos ? std::string_view()
                                       : table.substr(index, end - index);
}

struct ElfSection {
  uint32_t type = 0;
  uint32_t link = 0;
  uint64_t offset = 0;
  uint64_t size = 0;
};

inline bool ReadSection(std::string_view file, uint64_t table_offset,
                        uint32_t count, uint32_t index, ElfSection& out) {
  constexpr uint64_t kSectionHeaderSize = 64;
  if (index >= count || table_offset > file.size()) {
    return false;
  }
  const uint64_t base = table_offset + kSectionHeaderSize * index;
  return ReadAt(file, base + 4, out.type) &&
         ReadAt(file, base + 24, out.offset) &&
         ReadAt(file, base + 32, out.size) && ReadAt(file, base + 40, out.link);
}

inline std::string ToLowerAscii(std::string_view text) {
  std::string lower(text);
  for (char& c : lower) {
    if (c >= 'A' && c <= 'Z') {
      c = char(c - 'A' + 'a');
    }
  }
  return lower;
}

}  // namespace driver_route_internal

// file_name is only the name: the folder may be called anything.
inline DriverFileFacts ReadDriverFileFacts(std::string_view file_name,
                                           std::string_view file) {
  using namespace driver_route_internal;
  DriverFileFacts facts;
  // A 64-bit little-endian ELF.
  constexpr std::string_view kElf64LittleEndian("\177ELF\2\1", 6);
  if (file.size() < 64 || file.substr(0, 6) != kElf64LittleEndian) {
    return facts;
  }
  facts.is_elf64 = true;

  const std::string name = ToLowerAscii(file_name);
  // Renamed files are found by the name that the driver reports.
  facts.is_panvk = name.find("panvk") != std::string::npos ||
                   name.find("panfrost") != std::string::npos ||
                   name.find("malisx2") != std::string::npos ||
                   file.find("panvk") != std::string_view::npos;

  uint64_t section_table = 0;
  uint16_t section_size = 0, section_count = 0;
  if (!ReadAt(file, 40, section_table) || !ReadAt(file, 58, section_size) ||
      !ReadAt(file, 60, section_count) || section_size != 64) {
    return facts;
  }
  for (uint32_t i = 0; i < section_count; ++i) {
    ElfSection section, strings;
    if (!ReadSection(file, section_table, section_count, i, section)) {
      break;
    }
    constexpr uint32_t kDynamic = 6, kDynamicSymbols = 11;
    if ((section.type != kDynamic && section.type != kDynamicSymbols) ||
        section.offset > file.size() ||
        section.size > file.size() - section.offset ||
        !ReadSection(file, section_table, section_count, section.link,
                     strings)) {
      continue;
    }
    if (section.type == kDynamic) {
      for (uint64_t at = 0; at + 16 <= section.size; at += 16) {
        int64_t tag = 0;
        uint64_t value = 0;
        ReadAt(file, section.offset + at, tag);
        ReadAt(file, section.offset + at + 8, value);
        if (tag == 0) {
          break;
        }
        if (tag == 1) {
          facts.needed.emplace_back(
              StringAt(file, strings.offset, strings.size, value));
        }
      }
      continue;
    }
    for (uint64_t at = 0; at + 24 <= section.size; at += 24) {
      uint32_t name_index = 0;
      uint16_t defined_in = 0;
      ReadAt(file, section.offset + at, name_index);
      ReadAt(file, section.offset + at + 6, defined_in);
      // 0 is an imported symbol.
      if (defined_in && StringAt(file, strings.offset, strings.size,
                                 name_index) == "HMI") {
        facts.exports_hal_module = true;
        break;
      }
    }
  }
  return facts;
}

}  // namespace vulkan
}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_VULKAN_VULKAN_DRIVER_ROUTE_H_
