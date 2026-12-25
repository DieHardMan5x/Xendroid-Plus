/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/ui/vulkan/vulkan_wsi_android.h"

#if XE_PLATFORM_ANDROID || XE_PLATFORM_xendroid

#include <android/hardware_buffer.h>
#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "xenia/base/logging.h"

namespace xe {
namespace ui {
namespace vulkan {
namespace {

// VK_ANDROID_native_buffer, which only the loader of Android uses: Vulkan's
// public headers don't have it (Mesa: include/vulkan/vk_android_native_buffer.h,
// spec version 11; older drivers don't read the last members).
constexpr char kNativeBufferExtension[] = "VK_ANDROID_native_buffer";
constexpr VkStructureType kStructureTypeNativeBuffer =
    VkStructureType(1000010000);
struct NativeBufferANDROID {
  VkStructureType sType;
  const void* pNext;
  const void* handle;
  int stride;
  int format;
  int usage;
  struct {
    uint64_t consumer;
    uint64_t producer;
  } usage2;
  uint64_t usage3;
  AHardwareBuffer* ahb;
};
// The driver takes the fence, also when it fails.
typedef VkResult(VKAPI_PTR* PFN_AcquireImage)(VkDevice device, VkImage image,
                                              int fence, VkSemaphore semaphore,
                                              VkFence vulkan_fence);
typedef VkResult(VKAPI_PTR* PFN_QueueSignalReleaseImage)(
    VkQueue queue, uint32_t wait_semaphore_count,
    const VkSemaphore* wait_semaphores, VkImage image, int* fence_out);

// system/window.h.
constexpr int kNativeWindowApiConnect = 13;
constexpr int kNativeWindowApiDisconnect = 14;
constexpr int kNativeWindowProducerEgl = 1;  // Vulkan's as well.
constexpr int kQueryMinUndequeuedBuffers = 3;
constexpr int kQueryTransformHint = 8;
constexpr int kTransformRotate180 = 3;
constexpr int kTransformRotate90 = 4;
constexpr int kTransformRotate270 = 7;
// utils/Errors.h, the same on every host.
constexpr int kInvalidOperation = -38;
constexpr int kTimedOut = -110;

// The composer's usage, without the GPU's, and the bit of Arm's gralloc against
// AFBC. Apps can't open the gralloc module that would describe a compressed
// buffer, so PanVK takes all as linear, and would show garbage from one made for
// the GPU; one made for the CPU is cached, and shows old lines (as found by
// aX360e on MediaTek devices). The usage only selects the layout of the buffer.
constexpr uint64_t kBufferUsage =
    uint64_t(AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY) | (uint64_t(1) << 29);

constexpr VkFormat kImageFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkImageUsageFlags kImageUsage =
    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
constexpr uint32_t kMinImageCount = 2;
constexpr uint32_t kMaxImageCount = 16;
constexpr int64_t kCreationDequeueTimeoutNs = 1000000000;

struct Swapchain;

struct Surface {
  ANativeWindow* window = nullptr;
  bool connected = false;
  // The one that hasn't been retired.
  Swapchain* swapchain = nullptr;
};

struct Device {
  VkDevice device = VK_NULL_HANDLE;
  PFN_vkGetDeviceProcAddr get_device_proc_addr = nullptr;
  PFN_vkDestroyDevice destroy_device = nullptr;
  bool with_swapchain = false;
  PFN_vkCreateImage create_image = nullptr;
  PFN_vkDestroyImage destroy_image = nullptr;
  PFN_AcquireImage acquire_image = nullptr;
  PFN_QueueSignalReleaseImage queue_signal_release_image = nullptr;
};

struct SwapchainImage {
  VkImage image = VK_NULL_HANDLE;
  ANativeWindowBuffer* buffer = nullptr;
  // Referenced, so that no other buffer gets the address of this one.
  AHardwareBuffer* hardware_buffer = nullptr;
  // Between dequeueBuffer and queueBuffer or cancelBuffer. The fence of the
  // former is for the latter.
  bool dequeued = false;
  int dequeue_fence = -1;
};

struct Swapchain {
  const Device* device = nullptr;
  // nullptr when retired.
  Surface* surface = nullptr;
  std::vector<SwapchainImage> images;
  int transform_hint = 0;
  int64_t dequeue_timeout = -1;
};

// The driver under the layer. Objects have pointers to what they need, so only
// the creation, the destruction and the queries take the mutex.
struct Layer {
  std::mutex mutex;
  NativeWindowApi api;
  PFN_vkGetInstanceProcAddr next = nullptr;
  // The functions that a driver gives are the same for all its instances.
  std::vector<VkInstance> instances;
  std::unordered_map<VkDevice, std::unique_ptr<Device>> devices;
};

Layer& GetLayer() {
  // Not destroyed, as the threads of the driver may outlive static objects.
  static Layer* const layer = new Layer();
  return *layer;
}

template <typename Function>
Function NextInstanceFunction(const char* name) {
  Layer& layer = GetLayer();
  std::lock_guard<std::mutex> lock(layer.mutex);
  return layer.instances.empty()
             ? nullptr
             : Function(layer.next(layer.instances.front(), name));
}

template <typename Function>
Function NextGlobalFunction(const char* name) {
  return Function(GetLayer().next(nullptr, name));
}

const Device* FindDevice(VkDevice device) {
  Layer& layer = GetLayer();
  std::lock_guard<std::mutex> lock(layer.mutex);
  const auto it = layer.devices.find(device);
  return it != layer.devices.end() ? it->second.get() : nullptr;
}

template <typename Object, typename Handle>
Object* FromHandle(Handle handle) {
  return reinterpret_cast<Object*>(uintptr_t(handle));
}

template <typename Handle, typename Object>
Handle ToHandle(Object* object) {
  return Handle(reinterpret_cast<uintptr_t>(object));
}

// Common to all vkEnumerate- and vkGet- functions with a list.
template <typename T>
VkResult CopyList(const std::vector<T>& list, uint32_t* count, T* out) {
  if (!out) {
    *count = uint32_t(list.size());
    return VK_SUCCESS;
  }
  *count = std::min(*count, uint32_t(list.size()));
  std::copy_n(list.cbegin(), *count, out);
  return *count < list.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

template <typename Enumerate>
VkResult GetExtensions(const Enumerate& enumerate,
                       std::vector<VkExtensionProperties>& extensions_out) {
  VkResult result;
  do {
    uint32_t count = 0;
    result = enumerate(&count, nullptr);
    if (result != VK_SUCCESS) {
      break;
    }
    extensions_out.resize(count);
    result = enumerate(&count, extensions_out.data());
    extensions_out.resize(count);
  } while (result == VK_INCOMPLETE);
  return result;
}

bool HasExtension(const std::vector<VkExtensionProperties>& extensions,
                  std::string_view name) {
  return std::any_of(extensions.cbegin(), extensions.cend(),
                     [name](const VkExtensionProperties& extension) {
                       return name == extension.extensionName;
                     });
}

// Those of the driver would be for surfaces and swapchains of its own.
void RemoveWsiExtensions(std::vector<VkExtensionProperties>& extensions) {
  std::erase_if(extensions, [](const VkExtensionProperties& extension) {
    const std::string_view name = extension.extensionName;
    for (const char* part : {"surface", "swapchain", "display", "present",
                             "hdr_metadata", "full_screen_exclusive"}) {
      if (name.find(part) != std::string_view::npos) {
        return true;
      }
    }
    return name == kNativeBufferExtension;
  });
}

void AddExtension(std::vector<VkExtensionProperties>& extensions,
                  const char* name, uint32_t version) {
  VkExtensionProperties extension = {};
  std::strncpy(extension.extensionName, name,
               sizeof(extension.extensionName) - 1);
  extension.specVersion = version;
  extensions.push_back(extension);
}

// Instance.

VKAPI_ATTR VkResult VKAPI_CALL EnumerateInstanceExtensionProperties(
    const char* layer_name, uint32_t* count,
    VkExtensionProperties* properties) {
  if (layer_name) {
    return VK_ERROR_LAYER_NOT_PRESENT;
  }
  const auto next =
      NextGlobalFunction<PFN_vkEnumerateInstanceExtensionProperties>(
          "vkEnumerateInstanceExtensionProperties");
  if (!next) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  std::vector<VkExtensionProperties> extensions;
  const VkResult result = GetExtensions(
      [next](uint32_t* next_count, VkExtensionProperties* next_properties) {
        return next(nullptr, next_count, next_properties);
      },
      extensions);
  if (result != VK_SUCCESS) {
    return result;
  }
  RemoveWsiExtensions(extensions);
  AddExtension(extensions, VK_KHR_SURFACE_EXTENSION_NAME,
               VK_KHR_SURFACE_SPEC_VERSION);
  AddExtension(extensions, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
               VK_KHR_ANDROID_SURFACE_SPEC_VERSION);
  return CopyList(extensions, count, properties);
}

// Layers are the work of the loader.
VKAPI_ATTR VkResult VKAPI_CALL
EnumerateInstanceLayerProperties(uint32_t* count, VkLayerProperties*) {
  *count = 0;
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL
CreateInstance(const VkInstanceCreateInfo* create_info,
               const VkAllocationCallbacks* allocator, VkInstance* instance) {
  const auto next =
      NextGlobalFunction<PFN_vkCreateInstance>("vkCreateInstance");
  if (!next) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  std::vector<const char*> extensions;
  for (uint32_t i = 0; i < create_info->enabledExtensionCount; ++i) {
    const std::string_view name = create_info->ppEnabledExtensionNames[i];
    if (name != VK_KHR_SURFACE_EXTENSION_NAME &&
        name != VK_KHR_ANDROID_SURFACE_EXTENSION_NAME) {
      extensions.push_back(create_info->ppEnabledExtensionNames[i]);
    }
  }
  VkInstanceCreateInfo next_create_info = *create_info;
  next_create_info.enabledExtensionCount = uint32_t(extensions.size());
  next_create_info.ppEnabledExtensionNames = extensions.data();
  const VkResult result = next(&next_create_info, allocator, instance);
  if (result == VK_SUCCESS) {
    Layer& layer = GetLayer();
    std::lock_guard<std::mutex> lock(layer.mutex);
    layer.instances.push_back(*instance);
  }
  return result;
}

VKAPI_ATTR void VKAPI_CALL DestroyInstance(
    VkInstance instance, const VkAllocationCallbacks* allocator) {
  if (!instance) {
    return;
  }
  Layer& layer = GetLayer();
  PFN_vkDestroyInstance next;
  {
    std::lock_guard<std::mutex> lock(layer.mutex);
    next = PFN_vkDestroyInstance(layer.next(instance, "vkDestroyInstance"));
    std::erase(layer.instances, instance);
  }
  if (next) {
    next(instance, allocator);
  }
}

// Surface.

VKAPI_ATTR VkResult VKAPI_CALL CreateAndroidSurfaceKHR(
    VkInstance, const VkAndroidSurfaceCreateInfoKHR* create_info,
    const VkAllocationCallbacks*, VkSurfaceKHR* surface_out) {
  *surface_out = VK_NULL_HANDLE;
  const NativeWindowApi& api = GetLayer().api;
  if (const int error = api.connect(create_info->window)) {
    XELOGE("Vulkan WSI: can't connect to the window ({})", error);
    return VK_ERROR_NATIVE_WINDOW_IN_USE_KHR;
  }
  auto surface = std::make_unique<Surface>();
  surface->window = create_info->window;
  surface->connected = true;
  api.acquire(surface->window);
  *surface_out = ToHandle<VkSurfaceKHR>(surface.release());
  return VK_SUCCESS;
}

void RetireSwapchain(Swapchain& swapchain);

VKAPI_ATTR void VKAPI_CALL DestroySurfaceKHR(VkInstance,
                                             VkSurfaceKHR surface_handle,
                                             const VkAllocationCallbacks*) {
  const std::unique_ptr<Surface> surface(FromHandle<Surface>(surface_handle));
  if (!surface) {
    return;
  }
  // Its swapchains should have been destroyed.
  if (surface->swapchain) {
    RetireSwapchain(*surface->swapchain);
  }
  const NativeWindowApi& api = GetLayer().api;
  if (surface->connected) {
    api.disconnect(surface->window);
  }
  api.release(surface->window);
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfaceSupportKHR(
    VkPhysicalDevice, uint32_t, VkSurfaceKHR, VkBool32* supported) {
  *supported = VK_TRUE;
  return VK_SUCCESS;
}

VkSurfaceTransformFlagBitsKHR SurfaceTransformFromHint(int hint) {
  switch (hint) {
    case kTransformRotate90:
      return VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR;
    case kTransformRotate180:
      return VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR;
    case kTransformRotate270:
      return VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
    default:
      return VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
  }
}

// The composer undoes the rotation that the image already has.
int BufferTransformFromPreTransform(VkSurfaceTransformFlagBitsKHR transform) {
  switch (transform) {
    case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR:
      return kTransformRotate270;
    case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR:
      return kTransformRotate180;
    case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR:
      return kTransformRotate90;
    default:
      return 0;
  }
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfaceCapabilitiesKHR(
    VkPhysicalDevice physical_device, VkSurfaceKHR surface_handle,
    VkSurfaceCapabilitiesKHR* capabilities) {
  const Surface& surface = *FromHandle<Surface>(surface_handle);
  const NativeWindowApi& api = GetLayer().api;
  // Not the DEFAULT_WIDTH and DEFAULT_HEIGHT queries: after a swapchain, they
  // give the geometry that it set.
  const int32_t width = api.get_width(surface.window);
  const int32_t height = api.get_height(surface.window);
  int transform_hint = 0;
  if (width < 0 || height < 0 ||
      api.query(surface.window, kQueryTransformHint, &transform_hint)) {
    return VK_ERROR_SURFACE_LOST_KHR;
  }
  const auto get_properties =
      NextInstanceFunction<PFN_vkGetPhysicalDeviceProperties>(
          "vkGetPhysicalDeviceProperties");
  if (!get_properties) {
    return VK_ERROR_SURFACE_LOST_KHR;
  }
  VkPhysicalDeviceProperties properties = {};
  get_properties(physical_device, &properties);
  *capabilities = {};
  capabilities->minImageCount = kMinImageCount;
  capabilities->maxImageCount = kMaxImageCount;
  capabilities->currentExtent = {uint32_t(width), uint32_t(height)};
  capabilities->minImageExtent = {1, 1};
  capabilities->maxImageExtent = {properties.limits.maxImageDimension2D,
                                  properties.limits.maxImageDimension2D};
  capabilities->maxImageArrayLayers = 1;
  capabilities->supportedTransforms = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR |
                                      VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR |
                                      VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR |
                                      VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
  capabilities->currentTransform = SurfaceTransformFromHint(transform_hint);
  // Alpha is up to the window, as with the loader of Android.
  capabilities->supportedCompositeAlpha =
      VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
  capabilities->supportedUsageFlags = kImageUsage;
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfaceFormatsKHR(
    VkPhysicalDevice, VkSurfaceKHR, uint32_t* count,
    VkSurfaceFormatKHR* formats) {
  return CopyList<VkSurfaceFormatKHR>(
      {{kImageFormat, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}}, count, formats);
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfacePresentModesKHR(
    VkPhysicalDevice, VkSurfaceKHR, uint32_t* count, VkPresentModeKHR* modes) {
  return CopyList<VkPresentModeKHR>({VK_PRESENT_MODE_FIFO_KHR}, count, modes);
}

// Swapchain.

void CancelImage(const NativeWindowApi& api, ANativeWindow* window,
                 SwapchainImage& image) {
  if (!image.dequeued) {
    return;
  }
  // The window takes the fence.
  api.cancel_buffer(window, image.buffer, image.dequeue_fence);
  image.dequeue_fence = -1;
  image.dequeued = false;
}

// Returns the buffers to the window. The images stay until the destruction.
void RetireSwapchain(Swapchain& swapchain) {
  if (!swapchain.surface) {
    return;
  }
  for (SwapchainImage& image : swapchain.images) {
    CancelImage(GetLayer().api, swapchain.surface->window, image);
  }
  swapchain.surface->swapchain = nullptr;
  swapchain.surface = nullptr;
}

void DestroySwapchain(Swapchain* swapchain) {
  RetireSwapchain(*swapchain);
  for (const SwapchainImage& image : swapchain->images) {
    if (image.image != VK_NULL_HANDLE) {
      swapchain->device->destroy_image(swapchain->device->device, image.image,
                                       nullptr);
    }
    if (image.hardware_buffer) {
      GetLayer().api.release_buffer(image.hardware_buffer);
    }
  }
  delete swapchain;
}

struct SwapchainDeleter {
  void operator()(Swapchain* swapchain) const { DestroySwapchain(swapchain); }
};

void SetDequeueTimeout(const NativeWindowApi& api, Swapchain& swapchain,
                       int64_t timeout) {
  // Each call is a transaction with the window.
  if (api.set_dequeue_timeout && swapchain.dequeue_timeout != timeout) {
    api.set_dequeue_timeout(swapchain.surface->window, timeout);
    swapchain.dequeue_timeout = timeout;
  }
}

VkResult CreateSwapchainImage(const NativeWindowApi& api,
                              const VkSwapchainCreateInfoKHR& create_info,
                              Swapchain& swapchain) {
  // Added first, for the buffer to be returned if anything below fails.
  SwapchainImage& image = swapchain.images.emplace_back();
  if (const int error = api.dequeue_buffer(
          swapchain.surface->window, &image.buffer, &image.dequeue_fence)) {
    XELOGE("Vulkan WSI: dequeueBuffer failed for the image {} ({})",
           swapchain.images.size() - 1, error);
    image = SwapchainImage();
    return VK_ERROR_SURFACE_LOST_KHR;
  }
  image.dequeued = true;
  AHardwareBuffer* const hardware_buffer =
      api.get_hardware_buffer(image.buffer);
  const void* const handle =
      hardware_buffer ? api.get_native_handle(hardware_buffer) : nullptr;
  if (!handle) {
    XELOGE("Vulkan WSI: a buffer of the window has no handle");
    return VK_ERROR_SURFACE_LOST_KHR;
  }
  api.acquire_buffer(hardware_buffer);
  image.hardware_buffer = hardware_buffer;
  AHardwareBuffer_Desc description = {};
  api.describe(hardware_buffer, &description);
  if (description.width != create_info.imageExtent.width ||
      description.height != create_info.imageExtent.height ||
      description.format != AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM ||
      description.stride < description.width) {
    XELOGE(
        "Vulkan WSI: got a buffer of {}x{}, stride {}, format {}, instead of "
        "{}x{}",
        description.width, description.height, description.stride,
        description.format, create_info.imageExtent.width,
        create_info.imageExtent.height);
    return VK_ERROR_SURFACE_LOST_KHR;
  }

  NativeBufferANDROID native_buffer = {};
  native_buffer.sType = kStructureTypeNativeBuffer;
  native_buffer.handle = handle;
  native_buffer.stride = int(description.stride);
  native_buffer.format = int(description.format);
  native_buffer.usage = int(description.usage);
  native_buffer.usage2.consumer = description.usage;
  native_buffer.usage2.producer = description.usage;
  native_buffer.usage3 = description.usage;
  native_buffer.ahb = hardware_buffer;
  VkImageCreateInfo image_create_info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  image_create_info.pNext = &native_buffer;
  image_create_info.imageType = VK_IMAGE_TYPE_2D;
  image_create_info.format = kImageFormat;
  image_create_info.extent = {description.width, description.height, 1};
  image_create_info.mipLevels = 1;
  image_create_info.arrayLayers = 1;
  image_create_info.samples = VK_SAMPLE_COUNT_1_BIT;
  image_create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
  image_create_info.usage = create_info.imageUsage;
  image_create_info.sharingMode = create_info.imageSharingMode;
  image_create_info.queueFamilyIndexCount = create_info.queueFamilyIndexCount;
  image_create_info.pQueueFamilyIndices = create_info.pQueueFamilyIndices;
  image_create_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  // The driver binds the memory of the buffer by itself.
  const VkResult result = swapchain.device->create_image(
      swapchain.device->device, &image_create_info, nullptr, &image.image);
  if (result != VK_SUCCESS) {
    image.image = VK_NULL_HANDLE;
    XELOGE("Vulkan WSI: the driver can't make an image of a buffer ({})",
           int32_t(result));
  }
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchainKHR(
    VkDevice device_handle, const VkSwapchainCreateInfoKHR* create_info,
    const VkAllocationCallbacks*, VkSwapchainKHR* swapchain_out) {
  *swapchain_out = VK_NULL_HANDLE;
  const Device* const device = FindDevice(device_handle);
  const NativeWindowApi& api = GetLayer().api;
  Surface& surface = *FromHandle<Surface>(create_info->surface);
  if (!device || create_info->imageFormat != kImageFormat ||
      create_info->imageArrayLayers != 1 ||
      create_info->minImageCount > kMaxImageCount) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  if (surface.swapchain) {
    if (surface.swapchain !=
        FromHandle<Swapchain>(create_info->oldSwapchain)) {
      return VK_ERROR_NATIVE_WINDOW_IN_USE_KHR;
    }
    // Also when the creation of the new one fails, as in the specification.
    RetireSwapchain(*surface.swapchain);
  }

  // All buffers can be dequeued at once only before the first one is queued,
  // which a new connection brings back. It also resets the window's properties.
  if (surface.connected) {
    api.disconnect(surface.window);
  }
  int error = api.connect(surface.window);
  surface.connected = !error;
  int min_undequeued_buffers = 0, transform_hint = 0;
  // The usage goes after the geometry, which changes it on some versions.
  if (error || (error = api.set_swap_interval(surface.window, 1)) ||
      (error = api.set_buffers_geometry(
           surface.window, int32_t(create_info->imageExtent.width),
           int32_t(create_info->imageExtent.height),
           AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM)) ||
      (error = api.set_buffers_transform(
           surface.window,
           BufferTransformFromPreTransform(create_info->preTransform))) ||
      (error = api.set_usage(surface.window, kBufferUsage)) ||
      (error = api.query(surface.window, kQueryMinUndequeuedBuffers,
                         &min_undequeued_buffers)) ||
      (error = api.query(surface.window, kQueryTransformHint,
                         &transform_hint))) {
    XELOGE("Vulkan WSI: can't set up the window ({})", error);
    return VK_ERROR_SURFACE_LOST_KHR;
  }
  // minImageCount is how many can be acquired along with those that the
  // composer holds.
  const uint32_t image_count = std::max(create_info->minImageCount, 1u) - 1 +
                               uint32_t(std::max(min_undequeued_buffers, 1));
  if ((error = api.set_buffer_count(surface.window, image_count))) {
    XELOGE("Vulkan WSI: the window can't have {} buffers ({})", image_count,
           error);
    return VK_ERROR_SURFACE_LOST_KHR;
  }

  std::unique_ptr<Swapchain, SwapchainDeleter> swapchain(new Swapchain());
  swapchain->device = device;
  swapchain->surface = &surface;
  swapchain->transform_hint = transform_hint;
  surface.swapchain = swapchain.get();
  SetDequeueTimeout(api, *swapchain, kCreationDequeueTimeoutNs);
  swapchain->images.reserve(image_count);
  for (uint32_t i = 0; i < image_count; ++i) {
    const VkResult result =
        CreateSwapchainImage(api, *create_info, *swapchain);
    if (result != VK_SUCCESS) {
      return result;
    }
  }
  // None is acquired yet.
  for (SwapchainImage& image : swapchain->images) {
    CancelImage(api, surface.window, image);
  }
  XELOGI("Vulkan WSI: swapchain of {} images of {}x{} over native buffers",
         image_count, create_info->imageExtent.width,
         create_info->imageExtent.height);
  *swapchain_out = ToHandle<VkSwapchainKHR>(swapchain.release());
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL
DestroySwapchainKHR(VkDevice, VkSwapchainKHR swapchain_handle,
                    const VkAllocationCallbacks*) {
  if (Swapchain* const swapchain = FromHandle<Swapchain>(swapchain_handle)) {
    DestroySwapchain(swapchain);
  }
}

VKAPI_ATTR VkResult VKAPI_CALL
GetSwapchainImagesKHR(VkDevice, VkSwapchainKHR swapchain_handle,
                      uint32_t* count, VkImage* images_out) {
  std::vector<VkImage> images;
  for (const SwapchainImage& image :
       FromHandle<Swapchain>(swapchain_handle)->images) {
    images.push_back(image.image);
  }
  return CopyList(images, count, images_out);
}

VKAPI_ATTR VkResult VKAPI_CALL AcquireNextImageKHR(
    VkDevice, VkSwapchainKHR swapchain_handle, uint64_t timeout,
    VkSemaphore semaphore, VkFence fence, uint32_t* image_index) {
  Swapchain& swapchain = *FromHandle<Swapchain>(swapchain_handle);
  if (!swapchain.surface) {
    return VK_ERROR_OUT_OF_DATE_KHR;
  }
  const NativeWindowApi& api = GetLayer().api;
  ANativeWindow* const window = swapchain.surface->window;
  SetDequeueTimeout(api, swapchain,
                    timeout > uint64_t(INT64_MAX) ? -1 : int64_t(timeout));
  ANativeWindowBuffer* buffer = nullptr;
  int dequeue_fence = -1;
  const int dequeue_error = api.dequeue_buffer(window, &buffer, &dequeue_fence);
  if (dequeue_error == kTimedOut || dequeue_error == kInvalidOperation) {
    return timeout ? VK_TIMEOUT : VK_NOT_READY;
  }
  if (dequeue_error) {
    // The window is gone.
    XELOGW("Vulkan WSI: dequeueBuffer failed ({})", dequeue_error);
    return VK_ERROR_SURFACE_LOST_KHR;
  }
  const auto it =
      std::find_if(swapchain.images.begin(), swapchain.images.end(),
                   [buffer](const SwapchainImage& image) {
                     return image.buffer == buffer;
                   });
  if (it == swapchain.images.end()) {
    XELOGW("Vulkan WSI: the window has replaced its buffers");
    api.cancel_buffer(window, buffer, dequeue_fence);
    return VK_ERROR_OUT_OF_DATE_KHR;
  }
  it->dequeued = true;
  it->dequeue_fence = dequeue_fence;
  // The driver takes this one, the other is for returning the buffer.
  int driver_fence = -1;
  if (dequeue_fence >= 0) {
    driver_fence = api.dup_fence(dequeue_fence);
    if (driver_fence < 0) {
      XELOGE("Vulkan WSI: no file descriptors left for a fence");
      CancelImage(api, window, *it);
      return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
  }
  const VkResult result = swapchain.device->acquire_image(
      swapchain.device->device, it->image, driver_fence, semaphore, fence);
  if (result != VK_SUCCESS) {
    XELOGE("Vulkan WSI: vkAcquireImageANDROID failed ({})", int32_t(result));
    CancelImage(api, window, *it);
    return result;
  }
  *image_index = uint32_t(it - swapchain.images.begin());
  return VK_SUCCESS;
}

VkResult PresentImage(VkQueue queue, const VkPresentInfoKHR& present_info,
                      uint32_t index) {
  Swapchain& swapchain =
      *FromHandle<Swapchain>(present_info.pSwapchains[index]);
  if (!swapchain.surface) {
    return VK_ERROR_OUT_OF_DATE_KHR;
  }
  const NativeWindowApi& api = GetLayer().api;
  ANativeWindow* const window = swapchain.surface->window;
  SwapchainImage& image = swapchain.images[present_info.pImageIndices[index]];
  // -1 if the rendering is already complete.
  int release_fence = -1;
  // The semaphores are waited for only once.
  const VkResult result = swapchain.device->queue_signal_release_image(
      queue, index ? 0 : present_info.waitSemaphoreCount,
      index ? nullptr : present_info.pWaitSemaphores, image.image,
      &release_fence);
  if (result != VK_SUCCESS) {
    XELOGE("Vulkan WSI: vkQueueSignalReleaseImageANDROID failed ({})",
           int32_t(result));
    if (release_fence >= 0) {
      api.close_fence(release_fence);
    }
    CancelImage(api, window, image);
    return result;
  }
  // The window takes the release fence, and the buffer is no longer held even if
  // this fails, which it does when the window is destroyed in the meantime.
  const int queue_error =
      api.queue_buffer(window, image.buffer, release_fence);
  if (image.dequeue_fence >= 0) {
    api.close_fence(image.dequeue_fence);
    image.dequeue_fence = -1;
  }
  image.dequeued = false;
  if (queue_error) {
    XELOGW("Vulkan WSI: queueBuffer failed ({})", queue_error);
    return VK_ERROR_SURFACE_LOST_KHR;
  }
  int transform_hint = 0;
  if (!api.query(window, kQueryTransformHint, &transform_hint) &&
      transform_hint != swapchain.transform_hint) {
    // The screen has been rotated.
    return VK_SUBOPTIMAL_KHR;
  }
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL
QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* present_info) {
  VkResult worst_result = VK_SUCCESS;
  for (uint32_t i = 0; i < present_info->swapchainCount; ++i) {
    const VkResult result = PresentImage(queue, *present_info, i);
    if (present_info->pResults) {
      present_info->pResults[i] = result;
    }
    // Errors are negative and worse than VK_SUBOPTIMAL_KHR.
    if (worst_result >= 0 && result != VK_SUCCESS) {
      worst_result = result;
    }
  }
  return worst_result;
}

// Device.

VkResult GetDriverDeviceExtensions(
    VkPhysicalDevice physical_device,
    std::vector<VkExtensionProperties>& extensions_out) {
  const auto next =
      NextInstanceFunction<PFN_vkEnumerateDeviceExtensionProperties>(
          "vkEnumerateDeviceExtensionProperties");
  if (!next) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  return GetExtensions(
      [next, physical_device](uint32_t* count,
                              VkExtensionProperties* properties) {
        return next(physical_device, nullptr, count, properties);
      },
      extensions_out);
}

VKAPI_ATTR VkResult VKAPI_CALL EnumerateDeviceExtensionProperties(
    VkPhysicalDevice physical_device, const char* layer_name, uint32_t* count,
    VkExtensionProperties* properties) {
  if (layer_name) {
    return VK_ERROR_LAYER_NOT_PRESENT;
  }
  std::vector<VkExtensionProperties> extensions;
  const VkResult result =
      GetDriverDeviceExtensions(physical_device, extensions);
  if (result != VK_SUCCESS) {
    return result;
  }
  const bool has_native_buffer =
      HasExtension(extensions, kNativeBufferExtension);
  RemoveWsiExtensions(extensions);
  if (has_native_buffer) {
    AddExtension(extensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME,
                 VK_KHR_SWAPCHAIN_SPEC_VERSION);
  }
  return CopyList(extensions, count, properties);
}

VKAPI_ATTR VkResult VKAPI_CALL
CreateDevice(VkPhysicalDevice physical_device,
             const VkDeviceCreateInfo* create_info,
             const VkAllocationCallbacks* allocator, VkDevice* device_out) {
  const auto next = NextInstanceFunction<PFN_vkCreateDevice>("vkCreateDevice");
  const auto get_device_proc_addr =
      NextInstanceFunction<PFN_vkGetDeviceProcAddr>("vkGetDeviceProcAddr");
  if (!next || !get_device_proc_addr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }

  auto device = std::make_unique<Device>();
  std::vector<const char*> extensions;
  const auto is_requested = [&extensions](std::string_view name) {
    return std::find(extensions.cbegin(), extensions.cend(), name) !=
           extensions.cend();
  };
  for (uint32_t i = 0; i < create_info->enabledExtensionCount; ++i) {
    const char* const name = create_info->ppEnabledExtensionNames[i];
    if (!std::strcmp(name, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
      device->with_swapchain = true;
    } else {
      extensions.push_back(name);
    }
  }
  if (device->with_swapchain) {
    std::vector<VkExtensionProperties> supported;
    const VkResult result =
        GetDriverDeviceExtensions(physical_device, supported);
    if (result != VK_SUCCESS) {
      return result;
    }
    if (!HasExtension(supported, kNativeBufferExtension)) {
      return VK_ERROR_EXTENSION_NOT_PRESENT;
    }
    extensions.push_back(kNativeBufferExtension);
    // Mesa passes the fences of the buffers through these.
    for (const char* name : {VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME,
                             VK_KHR_EXTERNAL_FENCE_FD_EXTENSION_NAME}) {
      if (HasExtension(supported, name) && !is_requested(name)) {
        extensions.push_back(name);
      }
    }
  }

  VkDeviceCreateInfo next_create_info = *create_info;
  next_create_info.enabledExtensionCount = uint32_t(extensions.size());
  next_create_info.ppEnabledExtensionNames = extensions.data();
  VkDevice handle = VK_NULL_HANDLE;
  const VkResult result =
      next(physical_device, &next_create_info, allocator, &handle);
  if (result != VK_SUCCESS) {
    return result;
  }
  device->device = handle;
  device->get_device_proc_addr = get_device_proc_addr;
  device->destroy_device = PFN_vkDestroyDevice(
      get_device_proc_addr(handle, "vkDestroyDevice"));
  if (device->with_swapchain) {
    device->create_image =
        PFN_vkCreateImage(get_device_proc_addr(handle, "vkCreateImage"));
    device->destroy_image =
        PFN_vkDestroyImage(get_device_proc_addr(handle, "vkDestroyImage"));
    device->acquire_image = PFN_AcquireImage(
        get_device_proc_addr(handle, "vkAcquireImageANDROID"));
    device->queue_signal_release_image = PFN_QueueSignalReleaseImage(
        get_device_proc_addr(handle, "vkQueueSignalReleaseImageANDROID"));
    if (!device->create_image || !device->destroy_image ||
        !device->acquire_image || !device->queue_signal_release_image) {
      XELOGE("Vulkan WSI: the driver has no functions for native buffers");
      if (device->destroy_device) {
        device->destroy_device(handle, allocator);
      }
      return VK_ERROR_INITIALIZATION_FAILED;
    }
  }
  Layer& layer = GetLayer();
  std::lock_guard<std::mutex> lock(layer.mutex);
  layer.devices[handle] = std::move(device);
  *device_out = handle;
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL
DestroyDevice(VkDevice handle, const VkAllocationCallbacks* allocator) {
  Layer& layer = GetLayer();
  std::unique_ptr<Device> device;
  {
    std::lock_guard<std::mutex> lock(layer.mutex);
    const auto it = layer.devices.find(handle);
    if (it == layer.devices.end()) {
      return;
    }
    device = std::move(it->second);
    layer.devices.erase(it);
  }
  if (device->destroy_device) {
    device->destroy_device(handle, allocator);
  }
}

// Functions by name.

struct LayerFunction {
  const char* name;
  PFN_vkVoidFunction function;
};

#define LAYER_FUNCTION(name) {"vk" #name, PFN_vkVoidFunction(name)}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice handle,
                                                           const char* name) {
  static constexpr const char* kDestroyDevice = "vkDestroyDevice";
  if (!std::strcmp(name, "vkGetDeviceProcAddr")) {
    return PFN_vkVoidFunction(GetDeviceProcAddr);
  }
  if (!std::strcmp(name, kDestroyDevice)) {
    return PFN_vkVoidFunction(DestroyDevice);
  }
  const Device* const device = FindDevice(handle);
  if (!device) {
    return nullptr;
  }
  static const LayerFunction kSwapchainFunctions[] = {
      LAYER_FUNCTION(CreateSwapchainKHR),
      LAYER_FUNCTION(DestroySwapchainKHR),
      LAYER_FUNCTION(GetSwapchainImagesKHR),
      LAYER_FUNCTION(AcquireNextImageKHR),
      LAYER_FUNCTION(QueuePresentKHR),
  };
  for (const LayerFunction& function : kSwapchainFunctions) {
    if (!std::strcmp(name, function.name)) {
      return device->with_swapchain ? function.function : nullptr;
    }
  }
  return device->get_device_proc_addr(handle, name);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
GetInstanceProcAddr(VkInstance instance, const char* name) {
  static const LayerFunction kFunctions[] = {
      LAYER_FUNCTION(GetInstanceProcAddr),
      LAYER_FUNCTION(EnumerateInstanceExtensionProperties),
      LAYER_FUNCTION(EnumerateInstanceLayerProperties),
      LAYER_FUNCTION(CreateInstance),
      LAYER_FUNCTION(DestroyInstance),
      LAYER_FUNCTION(CreateAndroidSurfaceKHR),
      LAYER_FUNCTION(DestroySurfaceKHR),
      LAYER_FUNCTION(GetPhysicalDeviceSurfaceSupportKHR),
      LAYER_FUNCTION(GetPhysicalDeviceSurfaceCapabilitiesKHR),
      LAYER_FUNCTION(GetPhysicalDeviceSurfaceFormatsKHR),
      LAYER_FUNCTION(GetPhysicalDeviceSurfacePresentModesKHR),
      LAYER_FUNCTION(EnumerateDeviceExtensionProperties),
      LAYER_FUNCTION(CreateDevice),
      LAYER_FUNCTION(GetDeviceProcAddr),
      LAYER_FUNCTION(DestroyDevice),
      LAYER_FUNCTION(CreateSwapchainKHR),
      LAYER_FUNCTION(DestroySwapchainKHR),
      LAYER_FUNCTION(GetSwapchainImagesKHR),
      LAYER_FUNCTION(AcquireNextImageKHR),
      LAYER_FUNCTION(QueuePresentKHR),
  };
  for (const LayerFunction& function : kFunctions) {
    if (!std::strcmp(name, function.name)) {
      return function.function;
    }
  }
  return GetLayer().next(instance, name);
}

#undef LAYER_FUNCTION

// The beginning of ANativeWindow (system/window.h), whose layout can't change:
// drivers are built with it. The NDK has no function to connect with.
struct NativeWindowAbi {
  uint32_t magic;
  uint32_t version;
  void* reserved[4];
  void (*inc_ref)(void*);
  void (*dec_ref)(void*);
  uint32_t flags;
  int min_swap_interval;
  int max_swap_interval;
  float xdpi;
  float ydpi;
  intptr_t oem[4];
  void* set_swap_interval;
  void* deprecated[3];
  void* query;
  int (*perform)(ANativeWindow*, int operation, ...);
};
static_assert(sizeof(void*) != 8 || offsetof(NativeWindowAbi, perform) == 0x98);

int PerformOnWindow(ANativeWindow* window, int operation) {
  constexpr uint32_t kMagic = ('_' << 24) | ('w' << 16) | ('n' << 8) | 'd';
  const auto* const abi = reinterpret_cast<const NativeWindowAbi*>(window);
  if (abi->magic != kMagic || !abi->perform) {
    return kInvalidOperation;
  }
  return abi->perform(window, operation, kNativeWindowProducerEgl);
}

int ConnectWindow(ANativeWindow* window) {
  return PerformOnWindow(window, kNativeWindowApiConnect);
}

int DisconnectWindow(ANativeWindow* window) {
  return PerformOnWindow(window, kNativeWindowApiDisconnect);
}

int DupFence(int fence) { return dup(fence); }

void CloseFence(int fence) { close(fence); }

}  // namespace

bool LoadNativeWindowApi(NativeWindowApi& api_out) {
  api_out = {};
  // Never closed: a library of the system that is always loaded.
  void* const library = dlopen("libnativewindow.so", RTLD_NOW | RTLD_LOCAL);
  if (!library) {
    XELOGE("Vulkan WSI: can't open libnativewindow.so");
    return false;
  }
  bool loaded = true;
  const auto load = [library](auto& function, const char* name) {
    function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(
        dlsym(library, name));
    return function != nullptr;
  };
  const auto require = [&loaded, &load](auto& function, const char* name) {
    if (!load(function, name)) {
      XELOGE("Vulkan WSI: libnativewindow.so has no {}", name);
      loaded = false;
    }
  };
  api_out.connect = ConnectWindow;
  api_out.disconnect = DisconnectWindow;
  require(api_out.acquire, "ANativeWindow_acquire");
  require(api_out.release, "ANativeWindow_release");
  require(api_out.get_width, "ANativeWindow_getWidth");
  require(api_out.get_height, "ANativeWindow_getHeight");
  require(api_out.set_buffers_geometry, "ANativeWindow_setBuffersGeometry");
  require(api_out.set_buffers_transform, "ANativeWindow_setBuffersTransform");
  require(api_out.set_buffer_count, "ANativeWindow_setBufferCount");
  require(api_out.set_swap_interval, "ANativeWindow_setSwapInterval");
  require(api_out.set_usage, "ANativeWindow_setUsage");
  load(api_out.set_dequeue_timeout, "ANativeWindow_setDequeueTimeout");
  require(api_out.query, "ANativeWindow_query");
  require(api_out.dequeue_buffer, "ANativeWindow_dequeueBuffer");
  require(api_out.queue_buffer, "ANativeWindow_queueBuffer");
  require(api_out.cancel_buffer, "ANativeWindow_cancelBuffer");
  require(api_out.get_hardware_buffer,
          "ANativeWindowBuffer_getHardwareBuffer");
  require(api_out.get_native_handle, "AHardwareBuffer_getNativeHandle");
  require(api_out.describe, "AHardwareBuffer_describe");
  require(api_out.acquire_buffer, "AHardwareBuffer_acquire");
  require(api_out.release_buffer, "AHardwareBuffer_release");
  api_out.dup_fence = DupFence;
  api_out.close_fence = CloseFence;
  return loaded;
}

PFN_vkGetInstanceProcAddr PutAndroidWsiOverIcd(
    PFN_vkGetInstanceProcAddr icd_get_instance_proc_addr,
    const NativeWindowApi& api) {
  Layer& layer = GetLayer();
  std::lock_guard<std::mutex> lock(layer.mutex);
  // The same driver may be in use already.
  if (layer.next != icd_get_instance_proc_addr) {
    layer.api = api;
    layer.next = icd_get_instance_proc_addr;
    layer.instances.clear();
  }
  return GetInstanceProcAddr;
}

}  // namespace vulkan
}  // namespace ui
}  // namespace xe

#endif  // XE_PLATFORM_ANDROID || XE_PLATFORM_xendroid
