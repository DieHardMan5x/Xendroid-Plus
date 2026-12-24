// Assembles Xenos shader microcode in the host byte order, for the native tests
// of what analyzes, translates and interprets it.
#ifndef XENDROID_TEST_XENOS_UCODE_ASSEMBLER_H_
#define XENDROID_TEST_XENOS_UCODE_ASSEMBLER_H_

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "xenia/gpu/ucode.h"
#include "xenia/gpu/xenos.h"

namespace xenos_asm {

namespace ucode = xe::gpu::ucode;
namespace xenos = xe::gpu::xenos;

struct Instruction {
  std::array<uint32_t, 3> words;
  bool is_fetch;
};

// Source of an ALU operation: a temporary register or a float constant.
struct Source {
  uint32_t index;
  bool is_register;
  // Absolute components, X in bits 0:1, unlike in the microcode.
  uint32_t swizzle;
};
constexpr uint32_t kXYZW = 0b11100100;
constexpr uint32_t kXXXX = 0b00000000;
constexpr uint32_t kYYYY = 0b01010101;
constexpr uint32_t kZZZZ = 0b10101010;
constexpr uint32_t kWWWW = 0b11111111;
constexpr Source R(uint32_t index, uint32_t swizzle = kXYZW) {
  return {index, true, swizzle};
}
constexpr Source C(uint32_t index, uint32_t swizzle = kXYZW) {
  return {index, false, swizzle};
}

constexpr uint32_t RelativeSwizzle(uint32_t absolute) {
  uint32_t relative = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    relative |= ((((absolute >> (2 * i)) & 3) - i) & 3) << (2 * i);
  }
  return relative;
}

enum class Predicate { kAlways, kIfFalse, kIfTrue };

constexpr uint32_t PredicateBits(Predicate predicate) {
  if (predicate == Predicate::kAlways) {
    return 0;
  }
  return (UINT32_C(1) << 28) |
         (uint32_t(predicate == Predicate::kIfTrue) << 27);
}

// dest.mask = op(a, b, c), nothing in the scalar half.
inline Instruction Vector(ucode::AluVectorOpcode opcode, uint32_t dest,
                          uint32_t mask, Source a, Source b, Source c,
                          Predicate predicate = Predicate::kAlways) {
  return {
      {dest | (mask << 16) |
           (uint32_t(ucode::AluScalarOpcode::kRetainPrev) << 26),
       (RelativeSwizzle(a.swizzle) << 16) | (RelativeSwizzle(b.swizzle) << 8) |
           RelativeSwizzle(c.swizzle) | PredicateBits(predicate),
       (a.index << 16) | (b.index << 8) | c.index | (uint32_t(opcode) << 24) |
           (uint32_t(a.is_register) << 31) | (uint32_t(b.is_register) << 30) |
           (uint32_t(c.is_register) << 29)},
      false};
}

// dest.mask = op(a, b), nothing in the scalar half.
inline Instruction Vector(ucode::AluVectorOpcode opcode, uint32_t dest,
                          uint32_t mask, Source a, Source b,
                          Predicate predicate = Predicate::kAlways) {
  return Vector(opcode, dest, mask, a, b, C(0), predicate);
}

inline Instruction Mov(uint32_t dest, uint32_t mask, Source source,
                       Predicate predicate = Predicate::kAlways) {
  return Vector(ucode::AluVectorOpcode::kMax, dest, mask, source, source,
                predicate);
}

// The export register = source.
inline Instruction Export(ucode::ExportRegister dest, Source source,
                          uint32_t mask = 0b1111) {
  Instruction instruction = Mov(uint32_t(dest), mask, source);
  instruction.words[0] |= UINT32_C(1) << 15;
  return instruction;
}

// dest.mask = op(source), of one operand in its swizzled W (or X, the same
// component everywhere in the swizzle covers both), nothing in the vector half.
inline Instruction Scalar(ucode::AluScalarOpcode opcode, uint32_t dest,
                          uint32_t mask, Source source,
                          Predicate predicate = Predicate::kAlways) {
  return {{(dest << 8) | (mask << 20) | (uint32_t(opcode) << 26),
           RelativeSwizzle(source.swizzle) | PredicateBits(predicate),
           source.index | (uint32_t(source.is_register) << 29) |
               (uint32_t(ucode::AluVectorOpcode::kMax) << 24)},
          false};
}

