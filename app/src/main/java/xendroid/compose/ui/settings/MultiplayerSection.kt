package xendroid.compose.ui.settings

import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import xendroid.compose.R
import xendroid.compose.settings.ConfigValueShape
import xendroid.compose.settings.Setting
import xendroid.compose.settings.SettingsSchema
import xendroid.compose.ui.design.LocalXdNavigator
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdArea
import xendroid.compose.ui.design.XdButton
import xendroid.compose.ui.design.XdButtonKind
import xendroid.compose.ui.design.XdButtonSize
import xendroid.compose.ui.design.XdCard
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdText

/** The multiplayer mode in effect and the way to the hub, where it is edited. */
@Composable
fun MultiplayerSection(editing: SettingsEditing) {
    val nav = LocalXdNavigator.current

    val liveModeSetting = SettingsSchema.byKey["Live|network_mode"] as? Setting.ListChoice
    val enabledSetting = SettingsSchema.byKey["Network|systemlink"] as? Setting.Bool ?: return
    val modeSetting = SettingsSchema.byKey["Network|systemlink_mode"] as? Setting.ListChoice

    val liveModeRaw = liveModeSetting?.let { editing.raw(it).trim().trim('"') } ?: "0"
    val liveOn = liveModeRaw == "2"
    val enabled = ConfigValueShape.parseBool(editing.raw(enabledSetting), enabledSetting.default)
    val slModeRaw = modeSetting?.let { editing.raw(it).trim().trim('"').ifBlank { "auto" } } ?: "auto"

    val activeModeLabel = when {
        liveOn -> stringResource(R.string.mp_tab_live)
        enabled && slModeRaw == "relay" -> "System Link · Relay"
        enabled && slModeRaw == "lan" -> "System Link · LAN"
        enabled -> stringResource(R.string.mp_tab_p2p)
        else -> stringResource(R.string.st_o_offline)
    }

    XdCard(title = stringResource(R.string.mp_settings_open_hub), icon = XdIcons.wifi) {
        Text(stringResource(R.string.mp_settings_summary, activeModeLabel), style = XdText.labelSm, color = Xd.colors.fg)
        Text(stringResource(R.string.mp_settings_open_hub_sub), style = XdText.small, color = Xd.colors.fg2)
        XdButton(
            text = stringResource(R.string.mp_settings_open_hub),
            icon = XdIcons.wifi,
            kind = XdButtonKind.PRIMARY,
            size = XdButtonSize.SM,
            onClick = { nav.area(XdArea.MULTIPLAYER) },
        )
    }
}
