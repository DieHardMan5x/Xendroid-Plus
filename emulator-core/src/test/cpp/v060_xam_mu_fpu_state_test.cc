// SPDX-License-Identifier: BSD-3-Clause
// Native C++20 unit & source-contract tests for Xendroid+ 0.6.0:
// - A9 (#195 Fight Night Champion): Dummy MU (DummyDeviceId::MU = 3,
//   DeviceType::MU, 512 MiB) + \MU\Content\ and mu0\ routing via production
//   xam_content_device_util.h when mount_memory_unit is enabled, keeping HDD at
//   index 0. Both content enumerators list the same devices.
// - A10 (#169 Crackdown): KeSaveFloatingPointState and
//   KeRestoreFloatingPointState take no argument and keep f0 to f31 in the
//   current guest thread (has207/xenia-edge 80f2b535e).

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "xenia/kernel/xam/xam_content_device_util.h"

namespace {

namespace fs = std::filesystem;
using xe::kernel::xam::CollectInstalledContentDevices;
using xe::kernel::xam::CollectStorageDevices;
using xe::kernel::xam::DeviceType;
using xe::kernel::xam::DummyDeviceId;
using xe::kernel::xam::ResolveContentDeviceRootPath;
using xe::kernel::xam::ResolveDeviceVolumePath;
using xe::kernel::xam::ResolveDummyDeviceInfo;

#define V060_XAM_FPU_CHECK(cond)                                            \
  do {                                                                      \
    if (!(cond)) {                                                          \
      std::fprintf(stderr,                                                  \
                   "v060_xam_mu_fpu_state_test failed (%s:%d): %s\n",       \
                   __FILE__, __LINE__, #cond);                              \
      std::abort();                                                         \
    }                                                                       \
  } while (false)

fs::path ResolveWorktreeRoot() {
  fs::path cur = fs::path(__FILE__).parent_path();
  for (int i = 0; i < 8; ++i) {
    if (fs::exists(cur / "emulator-core" / "src" / "main" / "cpp")) {
      return cur;
    }
    if (!cur.has_parent_path()) break;
    cur = cur.parent_path();
  }
  V060_XAM_FPU_CHECK(false && "Could not locate worktree root");
  return {};
}

std::string ReadText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  V060_XAM_FPU_CHECK(in.is_open());
  std::ostringstream ss;
  ss << in.rdbuf();
  std::string s = ss.str();
  s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
  return s;
}

void TestMemoryUnitRoutingAndEnumeration() {
  V060_XAM_FPU_CHECK(static_cast<uint32_t>(DummyDeviceId::MU) == 3u);

  // MU disabled: not visible in device list, lookup, root path, or volume path.
  const auto no_mu =
      CollectStorageDevices(/*include_readonly=*/true, /*mount_mu=*/false);
  V060_XAM_FPU_CHECK(no_mu.size() == 2);
  V060_XAM_FPU_CHECK(no_mu[0]->device_id == DummyDeviceId::HDD &&
                     no_mu[0]->device_type == DeviceType::HDD);
  V060_XAM_FPU_CHECK(no_mu[1]->device_id == DummyDeviceId::ODD &&
                     no_mu[1]->device_type == DeviceType::ODD);
  V060_XAM_FPU_CHECK(ResolveDummyDeviceInfo(3u, false) == nullptr);

  std::string path_out;
  V060_XAM_FPU_CHECK(
      !ResolveContentDeviceRootPath(3u, false, "\\Device\\Cdrom0", &path_out));
  V060_XAM_FPU_CHECK(!ResolveDeviceVolumePath(3u, false, true, &path_out));

  // MU enabled: HDD remains index 0, MU is appended at index 1 (excluding ODD).
  const auto with_mu =
      CollectStorageDevices(/*include_readonly=*/false, /*mount_mu=*/true);
  V060_XAM_FPU_CHECK(with_mu.size() == 2);
  V060_XAM_FPU_CHECK(with_mu[0]->device_id == DummyDeviceId::HDD);
  V060_XAM_FPU_CHECK(with_mu[1]->device_id == DummyDeviceId::MU);
  V060_XAM_FPU_CHECK(with_mu[1]->device_type == DeviceType::MU);
  V060_XAM_FPU_CHECK(with_mu[1]->total_bytes == 512ull * 1024ull * 1024ull);
  V060_XAM_FPU_CHECK(with_mu[1]->free_bytes == 512ull * 1024ull * 1024ull);
  V060_XAM_FPU_CHECK(with_mu[1]->name == u"Memory Unit");
  V060_XAM_FPU_CHECK(ResolveDummyDeviceInfo(3u, true) == with_mu[1]);

  // Root device path resolution for HDD, ODD, and MU.
  V060_XAM_FPU_CHECK(
      ResolveContentDeviceRootPath(1u, true, "\\Device\\Cdrom0", &path_out) &&
      path_out == "\\Device\\Harddisk0\\Partition1\\Content\\");
  V060_XAM_FPU_CHECK(
      ResolveContentDeviceRootPath(2u, true, "\\Device\\Cdrom0", &path_out) &&
      path_out == "\\Device\\Cdrom0\\content\\");
  V060_XAM_FPU_CHECK(
      ResolveContentDeviceRootPath(3u, true, "\\Device\\Cdrom0", &path_out) &&
      path_out == "\\MU\\Content\\");

  // Volume path resolution for HDD and MU (respecting append_backslash).
  V060_XAM_FPU_CHECK(ResolveDeviceVolumePath(1u, true, true, &path_out) &&
                     path_out == "hdd0\\");
  V060_XAM_FPU_CHECK(ResolveDeviceVolumePath(1u, true, false, &path_out) &&
                     path_out == "hdd0");
  V060_XAM_FPU_CHECK(ResolveDeviceVolumePath(3u, true, true, &path_out) &&
                     path_out == "mu0\\");
  V060_XAM_FPU_CHECK(ResolveDeviceVolumePath(3u, true, false, &path_out) &&
                     path_out == "mu0");
  V060_XAM_FPU_CHECK(!ResolveDeviceVolumePath(2u, true, true, &path_out));
}

// A title finds the saves of another one, or its own, on every device it can
// store them on, whichever enumerator it asks.
void TestInstalledContentDevices() {
  using Devices = std::vector<DummyDeviceId>;
  constexpr DummyDeviceId kHdd = DummyDeviceId::HDD;
  constexpr DummyDeviceId kMu = DummyDeviceId::MU;

  // No device in particular: the HDD, then the Memory Unit if it's connected.
  V060_XAM_FPU_CHECK(CollectInstalledContentDevices(nullptr, true) ==
                     (Devices{kHdd, kMu}));
  V060_XAM_FPU_CHECK(CollectInstalledContentDevices(nullptr, false) ==
                     (Devices{kHdd}));

  // Only the one asked for.
  V060_XAM_FPU_CHECK(CollectInstalledContentDevices(
                         ResolveDummyDeviceInfo(1u, true), true) ==
                     (Devices{kHdd}));
  V060_XAM_FPU_CHECK(CollectInstalledContentDevices(
                         ResolveDummyDeviceInfo(3u, true), true) ==
                     (Devices{kMu}));

  // What is on the disc isn't installed.
  V060_XAM_FPU_CHECK(CollectInstalledContentDevices(
                         ResolveDummyDeviceInfo(2u, true), true)
                         .empty());
}

// The text of a function, from its signature to its closing brace.
std::string FunctionText(const std::string& source,
                         const std::string& signature) {
  const size_t begin = source.find(signature);
  V060_XAM_FPU_CHECK(begin != std::string::npos);
  const size_t end = source.find("\n}\n", begin);
  V060_XAM_FPU_CHECK(end != std::string::npos);
  return source.substr(begin, end - begin);
}

// The real exports take no argument: r3 is whatever the caller left there, so
// treating it as a pointer writes over guest memory.
void TestFpuExportsUseOnlyTheCurrentThread() {
  const fs::path kernel =
      ResolveWorktreeRoot() / "emulator-core/src/main/cpp/xenia/src/xenia/kernel";
  const std::string misc = ReadText(kernel / "xboxkrnl/xboxkrnl_misc.cc");

  const std::string save = FunctionText(
      misc, "void KeSaveFloatingPointState_entry(const ppc_context_t& ctx) {");
  const std::string restore = FunctionText(
      misc,
      "void KeRestoreFloatingPointState_entry(const ppc_context_t& ctx) {");
  for (const std::string& body : {save, restore}) {
    V060_XAM_FPU_CHECK(body.find("prcb_data.current_thread") !=
                       std::string::npos);
    V060_XAM_FPU_CHECK(body.find("r[3]") == std::string::npos);
  }
  V060_XAM_FPU_CHECK(save.find("kthread->fpu_context[i] = ctx->f[i];") !=
                     std::string::npos);
  V060_XAM_FPU_CHECK(restore.find("ctx->f[i] = kthread->fpu_context[i];") !=
                     std::string::npos);

  // The save area is where the console's kernel keeps it, and the structure
  // keeps its size. The compiler checks both in the kernel's own build.
  const std::string xthread_h = ReadText(kernel / "xthread.h");
  V060_XAM_FPU_CHECK(
      xthread_h.find("static_assert(offsetof(X_KTHREAD, fpu_context) == "
                     "0x988);") != std::string::npos);
  V060_XAM_FPU_CHECK(xthread_h.find("static_assert_size(X_KTHREAD, 0xAB0);") !=
                     std::string::npos);

  // No state is left on the host, which a save state wouldn't include.
  V060_XAM_FPU_CHECK(!fs::exists(kernel / "xboxkrnl/fpu_save_pool.h"));
  for (const char* file : {"xthread.cc", "kernel_state.cc"}) {
    V060_XAM_FPU_CHECK(ReadText(kernel / file).find("FloatingPointSave") ==
                       std::string::npos);
  }
}

void TestEveryContentQueryKnowsTheMemoryUnit() {
  const fs::path xam = ResolveWorktreeRoot() /
                       "emulator-core/src/main/cpp/xenia/src/xenia/kernel/xam";
  const std::string own = FunctionText(
      ReadText(xam / "xam_content.cc"),
      "dword_result_t XamContentCreateEnumeratorInternal_entry(");
  const std::string aggregate = FunctionText(
      ReadText(xam / "xam_content_aggregate.cc"),
      "dword_result_t XamContentAggregateCreateEnumerator_entry(");
  for (const std::string& body : {own, aggregate}) {
    V060_XAM_FPU_CHECK(body.find("CollectInstalledContentDevices(\n") !=
                           std::string::npos ||
                       body.find("CollectInstalledContentDevices(device_info") !=
                           std::string::npos);
    V060_XAM_FPU_CHECK(body.find("DummyDeviceId::HDD") == std::string::npos);
  }

  // The volume of a save on the Memory Unit isn't the HDD's.
  const std::string app = ReadText(xam / "apps/xam_app.cc");
  V060_XAM_FPU_CHECK(app.find("IsRootOnMemoryUnit(data->root_name)") !=
                     std::string::npos);
}

void TestKernelAndXamSourceContracts() {
  const fs::path root = ResolveWorktreeRoot();
  const std::string xam_dev_h = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/kernel/xam/"
      "xam_content_device.h");
  const std::string xam_dev = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/kernel/xam/"
      "xam_content_device.cc");
  const std::string xam_content = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/kernel/xam/"
      "xam_content.cc");
  const std::string content_mgr_cc = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/kernel/xam/"
      "content_manager.cc");
  const std::string tbl_inc = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/kernel/xboxkrnl/"
      "xboxkrnl_table.inc");

  V060_XAM_FPU_CHECK(xam_dev_h.find("MU = 3") != std::string::npos);
  V060_XAM_FPU_CHECK(xam_dev.find("static_cast<DummyDeviceId>(3)") ==
                     std::string::npos);
  V060_XAM_FPU_CHECK(xam_dev.find("mount_memory_unit") != std::string::npos);
  V060_XAM_FPU_CHECK(xam_dev.find("ResolveDummyDeviceInfo") !=
                     std::string::npos);
  V060_XAM_FPU_CHECK(xam_content.find("ResolveContentDeviceRootPath") !=
                     std::string::npos);
  V060_XAM_FPU_CHECK(xam_content.find("ResolveDeviceVolumePath") !=
                     std::string::npos);
  V060_XAM_FPU_CHECK(content_mgr_cc.find("mu_root_path_") != std::string::npos);
  V060_XAM_FPU_CHECK(content_mgr_cc.find("IsMemoryUnitDevice") !=
                     std::string::npos);

  V060_XAM_FPU_CHECK(tbl_inc.find("KeSaveFloatingPointState") !=
                     std::string::npos);
  V060_XAM_FPU_CHECK(tbl_inc.find("KeRestoreFloatingPointState") !=
                     std::string::npos);
}

}  // namespace

int main() {
  TestMemoryUnitRoutingAndEnumeration();
  TestInstalledContentDevices();
  TestEveryContentQueryKnowsTheMemoryUnit();
  TestFpuExportsUseOnlyTheCurrentThread();
  TestKernelAndXamSourceContracts();
  std::printf("v060_xam_mu_fpu_state_test: PASS\n");
  return 0;
}
