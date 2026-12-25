/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_VULKAN_VULKAN_WSI_ANDROID_H_
#define XENIA_UI_VULKAN_VULKAN_WSI_ANDROID_H_

#include <cstddef>
#include <cstdint>

#include "xenia/ui/vulkan/vulkan_api.h"

struct AHardwareBuffer;
struct AHardwareBuffer_Desc;
struct ANativeWindow;
struct ANativeWindowBuffer;

namespace xe {
namespace ui {
namespace vulkan {

// Surfaces and swapchains over a Vulkan driver opened without the loader of
// Android, which is what implements them on that system: drivers only have
// VK_ANDROID_native_buffer, that makes images of the buffers of a window.
//
// This is a layer between Xenia and the driver. Through it, the driver has
// VK_KHR_surface, VK_KHR_android_surface and VK_KHR_swapchain, so the device,
// the presenter and ZeroFG use them as they do with any other driver.
//
// It does what the loader does (AOSP frameworks/native/vulkan/libvulkan/
// swapchain.cpp), for one format and FIFO. The use of the native buffers
// started from NativeBufferSwapchain of aX360e (commit 4507af406).

// What is used of libnativewindow.so and of file descriptors. Functions that
// the NDK doesn't declare are in the library, for the vendor's processes.
struct NativeWindowApi {
  // Connects to or disconnects from the buffer queue as a GPU producer.
  int (*connect)(ANativeWindow*) = nullptr;
  int (*disconnect)(ANativeWindow*) = nullptr;

  void (*acquire)(ANativeWindow*) = nullptr;
  void (*release)(ANativeWindow*) = nullptr;
  // Of the window itself, negative on errors.
  int32_t (*get_width)(ANativeWindow*) = nullptr;
  int32_t (*get_height)(ANativeWindow*) = nullptr;
  int32_t (*set_buffers_geometry)(ANativeWindow*, int32_t width, int32_t height,
                                  int32_t format) = nullptr;
  int32_t (*set_buffers_transform)(ANativeWindow*, int32_t transform) = nullptr;
  int (*set_buffer_count)(ANativeWindow*, size_t count) = nullptr;
  int (*set_swap_interval)(ANativeWindow*, int interval) = nullptr;
  int (*set_usage)(ANativeWindow*, uint64_t usage) = nullptr;
  // Since API 30, nullptr before that.
  int (*set_dequeue_timeout)(ANativeWindow*, int64_t nanoseconds) = nullptr;
  int (*query)(const ANativeWindow*, int what, int* value) = nullptr;
  // The caller owns the fence received.
  int (*dequeue_buffer)(ANativeWindow*, ANativeWindowBuffer**,
                        int* fence) = nullptr;
  // Both take the fence, also when they fail. -1 is no fence.
  int (*queue_buffer)(ANativeWindow*, ANativeWindowBuffer*, int fence) =
      nullptr;
  int (*cancel_buffer)(ANativeWindow*, ANativeWindowBuffer*, int fence) =
      nullptr;

  AHardwareBuffer* (*get_hardware_buffer)(ANativeWindowBuffer*) = nullptr;
  const void* (*get_native_handle)(const AHardwareBuffer*) = nullptr;
  void (*describe)(const AHardwareBuffer*, AHardwareBuffer_Desc*) = nullptr;
  void (*acquire_buffer)(AHardwareBuffer*) = nullptr;
  void (*release_buffer)(AHardwareBuffer*) = nullptr;

  int (*dup_fence)(int fence) = nullptr;
  void (*close_fence)(int fence) = nullptr;
};

// False if the system lacks a function other than the optional ones.
bool LoadNativeWindowApi(NativeWindowApi& api_out);

// Puts the layer over a driver, and returns its vkGetInstanceProcAddr, which
// also gives vkDestroyInstance without an instance, as loaders do by symbol.
// There is one driver at a time: all objects of the previous one must be
// destroyed before this.
PFN_vkGetInstanceProcAddr PutAndroidWsiOverIcd(
    PFN_vkGetInstanceProcAddr icd_get_instance_proc_addr,
    const NativeWindowApi& api);

}  // namespace vulkan
}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_VULKAN_VULKAN_WSI_ANDROID_H_
