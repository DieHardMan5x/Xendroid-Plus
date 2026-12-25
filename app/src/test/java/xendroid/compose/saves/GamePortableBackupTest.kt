package xendroid.compose.saves

import java.io.File
import java.io.IOException
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.MessageDigest
import java.util.zip.ZipEntry
import java.util.zip.ZipFile
import java.util.zip.ZipOutputStream
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import xendroid.compose.archive.ArchiveFiles
import xendroid.compose.archive.ContentBusyException
import xendroid.compose.archive.ContentLease
import xendroid.compose.patches.PatchAssets
import xendroid.compose.patches.PatchStore

class GamePortableBackupTest {
    @get:Rule val folder = TemporaryFolder()
    private val tid = "4D5309C9"
    private val p1 = "E000000000000001"
    private val p2 = "E000000000000002"
    private val bundled = "$tid - Halo 3.patch.toml"
    private val mineA = "$tid - mine - Speed.patch.toml"
    private val mineB = "$tid - mine - Wide.patch.toml"

    private fun patch(name: String, on: Boolean) = """
        title_name = "Game"
        title_id = "$tid"
        hash = "ABCDEF0123456789"

        [[patch]]
            name = "$name"
            is_enabled = $on

            [[patch.be32]]
                address = 0x82000000
                value = 0x00000001
        """.trimIndent() + "\n"

    /** Death of the process: not an Exception, so nothing in the restore gets to clean up. */
    private class Death : Error()

    private inner class FakeTouch(val dir: File) : PortableTouchStore {
        var failWrites = false
        /** A disk that stays full until something is deleted. */
        var full: () -> Boolean = { false }
        private fun file(titleId: String) = File(dir, "$titleId.json")
        override fun read(titleId: String) = file(titleId).takeIf { it.isFile }?.readText()
        override fun write(titleId: String, layout: String?) {
            if (failWrites || full()) throw IOException("No space left on device")
            if (layout == null) file(titleId).delete() else { dir.mkdirs(); file(titleId).writeText(layout) }
        }
        override fun check(layout: String) { require(Json.parseToJsonElement(layout) is JsonObject) { "not a layout" } }
    }

    private inner class Device(val root: File = folder.newFolder()) {
        val content = File(root, "content")
        val lease = File(root, "lease")
        val config = File(root, "app/config")
        val patches = File(root, "app/patches")
        val touch = FakeTouch(File(root, "app/touch"))
        var rollbackDeath: String? = null
        /** Every write of a file fails from here on, the rollback's own included. */
        var diskFull = false
        var catalog = listOf(bundled)
        val env = PortableEnvironment(config, patches, { catalog },
            { require("<<bad>>" !in it) { "bad settings" } }, touch) { incoming, here -> adapt(incoming, here) }
        var adapt: (String, String?) -> String = { incoming, _ -> incoming }
        private fun die(point: String) { if (rollbackDeath == point) { rollbackDeath = null; throw Death() } }
        private fun recovery() = PortableRecovery({ env }, { die("extras:$it") }) { file, bytes ->
            if (diskFull) throw IOException("write failed: ENOSPC (No space left on device)")
            ArchiveFiles.atomicBytes(file, bytes)
        }
        /** A new pair each time, as after a restart of the process. */
        fun store() = SaveBackupStore(content, lease, rollbackCheckpoint = { die("saves:$it") },
            sidecar = recovery())
        fun backup() = GamePortableBackup(store(), { env }, recovery = recovery())

        fun put(path: String, text: String): File = File(root, path).apply { parentFile!!.mkdirs(); writeText(text) }
        fun save(xuid: String, text: String) {
            put("content/$xuid/$tid/00000001/slot/save.dat", text)
            put("content/$xuid/$tid/Headers/00000001/slot.header", "header of $text")
        }
        fun account(xuid: String, text: String) = put("content/$xuid/FFFE07D1/00010000/$xuid/Account", text)

        /** Every file a player owns here: not the transactions nor the lock files. */
        fun tree(): Map<String, String> = root.walkTopDown()
            .filter { it.isFile && !it.name.endsWith(".lock") && ".save-transactions" !in it.path }
            .associate { f ->
                f.relativeTo(root).invariantSeparatorsPath to
                    MessageDigest.getInstance("SHA-256").digest(f.readBytes()).joinToString("") { "%02x".format(it) }
            }
    }

    private fun source(): Device = Device().apply {
        save(p1, "one-from-backup"); save(p2, "two-from-backup")
        account(p1, "account-one"); account(p2, "account-two")
        put("app/config/$tid.config.toml", "[GPU]\nscale = 2\n")
        put("app/patches/$mineA", patch("speed", true))
        put("app/patches/$mineB", patch("wide", false))
        put("app/patches/$bundled", patch("catalog", true))
        put("app/patches/415607E6 - mine - Other.patch.toml", patch("other", true))
        touch.write(tid, """{"portrait":{"controls":[{"id":"A","x":0.1,"y":0.2}]}}""")
    }

