/**
 ******************************************************************************
 * XenDroid: the driver's side of the file of the pipelines' binaries.        *
 ******************************************************************************
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_VULKAN_VULKAN_PIPELINE_BINARY_DRIVER_H_
#define XENIA_GPU_VULKAN_VULKAN_PIPELINE_BINARY_DRIVER_H_

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "xenia/gpu/vulkan/vulkan_pipeline_binary_store.h"
#include "xenia/ui/vulkan/vulkan_api.h"

namespace xe {
namespace gpu {
namespace vulkan {

// VK_KHR_pipeline_binary for one pipeline, in the steps of
// pipeline_binary_store::CreatePipeline. The specification does not allow a
// VkPipelineCache with either stored binaries or capturing.
//
// Functions has the members of VulkanDevice::Functions that are called here: the
// host test has its own instead of a device.
template <typename Functions>
class PipelineBinaryDriver {
 public:
  // All of them must outlive this.
  PipelineBinaryDriver(const Functions& dfn, VkDevice device,
                       const VkGraphicsPipelineCreateInfo& create_info)
      : dfn_(dfn), device_(device), create_info_(create_info) {}

  VkPipeline pipeline() const { return pipeline_; }

  // What it makes the key of includes the code of the shader modules, the
  // layout and all the pNext structures, so nothing has to be added to it.
  // Without a pipeline, the key of everything the driver compiles.
  static bool GetKey(const Functions& dfn, VkDevice device,
                     const VkGraphicsPipelineCreateInfo* create_info,
                     pipeline_binary_store::Key& key) {
    VkPipelineCreateInfoKHR pipeline_info = {
        VK_STRUCTURE_TYPE_PIPELINE_CREATE_INFO_KHR};
    pipeline_info.pNext = const_cast<VkGraphicsPipelineCreateInfo*>(create_info);
    VkPipelineBinaryKeyKHR vulkan_key = {
        VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR};
    if (dfn.vkGetPipelineKeyKHR(device, create_info ? &pipeline_info : nullptr,
                                &vulkan_key) != VK_SUCCESS) {
      return false;
    }
    key = pipeline_binary_store::Key::From(vulkan_key.key, vulkan_key.keySize);
    return key.size != 0;
  }

  bool GetKey(pipeline_binary_store::Key& key) {
    return GetKey(dfn_, device_, &create_info_, key);
  }

  pipeline_binary_store::DriverResult CreateFromBinaries(
      const pipeline_binary_store::StoredPipeline& stored) {
    const uint32_t count = uint32_t(stored.binaries.size());
    std::vector<VkPipelineBinaryKeyKHR> keys(
        count, {VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR});
    std::vector<VkPipelineBinaryDataKHR> data(count);
    for (uint32_t i = 0; i < count; ++i) {
      const auto& binary = stored.binaries[i];
      keys[i].keySize = binary.key.size;
      std::memcpy(keys[i].key, binary.key.data, binary.key.size);
      data[i].dataSize = binary.size;
      data[i].pData = const_cast<uint8_t*>(binary.data);
    }
    VkPipelineBinaryKeysAndDataKHR keys_and_data = {};
    keys_and_data.binaryCount = count;
    keys_and_data.pPipelineBinaryKeys = keys.data();
    keys_and_data.pPipelineBinaryData = data.data();
    VkPipelineBinaryCreateInfoKHR binary_create_info = {
        VK_STRUCTURE_TYPE_PIPELINE_BINARY_CREATE_INFO_KHR};
    binary_create_info.pKeysAndDataInfo = &keys_and_data;
    std::vector<VkPipelineBinaryKHR> binaries(count, VK_NULL_HANDLE);
    VkResult result = CreateBinaries(binary_create_info, binaries);
    if (result == VK_SUCCESS) {
      VkPipelineBinaryInfoKHR binary_info = {
          VK_STRUCTURE_TYPE_PIPELINE_BINARY_INFO_KHR};
      binary_info.pNext = create_info_.pNext;
      binary_info.binaryCount = count;
      binary_info.pPipelineBinaries = binaries.data();
      VkGraphicsPipelineCreateInfo create_info = create_info_;
      create_info.pNext = &binary_info;
      result = Create(create_info);
    }
    DestroyBinaries(binaries);
    if (result == VK_SUCCESS) {
      return pipeline_binary_store::DriverResult::kCreated;
    }
    // VK_PIPELINE_BINARY_MISSING_KHR among them.
    return result == VK_ERROR_OUT_OF_HOST_MEMORY ||
                   result == VK_ERROR_OUT_OF_DEVICE_MEMORY
               ? pipeline_binary_store::DriverResult::kOutOfMemory
               : pipeline_binary_store::DriverResult::kRefused;
  }

  bool CreateCapturing() {
    // Replaces the flags of the create info, whose bits have the same values.
    static_assert(VK_PIPELINE_CREATE_2_DESCRIPTOR_BUFFER_BIT_EXT ==
                  VkPipelineCreateFlags2(
                      VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT));
    VkPipelineCreateFlags2CreateInfo flags2 = {
        VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO};
    flags2.pNext = create_info_.pNext;
    flags2.flags = VkPipelineCreateFlags2(create_info_.flags) |
                   VK_PIPELINE_CREATE_2_CAPTURE_DATA_BIT_KHR;
    VkGraphicsPipelineCreateInfo create_info = create_info_;
    create_info.pNext = &flags2;
    return Create(create_info) == VK_SUCCESS;
  }

  bool ReadBinaries(pipeline_binary_store::RecordBuilder& builder) {
    VkPipelineBinaryCreateInfoKHR binary_create_info = {
        VK_STRUCTURE_TYPE_PIPELINE_BINARY_CREATE_INFO_KHR};
    binary_create_info.pipeline = pipeline_;
    VkPipelineBinaryHandlesInfoKHR handles = {
        VK_STRUCTURE_TYPE_PIPELINE_BINARY_HANDLES_INFO_KHR};
    if (dfn_.vkCreatePipelineBinariesKHR(device_, &binary_create_info, nullptr,
                                         &handles) != VK_SUCCESS ||
        !handles.pipelineBinaryCount ||
        handles.pipelineBinaryCount > pipeline_binary_store::kMaxBinaries) {
      return false;
    }
    std::vector<VkPipelineBinaryKHR> binaries(handles.pipelineBinaryCount,
                                              VK_NULL_HANDLE);
    bool read = CreateBinaries(binary_create_info, binaries) == VK_SUCCESS;
    for (size_t i = 0; read && i < binaries.size(); ++i) {
      VkPipelineBinaryDataInfoKHR data_info = {
          VK_STRUCTURE_TYPE_PIPELINE_BINARY_DATA_INFO_KHR};
      data_info.pipelineBinary = binaries[i];
      VkPipelineBinaryKeyKHR vulkan_key = {
          VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR};
      size_t data_size = 0;
      read = dfn_.vkGetPipelineBinaryDataKHR(device_, &data_info, &vulkan_key,
                                             &data_size,
                                             nullptr) == VK_SUCCESS &&
             builder.Add(data_size, [&](uint8_t* data, size_t& size,
                                        pipeline_binary_store::Key& key) {
               if (dfn_.vkGetPipelineBinaryDataKHR(device_, &data_info,
                                                   &vulkan_key, &size,
                                                   data) != VK_SUCCESS) {
                 return false;
               }
               key = pipeline_binary_store::Key::From(vulkan_key.key,
                                                      vulkan_key.keySize);
               return true;
             });
    }
    DestroyBinaries(binaries);
    return read;
  }

  void ReleaseCaptured() {
    VkReleaseCapturedPipelineDataInfoKHR release_info = {
        VK_STRUCTURE_TYPE_RELEASE_CAPTURED_PIPELINE_DATA_INFO_KHR};
    release_info.pipeline = pipeline_;
    dfn_.vkReleaseCapturedPipelineDataKHR(device_, &release_info, nullptr);
  }

 private:
  VkResult Create(const VkGraphicsPipelineCreateInfo& create_info) {
    const VkResult result = dfn_.vkCreateGraphicsPipelines(
        device_, VK_NULL_HANDLE, 1, &create_info, nullptr, &pipeline_);
    if (result != VK_SUCCESS) {
      pipeline_ = VK_NULL_HANDLE;
    }
    return result;
  }

  VkResult CreateBinaries(const VkPipelineBinaryCreateInfoKHR& create_info,
                          std::vector<VkPipelineBinaryKHR>& binaries) {
    VkPipelineBinaryHandlesInfoKHR handles = {
        VK_STRUCTURE_TYPE_PIPELINE_BINARY_HANDLES_INFO_KHR};
    handles.pipelineBinaryCount = uint32_t(binaries.size());
    handles.pPipelineBinaries = binaries.data();
    const VkResult result = dfn_.vkCreatePipelineBinariesKHR(
        device_, &create_info, nullptr, &handles);
    // The rest are not there to be used.
    return result == VK_SUCCESS && handles.pipelineBinaryCount < binaries.size()
               ? VK_INCOMPLETE
               : result;
  }

  // Some may be there even if creating them has failed.
  void DestroyBinaries(const std::vector<VkPipelineBinaryKHR>& binaries) {
    for (VkPipelineBinaryKHR binary : binaries) {
      if (binary != VK_NULL_HANDLE) {
        dfn_.vkDestroyPipelineBinaryKHR(device_, binary, nullptr);
      }
    }
  }

  const Functions& dfn_;
  const VkDevice device_;
  const VkGraphicsPipelineCreateInfo& create_info_;
  VkPipeline pipeline_ = VK_NULL_HANDLE;
};

}  // namespace vulkan
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_VULKAN_VULKAN_PIPELINE_BINARY_DRIVER_H_
