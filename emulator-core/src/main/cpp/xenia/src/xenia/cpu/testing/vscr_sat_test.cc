/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// VSCR[SAT] of the saturating vector instructions, run from PPC code. The
// vpkd3d128 cases are the ones has207/xenia-edge 4bcbae774 measured on a
// console.

#include "xenia/cpu/testing/util.h"

#include <cstdint>
#include <initializer_list>
#include <memory>
#include <vector>

#include "xenia/base/byte_order.h"
#include "xenia/base/memory.h"
#include "xenia/cpu/raw_module.h"

using namespace xe;
using namespace xe::cpu;
using namespace xe::cpu::testing;
using xe::cpu::ppc::PPCContext;

namespace {

constexpr uint32_t kCodeBase = 0x80000000u;
constexpr uint32_t kCodeSize = 0x10000u;
constexpr uint32_t kBlr = 0x4E800020u;

constexpr uint32_t VX(uint32_t xo, uint32_t vd, uint32_t va, uint32_t vb) {
  return 0x10000000u | (vd << 21) | (va << 16) | (vb << 11) | xo;
}
constexpr uint32_t VXA(uint32_t xo, uint32_t vd, uint32_t va, uint32_t vb,
                       uint32_t vc) {
  return VX(xo, vd, va, vb) | (vc << 6);
}
constexpr uint32_t MfVscr(uint32_t vd) { return VX(0x604, vd, 0, 0); }
constexpr uint32_t MtVscr(uint32_t vb) { return VX(0x644, 0, 0, vb); }
constexpr uint32_t Vpkd3d128(uint32_t vd, uint32_t vb, uint32_t type,
                             uint32_t mask) {
  return 0x18000610u | (vd << 21) | (((type << 2) | mask) << 16) | (vb << 11);
}

// The registers every case uses.
constexpr uint32_t kD = 4;
constexpr uint32_t kA = 3;
constexpr uint32_t kB = 5;
constexpr uint32_t kC = 6;
constexpr uint32_t kVscrIn = 9;
constexpr uint32_t kVscrOut = 10;

class PpcCode {
 public:
  PpcCode() {
    memory_ = std::make_unique<Memory>();
    REQUIRE(memory_->Initialize());
    auto backend = CreateBackend();
    REQUIRE(backend);
    processor_ = std::make_unique<Processor>(memory_.get(), nullptr);
    REQUIRE(processor_->Setup(std::move(backend)));
    heap_ = memory_->LookupHeap(kCodeBase);
    REQUIRE(heap_->AllocFixed(
        kCodeBase, kCodeSize, 0x1000u,
        kMemoryAllocationReserve | kMemoryAllocationCommit,
        kMemoryProtectRead | kMemoryProtectWrite));
    auto module = std::make_unique<RawModule>(processor_.get());
    module->set_name("VscrSatTest");
    module->set_executable(true);
    module->SetAddressRange(kCodeBase, kCodeSize);
    REQUIRE(processor_->AddModule(std::move(module)));
    processor_->backend()->CommitExecutableRange(kCodeBase,
                                                 kCodeBase + kCodeSize);
    constexpr uint32_t kStackSize = 64u * 1024u;
    stack_ = memory_->SystemHeapAlloc(kStackSize);
    thread_ = std::make_unique<ThreadState>(processor_.get(), 0x777u,
                                            stack_ + kStackSize);
    REQUIRE(processor_->vscr_sat_observable());
  }
  ~PpcCode() {
    thread_.reset();
    memory_->SystemHeapFree(stack_);
    heap_->Release(kCodeBase);
  }

  PPCContext* context() { return thread_->context(); }

  // Runs the instructions as a function of their own.
  void Run(std::initializer_list<uint32_t> code) {
    const uint32_t function = next_;
    for (uint32_t instruction : code) {
      Write(instruction);
    }
    Write(kBlr);
    next_ = (next_ + 0x3Fu) & ~0x3Fu;
    REQUIRE(processor_->Execute(thread_.get(), function));
  }

 private:
  void Write(uint32_t instruction) {
    REQUIRE(next_ < kCodeBase + kCodeSize);
    xe::store_and_swap<uint32_t>(memory_->TranslateVirtual(next_),
                                 instruction);
    next_ += 4;
  }

