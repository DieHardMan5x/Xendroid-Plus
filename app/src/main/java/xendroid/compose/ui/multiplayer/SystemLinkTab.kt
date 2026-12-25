package xendroid.compose.ui.multiplayer

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import xendroid.compose.R
import xendroid.compose.core.LiveP2pBridgeStore
import xendroid.compose.core.P2pSignalingClient
import xendroid.compose.core.RelayProbe
import xendroid.compose.core.SystemLink
import xendroid.compose.data.Game
import xendroid.compose.ui.design.LocalXdToast
import xendroid.compose.ui.design.NoteTone
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdButton
import xendroid.compose.ui.design.XdButtonKind
import xendroid.compose.ui.design.XdButtonSize
import xendroid.compose.ui.design.XdCard
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdKv
import xendroid.compose.ui.design.XdListRow
import xendroid.compose.ui.design.XdNote
import xendroid.compose.ui.design.XdSegmented
import xendroid.compose.ui.design.XdStepper
import xendroid.compose.ui.design.XdSwitchRow
import xendroid.compose.ui.design.XdText
import xendroid.compose.ui.design.XdTextInput

/** The first card: choose the game, make a room, or paste what a friend sent. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun FriendsCard(
    inspectableGames: List<Game>,
    selectedGame: Game?,
    onSelectGame: (Game) -> Unit,
    pickerOpen: Boolean,
    onPickerOpenChange: (Boolean) -> Unit,
    workerBusy: Boolean,
    tokenInput: String,
    inviteError: String?,
    canCopyLink: Boolean,
    onCreateRoom: () -> Unit,
    onPasteAndJoin: () -> Unit,
    onTokenInputChange: (String) -> Unit,
    onConnect: () -> Unit,
    onCopyCode: (String) -> Unit,
    onCopyDeepLink: (String) -> Unit,
    onShareToken: (String) -> Unit,
    onLaunchGame: (Game) -> Unit,
) {
    XdCard(Modifier.fillMaxWidth(), title = stringResource(R.string.mp_friends_card), icon = XdIcons.wifi) {
        if (inspectableGames.isNotEmpty()) {
            GamePickerButton(inspectableGames, selectedGame, onSelectGame, pickerOpen, onPickerOpenChange)
        }
        // With an invite in hand the next step is to use it; making another room steps back.
        val hasInvite = tokenInput.isNotBlank() || canCopyLink
        FlowRow(
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            XdButton(
                text = stringResource(R.string.mp_create_room),
                icon = XdIcons.plus,
                kind = if (hasInvite) XdButtonKind.SECONDARY else XdButtonKind.PRIMARY,
                enabled = !workerBusy,
                onClick = onCreateRoom,
                modifier = TouchTarget,
            )
            XdButton(
                text = stringResource(R.string.mp_paste_join),
                icon = XdIcons.copy,
                kind = XdButtonKind.SECONDARY,
                enabled = !workerBusy,
                onClick = onPasteAndJoin,
                modifier = TouchTarget,
            )
        }
        Text(stringResource(R.string.mp_p2p_code_label), style = XdText.small, color = Xd.colors.fg2)
        XdTextInput(
            value = tokenInput,
            onValueChange = onTokenInputChange,
            placeholder = stringResource(R.string.mp_p2p_code_hint),
            modifier = Modifier.fillMaxWidth(),
            width = 520.dp,
        )
        if (inviteError != null) XdNote(inviteError, tone = NoteTone.WARN)
        if (hasInvite) FlowRow(
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            val typed = tokenInput.isNotBlank()
            if (typed) {
                XdButton(
                    text = stringResource(R.string.mp_p2p_connect),
                    icon = XdIcons.check,
                    kind = XdButtonKind.PRIMARY,
                    size = XdButtonSize.SM,
                    modifier = TouchTarget,
                    onClick = onConnect,
                )
            }
            if (selectedGame != null) {
                XdButton(
                    text = stringResource(R.string.lib_play) + " · ${selectedGame.name}",
                    icon = XdIcons.play,
                    kind = if (typed) XdButtonKind.SECONDARY else XdButtonKind.PRIMARY,
                    size = XdButtonSize.SM,
                    modifier = TouchTarget,
                    onClick = { onLaunchGame(selectedGame) },
                )
            }
            if (canCopyLink) {
                XdButton(
                    text = stringResource(R.string.mp_p2p_copy_link),
                    icon = XdIcons.link,
                    kind = XdButtonKind.GHOST,
                    size = XdButtonSize.SM,
                    modifier = TouchTarget,
                    onClick = { onCopyDeepLink(tokenInput.trim()) },
                )
            }
            if (typed) {
                XdButton(
                    text = stringResource(R.string.mp_p2p_copy_code),
                    icon = XdIcons.copy,
                    kind = XdButtonKind.GHOST,
                    size = XdButtonSize.SM,
                    modifier = TouchTarget,
                    onClick = { onCopyCode(tokenInput.trim()) },
                )
                XdButton(
                    text = stringResource(R.string.mp_p2p_share_code),
                    icon = XdIcons.share,
                    kind = XdButtonKind.GHOST,
                    size = XdButtonSize.SM,
                    modifier = TouchTarget,
                    onClick = { onShareToken(tokenInput.trim()) },
                )
            }
        }
    }
}

/** Codes traded by hand, for a network where no room server is used. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun ManualCode(
    emuRunning: Boolean,
    selectedGame: Game?,
    previewOffer: String?,
    previewGenerating: Boolean,
    previewError: String?,
    onGenerateOffer: () -> Unit,
    onGeneratePreviewOffer: () -> Unit,
    onCopyCode: (String) -> Unit,
    onCopyDeepLink: (String) -> Unit,
    onShareToken: (String) -> Unit,
) {
    FlowRow(
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        if (emuRunning) {
            XdButton(
                text = stringResource(R.string.mp_p2p_generate_offer),
                icon = XdIcons.plus,
                kind = XdButtonKind.SECONDARY,
                size = XdButtonSize.SM,
                modifier = TouchTarget,
                onClick = onGenerateOffer,
            )
        } else if (selectedGame != null) {
            XdButton(
                text = stringResource(R.string.mp_p2p_generate_host),
                icon = XdIcons.play,
                kind = XdButtonKind.SECONDARY,
                size = XdButtonSize.SM,
                modifier = TouchTarget,
                onClick = onGenerateOffer,
            )
        }
        XdButton(
            text = stringResource(if (previewGenerating) R.string.mp_p2p_generating else R.string.mp_p2p_preview_offer),
            icon = XdIcons.bolt,
            kind = XdButtonKind.SECONDARY,
            size = XdButtonSize.SM,
            modifier = TouchTarget,
            enabled = !previewGenerating,
            onClick = onGeneratePreviewOffer,
        )
    }
    if (previewError != null) {
        XdNote(previewError, tone = NoteTone.WARN)
    }
    if (!previewOffer.isNullOrBlank()) {
        XdNote(stringResource(R.string.mp_p2p_preview_note), tone = NoteTone.INFO)
        Text(
            text = previewOffer,
            style = XdText.monoSm,
            color = Xd.colors.fg2,
            maxLines = 2,
            overflow = TextOverflow.Ellipsis,
        )
        FlowRow(
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            XdButton(
                text = stringResource(R.string.mp_p2p_copy_code),
                icon = XdIcons.copy,
                kind = XdButtonKind.SECONDARY,
                size = XdButtonSize.SM,
                modifier = TouchTarget,
                onClick = { onCopyCode(previewOffer) },
            )
            XdButton(
                text = stringResource(R.string.mp_p2p_copy_link),
                icon = XdIcons.link,
                kind = XdButtonKind.SECONDARY,
                size = XdButtonSize.SM,
                modifier = TouchTarget,
                onClick = { onCopyDeepLink(previewOffer) },
            )
            XdButton(
                text = stringResource(R.string.mp_p2p_share_code),
                icon = XdIcons.share,
                kind = XdButtonKind.GHOST,
                size = XdButtonSize.SM,
                modifier = TouchTarget,
                onClick = { onShareToken(previewOffer) },
            )
        }
    }
}

/** What the P2P session is doing: the running game's peers and the Worker room. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun ConnectionCard(
    liveBridge: LiveP2pBridgeStore.Snapshot?,
    workerRoomActive: String?,
    workerBusy: Boolean,
    workerStatus: Pair<NoteTone, String>?,
    workerPeers: List<P2pSignalingClient.PeerSummary>,
    onLeaveWorkerRoom: () -> Unit,
    onCopyCode: (String) -> Unit,
    onCopyDeepLink: (String) -> Unit,
    onShareToken: (String) -> Unit,
) {
    XdCard(Modifier.fillMaxWidth(), title = stringResource(R.string.mp_p2p_status_title), icon = XdIcons.bolt) {
        if (liveBridge == null) {
            XdNote(stringResource(R.string.mp_p2p_status_no_game), tone = NoteTone.INFO)
        } else {
            val summary = networkSummary(LocalContext.current, liveBridge.p2p, liveBridge.netplay)
                ?: stringResource(R.string.mp_p2p_no_peers)
            XdNote(summary, tone = NoteTone.OK)
            if (liveBridge.workerStatus.isNotBlank()) {
                XdNote(liveBridge.workerStatus, tone = NoteTone.INFO)
            }
            val liveInvite = liveBridge.lastInvite.trim()
            if (liveInvite.isNotBlank()) {
                Text(
                    text = liveInvite,
                    style = XdText.monoSm,
                    color = Xd.colors.fg2,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                )
                FlowRow(
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    XdButton(
                        text = stringResource(R.string.mp_p2p_copy_code),
                        icon = XdIcons.copy,
                        kind = XdButtonKind.SECONDARY,
                        size = XdButtonSize.SM,
                        modifier = TouchTarget,
                        onClick = { onCopyCode(liveInvite) },
                    )
                    XdButton(
                        text = stringResource(R.string.mp_p2p_copy_link),
                        icon = XdIcons.link,
                        kind = XdButtonKind.SECONDARY,
                        size = XdButtonSize.SM,
                        modifier = TouchTarget,
                        onClick = { onCopyDeepLink(liveInvite) },
                    )
                    XdButton(
                        text = stringResource(R.string.mp_p2p_share_code),
                        icon = XdIcons.share,
                        kind = XdButtonKind.GHOST,
                        size = XdButtonSize.SM,
                        modifier = TouchTarget,
                        onClick = { onShareToken(liveInvite) },
                    )
                }
            }
            val livePeers = liveBridge.p2p?.peers.orEmpty()
            if (livePeers.isNotEmpty()) {
                XdKv(
                    listOf(stringResource(R.string.mp_p2p_peers_count, livePeers.size) to livePeers.joinToString(", ") { "${it.virtualIp} (${it.state})" }),
                )
            }
        }
        if (!workerRoomActive.isNullOrBlank()) {
            XdButton(
                text = stringResource(R.string.mp_p2p_worker_leave),
                icon = XdIcons.x,
                kind = XdButtonKind.DANGER,
                size = XdButtonSize.SM,
                modifier = TouchTarget,
                enabled = !workerBusy,
                onClick = onLeaveWorkerRoom,
            )
        }
        workerStatus?.let { (tone, msg) -> XdNote(msg, tone = tone) }
        if (workerPeers.isNotEmpty()) {
            XdKv(workerPeers.map { p -> "${p.virtualIp} (${p.natType})" to (p.titleId.ifBlank { p.peerId }) })
        }
    }
}

/** Same Wi-Fi, hotspot and VPN play. */
@Composable
internal fun LocalNetworkCard(
    enabled: Boolean,
    peers: String,
    onEnableChange: (Boolean) -> Unit,
    onPeersChange: (String) -> Unit,
) {
    val localAddrs by produceState<List<SystemLink.LocalInterfaceAddress>>(emptyList()) {
        value = withContext(Dispatchers.IO) { SystemLink.collectLocalInterfaceAddresses() }
    }
    var peersInput by remember(peers) { mutableStateOf(peers) }
    XdCard(Modifier.fillMaxWidth(), title = stringResource(R.string.mp_lan_hotspot_card), icon = XdIcons.wifi) {
        Text(stringResource(R.string.mp_lan_hotspot_desc), style = XdText.small, color = Xd.colors.fg2)
        XdSwitchRow(stringResource(R.string.mp_enable_title), enabled, onEnableChange, stringResource(R.string.mp_enable_desc))
        Text(stringResource(R.string.mp_lan_detected_addrs), style = XdText.labelSm, color = Xd.colors.fg)
        if (localAddrs.isEmpty()) {
            XdNote(stringResource(R.string.mp_lan_no_addrs), tone = NoteTone.WARN)
        } else {
            XdKv(localAddrs.map { "${interfaceKindLabel(it.kind)} (${it.interfaceName})" to "${it.ip}/${it.prefixLength}" })
        }
        Text(stringResource(R.string.mp_lan_peers_label), style = XdText.small, color = Xd.colors.fg2)
        XdTextInput(
            value = peersInput,
            onValueChange = { v ->
                peersInput = v
                onPeersChange(v)
            },
            placeholder = stringResource(R.string.mp_lan_peers_hint),
            modifier = Modifier.fillMaxWidth(),
            width = 480.dp,
        )
        XdNote(stringResource(R.string.mp_lan_note), tone = NoteTone.INFO)
    }
}

