@file:OptIn(androidx.compose.foundation.layout.ExperimentalLayoutApi::class)

package xendroid.compose.ui.patches

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import kotlinx.coroutines.launch
import xendroid.compose.R
import xendroid.compose.patches.AspectRatioPatchHelper
import xendroid.compose.patches.GamePatchesViewModel
import xendroid.compose.patches.PatchConflict
import xendroid.compose.patches.PatchFile
import xendroid.compose.patches.PatchFilter
import xendroid.compose.patches.PatchUpdate
import xendroid.compose.patches.PatchVersion
import xendroid.compose.patches.patchItemsOf
import xendroid.compose.ui.design.NoteTone
import xendroid.compose.ui.design.PadButton
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdButton
import xendroid.compose.ui.design.XdButtonKind
import xendroid.compose.ui.design.XdButtonSize
import xendroid.compose.ui.design.XdCard
import xendroid.compose.ui.design.XdChip
import xendroid.compose.ui.design.XdHint
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdNote
import xendroid.compose.ui.design.XdSheet
import xendroid.compose.ui.design.XdSingleScreen
import xendroid.compose.ui.design.XdText
import xendroid.compose.ui.design.XdTextInput
import xendroid.compose.ui.design.defaultHints

/**
 * Lists the bundled and user patches for one game, grouped by file, on the list the in-game
 * overlay also uses ([XdPatchesList]), plus the ultrawide (20:9 / 21:9) patch generator.
 */
@Composable
fun GamePatchesScreen(
    vm: GamePatchesViewModel,
    gameName: String,
    onBack: () -> Unit,
) {
    val state by vm.state.collectAsStateWithLifecycle()
    val message by vm.message.collectAsStateWithLifecycle()
    val pickFile = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) vm.importUserPatch(uri)
    }
    val pickPatch = { pickFile.launch(arrayOf("*/*")) }
    var removing by rememberSaveable { mutableStateOf<String?>(null) }
    var aspectDialogOpen by rememberSaveable { mutableStateOf(false) }
    var query by rememberSaveable { mutableStateOf("") }
    var filter by rememberSaveable { mutableStateOf(PatchFilter.ALL) }
    val focus = rememberPatchListFocus()
    val scope = rememberCoroutineScope()

    val loaded = state as? GamePatchesViewModel.UiState.Loaded
    val files = loaded?.files.orEmpty()

    message?.let { text ->
        XdSheet(
            onDismiss = vm::clearMessage,
            title = null,
            actions = { XdButton(stringResource(R.string.common_ok), vm::clearMessage, kind = XdButtonKind.PRIMARY, size = XdButtonSize.LG) },
        ) { Text(text, style = XdText.body, color = Xd.colors.fg) }
    }
    files.firstOrNull { it.fileName == removing }?.let { file ->
        XdSheet(
            onDismiss = { removing = null },
            title = stringResource(R.string.pt_remove_title, file.variantLabel),
            actions = {
                XdButton(stringResource(R.string.common_cancel), { removing = null }, kind = XdButtonKind.GHOST, size = XdButtonSize.LG)
                XdButton(stringResource(R.string.common_remove), { removing = null; vm.removeUserPatch(file) },
                    kind = XdButtonKind.DANGER, size = XdButtonSize.LG)
            },
        ) { Text(stringResource(R.string.pt_remove_note), style = XdText.body, color = Xd.colors.fg2) }
    }
    if (aspectDialogOpen) {
        AspectRatioHelperSheet(
            hasTemplate = loaded?.hasAspectTemplate == true,
            onDismiss = { aspectDialogOpen = false },
            onGenerate = { ratio, label, customAddress ->
                aspectDialogOpen = false
                vm.createUltrawidePatch(gameName, ratio, label, customAddress)
            },
        )
    }

    XdSingleScreen(
        title = if (gameName.isNotBlank()) stringResource(R.string.pt_title_game, gameName) else stringResource(R.string.pt_title),
        onBack = onBack,
        headIcon = XdIcons.patch,
        scroll = false,
        actions = {
            XdButton(stringResource(R.string.pt_aspect_btn), { aspectDialogOpen = true }, Modifier.heightIn(min = 48.dp), size = XdButtonSize.LG)
        },
        hints = defaultHints(sections = false) + listOf(
            XdHint("X", stringResource(R.string.patches_hint_search)) { scope.launch { focus.toSearch() } },
            XdHint("Y", stringResource(R.string.patches_add), pickPatch),
        ),
        onPad = { button ->
            when (button) {
                PadButton.X -> { scope.launch { focus.toSearch() }; true }
                PadButton.Y -> { pickPatch(); true }
                else -> false
            }
        },
    ) {
        when (val s = state) {
            GamePatchesViewModel.UiState.Loading ->
                Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) { CircularProgressIndicator(color = Xd.colors.acc) }
            is GamePatchesViewModel.UiState.Error -> XdNote(s.message, tone = NoteTone.ERROR)
            // An empty catalog is the same list with nothing in it, so adding a file works there too.
            else -> {
                val labels = remember(files) { files.associate { it.fileName to it.variantLabel } }
                XdPatchesList(
                    items = remember(files) { patchItemsOf(files) },
                    filter = filter,
                    query = query,
                    onToggle = { item ->
                        files.firstOrNull { it.fileName == item.fileName }?.let { file ->
                            file.entries.firstOrNull { "${file.fileName}#${it.index}" == item.id }
                                ?.let { vm.toggle(file, it, !item.enabled) }
                        }
                    },
                    onImport = pickPatch,
                    onFilter = { filter = it },
                    onQuery = { query = it },
                    focus = focus,
                    // Outside a game nothing is live: the chip and the row marks would say the same on every row.
                    filters = PatchFilter.entries - PatchFilter.LIVE,
                    showScope = false,
                    labelOf = { labels[it.fileName] ?: it.fileName },
                    group = { fileName ->
                        files.firstOrNull { it.fileName == fileName }?.let { file ->
                            FileHeader(
                                file = file,
                                named = files.size > 1,
                                version = loaded?.versions?.get(fileName),
                                onRemove = { removing = fileName },
                                onUpdate = { vm.update(file, it) },
                            )
                        }
                    },
                    header = {
                        ListNotes(
                            versionKnown = loaded?.versionKnown ?: true,
                            conflicts = loaded?.conflicts.orEmpty(),
                            onAspect = if (files.isEmpty()) ({ aspectDialogOpen = true }) else null,
                        )
                    },
                    emptyText = if (files.isEmpty()) stringResource(R.string.pt_empty) else null,
                )
            }
        }
    }
}

