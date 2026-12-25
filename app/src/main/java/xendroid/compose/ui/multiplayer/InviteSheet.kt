package xendroid.compose.ui.multiplayer

import android.content.Context
import android.content.Intent
import androidx.annotation.StringRes
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.selection.toggleable
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import xendroid.compose.EmulatorHostActivity
import xendroid.compose.R
import xendroid.compose.core.EmuProcessLink
import xendroid.compose.core.InviteEffects
import xendroid.compose.core.InviteHandoff
import xendroid.compose.core.InvitePrimary
import xendroid.compose.core.LaunchOptions
import xendroid.compose.core.LaunchToken
import xendroid.compose.core.LiveInviteHandoff
import xendroid.compose.core.LiveP2pBridgeStore
import xendroid.compose.core.MultiplayerDesyncGuard
import xendroid.compose.core.P2pSignalingClient
import xendroid.compose.core.StagedP2pWorkerStore
import xendroid.compose.core.SystemLink
import xendroid.compose.data.Game
import xendroid.compose.settings.ConfigStore
import xendroid.compose.ui.design.NoteTone
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdButton
import xendroid.compose.ui.design.XdButtonKind
import xendroid.compose.ui.design.XdKv
import xendroid.compose.ui.design.XdNote
import xendroid.compose.ui.design.XdSheet
import xendroid.compose.ui.design.XdSheetOption
import xendroid.compose.ui.design.XdSwitch
import xendroid.compose.ui.design.focusRing
import xendroid.compose.ui.design.xdRound
import xendroid.compose.ui.library.GameLibraryViewModel
import xendroid.compose.ui.library.LibraryUiState

/** What the sheet shows. */
data class InviteSheetState(
    val invite: SystemLink.JoinInvite,
    /** Null while the library and the game process are being read. */
    val handoff: InviteHandoff?,
    val gameName: String? = null,
    /** Enabled patches that may desync; empty when the check found none. */
    val desyncPatches: List<String> = emptyList(),
    /** The check is still running: joining now would skip the patch choice. */
    val checking: Boolean = false,
    val disablePatches: Boolean = false,
    val busy: Boolean = false,
    @StringRes val error: Int? = null,
)

/**
 * The sheet for a `xendroid://join` invite. It reads the library and the running game, and does
 * what [LiveInviteHandoff.perform] decides; [applyConfig] saves the invite's network settings
 * before a launch.
 */
@Composable
fun InviteSheetHost(
    invite: SystemLink.JoinInvite,
    library: GameLibraryViewModel?,
    applyConfig: (SystemLink.JoinInvite) -> Unit,
    onOpenHub: (SystemLink.JoinInvite) -> Unit,
    onDismiss: () -> Unit,
) {
    // A newer invite starts over and cancels what the previous one was doing.
    key(invite) { InviteSession(invite, library, applyConfig, onOpenHub, onDismiss) }
}

