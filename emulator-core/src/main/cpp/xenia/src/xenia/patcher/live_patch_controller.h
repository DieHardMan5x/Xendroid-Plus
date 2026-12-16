/**
 ******************************************************************************
 * Xendroid+ : Xbox 360 Emulator — Transactional Live Patch & Cheat Controller
 ******************************************************************************
 * Clean-room transactional runtime patch manager supporting:
 *  - Byte-granular original_bytes_ snapshot captured before the first write
 *  - Optional .patch.toml metadata (category, live_safe, requires_restart)
 *    with multilingual EN/PT-BR/ES heuristic fallback
 *  - Address overlap / conflict detection against active patches
 *  - Selective A64 JIT invalidation + host I-cache flush for .text writes
 *  - Strict Xbox Live + System Link P2P multiplayer cheat guard + auto-revert
 *  - Clean RevertAllLivePatches() on title unload / shutdown
 *  - Session achievements_tainted_by_cheat tracking
 ******************************************************************************
 */

#ifndef XENIA_PATCHER_LIVE_PATCH_CONTROLLER_H_
#define XENIA_PATCHER_LIVE_PATCH_CONTROLLER_H_

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace xe {
namespace patcher {

enum class LivePatchCategory : uint8_t {
  kUnknown = 0,
  kCheat = 1,
  kFix = 2,
  kFps = 3,
  kAspect = 4,
};

enum class MultiplayerSessionKind : uint8_t {
  kNone = 0,
  kXboxLive = 1,
  kSystemLinkP2p = 2,
};

enum class LivePatchStatus : int32_t {
  kOkLive = 0,
  kOkNextBoot = 1,
  kNotReady = -1,
  kNotFound = -2,
  kBlockedXboxLive = -3,
  kBlockedSystemLinkP2p = -4,
  kAddressConflict = -5,
  kRequiresRestart = -6,
  kMemoryAccessFailed = -7,
  kInvalidInput = -8,
};

struct LivePatchWrite {
  uint32_t address = 0;
  std::vector<uint8_t> bytes;
};

struct LivePatchRecord {
  std::string id;
  std::string file_name;
  std::string name;
  std::string description;
  std::string author;
  std::string raw_category;
  LivePatchCategory explicit_category = LivePatchCategory::kUnknown;
  LivePatchCategory effective_category = LivePatchCategory::kUnknown;
  std::optional<bool> explicit_live_safe;
  std::optional<bool> explicit_requires_restart;
  bool live_safe = true;
  bool requires_restart = false;
  bool enabled = false;
  bool applied_live = false;
  bool boot_applied = false;
  std::vector<LivePatchWrite> writes;
};

struct LivePatchSnapshot {
  std::string id;
  std::string file_name;
  std::string name;
  std::string description;
  std::string author;
  LivePatchCategory category = LivePatchCategory::kUnknown;
  bool live_safe = true;
  bool requires_restart = false;
  bool enabled = false;
  bool applied_live = false;
  bool touches_executable = false;
  std::string conflict_with_id;
  std::string conflict_with_name;
  std::string blocked_reason;
};

struct LivePatchOpResult {
  LivePatchStatus status = LivePatchStatus::kNotReady;
  std::string detail;
  std::string conflict_with_id;
  std::string blocked_reason;
  bool applied_live = false;
};

// Host abstraction for guest memory, executable-range detection, JIT/icache
// invalidation, and multiplayer session detection. Keeps LivePatchController
// 100% pure-logic testable without Android or full Xenia runtime dependencies.
class LivePatchHost {
 public:
  virtual ~LivePatchHost() = default;

  virtual bool ReadGuestBytes(uint32_t guest_addr, uint8_t* out_buf,
                              size_t size) = 0;
  virtual bool WriteGuestBytes(uint32_t guest_addr, const uint8_t* data,
                               size_t size, bool is_executable_hint) = 0;
  virtual bool IsExecutableAddress(uint32_t guest_addr, size_t size) const = 0;

  // Optional safepoint hooks called around .text writes.
  virtual void BeginCodePatchSafepoint() {}
  virtual void EndCodePatchSafepoint() {}

  // Selective JIT invalidation (e.g. Processor::InvalidateCodeRange) and host
  // I-cache maintenance (__builtin___clear_cache) for executable writes.
  virtual void InvalidateCodeRange(uint32_t guest_addr, size_t size) = 0;
  virtual void ClearHostInstructionCache(uint32_t /*guest_addr*/,
                                         size_t /*size*/) {}

  virtual MultiplayerSessionKind ActiveMultiplayerSession() const = 0;
};

const char* LivePatchCategoryName(LivePatchCategory category);
const char* MultiplayerBlockReason(MultiplayerSessionKind kind);

// Parses explicit TOML category ("cheat", "fix", "fps", "aspect").
LivePatchCategory ParsePatchCategory(std::string_view raw);

// Resolves category using explicit TOML value first, then EN/PT-BR/ES
// multilingual heuristics (guarding against false positives on bug fixes).
LivePatchCategory ClassifyPatchCategory(std::string_view explicit_category,
                                        std::string_view name,
                                        std::string_view description);

// Overflow-safe interval overlap test for [addr_a, addr_a+size_a) vs
// [addr_b, addr_b+size_b).
bool PatchRangesOverlap(uint32_t addr_a, size_t size_a, uint32_t addr_b,
                        size_t size_b);

// True if any write entry in |a| overlaps any write entry in |b|.
bool PatchWritesConflict(const std::vector<LivePatchWrite>& a,
                         const std::vector<LivePatchWrite>& b);

// Escapes arbitrary UTF-8 text into a JSON string literal (without outer
// quotes).
std::string EscapeJsonString(std::string_view text);

class LivePatchController {
 public:
  explicit LivePatchController(LivePatchHost* host = nullptr);

  void SetHost(LivePatchHost* host);

  // Replaces the catalog for the active title. Existing original-byte
  // snapshots are preserved when |preserve_snapshots| is true (e.g. when
  // importing a new .patch.toml file mid-session).
  void SetCatalog(uint32_t title_id, std::vector<LivePatchRecord> records,
                  bool preserve_snapshots = false);

  // Merges newly imported patches for the same title into the live catalog
  // without disturbing already-applied patches or original-byte snapshots.
  // Returns the number of added/updated patch entries.
  size_t MergeImportedFile(uint32_t title_id,
                           const std::string& file_name,
                           std::vector<LivePatchRecord> new_records);

  // Records pre-patch original bytes for a patch that was applied at boot time
  // so it can later be cleanly reverted or auto-reverted on MP entry.
  void RecordBootAppliedPatch(
      const std::string& patch_id,
      const std::vector<std::pair<uint32_t, std::vector<uint8_t>>>&
          original_chunks);

  // Enables or disables a patch by ID.
  // - Captures original_bytes_ before first write to each guest address.
  // - Checks address conflicts against all currently active patches.
  // - Blocks cheats when Xbox Live or System Link P2P is active.
  // - Invalidates A64 JIT + flushes I-cache for executable (.text) writes.
  LivePatchOpResult SetPatchEnabled(const std::string& patch_id, bool enabled);

  // Reverts all currently active cheat patches (category == kCheat).
  // Returns the number of patches reverted.
  size_t DisableAllLiveCheats();

  // Notifies the controller of a multiplayer session transition. When entering
  // Xbox Live or System Link P2P, automatically reverts all active cheats and
  // returns how many cheats were reverted.
  size_t OnMultiplayerSessionStateChanged(MultiplayerSessionKind kind);

  // Reverts every live-applied (and boot-snapshotted) patch back to its exact
  // pre-patch original bytes, invalidating JIT/icache for executable regions.
  // Safe to invoke on unload/exit and idempotent.
  size_t RevertAllLivePatches();

  // Resets all session state (catalog, snapshots, cheat taint flag).
  void Reset();

  std::vector<LivePatchSnapshot> ListPatches() const;
  std::string SerializeListJson() const;

  uint32_t active_title_id() const;
  bool achievements_tainted_by_cheat() const;
  size_t OriginalByteSnapshotCount() const;
  size_t ActivePatchCount() const;

 private:
  static void ResolveRecordMetadata(LivePatchRecord& rec);

  MultiplayerSessionKind EffectiveMultiplayerLocked() const;
  const LivePatchRecord* FindConflictingActiveLocked(
      const LivePatchRecord& candidate) const;
  bool IsPatchExecutableLocked(const LivePatchRecord& rec) const;
  bool ApplyPatchMemoryLocked(LivePatchRecord& rec);
  bool RevertPatchMemoryLocked(LivePatchRecord& rec);
  bool AddressCoveredByOtherActiveLocked(uint32_t guest_addr,
                                         const std::string& exclude_id) const;
  size_t RevertAllActiveCheatsLocked();

  mutable std::mutex mutex_;
  LivePatchHost* host_ = nullptr;
  uint32_t active_title_id_ = 0;
  MultiplayerSessionKind forced_mp_kind_ = MultiplayerSessionKind::kNone;
  bool achievements_tainted_by_cheat_ = false;
  std::vector<LivePatchRecord> records_;
  // Maps guest address -> exact original byte captured before the first write.
  std::unordered_map<uint32_t, uint8_t> original_bytes_;
};

}  // namespace patcher
}  // namespace xe

#endif  // XENIA_PATCHER_LIVE_PATCH_CONTROLLER_H_
