package xendroid.compose.data

import java.io.File
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import xendroid.compose.archive.ContentBusyException

class OrphanCleanupQueueTest {
    @get:Rule val temp = TemporaryFolder()

    private val queue = OrphanCleanupQueue(graceMs = 5_000, retryMs = 30_000)
    private val swept = mutableListOf<Pair<List<String>, Set<String>>>()

    private fun run(now: Long, folders: List<String>, scanned: List<String>? = folders) = runBlocking {
        queue.runDue(now, folders, scanned) { roots, titles ->
            swept += roots to titles
            OrphanCleanupReport.EMPTY.copy(removedShaderFiles = roots.size)
        }
    }

    @Test fun nothingIsSweptBeforeTheUndoWindowCloses() {
        queue.add("/a", setOf("4D5307E6"), nowMs = 0)
        assertNull(run(4_999, emptyList()))
        assertEquals(5_000L, queue.nextDueAt())
        assertNotNull(run(5_000, emptyList()))
        assertTrue(queue.isEmpty)
    }

    @Test fun undoCancelsTheCleanup() {
        queue.add("/a", setOf("4D5307E6"), nowMs = 0)
        queue.restored(listOf("/a/", "/b"))
        assertNull(queue.nextDueAt())
        assertNull(run(60_000, listOf("/a", "/b")))
        assertTrue(swept.isEmpty())
    }

    @Test fun twoRemovalsInARowSweepBoth() {
        queue.add("/a", setOf("4D5307E6"), nowMs = 0)
        queue.add("/b", setOf("545408A7"), nowMs = 1_000)
        run(5_000, emptyList())
        run(6_000, emptyList())
        assertEquals(listOf("/a", "/b"), swept.flatMap { it.first })
        assertEquals(setOf("4D5307E6", "545408A7"), swept.flatMap { it.second }.toSet())
    }

    @Test fun everythingDueIsSweptInOnePass() {
        queue.add("/a", setOf("4D5307E6"), nowMs = 0)
        queue.add("/b", setOf("545408A7"), nowMs = 1_000)
        run(9_000, emptyList())
        assertEquals(listOf(listOf("/a", "/b") to setOf("4D5307E6", "545408A7")), swept)
    }

    @Test fun undoingTheSecondRemovalKeepsTheFirstPending() {
        queue.add("/a", emptySet(), nowMs = 0)
        queue.add("/b", emptySet(), nowMs = 1_000)
        queue.restored(listOf("/b"))
        run(9_000, listOf("/b"))
        assertEquals(listOf("/a"), swept.single().first)
    }

    @Test fun aFolderBackInTheListIsNeverSwept() {
        queue.add("/a", setOf("4D5307E6"), nowMs = 0)
        // Came back without anyone telling the queue (added again from another screen).
        assertNull(run(9_000, listOf("/a")))
        assertTrue(swept.isEmpty())
        assertTrue(queue.isEmpty)
    }

    @Test fun waitsForAScanOfTheCurrentFolders() {
        queue.add("/old", setOf("4D5307E6"), nowMs = 0)
        assertNull(run(5_000, listOf("/new"), scanned = listOf("/old")))
        assertNull(run(35_000, listOf("/new"), scanned = null))
        assertTrue(swept.isEmpty())
        assertNotNull(run(65_000, listOf("/new")))
        assertEquals(listOf("/old"), swept.single().first)
    }

    @Test fun aRunningGamePostponesWithoutDroppingAnything() {
        queue.add("/a", setOf("4D5307E6"), nowMs = 0)
        val busy = runBlocking { queue.runDue(5_000, emptyList(), emptyList()) { _, _ -> throw ContentBusyException() } }
        assertNull(busy)
        assertEquals(35_000L, queue.nextDueAt())
        assertFalse(queue.undoWindowOpen(6_000))
        assertNotNull(run(35_000, emptyList()))
        assertEquals(setOf("4D5307E6"), swept.single().second)
    }

    @Test fun removingAgainWhileASweepRunsIsNotLost() {
        queue.add("/a", emptySet(), nowMs = 0)
        runBlocking {
            queue.runDue(5_000, emptyList(), emptyList()) { _, _ ->
                queue.add("/a", setOf("545408A7"), nowMs = 5_100)
                OrphanCleanupReport.EMPTY
            }
        }
        assertEquals(10_100L, queue.nextDueAt())
    }

    @Test fun theQueueDrivesARealSweepOfBothFolders() {
        val cache = temp.newFolder("cache")
        val shaders = temp.newFolder("storage", "cache", "shaders", "shareable")
        val shaderRoot = shaders.parentFile!!.parentFile!!
        val a = File(shaders, "4D5307E6.xsh").apply { writeText("a") }
        val b = File(shaders, "545408A7.xsh").apply { writeText("b") }
        queue.add("/a", setOf("4D5307E6"), nowMs = 0)
        queue.add("/b", setOf("545408A7"), nowMs = 1)
        val report = runBlocking {
            queue.runDue(10_000, emptyList(), emptyList()) { roots, titles ->
                OrphanArtifactCleaner.cleanOrphans(emptyList(), emptyList(), cache, shaderRoot,
                    removedRoots = roots, explicitCandidateTitleIds = titles)
            }
        }
        assertEquals(2, report!!.removedShaderFiles)
        assertFalse(a.exists())
        assertFalse(b.exists())
    }

    @Test fun reportsAddUp() {
        val one = OrphanCleanupReport(setOf("4D5307E6"), 1, 2, 3, 4, 5, 6)
        val two = OrphanCleanupReport(setOf("545408A7"), 1, 1, 1, 1, 1, 1)
        assertEquals(OrphanCleanupReport(setOf("4D5307E6", "545408A7"), 2, 3, 4, 5, 6, 7), one + two)
    }
}
