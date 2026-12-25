// v0.6.0: the check of a custom driver before the app selects it
// (DriverProbeActivity) accepts a driver exactly when the core starts with it.
// Both run here from the production sources, on the Android path, over drivers
// made up by this test: the check in xe_android_driver_probe.h, the core through
// VulkanProvider::Create, as VulkanGraphicsSystem::Setup calls it.

#include "v060_test_cvars.h"

#define UPDATE_from_string(...)
#define VULKAN_HPP_NO_TO_STRING  // As CMakeLists.txt.

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <string>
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

// Presenting is not needed to know whether the core starts.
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

#include "xenia/ui/vulkan/vulkan_device.cc"
#include "xenia/ui/vulkan/vulkan_frame_check_android.cc"
#include "xenia/ui/vulkan/vulkan_instance.cc"
#include "xenia/ui/vulkan/vulkan_mesa_icd_android.cc"
#include "xenia/ui/vulkan/vulkan_provider.cc"
#include "xenia/ui/vulkan/vulkan_wsi_android.cc"

#include "xe_android_driver_probe.h"

#define CHECK(condition)                                           \
  do {                                                             \
    if (!(condition)) {                                            \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, \
                   #condition);                                    \
      std::exit(1);                                                \
    }                                                              \
  } while (0)

namespace {

struct Device {
  std::string name = "Turnip Adreno (TM) 740";
  uint32_t api_version = VK_MAKE_API_VERSION(0, 1, 3, 296);
  std::vector<std::string> extensions = {"VK_KHR_swapchain"};
  VkQueueFlags queue_flags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
  bool independent_blend = true;
  VkResult create_result = VK_SUCCESS;
};

struct Driver {
  bool opens_with_adrenotools = true;
  bool opens_directly = true;
  uint32_t instance_version = VK_MAKE_API_VERSION(0, 1, 3, 296);
  std::vector<std::string> instance_extensions = {
      "VK_KHR_surface", "VK_KHR_android_surface",
      "VK_KHR_get_surface_capabilities2", "VK_EXT_debug_utils"};
  // What vkCreateInstance answers for each requested version.
  VkResult (*create_result)(uint32_t api_version) = [](uint32_t) {
    return VK_SUCCESS;
  };
  // A function that the driver doesn't have.
  std::string missing_function;
  std::vector<Device> devices = {Device()};
};

Driver custom_driver;
Driver system_driver;
// The one whose vkGetInstanceProcAddr was looked up last.
Driver* driver = nullptr;
// What the custom driver was asked for.
uint32_t instances_created = 0;
uint32_t requested_version = 0;
std::vector<std::string> requested_extensions;
std::vector<std::string> requested_device_extensions;
int open_libraries = 0;
int live_objects = 0;

bool Contains(const std::vector<std::string>& names, const char* name) {
  return std::find(names.begin(), names.end(), name) != names.end();
}

const Device& DeviceOf(VkPhysicalDevice physical_device) {
  return *reinterpret_cast<const Device*>(physical_device);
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

VkResult VKAPI_CALL EnumerateInstanceVersion(uint32_t* version) {
  *version = driver->instance_version;
  return VK_SUCCESS;
}

VkResult VKAPI_CALL EnumerateInstanceExtensionProperties(
    const char*, uint32_t* count, VkExtensionProperties* properties) {
  return Enumerate(driver->instance_extensions, count, properties);
}

VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* info,
                                   const VkAllocationCallbacks*,
                                   VkInstance* instance) {
  if (driver == &custom_driver) {
    ++instances_created;
    requested_version = info->pApplicationInfo->apiVersion;
    requested_extensions.assign(
        info->ppEnabledExtensionNames,
        info->ppEnabledExtensionNames + info->enabledExtensionCount);
  }
  for (uint32_t i = 0; i < info->enabledExtensionCount; ++i) {
    if (!Contains(driver->instance_extensions,
                  info->ppEnabledExtensionNames[i])) {
      return VK_ERROR_EXTENSION_NOT_PRESENT;
    }
  }
  const VkResult result =
      driver->create_result(info->pApplicationInfo->apiVersion);
  if (result == VK_SUCCESS) {
    ++live_objects;
    *instance = reinterpret_cast<VkInstance>(driver);
  }
  return result;
}

void VKAPI_CALL DestroyInstance(VkInstance, const VkAllocationCallbacks*) {
  --live_objects;
}

VkResult VKAPI_CALL EnumeratePhysicalDevices(VkInstance, uint32_t* count,
                                             VkPhysicalDevice* devices) {
  if (devices) {
    for (size_t i = 0; i < driver->devices.size(); ++i) {
      devices[i] = reinterpret_cast<VkPhysicalDevice>(&driver->devices[i]);
    }
  }
  *count = uint32_t(driver->devices.size());
  return VK_SUCCESS;
}

void VKAPI_CALL GetPhysicalDeviceProperties(
    VkPhysicalDevice physical_device, VkPhysicalDeviceProperties* properties) {
  *properties = {};
  properties->apiVersion = DeviceOf(physical_device).api_version;
  std::strcpy(properties->deviceName, DeviceOf(physical_device).name.c_str());
  properties->limits.maxStorageBufferRange = uint32_t(1) << 30;
}

void VKAPI_CALL GetPhysicalDeviceProperties2(
    VkPhysicalDevice physical_device, VkPhysicalDeviceProperties2* properties) {
  GetPhysicalDeviceProperties(physical_device, &properties->properties);
}

void VKAPI_CALL GetPhysicalDeviceFeatures(VkPhysicalDevice physical_device,
                                          VkPhysicalDeviceFeatures* features) {
  *features = {};
  features->independentBlend = DeviceOf(physical_device).independent_blend;
}

void VKAPI_CALL GetPhysicalDeviceFeatures2(
    VkPhysicalDevice physical_device, VkPhysicalDeviceFeatures2* features) {
  GetPhysicalDeviceFeatures(physical_device, &features->features);
}

void VKAPI_CALL GetPhysicalDeviceFormatProperties(
    VkPhysicalDevice, VkFormat, VkFormatProperties* properties) {
  *properties = {};
}

void VKAPI_CALL GetPhysicalDeviceMemoryProperties(
    VkPhysicalDevice, VkPhysicalDeviceMemoryProperties* properties) {
  *properties = {};
}

void VKAPI_CALL GetPhysicalDeviceQueueFamilyProperties(
    VkPhysicalDevice physical_device, uint32_t* count,
    VkQueueFamilyProperties* families) {
  if (families) {
    families[0] = {};
    families[0].queueFlags = DeviceOf(physical_device).queue_flags;
    families[0].queueCount = 1;
  }
  *count = 1;
}

VkResult VKAPI_CALL EnumerateDeviceExtensionProperties(
    VkPhysicalDevice physical_device, const char*, uint32_t* count,
    VkExtensionProperties* properties) {
  return Enumerate(DeviceOf(physical_device).extensions, count, properties);
}

VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice physical_device,
                                 const VkDeviceCreateInfo* info,
                                 const VkAllocationCallbacks*,
                                 VkDevice* device) {
  requested_device_extensions.assign(
      info->ppEnabledExtensionNames,
      info->ppEnabledExtensionNames + info->enabledExtensionCount);
  if (DeviceOf(physical_device).create_result == VK_SUCCESS) {
    ++live_objects;
    *device = reinterpret_cast<VkDevice>(physical_device);
  }
  return DeviceOf(physical_device).create_result;
}

