package xendroid.compose.saves

import java.io.File
import java.nio.file.AtomicMoveNotSupportedException
import java.nio.file.Files
import java.nio.file.StandardCopyOption
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.zip.CRC32
import java.util.zip.ZipEntry
import java.util.zip.ZipException
import java.util.zip.ZipFile
import java.util.zip.ZipOutputStream
import kotlinx.serialization.Serializable
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.intOrNull
import xendroid.compose.archive.ArchiveFiles
import xendroid.compose.archive.ArchiveLimits
import xendroid.compose.patches.PatchFileCheck
import xendroid.compose.settings.ConfigFileTransaction
import xendroid.compose.ui.saves.DevicePortableEnvironment

/*
 * The whole-game backup: saves (the exact archive SaveBackupStore writes, so it also restores on
 * its own), the game's settings file, the user's own patch files and its touch layout.
 *
 * portable.json, saves.zip, extras/config, extras/patches, extras/touch.
 *
 * A restore changes the extras first and the saves last. The commit of the save restore is the one
 * commit point for everything (the journal's own when there are no saves): before it, any failure or
 * process death puts every file back; after it, everything stays.
 */

@Serializable
data class PortableSavesRecord(val bytes: Long, val sha256: String)
@Serializable
data class PortableExtraRecord(val path: String, val kind: String, val bytes: Long, val sha256: String)
@Serializable
data class PortableManifest(val version: Int = 1, val titleId: String, val saves: PortableSavesRecord? = null,
                            val extras: List<PortableExtraRecord> = emptyList())

enum class ExtraKind(val id: String, val folder: String, val maxBytes: Long = MAX_EXTRA_BYTES) {
    CONFIG("config", "extras/config"), PATCH("patch", "extras/patches"),
    /** Every control in both orientations takes some 12 KB, and all the games' layouts share one 1 MB file. */
    TOUCH("touch", "extras/touch", 64L * 1024);

    companion object {
        fun of(id: String): ExtraKind? = entries.firstOrNull { it.id == id }
    }
}

/** The touch layouts live in one store shared by both processes: it is only reached through this. */
interface PortableTouchStore {
    /** The game's own layout as JSON, or null when it uses the shared one. */
    fun read(titleId: String): String?
    /** Replaces the game's own layout; null removes it. */
    fun write(titleId: String, layout: String?)
    /** Throws when [layout] is not one this build can read. */
    fun check(layout: String)
}

/** Where the extras live on this device. */
class PortableEnvironment(
    val configDir: File,
    val patchesDir: File,
    /** File names of the patch catalog the app ships; those are never the user's own. */
    val bundledPatches: () -> Collection<String>,
    /** Throws when the text is not a settings file the emulator can read. */
    val checkConfig: (String) -> Unit,
    val touch: PortableTouchStore,
    /** A backup's settings as this device can use them, given the game's settings here now: paths of another phone go. */
    val adaptConfig: (incoming: String, here: String?) -> String = { incoming, _ -> incoming },
)

data class PortableSummary(val profiles: List<SaveProfile>, val config: Boolean, val patches: List<String>,
                           val touch: Boolean) {
    val empty: Boolean get() = profiles.isEmpty() && !config && patches.isEmpty() && !touch
}

/** [skipped] names the files left out because a restore would refuse them. */
data class PortableExport(val file: File, val saves: Boolean, val skipped: List<String>)

data class PreparedExtra(val kind: ExtraKind, val name: String, val staged: File, val bytes: Long,
                         val sha256: String, val replaces: Boolean)

data class PreparedPortableRestore(val directory: File, val titleId: String, val saves: PreparedSaveRestore?,
                                   val extras: List<PreparedExtra>,
                                   /** Patches this app now ships under the same name: they stay out, the rest restores. */
                                   val leftOut: List<String> = emptyList()) {
    val saveBytes: Long get() = saves?.manifest?.files?.sumOf { it.bytes } ?: 0L
    val totalBytes: Long get() = saveBytes + extras.sumOf { it.bytes }
    val profileConflicts: Boolean get() = saves?.conflicts?.any { "/FFFE07D1/" in it } == true
}