    /** A second device with different data everywhere, one patch the backup will add. */
    private fun target(): Device = Device().apply {
        save(p1, "one-on-device"); save(p2, "two-on-device")
        account(p1, "account-device"); account(p2, "account-device-2")
        put("content/$p1/$tid/00000001/newer/extra.dat", "only on the device")
        put("app/config/$tid.config.toml", "[GPU]\nscale = 1\n")
        put("app/patches/$mineA", patch("speed", false))
        put("app/patches/$bundled", patch("catalog", false))
        put("app/config/415607E6.config.toml", "[GPU]\nscale = 3\n")
        touch.write(tid, """{"landscape":{"controls":[]}}""")
    }

    private fun exported(from: Device = source()): File =
        from.backup().export(tid, File(folder.newFolder(), "backup.zip")).file

    private fun transactions(d: Device) = File(d.content, ".save-transactions").listFiles().orEmpty()

    // ---- format ----

    @Test fun roundTripOnAnEmptyDeviceBringsEveryPartAndOnlyTheUsersFiles() {
        val from = source()
        val archive = exported(from)
        val to = Device()
        val engine = to.backup()
        val prepared = engine.prepare(archive, tid)
        assertTrue(prepared.saves!!.conflicts.isEmpty())
        assertTrue(prepared.extras.none { it.replaces })
        engine.restore(prepared)
        val expected = from.tree().filterKeys { bundled !in it && "415607E6" !in it }
        assertEquals(expected, to.tree())
    }

    @Test fun theSavesInsideRestoreOnTheirOwnAndAreStoredWithoutRecompression() {
        val archive = exported()
        val inner = folder.newFile("inner.zip")
        ZipFile(archive).use { zip ->
            val entry = zip.getEntry("saves.zip")
            assertEquals(ZipEntry.STORED, entry.method)
            zip.getInputStream(entry).use { input -> inner.outputStream().use { input.copyTo(it) } }
        }
        val to = Device()
        val store = to.store()
        store.restore(store.prepare(inner, tid), overwrite = false)
        assertEquals("one-from-backup", File(to.content, "$p1/$tid/00000001/slot/save.dat").readText())
    }

    @Test fun restoringOverDifferentDataReplacesItAndKeepsExistingProfiles() {
        val from = source()
        val to = target()
        val engine = to.backup()
        val prepared = engine.prepare(exported(from), tid)
        assertTrue(prepared.profileConflicts)
        assertEquals(setOf(ExtraKind.CONFIG, ExtraKind.PATCH, ExtraKind.TOUCH), prepared.extras.filter { it.replaces }.map { it.kind }.toSet())
        engine.restore(prepared)
        val after = to.tree()
        assertEquals(from.tree()["content/$p1/$tid/00000001/slot/save.dat"], after["content/$p1/$tid/00000001/slot/save.dat"])
        assertEquals(from.tree()["content/$p2/$tid/00000001/slot/save.dat"], after["content/$p2/$tid/00000001/slot/save.dat"])
        assertEquals(from.tree()["app/config/$tid.config.toml"], after["app/config/$tid.config.toml"])
        assertEquals(from.tree()["app/patches/$mineA"], after["app/patches/$mineA"])
        assertEquals(from.tree()["app/touch/$tid.json"], after["app/touch/$tid.json"])
        assertEquals("account-device", File(to.content, "$p1/FFFE07D1/00010000/$p1/Account").readText())
        assertEquals("[GPU]\nscale = 3\n", File(to.config, "415607E6.config.toml").readText())
    }

    /** The driver path of another phone means nothing here: what is written is what this device made of it. */
    @Test fun settingsAreAdaptedToThisDeviceAndUndoStillKnowsThem() {
        val to = target()
        var asked: Pair<String, String?>? = null
        to.adapt = { incoming, here -> asked = incoming to here; "adapted = 1\n" }
        val before = to.tree()
        val engine = to.backup()
        val receipt = engine.restore(engine.prepare(exported(), tid))
        assertEquals("[GPU]\nscale = 2\n" to "[GPU]\nscale = 1\n", asked)
        assertEquals("adapted = 1\n", File(to.config, "$tid.config.toml").readText())
        engine.undo(receipt)
        assertEquals(before["app/config/$tid.config.toml"], to.tree()["app/config/$tid.config.toml"])
    }

    @Test fun profilesAreReplacedOnlyWhenAsked() {
        val to = target()
        val engine = to.backup()
        engine.restore(engine.prepare(exported(), tid), PortableRestoreOptions(overwriteProfiles = true))
        assertEquals("account-one", File(to.content, "$p1/FFFE07D1/00010000/$p1/Account").readText())
    }

    @Test fun eachPartCanBeLeftOutOfTheRestore() {
        val archive = exported()
        for (options in listOf(PortableRestoreOptions(saves = false), PortableRestoreOptions(config = false),
            PortableRestoreOptions(patches = false), PortableRestoreOptions(touch = false))) {
            val to = target()
            val before = to.tree()
            val engine = to.backup()
            engine.restore(engine.prepare(archive, tid), options)
            val after = to.tree()
            fun unchanged(part: String) = before.filterKeys { it.startsWith(part) } == after.filterKeys { it.startsWith(part) }
            assertEquals(!options.saves, unchanged("content/"))
            assertEquals(!options.config, unchanged("app/config/"))
            assertEquals(!options.patches, unchanged("app/patches/"))
            assertEquals(!options.touch, unchanged("app/touch/"))
        }
    }

