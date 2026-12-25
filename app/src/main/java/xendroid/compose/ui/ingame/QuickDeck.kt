@file:OptIn(androidx.compose.foundation.ExperimentalFoundationApi::class)

package xendroid.compose.ui.ingame

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.relocation.BringIntoViewRequester
import androidx.compose.foundation.relocation.bringIntoViewRequester
import androidx.compose.foundation.rememberScrollState
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.SemanticsPropertyKey
import androidx.compose.ui.semantics.SemanticsPropertyReceiver
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.toggleableState
import androidx.compose.ui.state.ToggleableState
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import xendroid.compose.R
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.design.XdText
import xendroid.compose.ui.design.horizontalScrollFade
import xendroid.compose.ui.design.xdRound

/** The test tag of an action's quick-access tile. */
internal fun quickDeckTag(action: InGameAction): String = "quick_deck_${action.name}"

/** Which tile the controller's cursor is on (the host drives it, so it is not Compose focus). */
internal val DeckCursor = SemanticsPropertyKey<Boolean>("DeckCursor")
private var SemanticsPropertyReceiver.deckCursor by DeckCursor

/** What a tile says under its name, from the same [MenuValue] as the action's row; null: nothing. */
internal fun deckTileValue(action: InGameAction, value: MenuValue, on: String, off: String): String? = when (action.kind) {
    RowKind.TOGGLE -> if (value.on) on else off
    RowKind.CHOICE -> value.options.getOrNull(value.selected) ?: value.text
    RowKind.CYCLE -> value.text
    // A button's row text is a sentence; only the network's is already a status.
    else -> value.short ?: value.text.takeIf { action == InGameAction.MULTIPLAYER_P2P }
}

/**
 * Quick access at the top of the open category: the most used actions as tiles. A tap (or A on the
 * focused one) runs the same [onAction] as the action's row, so there is no second state.
 */
@Composable
internal fun QuickDeck(
    actions: List<InGameAction>,
    values: Map<InGameAction, MenuValue>,
    /** The tile the controller is on; null while it is on the rows. */
    focus: Int?,
    highlightSelection: Boolean,
    /** 2 = a grid (portrait), 0 = a strip that scrolls sideways. */
    columns: Int,
    focusRequester: BringIntoViewRequester,
    onAction: (InGameAction) -> Unit,
) {
    val tile: @Composable (Int, Modifier) -> Unit = { index, modifier ->
        val action = actions[index]
        QuickTile(
            action, values[action] ?: MenuValue(), focused = index == focus, highlightSelection = highlightSelection,
            modifier = if (index == focus) modifier.bringIntoViewRequester(focusRequester) else modifier,
        ) { onAction(action) }
    }
    if (columns > 0) {
        Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            actions.indices.chunked(columns).forEach { line ->
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    line.forEach { tile(it, Modifier.weight(1f)) }
                    repeat(columns - line.size) { Spacer(Modifier.weight(1f)) }
                }
            }
        }
    } else {
        val scroll = rememberScrollState()
        Row(
            Modifier.fillMaxWidth().horizontalScrollFade(scroll).horizontalScroll(scroll),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            actions.indices.forEach { tile(it, Modifier.width(132.dp)) }
        }
    }
}

@Composable
private fun QuickTile(
    action: InGameAction,
    value: MenuValue,
    focused: Boolean,
    highlightSelection: Boolean,
    modifier: Modifier,
    onClick: () -> Unit,
) {
    val c = Xd.colors
    val shape = xdRound(12.dp)
    val lit = focused && highlightSelection
    val toggle = action.kind == RowKind.TOGGLE
    val shown = deckTileValue(action, value, stringResource(R.string.menu_on), stringResource(R.string.menu_off))
    Row(
        modifier
            .heightIn(min = 52.dp)
            .testTag(quickDeckTag(action))
            // Screen readers hear the action's own state; the host's cursor is not a "selected" function.
            .semantics(mergeDescendants = true) {
                deckCursor = focused
                if (toggle) toggleableState = ToggleableState(value.on)
            }
            .clip(shape)
            .background(if (lit) c.lit else c.s1)
            .then(
                if (lit) Modifier.border(2.dp, if (XdSkin.x360) c.fg else c.acc, shape)
                else if (XdSkin.x360) Modifier else Modifier.border(1.dp, c.line, shape)
            )
            .clickable(enabled = value.enabled, role = if (toggle) Role.Switch else Role.Button, onClick = onClick)
            .alpha(if (value.enabled) 1f else 0.45f)
            .padding(horizontal = 10.dp, vertical = 6.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Icon(action.guideIcon(), null, Modifier.size(18.dp), tint = if (lit && !XdSkin.x360) c.acc else c.fg2)
        Column(Modifier.weight(1f)) {
            Text(action.shortName(), style = XdText.labelSm, color = c.fg, maxLines = if (shown == null) 2 else 1, overflow = TextOverflow.Ellipsis)
            if (shown != null) Text(shown, style = XdText.small, color = if (lit) c.fg else c.fg3, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
    }
}

/** The tile's name: shorter than the row's title where that one does not fit. */
@Composable
private fun InGameAction.shortName(): String = when (this) {
    InGameAction.PATCHES_CHEATS -> stringResource(R.string.quick_deck_short_patches)
    InGameAction.HUD_PRESET -> stringResource(R.string.quick_deck_short_hud)
    InGameAction.SMART_30FPS_LOCK -> stringResource(R.string.quick_deck_short_smart30)
    InGameAction.ZEROFG -> stringResource(R.string.quick_deck_short_zerofg)
    InGameAction.MULTIPLAYER_P2P -> stringResource(R.string.xd_area_multiplayer)
    InGameAction.TOUCH_PRESET -> stringResource(R.string.quick_deck_short_touch)
    InGameAction.APPLY_RECOMMENDED_PROFILE -> stringResource(R.string.quick_deck_short_profile)
    else -> title()
}