// dest.mask = op(constant.constant_component, register.register_component),
// nothing in the vector half. The register index is spread over the opcode, the
// third source selection and its swizzle.
inline Instruction ScalarConstantRegister(
    ucode::AluScalarOpcode opcode_with_even_reg, uint32_t dest, uint32_t mask,
    uint32_t constant_index, uint32_t constant_component,
    uint32_t register_index, uint32_t register_component) {
  const uint32_t opcode = uint32_t(opcode_with_even_reg) | (register_index & 1);
  const uint32_t swizzle = (((constant_component - 3) & 3) << 6) |
                           (register_index & 0x3C) | register_component;
  return {{(dest << 8) | (mask << 20) | (opcode << 26), swizzle,
           constant_index | (((register_index >> 1) & 1) << 29) |
               (uint32_t(ucode::AluVectorOpcode::kMax) << 24)},
          false};
}

constexpr uint32_t kFetchDestXYZW = 0 | (1 << 3) | (2 << 6) | (3 << 9);

struct VertexFetchOptions {
  xenos::VertexFormat format = xenos::VertexFormat::k_32_32_32_32_FLOAT;
  bool is_signed = false;
  bool is_normalized = false;
  xenos::SignedRepeatingFractionMode signed_rf_mode =
      xenos::SignedRepeatingFractionMode::kZeroClampMinusOne;
  int32_t exp_adjust = 0;
  // Of 96, 3 in each texture fetch constant.
  uint32_t fetch_constant = 0;
  uint32_t stride_dwords = 4;
  int32_t offset_dwords = 0;
  uint32_t dest_swizzle = kFetchDestXYZW;
  // Takes the address from the last full fetch.
  bool is_mini = false;
};

// dest = vertex at the index in source.component.
inline Instruction VertexFetch(uint32_t dest, uint32_t source,
                               uint32_t component,
                               const VertexFetchOptions& options = {}) {
  return {{uint32_t(ucode::FetchOpcode::kVertexFetch) | (source << 5) |
               (dest << 12) | (UINT32_C(1) << 19) |
               ((options.fetch_constant / 3) << 20) |
               ((options.fetch_constant % 3) << 25) | (component << 30),
           options.dest_swizzle | (uint32_t(options.is_signed) << 12) |
               (uint32_t(!options.is_normalized) << 13) |
               (uint32_t(options.signed_rf_mode) << 14) |
               (uint32_t(options.format) << 16) |
               ((uint32_t(options.exp_adjust) & 0x3F) << 24) |
               (uint32_t(options.is_mini) << 30),
           options.stride_dwords |
               ((uint32_t(options.offset_dwords) & 0x7FFFFF) << 8)},
          true};
}

struct TextureFetchOptions {
  ucode::FetchOpcode opcode = ucode::FetchOpcode::kTextureFetch;
  xenos::FetchOpDimension dimension = xenos::FetchOpDimension::k2D;
  uint32_t fetch_constant = 0;
  bool unnormalized_coordinates = false;
  // Absolute components of the source, X in bits 0:1.
  uint32_t source_swizzle = 0b100100;
  uint32_t dest_swizzle = kFetchDestXYZW;
  xenos::TextureFilter mag_filter = xenos::TextureFilter::kUseFetchConst;
  xenos::TextureFilter min_filter = xenos::TextureFilter::kUseFetchConst;
  xenos::TextureFilter mip_filter = xenos::TextureFilter::kUseFetchConst;
  xenos::AnisoFilter aniso_filter = xenos::AnisoFilter::kUseFetchConst;
  bool use_computed_lod = true;
  bool use_register_lod = false;
  bool use_register_gradients = false;
  // In 1/16.
  int32_t lod_bias_16ths = 0;
  // In half texels.
  std::array<int32_t, 3> half_offsets = {};
};

// dest = fetch at the coordinates in the source.
inline Instruction TextureFetch(uint32_t dest, uint32_t source,
                                const TextureFetchOptions& options = {}) {
  return {{uint32_t(options.opcode) | (source << 5) | (dest << 12) |
               (options.fetch_constant << 20) |
               (uint32_t(options.unnormalized_coordinates) << 25) |
               (options.source_swizzle << 26),
           options.dest_swizzle | (uint32_t(options.mag_filter) << 12) |
               (uint32_t(options.min_filter) << 14) |
               (uint32_t(options.mip_filter) << 16) |
               (uint32_t(options.aniso_filter) << 18) |
               (uint32_t(xenos::ArbitraryFilter::kUseFetchConst) << 21) |
               (uint32_t(xenos::TextureFilter::kUseFetchConst) << 24) |
               (uint32_t(xenos::TextureFilter::kUseFetchConst) << 26) |
               (uint32_t(options.use_computed_lod) << 28) |
               (uint32_t(options.use_register_lod) << 29),
           uint32_t(options.use_register_gradients) |
               ((uint32_t(options.lod_bias_16ths) & 0x7F) << 2) |
               (uint32_t(options.dimension) << 14) |
               ((uint32_t(options.half_offsets[0]) & 0x1F) << 16) |
               ((uint32_t(options.half_offsets[1]) & 0x1F) << 21) |
               ((uint32_t(options.half_offsets[2]) & 0x1F) << 26)},
          true};
}

