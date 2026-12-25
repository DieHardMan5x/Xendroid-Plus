/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_PATCHER_H_
#define XENIA_PATCHER_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "xenia/memory.h"
#include "xenia/patcher/live_patch_controller.h"
#include "xenia/patcher/patch_db.h"

namespace xe {
namespace patcher {

class Patcher {
 public:
  explicit Patcher(std::filesystem::path patches_dir);
  ~Patcher();

  void ApplyPatch(Memory* memory, const PatchInfoEntry* patch);
  // |is_dll| is true for DLLs and plugins, which never become the active title.
  void ApplyPatchesForTitle(Memory* memory, const uint32_t title_id,
                            const std::optional<uint64_t> hash,
                            bool is_dll = false);

  bool IsAnyPatchApplied() { return is_any_patch_applied_; }

  // XenDroid (L10): the hashes the patches of [title_id] were matched against,
  // in loading order (the main executable first), so the app can tell a player
  // whether a patch file is for their game's version. At most kMaxModuleHashes.
  std::vector<uint64_t> ModuleHashes(uint32_t title_id) const;

  // Xendroid+ 0.6.0: Live Patches & Cheats runtime host bridge.
  struct RuntimeHooks {
    std::function<bool(uint32_t guest_addr, size_t size)> is_executable;
    std::function<void()> begin_safepoint;
    std::function<void()> end_safepoint;
    std::function<void(uint32_t guest_addr, size_t size)> invalidate_code_range;
    std::function<MultiplayerSessionKind()> active_multiplayer;
  };

  void AttachLiveRuntime(Memory* memory, RuntimeHooks hooks);
  void DetachLiveRuntime();

  LivePatchController& live_controller() { return live_controller_; }
  const LivePatchController& live_controller() const {
    return live_controller_;
  }

  std::string ListLivePatchesJson() const;
  LivePatchOpResult SetLivePatchEnabled(const std::string& patch_id,
                                        bool enabled, bool persist_to_file);
  size_t DisableAllLiveCheats();
  size_t OnMultiplayerSessionStateChanged(MultiplayerSessionKind kind);
  size_t RevertAllLivePatches();
  int32_t ImportLivePatch(const std::string& file_name,
                          const std::string& toml_content);
  bool achievements_tainted_by_cheat() const {
    return live_controller_.achievements_tainted_by_cheat();
  }

 private:
  class MemoryLivePatchHost;
  static constexpr size_t kMaxModuleHashes = 16;

  static std::string MakePatchId(const std::string& filename,
                                 size_t patch_index);
  static bool ParsePatchId(const std::string& patch_id,
                           std::string& out_filename,
                           size_t& out_index);
  static LivePatchRecord ToLivePatchRecord(const std::string& filename,
                                           size_t patch_index,
                                           const PatchInfoEntry& entry);

  PatchDB* patch_db_;
  bool is_any_patch_applied_;
  mutable std::mutex module_hashes_mutex_;
  std::vector<std::pair<uint32_t, uint64_t>> module_hashes_;
  std::unique_ptr<MemoryLivePatchHost> live_host_;
  LivePatchController live_controller_;
};

}  // namespace patcher
}  // namespace xe
#endif
