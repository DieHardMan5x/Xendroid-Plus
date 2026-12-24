package xendroid.compose.screens

import android.view.InputDevice
import android.view.KeyEvent as NativeKeyEvent
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.semantics.getOrNull
import androidx.compose.ui.test.assertIsFocused
import androidx.compose.ui.test.isSelected
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.test.performKeyPress
import androidx.test.ext.junit.runners.AndroidJUnit4
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.AppContainer
import xendroid.compose.R
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.SampleLibrary
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.ui.compress.GameCompressViewModel
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.WithCoverColors
import xendroid.compose.ui.design.XdButton
import xendroid.compose.ui.library.GameLibraryScreen
import xendroid.compose.ui.theme.UiScale
import xendroid.compose.ui.theme.xendroidTheme

/**
 * The colours of a cover are read after the cover is on screen. Their arrival must only repaint:
 * rebuilding the screen drops the controller's focus, and the next key goes nowhere (#280). The
 * interface size is held to the same.
 */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.LAND)
class CoverColorsFocusTest {
    @get:Rule val compose = createComposeRule()

    @Test fun coloursThatArriveLateKeepTheScreenAndItsFocus() {
        var cover by mutableStateOf<Color?>(null)
        var built = 0
        compose.app(InputMode.CONTROLLER, keys = true) {
            val play = remember { FocusRequester() }
            WithCoverColors(cover, cover) {
                DisposableEffect(Unit) { built++; onDispose { } }
                XdButton("Play", {}, modifier = Modifier.focusRequester(play))
            }
            LaunchedEffect(Unit) { play.requestFocus() }
        }
        compose.onNodeWithText("Play").assertIsFocused()
        for (next in listOf(Color(0xFF1D6F86), Color(0xFFC4501C), null)) {
            compose.runOnIdle { cover = next }
            compose.waitForIdle()
            compose.onNodeWithText("Play").assertIsFocused()
        }
        assertEquals("times the screen was built", 1, built)
    }

    /** The same for the interface size, picked in Settings with the controller. */
    @Test fun aNewInterfaceSizeKeepsTheScreenAndItsFocus() {
        var scale by mutableStateOf(UiScale.DEFAULT)
        var built = 0
        compose.app(InputMode.CONTROLLER, keys = true) {
            val pick = remember { FocusRequester() }
            xendroidTheme(scale = scale) {
                DisposableEffect(Unit) { built++; onDispose { } }
                XdButton("Size", {}, modifier = Modifier.focusRequester(pick))
            }
            LaunchedEffect(Unit) { pick.requestFocus() }
        }
        for (next in listOf(UiScale.DEFAULT.larger(), UiScale.DEFAULT.largerText(), UiScale.DEFAULT)) {
            compose.runOnIdle { scale = next }
            compose.waitForIdle()
            compose.onNodeWithText("Size").assertIsFocused()
        }
        assertEquals("times the screen was built", 1, built)
    }

    /** A press and its release, then the new cover's colours, read in the background. */
    private fun press(code: Int) {
        for (action in listOf(NativeKeyEvent.ACTION_DOWN, NativeKeyEvent.ACTION_UP)) {
            compose.onRoot().performKeyPress(KeyEvent(NativeKeyEvent(0L, 0L, action, code, 0, 0, 7, 0, 0, InputDevice.SOURCE_GAMEPAD)))
        }
        compose.waitForIdle()
        Fixture.settle()
        compose.waitForIdle()
    }

    /** The game whose name is under the carousel. */
    private fun game(): String = SampleLibrary.games.map { it.name }
        .single { compose.onAllNodesWithText(it).fetchSemanticsNodes().isNotEmpty() }

    private fun tab(): String = compose.onAllNodes(isSelected()).fetchSemanticsNodes()
        .flatMap { it.config.getOrNull(SemanticsProperties.Text).orEmpty() }.joinToString { it.text }

    private fun title(id: Int) = Fixture.context.getString(id).uppercase()

    @Test fun theLibraryAnswersEveryPressOverNewCovers() {
        val container = AppContainer(Fixture.context)
        val vm = Fixture.library(container)
        val compress = container.gameCompressViewModelFactory().create(GameCompressViewModel::class.java)
        compose.app(InputMode.CONTROLLER, keys = true) {
            GameLibraryScreen(vm, {}, {}, {}, {}, {}, { _, _, _, _ -> }, { _, _ -> }, { _, _ -> }, { _, _ -> }, {}, {}, {}, compress)
        }
        Fixture.settle()
        compose.waitForIdle()

        // The D-pad: each press shows a game not seen before.
        val seen = mutableListOf(game())
        repeat(5) {
            press(NativeKeyEvent.KEYCODE_DPAD_RIGHT)
            assertFalse("right moved on from ${seen.last()} after $seen", game() in seen)
            seen += game()
        }
        press(NativeKeyEvent.KEYCODE_DPAD_LEFT)
        assertEquals("left goes back", seen[4], game())

        // LT and RT: five covers away and back.
        press(NativeKeyEvent.KEYCODE_BUTTON_R2)
        assertFalse("RT jumped from ${seen[4]}", game() in seen)
        press(NativeKeyEvent.KEYCODE_BUTTON_L2)
        assertEquals("LT jumps back", seen[4], game())

        // LB and RB: every press changes the tab.
        assertEquals(title(R.string.xd_lib_recent), tab())
        press(NativeKeyEvent.KEYCODE_BUTTON_R1)
        assertEquals(title(R.string.lib_favorites), tab())
        press(NativeKeyEvent.KEYCODE_BUTTON_R1)
        assertEquals(title(R.string.xd_lib_all), tab())
        press(NativeKeyEvent.KEYCODE_BUTTON_L1)
        assertEquals(title(R.string.lib_favorites), tab())
    }
}
