package xendroid.compose.ui.ingame

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.displayCutout
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.systemBars
import androidx.compose.foundation.layout.union
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.RectangleShape
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.launch
import xendroid.compose.R
import xendroid.compose.core.LivePatchStatus
import xendroid.compose.patches.LivePatchItem
import xendroid.compose.patches.PatchFilter
import xendroid.compose.patches.PatchImportOutcome
import xendroid.compose.patches.PatchNotice
import xendroid.compose.patches.PatchReason
import xendroid.compose.patches.PatchesOff
import xendroid.compose.patches.PatchesOverlayState
import xendroid.compose.ui.design.CHints
import xendroid.compose.ui.design.LocalSwapConfirm
import xendroid.compose.ui.design.NoteTone
import xendroid.compose.ui.design.PadButton
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdButton
import xendroid.compose.ui.design.XdButtonKind
import xendroid.compose.ui.design.XdButtonSize
import xendroid.compose.ui.design.XdHint
import xendroid.compose.ui.design.XdIconButton
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdMetroPanelColors
import xendroid.compose.ui.design.XdNote
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.design.XdLayout
import xendroid.compose.ui.design.XdText
import xendroid.compose.ui.design.padButtonOf
import xendroid.compose.ui.design.part
import xendroid.compose.ui.design.rememberLeaveTouchMode
import xendroid.compose.ui.design.tapOnly
import xendroid.compose.ui.patches.PatchListFocus
import xendroid.compose.ui.patches.XdPatchesList
import xendroid.compose.ui.patches.rememberPatchListFocus
import xendroid.compose.ui.patches.toSearch
import xendroid.compose.ui.x360.GuideCorner
import xendroid.compose.ui.x360.GuideHint
import xendroid.compose.ui.x360.GuidePaper
import xendroid.compose.ui.x360.GuideSpine
import xendroid.compose.ui.x360.GuideVerticalText
import xendroid.compose.ui.x360.X360Colors
import xendroid.compose.ui.x360.X360Gamerpic
import xendroid.compose.ui.x360.X360Metrics
import xendroid.compose.ui.x360.capitalized
import xendroid.compose.ui.x360.rememberClockText
import xendroid.compose.ui.x360.x360Style
import xendroid.compose.ui.x360.x360Tap

/**
 * Patches and cheats over a running game, drawn as [SaveStatesOverlay] is: a panel in the
 * standard look; the side bar's page or the Guide's blade in the Xbox 360 Experience. In-window
 * (no platform dialog), so the game's activity keeps the focus. Compose's focus drives it: the
 * host forwards the pad's keys to it and handles B.
 *
 * It only draws [state]; [PatchesOverlayState] decides what a tap or an answer does.
 */
