// SPDX-License-Identifier: BSD-3-Clause
// Native C++20 unit & source-contract tests for Xendroid+ 0.6.0:
// - A9 (#195 Fight Night Champion): Dummy MU (DummyDeviceId::MU = 3,
//   DeviceType::MU, 512 MiB) + \MU\Content\ and mu0\ routing via production
//   xam_content_device_util.h when mount_memory_unit is enabled, keeping HDD at
//   index 0.
// - A10 (#169 Crackdown): Production FloatingPointSavePool
//   (fpu_save_pool.h) with bit-exact f[0..31] + FPSCR preservation, thread-exit
//   slot release, dead-thread reclamation, and session reset.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "xenia/kernel/xam/xam_content_device_util.h"
#include "xenia/kernel/xboxkrnl/fpu_save_pool.h"

namespace {

namespace fs = std::filesystem;
using xe::kernel::xam::CollectStorageDevices;
using xe::kernel::xam::DeviceType;
using xe::kernel::xam::DummyDeviceId;
using xe::kernel::xam::ResolveContentDeviceRootPath;
using xe::kernel::xam::ResolveDeviceVolumePath;
using xe::kernel::xam::ResolveDummyDeviceInfo;
using xe::kernel::xboxkrnl::FloatingPointSavePool;
using xe::kernel::xboxkrnl::GlobalFloatingPointSavePool;
using xe::kernel::xboxkrnl::kMaxFloatingPointSaveSlots;
using xe::kernel::xboxkrnl::ReleaseFloatingPointSaveSlotsForThread;
using xe::kernel::xboxkrnl::ResetFloatingPointSaveSlots;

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

void TestFloatingPointSavePoolAndCleanup() {
  FloatingPointSavePool pool;
  std::array<double, 32> f = {};
  uint32_t fpscr = 0x80000003u;  // FX + RN=3
  const uint64_t neg_zero_bits = 0x8000000000000000ULL;
  const uint64_t qnan_payload_bits = 0x7FF8000012345678ULL;
  std::memcpy(&f[0], &neg_zero_bits, sizeof(double));
  std::memcpy(&f[1], &qnan_payload_bits, sizeof(double));
  for (size_t i = 2; i < 32; ++i) {
    f[i] = static_cast<double>(i) * 1.25;
  }

  // Null guest address rejected cleanly.
  uint32_t bad_cookie = 0;
  V060_XAM_FPU_CHECK(!pool.Save(0, 100, fpscr, f.data(), &bad_cookie));

  // Nested save (outer -> inner -> inner restore -> outer restore).
  uint32_t outer_cookie = 0;
  V060_XAM_FPU_CHECK(
      pool.Save(0x82001000u, 100, fpscr, f.data(), &outer_cookie));
  V060_XAM_FPU_CHECK(pool.ActiveSlotCount() == 1);

  fpscr = 0x00000001u;
  f[0] = 999.0;
  f[1] = -42.0;

  uint32_t inner_cookie = 0;
  V060_XAM_FPU_CHECK(
      pool.Save(0x82001010u, 100, fpscr, f.data(), &inner_cookie));
  V060_XAM_FPU_CHECK(pool.ActiveSlotCount() == 2);
  f[0] = 0.0;
  f[1] = 0.0;
  fpscr = 0;

  // Wrong thread / wrong guest addr rejected.
  V060_XAM_FPU_CHECK(
      !pool.Restore(0x82001010u, 999, inner_cookie, &fpscr, f.data()));
  V060_XAM_FPU_CHECK(
      !pool.Restore(0x82001020u, 100, inner_cookie, &fpscr, f.data()));

  // Restore inner -> restores 999.0, -42.0, fpscr=1.
  V060_XAM_FPU_CHECK(
      pool.Restore(0x82001010u, 100, inner_cookie, &fpscr, f.data()));
  V060_XAM_FPU_CHECK(fpscr == 0x00000001u);
  V060_XAM_FPU_CHECK(f[0] == 999.0 && f[1] == -42.0);
  // Double-restore rejected.
  V060_XAM_FPU_CHECK(
      !pool.Restore(0x82001010u, 100, inner_cookie, &fpscr, f.data()));

  // Restore outer -> bit-exact -0.0, NaN payload, and f[2..31], fpscr restored.
  V060_XAM_FPU_CHECK(
      pool.Restore(0x82001000u, 100, outer_cookie, &fpscr, f.data()));
  V060_XAM_FPU_CHECK(fpscr == 0x80000003u);
  V060_XAM_FPU_CHECK(pool.ActiveSlotCount() == 0);
  uint64_t f0_bits = 0, f1_bits = 0;
  std::memcpy(&f0_bits, &f[0], sizeof(uint64_t));
  std::memcpy(&f1_bits, &f[1], sizeof(uint64_t));
  V060_XAM_FPU_CHECK(f0_bits == neg_zero_bits);
  V060_XAM_FPU_CHECK(f1_bits == qnan_payload_bits);
  for (size_t i = 2; i < 32; ++i) {
    V060_XAM_FPU_CHECK(f[i] == static_cast<double>(i) * 1.25);
  }

  // Thread-exit release and global ResetFloatingPointSaveSlots().
  ResetFloatingPointSaveSlots();
  uint32_t c1 = 0, c2 = 0, c3 = 0;
  V060_XAM_FPU_CHECK(GlobalFloatingPointSavePool().Save(0x82002000u, 10, 1u,
                                                        f.data(), &c1));
  V060_XAM_FPU_CHECK(GlobalFloatingPointSavePool().Save(0x82002004u, 10, 2u,
                                                        f.data(), &c2));
  V060_XAM_FPU_CHECK(GlobalFloatingPointSavePool().Save(0x82002008u, 20, 3u,
                                                        f.data(), &c3));
  V060_XAM_FPU_CHECK(GlobalFloatingPointSavePool().ActiveSlotCount() == 3);
  V060_XAM_FPU_CHECK(ReleaseFloatingPointSaveSlotsForThread(10) == 2);
  V060_XAM_FPU_CHECK(GlobalFloatingPointSavePool().ActiveSlotCount() == 1);
  V060_XAM_FPU_CHECK(!GlobalFloatingPointSavePool().Restore(
      0x82002000u, 10, c1, &fpscr, f.data()));
  V060_XAM_FPU_CHECK(GlobalFloatingPointSavePool().Restore(
      0x82002008u, 20, c3, &fpscr, f.data()));
  V060_XAM_FPU_CHECK(GlobalFloatingPointSavePool().ActiveSlotCount() == 0);

  // Dead-thread reclamation when all 256 slots are exhausted.
  for (uint32_t i = 0; i < static_cast<uint32_t>(kMaxFloatingPointSaveSlots);
       ++i) {
    uint32_t c = 0;
    V060_XAM_FPU_CHECK(GlobalFloatingPointSavePool().Save(
        0x82010000u + i * 4u, 1000u + i, i, f.data(), &c));
  }
  V060_XAM_FPU_CHECK(GlobalFloatingPointSavePool().ActiveSlotCount() ==
                     kMaxFloatingPointSaveSlots);
  // All threads alive (and caller 9999 holds none) -> must fail.
  uint32_t c_full = 0;
  V060_XAM_FPU_CHECK(!GlobalFloatingPointSavePool().Save(
      0x82020000u, 9999u, 0u, f.data(), &c_full,
      [](uint32_t) { return true; }));
  // Reclaim dead threads (tags < 1010 treated as dead) -> succeeds and frees 10.
  V060_XAM_FPU_CHECK(GlobalFloatingPointSavePool().Save(
      0x82020000u, 9999u, 0u, f.data(), &c_full,
      [](uint32_t tag) { return tag >= 1010u; }));
  V060_XAM_FPU_CHECK(GlobalFloatingPointSavePool().ActiveSlotCount() ==
                     kMaxFloatingPointSaveSlots - 9);

  ResetFloatingPointSaveSlots();
  V060_XAM_FPU_CHECK(GlobalFloatingPointSavePool().ActiveSlotCount() == 0);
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
  const std::string misc_cc = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/kernel/xboxkrnl/"
      "xboxkrnl_misc.cc");
  const std::string xthread_cc = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/kernel/xthread.cc");
  const std::string kstate_cc = ReadText(
      root /
      "emulator-core/src/main/cpp/xenia/src/xenia/kernel/kernel_state.cc");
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
  V060_XAM_FPU_CHECK(xam_content.find("DummyDeviceId::MU") !=
                     std::string::npos);
  V060_XAM_FPU_CHECK(content_mgr_cc.find("mu_root_path_") != std::string::npos);
  V060_XAM_FPU_CHECK(content_mgr_cc.find("IsMemoryUnitDevice") !=
                     std::string::npos);

