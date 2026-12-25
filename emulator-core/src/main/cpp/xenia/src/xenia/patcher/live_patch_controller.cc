/**
 ******************************************************************************
 * Xendroid+ : Xbox 360 Emulator — Transactional Live Patch & Cheat Controller
 ******************************************************************************
 */

#include "xenia/patcher/live_patch_controller.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <unordered_set>

namespace xe {
namespace patcher {

namespace {

// How many bytes of a patch, none of them common in game data, must turn up in
// a save state before a match stops looking like the game's own value.
constexpr size_t kMinTellingBytes = 4;

// Lowercases ASCII bytes and folds common UTF-8 Latin-1 accented letters used
// in PT-BR and ES into plain ASCII so substring checks match both accented and
// unaccented patch names/descriptions deterministically without locale issues.
std::string FoldForMatch(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  for (size_t i = 0; i < input.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(input[i]);
    if (c < 0x80u) {
      out.push_back(static_cast<char>(std::tolower(c)));
      continue;
    }
    // UTF-8 two-byte Latin-1 Supplement (U+00C0..U+00FF -> 0xC3 0x80..0xBF).
    if (c == 0xC3u && i + 1 < input.size()) {
      const unsigned char next = static_cast<unsigned char>(input[++i]);
      switch (next) {
        case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85:
        case 0xA0: case 0xA1: case 0xA2: case 0xA3: case 0xA4: case 0xA5:
          out.push_back('a');
          break;
        case 0x87: case 0xA7:
          out.push_back('c');
          break;
        case 0x88: case 0x89: case 0x8A: case 0x8B:
        case 0xA8: case 0xA9: case 0xAA: case 0xAB:
          out.push_back('e');
          break;
        case 0x8C: case 0x8D: case 0x8E: case 0x8F:
        case 0xAC: case 0xAD: case 0xAE: case 0xAF:
          out.push_back('i');
          break;
        case 0x91: case 0xB1:
          out.push_back('n');
          break;
        case 0x92: case 0x93: case 0x94: case 0x95: case 0x96:
        case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6:
          out.push_back('o');
          break;
        case 0x99: case 0x9A: case 0x9B: case 0x9C:
        case 0xB9: case 0xBA: case 0xBB: case 0xBC:
          out.push_back('u');
          break;
        default:
          out.push_back(' ');
          break;
      }
      continue;
    }
    out.push_back(' ');
  }
  return out;
}

bool ContainsWordOrPhrase(const std::string& haystack,
                          std::string_view needle) {
  if (needle.empty() || haystack.size() < needle.size()) {
    return false;
  }
  size_t pos = 0;
  while ((pos = haystack.find(needle, pos)) != std::string::npos) {
    const bool left_ok =
        pos == 0 || !std::isalnum(static_cast<unsigned char>(haystack[pos - 1]));
    const size_t end = pos + needle.size();
    const bool right_ok =
        end >= haystack.size() ||
        !std::isalnum(static_cast<unsigned char>(haystack[end]));
    if (left_ok && right_ok) {
      return true;
    }
    pos += 1;
  }
  return false;
}

bool ContainsAnyPhrase(const std::string& haystack,
                       std::initializer_list<std::string_view> phrases) {
  for (const auto phrase : phrases) {
    if (ContainsWordOrPhrase(haystack, phrase)) {
      return true;
    }
  }
  return false;
}

struct MergedRange {
  uint32_t start = 0;
  uint32_t length = 0;
};

// Coalesces contiguous or overlapping executable intervals so JIT/icache
// invalidation runs minimally per distinct code span.
std::vector<MergedRange> CoalesceRanges(
    std::vector<std::pair<uint64_t, uint64_t>> spans) {
  std::vector<MergedRange> out;
  if (spans.empty()) {
    return out;
  }
  std::sort(spans.begin(), spans.end());
  uint64_t cur_start = spans[0].first;
  uint64_t cur_end = spans[0].second;
  for (size_t i = 1; i < spans.size(); ++i) {
    if (spans[i].first <= cur_end) {
      cur_end = std::max(cur_end, spans[i].second);
    } else {
      out.push_back({static_cast<uint32_t>(cur_start),
                     static_cast<uint32_t>(cur_end - cur_start)});
      cur_start = spans[i].first;
      cur_end = spans[i].second;
    }
  }
  out.push_back({static_cast<uint32_t>(cur_start),
                 static_cast<uint32_t>(cur_end - cur_start)});
  return out;
}

}  // namespace

const char* LivePatchCategoryName(LivePatchCategory category) {
  switch (category) {
    case LivePatchCategory::kCheat:
      return "cheat";
    case LivePatchCategory::kFix:
      return "fix";
    case LivePatchCategory::kFps:
      return "fps";
    case LivePatchCategory::kAspect:
      return "aspect";
    case LivePatchCategory::kUnknown:
    default:
      return "unknown";
  }
}

const char* MultiplayerBlockReason(MultiplayerSessionKind kind) {
  switch (kind) {
    case MultiplayerSessionKind::kXboxLive:
      return "BLOCKED_LIVE";
    case MultiplayerSessionKind::kSystemLinkP2p:
      return "BLOCKED_P2P";
    case MultiplayerSessionKind::kNone:
    default:
      return "";
  }
}

LivePatchCategory ParsePatchCategory(std::string_view raw) {
  const std::string norm = FoldForMatch(raw);
  if (norm == "cheat" || norm == "cheats" || norm == "trainer" ||
      norm == "trapaca" || norm == "truco") {
    return LivePatchCategory::kCheat;
  }
  if (norm == "fix" || norm == "bugfix" || norm == "crashfix" ||
      norm == "patch" || norm == "correcao") {
    return LivePatchCategory::kFix;
  }
  if (norm == "fps" || norm == "framerate" || norm == "performance") {
    return LivePatchCategory::kFps;
  }
  if (norm == "aspect" || norm == "aspect_ratio" || norm == "widescreen" ||
      norm == "ultrawide" || norm == "fov") {
    return LivePatchCategory::kAspect;
  }
  return LivePatchCategory::kUnknown;
}

LivePatchCategory ClassifyPatchCategory(std::string_view explicit_category,
                                        std::string_view name,
                                        std::string_view description) {
  const LivePatchCategory parsed = ParsePatchCategory(explicit_category);
  if (parsed != LivePatchCategory::kUnknown) {
    return parsed;
  }

  const std::string combined =
      FoldForMatch(name) + " " + FoldForMatch(description);

  // Explicit cheat/trainer keywords in EN / PT-BR / ES always take precedence.
  if (ContainsAnyPhrase(
          combined,
          {
              // EN explicit cheat terms
              "cheat", "cheats", "trainer", "god mode", "godmode",
              "invincible", "invincibility", "immortal", "noclip", "no clip",
              "moon jump", "moonjump", "super jump", "super speed",
              "infinite health", "infinite hp", "infinite ammo",
              "infinite money", "infinite cash", "infinite gold",
              "infinite lives", "infinite boost", "infinite nitro",
              "infinite stamina", "infinite mana", "infinite magic",
              "infinite energy", "infinite shield", "infinite time",
              "infinite timer", "unlimited ammo", "unlimited health",
              "unlimited money", "unlimited lives", "unlimited boost",
              "inf ammo", "inf health", "inf hp", "inf mp", "inf money",
              "no reload", "no cooldown", "no recoil", "no overheat",
              "no spread", "no damage", "one hit kill", "one-hit kill",
              "1 hit kill", "ohko", "instant kill", "max money", "max cash",
              "max gold", "max ammo", "max health", "max xp", "max score",
              "all weapons", "all cars", "all unlocks", "unlock all",
              "free shop", "free buy", "wallhack", "aimbot", "fly mode",
              "freeze timer", "stop timer", "always win",
              // PT-BR
              "trapaca", "trapacas", "modo deus", "invencivel", "imortal",
              "sem recarga", "sem recuo", "sem superaquecimento",
              "sem cooldown", "sem dano", "municao infinita", "vida infinita",
              "dinheiro infinito", "dinheiro maximo", "ouro infinito",
              "energia infinita", "estamina infinita", "pulo infinito",
              "super pulo", "super velocidade", "um golpe", "morte instantanea",
              "desbloquear tudo", "todas as armas", "todos os carros",
              "congelar tempo", "parar tempo", "nitro infinito",
              "turbo infinito", "vidas infinitas", "tempo infinito",
              // ES
              "truco", "trucos", "trampa", "modo dios", "invencible",
              "sin recarga", "sin retroceso", "sin sobrecalentamiento",
              "sin dano", "municion infinita", "vida infinita",
              "dinero infinito", "oro infinito", "energia infinita",
              "salto infinito", "super salto", "super velocidad",
              "muerte instantanea", "desbloquear todo", "todas las armas",
              "todos los coches", "todos los autos", "congelar tiempo",
              "vidas infinitas", "tiempo infinito",
          })) {
    return LivePatchCategory::kCheat;
  }

  // Guard bug-fix / technical patches (e.g. "Fix score counter", "Crash fix")
  // BEFORE broader heuristic matches so they are never misclassified as cheats.
  if (ContainsAnyPhrase(
          combined,
          {
              "fix", "fixes", "bugfix", "bug fix", "crash fix", "softlock",
              "freeze fix", "hang fix", "workaround", "corrigir", "correcao",
              "arreglar", "solucionar", "solucion", "bypass check",
              "disable dof", "disable bloom", "disable motion blur",
              "disable blur", "disable fog", "disable postprocess",
              "skip intro", "skip logos", "debug menu",
          })) {
    return LivePatchCategory::kFix;
  }

  // Aspect ratio / widescreen / ultrawide / FOV patches.
  if (ContainsAnyPhrase(
          combined,
          {
              "aspect ratio", "widescreen", "ultrawide", "ultra wide",
              "16:9", "21:9", "20:9", "16:10", "32:9", "4:3", "fov",
              "field of view", "proporcao", "proporcion", "tela cheia",
              "pantalla ancha", "letterbox", "black bars",
          })) {
    return LivePatchCategory::kAspect;
  }

  // Frame-rate / FPS / vsync / pacing patches.
  if (ContainsAnyPhrase(
          combined,
          {
              "60 fps", "60fps", "30 fps", "30fps", "120 fps", "120fps",
              "unlock fps", "unlocked fps", "uncap fps", "fps unlock",
              "framerate", "frame rate", "taxa de quadros", "vsync", "v-sync",
              "vblank", "60hz", "60 hz",
          })) {
    return LivePatchCategory::kFps;
  }

  // Broader single-word cheat indicators (only when not caught as fix/fps/aspect).
  if (ContainsAnyPhrase(combined, {"infinite", "unlimited", "infinito",
                                   "infinita", "infinitos", "infinitas"})) {
    return LivePatchCategory::kCheat;
  }

  return LivePatchCategory::kFix;
}

bool PatchRangesOverlap(uint32_t addr_a, size_t size_a, uint32_t addr_b,
                        size_t size_b) {
  if (size_a == 0 || size_b == 0) {
    return false;
  }
  const uint64_t a_start = addr_a;
  const uint64_t a_end = a_start + size_a;
  const uint64_t b_start = addr_b;
  const uint64_t b_end = b_start + size_b;
  return a_start < b_end && b_start < a_end;
}

bool PatchWritesConflict(const std::vector<LivePatchWrite>& a,
                         const std::vector<LivePatchWrite>& b) {
  for (const auto& wa : a) {
    for (const auto& wb : b) {
      if (PatchRangesOverlap(wa.address, wa.bytes.size(), wb.address,
                             wb.bytes.size())) {
        return true;
      }
    }
  }
  return false;
}

std::string EscapeJsonString(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 8);
  for (const unsigned char ch : text) {
    switch (ch) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (ch < 0x20u) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(ch));
          out += buf;
        } else {
          out.push_back(static_cast<char>(ch));
        }
        break;
    }
  }
  return out;
}

