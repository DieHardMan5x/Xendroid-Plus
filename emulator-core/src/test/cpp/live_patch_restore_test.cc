// A save state load replaces guest memory under the live patches. These check
// that memory, the switches the game menu shows and the translated code agree
// after it.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "xenia/patcher/live_patch_controller.h"

#define CHECK(cond)                                                      \
  do {                                                                   \
    if (!(cond)) {                                                       \
      std::fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      std::exit(1);                                                      \
    }                                                                    \
  } while (0)

namespace {

using namespace xe::patcher;
using Bytes = std::vector<uint8_t>;
using Action = RestoredRangeAction;

constexpr uint32_t kText = 0x82000000u;
constexpr uint32_t kData = 0x83000000u;
constexpr uint32_t kDll = 0x90000000u;
constexpr size_t kSize = 0x100;

const Bytes kOff = {1, 2, 3, 4};
const Bytes kOn = {9, 9, 9, 9};
const Bytes kOther = {7, 7, 7, 7};

struct Page {
  Bytes bytes = Bytes(kSize, 0);
  bool read_only = false;
  bool code = false;
  bool mapped = true;
  // Listed by the page table, but the host never committed it.
  bool faults = false;
};

struct FakeHost final : LivePatchHost {
  std::map<uint32_t, Page> pages;
  bool fail_writes = false;
  int unmapped_accesses = 0;
  int writes = 0;
  MultiplayerSessionKind mp = MultiplayerSessionKind::kNone;
  std::vector<uint32_t> invalidated;

  FakeHost() {
    pages[kText].read_only = pages[kText].code = true;
    pages[kDll].read_only = pages[kDll].code = true;
    pages[kDll].mapped = false;
    pages[kData];
    for (auto& [base, page] : pages) {
      Put(base, kOff);
      Put(base + 0x10, kOff);
    }
  }
  void Put(uint32_t addr, const Bytes& b) {
    std::memcpy(&pages[addr & ~0xFFFu].bytes[addr & 0xFFFu], b.data(),
                b.size());
  }
  Bytes Get(uint32_t addr) {
    const Bytes& b = pages[addr & ~0xFFFu].bytes;
    return Bytes(b.begin() + (addr & 0xFFFu), b.begin() + (addr & 0xFFFu) + 4);
  }
  bool ReadGuestBytes(uint32_t addr, uint8_t* out, size_t size) override {
    Page& page = pages.at(addr & ~0xFFFu);
    unmapped_accesses += !page.mapped || page.faults;
    std::memcpy(out, &page.bytes[addr & 0xFFFu], size);
    return true;
  }
  bool WriteGuestBytes(uint32_t addr, const uint8_t* data, size_t size,
                       bool) override {
    Page& page = pages.at(addr & ~0xFFFu);
    unmapped_accesses += !page.mapped;
    if (fail_writes) return false;
    ++writes;
    std::memcpy(&page.bytes[addr & 0xFFFu], data, size);
    return true;
  }
  bool IsExecutableAddress(uint32_t addr, size_t) const override {
    return pages.at(addr & ~0xFFFu).code;
  }
  GuestRangeAccess QueryGuestRange(uint32_t addr, size_t) const override {
    const Page& page = pages.at(addr & ~0xFFFu);
    return !page.mapped     ? GuestRangeAccess::kUnavailable
           : page.read_only ? GuestRangeAccess::kReadOnly
                            : GuestRangeAccess::kWritable;
  }
  void InvalidateCodeRange(uint32_t addr, size_t) override {
    invalidated.push_back(addr);
  }
  MultiplayerSessionKind ActiveMultiplayerSession() const override {
    return mp;
  }
};

LivePatchRecord Patch(const std::string& id, std::vector<uint32_t> addrs,
                      const Bytes& bytes = kOn, const char* name = "60 FPS") {
  LivePatchRecord rec;
  rec.id = id;
  rec.file_name = "t.patch.toml";
  rec.name = name;
  for (uint32_t addr : addrs) rec.writes.push_back({addr, bytes});
  return rec;
}

struct Session {
  FakeHost host;
  LivePatchController ctrl{&host};

