// Pure C++20 unit & source-contract tests for Xendroid+ 0.6.0 (830e3acf7):
// Complementary 2-level native_resolve_pages_ (16 KiB L1 + 512 B L2) bitmap
// ensuring textures overlapping 1x native resolves load at 1x instead of
// reading stale scaled resolve data, with single-lock evaluation.

#include "xenia/gpu/resolve_page_bitmap.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

namespace {

using namespace xe::gpu;

struct ProductionBitmapFixture {
  std::array<uint32_t, kResolveBitmapL1Words> scaled_l1{};
  std::array<uint64_t, kResolveBitmapL2Words> scaled_l2{};
  std::array<uint32_t, kResolveBitmapL1Words> native_l1{};
  std::array<uint64_t, kResolveBitmapL2Words> native_l2{};
};
static_assert(kResolveBitmapL1Words * sizeof(uint32_t) == 16384u);
static_assert(kResolveBitmapL2Words * sizeof(uint64_t) == 512u);

std::string ReadFileText(const std::string& path) {
  std::ifstream ifs(path);
  assert(ifs.is_open() && "Failed to open source file for contract test");
  std::ostringstream oss;
  oss << ifs.rdbuf();
  return oss.str();
}

void TestBitmapTransitionsAndCrossBoundaries() {
  ProductionBitmapFixture bm;

  // Base at 8 MiB - 8 KiB spanning an L2 boundary (2048 pages = 8 MiB),
  // mips at 12 MiB.
  const uint32_t base_addr = 0x007FE000u;
  const uint32_t base_len = 0x00008000u;  // 8 pages crossing 8 MiB boundary
  const uint32_t mip_addr = 0x00C00000u;
  const uint32_t mip_len = 0x00004000u;

  auto should_scale = [&](uint32_t b, uint32_t bl, uint32_t m, uint32_t ml) {
    return ShouldUseScaledResolveFromBitmaps(
        bm.scaled_l1.data(), bm.scaled_l2.data(), bm.native_l1.data(),
        bm.native_l2.data(), b, bl, m, ml);
  };
  auto mark = [&](uint32_t s, uint32_t l, bool scaled) {
    MarkResolveRangeInBitmaps(bm.scaled_l1.data(), bm.scaled_l2.data(),
                              bm.native_l1.data(), bm.native_l2.data(), s, l,
                              scaled);
  };

  // Initially neither scaled nor native.
  assert(!should_scale(base_addr, base_len, mip_addr, mip_len));

  // Scaled resolve of base -> uses scaled resolve.
  mark(base_addr, base_len, /*resolution_scaled=*/true);
  assert(should_scale(base_addr, base_len, mip_addr, mip_len));

  // Native 1x resolve into mip chain -> mixed scaled base + native mip MUST
  // fall back to 1x (skip scaled resolve).
  mark(mip_addr, mip_len, /*resolution_scaled=*/false);
  assert(!should_scale(base_addr, base_len, mip_addr, mip_len));
  assert(IsRangeInResolvePageBitmap(bm.native_l1.data(), bm.native_l2.data(),
                                    mip_addr, mip_len));

  // Overwriting the mip chain with a scaled resolve clears native_l1/l2 and
  // restores scaled resolve.
  mark(mip_addr, mip_len, /*resolution_scaled=*/true);
  assert(should_scale(base_addr, base_len, mip_addr, mip_len));
  assert(!IsRangeInResolvePageBitmap(bm.native_l1.data(), bm.native_l2.data(),
                                     mip_addr, mip_len));
  assert(bm.native_l2[mip_addr >> 23] == 0u);

  // Partial native overwrite of 1 page inside base disables scaled resolve.
  mark(base_addr + 0x2000u, 0x1000u, /*resolution_scaled=*/false);
  assert(!should_scale(base_addr, base_len, 0, 0));

  // CPU write over the natively resolved page invalidates native bit (and
  // scaled bit if any), leaving remaining scaled pages intact.
  ClearRangeInResolvePageBitmap(bm.scaled_l1.data(), bm.scaled_l2.data(),
                                base_addr + 0x2000u, base_addr + 0x2FFFu);
  ClearRangeInResolvePageBitmap(bm.native_l1.data(), bm.native_l2.data(),
                                base_addr + 0x2000u, base_addr + 0x2FFFu);
  assert(!IsRangeInResolvePageBitmap(bm.native_l1.data(), bm.native_l2.data(),
                                     base_addr, base_len));
  assert(should_scale(base_addr, base_len, 0, 0));

  // Full CPU overwrite clears all L1 and L2 summary bits cleanly.
  ClearRangeInResolvePageBitmap(bm.scaled_l1.data(), bm.scaled_l2.data(),
                                base_addr, base_addr + base_len - 1);
  ClearRangeInResolvePageBitmap(bm.native_l1.data(), bm.native_l2.data(),
                                base_addr, base_addr + base_len - 1);
  ClearRangeInResolvePageBitmap(bm.scaled_l1.data(), bm.scaled_l2.data(),
                                mip_addr, mip_addr + mip_len - 1);
  ClearRangeInResolvePageBitmap(bm.native_l1.data(), bm.native_l2.data(),
                                mip_addr, mip_addr + mip_len - 1);
  assert(!should_scale(base_addr, base_len, mip_addr, mip_len));
  for (uint64_t w : bm.scaled_l2) {
    assert(w == 0u);
  }
  for (uint64_t w : bm.native_l2) {
    assert(w == 0u);
  }
}

void TestSourceContracts(const std::string& cpp_root) {
  const std::string tc_h =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/texture_cache.h");
  const std::string tc_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/gpu/texture_cache.cc");

  assert(tc_h.find("std::unique_ptr<uint32_t[]> native_resolve_pages_;") !=
         std::string::npos);
  assert(tc_h.find("uint64_t native_resolve_pages_l2_[SharedMemory::kBufferSize >> (12 + 5 + 6)];") !=
         std::string::npos);
  assert(tc_h.find("IsRangeNativeResolved(") != std::string::npos);
  assert(tc_h.find("IsRangeInPageBitmapLocked(") != std::string::npos);
  assert(tc_cc.find("resolve_page_bitmap.h") != std::string::npos);
  assert(tc_cc.find("MarkResolveRangeInBitmaps(") != std::string::npos);
  assert(tc_cc.find("ShouldUseScaledResolveFromBitmaps(") != std::string::npos);
  assert(tc_cc.find("IsRangeInResolvePageBitmap(") != std::string::npos);
  assert(tc_cc.find("ClearRangeInResolvePageBitmap(") != std::string::npos);
  assert(tc_cc.find("ClearRangeInPageBitmapLocked(native_resolve_pages_.get()") !=
         std::string::npos);
  // RequestTextures re-queries FindOrCreateTexture when outdated under scaling.
  const size_t req_pos = tc_cc.find("void TextureCache::RequestTextures(");
  assert(req_pos != std::string::npos);
  const size_t req_end = tc_cc.find("void TextureCache::RecordUsedTexturesInTrace(", req_pos);
  assert(req_end != std::string::npos);
  const std::string req_body = tc_cc.substr(req_pos, req_end - req_pos);
  assert(req_body.find("if (IsDrawResolutionScaled())") != std::string::npos);
  assert(req_body.find("new_texture != binding.texture") != std::string::npos);
}

}  // namespace

int main(int argc, char** argv) {
  TestBitmapTransitionsAndCrossBoundaries();
  if (argc > 1) {
    TestSourceContracts(argv[1]);
  }
  std::printf("v060_texture_native_resolve_test: PASS\n");
  return 0;
}