RestoredRangeAction DecideRestoredRange(const RestoredRangeFacts& facts) {
  if (!facts.patch || !facts.restored) {
    return RestoredRangeAction::kKeep;
  }
  const std::vector<uint8_t>& patch = *facts.patch;
  const std::vector<uint8_t>& restored = *facts.restored;
  const bool original_differs = facts.original && *facts.original != patch;

  if (facts.session && facts.session_read_only) {
    // A module that was loaded again came without the patch.
    if (facts.patch_active && original_differs &&
        *facts.session == *facts.original) {
      return restored == patch ? RestoredRangeAction::kKeep
                               : RestoredRangeAction::kWritePatch;
    }
    return restored == *facts.session ? RestoredRangeAction::kKeep
                                      : RestoredRangeAction::kWriteSession;
  }

  // The game may have written its own value here, which only a match with bytes
  // this session knows rules out.
  if (!original_differs) {
    return RestoredRangeAction::kKeep;
  }
  if (facts.patch_active) {
    return restored == *facts.original ? RestoredRangeAction::kWritePatch
                                       : RestoredRangeAction::kKeep;
  }
  const bool load_brought_patch =
      facts.saved_with_patch && restored == patch &&
      !(facts.session && *facts.session == patch);
  return load_brought_patch ? RestoredRangeAction::kWriteOriginal
                            : RestoredRangeAction::kKeep;
}

