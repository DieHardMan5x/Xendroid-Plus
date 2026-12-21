// SPDX-License-Identifier: BSD-3-Clause
// Native C++20 unit & source-contract tests for Xendroid+ 0.6.0 Streaming
// Save State Decompression (azahar 1517dc2ce 1 MiB chunked pattern).

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "xenia/base/savestate_stream_decoder.h"

namespace {

namespace fs = std::filesystem;

#define V060_SAVESTATE_CHECK(cond)                                            \
  do {                                                                        \
    if (!(cond)) {                                                            \
      std::fprintf(stderr,                                                    \
                   "v060_savestate_stream_test failed (%s:%d): %s\n",         \
                   __FILE__, __LINE__, #cond);                                \
      std::abort();                                                           \
    }                                                                         \
  } while (false)

fs::path ResolveWorktreeRoot() {
  fs::path cur = fs::path(__FILE__).parent_path();
  for (int i = 0; i < 8; ++i) {
    if (fs::exists(cur / "emulator-core" / "src" / "main" / "cpp")) {
      return cur;
    }
    if (!cur.has_parent_path()) break;
    cur = cur.parent_path();
  }
  V060_SAVESTATE_CHECK(false && "Could not locate worktree root");
  return {};
}

std::string ReadText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  V060_SAVESTATE_CHECK(in.is_open());
  std::ostringstream ss;
  ss << in.rdbuf();
  std::string s = ss.str();
  s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
  return s;
}

// Simple deterministic framed stream codec (4-byte payload length header +
// payload + 4-byte 0xCAFEBABE trailer) to exercise multi-chunk boundary
// state, truncation, and corruption cleanly without external libzstd linkage.
class FramedTestCodec final : public xe::ChunkDecompressCodec {
 public:
  static std::vector<uint8_t> Encode(const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> out(4 + payload.size() + 4);
    const uint32_t len = static_cast<uint32_t>(payload.size());
    std::memcpy(out.data(), &len, 4);
    if (!payload.empty()) {
      std::memcpy(out.data() + 4, payload.data(), payload.size());
    }
    const uint32_t trailer = 0xCAFEBABEu;
    std::memcpy(out.data() + 4 + payload.size(), &trailer, 4);
    return out;
  }

  bool Reset() override {
    header_bytes_ = 0;
    expected_len_ = 0;
    emitted_ = 0;
    trailer_bytes_ = 0;
    trailer_val_ = 0;
    return true;
  }

  xe::StreamDecompressStepResult DecompressStep(const uint8_t* in_data,
                                                size_t in_size,
                                                uint8_t* out_data,
                                                size_t out_capacity) override {
    xe::StreamDecompressStepResult res;
    if (!in_data || in_size == 0) {
      return res;
    }
    size_t pos = 0;
    while (pos < in_size && header_bytes_ < 4) {
      reinterpret_cast<uint8_t*>(&expected_len_)[header_bytes_++] = in_data[pos++];
    }
    if (header_bytes_ == 4 && emitted_ < expected_len_ && pos < in_size) {
      const size_t rem_payload = expected_len_ - emitted_;
      const size_t n =
          std::min({rem_payload, in_size - pos, out_capacity});
      std::memcpy(out_data, in_data + pos, n);
      pos += n;
      emitted_ += static_cast<uint32_t>(n);
      res.out_written = n;
    }
    if (header_bytes_ == 4 && emitted_ == expected_len_) {
      while (pos < in_size && trailer_bytes_ < 4) {
        reinterpret_cast<uint8_t*>(&trailer_val_)[trailer_bytes_++] =
            in_data[pos++];
      }
      if (trailer_bytes_ == 4) {
        if (trailer_val_ != 0xCAFEBABEu) {
          res.corrupt = true;
          return res;
        }
        res.frame_finished = true;
      }
    }
    res.in_consumed = pos;
    return res;
  }

