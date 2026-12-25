/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_VULKAN_VULKAN_CAPABILITY_TIER_H_
#define XENIA_UI_VULKAN_VULKAN_CAPABILITY_TIER_H_

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

namespace xe {
namespace ui {
namespace vulkan {

// Packs (major, minor, patch) with the exact bit layout of
// VK_MAKE_API_VERSION(0, major, minor, patch) without requiring vulkan.h in
// pure host logic unit tests.
inline constexpr uint32_t MakeVulkanApiVersion(uint32_t major, uint32_t minor,
                                               uint32_t patch = 0) noexcept {
  return (major << 22) | (minor << 12) | patch;
}

inline constexpr uint32_t VulkanApiMajor(uint32_t api_version) noexcept {
  return (api_version >> 22) & 0x7Fu;
}

inline constexpr uint32_t VulkanApiMinor(uint32_t api_version) noexcept {
  return (api_version >> 12) & 0x3FFu;
}

inline constexpr uint32_t kVulkanApi10 = MakeVulkanApiVersion(1, 0, 0);
inline constexpr uint32_t kVulkanApi11 = MakeVulkanApiVersion(1, 1, 0);
inline constexpr uint32_t kVulkanApi12 = MakeVulkanApiVersion(1, 2, 0);
inline constexpr uint32_t kVulkanApi13 = MakeVulkanApiVersion(1, 3, 0);

// Matches spv::SpvVersion numeric values (major << 16 | minor << 8) so
// SpirvShaderTranslator::Features can map directly without conversion tables.
enum class SpirvTargetVersion : uint32_t {
  kSpirv10 = 0x00010000u,
  kSpirv13 = 0x00010300u,
  kSpirv14 = 0x00010400u,
  kSpirv15 = 0x00010500u,
};

// Formal Vulkan capability tiers for Xendroid+ 0.6.0.
// kTier12Standard and kTier13Modern preserve 100% of existing Vulkan 1.2/1.3
// fast paths with zero hot-path overhead; kTier11Minimal cleanly downgrades
// SPIR-V target and advanced gates (BDA/DRLR/sync2/timeline/ZeroFG).
enum class VulkanCapabilityTier : uint8_t {
  kTier11Minimal = 0,
  kTier12Standard = 1,
  kTier13Modern = 2,
};

struct VulkanCapabilityTierInput {
  uint32_t instance_api_version = kVulkanApi11;
  uint32_t physical_device_api_version = kVulkanApi11;
  bool force_api_1_1 = false;

  // Device extensions / feature flags observed during VulkanDevice creation.
  bool has_spirv_1_4 = false;            // VK_KHR_spirv_1_4 or Vulkan 1.2+
  bool mali_cap_spirv_1_3 = false;       // Arm Mali < r47 (errata SDEN-3735689)
  bool has_buffer_device_address = false;
  bool has_dynamic_rendering = false;
  bool has_dynamic_rendering_local_read = false;
  bool has_synchronization2 = false;
  bool has_timeline_semaphore = false;
  bool has_shader_object = false;
  bool has_descriptor_buffer = false;
  bool has_shader_clip_distance = true;

  // Passive telemetry only — VK_QCOM_tile_shading is NEVER enabled or used.
  bool qcom_tile_shading_advertised = false;
};

struct VulkanCapabilityProfile {
  VulkanCapabilityTier tier = VulkanCapabilityTier::kTier11Minimal;
  uint32_t effective_api_version = kVulkanApi11;
  SpirvTargetVersion max_spirv_version = SpirvTargetVersion::kSpirv13;

  // Feature gates derived from tier + hardware support.
  bool allow_buffer_device_address = false;
  bool allow_dynamic_rendering = false;
  bool allow_dynamic_rendering_local_read = false;
  bool allow_synchronization2 = false;
  bool allow_timeline_semaphore = false;
  bool allow_shader_object = false;
  bool allow_descriptor_buffer = false;
  bool allow_zerofg = false;

