// Opening a library by its descriptor, for the suites that build the Android code
// of the core: with XENDROID_NDK they are static, and the static libdl of the NDK
// has no android_dlopen_ext. It opens what dlopen opens (dlfcn.h).
#pragma once

#include <cstdint>

#include <dlfcn.h>

#define ANDROID_DLEXT_USE_LIBRARY_FD 0x10

struct android_dlextinfo {
  uint64_t flags;
  int library_fd;
};

inline void* android_dlopen_ext(const char* name, int flags,
                                const android_dlextinfo*) {
  return dlopen(name, flags);
}
