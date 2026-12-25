package xendroid.compose.ui.design

import androidx.compose.runtime.Composable
import androidx.compose.ui.ExperimentalComposeUiApi
import androidx.compose.ui.input.InputMode as WindowInputMode
import androidx.compose.ui.platform.LocalInputModeManager

/**
 * Takes the window out of touch mode, where no button takes the focus. The game reads the D-pad itself, so Android
 * is still in it when a panel comes up for a controller. Leaving it may put the focus on the panel's first button.
 */
@OptIn(ExperimentalComposeUiApi::class)
@Composable
fun rememberLeaveTouchMode(): () -> Unit {
    val inputMode = LocalInputModeManager.current
    return { inputMode.requestInputMode(WindowInputMode.Keyboard) }
}
