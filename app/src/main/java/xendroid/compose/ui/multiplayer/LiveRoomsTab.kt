package xendroid.compose.ui.multiplayer

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import java.io.File
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import xendroid.compose.R
import xendroid.compose.core.LiveIdentity
import xendroid.compose.core.LiveProfileBadge
import xendroid.compose.core.LiveProfileIdentity
import xendroid.compose.core.SystemLink
import xendroid.compose.core.XeniaWebServicesClient
import xendroid.compose.data.CoverStore
import xendroid.compose.data.Game
import xendroid.compose.data.IconCache
import xendroid.compose.ui.design.CompatTone
import xendroid.compose.ui.design.GameCover
import xendroid.compose.ui.design.NoteTone
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdButton
import xendroid.compose.ui.design.XdButtonKind
import xendroid.compose.ui.design.XdButtonSize
import xendroid.compose.ui.design.XdCard
import xendroid.compose.ui.design.XdChip
import xendroid.compose.ui.design.XdEmpty
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdLeadIcon
import xendroid.compose.ui.design.XdListRow
import xendroid.compose.ui.design.XdNote
import xendroid.compose.ui.design.XdStatusPill
import xendroid.compose.ui.design.XdStepper
import xendroid.compose.ui.design.XdSwitch
import xendroid.compose.ui.design.XdSwitchRow
import xendroid.compose.ui.design.XdText
import xendroid.compose.ui.design.XdTextInput
import xendroid.compose.ui.design.focusRing
import xendroid.compose.ui.design.xdRound

/** Every button of the hub is at least this tall for a finger. */
internal val TouchTarget = Modifier.heightIn(min = 48.dp)

/** The server's answer to the identity strip's one check; null while it is being made. */
internal data class ServerPing(val online: Boolean, val rttMs: Int = 0)

/** A card whose settings stay folded until asked for. */
@Composable
internal fun AdvancedCard(title: String, open: Boolean, onToggle: () -> Unit, content: @Composable ColumnScope.() -> Unit) {
    XdCard(Modifier.fillMaxWidth()) {
        Row(
            TouchTarget
                .fillMaxWidth()
                .focusRing(xdRound(8.dp))
                .clip(xdRound(8.dp))
                .clickable(onClick = onToggle),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            Icon(if (open) XdIcons.chevD else XdIcons.chevR, null, Modifier.size(16.dp), tint = Xd.colors.fg2)
            Text(title, style = XdText.labelSm, color = Xd.colors.fg)
        }
        if (open) {
            HorizontalDivider(thickness = 1.dp, color = Xd.colors.line)
            content()
        }
    }
}

