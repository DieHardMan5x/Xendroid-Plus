/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_PM4_NOP_SKIPPER_H_
#define XENIA_GPU_PM4_NOP_SKIPPER_H_

#include <cstddef>
#include <cstdint>

#if defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace xe {
namespace gpu {

// Raw 32-bit word predicate for Xbox 360 PM4 command streams stored in
// big-endian guest memory.
//
// In big-endian layout, a PM4 Type-2 NOP satisfies (word_be >> 30) == 2, i.e.,
// byte 0 has bits [7:6] == 0b10 ((b0 & 0xC0) == 0x80). On a little-endian host
// byte 0 occupies bits [7:0] of the loaded uint32_t, so we can classify words
// directly without byte-swapping. Zero filler words (0x00000000) are identical
// in both endiannesses and also treated as 1-word no-ops.
//
// Type-0 (0b00, non-zero), Type-1 (0b01), Type-3 (0b11), 0x0BADF00D, and
// 0xCDCDCDCD all return false so normal CP execution, bad-packet logging, and
// uninitialized-memory diagnostics remain intact.
inline constexpr bool IsType2OrZeroNopRawWord(uint32_t raw_word) noexcept {
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && \
    (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
  return raw_word == 0u || (raw_word & 0xC0000000u) == 0x80000000u;
#else
  return raw_word == 0u || (raw_word & 0x000000C0u) == 0x00000080u;
#endif
}

// Portable C++20 scalar implementation scanning linearly up to max_words.
inline size_t CountContiguousType2OrZeroNopsScalar(const uint32_t* ptr,
                                                   size_t max_words) noexcept {
  if (!ptr || max_words == 0) {
    return 0;
  }
  size_t i = 0;
  while (i < max_words && IsType2OrZeroNopRawWord(ptr[i])) {
    ++i;
  }
  return i;
}

// Scans linearly from ptr up to max_words (caller bounds to ringbuffer wrap /
// IB end) and returns the number of contiguous PM4 Type-2 NOP or 0x00000000
// words. Uses 128-bit ARM NEON loads (4 words / 16 B per step) on ARM64/NEON
// hosts with an exact scalar tail for the remaining 0..3 words.
inline size_t CountContiguousType2OrZeroNops(const uint32_t* ptr,
                                             size_t max_words) noexcept {
  if (!ptr || max_words == 0) {
    return 0;
  }
  size_t i = 0;
#if (defined(__ARM_NEON) || defined(__aarch64__)) && \
    (!defined(__BYTE_ORDER__) || !defined(__ORDER_BIG_ENDIAN__) || \
     (__BYTE_ORDER__ != __ORDER_BIG_ENDIAN__))
  const uint32x4_t kTypeMask = vdupq_n_u32(0x000000C0u);
  const uint32x4_t kType2Val = vdupq_n_u32(0x00000080u);
  const uint32x4_t kZeroVal = vdupq_n_u32(0u);
  while (i + 4 <= max_words) {
    const uint32x4_t words = vld1q_u32(ptr + i);
    const uint32x4_t is_type2 = vceqq_u32(vandq_u32(words, kTypeMask), kType2Val);
    const uint32x4_t is_zero = vceqq_u32(words, kZeroVal);
    const uint32x4_t is_nop = vorrq_u32(is_type2, is_zero);
#if defined(__aarch64__)
    if (vminvq_u32(is_nop) != 0xFFFFFFFFu) {
      break;
    }
#else
    const uint32x2_t folded =
        vand_u32(vget_low_u32(is_nop), vget_high_u32(is_nop));
    if ((vget_lane_u32(folded, 0) & vget_lane_u32(folded, 1)) != 0xFFFFFFFFu) {
      break;
    }
#endif
    i += 4;
  }
#endif
  while (i < max_words && IsType2OrZeroNopRawWord(ptr[i])) {
    ++i;
  }
  return i;
}

// Bounds the linear word window to the smaller of readable command bytes and
// contiguous bytes before physical ringbuffer wraparound.
inline constexpr size_t ComputeLinearReadableWords(
    size_t readable_bytes, size_t linear_bytes_to_wrap) noexcept {
  const size_t bounded = readable_bytes < linear_bytes_to_wrap
                             ? readable_bytes
                             : linear_bytes_to_wrap;
  return bounded / sizeof(uint32_t);
}

struct Pm4NopSkipDecision {
  size_t words_to_skip = 0;
  bool bypassed = false;
};

// Plans a single contiguous Type-2 / zero NOP batch skip without crossing the
// ringbuffer wrap or IB boundary. Automatically bypasses whenever disabled by
// cvar, GPU trace capture is open, or PM4 disassembly logging is active.
inline Pm4NopSkipDecision PlanType2OrZeroNopSkip(
    const uint32_t* linear_ptr, size_t readable_bytes,
    size_t linear_bytes_to_wrap, bool cvar_enabled, bool trace_writer_open,
    bool disasm_enabled) noexcept {
  if (!cvar_enabled || trace_writer_open || disasm_enabled || !linear_ptr) {
    return Pm4NopSkipDecision{0, true};
  }
  const size_t max_words =
      ComputeLinearReadableWords(readable_bytes, linear_bytes_to_wrap);
  if (max_words == 0) {
    return Pm4NopSkipDecision{0, false};
  }
  return Pm4NopSkipDecision{CountContiguousType2OrZeroNops(linear_ptr, max_words),
                            false};
}

// Encodes a synthetic Type-2 packet word recording the skipped run length in
// the low 30 bits for a single recent_packets_ diagnostic slot (preserving
// crash-dump visibility without flooding the 16-slot ring with NOPs).
inline constexpr uint32_t EncodeSyntheticSkippedNopPacket(
    size_t skipped_words) noexcept {
  const uint32_t clamped =
      skipped_words > 0x3FFFFFFFu ? 0x3FFFFFFFu
                                  : static_cast<uint32_t>(skipped_words);
  return 0x80000000u | clamped;
}

struct Pm4NopSkipStats {
  uint64_t skipped_runs = 0;
  uint64_t skipped_words = 0;

  void RecordSkip(size_t words) noexcept {
    if (words > 0) {
      ++skipped_runs;
      skipped_words += words;
    }
  }
};

}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_PM4_NOP_SKIPPER_H_