data class PortableRestoreOptions(val saves: Boolean = true, val config: Boolean = true, val patches: Boolean = true,
                                  val touch: Boolean = true, val overwriteProfiles: Boolean = false) {
    fun takes(kind: ExtraKind): Boolean = when (kind) {
        ExtraKind.CONFIG -> config
        ExtraKind.PATCH -> patches
        ExtraKind.TOUCH -> touch
    }
}

/** What [GamePortableBackup.undo] needs to put back what a restore replaced. */
data class PortableReceipt(val transaction: String)

/** The restored files were changed since (the game was played): undoing would lose that. */
class PortableChangedException : IllegalStateException("Files changed since the restore; undo would discard them")

@Serializable
internal data class PortableJournalFile(val kind: String, val name: String, val written: String,
                                        /** Copy of the replaced file under the transaction, or null when there was none. */
                                        val kept: String? = null, val keptSha256: String? = null)
@Serializable
internal data class PortableJournalTouch(val before: String? = null, val after: String? = null)
@Serializable
internal data class PortableJournal(val version: Int = 1, val titleId: String, val committed: Boolean = false,
                                    val savesTransaction: String? = null, val files: List<PortableJournalFile> = emptyList(),
                                    val touch: PortableJournalTouch? = null)

private const val MAX_EXTRA_BYTES = 1024L * 1024
private const val MAX_EXTRAS = 256
private const val EXTRAS_BUDGET = 64L * 1024 * 1024
private const val MANIFEST = "portable.json"
private const val SAVES_ZIP = "saves.zip"

private val portableJson = Json { prettyPrint = true; encodeDefaults = true }

private fun normalizedTitle(raw: String): String = raw.uppercase().also {
    require(it.matches(Regex("[0-9A-F]{8}")) && it != "00000000") { "Invalid Title ID" }
}

private fun sha(bytes: ByteArray): String = ArchiveFiles.sha256(bytes.inputStream())

/** A patch file name of [titleId], as [xendroid.compose.patches.PatchStore] tells the user's files apart. */
private fun isPatchName(name: String, titleId: String): Boolean =
    !name.contains('/') && !name.contains('\\') && name.endsWith(".patch.toml") && name.length > 8 &&
        name.substring(0, 8).equals(titleId, ignoreCase = true) && name[8] in " ._-"

private fun isUserPatchName(name: String, titleId: String, bundledLower: Set<String>): Boolean =
    isPatchName(name, titleId) && name.lowercase() !in bundledLower

/** "version" on its own, so a newer format is told apart from a damaged one. */
private fun versionOf(manifest: String): Int? =
    ((Json.parseToJsonElement(manifest) as? JsonObject)?.get("version") as? JsonPrimitive)?.intOrNull

private fun PortableEnvironment.bundledLower(): Set<String> = bundledPatches().mapTo(HashSet()) { it.lowercase() }

private fun PortableEnvironment.target(kind: ExtraKind, name: String, titleId: String): File = when (kind) {
    ExtraKind.CONFIG -> {
        require(name == "$titleId.config.toml") { "Unexpected settings file" }
        ArchiveFiles.resolve(configDir, name)
    }
    ExtraKind.PATCH -> {
        require(isPatchName(name, titleId)) { "Unexpected patch file" }
        ArchiveFiles.resolve(patchesDir, name)
    }
    ExtraKind.TOUCH -> error("The touch layout is not a file")
}

/** The settings file is changed under the lock every editor takes. */
private fun changeFile(kind: ExtraKind, target: File, change: () -> Unit) {
    if (kind == ExtraKind.CONFIG) ConfigFileTransaction.update(target) { original -> change(); original }
    else change()
}

/**
 * Settles the extras' journal. [SaveBackupStore.recoverTransactions] calls it, so a restore cut by a
 * process death is undone before the next game or storage operation.
 */
