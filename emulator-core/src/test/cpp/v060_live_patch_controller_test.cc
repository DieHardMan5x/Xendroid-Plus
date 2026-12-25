// Native C++20 unit tests for Xendroid+ 0.6.0 LivePatchController.
// Covers:
//  1. Transactional apply/revert with exact byte-for-byte original restoration
//  2. Optional TOML metadata (category, live_safe, requires_restart) + EN/PT-BR/ES fallback
//  3. False-positive protection ("Fix score counter", "Corrigir erro" != cheat)
//  4. Selective JIT InvalidateCodeRange + host I-cache flush for .text vs zero flush for .data
//  5. Address conflict detection (including partial overlap & high-address overflow safety)
//  6. Hard multiplayer guard (Xbox Live + System Link P2P) + auto-revert on MP entry
//  7. RevertAllLivePatches() on unload/exit & idempotency
//  8. Session achievements_tainted_by_cheat tracking & JSON serialization

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "xenia/patcher/live_patch_controller.h"

namespace {

using xe::patcher::ClassifyPatchCategory;
using xe::patcher::LivePatchCategory;
using xe::patcher::LivePatchController;
using xe::patcher::LivePatchHost;
using xe::patcher::LivePatchRecord;
using xe::patcher::LivePatchStatus;
using xe::patcher::LivePatchWrite;
using xe::patcher::MultiplayerSessionKind;
using xe::patcher::PatchRangesOverlap;

struct FakeHost final : public LivePatchHost {
  // Guest RAM model:
  //   0x82000000..0x82000FFF -> executable .text segment
  //   0x83000000..0x83000FFF -> writable .data segment
  static constexpr uint32_t kTextBase = 0x82000000u;
  static constexpr uint32_t kTextSize = 0x1000u;
  static constexpr uint32_t kDataBase = 0x83000000u;
  static constexpr uint32_t kDataSize = 0x1000u;

  std::vector<uint8_t> text_mem;
  std::vector<uint8_t> data_mem;
  MultiplayerSessionKind mp_kind = MultiplayerSessionKind::kNone;
  bool fail_next_write = false;
  int safepoint_begins = 0;
  int safepoint_ends = 0;
  std::vector<std::pair<uint32_t, size_t>> jit_invalidations;
  std::vector<std::pair<uint32_t, size_t>> icache_flushes;

  FakeHost() : text_mem(kTextSize, 0x60u), data_mem(kDataSize, 0x11u) {
    // Seed distinctive bytes so byte-exact restore assertions are airtight.
    for (uint32_t i = 0; i < kTextSize; ++i) {
      text_mem[i] = static_cast<uint8_t>((i * 7u + 3u) & 0xFFu);
    }
    for (uint32_t i = 0; i < kDataSize; ++i) {
      data_mem[i] = static_cast<uint8_t>((i * 13u + 5u) & 0xFFu);
    }
  }

  uint8_t* Resolve(uint32_t addr, size_t size) {
    if (addr >= kTextBase &&
        static_cast<uint64_t>(addr) + size <= kTextBase + kTextSize) {
      return text_mem.data() + (addr - kTextBase);
    }
    if (addr >= kDataBase &&
        static_cast<uint64_t>(addr) + size <= kDataBase + kDataSize) {
      return data_mem.data() + (addr - kDataBase);
    }
    return nullptr;
  }

  bool ReadGuestBytes(uint32_t guest_addr, uint8_t* out_buf,
                      size_t size) override {
    uint8_t* p = Resolve(guest_addr, size);
    if (!p) return false;
    std::memcpy(out_buf, p, size);
    return true;
  }

  bool WriteGuestBytes(uint32_t guest_addr, const uint8_t* data, size_t size,
                       bool /*is_executable_hint*/) override {
    if (fail_next_write) {
      fail_next_write = false;
      return false;
    }
    uint8_t* p = Resolve(guest_addr, size);
    if (!p) return false;
    std::memcpy(p, data, size);
    return true;
  }

  bool IsExecutableAddress(uint32_t guest_addr, size_t size) const override {
    return guest_addr >= kTextBase &&
           static_cast<uint64_t>(guest_addr) + size <= kTextBase + kTextSize;
  }

