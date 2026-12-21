/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_CPU_PPC_VSCR_SAT_ELISION_H_
#define XENIA_CPU_PPC_VSCR_SAT_ELISION_H_

#include <cstdint>
#include <vector>

namespace xe {
namespace cpu {
namespace ppc {

// Backend instruction flags stored in hir::Instr::backend_flags to coordinate
// intra-block FPSR.QC clearing and sticky accumulation in the A64 backend.
inline constexpr uint16_t kVscrSatFlagClearQc = 1u << 0;
inline constexpr uint16_t kVscrSatFlagKeepQcSticky = 1u << 1;

enum class VscrSatEventKind : uint8_t {
  // A saturating vector op paired with DidSaturate + StoreSAT.
  kSatStore = 0,
  // An observable read of VSCR[SAT] or VSCR (LoadSAT / mfvscr), or a write to
  // VSCR (mtvscr). Forces preceding StoreSAT to be retained and resets chain.
  kReadOrReset = 1,
  // Control-flow / call / context-barrier boundary ending intra-block tracking.
  kBarrier = 2,
};

struct VscrSatEvent {
  VscrSatEventKind kind = VscrSatEventKind::kBarrier;
  // Optional index back into the caller's HIR instruction list.
  uint32_t token = 0;
  // True if ConstantPropagationPass could fold this op away (both inputs
  // constant) or if it uses FPSR.IOC rather than FPSR.QC directly.
  bool breaks_sticky_fusion = false;
};

struct VscrSatElisionEntry {
  uint32_t token = 0;
  bool elide_did_saturate_and_store = false;
  bool clear_qc_before_op = false;
  bool keep_qc_sticky = false;
};

struct VscrSatElisionPlan {
  std::vector<VscrSatElisionEntry> entries;
  uint32_t elided_count = 0;
  uint32_t surviving_count = 0;
};

// Pure-logic intra-block planner for redundant StoreSAT elision.
//
// In PowerPC AltiVec, VSCR[SAT] is sticky until mtvscr resets it, and in ARM64
// FPSR.QC (bit 27) is likewise hardware-sticky across NEON saturating ops.
// Within a single basic block, if multiple kSatStore events occur consecutively
// without any kReadOrReset or kBarrier in between:
//   - All intermediate StoreSAT + DidSaturate pairs except the last one in the
//     chain are redundant and marked elide_did_saturate_and_store = true.
//   - The first saturating op in the chain clears FPSR.QC (clear_qc_before_op).
//   - Subsequent ops in the same chain keep FPSR.QC sticky (keep_qc_sticky),
//     so the surviving final DidSaturate reads (sat_1 | sat_2 | ... | sat_k).
inline VscrSatElisionPlan PlanIntraBlockStoreSatElision(
    const std::vector<VscrSatEvent>& events) {
  VscrSatElisionPlan plan;
  std::vector<size_t> chain_indices;

  auto flush_chain = [&]() {
    if (chain_indices.empty()) {
      return;
    }
    const size_t n = chain_indices.size();
    for (size_t k = 0; k < n; ++k) {
      VscrSatElisionEntry& e = plan.entries[chain_indices[k]];
      const bool is_first = (k == 0);
      const bool is_last = (k + 1 == n);
      e.clear_qc_before_op = is_first;
      e.keep_qc_sticky = !is_first;
      e.elide_did_saturate_and_store = !is_last;
      if (e.elide_did_saturate_and_store) {
        ++plan.elided_count;
      } else {
        ++plan.surviving_count;
      }
    }
    chain_indices.clear();
  };

  for (const VscrSatEvent& ev : events) {
    if (ev.kind == VscrSatEventKind::kSatStore) {
      if (ev.breaks_sticky_fusion) {
        flush_chain();
        VscrSatElisionEntry entry;
        entry.token = ev.token;
        entry.clear_qc_before_op = true;
        entry.keep_qc_sticky = false;
        entry.elide_did_saturate_and_store = false;
        plan.entries.push_back(entry);
        ++plan.surviving_count;
        continue;
      }
      VscrSatElisionEntry entry;
      entry.token = ev.token;
      const size_t idx = plan.entries.size();
      plan.entries.push_back(entry);
      chain_indices.push_back(idx);
    } else {
      flush_chain();
    }
  }
  flush_chain();
  return plan;
}

}  // namespace ppc
}  // namespace cpu
}  // namespace xe

#endif  // XENIA_CPU_PPC_VSCR_SAT_ELISION_H_
