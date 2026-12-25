package xendroid.compose.data

import xendroid.compose.core.ShaderCaches
import java.io.File
import java.nio.file.Files
import java.util.Locale

/** Result summary of an orphan artifact cleanup sweep. */
data class OrphanCleanupReport(
    val orphanedTitleIds: Set<String>,
    val removedMetadataEntries: Int,
    val removedIconFiles: Int,
    val removedShaderFiles: Int,
    val removedUtilityFiles: Int,
    val removedExtractedCovers: Int,
    val reclaimedBytes: Long,
) {
    val totalRemovedFiles: Int
        get() = removedIconFiles + removedShaderFiles + removedUtilityFiles + removedExtractedCovers

    val hasChanges: Boolean
        get() = removedMetadataEntries > 0 || totalRemovedFiles > 0 || reclaimedBytes > 0L

    operator fun plus(other: OrphanCleanupReport) = OrphanCleanupReport(
        orphanedTitleIds + other.orphanedTitleIds,
        removedMetadataEntries + other.removedMetadataEntries,
        removedIconFiles + other.removedIconFiles,
        removedShaderFiles + other.removedShaderFiles,
        removedUtilityFiles + other.removedUtilityFiles,
        removedExtractedCovers + other.removedExtractedCovers,
        reclaimedBytes + other.reclaimedBytes,
    )

    companion object {
        val EMPTY = OrphanCleanupReport(
            orphanedTitleIds = emptySet(),
            removedMetadataEntries = 0,
            removedIconFiles = 0,
            removedShaderFiles = 0,
            removedUtilityFiles = 0,
            removedExtractedCovers = 0,
            reclaimedBytes = 0L,
        )
    }
}

/**
 * Safely cleans reconstructible cache artifacts left behind by games that are no longer present
 * in any configured library folder (e.g., after removing a folder once the Undo window expires,
 * or on explicit user request in Settings -> Storage).
 *
 * Hard safety invariants:
 *  - NEVER touches `content/` (saves, profiles, DLCs, title updates, achievements).
 *  - NEVER touches user-chosen custom covers (`<TITLE_ID>.custom.png`).
 *  - NEVER follows or deletes symbolic links.
 *  - NEVER cleans any Title ID still present in any remaining folder (including temporarily
 *    unavailable/unmounted folders whose cached entries stay protected) or matching the
 *    currently running [activeTitleId].
 */
object OrphanArtifactCleaner {
    /** Slightly longer than `XdToastState`'s 5200 ms Undo action window so Undo always wins. */
    const val UNDO_GRACE_DELAY_MS: Long = 5_600L

    private val TITLE_ID_REGEX = Regex("[0-9A-F]{8}")
    private val SHADER_TITLE_REGEX = Regex("^([0-9A-F]{8})\\.")
    private val EXTRACTED_COVER_REGEX = Regex("^([0-9A-F]{8})\\.png$", RegexOption.IGNORE_CASE)

    /** Normalizes a candidate Title ID to 8 uppercase hex chars, excluding `00000000`. */
    fun normalizeTitleId(raw: String?): String? =
        raw?.trim()?.uppercase(Locale.ROOT)?.takeIf { TITLE_ID_REGEX.matches(it) && it != "00000000" }

    /**
     * Pure computation of orphaned Title IDs: every valid ID in [candidateTitleIds] that is
     * neither in [remainingTitleIds] nor equal to [activeTitleId].
     */
    fun computeOrphanedTitleIds(
        candidateTitleIds: Collection<String>,
        remainingTitleIds: Collection<String>,
        activeTitleId: String? = null,
    ): Set<String> {
        val protectedIds = HashSet<String>(remainingTitleIds.size + 1)
        remainingTitleIds.mapNotNullTo(protectedIds, ::normalizeTitleId)
        normalizeTitleId(activeTitleId)?.let(protectedIds::add)
        val out = LinkedHashSet<String>()
        for (raw in candidateTitleIds) {
            val id = normalizeTitleId(raw) ?: continue
            if (id !in protectedIds) out.add(id)
        }
        return out
    }

