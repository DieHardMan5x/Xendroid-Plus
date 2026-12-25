// Standalone glue for the Android ARM64 JIT test executable (xenia-cpu-tests).
// Supplies app-layer symbols normally provided by xendroid_emu.cpp and emulator_xendroid.cpp.
#include <jni.h>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include "xenia/base/cvar.h"
#include "xenia/base/system.h"
#include "xenia/ui/file_picker.h"

JavaVM* g_jvm;
jobject g_context;
std::string g_native_lib_dir;

DEFINE_string(apu, "nop", "", "APU");
DEFINE_string(gpu, "null", "", "GPU");
DEFINE_path(storage_root, "", "", "Storage");
DEFINE_bool(mount_scratch, false, "", "Storage");
DEFINE_bool(mount_cache, false, "", "Storage");
DEFINE_bool(mount_memory_unit, false, "", "Storage");
DEFINE_uint32(cache_partition_max_mb, 4096, "", "Storage");
DEFINE_bool(apu_aaudio_log_stats, false, "", "APU");

namespace xe {
void ShowSimpleMessageBox(SimpleMessageBoxType, std::string_view m) {
  fprintf(stderr, "MESSAGE: %.*s\n", int(m.size()), m.data());
}
bool SetProcessPriorityClass(const uint32_t) { return true; }
namespace ui {
std::unique_ptr<FilePicker> FilePicker::Create() { return nullptr; }
}  // namespace ui
}  // namespace xe

extern "C" void* adrenotools_open_libvulkan(int, int, const char*, const char*,
                                            const char*, const char*,
                                            const char*, void**) {
  return nullptr;
}
// No test opens a Vulkan device.
extern "C" int adrenotools_get_bcn_type(uint32_t, uint32_t, uint32_t) {
  return 0;
}
extern "C" bool adrenotools_patch_bcn(void*) { return false; }
extern "C" bool adrenotools_set_turbo(bool) { return false; }
extern "C" void adrenotools_set_context_priority(uint32_t) {}
extern "C" uint32_t adrenotools_context_priority_raised() { return 0; }
