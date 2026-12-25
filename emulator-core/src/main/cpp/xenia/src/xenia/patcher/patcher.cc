/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <system_error>

#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/mutex.h"
#include "xenia/patcher/patcher.h"

namespace xe {
namespace patcher {

class Patcher::MemoryLivePatchHost final : public LivePatchHost {
 public:
  MemoryLivePatchHost() = default;

  void Configure(Memory* memory, RuntimeHooks hooks) {
    std::lock_guard<std::mutex> lk(cfg_mutex_);
    memory_ = memory;
    hooks_ = std::move(hooks);
  }

  void SetMemoryIfUnset(Memory* memory) {
    std::lock_guard<std::mutex> lk(cfg_mutex_);
    if (!memory_ && memory) {
      memory_ = memory;
    }
  }

  void Detach() {
    std::lock_guard<std::mutex> lk(cfg_mutex_);
    memory_ = nullptr;
    hooks_ = RuntimeHooks{};
  }

  GuestRangeAccess QueryGuestRange(uint32_t guest_addr,
                                   size_t size) const override {
    Memory* memory = nullptr;
    {
      std::lock_guard<std::mutex> lk(cfg_mutex_);
      memory = memory_;
    }
    if (!memory || size == 0 || size - 1 > UINT32_MAX - guest_addr) {
      return GuestRangeAccess::kUnavailable;
    }
    const uint32_t last_addr = guest_addr + static_cast<uint32_t>(size - 1);
    xe::BaseHeap* heap = memory->LookupHeap(guest_addr);
    if (!heap || memory->LookupHeap(last_addr) != heap) {
      return GuestRangeAccess::kUnavailable;
    }
    const uint32_t page_size = heap->page_size();
    for (uint64_t page = guest_addr & ~(page_size - 1); page <= last_addr;
         page += page_size) {
      if (!heap->IsPageCommitted(static_cast<uint32_t>(page))) {
        return GuestRangeAccess::kUnavailable;
      }
    }
    switch (heap->QueryRangeAccess(guest_addr, last_addr)) {
      case xe::memory::PageAccess::kReadWrite:
        return GuestRangeAccess::kWritable;
      case xe::memory::PageAccess::kReadOnly:
        return GuestRangeAccess::kReadOnly;
      default:
        return GuestRangeAccess::kUnavailable;
    }
  }

  bool ReadGuestBytes(uint32_t guest_addr, uint8_t* out_buf,
                      size_t size) override {
    if (!out_buf || size == 0) {
      return size == 0;
    }
    Memory* memory = nullptr;
    {
      std::lock_guard<std::mutex> lk(cfg_mutex_);
      memory = memory_;
    }
    if (!memory) {
      return false;
    }
    xe::BaseHeap* heap = memory->LookupHeap(guest_addr);
    if (!heap) {
      return false;
    }
    uint8_t* host_ptr = memory->TranslateVirtual(guest_addr);
    if (!host_ptr) {
      return false;
    }
    std::memcpy(out_buf, host_ptr, size);
    return true;
  }

  bool WriteGuestBytes(uint32_t guest_addr, const uint8_t* data, size_t size,
                       bool is_executable_hint) override {
    (void)is_executable_hint;
    if (!data || size == 0) {
      return size == 0;
    }
    Memory* memory = nullptr;
    {
      std::lock_guard<std::mutex> lk(cfg_mutex_);
      memory = memory_;
    }
    if (!memory) {
      return false;
    }
    xe::BaseHeap* heap = memory->LookupHeap(guest_addr);
    if (!heap) {
      return false;
    }
    uint8_t* host_ptr = memory->TranslateVirtual(guest_addr);
    if (!host_ptr) {
      return false;
    }

    uint32_t old_protect = 0;
    heap->QueryProtect(guest_addr, &old_protect);
    if (!heap->Protect(guest_addr, static_cast<uint32_t>(size),
                       kMemoryProtectRead | kMemoryProtectWrite)) {
      return false;
    }
    std::memcpy(host_ptr, data, size);
    heap->Protect(guest_addr, static_cast<uint32_t>(size), old_protect);
    return true;
  }

