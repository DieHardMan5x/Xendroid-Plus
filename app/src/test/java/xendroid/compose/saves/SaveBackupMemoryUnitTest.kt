package xendroid.compose.saves

import java.io.File
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

/** With the Memory Unit on, a title saves under <storage>/mu/Content, not under content. */
class SaveBackupMemoryUnitTest {
    @get:Rule val folder = TemporaryFolder()
    private val tid = "4D5309C9"
    private val id = "E000000000000001"
    private val muOnly = "E000000000000002"

    private class Storage(val content: File, val mu: File, val lease: File) {
        val store = SaveBackupStore(content, lease, muRoot = mu)
    }

    private fun storage() = folder.newFolder().let { Storage(File(it, "content"), File(it, "mu/Content"), folder.newFolder()) }
    private fun file(root: File, path: String, text: String): File =
        File(root, path).apply { parentFile!!.mkdirs(); writeText(text) }

    private fun source(): Storage = storage().also {
        file(it.content, "$id/$tid/00000001/slot/save.dat", "hdd-save")
        file(it.content, "$id/$tid/Headers/00000001/slot.header", "hdd-header")
        file(it.content, "$id/FFFE07D1/00010000/$id/Account", "profile-account")
        file(it.mu, "$id/$tid/00000001/slot/save.dat", "mu-save")
        file(it.mu, "$id/$tid/Headers/00000001/slot.header", "mu-header")
        file(it.mu, "$muOnly/$tid/00000001/card/save.dat", "mu-only")
        file(it.mu, "0000000000000000/$tid/00000002/dlc/content", "dlc-must-not-backup")
    }

    @Test fun profilesSeeBothPlaces() {
        val profiles = source().store.profiles(tid)
        assertEquals(listOf(id, muOnly), profiles.map { it.xuid })
        assertEquals(listOf(2, 1), profiles.map { it.saveFiles })
        assertEquals(listOf(true, true), profiles.map { it.inMemoryUnit })
        assertTrue(profiles[0].hasProfile)
    }

    @Test fun roundTripPutsEachSaveBackWhereItCameFrom() {
        val archive = source().store.export(tid, listOf(id, muOnly), File(folder.root, "both.zip"))
        val target = storage()
        val prepared = target.store.prepare(archive, tid)
        assertEquals(2, prepared.manifest.version)
        assertTrue(prepared.conflicts.isEmpty())
        target.store.restore(prepared, overwrite = false)
        assertEquals("hdd-save", File(target.content, "$id/$tid/00000001/slot/save.dat").readText())
        assertEquals("hdd-header", File(target.content, "$id/$tid/Headers/00000001/slot.header").readText())
        assertEquals("mu-save", File(target.mu, "$id/$tid/00000001/slot/save.dat").readText())
        assertEquals("mu-header", File(target.mu, "$id/$tid/Headers/00000001/slot.header").readText())
        assertEquals("mu-only", File(target.mu, "$muOnly/$tid/00000001/card/save.dat").readText())
        assertFalse(File(target.content, muOnly).exists())
        assertFalse(File(target.mu, "0000000000000000").exists())
    }

    @Test fun aBackupWithoutTheMemoryUnitKeepsTheOldFormatAndGoesToTheHardDrive() {
        val old = storage()
        file(old.content, "$id/$tid/00000001/slot/save.dat", "old-save")
        // A store that knows nothing of the Memory Unit writes what earlier versions wrote.
        val archive = SaveBackupStore(old.content, old.lease).export(tid, listOf(id), File(folder.root, "old.zip"))
        val same = old.store.export(tid, listOf(id), File(folder.root, "same.zip"))
        assertArrayEquals(archive.readBytes(), same.readBytes())
        val target = storage()
        file(target.mu, "$id/$tid/00000001/slot/save.dat", "mu-untouched")
        val prepared = target.store.prepare(archive, tid)
        assertEquals(1, prepared.manifest.version)
        assertTrue(prepared.conflicts.isEmpty())
        target.store.restore(prepared, overwrite = false)
        assertEquals("old-save", File(target.content, "$id/$tid/00000001/slot/save.dat").readText())
        assertEquals("mu-untouched", File(target.mu, "$id/$tid/00000001/slot/save.dat").readText())
    }

    @Test fun aMissingMemoryUnitIsSimplyEmpty() {
        val only = storage()
        file(only.content, "$id/$tid/00000001/slot/save.dat", "hdd-save")
        assertFalse(only.mu.exists())
        assertEquals(listOf(false), only.store.profiles(tid).map { it.inMemoryUnit })
        only.store.export(tid, listOf(id), File(folder.root, "hdd.zip"))
        only.store.fingerprint(tid)
        assertFalse(only.mu.exists())
    }

    @Test fun savesOnlyOnTheMemoryUnitCanBeBackedUpWithoutAContentFolder() {
        val card = storage()
        file(card.mu, "$muOnly/$tid/00000001/card/save.dat", "mu-only")
        assertEquals(listOf(muOnly), card.store.profiles(tid).map { it.xuid })
        val archive = card.store.export(tid, listOf(muOnly), File(folder.root, "card.zip"))
        val target = storage()
        target.store.restore(target.store.prepare(archive, tid), overwrite = false)
        assertEquals("mu-only", File(target.mu, "$muOnly/$tid/00000001/card/save.dat").readText())
    }

    @Test fun aFailedRestoreRollsBackBothPlaces() {
        val archive = source().store.export(tid, listOf(id), File(folder.root, "rollback.zip"))
        val target = storage()
        val hdd = file(target.content, "$id/$tid/00000001/slot/save.dat", "device-hdd")
        val mu = file(target.mu, "$id/$tid/00000001/slot/save.dat", "device-mu")
        val prepared = target.store.prepare(archive, tid)
        val last = prepared.manifest.scopes.size - 1
        assertThrows(AssertionError::class.java) {
            target.store.restore(prepared, overwrite = true, overwriteProfiles = true) {
                if (it == "after:$last") throw AssertionError("process death")
            }
        }
        assertTrue(target.store.recoverTransactions().clean)
        assertEquals("device-hdd", hdd.readText())
        assertEquals("device-mu", mu.readText())
        assertFalse(File(target.mu, "$id/$tid/Headers").resolve("00000001").exists())
    }

    @Test fun fingerprintFollowsTheMemoryUnit() {
        val both = source()
        val first = both.store.fingerprint(tid)
        file(both.mu, "$id/$tid/00000001/slot/save.dat", "mu-save-progressed")
        assertNotEquals(first, both.store.fingerprint(tid))
    }

    @Test fun savesAreListedWithWhereTheyAre() {
        val both = source()
        val entries = SaveHeaders.list(both.content, both.mu, id, tid)
        assertEquals(listOf(false, true), entries.map { it.memoryUnit }.sorted())
    }
}
