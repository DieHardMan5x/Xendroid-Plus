// Runs the real shader microcode data flow analysis (xenia/gpu/
// shader_translator.cc) over the hand-assembled Xenos pixel shaders in
// xenos_dataflow_cases.h:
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
#include "xenos_dataflow_cases.h"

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

#define CHECK_CASE_EQ(description, actual, expected)                         \
  do {                                                                       \
    const auto check_actual = (actual);                                      \
    const auto check_expected = (expected);                                  \
    if (!(check_actual == check_expected)) {                                 \
      std::printf("%s:%d: %s: %s = 0x%llX, expected 0x%llX\n", __FILE__,     \
                  __LINE__, description, #actual,                            \
                  static_cast<unsigned long long>(check_actual),             \
                  static_cast<unsigned long long>(check_expected));          \
      ++g_failures;                                                          \
    }                                                                        \
  } while (0)
#define CHECK_EQ(actual, expected) CHECK_CASE_EQ("", actual, expected)

class TestShader : public Shader {
 public:
  explicit TestShader(const std::vector<uint32_t>& ucode)
      : Shader(xenos::ShaderType::kPixel, 1, ucode.data(), ucode.size(),
               std::endian::native) {}
};

// Entry components reaching a vertex fetch address, 4 bits per register for the
// first 8 registers. Expects none in the others.
uint32_t VertexFetchEntry(const std::vector<xenos_asm::Exec>& execs) {
  TestShader shader(xenos_asm::Assemble(execs));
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

// Axes of the last 2D texture fetch in the shader calculated only from the X
// and Y of `reg` on entry.
uint32_t TextureFetchAxes(const std::vector<xenos_asm::Exec>& execs,
                          uint32_t reg) {
  const std::vector<uint32_t> ucode = xenos_asm::Assemble(execs);
  TestShader shader(ucode);
  xe::StringBuffer disassembly;
  shader.AnalyzeUcode(disassembly);
  const std::vector<uint64_t> sources =
      shader.GatherTextureFetchCoordinateSources();
  CHECK_EQ(sources.size(), ucode.size() / 3);
  return Shader::GetTextureFetchAxesFromEntryXY(sources.back(), reg);
}

void TestVertexFetchAddressSources() {
  for (const xenos_dataflow::VertexFetchCase& test_case :
       xenos_dataflow::VertexFetchCases()) {
    CHECK_CASE_EQ(test_case.description, VertexFetchEntry(test_case.execs),
                  test_case.entry);
  }
}

void TestTextureFetchAxesFromPosition() {
  for (const xenos_dataflow::TextureFetchCase& test_case :
       xenos_dataflow::TextureFetchCases()) {
    CHECK_CASE_EQ(
        test_case.description,
        TextureFetchAxes(test_case.execs, xenos_dataflow::kPositionRegister),
        test_case.axes);
  }
  CHECK_CASE_EQ("Out of the range of the interpolators",
                Shader::GetTextureFetchAxesFromEntryXY(UINT64_MAX, 16), 0u);
}

}  // namespace

int main() {
  TestVertexFetchAddressSources();
  TestTextureFetchAxesFromPosition();
  if (g_failures) {
    std::printf("v060_shader_dataflow_test: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("v060_shader_dataflow_test: PASS\n");
  return 0;
}
