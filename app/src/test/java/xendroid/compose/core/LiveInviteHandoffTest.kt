package xendroid.compose.core

import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.yield
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import xendroid.compose.data.Game
import xendroid.compose.data.GameFormat

class LiveInviteHandoffTest {
    private fun game(name: String, titleId: String? = "4D5307E6", disc: Int = 0, format: GameFormat = GameFormat.ISO) =
        Game(launchUri = "/games/$name", name = name, format = format, titleId = titleId, discNumber = disc,
            discCount = if (disc > 0) 2 else 0)

    private fun running(titleId: String = "4D5307E6", systemLink: Boolean = true) = LiveP2pBridgeStore.Snapshot(
        pid = 42, updatedAtMs = 0L, p2p = null,
        netplay = NativeNetworkStatus.parseNetplayStatus("""{"network_enabled":true,"network_mode":1,"systemlink_active":$systemLink}"""),
        lastInvite = "", workerRoom = "",
        workerStatus = "", titleId = titleId,
    )

    private fun room(titleId: String? = "4D5307E6") = SystemLink.JoinInvite.WorkerRoom("ABCD", titleId = titleId)
    private fun offer(titleId: String? = "4D5307E6") = SystemLink.JoinInvite.P2pOffer("XDP2O:x", titleId)
    private fun answer(titleId: String? = null) = SystemLink.JoinInvite.P2pAnswer("XDP2A:y", titleId)
    private fun relay() = SystemLink.JoinInvite.RelayRoom("host:1", "ABCD", "4D5307E6")

    private val halo = game("Halo 3")
    private val library = listOf(halo, game("Forza", titleId = "4D53084D"))

    @Test fun sameTitleJoinsTheRunningMatch() {
        assertEquals(InviteHandoff.JoinRunning("4D5307E6"), LiveInviteHandoff.resolve(room(), library, running()))
        // Also without the game in the library: it is running.
        assertEquals(InviteHandoff.JoinRunning("4D5307E6"), LiveInviteHandoff.resolve(offer(), emptyList(), running()))
    }

    @Test fun titleCaseDoesNotMatter() {
        assertEquals(
            InviteHandoff.JoinRunning("4D5307E6"),
            LiveInviteHandoff.resolve(room("4d5307e6"), library, running("4D5307e6")),
        )
        assertEquals(InviteHandoff.Launch(halo, false), LiveInviteHandoff.resolve(room("4d5307e6"), library, null))
    }

    @Test fun anotherTitleReplacesTheRunningMatch() {
        assertEquals(InviteHandoff.Launch(halo, true), LiveInviteHandoff.resolve(room(), library, running("4D53084D")))
    }

    @Test fun aSnapshotWithoutTitleIsNotTheSameGame() {
        assertEquals(InviteHandoff.Launch(halo, true), LiveInviteHandoff.resolve(room(), library, running("")))
    }

    @Test fun aGameStillBootingIsWarnedAbout() {
        assertEquals(InviteHandoff.Launch(halo, true), LiveInviteHandoff.resolve(room(), library, null, emuAlive = true))
        assertEquals(InviteHandoff.Launch(halo, false), LiveInviteHandoff.resolve(room(), library, null, emuAlive = false))
    }

    /** The core reads the switch once, as the game starts: joined in place, nothing would ever connect. */
    @Test fun aGameOpenedWithoutSystemLinkStartsAgain() {
        val off = running(systemLink = false)
        assertEquals(InviteHandoff.Launch(halo, true), LiveInviteHandoff.resolve(room(), library, off))
        assertEquals(InviteHandoff.Launch(halo, true), LiveInviteHandoff.resolve(offer(), library, off))
        assertEquals(InviteHandoff.Launch(halo, true), LiveInviteHandoff.resolve(room(), library, off.copy(netplay = null)))
    }

    @Test fun anOfferWithoutATitleIsForTheOpenMatch() {
        assertEquals(InviteHandoff.JoinRunning("4D5307E6"), LiveInviteHandoff.resolve(offer(null), library, running()))
        assertEquals(InviteHandoff.ChooseGame, LiveInviteHandoff.resolve(offer(null), library, running(systemLink = false)))
        assertEquals(InviteHandoff.ChooseGame, LiveInviteHandoff.resolve(offer(null), library, null))
    }