RestoredPatchState DecideRestoredPatchState(const RestoredPatchFacts& facts) {
  if (facts.was_active) {
    // A game that had already overwritten the patch before the load leaves the
    // switch as it was.
    return !facts.holds_any && facts.session_held_any
               ? RestoredPatchState::kNotApplied
               : RestoredPatchState::kUnchanged;
  }
  return facts.saved_with_patch && facts.holds_all &&
                 !facts.session_held_all && facts.revertible
             ? RestoredPatchState::kApplied
             : RestoredPatchState::kUnchanged;
}

LivePatchController::LivePatchController(LivePatchHost* host) : host_(host) {}

size_t LivePatchController::SetHost(LivePatchHost* host) {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  host_ = host;
  if (!host_ || EffectiveMultiplayerLocked() == MultiplayerSessionKind::kNone) {
    return 0;
  }
  return RevertAllActiveCheatsLocked();
}

void LivePatchController::ResolveRecordMetadata(LivePatchRecord& rec) {
  if (rec.explicit_category != LivePatchCategory::kUnknown) {
    rec.effective_category = rec.explicit_category;
  } else {
    rec.effective_category =
        ClassifyPatchCategory(rec.raw_category, rec.name, rec.description);
  }

  if (rec.explicit_requires_restart.has_value()) {
    rec.requires_restart = *rec.explicit_requires_restart;
  } else {
    rec.requires_restart = false;
  }

  if (rec.requires_restart) {
    rec.live_safe = false;
  } else if (rec.explicit_live_safe.has_value()) {
    rec.live_safe = *rec.explicit_live_safe;
    if (!rec.live_safe) {
      rec.requires_restart = true;
    }
  } else {
    rec.live_safe = !rec.writes.empty();
  }
}

void LivePatchController::SetCatalog(uint32_t title_id,
                                     std::vector<LivePatchRecord> records,
                                     bool preserve_snapshots) {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  active_title_id_ = title_id;
  if (!preserve_snapshots) {
    original_bytes_.clear();
    retired_original_bytes_.clear();
    achievements_tainted_by_cheat_ = false;
  }
  for (auto& rec : records) {
    ResolveRecordMetadata(rec);
    if ((rec.enabled || rec.boot_applied || rec.applied_live) &&
        rec.effective_category == LivePatchCategory::kCheat) {
      achievements_tainted_by_cheat_ = true;
    }
  }
  records_ = std::move(records);
}

void LivePatchController::RegisterModule(uint32_t title_id, bool is_dll,
                                         std::vector<LivePatchRecord> records) {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  const bool is_title = !is_dll && title_id != 0;
  if (is_title && title_id != active_title_id_) {
    if (active_title_id_ != 0 || records_.empty()) {
      SetCatalog(title_id, std::move(records));
      return;
    }
    // The DLLs this title imports finished loading first; keep their patches.
    active_title_id_ = title_id;
  }
  for (size_t i = 0; i < records.size();) {
    const std::string file_name = records[i].file_name;
    std::vector<LivePatchRecord> file_records;
    for (; i < records.size() && records[i].file_name == file_name; ++i) {
      file_records.push_back(std::move(records[i]));
    }
    // No title ID: a DLL's own may differ from the title's.
    MergeImportedFile(0, file_name, std::move(file_records));
  }
}

size_t LivePatchController::MergeImportedFile(
    uint32_t title_id, const std::string& file_name,
    std::vector<LivePatchRecord> new_records) {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  if (active_title_id_ != 0 && title_id != 0 && active_title_id_ != title_id) {
    return 0;
  }
  if (active_title_id_ == 0 && title_id != 0) {
    active_title_id_ = title_id;
  }

  // Keep any currently-active live patches from the same filename reverted or
  // preserved cleanly: remove only inactive records of the same filename, and
  // update/add the incoming ones.
  std::unordered_set<std::string> active_ids;
  for (const auto& existing : records_) {
    if (existing.file_name == file_name && existing.applied_live) {
      active_ids.insert(existing.id);
    }
  }
  records_.erase(
      std::remove_if(records_.begin(), records_.end(),
                     [&](const LivePatchRecord& r) {
                       return r.file_name == file_name && !r.applied_live;
                     }),
      records_.end());

  size_t added = 0;
  for (auto& rec : new_records) {
    if (active_ids.count(rec.id)) {
      continue;
    }
    ResolveRecordMetadata(rec);
    // Newly imported patches start disabled live until the user toggles them
    // on, avoiding surprise mid-frame memory mutations or MP guard bypasses.
    rec.applied_live = false;
    rec.boot_applied = false;
    records_.push_back(std::move(rec));
    ++added;
  }
  return added;
}

void LivePatchController::RecordBootAppliedPatch(
    const std::string& patch_id,
    const std::vector<std::pair<uint32_t, std::vector<uint8_t>>>&
        original_chunks) {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  for (const auto& [addr, bytes] : original_chunks) {
    for (size_t i = 0; i < bytes.size(); ++i) {
      const uint32_t byte_addr = addr + static_cast<uint32_t>(i);
      // Capture ONLY before the first modification so original_bytes_ always
      // holds the true pristine guest memory image.
      original_bytes_.try_emplace(byte_addr, bytes[i]);
    }
  }
  for (auto& rec : records_) {
    if (rec.id == patch_id) {
      rec.boot_applied = true;
      rec.applied_live = true;
      rec.enabled = true;
      if (rec.effective_category == LivePatchCategory::kCheat) {
        achievements_tainted_by_cheat_ = true;
      }
      break;
    }
  }
}