@Composable
internal fun LiveIdentityStrip(
    ready: Boolean,
    profile: HubProfile?,
    badge: LiveProfileBadge,
    liveOn: Boolean,
    apiAddress: String,
    ping: ServerPing?,
    onToggleLive: (Boolean) -> Unit,
) {
    val host = apiAddress.substringAfter("://").trimEnd('/')
    val server = when {
        ping == null -> stringResource(R.string.mp_server_checking, host)
        ping.online -> stringResource(R.string.mp_server_online, host, ping.rttMs)
        else -> stringResource(R.string.mp_server_offline, host)
    }
    val xuid = if (badge.identity == LiveIdentity.LIVE_READY) LiveProfileIdentity.masked(badge.onlineXuid) else ""
    XdCard(Modifier.fillMaxWidth(), title = stringResource(R.string.mp_identity_card), icon = XdIcons.globe) {
        XdListRow(
            title = profile?.gamertag ?: stringResource(R.string.mp_live_enable),
            subtitle = if (xuid.isEmpty()) server else "$xuid · $server",
            modifier = TouchTarget,
            divider = false,
            badges = {
                val (label, tone) = when (badge.identity) {
                    LiveIdentity.LIVE_READY -> R.string.live_profile_ready to CompatTone.PLAYABLE
                    LiveIdentity.LAN -> R.string.live_profile_lan to CompatTone.INGAME
                    LiveIdentity.OFFLINE -> R.string.live_profile_offline to CompatTone.NONE
                }
                XdStatusPill(stringResource(label), tone)
            },
            actions = {
                XdSwitch(checked = liveOn, enabled = ready, onCheckedChange = onToggleLive,
                    contentDescription = stringResource(R.string.mp_live_enable))
            },
        )
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun LiveRooms(
    loading: Boolean,
    error: String?,
    titles: List<XeniaWebServicesClient.LiveTitleSessions>,
    filterTitleId: String?,
    gamesByTitle: Map<String, Game>,
    onClearFilter: () -> Unit,
    onRefresh: () -> Unit,
    onJoinAndPlay: (Game) -> Unit,
) {
    val shown = remember(titles, filterTitleId) {
        if (filterTitleId == null) titles
        else titles.filter { it.titleId.equals(filterTitleId, ignoreCase = true) }
    }
    var allRooms by rememberSaveable(filterTitleId) { mutableStateOf(false) }

    Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(12.dp)) {
        XdCard(Modifier.fillMaxWidth(), title = stringResource(R.string.mp_lobbies_card), icon = XdIcons.layers) {
            FlowRow(
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                XdButton(
                    text = stringResource(if (loading) R.string.mp_lobbies_loading else R.string.mp_lobbies_refresh),
                    icon = XdIcons.refresh,
                    kind = XdButtonKind.SECONDARY,
                    size = XdButtonSize.SM,
                    enabled = !loading,
                    onClick = onRefresh,
                    modifier = TouchTarget,
                )
                if (filterTitleId != null) {
                    XdChip(text = stringResource(R.string.mp_lobbies_filter_title, filterTitleId), selected = true, onClick = onClearFilter, modifier = TouchTarget)
                }
            }
            if (error != null) {
                XdNote(stringResource(R.string.mp_lobbies_offline, error), tone = NoteTone.WARN)
            } else if (!loading && shown.isEmpty()) {
                XdEmpty(stringResource(R.string.mp_lobbies_empty))
            }
        }

        // The page is already one scroll, so no lazy list inside it: the first few games, the rest on request.
        for (title in shown.take(if (allRooms) shown.size else ROOM_CARDS_AT_FIRST)) {
            key(title.titleId) { LiveRoomCard(title, gamesByTitle[title.titleId.uppercase()], onJoinAndPlay) }
        }
        // It stays after showing everything: a button that vanishes takes the controller's focus with it.
        if (shown.size > ROOM_CARDS_AT_FIRST) {
            XdButton(
                text = if (allRooms) stringResource(R.string.mp_lobbies_show_less)
                else stringResource(R.string.mp_lobbies_show_more, shown.size - ROOM_CARDS_AT_FIRST),
                onClick = { allRooms = !allRooms },
                modifier = TouchTarget.fillMaxWidth(),
            )
        }
    }
}

/** How many games' rooms the hub draws before being asked for the rest. */
internal const val ROOM_CARDS_AT_FIRST = 10

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun LiveRoomCard(
    title: XeniaWebServicesClient.LiveTitleSessions,
    matched: Game?,
    onJoinAndPlay: (Game) -> Unit,
) {
    XdCard(Modifier.fillMaxWidth()) {
        Row(horizontalArrangement = Arrangement.spacedBy(12.dp), verticalAlignment = Alignment.CenterVertically) {
            RoomCover(matched)
            Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Text(matched?.name ?: title.name, style = XdText.label, color = Xd.colors.fg,
                    maxLines = 2, overflow = TextOverflow.Ellipsis)
                Text(
                    pluralStringResource(R.plurals.mp_rooms_count, title.lobbyCount, title.lobbyCount) + " · " +
                        pluralStringResource(R.plurals.mp_players_count, title.activePlayers, title.activePlayers),
                    style = XdText.small, color = Xd.colors.fg2,
                )
                FlowRow(
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                    verticalArrangement = Arrangement.spacedBy(4.dp),
                ) {
                    XdStatusPill(stringResource(R.string.mp_crossplay), CompatTone.NONE)
                    XdStatusPill(
                        stringResource(if (matched != null) R.string.mp_installed else R.string.mp_lobbies_not_installed),
                        if (matched != null) CompatTone.PLAYABLE else CompatTone.NONE,
                    )
                }
            }
        }
        if (matched != null) {
            XdButton(
                text = stringResource(R.string.mp_lobbies_join_play),
                icon = XdIcons.play,
                kind = XdButtonKind.PRIMARY,
                onClick = { onJoinAndPlay(matched) },
                modifier = TouchTarget.fillMaxWidth(),
            )
        }
        for ((idx, session) in title.sessions.withIndex()) {
            XdListRow(
                title = stringResource(R.string.mp_lobbies_host, session.hostGamertag),
                subtitle = listOfNotNull(
                    stringResource(R.string.mp_lobbies_players, session.players, session.total),
                    session.version.takeIf { it.isNotBlank() }?.let { "v$it" },
                    session.mediaId.takeIf { it.isNotBlank() }?.let { stringResource(R.string.mp_lobbies_media, it) },
                    session.hostPresence.takeIf { it.isNotBlank() },
                ).joinToString(" · "),
                divider = idx < title.sessions.lastIndex,
            )
        }
    }
}