/** [SystemLink.LocalInterfaceAddress.kind] stays an identifier; only the generic names are translated. */
@Composable
private fun interfaceKindLabel(kind: String): String = when (kind) {
    "Hotspot" -> stringResource(R.string.mp_if_hotspot)
    "USB tethering" -> stringResource(R.string.mp_if_usb)
    "Bluetooth tethering" -> stringResource(R.string.mp_if_bluetooth)
    "Other" -> stringResource(R.string.mp_if_other)
    else -> kind
}

/** Transport, ports, the Worker and the manual relay: folded for everyone who only wants to play. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun SystemLinkAdvanced(
    mode: String,
    upnp: Boolean,
    portOffset: Int,
    signalingUrl: String,
    roomCode: String,
    relay: String,
    workerBusy: Boolean,
    onModeChange: (String) -> Unit,
    onUpnpChange: (Boolean) -> Unit,
    onPortOffsetChange: (Int) -> Unit,
    onSignalingUrlChange: (String) -> Unit,
    onRoomCodeChange: (String) -> Unit,
    onRelayChange: (String) -> Unit,
    onCreateWorkerRoom: () -> Unit,
    onJoinWorkerRoom: () -> Unit,
    onUseRelayPreset: () -> Unit,
    onCopyRelayInvite: () -> Unit,
) {
    val context = LocalContext.current
    val toast = LocalXdToast.current
    val scope = rememberCoroutineScope()
    var sigInput by remember(signalingUrl) { mutableStateOf(signalingUrl) }
    var roomInput by remember(roomCode) { mutableStateOf(roomCode) }
    var relayInput by remember(relay) { mutableStateOf(relay) }
    var pinging by remember { mutableStateOf(false) }
    var pingStatus by remember { mutableStateOf<Pair<NoteTone, String>?>(null) }

    XdSegmented(
        options = listOf(
            "auto" to "Auto",
            "p2p" to "P2P",
            "lan" to "LAN",
            "relay" to "Relay",
        ),
        selected = mode,
        onSelect = onModeChange,
        accent = true,
    )
    XdSwitchRow(stringResource(R.string.st_t_network_systemlink_upnp), upnp, onUpnpChange,
        stringResource(R.string.st_d_network_systemlink_upnp))
    XdListRow(
        title = stringResource(R.string.mp_live_port_offset),
        subtitle = stringResource(R.string.mp_live_port_offset_sub),
        actions = {
            XdStepper(
                label = portOffset.toString(),
                onPrevious = { onPortOffsetChange((portOffset - 50).coerceAtLeast(0)) },
                onNext = { onPortOffsetChange((portOffset + 50).coerceAtMost(2000)) },
            )
        },
    )

    Text(stringResource(R.string.mp_p2p_worker_url_label), style = XdText.small, color = Xd.colors.fg2)
    XdTextInput(
        value = sigInput,
        onValueChange = { v ->
            sigInput = v
            onSignalingUrlChange(v)
        },
        placeholder = stringResource(R.string.mp_p2p_worker_url_hint),
        modifier = Modifier.fillMaxWidth(),
        width = 520.dp,
    )
    Text(stringResource(R.string.mp_room_label), style = XdText.small, color = Xd.colors.fg2)
    XdTextInput(
        value = roomInput,
        onValueChange = { v ->
            val norm = SystemLink.normalizeRoomCode(v)
            roomInput = norm
            onRoomCodeChange(norm)
        },
        placeholder = stringResource(R.string.mp_room_hint),
        modifier = Modifier.fillMaxWidth(),
        width = 240.dp,
    )
    FlowRow(
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        XdButton(
            text = stringResource(R.string.mp_p2p_worker_create),
            icon = XdIcons.plus,
            kind = XdButtonKind.PRIMARY,
            size = XdButtonSize.SM,
            modifier = TouchTarget,
            enabled = !workerBusy,
            onClick = onCreateWorkerRoom,
        )
        XdButton(
            text = stringResource(R.string.mp_p2p_worker_join),
            icon = XdIcons.check,
            kind = XdButtonKind.SECONDARY,
            size = XdButtonSize.SM,
            modifier = TouchTarget,
            enabled = !workerBusy,
            onClick = onJoinWorkerRoom,
        )
    }

    Text(stringResource(R.string.mp_relay_server_label), style = XdText.small, color = Xd.colors.fg2)
    XdTextInput(
        value = relayInput,
        onValueChange = { v ->
            relayInput = v
            onRelayChange(v)
        },
        placeholder = stringResource(R.string.mp_relay_server_hint),
        modifier = Modifier.fillMaxWidth(),
        width = 480.dp,
    )
    FlowRow(
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        XdButton(
            text = stringResource(if (pinging) R.string.mp_testing_ping else R.string.mp_test_ping),
            icon = XdIcons.bolt,
            size = XdButtonSize.SM,
            modifier = TouchTarget,
            enabled = !pinging,
            onClick = {
                val parsed = SystemLink.parseRelayHostPort(relayInput)
                if (parsed == null) {
                    pingStatus = NoteTone.WARN to context.getString(R.string.mp_ping_invalid)
                    return@XdButton
                }
                pinging = true
                pingStatus = null
                scope.launch {
                    val res = RelayProbe.probe(parsed.first, parsed.second)
                    pinging = false
                    pingStatus = when (res) {
                        is RelayProbe.ProbeResult.Ok ->
                            NoteTone.INFO to context.getString(R.string.mp_ping_ok, res.rttMs)
                        is RelayProbe.ProbeResult.Error ->
                            NoteTone.WARN to context.getString(R.string.mp_ping_err, res.message)
                    }
                }
            },
        )
        XdButton(
            text = stringResource(R.string.mp_relay_create),
            icon = XdIcons.plus,
            kind = XdButtonKind.PRIMARY,
            size = XdButtonSize.SM,
            modifier = TouchTarget,
            onClick = {
                val code = SystemLink.generateRoomCode()
                roomInput = code
                onRoomCodeChange(code)
                onUseRelayPreset()
                toast.show(context.getString(R.string.mp_room_created, code))
            },
        )
        XdButton(
            text = stringResource(R.string.mp_copy_invite),
            icon = XdIcons.copy,
            kind = XdButtonKind.GHOST,
            size = XdButtonSize.SM,
            modifier = TouchTarget,
            enabled = roomInput.isNotBlank(),
            onClick = onCopyRelayInvite,
        )
    }
    pingStatus?.let { (tone, msg) -> XdNote(msg, tone = tone) }
    XdNote(stringResource(R.string.mp_relay_note), tone = NoteTone.INFO)
}