MultiplayerSessionKind LivePatchController::EffectiveMultiplayerLocked() const {
  if (forced_mp_kind_ != MultiplayerSessionKind::kNone) {
    return forced_mp_kind_;
  }
  if (host_) {
    return host_->ActiveMultiplayerSession();
  }
  return MultiplayerSessionKind::kNone;
}

const LivePatchRecord* LivePatchController::FindConflictingActiveLocked(
    const LivePatchRecord& candidate) const {
  for (const auto& other : records_) {
    if (other.id == candidate.id) {
      continue;
    }
    if (!other.applied_live && !other.enabled) {
      continue;
    }
    if (PatchWritesConflict(candidate.writes, other.writes)) {
      return &other;
    }
  }
  return nullptr;
}

bool LivePatchController::IsPatchExecutableLocked(
    const LivePatchRecord& rec) const {
  if (!host_) {
    return false;
  }
  for (const auto& w : rec.writes) {
    if (!w.bytes.empty() &&
        host_->IsExecutableAddress(w.address, w.bytes.size())) {
      return true;
    }
  }
  return false;
}

bool LivePatchController::ApplyPatchMemoryLocked(LivePatchRecord& rec) {
  if (!host_) {
    return false;
  }
  if (rec.writes.empty()) {
    return true;
  }

  // Phase 1: Snapshot every touched byte BEFORE mutating guest memory.
  std::vector<std::pair<uint32_t, std::vector<uint8_t>>> captured;
  captured.reserve(rec.writes.size());
  for (const auto& w : rec.writes) {
    if (w.bytes.empty()) {
      continue;
    }
    std::vector<uint8_t> cur;
    if (!ReadMappedRangeLocked(w, cur)) {
      return false;
    }
    captured.emplace_back(w.address, std::move(cur));
  }

  // Record pristine original bytes (try_emplace preserves the earliest copy).
  for (const auto& [addr, bytes] : captured) {
    for (size_t i = 0; i < bytes.size(); ++i) {
      original_bytes_.try_emplace(addr + static_cast<uint32_t>(i), bytes[i]);
    }
  }

  // Phase 2: Detect executable (.text) spans and write atomically under
  // safepoint when code pages are touched.
  std::vector<std::pair<uint64_t, uint64_t>> exec_spans;
  for (const auto& w : rec.writes) {
    if (!w.bytes.empty() &&
        host_->IsExecutableAddress(w.address, w.bytes.size())) {
      exec_spans.emplace_back(w.address,
                              static_cast<uint64_t>(w.address) + w.bytes.size());
    }
  }
  const bool touches_code = !exec_spans.empty();
  if (touches_code) {
    host_->BeginCodePatchSafepoint();
  }

  size_t written_count = 0;
  bool ok = true;
  for (size_t idx = 0; idx < rec.writes.size(); ++idx) {
    const auto& w = rec.writes[idx];
    if (w.bytes.empty()) {
      ++written_count;
      continue;
    }
    const bool is_exec = host_->IsExecutableAddress(w.address, w.bytes.size());
    if (!host_->WriteGuestBytes(w.address, w.bytes.data(), w.bytes.size(),
                                is_exec)) {
      ok = false;
      break;
    }
    ++written_count;
  }

  // Roll back partial writes on failure so guest memory never sees torn state.
  if (!ok) {
    for (size_t i = 0; i < written_count; ++i) {
      const auto& w = rec.writes[i];
      if (w.bytes.empty()) {
        continue;
      }
      std::vector<uint8_t> restore(w.bytes.size());
      for (size_t b = 0; b < w.bytes.size(); ++b) {
        const uint32_t a = w.address + static_cast<uint32_t>(b);
        auto it = original_bytes_.find(a);
        restore[b] = (it != original_bytes_.end()) ? it->second : 0;
      }
      const bool is_exec = host_->IsExecutableAddress(w.address, w.bytes.size());
      host_->WriteGuestBytes(w.address, restore.data(), restore.size(), is_exec);
    }
  }

  std::atomic_thread_fence(std::memory_order_seq_cst);

  if (touches_code) {
    for (const auto& span : CoalesceRanges(std::move(exec_spans))) {
      host_->ClearHostInstructionCache(span.start, span.length);
      host_->InvalidateCodeRange(span.start, span.length);
    }
    host_->EndCodePatchSafepoint();
  }

  if (ok) {
    rec.applied_live = true;
    rec.enabled = true;
  }
  return ok;
}

bool LivePatchController::AddressCoveredByOtherActiveLocked(
    uint32_t guest_addr, const std::string& exclude_id) const {
  for (const auto& other : records_) {
    if (other.id == exclude_id || !other.applied_live) {
      continue;
    }
    for (const auto& w : other.writes) {
      const uint64_t start = w.address;
      const uint64_t end = start + w.bytes.size();
      if (guest_addr >= start && guest_addr < end) {
        return true;
      }
    }
  }
  return false;
}

