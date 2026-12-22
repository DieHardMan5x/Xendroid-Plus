// Runs the real shader microcode data flow analysis (xenia/gpu/
// shader_translator.cc) over hand-assembled Xenos pixel shaders:
// - the entry values that may reach a vertex fetch address
//   (has207/xenia-edge a5a0d29ea);
// - the 2D texture fetch coordinates calculated only from the PsParamGen
//   position (has207/xenia-edge cf9e44bbb).
//
// Links xenia/gpu/{shader,shader_translator,shader_translator_disasm,ucode}.cc
// and xenia/base/string_buffer.cc. What those only need for dumping and logging
// is stubbed below.

#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string_view>
#include <vector>

#include "xenia/base/logging.h"
#include "xenia/base/string_buffer.h"
#include "xenia/gpu/shader.h"
#include "xenia/gpu/ucode.h"
#include "xenia/gpu/xenos.h"

namespace cvars {
std::filesystem::path dump_shaders;
}  // namespace cvars

namespace xe {

// Only used for big-endian microcode, the shaders here are in the host order.
void copy_and_swap_32_aligned(void*, const void*, size_t) { std::abort(); }
void copy_and_swap_32_unaligned(void*, const void*, size_t) { std::abort(); }

namespace filesystem {
FILE* OpenFile(const std::filesystem::path&, const std::string_view) {
  return nullptr;
}
}  // namespace filesystem

namespace logging {
bool ShouldLog(LogLevel, uint32_t) { return false; }
namespace internal {
std::pair<char*, size_t> GetThreadBuffer() {
  static char buffer[1024];
  return {buffer, sizeof(buffer)};
}
void AppendLogLine(LogLevel, const char, size_t) {}
}  // namespace internal
}  // namespace logging

}  // namespace xe

using namespace xe::gpu;

