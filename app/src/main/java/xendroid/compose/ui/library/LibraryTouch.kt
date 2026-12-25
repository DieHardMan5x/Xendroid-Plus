package xendroid.compose.ui.library

import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.focusGroup
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyGridState
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.material3.VerticalDivider
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.ExperimentalComposeUiApi
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.blur
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusDirection
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusProperties
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import coil.compose.AsyncImage
import xendroid.compose.ui.design.xdBackdrop
import xendroid.compose.R
import xendroid.compose.compatibility.CompatStatus
import xendroid.compose.data.Game
import xendroid.compose.sessions.TitleActivity
import xendroid.compose.ui.design.BBottomBar
import xendroid.compose.ui.design.BRail
import xendroid.compose.ui.design.GameCover
import xendroid.compose.ui.design.PadButton
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdArea
import xendroid.compose.ui.design.XdButton
import xendroid.compose.ui.design.XdButtonKind
import xendroid.compose.ui.design.XdChip
import xendroid.compose.ui.design.XdChipRow
import xendroid.compose.ui.design.XdChipSeparator
import xendroid.compose.ui.design.XdDot
import xendroid.compose.ui.design.XdEmpty
import xendroid.compose.ui.design.XdIconButton
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdKv
import xendroid.compose.ui.design.XdLayout
import xendroid.compose.ui.design.XdLink
import xendroid.compose.ui.design.XdSearchField
import xendroid.compose.ui.design.XdSegmented
import xendroid.compose.ui.design.XdSelect
import xendroid.compose.ui.design.XdStatusPill
import xendroid.compose.ui.design.XdText
import xendroid.compose.ui.design.padButtonOf
import xendroid.compose.ui.design.part
import xendroid.compose.ui.design.xdRound
import xendroid.compose.ui.design.verticalScrollFade

/** One library card's art: the cover file (or icon) and whether only the 64 px icon exists. */
class CoverArt(val model: Any, val smart: Boolean)

/**
 * The library for touch (B): the rail, search, sort and cover size, the filter chips and a grid of
 * covers; in landscape the chosen game's panel on the right (Play, details, quick settings).
 */
