/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/ui/vulkan/vulkan_frame_check_android.h"

#if XE_PLATFORM_ANDROID || XE_PLATFORM_xendroid

#include <dlfcn.h>

#include <algorithm>
#include <memory>
#include <vector>

#include "xenia/base/logging.h"

namespace xe {
namespace ui {
namespace vulkan {
namespace {

constexpr uint64_t kTimeoutNs = 3000000000;
constexpr uint32_t kCheckWidth = 256;
constexpr uint32_t kCheckHeight = 144;

struct CheckFunctions {
  PFN_vkDestroyDevice vkDestroyDevice = nullptr;
  PFN_vkGetDeviceQueue vkGetDeviceQueue = nullptr;
  PFN_vkCreateSwapchainKHR vkCreateSwapchainKHR = nullptr;
  PFN_vkDestroySwapchainKHR vkDestroySwapchainKHR = nullptr;
  PFN_vkGetSwapchainImagesKHR vkGetSwapchainImagesKHR = nullptr;
  PFN_vkAcquireNextImageKHR vkAcquireNextImageKHR = nullptr;
  PFN_vkQueuePresentKHR vkQueuePresentKHR = nullptr;
  PFN_vkCreateCommandPool vkCreateCommandPool = nullptr;
  PFN_vkDestroyCommandPool vkDestroyCommandPool = nullptr;
  PFN_vkResetCommandPool vkResetCommandPool = nullptr;
  PFN_vkAllocateCommandBuffers vkAllocateCommandBuffers = nullptr;
  PFN_vkBeginCommandBuffer vkBeginCommandBuffer = nullptr;
  PFN_vkEndCommandBuffer vkEndCommandBuffer = nullptr;
  PFN_vkCmdPipelineBarrier vkCmdPipelineBarrier = nullptr;
  PFN_vkCmdClearColorImage vkCmdClearColorImage = nullptr;
  PFN_vkCreateSemaphore vkCreateSemaphore = nullptr;
  PFN_vkDestroySemaphore vkDestroySemaphore = nullptr;
  PFN_vkCreateFence vkCreateFence = nullptr;
  PFN_vkDestroyFence vkDestroyFence = nullptr;
  PFN_vkResetFences vkResetFences = nullptr;
  PFN_vkWaitForFences vkWaitForFences = nullptr;
  PFN_vkQueueSubmit vkQueueSubmit = nullptr;
};

// Everything the check creates, destroyed in the reverse order. Not to be
// destroyed before FinishGpuWork returns true.
class FrameCheck {
 public:
  FrameCheck(const VulkanInstance& instance, VkPhysicalDevice physical_device)
      : instance_(instance), physical_device_(physical_device) {}

  ~FrameCheck() {
    if (device_) {
      if (fence_) {
        fn_.vkDestroyFence(device_, fence_, nullptr);
      }
      if (acquire_semaphore_) {
        fn_.vkDestroySemaphore(device_, acquire_semaphore_, nullptr);
      }
      for (VkSemaphore semaphore : present_semaphores_) {
        fn_.vkDestroySemaphore(device_, semaphore, nullptr);
      }
      if (command_pool_) {
        fn_.vkDestroyCommandPool(device_, command_pool_, nullptr);
      }
      if (swapchain_) {
        fn_.vkDestroySwapchainKHR(device_, swapchain_, nullptr);
      }
      if (fn_.vkDestroyDevice) {
        fn_.vkDestroyDevice(device_, nullptr);
      }
    }
    if (surface_) {
      instance_.functions().vkDestroySurfaceKHR(instance_.instance(), surface_,
                                                nullptr);
    }
  }

  std::string Run(ANativeWindow* window, const std::function<bool()>& consume) {
    if (std::string error = CreateDevice(); !error.empty()) {
      return error;
    }
    if (std::string error = CreateSwapchain(window); !error.empty()) {
      return error;
    }
    for (size_t i = 0; i < images_.size() + 2; ++i) {
      if (std::string error = ShowFrame(); !error.empty()) {
        return error;
      }
      if (consume && !consume()) {
        return "the frame didn't get to the window";
      }
    }
    return {};
  }

  // Instead of vkDeviceWaitIdle, which has no time limit. False if the GPU may
  // still use the objects.
  bool FinishGpuWork() {
    if (gpu_is_stuck_) {
      return false;
    }
    VkResult result = VK_SUCCESS;
    if (fence_pending_) {
      result = WaitForFence();
    }
    // The presentation comes after the fence of its frame.
    if (result == VK_SUCCESS && submitted_) {
      result = fn_.vkQueueSubmit(queue_, 0, nullptr, fence_);
      if (result == VK_SUCCESS) {
        result = WaitForFence();
      }
    }
    // Objects of a lost device may be destroyed.
    return result == VK_SUCCESS || result == VK_ERROR_DEVICE_LOST;
  }

