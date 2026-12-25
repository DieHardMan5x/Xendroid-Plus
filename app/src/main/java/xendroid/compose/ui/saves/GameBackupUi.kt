package xendroid.compose.ui.saves

import android.text.format.Formatter
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.viewmodel.compose.viewModel
import xendroid.compose.R
import xendroid.compose.saves.ExtraKind
import xendroid.compose.saves.PortableRestoreOptions
import xendroid.compose.saves.PortableSummary
import xendroid.compose.saves.PreparedPortableRestore
import xendroid.compose.saves.portableBackupName
import xendroid.compose.ui.design.LocalXdToast
import xendroid.compose.ui.design.NoteTone
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdButton
import xendroid.compose.ui.design.XdButtonKind
import xendroid.compose.ui.design.XdCard
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdNote
import xendroid.compose.ui.design.XdSheet
import xendroid.compose.ui.design.XdSheetOption
import xendroid.compose.ui.design.XdSwitch
import xendroid.compose.ui.design.XdText

private val touchHeight = Modifier.heightIn(min = 48.dp)

/** One per game and screen; it keeps a running backup across a recreation of the screen. */
@Composable
fun rememberGameBackup(titleId: String): GameBackupViewModel {
    val context = LocalContext.current.applicationContext
    return viewModel(key = "game-backup-$titleId") { GameBackupViewModel(context, titleId) }
}

/** The two pickers. They have to stay composed while the system's file screen is up. */
private class GameBackupPickers(val save: () -> Unit, val open: () -> Unit)

@Composable
private fun rememberPickers(vm: GameBackupViewModel, gameName: String): GameBackupPickers {
    val save = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("application/zip")) { uri ->
        if (uri != null) vm.export(uri)
    }
    val open = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) vm.import(uri)
    }
    return GameBackupPickers(
        save = { save.launch(portableBackupName(gameName, vm.titleId, System.currentTimeMillis())) },
        open = { open.launch(arrayOf("application/zip", "application/octet-stream")) },
    )
}

/** The card of the game sheet. */
@Composable
fun GameBackupCard(vm: GameBackupViewModel, gameName: String) {
    val pickers = rememberPickers(vm, gameName)
    XdCard(Modifier.fillMaxWidth(), title = stringResource(R.string.game_backup_title), icon = XdIcons.zip) {
        GameBackupBody(vm, pickers)
    }
    GameBackupSheets(vm)
}

/** The same actions as a sheet, for a page that has no room for the card (the Xbox 360 game page). */
@Composable
fun GameBackupDialog(vm: GameBackupViewModel, gameName: String, open: Boolean, onDismiss: () -> Unit) {
    val pickers = rememberPickers(vm, gameName)
    val state by vm.state.collectAsStateWithLifecycle()
    if (open && state == GameBackupViewModel.State.Idle) {
        XdSheet(onDismiss = onDismiss, title = stringResource(R.string.game_backup_title), subtitle = gameName) {
            GameBackupBody(vm, pickers)
        }
    }
    GameBackupSheets(vm)
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun GameBackupBody(vm: GameBackupViewModel, pickers: GameBackupPickers) {
    val summary by vm.summary.collectAsStateWithLifecycle()
    val receipt by vm.receipt.collectAsStateWithLifecycle()
    LaunchedEffect(vm) { vm.refresh() }
    Text(stringResource(R.string.game_backup_intro), style = XdText.note, color = Xd.colors.fg2)
    summary?.let { Text(summaryText(it), style = XdText.note, color = Xd.colors.fg3) }
    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        XdButton(stringResource(R.string.game_backup_make), pickers.save, touchHeight, icon = XdIcons.upload,
            enabled = summary?.empty != true)
        XdButton(stringResource(R.string.game_backup_restore), pickers.open, touchHeight, kind = XdButtonKind.GHOST,
            icon = XdIcons.download)
        if (receipt != null) XdButton(stringResource(R.string.game_backup_undo), vm::undo, touchHeight, kind = XdButtonKind.GHOST,
            icon = XdIcons.refresh)
    }
}

