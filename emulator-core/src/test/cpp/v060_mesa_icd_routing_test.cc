// Mesa drivers opened without the system's Vulkan loader on Arm Mali
// (vulkan_mali_direct_icd): when that is done, what the driver is asked for, and
// that a start in which it fails goes on with the driver of the system.
// The production sources run on the Android path over a driver, a window and a
// dynamic loader made up by this test, which count what is opened and not
// returned.

#include "v060_test_cvars.h"

#define UPDATE_from_string(...)
#define VULKAN_HPP_NO_TO_STRING  // As CMakeLists.txt.

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cvar {
struct IConfigVar {
  std::string effective_value() const { return {}; }
};
std::map<std::string, IConfigVar*>* ConfigVars = nullptr;
}  // namespace cvar

#include "xenia/base/assert.h"
#include "xenia/base/logging.h"
#include "xenia/base/platform.h"

#if defined(_WIN32)
static int setenv(const char* name, const char* value, int) {
  return _putenv_s(name, value);
}
#endif

// From here on, the sources as the NDK builds them.
#undef XE_PLATFORM_WIN32
#undef XE_PLATFORM_GNU_LINUX
#undef XE_PLATFORM_LINUX
#define XE_PLATFORM_LINUX 1
#define XE_PLATFORM_xendroid 1

#include "xenia/game_quirks.h"
#include "xenia/ui/graphics_provider.h"
#include "xenia/ui/surface.h"
#include "xenia/ui/vulkan/vulkan_device.h"
#include "xenia/ui/vulkan/vulkan_instance.h"

namespace xe::game_quirks {
#if !defined(__ANDROID__)  // With XENDROID_NDK the header has it.
int DetectAndroidAdrenoModel(const char**) { return 0; }
#endif
size_t ApplyDeferredHostQuirks() { return 0; }
}  // namespace xe::game_quirks

// The presenter only needs what the layer provides, which is tested below.
#define XENIA_UI_VULKAN_VULKAN_IMMEDIATE_DRAWER_H_
#define XENIA_UI_VULKAN_VULKAN_PRESENTER_H_
namespace xe::ui::vulkan {
class UISamplers;
struct VulkanImmediateDrawer {
  static std::unique_ptr<ImmediateDrawer> Create(VulkanDevice*,
                                                 const UISamplers*) {
    return nullptr;
  }
};
struct VulkanPresenter {
  static std::unique_ptr<Presenter> Create(Presenter::HostGpuLossCallback,
                                           VulkanDevice*, const UISamplers*) {
    return nullptr;
  }
  static Surface::TypeFlags GetSurfaceTypesSupportedByInstance(
      const VulkanInstance::Extensions& extensions) {
    return extensions.ext_KHR_surface && extensions.ext_KHR_android_surface
               ? Surface::kTypeFlag_AndroidNativeWindow
               : 0;
  }
};
}  // namespace xe::ui::vulkan

int TestAccess(const char* path, int mode);
int TestDup(int fence);
int TestClose(int fence);

#include "xenia/ui/vulkan/vulkan_device.cc"
#include "xenia/ui/vulkan/vulkan_frame_check_android.cc"
#include "xenia/ui/vulkan/vulkan_mesa_icd_android.cc"
#include "xenia/ui/vulkan/vulkan_provider.cc"
#define access TestAccess
#include "xenia/ui/vulkan/vulkan_instance.cc"
#undef access
#define dup TestDup
#define close TestClose
#include "xenia/ui/vulkan/vulkan_wsi_android.cc"
#undef dup
#undef close