/** What holds for the whole list: when patches apply, whose version they are, which ones clash. */
@Composable
private fun ListNotes(versionKnown: Boolean, conflicts: List<PatchConflict>, onAspect: (() -> Unit)?) {
    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
        XdNote(stringResource(R.string.pt_note))
        if (!versionKnown) XdNote(stringResource(R.string.pt_version_unknown))
        if (conflicts.isNotEmpty()) {
            val lines = conflicts.map { stringResource(R.string.pt_conflict_line, it.first, it.second, "0x%08X".format(it.address)) }
            XdNote(stringResource(R.string.pt_conflicts) + "\n" + lines.joinToString("\n"), tone = NoteTone.WARN)
        }
        if (onAspect != null) XdButton(stringResource(R.string.pt_aspect_title), onAspect, Modifier.heightIn(min = 48.dp), size = XdButtonSize.LG)
    }
}

/** Heads one file's rows: its name (when it matters), its version and news from the catalog. */
@Composable
private fun FileHeader(
    file: PatchFile,
    named: Boolean,
    version: PatchVersion.Match?,
    onRemove: () -> Unit,
    onUpdate: (GamePatchesViewModel.UpdateAction) -> Unit,
) {
    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
        if (named || file.mine) {
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Text(
                    if (file.mine) stringResource(R.string.pt_added_by_you, file.variantLabel) else file.variantLabel,
                    style = XdText.label, color = Xd.colors.fg2, modifier = Modifier.weight(1f),
                )
                if (file.mine) {
                    XdButton(stringResource(R.string.common_remove), onRemove, Modifier.heightIn(min = 48.dp),
                        kind = XdButtonKind.GHOST, size = XdButtonSize.LG, icon = XdIcons.trash)
                }
            }
        }
        when (version) {
            PatchVersion.Match.YOURS -> XdNote(stringResource(R.string.pt_version_yours), tone = NoteTone.OK)
            PatchVersion.Match.OTHER -> XdNote(stringResource(R.string.pt_version_other), tone = NoteTone.ERROR)
            else -> {}
        }
        file.update?.let { CatalogUpdateCard(it, onUpdate) }
    }
}

