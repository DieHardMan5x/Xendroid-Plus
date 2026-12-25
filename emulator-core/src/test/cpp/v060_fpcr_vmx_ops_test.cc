// The list of HIR ops that can switch the FPCR to the VMX mode
// (a64_fpcr_vmx_ops.h) against the sequences that do it. What the JIT makes of
// it runs in cpu/testing/vmx_fpcr_isolation_test.cc.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "xenia/cpu/backend/a64/a64_fpcr_vmx_ops.h"

using namespace xe::cpu::hir;
using xe::cpu::backend::a64::InstrRequiresVmxFpcr;
using xe::cpu::backend::a64::InstrTouchesVec128;

namespace {

int failures = 0;
int checks = 0;

void Check(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::printf("FAIL %s\n", what.c_str());
  }
}

struct Named {
  const char* name;
  const OpcodeInfo* info;
};

const Named kOpcodes[] = {
#define DEFINE_OPCODE(num, string_name, signature, flags) \
  {#num, &num##_info},
#include "xenia/cpu/hir/opcodes.inl"
#undef DEFINE_OPCODE
};

bool Enters(const OpcodeInfo& info, TypeName dest_type, uint32_t flags) {
  Value dest = {};
  dest.type = dest_type;
  Instr instr = {};
  instr.opcode = &info;
  instr.dest = &dest;
  instr.flags = uint16_t(flags);
  return InstrRequiresVmxFpcr(&instr);
}

// The part type is in the low byte for some vector ops, the high one for
// others, and is all the flags of the compares.
bool EntersWithParts(const OpcodeInfo& info, TypeName part) {
  return Enters(info, VEC128_TYPE, uint32_t(part)) ||
         Enters(info, VEC128_TYPE, uint32_t(part) << 8);
}

std::string ReadFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  std::string text = ss.str();
  std::erase(text, '\r');
  return text;
}

// The opcodes with a sequence that enters the VMX mode, from the backend.
std::set<std::string> OpcodesThatEnter(const std::string& cpp) {
  const std::string dir = cpp + "/xenia/src/xenia/cpu/backend/a64/";
  std::set<std::string> opcodes;
  size_t sequences = 0;
  for (const char* file :
       {"a64_sequences.cc", "a64_seq_vector.cc", "a64_seq_memory.cc"}) {
    const std::string text = ReadFile(dir + file);
    const std::regex start(R"(\nstruct \w+\s*:\s*Sequence<\w+,\s*I<(OPCODE_\w+))");
    std::vector<std::pair<size_t, std::string>> found;
    for (std::sregex_iterator it(text.begin(), text.end(), start), end;
         it != end; ++it) {
      found.emplace_back(size_t(it->position()), (*it)[1].str());
    }
    sequences += found.size();
    for (size_t n = 0; n < found.size(); ++n) {
      const size_t end = text.find("\n};\n", found[n].first);
      const std::string body = text.substr(found[n].first, end - found[n].first);
      for (const char* call :
           {"EmitWithVmxFpcr(", "EmitVmxFpBinOp_V128(", "EmitVmxFpMaxMin(e, i",
            "ChangeFpcrMode(FPCRMode::Vmx)"}) {
        if (body.find(call) != std::string::npos) {
          opcodes.insert(found[n].second);
        }
      }
    }
  }
  Check(sequences > 250, "sequences found: " + std::to_string(sequences));
  return opcodes;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: %s <emulator-core/src/main/cpp>\n", argv[0]);
    return 2;
  }
  const std::set<std::string> enter = OpcodesThatEnter(argv[1]);
  Check(enter.size() >= 28, "opcodes that enter: " + std::to_string(enter.size()));
  for (const Named& op : kOpcodes) {
    Check(EntersWithParts(*op.info, FLOAT32_TYPE) == (enter.count(op.name) != 0),
          std::string(op.name) + " with float32 lanes");
  }
  // Integer lanes never do.
  for (const OpcodeInfo* info :
       {&OPCODE_VECTOR_ADD_info, &OPCODE_VECTOR_SUB_info,
        &OPCODE_VECTOR_MAX_info, &OPCODE_VECTOR_MIN_info,
        &OPCODE_VECTOR_COMPARE_EQ_info, &OPCODE_VECTOR_COMPARE_SGT_info,
        &OPCODE_VECTOR_COMPARE_SGE_info, &OPCODE_VECTOR_COMPARE_UGT_info,
        &OPCODE_VECTOR_COMPARE_UGE_info}) {
    for (TypeName part : {INT8_TYPE, INT16_TYPE, INT32_TYPE}) {
      Check(!EntersWithParts(*info, part), "integer lanes");
    }
  }
  // Nor do the scalar forms of the ops that have both.
  for (const OpcodeInfo* info :
       {&OPCODE_ADD_info, &OPCODE_MUL_info, &OPCODE_MUL_ADD_info,
        &OPCODE_SQRT_info, &OPCODE_NEG_info, &OPCODE_MAX_info}) {
    Check(!Enters(*info, FLOAT64_TYPE, 0), "float64 form");
    Check(!Enters(*info, FLOAT32_TYPE, 0), "float32 form");
  }
  // The rule without the option: any VEC128 operand, also in a store.
  Value vector = {};
  vector.type = VEC128_TYPE;
  Value scalar = {};
  scalar.type = INT64_TYPE;
  Instr store = {};
  store.opcode = &OPCODE_STORE_info;
  store.src1.value = &scalar;
  store.src2.value = &vector;
  Check(InstrTouchesVec128(&store), "a vector store touches VEC128");
  Check(!InstrRequiresVmxFpcr(&store), "a vector store does not enter");
  store.src2.value = &scalar;
  Check(!InstrTouchesVec128(&store), "a scalar store does not touch VEC128");
  std::printf("%s: %d checks, %d failures\n",
              failures ? "FAIL" : "PASS: v060_fpcr_vmx_ops_test", checks,
              failures);
  return failures ? 1 : 0;
}
