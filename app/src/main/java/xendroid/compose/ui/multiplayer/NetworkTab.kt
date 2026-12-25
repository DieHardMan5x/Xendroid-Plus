package xendroid.compose.ui.multiplayer

import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import xendroid.compose.R
import xendroid.compose.core.MultiplayerDesyncGuard
import xendroid.compose.core.NatProbeResult
import xendroid.compose.data.Game
import xendroid.compose.ui.design.NoteTone
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdButton
import xendroid.compose.ui.design.XdButtonKind
import xendroid.compose.ui.design.XdButtonSize
import xendroid.compose.ui.design.XdCard
import xendroid.compose.ui.design.XdEmpty
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdKv
import xendroid.compose.ui.design.XdListRow
import xendroid.compose.ui.design.XdNote
import xendroid.compose.ui.design.XdSearchField
import xendroid.compose.ui.design.XdSheet
import xendroid.compose.ui.design.XdText

/** Picks one game out of the whole library: a button, and a searchable sheet behind it. */
@Composable
internal fun GamePickerButton(
    games: List<Game>,
    selected: Game?,
    onSelect: (Game) -> Unit,
    open: Boolean,
    onOpenChange: (Boolean) -> Unit,
) {
    XdButton(
        text = selected?.let { stringResource(R.string.mp_pick_game_current, it.name) }
            ?: stringResource(R.string.mp_pick_game),
        icon = XdIcons.gamepad,
        onClick = { onOpenChange(true) },
        modifier = TouchTarget,
    )
    if (!open) return
    var query by rememberSaveable { mutableStateOf("") }
    val found = remember(games, query) { MultiplayerTabs.search(games, query) { listOf(it.name, it.titleId) } }
    XdSheet(onDismiss = { onOpenChange(false) }, title = stringResource(R.string.mp_pick_game)) {
        XdSearchField(query, { query = it }, stringResource(R.string.mp_pick_game_search),
            Modifier.fillMaxWidth(), height = 48.dp, keyboardOnFocus = false)
        if (found.isEmpty()) XdEmpty(stringResource(R.string.mp_pick_game_empty))
        LazyColumn(Modifier.fillMaxWidth().heightIn(max = 320.dp)) {
            items(found, key = { it.stableId }) { game ->
                XdListRow(
                    title = game.name,
                    subtitle = game.titleId,
                    modifier = TouchTarget,
                    onClick = {
                        onSelect(game)
                        onOpenChange(false)
                    },
                )
            }
        }
    }
}

@Composable
internal fun NatCard(
    natProbing: Boolean,
    natResult: NatProbeResult?,
    natError: String?,
    onRunNatProbe: () -> Unit,
) {
    XdCard(Modifier.fillMaxWidth(), title = stringResource(R.string.mp_nat_card), icon = XdIcons.bolt) {
        Text(stringResource(R.string.mp_nat_desc), style = XdText.small, color = Xd.colors.fg2)
        XdButton(
            text = stringResource(if (natProbing) R.string.mp_nat_testing else R.string.mp_nat_test_btn),
            icon = XdIcons.bolt,
            kind = XdButtonKind.PRIMARY,
            size = XdButtonSize.SM,
            modifier = TouchTarget,
            enabled = !natProbing,
            onClick = onRunNatProbe,
        )
        if (natError != null) {
            XdNote(natError, tone = NoteTone.WARN)
        }
        if (natResult != null) {
            val (summary, tone) = when (natResult.natType.lowercase()) {
                "open" -> stringResource(R.string.mp_nat_open) to NoteTone.INFO
                "cone" -> stringResource(R.string.mp_nat_moderate) to NoteTone.INFO
                "symmetric" -> stringResource(R.string.mp_nat_strict) to NoteTone.WARN
                else -> stringResource(R.string.mp_nat_blocked) to NoteTone.WARN
            }
            XdNote(summary, tone = tone)
            val ipv6Text = if (natResult.ipv6Reachable) {
                stringResource(R.string.mp_nat_ipv6_ok, natResult.mappedV6.ifBlank { natResult.localV6 })
            } else {
                stringResource(R.string.mp_nat_ipv6_no)
            }
            val (upnpLabel, upnpTone) = when {
                natResult.upnpAvailable && !natResult.upnpDoubleNat ->
                    stringResource(R.string.mp_nat_upnp_ok, natResult.upnpWanIp.ifBlank { natResult.upnpStatus }) to NoteTone.OK
                natResult.upnpDoubleNat ->
                    stringResource(R.string.mp_nat_upnp_double, natResult.upnpWanIp.ifBlank { natResult.upnpStatus }) to NoteTone.WARN
                else ->
                    stringResource(R.string.mp_nat_upnp_none, natResult.upnpError.ifBlank { natResult.upnpStatus }) to NoteTone.MUTED
            }
            XdKv(
                listOf(
                    stringResource(R.string.mp_nat_rtt, natResult.rttMs) to
                        if (natResult.ipv4Reachable) "${natResult.mappedV4}:${natResult.mappedV4Port}" else "—",
                ),
            )
            XdNote(ipv6Text, tone = if (natResult.ipv6Reachable) NoteTone.OK else NoteTone.MUTED)
            XdNote(upnpLabel, tone = upnpTone)
        }
    }
}