  std::unique_ptr<Memory> memory_;
  std::unique_ptr<Processor> processor_;
  BaseHeap* heap_ = nullptr;
  std::unique_ptr<ThreadState> thread_;
  uint32_t stack_ = 0;
  uint32_t next_ = kCodeBase + 0x100u;
};

struct Case {
  const char* name;
  uint32_t instruction;
  vec128_t a;
  vec128_t b;
  vec128_t c;
  vec128_t result;
  uint32_t sat;
};

const vec128_t kZero = vec128i(0, 0, 0, 0);

const std::vector<Case>& ResultCases() {
  constexpr uint32_t vaddsbs = VX(0x300, kD, kA, kB);
  constexpr uint32_t vaddshs = VX(0x340, kD, kA, kB);
  constexpr uint32_t vaddsws = VX(0x380, kD, kA, kB);
  constexpr uint32_t vaddubs = VX(0x200, kD, kA, kB);
  constexpr uint32_t vadduhs = VX(0x240, kD, kA, kB);
  constexpr uint32_t vadduws = VX(0x280, kD, kA, kB);
  constexpr uint32_t vsubsbs = VX(0x700, kD, kA, kB);
  constexpr uint32_t vsubshs = VX(0x740, kD, kA, kB);
  constexpr uint32_t vsubsws = VX(0x780, kD, kA, kB);
  constexpr uint32_t vsububs = VX(0x600, kD, kA, kB);
  constexpr uint32_t vsubuhs = VX(0x640, kD, kA, kB);
  constexpr uint32_t vsubuws = VX(0x680, kD, kA, kB);
  constexpr uint32_t vctsxs = VX(0x3CA, kD, 0, kB);
  constexpr uint32_t vctsxs_31 = VX(0x3CA, kD, 31, kB);
  constexpr uint32_t vctuxs = VX(0x38A, kD, 0, kB);
  constexpr uint32_t vpkshss = VX(0x18E, kD, kA, kB);
  constexpr uint32_t vpkswss = VX(0x1CE, kD, kA, kB);
  constexpr uint32_t vpkswus = VX(0x14E, kD, kA, kB);
  constexpr uint32_t vpkuhus = VX(0x08E, kD, kA, kB);
  constexpr uint32_t vpkshus = VX(0x10E, kD, kA, kB);
  constexpr uint32_t vpkuwus = VX(0x0CE, kD, kA, kB);
  constexpr uint32_t vsumsws = VX(0x788, kD, kA, kB);
  constexpr uint32_t vsum2sws = VX(0x688, kD, kA, kB);
  constexpr uint32_t vsum4sbs = VX(0x708, kD, kA, kB);
  constexpr uint32_t vsum4shs = VX(0x648, kD, kA, kB);
  constexpr uint32_t vsum4ubs = VX(0x608, kD, kA, kB);
  constexpr uint32_t vmsumshs = VXA(0x29, kD, kA, kB, kC);
  constexpr uint32_t vmsumuhs = VXA(0x27, kD, kA, kB, kC);
  static const std::vector<Case> cases = {
      {"vaddsbs in range", vaddsbs, vec128i(0x7E010203, 0x80FF0000, 0, 0),
       vec128i(0x01010101, 0x00010000, 0, 0), kZero,
       vec128i(0x7F020304, 0x80000000, 0, 0), 0},
      {"vaddsbs above", vaddsbs, vec128i(0x7F000000, 0, 0, 0),
       vec128i(0x01000000, 0, 0, 0), kZero, vec128i(0x7F000000, 0, 0, 0), 1},
      {"vaddsbs below in the last lane", vaddsbs, vec128i(0, 0, 0, 0x80),
       vec128i(0, 0, 0, 0xFF), kZero, vec128i(0, 0, 0, 0x80), 1},
      {"vaddshs in range", vaddshs, vec128i(0x7FFE0000, 0, 0, 0),
       vec128i(0x00010000, 0, 0, 0), kZero, vec128i(0x7FFF0000, 0, 0, 0), 0},
      {"vaddshs above", vaddshs, vec128i(0, 0x7FFF, 0, 0),
       vec128i(0, 0x0001, 0, 0), kZero, vec128i(0, 0x7FFF, 0, 0), 1},
      {"vaddsws in range", vaddsws, vec128i(0x7FFFFFFE, 0, 0, 0),
       vec128i(1, 0, 0, 0), kZero, vec128i(0x7FFFFFFF, 0, 0, 0), 0},
      {"vaddsws above", vaddsws, vec128i(0, 0, 0x7FFFFFFF, 0),
       vec128i(0, 0, 1, 0), kZero, vec128i(0, 0, 0x7FFFFFFF, 0), 1},
      {"vaddubs in range", vaddubs, vec128i(0xFE000000, 0, 0, 0),
       vec128i(0x01000000, 0, 0, 0), kZero, vec128i(0xFF000000, 0, 0, 0), 0},
      {"vaddubs above", vaddubs, vec128i(0xFF000000, 0, 0, 0),
       vec128i(0x01000000, 0, 0, 0), kZero, vec128i(0xFF000000, 0, 0, 0), 1},
      {"vadduhs in range", vadduhs, vec128i(0xFFFE0000, 0, 0, 0),
       vec128i(0x00010000, 0, 0, 0), kZero, vec128i(0xFFFF0000, 0, 0, 0), 0},
      {"vadduhs above", vadduhs, vec128i(0xFFFF0000, 0, 0, 0),
       vec128i(0x00010000, 0, 0, 0), kZero, vec128i(0xFFFF0000, 0, 0, 0), 1},
      {"vadduws in range", vadduws, vec128i(0xFFFFFFFE, 0, 0, 0),
       vec128i(1, 0, 0, 0), kZero, vec128i(0xFFFFFFFF, 0, 0, 0), 0},
      {"vadduws above", vadduws, vec128i(0xFFFFFFFF, 0, 0, 0),
       vec128i(1, 0, 0, 0), kZero, vec128i(0xFFFFFFFF, 0, 0, 0), 1},

      {"vsubsbs in range", vsubsbs, vec128i(0x81000000, 0, 0, 0),
       vec128i(0x01000000, 0, 0, 0), kZero, vec128i(0x80000000, 0, 0, 0), 0},
      {"vsubsbs below", vsubsbs, vec128i(0x80000000, 0, 0, 0),
       vec128i(0x01000000, 0, 0, 0), kZero, vec128i(0x80000000, 0, 0, 0), 1},
      {"vsubshs in range", vsubshs, vec128i(0x80010000, 0, 0, 0),
       vec128i(0x00010000, 0, 0, 0), kZero, vec128i(0x80000000, 0, 0, 0), 0},
      {"vsubshs below", vsubshs, vec128i(0x80000000, 0, 0, 0),
       vec128i(0x00010000, 0, 0, 0), kZero, vec128i(0x80000000, 0, 0, 0), 1},
      {"vsubsws in range", vsubsws, vec128i(0x80000001, 0, 0, 0),
       vec128i(1, 0, 0, 0), kZero, vec128i(0x80000000, 0, 0, 0), 0},
      {"vsubsws below", vsubsws, vec128i(0x80000000, 0, 0, 0),
       vec128i(1, 0, 0, 0), kZero, vec128i(0x80000000, 0, 0, 0), 1},
      {"vsububs in range", vsububs, vec128i(0x01000000, 0, 0, 0),
       vec128i(0x01000000, 0, 0, 0), kZero, kZero, 0},
      {"vsububs below", vsububs, kZero, vec128i(0x01000000, 0, 0, 0), kZero,
       kZero, 1},
      {"vsubuhs in range", vsubuhs, vec128i(0x00010000, 0, 0, 0),
       vec128i(0x00010000, 0, 0, 0), kZero, kZero, 0},
      {"vsubuhs below", vsubuhs, kZero, vec128i(0x00010000, 0, 0, 0), kZero,
       kZero, 1},
      {"vsubuws in range", vsubuws, vec128i(1, 0, 0, 0), vec128i(1, 0, 0, 0),
       kZero, kZero, 0},
      {"vsubuws below", vsubuws, kZero, vec128i(1, 0, 0, 0), kZero, kZero, 1},

      // 1.0, -1.0, -2^31 and the largest float below 2^31.
      {"vctsxs in range", vctsxs, kZero,
       vec128i(0x3F800000, 0xBF800000, 0xCF000000, 0x4EFFFFFF), kZero,
       vec128i(1, 0xFFFFFFFF, 0x80000000, 0x7FFFFF80), 0},
      {"vctsxs 2^31", vctsxs, kZero, vec128i(0x4F000000, 0, 0, 0), kZero,
       vec128i(0x7FFFFFFF, 0, 0, 0), 1},
      {"vctsxs below -2^31", vctsxs, kZero, vec128i(0, 0, 0, 0xCF000001),
       kZero, vec128i(0, 0, 0, 0x80000000), 1},
      {"vctsxs infinity", vctsxs, kZero, vec128i(0, 0x7F800000, 0, 0), kZero,
       vec128i(0, 0x7FFFFFFF, 0, 0), 1},
      {"vctsxs NaN", vctsxs, kZero, vec128i(0x7FC00000, 0xFFC00000, 0, 0),
       kZero, kZero, 0},
      {"vctsxs scaled in range", vctsxs_31, kZero,
       vec128i(0xBF800000, 0, 0, 0), kZero, vec128i(0x80000000, 0, 0, 0), 0},
      {"vctsxs scaled above", vctsxs_31, kZero, vec128i(0x3F800000, 0, 0, 0),
       kZero, vec128i(0x7FFFFFFF, 0, 0, 0), 1},
      // 1.0, the closest to zero above -1.0 and the largest float below 2^32.
      {"vctuxs in range", vctuxs, kZero,
       vec128i(0x3F800000, 0xBF7FFFFF, 0x4F7FFFFF, 0), kZero,
       vec128i(1, 0, 0xFFFFFF00, 0), 0},
      {"vctuxs 2^32", vctuxs, kZero, vec128i(0x4F800000, 0, 0, 0), kZero,
       vec128i(0xFFFFFFFF, 0, 0, 0), 1},
      {"vctuxs -1.0", vctuxs, kZero, vec128i(0, 0, 0xBF800000, 0), kZero,
       kZero, 1},
      {"vctuxs NaN", vctuxs, kZero, vec128i(0x7FC00000, 0, 0, 0), kZero, kZero,
       0},

      {"vpkshss in range", vpkshss, vec128i(0x007F0001, 0xFF80FFFF, 0, 0),
       kZero, kZero, vec128i(0x7F0180FF, 0, 0, 0), 0},
      {"vpkshss above in VA", vpkshss, vec128i(0x00800000, 0, 0, 0), kZero,
       kZero, vec128i(0x7F000000, 0, 0, 0), 1},
      {"vpkshss below in VB", vpkshss, kZero, vec128i(0, 0, 0, 0xFF7F), kZero,
       vec128i(0, 0, 0, 0x80), 1},
      {"vpkswss in range", vpkswss, vec128i(0x7FFF, 0xFFFF8000, 0, 0), kZero,
       kZero, vec128i(0x7FFF8000, 0, 0, 0), 0},
      {"vpkswss above", vpkswss, vec128i(0x8000, 0, 0, 0), kZero, kZero,
       vec128i(0x7FFF0000, 0, 0, 0), 1},
      {"vpkswus in range", vpkswus, vec128i(0xFFFF, 0, 0, 0), kZero, kZero,
       vec128i(0xFFFF0000, 0, 0, 0), 0},
      {"vpkswus below", vpkswus, vec128i(0xFFFFFFFF, 0, 0, 0), kZero, kZero,
       kZero, 1},
      {"vpkswus above in VB", vpkswus, kZero, vec128i(0, 0, 0, 0x10000), kZero,
       vec128i(0, 0, 0, 0xFFFF), 1},
      {"vpkuhus in range", vpkuhus, vec128i(0x00FF0000, 0, 0, 0), kZero, kZero,
       vec128i(0xFF000000, 0, 0, 0), 0},
      {"vpkuhus above", vpkuhus, vec128i(0x80000000, 0, 0, 0), kZero, kZero,
       vec128i(0xFF000000, 0, 0, 0), 1},
      {"vpkshus in range", vpkshus, vec128i(0x00FF0000, 0, 0, 0), kZero, kZero,
       vec128i(0xFF000000, 0, 0, 0), 0},
      {"vpkshus below", vpkshus, vec128i(0xFFFF0000, 0, 0, 0), kZero, kZero,
       kZero, 1},
      {"vpkuwus in range", vpkuwus, vec128i(0xFFFF, 0, 0, 0), kZero, kZero,
       vec128i(0xFFFF0000, 0, 0, 0), 0},
      {"vpkuwus above", vpkuwus, vec128i(0x80000000, 0, 0, 0), kZero, kZero,
       vec128i(0xFFFF0000, 0, 0, 0), 1},

      {"vsumsws in range", vsumsws, vec128i(0x7FFFFFFF, 0, 0, 0), kZero, kZero,
       vec128i(0, 0, 0, 0x7FFFFFFF), 0},
      {"vsumsws above", vsumsws, vec128i(0x7FFFFFFF, 0, 0, 0),
       vec128i(0, 0, 0, 1), kZero, vec128i(0, 0, 0, 0x7FFFFFFF), 1},
      {"vsum2sws below", vsum2sws, vec128i(0x80000000, 0xFFFFFFFF, 0, 0),
       kZero, kZero, vec128i(0, 0x80000000, 0, 0), 1},
      {"vsum4sbs above", vsum4sbs, vec128i(0x01000000, 0, 0, 0),
       vec128i(0x7FFFFFFF, 0, 0, 0), kZero, vec128i(0x7FFFFFFF, 0, 0, 0), 1},
      {"vsum4shs below", vsum4shs, vec128i(0xFFFF0000, 0, 0, 0),
       vec128i(0x80000000, 0, 0, 0), kZero, vec128i(0x80000000, 0, 0, 0), 1},
      {"vsum4ubs in range", vsum4ubs, vec128i(0x01000000, 0, 0, 0),
       vec128i(0xFFFFFFFE, 0, 0, 0), kZero, vec128i(0xFFFFFFFF, 0, 0, 0), 0},
      {"vsum4ubs above", vsum4ubs, vec128i(0x01000000, 0, 0, 0),
       vec128i(0xFFFFFFFF, 0, 0, 0), kZero, vec128i(0xFFFFFFFF, 0, 0, 0), 1},
      {"vmsumshs in range", vmsumshs, vec128i(0x80000000, 0, 0, 0),
       vec128i(0x80000000, 0, 0, 0), kZero, vec128i(0x40000000, 0, 0, 0), 0},
      {"vmsumshs above", vmsumshs, vec128i(0x80008000, 0, 0, 0),
       vec128i(0x80008000, 0, 0, 0), kZero, vec128i(0x7FFFFFFF, 0, 0, 0), 1},
      {"vmsumuhs in range", vmsumuhs, vec128i(0xFFFF0000, 0, 0, 0),
       vec128i(0xFFFF0000, 0, 0, 0), kZero, vec128i(0xFFFE0001, 0, 0, 0), 0},
      {"vmsumuhs above", vmsumuhs, vec128i(0xFFFFFFFF, 0, 0, 0),
       vec128i(0xFFFFFFFF, 0, 0, 0), kZero, vec128i(0xFFFFFFFF, 0, 0, 0), 1},
  };
  return cases;
}

vec128_t Vscr(uint32_t sat) { return vec128i(0, 0, 0, 0x00010000 | sat); }

}  // namespace