void VKAPI_CALL DestroyDevice(VkDevice, const VkAllocationCallbacks*) {
  --live_objects;
}

void VKAPI_CALL GetDeviceQueue(VkDevice device, uint32_t, uint32_t,
                               VkQueue* queue) {
  *queue = reinterpret_cast<VkQueue>(device);
}

// Every function that the core only has to find.
VkResult VKAPI_CALL Unused() { return VK_SUCCESS; }

PFN_vkVoidFunction VKAPI_CALL GetProcAddr(VkInstance instance,
                                          const char* name) {
  static const std::map<std::string, PFN_vkVoidFunction> functions = {
#define FUNCTION(name) {"vk" #name, PFN_vkVoidFunction(name)}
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
#undef FUNCTION
      {"vkGetInstanceProcAddr", PFN_vkVoidFunction(GetProcAddr)},
      // The handle of a device or an instance makes no difference here.
      {"vkGetDeviceProcAddr", PFN_vkVoidFunction(GetProcAddr)},
  };
  if (name == driver->missing_function ||
      (!std::strcmp(name, "vkEnumerateInstanceVersion") &&
       driver->instance_version < VK_API_VERSION_1_1)) {
    return nullptr;
  }
  const auto found = functions.find(name);
  return found != functions.end() ? found->second
                                  : PFN_vkVoidFunction(Unused);
}