@Composable
private fun summaryText(summary: PortableSummary): String {
    if (summary.empty) return stringResource(R.string.game_backup_nothing)
    val parts = mutableListOf<String>()
    if (summary.profiles.isNotEmpty()) parts.add(pluralStringResource(R.plurals.game_backup_part_saves, summary.profiles.size, summary.profiles.size))
    if (summary.config) parts.add(stringResource(R.string.game_backup_part_settings))
    if (summary.patches.isNotEmpty()) parts.add(pluralStringResource(R.plurals.game_backup_part_patches, summary.patches.size, summary.patches.size))
    if (summary.touch) parts.add(stringResource(R.string.game_backup_part_touch))
    return stringResource(R.string.game_backup_has, parts.joinToString(", "))
}

@Composable
private fun GameBackupSheets(vm: GameBackupViewModel) {
    val state by vm.state.collectAsStateWithLifecycle()
    val receipt by vm.receipt.collectAsStateWithLifecycle()
    val toast = LocalXdToast.current
    val context = LocalContext.current
    when (val current = state) {
        GameBackupViewModel.State.Idle -> Unit
        is GameBackupViewModel.State.Busy -> XdSheet(onDismiss = {}, title = null, dismissible = false,
            actions = {
                if (current.cancellable) XdButton(stringResource(R.string.common_cancel), vm::cancel, touchHeight, kind = XdButtonKind.GHOST)
            }) {
            Text(stringResource(current.message), style = XdText.label, color = Xd.colors.fg)
            LinearProgressIndicator(Modifier.fillMaxWidth(), color = Xd.colors.acc, trackColor = Xd.colors.s3)
        }
        is GameBackupViewModel.State.Review -> GameBackupReview(current.backup, vm)
        GameBackupViewModel.State.Exported -> LaunchedEffect(current) {
            toast.show(context.getString(R.string.game_backup_saved)); vm.dismiss()
        }
        GameBackupViewModel.State.Undone -> LaunchedEffect(current) {
            toast.show(context.getString(R.string.game_backup_undone)); vm.dismiss()
        }
        is GameBackupViewModel.State.ExportedWithout -> XdSheet(onDismiss = vm::dismiss, title = stringResource(R.string.game_backup_saved),
            actions = { XdButton(stringResource(R.string.common_ok), vm::dismiss, touchHeight, kind = XdButtonKind.PRIMARY) }) {
            XdNote(stringResource(R.string.game_backup_skipped, current.files.joinToString()), tone = NoteTone.WARN)
        }
        GameBackupViewModel.State.Restored -> XdSheet(onDismiss = vm::dismiss, title = stringResource(R.string.game_backup_restored),
            actions = {
                // Only with something to undo: without a receipt the button would do nothing.
                if (receipt != null) XdButton(stringResource(R.string.game_backup_undo), vm::undo, touchHeight, kind = XdButtonKind.GHOST)
                XdButton(stringResource(R.string.common_ok), vm::dismiss, touchHeight, kind = XdButtonKind.PRIMARY)
            }) {
            if (receipt != null) Text(stringResource(R.string.game_backup_restored_note), style = XdText.body, color = Xd.colors.fg2)
        }
        is GameBackupViewModel.State.Failed -> XdSheet(onDismiss = vm::dismiss, title = stringResource(R.string.game_backup_failed),
            actions = { XdButton(stringResource(R.string.common_ok), vm::dismiss, touchHeight, kind = XdButtonKind.PRIMARY) }) {
            Text(stringResource(current.message), style = XdText.body, color = Xd.colors.fg2)
        }
    }
}

