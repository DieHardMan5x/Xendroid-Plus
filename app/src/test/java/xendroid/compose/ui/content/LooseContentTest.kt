package xendroid.compose.ui.content

import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import xendroid.compose.ui.content.LooseContent.Candidate

class LooseContentTest {
    /** The core's own source, so a change there fails here and not on a phone. */
    private fun core(name: String): String {
        val path = "emulator-core/src/main/cpp/xenia/src/xenia/kernel/xam/$name"
        return listOf(File("../$path"), File(path)).first { it.isFile }.readText()
    }

    private val tid = "4D5309C9"
    private val dlc = LooseContent.DLC_TYPE
    private val tu = LooseContent.UPDATE_TYPE
    private val root = "/storage/emulated/0/Download/Xbox 360"

    private fun pkg(path: String, type: Int = dlc, installed: Boolean = false, title: String? = tid) =
        Candidate(path, title, type, installed)

    private fun states(vararg p: Candidate, list: String? = root, updates: Boolean = true, installed: List<String> = emptyList()) =
        LooseContent.states(p.toList(), { list }, { updates }, { installed })

    @Test fun theListGoesThereAndBack() {
        val one = LooseContent.with("", "$root/", true)
        assertEquals(root, one)
        val two = LooseContent.with(one, "/storage/1A2B-3C4D/Atualizações", true)
        assertEquals("$root;/storage/1A2B-3C4D/Atualizações", two)
        assertEquals(listOf(root, "/storage/1A2B-3C4D/Atualizações"), LooseContent.parse(two))
        assertTrue(LooseContent.contains(two, "/storage/1A2B-3C4D/Atualizações/"))
        assertEquals("/storage/1A2B-3C4D/Atualizações", LooseContent.with(two, root, false))
        assertEquals("", LooseContent.with(one, root, false))
        assertEquals(emptyList<String>(), LooseContent.parse(null))
        assertEquals(listOf("/a", "/b"), LooseContent.parse(";/a;;/b;"))
    }

    @Test fun aFolderIsNeverListedTwiceWithOrWithoutTheSlash() {
        assertEquals("$root/", LooseContent.with("$root/", root, true))
        assertEquals(root, LooseContent.with(root, "$root/", true))
        assertEquals("", LooseContent.with("$root/;$root", root, false))
    }

    @Test fun whatWasTypedByHandStays() {
        val typed = "/sdcard/meus DLC/; relative ;/x"
        val on = LooseContent.with(typed, root, true)
        assertEquals("$typed;$root", on)
        assertEquals(typed, LooseContent.with(on, root, false))
        assertEquals(typed, LooseContent.with(typed, "/not/there", false))
    }

    @Test fun aPathWithASemicolonIsRefused() {
        assertFalse(LooseContent.canStore("/storage/emulated/0/a;b"))
        assertFalse(LooseContent.canStore(""))
        assertTrue(LooseContent.canStore("/storage/emulated/0/Açaí com espaço"))
        assertEquals(root, LooseContent.with(root, "/storage/emulated/0/a;b", true))
    }

    @Test fun theDepthIsTheCores() {
        val depth = Regex("""scan\(xe::to_path\(dir_str\), (\d+)\);""").find(core("content_manager.cc"))!!.groupValues[1].toInt()
        assertEquals(depth, LooseContent.CORE_DEPTH)
        val deepest = root + "/a".repeat(depth) + "/PACK"
        assertEquals(depth, LooseContent.levelsBelow("$root/", deepest))
        assertEquals(DirectState.IN_USE, LooseContent.reach(root, deepest))
        assertEquals(DirectState.TOO_DEEP, LooseContent.reach(root, root + "/a".repeat(depth + 1) + "/PACK"))
        // A folder of the list closer to the file brings it in reach.
        assertEquals(DirectState.IN_USE, LooseContent.reach("$root;$root/a", root + "/a".repeat(depth + 1) + "/PACK"))
    }

    @Test fun onlyAFileUnderAListedFolderIsReached() {
        assertNull(LooseContent.reach(root, "${root}2/PACK"))
        assertNull(LooseContent.reach("", "$root/PACK"))
        assertNull(LooseContent.reach(null, "$root/PACK"))
        assertNull(LooseContent.levelsBelow(root, root))
        assertEquals(0, LooseContent.levelsBelow("/", "/PACK"))
    }