    @Test fun aBackupWithOnlyOneKindOfDataWorksAndAnEmptyOneIsRefused() {
        val only: List<Pair<String, (Device) -> Unit>> = listOf(
            "content/" to { d -> d.save(p1, "s") },
            "app/config/" to { d -> d.put("app/config/$tid.config.toml", "a = 1\n"); Unit },
            "app/patches/" to { d -> d.put("app/patches/$mineA", patch("speed", true)); Unit },
            "app/touch/" to { d -> d.touch.write(tid, "{}") },
        )
        for ((part, fill) in only) {
            val from = Device().also(fill)
            val to = Device()
            val engine = to.backup()
            val prepared = engine.prepare(exported(from), tid)
            engine.restore(prepared)
            assertEquals(from.tree(), to.tree())
            assertTrue(to.tree().keys.all { it.startsWith(part) })
        }
        assertThrows(IllegalArgumentException::class.java) { exported(Device()) }
    }

    @Test fun summaryAndSkippedFiles() {
        val from = source()
        from.put("app/patches/$tid - mine - Broken.patch.toml", "not a patch")
        val summary = from.backup().summary(tid)
        assertEquals(2, summary.profiles.size)
        assertTrue(summary.config && summary.touch)
        assertEquals(3, summary.patches.size)
        val result = from.backup().export(tid, File(folder.newFolder(), "b.zip"))
        assertEquals(listOf("$tid - mine - Broken.patch.toml"), result.skipped)
        val to = Device()
        val engine = to.backup()
        assertEquals(2, engine.prepare(result.file, tid).extras.count { it.kind == ExtraKind.PATCH })
    }

    @Test fun userPatchesAreTheOnesThePatchScreenCallsMine() {
        val d = source()
        d.put("app/patches/$tid.custom.patch.toml", patch("dotted", true))
        d.put("app/patches/${tid}x.patch.toml", patch("no delimiter", true))
        val assets = object : PatchAssets {
            override fun list() = listOf(bundled)
            override fun read(fileName: String) = patch("catalog", false)
        }
        val mine = PatchStore(assets, d.patches).patchesForTitle(tid).filter { it.mine }.map { it.fileName }.toSet()
        assertEquals(mine, d.backup().summary(tid).patches.toSet())
    }

    @Test fun aSavesOnlyBackupFromBeforeRestoresOnlySaves() {
        val from = source()
        val old = File(folder.newFolder(), "old.zip")
        from.store().export(tid, listOf(p1), old)
        val to = target()
        val before = to.tree()
        val engine = to.backup()
        val prepared = engine.prepare(old, tid)
        assertTrue(prepared.extras.isEmpty())
        engine.restore(prepared)
        assertEquals("one-from-backup", File(to.content, "$p1/$tid/00000001/slot/save.dat").readText())
        assertEquals(before.filterKeys { it.startsWith("app/") }, to.tree().filterKeys { it.startsWith("app/") })
    }

    @Test fun suggestedNameIsSafe() {
        val name = portableBackupName("Halo 3: ODST / \"x\"?..", "4d5309c9", 0L)
        assertTrue(name, name.startsWith("xendroid-Halo 3 ODST x-4D5309C9-19"))
        assertTrue(name.endsWith(".zip"))
        assertTrue(portableBackupName("***", tid, 0L).startsWith("xendroid-$tid-"))
    }

    // ---- refusals ----

    private fun entries(archive: File): LinkedHashMap<String, ByteArray> = ZipFile(archive).use { zip ->
        LinkedHashMap<String, ByteArray>().also { map ->
            zip.entries().asSequence().forEach { map[it.name] = zip.getInputStream(it).use { s -> s.readBytes() } }
        }
    }

    private fun zip(map: Map<String, ByteArray>): File = File(folder.newFolder(), "tampered.zip").also { file ->
        ZipOutputStream(file.outputStream()).use { out ->
            map.forEach { (name, bytes) -> out.putNextEntry(ZipEntry(name)); out.write(bytes); out.closeEntry() }
        }
    }

    /** A layout that decodes, of exactly [size] bytes: the rest is a field this build keeps but does not know. */
    private fun layoutOf(size: Int): String = """{"future":"${"x".repeat(size - 13)}"}"""

    private fun refused(archive: File, what: String) {
        val to = target()
        val before = to.tree()
        assertThrows(what, Exception::class.java) { to.backup().prepare(archive, tid) }
        assertEquals(what, before, to.tree())
        assertEquals(what, 0, transactions(to).size)
    }

    private fun digest(bytes: ByteArray) = MessageDigest.getInstance("SHA-256").digest(bytes).joinToString("") { "%02x".format(it) }

