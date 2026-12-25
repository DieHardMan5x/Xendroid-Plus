/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_XAM_CONTENT_DEVICE_UTIL_H_
#define XENIA_KERNEL_XAM_XAM_CONTENT_DEVICE_UTIL_H_

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "xenia/kernel/xam/xam_content_device.h"

namespace xe {
namespace kernel {
namespace xam {

inline constexpr uint64_t kDummyStorageOneMb = 1024ull * 1024ull;
inline constexpr uint64_t kDummyStorageOneGb = 1024ull * 1024ull * 1024ull;

inline constexpr DummyDeviceInfo kDummyHddDeviceInfo = {
    DummyDeviceId::HDD,
    DeviceType::HDD,
    20ull * kDummyStorageOneGb,  // 20GB
    10ull * kDummyStorageOneGb,  // 10GB
    u"Dummy HDD",
};

inline constexpr DummyDeviceInfo kDummyOddDeviceInfo = {
    DummyDeviceId::ODD,
    DeviceType::ODD,
    7ull * kDummyStorageOneGb,  // 7GB (rough maximum)
    0ull,                       // read-only FS, so no free space
    u"Dummy ODD",
};

inline constexpr DummyDeviceInfo kDummyMuDeviceInfo = {
    DummyDeviceId::MU,
    DeviceType::MU,
    512ull * kDummyStorageOneMb,  // 512 MiB
    512ull * kDummyStorageOneMb,  // 512 MiB free
    u"Memory Unit",
};

inline constexpr bool IsMemoryUnitDeviceId(uint32_t device_id) noexcept {
  return device_id == static_cast<uint32_t>(DummyDeviceId::MU);
}

inline const DummyDeviceInfo* ResolveDummyDeviceInfo(
    uint32_t device_id, bool mount_memory_unit) noexcept {
  if (device_id == static_cast<uint32_t>(DummyDeviceId::HDD)) {
    return &kDummyHddDeviceInfo;
  }
  if (device_id == static_cast<uint32_t>(DummyDeviceId::ODD)) {
    return &kDummyOddDeviceInfo;
  }
  if (mount_memory_unit && IsMemoryUnitDeviceId(device_id)) {
    return &kDummyMuDeviceInfo;
  }
  return nullptr;
}

inline std::vector<const DummyDeviceInfo*> CollectStorageDevices(
    bool include_readonly, bool mount_memory_unit) {
  std::vector<const DummyDeviceInfo*> devices;
  devices.emplace_back(&kDummyHddDeviceInfo);
  if (include_readonly) {
    devices.emplace_back(&kDummyOddDeviceInfo);
  }
  if (mount_memory_unit) {
    devices.emplace_back(&kDummyMuDeviceInfo);
  }
  return devices;
}

// The devices to list installed content from, in order. A null |device_info|
// stands for all of them. The disc's content isn't installed.
inline std::vector<DummyDeviceId> CollectInstalledContentDevices(
    const DummyDeviceInfo* device_info, bool mount_memory_unit) {
  std::vector<DummyDeviceId> devices;
  if (!device_info || device_info->device_type == DeviceType::HDD) {
    devices.emplace_back(DummyDeviceId::HDD);
  }
  if (mount_memory_unit &&
      (!device_info || device_info->device_type == DeviceType::MU)) {
    devices.emplace_back(DummyDeviceId::MU);
  }
  return devices;
}

inline bool ResolveContentDeviceRootPath(uint32_t device_id,
                                         bool mount_memory_unit,
                                         std::string_view title_mount_path,
                                         std::string* out_root_path) {
  if (!out_root_path) {
    return false;
  }
  if (device_id == static_cast<uint32_t>(DummyDeviceId::HDD)) {
    *out_root_path = "\\Device\\Harddisk0\\Partition1\\Content\\";
    return true;
  }
  if (device_id == static_cast<uint32_t>(DummyDeviceId::ODD)) {
    out_root_path->assign(title_mount_path);
    out_root_path->append("\\content\\");
    return true;
  }
  if (mount_memory_unit && IsMemoryUnitDeviceId(device_id)) {
    *out_root_path = "\\MU\\Content\\";
    return true;
  }
  out_root_path->clear();
  return false;
}

inline bool ResolveDeviceVolumePath(uint32_t device_id, bool mount_memory_unit,
                                    bool append_backslash,
                                    std::string* out_volume_path) {
  if (!out_volume_path) {
    return false;
  }
  if (device_id == static_cast<uint32_t>(DummyDeviceId::HDD)) {
    *out_volume_path = append_backslash ? "hdd0\\" : "hdd0";
    return true;
  }
  if (mount_memory_unit && IsMemoryUnitDeviceId(device_id)) {
    *out_volume_path = append_backslash ? "mu0\\" : "mu0";
    return true;
  }
  out_volume_path->clear();
  return false;
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_XAM_CONTENT_DEVICE_UTIL_H_