class PortableRecovery(
    private val environment: () -> PortableEnvironment,
    /** Test hook: throwing here simulates a process death inside a rollback. */
    private val rollbackCheckpoint: (String) -> Unit = {},
    /** Test hook: throwing here simulates a full disk. */
    internal val writeBytes: (File, ByteArray) -> Unit = ArchiveFiles::atomicBytes,
) : TransactionSidecar {
    override val journalName: String = "portable-journal.json"

    override fun recover(directory: File, savesCommitted: (String) -> Boolean): Boolean {
        val journal = read(directory)
        if (journal.committed) return false
        if (journal.savesTransaction != null && savesCommitted(journal.savesTransaction)) {
            // The saves landed, so everything did; only the mark is missing.
            runCatching { write(directory, journal.copy(committed = true)) }
            return false
        }
        rollback(directory, journal)
        return true
    }

    internal fun read(directory: File): PortableJournal {
        val file = ArchiveFiles.resolve(directory, journalName)
        require(file.isFile && file.length() <= 4 * MAX_EXTRA_BYTES) { "Backup journal unreadable or too large" }
        val journal = portableJson.decodeFromString<PortableJournal>(file.readText())
        require(journal.version == 1 && journal.files.size <= MAX_EXTRAS) { "Unsupported backup journal" }
        normalizedTitle(journal.titleId)
        return journal
    }

    internal fun write(directory: File, journal: PortableJournal) =
        writeBytes(File(directory, journalName), portableJson.encodeToString(journal).toByteArray())

    /** Idempotent: what is already back is left alone, so an interrupted rollback simply runs again.
     *  It must work on a full disk: the staged backup goes first and the originals return by rename. */
    internal fun rollback(directory: File, journal: PortableJournal) {
        freeStaged(directory, journal)
        if (journal.files.isNotEmpty() || journal.touch != null) {
            val env = environment()
            journal.files.asReversed().forEachIndexed { index, entry ->
                rollbackCheckpoint("rollback:$index")
                val kind = requireNotNull(ExtraKind.of(entry.kind)) { "Unknown entry in backup journal" }
                val target = env.target(kind, entry.name, journal.titleId)
                val kept = entry.kept?.let { ArchiveFiles.resolve(directory, it) }
                changeFile(kind, target) { putBack(entry, target, kept) }
            }
            journal.touch?.let {
                rollbackCheckpoint("rollback:touch")
                if (env.touch.read(journal.titleId) != it.before) env.touch.write(journal.titleId, it.before)
            }
        }
        // The journal goes first: a kill while the folder is deleted must not leave a journal
        // that points at copies which are already gone.
        check(File(directory, journalName).delete()) { "Cannot close the backup journal" }
        ArchiveFiles.deleteTree(directory)
    }

    private fun putBack(entry: PortableJournalFile, target: File, kept: File?) {
        val now = if (target.isFile) ArchiveFiles.sha256(target) else null
        when {
            // The restore added it; anything else there now is not the backup's.
            kept == null -> if (now == entry.written) check(target.delete()) { "Cannot remove ${target.name}" }
            now == entry.keptSha256 -> Unit
            kept.isFile -> {
                require(ArchiveFiles.sha256(kept) == entry.keptSha256) { "Kept copy damaged" }
                check(target.parentFile!!.isDirectory || target.parentFile!!.mkdirs())
                try {
                    Files.move(kept.toPath(), target.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
                } catch (_: AtomicMoveNotSupportedException) {
                    writeBytes(target, kept.readBytes())
                }
            }
            // No copy: an earlier rollback returned it and it was edited since. The backup's own
            // file still being there means the original was lost instead.
            else -> check(now != entry.written) { "Kept copy missing" }
        }
    }

    private fun freeStaged(directory: File, journal: PortableJournal) {
        runCatching { ArchiveFiles.deleteTree(File(directory, "unpacked")) }
        val saves = journal.savesTransaction ?: return
        runCatching {
            val stage = ArchiveFiles.resolve(requireNotNull(directory.parentFile), saves)
            // With a journal it holds the player's saves, and its own recovery settles it.
            if (!File(stage, "journal.json").exists() && !File(stage, "original").exists()) ArchiveFiles.deleteTree(stage)
        }
    }

    companion object {
        /** This device's recovery; nothing of Android is touched until a journal is found. */
        val device = PortableRecovery({ DevicePortableEnvironment.create() })
    }
}

class GamePortableBackup(
    private val store: SaveBackupStore,
    environment: () -> PortableEnvironment,
    private val limits: ArchiveLimits = ArchiveLimits(),
    private val recovery: PortableRecovery = PortableRecovery(environment),
) {
    private val env by lazy(environment)

    fun summary(titleId: String): PortableSummary {
        val tid = normalizedTitle(titleId)
        return PortableSummary(store.profiles(tid), env.target(ExtraKind.CONFIG, "$tid.config.toml", tid).isFile,
            userPatches(tid).map { it.name }, env.touch.read(tid) != null)
    }

    private fun userPatches(tid: String): List<File> {
        val bundled = env.bundledLower()
        return env.patchesDir.listFiles().orEmpty()
            .filter { it.isFile && isUserPatchName(it.name, tid, bundled) }.sortedBy { it.name.lowercase() }
    }

    /** Every profile with saves of the game, plus its extras. */
    fun export(titleId: String, output: File, checkCancelled: () -> Unit = {}): PortableExport {
        val tid = normalizedTitle(titleId)
        val folder = requireNotNull(output.parentFile)
        check(folder.isDirectory || folder.mkdirs())
        store.lease().use { lease ->
            store.requireRecovered(lease, emptySet())
            val work = Files.createTempDirectory(folder.toPath(), ".game-export-").toFile()
            try {
                val profiles = store.profiles(tid).map { it.xuid }
                val savesZip = if (profiles.isEmpty()) null
                    else store.exportUnder(lease, tid, profiles, File(work, SAVES_ZIP), true, checkCancelled)
                val skipped = mutableListOf<String>()
                val extras = mutableListOf<Pair<PortableExtraRecord, ByteArray>>()
                fun add(kind: ExtraKind, name: String, read: () -> ByteArray?) {
                    checkCancelled()
                    val bytes = read()?.takeIf {
                        it.size <= kind.maxBytes && runCatching { checkContent(kind, tid, it) }.isSuccess
                    }
                    if (bytes == null) { skipped.add(name); return }
                    extras.add(PortableExtraRecord("${kind.folder}/$name", kind.id, bytes.size.toLong(), sha(bytes)) to bytes)
                }
                val config = env.target(ExtraKind.CONFIG, "$tid.config.toml", tid)
                if (config.isFile) add(ExtraKind.CONFIG, config.name) { readExtra(config) }
                userPatches(tid).forEach { patch ->
                    val source = env.target(ExtraKind.PATCH, patch.name, tid)
                    add(ExtraKind.PATCH, patch.name) { readExtra(source) }
                }
                env.touch.read(tid)?.let { layout -> add(ExtraKind.TOUCH, "$tid.layout.json") { layout.toByteArray() } }
                accept(savesZip != null || extras.isNotEmpty(), BackupFailure.NOTHING_TO_SAVE) { "Nothing to back up for this game" }
                accept(extras.size <= MAX_EXTRAS && extras.sumOf { it.second.size.toLong() } <= EXTRAS_BUDGET,
                    BackupFailure.TOO_LARGE) { "Too many extra files" }
                val manifest = PortableManifest(titleId = tid,
                    saves = savesZip?.let { PortableSavesRecord(it.length(), ArchiveFiles.sha256(it)) },
                    extras = extras.map { it.first })
                val temp = File(work, "backup.zip")
                ZipOutputStream(temp.outputStream().buffered()).use { zip ->
                    fun put(name: String, bytes: ByteArray) {
                        zip.putNextEntry(ZipEntry(name).apply { time = 0 })
                        zip.write(bytes)
                        zip.closeEntry()
                    }
                    put(MANIFEST, portableJson.encodeToString(manifest).toByteArray())
                    savesZip?.let { storeFile(zip, SAVES_ZIP, it, checkCancelled) }
                    extras.forEach { put(it.first.path, it.second) }
                }
                Files.move(temp.toPath(), output.toPath(), StandardCopyOption.REPLACE_EXISTING)
                return PortableExport(output, savesZip != null, skipped)
            } finally { ArchiveFiles.deleteTree(work) }
        }
    }

    /** Null for one too large to restore: it stays out, the rest is still saved. */
    private fun readExtra(file: File): ByteArray? =
        if (file.length() > MAX_EXTRA_BYTES) null
        else file.inputStream().use { ArchiveFiles.readBounded(it, MAX_EXTRA_BYTES) }

    /** Stored, not deflated: the saves archive is already compressed. */
    private fun storeFile(zip: ZipOutputStream, name: String, source: File, checkCancelled: () -> Unit) {
        val crc = CRC32()
        fun copy(sink: (ByteArray, Int) -> Unit) = source.inputStream().use { input ->
            val buffer = ByteArray(64 * 1024)
            while (true) {
                checkCancelled()
                val n = input.read(buffer)
                if (n < 0) break
                sink(buffer, n)
            }
        }
        copy { buffer, n -> crc.update(buffer, 0, n) }
        zip.putNextEntry(ZipEntry(name).apply {
            time = 0; method = ZipEntry.STORED
            size = source.length(); compressedSize = source.length(); this.crc = crc.value
        })
        copy { buffer, n -> zip.write(buffer, 0, n) }
        zip.closeEntry()
    }

    private fun checkContent(kind: ExtraKind, tid: String, bytes: ByteArray) {
        val text = bytes.toString(Charsets.UTF_8)
        when (kind) {
            ExtraKind.CONFIG -> env.checkConfig(text)
            ExtraKind.PATCH -> require(PatchFileCheck.read(text).titleId == tid) { "Patch file of another game" }
            ExtraKind.TOUCH -> env.touch.check(text)
        }
    }

    /** Stages and verifies [archive] without changing anything. A saves-only backup is accepted too. */
    fun prepare(archive: File, titleId: String, checkCancelled: () -> Unit = {}): PreparedPortableRestore {
        val tid = normalizedTitle(titleId)
        val outer = ArchiveLimits(packedBytes = limits.packedBytes + EXTRAS_BUDGET, totalBytes = limits.packedBytes + EXTRAS_BUDGET,
            entryBytes = limits.packedBytes, entries = 2 * MAX_EXTRAS)
        accept(archive.length() <= outer.packedBytes, BackupFailure.TOO_LARGE) { "Archive is too large" }
        val (whole, savesOnly) = try {
            ZipFile(archive).use { (it.getEntry(MANIFEST) != null) to (it.getEntry("manifest.json") != null) }
        } catch (e: ZipException) {
            throw BackupRefusedException(BackupFailure.NOT_A_BACKUP, "This file is not a zip", e)
        }
        accept(whole || savesOnly, BackupFailure.NOT_A_BACKUP) { "This file is not a game backup" }
        store.lease().use { lease ->
            check(store.transactionsRoot.isDirectory || store.transactionsRoot.mkdirs())
            val stage = Files.createTempDirectory(store.transactionsRoot.toPath(), "portable-").toFile()
            var saves: PreparedSaveRestore? = null
            try {
                if (!whole) {
                    saves = readingBackup { store.prepareUnder(lease, archive, tid, checkCancelled) }
                    return PreparedPortableRestore(stage, tid, saves, emptyList())
                }
                val payload = File(stage, "unpacked")
                check(payload.mkdirs())
                readingBackup { ArchiveFiles.unpack(archive, payload, outer, checkCancelled) }
                val manifestFile = File(payload, MANIFEST)
                val manifest = readingBackup {
                    require(manifestFile.isFile && manifestFile.length() <= MAX_EXTRA_BYTES) { "Missing/oversized backup manifest" }
                    val text = manifestFile.readText()
                    accept((versionOf(text) ?: 1) <= 1, BackupFailure.NEWER) { "Unsupported backup version" }
                    portableJson.decodeFromString<PortableManifest>(text)
                }
                val named = readingBackup {
                    require(manifest.version == 1) { "Unsupported backup version" }
                    accept(manifest.titleId == tid, BackupFailure.WRONG_GAME) { "Backup of another game" }
                    require(manifest.saves != null || manifest.extras.isNotEmpty()) { "Empty backup" }
                    require(manifest.extras.size <= MAX_EXTRAS) { "Too many extra files" }
                    require(manifest.extras.map { it.path.lowercase() }.distinct().size == manifest.extras.size) { "Duplicate manifest path" }
                    manifest.extras.map { record ->
                        val kind = requireNotNull(ExtraKind.of(record.kind)) { "Unknown kind of file in backup" }
                        val name = record.path.removePrefix("${kind.folder}/")
                        val allowed = record.path == "${kind.folder}/$name" && when (kind) {
                            ExtraKind.CONFIG -> name == "$tid.config.toml"
                            ExtraKind.PATCH -> isPatchName(name, tid)
                            ExtraKind.TOUCH -> name == "$tid.layout.json"
                        }
                        require(allowed) { "Backup contains a file that does not belong to this game" }
                        require(record.bytes in 0..kind.maxBytes) { "Extra file too large" }
                        Triple(kind, name, record)
                    }
                }
                val expected = buildSet {
                    add(MANIFEST)
                    if (manifest.saves != null) add(SAVES_ZIP)
                    manifest.extras.forEach { add(it.path) }
                }
                // unpack only ever creates ordinary files and folders, so there are no links to follow.
                val found = payload.walkTopDown().filter { it.isFile }.map { it.relativeTo(payload).invariantSeparatorsPath }.toSet()
                accept(found == expected, BackupFailure.DAMAGED) { "Unexpected or missing backup files" }
                fun verify(path: String, bytes: Long, sha256: String): File {
                    checkCancelled()
                    val file = readingBackup { ArchiveFiles.resolve(payload, path) }
                    accept(file.isFile && file.length() == bytes && ArchiveFiles.sha256(file) == sha256,
                        BackupFailure.DAMAGED) { "Backup integrity check failed" }
                    return file
                }
                val bundled = env.bundledLower()
                val leftOut = mutableListOf<String>()
                val extras = named.mapNotNull { (kind, name, record) ->
                    val staged = verify(record.path, record.bytes, record.sha256)
                    // The catalog took the name after the backup was made. Written there the file would
                    // pass for the app's own copy, so only this one stays out.
                    if (kind == ExtraKind.PATCH && name.lowercase() in bundled) { leftOut.add(name); return@mapNotNull null }
                    val content = staged.readBytes()
                    try { checkContent(kind, tid, content) } catch (e: Exception) {
                        throw BackupRefusedException(BackupFailure.DAMAGED, "Unusable $name: ${e.message}", e)
                    }
                    val replaces = if (kind == ExtraKind.TOUCH) env.touch.read(tid).let { it != null && it != content.toString(Charsets.UTF_8) }
                        else env.target(kind, name, tid).let { it.isFile && ArchiveFiles.sha256(it) != record.sha256 }
                    PreparedExtra(kind, name, staged, record.bytes, record.sha256, replaces)
                }
                saves = manifest.saves?.let {
                    val inner = verify(SAVES_ZIP, it.bytes, it.sha256)
                    readingBackup { store.prepareUnder(lease, inner, tid, checkCancelled) }
                }
                return PreparedPortableRestore(stage, tid, saves, extras, leftOut)
            } catch (e: Exception) {
                saves?.let(store::discard)
                ArchiveFiles.deleteTree(stage)
                throw e
            }
        }
    }

    /**
     * All or nothing across the extras and the saves. [checkpoint] is called before and after every
     * change; an exception from it (or from a write) puts everything back.
     */
    fun restore(prepared: PreparedPortableRestore, options: PortableRestoreOptions = PortableRestoreOptions(),
                checkpoint: (String) -> Unit = {}): PortableReceipt {
        store.lease().use { lease ->
            val directory = prepared.directory
            val tid = prepared.titleId
            require(directory.canonicalFile.parentFile == store.transactionsRoot.canonicalFile)
            require(!File(directory, recovery.journalName).exists()) { "Restore already attempted; prepare a fresh preview" }
            val saves = prepared.saves?.takeIf { options.saves }
            val extras = prepared.extras.filter { options.takes(it.kind) }
            require(saves != null || extras.isNotEmpty()) { "Nothing selected to restore" }
            val inFlight = listOfNotNull(directory.name, prepared.saves?.directory?.name).toSet()
            store.requireRecovered(lease, inFlight)
            // Everything incoming is read and verified again before the first change.
            val incoming = extras.map { extra ->
                val bytes = extra.staged.readBytes()
                require(bytes.size.toLong() == extra.bytes && sha(bytes) == extra.sha256) { "Staged backup changed" }
                extra to if (extra.kind != ExtraKind.CONFIG) bytes else {
                    val here = env.target(extra.kind, extra.name, tid).takeIf { it.isFile }?.readText()
                    env.adaptConfig(bytes.toString(Charsets.UTF_8), here).toByteArray()
                }
            }
            val files = incoming.filter { it.first.kind != ExtraKind.TOUCH }
            val layout = incoming.firstOrNull { it.first.kind == ExtraKind.TOUCH }?.second?.toString(Charsets.UTF_8)
            val entries = files.mapIndexed { index, (extra, bytes) ->
                val target = env.target(extra.kind, extra.name, tid)
                require(!target.exists() || target.isFile) { "${extra.name} is not a file" }
                if (!target.isFile) PortableJournalFile(extra.kind.id, extra.name, sha(bytes))
                else {
                    val original = target.readBytes()
                    val kept = "kept/$index"
                    recovery.writeBytes(File(directory, kept), original)
                    PortableJournalFile(extra.kind.id, extra.name, sha(bytes), kept, sha(original))
                }
            }
            val before = layout?.let { env.touch.read(tid) }
            var journal = PortableJournal(titleId = tid, savesTransaction = saves?.directory?.name, files = entries,
                touch = layout?.let { PortableJournalTouch(before) })
            checkpoint("before:journal")
            recovery.write(directory, journal)
            try {
                files.forEachIndexed { index, (extra, bytes) ->
                    checkpoint("before:extra:$index")
                    val target = env.target(extra.kind, extra.name, tid)
                    changeFile(extra.kind, target) { recovery.writeBytes(target, bytes) }
                    checkpoint("after:extra:$index")
                }
                if (layout != null) {
                    checkpoint("before:touch")
                    env.touch.write(tid, layout)
                    journal = journal.copy(touch = PortableJournalTouch(before, env.touch.read(tid)))
                    // Before the saves commit: undo compares with "after", and no later write is sure to happen.
                    recovery.write(directory, journal)
                    checkpoint("after:touch")
                }
                checkpoint("before:saves")
                if (saves != null) {
                    store.restoreUnder(lease, saves, overwrite = true, overwriteProfiles = options.overwriteProfiles,
                        inFlight = inFlight) { checkpoint("saves:$it") }
                } else {
                    checkpoint("before:commit")
                    journal = journal.copy(committed = true)
                    recovery.write(directory, journal)
                }
            } catch (e: Exception) {
                // First, for the space: only staged copies unless it has a journal of its own, which discard keeps.
                runCatching { prepared.saves?.let(store::discard) }
                try { recovery.rollback(directory, journal.copy(committed = false)) }
                catch (rollback: Exception) { e.addSuppressed(rollback) }
                throw e
            }
            checkpoint("after:commit")
            // Past the commit: tidying up may fail, the restore may not.
            if (saves != null) runCatching { recovery.write(directory, journal.copy(committed = true)) }
            else runCatching { prepared.saves?.let(store::discard) }
            runCatching { ArchiveFiles.deleteTree(File(directory, "unpacked")) }
            return PortableReceipt(directory.name)
        }
    }

    /**
     * The last finished restore of [titleId], when nothing it wrote has changed since. Found through
     * its journal, so it outlives the screen and the process. For showing: it takes no lease, and
     * [undo] checks again under one.
     */
    fun lastRestore(titleId: String): PortableReceipt? {
        val tid = normalizedTitle(titleId)
        val (directory, journal) = store.transactionsRoot.listFiles().orEmpty()
            .filter { File(it, recovery.journalName).isFile }
            .sortedByDescending { File(it, recovery.journalName).lastModified() }
            .firstNotNullOfOrNull { dir ->
                runCatching { recovery.read(dir) }.getOrNull()?.takeIf { it.titleId == tid && finished(it) }?.let { dir to it }
            } ?: return null
        val savesTransaction = journal.savesTransaction
        val undoable = runCatching {
            !extrasChanged(journal) && (savesTransaction == null || store.unchangedSinceRestore(savesTransaction))
        }.getOrDefault(false)
        return if (undoable) PortableReceipt(directory.name) else null
    }

    private fun finished(journal: PortableJournal): Boolean =
        journal.committed || journal.savesTransaction?.let { runCatching { store.isCommitted(it) }.getOrDefault(false) } == true

    private fun extrasChanged(journal: PortableJournal): Boolean = journal.files.any { entry ->
        val target = env.target(requireNotNull(ExtraKind.of(entry.kind)), entry.name, journal.titleId)
        !target.isFile || ArchiveFiles.sha256(target) != entry.written
    } || journal.touch?.let { env.touch.read(journal.titleId) != it.after } == true

    /**
     * Puts back what the restore of [receipt] replaced and removes what it added. Refused when any
     * of it changed since. A death in the middle is finished by the next recovery.
     */
    fun undo(receipt: PortableReceipt) {
        store.lease().use { lease ->
            store.requireRecovered(lease, emptySet())
            val directory = ArchiveFiles.resolve(store.transactionsRoot, receipt.transaction)
            val journal = recovery.read(directory)
            val savesTransaction = journal.savesTransaction
            require(journal.committed || savesTransaction?.let(store::isCommitted) == true) { "Nothing to undo" }
            val changed = extrasChanged(journal) ||
                (savesTransaction != null && !store.unchangedSinceRestore(lease, savesTransaction))
            if (changed) throw PortableChangedException()
            val reverted = journal.copy(committed = false)
            recovery.write(directory, reverted)
            // With saves, their own flip to uncommitted is the point of no return.
            if (savesTransaction != null) store.revertUnder(lease, savesTransaction, inFlight = setOf(directory.name))
            recovery.rollback(directory, reverted)
        }
    }

    fun discard(prepared: PreparedPortableRestore) {
        require(prepared.directory.canonicalFile.parentFile == store.transactionsRoot.canonicalFile)
        prepared.saves?.let(store::discard)
        // A journal means originals are kept there.
        if (!File(prepared.directory, recovery.journalName).exists()) ArchiveFiles.deleteTree(prepared.directory)
    }
}

/** `xendroid-<game>-<TID>-<date>.zip`, safe for any document provider. */
fun portableBackupName(gameName: String, titleId: String, now: Long): String {
    val game = gameName.replace(Regex("[^\\p{L}\\p{N} _-]"), " ").replace(Regex("\\s+"), " ").trim().take(40).trim()
    val date = SimpleDateFormat("yyyy-MM-dd", Locale.ROOT).format(Date(now))
    return listOf("xendroid", game, titleId.uppercase(), date).filter { it.isNotEmpty() }.joinToString("-") + ".zip"
}
