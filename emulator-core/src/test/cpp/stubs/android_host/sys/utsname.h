// The kernel version of the suites that build the Android code of the core on a
// PC: each test may change it. MinGW has no sys/utsname.h.
#pragma once

#include <cstdio>

struct utsname {
  char release[65];
};

inline const char* test_kernel_release = "6.1.99-android14-11-g0a1b2c3d";

inline int uname(utsname* kernel) {
  std::snprintf(kernel->release, sizeof(kernel->release), "%s",
                test_kernel_release);
  return 0;
}