@OptIn(ExperimentalFoundationApi::class)
@Composable
fun LibraryTouch(
    data: LibraryData,
    filter: LibraryFilter,
    onFilter: (LibraryFilter) -> Unit,
    query: String,
    onQuery: (String) -> Unit,
    density: CoverDensity,
    onDensity: (CoverDensity) -> Unit,
    onSort: (LibrarySort) -> Unit,
    selected: Game?,
    onSelect: (Game) -> Unit,
    artOf: (Game) -> CoverArt,
    onOpen: (Game) -> Unit,
    onFavorite: (Game) -> Unit,
    onMenu: () -> Unit,
    gridState: LazyGridState,
    notices: @Composable () -> Unit,
    detail: @Composable (Game) -> Unit,
    area: XdArea = XdArea.GAMES,
    /** The filtered games, null while a long library is still being ordered. */
    shown: List<Game>? = rememberShown(data, filter, query),
) {
    val c = Xd.colors
    val visible = shown.orEmpty()
    val covers = remember { FocusRequester() }
    val pickedCover = remember { FocusRequester() }
    // The key of the chosen game's card while it is composed (it carries pickedCover).
    var pickedKey by remember { mutableStateOf<String?>(null) }
    BoxWithConstraints(Modifier.fillMaxSize().xdBackdrop(c).firstFocusTo {
        val key = pickedKey
        when {
            key != null && gridState.layoutInfo.visibleItemsInfo.any { it.key == key } -> pickedCover
            visible.isNotEmpty() -> covers
            else -> null
        }
    }) {
        val phone = XdLayout.phonePortrait(maxWidth.value, maxHeight.value)
        // Upright, a tablet has the rail but not the width for the game's panel: a tap opens the game, as on a phone.
        val beside = XdLayout.detailBeside(maxWidth.value, maxHeight.value)
        val main: @Composable (Modifier) -> Unit = { m ->
            Column(
                m.windowInsetsPadding(
                    WindowInsets.safeDrawing.part(
                        top = true,
                        bottom = !phone,
                        start = phone,
                        end = !beside,
                    )
                ).fillMaxHeight()
            ) {
                Row(
                    Modifier.fillMaxWidth().padding(start = 14.dp, end = 14.dp, top = 12.dp, bottom = 8.dp),
                    verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(if (phone) 6.dp else 8.dp),
                ) {
                    XdSearchField(query, onQuery, stringResource(R.string.lib_search), Modifier.weight(1f))
                    if (!phone) XdSelect(LibrarySort.entries.map { it to sortText(it) }, data.sort, onSort)
                    XdSegmented(
                        listOf(CoverDensity.SMALL to stringResource(R.string.xd_lib_density_s), CoverDensity.MEDIUM to stringResource(R.string.xd_lib_density_m),
                            CoverDensity.LARGE to stringResource(R.string.xd_lib_density_l)),
                        density, onDensity, compact = phone,
                    )
                    XdIconButton(XdIcons.more, stringResource(R.string.lib_more), onMenu)
                }
                notices()
                XdChipRow(contentPadding = PaddingValues(start = 14.dp, end = 14.dp, top = 2.dp, bottom = 10.dp)) {
                    XdChip(stringResource(R.string.xd_lib_all), filter == LibraryFilter.All, { onFilter(LibraryFilter.All) }, count = data.games.size)
                    XdChip(stringResource(R.string.lib_favorites), filter == LibraryFilter.Favorites, { onFilter(LibraryFilter.Favorites) },
                        count = data.count(LibraryFilter.Favorites), icon = XdIcons.star)
                    if (data.showsOnline(filter)) XdChip(stringResource(R.string.xd_lib_online), filter == LibraryFilter.OnlineNow,
                        { onFilter(LibraryFilter.OnlineNow) }, count = data.count(LibraryFilter.OnlineNow), icon = XdIcons.wifi)
                    for (col in data.collections) {
                        val f = LibraryFilter.Collection(col.name)
                        XdChip(col.name, filter == f, { onFilter(f) }, count = col.members.size)
                    }
                    if (data.formats.size > 1) {
                        XdChipSeparator()
                        for (fmt in data.formats) {
                            val f = LibraryFilter.Format(fmt)
                            XdChip(formatLabel(fmt), filter == f, { onFilter(f) }, count = data.count(f))
                        }
                    }
                    if (data.compat.isNotEmpty() || filter is LibraryFilter.Compat) {
                        XdChipSeparator()
                        CompatSelect(filter, onFilter)
                    }
                    if (phone) {
                        XdChipSeparator()
                        XdSelect(LibrarySort.entries.map { it to sortText(it) }, data.sort, onSort)
                    }
                }
                if (shown == null) {
                    Box(Modifier.weight(1f).fillMaxWidth())
                } else if (shown.isEmpty()) {
                    XdEmpty(stringResource(R.string.lib_no_match)) {
                        XdLink(stringResource(R.string.lib_clear_search), { onQuery(""); onFilter(LibraryFilter.All) })
                    }
                } else {
                    LazyVerticalGrid(
                        state = gridState,
                        columns = GridCells.Adaptive(density.minWidth.dp),
                        contentPadding = PaddingValues(start = 14.dp, end = 14.dp, top = 4.dp, bottom = 22.dp),
                        verticalArrangement = Arrangement.spacedBy(16.dp),
                        horizontalArrangement = Arrangement.spacedBy(12.dp),
                        modifier = Modifier.weight(1f).fillMaxWidth().focusRequester(covers),
                    ) {
                        items(visible, key = { it.stableId }) { game ->
                            val picked = beside && game.stableId == selected?.stableId
                            if (picked) DisposableEffect(game.stableId) {
                                pickedKey = game.stableId
                                // The cards are composed apart: the next pick may have come first.
                                onDispose { if (pickedKey == game.stableId) pickedKey = null }
                            }
                            // The card takes its own facts, not the whole library: a room count moving redraws one card.
                            LibraryCard(
                                game, artOf(game), favorite = data.favorite(game), liveCount = data.liveCount(game),
                                status = data.status(game), played = data.played(game), badge = data.badge(game),
                                picked = picked, small = density == CoverDensity.SMALL,
                                modifier = if (picked) Modifier.focusRequester(pickedCover) else Modifier,
                                onClick = { if (!beside || game.stableId == selected?.stableId) onOpen(game) else onSelect(game) },
                                onLongClick = { onOpen(game) },
                                onFocused = { if (beside) onSelect(game) },
                                onPad = { b ->
                                    when (b) {
                                        PadButton.Y -> { onFavorite(game); true }
                                        PadButton.X -> { onOpen(game); true }
                                        else -> false
                                    }
                                },
                            )
                        }
                    }
                }
            }
        }
        if (phone) {
            Column(Modifier.fillMaxSize()) { main(Modifier.weight(1f)); BBottomBar(area) }
        } else if (!beside) {
            Row(Modifier.fillMaxSize()) { BRail(area); main(Modifier.weight(1f)) }
        } else {
            val detailWidth = XdLayout.detailPanelWidthDp(maxWidth.value).dp
            Row(Modifier.fillMaxSize()) {
                BRail(area)
                main(Modifier.weight(1f))
                VerticalDivider(thickness = 1.dp, color = c.line)
                Box(
                    Modifier
                        .width(detailWidth)
                        .fillMaxHeight()
                        .background(c.s1)
                        .windowInsetsPadding(WindowInsets.safeDrawing.part(top = true, end = true, bottom = true)),
                    contentAlignment = if (selected == null) Alignment.Center else Alignment.TopStart,
                ) {
                    if (selected != null) detail(selected) else XdEmpty(stringResource(R.string.xd_lib_pick))
                }
            }
        }
    }
}