TEST_CASE("VSCR_SAT_OF_EACH_INSTRUCTION", "[vscr]") {
  PpcCode code;
  PPCContext* ctx = code.context();
  for (const Case& test : ResultCases()) {
    INFO(test.name);
    ctx->v[kA] = test.a;
    ctx->v[kB] = test.b;
    ctx->v[kC] = test.c;
    ctx->v[kVscrIn] = Vscr(0);
    code.Run({MtVscr(kVscrIn), test.instruction, MfVscr(kVscrOut)});
    REQUIRE(ctx->v[kD] == test.result);
    REQUIRE(ctx->v[kVscrOut] == Vscr(test.sat));
  }
}

TEST_CASE("VSCR_SAT_VPKD3D128", "[vscr]") {
  struct PackCase {
    const char* name;
    uint32_t type;
    uint32_t mask;
    vec128_t source;
    uint32_t sat;
  };
  const PackCase cases[] = {
      {"SHORT_4 in range", 4, 2,
       vec128i(0x40400001, 0x40400002, 0x403FFFFF, 0x40400000), 0},
      {"SHORT_4 in an element the mask doesn't write", 4, 1,
       vec128i(0x40408000, 0x40400001, 0x40400002, 0x40400003), 1},
      {"SHORT_2 y", 1, 1, vec128i(0x40400001, 0x403F8000, 0, 0), 1},
      {"SHORT_2 has no field for z and w", 1, 1,
       vec128i(0x40400001, 0x40400002, 0, 0x3F800000), 0},
      {"SHORT_4 NaN", 4, 2,
       vec128i(0x7FC00000, 0x40400001, 0xFFC00000, 0x40400002), 0},
      {"D3DCOLOR", 0, 1,
       vec128i(0x40400000, 0x40400100, 0x40400001, 0x40400002), 1},
      {"D3DCOLOR NaN", 0, 1,
       vec128i(0x7FC00000, 0x40400001, 0x40400002, 0x40400003), 0},
      {"UINT_2101010 w", 2, 1,
       vec128i(0x40400001, 0x40400002, 0x40400003, 0x40400004), 1},
      {"ULONG_4202020 x", 6, 2,
       vec128i(0x40480000, 0x40400001, 0x40400002, 0x40400003), 1},
      {"FLOAT16_2", 3, 1,
       vec128i(0x7F7FFFFF, 0xFF7FFFFF, 0x7F800000, 0x00000001), 0},
  };
  PpcCode code;
  PPCContext* ctx = code.context();
  for (const PackCase& test : cases) {
    INFO(test.name);
    ctx->v[kA] = test.source;
    ctx->v[kVscrIn] = Vscr(0);
    code.Run({MtVscr(kVscrIn), Vpkd3d128(kD, kA, test.type, test.mask),
              MfVscr(kVscrOut)});
    REQUIRE(ctx->v[kVscrOut] == Vscr(test.sat));
  }
}