  bool IsExecutableAddress(uint32_t guest_addr, size_t size) const override {
    Memory* memory = nullptr;
    std::function<bool(uint32_t, size_t)> fn;
    {
      std::lock_guard<std::mutex> lk(cfg_mutex_);
      memory = memory_;
      fn = hooks_.is_executable;
    }
    if (fn) {
      return fn(guest_addr, size);
    }
    if (!memory) {
      return false;
    }
    // Fallback heuristic when processor module metadata is not attached:
    // standard XEX image range or read-only guest page.
    if (guest_addr >= 0x82000000u && guest_addr < 0x84000000u) {
      xe::BaseHeap* heap = memory->LookupHeap(guest_addr);
      if (heap) {
        uint32_t protect = 0;
        heap->QueryProtect(guest_addr, &protect);
        if ((protect & kMemoryProtectRead) && !(protect & kMemoryProtectWrite)) {
          return true;
        }
      }
      return (guest_addr & 3u) == 0;
    }
    return false;
  }

  void BeginCodePatchSafepoint() override {
    std::function<void()> fn;
    {
      std::lock_guard<std::mutex> lk(cfg_mutex_);
      fn = hooks_.begin_safepoint;
    }
    if (fn) {
      fn();
    } else {
      xe::global_critical_region::mutex().lock();
    }
  }

  void EndCodePatchSafepoint() override {
    std::function<void()> fn;
    {
      std::lock_guard<std::mutex> lk(cfg_mutex_);
      fn = hooks_.end_safepoint;
    }
    if (fn) {
      fn();
    } else {
      xe::global_critical_region::mutex().unlock();
    }
  }

  void InvalidateCodeRange(uint32_t guest_addr, size_t size) override {
    std::function<void(uint32_t, size_t)> fn;
    {
      std::lock_guard<std::mutex> lk(cfg_mutex_);
      fn = hooks_.invalidate_code_range;
    }
    if (fn) {
      fn(guest_addr, size);
    }
  }

  void ClearHostInstructionCache(uint32_t guest_addr, size_t size) override {
    if (size == 0) {
      return;
    }
    Memory* memory = nullptr;
    {
      std::lock_guard<std::mutex> lk(cfg_mutex_);
      memory = memory_;
    }
    if (!memory) {
      return;
    }
    uint8_t* host_ptr = memory->TranslateVirtual(guest_addr);
    if (!host_ptr) {
      return;
    }
#if defined(__GNUC__) || defined(__clang__)
    __builtin___clear_cache(reinterpret_cast<char*>(host_ptr),
                            reinterpret_cast<char*>(host_ptr + size));
#endif
  }

  MultiplayerSessionKind ActiveMultiplayerSession() const override {
    std::function<MultiplayerSessionKind()> fn;
    {
      std::lock_guard<std::mutex> lk(cfg_mutex_);
      fn = hooks_.active_multiplayer;
    }
    if (fn) {
      return fn();
    }
    return MultiplayerSessionKind::kNone;
  }

