package xendroid.compose.patches

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** The core's live patch list, and the filters of the shared list. */
class LivePatchParserTest {
    /** Printed by the core's own `LivePatchController::SerializeListJson` (Xbox Live on, patch #1 applied). */
    private val core = """{"titleId":"4D5307E6","multiplayerBlock":"BLOCKED_LIVE","achievementsTainted":false,"patches":[{"id":"4D5307E6 - Halo 3.patch.toml#0","fileName":"4D5307E6 - Halo 3.patch.toml","name":"Infinite \"ammo\"","description":"linha 1\nlinha 2 — munição","author":"someone","category":"cheat","liveSafe":true,"requiresRestart":false,"enabled":false,"appliedLive":false,"touchesExecutable":false,"conflictWithId":"","conflictWithName":"","blockedReason":"BLOCKED_LIVE"},{"id":"4D5307E6 - Halo 3.patch.toml#1","fileName":"4D5307E6 - Halo 3.patch.toml","name":"60 FPS","description":"","author":"","category":"fps","liveSafe":true,"requiresRestart":false,"enabled":true,"appliedLive":true,"touchesExecutable":true,"conflictWithId":"","conflictWithName":"","blockedReason":""},{"id":"4D5307E6 - Halo 3.patch.toml#2","fileName":"4D5307E6 - Halo 3.patch.toml","name":"60 FPS (alt)","description":"","author":"","category":"fps","liveSafe":true,"requiresRestart":false,"enabled":false,"appliedLive":false,"touchesExecutable":true,"conflictWithId":"4D5307E6 - Halo 3.patch.toml#1","conflictWithName":"60 FPS","blockedReason":""},{"id":"4D5307E6 - Halo 3.patch.toml#3","fileName":"4D5307E6 - Halo 3.patch.toml","name":"Widescreen","description":"","author":"","category":"aspect","liveSafe":false,"requiresRestart":true,"enabled":false,"appliedLive":false,"touchesExecutable":true,"conflictWithId":"","conflictWithName":"","blockedReason":""}]}"""

    @Test fun readsWhatTheCoreWrites() {
        val catalog = LivePatchParser.parse(core)!!
        assertEquals("4D5307E6", catalog.titleId)
        assertEquals("BLOCKED_LIVE", catalog.multiplayerBlock)
        assertFalse(catalog.achievementsTainted)
        assertEquals(4, catalog.items.size)
        val (cheat, fps, alt, wide) = catalog.items
        assertEquals("Infinite \"ammo\"", cheat.name)
        assertEquals("linha 1\nlinha 2 — munição", cheat.description)
        assertEquals("BLOCKED_LIVE", cheat.blockedReason)
        assertTrue(cheat.desyncRisk)
        assertEquals(PatchApplyScope.LIVE_MEMORY, cheat.scope)
        // The core writes "" for "none".
        assertNull(fps.description)
        assertNull(fps.author)
        assertNull(fps.blockedReason)
        assertNull(fps.conflictWith)
        assertTrue(fps.enabled && fps.appliedLive)
        assertEquals("60 FPS", alt.conflictWith)
        assertEquals(PatchApplyScope.NEXT_BOOT, wide.scope)
    }

    @Test fun theNotReadyAnswerIsAnEmptyList() {
        val catalog = LivePatchParser.parse("""{"titleId":"","multiplayerBlock":"","achievementsTainted":false,"patches":[]}""")!!
        assertEquals("", catalog.titleId)
        assertNull(catalog.multiplayerBlock)
        assertTrue(catalog.items.isEmpty())
    }

    @Test fun missingFieldsTakeTheSafeValueAndNewOnesAreIgnored() {
        val catalog = LivePatchParser.parse("""{"new":{"a":1},"patches":[{"id":"x#0","extra":[1]},{"name":"no id"},7,{"id":"x#0"}]}""")!!
        val item = catalog.items.single()
        assertEquals("x#0", item.name)
        // Not said to be safe to change live, so it waits for the next launch.
        assertEquals(PatchApplyScope.NEXT_BOOT, item.scope)
        assertFalse(item.enabled)
        assertFalse(item.desyncRisk)
        assertTrue(LivePatchParser.parse("""{"titleId":"4D5307E6"}""")!!.items.isEmpty())
    }

    @Test fun aRestartOnlyPatchIsNeverLive() {
        val item = LivePatchParser.parse("""{"patches":[{"id":"a","liveSafe":true,"requiresRestart":true}]}""")!!.items.single()
        assertEquals(PatchApplyScope.NEXT_BOOT, item.scope)
    }

    @Test fun invalidJsonIsNull() {
        for (bad in listOf(null, "", "   ", "{", "[1]", "abc", "{\"patches\":3}", core.dropLast(5))) {
            assertNull("$bad", LivePatchParser.parse(bad))
        }
    }

    @Test fun filtersAndSearch() {
        val items = LivePatchParser.parse(core)!!.items
        fun names(query: String, filter: PatchFilter) = filterPatches(items, query, filter).map { it.name }
        assertEquals(4, names("", PatchFilter.ALL).size)
        assertEquals(listOf("60 FPS"), names("", PatchFilter.ENABLED))
        assertEquals(listOf("Infinite \"ammo\"", "60 FPS", "60 FPS (alt)"), names("", PatchFilter.LIVE))
        assertEquals(listOf("60 FPS", "60 FPS (alt)"), names("", PatchFilter.FPS_60))
        // The core's category counts even when the name says nothing about the screen.
        assertEquals(listOf("Widescreen"), names("", PatchFilter.WIDESCREEN))
        assertEquals(
            listOf("x"),
            filterPatches(listOf(items[0].copy(name = "x", category = "aspect")), "", PatchFilter.WIDESCREEN).map { it.name },
        )
        assertEquals(listOf("Infinite \"ammo\""), names("SOMEONE", PatchFilter.ALL))
        assertTrue(names("nothing like this", PatchFilter.ALL).isEmpty())
        assertEquals(4, filterPatches(items, "tu 2", PatchFilter.ALL) { "Halo 3 TU 2" }.size)
    }

    @Test fun filesOutsideTheGameWaitForTheNextLaunch() {
        val file = PatchFile(
            "4D5307E6 - A.patch.toml", "A", "4D5307E6", listOf("1"), "A",
            listOf(PatchEntry(0, "one", "", null, false), PatchEntry(1, "two", "d", "me", true)),
        )
        val items = patchItemsOf(listOf(file))
        assertEquals(listOf("4D5307E6 - A.patch.toml#0", "4D5307E6 - A.patch.toml#1"), items.map { it.id })
        assertNull(items[0].description)
        assertTrue(items[1].enabled)
        assertTrue(items.all { it.scope == PatchApplyScope.NEXT_BOOT && it.blockedReason == null })
    }
}
