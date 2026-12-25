package xendroid.compose.ui.multiplayer

import xendroid.compose.settings.Setting
import xendroid.compose.settings.SettingsSchema
import xendroid.compose.settings.SettingsViewModel

/**
 * Turns Xbox Live on in the global config and writes it at once: networking on and the netplay
 * mode. The only writer of that pair, so the hub and the profile card cannot drift apart.
 */
fun enableXboxLive(settingsVm: SettingsViewModel) {
    (SettingsSchema.byKey["Kernel|network_enabled"] as? Setting.Bool)?.let { settingsVm.onBoolChanged(it, true) }
    (SettingsSchema.byKey["Live|network_mode"] as? Setting.ListChoice)?.let { settingsVm.onListChanged(it, "2") }
    settingsVm.flush()
}
