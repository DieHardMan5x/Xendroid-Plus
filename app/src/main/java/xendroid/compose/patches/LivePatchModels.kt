package xendroid.compose.patches

import androidx.compose.runtime.Immutable
import java.io.InputStream
import java.nio.ByteBuffer
import java.nio.charset.CharacterCodingException
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.contentOrNull
import xendroid.compose.archive.ArchiveFiles
import xendroid.compose.core.LivePatchStatus

/** The most a patch file the user picks may weigh, outside and inside a game. */
const val MAX_PATCH_IMPORT_BYTES = 1024L * 1024

/** When a switch takes effect: in the running game's memory, or at the next launch. */
enum class PatchApplyScope { LIVE_MEMORY, NEXT_BOOT }

/** One patch of the shared list: the core's live catalog in a game, the files on disk outside. */
@Immutable
data class LivePatchItem(
    val id: String,
    val fileName: String,
    val name: String,
    val description: String?,
    val author: String?,
    val category: String,
    val enabled: Boolean,
    val appliedLive: Boolean,
    val scope: PatchApplyScope,
    val blockedReason: String?,
    val conflictWith: String?,
    val desyncRisk: Boolean,
) {
    /** A next-launch patch whose switch no longer matches the running game. A blocked one that is
     *  on would stay off after a restart too, so it asks for none. */
    val awaitsRestart: Boolean
        get() = scope == PatchApplyScope.NEXT_BOOT && enabled != appliedLive && !(enabled && blockedReason != null)
}

@Immutable
data class LivePatchCatalog(
    val titleId: String,
    val multiplayerBlock: String?,
    val achievementsTainted: Boolean,
    val items: List<LivePatchItem>,
)

/** Reads `LivePatchController::SerializeListJson`. The core writes "" for "none". */
object LivePatchParser {
    fun parse(json: String?): LivePatchCatalog? {
        if (json.isNullOrBlank()) return null
        val root = runCatching { Json.parseToJsonElement(json) }.getOrNull() as? JsonObject ?: return null
        val patches = when (val list = root["patches"]) {
            null -> emptyList()
            is JsonArray -> list
            else -> return null
        }
        val items = patches.mapNotNull { element ->
            val p = element as? JsonObject ?: return@mapNotNull null
            val id = p.text("id") ?: return@mapNotNull null
            val category = p.text("category").orEmpty()
            val live = p.flag("liveSafe") && !p.flag("requiresRestart")
            LivePatchItem(
                id = id,
                fileName = p.text("fileName").orEmpty(),
                name = p.text("name") ?: id,
                description = p.text("description"),
                author = p.text("author"),
                category = category,
                enabled = p.flag("enabled"),
                appliedLive = p.flag("appliedLive"),
                scope = if (live) PatchApplyScope.LIVE_MEMORY else PatchApplyScope.NEXT_BOOT,
                blockedReason = p.text("blockedReason"),
                conflictWith = p.text("conflictWithName") ?: p.text("conflictWithId"),
                // Code changes and speed or cheat values make two players' games drift apart.
                desyncRisk = category == "cheat" || category == "fps" || p.flag("touchesExecutable"),
            )
        }.distinctBy { it.id }
        return LivePatchCatalog(
            titleId = root.text("titleId").orEmpty(),
            multiplayerBlock = root.text("multiplayerBlock"),
            achievementsTainted = root.flag("achievementsTainted"),
            items = items,
        )
    }

    private fun JsonObject.text(key: String): String? =
        (this[key] as? JsonPrimitive)?.contentOrNull?.takeIf { it.isNotBlank() }

    private fun JsonObject.flag(key: String): Boolean = (this[key] as? JsonPrimitive)?.booleanOrNull ?: false
}

