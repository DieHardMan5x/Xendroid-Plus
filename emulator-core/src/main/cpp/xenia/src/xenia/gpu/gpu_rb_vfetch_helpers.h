/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_GPU_RB_VFETCH_HELPERS_H_
#define XENIA_GPU_GPU_RB_VFETCH_HELPERS_H_

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace xe {
namespace gpu {
namespace rb_vfetch {

// -----------------------------------------------------------------------------
// 1. Exact Normalized Vertex Fetch (49a63c978 + kNoZero signed RF mode).
// -----------------------------------------------------------------------------

// Returns the magnitude bit width used by NormalizedToFloat: signed
// kZeroClampMinusOne normalizes a (width - 1)-bit magnitude against
// 2^(width - 1) - 1, while unsigned and signed kNoZero normalize a width-bit
// magnitude (|2*v + 1| for kNoZero) against 2^width - 1.
inline constexpr uint32_t GetNormalizedMagnitudeBits(uint32_t width,
                                                     bool is_signed,
                                                     bool is_signed_no_zero) {
  return (is_signed && !is_signed_no_zero) ? (width - 1u) : width;
}

// Pre-computes bit-exact mantissa repeat parameters for NormalizedToFloat.
inline constexpr void ComputeNormalizedRepeatParams(
    uint32_t bits, uint32_t& magnitude_max_out, uint32_t& msb_max_out,
    uint32_t& exponent_bias_out, uint32_t& repeat_multiplier_out,
    uint32_t& repeat_shift_out) {
  magnitude_max_out = UINT32_MAX >> (32u - bits);
  msb_max_out = bits - 1u;
  exponent_bias_out = 126u - bits;
  int32_t shift = 24 - int32_t(bits);
  repeat_multiplier_out = 0;
  for (; shift >= 0; shift -= int32_t(bits)) {
    repeat_multiplier_out |= UINT32_C(1) << shift;
  }
  repeat_shift_out = uint32_t(-shift);
}

// -----------------------------------------------------------------------------
// 2. 7e3 Alpha Truncation (b9a1c0b7e) & Raw Resolve Copy (e4254f50f).
// -----------------------------------------------------------------------------

inline constexpr float kSevenE3MaxRgb = 31.875f;
inline constexpr float kSevenE3AlphaSteps = 3.0f;
inline constexpr float kSevenE3AlphaStepInv = 1.0f / 3.0f;

// Raw resolve copy optimization from e4254f50f.
inline constexpr bool ShouldUseRawResolveCopy(uint32_t copy_command,
                                              uint32_t dest_bits_per_pixel,
                                              bool source_is_64bpp) {
  // xenos::CopyCommand::kRaw == 3
  return copy_command == 3u &&
         dest_bits_per_pixel == (source_is_64bpp ? 64u : 32u);
}

// -----------------------------------------------------------------------------
// 3. Resolution Scale Texel Fraction & Guest Pixel Center Parameters
//    (cf9e44bbb + a5a0d29ea).
// -----------------------------------------------------------------------------

inline constexpr float kGuestPixelCenterHalfOffset = 0.5f;
inline constexpr float kHostPixelTexelFractionTolerance = 1.0f / 64.0f;

inline constexpr float ComputeScaledAxisInv(uint32_t axis_scale) {
  return 1.0f / static_cast<float>(axis_scale);
}

// -----------------------------------------------------------------------------
// 4. Standalone Xenos Ucode Backward Dataflow Helpers (no external link deps)
// -----------------------------------------------------------------------------

namespace detail {

// Control flow opcodes (matching xenos/ucode.h).
inline constexpr bool IsCfExec(uint32_t opc) {
  return (opc >= 1u && opc <= 6u) || opc == 13u || opc == 14u;
}
inline constexpr bool IsCfExecEnd(uint32_t opc) {
  return opc == 2u || opc == 4u || opc == 6u || opc == 14u;
}

// Fetch opcodes.
inline constexpr uint32_t kFetchVertex = 0u;
inline constexpr uint32_t kFetchTexture = 1u;
inline constexpr uint32_t kFetchDim2D = 1u;

// ALU Vector opcodes.
inline constexpr uint32_t kVecFrc = 8u;
inline constexpr uint32_t kVecTrunc = 9u;
inline constexpr uint32_t kVecFloor = 10u;
inline constexpr uint32_t kVecMad = 11u;
inline constexpr uint32_t kVecCndEq = 12u;
inline constexpr uint32_t kVecCndGe = 13u;
inline constexpr uint32_t kVecCndGt = 14u;
inline constexpr uint32_t kVecDp4 = 15u;
inline constexpr uint32_t kVecDp3 = 16u;
inline constexpr uint32_t kVecDp2Add = 17u;
inline constexpr uint32_t kVecCube = 18u;
inline constexpr uint32_t kVecMax4 = 19u;
inline constexpr uint32_t kVecSetpEqPush = 20u;
inline constexpr uint32_t kVecSetpNePush = 21u;
inline constexpr uint32_t kVecSetpGtPush = 22u;
inline constexpr uint32_t kVecSetpGePush = 23u;
inline constexpr uint32_t kVecKillEq = 24u;
inline constexpr uint32_t kVecKillGt = 25u;
inline constexpr uint32_t kVecKillGe = 26u;
inline constexpr uint32_t kVecKillNe = 27u;
inline constexpr uint32_t kVecDst = 28u;
inline constexpr uint32_t kVecMaxA = 29u;

// ALU Scalar opcodes.
inline constexpr uint32_t kScAdds = 0u;
inline constexpr uint32_t kScAddsPrev = 1u;
inline constexpr uint32_t kScMuls = 2u;
inline constexpr uint32_t kScMulsPrev = 3u;
inline constexpr uint32_t kScMulsPrev2 = 4u;
inline constexpr uint32_t kScMaxs = 5u;
inline constexpr uint32_t kScMins = 6u;
inline constexpr uint32_t kScMaxAs = 23u;
inline constexpr uint32_t kScMaxAsf = 24u;
inline constexpr uint32_t kScSubs = 25u;
inline constexpr uint32_t kScSubsPrev = 26u;
inline constexpr uint32_t kScSetpClr = 33u;
inline constexpr uint32_t kScMulsc0 = 42u;
inline constexpr uint32_t kScSubsc1 = 47u;
inline constexpr uint32_t kScRetainPrev = 50u;

inline constexpr uint32_t GetAluVectorOperandCount(uint32_t op) {
  switch (op) {
    case kVecFrc:
    case kVecTrunc:
    case kVecFloor:
    case kVecMax4:
      return 1u;
    case kVecMad:
    case kVecCndEq:
    case kVecCndGe:
    case kVecCndGt:
    case kVecDp2Add:
      return 3u;
    default:
      return 2u;
  }
}

inline constexpr uint32_t GetAluVectorNeededSrcComponents(
    uint32_t op, uint32_t src_index, uint32_t used_result_comps) {
  switch (op) {
    case kVecDp4:
    case kVecMax4:
    case kVecCube:
    case kVecKillEq:
    case kVecKillGt:
    case kVecKillGe:
    case kVecKillNe:
      return used_result_comps ? 0b1111u : 0u;
    case kVecDp3:
      return used_result_comps ? 0b0111u : 0u;
    case kVecDp2Add:
      return used_result_comps ? (src_index == 3u ? 0b0001u : 0b0011u) : 0u;
    case kVecSetpEqPush:
    case kVecSetpNePush:
    case kVecSetpGtPush:
    case kVecSetpGePush:
      return used_result_comps ? 0b1001u : 0b1000u;
    case kVecDst:
      if (src_index == 1u) {
        return used_result_comps & 0b0110u;
      }
      if (src_index == 2u) {
        return used_result_comps & 0b1010u;
      }
      return 0u;
    case kVecMaxA:
      return src_index == 1u ? (used_result_comps | 0b1000u)
                             : used_result_comps;
    default:
      return used_result_comps;
  }
}

inline constexpr uint32_t GetAluScalarOperandCount(
    uint32_t op, bool& is_two_component_out, bool& is_const_temp_pair_out) {
  is_two_component_out = false;
  is_const_temp_pair_out = false;
  if (op == kScRetainPrev || op == kScSetpClr) {
    return 0u;
  }
  if (op >= kScMulsc0 && op <= kScSubsc1) {
    is_const_temp_pair_out = true;
    return 2u;
  }
  if (op == kScAdds || op == kScMuls || op == kScMulsPrev2 || op == kScMaxs ||
      op == kScMins || op == kScMaxAs || op == kScMaxAsf || op == kScSubs) {
    is_two_component_out = true;
    return 1u;
  }
  return 1u;
}

inline constexpr uint32_t GetSwizzledComp(uint32_t swiz, uint32_t comp) {
  return ((swiz >> (2u * comp)) + comp) & 3u;
}

struct ExecBlockInfo {
  uint32_t cf_index = 0;
  uint32_t address = 0;
  uint32_t count = 0;
  uint32_t sequence = 0;
  bool ends_shader = false;
};

inline void CollectExecBlocks(const uint32_t* ucode_dwords,
                              size_t ucode_dword_count,
                              std::vector<ExecBlockInfo>& execs_out) {
  execs_out.clear();
  if (!ucode_dwords || ucode_dword_count < 3u) {
    return;
  }
  const uint32_t total_slots = static_cast<uint32_t>(ucode_dword_count / 3u);
  uint32_t cf_bound = std::min<uint32_t>(total_slots * 2u, 4096u);
  for (uint32_t cf_pair = 0; (cf_pair * 2u) < cf_bound && cf_pair < total_slots;
       ++cf_pair) {
    const uint32_t d0 = ucode_dwords[cf_pair * 3u + 0u];
    const uint32_t d1 = ucode_dwords[cf_pair * 3u + 1u];
    const uint32_t d2 = ucode_dwords[cf_pair * 3u + 2u];
    const uint32_t w0_arr[2] = {d0, (d1 >> 16) | (d2 << 16)};
    const uint32_t w1_arr[2] = {d1 & 0xFFFFu, d2 >> 16};
    for (uint32_t s = 0; s < 2u; ++s) {
      if ((cf_pair * 2u + s) >= cf_bound) {
        break;
      }
      const uint32_t opc = (w1_arr[s] >> 12) & 0xFu;
      if (IsCfExec(opc)) {
        const uint32_t addr = w0_arr[s] & 0xFFFu;
        if (addr > 0u && addr < cf_bound) {
          cf_bound = addr;
        }
        ExecBlockInfo info;
        info.cf_index = cf_pair * 2u + s;
        info.address = addr;
        info.count = (w0_arr[s] >> 12) & 0x7u;
        info.sequence = (w0_arr[s] >> 16) & 0xFFFu;
        info.ends_shader = IsCfExecEnd(opc);
        execs_out.push_back(info);
      }
    }
  }
}

inline void PropagateAluBackward(const uint32_t* alu_dwords,
                                 std::array<uint8_t, 64>& reg_masks,
                                 bool& prev_scalar_live_inout,
                                 bool& changed_out) {
  const uint32_t d0 = alu_dwords[0];
  const uint32_t d1 = alu_dwords[1];
  const uint32_t d2 = alu_dwords[2];

  const uint32_t vec_dst = d0 & 0x3Fu;
  const bool vec_dst_rel = ((d0 >> 6) & 1u) != 0;
  const uint32_t sca_dst = (d0 >> 8) & 0x3Fu;
  const bool sca_dst_rel = ((d0 >> 14) & 1u) != 0;
  const bool is_export = ((d0 >> 15) & 1u) != 0;
  const uint32_t raw_vec_mask = (d0 >> 16) & 0xFu;
  const uint32_t raw_sca_mask = (d0 >> 20) & 0xFu;
  const uint32_t sca_opc = (d0 >> 26) & 0x3Fu;
  const uint32_t vec_opc = (d2 >> 24) & 0x1Fu;

  const uint32_t vec_mask = is_export ? (raw_vec_mask & ~raw_sca_mask)
                                      : raw_vec_mask;
  const uint32_t sca_mask = is_export ? (raw_sca_mask & ~raw_vec_mask)
                                      : raw_sca_mask;

  const uint32_t src_regs[3] = {(d2 >> 16) & 0xFFu, (d2 >> 8) & 0xFFu,
                                d2 & 0xFFu};
  const bool src_is_temp[3] = {((d2 >> 31) & 1u) != 0, ((d2 >> 30) & 1u) != 0,
                               ((d2 >> 29) & 1u) != 0};
  const uint32_t src_swiz[3] = {(d1 >> 16) & 0xFFu, (d1 >> 8) & 0xFFu,
                                d1 & 0xFFu};

  uint8_t vec_live = 0;
  if (!is_export && !vec_dst_rel && vec_dst < 64u) {
    vec_live = reg_masks[vec_dst] & static_cast<uint8_t>(vec_mask);
  }
  uint8_t sca_live = 0;
  if (!is_export && !sca_dst_rel && sca_dst < 64u) {
    sca_live = reg_masks[sca_dst] & static_cast<uint8_t>(sca_mask);
  }

  if (vec_live) {
    const uint32_t vec_op_count = GetAluVectorOperandCount(vec_opc);
    for (uint32_t op_i = 1; op_i <= vec_op_count; ++op_i) {
      const uint32_t idx = op_i - 1u;
      if (!src_is_temp[idx]) {
        continue;
      }
      const uint32_t needed_comps =
          GetAluVectorNeededSrcComponents(vec_opc, op_i, vec_live);
      if (!needed_comps) {
        continue;
      }
      const uint32_t reg_idx = src_regs[idx] & 0x3Fu;
      if (reg_idx >= 64u) {
        continue;
      }
      const uint32_t swiz = src_swiz[idx];
      for (uint32_t c = 0; c < 4u; ++c) {
        if (needed_comps & (1u << c)) {
          const uint32_t src_c = GetSwizzledComp(swiz, c);
          const uint8_t bit = static_cast<uint8_t>(1u << src_c);
          if ((reg_masks[reg_idx] & bit) == 0) {
            reg_masks[reg_idx] |= bit;
            changed_out = true;
          }
        }
      }
    }
  }

  const bool need_scalar_ops = (sca_live != 0) || prev_scalar_live_inout;
  if (need_scalar_ops) {
    bool two_comp = false;
    bool const_temp_pair = false;
    const uint32_t sca_op_count =
        GetAluScalarOperandCount(sca_opc, two_comp, const_temp_pair);
    if (const_temp_pair) {
      const uint32_t r_idx = (sca_opc & 1u) | ((src_is_temp[2] ? 1u : 0u) << 1) |
                             (src_swiz[2] & 0x3Cu);
      if (r_idx < 64u && (reg_masks[r_idx] & 0b0001u) == 0) {
        reg_masks[r_idx] |= 0b0001u;
        changed_out = true;
      }
    } else if (sca_op_count == 1u && src_is_temp[2]) {
      const uint32_t r_idx = src_regs[2] & 0x3Fu;
      if (r_idx < 64u) {
        const uint32_t swiz = src_swiz[2];
        const uint32_t c0 = GetSwizzledComp(swiz, 3u);
        uint8_t mask = static_cast<uint8_t>(1u << c0);
        if (two_comp) {
          const uint32_t c1 = GetSwizzledComp(swiz, 0u);
          mask |= static_cast<uint8_t>(1u << c1);
        }
        if ((reg_masks[r_idx] & mask) != mask) {
          reg_masks[r_idx] |= mask;
          changed_out = true;
        }
      }
    }
    const bool reads_prev = (sca_opc == kScAddsPrev || sca_opc == kScMulsPrev ||
                             sca_opc == kScMulsPrev2 ||
                             sca_opc == kScSubsPrev ||
                             sca_opc == kScRetainPrev);
    if (sca_opc != kScRetainPrev) {
      prev_scalar_live_inout = reads_prev;
    }
  }
}

}  // namespace detail

// Computes per-register component masks (bits 0..3 = xyzw) of guest PS input
// interpolators that can flow into any vertex fetch index operand (a5a0d29ea).
inline bool AnalyzePixelShaderVertexFetchInterpolators(
    const uint32_t* ucode_dwords, size_t ucode_dword_count,
    std::array<uint8_t, 64>& out_entry_components) {
  out_entry_components.fill(0);
  if (!ucode_dwords || ucode_dword_count < 3u) {
    return false;
  }
  const uint32_t total_slots = static_cast<uint32_t>(ucode_dword_count / 3u);
  std::vector<detail::ExecBlockInfo> execs;
  detail::CollectExecBlocks(ucode_dwords, ucode_dword_count, execs);
  if (execs.empty()) {
    return false;
  }

  std::array<uint8_t, 64> reg_masks{};
  bool has_vfetch = false;
  for (const auto& exec : execs) {
    for (uint32_t i = 0; i < exec.count && i < 6u; ++i) {
      const uint32_t addr = exec.address + i;
      if (addr >= total_slots) {
        continue;
      }
      if (((exec.sequence >> (i * 2u)) & 0b01u) == 0) {
        continue;
      }
      const uint32_t* f = ucode_dwords + addr * 3u;
      const uint32_t f_opc = f[0] & 0x1Fu;
      const uint32_t f_src = (f[0] >> 5) & 0x3Fu;
      const uint32_t f_swiz = (f[0] >> 30) & 0x3u;
      const bool is_mini = ((f[1] >> 30) & 1u) != 0;
      const uint32_t stride = f[2] & 0xFFu;
      if (f_opc == detail::kFetchVertex && !is_mini && stride != 0u &&
          f_src < 64u) {
        reg_masks[f_src] |= static_cast<uint8_t>(1u << f_swiz);
        has_vfetch = true;
      }
    }
  }
  if (!has_vfetch) {
    return false;
  }

  bool changed = true;
  uint32_t pass = 0;
  constexpr uint32_t kMaxPasses = 16u;
  bool prev_scalar_live = false;
  while (changed && pass < kMaxPasses) {
    changed = false;
    ++pass;
    for (size_t e = execs.size(); e > 0; --e) {
      const auto& exec = execs[e - 1];
      for (uint32_t i = std::min<uint32_t>(exec.count, 6u); i > 0; --i) {
        const uint32_t slot = i - 1u;
        const uint32_t addr = exec.address + slot;
        if (addr >= total_slots) {
          continue;
        }
        const uint32_t* op_dwords = ucode_dwords + addr * 3u;
        const bool is_fetch = ((exec.sequence >> (slot * 2u)) & 0b01u) != 0;
        if (is_fetch) {
          const uint32_t f_opc = op_dwords[0] & 0x1Fu;
          const uint32_t f_src = (op_dwords[0] >> 5) & 0x3Fu;
          const bool f_src_rel = ((op_dwords[0] >> 11) & 1u) != 0;
          const uint32_t f_dst = (op_dwords[0] >> 12) & 0x3Fu;
          const bool f_dst_rel = ((op_dwords[0] >> 18) & 1u) != 0;
          if (f_opc == detail::kFetchVertex) {
            const uint32_t f_swiz = (op_dwords[0] >> 30) & 0x3u;
            const bool is_mini = ((op_dwords[1] >> 30) & 1u) != 0;
            const uint32_t stride = op_dwords[2] & 0xFFu;
            if (!is_mini && stride != 0u && f_src < 64u) {
              const uint8_t bit = static_cast<uint8_t>(1u << f_swiz);
              if ((reg_masks[f_src] & bit) == 0) {
                reg_masks[f_src] |= bit;
                changed = true;
              }
            }
          } else {
            if (!f_dst_rel && f_dst < 64u && reg_masks[f_dst] != 0 &&
                !f_src_rel && f_src < 64u) {
              const uint32_t swiz = (op_dwords[0] >> 26) & 0x3Fu;
              for (uint32_t c = 0; c < 3u; ++c) {
                const uint32_t sc = (swiz >> (c * 2u)) & 3u;
                const uint8_t bit = static_cast<uint8_t>(1u << sc);
                if ((reg_masks[f_src] & bit) == 0) {
                  reg_masks[f_src] |= bit;
                  changed = true;
                }
              }
            }
          }
          continue;
        }
        detail::PropagateAluBackward(op_dwords, reg_masks, prev_scalar_live,
                                     changed);
      }
    }
  }

  out_entry_components = reg_masks;
  return true;
}

// Determines which coordinate axes (bit 0 = X, bit 1 = Y) of the 2D texture
// fetch at |tfetch_instr_address| trace back to |param_gen_interpolator| X/Y.
inline uint32_t AnalyzeTextureFetchCoordinatePositionAxes(
    const uint32_t* ucode_dwords, size_t ucode_dword_count,
    uint32_t tfetch_instr_address, uint32_t param_gen_interpolator) {
  if (!ucode_dwords || ucode_dword_count < 3u ||
      param_gen_interpolator >= 64u) {
    return 0;
  }
  const uint32_t total_slots = static_cast<uint32_t>(ucode_dword_count / 3u);
  if (tfetch_instr_address >= total_slots) {
    return 0;
  }
  const uint32_t* tf = ucode_dwords + tfetch_instr_address * 3u;
  const uint32_t tf_src = (tf[0] >> 5) & 0x3Fu;
  const bool tf_src_rel = ((tf[0] >> 11) & 1u) != 0;
  if (tf_src >= 64u || tf_src_rel) {
    return 0;
  }

  std::vector<detail::ExecBlockInfo> execs;
  detail::CollectExecBlocks(ucode_dwords, ucode_dword_count, execs);
  if (execs.empty()) {
    return 0;
  }

  uint32_t result_axes = 0;
  const uint32_t src_swiz = (tf[0] >> 26) & 0x3Fu;
  for (uint32_t axis = 0; axis < 2u; ++axis) {
    const uint32_t coord_comp = (src_swiz >> (axis * 2u)) & 3u;
    std::array<uint8_t, 64> reg_masks{};
    reg_masks[tf_src] = static_cast<uint8_t>(1u << coord_comp);
    bool prev_scalar_live = false;
    bool changed = true;
    uint32_t pass = 0;
    constexpr uint32_t kMaxPasses = 16u;
    while (changed && pass < kMaxPasses) {
      changed = false;
      ++pass;
      for (size_t e = execs.size(); e > 0; --e) {
        const auto& exec = execs[e - 1];
        for (uint32_t i = std::min<uint32_t>(exec.count, 6u); i > 0; --i) {
          const uint32_t slot = i - 1u;
          const uint32_t addr = exec.address + slot;
          if (pass == 1u && addr >= tfetch_instr_address) {
            continue;
          }
          if (addr >= total_slots) {
            continue;
          }
          if (((exec.sequence >> (slot * 2u)) & 0b01u) != 0) {
            continue;
          }
          detail::PropagateAluBackward(ucode_dwords + addr * 3u, reg_masks,
                                       prev_scalar_live, changed);
        }
      }
    }
    const uint8_t axis_bit = static_cast<uint8_t>(1u << axis);
    if (reg_masks[param_gen_interpolator] & axis_bit) {
      result_axes |= axis_bit;
    }
  }
  return result_axes;
}

// Fast pre-scan over a pixel shader's EXEC blocks to determine whether any 2D
// texture fetch depends on the scaled PsParamGen position interpolator.
inline bool HasHostPixelTextureFetchCoord(const uint32_t* ucode_dwords,
                                          size_t ucode_dword_count,
                                          uint32_t param_gen_interpolator,
                                          uint32_t scale_x,
                                          uint32_t scale_y) {
  if (!ucode_dwords || ucode_dword_count < 3u ||
      param_gen_interpolator >= 64u || (scale_x <= 1u && scale_y <= 1u)) {
    return false;
  }
  const uint32_t axis_mask =
      (scale_x > 1u ? 0b01u : 0u) | (scale_y > 1u ? 0b10u : 0u);
  const uint32_t total_slots = static_cast<uint32_t>(ucode_dword_count / 3u);
  std::vector<detail::ExecBlockInfo> execs;
  detail::CollectExecBlocks(ucode_dwords, ucode_dword_count, execs);
  for (const auto& exec : execs) {
    for (uint32_t i = 0; i < exec.count && i < 6u; ++i) {
      const uint32_t addr = exec.address + i;
      if (addr >= total_slots) {
        continue;
      }
      if (((exec.sequence >> (i * 2u)) & 0b01u) == 0) {
        continue;
      }
      const uint32_t* tf = ucode_dwords + addr * 3u;
      const uint32_t tf_opc = tf[0] & 0x1Fu;
      const uint32_t tf_dim = (tf[2] >> 14) & 0x3u;
      if (tf_opc == detail::kFetchTexture && tf_dim == detail::kFetchDim2D) {
        const uint32_t axes = AnalyzeTextureFetchCoordinatePositionAxes(
            ucode_dwords, ucode_dword_count, addr, param_gen_interpolator);
        if (axes & axis_mask) {
          return true;
        }
      }
    }
  }
  return false;
}

}  // namespace rb_vfetch
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_GPU_RB_VFETCH_HELPERS_H_