    @Test fun aStagedRoomIsOnlyForItsGame() {
        val session = StagedP2pWorkerStore.WorkerSession("https://a", "ABCD", "p", "t", "", isHost = false, titleId = "4d5307e6")
        assertTrue(session.isFor("4D5307E6"))
        assertFalse(session.isFor("4D53084D"))
        assertTrue(session.copy(titleId = "").isFor("4D53084D"))
        // Right after the boot the core has no title yet: the one of the game file or the launch tells.
        assertFalse(session.isFor(LiveInviteHandoff.runningTitle(null, "4D53084D", null)))
        assertFalse(session.isFor(LiveInviteHandoff.runningTitle("00000000", null, "4d53084d")))
        assertTrue(session.isFor(LiveInviteHandoff.runningTitle(null, "4D5307E6", "4D53084D")))
    }

    @Test fun theRunningTitleComesFromTheBestSource() {
        assertEquals("4D5307E6", LiveInviteHandoff.runningTitle("4d5307e6", "4D53084D", "4D53084D"))
        assertEquals("4D53084D", LiveInviteHandoff.runningTitle(null, "", "4D53084D"))
        assertEquals(null, LiveInviteHandoff.runningTitle(null, null, null))
    }

    @Test fun aRelayRoomCannotJoinARunningGame() {
        assertEquals(InviteHandoff.Launch(halo, true), LiveInviteHandoff.resolve(relay(), library, running()))
    }

    @Test fun missingGameAndMissingTitle() {
        assertEquals(
            InviteHandoff.NotInLibrary("4D5307E6"),
            LiveInviteHandoff.resolve(room(), emptyList(), null),
        )
        assertEquals(InviteHandoff.ChooseGame, LiveInviteHandoff.resolve(room(null), library, running()))
        assertEquals(InviteHandoff.ChooseGame, LiveInviteHandoff.resolve(room("00000000"), library, null))
    }

    @Test fun theFirstDiscOpens() {
        val two = game("A disc 2", disc = 2)
        val one = game("Z disc 1", disc = 1)
        val update = game("0 update", format = GameFormat.STFS)
        assertEquals(one, LiveInviteHandoff.gameFor("4D5307E6", listOf(two, update, one)))
        // A title that is only a package still opens.
        assertEquals(update, LiveInviteHandoff.gameFor("4d5307e6", listOf(update)))
    }

    @Test fun theMainButtonFollowsTheCase() {
        assertEquals(InvitePrimary.CONNECT_CURRENT, LiveInviteHandoff.primaryFor(InviteHandoff.JoinRunning("4D5307E6")))
        assertEquals(InvitePrimary.JOIN_AND_PLAY, LiveInviteHandoff.primaryFor(InviteHandoff.Launch(halo, true)))
        assertEquals(InvitePrimary.OPEN_HUB, LiveInviteHandoff.primaryFor(InviteHandoff.NotInLibrary("4D5307E6")))
        assertEquals(InvitePrimary.OPEN_HUB, LiveInviteHandoff.primaryFor(InviteHandoff.ChooseGame))
    }

    @Test fun tokensGoStraightOnlyToTheirOwnGame() {
        assertTrue(LiveInviteHandoff.forwardsSilently(answer(), running(), emuAlive = true))
        assertTrue(LiveInviteHandoff.forwardsSilently(answer(), null, emuAlive = true))
        assertTrue(LiveInviteHandoff.forwardsSilently(answer("4d5307e6"), running(), emuAlive = true))
        // An offer drops the open session and shows the address to a stranger: never without asking.
        assertFalse(LiveInviteHandoff.forwardsSilently(offer("4d5307e6"), running(), emuAlive = true))
        assertFalse(LiveInviteHandoff.forwardsSilently(offer(null), running(), emuAlive = true))
        assertFalse(LiveInviteHandoff.forwardsSilently(answer("4D5307E6"), running("4D53084D"), emuAlive = true))
        assertFalse(LiveInviteHandoff.forwardsSilently(answer("4D5307E6"), running(""), emuAlive = true))
        assertFalse(LiveInviteHandoff.forwardsSilently(answer("4D5307E6"), null, emuAlive = true))
        assertFalse(LiveInviteHandoff.forwardsSilently(answer(), running(), emuAlive = false))
        assertFalse(LiveInviteHandoff.forwardsSilently(room(), running(), emuAlive = true))
    }