 private:
  size_t header_bytes_ = 0;
  uint32_t expected_len_ = 0;
  uint32_t emitted_ = 0;
  size_t trailer_bytes_ = 0;
  uint32_t trailer_val_ = 0;
};

void TestEncodingDetection() {
  const uint8_t xsav[4] = {0x56, 0x41, 0x53, 0x58};  // 'XSAV' LE = 0x58534156
  const uint8_t zstd[4] = {0x28, 0xB5, 0x2F, 0xFD};  // Zstd LE = 0xFD2FB528
  const uint8_t bad[4] = {0x11, 0x22, 0x33, 0x44};

  V060_SAVESTATE_CHECK(xe::DetectSaveStateEncoding(xsav, 4) ==
                       xe::SaveStateEncoding::kRawXsav);
  V060_SAVESTATE_CHECK(xe::DetectSaveStateEncoding(zstd, 4) ==
                       xe::SaveStateEncoding::kZstdCompressed);
  V060_SAVESTATE_CHECK(xe::DetectSaveStateEncoding(bad, 4) ==
                       xe::SaveStateEncoding::kUnknown);
  V060_SAVESTATE_CHECK(xe::DetectSaveStateEncoding(zstd, 2) ==
                       xe::SaveStateEncoding::kUnknown);
  V060_SAVESTATE_CHECK(xe::DetectSaveStateEncoding(nullptr, 4) ==
                       xe::SaveStateEncoding::kUnknown);
}

void TestMultiChunkStreamingAndBoundaries() {
  // 2.5 MiB payload across 1 MiB decoder chunks (also tested at 64 KiB steps).
  constexpr size_t kPayloadSize = (2u << 20) + (512u << 10) + 137u;
  std::vector<uint8_t> payload(kPayloadSize);
  for (size_t i = 0; i < payload.size(); ++i) {
    payload[i] = static_cast<uint8_t>((i * 131u + 17u) & 0xFFu);
  }
  const std::vector<uint8_t> encoded = FramedTestCodec::Encode(payload);

  // 1) Default 1 MiB chunk decoder with PassThrough first.
  {
    xe::SaveStateStreamDecoder decoder;
    V060_SAVESTATE_CHECK(decoder.chunk_bytes() == xe::kSaveStateStreamChunkBytes);
    xe::PassThroughChunkCodec pt;
    size_t read_cursor = 0;
    std::vector<uint8_t> out;
    xe::SaveStateStreamDecodeStats stats;
    const auto st = decoder.Decode(
        pt,
        [&](uint8_t* dst, size_t max_bytes) -> int64_t {
          const size_t n = std::min(max_bytes, payload.size() - read_cursor);
          if (n > 0) {
            std::memcpy(dst, payload.data() + read_cursor, n);
            read_cursor += n;
          }
          return static_cast<int64_t>(n);
        },
        [&](const uint8_t* data, size_t bytes) {
          V060_SAVESTATE_CHECK(bytes <= xe::kSaveStateStreamChunkBytes);
          out.insert(out.end(), data, data + bytes);
          return true;
        },
        &stats);
    V060_SAVESTATE_CHECK(st == xe::StreamDecodeStatus::kOk);
    V060_SAVESTATE_CHECK(out == payload);
    V060_SAVESTATE_CHECK(stats.read_chunks == 3);
    V060_SAVESTATE_CHECK(stats.write_chunks == 3);
  }

  // 2) Framed codec fed in irregular 4 KiB-17 KiB bursts over 1 MiB decoder.
  {
    xe::SaveStateStreamDecoder decoder(xe::kSaveStateStreamChunkBytes);
    FramedTestCodec codec;
    size_t read_cursor = 0;
    std::vector<uint8_t> out;
    out.reserve(payload.size());
    xe::SaveStateStreamDecodeStats stats;
    const auto st = decoder.Decode(
        codec,
        [&](uint8_t* dst, size_t max_bytes) -> int64_t {
          const size_t burst = std::min<size_t>(max_bytes, 65521u);
          const size_t n = std::min(burst, encoded.size() - read_cursor);
          if (n > 0) {
            std::memcpy(dst, encoded.data() + read_cursor, n);
            read_cursor += n;
          }
          return static_cast<int64_t>(n);
        },
        [&](const uint8_t* data, size_t bytes) {
          V060_SAVESTATE_CHECK(bytes <= xe::kSaveStateStreamChunkBytes);
          out.insert(out.end(), data, data + bytes);
          return true;
        },
        &stats);
    V060_SAVESTATE_CHECK(st == xe::StreamDecodeStatus::kOk);
    V060_SAVESTATE_CHECK(out == payload);
    V060_SAVESTATE_CHECK(stats.total_input_bytes == encoded.size());
    V060_SAVESTATE_CHECK(stats.total_output_bytes == payload.size());
  }
}

void TestTruncatedCorruptAndLimitFailures() {
  std::vector<uint8_t> payload(32768, 0x5Au);
  std::vector<uint8_t> encoded = FramedTestCodec::Encode(payload);

  // 1) Empty stream -> kTruncatedStream.
  {
    xe::SaveStateStreamDecoder decoder(4096);
    FramedTestCodec codec;
    const auto st = decoder.Decode(
        codec, [](uint8_t*, size_t) -> int64_t { return 0; },
        [](const uint8_t*, size_t) { return true; });
    V060_SAVESTATE_CHECK(st == xe::StreamDecodeStatus::kTruncatedStream);
  }

  // 2) Truncated mid-frame -> kTruncatedStream.
  {
    std::vector<uint8_t> trunc(encoded.begin(), encoded.end() - 2);
    xe::SaveStateStreamDecoder decoder(4096);
    FramedTestCodec codec;
    size_t cursor = 0;
    const auto st = decoder.Decode(
        codec,
        [&](uint8_t* dst, size_t max_bytes) -> int64_t {
          const size_t n = std::min(max_bytes, trunc.size() - cursor);
          if (n > 0) {
            std::memcpy(dst, trunc.data() + cursor, n);
            cursor += n;
          }
          return static_cast<int64_t>(n);
        },
        [](const uint8_t*, size_t) { return true; });
    V060_SAVESTATE_CHECK(st == xe::StreamDecodeStatus::kTruncatedStream);
  }

  // 3) Corrupt trailer -> kCorruptStream.
  {
    std::vector<uint8_t> corrupt = encoded;
    corrupt.back() ^= 0xFFu;
    xe::SaveStateStreamDecoder decoder(4096);
    FramedTestCodec codec;
    size_t cursor = 0;
    const auto st = decoder.Decode(
        codec,
        [&](uint8_t* dst, size_t max_bytes) -> int64_t {
          const size_t n = std::min(max_bytes, corrupt.size() - cursor);
          if (n > 0) {
            std::memcpy(dst, corrupt.data() + cursor, n);
            cursor += n;
          }
          return static_cast<int64_t>(n);
        },
        [](const uint8_t*, size_t) { return true; });
    V060_SAVESTATE_CHECK(st == xe::StreamDecodeStatus::kCorruptStream);
  }

  // 4) I/O read error -> kCorruptStream.
  {
    xe::SaveStateStreamDecoder decoder(4096);
    FramedTestCodec codec;
    const auto st = decoder.Decode(
        codec, [](uint8_t*, size_t) -> int64_t { return -1; },
        [](const uint8_t*, size_t) { return true; });
    V060_SAVESTATE_CHECK(st == xe::StreamDecodeStatus::kCorruptStream);
  }

  // 5) Output cap exceeded -> kOutputTooLarge.
  {
    xe::SaveStateStreamDecoder decoder(4096, /*max_output_bytes=*/16384);
    FramedTestCodec codec;
    size_t cursor = 0;
    const auto st = decoder.Decode(
        codec,
        [&](uint8_t* dst, size_t max_bytes) -> int64_t {
          const size_t n = std::min(max_bytes, encoded.size() - cursor);
          if (n > 0) {
            std::memcpy(dst, encoded.data() + cursor, n);
            cursor += n;
          }
          return static_cast<int64_t>(n);
        },
        [](const uint8_t*, size_t) { return true; });
    V060_SAVESTATE_CHECK(st == xe::StreamDecodeStatus::kOutputTooLarge);
  }

  // 6) Sink error -> kSinkError.
  {
    xe::SaveStateStreamDecoder decoder(4096);
    FramedTestCodec codec;
    size_t cursor = 0;
    const auto st = decoder.Decode(
        codec,
        [&](uint8_t* dst, size_t max_bytes) -> int64_t {
          const size_t n = std::min(max_bytes, encoded.size() - cursor);
          if (n > 0) {
            std::memcpy(dst, encoded.data() + cursor, n);
            cursor += n;
          }
          return static_cast<int64_t>(n);
        },
        [](const uint8_t*, size_t) { return false; });
    V060_SAVESTATE_CHECK(st == xe::StreamDecodeStatus::kSinkError);
  }
}

void TestSourceContracts() {
  const fs::path root = ResolveWorktreeRoot();
  const std::string bs_h = ReadText(
      root / "emulator-core/src/main/cpp/xenia/src/xenia/base/byte_stream.h");
  const std::string bs_cc = ReadText(
      root / "emulator-core/src/main/cpp/xenia/src/xenia/base/byte_stream.cc");
  const std::string cmake_txt = ReadText(
      root / "emulator-core/src/main/cpp/xenia/src/xenia/CMakeLists.txt");
  const std::string emu_cc = ReadText(
      root / "emulator-core/src/main/cpp/xenia/src/xenia/emulator.cc");

  // Dead ByteStream methods must stay removed.
  V060_SAVESTATE_CHECK(bs_h.find("ReadChunked") == std::string::npos);
  V060_SAVESTATE_CHECK(bs_h.find("Reserve(") == std::string::npos);
  V060_SAVESTATE_CHECK(bs_cc.find("ReadChunked") == std::string::npos);
  V060_SAVESTATE_CHECK(bs_cc.find("ByteStream::Reserve") == std::string::npos);

  // Explicit zstd linkage in xenia-core CMakeLists.txt.
  V060_SAVESTATE_CHECK(cmake_txt.find("zstd") != std::string::npos);

  V060_SAVESTATE_CHECK(emu_cc.find("SaveStateStreamDecoder") !=
                       std::string::npos);
  V060_SAVESTATE_CHECK(emu_cc.find("ZstdChunkDecompressCodec") !=
                       std::string::npos);
  V060_SAVESTATE_CHECK(emu_cc.find("kSaveStateStreamChunkBytes") !=
                       std::string::npos);
  V060_SAVESTATE_CHECK(emu_cc.find("std::bad_alloc") != std::string::npos);

  // ReadXsavFileMetadata must handle Zstd-compressed .xsav files.
  const size_t meta_pos = emu_cc.find("bool Emulator::ReadXsavFileMetadata(");
  V060_SAVESTATE_CHECK(meta_pos != std::string::npos);
  const std::string meta_fn = emu_cc.substr(meta_pos, 3200);
  V060_SAVESTATE_CHECK(meta_fn.find("kZstdCompressed") != std::string::npos);
  V060_SAVESTATE_CHECK(meta_fn.find("SaveStateStreamDecoder") !=
                       std::string::npos);
}

}  // namespace

int main() {
  TestEncodingDetection();
  TestMultiChunkStreamingAndBoundaries();
  TestTruncatedCorruptAndLimitFailures();
  TestSourceContracts();
  std::printf("v060_savestate_stream_test: PASS\n");
  return 0;
}