/** The files of a game outside it, as rows of the shared list: everything waits for the next launch. */
fun patchItemsOf(files: List<PatchFile>): List<LivePatchItem> = files.flatMap { file ->
    file.entries.map { entry ->
        LivePatchItem(
            id = "${file.fileName}#${entry.index}",
            fileName = file.fileName,
            name = entry.name,
            description = entry.desc?.takeIf { it.isNotBlank() },
            author = entry.author?.takeIf { it.isNotBlank() },
            category = "",
            enabled = entry.isEnabled,
            appliedLive = false,
            scope = PatchApplyScope.NEXT_BOOT,
            blockedReason = null,
            conflictWith = null,
            desyncRisk = false,
        )
    }
}

enum class PatchFilter { ALL, ENABLED, LIVE, FPS_60, WIDESCREEN }

/** Search and filter chips; [labelOf] is the file's name as shown, which the search also reads. */
fun filterPatches(
    items: List<LivePatchItem>,
    query: String,
    filter: PatchFilter,
    labelOf: (LivePatchItem) -> String = { it.fileName },
): List<LivePatchItem> = items.filter { item ->
    val quick = when (filter) {
        PatchFilter.ENABLED -> AspectRatioPatchHelper.QuickFilter.ENABLED
        PatchFilter.FPS_60 -> AspectRatioPatchHelper.QuickFilter.FPS_60
        PatchFilter.WIDESCREEN ->
            if (item.category == "aspect") AspectRatioPatchHelper.QuickFilter.ALL else AspectRatioPatchHelper.QuickFilter.WIDESCREEN
        PatchFilter.ALL, PatchFilter.LIVE -> AspectRatioPatchHelper.QuickFilter.ALL
    }
    (filter != PatchFilter.LIVE || item.scope == PatchApplyScope.LIVE_MEMORY) &&
        AspectRatioPatchHelper.matches(
            PatchEntry(0, item.name, item.description, item.author, item.enabled), labelOf(item), query, quick,
        )
}

// ---------------------------------------------------------------- the in-game overlay's state

/** Why a switch did not move, said on its row until the next try. */
enum class PatchRowNote { BLOCKED_LIVE, BLOCKED_P2P, CONFLICT }

/** What a row says under its name. */
sealed interface PatchReason {
    data object BlockedLive : PatchReason
    data object BlockedP2p : PatchReason
    /** [other]: the patch in the way, when the core named it. */
    data class Conflict(val other: String?) : PatchReason
    data object Desync : PatchReason
}

/** A line over the list about the last action. */
sealed interface PatchNotice {
    data class Failed(val status: LivePatchStatus) : PatchNotice
    data object LoadFailed : PatchNotice
    data class CheatsDisabled(val count: Int) : PatchNotice
    data class Imported(val fileName: String) : PatchNotice
    data class ImportFailed(val outcome: PatchImportOutcome) : PatchNotice
}

sealed interface PatchImportOutcome {
    data class Added(val fileName: String) : PatchImportOutcome
    data object NotUtf8 : PatchImportOutcome
    /** The file could not be read or did not pass [PatchFileCheck]; [reason] says why, when known. */
    data class Rejected(val reason: String?) : PatchImportOutcome
    data class CoreRejected(val status: LivePatchStatus) : PatchImportOutcome
}

/** What kept the files' patches out of this start. */
enum class PatchesOff { THIS_START, SETTINGS }

/** As the core ranks them: this launch's [args], then the [game]'s own `apply_patches`, then the [global] one. */
fun patchesOffIn(args: List<String>, game: String?, global: String?): PatchesOff? {
    val launch = args.firstOrNull { it.startsWith("--apply_patches=") }?.substringAfter('=')
    return when {
        launch != null -> PatchesOff.THIS_START.takeIf { launch == "false" }
        (game ?: global) == "false" -> PatchesOff.SETTINGS
        else -> null
    }
}

/** A switch the host has to send to the core. */
data class PatchToggle(val id: String, val enabled: Boolean)

/**
 * What the patches overlay shows. Rows move only on the core's answer: the host calls
 * [requestToggle], [started], sends it off the main thread, then [finished] and [loaded].
 */
