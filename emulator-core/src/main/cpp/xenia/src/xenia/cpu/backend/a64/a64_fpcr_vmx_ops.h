/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_CPU_BACKEND_A64_A64_FPCR_VMX_OPS_H_
#define XENIA_CPU_BACKEND_A64_A64_FPCR_VMX_OPS_H_

#include <cstdint>

#include "xenia/cpu/hir/instr.h"
#include "xenia/cpu/hir/opcodes.h"

namespace xe {
namespace cpu {
namespace backend {
namespace a64 {

// Whether [i] can switch the host FPCR to the VMX mode (EmitWithVmxFpcr /
// ChangeFpcrMode(FPCRMode::Vmx)). Only the VMX floating-point arithmetic,
// conversions, compares, max/min and estimate ops do: a function whose only
// VEC128 traffic is loads, stores, byte swaps, permutes or integer vector ops
// never leaves the FPU mode, so treating it as a VMX-capable function would
// only make loop headers and merges untracked and emit needless `msr FPCR`
// writes (an expensive system-register write on Oryon) before calls and
// scalar FPU ops.
inline bool InstrRequiresVmxFpcr(const hir::Instr* i) {
  const auto* op = i->opcode;
  const bool v128_dest = i->dest && i->dest->type == hir::VEC128_TYPE;
  if (v128_dest && (op == &hir::OPCODE_NEG_info ||
                    op == &hir::OPCODE_ABS_info ||
                    op == &hir::OPCODE_MAX_info ||
                    op == &hir::OPCODE_MIN_info ||
                    op == &hir::OPCODE_ROUND_info ||
                    op == &hir::OPCODE_SQRT_info ||
                    op == &hir::OPCODE_MUL_ADD_info ||
                    op == &hir::OPCODE_MUL_SUB_info ||
                    op == &hir::OPCODE_POW2_info ||
                    op == &hir::OPCODE_LOG2_info ||
                    op == &hir::OPCODE_RSQRT_info ||
                    op == &hir::OPCODE_RECIP_info ||
                    op == &hir::OPCODE_ADD_info ||
                    op == &hir::OPCODE_SUB_info ||
                    op == &hir::OPCODE_MUL_info ||
                    op == &hir::OPCODE_DIV_info)) {
    return true;
  }
  if (op == &hir::OPCODE_VECTOR_CONVERT_I2F_info ||
      op == &hir::OPCODE_VECTOR_CONVERT_F2I_info ||
      op == &hir::OPCODE_DOT_PRODUCT_3_info ||
      op == &hir::OPCODE_DOT_PRODUCT_4_info) {
    return true;
  }
  if (op == &hir::OPCODE_VECTOR_ADD_info ||
      op == &hir::OPCODE_VECTOR_SUB_info) {
    return (i->flags & 0xFF) == hir::FLOAT32_TYPE;
  }
  if (op == &hir::OPCODE_VECTOR_MAX_info ||
      op == &hir::OPCODE_VECTOR_MIN_info) {
    return (i->flags >> 8) == hir::FLOAT32_TYPE;
  }
  if (op == &hir::OPCODE_VECTOR_COMPARE_EQ_info ||
      op == &hir::OPCODE_VECTOR_COMPARE_SGT_info ||
      op == &hir::OPCODE_VECTOR_COMPARE_SGE_info ||
      op == &hir::OPCODE_VECTOR_COMPARE_UGT_info ||
      op == &hir::OPCODE_VECTOR_COMPARE_UGE_info) {
    return i->flags == hir::FLOAT32_TYPE;
  }
  return false;
}

// Whether [i] reads or writes a VEC128 at all: what decides without
// a64_fpcr_vmx_by_op, as in xenia-edge.
inline bool InstrTouchesVec128(const hir::Instr* i) {
  if (i->dest && i->dest->type == hir::VEC128_TYPE) {
    return true;
  }
  const uint32_t sig = i->opcode->signature;
  const hir::Instr::Op* ops[3] = {&i->src1, &i->src2, &i->src3};
  for (int k = 0; k < 3; ++k) {
    const auto t =
        static_cast<hir::OpcodeSignatureType>((sig >> (3 * (k + 1))) & 0x7);
    if (t == hir::OPCODE_SIG_TYPE_V && ops[k]->value &&
        ops[k]->value->type == hir::VEC128_TYPE) {
      return true;
    }
  }
  return false;
}

}  // namespace a64
}  // namespace backend
}  // namespace cpu
}  // namespace xe

#endif  // XENIA_CPU_BACKEND_A64_A64_FPCR_VMX_OPS_H_