bool LivePatchController::RevertPatchMemoryLocked(LivePatchRecord& rec) {
  if (!host_) {
    return false;
  }
  if (!rec.applied_live || rec.writes.empty()) {
    rec.applied_live = false;
    rec.enabled = false;
    return true;
  }

  std::vector<std::pair<uint64_t, uint64_t>> exec_spans;
  for (const auto& w : rec.writes) {
    if (!w.bytes.empty() &&
        host_->IsExecutableAddress(w.address, w.bytes.size())) {
      exec_spans.emplace_back(w.address,
                              static_cast<uint64_t>(w.address) + w.bytes.size());
    }
  }
  const bool touches_code = !exec_spans.empty();
  if (touches_code) {
    host_->BeginCodePatchSafepoint();
  }

  bool ok = true;
  std::vector<const LivePatchWrite*> gone;
  for (const auto& w : rec.writes) {
    if (w.bytes.empty()) {
      continue;
    }
    std::vector<uint8_t> restore(w.bytes.size());
    bool all_have_snapshot = true;
    for (size_t i = 0; i < w.bytes.size(); ++i) {
      const uint32_t a = w.address + static_cast<uint32_t>(i);
      auto it = original_bytes_.find(a);
      if (it == original_bytes_.end()) {
        all_have_snapshot = false;
        break;
      }
      restore[i] = it->second;
    }
    if (!all_have_snapshot) {
      ok = false;
      continue;
    }
    if (!HoldsPatchLocked(w, rec)) {
      gone.push_back(&w);
      continue;
    }
    const bool is_exec = host_->IsExecutableAddress(w.address, w.bytes.size());
    if (!host_->WriteGuestBytes(w.address, restore.data(), restore.size(),
                                is_exec)) {
      ok = false;
    }
  }

  std::atomic_thread_fence(std::memory_order_seq_cst);

  if (touches_code) {
    for (const auto& span : CoalesceRanges(std::move(exec_spans))) {
      host_->ClearHostInstructionCache(span.start, span.length);
      host_->InvalidateCodeRange(span.start, span.length);
    }
    host_->EndCodePatchSafepoint();
  }

  if (ok) {
    rec.applied_live = false;
    rec.boot_applied = false;
    rec.enabled = false;
    // What was there went away with the module.
    for (const auto* w : gone) {
      for (size_t i = 0; i < w->bytes.size(); ++i) {
        const uint32_t a = w->address + static_cast<uint32_t>(i);
        if (!AddressCoveredByOtherActiveLocked(a, rec.id)) {
          original_bytes_.erase(a);
        }
      }
    }
    RetireOriginalBytesLocked(rec);
  }
  return ok;
}

bool LivePatchController::HoldsPatchLocked(const LivePatchWrite& write,
                                           const LivePatchRecord& rec) const {
  std::vector<uint8_t> now;
  if (!ReadMappedRangeLocked(write, now)) {
    return false;
  }
  // The title changes its data, but not its code nor what it only reads.
  if (now == write.bytes ||
      (!host_->IsExecutableAddress(write.address, write.bytes.size()) &&
       host_->QueryGuestRange(write.address, write.bytes.size()) !=
           GuestRangeAccess::kReadOnly)) {
    return true;
  }
  // Another write, of this patch or of another, may be over this one, or have
  // been undone since.
  const auto written_by_rec = [&rec](uint32_t a, uint8_t value) {
    for (const auto& w : rec.writes) {
      if (a >= w.address && a - w.address < w.bytes.size() &&
          w.bytes[a - w.address] == value) {
        return true;
      }
    }
    return false;
  };
  for (size_t i = 0; i < now.size(); ++i) {
    const uint32_t a = write.address + static_cast<uint32_t>(i);
    const auto it = original_bytes_.find(a);
    if (!written_by_rec(a, now[i]) &&
        (it == original_bytes_.end() || now[i] != it->second) &&
        !AddressCoveredByOtherActiveLocked(a, rec.id)) {
      return false;
    }
  }
  return true;
}

void LivePatchController::RetireOriginalBytesLocked(
    const LivePatchRecord& rec) {
  for (const auto& w : rec.writes) {
    for (size_t i = 0; i < w.bytes.size(); ++i) {
      const uint32_t a = w.address + static_cast<uint32_t>(i);
      auto it = original_bytes_.find(a);
      if (it == original_bytes_.end() ||
          AddressCoveredByOtherActiveLocked(a, rec.id)) {
        continue;
      }
      retired_original_bytes_[a] = it->second;
      original_bytes_.erase(it);
    }
  }
}

bool LivePatchController::FindOriginalBytesLocked(
    const LivePatchWrite& write, std::vector<uint8_t>& out) const {
  out.resize(write.bytes.size());
  for (size_t i = 0; i < out.size(); ++i) {
    const uint32_t a = write.address + static_cast<uint32_t>(i);
    auto it = original_bytes_.find(a);
    if (it == original_bytes_.end()) {
      it = retired_original_bytes_.find(a);
      if (it == retired_original_bytes_.end()) {
        return false;
      }
    }
    out[i] = it->second;
  }
  return true;
}

bool LivePatchController::ReadMappedRangeLocked(
    const LivePatchWrite& write, std::vector<uint8_t>& out) const {
  out.resize(write.bytes.size());
  return host_->QueryGuestRange(write.address, out.size()) !=
             GuestRangeAccess::kUnavailable &&
         host_->ReadGuestBytes(write.address, out.data(), out.size());
}

bool LivePatchController::ReadRestoredRangeLocked(
    const LivePatchWrite& write, bool memory_complete,
    std::vector<uint8_t>& out) const {
  return (memory_complete || FindSessionRangeLocked(write)) &&
         ReadMappedRangeLocked(write, out);
}

const LivePatchController::SessionRange*
LivePatchController::FindSessionRangeLocked(const LivePatchWrite& write) const {
  auto it = session_ranges_.find({write.address, write.bytes.size()});
  return it != session_ranges_.end() ? &it->second : nullptr;
}

std::unique_lock<std::recursive_mutex> LivePatchController::LockGuestMemory() {
  std::unique_lock<std::recursive_mutex> lock(mutex_);
  // Read here because the network code has locks of its own, which the restore
  // mustn't wait for once it holds the global critical region.
  restore_mp_kind_ = EffectiveMultiplayerLocked();
  return lock;
}

void LivePatchController::BeginMemoryRestore() {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  session_ranges_.clear();
  memory_restore_pending_ = host_ != nullptr;
  if (!host_) {
    return;
  }
  for (const auto& rec : records_) {
    for (const auto& w : rec.writes) {
      if (w.bytes.empty() || FindSessionRangeLocked(w)) {
        continue;
      }
      SessionRange range;
      if (!ReadMappedRangeLocked(w, range.bytes)) {
        continue;
      }
      range.read_only = host_->QueryGuestRange(w.address, w.bytes.size()) ==
                        GuestRangeAccess::kReadOnly;
      range.executable =
          host_->IsExecutableAddress(w.address, w.bytes.size());
      session_ranges_.emplace(std::make_pair(w.address, w.bytes.size()),
                              std::move(range));
    }
  }
}