/**
 * The focus that comes into the library from outside it, in practice from nowhere (a controller's
 * first press), goes to the covers: to the chosen game's when its card is on screen, else to the
 * top-left one ([target], null when there are no covers). On its own it took the control nearest
 * the top-left corner, the search field in portrait, and the keyboard came up over the games.
 * Only the D-pad's directions are sent there: a tap focuses what it touched (its request enters as
 * [FocusDirection.Enter]), Tab goes through the controls in order, and moves inside the library
 * are not entries.
 */
@OptIn(ExperimentalComposeUiApi::class)
private fun Modifier.firstFocusTo(target: () -> FocusRequester?): Modifier =
    focusProperties {
        enter = { if (it in DPAD) target() ?: FocusRequester.Default else FocusRequester.Default }
    }.focusGroup()

private val DPAD = setOf(FocusDirection.Up, FocusDirection.Down, FocusDirection.Left, FocusDirection.Right)

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun LibraryCard(
    game: Game,
    art: CoverArt,
    favorite: Boolean,
    liveCount: Int,
    status: CompatStatus?,
    played: TitleActivity?,
    badge: LibraryBadge?,
    picked: Boolean,
    small: Boolean,
    onClick: () -> Unit,
    onLongClick: () -> Unit,
    onFocused: () -> Unit,
    onPad: (PadButton) -> Boolean,
    modifier: Modifier = Modifier,
) {
    val c = Xd.colors
    var focused by remember { mutableStateOf(false) }
    val radius = xdRound(c.coverRadius)
    // The dot says the rating by colour alone: a screen reader gets the words.
    val rating = compatShortText(status)
    Column(
        modifier
            .onFocusChanged { focused = it.isFocused; if (it.isFocused) onFocused() }
            .onPreviewKeyEvent { e -> padButtonOf(e)?.let(onPad) ?: false }
            .combinedClickable(onClick = onClick, onLongClick = onLongClick)
            .semantics { contentDescription = game.name; stateDescription = rating },
        verticalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        Box(
            Modifier.then(
                when {
                    focused -> Modifier.border(2.5.dp, c.fg, radius)
                    picked -> Modifier.border(2.5.dp, c.acc, radius)
                    else -> Modifier
                }
            ).padding(if (focused || picked) 2.dp else 0.dp)
        ) {
            GameCover(art.model, game.name, art.smart, favorite = favorite, discLabel = discBadge(game), liveCount = liveCount)
        }
        Text(game.name, style = XdText.labelSm.copy(fontSize = if (small) 11.5.sp else 12.5.sp, lineHeight = 15.sp), color = c.fg,
            maxLines = 2, overflow = TextOverflow.Ellipsis)
        if (!small) Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(5.dp)) {
            XdDot(status.tone())
            Text(playedAgo(played) ?: stringResource(R.string.xd_lib_never), Modifier.weight(1f, fill = false),
                style = XdText.tiny.copy(fontSize = 11.sp), color = c.fg3, maxLines = 1, overflow = TextOverflow.Ellipsis)
            BadgeIcon(badge)
        }
    }
}

/** The card's one icon: a recommended profile, or how many patches and plugins are on. */
@Composable
private fun BadgeIcon(badge: LibraryBadge?) {
    val c = Xd.colors
    when (badge) {
        LibraryBadge.Recommended -> Icon(XdIcons.sliders, stringResource(R.string.xd_lib_badge_profile), Modifier.size(12.dp), tint = c.acc)
        is LibraryBadge.Active -> {
            val spoken = stringResource(R.string.xd_lib_badge_active_cd, badge.count)
            Text(stringResource(R.string.xd_lib_badge_active, badge.count), Modifier.semantics { contentDescription = spoken },
                style = XdText.tiny.copy(fontSize = 11.sp, fontWeight = FontWeight.Bold), color = c.fg2, maxLines = 1)
        }
        null -> Unit
    }
}

