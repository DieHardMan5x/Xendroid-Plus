package xendroid.compose.driver

import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import xendroid.compose.archive.ArchiveFiles

/** The contract with the core: `<library>.direct_ok` holds `v1 <size> <mtime s> <kernel>\n`. */
class DirectDriverApprovalTest {
    @get:Rule val folder = TemporaryFolder()

    private val kernel = "6.1.57-android14-11-g1234 SMP"

    private fun library(dir: File = folder.newFolder()): File = File(dir, "libvulkan_panvk.so").apply {
        writeText("0123456789")
        assertTrue(setLastModified(1_700_000_123_987L))
    }

    @Test fun theLineIsTheOneTheCoreExpects() {
        val library = library()
        assertTrue(DirectDriverApproval.approve(library, kernel))
        val file = File(library.path + ".direct_ok")
        assertEquals("v1 10 1700000123 $kernel\n", file.readText(Charsets.US_ASCII))
        assertTrue(DirectDriverApproval.isApproved(library, kernel))
        // Renamed into place: nothing else is left beside the library.
        assertEquals(listOf(library.name, file.name), library.parentFile!!.list()!!.sorted())
    }

    @Test fun anyDifferentFieldOrDamagedFileIsNoPass() {
        val library = library()
        val file = DirectDriverApproval.fileFor(library)
        assertFalse("absent", DirectDriverApproval.isApproved(library, kernel))
        val good = "v1 10 1700000123 $kernel\n"
        for (bad in listOf(
            "v2 10 1700000123 $kernel\n",
            "v1 11 1700000123 $kernel\n",
            "v1 10 1700000124 $kernel\n",
            "v1 10 1700000123 6.6.0\n",
            good.dropLast(1),
            good + "more\n",
            "",
            "x".repeat(10_000),
        )) {
            file.writeText(bad)
            assertFalse(bad.take(60), DirectDriverApproval.isApproved(library, kernel))
        }
        file.writeText(good)
        assertTrue(DirectDriverApproval.isApproved(library, kernel))
        assertTrue(file.delete() && file.mkdir())
        assertFalse("unreadable", DirectDriverApproval.isApproved(library, kernel))
    }

    @Test fun aChangedLibraryOrKernelLosesThePass() {
        val library = library()
        assertTrue(DirectDriverApproval.approve(library, kernel))
        assertFalse(DirectDriverApproval.isApproved(library, "6.6.0"))
        assertTrue(library.setLastModified(1_700_000_200_000L))
        assertFalse(DirectDriverApproval.isApproved(library, kernel))
        assertTrue(library.setLastModified(1_700_000_123_000L))
        assertTrue(DirectDriverApproval.isApproved(library, kernel))
        library.delete()
        assertFalse(DirectDriverApproval.isApproved(library, kernel))
    }

    @Test fun nothingIsWrittenWithoutTheLibraryOrTheKernel() {
        val library = library()
        assertNull(DirectDriverApproval.lineFor(library, null))
        assertFalse(DirectDriverApproval.approve(library, ""))
        assertFalse(DirectDriverApproval.approve(File(folder.newFolder(), "gone.so"), kernel))
        assertFalse(DirectDriverApproval.fileFor(library).exists())
    }

    @Test fun revokingTellsWhetherThePassIsGone() {
        val library = library()
        assertTrue("nothing to remove", DirectDriverApproval.revoke(library))
        assertTrue(DirectDriverApproval.approve(library, kernel))
        assertTrue(DirectDriverApproval.revoke(library))
        assertFalse(DirectDriverApproval.isApproved(library, kernel))
        File(DirectDriverApproval.fileFor(library), "x").apply { parentFile!!.mkdirs(); writeText("x") }
        assertFalse(DirectDriverApproval.revoke(library))
    }

    @Test fun thePassIsNotTakenForADriverAndGoesWithItsPackage() {
        val root = folder.newFolder()
        val dir = File(root, "panvk").apply { mkdirs() }
        // No metadata: the one library of the folder is found by its extension.
        val library = library(dir)
        assertTrue(DirectDriverApproval.approve(library, kernel))
        assertEquals(library.canonicalFile, InstalledDrivers.list(root).single().library.canonicalFile)
        ArchiveFiles.deleteTree(dir)
        assertFalse(DirectDriverApproval.fileFor(library).exists())
    }
}