namespace {

int g_failures = 0;

#define CHECK_EQ(actual, expected)                                           \
  do {                                                                       \
    const auto check_actual = (actual);                                      \
    const auto check_expected = (expected);                                  \
    if (!(check_actual == check_expected)) {                                 \
      std::printf("%s:%d: %s = 0x%llX, expected 0x%llX\n", __FILE__,         \
                  __LINE__, #actual,                                         \
                  static_cast<unsigned long long>(check_actual),             \
                  static_cast<unsigned long long>(check_expected));          \
      ++g_failures;                                                          \
    }                                                                        \
  } while (0)

struct Instruction {
  std::array<uint32_t, 3> words;
  bool is_fetch;
};

// Source of a vector operation: a temporary register or a float constant.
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

uint32_t PredicateBits(Predicate predicate) {
  if (predicate == Predicate::kAlways) {
    return 0;
  }
  return (UINT32_C(1) << 28) |
         (UINT32_C(predicate == Predicate::kIfTrue ? 1 : 0) << 27);
}

// dest.mask = op(a, b), nothing in the scalar half.
Instruction Vector(ucode::AluVectorOpcode opcode, uint32_t dest, uint32_t mask,
                   Source a, Source b,
                   Predicate predicate = Predicate::kAlways) {
  return {{dest | (mask << 16) |
               (uint32_t(ucode::AluScalarOpcode::kRetainPrev) << 26),
           (RelativeSwizzle(a.swizzle) << 16) |
               (RelativeSwizzle(b.swizzle) << 8) | PredicateBits(predicate),
           (a.index << 16) | (b.index << 8) | (uint32_t(opcode) << 24) |
               (uint32_t(a.is_register) << 31) |
               (uint32_t(b.is_register) << 30)},
          false};
}

Instruction Mov(uint32_t dest, uint32_t mask, Source source,
                Predicate predicate = Predicate::kAlways) {
  return Vector(ucode::AluVectorOpcode::kMax, dest, mask, source, source,
                predicate);
}

// dest.mask = op(constant.constant_component, register.register_component),
// nothing in the vector half. The register index is spread over the opcode, the
// third source selection and its swizzle.
Instruction ScalarConstantRegister(ucode::AluScalarOpcode opcode_with_even_reg,
                                   uint32_t dest, uint32_t mask,
                                   uint32_t constant_index,
                                   uint32_t constant_component,
                                   uint32_t register_index,
                                   uint32_t register_component) {
  const uint32_t opcode = uint32_t(opcode_with_even_reg) | (register_index & 1);
  const uint32_t swizzle = (((constant_component - 3) & 3) << 6) |
                           (register_index & 0x3C) | register_component;
  return {{(dest << 8) | (mask << 20) | (opcode << 26), swizzle,
           constant_index | (((register_index >> 1) & 1) << 29) |
               (uint32_t(ucode::AluVectorOpcode::kMax) << 24)},
          false};
}

constexpr uint32_t kFetchDestXYZW = 0 | (1 << 3) | (2 << 6) | (3 << 9);

// dest = vertex at the index in source.component.
Instruction VertexFetch(uint32_t dest, uint32_t source, uint32_t component) {
  return {{uint32_t(ucode::FetchOpcode::kVertexFetch) | (source << 5) |
               (dest << 12) | (UINT32_C(1) << 19) | (component << 30),
           kFetchDestXYZW |
               (uint32_t(xenos::VertexFormat::k_32_32_32_32_FLOAT) << 16),
           4},
          true};
}

// dest = texture at source.(x_component, y_component).
Instruction TextureFetch2D(uint32_t dest, uint32_t source,
                           uint32_t x_component = 0, uint32_t y_component = 1) {
  return {{uint32_t(ucode::FetchOpcode::kTextureFetch) | (source << 5) |
               (dest << 12) | ((x_component | (y_component << 2)) << 26),
           kFetchDestXYZW, uint32_t(xenos::FetchOpDimension::k2D) << 14},
          true};
}

struct Exec {
  std::vector<Instruction> instructions;
  Predicate predicate = Predicate::kAlways;
};

class TestShader : public Shader {
 public:
  explicit TestShader(const std::vector<uint32_t>& ucode)
      : Shader(xenos::ShaderType::kPixel, 1, ucode.data(), ucode.size(),
               std::endian::native) {}
};

struct ControlFlow {
  uint32_t word_0;
  uint32_t word_1;
};

ControlFlow ExecControlFlow(const Exec& exec, uint32_t address, bool is_end) {
  uint32_t sequence = 0;
  for (size_t i = 0; i < exec.instructions.size(); ++i) {
    sequence |= uint32_t(exec.instructions[i].is_fetch) << (i * 2);
  }
  ucode::ControlFlowOpcode opcode;
  uint32_t word_1 = 0;
  if (exec.predicate == Predicate::kAlways) {
    opcode = is_end ? ucode::ControlFlowOpcode::kExecEnd
                    : ucode::ControlFlowOpcode::kExec;
  } else {
    opcode = is_end ? ucode::ControlFlowOpcode::kCondExecPredEnd
                    : ucode::ControlFlowOpcode::kCondExecPred;
    word_1 |= uint32_t(exec.predicate == Predicate::kIfTrue) << 10;
  }
  return {address | (uint32_t(exec.instructions.size()) << 12) |
              (sequence << 16),
          word_1 | (uint32_t(opcode) << 12)};
}

// The control flow instructions, followed by the instructions of the EXECs.
std::vector<uint32_t> Assemble(const std::vector<Exec>& execs) {
  const uint32_t cf_pairs = uint32_t(execs.size() + 1) / 2;
  std::vector<ControlFlow> control_flow;
  std::vector<uint32_t> instructions;
  uint32_t address = cf_pairs;
  for (size_t i = 0; i < execs.size(); ++i) {
    control_flow.push_back(
        ExecControlFlow(execs[i], address, i + 1 == execs.size()));
    for (const Instruction& instruction : execs[i].instructions) {
      instructions.insert(instructions.end(), instruction.words.begin(),
                          instruction.words.end());
      ++address;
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

// Entry components reaching a vertex fetch address, 4 bits per register for the
// first 8 registers. Expects none in the others.
uint32_t VertexFetchEntry(const std::vector<Exec>& execs) {
  TestShader shader(Assemble(execs));
  xe::StringBuffer disassembly;
  shader.AnalyzeUcode(disassembly);
  const std::array<uint8_t, xenos::kMaxShaderTempRegisters> components =
      shader.GatherEntryVertexFetchAddressComponents();
  uint32_t packed = 0;
  for (uint32_t i = 0; i < components.size(); ++i) {
    if (i < 8) {
      packed |= uint32_t(components[i]) << (4 * i);
    } else {
      CHECK_EQ(uint32_t(components[i]), 0u);
    }
  }
  return packed;
}

constexpr uint32_t Entry(uint32_t reg, uint32_t components) {
  return components << (4 * reg);
}

// Axes of the last 2D texture fetch in the shader calculated only from the X
// and Y of `reg` on entry.
uint32_t TextureFetchAxes(const std::vector<Exec>& execs, uint32_t reg) {
  const std::vector<uint32_t> ucode = Assemble(execs);
  TestShader shader(ucode);
  xe::StringBuffer disassembly;
  shader.AnalyzeUcode(disassembly);
  const std::vector<uint64_t> sources =
      shader.GatherTextureFetchCoordinateSources();
  CHECK_EQ(sources.size(), ucode.size() / 3);
  return Shader::GetTextureFetchAxesFromEntryXY(sources.back(), reg);
}

void TestVertexFetchAddressSources() {
  // An interpolant component moved to the index.
  CHECK_EQ(VertexFetchEntry(
               {{{Mov(2, 0b0001, R(1, kYYYY)), VertexFetch(3, 2, 0)}}}),
           Entry(1, 0b0010));
  // Directly used, from any component.
  CHECK_EQ(VertexFetchEntry({{{VertexFetch(3, 1, 3)}}}), Entry(1, 0b1000));
  // Not a vertex fetch address.
  CHECK_EQ(VertexFetchEntry({{{Mov(2, 0b1111, R(1)), TextureFetch2D(3, 2)}}}),
           0u);
  // A vertex fetch address from the result of another fetch is not an
  // interpolant.
  CHECK_EQ(VertexFetchEntry({{{TextureFetch2D(2, 1), VertexFetch(3, 2, 0)}}}),
           0u);
}

void TestRegisterOverwrittenBeforeVertexFetch() {
  // The value on entry is gone by the time of the fetch.
  CHECK_EQ(VertexFetchEntry(
               {{{Mov(1, 0b0001, C(7, kXXXX)), VertexFetch(3, 1, 0)}}}),
           0u);
  // Replaced with another interpolant.
  CHECK_EQ(VertexFetchEntry(
               {{{Mov(1, 0b1111, R(2, kZZZZ)), VertexFetch(3, 1, 0)}}}),
           Entry(2, 0b0100));
  // Only the component written is replaced.
  CHECK_EQ(VertexFetchEntry({{{Mov(1, 0b0010, C(7, kXXXX)),
                               VertexFetch(3, 1, 0), VertexFetch(4, 1, 1)}}}),
           Entry(1, 0b0001));
  // Overwritten after the fetch.
  CHECK_EQ(VertexFetchEntry(
               {{{VertexFetch(3, 1, 0), Mov(1, 0b0001, C(7, kXXXX))}}}),
           Entry(1, 0b0001));
  // Overwritten in an earlier EXEC.
  CHECK_EQ(VertexFetchEntry({{{Mov(1, 0b0001, C(7, kXXXX))}},
                             {{VertexFetch(3, 1, 0)}}}),
           0u);
  // The fetch result replaces the index too.
  CHECK_EQ(VertexFetchEntry({{{VertexFetch(1, 2, 0), VertexFetch(3, 1, 0)}}}),
           Entry(2, 0b0001));
}

void TestPredicatedWriteBeforeVertexFetch() {
  // The write may be skipped, the value on entry may still be there.
  CHECK_EQ(VertexFetchEntry({{{Mov(1, 0b0001, C(7, kXXXX), Predicate::kIfTrue),
                               VertexFetch(3, 1, 0)}}}),
           Entry(1, 0b0001));
  CHECK_EQ(VertexFetchEntry(
               {{{Mov(1, 0b0001, C(7, kXXXX))}, Predicate::kIfTrue},
                {{VertexFetch(3, 1, 0)}}}),
           Entry(1, 0b0001));
}

void TestScalarOperationsWithConstantAndRegister() {
  // The register operand of mulsc, addsc and subsc takes its component from the
  // swizzle, and its index is spread over the instruction.
  for (ucode::AluScalarOpcode opcode :
       {ucode::AluScalarOpcode::kMulsc0, ucode::AluScalarOpcode::kAddsc0,
        ucode::AluScalarOpcode::kSubsc0}) {
    for (uint32_t reg = 1; reg < 8; ++reg) {
      for (uint32_t component = 0; component < 4; ++component) {
        CHECK_EQ(VertexFetchEntry({{{ScalarConstantRegister(
                                         opcode, 0, 0b0001, 9, 3, reg,
                                         component),
                                     VertexFetch(0, 0, 0)}}}),
                 Entry(reg, UINT32_C(1) << component));
      }
    }
  }
}

void TestTextureFetchAxesFromPosition() {
  constexpr uint32_t kPosition = 0;
  // Straight from the position, in either order.
  CHECK_EQ(TextureFetchAxes({{{TextureFetch2D(4, 0)}}}, kPosition), 0b11u);
  CHECK_EQ(TextureFetchAxes({{{TextureFetch2D(4, 0, 1, 0)}}}, kPosition),
           0b11u);
  // Scaled and biased with constants.
  CHECK_EQ(TextureFetchAxes(
               {{{Vector(ucode::AluVectorOpcode::kMul, 2, 0b0011, R(0), C(5)),
                  Vector(ucode::AluVectorOpcode::kAdd, 2, 0b0011, R(2), C(6)),
                  TextureFetch2D(4, 2)}}},
               kPosition),
           0b11u);
  // Not the position.
  CHECK_EQ(TextureFetchAxes({{{TextureFetch2D(4, 1)}}}, kPosition), 0u);
  // The Z and W of PsParamGen are the point coordinates.
  CHECK_EQ(TextureFetchAxes({{{TextureFetch2D(4, 0, 2, 3)}}}, kPosition), 0u);
}

void TestTextureFetchAxesWithOtherSources() {
  constexpr uint32_t kPosition = 0;
  // An interpolant added to an axis varies between pixels by itself.
  CHECK_EQ(TextureFetchAxes(
               {{{Mov(2, 0b0010, R(0)),
                  Vector(ucode::AluVectorOpcode::kAdd, 2, 0b0001, R(0), R(1)),
                  TextureFetch2D(4, 2)}}},
               kPosition),
           0b10u);
  // The register holding the position on entry was overwritten.
  CHECK_EQ(TextureFetchAxes(
               {{{Mov(0, 0b0011, R(1)), TextureFetch2D(4, 0)}}}, kPosition),
           0u);
  // A dependent fetch.
  CHECK_EQ(TextureFetchAxes({{{TextureFetch2D(0, 0), TextureFetch2D(4, 0)}}},
                            kPosition),
           0u);
  // May be either.
  CHECK_EQ(TextureFetchAxes({{{Mov(0, 0b0001, R(1), Predicate::kIfTrue),
                               TextureFetch2D(4, 0)}}},
                            kPosition),
           0b10u);
  // Out of the range of the interpolators.
  CHECK_EQ(Shader::GetTextureFetchAxesFromEntryXY(UINT64_MAX, 16), 0u);
}

}  // namespace

int main() {
  TestVertexFetchAddressSources();
  TestRegisterOverwrittenBeforeVertexFetch();
  TestPredicatedWriteBeforeVertexFetch();
  TestScalarOperationsWithConstantAndRegister();
  TestTextureFetchAxesFromPosition();
  TestTextureFetchAxesWithOtherSources();
  if (g_failures) {
    std::printf("v060_shader_dataflow_test: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("v060_shader_dataflow_test: PASS\n");
  return 0;
}