  V060_XAM_FPU_CHECK(misc_cc.find("#if 0") == std::string::npos);
  V060_XAM_FPU_CHECK(misc_cc.find("X_KFLOATING_SAVE") != std::string::npos);
  V060_XAM_FPU_CHECK(misc_cc.find("GlobalFloatingPointSavePool") !=
                     std::string::npos);
  V060_XAM_FPU_CHECK(
      xthread_cc.find("ReleaseFloatingPointSaveSlotsForThread") !=
      std::string::npos);
  V060_XAM_FPU_CHECK(kstate_cc.find("ResetFloatingPointSaveSlots") !=
                     std::string::npos);
  V060_XAM_FPU_CHECK(
      misc_cc.find("DECLARE_XBOXKRNL_EXPORT1(KeSaveFloatingPointState, kNone, "
                   "kImplemented)") != std::string::npos);
  V060_XAM_FPU_CHECK(
      misc_cc.find("DECLARE_XBOXKRNL_EXPORT1(KeRestoreFloatingPointState, "
                   "kNone, kImplemented)") != std::string::npos);
  V060_XAM_FPU_CHECK(tbl_inc.find("KeSaveFloatingPointState") !=
                     std::string::npos);
  V060_XAM_FPU_CHECK(tbl_inc.find("KeRestoreFloatingPointState") !=
                     std::string::npos);
}

}  // namespace

int main() {
  TestMemoryUnitRoutingAndEnumeration();
  TestFloatingPointSavePoolAndCleanup();
  TestKernelAndXamSourceContracts();
  std::printf("v060_xam_mu_fpu_state_test: PASS\n");
  return 0;
}
