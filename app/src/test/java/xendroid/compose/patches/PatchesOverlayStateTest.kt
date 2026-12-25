package xendroid.compose.patches

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import xendroid.compose.core.LivePatchStatus

/** The in-game patches overlay: rows move only on the core's answer, and no answer is silent. */
class PatchesOverlayStateTest {
    private fun item(
        id: String = "a#0", enabled: Boolean = false, scope: PatchApplyScope = PatchApplyScope.LIVE_MEMORY,
        applied: Boolean = enabled, category: String = "fix", blocked: String? = null, conflict: String? = null,
        desync: Boolean = false,
    ) = LivePatchItem(id, "a", id, null, null, category, enabled, applied, scope, blocked, conflict, desync)

    private fun catalog(vararg items: LivePatchItem, mp: String? = null, title: String = "4D5307E6") =
        LivePatchCatalog(title, mp, false, items.toList())

    private fun state(vararg items: LivePatchItem) = PatchesOverlayState().loaded(catalog(*items))

    private fun PatchesOverlayState.row(id: String = "a#0") = catalog!!.items.single { it.id == id }

    /** A tap, then the core's answer. */
    private fun PatchesOverlayState.answer(status: LivePatchStatus, id: String = "a#0"): PatchesOverlayState {
        val toggle = requestToggle(id)!!
        return started(toggle).finished(toggle, status)
    }

    @Test fun theRowDoesNotMoveBeforeTheAnswer() {
        val s = state(item())
        val toggle = s.requestToggle("a#0")!!
        assertEquals(PatchToggle("a#0", true), toggle)
        val waiting = s.started(toggle)
        assertEquals(mapOf("a#0" to true), waiting.pending)
        assertFalse(waiting.row().enabled)
    }

    @Test fun twoFastTapsSendOneRequest() {
        val s = state(item(), item("b#0"))
        val first = s.requestToggle("a#0")!!
        val waiting = s.started(first)
        assertNull(waiting.requestToggle("a#0"))
        // Another row is free to move meanwhile.
        assertNotNull(waiting.requestToggle("b#0"))
        assertNull(waiting.requestToggle("unknown"))
        assertEquals(PatchToggle("a#0", false), waiting.finished(first, LivePatchStatus.OK_LIVE).requestToggle("a#0"))
    }

    @Test fun okLiveMovesTheRowAtOnce() {
        val s = state(item(category = "cheat")).answer(LivePatchStatus.OK_LIVE)
        assertTrue(s.row().enabled && s.row().appliedLive)
        assertTrue(s.pending.isEmpty())
        assertFalse(s.restartNeeded)
        assertNull(s.notice)
    }

    @Test fun nextBootAsksForARestartUntilTheSwitchIsPutBack() {
        val on = state(item()).answer(LivePatchStatus.OK_NEXT_BOOT)
        assertTrue(on.row().enabled)
        assertFalse(on.row().appliedLive)
        assertEquals(PatchApplyScope.NEXT_BOOT, on.row().scope)
        assertTrue(on.restartNeeded)
        assertFalse(on.answer(LivePatchStatus.OK_NEXT_BOOT).restartNeeded)
    }

    @Test fun requiresRestartAsksForOne() {
        val s = state(item()).answer(LivePatchStatus.REQUIRES_RESTART)
        assertEquals(PatchApplyScope.NEXT_BOOT, s.row().scope)
        assertTrue(s.restartNeeded)
        // It stays asked for after the list comes back, and goes with the row.
        assertTrue(s.loaded(catalog(item())).restartNeeded)
        assertFalse(s.loaded(catalog(item("b#0"))).restartNeeded)
    }

    @Test fun aListThatAlreadyDiffersAsksForARestartButABlockedCheatDoesNot() {
        assertTrue(state(item(enabled = true, applied = false, scope = PatchApplyScope.NEXT_BOOT)).restartNeeded)
        assertTrue(state(item(enabled = false, applied = true, scope = PatchApplyScope.NEXT_BOOT)).restartNeeded)
        assertFalse(state(item(enabled = true, applied = false, scope = PatchApplyScope.LIVE_MEMORY)).restartNeeded)
        assertFalse(
            state(item(enabled = true, applied = false, scope = PatchApplyScope.NEXT_BOOT, blocked = "BLOCKED_LIVE")).restartNeeded,
        )
    }

