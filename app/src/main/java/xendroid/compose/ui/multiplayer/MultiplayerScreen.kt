package xendroid.compose.ui.multiplayer

import android.app.Activity
import android.app.ActivityManager
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.ContextWrapper
import android.content.Intent
import android.util.Log
import android.view.WindowManager
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.consumeWindowInsets
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.ime
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.layout.layout
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.offset
import androidx.core.content.getSystemService
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.repeatOnLifecycle
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import xendroid.compose.EmulatorHostActivity
import xendroid.compose.R
import xendroid.compose.core.EmulatorRuntime
import xendroid.compose.core.LaunchToken
import xendroid.compose.core.LiveP2pBridgeStore
import xendroid.compose.core.LiveProfileIdentity
import xendroid.compose.core.MultiplayerDesyncGuard
import xendroid.compose.core.NatProbeResult
import xendroid.compose.core.P2pSignalingClient
import xendroid.compose.core.StagedP2pInviteStore
import xendroid.compose.core.StagedP2pWorkerStore
import xendroid.compose.core.SystemLink
import xendroid.compose.core.XeniaWebServicesClient
import xendroid.compose.data.Game
import xendroid.compose.settings.ConfigValueShape
import xendroid.compose.settings.Setting
import xendroid.compose.settings.SettingsSchema
import xendroid.compose.settings.SettingsViewModel
import xendroid.compose.ui.design.LocalXdToast
import xendroid.compose.ui.design.NoteTone
import xendroid.compose.ui.design.XdArea
import xendroid.compose.ui.design.XdButton
import xendroid.compose.ui.design.XdButtonKind
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdNote
import xendroid.compose.ui.design.XdSection
import xendroid.compose.ui.design.XdSectionedScreen
import xendroid.compose.ui.design.XdSheet
import xendroid.compose.ui.design.XdSheetOption
import xendroid.compose.ui.design.XdSwitch

/** Section names that routes are built with; [MultiplayerTabs.resolve] maps them to the three tabs. */
object MultiplayerSections {
    const val LIVE = "live"
    const val P2P = "p2p"
    const val LOBBIES = "lobbies"
    const val LAN = "lan"
    const val DIAGNOSTICS = "diagnostics"
}