size_t LivePatchController::CountTellingBytesLocked(
    const LivePatchWrite& write) const {
  const SessionRange* session = FindSessionRangeLocked(write);
  std::vector<uint8_t> original;
  const bool original_known = FindOriginalBytesLocked(write, original);
  size_t count = 0;
  for (size_t i = 0; i < write.bytes.size(); ++i) {
    const uint8_t b = write.bytes[i];
    // Flags, small numbers and masks are full of these.
    const bool common = b == 0x00 || b == 0x01 || b == 0xFF;
    count += !common && !(session && session->bytes[i] == b) &&
             !(original_known && original[i] == b);
  }
  return count;
}

SavedPatchState LivePatchController::FindSavedStateLocked(
    const LivePatchRecord& rec, bool memory_complete) const {
  bool holds_all = true;
  bool code_changed = false;
  size_t telling_bytes = 0;
  std::vector<uint8_t> restored;
  for (const auto& w : rec.writes) {
    if (w.bytes.empty()) {
      continue;
    }
    if (!ReadRestoredRangeLocked(w, memory_complete, restored)) {
      holds_all = false;
      continue;
    }
    const bool holds = restored == w.bytes;
    const SessionRange* session = FindSessionRangeLocked(w);
    if (session && session->read_only) {
      // The game can't write here, so this settles it.
      if (!holds) {
        return SavedPatchState::kOff;
      }
      code_changed |= session->bytes != w.bytes;
      continue;
    }
    holds_all &= holds;
    if (holds) {
      telling_bytes += CountTellingBytesLocked(w);
    }
  }
  return holds_all && (code_changed || telling_bytes >= kMinTellingBytes)
             ? SavedPatchState::kOn
             : SavedPatchState::kUnknown;
}

void LivePatchController::ReconcileRestoredRangeLocked(
    const LivePatchRecord& rec, const LivePatchWrite& write,
    SavedPatchState saved, bool memory_complete, MemoryRestoreResult& result) {
  const SessionRange* session = FindSessionRangeLocked(write);
  std::vector<uint8_t> restored;
  if (!ReadRestoredRangeLocked(write, memory_complete, restored)) {
    return;
  }
  std::vector<uint8_t> original;
  const bool original_known = FindOriginalBytesLocked(write, original);

  RestoredRangeFacts facts;
  facts.patch_active = rec.applied_live;
  facts.session_read_only = session && session->read_only;
  facts.patch = &write.bytes;
  facts.session = session ? &session->bytes : nullptr;
  facts.restored = &restored;
  facts.original = original_known ? &original : nullptr;
  // The game may have changed the patch's other ranges since, so one that is
  // long enough counts by itself.
  facts.saved_with_patch =
      saved == SavedPatchState::kOn ||
      (saved == SavedPatchState::kUnknown &&
       CountTellingBytesLocked(write) >= kMinTellingBytes);

  const std::vector<uint8_t>* bytes = nullptr;
  size_t* count = nullptr;
  switch (DecideRestoredRange(facts)) {
    case RestoredRangeAction::kKeep:
      return;
    case RestoredRangeAction::kWriteSession:
      bytes = &session->bytes;
      count = &result.session_ranges;
      break;
    case RestoredRangeAction::kWritePatch:
      bytes = &write.bytes;
      count = &result.reapplied_ranges;
      break;
    case RestoredRangeAction::kWriteOriginal:
      bytes = &original;
      count = &result.reverted_ranges;
      break;
  }
  const bool is_exec =
      host_->IsExecutableAddress(write.address, bytes->size());
  if (host_->WriteGuestBytes(write.address, bytes->data(), bytes->size(),
                             is_exec)) {
    ++*count;
  } else {
    ++result.failed_writes;
  }
}

void LivePatchController::ReconcileRestoredSwitchLocked(
    LivePatchRecord& rec, SavedPatchState saved, bool memory_complete,
    MemoryRestoreResult& result) {
  RestoredPatchFacts facts;
  facts.was_active = rec.applied_live;
  facts.saved_with_patch = saved == SavedPatchState::kOn;
  facts.session_held_all = facts.holds_all = facts.revertible = true;
  bool has_bytes = false;
  std::vector<uint8_t> now;
  for (const auto& w : rec.writes) {
    if (w.bytes.empty()) {
      continue;
    }
    has_bytes = true;
    const SessionRange* session = FindSessionRangeLocked(w);
    const bool session_held = session && session->bytes == w.bytes;
    facts.session_held_any |= session_held;
    facts.session_held_all &= session_held;
    facts.revertible &= session != nullptr;
    const bool holds =
        ReadRestoredRangeLocked(w, memory_complete, now) && now == w.bytes;
    facts.holds_any |= holds;
    facts.holds_all &= holds;
  }
  if (!has_bytes) {
    return;
  }

  switch (DecideRestoredPatchState(facts)) {
    case RestoredPatchState::kUnchanged:
      return;
    case RestoredPatchState::kNotApplied:
      rec.applied_live = false;
      rec.boot_applied = false;
      // One that needs a restart keeps its choice for the next one.
      rec.enabled = rec.enabled && rec.requires_restart;
      RetireOriginalBytesLocked(rec);
      ++result.switched_off;
      return;
    case RestoredPatchState::kApplied:
      break;
  }

  if (FindConflictingActiveLocked(rec)) {
    return;
  }
  // The save state was made with the patch on and nothing this session knows
  // tells its bytes from the game's own, so the switch follows memory. Turning
  // it off goes back to what the range held before the load.
  for (const auto& w : rec.writes) {
    if (w.bytes.empty()) {
      continue;
    }
    const SessionRange* session = FindSessionRangeLocked(w);
    for (size_t i = 0; i < w.bytes.size(); ++i) {
      original_bytes_.try_emplace(w.address + static_cast<uint32_t>(i),
                                  session->bytes[i]);
    }
  }
  rec.applied_live = true;
  rec.enabled = true;
  if (rec.effective_category == LivePatchCategory::kCheat) {
    achievements_tainted_by_cheat_ = true;
    if (restore_mp_kind_ != MultiplayerSessionKind::kNone &&
        RevertPatchMemoryLocked(rec)) {
      return;
    }
  }
  ++result.switched_on;
}