  explicit Session(std::vector<LivePatchRecord> records) {
    ctrl.SetCatalog(0x4D5307E6u, std::move(records));
  }
  void Set(const std::string& id, bool on) {
    CHECK(ctrl.SetPatchEnabled(id, on).status == LivePatchStatus::kOkLive);
  }
  // The order Emulator::RestoreFromStream uses.
  MemoryRestoreResult Load(const std::map<uint32_t, Page>& saved,
                           bool complete = true) {
    auto lock = ctrl.LockGuestMemory();
    ctrl.BeginMemoryRestore();
    host.pages = saved;
    host.invalidated.clear();
    host.writes = 0;
    const auto result = ctrl.FinishMemoryRestore(complete);
    CHECK(host.unmapped_accesses == 0);
    return result;
  }
  LivePatchSnapshot Shown(const std::string& id) {
    for (auto& snap : ctrl.ListPatches()) {
      if (snap.id == id) return snap;
    }
    CHECK(false);
    return {};
  }
  bool On(const std::string& id) {
    const auto snap = Shown(id);
    CHECK(snap.enabled == snap.applied_live);
    return snap.enabled;
  }
};

void TestRangeDecision() {
  auto decide = [](bool active, bool read_only, const Bytes* session,
                   const Bytes* restored, const Bytes* original,
                   bool saved_with_patch = true) {
    return DecideRestoredRange({active, read_only, &kOn, session, restored,
                                original, saved_with_patch});
  };
  // Read-only: the session's bytes, whatever the save state had.
  CHECK(decide(true, true, &kOn, &kOff, &kOff) == Action::kWriteSession);
  CHECK(decide(false, true, &kOff, &kOn, nullptr) == Action::kWriteSession);
  CHECK(decide(false, true, &kOff, &kOther, &kOff) == Action::kWriteSession);
  CHECK(decide(true, true, &kOn, &kOn, &kOff) == Action::kKeep);
  // On, but the module was loaded again without it.
  CHECK(decide(true, true, &kOff, &kOff, &kOff) == Action::kWritePatch);
  CHECK(decide(true, true, &kOff, &kOn, &kOff) == Action::kKeep);
  // Writable: only bytes this session knows are replaced.
  CHECK(decide(true, false, &kOn, &kOff, &kOff) == Action::kWritePatch);
  CHECK(decide(true, false, &kOn, &kOther, &kOff) == Action::kKeep);
  CHECK(decide(true, false, &kOn, &kOff, nullptr) == Action::kKeep);
  CHECK(decide(false, false, &kOff, &kOn, &kOff) == Action::kWriteOriginal);
  CHECK(decide(false, false, &kOff, &kOn, &kOff, false) == Action::kKeep);
  CHECK(decide(false, false, &kOff, &kOn, nullptr) == Action::kKeep);
  CHECK(decide(false, false, &kOn, &kOn, &kOff) == Action::kKeep);
  CHECK(decide(false, false, &kOff, &kOther, &kOff) == Action::kKeep);
  // Not mapped after the load.
  CHECK(decide(true, true, &kOn, nullptr, &kOff) == Action::kKeep);
}

void TestCodeKeepsTheSession() {
  Session s({Patch("p", {kText})});
  const auto off = s.host.pages;
  s.Set("p", true);
  const auto on = s.host.pages;

  // Saved off, loaded on.
  CHECK(s.Load(off).session_ranges == 1);
  CHECK(s.host.Get(kText) == kOn && s.On("p"));
  // The code translated from these bytes is still right.
  CHECK(s.host.invalidated.empty());

  // Saved on, loaded off.
  s.Set("p", false);
  s.Load(on);
  CHECK(s.host.Get(kText) == kOff && !s.On("p"));
  CHECK(s.host.invalidated.empty());

  // Saved with another version of the patch.
  auto other = on;
  s.host.pages.swap(other);
  s.host.Put(kText, kOther);
  s.host.pages.swap(other);
  s.Load(other);
  CHECK(s.host.Get(kText) == kOff && !s.On("p"));
}

void TestDataFollowsTheSwitch() {
  Session s({Patch("p", {kData})});
  const auto off = s.host.pages;
  s.Set("p", true);
  const auto on = s.host.pages;

  CHECK(s.Load(off).reapplied_ranges == 1);
  CHECK(s.host.Get(kData) == kOn && s.On("p"));

  s.Set("p", false);
  CHECK(s.Load(on).reverted_ranges == 1);
  CHECK(s.host.Get(kData) == kOff && !s.On("p"));

  // The switch still works both ways.
  s.Set("p", true);
  CHECK(s.host.Get(kData) == kOn);
  s.Set("p", false);
  CHECK(s.host.Get(kData) == kOff);
}

void TestDataTheGameChanged() {
  // Neither the patch nor what it replaced: the save state's value stays and
  // the menu stops showing the patch on.
  Session s({Patch("p", {kData})});
  s.Set("p", true);
  auto saved = s.host.pages;
  std::memcpy(&saved[kData].bytes[0], kOther.data(), 4);
  CHECK(s.Load(saved).switched_off == 1);
  CHECK(s.host.writes == 0);
  CHECK(s.host.Get(kData) == kOther && !s.On("p"));

  // The game had overwritten it before the load as well: nothing changed.
  Session t({Patch("p", {kData})});
  t.Set("p", true);
  t.host.Put(kData, kOther);
  CHECK(t.Load(t.host.pages).switched_off == 0);
  CHECK(t.On("p"));
}

void TestOtherSessionPatchedData() {
  // Saved on in another session; this one started with the patch off and never
  // saw the original bytes replaced.
  Session s({Patch("p", {kData, kData + 0x10}),
             Patch("half", {kData, kData + 0x20})});
  auto saved = s.host.pages;
  std::memcpy(&saved[kData].bytes[0], kOn.data(), 4);
  std::memcpy(&saved[kData].bytes[0x10], kOn.data(), 4);
  CHECK(s.Load(saved).switched_on == 1);
  CHECK(s.host.writes == 0);
  CHECK(s.On("p") && !s.On("half"));
  // Turning it off works, which is what the switch is for.
  s.Set("p", false);
  CHECK(s.host.Get(kData) == kOff && s.host.Get(kData + 0x10) == kOff);

  // A value that already matched before the load isn't a patch.
  Session t({Patch("p", {kData})});
  t.host.Put(kData, kOn);
  CHECK(t.Load(t.host.pages).switched_on == 0 && !t.On("p"));
}

void TestCheatInMultiplayer() {
  Session s({Patch("c", {kData}, kOn, "Infinite Ammo")});
  auto saved = s.host.pages;
  std::memcpy(&saved[kData].bytes[0], kOn.data(), 4);
  s.host.mp = MultiplayerSessionKind::kSystemLinkP2p;
  s.Load(saved);
  CHECK(s.host.Get(kData) == kOff && !s.On("c"));
}

void TestShortPatchMatchingTheGamesValue() {
  const Bytes one = {1};
  const auto put = [](std::map<uint32_t, Page>& pages, uint32_t addr,
                      uint8_t value) {
    pages[addr & ~0xFFFu].bytes[addr & 0xFFFu] = value;
  };
  constexpr uint32_t kFlag = kData + 0x40;

  // Used in this session, then a save state in which the game itself had set
  // the flag.
  Session s({Patch("c", {kFlag}, one, "Infinite Ammo")});
  s.Set("c", true);
  s.Set("c", false);
  auto saved = s.host.pages;
  put(saved, kFlag, 1);
  CHECK(s.Load(saved).reverted_ranges == 0);
  CHECK(s.host.writes == 0);
  CHECK(s.host.Get(kFlag)[0] == 1 && !s.On("c"));

  // Never used: the switch and the achievements stay as they were, in
  // multiplayer too.
  for (const auto mp : {MultiplayerSessionKind::kNone,
                        MultiplayerSessionKind::kSystemLinkP2p}) {
    Session t({Patch("c", {kFlag}, one, "Infinite Ammo")});
    t.host.mp = mp;
    auto other = t.host.pages;
    put(other, kFlag, 1);
    CHECK(t.Load(other).switched_on == 0);
    CHECK(t.host.writes == 0);
    CHECK(t.host.Get(kFlag)[0] == 1 && !t.On("c"));
    CHECK(!t.ctrl.achievements_tainted_by_cheat());
  }

  // Four bytes, but a value games use all the time.
  Session u({Patch("p", {kFlag}, {0, 0, 0, 1})});
  put(u.host.pages, kFlag + 3, 5);
  auto common = u.host.pages;
  put(common, kFlag + 3, 1);
  CHECK(u.Load(common).switched_on == 0 && !u.On("p"));

  // On stays on, whoever wrote the value.
  Session v({Patch("p", {kFlag}, one)});
  const auto off = v.host.pages;
  v.Set("p", true);
  CHECK(v.Load(v.host.pages).switched_off == 0 && v.On("p"));
  CHECK(v.Load(off).reapplied_ranges == 1);
  CHECK(v.host.Get(kFlag)[0] == 1 && v.On("p"));
}

void TestCodeTellsWhetherTheSaveHadThePatch() {
  constexpr uint32_t kFlag = kData + 0x40;
  auto rec = Patch("p", {kText});
  rec.writes.push_back({kFlag, {1}});
  Session s({rec});
  s.Set("p", true);
  const auto on = s.host.pages;
  s.Set("p", false);
  const auto off = s.host.pages;

  // The game never writes its code, so the flag came from the patch.
  CHECK(s.Load(on).reverted_ranges == 1);
  CHECK(s.host.Get(kFlag)[0] == 0 && s.host.Get(kText) == kOff && !s.On("p"));

  // And here it didn't.
  auto games = off;
  games[kData].bytes[0x40] = 1;
  CHECK(s.Load(games).reverted_ranges == 0);
  CHECK(s.host.Get(kFlag)[0] == 1 && !s.On("p"));

  // Not even a long value is the patch's when the code says it was off.
  auto wide = Patch("w", {kText, kData});
  Session t({wide});
  t.Set("w", true);
  t.Set("w", false);
  auto same = t.host.pages;
  std::memcpy(&same[kData].bytes[0], kOn.data(), 4);
  CHECK(t.Load(same).reverted_ranges == 0);
  CHECK(t.host.Get(kData) == kOn && !t.On("w"));
}

void TestPartOfThePatchIsLeft() {
  // The game changed one range after the save had the patch: the long value
  // still tells, a short one next to it doesn't.
  auto rec = Patch("p", {kData, kData + 0x10});
  rec.writes.push_back({kData + 0x40, {1}});
  Session s({rec});
  s.Set("p", true);
  auto saved = s.host.pages;
  s.Set("p", false);
  std::memcpy(&saved[kData].bytes[0x10], kOther.data(), 4);
  CHECK(s.Load(saved).reverted_ranges == 1);
  CHECK(s.host.Get(kData) == kOff && s.host.Get(kData + 0x10) == kOther);
  CHECK(s.host.Get(kData + 0x40)[0] == 1 && !s.On("p"));
}

void TestAlternativesAtOneAddress() {
  // Saved with 16:10, loaded with 21:9 on.
  Session s({Patch("wide", {kData}, kOther), Patch("tall", {kData}, kOn)});
  s.Set("tall", true);
  const auto tall = s.host.pages;
  s.Set("tall", false);
  s.Set("wide", true);
  s.Load(tall);
  CHECK(s.host.Get(kData) == kOther && s.On("wide") && !s.On("tall"));
  s.Set("wide", false);
  CHECK(s.host.Get(kData) == kOff);
}

void TestModules() {
  // Loaded in this session, missing from the save state.
  Session s({Patch("p", {kDll})});
  const auto without = s.host.pages;
  s.host.pages[kDll].mapped = true;
  s.Set("p", true);
  s.Load(without);
  CHECK(!s.On("p"));
  CHECK(s.host.invalidated.size() == 1);
  CHECK(s.ctrl.SetPatchEnabled("p", true).status ==
        LivePatchStatus::kMemoryAccessFailed);
  CHECK(s.host.unmapped_accesses == 0);

  // The kernel section loads the module again, without its patch.
  Session t({Patch("p", {kDll})});
  t.host.pages[kDll].mapped = true;
  const auto unpatched = t.host.pages;
  t.Set("p", true);
  t.host.pages = unpatched;
  t.Load(unpatched);
  CHECK(t.host.Get(kDll) == kOn && t.On("p"));
  CHECK(t.host.invalidated == std::vector<uint32_t>{kDll});
}

void TestRestartPatchKeepsItsChoice() {
  auto rec = Patch("p", {kData});
  rec.explicit_requires_restart = true;
  Session s({rec});
  s.host.Put(kData, kOn);
  s.ctrl.RecordBootAppliedPatch("p", {{kData, kOff}});
  auto saved = s.host.pages;
  std::memcpy(&saved[kData].bytes[0], kOther.data(), 4);
  s.Load(saved);
  CHECK(s.Shown("p").enabled && !s.Shown("p").applied_live);
}

void TestFailedLoad() {
  // The load died before it reached the data heap; code is already replaced.
  Session s({Patch("p", {kText, kData}), Patch("dll", {kDll})});
  auto saved = s.host.pages;
  s.Set("p", true);
  saved[kData] = s.host.pages[kData];
  // The page table lists the module, but its pages were never committed.
  saved[kDll].mapped = saved[kDll].faults = true;
  std::memcpy(&saved[kDll].bytes[0], kOn.data(), 4);
  s.Load(saved, /*complete=*/false);
  CHECK(s.host.Get(kText) == kOn && s.host.Get(kData) == kOn && s.On("p"));
  CHECK(s.host.Get(kDll) == kOn && !s.On("dll"));

  // Memory can't be written: the switch follows what is there.
  Session t({Patch("p", {kData})});
  const auto off = t.host.pages;
  t.Set("p", true);
  t.host.fail_writes = true;
  CHECK(t.Load(off).failed_writes == 1);
  CHECK(!t.On("p"));

  // A load that never got to the memory section changes nothing.
  Session u({Patch("p", {kData})});
  u.Set("p", true);
  { auto lock = u.ctrl.LockGuestMemory(); }
  CHECK(u.ctrl.FinishMemoryRestore(true).switched_off == 0 && u.On("p"));
}

void TestModuleUnloadedUnderThePatch() {
  // The title frees a DLL that has a patch on: nothing is written there.
  Session s({Patch("p", {kDll, kData}), Patch("c", {kDll + 0x10}, kOn, "cheat")});
  s.host.pages[kDll].mapped = true;
  s.Set("p", true);
  s.Set("c", true);
  s.host.pages[kDll].mapped = false;
  s.Set("p", false);
  CHECK(s.host.unmapped_accesses == 0);
  CHECK(s.host.Get(kData) == kOff && !s.On("p"));
  s.ctrl.RevertAllLivePatches();
  CHECK(s.host.unmapped_accesses == 0 && !s.On("c"));

  // Another DLL took the address: its code stays, and the patch starts over from it.
  Session t({Patch("p", {kDll})});
  t.host.pages[kDll].mapped = true;
  t.Set("p", true);
  t.host.Put(kDll, kOther);
  t.Set("p", false);
  CHECK(t.host.Get(kDll) == kOther && !t.On("p"));
  t.Set("p", true);
  t.Set("p", false);
  CHECK(t.host.Get(kDll) == kOther);

  // Constants of a DLL are told apart the same way.
  Session r({Patch("p", {kDll})});
  r.host.pages[kDll].mapped = true;
  r.host.pages[kDll].code = false;
  r.Set("p", true);
  r.host.Put(kDll, kOther);
  r.Set("p", false);
  CHECK(r.host.Get(kDll) == kOther);

  // Two patches the boot wrote over the same code, undone in either order.
  for (const bool wide_first : {true, false}) {
    auto wide = Patch("wide", {kText}, {8, 8, 8, 8, 8, 8, 8, 8});
    auto narrow = Patch("narrow", {kText + 4});
    wide.enabled = narrow.enabled = true;
    Session o({wide, narrow});
    const Bytes before = {1, 2, 3, 4, 0, 0, 0, 0};
    o.ctrl.RecordBootAppliedPatch("wide", {{kText, before}});
    o.host.Put(kText, wide.writes[0].bytes);
    o.ctrl.RecordBootAppliedPatch("narrow", {{kText + 4, {8, 8, 8, 8}}});
    o.host.Put(kText + 4, kOn);
    o.Set(wide_first ? "wide" : "narrow", false);
    o.Set(wide_first ? "narrow" : "wide", false);
    CHECK(o.host.Get(kText) == kOff);
    CHECK(o.host.Get(kText + 4) == Bytes(4, 0));
  }

  // A patch that writes twice over the same bytes (Saints Row's fonts).
  for (const bool code : {true, false}) {
    auto twice = Patch("p", {kText}, Bytes(8, 0));
    twice.writes.push_back({kText, kOn});
    Session o({twice});
    o.host.pages[kText].code = code;
    o.host.Put(kText + 4, kOther);
    o.Set("p", true);
    o.Set("p", false);
    CHECK(o.host.Get(kText) == kOff && o.host.Get(kText + 4) == kOther);
  }

  // Data is the game's to change: turning the patch off still puts it back.
  Session u({Patch("p", {kData})});
  u.Set("p", true);
  u.host.Put(kData, kOther);
  u.Set("p", false);
  CHECK(u.host.Get(kData) == kOff);
}

void TestSwitchWaitsForTheLoad() {
  Session s({Patch("p", {kText, kData})});
  const auto off = s.host.pages;
  std::atomic<bool> done{false};
  std::thread menu;
  {
    auto lock = s.ctrl.LockGuestMemory();
    s.ctrl.BeginMemoryRestore();
    menu = std::thread([&] {
      s.ctrl.SetPatchEnabled("p", true);
      done = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(!done);
    CHECK(s.host.Get(kText) == kOff);
    s.host.pages = off;
    s.ctrl.FinishMemoryRestore(true);
    // A module's imports register their patches on this thread.
    s.ctrl.MergeImportedFile(0x4D5307E6u, "b.patch.toml", {});
  }
  menu.join();
  CHECK(s.host.Get(kText) == kOn && s.host.Get(kData) == kOn && s.On("p"));
}

}  // namespace

int main() {
  TestRangeDecision();
  TestCodeKeepsTheSession();
  TestDataFollowsTheSwitch();
  TestDataTheGameChanged();
  TestOtherSessionPatchedData();
  TestCheatInMultiplayer();
  TestShortPatchMatchingTheGamesValue();
  TestCodeTellsWhetherTheSaveHadThePatch();
  TestPartOfThePatchIsLeft();
  TestAlternativesAtOneAddress();
  TestModules();
  TestRestartPatchKeepsItsChoice();
  TestFailedLoad();
  TestModuleUnloadedUnderThePatch();
  TestSwitchWaitsForTheLoad();
  std::printf("live_patch_restore_test: ALL PASSED\n");
  return 0;
}