 private:
  VkResult WaitForFence() {
    const VkResult result =
        fn_.vkWaitForFences(device_, 1, &fence_, VK_TRUE, kTimeoutNs);
    fence_pending_ = result != VK_SUCCESS;
    gpu_is_stuck_ = result == VK_TIMEOUT;
    if (!fence_pending_) {
      fn_.vkResetFences(device_, 1, &fence_);
    }
    return result;
  }

  static std::string Failure(const char* function, VkResult result) {
    return std::string(function) + " returned " +
           std::to_string(int32_t(result));
  }

  std::string CreateDevice() {
    const VulkanInstance::Functions& ifn = instance_.functions();
    if (!ifn.vkCreateAndroidSurfaceKHR) {
      return "no surface functions";
    }
    uint32_t family_count = 0;
    ifn.vkGetPhysicalDeviceQueueFamilyProperties(physical_device_,
                                                 &family_count, nullptr);
    std::vector<VkQueueFamilyProperties> families(family_count);
    ifn.vkGetPhysicalDeviceQueueFamilyProperties(
        physical_device_, &family_count, families.data());
    const auto family = std::find_if(
        families.cbegin(), families.cend(),
        [](const VkQueueFamilyProperties& properties) {
          return properties.queueFlags & VK_QUEUE_GRAPHICS_BIT;
        });
    if (family == families.cend()) {
      return "no graphics queue";
    }
    queue_family_ = uint32_t(family - families.cbegin());

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {
        VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue_info.queueFamilyIndex = queue_family_;
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &priority;
    const char* const extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo device_info = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    device_info.queueCreateInfoCount = 1;
    device_info.pQueueCreateInfos = &queue_info;
    device_info.enabledExtensionCount = 1;
    device_info.ppEnabledExtensionNames = &extension;
    if (const VkResult result = ifn.vkCreateDevice(
            physical_device_, &device_info, nullptr, &device_);
        result != VK_SUCCESS) {
      device_ = VK_NULL_HANDLE;
      return Failure("vkCreateDevice", result);
    }
    bool loaded = true;
#define LOAD(name)                                                         \
  loaded &= (fn_.name = PFN_##name(                                        \
                 ifn.vkGetDeviceProcAddr(device_, #name))) != nullptr
    LOAD(vkDestroyDevice);
    LOAD(vkGetDeviceQueue);
    LOAD(vkCreateSwapchainKHR);
    LOAD(vkDestroySwapchainKHR);
    LOAD(vkGetSwapchainImagesKHR);
    LOAD(vkAcquireNextImageKHR);
    LOAD(vkQueuePresentKHR);
    LOAD(vkCreateCommandPool);
    LOAD(vkDestroyCommandPool);
    LOAD(vkResetCommandPool);
    LOAD(vkAllocateCommandBuffers);
    LOAD(vkBeginCommandBuffer);
    LOAD(vkEndCommandBuffer);
    LOAD(vkCmdPipelineBarrier);
    LOAD(vkCmdClearColorImage);
    LOAD(vkCreateSemaphore);
    LOAD(vkDestroySemaphore);
    LOAD(vkCreateFence);
    LOAD(vkDestroyFence);
    LOAD(vkResetFences);
    LOAD(vkWaitForFences);
    LOAD(vkQueueSubmit);
#undef LOAD
    if (!loaded) {
      return "missing device functions";
    }
    fn_.vkGetDeviceQueue(device_, queue_family_, 0, &queue_);
    return {};
  }

  std::string CreateSwapchain(ANativeWindow* window) {
    const VulkanInstance::Functions& ifn = instance_.functions();
    VkAndroidSurfaceCreateInfoKHR surface_info = {
        VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    surface_info.window = window;
    if (const VkResult result = ifn.vkCreateAndroidSurfaceKHR(
            instance_.instance(), &surface_info, nullptr, &surface_);
        result != VK_SUCCESS) {
      surface_ = VK_NULL_HANDLE;
      return Failure("vkCreateAndroidSurfaceKHR", result);
    }
    VkSurfaceCapabilitiesKHR capabilities = {};
    if (const VkResult result = ifn.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
            physical_device_, surface_, &capabilities);
        result != VK_SUCCESS) {
      return Failure("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", result);
    }
    VkSwapchainCreateInfoKHR swapchain_info = {
        VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    swapchain_info.surface = surface_;
    // As the presenter asks for.
    swapchain_info.minImageCount = std::max(3u, capabilities.minImageCount);
    swapchain_info.imageFormat = VK_FORMAT_R8G8B8A8_UNORM;
    swapchain_info.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    swapchain_info.imageExtent = capabilities.currentExtent;
    swapchain_info.imageArrayLayers = 1;
    swapchain_info.imageUsage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    swapchain_info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    swapchain_info.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    swapchain_info.compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    swapchain_info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    swapchain_info.clipped = VK_TRUE;
    if (const VkResult result = fn_.vkCreateSwapchainKHR(
            device_, &swapchain_info, nullptr, &swapchain_);
        result != VK_SUCCESS) {
      swapchain_ = VK_NULL_HANDLE;
      return Failure("vkCreateSwapchainKHR", result);
    }
    uint32_t image_count = 0;
    fn_.vkGetSwapchainImagesKHR(device_, swapchain_, &image_count, nullptr);
    images_.resize(image_count);
    if (const VkResult result = fn_.vkGetSwapchainImagesKHR(
            device_, swapchain_, &image_count, images_.data());
        result != VK_SUCCESS || images_.empty()) {
      return Failure("vkGetSwapchainImagesKHR", result);
    }

    VkCommandPoolCreateInfo pool_info = {
        VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.queueFamilyIndex = queue_family_;
    if (const VkResult result = fn_.vkCreateCommandPool(
            device_, &pool_info, nullptr, &command_pool_);
        result != VK_SUCCESS) {
      command_pool_ = VK_NULL_HANDLE;
      return Failure("vkCreateCommandPool", result);
    }
    VkCommandBufferAllocateInfo command_buffer_info = {
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    command_buffer_info.commandPool = command_pool_;
    command_buffer_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_buffer_info.commandBufferCount = 1;
    if (const VkResult result = fn_.vkAllocateCommandBuffers(
            device_, &command_buffer_info, &command_buffer_);
        result != VK_SUCCESS) {
      return Failure("vkAllocateCommandBuffers", result);
    }
    const VkFenceCreateInfo fence_info = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (const VkResult result =
            fn_.vkCreateFence(device_, &fence_info, nullptr, &fence_);
        result != VK_SUCCESS) {
      fence_ = VK_NULL_HANDLE;
      return Failure("vkCreateFence", result);
    }
    const VkSemaphoreCreateInfo semaphore_info = {
        VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    if (const VkResult result = fn_.vkCreateSemaphore(
            device_, &semaphore_info, nullptr, &acquire_semaphore_);
        result != VK_SUCCESS) {
      acquire_semaphore_ = VK_NULL_HANDLE;
      return Failure("vkCreateSemaphore", result);
    }
    for (size_t i = 0; i < images_.size(); ++i) {
      VkSemaphore semaphore = VK_NULL_HANDLE;
      if (const VkResult result = fn_.vkCreateSemaphore(
              device_, &semaphore_info, nullptr, &semaphore);
          result != VK_SUCCESS) {
        return Failure("vkCreateSemaphore", result);
      }
      present_semaphores_.push_back(semaphore);
    }
    return {};
  }

  std::string ShowFrame() {
    uint32_t image_index = 0;
    VkResult result =
        fn_.vkAcquireNextImageKHR(device_, swapchain_, kTimeoutNs,
                                  acquire_semaphore_, VK_NULL_HANDLE,
                                  &image_index);
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
      return Failure("vkAcquireNextImageKHR", result);
    }

    // The previous frame is complete.
    fn_.vkResetCommandPool(device_, command_pool_, 0);
    VkCommandBufferBeginInfo begin_info = {
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    fn_.vkBeginCommandBuffer(command_buffer_, &begin_info);
    const VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0,
                                           1};
    VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = images_[image_index];
    barrier.subresourceRange = range;
    fn_.vkCmdPipelineBarrier(command_buffer_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 1, &barrier);
    const VkClearColorValue color = {
        {kCheckFrameColor[0], kCheckFrameColor[1], kCheckFrameColor[2], 1.0f}};
    fn_.vkCmdClearColorImage(command_buffer_, images_[image_index],
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1,
                             &range);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = 0;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    fn_.vkCmdPipelineBarrier(command_buffer_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &barrier);
    if ((result = fn_.vkEndCommandBuffer(command_buffer_)) != VK_SUCCESS) {
      return Failure("vkEndCommandBuffer", result);
    }

    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submit_info = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit_info.waitSemaphoreCount = 1;
    submit_info.pWaitSemaphores = &acquire_semaphore_;
    submit_info.pWaitDstStageMask = &wait_stage;
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &command_buffer_;
    submit_info.signalSemaphoreCount = 1;
    submit_info.pSignalSemaphores = &present_semaphores_[image_index];
    if ((result = fn_.vkQueueSubmit(queue_, 1, &submit_info, fence_)) !=
        VK_SUCCESS) {
      return Failure("vkQueueSubmit", result);
    }
    submitted_ = fence_pending_ = true;
    VkPresentInfoKHR present_info = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present_info.waitSemaphoreCount = 1;
    present_info.pWaitSemaphores = &present_semaphores_[image_index];
    present_info.swapchainCount = 1;
    present_info.pSwapchains = &swapchain_;
    present_info.pImageIndices = &image_index;
    result = fn_.vkQueuePresentKHR(queue_, &present_info);
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
      return Failure("vkQueuePresentKHR", result);
    }
    if ((result = WaitForFence()) != VK_SUCCESS) {
      return Failure("vkWaitForFences", result);
    }
    return {};
  }

  const VulkanInstance& instance_;
  const VkPhysicalDevice physical_device_;
  CheckFunctions fn_;
  VkSurfaceKHR surface_ = VK_NULL_HANDLE;
  VkDevice device_ = VK_NULL_HANDLE;
  uint32_t queue_family_ = 0;
  VkQueue queue_ = VK_NULL_HANDLE;
  VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
  std::vector<VkImage> images_;
  VkCommandPool command_pool_ = VK_NULL_HANDLE;
  VkCommandBuffer command_buffer_ = VK_NULL_HANDLE;
  VkSemaphore acquire_semaphore_ = VK_NULL_HANDLE;
  std::vector<VkSemaphore> present_semaphores_;
  VkFence fence_ = VK_NULL_HANDLE;
  bool fence_pending_ = false;
  bool submitted_ = false;
  bool gpu_is_stuck_ = false;
};

}  // namespace

FrameCheckResult ShowCheckFrames(const VulkanInstance& instance,
                                 VkPhysicalDevice physical_device,
                                 ANativeWindow* window,
                                 const std::function<bool()>& consume) {
  auto check = std::make_unique<FrameCheck>(instance, physical_device);
  FrameCheckResult result;
  result.error = check->Run(window, consume);
  if (!check->FinishGpuWork()) {
    result.gpu_is_stuck = true;
    if (result.error.empty()) {
      result.error = "the GPU didn't finish the last frame";
    }
    XELOGE("Vulkan frame check: the GPU is stuck ({}); leaving the device",
           result.error);
    check.release();
  }
  return result;
}

FrameCheckResult CheckFramesOffScreen(const VulkanInstance& instance,
                                      VkPhysicalDevice physical_device) {
  // By name, for the core not to depend on this library in every start. These
  // are functions of the NDK, with its types behind void*.
  void* const library = dlopen("libmediandk.so", RTLD_NOW | RTLD_LOCAL);
  if (!library) {
    return {"can't open libmediandk.so"};
  }
  const auto new_reader = reinterpret_cast<int (*)(
      int32_t width, int32_t height, int32_t format, uint64_t usage,
      int32_t max_images, void** reader)>(
      dlsym(library, "AImageReader_newWithUsage"));
  const auto get_window = reinterpret_cast<int (*)(void*, ANativeWindow**)>(
      dlsym(library, "AImageReader_getWindow"));
  const auto acquire_next_image = reinterpret_cast<int (*)(void*, void**)>(
      dlsym(library, "AImageReader_acquireNextImage"));
  const auto delete_image =
      reinterpret_cast<void (*)(void*)>(dlsym(library, "AImage_delete"));
  const auto delete_reader =
      reinterpret_cast<void (*)(void*)>(dlsym(library, "AImageReader_delete"));
  FrameCheckResult result = {"no AImageReader"};
  if (new_reader && get_window && acquire_next_image && delete_image &&
      delete_reader) {
    constexpr int32_t kFormatRgba8888 = 1;
    constexpr uint64_t kUsageGpuSampledImage = uint64_t(1) << 8;
    void* reader = nullptr;
    ANativeWindow* window = nullptr;
    // Two images, as the composer holds.
    if (!new_reader(kCheckWidth, kCheckHeight, kFormatRgba8888,
                    kUsageGpuSampledImage, 2, &reader) &&
        reader && !get_window(reader, &window) && window) {
      result = ShowCheckFrames(instance, physical_device, window, [&]() {
        // Waits for the fence of the frame.
        void* image = nullptr;
        if (acquire_next_image(reader, &image) || !image) {
          return false;
        }
        delete_image(image);
        return true;
      });
    }
    if (reader) {
      delete_reader(reader);
    }
  }
  dlclose(library);
  return result;
}

}  // namespace vulkan
}  // namespace ui
}  // namespace xe

#endif  // XE_PLATFORM_ANDROID || XE_PLATFORM_xendroid