@Composable
private fun InviteSession(
    invite: SystemLink.JoinInvite,
    library: GameLibraryViewModel?,
    applyConfig: (SystemLink.JoinInvite) -> Unit,
    onOpenHub: (SystemLink.JoinInvite) -> Unit,
    onDismiss: () -> Unit,
) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val libraryState = library?.state?.collectAsStateWithLifecycle()?.value
    val games: List<Game>? = when (libraryState) {
        null, LibraryUiState.Loading -> null
        is LibraryUiState.Loaded -> libraryState.games
        else -> emptyList()
    }

    var handoff by remember { mutableStateOf<InviteHandoff?>(null) }
    var busy by remember { mutableStateOf(false) }
    var error by remember { mutableStateOf<Int?>(null) }
    LaunchedEffect(games) {
        if (games != null && !busy) handoff = probe(context, invite, games)
    }

    val current = handoff
    val game = when (current) {
        is InviteHandoff.Launch -> current.game
        is InviteHandoff.JoinRunning -> games?.let { LiveInviteHandoff.gameFor(current.titleId, it) }
        else -> null
    }
    var report by remember(game) { mutableStateOf<MultiplayerDesyncGuard.DesyncReport?>(null) }
    var checked by remember(game) { mutableStateOf(false) }
    LaunchedEffect(game) {
        report = game?.let { MultiplayerDesyncGuard.inspect(context, it) }
        checked = true
    }
    var disablePatches by remember(report) { mutableStateOf(report?.hasPatchWarning == true) }

    val effects = object : InviteEffects {
        /** This invite's room may be on disk. Set before it is written: a cancelled save still ends. */
        private var staged = false

        override suspend fun joinWorkerRoom(room: SystemLink.JoinInvite.WorkerRoom): Boolean {
            val failure = stageWorkerRoom(context, room) { staged = true }
            error = failure
            return failure == null
        }

        override suspend fun discardRoom() {
            if (staged) withContext(Dispatchers.IO) { StagedP2pWorkerStore.clear(context) }
            staged = false
        }

        override fun signalRunning(token: String) = sendToGame(context, EmulatorHostActivity.ACTION_APPLY_P2P_SIGNAL) {
            putExtra(EmulatorHostActivity.EXTRA_P2P_SIGNAL, token)
        }

        override fun joinRunningRoom() = sendToGame(context, LiveInviteHandoff.ACTION_JOIN_WORKER_ROOM) {}

        override suspend fun launch(game: Game, disablePatches: Boolean) {
            val vm = checkNotNull(library)
            withContext(Dispatchers.IO) { applyConfig(invite) }
            val args = if (disablePatches) vm.launchArgs(LaunchOptions(noPatches = true)) else emptyList()
            EmuProcessLink.killStaleEmu(context)
            // A killed game never cleared its room, and the new one would rejoin it.
            if (invite !is SystemLink.JoinInvite.WorkerRoom) StagedP2pWorkerStore.clear(context)
            context.startActivity(vm.buildLaunchIntent(game, args))
        }
    }

    InviteSheet(
        state = InviteSheetState(
            invite = invite,
            handoff = current,
            gameName = game?.name,
            desyncPatches = report?.flaggedPatches.orEmpty(),
            checking = game != null && !checked,
            disablePatches = disablePatches,
            busy = busy,
            error = error,
        ),
        onDisablePatchesChange = { disablePatches = it },
        onPrimary = primary@{
            val shown = handoff ?: return@primary
            val list = games ?: return@primary
            if (busy) return@primary
            busy = true
            error = null
            scope.launch {
                // The game may have opened, finished booting or closed since the sheet was drawn.
                val fresh = probe(context, invite, list)
                if (fresh != shown) {
                    handoff = fresh
                    error = R.string.invite_changed
                    busy = false
                    return@launch
                }
                val done = try {
                    LiveInviteHandoff.perform(fresh, invite, disablePatches, effects)
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    error = R.string.invite_launch_failed
                    false
                }
                busy = false
                if (done) onDismiss()
            }
        },
        onConfigure = {
            onDismiss()
            onOpenHub(invite)
        },
        onDismiss = onDismiss,
    )
}

@Composable
fun InviteSheet(
    state: InviteSheetState,
    onDisablePatchesChange: (Boolean) -> Unit,
    onPrimary: () -> Unit,
    onConfigure: () -> Unit,
    onDismiss: () -> Unit,
) {
    val invite = state.invite
    val handoff = state.handoff
    XdSheet(
        onDismiss = onDismiss,
        title = stringResource(R.string.invite_title),
        subtitle = state.gameName ?: invite.titleId,
        actions = {
            val kind = handoff?.let(LiveInviteHandoff::primaryFor)
            if (kind != InvitePrimary.OPEN_HUB) {
                XdButton(
                    stringResource(R.string.invite_configure), onConfigure,
                    Modifier.heightIn(min = 48.dp), kind = XdButtonKind.GHOST,
                )
            }
            if (kind != null) {
                val enabled = !state.busy && !state.checking
                val focus = remember { FocusRequester() }
                if (Xd.colors.controller) {
                    LaunchedEffect(kind, enabled) {
                        if (!enabled) return@LaunchedEffect
                        withFrameNanos { }
                        runCatching { focus.requestFocus() }
                    }
                }
                XdButton(
                    text = stringResource(
                        when (kind) {
                            InvitePrimary.CONNECT_CURRENT -> R.string.invite_connect_current
                            InvitePrimary.JOIN_AND_PLAY -> R.string.invite_join_play
                            InvitePrimary.OPEN_HUB -> R.string.invite_open_hub
                        }
                    ),
                    onClick = if (kind == InvitePrimary.OPEN_HUB) onConfigure else onPrimary,
                    modifier = Modifier.focusRequester(focus).heightIn(min = 48.dp),
                    kind = XdButtonKind.PRIMARY,
                    enabled = enabled,
                )
            }
        },
    ) {
        Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            XdKv(inviteRows(invite))
            val live = Modifier.semantics { liveRegion = LiveRegionMode.Polite }
            when (handoff) {
                null -> XdNote(stringResource(R.string.invite_checking))
                is InviteHandoff.JoinRunning -> {
                    XdNote(stringResource(R.string.invite_same_game), tone = NoteTone.INFO)
                    if (state.desyncPatches.isNotEmpty()) {
                        XdNote(
                            stringResource(R.string.invite_running_patches, state.desyncPatches.joinToString(", ")),
                            tone = NoteTone.WARN,
                        )
                    }
                }
                is InviteHandoff.Launch -> {
                    if (handoff.replacesRunning) {
                        XdNote(stringResource(R.string.invite_replaces), tone = NoteTone.WARN)
                        if (invite is SystemLink.JoinInvite.RelayRoom) {
                            XdNote(stringResource(R.string.invite_relay_restart))
                        }
                    }
                    if (state.desyncPatches.isNotEmpty()) {
                        XdSheetOption(
                            title = stringResource(R.string.invite_patches_off),
                            subtitle = stringResource(R.string.invite_patches_why, state.desyncPatches.joinToString(", ")),
                            modifier = Modifier
                                .focusRing(xdRound(12.dp))
                                .toggleable(
                                    value = state.disablePatches,
                                    role = Role.Switch,
                                    onValueChange = onDisablePatchesChange,
                                )
                                .heightIn(min = 48.dp),
                            control = { XdSwitch(state.disablePatches, onCheckedChange = null) },
                        )
                    }
                }
                is InviteHandoff.NotInLibrary ->
                    XdNote(stringResource(R.string.invite_not_installed, handoff.titleId), tone = NoteTone.WARN)
                InviteHandoff.ChooseGame -> XdNote(stringResource(R.string.invite_no_title), tone = NoteTone.INFO)
            }
            if (state.busy) XdNote(stringResource(R.string.invite_working), live, NoteTone.INFO)
            state.error?.let { XdNote(stringResource(it), live, NoteTone.ERROR) }
        }
    }
}

