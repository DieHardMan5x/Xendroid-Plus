// D24_UNORM_S8_UINT as the host format of kD24S8: how the probe finds out how to
// write any 24-bit depth exactly in the ownership transfers.

#include "xenia/gpu/vulkan/d24s8_precision_probe.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

using namespace xe::gpu::vulkan;

#define CHECK(condition)                                               \
  do {                                                                 \
    if (!(condition)) {                                                \
      std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      std::exit(1);                                                    \
    }                                                                  \
  } while (0)

// Rounds to the nearest, with the scaled depth first rounded up to
// `fractional_bits` bits. The Adreno 8xx has 4 of them. The exact conversion is
// the limit.
uint32_t ConvertRoundedUp(float depth, uint32_t fractional_bits) {
  const uint64_t one = uint64_t(1) << fractional_bits;
  const double scaled = double(depth) * (double(0xFFFFFF) * double(one));
  uint64_t fixed = uint64_t(scaled);
  fixed += uint64_t(double(fixed) < scaled);
  return uint32_t((fixed + (one >> 1)) >> fractional_bits);
}

uint32_t ConvertExactly(float depth) {
  return uint32_t(double(depth) * double(0xFFFFFF) + 0.5);
}

// What the probe reads back from a device.
template <typename Converter>
std::vector<uint32_t> Probe(const Converter& converter) {
  std::vector<uint32_t> words(2 * kUnorm24FragmentDepthSampleCount);
  for (size_t i = 0; i < words.size(); ++i) {
    // The upper 8 bits of the depth aspect are undefined.
    words[i] = converter(GetUnorm24FragmentDepth(
                   GetUnorm24FragmentDepthSample(i >> 1),
                   (i & 1) ? 0u : UINT32_MAX)) |
               uint32_t(i * 0x3Bu) << 24;
  }
  return words;
}

template <typename Converter>
uint32_t FindStart(const Converter& converter) {
  const std::vector<uint32_t> words = Probe(converter);
  return FindUnorm24RoundUpStart(words.data(), words.size());
}

template <typename Converter>
uint32_t CountInexact(const Converter& converter, uint32_t round_up_start,
                      uint32_t step = 1) {
  uint32_t inexact = 0;
  for (uint32_t n24 = 0; n24 <= 0xFFFFFFu; n24 += step) {
    inexact +=
        converter(GetUnorm24FragmentDepth(n24, round_up_start)) != n24;
  }
  return inexact;
}

void TestAdreno8xx() {
  const auto adreno = [](float depth) {
    return ConvertRoundedUp(depth, 4);
  };
  // Counted on Adreno 825 with the start for the exact conversion.
  CHECK(CountInexact(adreno, kUnorm24ExactRoundUpStart) == 1048575u);
  CHECK(adreno(GetUnorm24FragmentDepth(0x800000u, kUnorm24ExactRoundUpStart)) ==
        0x800001u);
  CHECK(adreno(GetUnorm24FragmentDepth(0x8FFFFEu, kUnorm24ExactRoundUpStart)) ==
        0x8FFFFFu);
  CHECK(FindStart(adreno) == 0x900000u);
  CHECK(CountInexact(adreno, 0x900000u) == 0u);
}

void TestExactConversion() {
  CHECK(FindStart(ConvertExactly) == kUnorm24ExactRoundUpStart);
  CHECK(CountInexact(ConvertExactly, kUnorm24ExactRoundUpStart) == 0u);
}

void TestEveryFractionalBitCount() {
  for (uint32_t bits = kUnorm24MinFractionalBits;
       bits <= kUnorm24MaxFractionalBits; ++bits) {
    const auto converter = [bits](float depth) {
      return ConvertRoundedUp(depth, bits);
    };
    const uint32_t start = FindStart(converter);
    CHECK(start != 0u);
    CHECK(CountInexact(converter, start, 5) == 0u);
    for (int64_t n24 = int64_t(start) - 0x1000; n24 < int64_t(start) + 0x1000;
         ++n24) {
      if (n24 >= 0 && n24 <= 0xFFFFFF) {
        CHECK(converter(GetUnorm24FragmentDepth(uint32_t(n24), start)) ==
              uint32_t(n24));
      }
    }
  }
}

void TestInexactFormats() {
  CHECK(FindStart([](float depth) {
          return uint32_t(double(depth) * 65535.0 + 0.5) << 8;
        }) == 0u);
  CHECK(FindStart([](float depth) {
          return uint32_t(double(depth) * double(0x7FFFFF) + 0.5) << 1;
        }) == 0u);
  // Truncating conversion.
  CHECK(FindStart([](float depth) {
          return uint32_t(double(depth) * double(0xFFFFFF));
        }) == 0u);
  std::vector<uint32_t> words = Probe(ConvertExactly);
  CHECK(FindUnorm24RoundUpStart(nullptr, words.size()) == 0u);
  CHECK(FindUnorm24RoundUpStart(words.data(), words.size() - 1) == 0u);
  // A single wrong value among those that the start selects.
  words[2 * (kUnorm24FragmentDepthSampleCount - 1) + 1] ^= 1u;
  CHECK(FindUnorm24RoundUpStart(words.data(), words.size()) == 0u);
}

}  // namespace

int main() {
  TestAdreno8xx();
  TestExactConversion();
  TestEveryFractionalBitCount();
  TestInexactFormats();
  std::printf("d24s8_precision_probe_test: PASS\n");
  return 0;
}