// The driver file, which the core looks for before loading it.
const std::string& DriverPath() {
  static const std::string path =
      (std::filesystem::temp_directory_path() / "v060_driver_probe_test.so")
          .generic_string();
  return path;
}

}  // namespace

// The loader of Android and adrenotools.

std::string g_native_lib_dir = "/data/app/lib";

void* TestDlopen(const char* name, int) {
  Driver* const opened =
      !std::strcmp(name, "libvulkan.so")
          ? &system_driver
          : (DriverPath() == name && custom_driver.opens_directly
                 ? &custom_driver
                 : nullptr);
  open_libraries += opened != nullptr;
  return opened;
}

void* TestDlsym(void* library, const char* name) {
  driver = static_cast<Driver*>(library);
  return reinterpret_cast<void*>(GetProcAddr(nullptr, name));
}

int TestDlclose(void*) {
  --open_libraries;
  return 0;
}

const char* TestDlerror() { return "cannot locate symbol"; }

void* adrenotools_open_libvulkan(int, int, const char*, const char* hook_dir,
                                 const char* driver_dir, const char* driver_name,
                                 const char*, void**) {
  CHECK(hook_dir == g_native_lib_dir + "/");
  CHECK(std::string(driver_dir) + driver_name == DriverPath());
  open_libraries += custom_driver.opens_with_adrenotools;
  return custom_driver.opens_with_adrenotools ? &custom_driver : nullptr;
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
bool ShouldLog(LogLevel, uint32_t) { return false; }
void AppendLogLine(LogLevel, char, std::string_view, uint32_t) {}
namespace internal {
std::pair<char*, size_t> GetThreadBuffer() {
  static char buffer[1024];
  return {buffer, sizeof(buffer)};
}
void AppendLogLine(LogLevel, char, size_t) {}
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

// Whether a game starts with the custom driver, rather than failing or going on
// with the driver of the system.
bool CoreStarts() {
  cvars::vulkan_lib_path = DriverPath();
  const auto provider = xe::ui::vulkan::VulkanProvider::Create(true, true);
  return provider &&
         provider->vulkan_instance()->custom_driver_path() == DriverPath();
}

// The reply for the custom driver, which has to agree with the core.
std::string Probe(const Driver& tested) {
  custom_driver = tested;
  system_driver = Driver();
  system_driver.devices[0].name = "Adreno (TM) 740";
  const std::string reply = xendroid::ProbeVulkanDriver(DriverPath());
  CHECK(reply.starts_with("OK|") || reply.starts_with("ERR|"));
  CHECK(!live_objects && !open_libraries);
  CHECK(reply.starts_with("OK|") == CoreStarts());
  CHECK(!live_objects && !open_libraries);
  return reply;
}

bool Refused(const Driver& tested) { return Probe(tested).starts_with("ERR|"); }

void TestAWorkingDriver() {
  CHECK(Probe(Driver()) == "OK|Turnip Adreno (TM) 740|1.3.296");
}

// The instance is asked for as a game asks for it.
void TestTheInstance() {
  Driver tested;
  custom_driver = tested;
  requested_extensions.clear();
  CHECK(xendroid::ProbeVulkanDriver(DriverPath()).starts_with("OK|"));
  CHECK(requested_version == VK_API_VERSION_1_3);
  CHECK(Contains(requested_extensions, "VK_KHR_surface"));
  CHECK(Contains(requested_extensions, "VK_KHR_android_surface"));
  CHECK(Contains(requested_device_extensions, "VK_KHR_swapchain"));

  // One that only has an instance of Vulkan 1.0.
  tested.create_result = [](uint32_t api_version) {
    return api_version > VK_API_VERSION_1_0 ? VK_ERROR_INCOMPATIBLE_DRIVER
                                            : VK_SUCCESS;
  };
  CHECK(Refused(tested));
  // And one that says so.
  tested.instance_version = VK_API_VERSION_1_0;
  CHECK(!Refused(tested));
  CHECK(requested_version == VK_API_VERSION_1_0);

  // One that has none of Vulkan 1.0.
  tested = Driver();
  tested.create_result = [](uint32_t api_version) {
    return api_version < VK_API_VERSION_1_1 ? VK_ERROR_INCOMPATIBLE_DRIVER
                                            : VK_SUCCESS;
  };
  CHECK(!Refused(tested));

  // No way to show anything.
  tested = Driver();
  tested.instance_extensions = {"VK_KHR_surface"};
  CHECK(Refused(tested));

  tested = Driver();
  tested.missing_function = "vkGetPhysicalDeviceSurfaceFormatsKHR";
  CHECK(Refused(tested));
}

// A driver that adrenotools can't load: a game goes on with the driver of the
// system, whether the file opens by itself or not.
void TestADriverThatOnlyOpensDirectly() {
  Driver tested;
  tested.opens_with_adrenotools = false;
  CHECK(Refused(tested));
  tested.opens_directly = false;
  CHECK(Refused(tested));
}

void TestTheDevice() {
  Driver tested;
  tested.devices.clear();
  CHECK(Refused(tested));

  tested = Driver();
  tested.devices[0].extensions.clear();
  CHECK(Refused(tested));

  tested = Driver();
  tested.devices[0].independent_blend = false;
  CHECK(Refused(tested));

  tested = Driver();
  tested.devices[0].queue_flags = VK_QUEUE_COMPUTE_BIT;
  CHECK(Refused(tested));

  tested = Driver();
  tested.devices[0].create_result = VK_ERROR_INITIALIZATION_FAILED;
  CHECK(Refused(tested));

  tested = Driver();
  tested.missing_function = "vkCreateSwapchainKHR";
  CHECK(Refused(tested));

  // The second one is good, and the core takes it.
  tested = Driver();
  tested.devices.insert(tested.devices.begin(), Device());
  tested.devices[0].name = "llvmpipe";
  tested.devices[0].create_result = VK_ERROR_INITIALIZATION_FAILED;
  CHECK(Probe(tested) == "OK|Turnip Adreno (TM) 740|1.3.296");
}

// The reply goes to Kotlin in a line with '|' between its fields.
void TestTheName() {
  Driver tested;
  tested.devices[0].name = "A|B\nC";
  tested.devices[0].api_version = VK_MAKE_API_VERSION(0, 1, 4, 335);
  CHECK(Probe(tested) == "OK|A B C|1.4.335");
}

// What the app shows about the driver in use, from the tier of the device.
void TestTheTier() {
  const auto minimal = [](uint32_t api_version, bool force_api_1_1) {
    custom_driver = Driver();
    custom_driver.instance_version = api_version;
    custom_driver.devices[0].api_version = api_version;
    cvars::vulkan_lib_path = DriverPath();
    cvars::vulkan_force_api_1_1 = force_api_1_1;
    const auto provider = xe::ui::vulkan::VulkanProvider::Create(true, true);
    cvars::vulkan_force_api_1_1 = false;
    CHECK(provider);
    return xe::ui::vulkan::DriverIdentityWithTier(
               "gpu=x", provider->vulkan_device()->capability_tier()) ==
           "gpu=x;minimal=true";
  };
  CHECK(minimal(VK_MAKE_API_VERSION(0, 1, 1, 128), false));
  CHECK(!minimal(VK_MAKE_API_VERSION(0, 1, 2, 198), false));
  CHECK(!minimal(VK_MAKE_API_VERSION(0, 1, 3, 296), false));
  CHECK(minimal(VK_MAKE_API_VERSION(0, 1, 3, 296), true));
}

}  // namespace

int main() {
  { std::ofstream file(DriverPath(), std::ios::binary); }
  TestAWorkingDriver();
  TestTheInstance();
  TestADriverThatOnlyOpensDirectly();
  TestTheDevice();
  TestTheName();
  TestTheTier();
  std::error_code error;
  std::filesystem::remove(DriverPath(), error);
  std::printf("v060_driver_probe_test: PASS\n");
  return 0;
}
