@file:OptIn(androidx.compose.foundation.layout.ExperimentalLayoutApi::class)

package xendroid.compose.ui.patches

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.unit.dp
import xendroid.compose.R
import xendroid.compose.patches.LivePatchItem
import xendroid.compose.patches.PatchApplyScope
import xendroid.compose.patches.PatchFilter
import xendroid.compose.patches.filterPatches
import xendroid.compose.ui.design.BadgeTone
import xendroid.compose.ui.design.NoteTone
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdBadge
import xendroid.compose.ui.design.XdButton
import xendroid.compose.ui.design.XdButtonSize
import xendroid.compose.ui.design.XdChip
import xendroid.compose.ui.design.XdEmpty
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdNote
import xendroid.compose.ui.design.XdSearchField
import xendroid.compose.ui.design.XdSwitch
import xendroid.compose.ui.design.XdText
import xendroid.compose.ui.design.focusRing
import xendroid.compose.ui.design.rememberLeaveTouchMode
import xendroid.compose.ui.design.rememberReducedMotion
import xendroid.compose.ui.design.xdRound

/** Where a controller lands in the list: the search box (X) and the first row. */
class PatchListFocus(val list: LazyListState) {
    val search = FocusRequester()
    val first = FocusRequester()
}

@Composable
fun rememberPatchListFocus(): PatchListFocus {
    val list = rememberLazyListState()
    return remember(list) { PatchListFocus(list) }
}

/** The search box is the list's first item, so it is brought back into view before it takes the focus. */
suspend fun PatchListFocus.toSearch() {
    list.scrollToItem(0)
    withFrameNanos { }
    runCatching { search.requestFocus() }
}

/**
 * The patches list, the same outside a game and inside it: search, filter chips, one row per
 * patch. [header] sits between the chips and the rows, [group] heads the rows of each file.
 */
@Composable
fun XdPatchesList(
    items: List<LivePatchItem>,
    filter: PatchFilter,
    query: String,
    onToggle: (LivePatchItem) -> Unit,
    onImport: () -> Unit,
    onFilter: (PatchFilter) -> Unit,
    onQuery: (String) -> Unit,
    modifier: Modifier = Modifier,
    focus: PatchListFocus = rememberPatchListFocus(),
    filters: List<PatchFilter> = PatchFilter.entries,
    /** The "Live" / "Next start" mark on each row (only in a running game do they differ). */
    showScope: Boolean = true,
    pending: Set<String> = emptySet(),
    /** Why a row will not move, or what turning it on would risk. */
    reason: @Composable (LivePatchItem) -> String? = { null },
    labelOf: (LivePatchItem) -> String = { it.fileName },
    group: (@Composable (fileName: String) -> Unit)? = null,
    header: (@Composable () -> Unit)? = null,
    emptyText: String? = null,
) {
    // Kept while nothing they are made of changes: the names are read each time (the lambda is new each time), the filter is not.
    val labels = items.map(labelOf)
    val visible = remember(items, labels, query, filter) { filterPatches(items, query, filter, labelOf) }
    val byFile = remember(visible) { visible.groupBy { it.fileName } }
    val controller = Xd.controller
    val leaveTouchMode = rememberLeaveTouchMode()
    var held by remember { mutableStateOf(false) }
    // As the list comes up, or the focused row leaves it (a filter), a controller lands on a row.
    if (controller) LaunchedEffect(remember(visible) { visible.map { it.id } }) {
        withFrameNanos { }
        withFrameNanos { }
        if (!held) {
            leaveTouchMode()
            val row = visible.isNotEmpty() && runCatching { focus.first.requestFocus() }.isSuccess
            if (!row) runCatching { focus.search.requestFocus() }
        }
    }
    LazyColumn(
        modifier.fillMaxSize().onFocusChanged { held = it.hasFocus },
        state = focus.list,
        verticalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        item(key = "tools") {
            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    XdSearchField(
                        query, onQuery, stringResource(R.string.pt_search_hint),
                        Modifier.weight(1f).focusRequester(focus.search),
                        height = 48.dp, keyboardOnFocus = !controller,
                    )
                    // The button's word is short; a screen reader gets the whole of it.
                    val addFile = stringResource(R.string.pt_add)
                    XdButton(
                        stringResource(R.string.patches_add), onImport,
                        Modifier.heightIn(min = 48.dp).semantics { contentDescription = addFile },
                        size = XdButtonSize.LG, icon = XdIcons.plus,
                    )
                }
                FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    for (kind in filters) {
                        XdChip(patchFilterLabel(kind), filter == kind, { onFilter(kind) }, Modifier.heightIn(min = 48.dp))
                    }
                }
            }
        }
        if (header != null) item(key = "header") { header() }
        if (visible.isEmpty()) {
            item(key = "empty") { XdEmpty(emptyText ?: stringResource(R.string.pt_search_empty)) }
        }
        for ((fileName, rows) in byFile) {
            if (group != null) item(key = "group:$fileName") { group(fileName) }
            items(rows, key = { it.id }) { item ->
                PatchRow(
                    item = item,
                    showScope = showScope,
                    applying = item.id in pending,
                    reason = reason(item),
                    onToggle = onToggle,
                    modifier = if (item.id == visible.first().id) Modifier.focusRequester(focus.first) else Modifier,
                )
            }
        }
    }
}

