package xendroid.compose.ui.messagebox

import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.relocation.BringIntoViewRequester
import androidx.compose.foundation.relocation.bringIntoViewRequester
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import xendroid.compose.R
import xendroid.compose.core.SigninPrompt
import xendroid.compose.ui.design.LocalSwapConfirm
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdHint
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdText
import xendroid.compose.ui.design.verticalScrollFade
import xendroid.compose.ui.panel.GuestPanelFrame
import xendroid.compose.ui.panel.GuestPanelOption
import xendroid.compose.ui.panel.GuestPanelOptions

/**
 * #281: the game asked for a sign-in (XamShowSigninUI) and a controller has no profile: who plays with it. The
 * same frame as the game's own message boxes, as the prompt comes as one; [prompt] says what each button is.
 * [selected] is driven by the host activity because the D-pad arrives as hat axes that never reach a composable.
 */
@OptIn(ExperimentalFoundationApi::class)
@Composable
fun SigninPromptPanel(
    requestId: Long,
    prompt: SigninPrompt,
    selected: Int,
    onChoose: (Int) -> Unit,
    modifier: Modifier = Modifier,
    gameName: String? = null,
    art: Any? = null,
) {
    val c = Xd.colors
    val swap = LocalSwapConfirm.current
    GuestPanelFrame(requestId, stringResource(R.string.xd_gp_waiting), modifier, gameName, art,
        hints = listOf(
            XdHint(if (swap) "B" else "A", stringResource(R.string.xd_gp_choose)),
            XdHint(if (swap) "A" else "B", stringResource(R.string.common_cancel)),
        )) { compact ->
        Column {
            Text(stringResource(R.string.signin_title, prompt.user + 1), style = XdText.sheetTitle, color = c.fg)
            Text(stringResource(R.string.signin_text), style = XdText.body, color = c.fg2,
                modifier = Modifier.padding(top = if (compact) 4.dp else 8.dp))
        }
        val listScroll = rememberScrollState()
        GuestPanelOptions(Modifier.weight(1f, fill = false).verticalScrollFade(listScroll).verticalScroll(listScroll)) {
            for (i in 0 until prompt.cancel) {
                val option = prompt.options[i]
                val create = option.kind == SigninPrompt.Kind.NEW_PROFILE
                // The host moves the selection with the D-pad: keep it in view.
                val view = remember { BringIntoViewRequester() }
                LaunchedEffect(selected) { if (i == selected) runCatching { view.bringIntoView() } }
                GuestPanelOption(label = if (create) stringResource(R.string.signin_new_profile) else option.gamertag,
                    selected = i == selected, onClick = { onChoose(i) }, modifier = Modifier.bringIntoViewRequester(view),
                    icon = if (create) XdIcons.plus else XdIcons.user,
                    subtitle = option.heldBy?.let { stringResource(R.string.signin_held, it + 1) })
            }
        }
        // Pinned, so a long list cannot hide Cancel.
        GuestPanelOptions {
            GuestPanelOption(label = stringResource(R.string.common_cancel), selected = selected == prompt.cancel,
                onClick = { onChoose(prompt.cancel) }, icon = XdIcons.x, subtle = true)
        }
    }
}
