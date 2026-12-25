package xendroid.compose

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import xendroid.compose.data.GameFormat
import xendroid.compose.data.GameMetadataCache
import xendroid.compose.data.IconCache
import xendroid.compose.data.OrphanArtifactCleaner
import java.io.File

class OrphanArtifactCleanerTest {
    @get:Rule
    val temp = TemporaryFolder()

    private fun seedShaderAndUtility(cacheRoot: File, titleId: String) {
        val shareable = File(cacheRoot, "shaders/shareable").apply { mkdirs() }
        val local = File(cacheRoot, "shaders/local").apply { mkdirs() }
        val utility = File(cacheRoot, titleId).apply { mkdirs() }
        val headers = File(cacheRoot, "Headers").apply { mkdirs() }

        File(shareable, "$titleId.xsh").writeBytes(ByteArray(1024))
        File(local, "$titleId.vk.bin").writeBytes(ByteArray(2048))
        File(utility, "scratch.bin").writeBytes(ByteArray(512))
        File(headers, "$titleId.header").writeBytes(ByteArray(128))
    }

    @Test
    fun computeOrphanedTitleIdsProtectsRemainingActiveAndZeroId() {
        val orphaned = OrphanArtifactCleaner.computeOrphanedTitleIds(
            candidateTitleIds = listOf("4D5307E6", "545408A7", "454108E6", "00000000", "invalid"),
            remainingTitleIds = listOf("4d5307e6"),
            activeTitleId = "545408a7",
        )
        assertEquals(setOf("454108E6"), orphaned)
    }

    @Test
    fun folderRemovalCleansOnlyOrphansPreservesSharedActiveCustomCoversAndContentSaves() {
        val cacheDir = File(temp.root, "app_cache").apply { mkdirs() }
        val shaderRoot = File(temp.root, "storage/cache").apply { mkdirs() }
        val coversDir = File(temp.root, "files/covers").apply { mkdirs() }
        val contentSaves = File(temp.root, "storage/content/E000000012345678/454108E6/00000001/save.dat").apply {
            parentFile?.mkdirs()
            writeBytes(ByteArray(4096) { 7 })
        }

        val folderKeep = "/sdcard/GamesA"
        val folderRemoved = "/sdcard/GamesB"
        val sig = GameMetadataCache.Signature(sizeBytes = 1000L, lastModified = 1700000000L)

        val icons = IconCache(cacheDir)
        val iconKeep = icons.write("$folderKeep/halo.iso", ByteArray(256) { 1 })
        val iconShared = icons.write("$folderKeep/shared.iso", ByteArray(256) { 2 })
        val iconRemovedOnly = icons.write("$folderRemoved/orphan.iso", ByteArray(300) { 3 })
        val iconActive = icons.write("$folderRemoved/active.iso", ByteArray(300) { 4 })

        val meta = GameMetadataCache(cacheDir)
        meta.put("$folderKeep/halo.iso", "Halo 3", iconKeep, sig, titleId = "4D5307E6", format = GameFormat.ISO)
        meta.put("$folderKeep/shared.iso", "Shared Game", iconShared, sig, titleId = "545408A7", format = GameFormat.ISO)
        meta.put("$folderRemoved/shared_copy.iso", "Shared Game Copy", iconShared, sig, titleId = "545408A7", format = GameFormat.ISO)
        meta.put("$folderRemoved/orphan.iso", "Orphan Game", iconRemovedOnly, sig, titleId = "454108E6", format = GameFormat.ISO)
        meta.put("$folderRemoved/active.iso", "Running Game", iconActive, sig, titleId = "555308C2", format = GameFormat.ISO)
        meta.save()

        seedShaderAndUtility(shaderRoot, "4D5307E6")
        seedShaderAndUtility(shaderRoot, "545408A7")
        seedShaderAndUtility(shaderRoot, "454108E6")
        seedShaderAndUtility(shaderRoot, "555308C2")

        // Extracted cover + user custom cover for the orphaned title.
        val orphanExtractedCover = File(coversDir, "454108E6.png").apply { writeBytes(ByteArray(400)) }
        val orphanCustomCover = File(coversDir, "454108E6.custom.png").apply { writeBytes(ByteArray(900)) }
        val sharedExtractedCover = File(coversDir, "545408A7.png").apply { writeBytes(ByteArray(400)) }

        val report = OrphanArtifactCleaner.cleanOrphans(
            remainingRoots = listOf(folderKeep),
            remainingLibraryTitleIds = setOf("4D5307E6", "545408A7"),
            cacheDir = cacheDir,
            shaderCacheRoot = shaderRoot,
            coversDir = coversDir,
            activeTitleId = "555308C2",
            removedRoots = listOf(folderRemoved),
        )

        // Only 454108E6 is orphaned (545408A7 exists in folderKeep, 555308C2 is actively running).
        assertEquals(setOf("454108E6"), report.orphanedTitleIds)
        assertEquals(2, report.removedMetadataEntries) // shared_copy.iso + orphan.iso
        assertEquals(1, report.removedIconFiles) // iconRemovedOnly only
        assertEquals(2, report.removedShaderFiles) // .xsh + .vk.bin
        assertEquals(2, report.removedUtilityFiles) // scratch.bin + .header
        assertEquals(1, report.removedExtractedCovers) // 454108E6.png
        assertTrue(report.reclaimedBytes >= 1024 + 2048 + 512 + 128 + 300 + 400)

        // Orphaned caches removed:
        assertFalse(File(shaderRoot, "shaders/shareable/454108E6.xsh").exists())
        assertFalse(File(shaderRoot, "shaders/local/454108E6.vk.bin").exists())
        assertFalse(File(shaderRoot, "454108E6").exists())
        assertFalse(File(shaderRoot, "Headers/454108E6.header").exists())
        assertFalse(orphanExtractedCover.exists())
        assertFalse(icons.fileFor(iconRemovedOnly).exists())

        // Shared, kept, active, custom cover, and saves 100% preserved:
        assertTrue(File(shaderRoot, "shaders/shareable/4D5307E6.xsh").exists())
        assertTrue(File(shaderRoot, "shaders/shareable/545408A7.xsh").exists())
        assertTrue(File(shaderRoot, "shaders/shareable/555308C2.xsh").exists())
        assertTrue(sharedExtractedCover.exists())
        assertTrue(orphanCustomCover.exists())
        assertTrue(icons.fileFor(iconKeep).exists())
        assertTrue(icons.fileFor(iconShared).exists())
        assertTrue(icons.fileFor(iconActive).exists())
        assertTrue(contentSaves.isFile)
        assertEquals(4096L, contentSaves.length())
    }

