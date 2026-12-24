/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/cpu/testing/util.h"

#include <cmath>
#include <cstring>
#include <functional>
#include <vector>

using namespace xe;
using namespace xe::cpu;
using namespace xe::cpu::hir;
using namespace xe::cpu::testing;
using xe::cpu::ppc::PPCContext;

// =============================================================================
// FPCR isolation: VMX vector float ops must not leak their FPCR state into
// subsequent scalar FP operations.
//
// The bug: without scoped FPCR save/restore, a VMX op sets FPCR to
// round-to-nearest + flush-to-zero, and that state persists into the next
// scalar FP op — overriding whatever rounding mode the scalar path expects.
// =============================================================================

TEST_CASE("VMX_FPCR_DOES_NOT_LEAK_INTO_SCALAR", "[backend]") {
  // Strategy:
  //   1. SET_ROUNDING_MODE to toward-positive-infinity (mode 2)
  //   2. Do a VMX vector float add (internally sets FPCR to RN + FZ)
  //   3. Do a scalar float add of 1.0 + 2^-24
  //   4. If FPCR leaked, the scalar add uses round-to-nearest → result = 1.0
  //      If FPCR was properly restored, it uses toward-+inf → result > 1.0
  TestFunction test([](HIRBuilder& b) {
    // Set scalar rounding to toward +infinity.
    b.SetRoundingMode(b.LoadConstantInt32(2));

    // VMX vector float add — this touches FPCR internally.
    StoreVR(b, 3, b.VectorAdd(LoadVR(b, 4), LoadVR(b, 5), FLOAT32_TYPE));

    // Now do a scalar float add. If FPCR leaked, this will round-to-nearest.
    auto a = b.Convert(LoadFPR(b, 6), FLOAT32_TYPE);
    auto c = b.Convert(LoadFPR(b, 7), FLOAT32_TYPE);
    auto sum = b.Add(a, c);
    StoreFPR(b, 3, b.Convert(sum, FLOAT64_TYPE));

    b.Return();
  });
  test.Run(
      [](PPCContext* ctx) {
        // Vector inputs — just normal values, we don't care about the result.
        ctx->v[4] = vec128f(1.0f, 2.0f, 3.0f, 4.0f);
        ctx->v[5] = vec128f(5.0f, 6.0f, 7.0f, 8.0f);
        // Scalar inputs: 1.0 + 2^-24 — rounds differently under different
        // modes.
        ctx->f[6] = 1.0;
        ctx->f[7] = std::ldexp(1.0, -24);
      },
      [&test](PPCContext* ctx) {
        auto result = static_cast<float>(ctx->f[3]);
        // Under toward-+infinity, 1.0f + 2^-24 rounds UP to nextafter(1.0f).
        // Under round-to-nearest, it rounds to 1.0f (ties to even).
        float expected = std::nextafterf(1.0f, 2.0f);
        REQUIRE(result == expected);
        // Reset rounding mode for subsequent tests.
        test.processors[0]->backend()->SetGuestRoundingMode(ctx, 0);
      });
}

TEST_CASE("VMX_FPCR_DOES_NOT_LEAK_INTO_SCALAR_MULTIPLE_OPS", "[backend]") {
  // Same idea but with two consecutive VMX vector float adds before the
  // scalar op, to verify FPCR is restored after each one.
  TestFunction test([](HIRBuilder& b) {
    b.SetRoundingMode(b.LoadConstantInt32(2));  // toward +inf

    // Two VMX vector float adds back to back.
    StoreVR(b, 3, b.VectorAdd(LoadVR(b, 4), LoadVR(b, 5), FLOAT32_TYPE));
    StoreVR(b, 6, b.VectorAdd(LoadVR(b, 4), LoadVR(b, 3), FLOAT32_TYPE));

    // Scalar add — must still use toward-+inf.
    auto a = b.Convert(LoadFPR(b, 6), FLOAT32_TYPE);
    auto c = b.Convert(LoadFPR(b, 7), FLOAT32_TYPE);
    auto sum = b.Add(a, c);
    StoreFPR(b, 3, b.Convert(sum, FLOAT64_TYPE));

    b.Return();
  });
  test.Run(
      [](PPCContext* ctx) {
        ctx->v[4] = vec128f(1.0f, 2.0f, 3.0f, 4.0f);
        ctx->v[5] = vec128f(5.0f, 6.0f, 7.0f, 8.0f);
        ctx->f[6] = 1.0;
        ctx->f[7] = std::ldexp(1.0, -24);
      },
      [&test](PPCContext* ctx) {
        auto result = static_cast<float>(ctx->f[3]);
        float expected = std::nextafterf(1.0f, 2.0f);
        REQUIRE(result == expected);
        test.processors[0]->backend()->SetGuestRoundingMode(ctx, 0);
      });
}