/** What the link carries, with the server it points at so the player can see it before joining. */
@Composable
private fun inviteRows(invite: SystemLink.JoinInvite): List<Pair<String, String>> {
    val kind = stringResource(R.string.invite_row_invite)
    val server = stringResource(R.string.invite_row_server)
    return when (invite) {
        is SystemLink.JoinInvite.P2pOffer -> listOf(kind to stringResource(R.string.invite_kind_offer))
        is SystemLink.JoinInvite.P2pAnswer -> listOf(kind to stringResource(R.string.invite_kind_answer))
        is SystemLink.JoinInvite.WorkerRoom -> listOfNotNull(
            kind to stringResource(R.string.invite_kind_room, invite.room),
            invite.signalingUrl?.let { server to it },
        )
        is SystemLink.JoinInvite.RelayRoom -> listOf(
            kind to stringResource(R.string.invite_kind_relay, invite.room),
            server to invite.relay,
        )
    }
}

private suspend fun probe(context: Context, invite: SystemLink.JoinInvite, games: List<Game>): InviteHandoff =
    withContext(Dispatchers.IO) {
        LiveInviteHandoff.resolve(
            invite, games,
            running = LiveP2pBridgeStore.readRunning(context),
            emuAlive = LiveP2pBridgeStore.isEmuRunning(context),
        )
    }

/** Joins the Worker room and stages the session for `:emu` ([onSaving] just before); returns the message of a failure. */
@StringRes
private suspend fun stageWorkerRoom(context: Context, invite: SystemLink.JoinInvite.WorkerRoom, onSaving: () -> Unit): Int? {
    val (server, mac, hasIpv6) = withContext(Dispatchers.IO) {
        val url = invite.signalingUrl?.trim()?.takeIf { it.isNotEmpty() } ?: runCatching {
            val handle = ConfigStore(context.applicationContext).openLiveSnapshot()
            try {
                handle.getString(SystemLink.SECTION, SystemLink.SIGNALING_URL)?.trim()?.trim('"')
            } finally {
                handle.closeDiscard()
            }
        }.getOrNull().orEmpty()
        Triple(url, SystemLink.macAddress(context), SystemLink.collectLocalInterfaceAddresses().any { it.isIpv6 })
    }
    if (server.isEmpty()) return R.string.invite_no_server
    val joined = P2pSignalingClient().joinRoom(
        baseUrl = server,
        roomCode = invite.room,
        mac = mac,
        titleId = invite.titleId,
        natType = "unknown",
        hasIpv6 = hasIpv6,
    ).getOrNull() ?: return R.string.invite_join_failed
    withContext(Dispatchers.IO) {
        onSaving()
        StagedP2pWorkerStore.save(
            context,
            StagedP2pWorkerStore.WorkerSession(
                baseUrl = server,
                room = invite.room,
                peerId = joined.peerId,
                token = joined.token,
                virtualIp = joined.virtualIp,
                isHost = false,
                titleId = invite.titleId.orEmpty(),
            ),
        )
    }
    return null
}

private fun sendToGame(context: Context, action: String, extras: Intent.() -> Unit) {
    context.startActivity(
        Intent(context, EmulatorHostActivity::class.java).apply {
            this.action = action
            extras()
            putExtra(EmulatorHostActivity.EXTRA_LAUNCH_TOKEN, LaunchToken.get(context.filesDir))
            addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_NEW_TASK)
        }
    )
}