    @Test
    fun manualFullSweepDiscoversDiskOrphansAndNeverTouchesContentDir() {
        val cacheDir = File(temp.root, "app_cache2").apply { mkdirs() }
        val shaderRoot = File(temp.root, "storage2/cache").apply { mkdirs() }
        val fakeContentRoot = File(temp.root, "storage2/content").apply { mkdirs() }
        val saveInsideContent = File(fakeContentRoot, "shaders/shareable/415607E6.xsh").apply {
            parentFile?.mkdirs()
            writeBytes(ByteArray(512))
        }

        seedShaderAndUtility(shaderRoot, "415607E6")
        seedShaderAndUtility(shaderRoot, "4D5307E6")

        val report = OrphanArtifactCleaner.cleanOrphans(
            remainingRoots = listOf("/sdcard/Games"),
            remainingLibraryTitleIds = setOf("4D5307E6"),
            cacheDir = cacheDir,
            shaderCacheRoot = shaderRoot,
            coversDir = null,
            activeTitleId = null,
        )
        assertEquals(setOf("415607E6"), report.orphanedTitleIds)
        assertFalse(File(shaderRoot, "shaders/shareable/415607E6.xsh").exists())
        assertTrue(File(shaderRoot, "shaders/shareable/4D5307E6.xsh").exists())

        // Defensive guard: even if someone passed a content/ path as shaderCacheRoot, nothing inside content/ is deleted.
        OrphanArtifactCleaner.cleanOrphans(
            remainingRoots = emptyList(),
            remainingLibraryTitleIds = emptySet(),
            cacheDir = cacheDir,
            shaderCacheRoot = fakeContentRoot,
            explicitCandidateTitleIds = setOf("415607E6"),
        )
        assertTrue(saveInsideContent.isFile)
    }

    @Test
    fun coldMetadataCacheWithConfiguredFoldersSkipsDiskSweep() {
        val cacheDir = File(temp.root, "app_cache_cold").apply { mkdirs() }
        val shaderRoot = File(temp.root, "storage_cold/cache").apply { mkdirs() }
        val coversDir = File(temp.root, "files_cold/covers").apply { mkdirs() }

        seedShaderAndUtility(shaderRoot, "4D5307E6")
        val extractedCover = File(coversDir, "4D5307E6.png").apply { writeBytes(ByteArray(400)) }
        val customCover = File(coversDir, "4D5307E6.custom.png").apply { writeBytes(ByteArray(900)) }
        val cachedIcon = IconCache(cacheDir).write("/sdcard/Games/halo3.iso", ByteArray(256) { 5 })

        val report = OrphanArtifactCleaner.cleanOrphans(
            remainingRoots = listOf("/sdcard/Games"),
            remainingLibraryTitleIds = emptySet(),
            cacheDir = cacheDir,
            shaderCacheRoot = shaderRoot,
            coversDir = coversDir,
            activeTitleId = null,
            removedRoots = emptyList(),
        )

        assertFalse(report.hasChanges)
        assertTrue(report.orphanedTitleIds.isEmpty())
        assertTrue(File(shaderRoot, "shaders/shareable/4D5307E6.xsh").isFile)
        assertTrue(File(shaderRoot, "shaders/local/4D5307E6.vk.bin").isFile)
        assertTrue(File(shaderRoot, "4D5307E6/scratch.bin").isFile)
        assertTrue(File(shaderRoot, "Headers/4D5307E6.header").isFile)
        assertTrue(extractedCover.isFile)
        assertTrue(customCover.isFile)
        assertTrue(IconCache(cacheDir).fileFor(cachedIcon).isFile)
    }
}
