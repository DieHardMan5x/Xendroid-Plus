// SPDX-License-Identifier: BSD-3-Clause
// Native C++20 unit tests for Xendroid+ 0.6.0 PM4 Type-2 / Zero NOP skipper
// (emulator-core/src/main/cpp/xenia/src/xenia/gpu/pm4_nop_skipper.h).

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "xenia/gpu/pm4_nop_skipper.h"

namespace {

#define V060_PM4_CHECK(cond)                                            \
  do {                                                                  \
    if (!(cond)) {                                                      \
      std::fprintf(stderr,                                              \
                   "v060_pm4_nop_skipper_test failed (%s:%d): %s\n",    \
                   __FILE__, __LINE__, #cond);                          \
      std::abort();                                                     \
    }                                                                   \
  } while (false)

// Encodes a big-endian Xbox 360 PM4 word into host-memory layout (the exact
// bytes sitting in guest ringbuffer/IB memory before ReadAndSwap).
uint32_t ToGuestBeWord(uint32_t word_be) {
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && \
    (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
  return word_be;
#else
  return ((word_be & 0x000000FFu) << 24) | ((word_be & 0x0000FF00u) << 8) |
         ((word_be & 0x00FF0000u) >> 8) | ((word_be & 0xFF000000u) >> 24);
#endif
}

void TestWordClassification() {
  // Type-2 NOPs (top 2 bits == 0b10 in big-endian): skipped.
  V060_PM4_CHECK(xe::gpu::IsType2OrZeroNopRawWord(ToGuestBeWord(0x80000000u)));
  V060_PM4_CHECK(xe::gpu::IsType2OrZeroNopRawWord(ToGuestBeWord(0x80000001u)));
  V060_PM4_CHECK(xe::gpu::IsType2OrZeroNopRawWord(ToGuestBeWord(0x9A5A1234u)));
  V060_PM4_CHECK(xe::gpu::IsType2OrZeroNopRawWord(ToGuestBeWord(0xBFFFFFFFu)));
  // Zero filler: skipped.
  V060_PM4_CHECK(xe::gpu::IsType2OrZeroNopRawWord(ToGuestBeWord(0x00000000u)));

  // Type-0 non-zero: MUST NOT skip.
  V060_PM4_CHECK(!xe::gpu::IsType2OrZeroNopRawWord(ToGuestBeWord(0x00000001u)));
  V060_PM4_CHECK(!xe::gpu::IsType2OrZeroNopRawWord(ToGuestBeWord(0x00010000u)));
  V060_PM4_CHECK(!xe::gpu::IsType2OrZeroNopRawWord(ToGuestBeWord(0x3FFFFFFFu)));
  // Type-1: MUST NOT skip.
  V060_PM4_CHECK(!xe::gpu::IsType2OrZeroNopRawWord(ToGuestBeWord(0x40000000u)));
  V060_PM4_CHECK(!xe::gpu::IsType2OrZeroNopRawWord(ToGuestBeWord(0x7FFFFFFFu)));
  // Type-3: MUST NOT skip.
  V060_PM4_CHECK(!xe::gpu::IsType2OrZeroNopRawWord(ToGuestBeWord(0xC0001000u)));
  V060_PM4_CHECK(!xe::gpu::IsType2OrZeroNopRawWord(ToGuestBeWord(0xFFFFFFFFu)));
  // Sentinel bad/uninitialized packets: MUST NOT skip.
  V060_PM4_CHECK(!xe::gpu::IsType2OrZeroNopRawWord(ToGuestBeWord(0x0BADF00Du)));
  V060_PM4_CHECK(!xe::gpu::IsType2OrZeroNopRawWord(ToGuestBeWord(0xCDCDCDCDu)));
}

void TestContiguousRunsAndBoundaries() {
  V060_PM4_CHECK(xe::gpu::CountContiguousType2OrZeroNops(nullptr, 16) == 0);
  const uint32_t single_nop = ToGuestBeWord(0x80000000u);
  V060_PM4_CHECK(xe::gpu::CountContiguousType2OrZeroNops(&single_nop, 0) == 0);

  // Sweep lengths covering every SIMD 4-word multiple and tail remainder 0..3.
  const uint32_t stoppers[] = {
      0x00010000u,  // Type-0
      0x40000001u,  // Type-1
      0xC0001000u,  // Type-3
      0x0BADF00Du,  // Bad packet
      0xCDCDCDCDu,  // Uninitialized memory sentinel
  };

  for (uint32_t stopper_be : stoppers) {
    for (size_t run_len :
         {size_t(0), size_t(1), size_t(2), size_t(3), size_t(4), size_t(5),
          size_t(6), size_t(7), size_t(8), size_t(15), size_t(16), size_t(17),
          size_t(63), size_t(64), size_t(65), size_t(259)}) {
      std::vector<uint32_t> stream;
      stream.reserve(run_len + 8);
      for (size_t i = 0; i < run_len; ++i) {
        const uint32_t w = (i % 3 == 0)
                               ? 0x00000000u
                               : (0x80000000u | static_cast<uint32_t>(i * 131));
        stream.push_back(ToGuestBeWord(w));
      }
      stream.push_back(ToGuestBeWord(stopper_be));
      // Add more NOPs after stopper to ensure we stop at the first non-NOP.
      stream.push_back(ToGuestBeWord(0x80000000u));
      stream.push_back(ToGuestBeWord(0x00000000u));

      const size_t got =
          xe::gpu::CountContiguousType2OrZeroNops(stream.data(), stream.size());
      const size_t ref = xe::gpu::CountContiguousType2OrZeroNopsScalar(
          stream.data(), stream.size());
      V060_PM4_CHECK(got == run_len);
      V060_PM4_CHECK(ref == run_len);

      // Also test exact max_words clamping before the stopper.
      if (run_len > 0) {
        const size_t clamped =
            xe::gpu::CountContiguousType2OrZeroNops(stream.data(), run_len);
        V060_PM4_CHECK(clamped == run_len);
        if (run_len > 1) {
          V060_PM4_CHECK(xe::gpu::CountContiguousType2OrZeroNops(
                             stream.data(), run_len - 1) == run_len - 1);
        }
      }
    }
  }
}

void TestRingWrapAndBypassPlanning() {
  std::vector<uint32_t> ring(32, ToGuestBeWord(0x80000000u));
  ring[20] = ToGuestBeWord(0xC0001000u);  // Type-3 at word 20

  // Bounded by physical ringbuffer wrap (only 12 bytes = 3 words before wrap).
  const auto wrap_decision = xe::gpu::PlanType2OrZeroNopSkip(
      ring.data(), /*readable_bytes=*/128, /*linear_bytes_to_wrap=*/12,
      /*cvar_enabled=*/true, /*trace_writer_open=*/false,
      /*disasm_enabled=*/false);
  V060_PM4_CHECK(!wrap_decision.bypassed);
  V060_PM4_CHECK(wrap_decision.words_to_skip == 3);

  // Bounded by odd readable_bytes (14 bytes = 3 whole words).
  V060_PM4_CHECK(xe::gpu::ComputeLinearReadableWords(14, 1024) == 3);

  // Bounded by Type-3 packet at word 20 when both limits exceed 20 words.
  const auto full_decision = xe::gpu::PlanType2OrZeroNopSkip(
      ring.data(), /*readable_bytes=*/128, /*linear_bytes_to_wrap=*/128,
      /*cvar_enabled=*/true, /*trace_writer_open=*/false,
      /*disasm_enabled=*/false);
  V060_PM4_CHECK(!full_decision.bypassed);
  V060_PM4_CHECK(full_decision.words_to_skip == 20);

  // Bypass when cvar disabled, GPU trace open, or PM4 disasm active.
  const auto cvar_off = xe::gpu::PlanType2OrZeroNopSkip(
      ring.data(), 128, 128, false, false, false);
  V060_PM4_CHECK(cvar_off.bypassed && cvar_off.words_to_skip == 0);

  const auto trace_open = xe::gpu::PlanType2OrZeroNopSkip(
      ring.data(), 128, 128, true, true, false);
  V060_PM4_CHECK(trace_open.bypassed && trace_open.words_to_skip == 0);

  const auto disasm_on = xe::gpu::PlanType2OrZeroNopSkip(
      ring.data(), 128, 128, true, false, true);
  V060_PM4_CHECK(disasm_on.bypassed && disasm_on.words_to_skip == 0);

  // Synthetic recent_packets_ encoding and stats counter.
  const uint32_t syn = xe::gpu::EncodeSyntheticSkippedNopPacket(20);
  V060_PM4_CHECK((syn >> 30) == 2u);
  V060_PM4_CHECK((syn & 0x3FFFFFFFu) == 20u);

  xe::gpu::Pm4NopSkipStats stats;
  stats.RecordSkip(0);
  V060_PM4_CHECK(stats.skipped_runs == 0 && stats.skipped_words == 0);
  stats.RecordSkip(20);
  stats.RecordSkip(5);
  V060_PM4_CHECK(stats.skipped_runs == 2 && stats.skipped_words == 25);
}

}  // namespace

int main() {
  TestWordClassification();
  TestContiguousRunsAndBoundaries();
  TestRingWrapAndBypassPlanning();
  std::printf("v060_pm4_nop_skipper_test: PASS\n");
  return 0;
}