// dest = texture at source.(x_component, y_component), without the filters of
// the fetch constant and without a level of detail.
inline Instruction TextureFetch2D(uint32_t dest, uint32_t source,
                                  uint32_t x_component = 0,
                                  uint32_t y_component = 1) {
  return {{uint32_t(ucode::FetchOpcode::kTextureFetch) | (source << 5) |
               (dest << 12) | ((x_component | (y_component << 2)) << 26),
           kFetchDestXYZW, uint32_t(xenos::FetchOpDimension::k2D) << 14},
          true};
}

struct ControlFlow {
  uint32_t word_0;
  uint32_t word_1;
};

// An ALLOC, with the size as it is in the instruction.
inline ControlFlow Alloc(ucode::AllocType type, uint32_t size) {
  return {size, (uint32_t(type) << 9) |
                    (uint32_t(ucode::ControlFlowOpcode::kAlloc) << 12)};
}

struct Exec {
  std::vector<Instruction> instructions;
  Predicate predicate = Predicate::kAlways;
  // Control flow instructions before the EXEC.
  std::vector<ControlFlow> before;
};

constexpr size_t kMaxExecInstructions = 6;

inline ControlFlow ExecControlFlow(const Instruction* instructions,
                                   size_t count, Predicate predicate,
                                   uint32_t address, bool is_end) {
  uint32_t sequence = 0;
  for (size_t i = 0; i < count; ++i) {
    sequence |= uint32_t(instructions[i].is_fetch) << (i * 2);
  }
  ucode::ControlFlowOpcode opcode;
  uint32_t word_1 = 0;
  if (predicate == Predicate::kAlways) {
    opcode = is_end ? ucode::ControlFlowOpcode::kExecEnd
                    : ucode::ControlFlowOpcode::kExec;
  } else {
    opcode = is_end ? ucode::ControlFlowOpcode::kCondExecPredEnd
                    : ucode::ControlFlowOpcode::kCondExecPred;
    word_1 |= uint32_t(predicate == Predicate::kIfTrue) << 10;
  }
  return {address | (uint32_t(count) << 12) | (sequence << 16),
          word_1 | (uint32_t(opcode) << 12)};
}

// The control flow instructions, followed by the instructions of the EXECs. The
// longer ones are split. The last one ends the shader.
inline std::vector<uint32_t> Assemble(const std::vector<Exec>& execs) {
  uint32_t control_flow_count = 0;
  for (const Exec& exec : execs) {
    control_flow_count += uint32_t(
        exec.before.size() + std::max(size_t(1), (exec.instructions.size() +
                                                  kMaxExecInstructions - 1) /
                                                     kMaxExecInstructions));
  }
  const uint32_t cf_pairs = (control_flow_count + 1) / 2;
  std::vector<ControlFlow> control_flow;
  std::vector<uint32_t> instructions;
  uint32_t address = cf_pairs;
  for (const Exec& exec : execs) {
    control_flow.insert(control_flow.end(), exec.before.begin(),
                        exec.before.end());
    size_t first = 0;
    do {
      const size_t count =
          std::min(exec.instructions.size() - first, kMaxExecInstructions);
      control_flow.push_back(ExecControlFlow(
          exec.instructions.data() + first, count, exec.predicate, address,
          control_flow.size() + 1 == control_flow_count));
      first += count;
      address += uint32_t(count);
    } while (first < exec.instructions.size());
    for (const Instruction& instruction : exec.instructions) {
      instructions.insert(instructions.end(), instruction.words.begin(),
                          instruction.words.end());
    }
  }
  control_flow.resize(cf_pairs * 2, ControlFlow{0, 0});
  std::vector<uint32_t> ucode;
  for (uint32_t i = 0; i < cf_pairs; ++i) {
    const ControlFlow& a = control_flow[i * 2];
    const ControlFlow& b = control_flow[i * 2 + 1];
    ucode.push_back(a.word_0);
    ucode.push_back(a.word_1 | (b.word_0 << 16));
    ucode.push_back((b.word_0 >> 16) | (b.word_1 << 16));
  }
  ucode.insert(ucode.end(), instructions.begin(), instructions.end());
  return ucode;
}

}  // namespace xenos_asm

#endif  // XENDROID_TEST_XENOS_UCODE_ASSEMBLER_H_