@Composable
private fun AspectRatioHelperSheet(
    hasTemplate: Boolean,
    onDismiss: () -> Unit,
    onGenerate: (Float, String, String?) -> Unit,
) {
    val context = LocalContext.current
    val c = Xd.colors
    val controller = Xd.controller
    val metrics = context.resources.displayMetrics
    val screenW = maxOf(metrics.widthPixels, metrics.heightPixels).coerceAtLeast(1)
    val screenH = minOf(metrics.widthPixels, metrics.heightPixels).coerceAtLeast(1)
    val nativeRatio = (screenW.toFloat() / screenH.toFloat()).coerceIn(1.33f, 3.5f)
    var selectedPreset by remember { mutableStateOf<AspectRatioPatchHelper.Preset?>(AspectRatioPatchHelper.Preset.RATIO_20_9) }
    var customAddr by rememberSaveable { mutableStateOf("") }

    val activeRatio = selectedPreset?.ratio ?: nativeRatio
    val activeLabel = selectedPreset?.label ?: "${screenW}x${screenH}"
    val activeHex = remember(activeRatio) { runCatching { AspectRatioPatchHelper.floatToBe32Hex(activeRatio) }.getOrDefault("0x400E38E4") }
    val canCreate = hasTemplate || customAddr.trim().isNotEmpty()

    XdSheet(
        onDismiss = onDismiss,
        title = stringResource(R.string.pt_aspect_title),
        actions = {
            XdButton(stringResource(R.string.common_cancel), onDismiss, kind = XdButtonKind.GHOST, size = XdButtonSize.LG)
            XdButton(
                stringResource(R.string.pt_aspect_create),
                { onGenerate(activeRatio, activeLabel, customAddr.trim().ifEmpty { null }) },
                kind = XdButtonKind.PRIMARY, size = XdButtonSize.LG, enabled = canCreate,
            )
        },
    ) {
        Text(stringResource(R.string.pt_aspect_desc), style = XdText.note, color = c.fg2)
        FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            for (preset in AspectRatioPatchHelper.Preset.entries) {
                XdChip(preset.label, selectedPreset == preset, { selectedPreset = preset }, Modifier.heightIn(min = 48.dp))
            }
            XdChip(stringResource(R.string.pt_aspect_screen), selectedPreset == null, { selectedPreset = null }, Modifier.heightIn(min = 48.dp))
        }
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Text("$activeLabel · ${"%.4f".format(activeRatio)} · $activeHex", style = XdText.body, color = c.fg, modifier = Modifier.weight(1f))
            XdButton(stringResource(R.string.xd_copy), {
                (context.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager)
                    ?.setPrimaryClip(ClipData.newPlainText("be32", activeHex))
            }, Modifier.heightIn(min = 48.dp), size = XdButtonSize.LG, icon = XdIcons.copy)
        }
        if (!hasTemplate) {
            Text(stringResource(R.string.pt_aspect_addr_label), style = XdText.note, color = c.fg3)
            XdTextInput(
                value = customAddr,
                onValueChange = { customAddr = it.take(18) },
                placeholder = "0x82012340",
                width = 240.dp,
                keyboardOnFocus = !controller,
            )
        }
    }
}

/** L10: news about this file's bundled catalog: applied by itself (undo) or waiting (preview). */
@Composable
private fun CatalogUpdateCard(update: PatchUpdate, onAction: (GamePatchesViewModel.UpdateAction) -> Unit) {
    val gone = update.dropped.takeIf { it.isNotEmpty() }?.let { " " + stringResource(R.string.pt_dropped, it.joinToString(", ")) } ?: ""
    XdCard {
        Text(
            if (update.pending) {
                stringResource(R.string.pt_update_pending, update.keptOn.size) + gone
            } else {
                stringResource(R.string.pt_updated, update.keptOn.size) + gone
            },
            style = XdText.note, color = Xd.colors.fg2,
        )
        FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            val action: @Composable (Int, GamePatchesViewModel.UpdateAction) -> Unit = { label, what ->
                XdButton(stringResource(label), { onAction(what) }, Modifier.heightIn(min = 48.dp), size = XdButtonSize.LG)
            }
            if (update.pending) {
                action(R.string.pt_keep_mine, GamePatchesViewModel.UpdateAction.KEEP_MINE)
                action(R.string.pt_update, GamePatchesViewModel.UpdateAction.APPLY)
            } else {
                if (update.canUndo) action(R.string.pt_undo, GamePatchesViewModel.UpdateAction.UNDO)
                action(R.string.common_ok, GamePatchesViewModel.UpdateAction.DISMISS)
            }
        }
    }
}
