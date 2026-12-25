package xendroid.compose.shots

import android.view.View
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.ExperimentalComposeUiApi
import androidx.compose.ui.input.InputModeManager
import androidx.compose.ui.platform.LocalInputModeManager
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.test.junit4.ComposeContentTestRule
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.LocalInputMode
import xendroid.compose.ui.design.LocalXdToast
import xendroid.compose.ui.design.XdToastState
import xendroid.compose.ui.theme.xendroidTheme

/**
 * Composes [content] as the app does: theme in [mode], toasts, and waits for images to load.
 *
 * With [keys] the window is out of touch mode before [content] is there, as after a controller's first
 * press: until then nothing on it takes the focus, whatever asks for it. With [touchMode] and a controller, the
 * game took the presses itself and the window is still in it.
 */
fun ComposeContentTestRule.app(
    mode: InputMode = InputMode.TOUCH, keys: Boolean = false, touchMode: Boolean = mode == InputMode.TOUCH,
    content: @Composable () -> Unit,
) {
    // As on a phone: used by touch the screen is in touch mode, so nothing (a sheet's first field)
    // takes focus by itself; driven by a controller it is not.
    androidx.test.platform.app.InstrumentationRegistry.getInstrumentation().setInTouchMode(touchMode)
    var shown by mutableStateOf(!keys)
    lateinit var window: Pair<View, InputModeManager>
    setContent {
        window = LocalView.current to LocalInputModeManager.current
        CompositionLocalProvider(LocalInputMode provides mode, LocalXdToast provides XdToastState()) {
            xendroidTheme(mode = mode) { if (shown) content() }
        }
    }
    waitForIdle()
    if (keys) {
        runOnIdle {
            @OptIn(ExperimentalComposeUiApi::class)
            window.second.requestInputMode(androidx.compose.ui.input.InputMode.Keyboard)
            window.first.requestFocus()
            shown = true
        }
        waitForIdle()
    }
    Thread.sleep(250)
    waitForIdle()
}