    @Test fun blockedLeavesTheSwitchAndSaysWhyOnTheRow() {
        for ((status, reason) in listOf(
            LivePatchStatus.BLOCKED_LIVE to PatchReason.BlockedLive,
            LivePatchStatus.BLOCKED_P2P to PatchReason.BlockedP2p,
        )) {
            val s = state(item(category = "cheat")).answer(status)
            assertFalse(s.row().enabled)
            assertEquals(reason, s.reasonFor(s.row()))
            // The next try clears it.
            assertTrue(s.started(s.requestToggle("a#0")!!).rowNotes.isEmpty())
        }
    }

    @Test fun aConflictNamesTheOtherPatchOnceTheListIsBack() {
        val s = state(item()).answer(LivePatchStatus.CONFLICT)
        assertFalse(s.row().enabled)
        assertEquals(PatchReason.Conflict(null), s.reasonFor(s.row()))
        val reloaded = s.loaded(catalog(item(conflict = "60 FPS")))
        assertEquals(PatchReason.Conflict("60 FPS"), reloaded.reasonFor(reloaded.row()))
    }

    @Test fun failuresLeaveTheRowAndSaySo() {
        for (status in listOf(
            LivePatchStatus.NOT_READY, LivePatchStatus.NOT_FOUND, LivePatchStatus.IO_ERROR, LivePatchStatus.INVALID_INPUT,
        )) {
            val s = state(item()).answer(status)
            assertFalse(s.row().enabled)
            assertTrue(s.pending.isEmpty())
            assertEquals(PatchNotice.Failed(status), s.notice)
            // The reload that follows keeps the message.
            assertEquals(PatchNotice.Failed(status), s.loaded(catalog(item())).notice)
        }
    }

    @Test fun noAnswerIsSilent() {
        for (status in LivePatchStatus.entries) {
            val before = state(item())
            val after = before.answer(status)
            val moved = after.row() != before.row()
            val said = after.notice != null || after.reasonFor(after.row()) != null
            assertTrue("$status", moved || said)
            if (!status.isSuccess && status != LivePatchStatus.REQUIRES_RESTART) assertTrue("$status", said && !moved)
        }
    }

    @Test fun theListReloadedMidSwapKeepsTheSwap() {
        val s = state(item(), item("b#0"))
        val toggle = s.requestToggle("a#0")!!
        val reloaded = s.started(toggle).loaded(catalog(item(), item("b#0", enabled = true)))
        assertEquals(mapOf("a#0" to true), reloaded.pending)
        assertNull(reloaded.requestToggle("a#0"))
        assertTrue(reloaded.finished(toggle, LivePatchStatus.OK_LIVE).row().enabled)
        // The row went away with the reload: the answer still clears it, and is said.
        val gone = s.started(toggle).loaded(catalog(item("b#0"))).finished(toggle, LivePatchStatus.NOT_FOUND)
        assertTrue(gone.pending.isEmpty())
        assertEquals(PatchNotice.Failed(LivePatchStatus.NOT_FOUND), gone.notice)
    }

    @Test fun aListThatCannotBeReadKeepsTheOldOne() {
        val failed = state(item()).loaded(null)
        assertEquals(PatchNotice.LoadFailed, failed.notice)
        assertEquals(1, failed.catalog!!.items.size)
        assertNull(failed.loaded(catalog(item())).notice)
        val never = PatchesOverlayState().loaded(null)
        assertNull(never.catalog)
        assertFalse(never.loading)
    }

    @Test fun anAnswerWithoutATitleIsNotReady() {
        val s = state(item()).loaded(catalog(title = ""))
        assertEquals(PatchNotice.Failed(LivePatchStatus.NOT_READY), s.notice)
        assertEquals(1, s.catalog!!.items.size)
    }