    /** Rewrites one extra (content and manifest record) so only the targeted rule can refuse it. */
    private fun withExtra(archive: File, oldPath: String, newPath: String = oldPath, content: ByteArray? = null,
                          kind: String? = null): File {
        val map = entries(archive)
        val before = map.remove(oldPath)!!
        val bytes = content ?: before
        map[newPath] = bytes
        var manifest = map["portable.json"]!!.toString(Charsets.UTF_8)
        manifest = manifest.replace("\"$oldPath\"", "\"$newPath\"")
            .replace(digest(before), digest(bytes))
        val record = Regex("\"path\": \"${Regex.escape(newPath)}\",\\s*\"kind\": \"(\\w+)\",\\s*\"bytes\": (\\d+)")
        val found = record.find(manifest)!!
        manifest = manifest.replaceRange(found.groups[2]!!.range, bytes.size.toString())
        if (kind != null) manifest = manifest.replaceRange(found.groups[1]!!.range, kind)
        map["portable.json"] = manifest.toByteArray()
        return zip(map)
    }

    @Test fun refusesAnythingThatDoesNotMatchBeforeTouchingAFile() {
        val good = exported()
        val config = "extras/config/$tid.config.toml"
        val patchPath = "extras/patches/$mineA"
        val touchPath = "extras/touch/$tid.layout.json"
        // The helper itself keeps a valid backup valid, so each refusal below is for its own reason.
        target().backup().prepare(withExtra(good, config, content = "[GPU]\nscale = 9\n".toByteArray()), tid)

        refused(zip(entries(good).also { it[config] = it[config]!!.clone().also { b -> b[b.size - 2] = '7'.code.toByte() } }),
            "same size, different SHA-256")
        refused(zip(entries(good).also { it[config] = it[config]!! + 10 }), "different size")
        refused(zip(entries(good).also { it["saves.zip"] = it["saves.zip"]!!.clone().also { b -> b[40] = (b[40] + 1).toByte() } }),
            "saves.zip changed")
        refused(zip(entries(good).also { it.remove(patchPath) }), "missing file")
        refused(zip(entries(good).also { it["extras/patches/$tid - mine - Unlisted.patch.toml"] = "x".toByteArray() }), "unlisted file")
        refused(zip(entries(good).also { it["notes.txt"] = "x".toByteArray() }), "file outside the list")
        refused(withExtra(good, config, "extras/patches/../config/$tid.config.toml"), "name with ..")
        refused(zip(entries(good).also { it["../evil"] = "x".toByteArray() }), "escaping name")
        // The manifest is untouched: only the entry's own name has the "..", and it lands on the listed file.
        refused(zip(entries(good).also { it["extras/patches/../config/$tid.config.toml"] = it.remove(config)!! }), "entry name with ..")
        refused(zip(entries(good).also { it["/sdcard/evil"] = "x".toByteArray() }), "absolute name")
        refused(withExtra(good, config, "extras/config/415607E6.config.toml"), "settings of another game")
        refused(withExtra(good, patchPath, "extras/patches/sub/$mineA"), "a folder in the patches")
        refused(withExtra(good, config, kind = "plugin"), "unknown kind")
        refused(withExtra(good, config, content = "<<bad>>".toByteArray()), "settings that do not parse")
        refused(withExtra(good, patchPath, content = "junk".toByteArray()), "patch that does not check")
        refused(withExtra(good, patchPath, content = patch("speed", true).replace(tid, "415607E6").toByteArray()), "patch of another game")
        refused(withExtra(good, touchPath, content = "[1]".toByteArray()), "layout that does not decode")
        refused(withExtra(good, touchPath, content = layoutOf(64 * 1024 + 1).toByteArray()), "layout beyond any real one")
        refused(withExtra(good, config, content = ByteArray(1024 * 1024 + 1) { '#'.code.toByte() }), "extra too large")
        refused(zip(entries(good).also { it["portable.json"] = it["portable.json"]!!.toString(Charsets.UTF_8)
            .replace("\"version\": 1", "\"version\": 2").toByteArray() }), "newer format")
        refused(zip(mapOf("random.txt" to "x".toByteArray())), "not a backup")
        val to = target()
        assertThrows(IllegalArgumentException::class.java) { to.backup().prepare(good, "415607E6") }
        assertEquals(0, transactions(to).size)
    }

    /** The app of the restore ships a patch file under the name the player had used. */
    @Test fun aPatchWhoseNameJoinedTheCatalogStaysOutAndTheRestRestores() {
        val from = source()
        val to = target()
        to.catalog = listOf(bundled, mineA.uppercase().replace(".PATCH.TOML", ".patch.toml"))
        val before = to.tree()
        val engine = to.backup()
        val prepared = engine.prepare(exported(from), tid)
        assertEquals(listOf(mineA), prepared.leftOut)
        assertEquals(listOf(mineB), prepared.extras.filter { it.kind == ExtraKind.PATCH }.map { it.name })
        engine.restore(prepared)
        val after = to.tree()
        assertEquals(before["app/patches/$mineA"], after["app/patches/$mineA"])
        for (path in listOf("app/patches/$mineB", "app/config/$tid.config.toml", "app/touch/$tid.json",
            "content/$p1/$tid/00000001/slot/save.dat", "content/$p2/$tid/00000001/slot/save.dat")) {
            assertEquals(path, from.tree().getValue(path), after[path])
        }
    }