@Composable
private fun patchFilterLabel(filter: PatchFilter): String = stringResource(
    when (filter) {
        PatchFilter.ALL -> R.string.xd_set_filter_all
        PatchFilter.ENABLED -> R.string.pt_filter_enabled
        PatchFilter.LIVE -> R.string.patches_badge_live
        PatchFilter.FPS_60 -> R.string.patches_filter_60
        PatchFilter.WIDESCREEN -> R.string.pt_filter_widescreen
    },
)

/** The whole row is the switch: one stop for the D-pad, and a large target for the finger. */
@Composable
private fun PatchRow(
    item: LivePatchItem,
    showScope: Boolean,
    applying: Boolean,
    reason: String?,
    onToggle: (LivePatchItem) -> Unit,
    modifier: Modifier,
) {
    val c = Xd.colors
    val shape = xdRound(12.dp)
    val applyingText = stringResource(R.string.patches_applying)
    Row(
        modifier
            .fillMaxWidth()
            .focusRing(shape)
            .clip(shape)
            .background(c.s1)
            .toggleable(value = item.enabled, role = Role.Switch) { onToggle(item) }
            .semantics { if (applying) stateDescription = applyingText }
            .heightIn(min = 56.dp)
            .padding(horizontal = 12.dp, vertical = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(3.dp)) {
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(3.dp)) {
                Text(item.name, style = XdText.label, color = c.fg, modifier = Modifier.align(Alignment.CenterVertically))
                if (showScope) {
                    if (item.scope == PatchApplyScope.LIVE_MEMORY) XdBadge(stringResource(R.string.patches_badge_live), Modifier.align(Alignment.CenterVertically), tone = BadgeTone.OK)
                    else XdBadge(stringResource(R.string.patches_badge_next_boot), Modifier.align(Alignment.CenterVertically))
                }
            }
            val about = listOfNotNull(item.description?.takeIf { it.isNotBlank() },
                item.author?.takeIf { it.isNotBlank() }?.let { stringResource(R.string.pt_by, it) })
            if (about.isNotEmpty()) Text(about.mapIndexed { i, part -> if (i < about.lastIndex) part.trimEnd().removeSuffix(".") else part }.joinToString(" · "), style = XdText.small, color = c.fg3)
            reason?.let { XdNote(it, tone = NoteTone.WARN) }
        }
        when {
            !applying -> XdSwitch(item.enabled, onCheckedChange = null)
            // A spinner is motion for its own sake: with animations off the word says it.
            rememberReducedMotion() -> Text(applyingText, style = XdText.small, color = c.fg2)
            else -> CircularProgressIndicator(Modifier.size(22.dp), color = c.acc, strokeWidth = 2.dp)
        }
    }
}