/** What the file holds and what it replaces, before anything is written. Each part can be left out. */
@Composable
private fun GameBackupReview(backup: PreparedPortableRestore, vm: GameBackupViewModel) {
    val context = LocalContext.current
    var saves by rememberSaveable(backup.directory.name) { mutableStateOf(true) }
    var config by rememberSaveable(backup.directory.name) { mutableStateOf(true) }
    var patches by rememberSaveable(backup.directory.name) { mutableStateOf(true) }
    var touch by rememberSaveable(backup.directory.name) { mutableStateOf(true) }
    var profiles by rememberSaveable(backup.directory.name) { mutableStateOf(false) }
    val options = PortableRestoreOptions(saves, config, patches, touch, profiles)
    val something = (saves && backup.saves != null) || backup.extras.any { options.takes(it.kind) }
    val apply = remember { FocusRequester() }
    val replaces = stringResource(R.string.game_backup_replaces)
    val added = stringResource(R.string.game_backup_new)
    XdSheet(onDismiss = vm::dismiss, title = stringResource(R.string.game_backup_review_title),
        subtitle = stringResource(R.string.game_backup_total, Formatter.formatShortFileSize(context, backup.totalBytes)),
        actions = {
            XdButton(stringResource(R.string.common_cancel), vm::dismiss, touchHeight, kind = XdButtonKind.GHOST)
            XdButton(stringResource(R.string.game_backup_apply), { vm.restore(options) }, touchHeight.focusRequester(apply),
                kind = XdButtonKind.PRIMARY, enabled = something)
        }) {
        // With a controller the most likely action has the focus as the sheet opens.
        if (Xd.colors.controller) LaunchedEffect(backup.directory.name) {
            withFrameNanos { }
            runCatching { apply.requestFocus() }
        }
        @Composable
        fun part(title: String, detail: String, checked: Boolean, onChange: (Boolean) -> Unit) {
            XdSheetOption(title, subtitle = detail) { XdSwitch(checked, onChange, contentDescription = title) }
        }
        backup.saves?.let { staged ->
            val files = staged.manifest.files.size
            val detail = listOf(
                pluralStringResource(R.plurals.game_backup_files, files, files),
                Formatter.formatShortFileSize(context, backup.saveBytes),
                if (staged.conflicts.isEmpty()) added else replaces,
            ).joinToString(" · ")
            part(stringResource(R.string.game_backup_item_saves), detail, saves) { saves = it }
        }
        for (kind in ExtraKind.entries) {
            val found = backup.extras.filter { it.kind == kind }
            if (found.isEmpty()) continue
            val name = stringResource(when (kind) {
                ExtraKind.CONFIG -> R.string.game_backup_item_settings
                ExtraKind.PATCH -> R.string.game_backup_item_patches
                ExtraKind.TOUCH -> R.string.game_backup_item_touch
            })
            val detail = listOfNotNull(
                if (kind == ExtraKind.PATCH) pluralStringResource(R.plurals.game_backup_files, found.size, found.size) else null,
                Formatter.formatShortFileSize(context, found.sumOf { it.bytes }),
                if (found.any { it.replaces }) replaces else null,
            ).joinToString(" · ")
            val checked = when (kind) {
                ExtraKind.CONFIG -> config
                ExtraKind.PATCH -> patches
                ExtraKind.TOUCH -> touch
            }
            part(name, detail, checked) {
                when (kind) {
                    ExtraKind.CONFIG -> config = it
                    ExtraKind.PATCH -> patches = it
                    ExtraKind.TOUCH -> touch = it
                }
            }
        }
        if (backup.leftOut.isNotEmpty()) {
            XdNote(stringResource(R.string.game_backup_left_out, backup.leftOut.joinToString()), tone = NoteTone.WARN)
        }
        if (saves && backup.profileConflicts) {
            XdSheetOption(stringResource(R.string.game_backup_replace_profiles)) {
                XdSwitch(profiles, { profiles = it }, contentDescription = stringResource(R.string.game_backup_replace_profiles))
            }
        }
    }
}