    @Test fun aLayoutTooLargeToRestoreIsLeftOutOfTheBackup() {
        val from = source()
        from.touch.write(tid, layoutOf(64 * 1024))
        assertTrue(from.backup().export(tid, File(folder.newFolder(), "a.zip")).skipped.isEmpty())
        from.touch.write(tid, layoutOf(64 * 1024 + 1))
        assertEquals(listOf("$tid.layout.json"), from.backup().export(tid, File(folder.newFolder(), "b.zip")).skipped)
    }

    @Test fun theSavesScreenTellsAWholeGameBackupFromAFileThatIsNoBackup() {
        val saves = File(folder.newFolder(), "saves.zip")
        source().store().export(tid, listOf(p1), saves)
        requireSavesArchive(saves)
        fun checking(archive: File) = failure { requireSavesArchive(archive) }
        assertEquals(BackupFailure.WHOLE_GAME, checking(exported()))
        assertEquals(BackupFailure.NOT_A_BACKUP, checking(zip(mapOf("random.txt" to "x".toByteArray()))))
        assertEquals(BackupFailure.NOT_A_BACKUP, checking(folder.newFile("photo.jpg").apply { writeText("not a zip at all") }))
        assertEquals(BackupFailure.NOT_A_BACKUP, checking(folder.newFile("empty.zip")))
    }

    @Test fun aSettingsOrPatchFileTooLargeIsLeftOutAndTheRestIsSaved() {
        val from = source()
        val mib = 1024 * 1024
        from.put("app/config/$tid.config.toml", "#".repeat(mib))
        assertTrue(from.backup().export(tid, File(folder.newFolder(), "a.zip")).skipped.isEmpty())
        from.put("app/config/$tid.config.toml", "#".repeat(mib + 1))
        from.put("app/patches/$mineA", patch("speed", true) + "#".repeat(mib))
        val result = from.backup().export(tid, File(folder.newFolder(), "b.zip"))
        assertEquals(listOf("$tid.config.toml", mineA), result.skipped)
        assertEquals(setOf("portable.json", "saves.zip", "extras/patches/$mineB", "extras/touch/$tid.layout.json"),
            entries(result.file).keys)
    }

    /** The same zip with the first entry's compressed size halved in the central directory: its data ends early. */
    private fun endingEarly(zip: ByteArray): ByteArray {
        val buffer = ByteBuffer.wrap(zip.copyOf()).order(ByteOrder.LITTLE_ENDIAN)
        val central = (0..zip.size - 4).first { buffer.getInt(it) == 0x02014b50 }
        buffer.putInt(central + 20, buffer.getInt(central + 20) / 2)
        return buffer.array()
    }

    /** Compressed data that ends early is a damaged file; a disk that filled up on the way is not. */
    @Test fun dataThatEndsEarlyIsDamagedAndAFullDiskIsNot() {
        val good = File(folder.newFolder(), "saves.zip")
        source().store().export(tid, listOf(p1), good)
        val cut = folder.newFile("cut.zip").apply { writeBytes(endingEarly(good.readBytes())) }
        assertEquals(BackupFailure.DAMAGED, failure { target().backup().prepare(cut, tid) })
        assertEquals(BackupFailure.NO_SPACE,
            failure { readingBackup { throw IOException("write failed: ENOSPC (No space left on device)") } })
    }

    private fun failure(block: () -> Unit): BackupFailure? =
        BackupFailure.of(assertThrows(Exception::class.java) { block() })

    /** The screen has a text for each of these; none may reach it as an English message. */
    @Test fun foreseenFailuresAreToldApart() {
        val good = exported()
        fun preparing(archive: File, title: String = tid) = failure { target().backup().prepare(archive, title) }
        assertEquals(BackupFailure.NOT_A_BACKUP, preparing(zip(mapOf("random.txt" to "x".toByteArray()))))
        assertEquals(BackupFailure.NOT_A_BACKUP, preparing(folder.newFile("photo.jpg").apply { writeText("not a zip at all") }))
        assertEquals(BackupFailure.WRONG_GAME, preparing(good, "415607E6"))
        assertEquals(BackupFailure.NEWER, preparing(zip(entries(good).also { it["portable.json"] =
            it["portable.json"]!!.toString(Charsets.UTF_8).replace("\"version\": 1", "\"version\": 2, \"cloud\": true").toByteArray() })))
        assertEquals(BackupFailure.DAMAGED, preparing(zip(entries(good).also { it["portable.json"] = "{".toByteArray() })))
        assertEquals(BackupFailure.DAMAGED, preparing(zip(entries(good).also { it.remove("saves.zip") })))
        assertEquals(BackupFailure.DAMAGED, preparing(withExtra(good, "extras/patches/$mineA", content = "junk".toByteArray())))
        val old = File(folder.newFolder(), "old.zip")
        source().store().export(tid, listOf(p1), old)
        assertEquals(BackupFailure.WRONG_GAME, preparing(old, "415607E6"))
        assertEquals(BackupFailure.NOTHING_TO_SAVE, failure { exported(Device()) })

        val to = target()
        val engine = to.backup()
        val prepared = engine.prepare(good, tid)
        ContentLease.acquire(to.lease).use { assertEquals(BackupFailure.IN_USE, failure { engine.restore(prepared) }) }
        val receipt = engine.restore(prepared)
        to.save(p1, "played")
        assertEquals(BackupFailure.CHANGED, failure { to.backup().undo(receipt) })
        assertEquals(BackupFailure.NO_SPACE, BackupFailure.of(BackupRefusedException(BackupFailure.CANNOT_WRITE, "x",
            IOException("write failed: ENOSPC (No space left on device)"))))
        assertEquals(null, BackupFailure.of(IllegalStateException("anything else")))
    }

