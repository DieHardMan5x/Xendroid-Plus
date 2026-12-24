/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_VULKAN_ALPHA_7E3_COPY_SHADER_H_
#define XENIA_GPU_VULKAN_ALPHA_7E3_COPY_SHADER_H_

#include <vector>

#include "third_party/glslang/SPIRV/GLSL.std.450.h"
#include "xenia/gpu/spirv_builder.h"
#include "xenia/gpu/spirv_compatibility.h"
#include "xenia/gpu/spirv_shader_translator.h"

namespace xe {
namespace gpu {
namespace vulkan {

// The fragment shader copying the alpha between a 7e3 render target and its
// 2-bit companion (has207/xenia-edge e43f102a8), which is the image at the
// binding 0 of the descriptor set 0. Outputs the color of the same pixel and
// sample there, for a pipeline writing only the alpha. The alpha the companion
// is given is rounded like a result of blending, so its conversion to UNORM is
// exact.
inline std::vector<unsigned int> BuildAlpha7e3CopyShader(
    unsigned int spirv_version, bool to_companion, bool multisampled) {
  SpirvBuilder builder(spirv_version,
                       (SpirvShaderTranslator::kSpirvMagicToolId << 16) | 1,
                       nullptr);
  spv::Id ext_inst_glsl_std_450 = builder.import("GLSL.std.450");
  builder.addCapability(spv::CapabilityShader);
  builder.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  builder.setSource(spv::SourceLanguageUnknown, 0);

  spv::Id type_void = builder.makeVoidType();
  spv::Id type_int = builder.makeIntType(32);
  spv::Id type_int2 = builder.makeVectorType(type_int, 2);
  spv::Id type_float = builder.makeFloatType(32);
  spv::Id type_float2 = builder.makeVectorType(type_float, 2);
  spv::Id type_float4 = builder.makeVectorType(type_float, 4);

  std::vector<spv::Id> main_interface;
  spv::Id source_texture = builder.createVariable(
      spv::NoPrecision, spv::StorageClassUniformConstant,
      builder.makeImageType(type_float, spv::Dim2D, false, false, multisampled,
                            1, spv::ImageFormatUnknown),
      "xe_alpha_7e3_source");
  builder.addDecoration(source_texture, spv::DecorationDescriptorSet, 0);
  builder.addDecoration(source_texture, spv::DecorationBinding, 0);
  spv::Id input_fragment_coord = builder.createVariable(
      spv::NoPrecision, spv::StorageClassInput, type_float4, "gl_FragCoord");
  builder.addDecoration(input_fragment_coord, spv::DecorationBuiltIn,
                        static_cast<int>(spv::BuiltIn::FragCoord));
  main_interface.push_back(input_fragment_coord);
  spv::Id input_sample_id = spv::NoResult;
  if (multisampled) {
    builder.addCapability(spv::CapabilitySampleRateShading);
    input_sample_id = builder.createVariable(
        spv::NoPrecision, spv::StorageClassInput, type_int, "gl_SampleID");
    builder.addDecoration(input_sample_id, spv::DecorationFlat);
    builder.addDecoration(input_sample_id, spv::DecorationBuiltIn,
                          static_cast<int>(spv::BuiltIn::SampleId));
    main_interface.push_back(input_sample_id);
  }
  spv::Id output_fragment_data =
      builder.createVariable(spv::NoPrecision, spv::StorageClassOutput,
                             type_float4, "xe_alpha_7e3_fragment_data");
  builder.addDecoration(output_fragment_data, spv::DecorationLocation, 0);
  main_interface.push_back(output_fragment_data);

  std::vector<spv::Id> main_param_types;
  std::vector<std::vector<spv::Decoration>> main_precisions;
  spv::Block* main_entry;
  spv::Function* main_function =
      builder.makeFunctionEntry(spv::NoPrecision, type_void, "main",
                                main_param_types, main_precisions, &main_entry);

  spv::Builder::TextureParameters texture_parameters = {};
  texture_parameters.sampler =
      builder.createLoad(source_texture, spv::NoPrecision);
  std::vector<unsigned int> fragment_coord_xy_swizzle = {0, 1};
  texture_parameters.coords = builder.createUnaryOp(
      spv::OpConvertFToS, type_int2,
      builder.createRvalueSwizzle(
          spv::NoPrecision, type_float2,
          builder.createLoad(input_fragment_coord, spv::NoPrecision),
          fragment_coord_xy_swizzle));
  if (multisampled) {
    texture_parameters.sample =
        builder.createLoad(input_sample_id, spv::NoPrecision);
  } else {
    texture_parameters.lod = builder.makeIntConstant(0);
  }
  spv::Id color = builder.createTextureCall(
      spv::NoPrecision, type_float4, false, true, false, false, false,
      texture_parameters, spv::ImageOperandsMaskNone);
  if (to_companion) {
    spv::Id alpha = builder.createTriBuiltinCall(
        type_float, ext_inst_glsl_std_450, GLSLstd450NClamp,
        builder.createCompositeExtract(color, type_float, 3),
        builder.makeFloatConstant(0.0f), builder.makeFloatConstant(1.0f));
    alpha = builder.createNoContractionBinOp(
        spv::OpFMul, type_float,
        SpirvShaderTranslator::Quantize7e3Alpha(builder, alpha, true,
                                                ext_inst_glsl_std_450),
        builder.makeFloatConstant(1.0f / 3.0f));
    color = builder.createCompositeInsert(alpha, color, type_float4, 3);
  }
  builder.createStore(color, output_fragment_data);

  builder.leaveFunction();
  builder.addExecutionMode(main_function, spv::ExecutionModeOriginUpperLeft);
  spv::Instruction* entry_point =
      builder.addEntryPoint(spv::ExecutionModelFragment, main_function, "main");
  for (spv::Id interface_id : main_interface) {
    entry_point->addIdOperand(interface_id);
  }

  std::vector<unsigned int> shader_code;
  builder.dump(shader_code);
  return shader_code;
}

}  // namespace vulkan
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_VULKAN_ALPHA_7E3_COPY_SHADER_H_
