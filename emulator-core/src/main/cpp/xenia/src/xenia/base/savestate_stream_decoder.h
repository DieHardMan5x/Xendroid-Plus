/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_SAVESTATE_STREAM_DECODER_H_
#define XENIA_BASE_SAVESTATE_STREAM_DECODER_H_

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>

#if defined(XE_SAVESTATE_ENABLE_ZSTD) && XE_SAVESTATE_ENABLE_ZSTD
#if __has_include("zstd.h")
#include "zstd.h"
#elif __has_include("zstd/lib/zstd.h")
#include "zstd/lib/zstd.h"
#else
#error "XE_SAVESTATE_ENABLE_ZSTD enabled but zstd.h not found"
#endif
#endif

namespace xe {

inline constexpr size_t kSaveStateStreamChunkBytes = 1u << 20;  // 1 MiB
inline constexpr uint64_t kSaveStateMaxDecompressedBytes =
    1024ull * 1024ull * 1024ull;  // 1 GiB safety cap

// Little-endian representation of MakeXsavFourCC('X','S','A','V') = 0x58534156
// stored as uint32_t in XsavEnvelopeHeader::magic.
inline constexpr uint32_t kSaveStateXsavMagicLe = 0x58534156u;
// RFC 8878 Zstandard frame magic number (bytes: 28 B5 2F FD).
inline constexpr uint32_t kSaveStateZstdMagicLe = 0xFD2FB528u;

enum class SaveStateEncoding : uint8_t {
  kUnknown = 0,
  kRawXsav = 1,
  kZstdCompressed = 2,
};

enum class StreamDecodeStatus : uint8_t {
  kOk = 0,
  kInvalidInput = 1,
  kTruncatedStream = 2,
  kCorruptStream = 3,
  kOutputTooLarge = 4,
  kSinkError = 5,
};

inline const char* StreamDecodeStatusName(StreamDecodeStatus status) noexcept {
  switch (status) {
    case StreamDecodeStatus::kOk:
      return "ok";
    case StreamDecodeStatus::kInvalidInput:
      return "invalid_input";
    case StreamDecodeStatus::kTruncatedStream:
      return "truncated_stream";
    case StreamDecodeStatus::kCorruptStream:
      return "corrupt_stream";
    case StreamDecodeStatus::kOutputTooLarge:
      return "output_too_large";
    case StreamDecodeStatus::kSinkError:
      return "sink_error";
  }
  return "unknown";
}

inline SaveStateEncoding DetectSaveStateEncoding(const uint8_t* header,
                                                 size_t size) noexcept {
  if (!header || size < sizeof(uint32_t)) {
    return SaveStateEncoding::kUnknown;
  }
  uint32_t magic = 0;
  std::memcpy(&magic, header, sizeof(magic));
  if (magic == kSaveStateXsavMagicLe) {
    return SaveStateEncoding::kRawXsav;
  }
  if (magic == kSaveStateZstdMagicLe) {
    return SaveStateEncoding::kZstdCompressed;
  }
  return SaveStateEncoding::kUnknown;
}

struct StreamDecompressStepResult {
  size_t in_consumed = 0;
  size_t out_written = 0;
  bool frame_finished = false;
  bool corrupt = false;
};

// Abstract streaming codec interface so pure-logic host tests can exercise
// 1 MiB chunk boundaries, truncation, and corruption without requiring libzstd,
// while production Emulator uses ZstdChunkDecompressCodec.
class ChunkDecompressCodec {
 public:
  virtual ~ChunkDecompressCodec() = default;
  virtual bool Reset() = 0;
  virtual StreamDecompressStepResult DecompressStep(const uint8_t* in_data,
                                                    size_t in_size,
                                                    uint8_t* out_data,
                                                    size_t out_capacity) = 0;
};

class PassThroughChunkCodec final : public ChunkDecompressCodec {
 public:
  bool Reset() override {
    seen_any_ = false;
    return true;
  }
  StreamDecompressStepResult DecompressStep(const uint8_t* in_data,
                                            size_t in_size, uint8_t* out_data,
                                            size_t out_capacity) override {
    StreamDecompressStepResult res;
    if (!out_data || (in_size > 0 && !in_data)) {
      res.corrupt = true;
      return res;
    }
    const size_t n = std::min(in_size, out_capacity);
    if (n > 0) {
      std::memcpy(out_data, in_data, n);
      seen_any_ = true;
    }
    res.in_consumed = n;
    res.out_written = n;
    res.frame_finished = (in_size == 0) && seen_any_;
    return res;
  }