  xe::patcher::GuestRangeAccess QueryGuestRange(uint32_t guest_addr,
                                                size_t size) const override {
    if (!const_cast<FakeHost*>(this)->Resolve(guest_addr, size)) {
      return xe::patcher::GuestRangeAccess::kUnavailable;
    }
    return IsExecutableAddress(guest_addr, size)
               ? xe::patcher::GuestRangeAccess::kReadOnly
               : xe::patcher::GuestRangeAccess::kWritable;
  }

  void BeginCodePatchSafepoint() override { ++safepoint_begins; }
  void EndCodePatchSafepoint() override { ++safepoint_ends; }

  void InvalidateCodeRange(uint32_t guest_addr, size_t size) override {
    jit_invalidations.emplace_back(guest_addr, size);
  }

  void ClearHostInstructionCache(uint32_t guest_addr, size_t size) override {
    icache_flushes.emplace_back(guest_addr, size);
  }

  MultiplayerSessionKind ActiveMultiplayerSession() const override {
    return mp_kind;
  }
};

void TestCategoryClassification() {
  // Explicit TOML metadata always wins.
  assert(ClassifyPatchCategory("cheat", "Unlock 60 FPS", "") ==
         LivePatchCategory::kCheat);
  assert(ClassifyPatchCategory("fix", "Infinite Loop Crash", "") ==
         LivePatchCategory::kFix);
  assert(ClassifyPatchCategory("fps", "Smooth camera", "") ==
         LivePatchCategory::kFps);
  assert(ClassifyPatchCategory("aspect", "21:9 patch", "") ==
         LivePatchCategory::kAspect);

  // Multilingual EN / PT-BR / ES heuristic fallback.
  assert(ClassifyPatchCategory("", "God Mode", "") == LivePatchCategory::kCheat);
  assert(ClassifyPatchCategory("", "No Reload", "") ==
         LivePatchCategory::kCheat);
  assert(ClassifyPatchCategory("", "Munição Infinita", "Sem recarga") ==
         LivePatchCategory::kCheat);
  assert(ClassifyPatchCategory("", "Dinheiro Infinito", "Trapaça de ouro") ==
         LivePatchCategory::kCheat);
  assert(ClassifyPatchCategory("", "Vida infinita y sin retroceso", "Truco") ==
         LivePatchCategory::kCheat);
  assert(ClassifyPatchCategory("", "Moon Jump", "") ==
         LivePatchCategory::kCheat);

  // Guard against false positives on bug fixes / aspect / FPS.
  assert(ClassifyPatchCategory("", "Fix score counter", "Fixes negative wrap") ==
         LivePatchCategory::kFix);
  assert(ClassifyPatchCategory("", "Corrigir travamento na tela inicial", "") ==
         LivePatchCategory::kFix);
  assert(ClassifyPatchCategory("", "Arreglar error de sombra", "") ==
         LivePatchCategory::kFix);
  assert(ClassifyPatchCategory("", "60 FPS Unlock", "") ==
         LivePatchCategory::kFps);
  assert(ClassifyPatchCategory("", "21:9 Ultrawide Aspect Ratio", "") ==
         LivePatchCategory::kAspect);
}

void TestOverlapArithmetic() {
  assert(PatchRangesOverlap(0x82001000u, 4, 0x82001000u, 4));
  assert(PatchRangesOverlap(0x82001000u, 4, 0x82001003u, 4));
  assert(!PatchRangesOverlap(0x82001000u, 4, 0x82001004u, 4));
  assert(!PatchRangesOverlap(0x82001000u, 0, 0x82001000u, 4));
  // High-address wrap guard (uses 64-bit end calculation).
  assert(PatchRangesOverlap(0xFFFFFFFCu, 4, 0xFFFFFFFEu, 2));
}

void TestTransactionalApplyRevertAndJitInvalidation() {
  FakeHost host;
  LivePatchController ctrl(&host);

  const uint32_t text_addr = FakeHost::kTextBase + 0x100u;
  const uint32_t data_addr = FakeHost::kDataBase + 0x200u;
  const std::vector<uint8_t> orig_text(host.text_mem.begin() + 0x100,
                                       host.text_mem.begin() + 0x104);
  const std::vector<uint8_t> orig_data(host.data_mem.begin() + 0x200,
                                       host.data_mem.begin() + 0x204);

  LivePatchRecord text_fix;
  text_fix.id = "4D5307E6.patch.toml#0";
  text_fix.file_name = "4D5307E6.patch.toml";
  text_fix.name = "60 FPS Unlock";
  text_fix.writes = {{text_addr, {0x60, 0x00, 0x00, 0x00}}};

  LivePatchRecord data_cheat;
  data_cheat.id = "4D5307E6.patch.toml#1";
  data_cheat.file_name = "4D5307E6.patch.toml";
  data_cheat.name = "Munição Infinita";
  data_cheat.writes = {{data_addr, {0x00, 0x00, 0x03, 0xE7}}};

  LivePatchRecord restart_only;
  restart_only.id = "4D5307E6.patch.toml#2";
  restart_only.file_name = "4D5307E6.patch.toml";
  restart_only.name = "Heap Layout Fix";
  restart_only.explicit_requires_restart = true;
  restart_only.writes = {{data_addr + 0x40u, {0xDE, 0xAD, 0xBE, 0xEF}}};

  ctrl.SetCatalog(0x4D5307E6u, {text_fix, data_cheat, restart_only});
  assert(!ctrl.achievements_tainted_by_cheat());

  // 1) Enable .text patch -> safepoint + JIT invalidation + icache flush.
  auto r1 = ctrl.SetPatchEnabled(text_fix.id, true);
  assert(r1.status == LivePatchStatus::kOkLive);
  assert(r1.applied_live);
  assert(host.safepoint_begins == 1 && host.safepoint_ends == 1);
  assert(host.jit_invalidations.size() == 1);
  assert(host.jit_invalidations[0].first == text_addr);
  assert(host.jit_invalidations[0].second == 4u);
  assert(host.icache_flushes.size() == 1);
  assert(host.text_mem[0x100] == 0x60 && host.text_mem[0x101] == 0x00);
  assert(!ctrl.achievements_tainted_by_cheat());  // FPS patch is NOT a cheat.

  // 2) Enable .data cheat -> NO JIT invalidation, NO safepoint, taints achievements.
  auto r2 = ctrl.SetPatchEnabled(data_cheat.id, true);
  assert(r2.status == LivePatchStatus::kOkLive);
  assert(host.safepoint_begins == 1 && host.safepoint_ends == 1);
  assert(host.jit_invalidations.size() == 1);
  assert(host.data_mem[0x200] == 0x00 && host.data_mem[0x203] == 0xE7);
  assert(ctrl.achievements_tainted_by_cheat());
  assert(ctrl.OriginalByteSnapshotCount() == 8u);

  // 3) Enable requires_restart patch -> returns kOkNextBoot, does NOT mutate RAM.
  const uint8_t before_restart_byte = host.data_mem[0x240];
  auto r3 = ctrl.SetPatchEnabled(restart_only.id, true);
  assert(r3.status == LivePatchStatus::kOkNextBoot);
  assert(!r3.applied_live);
  assert(host.data_mem[0x240] == before_restart_byte);

  // 4) Disable .text patch -> restores exact original bytes & re-invalidates JIT.
  auto r4 = ctrl.SetPatchEnabled(text_fix.id, false);
  assert(r4.status == LivePatchStatus::kOkLive);
  assert(std::equal(orig_text.begin(), orig_text.end(),
                    host.text_mem.begin() + 0x100));
  assert(host.safepoint_begins == 2 && host.safepoint_ends == 2);
  assert(host.jit_invalidations.size() == 2);
  assert(ctrl.OriginalByteSnapshotCount() == 4u);  // only data_cheat remains.

  // 5) RevertAllLivePatches() on unload/exit restores remaining bytes cleanly.
  const size_t reverted = ctrl.RevertAllLivePatches();
  assert(reverted == 1u);
  assert(std::equal(orig_data.begin(), orig_data.end(),
                    host.data_mem.begin() + 0x200));
  assert(ctrl.OriginalByteSnapshotCount() == 0u);
  assert(ctrl.ActivePatchCount() == 0u);
  // Idempotent second call.
  assert(ctrl.RevertAllLivePatches() == 0u);
}

void TestAddressConflictDetection() {
  FakeHost host;
  LivePatchController ctrl(&host);

  const uint32_t addr = FakeHost::kDataBase + 0x300u;
  LivePatchRecord p1;
  p1.id = "p#0";
  p1.file_name = "p.patch.toml";
  p1.name = "Aspect 16:10";
  p1.writes = {{addr, {0x3F, 0xCC, 0xCC, 0xCD}}};

  LivePatchRecord p2;
  p2.id = "p#1";
  p2.file_name = "p.patch.toml";
  p2.name = "Aspect 21:9";
  p2.writes = {{addr + 2u, {0x40, 0x15, 0x55, 0x55}}};

  ctrl.SetCatalog(0x545408A7u, {p1, p2});
  assert(ctrl.SetPatchEnabled(p1.id, true).status == LivePatchStatus::kOkLive);

  // Overlapping write must be rejected with conflict ID.
  auto conflict = ctrl.SetPatchEnabled(p2.id, true);
  assert(conflict.status == LivePatchStatus::kAddressConflict);
  assert(conflict.conflict_with_id == p1.id);

  // Snapshot list must surface conflict metadata for UI.
  auto snaps = ctrl.ListPatches();
  assert(snaps.size() == 2u);
  assert(snaps[1].conflict_with_id == p1.id);

  // Disabling p1 allows p2 to apply cleanly.
  assert(ctrl.SetPatchEnabled(p1.id, false).status == LivePatchStatus::kOkLive);
  assert(ctrl.SetPatchEnabled(p2.id, true).status == LivePatchStatus::kOkLive);
}

void TestMultiplayerGuardAndAutoRevert() {
  FakeHost host;
  LivePatchController ctrl(&host);

  const uint32_t cheat_addr = FakeHost::kDataBase + 0x400u;
  const uint32_t fps_addr = FakeHost::kTextBase + 0x400u;
  const std::vector<uint8_t> orig_cheat(host.data_mem.begin() + 0x400,
                                        host.data_mem.begin() + 0x404);

  LivePatchRecord cheat;
  cheat.id = "mp#0";
  cheat.file_name = "mp.patch.toml";
  cheat.name = "Infinite Ammo";
  cheat.writes = {{cheat_addr, {0x00, 0x00, 0x27, 0x0F}}};

  LivePatchRecord fps;
  fps.id = "mp#1";
  fps.file_name = "mp.patch.toml";
  fps.name = "60 FPS";
  fps.writes = {{fps_addr, {0x60, 0x00, 0x00, 0x00}}};

  ctrl.SetCatalog(0x4D5307E6u, {cheat, fps});
  assert(ctrl.SetPatchEnabled(cheat.id, true).status == LivePatchStatus::kOkLive);
  assert(ctrl.SetPatchEnabled(fps.id, true).status == LivePatchStatus::kOkLive);
  assert(ctrl.ActivePatchCount() == 2u);

  // Entering Xbox Live MUST auto-revert active cheats while keeping non-cheat FPS patch!
  host.mp_kind = MultiplayerSessionKind::kXboxLive;
  const size_t reverted_live =
      ctrl.OnMultiplayerSessionStateChanged(MultiplayerSessionKind::kXboxLive);
  assert(reverted_live == 1u);
  assert(std::equal(orig_cheat.begin(), orig_cheat.end(),
                    host.data_mem.begin() + 0x400));
  assert(ctrl.ActivePatchCount() == 1u);  // FPS patch stayed active.

  // Re-enabling cheat in Xbox Live MUST be blocked.
  auto blocked_live = ctrl.SetPatchEnabled(cheat.id, true);
  assert(blocked_live.status == LivePatchStatus::kBlockedXboxLive);
  assert(blocked_live.blocked_reason == "BLOCKED_LIVE");

  // Leaving MP restores ability to toggle cheat; entering System Link P2P blocks + auto-reverts too!
  host.mp_kind = MultiplayerSessionKind::kNone;
  assert(ctrl.OnMultiplayerSessionStateChanged(MultiplayerSessionKind::kNone) == 0u);
  assert(ctrl.SetPatchEnabled(cheat.id, true).status == LivePatchStatus::kOkLive);

  host.mp_kind = MultiplayerSessionKind::kSystemLinkP2p;
  const size_t reverted_p2p = ctrl.OnMultiplayerSessionStateChanged(
      MultiplayerSessionKind::kSystemLinkP2p);
  assert(reverted_p2p == 1u);
  assert(std::equal(orig_cheat.begin(), orig_cheat.end(),
                    host.data_mem.begin() + 0x400));

  auto blocked_p2p = ctrl.SetPatchEnabled(cheat.id, true);
  assert(blocked_p2p.status == LivePatchStatus::kBlockedSystemLinkP2p);
  assert(blocked_p2p.blocked_reason == "BLOCKED_P2P");

  // JSON includes multiplayerBlock, achievementsTainted, and blockedReason.
  const std::string json = ctrl.SerializeListJson();
  assert(json.find("\"titleId\":\"4D5307E6\"") != std::string::npos);
  assert(json.find("\"multiplayerBlock\":\"BLOCKED_P2P\"") != std::string::npos);
  assert(json.find("\"achievementsTainted\":true") != std::string::npos);
  assert(json.find("\"blockedReason\":\"BLOCKED_P2P\"") != std::string::npos);
}

void TestBootPatchSnapshotAndRevert() {
  FakeHost host;
  LivePatchController ctrl(&host);

  const uint32_t addr = FakeHost::kDataBase + 0x500u;
  const std::vector<uint8_t> pristine = {
      host.data_mem[0x500], host.data_mem[0x501],
      host.data_mem[0x502], host.data_mem[0x503]};

  LivePatchRecord boot_cheat;
  boot_cheat.id = "boot#0";
  boot_cheat.file_name = "boot.patch.toml";
  boot_cheat.name = "God Mode";
  boot_cheat.enabled = true;
  boot_cheat.writes = {{addr, {0xFF, 0xFF, 0xFF, 0xFF}}};

  ctrl.SetCatalog(0x4D530805u, {boot_cheat});
  // Simulate boot write + snapshot capture.
  host.data_mem[0x500] = 0xFF;
  host.data_mem[0x501] = 0xFF;
  host.data_mem[0x502] = 0xFF;
  host.data_mem[0x503] = 0xFF;
  ctrl.RecordBootAppliedPatch(boot_cheat.id, {{addr, pristine}});
  assert(ctrl.achievements_tainted_by_cheat());

  // DisableAllLiveCheats must restore pristine bytes captured before boot write!
  assert(ctrl.DisableAllLiveCheats() == 1u);
  assert(std::equal(pristine.begin(), pristine.end(),
                    host.data_mem.begin() + 0x500));
}

// A title that loads another one gets a new controller, whose host only learns
// of the multiplayer session after the file's enabled patches were applied.
void TestSetHostTurnsCheatsOffInMultiplayer() {
  for (const MultiplayerSessionKind kind :
       {MultiplayerSessionKind::kXboxLive,
        MultiplayerSessionKind::kSystemLinkP2p, MultiplayerSessionKind::kNone}) {
    FakeHost host;
    LivePatchController ctrl(&host);
    const std::vector<uint8_t> data = host.data_mem;
    const std::vector<uint8_t> text = host.text_mem;

    LivePatchRecord cheat;
    cheat.id = "boot#0";
    cheat.file_name = "boot.patch.toml";
    cheat.name = "God Mode";
    cheat.enabled = true;
    cheat.writes = {{FakeHost::kDataBase + 0x500u, {0xFF, 0xFF, 0xFF, 0xFF}}};
    LivePatchRecord fps;
    fps.id = "boot#1";
    fps.file_name = "boot.patch.toml";
    fps.name = "60 FPS";
    fps.enabled = true;
    fps.writes = {{FakeHost::kTextBase + 0x400u, {0x60, 0x00, 0x00, 0x00}}};
    ctrl.SetCatalog(0x4D530805u, {cheat, fps});

    std::fill_n(host.data_mem.begin() + 0x500, 4, uint8_t(0xFF));
    ctrl.RecordBootAppliedPatch(
        cheat.id, {{FakeHost::kDataBase + 0x500u,
                    {data.begin() + 0x500, data.begin() + 0x504}}});
    std::copy(fps.writes[0].bytes.begin(), fps.writes[0].bytes.end(),
              host.text_mem.begin() + 0x400);
    ctrl.RecordBootAppliedPatch(
        fps.id, {{FakeHost::kTextBase + 0x400u,
                  {text.begin() + 0x400, text.begin() + 0x404}}});
    assert(ctrl.ActivePatchCount() == 2u);

    host.mp_kind = kind;
    const size_t reverted = ctrl.SetHost(&host);
    if (kind == MultiplayerSessionKind::kNone) {
      assert(reverted == 0u);
      assert(ctrl.ActivePatchCount() == 2u);
      assert(host.data_mem[0x500] == 0xFF);
    } else {
      assert(reverted == 1u);
      assert(ctrl.ActivePatchCount() == 1u);
      assert(host.data_mem == data);
    }
    assert(std::equal(fps.writes[0].bytes.begin(), fps.writes[0].bytes.end(),
                      host.text_mem.begin() + 0x400));
    assert(ctrl.SetHost(nullptr) == 0u);
  }
}

void TestModulesKeepTheTitlesCatalog() {
  constexpr uint32_t kTitle = 0x4D530805u;
  constexpr uint32_t kOtherTitle = 0x545408A7u;
  const uint32_t addr = FakeHost::kDataBase + 0x600u;
  auto cheat = [&](const char* file, uint32_t at) {
    LivePatchRecord rec;
    rec.id = std::string(file) + "#0";
    rec.file_name = file;
    rec.name = "God Mode";
    rec.enabled = true;
    rec.writes = {{at, {0x01}}};
    return rec;
  };
  // What Patcher::ApplyPatchesForTitle does with an enabled patch.
  auto boot = [](FakeHost& host, LivePatchController& ctrl,
                 const LivePatchRecord& rec) {
    uint8_t* p = host.Resolve(rec.writes[0].address, 1);
    const uint8_t original = *p;
    *p = 0x01;
    ctrl.RecordBootAppliedPatch(rec.id, {{rec.writes[0].address, {original}}});
  };

  // A plugin or DLL without patches loads after the cheat was applied.
  struct Module {
    uint32_t title_id;
    bool is_dll;
  };
  for (const Module module : {Module{0, true}, Module{kTitle, true},
                              Module{kOtherTitle, true}, Module{0, false},
                              Module{kTitle, false}}) {
    FakeHost host;
    LivePatchController ctrl(&host);
    const uint8_t original = host.data_mem[0x600];
    assert(original != 0x01);
    ctrl.RegisterModule(kTitle, false, {cheat("a.patch.toml", addr)});
    boot(host, ctrl, cheat("a.patch.toml", addr));

    ctrl.RegisterModule(module.title_id, module.is_dll, {});
    assert(ctrl.active_title_id() == kTitle);
    assert(ctrl.achievements_tainted_by_cheat());
    assert(ctrl.OriginalByteSnapshotCount() == 1u);
    assert(ctrl.ListPatches().size() == 1u);
    assert(ctrl.ListPatches()[0].applied_live);
    assert(ctrl.OnMultiplayerSessionStateChanged(
               MultiplayerSessionKind::kXboxLive) == 1u);
    assert(host.data_mem[0x600] == original);
  }

  // The DLLs a title imports finish loading before it does.
  {
    FakeHost host;
    LivePatchController ctrl(&host);
    const uint8_t original = host.data_mem[0x600];
    ctrl.RegisterModule(kOtherTitle, true, {cheat("dll.patch.toml", addr)});
    boot(host, ctrl, cheat("dll.patch.toml", addr));
    ctrl.RegisterModule(0, true, {});
    ctrl.RegisterModule(kTitle, false, {});
    assert(ctrl.active_title_id() == kTitle);
    assert(ctrl.ListPatches().size() == 1u);
    // One loaded later adds its patches to the title's.
    ctrl.RegisterModule(kOtherTitle, true, {cheat("b.patch.toml", addr + 1)});
    assert(ctrl.active_title_id() == kTitle);
    assert(ctrl.ListPatches().size() == 2u);
    ctrl.OnMultiplayerSessionStateChanged(MultiplayerSessionKind::kXboxLive);
    assert(host.data_mem[0x600] == original);
  }

  // Another title replaces everything, even without patches of its own.
  {
    FakeHost host;
    LivePatchController ctrl(&host);
    ctrl.RegisterModule(kTitle, false, {cheat("a.patch.toml", addr)});
    boot(host, ctrl, cheat("a.patch.toml", addr));
    ctrl.RegisterModule(kOtherTitle, false, {});
    assert(ctrl.active_title_id() == kOtherTitle);
    assert(ctrl.ListPatches().empty());
    assert(ctrl.OriginalByteSnapshotCount() == 0u);
    assert(!ctrl.achievements_tainted_by_cheat());
    assert(ctrl.SerializeListJson().find("\"titleId\":\"545408A7\"") !=
           std::string::npos);
  }
}

}  // namespace

int main() {
  TestCategoryClassification();
  TestOverlapArithmetic();
  TestTransactionalApplyRevertAndJitInvalidation();
  TestAddressConflictDetection();
  TestMultiplayerGuardAndAutoRevert();
  TestBootPatchSnapshotAndRevert();
  TestSetHostTurnsCheatsOffInMultiplayer();
  TestModulesKeepTheTitlesCatalog();
  std::printf("v060_live_patch_controller_test: ALL PASSED\n");
  return 0;
}
