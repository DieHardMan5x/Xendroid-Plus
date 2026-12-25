// SPDX-License-Identifier: WTFPL
//
// A libhardware.so for Mesa drivers opened without the system's Vulkan loader
// (vulkan_mali_direct_icd). They have it in DT_NEEDED, and apps can't open the
// one of the system. Without a gralloc module, they read the buffer handles by
// themselves, as linear images.
// Derived from xe_vk_hwstub.cpp of aX360e (github.com/aenu1/ax360e, commit
// 4507af406, WTFPL).
//
// The file is libvk_hwstub.so and only its soname is libhardware.so: with that
// file name, the system's loader and Turnip would find it in the app's library
// folder in place of the real one.

struct hw_module_t;

__attribute__((visibility("default"))) int hw_get_module(
    const char* id, const struct hw_module_t** module) {
  (void)id;
  (void)module;
  return -1;
}

__attribute__((visibility("default"))) int hw_get_module_by_class(
    const char* class_id, const char* instance,
    const struct hw_module_t** module) {
  (void)class_id;
  (void)instance;
  (void)module;
  return -1;
}
