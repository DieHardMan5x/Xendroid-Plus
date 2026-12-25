// Translates shaders with the production SpirvShaderTranslator in the native
// tests, for the results to be run with spirv_evaluator.h, and gives memory to
// the production ShaderInterpreter. Link the object of xenos_shader_host.cc,
// see it for how to compile it. Include this before anything else, as it
// replaces cvar.h: the CVars are plain variables, with the production defaults.
#ifndef XENDROID_TEST_XENOS_SHADER_HOST_H_
#define XENDROID_TEST_XENOS_SHADER_HOST_H_

#include "v060_test_cvars.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

// The names of the Vulkan enumerators, 650 KB of source.
#ifndef VULKAN_TO_STRING_HPP
#define VULKAN_TO_STRING_HPP
#endif

#include "xenia/gpu/spirv_shader_translator.h"
#include "xenia/gpu/xenos.h"

namespace xe {
class Memory;
}  // namespace xe

namespace xenos_host {

struct TranslationOptions {
  // Everything that doesn't change the way the results are calculated on most
  // devices, and a single 512 MB shared memory buffer.
  xe::gpu::SpirvShaderTranslator::Features features{true};
  // The default for the shader type if not specified.
  std::optional<uint64_t> modification;
  bool is_edram_fragment_shader_interlock = false;
  uint32_t draw_resolution_scale_x = 1;
  uint32_t draw_resolution_scale_y = 1;
};

// Microcode in the host byte order, see xenos_ucode_assembler.h. Empty if the
// translation has failed, with the reason in *error_out.
std::vector<uint8_t> TranslateShader(xe::gpu::xenos::ShaderType type,
                                     const std::vector<uint32_t>& ucode,
                                     const TranslationOptions& options = {},
                                     std::string* error_out = nullptr);

// The modifications of shaders with an exact set of interpolators, which are at
// the consecutive locations. In a pixel shader, they are the registers on
// entry, perspective, without PsParamGen.
inline uint64_t VertexShaderModification(uint32_t interpolator_mask) {
  xe::gpu::SpirvShaderTranslator::Modification modification(0);
  modification.vertex.interpolator_mask = interpolator_mask;
  modification.vertex.dynamic_addressable_register_count =
      xe::gpu::xenos::kMaxShaderTempRegisters;
  return modification.value;
}
inline uint64_t PixelShaderModification(uint32_t interpolator_mask,
                                        uint32_t color_targets_used = 0b1111) {
  xe::gpu::SpirvShaderTranslator::Modification modification(0);
  modification.pixel.interpolator_mask = interpolator_mask;
  modification.pixel.dynamic_addressable_register_count =
      xe::gpu::xenos::kMaxShaderTempRegisters;
  modification.pixel.color_targets_used = color_targets_used;
  return modification.value;
}

// An unsigned 8_8_8_8 texture with only the base level.
inline xe::gpu::xenos::xe_gpu_texture_fetch_t Texture2DFetchConstant(
    uint32_t width, uint32_t height) {
  xe::gpu::xenos::xe_gpu_texture_fetch_t constant = {};
  constant.type = xe::gpu::xenos::FetchConstantType::kTexture;
  constant.format = xe::gpu::xenos::TextureFormat::k_8_8_8_8;
  constant.base_address = 1;
  constant.pitch = (width + 31) / 32;
  constant.size_2d.width = width - 1;
  constant.size_2d.height = height - 1;
  constant.swizzle = xe::gpu::xenos::XE_GPU_TEXTURE_SWIZZLE_RGBA;
  constant.dimension = xe::gpu::xenos::DataDimension::k2DOrStacked;
  return constant;
}

// What the translated shaders read, in the layout they expect, for them to be
// run with spirv_evaluator.h. Initially makes the position in the host clip
// space the same as in the guest one, and passes the alpha test.
struct GuestState {
  using Translator = xe::gpu::SpirvShaderTranslator;

  Translator::SystemConstants system_constants = {};
  // Only the ones the shader uses, in ascending order. All 256 if any of them
  // is addressed dynamically.
  std::vector<std::array<float, 4>> float_constants;
  // 256 bits, then 32 loop constants.
  std::array<uint32_t, 8 + 32> bool_loop_constants = {};
  // 32 texture fetch constants, or 3 vertex fetch constants in each of them,
  // then what spirv_texture_fetch_constants_decoded adds for each texture.
  static constexpr uint32_t kDecodedTextureWords =
      sizeof(Translator::DecodedTextureFetchConstant) / sizeof(uint32_t);
  std::array<uint32_t, 32 * (6 + kDecodedTextureWords)> fetch_constants = {};
  // From the physical address 0, usually big-endian.
  std::vector<uint32_t> shared_memory;

