// SPDX-License-Identifier: BSD-3-Clause
// Native C++20 unit & source-contract tests for Xendroid+ 0.6.0:
// VulkanCapabilityTier (1.1 / 1.2 / 1.3), vulkan_force_api_1_1, SPIR-V target
// selection, feature gates (BDA/DRLR/sync2/ZeroFG), and passive
// VK_QCOM_tile_shading telemetry.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "xenia/ui/vulkan/vulkan_capability_tier.h"

namespace {

namespace fs = std::filesystem;
namespace vk = xe::ui::vulkan;

#define V060_VK_CHECK(cond)                                             \
  do {                                                                  \
    if (!(cond)) {                                                      \
      std::fprintf(stderr,                                              \
                   "v060_vulkan_tier_test failed (%s:%d): %s\n",        \
                   __FILE__, __LINE__, #cond);                          \
      std::abort();                                                     \
    }                                                                   \
  } while (false)

std::string ReadText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  V060_VK_CHECK(in.is_open());
  std::ostringstream ss;
  ss << in.rdbuf();
  std::string s = ss.str();
  s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
  return s;
}

vk::VulkanCapabilityTierInput MakeModern13Input() {
  vk::VulkanCapabilityTierInput in;
  in.instance_api_version = vk::MakeVulkanApiVersion(1, 3, 275);
  in.physical_device_api_version = vk::MakeVulkanApiVersion(1, 3, 275);
  in.has_spirv_1_4 = true;
  in.has_buffer_device_address = true;
  in.has_dynamic_rendering = true;
  in.has_dynamic_rendering_local_read = true;
  in.has_synchronization2 = true;
  in.has_timeline_semaphore = true;
  in.has_shader_object = true;
  in.has_descriptor_buffer = true;
  in.has_shader_clip_distance = true;
  return in;
}

void TestTier11NativeVariants() {
  // 1) Pure Vulkan 1.1 without VK_KHR_spirv_1_4 -> SPIR-V 1.3, all 1.2/1.3
  //    gates off.
  vk::VulkanCapabilityTierInput in11;
  in11.instance_api_version = vk::MakeVulkanApiVersion(1, 1, 128);
  in11.physical_device_api_version = vk::MakeVulkanApiVersion(1, 1, 128);
  in11.has_spirv_1_4 = false;
  in11.has_buffer_device_address = true;  // even if advertised via ext, 1.1 gates off
  in11.has_dynamic_rendering = true;
  in11.has_dynamic_rendering_local_read = true;
  in11.has_synchronization2 = true;
  in11.has_timeline_semaphore = true;
  in11.has_shader_object = true;
  in11.has_descriptor_buffer = true;
  in11.has_shader_clip_distance = false;

  const auto p11 = vk::ComputeVulkanCapabilityTier(in11);
  V060_VK_CHECK(p11.tier == vk::VulkanCapabilityTier::kTier11Minimal);
  V060_VK_CHECK(p11.effective_api_version == vk::kVulkanApi11);
  V060_VK_CHECK(p11.max_spirv_version == vk::SpirvTargetVersion::kSpirv13);
  V060_VK_CHECK(!p11.allow_buffer_device_address);
  V060_VK_CHECK(!p11.allow_dynamic_rendering);
  V060_VK_CHECK(!p11.allow_dynamic_rendering_local_read);
  V060_VK_CHECK(!p11.allow_synchronization2);
  V060_VK_CHECK(!p11.allow_timeline_semaphore);
  V060_VK_CHECK(!p11.allow_shader_object);
  V060_VK_CHECK(!p11.allow_descriptor_buffer);
  V060_VK_CHECK(!p11.allow_zerofg);
  V060_VK_CHECK(p11.needs_clip_distance_warning);

  // 2) Vulkan 1.1 with VK_KHR_spirv_1_4 -> SPIR-V 1.4.
  in11.has_spirv_1_4 = true;
  in11.has_shader_clip_distance = true;
  const auto p11_14 = vk::ComputeVulkanCapabilityTier(in11);
  V060_VK_CHECK(p11_14.tier == vk::VulkanCapabilityTier::kTier11Minimal);
  V060_VK_CHECK(p11_14.max_spirv_version == vk::SpirvTargetVersion::kSpirv14);
  V060_VK_CHECK(!p11_14.allow_buffer_device_address);
  V060_VK_CHECK(!p11_14.allow_zerofg);
  V060_VK_CHECK(!p11_14.needs_clip_distance_warning);
}

void TestTier12StandardAndTier13Modern() {
  // 3) Vulkan 1.2 Standard: SPIR-V 1.5, BDA + timeline + DR allowed, ZeroFG off
  //    (ZeroFG requires effective Vulkan 1.3).
  auto in12 = MakeModern13Input();
  in12.physical_device_api_version = vk::MakeVulkanApiVersion(1, 2, 198);
  const auto p12 = vk::ComputeVulkanCapabilityTier(in12);
  V060_VK_CHECK(p12.tier == vk::VulkanCapabilityTier::kTier12Standard);
  V060_VK_CHECK(p12.effective_api_version == vk::kVulkanApi12);
  V060_VK_CHECK(p12.max_spirv_version == vk::SpirvTargetVersion::kSpirv15);
  V060_VK_CHECK(p12.allow_buffer_device_address);
  V060_VK_CHECK(p12.allow_dynamic_rendering);
  V060_VK_CHECK(p12.allow_dynamic_rendering_local_read);
  V060_VK_CHECK(p12.allow_timeline_semaphore);
  V060_VK_CHECK(!p12.allow_zerofg);

  // 4) Vulkan 1.3 Modern (1.4 physical device clamped to 1.3 ceiling): all fast
  //    paths preserved intact.
  auto in13 = MakeModern13Input();
  in13.instance_api_version = vk::MakeVulkanApiVersion(1, 4, 0);
  in13.physical_device_api_version = vk::MakeVulkanApiVersion(1, 4, 0);
  in13.qcom_tile_shading_advertised = true;
  const auto p13 = vk::ComputeVulkanCapabilityTier(in13);
  V060_VK_CHECK(p13.tier == vk::VulkanCapabilityTier::kTier13Modern);
  V060_VK_CHECK(p13.effective_api_version == vk::kVulkanApi13);
  V060_VK_CHECK(p13.max_spirv_version == vk::SpirvTargetVersion::kSpirv15);
  V060_VK_CHECK(p13.allow_buffer_device_address);
  V060_VK_CHECK(p13.allow_dynamic_rendering);
  V060_VK_CHECK(p13.allow_dynamic_rendering_local_read);
  V060_VK_CHECK(p13.allow_synchronization2);
  V060_VK_CHECK(p13.allow_timeline_semaphore);
  V060_VK_CHECK(p13.allow_shader_object);
  V060_VK_CHECK(p13.allow_descriptor_buffer);
  V060_VK_CHECK(p13.allow_zerofg);
  V060_VK_CHECK(p13.qcom_tile_shading_detected);
}

void TestForceApi11AndDependencyGates() {
  // 5) force_api_1_1 overrides a 1.3 GPU down to kTier11Minimal cleanly.
  auto forced = MakeModern13Input();
  forced.force_api_1_1 = true;
  const auto pf = vk::ComputeVulkanCapabilityTier(forced);
  V060_VK_CHECK(pf.tier == vk::VulkanCapabilityTier::kTier11Minimal);
  V060_VK_CHECK(pf.effective_api_version == vk::kVulkanApi11);
  V060_VK_CHECK(pf.max_spirv_version == vk::SpirvTargetVersion::kSpirv14);
  V060_VK_CHECK(!pf.allow_buffer_device_address);
  V060_VK_CHECK(!pf.allow_dynamic_rendering);
  V060_VK_CHECK(!pf.allow_dynamic_rendering_local_read);
  V060_VK_CHECK(!pf.allow_synchronization2);
  V060_VK_CHECK(!pf.allow_timeline_semaphore);
  V060_VK_CHECK(!pf.allow_shader_object);
  V060_VK_CHECK(!pf.allow_descriptor_buffer);
  V060_VK_CHECK(!pf.allow_zerofg);

  // 6) Arm Mali < r47 errata caps SPIR-V to 1.3 even on Vulkan 1.3.
  auto mali = MakeModern13Input();
  mali.mali_cap_spirv_1_3 = true;
  const auto pm = vk::ComputeVulkanCapabilityTier(mali);
  V060_VK_CHECK(pm.tier == vk::VulkanCapabilityTier::kTier13Modern);
  V060_VK_CHECK(pm.max_spirv_version == vk::SpirvTargetVersion::kSpirv13);

  // 7) Transitive dependency gates: missing DR disables DRLR & shaderObject;
  //    missing BDA disables descriptorBuffer; missing sync2 disables ZeroFG.
  auto partial = MakeModern13Input();
  partial.has_dynamic_rendering = false;
  partial.has_buffer_device_address = false;
  partial.has_synchronization2 = false;
  const auto pp = vk::ComputeVulkanCapabilityTier(partial);
  V060_VK_CHECK(pp.tier == vk::VulkanCapabilityTier::kTier13Modern);
  V060_VK_CHECK(!pp.allow_dynamic_rendering_local_read);
  V060_VK_CHECK(!pp.allow_shader_object);
  V060_VK_CHECK(!pp.allow_descriptor_buffer);
  V060_VK_CHECK(!pp.allow_zerofg);

  // 8) Vulkan 1.0 fallback -> SPIR-V 1.0.
  vk::VulkanCapabilityTierInput in10;
  in10.instance_api_version = vk::kVulkanApi10;
  in10.physical_device_api_version = vk::kVulkanApi10;
  const auto p10 = vk::ComputeVulkanCapabilityTier(in10);
  V060_VK_CHECK(p10.tier == vk::VulkanCapabilityTier::kTier11Minimal);
  V060_VK_CHECK(p10.max_spirv_version == vk::SpirvTargetVersion::kSpirv10);
}

// The line that active_driver_identity gives the app, which reads "minimal" to
// tell the player about the compatibility mode.
void TestDriverIdentity() {
  const std::string line = "vendor=0x5143;api=1.3.275;loader=system;library=";
  const auto identity = [&line](const vk::VulkanCapabilityTierInput& in) {
    return vk::DriverIdentityWithTier(line,
                                      vk::ComputeVulkanCapabilityTier(in).tier);
  };
  auto in = MakeModern13Input();
  V060_VK_CHECK(identity(in) == line);
  in.physical_device_api_version = vk::MakeVulkanApiVersion(1, 2, 198);
  V060_VK_CHECK(identity(in) == line);
  in.physical_device_api_version = vk::MakeVulkanApiVersion(1, 1, 128);
  V060_VK_CHECK(identity(in) == line + ";minimal=true");
  in = MakeModern13Input();
  in.force_api_1_1 = true;
  V060_VK_CHECK(identity(in) == line + ";minimal=true");
  // Before the presenter starts there is no driver to describe.
  V060_VK_CHECK(vk::DriverIdentityWithTier(
                    "", vk::VulkanCapabilityTier::kTier11Minimal)
                    .empty());
}

void TestSourceContracts(const fs::path& cpp_dir) {
  const std::string inst_cc =
      ReadText(cpp_dir / "xenia/src/xenia/ui/vulkan/vulkan_instance.cc");
  V060_VK_CHECK(inst_cc.find("vulkan_force_api_1_1") != std::string::npos);

  const std::string dev_h =
      ReadText(cpp_dir / "xenia/src/xenia/ui/vulkan/vulkan_device.h");
  V060_VK_CHECK(dev_h.find("vulkan_capability_tier.h") != std::string::npos);
  V060_VK_CHECK(dev_h.find("qcomTileShadingAdvertised") != std::string::npos);
  V060_VK_CHECK(dev_h.find("capability_profile()") != std::string::npos);

  const std::string dev_cc =
      ReadText(cpp_dir / "xenia/src/xenia/ui/vulkan/vulkan_device.cc");
  V060_VK_CHECK(dev_cc.find("ComputeVulkanCapabilityTier") !=
                std::string::npos);
  V060_VK_CHECK(dev_cc.find("VK_QCOM_tile_shading") != std::string::npos);
  // Passive telemetry ONLY: VK_QCOM_tile_shading must NEVER be requested or
  // added to enabled_extensions.
  V060_VK_CHECK(dev_cc.find("requested_extensions.emplace(\"VK_QCOM_tile_shading\"") ==
                std::string::npos);
  V060_VK_CHECK(dev_cc.find("enabled_extensions.push_back(\"VK_QCOM_tile_shading\"") ==
                std::string::npos);
}

}  // namespace

int main(int argc, char** argv) {
  TestTier11NativeVariants();
  TestTier12StandardAndTier13Modern();
  TestForceApi11AndDependencyGates();
  TestDriverIdentity();
  if (argc >= 2 && argv[1] && argv[1][0] != '\0') {
    TestSourceContracts(fs::path(argv[1]));
  }
  std::printf("v060_vulkan_tier_test: PASS\n");
  return 0;
}
