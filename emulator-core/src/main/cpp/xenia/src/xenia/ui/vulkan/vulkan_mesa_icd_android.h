/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_VULKAN_VULKAN_MESA_ICD_ANDROID_H_
#define XENIA_UI_VULKAN_VULKAN_MESA_ICD_ANDROID_H_

#include <string>

#include "xenia/ui/vulkan/vulkan_api.h"
#include "xenia/ui/vulkan/vulkan_driver_route.h"

namespace xe {
namespace ui {
namespace vulkan {

// A Mesa driver opened as an installable client driver (ICD), the interface
// that Vulkan loaders have with drivers on desktop systems.
struct MesaIcd {
  // nullptr if the driver can't be used, with the reason in `error`.
  void* library = nullptr;
  // Has neither the window system functions nor the loader's global ones.
  PFN_vkGetInstanceProcAddr get_instance_proc_addr = nullptr;
  uint32_t interface_version = 0;
  std::string error;
};

// Reads the driver file. All false if it can't be read.
DriverFileFacts ReadDriverFile(const std::string& driver_path);

// IsDirectIcdApproved for the file as it is now. Runs nothing of the driver.
bool HasDirectIcdApproval(const std::string& driver_path);

// Opens the driver along with the libraries that it needs and that an app
// can't open by name. native_lib_dir is where the APK's libraries are.
MesaIcd OpenMesaIcd(const std::string& driver_path,
                    const DriverFileFacts& facts,
                    const std::string& native_lib_dir);

}  // namespace vulkan
}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_VULKAN_VULKAN_MESA_ICD_ANDROID_H_