 private:
  bool seen_any_ = false;
};

#if defined(XE_SAVESTATE_ENABLE_ZSTD) && XE_SAVESTATE_ENABLE_ZSTD
class ZstdChunkDecompressCodec final : public ChunkDecompressCodec {
 public:
  ZstdChunkDecompressCodec() : dstream_(ZSTD_createDStream()) {}
  ~ZstdChunkDecompressCodec() override {
    if (dstream_) {
      ZSTD_freeDStream(dstream_);
      dstream_ = nullptr;
    }
  }
  ZstdChunkDecompressCodec(const ZstdChunkDecompressCodec&) = delete;
  ZstdChunkDecompressCodec& operator=(const ZstdChunkDecompressCodec&) = delete;

  bool Reset() override {
    if (!dstream_) {
      return false;
    }
    const size_t rc = ZSTD_initDStream(dstream_);
    return !ZSTD_isError(rc);
  }

  StreamDecompressStepResult DecompressStep(const uint8_t* in_data,
                                            size_t in_size, uint8_t* out_data,
                                            size_t out_capacity) override {
    StreamDecompressStepResult res;
    if (!dstream_ || !out_data || (in_size > 0 && !in_data)) {
      res.corrupt = true;
      return res;
    }
    ZSTD_inBuffer input{in_data, in_size, 0};
    ZSTD_outBuffer output{out_data, out_capacity, 0};
    const size_t ret = ZSTD_decompressStream(dstream_, &output, &input);
    if (ZSTD_isError(ret)) {
      res.corrupt = true;
      return res;
    }
    res.in_consumed = input.pos;
    res.out_written = output.pos;
    res.frame_finished = (ret == 0);
    return res;
  }

 private:
  ZSTD_DStream* dstream_ = nullptr;
};
#endif

struct SaveStateStreamDecodeStats {
  uint64_t total_input_bytes = 0;
  uint64_t total_output_bytes = 0;
  uint32_t read_chunks = 0;
  uint32_t write_chunks = 0;
};

// Streaming chunked save-state decoder (azahar 1517dc2ce pattern):
// Reads input in chunks of `chunk_bytes` (default 1 MiB) and emits decoded
// chunks of at most `chunk_bytes` to `write_fn`, bounding peak working-set RAM
// and rejecting truncated or corrupt streams cleanly before touching emulator
// state.
class SaveStateStreamDecoder {
 public:
  // Returns number of bytes read into |dst| (0 on EOF, <0 on I/O error).
  using ReadChunkFn = std::function<int64_t(uint8_t* dst, size_t max_bytes)>;
  // Consumes a decoded chunk; returns false on sink error.
  using WriteChunkFn = std::function<bool(const uint8_t* data, size_t bytes)>;

  explicit SaveStateStreamDecoder(
      size_t chunk_bytes = kSaveStateStreamChunkBytes,
      uint64_t max_output_bytes = kSaveStateMaxDecompressedBytes)
      : chunk_bytes_(std::clamp<size_t>(chunk_bytes, 4096u, 16u << 20)),
        max_output_bytes_(max_output_bytes) {}

  size_t chunk_bytes() const noexcept { return chunk_bytes_; }
  uint64_t max_output_bytes() const noexcept { return max_output_bytes_; }

