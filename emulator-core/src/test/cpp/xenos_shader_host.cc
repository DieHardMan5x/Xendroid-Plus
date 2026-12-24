// The production shader analysis, translator to SPIR-V and interpreter, for the
// native tests to link, with what they don't need of the emulator stubbed. All
// in one translation unit, as each of these sources alone spends most of the
// time in the same headers (~30 s instead of ~150 s). Without the parameters of
// the garbage collector, GCC takes 1.1 GB rather than 0.8:
//
//   g++ -std=c++20 -O0 -w -msse4.1 -DFMT_HEADER_ONLY
//       --param ggc-min-expand=20 --param ggc-min-heapsize=65536
//       -I <cpp> -I <cpp>/xenia -I <cpp>/xenia/src
//       -I <cpp>/xenia/third_party/glslang
//       -I <cpp>/xenia/third_party/Vulkan-Headers/include
//       -I <test> -I <test>/stubs -c <test>/xenos_shader_host.cc

#include "v060_test_cvars.h"

#ifndef DEFINE_double
#define DEFINE_double(name, value, description, category) \
  TEST_CVAR(double, name, value)
#endif
#ifndef UPDATE_from_bool
#define UPDATE_from_bool(...)
#define UPDATE_from_int32(...)
#define UPDATE_from_uint32(...)
#define UPDATE_from_string(...)
#endif
#ifndef OVERRIDE_bool
#define OVERRIDE_bool(name, value) cvars::name = value
#define OVERRIDE_uint32(name, value) cvars::name = value
#endif

#include "xenos_shader_host.h"

// The glslang sources come first, as xenia/gpu/spirv_compatibility.h redefines
// the names of the instructions. They include this one in a namespace.
#include "third_party/glslang/SPIRV/GLSL.std.450.h"
#include "third_party/glslang/SPIRV/InReadableOrder.cpp"
#include "third_party/glslang/SPIRV/Logger.cpp"
#include "third_party/glslang/SPIRV/SpvBuilder.cpp"
#include "third_party/glslang/SPIRV/SpvPostProcess.cpp"

#include "xenia/base/string_buffer.cc"
#include "xenia/gpu/gpu_flags.cc"
#include "xenia/gpu/register_file.cc"
#include "xenia/gpu/shader.cc"
#include "xenia/gpu/shader_interpreter.cc"
#include "xenia/gpu/shader_translator.cc"
#include "xenia/gpu/shader_translator_disasm.cc"
#include "xenia/gpu/spirv_builder.cc"
#include "xenia/gpu/spirv_nonfinite_analysis.cc"
#include "xenia/gpu/spirv_shader.cc"
#include "xenia/gpu/spirv_shader_translator.cc"
#include "xenia/gpu/spirv_shader_translator_alu.cc"
#include "xenia/gpu/spirv_shader_translator_fetch.cc"
#include "xenia/gpu/spirv_shader_translator_memexport.cc"
#include "xenia/gpu/spirv_shader_translator_rb.cc"
#include "xenia/gpu/ucode.cc"
#include "xenia/gpu/xenos.cc"

// With the production defaults, from command_processor.cc,
// render_target_cache.cc and texture_cache.cc.
namespace cvars {
bool precise_interpolation = true;
bool draw_resolution_scaled_texture_offsets = true;
bool texture_integer_num_format = true;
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

namespace threading {
void MaybeYield() {}
}  // namespace threading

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

namespace ui {
std::unique_ptr<RenderDocAPI> RenderDocAPI::CreateIfConnected() {
  return nullptr;
}
RenderDocAPI::~RenderDocAPI() {}
}  // namespace ui

namespace gpu {
void TraceWriter::WriteMemoryRead(uint32_t, size_t, const void*) {}
namespace draw_util {
// As in draw_util.cc, standard in Direct3D.
extern constexpr int8_t kD3D10StandardSamplePositions2x[2][2] = {{4, 4},
                                                                 {-4, -4}};
extern constexpr int8_t kD3D10StandardSamplePositions4x[4][2] = {
    {-2, -6}, {6, -2}, {-6, 2}, {2, 6}};
}  // namespace draw_util
}  // namespace gpu

}  // namespace xe

namespace xenos_host {

std::vector<uint8_t> TranslateShader(xe::gpu::xenos::ShaderType type,
                                     const std::vector<uint32_t>& ucode,
                                     const TranslationOptions& options,
                                     std::string* error_out) {
  xe::gpu::SpirvShader shader(type, 1, ucode.data(), ucode.size(),
                              std::endian::native);
  xe::StringBuffer disassembly;
  shader.AnalyzeUcode(disassembly);
  xe::gpu::SpirvShaderTranslator translator(
      options.features, true, true, options.is_edram_fragment_shader_interlock,
      options.draw_resolution_scale_x, options.draw_resolution_scale_y);
  const uint64_t default_modification =
      type == xe::gpu::xenos::ShaderType::kVertex
          ? translator.GetDefaultVertexShaderModification(
                xe::gpu::xenos::kMaxShaderTempRegisters)
          : translator.GetDefaultPixelShaderModification(
                xe::gpu::xenos::kMaxShaderTempRegisters);
  xe::gpu::Shader::Translation& translation = *shader.GetOrCreateTranslation(
      options.modification.value_or(default_modification));
  const bool is_translated = translator.TranslateAnalyzedShader(translation);
  if (error_out) {
    error_out->clear();
    for (const xe::gpu::Shader::Error& error : translation.errors()) {
      *error_out += error.message;
      *error_out += '\n';
    }
  }
  return is_translated ? translation.translated_binary()
                       : std::vector<uint8_t>();
}

// The constructor of Memory creates the heaps, so it isn't run. The base is
// private, though an explicit instantiation may name it.
void SetPhysicalMembase(xe::Memory* memory, uint8_t* physical_membase);
template <auto Member>
struct PhysicalMembaseSetter {
  friend void SetPhysicalMembase(xe::Memory* memory,
                                 uint8_t* physical_membase) {
    memory->*Member = physical_membase;
  }
};
template struct PhysicalMembaseSetter<&xe::Memory::physical_membase_>;

const xe::Memory& PhysicalMemory(uint8_t* physical_membase) {
  alignas(xe::Memory) static uint8_t storage[sizeof(xe::Memory)];
  xe::Memory* const memory = reinterpret_cast<xe::Memory*>(storage);
  SetPhysicalMembase(memory, physical_membase);
  return *memory;
}

}  // namespace xenos_host