#include "xe_android_driver_probe.h"
#define CHECK(condition)                                                    \
  do {                                                                      \
    if (!(condition)) {                                                     \
      std::fprintf(stderr, "FAIL %s:%d: %s [%s]\n", __FILE__, __LINE__,     \
                   #condition, scenario);                                   \
      std::exit(1);                                                         \
    }                                                                       \
  } while (0)

using namespace xe::ui::vulkan;

namespace {

const char* scenario = "";

// File descriptors: each has one owner, which closes it once.

std::set<int> open_fences;
int next_fence = 100;
bool out_of_descriptors = false;

int NewFence() {
  open_fences.insert(next_fence);
  return next_fence++;
}

void TakeFence(int fence) {
  if (fence != -1) {
    CHECK(open_fences.erase(fence) == 1);
  }
}

// The window, with the beginning of ANativeWindow.

struct Buffer {
  AHardwareBuffer_Desc description = {};
  int references = 1;
  enum { kFree, kDequeued, kQueued, kHeld } state = kFree;
};

constexpr uint32_t kWindowMagic = 0x5F776E64;  // "_wnd"

struct Window {
  uint32_t magic = kWindowMagic;
  uint32_t version = 0;
  void* reserved[4] = {};
  void* references[2] = {};
  uint32_t flags = 0;
  int swap_intervals[2] = {};
  float dpi[2] = {};
  intptr_t oem[4] = {};
  void* functions[5] = {};
  int (*perform)(ANativeWindow*, int, ...) = nullptr;

  int references_held = 0;
  bool connected = false;
  // Since the connection.
  bool queued_any = false;
  // The geometry asked for, which outlives the connection.
  int32_t width = 0, height = 0;
  int32_t format = 0;
  int32_t transform = 0;
  uint64_t usage = 0;
  int64_t timeout = -1;
  int transform_hint = 0;
  int min_undequeued = 2;
  int default_width = 1280, default_height = 720;
  std::vector<std::unique_ptr<Buffer>> buffers;
  std::deque<Buffer*> queue;
  Buffer* shown = nullptr;
  int frames_shown = 0;
  // A screen shows each frame at once, an AImageReader when asked to.
  bool is_screen = true;
  bool with_fences = true;

  // Defects.
  int connect_error = 0;
  int count_error = 0;
  int dequeue_error = 0;
  int queue_error = 0;
  uint32_t wrong_width = 0;

  void Show() {
    if (!queue.empty()) {
      if (shown) {
        shown->state = Buffer::kFree;
      }
      shown = queue.front();
      shown->state = Buffer::kHeld;
      queue.pop_front();
      ++frames_shown;
    }
  }
  int dequeued() const {
    return int(std::count_if(buffers.begin(), buffers.end(), [](auto& buffer) {
      return buffer->state == Buffer::kDequeued;
    }));
  }
};

// Buffers that a swapchain still references after the window has dropped them.
std::vector<std::unique_ptr<Buffer>> dropped_buffers;

void DropBuffers(Window& window) {
  for (auto& buffer : window.buffers) {
    dropped_buffers.push_back(std::move(buffer));
  }
  window.buffers.clear();
  window.queue.clear();
  window.shown = nullptr;
}

Window* AsWindow(const ANativeWindow* window) {
  return reinterpret_cast<Window*>(const_cast<ANativeWindow*>(window));
}

int Perform(ANativeWindow* handle, int operation, ...) {
  va_list arguments;
  va_start(arguments, operation);
  const int producer = va_arg(arguments, int);
  va_end(arguments);
  CHECK(producer == 1);
  Window& window = *AsWindow(handle);
  if (operation == 13) {
    if (window.connected || window.connect_error) {
      return window.connect_error ? window.connect_error : -22;
    }
    window.connected = true;
    window.queued_any = false;
    window.format = window.transform = 0;
    window.usage = 0;
    window.timeout = -1;
    return 0;
  }
  CHECK(operation == 14);
  CHECK(window.connected);
  window.connected = false;
  DropBuffers(window);
  return 0;
}

void WindowAcquire(ANativeWindow* window) {
  ++AsWindow(window)->references_held;
}
void WindowRelease(ANativeWindow* window) {
  --AsWindow(window)->references_held;
}
int32_t GetWidth(ANativeWindow* window) {
  return AsWindow(window)->default_width;
}
int32_t GetHeight(ANativeWindow* window) {
  return AsWindow(window)->default_height;
}
int32_t SetBuffersGeometry(ANativeWindow* window, int32_t width, int32_t height,
                           int32_t format) {
  AsWindow(window)->width = width;
  AsWindow(window)->height = height;
  AsWindow(window)->format = format;
  // As some versions of Android do.
  AsWindow(window)->usage = 0x33;
  return 0;
}
int32_t SetBuffersTransform(ANativeWindow* window, int32_t transform) {
  AsWindow(window)->transform = transform;
  return 0;
}
int SetBufferCount(ANativeWindow* handle, size_t count) {
  Window& window = *AsWindow(handle);
  if (window.count_error) {
    return window.count_error;
  }
  // One of them has to be left for the producer.
  CHECK(int(count) > window.min_undequeued);
  for (size_t i = 0; i < count; ++i) {
    auto buffer = std::make_unique<Buffer>();
    buffer->description.width =
        window.wrong_width ? window.wrong_width : window.width;
    buffer->description.height = window.height;
    buffer->description.layers = 1;
    buffer->description.format = window.format;
    buffer->description.usage = window.usage;
    buffer->description.stride = buffer->description.width + 16;
    window.buffers.push_back(std::move(buffer));
  }
  return 0;
}
int SetSwapInterval(ANativeWindow*, int interval) {
  CHECK(interval == 1);
  return 0;
}
int SetUsage(ANativeWindow* window, uint64_t usage) {
  AsWindow(window)->usage = usage;
  return 0;
}
int WindowSetDequeueTimeout(ANativeWindow* window, int64_t timeout) {
  AsWindow(window)->timeout = timeout;
  return 0;
}
// Only what ANativeWindow_query lets apps ask for. As Surface::query does, the
// default size is the one asked for by the last swapchain, if any.
int Query(const ANativeWindow* handle, int what, int* value) {
  const Window& window = *AsWindow(handle);
  switch (what) {
    case 3:
      *value = window.min_undequeued;
      return 0;
    case 6:
      *value = window.width ? window.width : window.default_width;
      return 0;
    case 7:
      *value = window.height ? window.height : window.default_height;
      return 0;
    case 8:
      *value = window.transform_hint;
      return 0;
    default:
      return -22;
  }
}
int DequeueBuffer(ANativeWindow* handle, ANativeWindowBuffer** buffer,
                  int* fence) {
  Window& window = *AsWindow(handle);
  if (window.dequeue_error) {
    return window.dequeue_error;
  }
  CHECK(window.connected);
  if (window.queued_any &&
      window.dequeued() >= int(window.buffers.size()) - window.min_undequeued) {
    return -38;
  }
  for (auto& candidate : window.buffers) {
    if (candidate->state == Buffer::kFree) {
      candidate->state = Buffer::kDequeued;
      *buffer = reinterpret_cast<ANativeWindowBuffer*>(candidate.get());
      *fence = window.with_fences ? NewFence() : -1;
      return 0;
    }
  }
  // Without a timeout, the thread would never come back.
  CHECK(window.timeout >= 0);
  return -110;
}
int QueueBuffer(ANativeWindow* handle, ANativeWindowBuffer* buffer, int fence) {
  Window& window = *AsWindow(handle);
  TakeFence(fence);
  if (window.queue_error) {
    return window.queue_error;
  }
  Buffer& queued = *reinterpret_cast<Buffer*>(buffer);
  CHECK(queued.state == Buffer::kDequeued);
  queued.state = Buffer::kQueued;
  window.queue.push_back(&queued);
  window.queued_any = true;
  if (window.is_screen) {
    window.Show();
  }
  return 0;
}
int CancelBuffer(ANativeWindow*, ANativeWindowBuffer* buffer, int fence) {
  TakeFence(fence);
  Buffer& canceled = *reinterpret_cast<Buffer*>(buffer);
  CHECK(canceled.state == Buffer::kDequeued);
  canceled.state = Buffer::kFree;
  return 0;
}
AHardwareBuffer* GetHardwareBuffer(ANativeWindowBuffer* buffer) {
  return reinterpret_cast<AHardwareBuffer*>(buffer);
}
const void* GetNativeHandle(const AHardwareBuffer* buffer) {
  return &reinterpret_cast<const Buffer*>(buffer)->description;
}
void Describe(const AHardwareBuffer* buffer, AHardwareBuffer_Desc* out) {
  *out = reinterpret_cast<const Buffer*>(buffer)->description;
}
void BufferAcquire(AHardwareBuffer* buffer) {
  ++reinterpret_cast<Buffer*>(buffer)->references;
}
void BufferRelease(AHardwareBuffer* buffer) {
  --reinterpret_cast<Buffer*>(buffer)->references;
}

ANativeWindow* Handle(Window& window) {
  window.perform = Perform;
  return reinterpret_cast<ANativeWindow*>(&window);
}

// AImageReader.

Window reader_window;
// What to do with the window of the next reader.
std::function<void(Window&)> spoil_reader;

int NewReader(int32_t width, int32_t height, int32_t, uint64_t, int32_t,
              void** reader) {
  DropBuffers(reader_window);
  reader_window = Window();
  reader_window.is_screen = false;
  reader_window.default_width = width;
  reader_window.default_height = height;
  if (spoil_reader) {
    spoil_reader(reader_window);
  }
  *reader = &reader_window;
  return 0;
}
int GetReaderWindow(void* reader, ANativeWindow** window) {
  *window = Handle(*static_cast<Window*>(reader));
  return 0;
}
int AcquireNextImage(void* reader, void** image) {
  Window& window = *static_cast<Window*>(reader);
  if (window.queue.empty()) {
    return -30001;
  }
  window.Show();
  *image = &window;
  return 0;
}
void DeleteImage(void*) {}
int readers_deleted = 0;
void DeleteReader(void*) { ++readers_deleted; }

// Drivers.

struct Driver {
  bool is_icd = false;
  bool opens = true;
  bool exports_get_proc_addr = true;
  bool exports_negotiation = true;
  VkResult negotiation_result = VK_SUCCESS;
  uint32_t interface_version = 5;
  VkResult instance_result = VK_SUCCESS;
  VkDriverId driver_id = VK_DRIVER_ID_MESA_PANVK;
  uint32_t api_version = VK_MAKE_API_VERSION(0, 1, 3, 296);
  VkResult fence_result = VK_SUCCESS;
  uint32_t devices = 1;
  bool independent_blend = true;
  VkResult device_result = VK_SUCCESS;
  std::vector<std::string> instance_extensions = {"VK_EXT_debug_utils"};
  std::vector<std::string> device_extensions = {
      "VK_ANDROID_native_buffer", "VK_KHR_external_semaphore_fd",
      "VK_KHR_external_fence_fd", "VK_KHR_present_wait"};
  std::string missing_function;
  VkResult image_result = VK_SUCCESS;
  VkResult acquire_result = VK_SUCCESS;
  VkResult release_result = VK_SUCCESS;
  bool releases_with_fence = true;
};

Driver SystemDriver() {
  Driver system;
  system.driver_id = VK_DRIVER_ID_ARM_PROPRIETARY;
  system.instance_extensions = {"VK_KHR_surface", "VK_KHR_android_surface"};
  system.device_extensions = {"VK_KHR_swapchain"};
  return system;
}

Driver icd;
Driver system_driver;
// What adrenotools gives. The system's loader decides which driver is in it.
Driver adrenotools_driver;
bool adrenotools_opens = true;
// And what it gives for a file without HMI, whatever the file is: LoadDriver of
// AOSP (vulkan/libvulkan/driver.cpp) refuses it, and Hal::Open goes on with the
// stub HAL, which has an instance and no GPU.
Driver stub_hal;
bool file_exports_hal = false;
// The one in use: instances of two never live at the same time here.
Driver* driver = nullptr;

// What was opened, by name.
std::vector<std::string> opened;
int adrenotools_calls = 0;
int live_objects = 0;
int live_images = 0;
uint32_t asked_interface_version = 0;
std::vector<std::string> instance_extensions_asked;
std::vector<std::string> device_extensions_asked;
VkImageCreateInfo last_image = {};
NativeBufferANDROID last_native_buffer = {};
int frames_released = 0;

bool Contains(const std::vector<std::string>& names, const std::string& name) {
  return std::find(names.begin(), names.end(), name) != names.end();
}

VkResult Enumerate(const std::vector<std::string>& names, uint32_t* count,
                   VkExtensionProperties* properties) {
  if (properties) {
    for (size_t i = 0; i < names.size(); ++i) {
      properties[i] = {};
      std::strcpy(properties[i].extensionName, names[i].c_str());
    }
  }
  *count = uint32_t(names.size());
  return VK_SUCCESS;
}

VkResult VKAPI_CALL IcdEnumerateInstanceVersion(uint32_t* version) {
  *version = VK_MAKE_API_VERSION(0, 1, 3, 296);
  return VK_SUCCESS;
}
VkResult VKAPI_CALL IcdEnumerateInstanceExtensionProperties(
    const char*, uint32_t* count, VkExtensionProperties* properties) {
  return Enumerate(driver->instance_extensions, count, properties);
}
VkResult VKAPI_CALL IcdCreateInstance(const VkInstanceCreateInfo* info,
                                      const VkAllocationCallbacks*,
                                      VkInstance* instance) {
  instance_extensions_asked.assign(
      info->ppEnabledExtensionNames,
      info->ppEnabledExtensionNames + info->enabledExtensionCount);
  for (const std::string& name : instance_extensions_asked) {
    if (!Contains(driver->instance_extensions, name)) {
      return VK_ERROR_EXTENSION_NOT_PRESENT;
    }
  }
  if (driver->instance_result == VK_SUCCESS) {
    ++live_objects;
    *instance = reinterpret_cast<VkInstance>(driver);
  }
  return driver->instance_result;
}
void VKAPI_CALL IcdDestroyInstance(VkInstance, const VkAllocationCallbacks*) {
  --live_objects;
}
VkResult VKAPI_CALL IcdEnumeratePhysicalDevices(VkInstance, uint32_t* count,
                                                VkPhysicalDevice* devices) {
  if (devices && *count) {
    devices[0] = reinterpret_cast<VkPhysicalDevice>(driver);
  }
  *count = driver->devices;
  return VK_SUCCESS;
}
void VKAPI_CALL IcdGetPhysicalDeviceProperties(
    VkPhysicalDevice, VkPhysicalDeviceProperties* properties) {
  *properties = {};
  properties->apiVersion = driver->api_version;
  std::strcpy(properties->deviceName, "Mali-G715");
  properties->limits.maxStorageBufferRange = uint32_t(1) << 30;
  properties->limits.maxImageDimension2D = 8192;
}
void VKAPI_CALL IcdGetPhysicalDeviceProperties2(
    VkPhysicalDevice device, VkPhysicalDeviceProperties2* properties) {
  IcdGetPhysicalDeviceProperties(device, &properties->properties);
  for (auto* next = static_cast<VkBaseOutStructure*>(properties->pNext); next;
       next = next->pNext) {
    // A driver leaves structures that it doesn't know as they are.
    if (next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES &&
        (driver->api_version >= VK_API_VERSION_1_2 ||
         Contains(driver->device_extensions, "VK_KHR_driver_properties"))) {
      reinterpret_cast<VkPhysicalDeviceDriverProperties*>(next)->driverID =
          driver->driver_id;
    }
  }
}
void VKAPI_CALL IcdGetPhysicalDeviceFeatures(
    VkPhysicalDevice, VkPhysicalDeviceFeatures* features) {
  *features = {};
  features->independentBlend = driver->independent_blend;
}
void VKAPI_CALL IcdGetPhysicalDeviceFeatures2(
    VkPhysicalDevice device, VkPhysicalDeviceFeatures2* features) {
  IcdGetPhysicalDeviceFeatures(device, &features->features);
}
void VKAPI_CALL IcdGetPhysicalDeviceFormatProperties(
    VkPhysicalDevice, VkFormat, VkFormatProperties* properties) {
  *properties = {};
}
void VKAPI_CALL IcdGetPhysicalDeviceMemoryProperties(
    VkPhysicalDevice, VkPhysicalDeviceMemoryProperties* properties) {
  *properties = {};
}
void VKAPI_CALL IcdGetPhysicalDeviceQueueFamilyProperties(
    VkPhysicalDevice, uint32_t* count, VkQueueFamilyProperties* families) {
  if (families) {
    families[0] = {};
    families[0].queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    families[0].queueCount = 1;
  }
  *count = 1;
}
VkResult VKAPI_CALL IcdEnumerateDeviceExtensionProperties(
    VkPhysicalDevice, const char*, uint32_t* count,
    VkExtensionProperties* properties) {
  return Enumerate(driver->device_extensions, count, properties);
}
VkResult VKAPI_CALL IcdCreateDevice(VkPhysicalDevice,
                                    const VkDeviceCreateInfo* info,
                                    const VkAllocationCallbacks*,
                                    VkDevice* device) {
  device_extensions_asked.assign(
      info->ppEnabledExtensionNames,
      info->ppEnabledExtensionNames + info->enabledExtensionCount);
  for (const std::string& name : device_extensions_asked) {
    if (!Contains(driver->device_extensions, name)) {
      return VK_ERROR_EXTENSION_NOT_PRESENT;
    }
  }
  if (driver->device_result == VK_SUCCESS) {
    ++live_objects;
    static uintptr_t next_device = 0x1000;
    *device = reinterpret_cast<VkDevice>(next_device += 8);
  }
  return driver->device_result;
}
void VKAPI_CALL IcdDestroyDevice(VkDevice, const VkAllocationCallbacks*) {
  --live_objects;
}
void VKAPI_CALL IcdGetDeviceQueue(VkDevice device, uint32_t, uint32_t,
                                  VkQueue* queue) {
  *queue = reinterpret_cast<VkQueue>(device);
}
VkResult VKAPI_CALL IcdCreateImage(VkDevice, const VkImageCreateInfo* info,
                                   const VkAllocationCallbacks*,
                                   VkImage* image) {
  last_image = *info;
  last_native_buffer = *static_cast<const NativeBufferANDROID*>(info->pNext);
  if (driver->image_result == VK_SUCCESS) {
    ++live_images;
    *image = VkImage(uintptr_t(last_native_buffer.ahb));
  }
  return driver->image_result;
}
void VKAPI_CALL IcdDestroyImage(VkDevice, VkImage,
                                const VkAllocationCallbacks*) {
  --live_images;
}
VkResult VKAPI_CALL IcdAcquireImageANDROID(VkDevice, VkImage, int fence,
                                           VkSemaphore, VkFence) {
  // Taken also when it fails.
  TakeFence(fence);
  return driver->acquire_result;
}
VkResult VKAPI_CALL IcdQueueSignalReleaseImageANDROID(VkQueue, uint32_t count,
                                                      const VkSemaphore*,
                                                      VkImage, int* fence) {
  CHECK(count == 1);
  *fence = driver->releases_with_fence ? NewFence() : -1;
  ++frames_released;
  return driver->release_result;
}

VkResult VKAPI_CALL IcdWaitForFences(VkDevice, uint32_t, const VkFence*,
                                     VkBool32, uint64_t timeout) {
  CHECK(timeout <= 3000000000);
  return driver->fence_result;
}
VkResult VKAPI_CALL IcdDeviceWaitIdle(VkDevice) {
  // It would never return.
  CHECK(driver->fence_result != VK_TIMEOUT);
  return VK_SUCCESS;
}

// Every function that the core only has to find.
VkResult VKAPI_CALL Unused() { return VK_SUCCESS; }

PFN_vkVoidFunction VKAPI_CALL IcdGetInstanceProcAddr(VkInstance instance,
                                                     const char* name) {
  static const std::map<std::string, PFN_vkVoidFunction> functions = {
#define FUNCTION(name) {"vk" #name, PFN_vkVoidFunction(Icd##name)}
      FUNCTION(EnumerateInstanceVersion),
      FUNCTION(EnumerateInstanceExtensionProperties),
      FUNCTION(CreateInstance),
      FUNCTION(DestroyInstance),
      FUNCTION(EnumeratePhysicalDevices),
      FUNCTION(GetPhysicalDeviceProperties),
      FUNCTION(GetPhysicalDeviceProperties2),
      FUNCTION(GetPhysicalDeviceFeatures),
      FUNCTION(GetPhysicalDeviceFeatures2),
      FUNCTION(GetPhysicalDeviceFormatProperties),
      FUNCTION(GetPhysicalDeviceMemoryProperties),
      FUNCTION(GetPhysicalDeviceQueueFamilyProperties),
      FUNCTION(EnumerateDeviceExtensionProperties),
      FUNCTION(CreateDevice),
      FUNCTION(DestroyDevice),
      FUNCTION(GetDeviceQueue),
      FUNCTION(CreateImage),
      FUNCTION(DestroyImage),
      FUNCTION(AcquireImageANDROID),
      FUNCTION(QueueSignalReleaseImageANDROID),
      FUNCTION(WaitForFences),
      FUNCTION(DeviceWaitIdle),
#undef FUNCTION
      {"vkGetInstanceProcAddr", PFN_vkVoidFunction(IcdGetInstanceProcAddr)},
      {"vkGetDeviceProcAddr", PFN_vkVoidFunction(IcdGetInstanceProcAddr)},
  };
  const std::string_view wanted = name;
  if (wanted == driver->missing_function) {
    return nullptr;
  }
  if (driver->is_icd) {
    // Only these without an instance, and never those of the window system.
    if (!instance && wanted != "vkCreateInstance" &&
        !wanted.starts_with("vkEnumerateInstance")) {
      return nullptr;
    }
    if (wanted.ends_with("SurfaceKHR") || wanted.ends_with("SwapchainKHR") ||
        wanted.find("Surface") != std::string_view::npos ||
        wanted == "vkGetSwapchainImagesKHR" ||
        wanted == "vkAcquireNextImageKHR" || wanted == "vkQueuePresentKHR") {
      return nullptr;
    }
  }
  const auto found = functions.find(name);
  return found != functions.end() ? found->second : PFN_vkVoidFunction(Unused);
}

VkResult VKAPI_CALL Negotiate(uint32_t* version) {
  asked_interface_version = *version;
  *version = std::min(*version, icd.interface_version);
  return icd.negotiation_result;
}

// The driver file: an ELF with a dynamic section and dynamic symbols.

struct ElfSymbol {
  const char* name;
  bool defined;
};

std::string MakeElf(const std::vector<ElfSymbol>& symbols,
                    const std::vector<std::string>& needed,
                    const std::string& content) {
  const auto put = [](std::string& out, auto value) {
    out.append(reinterpret_cast<const char*>(&value), sizeof(value));
  };
  std::string strings(1, '\0'), dynamic, table;
  for (const std::string& name : needed) {
    put(dynamic, int64_t(1));
    put(dynamic, uint64_t(strings.size()));
    strings += name + '\0';
  }
  put(dynamic, int64_t(0));
  put(dynamic, uint64_t(0));
  for (const ElfSymbol& symbol : symbols) {
    put(table, uint32_t(strings.size()));
    put(table, uint16_t(0x12));
    put(table, uint16_t(symbol.defined ? 7 : 0));
    put(table, uint64_t(0x1000));
    put(table, uint64_t(8));
    strings += std::string(symbol.name) + '\0';
  }
  std::string file("\177ELF\2\1\1", 7);
  file.resize(64);
  const size_t strings_at = file.size();
  file += strings;
  const size_t dynamic_at = file.size();
  file += dynamic;
  const size_t symbols_at = file.size();
  file += table;
  file += content;
  const uint64_t sections_at = file.size();
  const auto section = [&](uint32_t type, size_t offset, size_t size,
                           uint32_t link) {
    put(file, uint32_t(0));
    put(file, type);
    put(file, uint64_t(0));
    put(file, uint64_t(0));
    put(file, uint64_t(offset));
    put(file, uint64_t(size));
    put(file, link);
    put(file, uint32_t(0));
    put(file, uint64_t(0));
    put(file, uint64_t(0));
  };
  section(0, 0, 0, 0);
  section(3, strings_at, strings.size(), 0);
  section(6, dynamic_at, dynamic.size(), 1);
  section(11, symbols_at, table.size(), 1);
  const uint16_t section_size = 64, section_count = 4;
  std::memcpy(&file[40], &sections_at, 8);
  std::memcpy(&file[58], &section_size, 2);
  std::memcpy(&file[60], &section_count, 2);
  return file;
}

const std::vector<ElfSymbol> kIcdSymbols = {
    {"vk_icdGetInstanceProcAddr", true}, {"HMI", false}};
const std::vector<ElfSymbol> kHalSymbols = {{"HMI", true}};

const std::string& DriverPath() {
  static const std::string path =
      (std::filesystem::temp_directory_path() / "v060_mesa_icd_routing_test.so")
          .generic_string();
  return path;
}

void WriteDriver(const std::vector<ElfSymbol>& symbols,
                 const std::string& content = "panvk",
                 const std::vector<std::string>& needed = {"libhardware.so",
                                                           "libc.so"}) {
  std::ofstream file(DriverPath(), std::ios::binary);
  file << MakeElf(symbols, needed, content);
  file_exports_hal =
      std::any_of(symbols.begin(), symbols.end(), [](const ElfSymbol& symbol) {
        return symbol.defined && symbol.name == std::string("HMI");
      });
}

// The approval that the app writes after its check of the file.

std::string ApprovalPath() { return DriverPath() + ".direct_ok"; }

std::string Approval() {
  struct stat library = {};
  CHECK(!stat(DriverPath().c_str(), &library));
  return "v1 " + std::to_string(library.st_size) + " " +
         std::to_string(library.st_mtime) + " " + test_kernel_release + "\n";
}

void WriteApproval(const std::string& text) {
  std::ofstream(ApprovalPath(), std::ios::binary) << text;
}

void Disapprove() {
  std::error_code error;
  std::filesystem::remove(ApprovalPath(), error);
}

// The device.
std::set<std::string> device_nodes;
std::set<std::string> nodes_asked_for;
// Lines of the log that send the user to the Drivers screen.
int approval_warnings = 0;
std::string missing_library;
std::string missing_window_function;

void* const kNativeWindowLibrary = &reader_window;
void* const kMediaLibrary = &readers_deleted;
void* const kStubLibrary = &next_fence;

}  // namespace

int TestAccess(const char* path, int) {
  nodes_asked_for.insert(path);
  return device_nodes.count(path) ? 0 : -1;
}

int TestDup(int fence) {
  CHECK(open_fences.count(fence));
  return out_of_descriptors ? -1 : NewFence();
}

int TestClose(int fence) {
  CHECK(fence >= 0);
  TakeFence(fence);
  return 0;
}

std::string g_native_lib_dir = "/data/app/lib";

void* TestDlopen(const char* path, int) {
  const std::string name = path;
  opened.push_back(name);
  if (name == missing_library) {
    return nullptr;
  }
  if (name == "libvulkan.so") {
    return &system_driver;
  }
  if (name == DriverPath()) {
    return icd.opens ? &icd : nullptr;
  }
  if (name == "libnativewindow.so") {
    return kNativeWindowLibrary;
  }
  if (name == "libmediandk.so") {
    return kMediaLibrary;
  }
  return name == g_native_lib_dir + "/libvk_hwstub.so" ? kStubLibrary : nullptr;
}

void* TestDlsym(void* library, const char* symbol) {
  const std::string name = symbol;
  if (library == kNativeWindowLibrary) {
    static const std::map<std::string, void*> functions = {
#define FUNCTION(name, function) {name, reinterpret_cast<void*>(function)}
        FUNCTION("ANativeWindow_acquire", WindowAcquire),
        FUNCTION("ANativeWindow_release", WindowRelease),
        FUNCTION("ANativeWindow_getWidth", GetWidth),
        FUNCTION("ANativeWindow_getHeight", GetHeight),
        FUNCTION("ANativeWindow_setBuffersGeometry", SetBuffersGeometry),
        FUNCTION("ANativeWindow_setBuffersTransform", SetBuffersTransform),
        FUNCTION("ANativeWindow_setBufferCount", SetBufferCount),
        FUNCTION("ANativeWindow_setSwapInterval", SetSwapInterval),
        FUNCTION("ANativeWindow_setUsage", SetUsage),
        FUNCTION("ANativeWindow_setDequeueTimeout", WindowSetDequeueTimeout),
        FUNCTION("ANativeWindow_query", Query),
        FUNCTION("ANativeWindow_dequeueBuffer", DequeueBuffer),
        FUNCTION("ANativeWindow_queueBuffer", QueueBuffer),
        FUNCTION("ANativeWindow_cancelBuffer", CancelBuffer),
        FUNCTION("ANativeWindowBuffer_getHardwareBuffer", GetHardwareBuffer),
        FUNCTION("AHardwareBuffer_getNativeHandle", GetNativeHandle),
        FUNCTION("AHardwareBuffer_describe", Describe),
        FUNCTION("AHardwareBuffer_acquire", BufferAcquire),
        FUNCTION("AHardwareBuffer_release", BufferRelease),
    };
    const auto found = functions.find(name);
    return found != functions.end() && name != missing_window_function
               ? found->second
               : nullptr;
  }
  if (library == kMediaLibrary) {
    static const std::map<std::string, void*> functions = {
        FUNCTION("AImageReader_newWithUsage", NewReader),
        FUNCTION("AImageReader_getWindow", GetReaderWindow),
        FUNCTION("AImageReader_acquireNextImage", AcquireNextImage),
        FUNCTION("AImage_delete", DeleteImage),
        FUNCTION("AImageReader_delete", DeleteReader),
#undef FUNCTION
    };
    const auto found = functions.find(name);
    return found != functions.end() ? found->second : nullptr;
  }
  driver = static_cast<Driver*>(library);
  if (driver->is_icd) {
    if (name == "vk_icdGetInstanceProcAddr" && icd.exports_get_proc_addr) {
      return reinterpret_cast<void*>(IcdGetInstanceProcAddr);
    }
    if (name == "vk_icdNegotiateLoaderICDInterfaceVersion" &&
        icd.exports_negotiation) {
      return reinterpret_cast<void*>(Negotiate);
    }
    return nullptr;
  }
  return reinterpret_cast<void*>(IcdGetInstanceProcAddr(nullptr, symbol));
}

int TestDlclose(void*) { return 0; }

const char* TestDlerror() { return "library \"libcutils.so\" not found"; }

void* adrenotools_open_libvulkan(int, int, const char*, const char*,
                                 const char*, const char*, const char*,
                                 void**) {
  ++adrenotools_calls;
  return !adrenotools_opens ? nullptr
         : file_exports_hal ? &adrenotools_driver
                            : &stub_hal;
}
bool adrenotools_set_turbo(bool) { return true; }
void adrenotools_set_context_priority(uint32_t) {}
uint32_t adrenotools_context_priority_raised() { return 0; }
enum adrenotools_bcn_type adrenotools_get_bcn_type(uint32_t, uint32_t,
                                                   uint32_t) {
  return ADRENOTOOLS_BCN_INCOMPATIBLE;
}
bool adrenotools_patch_bcn(void*) { return false; }

namespace xe {
namespace logging {
bool ShouldLog(LogLevel, uint32_t) { return true; }
void AppendLogLine(LogLevel, char, std::string_view, uint32_t) {}
namespace internal {
std::pair<char*, size_t> GetThreadBuffer() {
  static char buffer[1024];
  return {buffer, sizeof(buffer)};
}
void AppendLogLine(LogLevel, char, size_t size) {
  approval_warnings +=
      std::string_view(GetThreadBuffer().first, size).find("Drivers screen") !=
      std::string_view::npos;
}
}  // namespace internal
}  // namespace logging

namespace ui {
std::unique_ptr<RenderDocAPI> RenderDocAPI::CreateIfConnected() {
  return nullptr;
}
RenderDocAPI::~RenderDocAPI() = default;
namespace vulkan {
UISamplers::UISamplers(const VulkanDevice* vulkan_device)
    : vulkan_device_(vulkan_device) {}
UISamplers::~UISamplers() = default;
std::unique_ptr<UISamplers> UISamplers::Create(
    const VulkanDevice* vulkan_device) {
  return std::unique_ptr<UISamplers>(new UISamplers(vulkan_device));
}
}  // namespace vulkan
}  // namespace ui
}  // namespace xe

namespace {

// A new driver file that has passed the check of the app.
void WriteApprovedDriver(const std::vector<ElfSymbol>& symbols,
                         const std::string& content = "panvk") {
  WriteDriver(symbols, content);
  WriteApproval(Approval());
}

// A Mali phone with a PanVK driver that adrenotools can't load.
void Reset(const char* name) {
  scenario = name;
  icd = Driver();
  icd.is_icd = true;
  system_driver = SystemDriver();
  adrenotools_driver = SystemDriver();
  adrenotools_opens = true;
  stub_hal = SystemDriver();
  stub_hal.devices = 0;
  device_nodes = {"/dev/mali0"};
  missing_library.clear();
  missing_window_function.clear();
  spoil_reader = nullptr;
  out_of_descriptors = false;
  opened.clear();
  adrenotools_calls = 0;
  asked_interface_version = 0;
  frames_released = 0;
  nodes_asked_for.clear();
  approval_warnings = 0;
  cvars::vulkan_mali_direct_icd = true;
  cvars::vulkan_lib_path = DriverPath();
  WriteApprovedDriver(kIcdSymbols);
}

void CheckNothingLeft() {
  CHECK(live_objects == 0);
  CHECK(live_images == 0);
  CHECK(open_fences.empty());
  DropBuffers(reader_window);
  for (const auto& buffer : dropped_buffers) {
    CHECK(buffer->references == 1);
  }
  dropped_buffers.clear();
  CHECK(!reader_window.connected && !reader_window.references_held);
}

// kVendor is the phone's own driver in what adrenotools opened, told apart from
// the selected one. kAdrenotools is what the app takes for the selected driver.
enum class Started { kNothing, kSystem, kVendor, kAdrenotools, kDirect };

// As VulkanGraphicsSystem::Setup starts Vulkan for a game.
Started Start() {
  Started started = Started::kNothing;
  if (const auto provider = VulkanProvider::Create(true, true)) {
    const VulkanInstance& instance = *provider->vulkan_instance();
    started = instance.is_direct_icd()                 ? Started::kDirect
              : !instance.custom_driver_path().empty() ? Started::kAdrenotools
              : driver == &adrenotools_driver          ? Started::kVendor
                                                       : Started::kSystem;
    CHECK(driver == (started == Started::kDirect   ? &icd
                     : started == Started::kSystem ? &system_driver
                                                   : &adrenotools_driver));
    CHECK(driver->devices);
  }
  CheckNothingLeft();
  return started;
}

void TestTheDecision() {
  scenario = "decision";
  constexpr DriverRouteInputs kAll = {true, true, GpuVendor::kMali, true, true,
                                      AdrenotoolsResult::kFailed, false, true};
  CHECK(ResolveDriverRoute(kAll) == DriverRoute::kMesaIcd);
  const auto with = [&](auto change) {
    DriverRouteInputs inputs = kAll;
    change(inputs);
    return ResolveDriverRoute(inputs);
  };
  CHECK(with([](auto& i) { i.driver_selected = false; }) ==
        DriverRoute::kSystem);
  CHECK(with([](auto& i) { i.option_enabled = false; }) ==
        DriverRoute::kSystem);
  CHECK(with([](auto& i) { i.driver_is_panvk = false; }) ==
        DriverRoute::kSystem);
  CHECK(with([](auto& i) { i.direct_icd_failed = true; }) ==
        DriverRoute::kSystem);
  CHECK(with([](auto& i) { i.direct_icd_approved = false; }) ==
        DriverRoute::kSystem);
  for (GpuVendor vendor :
       {GpuVendor::kAdreno, GpuVendor::kXclipse, GpuVendor::kOther}) {
    CHECK(with([vendor](auto& i) { i.gpu_vendor = vendor; }) ==
          DriverRoute::kSystem);
  }
  CHECK(with([](auto& i) { i.adrenotools = AdrenotoolsResult::kNotTried; }) ==
        DriverRoute::kAdrenotools);
  CHECK(with([](auto& i) { i.adrenotools = AdrenotoolsResult::kLoaded; }) ==
        DriverRoute::kAdrenotools);
  // Approved, the direct route is better than the vendor's driver.
  CHECK(with([](auto& i) { i.adrenotools = AdrenotoolsResult::kOtherDriver; }) ==
        DriverRoute::kMesaIcd);
  CHECK(with([](auto& i) {
          i.adrenotools = AdrenotoolsResult::kOtherDriver;
          i.direct_icd_approved = false;
        }) == DriverRoute::kAdrenotools);
  // A file that the system's loader can't use isn't given to it.
  for (const bool approved : {false, true}) {
    CHECK(with([approved](auto& i) {
            i.adrenotools = AdrenotoolsResult::kNotTried;
            i.exports_hal_module = false;
            i.direct_icd_approved = approved;
          }) == (approved ? DriverRoute::kMesaIcd : DriverRoute::kSystem));
  }

  CHECK(ClassifyGpuVendor(true, false, true) == GpuVendor::kAdreno);
  CHECK(ClassifyGpuVendor(false, true, true) == GpuVendor::kXclipse);
  // Also the Exynos 1280 and 1380 (s5e8825, s5e8835), with a Mali-G68.
  CHECK(ClassifyGpuVendor(false, false, true) == GpuVendor::kMali);
  CHECK(ClassifyGpuVendor(false, false, false) == GpuVendor::kOther);
}

void TestTheDriverFile() {
  scenario = "driver file";
  const std::string file =
      MakeElf({{"HMI", false}, {"vkCreateInstance", true}},
              {"libhardware.so", "libc++.so"}, "driver panvk");
  DriverFileFacts facts = ReadDriverFileFacts("vulkan.so", file);
  CHECK(facts.is_elf64 && facts.is_panvk && !facts.exports_hal_module);
  CHECK(facts.needed == std::vector<std::string>({"libhardware.so",
                                                  "libc++.so"}));
  CHECK(facts.Needs("libc++.so") && !facts.Needs("libc++_shared.so"));
  CHECK(ReadDriverFileFacts("a.so", MakeElf(kHalSymbols, {}, ""))
            .exports_hal_module);
  const std::string other = MakeElf(kIcdSymbols, {}, "turnip");
  CHECK(!ReadDriverFileFacts("vulkan.adreno.so", other).is_panvk);
  CHECK(ReadDriverFileFacts("libvulkan_PanVK.so", other).is_panvk);
  CHECK(ReadDriverFileFacts("libvulkan_panfrost.so", other).is_panvk);
  CHECK(!ReadDriverFileFacts("panvk.so", "not a library").is_panvk);
  // Damaged files are read without leaving them.
  for (size_t size = 0; size < file.size(); ++size) {
    ReadDriverFileFacts("a.so", std::string_view(file).substr(0, size));
    std::string damaged = file;
    damaged[size] = char(0xFF);
    ReadDriverFileFacts("a.so", damaged);
  }
}

void TestTheDirectRoute() {
  Reset("direct route");
  CHECK(Start() == Started::kDirect);
  // The loader of the system would crash with this driver.
  CHECK(!adrenotools_calls && !Contains(opened, "libvulkan.so"));
  CHECK(opened == std::vector<std::string>(
                      {"libnativewindow.so", g_native_lib_dir + "/libvk_hwstub.so",
                       DriverPath(), "libmediandk.so"}));
  CHECK(asked_interface_version == 7);
  // More than the images of the swapchain, 3 - 1 + 2.
  CHECK(frames_released == 6);
  // The driver isn't asked for what it doesn't have.
  CHECK(!Contains(instance_extensions_asked, "VK_KHR_surface"));
  CHECK(Contains(instance_extensions_asked, "VK_EXT_debug_utils"));
  CHECK(!Contains(device_extensions_asked, "VK_KHR_swapchain"));
  CHECK(Contains(device_extensions_asked, "VK_ANDROID_native_buffer"));
  for (const char* name :
       {"VK_KHR_external_semaphore_fd", "VK_KHR_external_fence_fd"}) {
    CHECK(std::count(device_extensions_asked.begin(),
                     device_extensions_asked.end(), name) == 1);
  }

  // The other place where the app looks for the GPU.
  Reset("Mali node in sysfs");
  device_nodes = {"/sys/class/misc/mali0"};
  CHECK(Start() == Started::kDirect);

  Reset("no negotiation");
  icd.exports_negotiation = false;
  CHECK(Start() == Started::kDirect);

  Reset("libraries of the NDK");
  WriteDriver(kIcdSymbols, "panvk", {"libc++_shared.so"});
  WriteApproval(Approval());
  CHECK(Start() == Started::kDirect);
  CHECK(Contains(opened, g_native_lib_dir + "/libvk_hwstub.so"));

  Reset("no library needed");
  WriteDriver(kIcdSymbols, "panvk", {"libc.so"});
  WriteApproval(Approval());
  CHECK(Start() == Started::kDirect);
  CHECK(!Contains(opened, g_native_lib_dir + "/libvk_hwstub.so"));
}

// Nothing of the direct route is touched when any of its conditions is missing.
void TestTheConditions() {
  const auto as_before = [](Started expected) {
    CHECK(Start() == expected);
    CHECK(adrenotools_calls == 1);
    for (const std::string& name : opened) {
      CHECK(name == "libvulkan.so");
    }
    CHECK(!approval_warnings);
  };

  Reset("option off");
  WriteDriver(kHalSymbols);
  cvars::vulkan_mali_direct_icd = false;
  as_before(Started::kAdrenotools);
  CHECK(nodes_asked_for == std::set<std::string>({"/dev/kgsl-3d0"}));
  Reset("option off, a file that the system's loader can't use");
  cvars::vulkan_mali_direct_icd = false;
  as_before(Started::kNothing);
  CHECK(!VulkanInstance::WasSelectedDriverSetAside());
  Reset("option off, adrenotools fails");
  cvars::vulkan_mali_direct_icd = false;
  adrenotools_opens = false;
  as_before(Started::kSystem);
  CHECK(opened.size() == 1);

  for (const char* node : {"/dev/kgsl-3d0", "/dev/sgpu"}) {
    Reset(node);
    WriteApprovedDriver(kHalSymbols);
    device_nodes.insert(node);
    as_before(Started::kAdrenotools);
    if (node == std::string("/dev/kgsl-3d0")) {
      CHECK(nodes_asked_for == std::set<std::string>({node}));
    }
    Reset(node);
    device_nodes.insert(node);
    adrenotools_opens = false;
    as_before(Started::kSystem);
  }

  Reset("another driver");
  WriteApprovedDriver(kHalSymbols, "turnip");
  as_before(Started::kAdrenotools);

  Reset("adrenotools works");
  WriteApprovedDriver(kHalSymbols);
  adrenotools_driver.driver_id = VK_DRIVER_ID_MESA_PANVK;
  as_before(Started::kAdrenotools);
  // Which doesn't take an approval.
  Reset("adrenotools works, without approval");
  WriteDriver(kHalSymbols);
  Disapprove();
  adrenotools_driver.driver_id = VK_DRIVER_ID_MESA_PANVK;
  as_before(Started::kAdrenotools);

  Reset("no driver selected");
  cvars::vulkan_lib_path = "";
  CHECK(Start() == Started::kSystem);
  CHECK(!adrenotools_calls);
  CHECK(opened == std::vector<std::string>({"libvulkan.so"}));
}

void TestTheFailureOfAdrenotools() {
  Reset("adrenotools fails");
  WriteApprovedDriver(kHalSymbols);
  adrenotools_opens = false;
  CHECK(Start() == Started::kDirect);
  CHECK(adrenotools_calls == 1);

  // Its loader took the driver of the system without telling.
  Reset("adrenotools goes on with the system driver");
  WriteApprovedDriver(kHalSymbols);
  CHECK(Start() == Started::kDirect);

  // Before Vulkan 1.2, a driver only tells who it is with an extension.
  for (const VkDriverId id :
       {VK_DRIVER_ID_ARM_PROPRIETARY, VK_DRIVER_ID_MESA_PANVK}) {
    for (const bool with_extension : {false, true}) {
      Reset(with_extension ? "Vulkan 1.1 with VK_KHR_driver_properties"
                           : "Vulkan 1.1");
      WriteApprovedDriver(kHalSymbols);
      adrenotools_driver.driver_id = id;
      adrenotools_driver.api_version = VK_MAKE_API_VERSION(0, 1, 1, 177);
      if (with_extension) {
        adrenotools_driver.device_extensions.push_back(
            "VK_KHR_driver_properties");
      }
      CHECK(Start() == (id == VK_DRIVER_ID_MESA_PANVK && with_extension
                            ? Started::kAdrenotools
                            : Started::kDirect));
      CHECK(adrenotools_calls == 1);
    }
  }

  Reset("adrenotools gives no instance");
  WriteApprovedDriver(kHalSymbols);
  adrenotools_driver.instance_result = VK_ERROR_INCOMPATIBLE_DRIVER;
  CHECK(Start() == Started::kDirect);
}

// Only a file that the app has checked on this system is opened by a game.
void TestTheApproval() {
  scenario = "approval file";
  // The line of the contract with DriverProbeActivity.
  constexpr std::string_view kLine = "v1 12345678 1766620800 5.10.198-gki\n";
  const auto approved = [](std::string_view text) {
    return IsDirectIcdApproved(text, 12345678, 1766620800, "5.10.198-gki");
  };
  CHECK(approved(kLine));
  CHECK(!IsDirectIcdApproved(kLine, 12345679, 1766620800, "5.10.198-gki"));
  CHECK(!IsDirectIcdApproved(kLine, 12345678, 1766620801, "5.10.198-gki"));
  CHECK(!IsDirectIcdApproved(kLine, 12345678, 1766620800, "5.10.199-gki"));
  CHECK(!IsDirectIcdApproved("v1 1 2 \n", 1, 2, ""));
  // The rest of the line, whatever it has.
  CHECK(IsDirectIcdApproved("v1 1 2 6.1 a b\n", 1, 2, "6.1 a b"));
  for (const char* text :
       {"", "\n", "v1", "v2 12345678 1766620800 5.10.198-gki\n",
        "v1 12345678 1766620800 5.10.198-gki",
        "v1 12345678 1766620800 5.10.198-gki\r\n",
        "v1 12345678 1766620800 5.10.198-gki\nx",
        "v1 012345678 1766620800 5.10.198-gki\n",
        "v1  12345678 1766620800 5.10.198-gki\n",
        "v1 12345678 1766620800\n"}) {
    CHECK(!approved(text));
  }

  const auto refused = [] {
    // Only a file that the system's loader may take goes to it. This one refuses
    // the file and takes the vendor's driver.
    CHECK(Start() == (file_exports_hal ? Started::kVendor : Started::kSystem));
    CHECK(adrenotools_calls == int(file_exports_hal));
    CHECK(opened == (file_exports_hal
                         ? std::vector<std::string>()
                         : std::vector<std::string>({"libvulkan.so"})));
    CHECK(approval_warnings == 1);
  };
  for (const auto& symbols : {kIcdSymbols, kHalSymbols}) {
    Reset("not approved");
    WriteDriver(symbols);
    Disapprove();
    refused();

    Reset("empty approval");
    WriteApprovedDriver(symbols);
    WriteApproval("");
    refused();

    Reset("approval that is too long");
    WriteApprovedDriver(symbols);
    WriteApproval(Approval() + std::string(4096, ' '));
    refused();

    Reset("another file of the same age");
    WriteApprovedDriver(symbols);
    const auto time = std::filesystem::last_write_time(DriverPath());
    WriteDriver(symbols, "panvk 2");
    std::filesystem::last_write_time(DriverPath(), time);
    refused();

    Reset("another file of the same size");
    WriteApprovedDriver(symbols);
    std::filesystem::last_write_time(DriverPath(),
                                     time + std::chrono::seconds(10));
    refused();

    Reset("another kernel");
    WriteApprovedDriver(symbols);
    const char* const release = test_kernel_release;
    test_kernel_release = "6.1.100";
    refused();
    test_kernel_release = release;
    Reset("the same kernel again");
    WriteApprovedDriver(symbols);
    CHECK(Start() == Started::kDirect && !approval_warnings);
  }

  Reset("option off, not approved");
  WriteDriver(kHalSymbols);
  Disapprove();
  cvars::vulkan_mali_direct_icd = false;
  CHECK(Start() == Started::kAdrenotools && !approval_warnings);
}

// Every combination of the approval, the kind of file, what the system's loader
// makes of it and what the direct route gives: the game always starts, and the
// app is only told that the selected driver runs when it does.
void TestEveryStart() {
  enum class Loader {
    kNotOpened,
    kNoInstance,
    kNoGpu,
    kVendor,
    kVendorThatDoesNotTell,
    kSelected
  };
  const std::vector<std::pair<const char*, std::function<void()>>> icds = {
      {"works", [] {}},
      {"doesn't open", [] { icd.opens = false; }},
      {"no instance",
       [] { icd.instance_result = VK_ERROR_INITIALIZATION_FAILED; }},
      {"no GPU", [] { icd.devices = 0; }},
      {"no device",
       [] { icd.device_result = VK_ERROR_INITIALIZATION_FAILED; }},
      {"no frame", [] { icd.release_result = VK_ERROR_DEVICE_LOST; }},
  };
  for (const bool approved : {false, true}) {
    for (const bool hal : {false, true}) {
      for (const Loader loader :
           {Loader::kNotOpened, Loader::kNoInstance, Loader::kNoGpu,
            Loader::kVendor, Loader::kVendorThatDoesNotTell,
            Loader::kSelected}) {
        if (!hal && loader > Loader::kNoGpu) {
          continue;  // Never with a file without HMI.
        }
        for (const auto& [icd_name, plant] : icds) {
          for (const bool system_has_gpu : {true, false}) {
            const std::string name =
                std::string(approved ? "approved" : "not approved") +
                (hal ? ", HMI" : ", no HMI") + ", loader " +
                std::to_string(int(loader)) + ", ICD " + icd_name +
                (system_has_gpu ? "" : ", no GPU in the system");
            Reset(name.c_str());
            WriteDriver(hal ? kHalSymbols : kIcdSymbols);
            Disapprove();
            if (approved) {
              WriteApproval(Approval());
            }
            Driver& loaded = hal ? adrenotools_driver : stub_hal;
            adrenotools_opens = loader != Loader::kNotOpened;
            if (loader == Loader::kNoInstance) {
              loaded.instance_result = VK_ERROR_INCOMPATIBLE_DRIVER;
            } else if (loader == Loader::kNoGpu) {
              loaded.devices = 0;
            } else if (loader == Loader::kVendorThatDoesNotTell) {
              loaded.api_version = VK_MAKE_API_VERSION(0, 1, 1, 177);
            } else if (loader == Loader::kSelected) {
              loaded.driver_id = VK_DRIVER_ID_MESA_PANVK;
            }
            system_driver.devices = system_has_gpu;
            plant();

            const bool vendor = loader == Loader::kVendor ||
                                loader == Loader::kVendorThatDoesNotTell;
            const Started expected =
                loader == Loader::kSelected      ? Started::kAdrenotools
                : approved && icd_name == icds[0].first ? Started::kDirect
                : !approved && vendor            ? Started::kVendor
                : system_has_gpu                 ? Started::kSystem
                                                 : Started::kNothing;
            CHECK(Start() == expected);
            CHECK(adrenotools_calls == int(hal));
            // Nothing of an unchecked file runs outside of the system's loader.
            CHECK(approved || !Contains(opened, DriverPath()));
            CHECK(approval_warnings ==
                  int(!approved && loader != Loader::kSelected));
            // For the failure screen, which has no instance to ask.
            CHECK(VulkanInstance::WasSelectedDriverSetAside() ==
                  (expected != Started::kAdrenotools &&
                   expected != Started::kDirect));
            scenario = "";
          }
        }
      }
    }
  }
}

// The check of the app, which is before any approval.
void TestTheProbe() {
  const auto probe = [](DirectIcdApproval approval) {
    Window window;
    const std::string reply =
        xendroid::ProbeVulkanDriver(DriverPath(), Handle(window), approval);
    // Frames only come from the direct route.
    CHECK((window.frames_shown > 0) == reply.ends_with("|direct"));
    CheckNothingLeft();
    return reply;
  };
  constexpr DirectIcdApproval kWaived = DirectIcdApproval::kWaivedForProbe;

  Reset("probe without approval");
  Disapprove();
  CHECK(probe(kWaived) == "OK|Mali-G715|1.3.296|direct");
  CHECK(!adrenotools_calls && !approval_warnings);
  // The waiver isn't the default.
  Reset("probe that doesn't waive the approval");
  Disapprove();
  CHECK(probe(DirectIcdApproval::kRequired).starts_with("ERR|"));
  CHECK(!Contains(opened, DriverPath()));
  Reset("the same, with the vendor's driver in what adrenotools opens");
  WriteDriver(kHalSymbols);
  Disapprove();
  CHECK(probe(DirectIcdApproval::kRequired).starts_with("ERR|"));
  // The common check, of those that don't use the option.
  Reset("option off, probe of a file that the system's loader can't use");
  cvars::vulkan_mali_direct_icd = false;
  CHECK(probe(DirectIcdApproval::kRequired) ==
        "ERR|no Vulkan device for this GPU");
  CHECK(adrenotools_calls == 1 && opened.empty());

  Reset("probe of a driver that adrenotools loads");
  WriteDriver(kHalSymbols);
  adrenotools_driver.driver_id = VK_DRIVER_ID_MESA_PANVK;
  CHECK(probe(kWaived) == "OK|Mali-G715|1.3.296");

  // The vendor's driver works, and is never the answer.
  for (const uint32_t version :
       {VK_MAKE_API_VERSION(0, 1, 1, 177), VK_MAKE_API_VERSION(0, 1, 3, 296)}) {
    for (const bool with_extension : {false, true}) {
      const auto vendor = [&](const char* name) {
        Reset(name);
        adrenotools_driver.api_version = version;
        if (with_extension) {
          adrenotools_driver.device_extensions.push_back(
              "VK_KHR_driver_properties");
        }
      };
      vendor("probe with the vendor's driver, direct route works");
      WriteDriver(kHalSymbols);
      CHECK(probe(kWaived) == "OK|Mali-G715|1.3.296|direct");
      vendor("probe with the vendor's driver, direct route fails");
      WriteDriver(kHalSymbols);
      icd.opens = false;
      CHECK(probe(kWaived).starts_with("ERR|"));
      vendor("probe with the vendor's driver, not a PanVK file");
      WriteDriver(kHalSymbols, "another");
      // As a game does, the same with the option off.
      const std::string with_option = probe(kWaived);
      CHECK(with_option.starts_with("OK|Mali-G715|") &&
            !with_option.ends_with("|direct"));
      cvars::vulkan_mali_direct_icd = false;
      CHECK(probe(DirectIcdApproval::kRequired) == with_option);
      CHECK(!Contains(opened, DriverPath()));
    }
  }
}

// vkDeviceWaitIdle would never return, and nothing that the GPU may still use is
// destroyed: the instance and the device stay.
void TestAGpuThatHangs() {
  const auto check_left = [] {
    CHECK(live_objects == 2 && live_images == 4);
    live_objects = live_images = 0;
    open_fences.clear();
    dropped_buffers.clear();
    reader_window = Window();
  };
  Reset("GPU hangs in a game");
  icd.fence_result = VK_TIMEOUT;
  {
    const auto provider = VulkanProvider::Create(true, true);
    CHECK(provider && !provider->vulkan_instance()->is_direct_icd());
    CHECK(driver == &system_driver);
  }
  check_left();

  Reset("GPU lost in a game");
  icd.fence_result = VK_ERROR_DEVICE_LOST;
  CHECK(Start() == Started::kSystem);

  Reset("GPU hangs after a presentation that fails");
  icd.fence_result = VK_TIMEOUT;
  spoil_reader = [](Window& w) { w.queue_error = -19; };
  CHECK(VulkanProvider::Create(true, true) != nullptr);
  check_left();

  Reset("GPU hangs in the check on the screen");
  {
    Window window;
    const auto instance = VulkanInstance::Create(true, 0);
    CHECK(instance && instance->is_direct_icd());
    std::vector<VkPhysicalDevice> devices;
    instance->EnumeratePhysicalDevices(devices);
    icd.fence_result = VK_TIMEOUT;
    const FrameCheckResult result =
        ShowCheckFrames(*instance, devices.front(), Handle(window));
    CHECK(result.gpu_is_stuck && !result.error.empty());
    CHECK(live_objects == 2);
  }
  live_objects = live_images = 0;
  open_fences.clear();
  dropped_buffers.clear();
}

// Each defect ends in the driver of the system, in the same start.
void TestTheFallback() {
  const std::vector<std::pair<const char*, std::function<void()>>> defects = {
      {"doesn't open", [] { icd.opens = false; }},
      {"no vk_icdGetInstanceProcAddr",
       [] { icd.exports_get_proc_addr = false; }},
      {"interface version refused",
       [] { icd.negotiation_result = VK_ERROR_INCOMPATIBLE_DRIVER; }},
      {"interface version 0", [] { icd.interface_version = 0; }},
      {"no instance",
       [] { icd.instance_result = VK_ERROR_INITIALIZATION_FAILED; }},
      {"no global function", [] { icd.missing_function = "vkCreateInstance"; }},
      {"no device", [] { icd.devices = 0; }},
      {"no VK_ANDROID_native_buffer",
       [] { icd.device_extensions = {"VK_KHR_external_semaphore_fd"}; }},
      {"no vkAcquireImageANDROID",
       [] { icd.missing_function = "vkAcquireImageANDROID"; }},
      {"device fails",
       [] { icd.device_result = VK_ERROR_INITIALIZATION_FAILED; }},
      {"feature missing", [] { icd.independent_blend = false; }},
      {"image fails",
       [] { icd.image_result = VK_ERROR_INVALID_EXTERNAL_HANDLE; }},
      {"acquire fails", [] { icd.acquire_result = VK_ERROR_DEVICE_LOST; }},
      {"release fails", [] { icd.release_result = VK_ERROR_DEVICE_LOST; }},
      {"no libnativewindow",
       [] { missing_library = "libnativewindow.so"; }},
      {"no dequeueBuffer",
       [] { missing_window_function = "ANativeWindow_dequeueBuffer"; }},
      {"no libmediandk", [] { missing_library = "libmediandk.so"; }},
      {"window of another layout",
       [] { spoil_reader = [](Window& w) { w.magic = 0; }; }},
      {"connection fails",
       [] { spoil_reader = [](Window& w) { w.connect_error = -22; }; }},
      {"buffer count refused",
       [] { spoil_reader = [](Window& w) { w.count_error = -22; }; }},
      {"dequeueBuffer fails",
       [] { spoil_reader = [](Window& w) { w.dequeue_error = -19; }; }},
      {"queueBuffer fails",
       [] { spoil_reader = [](Window& w) { w.queue_error = -19; }; }},
      {"buffers of another size",
       [] { spoil_reader = [](Window& w) { w.wrong_width = 64; }; }},
      {"no descriptors", [] { out_of_descriptors = true; }},
  };
  for (const auto& [name, plant] : defects) {
    Reset(name);
    plant();
    CHECK(Start() == Started::kSystem);
    CHECK(opened.back() == "libvulkan.so");
    CHECK(!adrenotools_calls);
  }
}

// The swapchain on a screen, through the functions that the presenter uses.
struct Screen {
  Window window;
  std::unique_ptr<VulkanProvider> provider;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  VkSwapchainKHR swapchain = VK_NULL_HANDLE;

  Screen() {
    provider = VulkanProvider::Create(true, true);
    CHECK(provider && provider->vulkan_instance()->is_direct_icd());
    CHECK(provider->vulkan_device()->extensions().ext_KHR_swapchain);
    VkAndroidSurfaceCreateInfoKHR info = {
        VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    info.window = Handle(window);
    CHECK(ifn().vkCreateAndroidSurfaceKHR(instance(), &info, nullptr,
                                          &surface) == VK_SUCCESS);
  }
  ~Screen() {
    dfn().vkDestroySwapchainKHR(device(), swapchain, nullptr);
    ifn().vkDestroySurfaceKHR(instance(), surface, nullptr);
    provider.reset();
    CHECK(!window.connected && !window.references_held);
    CheckNothingLeft();
  }

  const VulkanInstance::Functions& ifn() const {
    return provider->vulkan_instance()->functions();
  }
  VkInstance instance() const {
    return provider->vulkan_instance()->instance();
  }
  const VulkanDevice::Functions& dfn() const {
    return provider->vulkan_device()->functions();
  }
  VkDevice device() const { return provider->vulkan_device()->device(); }

  VkSurfaceCapabilitiesKHR Capabilities() const {
    VkSurfaceCapabilitiesKHR capabilities;
    CHECK(ifn().vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
              provider->vulkan_device()->physical_device(), surface,
              &capabilities) == VK_SUCCESS);
    return capabilities;
  }

  // As the presenter does: the old one is destroyed after the new one is made.
  VkResult Create(VkExtent2D extent, VkSwapchainKHR old,
                  VkSurfaceTransformFlagBitsKHR transform =
                      VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) {
    VkSwapchainCreateInfoKHR info = {
        VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = surface;
    info.minImageCount = 3;
    info.imageFormat = VK_FORMAT_R8G8B8A8_UNORM;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.preTransform = transform;
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    info.oldSwapchain = old;
    VkSwapchainKHR created = VK_NULL_HANDLE;
    const VkResult result =
        dfn().vkCreateSwapchainKHR(device(), &info, nullptr, &created);
    CHECK((result == VK_SUCCESS) == (created != VK_NULL_HANDLE));
    if (old || created) {
      dfn().vkDestroySwapchainKHR(device(), old, nullptr);
      swapchain = created;
    }
    return result;
  }
  VkResult Acquire(uint32_t& index, uint64_t timeout = 1000000000) {
    return dfn().vkAcquireNextImageKHR(device(), swapchain, timeout,
                                       VkSemaphore(1), VK_NULL_HANDLE, &index);
  }
  VkResult Present(uint32_t index) {
    const VkSemaphore semaphore = VkSemaphore(1);
    VkResult result_of_swapchain = VK_RESULT_MAX_ENUM;
    VkPresentInfoKHR info = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &semaphore;
    info.swapchainCount = 1;
    info.pSwapchains = &swapchain;
    info.pImageIndices = &index;
    info.pResults = &result_of_swapchain;
    const VkResult result = dfn().vkQueuePresentKHR(VK_NULL_HANDLE, &info);
    CHECK(result == result_of_swapchain);
    return result;
  }
};

void TestTheSwapchain() {
  Reset("frames");
  uint32_t index = 0;
  {
    Screen screen;
    const VkSurfaceCapabilitiesKHR capabilities = screen.Capabilities();
    CHECK(capabilities.currentExtent.width == 1280 &&
          capabilities.currentExtent.height == 720);
    CHECK(capabilities.currentTransform ==
          VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR);
    CHECK(screen.Create({640, 360}, VK_NULL_HANDLE) == VK_SUCCESS);
    uint32_t count = 0;
    CHECK(screen.dfn().vkGetSwapchainImagesKHR(
              screen.device(), screen.swapchain, &count, nullptr) ==
          VK_SUCCESS);
    // 3 to draw to, less the one that the window's own count includes.
    CHECK(count == 4 && screen.window.buffers.size() == 4);
    CHECK(!screen.window.dequeued());
    // The buffer is described as it is, and isn't one that the GPU compresses.
    CHECK(last_native_buffer.sType == VkStructureType(1000010000));
    CHECK(last_native_buffer.stride == 640 + 16);
    CHECK(last_native_buffer.format == 1);
    CHECK(last_native_buffer.usage3 == ((1ull << 11) | (1ull << 29)));
    CHECK(last_native_buffer.handle && last_native_buffer.ahb);
    CHECK(last_image.extent.width == 640 && last_image.extent.height == 360);
    CHECK(last_image.usage == VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    for (int i = 0; i < 20; ++i) {
      icd.releases_with_fence = i & 1;
      screen.window.with_fences = i & 2;
      CHECK(screen.Acquire(index) == VK_SUCCESS);
      CHECK(screen.Present(index) == VK_SUCCESS);
    }
    CHECK(screen.window.frames_shown == 20);

    // One acquired and never presented, as when a submission fails.
    CHECK(screen.Acquire(index) == VK_SUCCESS);
    CHECK(screen.Create({1280, 720}, screen.swapchain) == VK_SUCCESS);
    CHECK(screen.window.width == 1280);
    CHECK(screen.Acquire(index) == VK_SUCCESS);
    CHECK(screen.Present(index) == VK_SUCCESS);
  }

  // The size stays that of the window, whatever the swapchains had.
  Reset("size of the window");
  {
    Screen screen;
    const auto check_extent = [&screen](uint32_t width, uint32_t height) {
      const VkExtent2D extent = screen.Capabilities().currentExtent;
      CHECK(extent.width == width && extent.height == height);
    };
    CHECK(screen.Create({360, 640}, VK_NULL_HANDLE,
                        VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR) == VK_SUCCESS);
    check_extent(1280, 720);
    CHECK(screen.Create({180, 320}, screen.swapchain,
                        VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR) == VK_SUCCESS);
    check_extent(1280, 720);
    screen.window.default_width = 2400;
    screen.window.default_height = 1080;
    check_extent(2400, 1080);
  }

  Reset("slow composer");
  {
    Screen screen;
    CHECK(screen.Create({640, 360}, VK_NULL_HANDLE) == VK_SUCCESS);
    screen.window.is_screen = false;
    for (int i = 0; i < 4; ++i) {
      CHECK(screen.Acquire(index) == VK_SUCCESS);
      CHECK(screen.Present(index) == VK_SUCCESS);
    }
    CHECK(screen.Acquire(index) == VK_TIMEOUT);
    CHECK(screen.window.timeout == 1000000000);
    CHECK(screen.Acquire(index, 0) == VK_NOT_READY);
    screen.window.Show();
    screen.window.Show();
    CHECK(screen.Acquire(index) == VK_SUCCESS);
    CHECK(screen.Present(index) == VK_SUCCESS);
  }

  Reset("rotation");
  {
    Screen screen;
    screen.window.transform_hint = 4;
    CHECK(screen.Capabilities().currentTransform ==
          VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR);
    CHECK(screen.Create({360, 640}, VK_NULL_HANDLE,
                        VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR) == VK_SUCCESS);
    CHECK(screen.window.transform == 7);
    CHECK(screen.Acquire(index) == VK_SUCCESS);
    CHECK(screen.Present(index) == VK_SUCCESS);
    screen.window.transform_hint = 7;
    CHECK(screen.Acquire(index) == VK_SUCCESS);
    CHECK(screen.Present(index) == VK_SUBOPTIMAL_KHR);
  }

  Reset("window destroyed");
  {
    Screen screen;
    CHECK(screen.Create({640, 360}, VK_NULL_HANDLE) == VK_SUCCESS);
    CHECK(screen.Acquire(index) == VK_SUCCESS);
    // Between the acquisition and the presentation.
    screen.window.queue_error = screen.window.dequeue_error = -19;
    CHECK(screen.Present(index) == VK_ERROR_SURFACE_LOST_KHR);
    CHECK(screen.Acquire(index) == VK_ERROR_SURFACE_LOST_KHR);
    CHECK(screen.Create({640, 360}, screen.swapchain) ==
          VK_ERROR_SURFACE_LOST_KHR);
  }

  Reset("failures while playing");
  {
    Screen screen;
    CHECK(screen.Create({640, 360}, VK_NULL_HANDLE) == VK_SUCCESS);
    out_of_descriptors = true;
    CHECK(screen.Acquire(index) == VK_ERROR_OUT_OF_HOST_MEMORY);
    out_of_descriptors = false;
    icd.acquire_result = VK_ERROR_DEVICE_LOST;
    CHECK(screen.Acquire(index) == VK_ERROR_DEVICE_LOST);
    icd.acquire_result = VK_SUCCESS;
    CHECK(screen.Acquire(index) == VK_SUCCESS);
    icd.release_result = VK_ERROR_DEVICE_LOST;
    CHECK(screen.Present(index) == VK_ERROR_DEVICE_LOST);
    icd.release_result = VK_SUCCESS;
    CHECK(!screen.window.dequeued());
    // A buffer that no image was made of.
    screen.window.buffers.insert(screen.window.buffers.begin(),
                                 std::make_unique<Buffer>());
    CHECK(screen.Acquire(index) == VK_ERROR_OUT_OF_DATE_KHR);
    CHECK(!screen.window.dequeued());
  }

  Reset("one swapchain for each surface");
  {
    Screen screen;
    CHECK(screen.Create({640, 360}, VK_NULL_HANDLE) == VK_SUCCESS);
    CHECK(screen.Create({640, 360}, VK_NULL_HANDLE) ==
          VK_ERROR_NATIVE_WINDOW_IN_USE_KHR);
    CHECK(screen.Acquire(index) == VK_SUCCESS);
    CHECK(screen.Present(index) == VK_SUCCESS);
  }
}

// What DriverProbeActivity shows.
void TestTheCheckOnTheScreen() {
  Reset("check on the screen");
  Screen screen;
  const VkPhysicalDevice physical_device =
      screen.provider->vulkan_device()->physical_device();
  Window window;
  CHECK(ShowCheckFrames(*screen.provider->vulkan_instance(), physical_device,
                        Handle(window))
            .error.empty());
  CHECK(window.frames_shown == 6);
  CHECK(!window.connected && !window.references_held);
  window.queue_error = -19;
  CHECK(!ShowCheckFrames(*screen.provider->vulkan_instance(), physical_device,
                         Handle(window))
             .error.empty());
}

}  // namespace

int main() {
  TestTheDecision();
  TestTheDriverFile();
  TestTheDirectRoute();
  TestTheConditions();
  TestTheFailureOfAdrenotools();
  TestTheApproval();
  TestEveryStart();
  TestTheProbe();
  TestTheFallback();
  TestTheSwapchain();
  TestTheCheckOnTheScreen();
  TestAGpuThatHangs();
  Disapprove();
  std::error_code error;
  std::filesystem::remove(DriverPath(), error);
  std::printf("v060_mesa_icd_routing_test: PASS\n");
  return 0;
}
