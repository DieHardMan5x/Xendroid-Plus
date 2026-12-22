// SPDX-License-Identifier: BSD-3-Clause
// Native C++20 source-contract tests for Xendroid+ 0.6.0 VSCR[SAT]
// (has207/xenia-edge 575fab047, 6fc314d26): the saturating vector instructions
// OR a sticky bit that mfvscr returns and mtvscr writes. What each instruction
// computes runs on the JIT in cpu/testing/vscr_sat_test.cc.

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

#define V060_VSCR_CHECK(cond)                                                \
  do {                                                                       \
    if (!(cond)) {                                                           \
      std::fprintf(stderr, "v060_vscr_sat_test failed (%s:%d): %s\n",        \
                   __FILE__, __LINE__, #cond);                               \
      std::abort();                                                          \
    }                                                                        \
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

// The text of a function, from its signature to its closing brace.
std::string FunctionText(const std::string& source,
                         const std::string& signature) {
  const size_t begin = source.find(signature);
  if (begin == std::string::npos) {
    std::fprintf(stderr, "not found: %s\n", signature.c_str());
  }
  V060_VSCR_CHECK(begin != std::string::npos);
  const size_t end = source.find("\n}\n", begin);
  V060_VSCR_CHECK(end != std::string::npos);
  return source.substr(begin, end - begin);
}

// Whether an AArch64 logical instruction can hold value as an immediate: a
// rotated run of ones, repeated in elements of 2 to `width` bits.
bool IsLogicalImmediate(uint64_t value, unsigned width) {
  const uint64_t all = width == 64 ? ~uint64_t(0) : (uint64_t(1) << width) - 1;
  if (value == 0 || value == all || (value & ~all)) {
    return false;
  }
  for (unsigned size = 2; size <= width; size *= 2) {
    const uint64_t mask =
        size == 64 ? ~uint64_t(0) : (uint64_t(1) << size) - 1;
    const uint64_t element = value & mask;
    bool repeats = true;
    for (unsigned shift = size; shift < width; shift += size) {
      repeats &= ((value >> shift) & mask) == element;
    }
    if (!repeats) {
      continue;
    }
    // A single run, around the end or not, changes bit value exactly twice.
    const uint64_t rotated =
        ((element >> 1) | (element << (size - 1))) & mask;
    unsigned changes = 0;
    for (uint64_t bits = element ^ rotated; bits; bits &= bits - 1) {
      ++changes;
    }
    if (changes == 2) {
      return true;
    }
  }
  return false;
}

// Literal immediates of the logical instructions in the A64 backend. One the
// assembler can't encode throws, which fails the guest function it's in and
// traps when the title calls it.
void TestLogicalImmediatesEncode() {
  V060_VSCR_CHECK(IsLogicalImmediate(0xF7FFFFFFu, 32));
  V060_VSCR_CHECK(IsLogicalImmediate(0xFFFFFFFEu, 32));
  V060_VSCR_CHECK(IsLogicalImmediate(0x55555555u, 32));
  V060_VSCR_CHECK(IsLogicalImmediate(0x00FF00FF00FF00FFull, 64));
  V060_VSCR_CHECK(!IsLogicalImmediate(0xF7FFFFFEu, 32));
  V060_VSCR_CHECK(!IsLogicalImmediate(0, 32));
  V060_VSCR_CHECK(!IsLogicalImmediate(0xFFFFFFFFu, 32));

  const fs::path a64 = ResolveWorktreeRoot() /
                       "emulator-core/src/main/cpp/xenia/src/xenia/cpu/"
                       "backend/a64";
  const std::regex call(
      R"((?:e\.|\b)(and_|ands|orr|eor|tst)\(\s*((?:e\.)?([wx])\d+)\s*,)"
      R"(((?:[^;(){}]|\([^;(){}]*\))*)\)\s*;)");
  const std::regex literal(
      R"(^\s*(?:(?:uint32_t|uint64_t|static_cast<uint(?:32|64)_t>)\s*\()?\s*)"
      R"((0[xX][0-9a-fA-F]+|\d+)(?:[uUlL]*)\s*\)?\s*$)");
  int checked = 0;
  for (const auto& entry : fs::directory_iterator(a64)) {
    const std::string extension = entry.path().extension().string();
    if (extension != ".cc" && extension != ".h") {
      continue;
    }
    const std::string source = ReadText(entry.path());
    for (std::sregex_iterator it(source.begin(), source.end(), call), end;
         it != end; ++it) {
      const std::string arguments = (*it)[4].str();
      // The immediate is the last argument. Shifted register forms end in the
      // shift amount, after the shift's name.
      const size_t comma = arguments.rfind(',');
      const std::string last =
          comma == std::string::npos ? arguments : arguments.substr(comma + 1);
      if (std::regex_search(arguments, std::regex(R"(\b(LSL|LSR|ASR|ROR)\b)"))) {
        continue;
      }
      std::smatch m;
      if (!std::regex_match(last, m, literal)) {
        continue;
      }
      const uint64_t value = std::strtoull(m[1].str().c_str(), nullptr, 0);
      const unsigned width = (*it)[3].str() == "w" ? 32 : 64;
      ++checked;
      if (!IsLogicalImmediate(value, width)) {
        std::fprintf(stderr, "%s: %s\n",
                     entry.path().filename().string().c_str(),
                     (*it)[0].str().c_str());
      }
      V060_VSCR_CHECK(IsLogicalImmediate(value, width));
    }
  }
  V060_VSCR_CHECK(checked >= 20);
}

void TestSatReachesTheGuest() {
  const fs::path xenia =
      ResolveWorktreeRoot() / "emulator-core/src/main/cpp/xenia/src/xenia";
  const std::string altivec = ReadText(xenia / "cpu/ppc/ppc_emit_altivec.cc");

  // Sticky: a later instruction that doesn't saturate keeps the bit.
  const std::string set_sat =
      FunctionText(altivec, "static void SetSatIfAny(PPCHIRBuilder& f,");
  V060_VSCR_CHECK(set_sat.find("vscr_sat_observable()") != std::string::npos);
  V060_VSCR_CHECK(
      set_sat.find("f.StoreSAT(f.Or(f.LoadSAT(), f.DidSaturate(saturated)))") !=
      std::string::npos);

  const std::string mfvscr = FunctionText(altivec, "int InstrEmit_mfvscr(");
  V060_VSCR_CHECK(mfvscr.find("f.LoadSAT()") != std::string::npos);
  const std::string mtvscr = FunctionText(altivec, "int InstrEmit_mtvscr(");
  V060_VSCR_CHECK(mtvscr.find("f.StoreSAT(") != std::string::npos);

  // Every instruction that saturates reports it.
  for (const char* instruction :
       {"vaddsbs", "vaddshs", "vaddsws", "vaddubs", "vadduhs", "vadduws",
        "vsubsbs", "vsubshs", "vsubsws", "vsububs", "vsubuhs", "vsubuws",
        "vctsxs_", "vctuxs_", "vpkshss_", "vpkswss_", "vpkswus_", "vpkuhus_",
        "vpkshus_", "vpkuwus_", "vpkd3d128"}) {
    const std::string body = FunctionText(
        altivec, std::string("int InstrEmit_") + instruction + "(");
    if (body.find("StoreSatFor") == std::string::npos) {
      std::fprintf(stderr, "%s does not set VSCR[SAT]\n", instruction);
    }
    V060_VSCR_CHECK(body.find("StoreSatFor") != std::string::npos);
  }
  // The sums clamp a 64-bit accumulator, and that clamp reports it.
  V060_VSCR_CHECK(FunctionText(altivec, "static Value* SatSum(")
                      .find("f.StoreSAT(f.Or(f.LoadSAT(), "
                            "f.CompareNE(acc64, clamped)))") !=
                  std::string::npos);
  for (const char* clamp : {"SatToS32", "SatToU32"}) {
    V060_VSCR_CHECK(FunctionText(altivec, std::string("static Value* ") +
                                              clamp + "(PPCHIRBuilder& f,")
                        .find("return SatSum(f, acc64, ") !=
                    std::string::npos);
  }
  for (const char* instruction :
       {"vsumsws", "vsum2sws", "vsum4sbs", "vsum4shs", "vsum4ubs", "vmsumshs",
        "vmsumuhs"}) {
    V060_VSCR_CHECK(FunctionText(altivec, std::string("int InstrEmit_") +
                                              instruction + "(")
                        .find("SatTo") != std::string::npos);
  }
}

// The bit is ordinary HIR, which the usual passes fold and drop. Nothing is
// left of reading it back from the host's FPSR, which a pass could reorder.
void TestSatDoesNotUseTheHostStatusRegister() {
  const fs::path cpu =
      ResolveWorktreeRoot() / "emulator-core/src/main/cpp/xenia/src/xenia/cpu";
  V060_VSCR_CHECK(!fs::exists(cpu / "ppc/vscr_sat_elision.h"));
  const std::string sequences = ReadText(cpu / "backend/a64/a64_sequences.cc");
  const size_t begin = sequences.find("struct DID_SATURATE");
  V060_VSCR_CHECK(begin != std::string::npos);
  const std::string did_saturate = sequences.substr(
      begin, sequences.find("EMITTER_OPCODE_TABLE", begin) - begin);
  V060_VSCR_CHECK(did_saturate.find("umaxv") != std::string::npos);
  V060_VSCR_CHECK(did_saturate.find("mrs") == std::string::npos);
  const std::string vector = ReadText(cpu / "backend/a64/a64_seq_vector.cc");
  V060_VSCR_CHECK(vector.find("SaturateQC") == std::string::npos);
  V060_VSCR_CHECK(vector.find("3, 3, 4, 4, 1") == std::string::npos);
}

}  // namespace

int main() {
  TestLogicalImmediatesEncode();
  TestSatReachesTheGuest();
  TestSatDoesNotUseTheHostStatusRegister();
  std::printf("v060_vscr_sat_test: PASS\n");
  return 0;
}
