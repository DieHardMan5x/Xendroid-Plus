// SPDX-License-Identifier: WTFPL

#ifndef XENDROID_XE_ANDROID_DRIVER_PROBE_H
#define XENDROID_XE_ANDROID_DRIVER_PROBE_H

#include <memory>
#include <string>
#include <vector>

#include "xenia/ui/vulkan/vulkan_device.h"
#include "xenia/ui/vulkan/vulkan_frame_check_android.h"
#include "xenia/ui/vulkan/vulkan_instance.h"
#include "xenia/ui/vulkan/vulkan_mesa_icd_android.h"

DECLARE_string(vulkan_lib_path);
DECLARE_bool(vulkan_mali_direct_icd);

namespace xendroid {

// The check of a custom driver before the app selects it, for a process of its
// own: "OK|<device>|<Vulkan version>" or "ERR|<reason>".
//
// It starts Vulkan with the functions a game starts it with, in the order of
// VulkanProvider::Create. A check with rules of its own accepts drivers no game
// starts with, and refuses others that work.
//
// A driver opened without the loader (vulkan_mali_direct_icd) also has to show
// frames in `window`, and the reply ends with "|direct": the app then looks for
// the color of the frames on the screen.
//
// That check runs before there is an approval, so its caller has to waive it.
inline std::string ProbeVulkanDriver(
    const std::string& driver_path, ANativeWindow* window = nullptr,
    xe::ui::vulkan::DirectIcdApproval approval =
        xe::ui::vulkan::DirectIcdApproval::kRequired) {
  using xe::ui::vulkan::VulkanDevice;
  using xe::ui::vulkan::VulkanInstance;

  cvars::vulkan_lib_path = driver_path;
  std::unique_ptr<VulkanInstance> instance = VulkanInstance::Create(
      /*with_surface=*/true, /*validation_level=*/0, approval);
  if (!instance) {
    return "ERR|no Vulkan instance with what the emulator needs";
  }
  // When adrenotools can't load the driver, a game goes on with the system's.
  if (instance->custom_driver_path() != driver_path) {
    return "ERR|the driver library can't be loaded";
  }

  std::vector<VkPhysicalDevice> physical_devices;
  instance->EnumeratePhysicalDevices(physical_devices);
  if (physical_devices.empty()) {
    return "ERR|no Vulkan device for this GPU";
  }
  for (const VkPhysicalDevice physical_device : physical_devices) {
    if (!VulkanDevice::CreateIfSupported(instance.get(), physical_device,
                                         /*with_gpu_emulation=*/true,
                                         /*with_swapchain=*/true)) {
      continue;
    }
    if (instance->is_direct_icd()) {
      const xe::ui::vulkan::FrameCheckResult check =
          window ? xe::ui::vulkan::ShowCheckFrames(*instance, physical_device,
                                                   window)
                 : xe::ui::vulkan::FrameCheckResult{
                       "there is no window to show a frame in"};
      if (check.gpu_is_stuck) {
        // Still used by the device that the check left behind.
        instance.release();
      }
      if (!check.error.empty()) {
        return "ERR|the driver can't show a frame: " + check.error;
      }
    } else if (cvars::vulkan_mali_direct_icd &&
               xe::ui::vulkan::ReadDriverFile(driver_path).is_panvk &&
               !instance->IsPanVk(physical_device)) {
      // The system's loader replaces a driver that it refuses without telling.
      // The option changes nothing for files of other drivers.
      return "ERR|the phone's own driver is in use instead of this one";
    }
    // Not those of the VulkanDevice, whose version is limited to the one used.
    VkPhysicalDeviceProperties properties;
    instance->functions().vkGetPhysicalDeviceProperties(physical_device,
                                                        &properties);
    std::string name = properties.deviceName;
    for (char& c : name) {
      // '|' separates the fields, and JNI strings are not plain UTF-8.
      if (c < ' ' || c > '~' || c == '|') {
        c = ' ';
      }
    }
    return "OK|" + name + "|" +
           std::to_string(VK_API_VERSION_MAJOR(properties.apiVersion)) + "." +
           std::to_string(VK_API_VERSION_MINOR(properties.apiVersion)) + "." +
           std::to_string(VK_API_VERSION_PATCH(properties.apiVersion)) +
           (instance->is_direct_icd() ? "|direct" : "");
  }
  return "ERR|no Vulkan device with what the emulator needs";
}

}  // namespace xendroid

#endif  // XENDROID_XE_ANDROID_DRIVER_PROBE_H