    @Test fun aSymbolicLinkOnTheDeviceIsNeverWrittenThrough() {
        val to = target()
        val outside = to.put("outside.toml", "untouched")
        val config = File(to.config, "$tid.config.toml")
        config.delete()
        val linked = runCatching { java.nio.file.Files.createSymbolicLink(config.toPath(), outside.toPath()) }.isSuccess
        org.junit.Assume.assumeTrue("symbolic links need a privilege on this machine", linked)
        assertThrows(IllegalArgumentException::class.java) { to.backup().prepare(exported(), tid) }
        assertEquals("untouched", outside.readText())
    }

    // ---- all or nothing ----

    private fun checkpoints(archive: File, options: PortableRestoreOptions = PortableRestoreOptions()): List<String> {
        val points = mutableListOf<String>()
        val engine = target().backup()
        engine.restore(engine.prepare(archive, tid), options) { points.add(it) }
        return points
    }

    private fun restoredTree(archive: File, options: PortableRestoreOptions = PortableRestoreOptions()): Map<String, String> {
        val to = target()
        val engine = to.backup()
        engine.restore(engine.prepare(archive, tid), options)
        return to.tree()
    }

    private val selections = listOf(PortableRestoreOptions(overwriteProfiles = true), PortableRestoreOptions(saves = false))

    @Test fun aFailureAtAnyStepLeavesEveryFileAsItWas() {
        val archive = exported()
        for (options in selections) {
            val points = checkpoints(archive, options)
            assertTrue(points.toString(), points.contains("after:extra:2") && points.contains("after:touch"))
            if (options.saves) assertTrue(points.toString(), points.contains("saves:after:3"))
            for (point in points - "after:commit") {
                val to = target()
                val before = to.tree()
                val engine = to.backup()
                val prepared = engine.prepare(archive, tid)
                assertThrows(point, IOException::class.java) {
                    engine.restore(prepared, options) { if (it == point) throw IOException("No space left on device") }
                }
                assertEquals(point, before, to.tree())
                assertTrue(point, to.store().recoverTransactions().clean)
                assertEquals(point, before, to.tree())
                // Nothing but the preview may be left, and only when nothing had been written yet.
                if (point == "before:journal") engine.discard(prepared)
                assertEquals(point, 0, transactions(to).size)
            }
        }
    }

    @Test fun aProcessDeathAtAnyStepIsUndoneOnTheNextStart() {
        val archive = exported()
        for (options in selections) {
            val done = restoredTree(archive, options)
            for (point in checkpoints(archive, options)) {
                val to = target()
                val before = to.tree()
                val engine = to.backup()
                val prepared = engine.prepare(archive, tid)
                assertThrows(point, Death::class.java) {
                    engine.restore(prepared, options) { if (it == point) throw Death() }
                }
                val report = to.store().recoverTransactions()
                assertTrue("$point ${report.summary}", report.clean)
                assertEquals(point, if (point == "after:commit") done else before, to.tree())
                // A second start finds nothing left to do.
                assertTrue(to.store().recoverTransactions().rolledBack.isEmpty())
                assertEquals(point, if (point == "after:commit") done else before, to.tree())
                if (point == "after:commit") {
                    // Nothing was played since, so the undo has to still be on offer.
                    val receipt = to.backup().lastRestore(tid)
                    assertNotNull(point, receipt)
                    to.backup().undo(receipt!!)
                    assertEquals(point, before, to.tree())
                }
            }
        }
    }

    @Test fun aDeathDuringTheRollbackIsFinishedByTheNextStart() {
        val archive = exported()
        for (death in listOf("extras:rollback:0", "extras:rollback:2", "extras:rollback:touch", "saves:rollback:0", "saves:rollback:2")) {
            val to = target()
            val before = to.tree()
            val engine = to.backup()
            val prepared = engine.prepare(archive, tid)
            assertThrows(Death::class.java) { engine.restore(prepared) { if (it == "saves:after:2") throw Death() } }
            to.rollbackDeath = death
            assertThrows(death, Death::class.java) { to.store().recoverTransactions() }
            assertTrue(to.store().recoverTransactions().clean)
            assertEquals(death, before, to.tree())
        }
    }