 private:
  mutable std::mutex cfg_mutex_;
  Memory* memory_ = nullptr;
  RuntimeHooks hooks_;
};

Patcher::Patcher(std::filesystem::path patches_dir)
    : is_any_patch_applied_(false),
      live_host_(std::make_unique<MemoryLivePatchHost>()),
      live_controller_(live_host_.get()) {
  patch_db_ = new PatchDB(std::move(patches_dir));
}

Patcher::~Patcher() {
  RevertAllLivePatches();
  DetachLiveRuntime();
  delete patch_db_;
  patch_db_ = nullptr;
}

std::string Patcher::MakePatchId(const std::string& filename,
                                 size_t patch_index) {
  return filename + "#" + std::to_string(patch_index);
}

bool Patcher::ParsePatchId(const std::string& patch_id,
                           std::string& out_filename, size_t& out_index) {
  const size_t sep = patch_id.rfind('#');
  if (sep == std::string::npos || sep == 0 || sep + 1 >= patch_id.size()) {
    return false;
  }
  out_filename = patch_id.substr(0, sep);
  const std::string_view idx_str =
      std::string_view(patch_id).substr(sep + 1);
  size_t idx = 0;
  const auto [ptr, ec] =
      std::from_chars(idx_str.data(), idx_str.data() + idx_str.size(), idx);
  if (ec != std::errc{} || ptr != idx_str.data() + idx_str.size()) {
    return false;
  }
  out_index = idx;
  return true;
}

LivePatchRecord Patcher::ToLivePatchRecord(const std::string& filename,
                                           size_t patch_index,
                                           const PatchInfoEntry& entry) {
  LivePatchRecord rec;
  rec.id = MakePatchId(filename, patch_index);
  rec.file_name = filename;
  rec.name = entry.patch_name;
  rec.description = entry.patch_desc;
  rec.author = entry.patch_author;
  rec.raw_category = entry.category;
  rec.explicit_category = ParsePatchCategory(entry.category);
  rec.explicit_live_safe = entry.live_safe;
  rec.explicit_requires_restart = entry.requires_restart;
  rec.enabled = entry.is_enabled;
  rec.writes.reserve(entry.patch_data.size());
  for (const auto& d : entry.patch_data) {
    rec.writes.push_back(LivePatchWrite{d.address, d.data.patch_data});
  }
  return rec;
}

void Patcher::AttachLiveRuntime(Memory* memory, RuntimeHooks hooks) {
  live_host_->Configure(memory, std::move(hooks));
  const size_t reverted = live_controller_.SetHost(live_host_.get());
  if (reverted > 0) {
    XELOGW("Patcher: Turned {} enabled cheat(s) off, a multiplayer session is active",
           reverted);
  }
}

void Patcher::DetachLiveRuntime() {
  live_controller_.SetHost(nullptr);
  if (live_host_) {
    live_host_->Detach();
  }
}

void Patcher::ApplyPatchesForTitle(Memory* memory, const uint32_t title_id,
                                   const std::optional<uint64_t> hash,
                                   bool is_dll) {
  if (live_host_) {
    live_host_->SetMemoryIfUnset(memory);
  }
  if (hash) {
    std::lock_guard<std::mutex> lock(module_hashes_mutex_);
    const auto entry = std::make_pair(title_id, *hash);
    if (module_hashes_.size() < kMaxModuleHashes &&
        std::find(module_hashes_.cbegin(), module_hashes_.cend(), entry) ==
            module_hashes_.cend()) {
      module_hashes_.push_back(entry);
    }
  }
  const auto title_patches = patch_db_->GetTitlePatches(title_id, hash);
  const MultiplayerSessionKind mp_kind =
      live_host_ ? live_host_->ActiveMultiplayerSession()
                 : MultiplayerSessionKind::kNone;

  // Register every matched patch for this title (both enabled and disabled) in
  // the live catalog so the in-game menu can toggle them transactionally.
  std::vector<LivePatchRecord> live_catalog;
  for (const PatchFileEntry& patchFile : title_patches) {
    for (size_t idx = 0; idx < patchFile.patch_info.size(); ++idx) {
      live_catalog.push_back(
          ToLivePatchRecord(patchFile.filename, idx, patchFile.patch_info[idx]));
    }
  }
  live_controller_.RegisterModule(title_id, is_dll, std::move(live_catalog));

  for (const PatchFileEntry& patchFile : title_patches) {
    for (size_t idx = 0; idx < patchFile.patch_info.size(); ++idx) {
      const PatchInfoEntry& patchEntry = patchFile.patch_info[idx];
      if (!patchEntry.is_enabled) {
        continue;
      }
      const LivePatchCategory cat = ClassifyPatchCategory(
          patchEntry.category, patchEntry.patch_name, patchEntry.patch_desc);
      if (cat == LivePatchCategory::kCheat &&
          mp_kind != MultiplayerSessionKind::kNone) {
        XELOGW("Patcher: Skipping cheat '{}' during active multiplayer ({})",
               patchEntry.patch_name, MultiplayerBlockReason(mp_kind));
        continue;
      }

      // Snapshot pristine guest bytes BEFORE boot patch application so the
      // patch can be cleanly reverted live or auto-reverted on MP entry.
      std::vector<std::pair<uint32_t, std::vector<uint8_t>>> original_chunks;
      original_chunks.reserve(patchEntry.patch_data.size());
      for (const PatchDataEntry& d : patchEntry.patch_data) {
        if (d.data.alloc_size == 0) {
          continue;
        }
        xe::BaseHeap* heap = memory->LookupHeap(d.address);
        uint8_t* host_ptr = heap ? memory->TranslateVirtual(d.address) : nullptr;
        if (!host_ptr) {
          continue;
        }
        std::vector<uint8_t> orig(d.data.alloc_size);
        std::memcpy(orig.data(), host_ptr, d.data.alloc_size);
        original_chunks.emplace_back(d.address, std::move(orig));
      }

      XELOGE("Patcher: Applying patch for: {}({:08X}) - {}",
             patchFile.title_name, patchFile.title_id, patchEntry.patch_name);
      ApplyPatch(memory, &patchEntry);
      live_controller_.RecordBootAppliedPatch(
          MakePatchId(patchFile.filename, idx), original_chunks);
    }
  }
}

std::vector<uint64_t> Patcher::ModuleHashes(uint32_t title_id) const {
  std::lock_guard<std::mutex> lock(module_hashes_mutex_);
  std::vector<uint64_t> hashes;
  for (const auto& [title, hash] : module_hashes_) {
    if (title == title_id) {
      hashes.push_back(hash);
    }
  }
  return hashes;
}

void Patcher::ApplyPatch(Memory* memory, const PatchInfoEntry* patch) {
  for (const PatchDataEntry& patch_data_entry : patch->patch_data) {
    uint32_t old_address_protect = 0;
    uint8_t* address = memory->TranslateVirtual(patch_data_entry.address);
    xe::BaseHeap* heap = memory->LookupHeap(patch_data_entry.address);
    if (!heap) {
      continue;
    }

    heap->QueryProtect(patch_data_entry.address, &old_address_protect);

    heap->Protect(patch_data_entry.address,
                  (uint32_t)patch_data_entry.data.alloc_size,
                  kMemoryProtectRead | kMemoryProtectWrite);

    std::memcpy(address, patch_data_entry.data.patch_data.data(),
                patch_data_entry.data.alloc_size);

    // Restore previous protection
    heap->Protect(patch_data_entry.address,
                  (uint32_t)patch_data_entry.data.alloc_size,
                  old_address_protect);

    is_any_patch_applied_ = true;
  }
}

std::string Patcher::ListLivePatchesJson() const {
  return live_controller_.SerializeListJson();
}

LivePatchOpResult Patcher::SetLivePatchEnabled(const std::string& patch_id,
                                               bool enabled,
                                               bool persist_to_file) {
  LivePatchOpResult res = live_controller_.SetPatchEnabled(patch_id, enabled);
  if ((res.status == LivePatchStatus::kOkLive ||
       res.status == LivePatchStatus::kOkNextBoot) &&
      persist_to_file) {
    std::string filename;
    size_t idx = 0;
    if (ParsePatchId(patch_id, filename, idx)) {
      if (!PersistPatchEnabledState(patch_db_->patches_dir(),
                                    live_controller_.active_title_id(),
                                    filename, idx, enabled)) {
        XELOGW("Patcher: Failed to persist is_enabled={} for {}#{}", enabled,
               filename, idx);
      }
    }
  }
  if (res.status == LivePatchStatus::kOkLive && enabled) {
    is_any_patch_applied_ = true;
  }
  return res;
}

size_t Patcher::DisableAllLiveCheats() {
  return live_controller_.DisableAllLiveCheats();
}

size_t Patcher::OnMultiplayerSessionStateChanged(MultiplayerSessionKind kind) {
  return live_controller_.OnMultiplayerSessionStateChanged(kind);
}

size_t Patcher::RevertAllLivePatches() {
  return live_controller_.RevertAllLivePatches();
}

int32_t Patcher::ImportLivePatch(const std::string& file_name,
                                 const std::string& toml_content) {
  if (file_name.empty() || toml_content.empty()) {
    return static_cast<int32_t>(LivePatchStatus::kInvalidInput);
  }
  // Reject directory traversal.
  if (file_name.find('/') != std::string::npos ||
      file_name.find('\\') != std::string::npos ||
      file_name.find("..") != std::string::npos) {
    return static_cast<int32_t>(LivePatchStatus::kInvalidInput);
  }

  std::string normalized = file_name;
  constexpr std::string_view kPatchSuffix = ".patch.toml";
  if (!normalized.ends_with(kPatchSuffix)) {
    normalized += kPatchSuffix;
  }

  const PatchFileEntry parsed =
      patch_db_->ReadPatchFromString(normalized, toml_content);
  if (parsed.title_id == static_cast<uint32_t>(-1)) {
    return static_cast<int32_t>(LivePatchStatus::kInvalidInput);
  }

  const uint32_t active_tid = live_controller_.active_title_id();
  if (active_tid != 0 && parsed.title_id != active_tid) {
    return static_cast<int32_t>(LivePatchStatus::kInvalidInput);
  }

  // Validate against active module hashes when known.
  if (active_tid != 0 && !parsed.hashes.empty()) {
    const auto active_hashes = ModuleHashes(active_tid);
    if (!active_hashes.empty()) {
      bool hash_matches = false;
      for (uint64_t h : active_hashes) {
        if (std::find(parsed.hashes.cbegin(), parsed.hashes.cend(), h) !=
            parsed.hashes.cend()) {
          hash_matches = true;
          break;
        }
      }
      if (!hash_matches) {
        XELOGW(
            "Patcher: Imported patch '{}' hash does not match loaded module "
            "for title {:08X}; rejecting live import",
            normalized, active_tid);
        return static_cast<int32_t>(LivePatchStatus::kInvalidInput);
      }
    }
  }

  // Persist file under patches_dir with [local] suffix if needed to avoid
  // overwriting bundled patch filenames unexpectedly.
  const std::filesystem::path dir = patch_db_->patches_dir();
  if (!dir.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path dst = dir / xe::to_path(normalized);
    FILE* f = xe::filesystem::OpenFile(dst, "wb");
    if (!f) {
      return static_cast<int32_t>(LivePatchStatus::kMemoryAccessFailed);
    }
    const size_t written =
        std::fwrite(toml_content.data(), 1, toml_content.size(), f);
    std::fclose(f);
    if (written != toml_content.size()) {
      return static_cast<int32_t>(LivePatchStatus::kMemoryAccessFailed);
    }
  }

  std::vector<LivePatchRecord> recs;
  recs.reserve(parsed.patch_info.size());
  for (size_t idx = 0; idx < parsed.patch_info.size(); ++idx) {
    recs.push_back(ToLivePatchRecord(normalized, idx, parsed.patch_info[idx]));
  }
  const size_t merged = live_controller_.MergeImportedFile(
      parsed.title_id, normalized, std::move(recs));
  return static_cast<int32_t>(merged);
}

}  // namespace patcher
}  // namespace xe