/** One compatibility rating as a filter; "any" goes back to everything. */
@Composable
internal fun CompatSelect(filter: LibraryFilter, onFilter: (LibraryFilter) -> Unit) {
    val options = buildList<Pair<LibraryFilter, String>> {
        add(LibraryFilter.All to stringResource(R.string.xd_lib_any_compat))
        for (tier in CompatStatus.entries.reversed()) add(LibraryFilter.Compat(tier) to compatShortText(tier))
    }
    XdSelect(options, filter as? LibraryFilter.Compat ?: LibraryFilter.All, onFilter)
}

/**
 * The chosen game's panel (touch, landscape): its art behind the head, Play / Details / favourite,
 * play time, last session, patches, who plays, and the quick settings of this game.
 */
@Composable
fun LibraryDetailPanel(
    game: Game,
    data: LibraryData,
    art: CoverArt,
    lastSession: String?,
    patches: String?,
    signsInAs: String?,
    onPlay: () -> Unit,
    onOpen: () -> Unit,
    onFavorite: () -> Unit,
    onAllSettings: () -> Unit,
    preparing: Boolean,
    quickSettings: (@Composable () -> Unit)?,
) {
    val c = Xd.colors
    val detailScroll = rememberScrollState()
    Column(Modifier.fillMaxSize().verticalScrollFade(detailScroll).verticalScroll(detailScroll)) {
        Box(Modifier.fillMaxWidth()) {
            AsyncImage(art.model, null, Modifier.matchParentSize().blur(26.dp), contentScale = ContentScale.Crop, alpha = 0.5f)
            Box(Modifier.matchParentSize().background(Brush.verticalGradient(listOf(Color(0x3315191C), c.s1), startY = 0f)))
            Row(Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 16.dp, bottom = 14.dp),
                verticalAlignment = Alignment.Bottom, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                Box(Modifier.width(86.dp)) { GameCover(art.model, game.name, art.smart, favorite = data.favorite(game), liveCount = data.liveCount(game)) }
                Column(Modifier.weight(1f)) {
                    Text(game.name, style = XdText.h2.copy(lineHeight = 22.sp), color = c.fg, maxLines = 3, overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.padding(bottom = 6.dp))
                    Text(listOfNotNull(game.titleId, formatLabel(game.format)).joinToString(" · "), style = XdText.mono.copy(fontSize = 11.sp),
                        color = c.fg3, modifier = Modifier.padding(bottom = 6.dp))
                    XdStatusPill(compatShortText(data.status(game)), data.status(game).tone())
                }
            }
        }
        Column(Modifier.padding(start = 16.dp, end = 16.dp, top = 2.dp, bottom = 18.dp), verticalArrangement = Arrangement.spacedBy(14.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                XdButton(stringResource(R.string.lib_play), onPlay, kind = XdButtonKind.PRIMARY, icon = XdIcons.play, enabled = !preparing,
                    modifier = Modifier.weight(1f))
                XdButton(stringResource(R.string.xd_lib_sheet), onOpen)
                XdIconButton(if (data.favorite(game)) XdIcons.starFilled else XdIcons.star, stringResource(R.string.lib_favorites), onFavorite,
                    on = data.favorite(game))
            }
            val played = data.played(game)
            XdKv(listOf(
                stringResource(R.string.xd_lib_play_time) to (playTime(played) ?: "—"),
                stringResource(R.string.xd_lib_last_session) to (lastSession ?: "—"),
                stringResource(R.string.lib_patches) to (patches ?: "—"),
                stringResource(R.string.xd_lib_signs_in) to (signsInAs ?: "—"),
            ))
            if (quickSettings != null) Column {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(stringResource(R.string.xd_lib_quick_game).uppercase(), style = XdText.cardHead.copy(fontSize = 11.sp), color = c.fg3,
                        modifier = Modifier.weight(1f))
                    XdLink(stringResource(R.string.xd_lib_all_settings), onAllSettings, style = XdText.labelSm.copy(fontSize = 12.sp))
                }
                quickSettings()
            }
        }
    }
}

/** U02: the sort order as shown (the enum's own label stays the stable English name). */
@Composable
fun sortText(sort: LibrarySort): String = when (sort) {
    LibrarySort.NAME_ASC -> stringResource(R.string.lib_sort_name_asc)
    LibrarySort.NAME_DESC -> stringResource(R.string.lib_sort_name_desc)
    LibrarySort.FORMAT -> stringResource(R.string.lib_sort_format)
    LibrarySort.RECENT -> stringResource(R.string.lib_sort_recent)
    LibrarySort.MOST_PLAYED -> stringResource(R.string.xd_lib_sort_most)
    LibrarySort.ONLINE_ROOMS -> stringResource(R.string.xd_lib_sort_online)
    LibrarySort.COMPATIBILITY -> stringResource(R.string.xd_lib_sort_compat)
}