@Composable
fun InGamePatchesOverlay(
    state: PatchesOverlayState,
    onToggle: (String) -> Unit,
    onImport: () -> Unit,
    onDisableAll: () -> Unit,
    onRestart: () -> Unit,
    onClose: () -> Unit,
    modifier: Modifier = Modifier,
    /** The Xbox 360 Experience's Guide layout is up (the menu was opened as the Guide, not the side bar). */
    guide: Boolean = false,
    /** The player's picture for the Guide's head; null when there is none. */
    player: Any? = null,
    /** The menu's head and figures for the side bar's page; null when it is not at hand. */
    menu: InGameMenuModel? = null,
) {
    val c = Xd.colors
    val controller = Xd.controller
    val x360 = XdSkin.x360
    val blade = x360 && guide
    var query by rememberSaveable { mutableStateOf("") }
    var filter by rememberSaveable { mutableStateOf(PatchFilter.ALL) }
    var askedRestart by remember { mutableStateOf(false) }
    // Once the question was up, taking it back returns the pad's focus to the button that asked it.
    var restartSeen by remember { mutableStateOf(false) }
    val askRestart: (Boolean) -> Unit = { askedRestart = it; if (it) restartSeen = true }
    // A switch put back leaves nothing to restart for, and no question standing.
    val confirmingRestart = askedRestart && state.restartNeeded
    LaunchedEffect(state.restartNeeded) { if (!state.restartNeeded) askedRestart = false }
    BackHandler(enabled = confirmingRestart) { askedRestart = false }
    val focus = rememberPatchListFocus()
    val scope = rememberCoroutineScope()
    val search: () -> Unit = { scope.launch { focus.toSearch() } }

    BoxWithConstraints(
        modifier
            .fillMaxSize()
            .background(if (x360) Color.Black.copy(alpha = 0.55f) else c.scrim)
            .tapOnly(onClose)
            .onPreviewKeyEvent { event ->
                when (padButtonOf(event)) {
                    PadButton.X -> { search(); true }
                    PadButton.Y -> { onImport(); true }
                    else -> false
                }
            },
    ) {
        val portrait = XdLayout.phonePortrait(maxWidth.value, maxHeight.value)
        val short = maxHeight < 420.dp
        val m = remember(maxWidth, maxHeight) { X360Metrics.of(maxWidth, maxHeight) }
        val shape = RoundedCornerShape(20.dp)
        val placed = when {
            blade -> Modifier.align(Alignment.Center).windowInsetsPadding(WindowInsets.safeDrawing)
                .widthIn(max = 760.dp).fillMaxWidth(0.96f).fillMaxHeight(0.96f)
            x360 && portrait -> Modifier.align(Alignment.BottomCenter).fillMaxWidth().fillMaxHeight(0.85f)
            x360 -> Modifier.align(Alignment.CenterStart).width(minOf(maxWidth * 0.64f, 560.dp)).fillMaxHeight()
            else -> Modifier.align(Alignment.Center).windowInsetsPadding(WindowInsets.safeDrawing)
                .widthIn(max = if (portrait) 560.dp else 920.dp).fillMaxWidth(0.94f).fillMaxHeight(0.92f)
        }
        val surface = when {
            blade -> Modifier
            x360 -> Modifier.shadow(22.dp, RectangleShape, clip = false, ambientColor = Color.Black, spotColor = Color.Black)
                .background(MenuLight)
            else -> Modifier.clip(shape).background(c.solid(c.sheet)).border(1.dp, c.panelBorder, shape)
        }
        // A phone on its side has room for few rows: there the button sits by the title, not under the list.
        val restartInHead = short && !blade && state.restartNeeded && !confirmingRestart
        // The side bar's own colour runs under the display's cutout; what is written on it does not.
        val beside = if (x360 && !blade) Modifier.windowInsetsPadding(WindowInsets.safeDrawing.part(start = true)) else Modifier
        val above = if (x360 && !blade) Modifier.windowInsetsPadding(WindowInsets.systemBars.union(WindowInsets.displayCutout).part(bottom = true)) else Modifier
        Column(placed.tapOnly { }.then(surface).then(above)) {
            when {
                blade -> GuideHead(m, state, player)
                x360 -> SideBarHead(state, menu, controller, portrait, short, onClose) {
                    if (restartInHead) RestartButton(restartSeen, onAsk = askRestart, compact = true)
                }
                else -> PanelHead(state, onClose) {
                    if (restartInHead) RestartButton(restartSeen, onAsk = askRestart, compact = true)
                }
            }
            Box(Modifier.weight(1f).fillMaxWidth().then(beside)) {
                XdMetroPanelColors {
                    Row(Modifier.fillMaxSize().then(if (blade) Modifier.background(GuidePaper) else Modifier)) {
                        if (blade) Box(Modifier.width(m.px(54f)).fillMaxHeight().background(GuideSpine), contentAlignment = Alignment.TopCenter) {
                            GuideVerticalText(
                                stringResource(R.string.patches_title_ingame).capitalized(),
                                x360Style(m.px(24f).coerceAtLeast(13.dp), FontWeight.SemiBold),
                                X360Colors.ink, readsUp = false, modifier = Modifier.padding(top = m.px(14f)),
                            )
                        }
                        Column(
                            Modifier.weight(1f).fillMaxHeight().padding(horizontal = 12.dp, vertical = if (short) 6.dp else 10.dp),
                            verticalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                            NoticeLine(state)
                            PatchRows(
                                state, filter, query, focus, onToggle, onImport, onDisableAll,
                                onFilter = { filter = it }, onQuery = { query = it },
                                modifier = Modifier.weight(1f),
                            )
                            if (confirmingRestart) RestartQuestion(onCancel = { askRestart(false) }, onRestart = onRestart)
                            else if (state.restartNeeded && !restartInHead) RestartButton(restartSeen, onAsk = askRestart)
                        }
                    }
                }
            }
            Box(beside) { PanelFoot(m, blade, controller, onImport, search, onClose) }
        }
    }
}