    @Test fun aLayoutStoreThatCannotBeWrittenFailsTheWholeRestore() {
        val to = target()
        val before = to.tree()
        val engine = to.backup()
        val prepared = engine.prepare(exported(), tid)
        assertThrows(IOException::class.java) {
            engine.restore(prepared) {
                if (it == "after:touch") { to.touch.failWrites = true; throw IOException("No space left on device") }
            }
        }
        // The rollback could not write the layout either: the journal stays and says so.
        val layout = "app/touch/$tid.json"
        assertEquals(before - layout, to.tree() - layout)
        assertFalse(to.store().recoverTransactions().clean)
        to.touch.failWrites = false
        assertTrue(to.store().recoverTransactions().clean)
        assertEquals(before, to.tree())
        assertEquals(0, transactions(to).size)
    }

    /** The disk fills up at some step and stays full: only what the staged copy frees can be written. */
    @Test fun aDiskThatStaysFullStillGetsEveryFileBack() {
        val archive = exported()
        for (options in selections) {
            for (point in checkpoints(archive, options) - "after:commit") {
                val to = target()
                val before = to.tree()
                val engine = to.backup()
                val prepared = engine.prepare(archive, tid)
                to.touch.full = { to.diskFull && (File(prepared.directory, "unpacked").exists() || prepared.saves!!.directory.exists()) }
                val error = assertThrows(point, IOException::class.java) {
                    engine.restore(prepared, options) {
                        if (it == point) to.diskFull = true
                        if (to.diskFull && it.startsWith("saves:")) throw IOException("No space left on device")
                    }
                }
                assertEquals(point, 0, error.suppressed.size)
                assertEquals(point, before, to.tree())
                assertTrue(point, to.store().recoverTransactions().clean)
                if (point == "before:journal") engine.discard(prepared)
                assertEquals(point, 0, transactions(to).size)
            }
        }
    }

    /** As written by the first builds with this backup, cut between the last extra and the saves. */
    @Test fun aJournalOfAnEarlierBuildIsStillRolledBack() {
        val to = target()
        val before = to.tree()
        val directory = ".save-transactions/portable-1234"
        val original = File(to.config, "$tid.config.toml").readText()
        val layout = to.touch.read(tid)!!
        to.put("content/$directory/kept/0", original)
        to.put("app/config/$tid.config.toml", "from the backup")
        to.put("app/patches/$mineB", "added by the backup")
        to.touch.write(tid, "{}")
        fun quoted(text: String) = kotlinx.serialization.json.JsonPrimitive(text).toString()
        to.put("content/$directory/portable-journal.json", """{
            "version": 1, "titleId": "$tid", "committed": false, "savesTransaction": "restore-5678",
            "files": [
                { "kind": "config", "name": "$tid.config.toml", "written": "${digest("from the backup".toByteArray())}",
                  "kept": "kept/0", "keptSha256": "${digest(original.toByteArray())}" },
                { "kind": "patch", "name": "$mineB", "written": "${digest("added by the backup".toByteArray())}",
                  "kept": null, "keptSha256": null }
            ],
            "touch": { "before": ${quoted(layout)}, "after": null }
        }""")
        val report = to.store().recoverTransactions()
        assertTrue(report.summary, report.clean)
        assertEquals(before, to.tree())
        assertEquals(0, transactions(to).size)
    }

    /** The settings can be edited before the interrupted rollback runs again: no game needs to start for that. */
    @Test fun aFileEditedAfterItWasPutBackIsNotTakenForALostOne() {
        val to = target()
        val engine = to.backup()
        val prepared = engine.prepare(exported(), tid)
        assertThrows(Death::class.java) { engine.restore(prepared) { if (it == "before:saves") throw Death() } }
        to.rollbackDeath = "extras:rollback:touch"
        assertThrows(Death::class.java) { to.store().recoverTransactions() }
        to.put("app/config/$tid.config.toml", "edited = 1\n")
        val report = to.store().recoverTransactions()
        assertTrue(report.summary, report.clean)
        assertEquals("edited = 1\n", File(to.config, "$tid.config.toml").readText())
    }

    @Test fun stagedFilesAreVerifiedAgainBeforeTheFirstChange() {
        val to = target()
        val before = to.tree()
        val engine = to.backup()
        val prepared = engine.prepare(exported(), tid)
        prepared.extras.last().staged.writeText("{}  ")
        assertThrows(IllegalArgumentException::class.java) { engine.restore(prepared) }
        assertEquals(before, to.tree())
        engine.discard(prepared)
        assertEquals(0, transactions(to).size)
    }

    @Test fun aRunningGameRefusesBothDirections() {
        val from = source()
        val archive = exported(from)
        val to = target()
        val engine = to.backup()
        val prepared = engine.prepare(archive, tid)
        val before = to.tree()
        ContentLease.acquire(to.lease).use {
            assertThrows(ContentBusyException::class.java) { engine.restore(prepared) }
            assertThrows(ContentBusyException::class.java) { to.backup().export(tid, File(folder.newFolder(), "x.zip")) }
            assertThrows(ContentBusyException::class.java) { to.backup().prepare(archive, tid) }
        }
        assertEquals(before, to.tree())
        engine.restore(prepared)
        assertNotEquals(before, to.tree())
    }