#if XE_ARCH_ARM64
// =============================================================================
// a64_fpcr_vmx_by_op: which functions the FPCR tracker takes for ones that can
// be in the VMX mode at a loop header.
// =============================================================================

DECLARE_bool(a64_fpcr_vmx_by_op);

namespace {

struct ScopedFpcrByOp {
  explicit ScopedFpcrByOp(bool value) : previous(cvars::a64_fpcr_vmx_by_op) {
    cvars::a64_fpcr_vmx_by_op = value;
  }
  ~ScopedFpcrByOp() { cvars::a64_fpcr_vmx_by_op = previous; }
  bool previous;
};

struct FpcrLoopResult {
  double scalar;
  vec128_t vector;
  uint32_t fpcr_writes;
};

// for (r3 = 2; r3; --r3) { f3 = f6 + f7 as floats, v3 = op(v4, v5) }, with the
// scalar rounding toward +infinity. The second scalar add runs after the op.
FpcrLoopResult RunFpcrLoop(
    bool by_op, const std::function<Value*(HIRBuilder&, Value*, Value*)>& op) {
  ScopedFpcrByOp scoped(by_op);
  TestFunction test([&op](HIRBuilder& b) {
    Label* loop = b.NewLabel();
    b.Branch(loop);
    b.MarkLabel(loop);
    StoreFPR(b, 3,
             b.Convert(b.Add(b.Convert(LoadFPR(b, 6), FLOAT32_TYPE),
                             b.Convert(LoadFPR(b, 7), FLOAT32_TYPE)),
                       FLOAT64_TYPE));
    Value* result = op(b, LoadVR(b, 4), LoadVR(b, 5));
    if (result->type == VEC128_TYPE) {
      StoreVR(b, 3, result);
    } else {
      b.StoreContext(offsetof(PPCContext, v) + 3 * 16, result);
    }
    Value* left = b.Sub(LoadGPR(b, 3), b.LoadConstantInt64(1));
    StoreGPR(b, 3, left);
    b.BranchTrue(left, loop);
    b.Return();
  });
  FpcrLoopResult out = {};
  test.Run(
      [&test](PPCContext* ctx) {
        test.processors[0]->backend()->SetGuestRoundingMode(ctx, 2);
        ctx->r[3] = 2;
        ctx->v[3] = vec128i(0);
        ctx->v[4] = vec128f(1.0f, 2.5f, 3.0f, 4.0f);
        ctx->v[5] = vec128f(5.0f, 6.0f, 0.5f, 8.0f);
        ctx->f[6] = 1.0;
        ctx->f[7] = std::ldexp(1.0, -24);
      },
      [&](PPCContext* ctx) {
        out.scalar = ctx->f[3];
        out.vector = ctx->v[3];
        test.processors[0]->backend()->SetGuestRoundingMode(ctx, 0);
      });
  auto* function = static_cast<GuestFunction*>(
      test.processors[0]->ResolveFunction(0x80000000));
  const uint8_t* code = function->machine_code();
  for (size_t n = 0; n + 4 <= function->machine_code_length(); n += 4) {
    uint32_t word;
    std::memcpy(&word, code + n, sizeof(word));
    // msr FPCR, Xt
    out.fpcr_writes += (word & 0xFFFFFFE0u) == 0xD51B4400u;
  }
  return out;
}

struct FpcrLoopOp {
  const char* name;
  bool enters_vmx_mode;
  std::function<Value*(HIRBuilder&, Value*, Value*)> build;
};

const std::vector<FpcrLoopOp>& FpcrLoopOps() {
#define XE_FPCR_OP(name, enters, expr)                                       \
  {                                                                          \
    name, enters, [](HIRBuilder& b, Value* x, Value* y) -> Value* {          \
      (void)y;                                                               \
      return expr;                                                           \
    }                                                                        \
  }
  static const std::vector<FpcrLoopOp> ops = {
      XE_FPCR_OP("add", true, b.Add(x, y)),
      XE_FPCR_OP("sub", true, b.Sub(x, y)),
      XE_FPCR_OP("mul", true, b.Mul(x, y)),
      XE_FPCR_OP("div", true, b.Div(x, y)),
      XE_FPCR_OP("vector_add.f32", true, b.VectorAdd(x, y, FLOAT32_TYPE)),
      XE_FPCR_OP("vector_sub.f32", true, b.VectorSub(x, y, FLOAT32_TYPE)),
      XE_FPCR_OP("max", true, b.Max(x, y)),
      XE_FPCR_OP("min", true, b.Min(x, y)),
      XE_FPCR_OP("vector_max.f32", true, b.VectorMax(x, y, FLOAT32_TYPE)),
      XE_FPCR_OP("vector_min.f32", true, b.VectorMin(x, y, FLOAT32_TYPE)),
      XE_FPCR_OP("neg", true, b.Neg(x)),
      XE_FPCR_OP("abs", true, b.Abs(x)),
      XE_FPCR_OP("round", true, b.Round(x, ROUND_TO_NEAREST)),
      XE_FPCR_OP("sqrt", true, b.Sqrt(x)),
      XE_FPCR_OP("rsqrt", true, b.RSqrt(x)),
      XE_FPCR_OP("recip", true, b.Recip(x)),
      XE_FPCR_OP("pow2", true, b.Pow2(x)),
      XE_FPCR_OP("log2", true, b.Log2(x)),
      XE_FPCR_OP("mul_add", true, b.MulAdd(x, y, x)),
      XE_FPCR_OP("mul_sub", true, b.MulSub(x, y, x)),
      XE_FPCR_OP("dot_product_3", true, b.DotProduct3(x, y)),
      XE_FPCR_OP("dot_product_4", true, b.DotProduct4(x, y)),
      XE_FPCR_OP("convert_i2f", true, b.VectorConvertI2F(x)),
      XE_FPCR_OP("convert_f2i", true, b.VectorConvertF2I(x)),
      XE_FPCR_OP("compare_eq.f32", true, b.VectorCompareEQ(x, y, FLOAT32_TYPE)),
      XE_FPCR_OP("compare_sgt.f32", true,
                 b.VectorCompareSGT(x, y, FLOAT32_TYPE)),
      XE_FPCR_OP("compare_sge.f32", true,
                 b.VectorCompareSGE(x, y, FLOAT32_TYPE)),
      XE_FPCR_OP("load and store", false, x),
      XE_FPCR_OP("byte_swap", false, b.ByteSwap(x)),
      XE_FPCR_OP("xor", false, b.Xor(x, y)),
      XE_FPCR_OP("swizzle", false,
                 b.Swizzle(x, FLOAT32_TYPE,
                           MakeSwizzleMask(3, 2, 1, 0))),
      XE_FPCR_OP("vector_add.i32", false, b.VectorAdd(x, y, INT32_TYPE)),
      XE_FPCR_OP("vector_sub.i16", false, b.VectorSub(x, y, INT16_TYPE)),
      XE_FPCR_OP("vector_max.i32", false, b.VectorMax(x, y, INT32_TYPE)),
      XE_FPCR_OP("vector_min.i8", false, b.VectorMin(x, y, INT8_TYPE)),
      XE_FPCR_OP("compare_eq.i32", false, b.VectorCompareEQ(x, y, INT32_TYPE)),
      XE_FPCR_OP("compare_sgt.i16", false,
                 b.VectorCompareSGT(x, y, INT16_TYPE)),
  };
#undef XE_FPCR_OP
  return ops;
}

}  // namespace

TEST_CASE("VMX_FPCR_BY_OP_LOOP", "[backend]") {
  const double rounded_up = std::nextafterf(1.0f, 2.0f);
  for (const FpcrLoopOp& op : FpcrLoopOps()) {
    INFO(op.name);
    const FpcrLoopResult any = RunFpcrLoop(false, op.build);
    const FpcrLoopResult by_op = RunFpcrLoop(true, op.build);
    // A VMX mode left on at the loop header rounds to nearest: 1.0.
    CHECK(any.scalar == rounded_up);
    CHECK(by_op.scalar == rounded_up);
    CHECK(any.vector == by_op.vector);
    CHECK(any.fpcr_writes > 0);
    // The same code for an op that enters the VMX mode: one missing from the
    // list would go back to the Fpu mode right after itself instead of at the
    // loop header.
    CHECK(by_op.fpcr_writes == (op.enters_vmx_mode ? any.fpcr_writes : 0));
  }
}
#endif  // XE_ARCH_ARM64
