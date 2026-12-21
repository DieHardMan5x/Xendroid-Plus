// SPDX-License-Identifier: BSD-3-Clause
// Native C++20 unit & source-contract tests for Xendroid+ 0.6.0 VSCR[SAT]:
// intra-block StoreSAT elision planner + A64 FPSR.QC bit-27 tracking gated
// strictly on vscr_sat_observable() == true.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "xenia/cpu/ppc/vscr_sat_elision.h"

namespace {

namespace fs = std::filesystem;
using xe::cpu::ppc::PlanIntraBlockStoreSatElision;
using xe::cpu::ppc::VscrSatEvent;
using xe::cpu::ppc::VscrSatEventKind;

#define V060_VSCR_CHECK(cond)                                            \
  do {                                                                   \
    if (!(cond)) {                                                       \
      std::fprintf(stderr,                                               \
                   "v060_vscr_sat_elision_test failed (%s:%d): %s\n",    \
                   __FILE__, __LINE__, #cond);                           \
      std::abort();                                                      \
    }                                                                    \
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
  V060_VSCR_CHECK(false && "Could not locate worktree root");
  return {};
}

std::string ReadText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  V060_VSCR_CHECK(in.is_open());
  std::ostringstream ss;
  ss << in.rdbuf();
  std::string s = ss.str();
  s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
  return s;
}

void TestConsecutiveSatElisionChain() {
  std::vector<VscrSatEvent> events = {
      {VscrSatEventKind::kSatStore, 10, false},
      {VscrSatEventKind::kSatStore, 20, false},
      {VscrSatEventKind::kSatStore, 30, false},
      {VscrSatEventKind::kReadOrReset, 40, false},
  };
  const auto plan = PlanIntraBlockStoreSatElision(events);
  V060_VSCR_CHECK(plan.entries.size() == 3);
  V060_VSCR_CHECK(plan.elided_count == 2);
  V060_VSCR_CHECK(plan.surviving_count == 1);

  // First op clears QC, its StoreSAT is elided.
  V060_VSCR_CHECK(plan.entries[0].token == 10);
  V060_VSCR_CHECK(plan.entries[0].clear_qc_before_op);
  V060_VSCR_CHECK(!plan.entries[0].keep_qc_sticky);
  V060_VSCR_CHECK(plan.entries[0].elide_did_saturate_and_store);

  // Middle op keeps QC sticky, its StoreSAT is elided.
  V060_VSCR_CHECK(plan.entries[1].token == 20);
  V060_VSCR_CHECK(!plan.entries[1].clear_qc_before_op);
  V060_VSCR_CHECK(plan.entries[1].keep_qc_sticky);
  V060_VSCR_CHECK(plan.entries[1].elide_did_saturate_and_store);

  // Final op keeps QC sticky and survives to materialize StoreSAT for all 3.
  V060_VSCR_CHECK(plan.entries[2].token == 30);
  V060_VSCR_CHECK(!plan.entries[2].clear_qc_before_op);
  V060_VSCR_CHECK(plan.entries[2].keep_qc_sticky);
  V060_VSCR_CHECK(!plan.entries[2].elide_did_saturate_and_store);
}

void TestBarriersAndNonFusableOpsSplitChains() {
  std::vector<VscrSatEvent> events = {
      {VscrSatEventKind::kSatStore, 1, false},
      {VscrSatEventKind::kSatStore, 2, false},
      {VscrSatEventKind::kReadOrReset, 3, false},  // mfvscr / mtvscr
      {VscrSatEventKind::kSatStore, 4, false},
      {VscrSatEventKind::kSatStore, 5, true},       // breaks sticky fusion (F2I)
      {VscrSatEventKind::kSatStore, 6, false},
      {VscrSatEventKind::kBarrier, 7, false},
  };
  const auto plan = PlanIntraBlockStoreSatElision(events);
  V060_VSCR_CHECK(plan.entries.size() == 5);
  V060_VSCR_CHECK(plan.elided_count == 1);     // token 1 elided into 2
  V060_VSCR_CHECK(plan.surviving_count == 4);  // tokens 2, 4, 5, 6 survive

  V060_VSCR_CHECK(plan.entries[0].token == 1 &&
                  plan.entries[0].elide_did_saturate_and_store);
  V060_VSCR_CHECK(plan.entries[1].token == 2 &&
                  !plan.entries[1].elide_did_saturate_and_store);
  V060_VSCR_CHECK(plan.entries[2].token == 4 &&
                  !plan.entries[2].elide_did_saturate_and_store &&
                  plan.entries[2].clear_qc_before_op);
  V060_VSCR_CHECK(plan.entries[3].token == 5 &&
                  !plan.entries[3].elide_did_saturate_and_store &&
                  plan.entries[3].clear_qc_before_op);
  V060_VSCR_CHECK(plan.entries[4].token == 6 &&
                  !plan.entries[4].elide_did_saturate_and_store &&
                  plan.entries[4].clear_qc_before_op);
}

void TestConstantFoldedChainSplitBehavior() {
  // Simulates a non-constant sat op followed by a constant-folded op (represented
  // as kReadOrReset after ConstantPropagationPass folds it) and another sat op.
  std::vector<VscrSatEvent> events = {
      {VscrSatEventKind::kSatStore, 100, false},
      {VscrSatEventKind::kReadOrReset, 200, false},
      {VscrSatEventKind::kSatStore, 300, false},
  };
  const auto plan = PlanIntraBlockStoreSatElision(events);
  V060_VSCR_CHECK(plan.entries.size() == 2);
  V060_VSCR_CHECK(plan.elided_count == 0);
  V060_VSCR_CHECK(plan.surviving_count == 2);
  V060_VSCR_CHECK(!plan.entries[0].elide_did_saturate_and_store);
  V060_VSCR_CHECK(!plan.entries[1].elide_did_saturate_and_store);
}

void TestSourceContracts() {
  const fs::path root = ResolveWorktreeRoot();
  const std::string hir_h = ReadText(
      root / "emulator-core/src/main/cpp/xenia/src/xenia/cpu/ppc/ppc_hir_builder.h");
  const std::string hir_cc = ReadText(
      root / "emulator-core/src/main/cpp/xenia/src/xenia/cpu/ppc/ppc_hir_builder.cc");
  const std::string translator_cc = ReadText(
      root / "emulator-core/src/main/cpp/xenia/src/xenia/cpu/ppc/ppc_translator.cc");
  const std::string a64_seq = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/cpu/backend/a64/"
      "a64_sequences.cc");
  const std::string a64_vec = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/cpu/backend/a64/"
      "a64_seq_vector.cc");

  V060_VSCR_CHECK(hir_h.find("vscr_sat_observable") != std::string::npos);
  V060_VSCR_CHECK(hir_h.find("ElideRedundantStoreSatIntraBlock") !=
                  std::string::npos);
  V060_VSCR_CHECK(hir_cc.find("PlanIntraBlockStoreSatElision") !=
                  std::string::npos);

  // ElideRedundantStoreSatIntraBlock must NOT run inside PPCHIRBuilder::Emit
  // (before ConstantPropagationPass folds constant vectors).
  const size_t emit_pos = hir_cc.find("bool PPCHIRBuilder::Emit(");
  const size_t leaf_pos = hir_cc.find("bool PPCHIRBuilder::TryInlineLeafCall(");
  V060_VSCR_CHECK(emit_pos != std::string::npos);
  V060_VSCR_CHECK(leaf_pos != std::string::npos && leaf_pos > emit_pos);
  const std::string emit_body = hir_cc.substr(emit_pos, leaf_pos - emit_pos);
  V060_VSCR_CHECK(emit_body.find("ElideRedundantStoreSatIntraBlock") ==
                  std::string::npos);

  // Pass ordering in PPCTranslator: VscrSatElisionPass must be registered
  // AFTER ConditionalGroupPass (ConstantPropagationPass).
  const size_t pass_def_pos = translator_cc.find("VscrSatElisionPass");
  const size_t const_prop_pos =
      translator_cc.find("ConstantPropagationPass", pass_def_pos);
  const size_t add_elision_pos =
      translator_cc.find("AddPass(std::make_unique<VscrSatElisionPass>()");
  V060_VSCR_CHECK(pass_def_pos != std::string::npos);
  V060_VSCR_CHECK(const_prop_pos != std::string::npos);
  V060_VSCR_CHECK(add_elision_pos != std::string::npos);
  V060_VSCR_CHECK(add_elision_pos > const_prop_pos);
  V060_VSCR_CHECK(translator_cc.find("ElideRedundantStoreSatIntraBlock") !=
                  std::string::npos);

  V060_VSCR_CHECK(a64_seq.find("vscr_sat_observable") != std::string::npos);
  V060_VSCR_CHECK(a64_seq.find("27") != std::string::npos);  // FPSR.QC bit 27
  V060_VSCR_CHECK(a64_vec.find("ShouldTrackSaturateQC") != std::string::npos);
  V060_VSCR_CHECK(a64_vec.find("MaybeClearFpsrQcBeforeSatOp") !=
                  std::string::npos);
}

}  // namespace

int main() {
  TestConsecutiveSatElisionChain();
  TestBarriersAndNonFusableOpsSplitChains();
  TestConstantFoldedChainSplitBehavior();
  TestSourceContracts();
  std::printf("v060_vscr_sat_elision_test: PASS\n");
  return 0;
}