    @Test fun reopeningClearsOldMessagesAndKeepsWhatIsRunning() {
        val s = state(item(), item("b#0")).answer(LivePatchStatus.IO_ERROR)
        val running = s.started(s.requestToggle("b#0")!!).finished(PatchToggle("zz", true), LivePatchStatus.BLOCKED_LIVE)
        val opened = running.opened("Halo 3")
        assertNull(opened.notice)
        assertTrue(opened.rowNotes.isEmpty())
        assertTrue(opened.loading)
        assertEquals("Halo 3", opened.gameName)
        assertEquals(setOf("b#0"), opened.pending.keys)
    }

    @Test fun turningOffAllCheats() {
        val s = state(item(category = "cheat", enabled = true))
        val running = s.requestDisableAll()!!
        assertTrue(running.disabling)
        assertNull(running.requestDisableAll())
        assertNull(running.requestToggle("a#0"))
        assertEquals(PatchNotice.CheatsDisabled(2), running.cheatsDisabled(2).notice)
        assertFalse(running.cheatsDisabled(2).disabling)
        assertEquals(PatchNotice.CheatsDisabled(0), running.cheatsDisabled(0).notice)
        assertEquals(PatchNotice.Failed(LivePatchStatus.NOT_READY), running.cheatsDisabled(-1).notice)
    }

    @Test fun importingEndsInAMessage() {
        val s = state(item()).importStarted()
        assertTrue(s.importing)
        val added = s.imported(PatchImportOutcome.Added("x.patch.toml"))
        assertFalse(added.importing)
        assertEquals(PatchNotice.Imported("x.patch.toml"), added.notice)
        assertEquals(PatchNotice.ImportFailed(PatchImportOutcome.NotUtf8), s.imported(PatchImportOutcome.NotUtf8).notice)
    }

    @Test fun desyncIsWarnedOnlyInAMultiplayerSession() {
        val risky = item(enabled = true, desync = true)
        assertNull(state(risky).reasonFor(risky))
        val online = PatchesOverlayState().loaded(catalog(risky, mp = "BLOCKED_P2P"))
        assertEquals(PatchReason.Desync, online.reasonFor(risky))
        assertNull(online.reasonFor(risky.copy(enabled = false)))
        assertEquals(PatchReason.BlockedP2p, online.reasonFor(risky.copy(blockedReason = "BLOCKED_P2P")))
        assertEquals(PatchReason.BlockedLive, online.reasonFor(risky.copy(blockedReason = "BLOCKED_LIVE")))
        // A conflict is only about turning a patch on.
        assertNull(state(item()).reasonFor(item(enabled = true, conflict = "other")))
    }

    /** "Without patches, once": the file says on, the game does not have it until the next start. */
    @Test fun aStartWithoutPatchesAsksForTheRestart() {
        for (off in PatchesOff.entries) {
            val without = PatchesOverlayState(withoutPatches = off)
            val on = without.loaded(catalog(item(enabled = true, applied = false)))
            assertTrue(on.restartNeeded)
            assertFalse(on.copy(withoutPatches = null).restartNeeded)
            assertFalse(without.loaded(catalog(item(enabled = false))).restartNeeded)
        }
    }

    @Test fun aPatchPutInTheGameLiveNeedsNoRestart() {
        val s = PatchesOverlayState(withoutPatches = PatchesOff.THIS_START).loaded(catalog(item())).answer(LivePatchStatus.OK_LIVE)
        assertFalse(s.restartNeeded)
        assertFalse(s.loaded(catalog(item(enabled = true, applied = true))).restartNeeded)
        // Another one that is only on in the file still does.
        assertTrue(s.loaded(catalog(item(enabled = true), item("b#0", enabled = true, applied = false))).restartNeeded)
    }

    /** The launch wins over the game's settings, and those over the global ones, as in the core. */
    @Test fun whatKeptThePatchesOut() {
        val none = emptyList<String>()
        assertEquals(PatchesOff.THIS_START, patchesOffIn(listOf("--mute=true", "--apply_patches=false"), "true", "true"))
        assertNull(patchesOffIn(listOf("--apply_patches=true"), "false", "false"))
        assertEquals(PatchesOff.SETTINGS, patchesOffIn(none, "false", "true"))
        assertNull(patchesOffIn(none, "true", "false"))
        assertEquals(PatchesOff.SETTINGS, patchesOffIn(none, null, "false"))
        assertNull(patchesOffIn(none, null, null))
    }
}
