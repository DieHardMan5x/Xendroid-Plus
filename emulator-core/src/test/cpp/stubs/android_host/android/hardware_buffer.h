// What the core uses of the NDK's header, for the suites that build its Android
// code on a PC.
#pragma once

#include <cstdint>

enum {
  AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM = 1,
};
enum : uint64_t {
  AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY = 1ull << 11,
};

struct AHardwareBuffer;
struct AHardwareBuffer_Desc {
  uint32_t width;
  uint32_t height;
  uint32_t layers;
  uint32_t format;
  uint64_t usage;
  uint32_t stride;
  uint32_t rfu0;
  uint64_t rfu1;
};