@Immutable
data class PatchesOverlayState(
    val gameName: String? = null,
    val catalog: LivePatchCatalog? = null,
    val loading: Boolean = true,
    /** Id to the value asked for, while the core works on it. */
    val pending: Map<String, Boolean> = emptyMap(),
    val rowNotes: Map<String, PatchRowNote> = emptyMap(),
    /** Ids the core answered "requires restart" for. */
    val requiresRestart: Set<String> = emptySet(),
    val disabling: Boolean = false,
    val importing: Boolean = false,
    val notice: PatchNotice? = null,
    /** Set when this start was made without the patches of the files: one that is on is only in the game if put there live. */
    val withoutPatches: PatchesOff? = null,
) {
    val restartNeeded: Boolean
        get() = requiresRestart.isNotEmpty() || catalog?.items.orEmpty().any {
            it.awaitsRestart || (withoutPatches != null && it.enabled && !it.appliedLive)
        }

    /** The row's line: the core's last answer first, then what the list says about the patch. */
    fun reasonFor(item: LivePatchItem): PatchReason? {
        val note = rowNotes[item.id]
        return when {
            note == PatchRowNote.BLOCKED_LIVE -> PatchReason.BlockedLive
            note == PatchRowNote.BLOCKED_P2P -> PatchReason.BlockedP2p
            note == PatchRowNote.CONFLICT -> PatchReason.Conflict(item.conflictWith)
            item.blockedReason == "BLOCKED_LIVE" -> PatchReason.BlockedLive
            item.blockedReason == "BLOCKED_P2P" -> PatchReason.BlockedP2p
            item.conflictWith != null && !item.enabled -> PatchReason.Conflict(item.conflictWith)
            catalog?.multiplayerBlock != null && item.desyncRisk && item.enabled -> PatchReason.Desync
            else -> null
        }
    }

    /** The overlay came up: old messages go, the last list stays on screen while it reloads. */
    fun opened(gameName: String?) =
        copy(gameName = gameName, loading = true, notice = null, rowNotes = emptyMap())

    fun loaded(fresh: LivePatchCatalog?): PatchesOverlayState {
        if (fresh == null) return copy(loading = false, notice = PatchNotice.LoadFailed)
        // The core answers an empty list with no title while the game is not up yet.
        if (fresh.titleId.isBlank()) {
            return copy(loading = false, catalog = catalog ?: fresh, notice = PatchNotice.Failed(LivePatchStatus.NOT_READY))
        }
        val ids = fresh.items.mapTo(HashSet()) { it.id }
        return copy(
            catalog = fresh,
            loading = false,
            rowNotes = rowNotes.filterKeys { it in ids },
            requiresRestart = requiresRestart.filterTo(HashSet()) { it in ids },
            notice = notice.takeUnless { it == PatchNotice.LoadFailed },
        )
    }

    /** The change a tap on [id] asks for; null while it (or "turn off all") is still running. */
    fun requestToggle(id: String): PatchToggle? {
        if (disabling || id in pending) return null
        val item = catalog?.items?.firstOrNull { it.id == id } ?: return null
        return PatchToggle(id, !item.enabled)
    }

    fun started(toggle: PatchToggle) =
        copy(pending = pending + (toggle.id to toggle.enabled), rowNotes = rowNotes - toggle.id, notice = null)

    fun finished(toggle: PatchToggle, status: LivePatchStatus): PatchesOverlayState {
        val done = copy(pending = pending - toggle.id)
        val id = toggle.id
        return when (status) {
            LivePatchStatus.OK_LIVE -> done.copy(requiresRestart = requiresRestart - id).changed(id) { item ->
                item.copy(enabled = toggle.enabled, appliedLive = toggle.enabled)
            }
            LivePatchStatus.OK_NEXT_BOOT, LivePatchStatus.REQUIRES_RESTART -> done.copy(
                requiresRestart = if (status == LivePatchStatus.REQUIRES_RESTART) requiresRestart + id else requiresRestart - id,
            ).changed(id) { it.copy(enabled = toggle.enabled, scope = PatchApplyScope.NEXT_BOOT) }
            LivePatchStatus.BLOCKED_LIVE -> done.copy(rowNotes = rowNotes + (id to PatchRowNote.BLOCKED_LIVE))
            LivePatchStatus.BLOCKED_P2P -> done.copy(rowNotes = rowNotes + (id to PatchRowNote.BLOCKED_P2P))
            LivePatchStatus.CONFLICT -> done.copy(rowNotes = rowNotes + (id to PatchRowNote.CONFLICT))
            LivePatchStatus.NOT_READY, LivePatchStatus.NOT_FOUND, LivePatchStatus.IO_ERROR,
            LivePatchStatus.INVALID_INPUT -> done.copy(notice = PatchNotice.Failed(status))
        }
    }

    private fun changed(id: String, change: (LivePatchItem) -> LivePatchItem): PatchesOverlayState {
        val current = catalog ?: return this
        return copy(catalog = current.copy(items = current.items.map { if (it.id == id) change(it) else it }))
    }

    /** Null while a previous "turn off all" is still running. */
    fun requestDisableAll(): PatchesOverlayState? = if (disabling) null else copy(disabling = true, notice = null)

    /** [count]: what `disableAllLiveCheats` answered; below zero it did nothing. */
    fun cheatsDisabled(count: Int) = copy(
        disabling = false,
        rowNotes = emptyMap(),
        notice = if (count < 0) PatchNotice.Failed(LivePatchStatus.fromCode(count)) else PatchNotice.CheatsDisabled(count),
    )

    fun importStarted() = copy(importing = true, notice = null)

    fun imported(outcome: PatchImportOutcome) = copy(
        importing = false,
        notice = if (outcome is PatchImportOutcome.Added) PatchNotice.Imported(outcome.fileName)
        else PatchNotice.ImportFailed(outcome),
    )
}