    @Test fun cancellingStopsWithoutLeavingAnything() {
        val from = source()
        val out = File(folder.newFolder(), "cancel.zip")
        assertThrows(java.util.concurrent.CancellationException::class.java) {
            from.backup().export(tid, out) { throw java.util.concurrent.CancellationException() }
        }
        assertFalse(out.exists())
        assertTrue(out.parentFile!!.list().orEmpty().isEmpty())
        val to = target()
        assertThrows(java.util.concurrent.CancellationException::class.java) {
            to.backup().prepare(exported(from), tid) { throw java.util.concurrent.CancellationException() }
        }
        assertEquals(0, transactions(to).size)
    }

    // ---- undo ----

    @Test fun undoPutsBackExactlyWhatWasThere() {
        val archive = exported()
        for (options in selections) {
            val to = target()
            val before = to.tree()
            val engine = to.backup()
            val receipt = engine.restore(engine.prepare(archive, tid), options)
            assertNotEquals(before, to.tree())
            to.backup().undo(receipt)
            assertEquals(before, to.tree())
            assertTrue(to.store().recoverTransactions().clean)
            assertEquals(before, to.tree())
        }
    }

    /** The screen and the process may be gone since: the journal alone has to lead back to it. */
    @Test fun theLastRestoreIsFoundAgainWhileItCanBeUndone() {
        val archive = exported()
        for (options in selections) {
            val to = target()
            val before = to.tree()
            assertEquals(null, to.backup().lastRestore(tid))
            val engine = to.backup()
            val prepared = engine.prepare(archive, tid)
            assertEquals(null, to.backup().lastRestore(tid))
            val receipt = engine.restore(prepared, options)
            assertEquals(receipt, to.backup().lastRestore(tid))
            assertEquals(null, to.backup().lastRestore("415607E6"))
            // Looking does not need the lease, so it never stands in the way of a game starting.
            ContentLease.acquire(to.lease).use { assertEquals(receipt, to.backup().lastRestore(tid)) }
            to.backup().undo(to.backup().lastRestore(tid)!!)
            assertEquals(before, to.tree())
            assertEquals(null, to.backup().lastRestore(tid))
        }
    }

    /** The last mark is written past the commit and may fail; the undo must not depend on it. */
    @Test fun theUndoSurvivesADiskThatFillsUpAtTheLastMark() {
        val to = target()
        val before = to.tree()
        val engine = to.backup()
        val receipt = engine.restore(engine.prepare(exported(), tid)) { if (it == "after:commit") to.diskFull = true }
        assertEquals(receipt, to.backup().lastRestore(tid))
        to.diskFull = false
        to.backup().undo(receipt)
        assertEquals(before, to.tree())
    }

    @Test fun aRestoreThatDiedOrWasPlayedOverIsNotOffered() {
        val archive = exported()
        val died = target()
        val engine = died.backup()
        assertThrows(Death::class.java) { engine.restore(engine.prepare(archive, tid)) { if (it == "saves:after:2") throw Death() } }
        assertEquals(null, died.backup().lastRestore(tid))

        val played = target()
        val first = played.backup().let { it.restore(it.prepare(archive, tid), PortableRestoreOptions(saves = false)) }
        File(played.content, ".save-transactions/${first.transaction}/portable-journal.json").setLastModified(1_000_000L)
        val second = played.backup().let { it.restore(it.prepare(archive, tid)) }
        assertEquals(second, played.backup().lastRestore(tid))
        played.save(p1, "played after the restore")
        // Nor the older one: the player was never told about undoing that far back.
        assertEquals(null, played.backup().lastRestore(tid))
    }

    @Test fun undoIsRefusedOnceTheFilesChanged() {
        val archive = exported()
        val changes: List<(Device) -> Unit> = listOf(
            { d -> d.save(p1, "played after the restore") },
            { d -> d.put("content/$p1/$tid/00000001/another/new.dat", "new save"); Unit },
            { d -> d.put("app/config/$tid.config.toml", "edited = 1\n"); Unit },
            { d -> d.touch.write(tid, "{}") },
        )
        for (change in changes) {
            val to = target()
            val engine = to.backup()
            val receipt = engine.restore(engine.prepare(archive, tid))
            change(to)
            val changed = to.tree()
            assertThrows(PortableChangedException::class.java) { to.backup().undo(receipt) }
            assertEquals(changed, to.tree())
            assertTrue(to.store().recoverTransactions().clean)
            assertEquals(changed, to.tree())
        }
    }

    @Test fun anInterruptedUndoEndsWhollyUndone() {
        val archive = exported()
        for (options in selections) {
            val deaths = if (options.saves) listOf("saves:rollback:0", "saves:rollback:3", "extras:rollback:0", "extras:rollback:touch")
                else listOf("extras:rollback:0", "extras:rollback:touch")
            for (death in deaths) {
                val to = target()
                val before = to.tree()
                val engine = to.backup()
                val receipt = engine.restore(engine.prepare(archive, tid), options)
                to.rollbackDeath = death
                assertThrows(death, Death::class.java) { to.backup().undo(receipt) }
                val report = to.store().recoverTransactions()
                assertTrue("$death ${report.summary}", report.clean)
                assertEquals(death, before, to.tree())
            }
        }
    }
}