  StreamDecodeStatus Decode(ChunkDecompressCodec& codec,
                            const ReadChunkFn& read_fn,
                            const WriteChunkFn& write_fn,
                            SaveStateStreamDecodeStats* out_stats = nullptr) {
    SaveStateStreamDecodeStats stats;
    auto finish = [&](StreamDecodeStatus st) {
      if (out_stats) {
        *out_stats = stats;
      }
      return st;
    };

    if (!read_fn || !write_fn || !codec.Reset()) {
      return finish(StreamDecodeStatus::kInvalidInput);
    }

    std::vector<uint8_t> in_buf(chunk_bytes_);
    std::vector<uint8_t> out_buf(chunk_bytes_);

    size_t in_pos = 0;
    size_t in_end = 0;
    bool eof = false;
    bool frame_finished = false;
    bool saw_any_input = false;

    while (!frame_finished) {
      if (in_pos == in_end && !eof) {
        const int64_t n = read_fn(in_buf.data(), in_buf.size());
        if (n < 0) {
          return finish(StreamDecodeStatus::kCorruptStream);
        }
        if (n == 0) {
          eof = true;
          in_pos = 0;
          in_end = 0;
        } else {
          in_pos = 0;
          in_end = static_cast<size_t>(n);
          stats.total_input_bytes += static_cast<uint64_t>(n);
          ++stats.read_chunks;
          saw_any_input = true;
        }
      }

      const size_t avail = in_end - in_pos;
      if (avail == 0 && eof) {
        // Reached EOF without completing the frame (or empty stream).
        if (!saw_any_input) {
          return finish(StreamDecodeStatus::kTruncatedStream);
        }
        // Give codec one zero-input step for pass-through EOF completion.
        const StreamDecompressStepResult step =
            codec.DecompressStep(nullptr, 0, out_buf.data(), out_buf.size());
        if (step.corrupt) {
          return finish(StreamDecodeStatus::kCorruptStream);
        }
        if (step.out_written > 0) {
          if (stats.total_output_bytes + step.out_written > max_output_bytes_) {
            return finish(StreamDecodeStatus::kOutputTooLarge);
          }
          if (!write_fn(out_buf.data(), step.out_written)) {
            return finish(StreamDecodeStatus::kSinkError);
          }
          stats.total_output_bytes += step.out_written;
          ++stats.write_chunks;
        }
        if (!step.frame_finished) {
          return finish(StreamDecodeStatus::kTruncatedStream);
        }
        frame_finished = true;
        break;
      }

      const StreamDecompressStepResult step = codec.DecompressStep(
          in_buf.data() + in_pos, avail, out_buf.data(), out_buf.size());
      if (step.corrupt || step.in_consumed > avail ||
          step.out_written > out_buf.size()) {
        return finish(StreamDecodeStatus::kCorruptStream);
      }

      in_pos += step.in_consumed;
      if (step.out_written > 0) {
        if (stats.total_output_bytes + step.out_written > max_output_bytes_) {
          return finish(StreamDecodeStatus::kOutputTooLarge);
        }
        if (!write_fn(out_buf.data(), step.out_written)) {
          return finish(StreamDecodeStatus::kSinkError);
        }
        stats.total_output_bytes += step.out_written;
        ++stats.write_chunks;
      }

      if (step.frame_finished) {
        frame_finished = true;
        break;
      }

      // Guard against non-making-progress codec loops.
      if (step.in_consumed == 0 && step.out_written == 0) {
        return finish(eof ? StreamDecodeStatus::kTruncatedStream
                          : StreamDecodeStatus::kCorruptStream);
      }
    }

    return finish(StreamDecodeStatus::kOk);
  }

 private:
  size_t chunk_bytes_ = kSaveStateStreamChunkBytes;
  uint64_t max_output_bytes_ = kSaveStateMaxDecompressedBytes;
};

}  // namespace xe

#endif  // XENIA_BASE_SAVESTATE_STREAM_DECODER_H_