@Composable
private fun PanelHead(state: PatchesOverlayState, onClose: () -> Unit, action: @Composable () -> Unit) {
    val c = Xd.colors
    Row(
        Modifier.fillMaxWidth().padding(start = 16.dp, end = 8.dp, top = 8.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        Icon(XdIcons.patch, null, Modifier.size(22.dp), tint = c.acc)
        Column(Modifier.weight(1f)) {
            Text(stringResource(R.string.patches_title_ingame), style = XdText.h2, color = c.fg, maxLines = 1, overflow = TextOverflow.Ellipsis)
            val game = listOfNotNull(state.gameName, state.catalog?.titleId).filter { it.isNotBlank() }.joinToString(" · ")
            if (game.isNotEmpty()) Text(game, style = XdText.small, color = c.fg3, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
        action()
        XdIconButton(XdIcons.x, stringResource(R.string.xd_close), onClose, size = 48.dp)
    }
}

/** The side bar's charcoal band and green rule ([MetroHead]), then the page's name. */
@Composable
private fun SideBarHead(
    state: PatchesOverlayState,
    menu: InGameMenuModel?,
    controller: Boolean,
    portrait: Boolean,
    short: Boolean,
    onClose: () -> Unit,
    action: @Composable () -> Unit,
) {
    XdMetroPanelColors(grey = true) {
        Column(
            Modifier.fillMaxWidth().background(MenuBand)
                .windowInsetsPadding(WindowInsets.safeDrawing.part(top = !portrait, start = true)),
        ) {
            MetroHead(menu ?: InGameMenuModel(gameName = state.gameName), controller, compactActions = false, short = short,
                onClose = onClose, onQuit = {}, onChanges = {})
        }
    }
    XdMetroPanelColors {
        val c = Xd.colors
        Box(Modifier.fillMaxWidth().height(2.dp).background(c.acc))
        Row(
            Modifier.fillMaxWidth().windowInsetsPadding(WindowInsets.safeDrawing.part(start = true)).padding(start = 14.dp, end = 14.dp, top = 6.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(
                stringResource(R.string.patches_title_ingame), style = XdText.h2, color = c.fg, maxLines = 1,
                overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f),
            )
            action()
        }
    }
}

/** The Guide's head, as the in-game Guide and the save states draw it: the game, the picture, the clock. */
@Composable
private fun GuideHead(m: X360Metrics, state: PatchesOverlayState, player: Any?) {
    Box(Modifier.fillMaxWidth().heightIn(min = m.px(64f).coerceAtLeast(40.dp)).padding(bottom = m.px(8f))) {
        Column(Modifier.align(Alignment.CenterStart).fillMaxWidth(0.4f)) {
            Text(
                state.gameName?.takeIf { it.isNotBlank() } ?: stringResource(R.string.app_name),
                style = x360Style(m.px(22f).coerceAtLeast(13.dp), FontWeight.SemiBold),
                color = Color.White, maxLines = 1, overflow = TextOverflow.Ellipsis,
            )
            state.catalog?.titleId?.takeIf { it.isNotBlank() }?.let {
                Text(it, style = x360Style(m.px(15f).coerceAtLeast(10.dp)), color = Color.White.copy(alpha = 0.78f), maxLines = 1)
            }
        }
        X360Gamerpic(player, Modifier.align(Alignment.Center).size(m.px(52f)).border(m.px(2f).coerceAtLeast(1.dp), Color.White))
        GuideCorner(m, rememberClockText(), Modifier.align(Alignment.CenterEnd))
    }
}

/** The pad's buttons along the foot; by touch, the Guide gets a way out (the other looks have one in the head). */
@Composable
private fun PanelFoot(
    m: X360Metrics,
    blade: Boolean,
    controller: Boolean,
    onImport: () -> Unit,
    onSearch: () -> Unit,
    onClose: () -> Unit,
) {
    val swap = LocalSwapConfirm.current
    val confirm = if (swap) "B" else "A"
    val back = if (swap) "A" else "B"
    val toggle = stringResource(R.string.patches_hint_toggle)
    val find = stringResource(R.string.patches_hint_search)
    val add = stringResource(R.string.patches_add)
    val backLabel = stringResource(R.string.xd_hint_back)
    if (blade && controller) {
        Row(
            Modifier.fillMaxWidth().padding(horizontal = m.px(18f), vertical = m.px(9f)),
            horizontalArrangement = Arrangement.spacedBy(m.px(22f)), verticalAlignment = Alignment.CenterVertically,
        ) {
            GuideHint(m, confirm, toggle)
            Box(Modifier.x360Tap(tap = onSearch)) { GuideHint(m, "X", find) }
            Box(Modifier.x360Tap(tap = onImport)) { GuideHint(m, "Y", add) }
            Box(Modifier.x360Tap(tap = onClose)) { GuideHint(m, back, backLabel) }
        }
    } else if (blade) {
        val close = stringResource(R.string.xd_close)
        Box(
            Modifier.heightIn(min = 48.dp).padding(horizontal = m.px(18f)).pointerInput(onClose) { detectTapGestures { onClose() } },
            contentAlignment = Alignment.CenterStart,
        ) { GuideAction(m, XdIcons.x, GuidePlainButton, close, onClose) }
    } else if (controller) {
        XdMetroPanelColors {
            CHints(
                listOf(
                    XdHint(confirm, toggle),
                    XdHint("X", find, onSearch),
                    XdHint("Y", add, onImport),
                    XdHint(back, backLabel, onClose),
                ),
                Modifier.padding(horizontal = 14.dp), scrim = false, height = 30.dp,
            )
        }
    }
}

/** What the last action did; errors stay in view however far the list is scrolled. */
@Composable
private fun NoticeLine(state: PatchesOverlayState) {
    val off = state.withoutPatches
    if (off != null && state.restartNeeded) XdNote(
        stringResource(if (off == PatchesOff.SETTINGS) R.string.patches_off_in_settings else R.string.patches_started_without),
        tone = NoteTone.WARN,
    )
    if (state.importing) XdNote(stringResource(R.string.patches_importing), tone = NoteTone.INFO)
    val notice = state.notice ?: return
    val ok = notice is PatchNotice.CheatsDisabled || notice is PatchNotice.Imported
    val text = when (notice) {
        is PatchNotice.Failed -> statusText(notice.status)
        PatchNotice.LoadFailed -> stringResource(R.string.pt_load_failed)
        is PatchNotice.CheatsDisabled -> pluralStringResource(R.plurals.patches_cheats_off, notice.count, notice.count)
        is PatchNotice.Imported -> stringResource(R.string.pt_added, notice.fileName)
        is PatchNotice.ImportFailed -> importText(notice.outcome)
    }
    XdNote(text, tone = if (ok) NoteTone.OK else NoteTone.ERROR)
}

@Composable
private fun statusText(status: LivePatchStatus): String = stringResource(
    when (status) {
        LivePatchStatus.NOT_FOUND -> R.string.patches_err_not_found
        LivePatchStatus.IO_ERROR -> R.string.patches_err_io
        LivePatchStatus.BLOCKED_LIVE -> R.string.patches_blocked_live
        LivePatchStatus.BLOCKED_P2P -> R.string.patches_blocked_p2p
        LivePatchStatus.CONFLICT -> R.string.patches_conflict
        LivePatchStatus.OK_NEXT_BOOT, LivePatchStatus.REQUIRES_RESTART -> R.string.patches_restart
        LivePatchStatus.NOT_READY -> R.string.patches_err_not_ready
        LivePatchStatus.OK_LIVE, LivePatchStatus.INVALID_INPUT -> R.string.patches_err_input
    },
)

@Composable
private fun importText(outcome: PatchImportOutcome): String = when (outcome) {
    is PatchImportOutcome.Added -> stringResource(R.string.pt_added, outcome.fileName)
    PatchImportOutcome.NotUtf8 -> stringResource(R.string.pt_not_utf8)
    is PatchImportOutcome.Rejected ->
        stringResource(R.string.pt_not_added, outcome.reason ?: stringResource(R.string.pt_unreadable))
    is PatchImportOutcome.CoreRejected -> stringResource(
        if (outcome.status == LivePatchStatus.NOT_READY) R.string.patches_err_not_ready else R.string.patches_import_refused,
    )
}

@Composable
private fun PatchRows(
    state: PatchesOverlayState,
    filter: PatchFilter,
    query: String,
    focus: PatchListFocus,
    onToggle: (String) -> Unit,
    onImport: () -> Unit,
    onDisableAll: () -> Unit,
    onFilter: (PatchFilter) -> Unit,
    onQuery: (String) -> Unit,
    modifier: Modifier,
) {
    val catalog = state.catalog
    val reasons: @Composable (LivePatchItem) -> String? = { item ->
        when (val reason = state.reasonFor(item)) {
            null -> null
            PatchReason.BlockedLive -> stringResource(R.string.patches_blocked_live)
            PatchReason.BlockedP2p -> stringResource(R.string.patches_blocked_p2p)
            is PatchReason.Conflict -> reason.other?.let { stringResource(R.string.patches_conflict_with, it) }
                ?: stringResource(R.string.patches_conflict)
            PatchReason.Desync -> stringResource(R.string.patches_desync)
        }
    }
    XdPatchesList(
        items = catalog?.items.orEmpty(),
        filter = filter,
        query = query,
        onToggle = { onToggle(it.id) },
        onImport = onImport,
        onFilter = onFilter,
        onQuery = onQuery,
        modifier = modifier,
        focus = focus,
        pending = state.pending.keys,
        reason = reasons,
        header = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                val block = catalog?.multiplayerBlock
                if (block != null) {
                    XdNote(
                        stringResource(if (block == "BLOCKED_LIVE") R.string.patches_mp_live else R.string.patches_mp_p2p),
                        tone = NoteTone.WARN,
                    )
                    XdButton(
                        stringResource(R.string.patches_disable_all), onDisableAll, Modifier.fillMaxWidth().heightIn(min = 48.dp),
                        kind = XdButtonKind.DANGER, size = XdButtonSize.LG,
                    )
                }
                if (catalog?.achievementsTainted == true) XdNote(stringResource(R.string.patches_tainted), tone = NoteTone.WARN)
            }
        },
        emptyText = when {
            catalog == null && state.loading -> stringResource(R.string.patches_loading)
            catalog == null -> stringResource(R.string.pt_load_failed)
            catalog.items.isEmpty() -> stringResource(R.string.patches_empty_ingame)
            else -> null
        },
    )
}

/** The restart closes the game, so [RestartQuestion] asks once more. [returning]: the question was up and was taken back. */
@Composable
private fun RestartButton(returning: Boolean, onAsk: (Boolean) -> Unit, compact: Boolean = false) {
    val focus = remember { FocusRequester() }
    val controller = Xd.controller
    val leaveTouchMode = rememberLeaveTouchMode()
    LaunchedEffect(Unit) {
        if (!controller || !returning) return@LaunchedEffect
        withFrameNanos { }
        leaveTouchMode()
        runCatching { focus.requestFocus() }
    }
    XdButton(
        stringResource(R.string.patches_restart), { onAsk(true) },
        (if (compact) Modifier else Modifier.fillMaxWidth()).heightIn(min = 48.dp).focusRequester(focus),
        kind = XdButtonKind.PRIMARY, size = if (compact) XdButtonSize.SM else XdButtonSize.LG, icon = XdIcons.restart,
    )
}

/** In place, over the foot of the list; the safe answer has the focus. */
@Composable
private fun RestartQuestion(onCancel: () -> Unit, onRestart: () -> Unit) {
    val cancel = remember { FocusRequester() }
    val controller = Xd.controller
    val leaveTouchMode = rememberLeaveTouchMode()
    LaunchedEffect(Unit) {
        if (!controller) return@LaunchedEffect
        withFrameNanos { }
        leaveTouchMode()
        runCatching { cancel.requestFocus() }
    }
    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
        XdNote(stringResource(R.string.patches_restart_warning), tone = NoteTone.WARN)
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            XdButton(
                stringResource(R.string.common_cancel), onCancel,
                Modifier.weight(1f).heightIn(min = 48.dp).focusRequester(cancel), size = XdButtonSize.LG,
            )
            XdButton(
                stringResource(R.string.patches_restart_now), onRestart, Modifier.weight(1f).heightIn(min = 48.dp),
                kind = XdButtonKind.DANGER, size = XdButtonSize.LG,
            )
        }
    }
}
