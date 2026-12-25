// SPDX-License-Identifier: WTFPL
//
// Opens a Mesa Vulkan driver directly, without the loader of the system.
// Derived from xe_vk_mesa_icd.cpp of aX360e (github.com/aenu1/ax360e, commit
// 4507af406, WTFPL). Changed here: only what the driver declares in DT_NEEDED is
// loaded, no file is written next to the driver, and the ICD interface version
// is negotiated.

#include "xenia/ui/vulkan/vulkan_mesa_icd_android.h"

#if XE_PLATFORM_ANDROID || XE_PLATFORM_xendroid

#include <dlfcn.h>
#include <sys/stat.h>
#include <sys/utsname.h>

#include <filesystem>
#include <fstream>
#include <system_error>

#if defined(__ANDROID__)
#include <android/dlext.h>
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include "xenia/base/logging.h"

namespace xe {
namespace ui {
namespace vulkan {
namespace {

// The highest version of the interface known here (vk_icd.h).
constexpr uint32_t kLoaderInterfaceVersion = 7;

typedef VkResult(VKAPI_PTR* PFN_NegotiateInterfaceVersion)(uint32_t* version);

// Loaded libraries are found by their soname, so what is opened here serves the
// DT_NEEDED of the driver. Kept open: the driver stays mapped as well.
bool OpenDependency(const std::string& path) {
  if (dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL)) {
    XELOGI("Mesa ICD: opened {}", path);
    return true;
  }
  XELOGW("Mesa ICD: can't open {}: {}", path, dlerror());
  return false;
}

// The C++ library of the platform, which apps can't open by its path. A copy in
// memory may be opened (adrenotools does this with libvulkan.so).
void OpenPlatformCxxLibrary() {
#if defined(__ANDROID__)
  if (dlopen("libc++.so", RTLD_NOW | RTLD_NOLOAD)) {
    return;
  }
  const int source = open("/system/lib64/libc++.so", O_RDONLY | O_CLOEXEC);
  // memfd_create has a function only since API 30. 1 is MFD_CLOEXEC.
  const int copy =
      source >= 0 ? int(syscall(__NR_memfd_create, "libc++.so", 1u)) : -1;
  bool copied = copy >= 0;
  char buffer[16384];
  while (copied) {
    const ssize_t size = read(source, buffer, sizeof(buffer));
    if (size <= 0) {
      copied = size == 0;
      break;
    }
    copied = write(copy, buffer, size_t(size)) == size;
  }
  if (copied) {
    android_dlextinfo info = {};
    info.flags = ANDROID_DLEXT_USE_LIBRARY_FD;
    info.library_fd = copy;
    copied = android_dlopen_ext("libc++.so", RTLD_NOW | RTLD_LOCAL, &info) !=
             nullptr;
  }
  if (!copied) {
    const char* const error = dlerror();
    XELOGW("Mesa ICD: can't open the platform's libc++.so: {}",
           error ? error : "it can't be copied");
  }
  // The mapping doesn't need the descriptors.
  if (copy >= 0) {
    close(copy);
  }
  if (source >= 0) {
    close(source);
  }
#endif
}

void OpenDependencies(const std::string& driver_dir,
                      const DriverFileFacts& facts,
                      const std::string& native_lib_dir) {
  // The stub has the soname libhardware.so, and needs libc++_shared.so itself.
  if (facts.Needs("libhardware.so") || facts.Needs("libc++_shared.so")) {
    OpenDependency(native_lib_dir + "/libvk_hwstub.so");
  }
  if (facts.Needs("libc++.so")) {
    OpenPlatformCxxLibrary();
  }
  // Those that come in the driver's package.
  for (const std::string& name : facts.needed) {
    std::error_code error;
    if (!name.empty() && name.find('/') == std::string::npos &&
        name != "libhardware.so" && name != "libc++.so" &&
        name != "libc++_shared.so" &&
        std::filesystem::is_regular_file(driver_dir + name, error)) {
      OpenDependency(driver_dir + name);
    }
  }
}

}  // namespace

DriverFileFacts ReadDriverFile(const std::string& driver_path) {
  std::ifstream stream(driver_path, std::ios::binary | std::ios::ate);
  const std::streamoff size = stream ? std::streamoff(stream.tellg()) : -1;
  // Drivers have some tens of megabytes.
  if (size <= 0 || size > std::streamoff(256) << 20) {
    return {};
  }
  std::string file(size_t(size), '\0');
  stream.seekg(0);
  if (!stream.read(file.data(), size)) {
    return {};
  }
  return ReadDriverFileFacts(
      std::string_view(driver_path).substr(driver_path.find_last_of('/') + 1),
      file);
}

bool HasDirectIcdApproval(const std::string& driver_path) {
  std::ifstream stream(driver_path + std::string(kDirectIcdApprovalSuffix),
                       std::ios::binary);
  // Longer than any approval, so what doesn't fit isn't one.
  char text[512];
  stream.read(text, sizeof(text));
  const size_t length = size_t(stream.gcount());
  struct stat library = {};
  struct utsname kernel = {};
  return length && !stat(driver_path.c_str(), &library) && !uname(&kernel) &&
         IsDirectIcdApproved(std::string_view(text, length),
                             uint64_t(library.st_size),
                             int64_t(library.st_mtime), kernel.release);
}

MesaIcd OpenMesaIcd(const std::string& driver_path,
                    const DriverFileFacts& facts,
                    const std::string& native_lib_dir) {
  MesaIcd icd;
  OpenDependencies(driver_path.substr(0, driver_path.find_last_of('/') + 1),
                   facts, native_lib_dir);

  // Never unmapped once its code has run: Mesa leaves thread-local destructors
  // behind, which would run after a dlclose.
  void* const library =
      dlopen(driver_path.c_str(), RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
  if (!library) {
    const char* const error = dlerror();
    icd.error = error ? error : "dlopen failed";
    return icd;
  }

  const auto refuse = [&icd, library](std::string error) {
    icd.error = std::move(error);
    dlclose(library);
  };

  const auto get_instance_proc_addr = PFN_vkGetInstanceProcAddr(
      dlsym(library, "vk_icdGetInstanceProcAddr"));
  if (!get_instance_proc_addr) {
    refuse("it doesn't export vk_icdGetInstanceProcAddr");
    return icd;
  }

  // Drivers without the negotiation have the version 1.
  uint32_t version = 1;
  if (const auto negotiate = PFN_NegotiateInterfaceVersion(
          dlsym(library, "vk_icdNegotiateLoaderICDInterfaceVersion"))) {
    version = kLoaderInterfaceVersion;
    const VkResult result = negotiate(&version);
    if (result != VK_SUCCESS || !version || version > kLoaderInterfaceVersion) {
      refuse(fmt::format("it refused the ICD interface version {} ({}, {})",
                         kLoaderInterfaceVersion, int32_t(result), version));
      return icd;
    }
  }

  icd.library = library;
  icd.get_instance_proc_addr = get_instance_proc_addr;
  icd.interface_version = version;
  return icd;
}

}  // namespace vulkan
}  // namespace ui
}  // namespace xe

#endif  // XE_PLATFORM_ANDROID || XE_PLATFORM_xendroid