@Composable
internal fun DesyncGuardCard(
    inspectableGames: List<Game>,
    selectedGame: Game?,
    onSelectGame: (Game) -> Unit,
    pickerOpen: Boolean,
    onPickerOpenChange: (Boolean) -> Unit,
    desyncReport: MultiplayerDesyncGuard.DesyncReport?,
    skipsPatches: Boolean,
    onPrepare: (Game) -> Unit,
) {
    XdCard(Modifier.fillMaxWidth(), title = stringResource(R.string.mp_guard_card), icon = XdIcons.shield) {
        Text(stringResource(R.string.mp_guard_desc), style = XdText.small, color = Xd.colors.fg2)
        if (inspectableGames.isEmpty()) {
            XdEmpty(stringResource(R.string.mp_guard_select_game))
        } else {
            GamePickerButton(inspectableGames, selectedGame, onSelectGame, pickerOpen, onPickerOpenChange)
        }
        if (desyncReport != null) {
            val tuText = if (desyncReport.installedTuVersions.isNotEmpty()) {
                stringResource(R.string.mp_guard_tu_info, desyncReport.installedTuVersions.joinToString(", "), desyncReport.mediaId ?: "—")
            } else {
                stringResource(R.string.mp_guard_tu_none, desyncReport.mediaId ?: "—")
            }
            XdKv(listOf(
                "Title ID" to desyncReport.titleId,
                stringResource(R.string.mp_guard_tu_label) to tuText,
            ))
            if (!desyncReport.applyTitleUpdate) {
                XdNote(stringResource(R.string.mp_guard_tu_disabled), tone = NoteTone.WARN)
            }
            if (desyncReport.hasPatchWarning) {
                XdNote(stringResource(R.string.mp_guard_patch_warn, desyncReport.flaggedPatches.joinToString(", ")), tone = NoteTone.WARN)
            }
            if (desyncReport.hasPluginWarning) {
                XdNote(stringResource(R.string.mp_guard_plugin_warn, desyncReport.activePluginCount), tone = NoteTone.WARN)
            }
            if (desyncReport.isReady) {
                XdNote(stringResource(R.string.mp_guard_ok), tone = NoteTone.INFO)
            }
        }
        if (selectedGame != null) {
            XdButton(
                text = stringResource(R.string.mp_prepare),
                icon = XdIcons.play,
                kind = XdButtonKind.PRIMARY,
                onClick = { onPrepare(selectedGame) },
                modifier = TouchTarget,
            )
            Text(
                stringResource(
                    if (skipsPatches && desyncReport?.hasPatchWarning == true) R.string.mp_prepare_sub_patches
                    else R.string.mp_prepare_sub,
                ),
                style = XdText.small, color = Xd.colors.fg3,
            )
        }
    }
}