    /**
     * Sweeps orphaned metadata entries, unreferenced icon cache files, shader/pipeline caches,
     * per-title utility drive caches, and extracted `<TITLE_ID>.png` covers.
     *
     * When [removedRoots] is non-empty (post-Undo folder removal), only Title IDs belonging to
     * entries under [removedRoots] (plus [explicitCandidateTitleIds]) are considered for shader /
     * utility / extracted-cover eviction. When [removedRoots] is empty (manual full sweep from
     * Settings), all Title IDs discovered on disk under [shaderCacheRoot] and [coversDir] outside
     * the live library are candidates.
     */
    fun cleanOrphans(
        remainingRoots: List<String>,
        remainingLibraryTitleIds: Collection<String>,
        cacheDir: File,
        shaderCacheRoot: File,
        coversDir: File? = null,
        activeTitleId: String? = null,
        removedRoots: List<String> = emptyList(),
        explicitCandidateTitleIds: Collection<String> = emptyList(),
    ): OrphanCleanupReport {
        val activeNormalized = normalizeTitleId(activeTitleId)
        val remainingPrefixes = remainingRoots.map(::normalizeRootPrefix).filter { it.isNotEmpty() }
        val removedPrefixes = removedRoots.map(::normalizeRootPrefix).filter { it.isNotEmpty() }

        // 1. Prune stale entries from GameMetadataCache while preserving everything under remainingRoots
        //    (including temporarily unmounted roots) and any entry matching the active running title.
        val metadataCache = GameMetadataCache(cacheDir)
        metadataCache.load()
        val snapshot = metadataCache.peek()
        val liveKeys = HashSet<String>()
        val liveIcons = HashSet<String>()
        val protectedTitleIds = HashSet<String>()
        remainingLibraryTitleIds.mapNotNullTo(protectedTitleIds, ::normalizeTitleId)
        activeNormalized?.let(protectedTitleIds::add)

        val staleMetadataTitles = LinkedHashSet<String>()
        val removedRootTitles = LinkedHashSet<String>()
        var removedMetadataEntries = 0

        for ((path, entry) in snapshot) {
            val normPath = normalizePath(path)
            val entryTitle = normalizeTitleId(entry.titleId)
            val underRemaining = remainingPrefixes.any { normPath.startsWith(it) }
            val isActiveTitle = activeNormalized != null && entryTitle == activeNormalized
            if (underRemaining || isActiveTitle) {
                liveKeys.add(path)
                entry.iconCacheName?.let(liveIcons::add)
                entryTitle?.let(protectedTitleIds::add)
            } else {
                removedMetadataEntries++
                if (entryTitle != null) {
                    staleMetadataTitles.add(entryTitle)
                    if (removedPrefixes.any { normPath.startsWith(it) }) {
                        removedRootTitles.add(entryTitle)
                    }
                }
            }
        }
        if (removedMetadataEntries > 0) {
            metadataCache.retainOnly(liveKeys)
            metadataCache.save()
        }

        // Cold-cache / unscanned-library safeguard: never wipe icons, shaders, utility caches, or
        // extracted covers on disk when game folders are configured yet zero protected Title IDs
        // were resolved and this is not a targeted folder-removal sweep.
        if (removedPrefixes.isEmpty() && remainingPrefixes.isNotEmpty() && protectedTitleIds.isEmpty()) {
            return OrphanCleanupReport.EMPTY.copy(removedMetadataEntries = removedMetadataEntries)
        }

        // 2. Clean unreferenced PNG blobs from IconCache (`<cacheDir>/game_icons/`).
        var removedIconFiles = 0
        var reclaimedBytes = 0L
        val iconsDir = File(cacheDir, "game_icons")
        if (iconsDir.isDirectory && !Files.isSymbolicLink(iconsDir.toPath()) && !isInsideContentDir(iconsDir)) {
            for (file in iconsDir.listFiles().orEmpty()) {
                if (Files.isSymbolicLink(file.toPath()) || !file.isFile) continue
                if (!file.name.endsWith(".png", ignoreCase = true)) continue
                if (file.name in liveIcons) continue
                val size = file.length()
                if (file.delete()) {
                    removedIconFiles++
                    reclaimedBytes += size
                }
            }
        }

        // 3. Determine orphaned Title IDs.
        val candidateTitles = LinkedHashSet<String>()
        explicitCandidateTitleIds.mapNotNullTo(candidateTitles, ::normalizeTitleId)
        if (removedPrefixes.isNotEmpty()) {
            candidateTitles.addAll(removedRootTitles)
        } else {
            candidateTitles.addAll(staleMetadataTitles)
            candidateTitles.addAll(discoverCachedTitleIds(shaderCacheRoot, coversDir))
        }
        val orphanedTitleIds = computeOrphanedTitleIds(candidateTitles, protectedTitleIds, activeNormalized)

        // 4. Clean shaders/pipelines + per-title utility drive caches for orphaned Title IDs.
        var removedShaderFiles = 0
        var removedUtilityFiles = 0
        if (!isInsideContentDir(shaderCacheRoot)) {
            for (tid in orphanedTitleIds) {
                val clearedShaders = ShaderCaches.clear(shaderCacheRoot, tid)
                removedShaderFiles += clearedShaders.files
                reclaimedBytes += clearedShaders.bytes

                val utilityCleared = clearUtilityDriveForTitle(shaderCacheRoot, tid)
                removedUtilityFiles += utilityCleared.first
                reclaimedBytes += utilityCleared.second
            }
        }

        // 5. Clean extracted covers (`<TITLE_ID>.png`) ONLY — never touch `<TITLE_ID>.custom.png`!
        var removedExtractedCovers = 0
        if (coversDir != null && coversDir.isDirectory && !Files.isSymbolicLink(coversDir.toPath()) && !isInsideContentDir(coversDir)) {
            for (tid in orphanedTitleIds) {
                val extracted = File(coversDir, "$tid.png")
                if (!extracted.isFile || Files.isSymbolicLink(extracted.toPath())) continue
                val size = extracted.length()
                if (extracted.delete()) {
                    removedExtractedCovers++
                    reclaimedBytes += size
                }
            }
        }

        return OrphanCleanupReport(
            orphanedTitleIds = orphanedTitleIds,
            removedMetadataEntries = removedMetadataEntries,
            removedIconFiles = removedIconFiles,
            removedShaderFiles = removedShaderFiles,
            removedUtilityFiles = removedUtilityFiles,
            removedExtractedCovers = removedExtractedCovers,
            reclaimedBytes = reclaimedBytes,
        )
    }

