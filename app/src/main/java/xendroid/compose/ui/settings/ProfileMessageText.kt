package xendroid.compose.ui.settings

import androidx.compose.runtime.Composable
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import xendroid.compose.R
import xendroid.compose.settings.GameSettingsViewModel

/** U02: what a recommended-settings action did, in the shown language. */
@Composable
internal fun profileMessageText(message: GameSettingsViewModel.ProfileMessage): String = when (message) {
    GameSettingsViewModel.ProfileMessage.RestoreFirst -> stringResource(R.string.prof_msg_restore_first)
    is GameSettingsViewModel.ProfileMessage.Applied ->
        pluralStringResource(R.plurals.prof_msg_applied, message.count, message.name, message.count)
    is GameSettingsViewModel.ProfileMessage.Restored -> stringResource(
        if (message.changedSince) R.string.prof_msg_restored_kept else R.string.prof_msg_restored, message.name)
    GameSettingsViewModel.ProfileMessage.Stale -> stringResource(R.string.prof_msg_stale)
    is GameSettingsViewModel.ProfileMessage.Shared -> stringResource(R.string.comm_msg_shared, message.name)
    GameSettingsViewModel.ProfileMessage.Deleted -> stringResource(R.string.comm_msg_deleted)
}
