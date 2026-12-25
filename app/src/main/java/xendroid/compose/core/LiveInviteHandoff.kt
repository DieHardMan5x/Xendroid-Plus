package xendroid.compose.core

import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.withContext
import xendroid.compose.data.Game
import xendroid.compose.data.GameFormat

/** Where a `xendroid://join` invite leads, given the library and the game that is running. */
sealed interface InviteHandoff {
    /** The invite's title is already open with System Link on: it joins in place, `:emu` is not touched. */
    data class JoinRunning(val titleId: String) : InviteHandoff

    /** [replacesRunning]: another match is open (or still starting) and will be closed. */
    data class Launch(val game: Game, val replacesRunning: Boolean) : InviteHandoff

    data class NotInLibrary(val titleId: String) : InviteHandoff

    /** The invite names no title, so the player picks the game in the hub. */
    data object ChooseGame : InviteHandoff
}

/** What the invite sheet's main button does. */
enum class InvitePrimary { CONNECT_CURRENT, JOIN_AND_PLAY, OPEN_HUB }

/** The side effects of accepting an invite; the sheet implements them, the tests record them. */
interface InviteEffects {
    /** Joins the Worker room and stages it for `:emu`; false when that failed. */
    suspend fun joinWorkerRoom(room: SystemLink.JoinInvite.WorkerRoom): Boolean

    /** Takes back the room [joinWorkerRoom] staged, if it got that far: no other game may find it. */
    suspend fun discardRoom()

    /** Hands a P2P token to the running game and brings it to the front. */
    fun signalRunning(token: String)

    /** Tells the running game to take the staged Worker room and brings it to the front. */
    fun joinRunningRoom()

    /** Saves the invite's network settings and starts [game], closing any other match. */
    suspend fun launch(game: Game, disablePatches: Boolean)
}

object LiveInviteHandoff {
    /** `:emu` action: the running game joins the room in [StagedP2pWorkerStore]. Needs the [LaunchToken]. */
    const val ACTION_JOIN_WORKER_ROOM = "xendroid.intent.action.JOIN_P2P_ROOM"

    /**
     * The title `:emu` is running, from the best source to the last: the core's own, the one read
     * from the game file, the launch's. The core only knows its title some time after the boot.
     */
    fun runningTitle(vararg sources: String?): String? = sources.firstNotNullOfOrNull(SystemLink::normalizeTitleId)

    /**
     * [emuAlive] covers a game process that has no usable bridge yet (still booting, or a stale
     * file): launching over it must still warn.
     */
    fun resolve(
        invite: SystemLink.JoinInvite,
        library: List<Game>,
        running: LiveP2pBridgeStore.Snapshot?,
        emuAlive: Boolean = running != null,
    ): InviteHandoff {
        // The core reads System Link's switch and a relay room once, as the game starts: a game opened
        // without the switch, and any game for a relay room, has to start again.
        val joinable = SystemLink.normalizeTitleId(running?.titleId)?.takeIf {
            invite !is SystemLink.JoinInvite.RelayRoom && running?.netplay?.systemlinkActive == true
        }
        val titleId = SystemLink.normalizeTitleId(invite.titleId)
            // An offer without a title is for the match that is open, if there is one.
            ?: return if (invite is SystemLink.JoinInvite.P2pOffer && joinable != null) InviteHandoff.JoinRunning(joinable)
            else InviteHandoff.ChooseGame
        if (joinable == titleId) return InviteHandoff.JoinRunning(titleId)
        val game = gameFor(titleId, library) ?: return InviteHandoff.NotInLibrary(titleId)
        return InviteHandoff.Launch(game, replacesRunning = emuAlive || running != null)
    }

    /**
     * The file the library opens for [titleId]: the first disc, in the order of
     * `GameLibraryViewModel.discsOfTitle`. A package (STFS) only when there is nothing else,
     * since updates and add-ons share the title id.
     */
    fun gameFor(titleId: String, library: List<Game>): Game? {
        val mine = library.filter { SystemLink.normalizeTitleId(it.titleId) == titleId.uppercase() }
        return mine.filter { it.format != GameFormat.STFS }.ifEmpty { mine }
            .minWithOrNull(
                compareBy<Game>({ if (it.discNumber > 0) it.discNumber else Int.MAX_VALUE }, { it.name.lowercase() }),
            )
    }

    fun primaryFor(handoff: InviteHandoff): InvitePrimary = when (handoff) {
        is InviteHandoff.JoinRunning -> InvitePrimary.CONNECT_CURRENT
        is InviteHandoff.Launch -> InvitePrimary.JOIN_AND_PLAY
        is InviteHandoff.NotInLibrary, InviteHandoff.ChooseGame -> InvitePrimary.OPEN_HUB
    }

    /**
     * Whether a P2P token may go straight to the running game without asking: only the answer to
     * this game's own offer. An offer drops the players already connected and shows this device's
     * address to whoever made the link, so the sheet asks first. An answer that names a title goes
     * only to that title.
     */
    fun forwardsSilently(
        invite: SystemLink.JoinInvite,
        running: LiveP2pBridgeStore.Snapshot?,
        emuAlive: Boolean,
    ): Boolean {
        if (invite !is SystemLink.JoinInvite.P2pAnswer || !emuAlive) return false
        val wanted = SystemLink.normalizeTitleId(invite.titleId) ?: return true
        return SystemLink.normalizeTitleId(running?.titleId) == wanted
    }

    /**
     * Does what the main button promised; false when nothing was started (the sheet stays). Short of
     * that, failed or cancelled at any point, no room is left staged.
     */
    suspend fun perform(
        handoff: InviteHandoff,
        invite: SystemLink.JoinInvite,
        disablePatches: Boolean,
        effects: InviteEffects,
    ): Boolean {
        var started = false
        try {
            started = start(handoff, invite, disablePatches, effects)
            return started
        } finally {
            if (!started) withContext(NonCancellable) { effects.discardRoom() }
        }
    }

    private suspend fun start(
        handoff: InviteHandoff,
        invite: SystemLink.JoinInvite,
        disablePatches: Boolean,
        effects: InviteEffects,
    ): Boolean = when (handoff) {
        is InviteHandoff.JoinRunning -> when (invite) {
            is SystemLink.JoinInvite.P2pOffer -> { effects.signalRunning(invite.invite); true }
            is SystemLink.JoinInvite.P2pAnswer -> { effects.signalRunning(invite.invite); true }
            is SystemLink.JoinInvite.WorkerRoom ->
                effects.joinWorkerRoom(invite).also { if (it) effects.joinRunningRoom() }
            is SystemLink.JoinInvite.RelayRoom -> false
        }
        is InviteHandoff.Launch ->
            // The room is joined first: a dead server must not cost the player the open match.
            if (invite is SystemLink.JoinInvite.WorkerRoom && !effects.joinWorkerRoom(invite)) {
                false
            } else {
                effects.launch(handoff.game, disablePatches)
                true
            }
        is InviteHandoff.NotInLibrary, InviteHandoff.ChooseGame -> false
    }
}
