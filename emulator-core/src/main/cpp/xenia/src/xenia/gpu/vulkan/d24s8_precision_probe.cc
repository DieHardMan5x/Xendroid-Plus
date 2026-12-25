/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/gpu/vulkan/d24s8_precision_probe.h"

#include <cstring>
#include <vector>

#include "xenia/base/logging.h"
#include "xenia/gpu/spirv_builder.h"
#include "xenia/gpu/spirv_compatibility.h"
#include "xenia/gpu/spirv_shader_translator.h"
#include "xenia/ui/vulkan/vulkan_device.h"
#include "xenia/ui/vulkan/vulkan_util.h"

namespace xe {
namespace gpu {
namespace vulkan {

spv::Id EmitUnorm24FragmentDepth(SpirvBuilder& builder, spv::Id n24,
                                 spv::Id round_up_start) {
  const spv::Id type_uint = builder.makeUintType(32);
  const spv::Id type_float = builder.makeFloatType(32);
  return builder.createBinOp(
      spv::OpFMul, type_float,
      builder.createUnaryOp(
          spv::OpConvertUToF, type_float,
          builder.createBinOp(
              spv::OpIAdd, type_uint, n24,
              builder.createTriOp(
                  spv::OpSelect, type_uint,
                  builder.createBinOp(spv::OpUGreaterThanEqual,
                                      builder.makeBoolType(), n24,
                                      round_up_start),
                  builder.makeUintConstant(1), builder.makeUintConstant(0)))),
      builder.makeFloatConstant(1.0f / float(1 << 24)));
}

namespace {

constexpr uint32_t kProbeWidth = uint32_t(kD24S8ProbeValueCount +
                                          2 * kUnorm24FragmentDepthSampleCount);

// A triangle covering the whole framebuffer, or a unorm24 depth and its
// round_up_start from the push constants written by a transfer.
VkShaderModule CreateFragmentDepthShader(
    const ui::vulkan::VulkanDevice* vulkan_device, bool is_vertex) {
  SpirvBuilder builder(spv::Spv_1_0,
                       (SpirvShaderTranslator::kSpirvMagicToolId << 16) | 1,
                       nullptr);
  builder.addCapability(spv::CapabilityShader);
  builder.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  builder.setSource(spv::SourceLanguageUnknown, 0);
  const spv::Id type_int = builder.makeIntType(32);
  const spv::Id type_float = builder.makeFloatType(32);
  const spv::Id type_float4 = builder.makeVectorType(type_float, 4);
  std::vector<spv::Id> ids;
  std::vector<spv::Id> main_interface;
  spv::Id input = spv::NoResult;
  if (is_vertex) {
    input = builder.createVariable(spv::NoPrecision, spv::StorageClassInput,
                                   type_int, "gl_VertexIndex");
    builder.addDecoration(input, spv::DecorationBuiltIn,
                          static_cast<int>(spv::BuiltIn::VertexIndex));
    main_interface.push_back(input);
  } else {
    ids.assign(2, builder.makeUintType(32));
    const spv::Id type_push_constants =
        builder.makeStructType(ids, "XeDepthProbePushConstants");
    for (int i = 0; i < 2; ++i) {
      builder.addMemberName(type_push_constants, i,
                            i ? "round_up_start" : "depth");
      builder.addMemberDecoration(type_push_constants, i, spv::DecorationOffset,
                                  int(sizeof(uint32_t)) * i);
    }
    builder.addDecoration(type_push_constants, spv::DecorationBlock);
    input = builder.createVariable(
        spv::NoPrecision, spv::StorageClassPushConstant, type_push_constants,
        "xe_depth_probe_push_constants");
  }
  const spv::Id output = builder.createVariable(
      spv::NoPrecision, spv::StorageClassOutput,
      is_vertex ? type_float4 : type_float,
      is_vertex ? "gl_Position" : "gl_FragDepth");
  builder.addDecoration(
      output, spv::DecorationBuiltIn,
      static_cast<int>(is_vertex ? spv::BuiltIn::Position
                                 : spv::BuiltIn::FragDepth));
  main_interface.push_back(output);

  std::vector<spv::Id> main_param_types;
  std::vector<std::vector<spv::Decoration>> main_precisions;
  spv::Block* main_entry;
  spv::Function* const main_function = builder.makeFunctionEntry(
      spv::NoPrecision, builder.makeVoidType(), "main", main_param_types,
      main_precisions, &main_entry);
  if (is_vertex) {
    // (-1, -1), (3, -1), (-1, 3).
    const spv::Id vertex_index = builder.createLoad(input, spv::NoPrecision);
    ids.clear();
    for (int i = 0; i < 2; ++i) {
      ids.push_back(builder.createBinOp(
          spv::OpFAdd, type_float,
          builder.createUnaryOp(
              spv::OpConvertSToF, type_float,
              builder.createBinOp(
                  spv::OpShiftLeftLogical, type_int,
                  builder.createBinOp(spv::OpBitwiseAnd, type_int, vertex_index,
                                      builder.makeIntConstant(1 << i)),
                  builder.makeIntConstant(2 - i))),
          builder.makeFloatConstant(-1.0f)));
    }
    ids.push_back(builder.makeFloatConstant(0.0f));
    ids.push_back(builder.makeFloatConstant(1.0f));
    builder.createStore(builder.createCompositeConstruct(type_float4, ids),
                        output);
  } else {
    spv::Id push_constants[2];
    for (int i = 0; i < 2; ++i) {
      ids.assign(1, builder.makeIntConstant(i));
      push_constants[i] = builder.createLoad(
          builder.createAccessChain(spv::StorageClassPushConstant, input, ids),
          spv::NoPrecision);
    }
    builder.createStore(EmitUnorm24FragmentDepth(builder, push_constants[0],
                                                 push_constants[1]),
                        output);
  }
  builder.leaveFunction();
  if (!is_vertex) {
    builder.addExecutionMode(main_function, spv::ExecutionModeOriginUpperLeft);
    builder.addExecutionMode(main_function, spv::ExecutionModeDepthReplacing);
  }
  spv::Instruction* const entry_point = builder.addEntryPoint(
      is_vertex ? spv::ExecutionModelVertex : spv::ExecutionModelFragment,
      main_function, "main");
  for (spv::Id interface_id : main_interface) {
    entry_point->addIdOperand(interface_id);
  }
  std::vector<unsigned int> code;
  builder.dump(code);
  return ui::vulkan::util::CreateShaderModule(
      vulkan_device, reinterpret_cast<const uint32_t*>(code.data()),
      sizeof(uint32_t) * code.size());
}

VkPipeline CreateFragmentDepthPipeline(
    const ui::vulkan::VulkanDevice* vulkan_device,
    VkPipelineLayout pipeline_layout, VkRenderPass render_pass) {
  const ui::vulkan::VulkanDevice::Functions& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  VkPipelineShaderStageCreateInfo stages[2] = {};
  for (uint32_t i = 0; i < 2; ++i) {
    stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[i].stage =
        i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
    stages[i].module = CreateFragmentDepthShader(vulkan_device, !i);
    stages[i].pName = "main";
  }
  VkPipeline pipeline = VK_NULL_HANDLE;
  if (stages[0].module != VK_NULL_HANDLE &&
      stages[1].module != VK_NULL_HANDLE) {
    VkPipelineVertexInputStateCreateInfo vertex_input = {};
    vertex_input.sType =
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo input_assembly = {};
    input_assembly.sType =
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkViewport viewport = {};
    viewport.width = float(kProbeWidth);
    viewport.height = 1.0f;
    viewport.maxDepth = 1.0f;
    VkPipelineViewportStateCreateInfo viewport_state = {};
    viewport_state.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport_state.viewportCount = 1;
    viewport_state.pViewports = &viewport;
    viewport_state.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rasterization = {};
    rasterization.sType =
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterization.polygonMode = VK_POLYGON_MODE_FILL;
    rasterization.cullMode = VK_CULL_MODE_NONE;
    rasterization.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample = {};
    multisample.sType =
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth_stencil = {};
    depth_stencil.sType =
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth_stencil.depthTestEnable = VK_TRUE;
    depth_stencil.depthWriteEnable = VK_TRUE;
    depth_stencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    const VkDynamicState dynamic_state = VK_DYNAMIC_STATE_SCISSOR;
    VkPipelineDynamicStateCreateInfo dynamic = {};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 1;
    dynamic.pDynamicStates = &dynamic_state;
    VkGraphicsPipelineCreateInfo pipeline_info = {};
    pipeline_info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipeline_info.stageCount = 2;
    pipeline_info.pStages = stages;
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterization;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pDynamicState = &dynamic;
    pipeline_info.layout = pipeline_layout;
    pipeline_info.renderPass = render_pass;
    pipeline_info.basePipelineIndex = -1;
    if (dfn.vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipeline_info,
                                      nullptr, &pipeline) != VK_SUCCESS) {
      pipeline = VK_NULL_HANDLE;
    }
  }
  for (const VkPipelineShaderStageCreateInfo& stage : stages) {
    dfn.vkDestroyShaderModule(device, stage.module, nullptr);
  }
  return pipeline;
}

}  // namespace

bool RunD24S8PrecisionProbe(const ui::vulkan::VulkanDevice* vulkan_device,
                            D24S8PrecisionProbeResult* out_result) {
  D24S8PrecisionProbeResult local_result{};
  D24S8PrecisionProbeResult& result = out_result ? *out_result : local_result;
  result = D24S8PrecisionProbeResult{};

  auto fail_api = [&](const char* stage) -> bool {
    result.status = D24S8ProbeStatus::kApiError;
    result.error_stage = stage;
    return false;
  };

  if (!vulkan_device || vulkan_device->device() == VK_NULL_HANDLE) {
    return fail_api("null_device");
  }

  const uint32_t queue_family = vulkan_device->queue_family_graphics_compute();
  if (queue_family == UINT32_MAX ||
      queue_family >= vulkan_device->queue_families().size() ||
      vulkan_device->queue_families()[queue_family].queues.empty()) {
    XELOGW("D24S8PrecisionProbe: graphics queue family unavailable");
    return fail_api("graphics_queue_unavailable");
  }

  const ui::vulkan::VulkanDevice::Functions& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();

  struct ProbeResources {
    const ui::vulkan::VulkanDevice::Functions& dfn;
    VkDevice device = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory image_memory = VK_NULL_HANDLE;
    VkImageView image_view = VK_NULL_HANDLE;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkBuffer readback_buffer = VK_NULL_HANDLE;
    VkDeviceMemory readback_memory = VK_NULL_HANDLE;
    void* readback_mapped = nullptr;
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;

    ~ProbeResources() {
      if (readback_mapped && readback_memory != VK_NULL_HANDLE) {
        dfn.vkUnmapMemory(device, readback_memory);
        readback_mapped = nullptr;
      }
      ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyFence, device, fence);
      ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyCommandPool, device,
                                             command_pool);
      ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyPipeline, device,
                                             pipeline);
      ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyPipelineLayout,
                                             device, pipeline_layout);
      ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyFramebuffer, device,
                                             framebuffer);
      ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyRenderPass, device,
                                             render_pass);
      ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyImageView, device,
                                             image_view);
      ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyImage, device, image);
      ui::vulkan::util::DestroyAndNullHandle(dfn.vkFreeMemory, device,
                                             image_memory);
      ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyBuffer, device,
                                             readback_buffer);
      ui::vulkan::util::DestroyAndNullHandle(dfn.vkFreeMemory, device,
                                             readback_memory);
    }
  } res{dfn, device};

  // 1. Create the VK_FORMAT_D24_UNORM_S8_UINT probe image, 1 pixel high.
  VkImageCreateInfo image_info = {};
  image_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  image_info.imageType = VK_IMAGE_TYPE_2D;
  image_info.format = VK_FORMAT_D24_UNORM_S8_UINT;
  image_info.extent = {kProbeWidth, 1u, 1u};
  image_info.mipLevels = 1;
  image_info.arrayLayers = 1;
  image_info.samples = VK_SAMPLE_COUNT_1_BIT;
  image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
  image_info.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                     VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

  if (!ui::vulkan::util::CreateDedicatedAllocationImage(
          vulkan_device, image_info,
          ui::vulkan::util::MemoryPurpose::kDeviceLocal, res.image,
          res.image_memory)) {
    XELOGW("D24S8PrecisionProbe: failed to create the D24_UNORM_S8_UINT image");
    return fail_api("create_image");
  }

  // 2. Create image view covering depth + stencil aspects for framebuffer use.
  VkImageViewCreateInfo view_info = {};
  view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  view_info.image = res.image;
  view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view_info.format = VK_FORMAT_D24_UNORM_S8_UINT;
  view_info.subresourceRange.aspectMask =
      VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
  view_info.subresourceRange.baseMipLevel = 0;
  view_info.subresourceRange.levelCount = 1;
  view_info.subresourceRange.baseArrayLayer = 0;
  view_info.subresourceRange.layerCount = 1;
  if (dfn.vkCreateImageView(device, &view_info, nullptr, &res.image_view) !=
      VK_SUCCESS) {
    XELOGW("D24S8PrecisionProbe: vkCreateImageView failed");
    return fail_api("vkCreateImageView");
  }

  // 3. Create 1-attachment render pass transitioning UNDEFINED ->
  //    DEPTH_STENCIL_ATTACHMENT_OPTIMAL -> TRANSFER_SRC_OPTIMAL.
  VkAttachmentDescription att_desc = {};
  att_desc.format = VK_FORMAT_D24_UNORM_S8_UINT;
  att_desc.samples = VK_SAMPLE_COUNT_1_BIT;
  att_desc.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  att_desc.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  att_desc.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  att_desc.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  att_desc.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  att_desc.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

  VkAttachmentReference depth_ref = {};
  depth_ref.attachment = 0;
  depth_ref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

  VkSubpassDescription subpass = {};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.pDepthStencilAttachment = &depth_ref;

  VkSubpassDependency dep_out = {};
  dep_out.srcSubpass = 0;
  dep_out.dstSubpass = VK_SUBPASS_EXTERNAL;
  dep_out.srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                         VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
  dep_out.dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
  dep_out.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
  dep_out.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

  VkRenderPassCreateInfo rp_info = {};
  rp_info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  rp_info.attachmentCount = 1;
  rp_info.pAttachments = &att_desc;
  rp_info.subpassCount = 1;
  rp_info.pSubpasses = &subpass;
  rp_info.dependencyCount = 1;
  rp_info.pDependencies = &dep_out;
  if (dfn.vkCreateRenderPass(device, &rp_info, nullptr, &res.render_pass) !=
      VK_SUCCESS) {
    XELOGW("D24S8PrecisionProbe: vkCreateRenderPass failed");
    return fail_api("vkCreateRenderPass");
  }

  // 4. Create the framebuffer.
  VkFramebufferCreateInfo fb_info = {};
  fb_info.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
  fb_info.renderPass = res.render_pass;
  fb_info.attachmentCount = 1;
  fb_info.pAttachments = &res.image_view;
  fb_info.width = kProbeWidth;
  fb_info.height = 1;
  fb_info.layers = 1;
  if (dfn.vkCreateFramebuffer(device, &fb_info, nullptr, &res.framebuffer) !=
      VK_SUCCESS) {
    XELOGW("D24S8PrecisionProbe: vkCreateFramebuffer failed");
    return fail_api("vkCreateFramebuffer");
  }

  // Pipeline writing the fragment depth samples. Without it, only the clears
  // are checked.
  VkPushConstantRange push_constant_range = {};
  push_constant_range.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  push_constant_range.size = 2 * sizeof(uint32_t);
  VkPipelineLayoutCreateInfo layout_info = {};
  layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push_constant_range;
  if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr,
                                 &res.pipeline_layout) == VK_SUCCESS) {
    res.pipeline = CreateFragmentDepthPipeline(
        vulkan_device, res.pipeline_layout, res.render_pass);
  } else {
    res.pipeline_layout = VK_NULL_HANDLE;
  }
  if (res.pipeline == VK_NULL_HANDLE) {
    XELOGW("D24S8PrecisionProbe: failed to create the fragment depth pipeline");
  }

  // 5. Create host-visible readback buffer.
  constexpr VkDeviceSize kReadbackBytes =
      static_cast<VkDeviceSize>(kProbeWidth * sizeof(uint32_t));
  uint32_t readback_memory_type = UINT32_MAX;
  VkDeviceSize readback_memory_size = 0;
  if (!ui::vulkan::util::CreateDedicatedAllocationBuffer(
          vulkan_device, kReadbackBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
          ui::vulkan::util::MemoryPurpose::kReadback, res.readback_buffer,
          res.readback_memory, &readback_memory_type, &readback_memory_size)) {
    XELOGW("D24S8PrecisionProbe: failed to create host-visible readback buffer");
    return fail_api("create_readback_buffer");
  }

  // 6. Create transient command pool, command buffer, and fence.
  VkCommandPoolCreateInfo pool_info = {};
  pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
  pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
  pool_info.queueFamilyIndex = queue_family;
  if (dfn.vkCreateCommandPool(device, &pool_info, nullptr, &res.command_pool) !=
      VK_SUCCESS) {
    XELOGW("D24S8PrecisionProbe: vkCreateCommandPool failed");
    return fail_api("vkCreateCommandPool");
  }

  VkCommandBufferAllocateInfo cb_alloc = {};
  cb_alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
  cb_alloc.commandPool = res.command_pool;
  cb_alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  cb_alloc.commandBufferCount = 1;
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  if (dfn.vkAllocateCommandBuffers(device, &cb_alloc, &cmd) != VK_SUCCESS) {
    XELOGW("D24S8PrecisionProbe: vkAllocateCommandBuffers failed");
    return fail_api("vkAllocateCommandBuffers");
  }

  VkFenceCreateInfo fence_info = {};
  fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
  if (dfn.vkCreateFence(device, &fence_info, nullptr, &res.fence) !=
      VK_SUCCESS) {
    XELOGW("D24S8PrecisionProbe: vkCreateFence failed");
    return fail_api("vkCreateFence");
  }

  // 7. Record the render pass (1x1 vkCmdClearAttachments and draws) +
  //    vkCmdCopyImageToBuffer(DEPTH_BIT) + TRANSFER_WRITE -> HOST_READ barrier.
  VkCommandBufferBeginInfo begin_info = {};
  begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (dfn.vkBeginCommandBuffer(cmd, &begin_info) != VK_SUCCESS) {
    XELOGW("D24S8PrecisionProbe: vkBeginCommandBuffer failed");
    return fail_api("vkBeginCommandBuffer");
  }

  VkRenderPassBeginInfo rp_begin = {};
  rp_begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
  rp_begin.renderPass = res.render_pass;
  rp_begin.framebuffer = res.framebuffer;
  rp_begin.renderArea.offset = {0, 0};
  rp_begin.renderArea.extent = {kProbeWidth, 1u};
  dfn.vkCmdBeginRenderPass(cmd, &rp_begin, VK_SUBPASS_CONTENTS_INLINE);

  for (size_t i = 0; i < kD24S8ProbeValueCount; ++i) {
    VkClearAttachment clear_att = {};
    clear_att.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    clear_att.clearValue.depthStencil.depth = D24S8ProbeFloatForIndex(i);
    clear_att.clearValue.depthStencil.stencil = 0;

    VkClearRect clear_rect = {};
    clear_rect.rect.offset = {static_cast<int32_t>(i), 0};
    clear_rect.rect.extent = {1u, 1u};
    clear_rect.baseArrayLayer = 0;
    clear_rect.layerCount = 1;

    dfn.vkCmdClearAttachments(cmd, 1, &clear_att, 1, &clear_rect);
  }

  if (res.pipeline != VK_NULL_HANDLE) {
    dfn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, res.pipeline);
    for (uint32_t i = 0; i < 2 * kUnorm24FragmentDepthSampleCount; ++i) {
      VkRect2D scissor = {};
      scissor.offset.x = int32_t(kD24S8ProbeValueCount + i);
      scissor.extent = {1u, 1u};
      dfn.vkCmdSetScissor(cmd, 0, 1, &scissor);
      // Never or always rounding up.
      const uint32_t push_constants[] = {GetUnorm24FragmentDepthSample(i >> 1),
                                         (i & 1) ? 0u : UINT32_MAX};
      dfn.vkCmdPushConstants(cmd, res.pipeline_layout,
                             VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                             sizeof(push_constants), push_constants);
      dfn.vkCmdDraw(cmd, 3, 1, 0, 0);
    }
  }

  dfn.vkCmdEndRenderPass(cmd);

  VkBufferImageCopy copy_region = {};
  copy_region.bufferOffset = 0;
  copy_region.bufferRowLength = 0;
  copy_region.bufferImageHeight = 0;
  copy_region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
  copy_region.imageSubresource.mipLevel = 0;
  copy_region.imageSubresource.baseArrayLayer = 0;
  copy_region.imageSubresource.layerCount = 1;
  copy_region.imageOffset = {0, 0, 0};
  copy_region.imageExtent = {kProbeWidth, 1u, 1u};
  dfn.vkCmdCopyImageToBuffer(cmd, res.image,
                             VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                             res.readback_buffer, 1, &copy_region);

  VkBufferMemoryBarrier buf_barrier = {};
  buf_barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  buf_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  buf_barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  buf_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  buf_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  buf_barrier.buffer = res.readback_buffer;
  buf_barrier.offset = 0;
  buf_barrier.size = VK_WHOLE_SIZE;
  dfn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1,
                           &buf_barrier, 0, nullptr);

  if (dfn.vkEndCommandBuffer(cmd) != VK_SUCCESS) {
    XELOGW("D24S8PrecisionProbe: vkEndCommandBuffer failed");
    return fail_api("vkEndCommandBuffer");
  }

  // 8. Submit on graphics queue and wait for completion.
  VkSubmitInfo submit_info = {};
  submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  submit_info.commandBufferCount = 1;
  submit_info.pCommandBuffers = &cmd;
  {
    ui::vulkan::VulkanDevice::Queue::Acquisition queue_acq =
        vulkan_device->AcquireQueue(queue_family, 0);
    if (dfn.vkQueueSubmit(queue_acq.queue(), 1, &submit_info, res.fence) !=
        VK_SUCCESS) {
      XELOGW("D24S8PrecisionProbe: vkQueueSubmit failed");
      return fail_api("vkQueueSubmit");
    }
  }

  constexpr uint64_t kWaitTimeoutNs = 5000000000ULL;
  if (dfn.vkWaitForFences(device, 1, &res.fence, VK_TRUE, kWaitTimeoutNs) !=
      VK_SUCCESS) {
    XELOGW("D24S8PrecisionProbe: vkWaitForFences timed out or failed");
    ui::vulkan::VulkanDevice::Queue::Acquisition queue_acq =
        vulkan_device->AcquireQueue(queue_family, 0);
    dfn.vkQueueWaitIdle(queue_acq.queue());
    return fail_api("vkWaitForFences");
  }

  // 9. Map, invalidate cache if non-coherent, copy out, and validate.
  if (dfn.vkMapMemory(device, res.readback_memory, 0, VK_WHOLE_SIZE, 0,
                      &res.readback_mapped) != VK_SUCCESS ||
      !res.readback_mapped) {
    XELOGW("D24S8PrecisionProbe: vkMapMemory failed");
    return fail_api("vkMapMemory");
  }
  ui::vulkan::util::ResetSanitizerTags(res.readback_mapped,
                                       readback_memory_size);
  ui::vulkan::util::InvalidateMappedMemoryRange(
      vulkan_device, res.readback_memory, readback_memory_type, 0,
      readback_memory_size, readback_memory_size);

  uint32_t words[kProbeWidth] = {};
  std::memcpy(words, res.readback_mapped, sizeof(words));

  EvaluateD24S8ProbeReadbackSplit(words, kD24S8ProbeValueCount, &result);
  result.fragment_depth_round_up_start =
      res.pipeline != VK_NULL_HANDLE
          ? FindUnorm24RoundUpStart(words + kD24S8ProbeValueCount,
                                    kProbeWidth - kD24S8ProbeValueCount)
          : 0;
  // Not from the clears: the driver may convert their depth on the CPU.
  result.passed_bit_exact_aliasing = result.fragment_depth_round_up_start != 0;
  result.status =
      result.passed_unorm24_24bit && result.passed_bit_exact_aliasing
          ? D24S8ProbeStatus::kPassed
          : D24S8ProbeStatus::kPrecisionMismatch;
  if (!result.passed()) {
    const double ulp_err = D24S8ProbeMismatchUlpDelta(result.expected_word,
                                                      result.actual_word);
    XELOGW(
        "D24S8PrecisionProbe: not exact (passed_unorm24_24bit={}, "
        "passed_bit_exact_aliasing={}; first clear mismatch index={} "
        "expected=0x{:06X} actual=0x{:06X} ulp_err={:+.6f})",
        result.passed_unorm24_24bit, result.passed_bit_exact_aliasing,
        result.first_mismatch_index, result.expected_word, result.actual_word,
        ulp_err);
  }
  return result.passed();
}

}  // namespace vulkan
}  // namespace gpu
}  // namespace xe