  GuestState() {
    system_constants.flags = Translator::kSysFlag_WNotReciprocal |
                             Translator::kSysFlag_AlphaPassIfLess |
                             Translator::kSysFlag_AlphaPassIfEqual |
                             Translator::kSysFlag_AlphaPassIfGreater;
    std::fill(std::begin(system_constants.ndc_scale),
              std::end(system_constants.ndc_scale), 1.0f);
    std::fill(std::begin(system_constants.color_exp_bias),
              std::end(system_constants.color_exp_bias), 1.0f);
  }

  void SetVertexFetchConstant(
      uint32_t index, uint32_t dword_address, uint32_t dword_count,
      xe::gpu::xenos::Endian endian = xe::gpu::xenos::Endian::k8in32) {
    xe::gpu::xenos::xe_gpu_vertex_fetch_t constant = {};
    constant.type = xe::gpu::xenos::FetchConstantType::kVertex;
    constant.address = dword_address;
    constant.endian = endian;
    constant.size = dword_count;
    fetch_constants[index * 2] = constant.dword_0;
    fetch_constants[index * 2 + 1] = constant.dword_1;
  }
  void SetTextureFetchConstant(
      uint32_t index, const xe::gpu::xenos::xe_gpu_texture_fetch_t& constant) {
    const uint32_t dwords[] = {constant.dword_0, constant.dword_1,
                               constant.dword_2, constant.dword_3,
                               constant.dword_4, constant.dword_5};
    std::copy(std::begin(dwords), std::end(dwords),
              fetch_constants.begin() + index * 6);
    Translator::DecodedTextureFetchConstant decoded;
    Translator::DecodeTextureFetchConstant(dwords, decoded);
    std::memcpy(&fetch_constants[32 * 6 + index * kDecodedTextureWords],
                &decoded, sizeof(decoded));
  }

  // Binds everything the shader declares to a spirv_eval::Evaluator, which
  // reads it from here while running.
  template <typename Evaluator>
  void Bind(Evaluator& shader) const {
    const auto bind = [&](uint32_t set, uint32_t binding, const auto* data,
                          size_t count) {
      shader.BindBuffer(set, binding, static_cast<const void*>(data),
                        count * sizeof(*data));
    };
    bind(Translator::kDescriptorSetSharedMemoryAndEdram, 0,
         shared_memory.data(), shared_memory.size());
    constexpr uint32_t kConstants = Translator::kDescriptorSetConstants;
    bind(kConstants, Translator::kConstantBufferSystem, &system_constants, 1);
    bind(kConstants, Translator::kConstantBufferFloatVertex,
         float_constants.data(), float_constants.size());
    bind(kConstants, Translator::kConstantBufferFloatPixel,
         float_constants.data(), float_constants.size());
    bind(kConstants, Translator::kConstantBufferBoolLoop,
         bool_loop_constants.data(), bool_loop_constants.size());
    bind(kConstants, Translator::kConstantBufferFetch, fetch_constants.data(),
         fetch_constants.size());
  }
};

// The value of a temporary register after running, empty if the shader doesn't
// use it.
template <typename Evaluator>
std::vector<uint32_t> GuestRegister(const Evaluator& shader, uint32_t index) {
  // Without dynamic addressing, there's a variable for each.
  std::vector<uint32_t> words =
      shader.VariableWords("xe_var_r" + std::to_string(index));
  if (words.empty()) {
    const std::vector<uint32_t> registers =
        shader.VariableWords("xe_var_registers");
    if (registers.size() >= (size_t(index) + 1) * 4) {
      words.assign(registers.begin() + index * 4,
                   registers.begin() + (index + 1) * 4);
    }
  }
  return words;
}

// The guest memory with the physical address 0 at `physical_membase`, which is
// all ShaderInterpreter uses. The same object for all calls.
const xe::Memory& PhysicalMemory(uint8_t* physical_membase);

}  // namespace xenos_host

#endif  // XENDROID_TEST_XENOS_SHADER_HOST_H_
