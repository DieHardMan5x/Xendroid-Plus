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
 *  - Reconciles memory and switches after a save state replaces guest memory
 ******************************************************************************
 */

#ifndef XENIA_PATCHER_LIVE_PATCH_CONTROLLER_H_
#define XENIA_PATCHER_LIVE_PATCH_CONTROLLER_H_

#include <cstddef>
#include <cstdint>
#include <map>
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

enum class GuestRangeAccess : uint8_t {
  // Some page isn't committed or can't be read: don't touch the bytes.
  kUnavailable = 0,
  kReadOnly = 1,
  kWritable = 2,
};

// What a save state load did to one range a patch writes. A null pointer means
// the bytes aren't known.
struct RestoredRangeFacts {
  bool patch_active = false;
  // The range was read-only in the running session: code or constants.
  bool session_read_only = false;
  const std::vector<uint8_t>* patch = nullptr;
  // Before the load, null when the range wasn't mapped.
  const std::vector<uint8_t>* session = nullptr;
  // After the load, null when the range isn't mapped anymore.
  const std::vector<uint8_t>* restored = nullptr;
  // What the patch replaced, null when this session never replaced it.
  const std::vector<uint8_t>* original = nullptr;
  // The bytes come from the patch, not from the game writing the same value.
  bool saved_with_patch = false;
};

enum class RestoredRangeAction : uint8_t {
  kKeep = 0,
  kWriteSession = 1,
  kWritePatch = 2,
  kWriteOriginal = 3,
};

// Which bytes a range of the catalog must hold after a save state load.
RestoredRangeAction DecideRestoredRange(const RestoredRangeFacts& facts);

// The ranges of one patch, once DecideRestoredRange was applied to all.
struct RestoredPatchFacts {
  bool was_active = false;
  bool session_held_any = false;
  bool session_held_all = false;
  bool holds_any = false;
  bool holds_all = false;
  // The bytes to go back to are known for every range.
  bool revertible = false;
  // As in RestoredRangeFacts, for the patch as a whole.
  bool saved_with_patch = false;
};

// Whether a save state was made with a patch on, as far as its memory tells.
enum class SavedPatchState : uint8_t {
  kUnknown = 0,
  kOff = 1,
  kOn = 2,
};

enum class RestoredPatchState : uint8_t {
  kUnchanged = 0,
  kNotApplied = 1,
  kApplied = 2,
};

// Whether the patch's switch still tells the truth about guest memory.
RestoredPatchState DecideRestoredPatchState(const RestoredPatchFacts& facts);

struct MemoryRestoreResult {
  size_t session_ranges = 0;
  size_t reapplied_ranges = 0;
  size_t reverted_ranges = 0;
  size_t failed_writes = 0;
  size_t switched_off = 0;
  size_t switched_on = 0;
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
  virtual GuestRangeAccess QueryGuestRange(uint32_t guest_addr,
                                           size_t size) const = 0;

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

  // A title's enabled patches may be applied before the host can tell of a
  // multiplayer session, as in a relaunch. With one active, this turns the
  // enabled cheats off and returns how many.
  size_t SetHost(LivePatchHost* host);

  // Replaces the catalog for the active title. Existing original-byte
  // snapshots are preserved when |preserve_snapshots| is true (e.g. when
  // importing a new .patch.toml file mid-session).
  void SetCatalog(uint32_t title_id, std::vector<LivePatchRecord> records,
                  bool preserve_snapshots = false);

  // Adds the patches matched by a module that finished loading. Only the
  // title's own executable decides which title is active: DLLs and plugins can
  // have no title ID, or another one, and often match no patch at all.
  void RegisterModule(uint32_t title_id, bool is_dll,
                      std::vector<LivePatchRecord> records);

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

  // Keeps patches from changing while guest memory is saved or replaced. Take it
  // BEFORE the global critical region: applying a patch takes them in that
  // order.
  [[nodiscard]] std::unique_lock<std::recursive_mutex> LockGuestMemory();

  // Call right before and right after a save state replaces guest memory, both
  // under LockGuestMemory(). Read-only ranges get the session's bytes back,
  // since the translated code was made from them, and writable ones follow the
  // patch's switch. The switch follows memory where the two can't agree.
  // |memory_complete| is false when the load failed midway.
  void BeginMemoryRestore();
  MemoryRestoreResult FinishMemoryRestore(bool memory_complete);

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
  // Forgets what |rec| replaced, except where another active patch needs it.
  void RetireOriginalBytesLocked(const LivePatchRecord& rec);
  // Whether the write is still there to undo: the title may have unloaded the
  // module it was made in, and loaded another one over it.
  bool HoldsPatchLocked(const LivePatchWrite& write,
                        const LivePatchRecord& rec) const;
  bool FindOriginalBytesLocked(const LivePatchWrite& write,
                               std::vector<uint8_t>& out) const;
  bool ReadMappedRangeLocked(const LivePatchWrite& write,
                             std::vector<uint8_t>& out) const;
  // For memory a load just replaced. Without |memory_complete|, the page table
  // may list pages the failed load never committed.
  bool ReadRestoredRangeLocked(const LivePatchWrite& write,
                               bool memory_complete,
                               std::vector<uint8_t>& out) const;
  // Call before anything is written to the memory the load brought.
  SavedPatchState FindSavedStateLocked(const LivePatchRecord& rec,
                                       bool memory_complete) const;
  size_t CountTellingBytesLocked(const LivePatchWrite& write) const;
  void ReconcileRestoredRangeLocked(const LivePatchRecord& rec,
                                    const LivePatchWrite& write,
                                    SavedPatchState saved,
                                    bool memory_complete,
                                    MemoryRestoreResult& result);
  void ReconcileRestoredSwitchLocked(LivePatchRecord& rec,
                                     SavedPatchState saved,
                                     bool memory_complete,
                                     MemoryRestoreResult& result);

  struct SessionRange {
    std::vector<uint8_t> bytes;
    bool read_only = false;
    bool executable = false;
  };
  const SessionRange* FindSessionRangeLocked(const LivePatchWrite& write) const;

  // Recursive: restoring a module can load its imports, which registers their
  // patches on the thread that holds LockGuestMemory().
  mutable std::recursive_mutex mutex_;
  LivePatchHost* host_ = nullptr;
  uint32_t active_title_id_ = 0;
  MultiplayerSessionKind forced_mp_kind_ = MultiplayerSessionKind::kNone;
  bool achievements_tainted_by_cheat_ = false;
  std::vector<LivePatchRecord> records_;
  // Maps guest address -> exact original byte captured before the first write.
  std::unordered_map<uint32_t, uint8_t> original_bytes_;
  // The same for patches switched off since, in case a save state brings their
  // bytes back.
  std::unordered_map<uint32_t, uint8_t> retired_original_bytes_;
  // Catalog ranges as they were before the load, by address and size.
  std::map<std::pair<uint32_t, size_t>, SessionRange> session_ranges_;
  bool memory_restore_pending_ = false;
  MultiplayerSessionKind restore_mp_kind_ = MultiplayerSessionKind::kNone;
};

}  // namespace patcher
}  // namespace xe

#endif  // XENIA_PATCHER_LIVE_PATCH_CONTROLLER_H_