// ---------------------------------------------------------------- core calls (run off the main thread)

/**
 * The list when the overlay opens. The core only knows the files on disk, so the game's other
 * files (the bundled catalog, mostly all off) are handed to it first; it refuses those made for
 * another version of the game. A copy already on disk is handed over as it is.
 */
fun openLivePatchCatalog(
    list: () -> String?,
    store: PatchStore,
    add: (fileName: String, toml: String) -> Int,
): LivePatchCatalog? {
    val first = LivePatchParser.parse(list()) ?: return null
    if (first.titleId.isBlank()) return first
    val known = first.items.mapTo(HashSet()) { it.fileName }
    val missing = runCatching { store.textsForTitle(first.titleId) }.getOrDefault(emptyList())
        .filter { it.first.fileName !in known }
    var added = 0
    for ((file, text) in missing) if (runCatching { add(file.fileName, text) }.getOrDefault(-1) > 0) added++
    return if (added == 0) first else LivePatchParser.parse(list()) ?: first
}

/**
 * Adds the file the user picked to the running game: the same checks and name as outside it
 * ([PatchStore.importUserPatch]), then the core. A file the core refuses is not kept.
 */
fun importPatchIntoGame(
    titleId: String,
    displayName: String,
    open: () -> InputStream?,
    store: PatchStore,
    add: (fileName: String, toml: String) -> Int,
): PatchImportOutcome {
    if (titleId.isBlank()) return PatchImportOutcome.CoreRejected(LivePatchStatus.NOT_READY)
    val stored = try {
        val bytes = open()?.use { ArchiveFiles.readBounded(it, MAX_PATCH_IMPORT_BYTES) }
            ?: return PatchImportOutcome.Rejected(null)
        val text = Charsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(bytes)).toString()
        store.importUserPatch(titleId, displayName, text)
    } catch (e: CharacterCodingException) {
        return PatchImportOutcome.NotUtf8
    } catch (e: Exception) {
        return PatchImportOutcome.Rejected(e.message)
    }
    val code = runCatching {
        add(stored, store.textsForTitle(titleId).first { it.first.fileName == stored }.second)
    }.getOrDefault(LivePatchStatus.IO_ERROR.code)
    if (code >= 0) return PatchImportOutcome.Added(stored)
    runCatching { store.removeUserPatch(stored) }
    return PatchImportOutcome.CoreRejected(LivePatchStatus.fromCode(code))
}