    /** Discovers all 8-hex Title IDs present under [shaderCacheRoot] and extracted covers in [coversDir]. */
    internal fun discoverCachedTitleIds(shaderCacheRoot: File, coversDir: File? = null): Set<String> {
        val found = LinkedHashSet<String>()
        if (shaderCacheRoot.isDirectory && !Files.isSymbolicLink(shaderCacheRoot.toPath())) {
            val shaders = File(shaderCacheRoot, "shaders")
            for (folder in listOf("shareable", "local")) {
                for (file in File(shaders, folder).listFiles().orEmpty()) {
                    if (Files.isSymbolicLink(file.toPath()) || !file.isFile) continue
                    val id = SHADER_TITLE_REGEX.find(file.name.uppercase(Locale.ROOT))?.groupValues?.get(1)
                    normalizeTitleId(id)?.let(found::add)
                }
            }
            for (entry in shaderCacheRoot.listFiles().orEmpty()) {
                if (Files.isSymbolicLink(entry.toPath()) || !entry.isDirectory) continue
                normalizeTitleId(entry.name)?.let(found::add)
            }
            for (header in File(shaderCacheRoot, "Headers").listFiles().orEmpty()) {
                if (Files.isSymbolicLink(header.toPath()) || !header.isFile) continue
                if (!header.name.endsWith(".header", ignoreCase = true)) continue
                normalizeTitleId(header.name.substringBeforeLast('.'))?.let(found::add)
            }
        }
        if (coversDir != null && coversDir.isDirectory && !Files.isSymbolicLink(coversDir.toPath())) {
            for (file in coversDir.listFiles().orEmpty()) {
                if (Files.isSymbolicLink(file.toPath()) || !file.isFile) continue
                // Strictly match `<8-HEX>.png` (never `<8-HEX>.custom.png`).
                val id = EXTRACTED_COVER_REGEX.matchEntire(file.name)?.groupValues?.get(1)
                normalizeTitleId(id)?.let(found::add)
            }
        }
        return found
    }

    private fun clearUtilityDriveForTitle(shaderCacheRoot: File, titleId: String): Pair<Int, Long> {
        var filesRemoved = 0
        var bytesFreed = 0L

        val titleDir = File(shaderCacheRoot, titleId)
        if (titleDir.isDirectory && !Files.isSymbolicLink(titleDir.toPath())) {
            val (n, b) = deleteRegularTree(titleDir)
            filesRemoved += n
            bytesFreed += b
        }

        val headerFile = File(File(shaderCacheRoot, "Headers"), "$titleId.header")
        if (headerFile.isFile && !Files.isSymbolicLink(headerFile.toPath())) {
            val size = headerFile.length()
            if (headerFile.delete()) {
                filesRemoved++
                bytesFreed += size
            }
        }
        return filesRemoved to bytesFreed
    }

    private fun deleteRegularTree(root: File): Pair<Int, Long> {
        if (Files.isSymbolicLink(root.toPath()) || !root.isDirectory) return 0 to 0L
        var removed = 0
        var bytes = 0L
        for (child in root.listFiles().orEmpty()) {
            if (Files.isSymbolicLink(child.toPath())) continue
            if (child.isDirectory) {
                val (n, b) = deleteRegularTree(child)
                removed += n
                bytes += b
            } else if (child.isFile) {
                val size = child.length()
                if (child.delete()) {
                    removed++
                    bytes += size
                }
            }
        }
        if (root.listFiles().orEmpty().isEmpty()) {
            root.delete()
        }
        return removed to bytes
    }

    /** Defensive guard: refuses to clean any path pointing to or inside a `content` directory. */
    private fun isInsideContentDir(dir: File): Boolean {
        var cur: File? = dir.absoluteFile
        while (cur != null) {
            if (cur.name.equals("content", ignoreCase = true)) return true
            cur = cur.parentFile
        }
        return false
    }

    private fun normalizePath(path: String): String =
        path.replace('\\', '/')

    private fun normalizeRootPrefix(root: String): String {
        val clean = normalizePath(root).trim().trimEnd('/')
        return if (clean.isEmpty()) "" else "$clean/"
    }
}