MemoryRestoreResult LivePatchController::FinishMemoryRestore(
    bool memory_complete) {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  MemoryRestoreResult result;
  if (!host_ || !memory_restore_pending_) {
    return result;
  }
  memory_restore_pending_ = false;
  host_->BeginCodePatchSafepoint();

  std::vector<SavedPatchState> saved;
  saved.reserve(records_.size());
  for (const auto& rec : records_) {
    saved.push_back(FindSavedStateLocked(rec, memory_complete));
  }

  // Patches that are off go first: one can put back the original bytes that an
  // alternative to it, which is on, has to replace.
  for (const bool active : {false, true}) {
    for (size_t i = 0; i < records_.size(); ++i) {
      const LivePatchRecord& rec = records_[i];
      if (rec.applied_live != active) {
        continue;
      }
      for (const auto& w : rec.writes) {
        if (!w.bytes.empty()) {
          ReconcileRestoredRangeLocked(rec, w, saved[i], memory_complete,
                                       result);
        }
      }
    }
  }
  for (const bool active : {true, false}) {
    for (size_t i = 0; i < records_.size(); ++i) {
      if (records_[i].applied_live == active) {
        ReconcileRestoredSwitchLocked(records_[i], saved[i], memory_complete,
                                      result);
      }
    }
  }

  std::atomic_thread_fence(std::memory_order_seq_cst);

  // Code translated from the session's bytes is still right where they are
  // back. Everywhere else it has to be translated again.
  std::vector<std::pair<uint64_t, uint64_t>> stale_spans;
  std::vector<uint8_t> now;
  for (const auto& rec : records_) {
    for (const auto& w : rec.writes) {
      if (w.bytes.empty()) {
        continue;
      }
      const SessionRange* session = FindSessionRangeLocked(w);
      const bool may_be_code =
          (session && (session->read_only || session->executable)) ||
          host_->IsExecutableAddress(w.address, w.bytes.size());
      if (!may_be_code) {
        continue;
      }
      const bool mapped = ReadRestoredRangeLocked(w, memory_complete, now);
      if (session && mapped && now == session->bytes) {
        continue;
      }
      stale_spans.emplace_back(
          w.address, static_cast<uint64_t>(w.address) + w.bytes.size());
      if (mapped) {
        // Cache maintenance faults on a page that isn't there anymore.
        host_->ClearHostInstructionCache(w.address, w.bytes.size());
      }
    }
  }
  for (const auto& span : CoalesceRanges(std::move(stale_spans))) {
    host_->InvalidateCodeRange(span.start, span.length);
  }

  host_->EndCodePatchSafepoint();
  session_ranges_.clear();
  return result;
}

LivePatchOpResult LivePatchController::SetPatchEnabled(
    const std::string& patch_id, bool enabled) {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  LivePatchOpResult result;
  if (patch_id.empty()) {
    result.status = LivePatchStatus::kInvalidInput;
    result.detail = "empty patch id";
    return result;
  }

  LivePatchRecord* target = nullptr;
  for (auto& rec : records_) {
    if (rec.id == patch_id) {
      target = &rec;
      break;
    }
  }
  if (!target) {
    result.status = LivePatchStatus::kNotFound;
    result.detail = "patch not found";
    return result;
  }

  if (enabled) {
    // Hard multiplayer anti-desync / anti-cheat guard (Xbox Live + P2P).
    if (target->effective_category == LivePatchCategory::kCheat) {
      const MultiplayerSessionKind mp = EffectiveMultiplayerLocked();
      if (mp == MultiplayerSessionKind::kXboxLive) {
        result.status = LivePatchStatus::kBlockedXboxLive;
        result.blocked_reason = MultiplayerBlockReason(mp);
        result.detail = "blocked during active Xbox Live session";
        return result;
      }
      if (mp == MultiplayerSessionKind::kSystemLinkP2p) {
        result.status = LivePatchStatus::kBlockedSystemLinkP2p;
        result.blocked_reason = MultiplayerBlockReason(mp);
        result.detail = "blocked during active System Link P2P session";
        return result;
      }
    }

    // Address conflict guard against every already-enabled/active patch.
    if (const LivePatchRecord* conflict =
            FindConflictingActiveLocked(*target)) {
      result.status = LivePatchStatus::kAddressConflict;
      result.conflict_with_id = conflict->id;
      result.detail = conflict->name;
      return result;
    }

    // Non-live-safe / requires_restart patches toggle state for next boot only.
    if (!target->live_safe || target->requires_restart) {
      target->enabled = true;
      if (target->effective_category == LivePatchCategory::kCheat) {
        achievements_tainted_by_cheat_ = true;
      }
      result.status = LivePatchStatus::kOkNextBoot;
      result.applied_live = false;
      result.detail = "requires_restart";
      return result;
    }

    if (!host_) {
      result.status = LivePatchStatus::kNotReady;
      result.detail = "live patch host unavailable";
      return result;
    }

    if (target->applied_live) {
      target->enabled = true;
      result.status = LivePatchStatus::kOkLive;
      result.applied_live = true;
      return result;
    }

    if (!ApplyPatchMemoryLocked(*target)) {
      result.status = LivePatchStatus::kMemoryAccessFailed;
      result.detail = "guest memory write failed";
      return result;
    }

    if (target->effective_category == LivePatchCategory::kCheat) {
      achievements_tainted_by_cheat_ = true;
    }
    result.status = LivePatchStatus::kOkLive;
    result.applied_live = true;
    return result;
  }

  // Disabling a patch:
  if (!target->applied_live) {
    target->enabled = false;
    result.status = target->live_safe ? LivePatchStatus::kOkLive
                                      : LivePatchStatus::kOkNextBoot;
    result.applied_live = false;
    return result;
  }

  if (!target->live_safe || target->requires_restart) {
    // Patch was marked restart-only (e.g., applied at boot without live-safe
    // revert semantics); mark disabled for next boot unless we have snapshots.
    if (!host_ || original_bytes_.empty()) {
      target->enabled = false;
      result.status = LivePatchStatus::kOkNextBoot;
      result.applied_live = false;
      return result;
    }
  }

  if (!host_) {
    result.status = LivePatchStatus::kNotReady;
    result.detail = "live patch host unavailable";
    return result;
  }

  if (!RevertPatchMemoryLocked(*target)) {
    result.status = LivePatchStatus::kMemoryAccessFailed;
    result.detail = "guest memory revert failed";
    return result;
  }
  result.status = LivePatchStatus::kOkLive;
  result.applied_live = false;
  return result;
}