  // Diagnostics / telemetry flags.
  bool needs_clip_distance_warning = false;
  bool qcom_tile_shading_detected = false;
};

inline constexpr const char* VulkanCapabilityTierName(
    VulkanCapabilityTier tier) noexcept {
  switch (tier) {
    case VulkanCapabilityTier::kTier11Minimal:
      return "kTier11Minimal";
    case VulkanCapabilityTier::kTier12Standard:
      return "kTier12Standard";
    case VulkanCapabilityTier::kTier13Modern:
      return "kTier13Modern";
  }
  return "unknown";
}

inline constexpr const char* SpirvTargetVersionName(
    SpirvTargetVersion version) noexcept {
  switch (version) {
    case SpirvTargetVersion::kSpirv10:
      return "1.0";
    case SpirvTargetVersion::kSpirv13:
      return "1.3";
    case SpirvTargetVersion::kSpirv14:
      return "1.4";
    case SpirvTargetVersion::kSpirv15:
      return "1.5";
  }
  return "unknown";
}

// Computes the effective Vulkan capability tier, maximum legal SPIR-V target
// version, and feature gates from instance/device versions and advertised
// capabilities. Pure and deterministic (no Vulkan API calls).
inline constexpr VulkanCapabilityProfile ComputeVulkanCapabilityTier(
    const VulkanCapabilityTierInput& in) noexcept {
  VulkanCapabilityProfile out;

  const uint32_t inst_minor =
      MakeVulkanApiVersion(VulkanApiMajor(in.instance_api_version),
                           VulkanApiMinor(in.instance_api_version), 0);
  const uint32_t dev_minor =
      MakeVulkanApiVersion(VulkanApiMajor(in.physical_device_api_version),
                           VulkanApiMinor(in.physical_device_api_version), 0);
  uint32_t eff = std::min(inst_minor, dev_minor);
  if (eff > kVulkanApi13) {
    eff = kVulkanApi13;
  }
  if (in.force_api_1_1 && eff > kVulkanApi11) {
    eff = kVulkanApi11;
  }
  out.effective_api_version = eff;

  if (eff >= kVulkanApi13) {
    out.tier = VulkanCapabilityTier::kTier13Modern;
  } else if (eff >= kVulkanApi12) {
    out.tier = VulkanCapabilityTier::kTier12Standard;
  } else {
    out.tier = VulkanCapabilityTier::kTier11Minimal;
  }

  // SPIR-V target selection (per VUID-VkShaderModuleCreateInfo-pCode-01379):
  // - Vulkan 1.0 -> SPIR-V 1.0
  // - Mali < r47 errata -> capped at SPIR-V 1.3 across all tiers
  // - Vulkan 1.2 / 1.3+ -> SPIR-V 1.5
  // - Vulkan 1.1 -> SPIR-V 1.4 if VK_KHR_spirv_1_4 enabled, else SPIR-V 1.3
  if (eff < kVulkanApi11) {
    out.max_spirv_version = SpirvTargetVersion::kSpirv10;
  } else if (in.mali_cap_spirv_1_3) {
    out.max_spirv_version = SpirvTargetVersion::kSpirv13;
  } else if (out.tier >= VulkanCapabilityTier::kTier12Standard) {
    out.max_spirv_version = SpirvTargetVersion::kSpirv15;
  } else if (in.has_spirv_1_4) {
    out.max_spirv_version = SpirvTargetVersion::kSpirv14;
  } else {
    out.max_spirv_version = SpirvTargetVersion::kSpirv13;
  }

  // Feature gates:
  // kTier11Minimal cleanly disables BDA, DR, DRLR, sync2, timeline semaphores,
  // shader objects, descriptor buffers, and ZeroFG (classic render passes +
  // VkFence + descriptor sets + vkCmdPipelineBarrier).
  if (out.tier == VulkanCapabilityTier::kTier11Minimal) {
    out.allow_buffer_device_address = false;
    out.allow_dynamic_rendering = false;
    out.allow_dynamic_rendering_local_read = false;
    out.allow_synchronization2 = false;
    out.allow_timeline_semaphore = false;
    out.allow_shader_object = false;
    out.allow_descriptor_buffer = false;
    out.allow_zerofg = false;
  } else {
    out.allow_buffer_device_address = in.has_buffer_device_address;
    out.allow_dynamic_rendering = in.has_dynamic_rendering;
    out.allow_dynamic_rendering_local_read =
        in.has_dynamic_rendering && in.has_dynamic_rendering_local_read;
    out.allow_synchronization2 = in.has_synchronization2;
    out.allow_timeline_semaphore = in.has_timeline_semaphore;
    out.allow_shader_object = in.has_dynamic_rendering && in.has_shader_object;
    out.allow_descriptor_buffer =
        in.has_buffer_device_address && in.has_descriptor_buffer;
    // ZeroFG Device B strictly requires effective Vulkan 1.3 + sync2 +
    // timeline semaphores.
    out.allow_zerofg = (out.tier == VulkanCapabilityTier::kTier13Modern) &&
                       in.has_synchronization2 && in.has_timeline_semaphore;
  }

  out.needs_clip_distance_warning = !in.has_shader_clip_distance;
  out.qcom_tile_shading_detected = in.qcom_tile_shading_advertised;
  return out;
}

// The "key=value;..." identity of the driver in use, with "minimal=true" where
// the device is in the compatibility mode (kTier11Minimal), for the app to say
// so. An empty one, before the presenter starts, stays empty.
inline std::string DriverIdentityWithTier(std::string identity,
                                          VulkanCapabilityTier tier) {
  if (!identity.empty() && tier == VulkanCapabilityTier::kTier11Minimal) {
    identity += ";minimal=true";
  }
  return identity;
}

}  // namespace vulkan
}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_VULKAN_VULKAN_CAPABILITY_TIER_H_
