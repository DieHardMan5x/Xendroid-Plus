/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_VULKAN_VULKAN_FRAME_CHECK_ANDROID_H_
#define XENIA_UI_VULKAN_VULKAN_FRAME_CHECK_ANDROID_H_

#include <functional>
#include <string>

#include "xenia/ui/vulkan/vulkan_instance.h"

struct ANativeWindow;

namespace xe {
namespace ui {
namespace vulkan {

// The color of the frames, red, green and blue. DriverProbeActivity looks for it
// on the screen.
inline constexpr float kCheckFrameColor[] = {0.2f, 0.6f, 1.0f};

// Shows frames of one color in the window through the surface and swapchain
// functions of the instance, on a device of its own. More frames than the
// swapchain has images, so whoever consumes them has to return some.
// `consume` is called after each frame, for windows that nothing else reads.
struct FrameCheckResult {
  // Why it isn't possible, or an empty string.
  std::string error;
  // The GPU didn't finish in time. It may still use the device of the check,
  // which was left behind: the instance can't be destroyed either.
  bool gpu_is_stuck = false;
};
FrameCheckResult ShowCheckFrames(
    const VulkanInstance& instance, VkPhysicalDevice physical_device,
    ANativeWindow* window, const std::function<bool()>& consume = nullptr);

// The same, without a window: into an AImageReader.
FrameCheckResult CheckFramesOffScreen(const VulkanInstance& instance,
                                      VkPhysicalDevice physical_device);

}  // namespace vulkan
}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_VULKAN_VULKAN_FRAME_CHECK_ANDROID_H_