    /** [dieAfterSaving]: thrown once the room is on disk; [dieOnLaunch]: thrown by the launch. */
    private class Recorder(
        private val roomOk: Boolean = true,
        private val dieAfterSaving: Exception? = null,
        private val dieOnLaunch: Exception? = null,
    ) : InviteEffects {
        val done = mutableListOf<String>()
        var staged = false
        override suspend fun joinWorkerRoom(room: SystemLink.JoinInvite.WorkerRoom): Boolean {
            done += "join ${room.room}"
            staged = roomOk
            dieAfterSaving?.let { throw it }
            return roomOk
        }
        override suspend fun discardRoom() {
            yield()  // Where a cancelled coroutine would stop, were the clean-up not shielded.
            staged = false
        }
        override fun signalRunning(token: String) { done += "signal $token" }
        override fun joinRunningRoom() { done += "running room" }
        override suspend fun launch(game: Game, disablePatches: Boolean) {
            dieOnLaunch?.let { throw it }
            done += "launch ${game.name} $disablePatches"
        }
    }

    private fun perform(
        handoff: InviteHandoff,
        invite: SystemLink.JoinInvite,
        effects: Recorder = Recorder(),
        disable: Boolean = false,
    ): Pair<Boolean, List<String>> =
        runBlocking { LiveInviteHandoff.perform(handoff, invite, disable, effects) } to effects.done

    /** `launch` is the only effect that ends `:emu`, so it must never follow a same-title invite. */
    @Test fun joiningTheRunningMatchNeverLaunches() {
        val here = InviteHandoff.JoinRunning("4D5307E6")
        assertEquals(true to listOf("signal XDP2O:x"), perform(here, offer()))
        assertEquals(true to listOf("signal XDP2A:y"), perform(here, answer("4D5307E6")))
        assertEquals(true to listOf("join ABCD", "running room"), perform(here, room()))
        assertEquals(false to listOf("join ABCD"), perform(here, room(), Recorder(roomOk = false)))
        assertEquals(false to emptyList<String>(), perform(here, relay()))
    }

    @Test fun launchingJoinsTheRoomFirst() {
        val go = InviteHandoff.Launch(halo, replacesRunning = true)
        assertEquals(true to listOf("join ABCD", "launch Halo 3 true"), perform(go, room(), disable = true))
        assertEquals(true to listOf("launch Halo 3 false"), perform(go, offer()))
        assertEquals(true to listOf("launch Halo 3 false"), perform(go, relay()))
    }

    @Test fun aRoomThatCannotBeJoinedKeepsTheOpenMatch() {
        val go = InviteHandoff.Launch(halo, replacesRunning = true)
        assertEquals(false to listOf("join ABCD"), perform(go, room(), Recorder(roomOk = false)))
    }

    @Test fun aRoomIsLeftStagedOnlyForTheGameThatStarted() {
        val go = InviteHandoff.Launch(halo, replacesRunning = false)
        val ok = Recorder().also { perform(go, room(), it) }
        assertTrue(ok.staged)
        val failed = Recorder(dieOnLaunch = IllegalStateException("no activity"))
        assertTrue(runCatching { perform(go, room(), failed) }.exceptionOrNull() is IllegalStateException)
        assertFalse(failed.staged)
    }

    /** Closing the sheet while the room is being written: the file is there, the call never returned. */
    @Test fun aRoomSavedAsTheSheetClosesIsTakenBack() {
        val go = InviteHandoff.Launch(halo, replacesRunning = false)
        val effects = object : InviteEffects by Recorder() {
            var staged = false
            override suspend fun joinWorkerRoom(room: SystemLink.JoinInvite.WorkerRoom): Boolean {
                staged = true
                awaitCancellation()
            }
            override suspend fun discardRoom() { yield(); staged = false }
        }
        runBlocking {
            val job = launch(start = CoroutineStart.UNDISPATCHED) { LiveInviteHandoff.perform(go, room(), false, effects) }
            assertTrue(effects.staged)
            job.cancelAndJoin()
        }
        assertFalse(effects.staged)
    }

    @Test fun theHubCasesStartNothing() {
        assertEquals(false to emptyList<String>(), perform(InviteHandoff.ChooseGame, room(null)))
        assertEquals(false to emptyList<String>(), perform(InviteHandoff.NotInLibrary("4D5307E6"), room()))
    }
}