@Composable
fun MultiplayerScreen(
    settingsVm: SettingsViewModel,
    games: List<Game>,
    onBack: () -> Unit,
    onPlayGame: (Game, Boolean) -> Unit,
    initialTab: String? = null,
    initialRoom: String? = null,
    initialRelay: String? = null,
    initialTitleId: String? = null,
    initialInvite: String? = null,
    initialSignalingUrl: String? = null,
    /** Who signs in as P1, for the Live tab's identity strip. */
    profile: HubProfile? = null,
    /** Opens a game without its patches for this session only; null hides that choice. */
    onPlayWithoutPatches: ((Game) -> Unit)? = null,
    webServicesClient: XeniaWebServicesClient = remember { XeniaWebServicesClient() },
) {
    val context = LocalContext.current
    val toast = LocalXdToast.current
    val scope = rememberCoroutineScope()
    val values by settingsVm.values.collectAsStateWithLifecycle()
    val ready by settingsVm.ready.collectAsStateWithLifecycle()

    val owner = LocalLifecycleOwner.current
    DisposableEffect(owner) {
        val observer = LifecycleEventObserver { _, e ->
            when (e) {
                Lifecycle.Event.ON_PAUSE -> settingsVm.flush()
                Lifecycle.Event.ON_RESUME -> settingsVm.onResume()
                else -> Unit
            }
        }
        owner.lifecycle.addObserver(observer)
        onDispose { owner.lifecycle.removeObserver(observer); settingsVm.flush() }
    }

    fun rawOf(key: String): String {
        val setting = SettingsSchema.byKey[key] ?: return ""
        return values[key]?.raw ?: settingsVm.defaultRaw(setting)
    }

    fun boolOf(key: String): Boolean {
        val setting = SettingsSchema.byKey[key] as? Setting.Bool ?: return false
        return ConfigValueShape.parseBool(rawOf(key), setting.default)
    }

    fun intOf(key: String): Int {
        val setting = SettingsSchema.byKey[key] as? Setting.IntRange ?: return 0
        return ConfigValueShape.parseInt(rawOf(key), setting.default).coerceIn(setting.min, setting.max)
    }

    fun setBool(key: String, value: Boolean) {
        val setting = SettingsSchema.byKey[key] as? Setting.Bool ?: return
        settingsVm.onBoolChanged(setting, value)
    }

    fun setInt(key: String, value: Int) {
        val setting = SettingsSchema.byKey[key] as? Setting.IntRange ?: return
        settingsVm.onIntChanged(setting, value.coerceIn(setting.min, setting.max))
    }

    fun setList(key: String, value: String) {
        val setting = SettingsSchema.byKey[key] as? Setting.ListChoice ?: return
        settingsVm.onListChanged(setting, value)
    }

    fun setText(key: String, value: String) {
        val setting = SettingsSchema.byKey[key] as? Setting.Text ?: return
        settingsVm.onTextChanged(setting, value)
    }

    fun enableSystemLinkConfig(mode: String? = null, flush: Boolean = true) {
        setBool("Kernel|network_enabled", true)
        setBool("Network|systemlink", true)
        if (rawOf("Live|network_mode") == "0") setList("Live|network_mode", "1")
        if (mode != null) setList("Network|systemlink_mode", mode)
        if (flush) settingsVm.flush()
    }

    var section by rememberSaveable { mutableStateOf(MultiplayerTabs.resolve(initialTab).id) }
    var liveAdvancedOpen by rememberSaveable { mutableStateOf(false) }
    var manualOpen by rememberSaveable { mutableStateOf(false) }
    var linkAdvancedOpen by rememberSaveable { mutableStateOf(!initialRoom.isNullOrBlank()) }
    var filterTitleId by rememberSaveable { mutableStateOf(SystemLink.normalizeTitleId(initialTitleId)) }
    var tokenInput by rememberSaveable { mutableStateOf(initialInvite ?: StagedP2pInviteStore.peek(context).orEmpty()) }

    // Apply deep-link parameters once when supplied
    LaunchedEffect(initialTab, initialRoom, initialRelay, initialInvite, initialSignalingUrl, initialTitleId, ready) {
        if (!ready) return@LaunchedEffect
        initialTab?.takeIf { it.isNotBlank() }?.let { section = MultiplayerTabs.resolve(it).id }
        initialTitleId?.let { filterTitleId = SystemLink.normalizeTitleId(it) }
        if (!initialInvite.isNullOrBlank() && SystemLink.isValidP2pToken(initialInvite)) {
            tokenInput = initialInvite
            StagedP2pInviteStore.stage(context, initialInvite)
            enableSystemLinkConfig("p2p")
        }
        if (!initialSignalingUrl.isNullOrBlank()) {
            setText("Network|systemlink_signaling_url", initialSignalingUrl.trim())
        }
        if (!initialRoom.isNullOrBlank()) {
            setText("Network|systemlink_room", SystemLink.normalizeRoomCode(initialRoom))
            if (!initialRelay.isNullOrBlank()) {
                setText("Network|systemlink_relay", initialRelay.trim())
                enableSystemLinkConfig("relay")
            } else {
                enableSystemLinkConfig("p2p")
            }
        }
    }

    val signalingClient = remember { P2pSignalingClient() }

    val gamesByTitle = remember(games) {
        games.filter { !it.titleId.isNullOrBlank() }
            .groupBy { it.titleId!!.uppercase() }
            .mapValues { it.value.first() }
    }

    // Lobbies state
    var lobbiesLoading by remember { mutableStateOf(false) }
    var lobbiesError by remember { mutableStateOf<String?>(null) }
    var lobbies by remember { mutableStateOf<List<XeniaWebServicesClient.LiveTitleSessions>>(emptyList()) }

    val apiAddress = rawOf("Live|api_address").trim().trim('"').ifBlank { SystemLink.DEFAULT_API_ADDRESS }
    fun refreshLobbies(force: Boolean = true) {
        if (lobbiesLoading) return
        lobbiesLoading = true
        lobbiesError = null
        scope.launch {
            val res = webServicesClient.fetchSessions(apiAddress, forceRefresh = force)
            lobbiesLoading = false
            res.onSuccess { lobbies = it }
                .onFailure { lobbiesError = it.message ?: context.getString(R.string.mp_lobbies_unknown_reason) }
        }
    }

    val liveTab = section == MultiplayerTab.LIVE.id
    val linkTab = section == MultiplayerTab.SYSTEM_LINK.id
    val networkTab = section == MultiplayerTab.NETWORK.id

    // Nothing is asked while the server settings are open: the address is being typed there.
    var ping by remember(apiAddress) { mutableStateOf<ServerPing?>(null) }
    var roomsFetchedAt by remember(apiAddress) { mutableStateOf<Long?>(null) }
    LaunchedEffect(apiAddress) {
        lobbies = emptyList()
        lobbiesError = null
    }
    LaunchedEffect(liveTab, apiAddress, ready, liveAdvancedOpen, owner) {
        if (!liveTab || !ready || liveAdvancedOpen) return@LaunchedEffect
        owner.lifecycle.repeatOnLifecycle(Lifecycle.State.RESUMED) {
            while (isActive) {
                val interval = XeniaWebServicesClient.LIBRARY_STATS_INTERVAL_MS
                delay(MultiplayerTabs.roomsDueInMs(System.currentTimeMillis(), roomsFetchedAt, interval))
                refreshLobbies(force = false)
                roomsFetchedAt = System.currentTimeMillis()
                if (ping == null) {
                    ping = webServicesClient.testConnection(apiAddress).fold(
                        onSuccess = { ServerPing(online = true, rttMs = it.rttMs) },
                        onFailure = { ServerPing(online = false) },
                    )
                }
                delay(interval)
            }
        }
    }

    // NAT probe state
    var natProbing by remember { mutableStateOf(false) }
    var natResult by remember { mutableStateOf<NatProbeResult?>(null) }
    var natError by remember { mutableStateOf<String?>(null) }

    fun runNatProbe() {
        if (natProbing) return
        natProbing = true
        natError = null
        val stunServer = rawOf("Network|systemlink_stun_server").trim().trim('"')
        scope.launch {
            val result = withContext(Dispatchers.IO) {
                runCatching { EmulatorRuntime.probeNatOffMain(context, stunServer) }
            }
            natProbing = false
            result.onSuccess { res ->
                if (res != null) natResult = res else natError = context.getString(R.string.mp_nat_unavailable)
            }.onFailure {
                // The exception's words are English and for the log, not for the card.
                Log.w("Multiplayer", "NAT probe failed", it)
                natError = context.getString(R.string.mp_nat_failed)
            }
        }
    }

    // Desync guard state
    val inspectableGames = remember(games) {
        games.filter { SystemLink.normalizeTitleId(it.titleId) != null }.sortedBy { it.name.lowercase() }
    }
    var guardGameKey by rememberSaveable {
        mutableStateOf(
            filterTitleId?.let { tid -> inspectableGames.firstOrNull { it.titleId.equals(tid, true) }?.stableId }
                ?: inspectableGames.firstOrNull()?.stableId
        )
    }
    val guardGame = inspectableGames.firstOrNull { it.stableId == guardGameKey } ?: inspectableGames.firstOrNull()
    var desyncReport by remember { mutableStateOf<MultiplayerDesyncGuard.DesyncReport?>(null) }
    LaunchedEffect(guardGame?.stableId, section) {
        if (section == MultiplayerTab.NETWORK.id && guardGame != null) {
            desyncReport = MultiplayerDesyncGuard.inspect(context, guardGame)
        }
    }

    // P2P & Worker state
    var workerRoomActive by rememberSaveable { mutableStateOf<String?>(null) }
    var workerPeerToken by rememberSaveable { mutableStateOf<String?>(null) }
    var workerStatus by remember { mutableStateOf<Pair<NoteTone, String>?>(null) }
    var workerSinceSeq by remember { mutableLongStateOf(0L) }
    var workerBusy by remember { mutableStateOf(false) }
    var workerPeers by remember { mutableStateOf<List<P2pSignalingClient.PeerSummary>>(emptyList()) }
    var selectedP2pGameKey by rememberSaveable {
        mutableStateOf(
            filterTitleId?.let { tid -> inspectableGames.firstOrNull { it.titleId.equals(tid, true) }?.stableId }
                ?: inspectableGames.firstOrNull()?.stableId
        )
    }
    val selectedP2pGame = inspectableGames.firstOrNull { it.stableId == selectedP2pGameKey }
        ?: filterTitleId?.let { gamesByTitle[it] }
        ?: guardGame
    var liveBridge by remember { mutableStateOf<LiveP2pBridgeStore.Snapshot?>(null) }
    var emuRunning by remember { mutableStateOf(false) }
    var previewOffer by rememberSaveable { mutableStateOf<String?>(null) }
    var previewGenerating by remember { mutableStateOf(false) }
    var previewError by remember { mutableStateOf<String?>(null) }

    // Xbox Live connection test state
    var liveTesting by remember { mutableStateOf(false) }
    var liveTestStatus by remember { mutableStateOf<Pair<NoteTone, String>?>(null) }

    var inviteError by rememberSaveable { mutableStateOf<String?>(null) }
    var linkPickerOpen by rememberSaveable { mutableStateOf(false) }
    var guardPickerOpen by rememberSaveable { mutableStateOf(false) }

    val signalingUrl = rawOf("Network|systemlink_signaling_url").trim().trim('"')
    // The running game's bridge and the Worker are only asked while their tab is on screen.
    LaunchedEffect(linkTab, owner) {
        if (!linkTab) return@LaunchedEffect
        owner.lifecycle.repeatOnLifecycle(Lifecycle.State.RESUMED) {
            while (isActive) {
                val (running, bridge) = withContext(Dispatchers.IO) {
                    isEmuProcessRunning(context) to LiveP2pBridgeStore.readIfEmuAlive(context)
                }
                emuRunning = running
                liveBridge = bridge
                delay(2000L)
            }
        }
    }
    LaunchedEffect(workerRoomActive, workerPeerToken, signalingUrl, linkTab, owner) {
        val room = workerRoomActive ?: return@LaunchedEffect
        val token = workerPeerToken ?: return@LaunchedEffect
        if (!linkTab || signalingUrl.isBlank()) return@LaunchedEffect
        owner.lifecycle.repeatOnLifecycle(Lifecycle.State.RESUMED) {
            while (isActive) {
                val (runningInEmu, staged) = withContext(Dispatchers.IO) {
                    isEmuProcessRunning(context) to StagedP2pWorkerStore.load(context)
                }
                if (staged == null) {
                    workerRoomActive = null
                    workerPeerToken = null
                    workerPeers = emptyList()
                    workerStatus = null
                    break
                }
                if (!runningInEmu) {
                    signalingClient.poll(signalingUrl, room, token, workerSinceSeq).onSuccess { poll ->
                        workerSinceSeq = poll.seq
                        workerPeers = poll.peers
                        for (sig in poll.signals) {
                            if (SystemLink.isValidP2pToken(sig.sdp)) {
                                tokenInput = sig.sdp
                                StagedP2pInviteStore.stage(context, sig.sdp)
                            }
                        }
                    }
                }
                delay(2500L)
            }
        }
    }

    fun createWorkerRoom() {
        if (signalingUrl.isBlank()) {
            workerStatus = NoteTone.WARN to context.getString(R.string.mp_p2p_worker_missing_url)
        } else {
            workerBusy = true
            scope.launch {
                val mac = withContext(Dispatchers.IO) { SystemLink.macAddress(context) }
                val hasV6 = withContext(Dispatchers.IO) {
                    SystemLink.collectLocalInterfaceAddresses().any { it.isIpv6 }
                }
                val res = signalingClient.createRoom(
                    baseUrl = signalingUrl,
                    mac = mac,
                    titleId = selectedP2pGame?.titleId ?: filterTitleId,
                    natType = natResult?.natType ?: "unknown",
                    hasIpv6 = hasV6,
                )
                workerBusy = false
                res.onSuccess { created ->
                    workerRoomActive = created.room
                    workerPeerToken = created.token
                    workerSinceSeq = 0L
                    StagedP2pWorkerStore.save(
                        context,
                        StagedP2pWorkerStore.WorkerSession(
                            baseUrl = signalingUrl,
                            room = created.room,
                            peerId = created.peerId,
                            token = created.token,
                            virtualIp = created.virtualIp,
                            isHost = true,
                            // No title: a room made here is for the game opened next, whichever is picked by then.
                        ),
                    )
                    setText("Network|systemlink_room", created.room)
                    enableSystemLinkConfig("p2p")
                    workerStatus = NoteTone.INFO to context.getString(
                        R.string.mp_p2p_worker_room_ready,
                        created.room,
                        created.virtualIp,
                    )
                }.onFailure { err ->
                    workerStatus = NoteTone.WARN to context.getString(
                        R.string.mp_p2p_worker_err,
                        err.message ?: "error",
                    )
                }
            }
        }
    }

    fun joinWorkerRoom(
        url: String = signalingUrl,
        code: String = rawOf("Network|systemlink_room"),
    ) {
        val normRoom = SystemLink.normalizeRoomCode(code)
        if (url.isBlank()) {
            workerStatus = NoteTone.WARN to context.getString(R.string.mp_p2p_worker_missing_url)
        } else if (normRoom.length < 4) {
            workerStatus = NoteTone.WARN to context.getString(R.string.mp_room_missing)
        } else {
            workerBusy = true
            scope.launch {
                val mac = withContext(Dispatchers.IO) { SystemLink.macAddress(context) }
                val hasV6 = withContext(Dispatchers.IO) {
                    SystemLink.collectLocalInterfaceAddresses().any { it.isIpv6 }
                }
                val res = signalingClient.joinRoom(
                    baseUrl = url,
                    roomCode = normRoom,
                    mac = mac,
                    titleId = selectedP2pGame?.titleId ?: filterTitleId,
                    natType = natResult?.natType ?: "unknown",
                    hasIpv6 = hasV6,
                )
                workerBusy = false
                res.onSuccess { joined ->
                    workerRoomActive = normRoom
                    workerPeerToken = joined.token
                    workerSinceSeq = 0L
                    workerPeers = joined.peers
                    StagedP2pWorkerStore.save(
                        context,
                        StagedP2pWorkerStore.WorkerSession(
                            baseUrl = url,
                            room = normRoom,
                            peerId = joined.peerId,
                            token = joined.token,
                            virtualIp = joined.virtualIp,
                            isHost = false,
                        ),
                    )
                    setText("Network|systemlink_room", normRoom)
                    enableSystemLinkConfig("p2p")
                    workerStatus = NoteTone.INFO to context.getString(
                        R.string.mp_p2p_worker_room_ready,
                        normRoom,
                        joined.virtualIp,
                    )
                }.onFailure { err ->
                    workerStatus = NoteTone.WARN to context.getString(
                        R.string.mp_p2p_worker_err,
                        err.message ?: "error",
                    )
                }
            }
        }
    }

    fun leaveWorkerRoom() {
        val room = workerRoomActive
        val token = workerPeerToken
        workerRoomActive = null
        workerPeerToken = null
        workerPeers = emptyList()
        workerStatus = null
        StagedP2pWorkerStore.clear(context)
        if (!room.isNullOrBlank() && !token.isNullOrBlank() && signalingUrl.isNotBlank()) {
            scope.launch {
                signalingClient.leaveRoom(signalingUrl, room, token)
            }
        }
    }

    fun connectSignal(invite: String) {
        enableSystemLinkConfig("p2p")
        if (isEmuProcessRunning(context)) {
            forwardSignalToRunningEmu(context, invite)
            toast.show(context.getString(R.string.mp_deeplink_forwarded))
        } else {
            StagedP2pInviteStore.stage(context, invite)
            toast.show(context.getString(R.string.mp_p2p_connected_ok))
        }
    }

    fun applyInvite(parsed: SystemLink.JoinInvite) {
        inviteError = null
        when (parsed) {
            is SystemLink.JoinInvite.P2pOffer -> connectSignal(parsed.invite)
            is SystemLink.JoinInvite.P2pAnswer -> connectSignal(parsed.invite)
            is SystemLink.JoinInvite.WorkerRoom -> {
                val url = parsed.signalingUrl?.trim()?.takeIf { it.isNotEmpty() } ?: signalingUrl
                setText("Network|systemlink_room", parsed.room)
                parsed.signalingUrl?.let { setText("Network|systemlink_signaling_url", it) }
                if (url.isBlank()) {
                    enableSystemLinkConfig("p2p")
                    inviteError = context.getString(R.string.mp_p2p_worker_missing_url)
                } else {
                    joinWorkerRoom(url, parsed.room)
                }
            }
            is SystemLink.JoinInvite.RelayRoom -> {
                setText("Network|systemlink_relay", parsed.relay)
                setText("Network|systemlink_room", parsed.room)
                enableSystemLinkConfig("relay")
                toast.show(context.getString(R.string.mp_room_joined, parsed.room))
            }
        }
    }

    // An invite that does not parse leaves the field as it was, with the reason beside it.
    fun applyText(text: String) {
        val parsed = SystemLink.parseJoinInput(text)
        if (parsed == null) {
            inviteError = context.getString(R.string.mp_p2p_invalid_token)
        } else {
            if (parsed is SystemLink.JoinInvite.P2pOffer) tokenInput = parsed.invite
            if (parsed is SystemLink.JoinInvite.P2pAnswer) tokenInput = parsed.invite
            applyInvite(parsed)
        }
    }

    fun pasteAndJoin() {
        val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
        applyText(cm?.primaryClip?.getItemAt(0)?.text?.toString().orEmpty())
    }

    fun generateOffer() {
        enableSystemLinkConfig("p2p")
        if (isEmuProcessRunning(context)) {
            forwardCreateOfferToRunningEmu(context)
        } else if (selectedP2pGame != null) {
            onPlayGame(selectedP2pGame, true)
        }
    }

    fun createRoom() {
        when (MultiplayerTabs.createRoomRoute(signalingUrl, isEmuProcessRunning(context), selectedP2pGame != null)) {
            CreateRoomRoute.WORKER_ROOM -> createWorkerRoom()
            CreateRoomRoute.OFFER_IN_RUNNING_GAME, CreateRoomRoute.LAUNCH_AS_HOST -> generateOffer()
            CreateRoomRoute.PICK_GAME -> {
                // Nothing to launch: an empty library has no picker to open.
                if (inspectableGames.isEmpty()) inviteError = context.getString(R.string.mp_pick_game_empty)
                else linkPickerOpen = true
            }
        }
    }

    fun generatePreviewOffer() {
        if (!previewGenerating) {
            previewGenerating = true
            previewError = null
            val stun = rawOf("Network|systemlink_stun_server").trim().trim('"')
            val offset = intOf("Network|systemlink_port_offset")
            scope.launch {
                val offer = withContext(Dispatchers.IO) {
                    runCatching {
                        EmulatorRuntime.createP2pOfferPreviewOffMain(stun, null, offset)
                    }.getOrNull()
                }
                previewGenerating = false
                if (!offer.isNullOrBlank()) {
                    previewOffer = offer
                    copyToClipboard(context, "XenDroid P2P Preview", offer)
                } else {
                    previewError = context.getString(R.string.mp_p2p_invalid_token)
                }
            }
        }
    }

    fun copyDeepLink(rawToken: String) {
        val parsed = SystemLink.parseJoinInput(rawToken.ifBlank { tokenInput })
        val inviteObj = when {
            parsed != null -> parsed
            !workerRoomActive.isNullOrBlank() -> SystemLink.JoinInvite.WorkerRoom(
                room = workerRoomActive!!,
                signalingUrl = signalingUrl.ifBlank { null },
                titleId = selectedP2pGame?.titleId ?: filterTitleId,
            )
            rawOf("Network|systemlink_room").isNotBlank() -> SystemLink.JoinInvite.WorkerRoom(
                room = rawOf("Network|systemlink_room"),
                signalingUrl = signalingUrl.ifBlank { null },
                titleId = selectedP2pGame?.titleId ?: filterTitleId,
            )
            else -> null
        }
        if (inviteObj != null) {
            val uri = SystemLink.buildJoinUri(inviteObj)
            copyToClipboard(context, "Xendroid Join Link", uri)
            toast.show(context.getString(R.string.mp_invite_copied))
        } else {
            toast.show(context.getString(R.string.mp_p2p_invalid_token))
        }
    }

    fun shareToken(rawToken: String) {
        val parsed = SystemLink.parseJoinInput(rawToken)
        val body = if (parsed != null) {
            "$rawToken\n\n${SystemLink.buildJoinUri(parsed)}"
        } else {
            rawToken
        }
        shareText(context, context.getString(R.string.mp_p2p_share_code), body)
    }

    fun copyCode(rawToken: String) {
        copyToClipboard(context, "XenDroid P2P Code", rawToken)
        toast.show(context.getString(R.string.mp_invite_copied))
    }

    // Public rooms: one press checks the game, turns Live on and opens it.
    var joinGameId by rememberSaveable { mutableStateOf<String?>(null) }
    var joinRisk by remember { mutableStateOf<Pair<Game, LiveRoomJoinPlan.ConfirmRisk>?>(null) }
    var skipPatches by remember { mutableStateOf(true) }

    fun launchJoined(game: Game, switchOnLive: Boolean, withoutPatches: Boolean) {
        joinGameId = null
        joinRisk = null
        if (switchOnLive) enableXboxLive(settingsVm) else settingsVm.flush()
        if (withoutPatches && onPlayWithoutPatches != null) onPlayWithoutPatches(game) else onPlayGame(game, false)
    }

    LaunchedEffect(joinGameId, ready, games) {
        val id = joinGameId ?: return@LaunchedEffect
        if (!ready) return@LaunchedEffect
        val game = games.firstOrNull { it.stableId == id } ?: return@LaunchedEffect
        val report = MultiplayerDesyncGuard.inspect(context, game)
        val plan = LiveRoomJoinPlan.of(
            installed = true,
            networkEnabled = boolOf("Kernel|network_enabled"),
            networkMode = rawOf("Live|network_mode"),
            riskyPatches = report?.flaggedPatches.orEmpty(),
            riskyPlugins = report?.takeIf { it.hasPluginWarning }?.activePluginCount ?: 0,
        )
        when (plan) {
            is LiveRoomJoinPlan.Launch -> launchJoined(game, plan.switchOnLive, false)
            is LiveRoomJoinPlan.ConfirmRisk -> {
                joinRisk = game to plan
            }
            LiveRoomJoinPlan.GameMissing -> {
                joinGameId = null
            }
        }
    }

    fun prepare(game: Game) {
        setBool("Kernel|network_enabled", true)
        setBool("Kernel|apply_title_update", true)
        settingsVm.flush()
        scope.launch {
            // Read again: the report on screen may still be the previous game's.
            val risky = MultiplayerDesyncGuard.inspect(context, game)?.hasPatchWarning == true
            if (risky && onPlayWithoutPatches != null) onPlayWithoutPatches(game) else onPlayGame(game, false)
        }
    }

    fun useServer() {
        setText("Live|api_address", SystemLink.DEFAULT_API_ADDRESS)
        setList("Live|network_mode", "2")
        setBool("Kernel|network_enabled", true)
        liveTestStatus = null
        settingsVm.flush()
    }

    fun saveApiServer(candidate: String) {
        val norm = candidate.trim().trim('"')
        if (norm.isNotEmpty()) {
            val current = rawOf("Live|api_list").split(',')
                .map { it.trim().trim('"') }
                .filter { it.isNotEmpty() }
                .toMutableList()
            if (current.none { it.equals(norm, ignoreCase = true) }) {
                current.add(norm)
                setText("Live|api_list", current.joinToString(","))
                settingsVm.flush()
            }
        }
    }

    fun removeApiServer(candidate: String) {
        val norm = candidate.trim().trim('"')
        if (!norm.equals(SystemLink.DEFAULT_API_ADDRESS, ignoreCase = true)) {
            val updated = rawOf("Live|api_list").split(',')
                .map { it.trim().trim('"') }
                .filter { it.isNotEmpty() && !it.equals(norm, ignoreCase = true) }
            val nextList = if (updated.isEmpty()) listOf(SystemLink.DEFAULT_API_ADDRESS) else updated
            setText("Live|api_list", nextList.joinToString(","))
            if (apiAddress.equals(norm, ignoreCase = true)) {
                setText("Live|api_address", nextList.first())
            }
            settingsVm.flush()
        }
    }

    fun testServer(targetUrl: String) {
        if (!liveTesting) {
            liveTesting = true
            liveTestStatus = null
            scope.launch {
                val res = webServicesClient.testConnection(targetUrl)
                liveTesting = false
                liveTestStatus = res.fold(
                    onSuccess = { ok ->
                        NoteTone.OK to context.getString(R.string.mp_live_test_ok, ok.address.ifBlank { "OK" }, ok.rttMs)
                    },
                    onFailure = { err ->
                        NoteTone.WARN to context.getString(R.string.mp_live_test_err, err.message ?: context.getString(R.string.mp_lobbies_unknown_reason))
                    },
                )
            }
        }
    }

    val sections = listOf(
        XdSection(MultiplayerTab.LIVE.id, stringResource(R.string.mp_tab_live), XdIcons.globe,
            badge = lobbies.sumOf { it.lobbyCount }.takeIf { it > 0 }?.toString(),
        ) {
            Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                LiveIdentityStrip(
                    ready = ready,
                    profile = profile,
                    badge = LiveProfileIdentity.badge(
                        offlineXuid = profile?.offlineXuid.orEmpty(),
                        onlineXuid = profile?.onlineXuid.orEmpty(),
                        networkEnabled = boolOf("Kernel|network_enabled"),
                        networkMode = rawOf("Live|network_mode").trim().trim('"').toIntOrNull() ?: 0,
                    ),
                    liveOn = rawOf("Live|network_mode") == "2",
                    apiAddress = apiAddress,
                    ping = ping,
                    onToggleLive = { on ->
                        if (on) {
                            enableXboxLive(settingsVm)
                        } else {
                            setList("Live|network_mode", "0")
                            settingsVm.flush()
                        }
                    },
                )
                LiveRooms(
                    loading = lobbiesLoading,
                    error = lobbiesError,
                    titles = lobbies,
                    filterTitleId = filterTitleId,
                    gamesByTitle = gamesByTitle,
                    onClearFilter = { filterTitleId = null },
                    onRefresh = {
                        refreshLobbies(force = true)
                        roomsFetchedAt = System.currentTimeMillis()
                    },
                    onJoinAndPlay = { game ->
                        skipPatches = true
                        joinGameId = game.stableId
                    },
                )
                AdvancedCard(
                    title = stringResource(R.string.mp_server_advanced),
                    open = liveAdvancedOpen,
                    onToggle = { liveAdvancedOpen = !liveAdvancedOpen },
                ) {
                    LiveServerSettings(
                        apiAddress = apiAddress,
                        apiList = rawOf("Live|api_list"),
                        upnp = boolOf("Live|upnp"),
                        xstorageBackend = boolOf("Live|xstorage_backend"),
                        logMaskIps = boolOf("Live|log_mask_ips"),
                        bindInterface = boolOf("Live|bind_interface"),
                        portOffset = intOf("Network|systemlink_port_offset"),
                        liveTesting = liveTesting,
                        liveTestStatus = liveTestStatus,
                        onUsePublicServer = ::useServer,
                        onApiAddressChange = {
                            setText("Live|api_address", it)
                            liveTestStatus = null
                        },
                        onSaveApiServer = ::saveApiServer,
                        onRemoveApiServer = ::removeApiServer,
                        onTestConnection = ::testServer,
                        onUpnpChange = { setBool("Live|upnp", it) },
                        onXstorageChange = { setBool("Live|xstorage_backend", it) },
                        onLogMaskChange = { setBool("Live|log_mask_ips", it) },
                        onBindInterfaceChange = { setBool("Live|bind_interface", it) },
                        onPortOffsetChange = { setInt("Network|systemlink_port_offset", it) },
                    )
                }
            }
        },
        XdSection(MultiplayerTab.SYSTEM_LINK.id, stringResource(R.string.mp_tab_system_link), XdIcons.wifi) {
            Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                val room = rawOf("Network|systemlink_room")
                FriendsCard(
                    inspectableGames = inspectableGames,
                    selectedGame = selectedP2pGame,
                    onSelectGame = { g -> selectedP2pGameKey = g.stableId },
                    pickerOpen = linkPickerOpen,
                    onPickerOpenChange = { linkPickerOpen = it },
                    workerBusy = workerBusy,
                    tokenInput = tokenInput,
                    inviteError = inviteError,
                    canCopyLink = tokenInput.isNotBlank() || !workerRoomActive.isNullOrBlank() || room.isNotBlank(),
                    onCreateRoom = ::createRoom,
                    onPasteAndJoin = ::pasteAndJoin,
                    onTokenInputChange = {
                        tokenInput = it
                        inviteError = null
                    },
                    onConnect = { applyText(tokenInput) },
                    onCopyCode = ::copyCode,
                    onCopyDeepLink = ::copyDeepLink,
                    onShareToken = ::shareToken,
                    onLaunchGame = { g ->
                        enableSystemLinkConfig("p2p")
                        onPlayGame(g, false)
                    },
                )
                ConnectionCard(
                    liveBridge = liveBridge,
                    workerRoomActive = workerRoomActive,
                    workerBusy = workerBusy,
                    workerStatus = workerStatus,
                    workerPeers = workerPeers,
                    onLeaveWorkerRoom = ::leaveWorkerRoom,
                    onCopyCode = ::copyCode,
                    onCopyDeepLink = ::copyDeepLink,
                    onShareToken = ::shareToken,
                )
                LocalNetworkCard(
                    enabled = boolOf("Network|systemlink"),
                    peers = rawOf("Network|systemlink_peers"),
                    onEnableChange = { on ->
                        if (on) {
                            enableSystemLinkConfig()
                        } else {
                            setBool("Network|systemlink", false)
                            settingsVm.flush()
                        }
                    },
                    onPeersChange = { setText("Network|systemlink_peers", it.trim()) },
                )
                AdvancedCard(
                    title = stringResource(R.string.mp_manual_code),
                    open = manualOpen,
                    onToggle = { manualOpen = !manualOpen },
                ) {
                    ManualCode(
                        emuRunning = emuRunning,
                        selectedGame = selectedP2pGame,
                        previewOffer = previewOffer,
                        previewGenerating = previewGenerating,
                        previewError = previewError,
                        onGenerateOffer = ::generateOffer,
                        onGeneratePreviewOffer = ::generatePreviewOffer,
                        onCopyCode = ::copyCode,
                        onCopyDeepLink = ::copyDeepLink,
                        onShareToken = ::shareToken,
                    )
                }
                AdvancedCard(
                    title = stringResource(R.string.mp_link_advanced),
                    open = linkAdvancedOpen,
                    onToggle = { linkAdvancedOpen = !linkAdvancedOpen },
                ) {
                    SystemLinkAdvanced(
                        mode = rawOf("Network|systemlink_mode").ifBlank { "auto" },
                        upnp = boolOf("Network|systemlink_upnp"),
                        portOffset = intOf("Network|systemlink_port_offset"),
                        signalingUrl = signalingUrl,
                        roomCode = room,
                        relay = rawOf("Network|systemlink_relay"),
                        workerBusy = workerBusy,
                        onModeChange = { setList("Network|systemlink_mode", it) },
                        onUpnpChange = { setBool("Network|systemlink_upnp", it) },
                        onPortOffsetChange = { setInt("Network|systemlink_port_offset", it) },
                        onSignalingUrlChange = { setText("Network|systemlink_signaling_url", it.trim()) },
                        onRoomCodeChange = { setText("Network|systemlink_room", SystemLink.normalizeRoomCode(it)) },
                        onRelayChange = { setText("Network|systemlink_relay", it.trim()) },
                        onCreateWorkerRoom = ::createWorkerRoom,
                        onJoinWorkerRoom = { joinWorkerRoom() },
                        onUseRelayPreset = { enableSystemLinkConfig("relay") },
                        onCopyRelayInvite = {
                            val invite = SystemLink.formatInvite(rawOf("Network|systemlink_relay"), rawOf("Network|systemlink_room"))
                            copyToClipboard(context, "System Link Invite", invite)
                            toast.show(context.getString(R.string.mp_invite_copied))
                        },
                    )
                }
            }
        },
        XdSection(MultiplayerTab.NETWORK.id, stringResource(R.string.mp_tab_network), XdIcons.shield) {
            Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                NatCard(
                    natProbing = natProbing,
                    natResult = natResult,
                    natError = natError,
                    onRunNatProbe = ::runNatProbe,
                )
                DesyncGuardCard(
                    inspectableGames = inspectableGames,
                    selectedGame = guardGame,
                    onSelectGame = { g -> guardGameKey = g.stableId },
                    pickerOpen = guardPickerOpen,
                    onPickerOpenChange = { guardPickerOpen = it },
                    desyncReport = desyncReport,
                    skipsPatches = onPlayWithoutPatches != null,
                    onPrepare = ::prepare,
                )
            }
        },
    )

    val keyboardPadding = rememberKeyboardPadding()
    // Of the whole window: the keyboard does not change it.
    val window = LocalConfiguration.current

    XdSectionedScreen(
        modifier = keyboardPadding,
        title = stringResource(R.string.mp_hub_title),
        sections = sections,
        selected = section,
        onSelect = { section = it },
        area = XdArea.MULTIPLAYER,
        subtitle = stringResource(R.string.mp_hub_subtitle),
        onBack = onBack,
        headIcon = XdIcons.wifi,
        portraitPage = xendroid.compose.ui.design.XdLayout.phonePortrait(window.screenWidthDp.toFloat(), window.screenHeightDp.toFloat()),
    )

    joinRisk?.let { (game, risk) ->
        val dismiss = {
            joinRisk = null
            joinGameId = null
        }
        val confirm = remember { FocusRequester() }
        XdSheet(
            onDismiss = dismiss,
            title = stringResource(R.string.mp_risk_title),
            subtitle = game.name,
            actions = {
                XdButton(
                    text = stringResource(R.string.mp_lobbies_join_play),
                    icon = XdIcons.play,
                    kind = XdButtonKind.PRIMARY,
                    onClick = {
                        launchJoined(game, risk.switchOnLive, risk.patches.isNotEmpty() && skipPatches)
                    },
                    modifier = TouchTarget.focusRequester(confirm),
                )
                // A on the pad joins; the sheet would otherwise start on the switch above.
                LaunchedEffect(Unit) { runCatching { confirm.requestFocus() } }
            },
        ) {
            if (risk.patches.isNotEmpty()) {
                XdNote(stringResource(R.string.mp_guard_patch_warn, risk.patches.joinToString(", ")), tone = NoteTone.WARN)
            }
            if (risk.plugins > 0) {
                XdNote(stringResource(R.string.mp_guard_plugin_warn, risk.plugins), tone = NoteTone.WARN)
            }
            if (risk.patches.isNotEmpty() && onPlayWithoutPatches != null) {
                XdSheetOption(stringResource(R.string.mp_risk_skip_patches)) {
                    XdSwitch(skipPatches, { skipPatches = it },
                        contentDescription = stringResource(R.string.mp_risk_skip_patches))
                }
            }
        }
    }
}

