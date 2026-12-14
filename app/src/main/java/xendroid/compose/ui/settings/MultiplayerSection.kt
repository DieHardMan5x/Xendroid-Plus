package xendroid.compose.ui.settings

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.launch
import xendroid.compose.R
import xendroid.compose.core.RelayProbe
import xendroid.compose.core.SystemLink
import xendroid.compose.settings.ConfigValueShape
import xendroid.compose.settings.Setting
import xendroid.compose.settings.SettingsSchema
import xendroid.compose.ui.design.LocalXdNavigator
import xendroid.compose.ui.design.LocalXdToast
import xendroid.compose.ui.design.NoteTone
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdArea
import xendroid.compose.ui.design.XdButton
import xendroid.compose.ui.design.XdButtonKind
import xendroid.compose.ui.design.XdButtonSize
import xendroid.compose.ui.design.XdCard
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdListRow
import xendroid.compose.ui.design.XdNote
import xendroid.compose.ui.design.XdSegmented
import xendroid.compose.ui.design.XdSwitch
import xendroid.compose.ui.design.XdText
import xendroid.compose.ui.design.XdTextInput

private enum class MultiplayerMode { RELAY, LAN }

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun MultiplayerSection(editing: SettingsEditing) {
    val context = LocalContext.current
    val toast = LocalXdToast.current
    val nav = LocalXdNavigator.current
    val scope = rememberCoroutineScope()

    val enabledSetting = SettingsSchema.byKey["Network|systemlink"] as? Setting.Bool ?: return
    val peersSetting = SettingsSchema.byKey["Network|systemlink_peers"] as? Setting.Text ?: return
    val relaySetting = SettingsSchema.byKey["Network|systemlink_relay"] as? Setting.Text ?: return
    val roomSetting = SettingsSchema.byKey["Network|systemlink_room"] as? Setting.Text ?: return

    val enabled = ConfigValueShape.parseBool(editing.raw(enabledSetting), enabledSetting.default)
    val relayRaw = editing.raw(relaySetting)
    val roomRaw = editing.raw(roomSetting)
    val peersRaw = editing.raw(peersSetting)

    var mode by rememberSaveable {
        mutableStateOf(
            if (relayRaw.isNotBlank() || roomRaw.isNotBlank() || peersRaw.isBlank()) {
                MultiplayerMode.RELAY
            } else {
                MultiplayerMode.LAN
            },
        )
    }
    var relayInput by remember(relayRaw) { mutableStateOf(relayRaw) }
    var roomInput by remember(roomRaw) { mutableStateOf(roomRaw) }
    var peersInput by remember(peersRaw) { mutableStateOf(peersRaw) }
    var pinging by remember { mutableStateOf(false) }
    var pingStatus by remember { mutableStateOf<Pair<NoteTone, String>?>(null) }

    Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(12.dp)) {
        XdCard(title = stringResource(R.string.mp_settings_open_hub), icon = XdIcons.wifi) {
            Text(stringResource(R.string.mp_settings_open_hub_sub), style = XdText.small, color = Xd.colors.fg2)
            XdButton(
                text = stringResource(R.string.mp_settings_open_hub),
                icon = XdIcons.wifi,
                kind = XdButtonKind.PRIMARY,
                size = XdButtonSize.SM,
                onClick = { nav.area(XdArea.MULTIPLAYER) },
            )
        }

        XdCard(title = stringResource(R.string.mp_title), icon = XdIcons.wifi) {
            Text(stringResource(R.string.mp_subtitle), style = XdText.small, color = Xd.colors.fg2)
            XdListRow(
                title = stringResource(R.string.mp_enable_title),
                subtitle = stringResource(R.string.mp_enable_desc),
                divider = false,
                actions = {
                    XdSwitch(
                        checked = enabled,
                        onCheckedChange = { editing.set(enabledSetting, ConfigValueShape.bool(it)) },
                    )
                },
            )
            XdSegmented(
                options = listOf(
                    MultiplayerMode.RELAY to stringResource(R.string.mp_mode_relay),
                    MultiplayerMode.LAN to stringResource(R.string.mp_mode_lan),
                ),
                selected = mode,
                onSelect = { selected ->
                    mode = selected
                    if (selected == MultiplayerMode.LAN) {
                        pingStatus = null
                    }
                },
                accent = true,
            )
        }

        if (mode == MultiplayerMode.RELAY) {
            XdCard(title = stringResource(R.string.mp_relay_card), icon = XdIcons.link) {
                Text(stringResource(R.string.mp_relay_server_label), style = XdText.small, color = Xd.colors.fg2)
                XdTextInput(
                    value = relayInput,
                    onValueChange = { value ->
                        relayInput = value
                        editing.set(relaySetting, value.trim())
                    },
                    placeholder = stringResource(R.string.mp_relay_server_hint),
                    modifier = Modifier.fillMaxWidth(),
                    width = 480.dp,
                )
                FlowRow(
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    XdButton(
                        text = stringResource(if (pinging) R.string.mp_testing_ping else R.string.mp_test_ping),
                        icon = XdIcons.bolt,
                        size = XdButtonSize.SM,
                        enabled = !pinging,
                        onClick = {
                            val parsed = SystemLink.parseRelayHostPort(relayInput)
                            if (parsed == null) {
                                pingStatus = NoteTone.WARN to context.getString(R.string.mp_ping_invalid)
                                return@XdButton
                            }
                            pinging = true
                            pingStatus = null
                            scope.launch {
                                val res = RelayProbe.probe(parsed.first, parsed.second)
                                pinging = false
                                pingStatus = when (res) {
                                    is RelayProbe.ProbeResult.Ok ->
                                        NoteTone.INFO to context.getString(R.string.mp_ping_ok, res.rttMs)
                                    is RelayProbe.ProbeResult.Error ->
                                        NoteTone.WARN to context.getString(R.string.mp_ping_err, res.message)
                                }
                            }
                        },
                    )
                }
                pingStatus?.let { (tone, msg) ->
                    XdNote(msg, tone = tone)
                }
            }

            XdCard(title = stringResource(R.string.mp_room_card), icon = XdIcons.share) {
                Text(stringResource(R.string.mp_room_label), style = XdText.small, color = Xd.colors.fg2)
                XdTextInput(
                    value = roomInput,
                    onValueChange = { value ->
                        val norm = SystemLink.normalizeRoomCode(value)
                        roomInput = norm
                        editing.set(roomSetting, norm)
                    },
                    placeholder = stringResource(R.string.mp_room_hint),
                    modifier = Modifier.fillMaxWidth(),
                    width = 280.dp,
                )
                FlowRow(
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    XdButton(
                        text = stringResource(R.string.mp_create_room),
                        icon = XdIcons.plus,
                        kind = XdButtonKind.PRIMARY,
                        size = XdButtonSize.SM,
                        onClick = {
                            val code = SystemLink.generateRoomCode()
                            roomInput = code
                            editing.set(roomSetting, code)
                            editing.set(enabledSetting, ConfigValueShape.bool(true))
                            toast.show(context.getString(R.string.mp_room_created, code))
                        },
                    )
                    XdButton(
                        text = stringResource(R.string.mp_join_room),
                        icon = XdIcons.check,
                        kind = XdButtonKind.SECONDARY,
                        size = XdButtonSize.SM,
                        onClick = {
                            val norm = SystemLink.normalizeRoomCode(roomInput)
                            if (norm.isEmpty()) {
                                toast.show(context.getString(R.string.mp_room_missing))
                                return@XdButton
                            }
                            roomInput = norm
                            editing.set(roomSetting, norm)
                            editing.set(enabledSetting, ConfigValueShape.bool(true))
                            toast.show(context.getString(R.string.mp_room_joined, norm))
                        },
                    )
                    XdButton(
                        text = stringResource(R.string.mp_copy_invite),
                        icon = XdIcons.copy,
                        kind = XdButtonKind.GHOST,
                        size = XdButtonSize.SM,
                        enabled = roomInput.isNotBlank(),
                        onClick = {
                            val invite = SystemLink.formatInvite(relayInput, roomInput)
                            val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
                            cm?.setPrimaryClip(ClipData.newPlainText("System Link Invite", invite))
                            toast.show(context.getString(R.string.mp_invite_copied))
                        },
                    )
                }
                XdNote(stringResource(R.string.mp_relay_note), tone = NoteTone.INFO)
            }
        } else {
            XdCard(title = stringResource(R.string.mp_lan_card), icon = XdIcons.wifi) {
                Text(stringResource(R.string.mp_lan_peers_label), style = XdText.small, color = Xd.colors.fg2)
                XdTextInput(
                    value = peersInput,
                    onValueChange = { value ->
                        peersInput = value
                        editing.set(peersSetting, value.trim())
                    },
                    placeholder = stringResource(R.string.mp_lan_peers_hint),
                    modifier = Modifier.fillMaxWidth(),
                    width = 480.dp,
                )
                XdNote(stringResource(R.string.mp_lan_note), tone = NoteTone.INFO)
            }
        }
    }
}
