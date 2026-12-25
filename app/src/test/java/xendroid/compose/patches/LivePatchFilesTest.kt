package xendroid.compose.patches

import java.io.ByteArrayInputStream
import java.io.File
import java.nio.file.Files
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import xendroid.compose.core.LivePatchStatus

/** What reaches the core from the files: the list on opening, and a file picked mid-game. */
class LivePatchFilesTest {
    private val dir: File = Files.createTempDirectory("live-patches").toFile()
    private val title = "4D5307E6"
    private val known = "$title - Halo 3.patch.toml"
    private val other = "$title - Halo 3 TU.patch.toml"

    private fun toml(name: String, on: Boolean = false, titleId: String = title) = """
        title_name = "Halo 3"
        title_id = "$titleId"
        hash = "1234"
        [[patch]]
            name = "$name"
            is_enabled = $on
            [[patch.be32]]
                address = 0x82000000
                value = 0x60000000
    """.trimIndent()

    private val bundled = mapOf(known to toml("a"), other to toml("b"), "415607E6 - Else.patch.toml" to toml("c"))
    private val store = PatchStore(object : PatchAssets {
        override fun list() = bundled.keys.toList()
        override fun read(fileName: String) = bundled.getValue(fileName)
    }, dir)

    @After fun clean() { dir.deleteRecursively() }

    private fun json(vararg files: String, titleId: String = title) =
        """{"titleId":"$titleId","multiplayerBlock":"","achievementsTainted":false,"patches":[""" +
            files.joinToString(",") { """{"id":"$it#0","fileName":"$it","name":"n"}""" } + "]}"

    private val handed = mutableListOf<Pair<String, String>>()

    @Test fun openingHandsTheCoreTheFilesItDoesNotKnow() {
        var listed = json(known)
        val catalog = openLivePatchCatalog({ listed }, store) { name, text ->
            handed += name to text
            listed = json(known, name)
            1
        }!!
        assertEquals(listOf(other to bundled.getValue(other)), handed)
        assertEquals(listOf(known, other), catalog.items.map { it.fileName })
    }

    @Test fun aCopyOnDiskIsHandedOverAsItIs() {
        File(dir, other).writeText(toml("b", on = true))
        openLivePatchCatalog({ json(known) }, store) { name, text -> handed += name to text; 1 }
        assertEquals(toml("b", on = true), handed.single().second)
    }

    @Test fun aRefusedFileLeavesTheFirstList() {
        var reads = 0
        val catalog = openLivePatchCatalog({ reads++; json(known) }, store) { _, _ -> LivePatchStatus.INVALID_INPUT.code }!!
        assertEquals(1, reads)
        assertEquals(listOf(known), catalog.items.map { it.fileName })
    }

    @Test fun nothingIsHandedOverWithoutAListOrATitle() {
        assertNull(openLivePatchCatalog({ null }, store) { name, text -> handed += name to text; 1 })
        assertNull(openLivePatchCatalog({ "{" }, store) { name, text -> handed += name to text; 1 })
        openLivePatchCatalog({ json(titleId = "") }, store) { name, text -> handed += name to text; 1 }
        assertTrue(handed.isEmpty())
    }

    private fun import(
        bytes: ByteArray?, name: String = "My 60fps.patch.toml", titleId: String = title,
        add: (String, String) -> Int = { file, text -> handed += file to text; 1 },
    ) = importPatchIntoGame(titleId, name, { bytes?.let { ByteArrayInputStream(it) } }, store, add)

    private val stored = "$title - mine - My 60fps.patch.toml"

    @Test fun aPickedFileIsKeptAllOffAndHandedToTheCore() {
        assertEquals(PatchImportOutcome.Added(stored), import(toml("mine", on = true).toByteArray()))
        assertEquals(stored, handed.single().first)
        assertEquals(toml("mine", on = false), handed.single().second)
        assertEquals(handed.single().second, File(dir, stored).readText())
    }

    @Test fun aFileTheCoreRefusesIsNotKept() {
        val outcome = import(toml("mine").toByteArray()) { _, _ -> LivePatchStatus.INVALID_INPUT.code }
        assertEquals(PatchImportOutcome.CoreRejected(LivePatchStatus.INVALID_INPUT), outcome)
        assertTrue(dir.listFiles().orEmpty().none { it.name == stored })
        val thrown = import(toml("mine").toByteArray()) { _, _ -> error("jni") }
        assertEquals(PatchImportOutcome.CoreRejected(LivePatchStatus.IO_ERROR), thrown)
        assertTrue(dir.listFiles().orEmpty().none { it.name == stored })
    }

    @Test fun aFileThatFailsTheChecksNeverReachesTheCore() {
        assertEquals(PatchImportOutcome.NotUtf8, import(byteArrayOf(0xC3.toByte(), 0x28)))
        assertEquals(PatchImportOutcome.Rejected(null), import(null))
        val big = import(ByteArray(MAX_PATCH_IMPORT_BYTES.toInt() + 1) { 'a'.code.toByte() })
        assertEquals(PatchImportOutcome.Rejected("File exceeds the 1 MB limit"), big)
        val foreign = import(toml("x", titleId = "415607E6").toByteArray()) as PatchImportOutcome.Rejected
        assertTrue(foreign.reason!!, foreign.reason!!.contains("415607E6"))
        assertTrue(import("title_name = 1".toByteArray()) is PatchImportOutcome.Rejected)
        assertEquals(PatchImportOutcome.CoreRejected(LivePatchStatus.NOT_READY), import(toml("x").toByteArray(), titleId = ""))
        assertTrue(handed.isEmpty())
        assertTrue(dir.listFiles().orEmpty().isEmpty())
    }
}