/**
 * Keeps the hub's fields above the keyboard. MainActivity declares no softInputMode, so its window only pans and
 * never reports the keyboard's height: while the hub is up it asks to be resized, and takes that height off itself
 * (the scroll then brings the focused field into view).
 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun rememberKeyboardPadding(): Modifier {
    val context = LocalContext.current
    val window = remember(context) {
        generateSequence(context) { (it as? ContextWrapper)?.baseContext }.filterIsInstance<Activity>().firstOrNull()?.window
    }
    DisposableEffect(window) {
        val before = window?.attributes?.softInputMode ?: 0
        @Suppress("DEPRECATION")
        window?.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
        // Through the attributes: setSoftInputMode ignores "unspecified", which is what most windows had.
        onDispose { window?.let { w -> w.attributes = w.attributes.apply { softInputMode = before } } }
    }
    val ime = WindowInsets.ime
    return Modifier
        .layout { measurable, constraints ->
            val room = ime.getBottom(this).coerceIn(0, constraints.maxHeight)
            val placeable = measurable.measure(constraints.offset(vertical = -room))
            layout(placeable.width, placeable.height + room) { placeable.place(0, 0) }
        }
        // Consumed, so the screen's own safe-drawing padding does not take the same height again.
        .consumeWindowInsets(ime)
}

private fun isEmuProcessRunning(context: Context): Boolean = runCatching {
    val am = context.getSystemService<ActivityManager>() ?: return false
    am.runningAppProcesses.orEmpty().any { it.processName.endsWith(":emu") }
}.getOrDefault(false)

private fun forwardSignalToRunningEmu(context: Context, signal: String) {
    val intent = Intent(context, EmulatorHostActivity::class.java).apply {
        action = EmulatorHostActivity.ACTION_APPLY_P2P_SIGNAL
        putExtra(EmulatorHostActivity.EXTRA_P2P_SIGNAL, signal)
        putExtra(EmulatorHostActivity.EXTRA_LAUNCH_TOKEN, LaunchToken.get(context.filesDir))
        addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_NEW_TASK)
    }
    runCatching { context.startActivity(intent) }
}

private fun forwardCreateOfferToRunningEmu(context: Context) {
    val intent = Intent(context, EmulatorHostActivity::class.java).apply {
        action = EmulatorHostActivity.ACTION_CREATE_P2P_OFFER
        putExtra(EmulatorHostActivity.EXTRA_LAUNCH_TOKEN, LaunchToken.get(context.filesDir))
        addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_NEW_TASK)
    }
    runCatching { context.startActivity(intent) }
}

private fun shareText(context: Context, title: String, body: String) {
    val send = Intent(Intent.ACTION_SEND).apply {
        type = "text/plain"
        putExtra(Intent.EXTRA_TEXT, body)
    }
    val chooser = Intent.createChooser(send, title).apply {
        addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
    }
    runCatching { context.startActivity(chooser) }
}

private fun copyToClipboard(context: Context, label: String, text: String) {
    val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
    cm?.setPrimaryClip(ClipData.newPlainText(label, text))
}