size_t LivePatchController::RevertAllActiveCheatsLocked() {
  size_t reverted = 0;
  for (auto it = records_.rbegin(); it != records_.rend(); ++it) {
    if (it->effective_category != LivePatchCategory::kCheat) {
      continue;
    }
    if (!it->applied_live && !it->enabled) {
      continue;
    }
    if (it->applied_live && host_) {
      if (RevertPatchMemoryLocked(*it)) {
        ++reverted;
      }
    } else {
      it->enabled = false;
      ++reverted;
    }
  }
  return reverted;
}

size_t LivePatchController::DisableAllLiveCheats() {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  return RevertAllActiveCheatsLocked();
}

size_t LivePatchController::OnMultiplayerSessionStateChanged(
    MultiplayerSessionKind kind) {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  forced_mp_kind_ = kind;
  if (kind == MultiplayerSessionKind::kNone) {
    return 0;
  }
  return RevertAllActiveCheatsLocked();
}

size_t LivePatchController::RevertAllLivePatches() {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  size_t reverted = 0;
  for (auto it = records_.rbegin(); it != records_.rend(); ++it) {
    if (!it->applied_live) {
      continue;
    }
    if (host_ && RevertPatchMemoryLocked(*it)) {
      ++reverted;
    } else {
      it->applied_live = false;
      it->boot_applied = false;
      it->enabled = false;
      ++reverted;
    }
  }
  original_bytes_.clear();
  retired_original_bytes_.clear();
  return reverted;
}

void LivePatchController::Reset() {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  records_.clear();
  original_bytes_.clear();
  retired_original_bytes_.clear();
  active_title_id_ = 0;
  forced_mp_kind_ = MultiplayerSessionKind::kNone;
  achievements_tainted_by_cheat_ = false;
}

std::vector<LivePatchSnapshot> LivePatchController::ListPatches() const {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  const MultiplayerSessionKind mp = EffectiveMultiplayerLocked();
  std::vector<LivePatchSnapshot> out;
  out.reserve(records_.size());
  for (const auto& rec : records_) {
    LivePatchSnapshot snap;
    snap.id = rec.id;
    snap.file_name = rec.file_name;
    snap.name = rec.name;
    snap.description = rec.description;
    snap.author = rec.author;
    snap.category = rec.effective_category;
    snap.live_safe = rec.live_safe;
    snap.requires_restart = rec.requires_restart;
    snap.enabled = rec.enabled;
    snap.applied_live = rec.applied_live;
    snap.touches_executable = IsPatchExecutableLocked(rec);
    if (!rec.enabled && !rec.applied_live) {
      if (const LivePatchRecord* conflict = FindConflictingActiveLocked(rec)) {
        snap.conflict_with_id = conflict->id;
        snap.conflict_with_name = conflict->name;
      }
    }
    if (rec.effective_category == LivePatchCategory::kCheat &&
        mp != MultiplayerSessionKind::kNone) {
      snap.blocked_reason = MultiplayerBlockReason(mp);
    }
    out.push_back(std::move(snap));
  }
  return out;
}

std::string LivePatchController::SerializeListJson() const {
  std::vector<LivePatchSnapshot> list;
  uint32_t title_id = 0;
  MultiplayerSessionKind mp = MultiplayerSessionKind::kNone;
  bool tainted = false;
  {
    std::lock_guard<std::recursive_mutex> lk(mutex_);
    title_id = active_title_id_;
    mp = EffectiveMultiplayerLocked();
    tainted = achievements_tainted_by_cheat_;
  }
  list = ListPatches();

  char tid_buf[16];
  std::snprintf(tid_buf, sizeof(tid_buf), "%08X", title_id);

  std::ostringstream ss;
  ss << "{";
  ss << "\"titleId\":\"" << (title_id ? tid_buf : "") << "\",";
  ss << "\"multiplayerBlock\":\"" << MultiplayerBlockReason(mp) << "\",";
  ss << "\"achievementsTainted\":" << (tainted ? "true" : "false") << ",";
  ss << "\"patches\":[";
  for (size_t i = 0; i < list.size(); ++i) {
    const auto& p = list[i];
    if (i > 0) {
      ss << ",";
    }
    ss << "{";
    ss << "\"id\":\"" << EscapeJsonString(p.id) << "\",";
    ss << "\"fileName\":\"" << EscapeJsonString(p.file_name) << "\",";
    ss << "\"name\":\"" << EscapeJsonString(p.name) << "\",";
    ss << "\"description\":\"" << EscapeJsonString(p.description) << "\",";
    ss << "\"author\":\"" << EscapeJsonString(p.author) << "\",";
    ss << "\"category\":\"" << LivePatchCategoryName(p.category) << "\",";
    ss << "\"liveSafe\":" << (p.live_safe ? "true" : "false") << ",";
    ss << "\"requiresRestart\":" << (p.requires_restart ? "true" : "false")
       << ",";
    ss << "\"enabled\":" << (p.enabled ? "true" : "false") << ",";
    ss << "\"appliedLive\":" << (p.applied_live ? "true" : "false") << ",";
    ss << "\"touchesExecutable\":" << (p.touches_executable ? "true" : "false")
       << ",";
    ss << "\"conflictWithId\":\"" << EscapeJsonString(p.conflict_with_id)
       << "\",";
    ss << "\"conflictWithName\":\"" << EscapeJsonString(p.conflict_with_name)
       << "\",";
    ss << "\"blockedReason\":\"" << EscapeJsonString(p.blocked_reason) << "\"";
    ss << "}";
  }
  ss << "]}";
  return ss.str();
}

uint32_t LivePatchController::active_title_id() const {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  return active_title_id_;
}

bool LivePatchController::achievements_tainted_by_cheat() const {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  return achievements_tainted_by_cheat_;
}

size_t LivePatchController::OriginalByteSnapshotCount() const {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  return original_bytes_.size();
}

size_t LivePatchController::ActivePatchCount() const {
  std::lock_guard<std::recursive_mutex> lk(mutex_);
  size_t count = 0;
  for (const auto& rec : records_) {
    if (rec.applied_live) {
      ++count;
    }
  }
  return count;
}

}  // namespace patcher
}  // namespace xe