TEST_CASE("VSCR_SAT_IS_STICKY_UNTIL_MTVSCR", "[vscr]") {
  constexpr uint32_t vaddsws = VX(0x380, kD, kA, kB);
  constexpr uint32_t vaddsws_quiet = VX(0x380, 7, 8, 8);
  constexpr uint32_t vor_zero_over_result = VX(0x484, kD, 8, 8);
  PpcCode code;
  PPCContext* ctx = code.context();
  auto reset = [&]() {
    ctx->v[kA] = vec128i(0x7FFFFFFF, 0, 0, 0);
    ctx->v[kB] = vec128i(1, 0, 0, 0);
    ctx->v[8] = kZero;
    ctx->v[kVscrIn] = Vscr(0);
    ctx->v[kVscrOut] = kZero;
  };

  SECTION("an instruction that doesn't saturate keeps it") {
    reset();
    code.Run({MtVscr(kVscrIn), vaddsws, vaddsws_quiet, MfVscr(kVscrOut)});
    REQUIRE(ctx->v[kVscrOut] == Vscr(1));
  }
  SECTION("it outlives the function") {
    reset();
    code.Run({MtVscr(kVscrIn), vaddsws});
    code.Run({vaddsws_quiet, MfVscr(kVscrOut)});
    REQUIRE(ctx->v[kVscrOut] == Vscr(1));
  }
  SECTION("overwriting the result keeps it") {
    reset();
    code.Run({MtVscr(kVscrIn), vaddsws, vor_zero_over_result,
              MfVscr(kVscrOut)});
    REQUIRE(ctx->v[kD] == kZero);
    REQUIRE(ctx->v[kVscrOut] == Vscr(1));
  }
  SECTION("the result may replace an operand") {
    reset();
    code.Run({MtVscr(kVscrIn), VX(0x380, kA, kA, kB), MfVscr(kVscrOut)});
    REQUIRE(ctx->v[kA] == vec128i(0x7FFFFFFF, 0, 0, 0));
    REQUIRE(ctx->v[kVscrOut] == Vscr(1));
  }
  SECTION("mtvscr clears and sets it") {
    reset();
    ctx->v[11] = Vscr(1);
    code.Run({MtVscr(kVscrIn), vaddsws, MtVscr(kVscrIn), MfVscr(kVscrOut)});
    REQUIRE(ctx->v[kVscrOut] == Vscr(0));
    code.Run({MtVscr(11), vaddsws_quiet, MfVscr(kVscrOut)});
    REQUIRE(ctx->v[kVscrOut] == Vscr(1));
    code.Run({MtVscr(kVscrIn), MfVscr(kVscrOut)});
    REQUIRE(ctx->v[kVscrOut] == Vscr(0));
  }
  SECTION("a loop accumulates it") {
    reset();
    // Saturates in the second of three iterations.
    ctx->v[kD] = vec128i(0x7FFFFFFE, 0, 0, 0);
    code.Run({MtVscr(kVscrIn),
              0x38600003u,               // li r3, 3
              0x7C6903A6u,               // mtctr r3
              VX(0x380, kD, kD, kB),     // loop: vaddsws v4, v4, v5
              0x4200FFFCu,               // bdnz loop
              MfVscr(kVscrOut)});
    REQUIRE(ctx->v[kD] == vec128i(0x7FFFFFFF, 0, 0, 0));
    REQUIRE(ctx->v[kVscrOut] == Vscr(1));
    // None of the three does.
    ctx->v[kD] = vec128i(1, 0, 0, 0);
    code.Run({MtVscr(kVscrIn), 0x38600003u, 0x7C6903A6u,
              VX(0x380, kD, kD, kB), 0x4200FFFCu, MfVscr(kVscrOut)});
    REQUIRE(ctx->v[kD] == vec128i(4, 0, 0, 0));
    REQUIRE(ctx->v[kVscrOut] == Vscr(0));
  }
}
