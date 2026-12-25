// Pixel shaders with a known data flow from the registers on entry to the
// addresses of the fetches, both for the static analysis of it
// (v060_shader_dataflow_test.cc) and for what the translated shaders really
// read (v060_spirv_eval_test.cc).
#ifndef XENDROID_TEST_XENOS_DATAFLOW_CASES_H_
#define XENDROID_TEST_XENOS_DATAFLOW_CASES_H_

#include <cstdint>
#include <vector>

#include "xenos_ucode_assembler.h"

namespace xenos_dataflow {

using namespace xenos_asm;

struct VertexFetchCase {
  const char* description;
  std::vector<Exec> execs;
  // Components on entry reaching a vertex fetch address, 4 bits per register,
  // only for the first 8 registers.
  uint32_t entry;
};

constexpr uint32_t Entry(uint32_t reg, uint32_t components) {
  return components << (4 * reg);
}

inline std::vector<VertexFetchCase> VertexFetchCases() {
  std::vector<VertexFetchCase> cases = {
      {"An interpolant component moved to the index",
       {{{Mov(2, 0b0001, R(1, kYYYY)), VertexFetch(3, 2, 0)}}},
       Entry(1, 0b0010)},
      {"Directly used, from any component",
       {{{VertexFetch(3, 1, 3)}}},
       Entry(1, 0b1000)},
      {"Not a vertex fetch address",
       {{{Mov(2, 0b1111, R(1)), TextureFetch2D(3, 2)}}},
       0},
      {"An address from the result of another fetch is not an interpolant",
       {{{TextureFetch2D(2, 1), VertexFetch(3, 2, 0)}}},
       0},

      {"The value on entry is gone by the time of the fetch",
       {{{Mov(1, 0b0001, C(7, kXXXX)), VertexFetch(3, 1, 0)}}},
       0},
      {"Replaced with another interpolant",
       {{{Mov(1, 0b1111, R(2, kZZZZ)), VertexFetch(3, 1, 0)}}},
       Entry(2, 0b0100)},
      {"Only the component written is replaced",
       {{{Mov(1, 0b0010, C(7, kXXXX)), VertexFetch(3, 1, 0),
          VertexFetch(4, 1, 1)}}},
       Entry(1, 0b0001)},
      {"Overwritten after the fetch",
       {{{VertexFetch(3, 1, 0), Mov(1, 0b0001, C(7, kXXXX))}}},
       Entry(1, 0b0001)},
      {"Overwritten in an earlier EXEC",
       {{{Mov(1, 0b0001, C(7, kXXXX))}}, {{VertexFetch(3, 1, 0)}}},
       0},
      {"The fetch result replaces the index too",
       {{{VertexFetch(1, 2, 0), VertexFetch(3, 1, 0)}}},
       Entry(2, 0b0001)},

      {"The write may be skipped, the value on entry may still be there",
       {{{Mov(1, 0b0001, C(7, kXXXX), Predicate::kIfTrue),
          VertexFetch(3, 1, 0)}}},
       Entry(1, 0b0001)},
      {"The EXEC with the write may be skipped",
       {{{Mov(1, 0b0001, C(7, kXXXX))}, Predicate::kIfTrue},
        {{VertexFetch(3, 1, 0)}}},
       Entry(1, 0b0001)},
  };
  // The register operand of mulsc, addsc and subsc takes its component from the
  // swizzle, and its index is spread over the instruction.
  for (ucode::AluScalarOpcode opcode :
       {ucode::AluScalarOpcode::kMulsc0, ucode::AluScalarOpcode::kAddsc0,
        ucode::AluScalarOpcode::kSubsc0}) {
    for (uint32_t reg = 1; reg < 8; ++reg) {
      for (uint32_t component = 0; component < 4; ++component) {
        cases.push_back(
            {"Scalar operation with a constant and a register",
             {{{ScalarConstantRegister(opcode, 0, 0b0001, 9, 3, reg, component),
                VertexFetch(0, 0, 0)}}},
             Entry(reg, UINT32_C(1) << component)});
      }
    }
  }
  return cases;
}

// Register with the position (PsParamGen) in the texture fetch cases.
constexpr uint32_t kPositionRegister = 0;

struct TextureFetchCase {
  const char* description;
  std::vector<Exec> execs;
  // Axes of the last 2D texture fetch calculated only from the X and Y of the
  // position register on entry.
  uint32_t axes;
};

inline std::vector<TextureFetchCase> TextureFetchCases() {
  return {
      {"Straight from the position", {{{TextureFetch2D(4, 0)}}}, 0b11},
      {"In the other order", {{{TextureFetch2D(4, 0, 1, 0)}}}, 0b11},
      {"Scaled and biased with constants",
       {{{Vector(ucode::AluVectorOpcode::kMul, 2, 0b0011, R(0), C(5)),
          Vector(ucode::AluVectorOpcode::kAdd, 2, 0b0011, R(2), C(6)),
          TextureFetch2D(4, 2)}}},
       0b11},
      {"Not the position", {{{TextureFetch2D(4, 1)}}}, 0},
      {"The Z and W of PsParamGen are the point coordinates",
       {{{TextureFetch2D(4, 0, 2, 3)}}},
       0},

      {"An interpolant added to an axis varies between pixels by itself",
       {{{Mov(2, 0b0010, R(0)),
          Vector(ucode::AluVectorOpcode::kAdd, 2, 0b0001, R(0), R(1)),
          TextureFetch2D(4, 2)}}},
       0b10},
      {"The register holding the position on entry was overwritten",
       {{{Mov(0, 0b0011, R(1)), TextureFetch2D(4, 0)}}},
       0},
      {"A dependent fetch",
       {{{TextureFetch2D(0, 0), TextureFetch2D(4, 0)}}},
       0},
      {"May be either",
       {{{Mov(0, 0b0001, R(1), Predicate::kIfTrue), TextureFetch2D(4, 0)}}},
       0b10},
  };
}

}  // namespace xenos_dataflow

#endif  // XENDROID_TEST_XENOS_DATAFLOW_CASES_H_