    @Test fun theNamesTheCoreSkipsAreSaidSo() {
        val cc = core("content_manager.cc")
        val refused = Regex("""kInvalidCharacters = "((?:\\.|[^"\\])*)";""").find(cc)!!.groupValues[1]
            .replace("\\\"", "\"").replace("\\\\", "\\")
        for (c in refused) assertFalse("$c", LooseContent.coreTakesName("a${c}b"))
        val bytes = Regex("""char file_name_raw\[(\d+)\];""").find(core("content_manager.h"))!!.groupValues[1].toInt()
        assertEquals(bytes, LooseContent.CORE_NAME_BYTES)
        assertTrue(LooseContent.coreTakesName("x".repeat(bytes)))
        assertFalse(LooseContent.coreTakesName("x".repeat(bytes + 1)))
        assertTrue(LooseContent.coreTakesName("Map Pack 1.bin"))
        for (name in listOf("", ".", "..", " lead", "trail ", "Pacote Mítico", "a\\b", "a\tb", ".xd-install-x"))
            assertFalse(name, LooseContent.coreTakesName(name))
        assertEquals(DirectState.BAD_NAME, LooseContent.reach(root, "$root/Pacote Mítico"))
    }

    @Test fun theTypesAreTheOnesTheCoreTakesFromThere() {
        val h = core("content_manager.h")
        val body = h.substringAfter("IsLooseContentType(const XContentType type) {").substringBefore('}')
        assertEquals(setOf("kInstaller", "kMarketplaceContent"), Regex("XContentType::(k\\w+)").findAll(body).map { it.groupValues[1] }.toSet())
        assertEquals(0x00000002, LooseContent.DLC_TYPE)
        assertEquals(0x000B0000, LooseContent.UPDATE_TYPE)
        val save = pkg("$root/save", type = 0x00000001)
        assertEquals(emptyMap<String, DirectState>(), states(save, pkg("$root/untitled", title = null)))
    }

    @Test fun theInstalledCopyWins() {
        val p = pkg("$root/PACK", installed = true)
        assertEquals(DirectState.INSTALLED_WINS, states(p)[p.path])
        val free = pkg("$root/OTHER")
        assertEquals(DirectState.IN_USE, states(free)[free.path])
    }

    @Test fun aRemovedFolderSaysNothingOfItsPackages() {
        val p = pkg("$root/PACK")
        val list = LooseContent.with(root, root, false)
        assertEquals(emptyMap<String, DirectState>(), states(p, list = list))
    }

    @Test fun twoFilesWithOneNameAreOnePackageToTheCore() {
        val a = pkg("$root/PACK")
        val b = pkg("$root/old/pack")
        val got = states(a, b)
        assertEquals(DirectState.SAME_NAME, got[a.path])
        assertEquals(DirectState.SAME_NAME, got[b.path])
        // Another type, or one the core cannot reach, is no clash.
        val update = pkg("$root/new/PACK", type = tu)
        val deep = pkg("$root/1/2/3/PACK")
        val alone = states(a, update, deep)
        assertEquals(DirectState.IN_USE, alone[a.path])
        assertEquals(DirectState.TOO_DEEP, alone[deep.path])
    }

    @Test fun onlyOneOfSeveralTitleUpdatesIsUsed() {
        val v1 = pkg("$root/tu00000001", type = tu)
        val v2 = pkg("$root/tu00000002", type = tu)
        assertEquals(DirectState.IN_USE, states(v1)[v1.path])
        assertEquals(DirectState.ONE_OF_UPDATES, states(v1, v2)[v1.path])
        assertEquals(DirectState.ONE_OF_UPDATES, states(v1, installed = listOf("tu00000009"))[v1.path])
        // Two DLC packages are both used.
        val d1 = pkg("$root/A")
        val d2 = pkg("$root/B")
        assertEquals(listOf(DirectState.IN_USE, DirectState.IN_USE), states(d1, d2).values.toList())
    }

    @Test fun updatesTurnedOffAreNotInUse() {
        val update = pkg("$root/tu", type = tu)
        val pack = pkg("$root/PACK")
        val got = states(update, pack, updates = false)
        assertEquals(DirectState.UPDATES_OFF, got[update.path])
        assertEquals(DirectState.IN_USE, got[pack.path])
    }

    @Test fun eachGameIsAskedForItsOwnList() {
        val mine = pkg("$root/PACK")
        val other = pkg("$root/OTHER", title = "4D5307E6")
        val got = LooseContent.states(listOf(mine, other), { if (it == tid) "" else root }, { true }, { emptyList() })
        assertEquals(mapOf(other.path to DirectState.IN_USE), got)
    }
}