/** The game's cover as the library shows it, read off the main thread; an icon for one not installed. */
@Composable
private fun RoomCover(game: Game?) {
    val context = LocalContext.current
    val art by produceState<Pair<File?, Boolean>?>(null, game) {
        value = game?.let {
            withContext(Dispatchers.IO) {
                val covers = CoverStore(File(context.filesDir, "covers"))
                val icon = it.iconCacheName?.let { name -> IconCache(context.cacheDir).fileFor(name) }
                covers.displayCover(it.titleId, icon) to (covers.customFor(it.titleId) == null)
            }
        }
    }
    val file = art?.first
    if (game != null && file != null) {
        Box(Modifier.width(56.dp)) { GameCover(file, game.name, art?.second == true) }
    } else {
        XdLeadIcon(XdIcons.gamepad, size = 56.dp)
    }
}

/** Everything about the Live server, folded under the rooms. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun LiveServerSettings(
    apiAddress: String,
    apiList: String,
    upnp: Boolean,
    xstorageBackend: Boolean,
    logMaskIps: Boolean,
    bindInterface: Boolean,
    portOffset: Int,
    liveTesting: Boolean,
    liveTestStatus: Pair<NoteTone, String>?,
    onUsePublicServer: () -> Unit,
    onApiAddressChange: (String) -> Unit,
    onSaveApiServer: (String) -> Unit,
    onRemoveApiServer: (String) -> Unit,
    onTestConnection: (String) -> Unit,
    onUpnpChange: (Boolean) -> Unit,
    onXstorageChange: (Boolean) -> Unit,
    onLogMaskChange: (Boolean) -> Unit,
    onBindInterfaceChange: (Boolean) -> Unit,
    onPortOffsetChange: (Int) -> Unit,
) {
    var apiInput by remember(apiAddress) { mutableStateOf(apiAddress) }
    val isCleartextHttp = apiInput.trim().lowercase().startsWith("http://")
    val presets = remember(apiList) {
        apiList.split(',').map { it.trim().trim('"') }.filter { it.isNotEmpty() }.distinct()
    }
    val canRemoveSelected = apiInput.trim().let { cur ->
        cur.isNotBlank() &&
            !cur.equals(SystemLink.DEFAULT_API_ADDRESS, ignoreCase = true) &&
            presets.any { it.equals(cur, ignoreCase = true) }
    }

    Text(stringResource(R.string.mp_live_desc), style = XdText.small, color = Xd.colors.fg2)
    FlowRow(
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        XdButton(
            text = stringResource(R.string.mp_live_public_preset),
            icon = XdIcons.bolt,
            kind = XdButtonKind.PRIMARY,
            size = XdButtonSize.SM,
            modifier = TouchTarget,
            onClick = {
                apiInput = SystemLink.DEFAULT_API_ADDRESS
                onUsePublicServer()
            },
        )
        XdButton(
            text = stringResource(if (liveTesting) R.string.mp_live_testing else R.string.mp_live_test_btn),
            icon = XdIcons.refresh,
            kind = XdButtonKind.SECONDARY,
            size = XdButtonSize.SM,
            modifier = TouchTarget,
            enabled = !liveTesting && apiInput.isNotBlank(),
            onClick = { onTestConnection(apiInput.trim()) },
        )
    }
    liveTestStatus?.let { (tone, msg) ->
        XdNote(msg, tone = tone)
    }
    Text(stringResource(R.string.mp_live_api_label), style = XdText.small, color = Xd.colors.fg2)
    XdTextInput(
        value = apiInput,
        onValueChange = { value ->
            apiInput = value
            onApiAddressChange(value.trim())
        },
        placeholder = SystemLink.DEFAULT_API_ADDRESS,
        modifier = Modifier.fillMaxWidth(),
        width = 520.dp,
    )
    FlowRow(
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        XdButton(
            text = stringResource(R.string.mp_live_save_server),
            icon = XdIcons.plus,
            kind = XdButtonKind.SECONDARY,
            size = XdButtonSize.SM,
            modifier = TouchTarget,
            enabled = apiInput.isNotBlank() && presets.none { it.equals(apiInput.trim(), ignoreCase = true) },
            onClick = { onSaveApiServer(apiInput) },
        )
        XdButton(
            text = stringResource(R.string.mp_live_remove_server),
            icon = XdIcons.trash,
            kind = XdButtonKind.GHOST,
            size = XdButtonSize.SM,
            modifier = TouchTarget,
            enabled = canRemoveSelected,
            onClick = { onRemoveApiServer(apiInput) },
        )
    }
    if (presets.isNotEmpty()) {
        FlowRow(
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            for (preset in presets) {
                XdChip(
                    text = preset.removePrefix("https://").removePrefix("http://").trimEnd('/'),
                    selected = apiInput.trim().equals(preset, ignoreCase = true),
                    onClick = {
                        apiInput = preset
                        onApiAddressChange(preset)
                    },
                    modifier = TouchTarget,
                )
            }
        }
    }
    if (isCleartextHttp) {
        XdNote(stringResource(R.string.mp_live_http_warning), tone = NoteTone.WARN)
    }
    XdSwitchRow(stringResource(R.string.mp_live_upnp), upnp, onUpnpChange, stringResource(R.string.mp_live_upnp_sub))
    XdSwitchRow(stringResource(R.string.st_t_live_xstorage_backend), xstorageBackend, onXstorageChange,
        stringResource(R.string.st_d_live_xstorage_backend))
    XdSwitchRow(stringResource(R.string.st_t_live_log_mask_ips), logMaskIps, onLogMaskChange,
        stringResource(R.string.st_d_live_log_mask_ips))
    XdSwitchRow(stringResource(R.string.st_t_live_bind_interface), bindInterface, onBindInterfaceChange,
        stringResource(R.string.st_d_live_bind_interface))
    XdListRow(
        title = stringResource(R.string.mp_live_port_offset),
        subtitle = stringResource(R.string.mp_live_port_offset_sub),
        divider = false,
        actions = {
            XdStepper(
                label = portOffset.toString(),
                onPrevious = { onPortOffsetChange((portOffset - 50).coerceAtLeast(0)) },
                onNext = { onPortOffsetChange((portOffset + 50).coerceAtMost(2000)) },
            )
        },
    )
}
