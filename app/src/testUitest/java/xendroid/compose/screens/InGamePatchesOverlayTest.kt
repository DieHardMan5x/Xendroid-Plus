package xendroid.compose.screens

import android.view.KeyEvent as NativeKeyEvent
import android.view.View
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.test.assertIsFocused
import androidx.compose.ui.test.assertIsOff
import androidx.compose.ui.test.getUnclippedBoundsInRoot
import androidx.compose.ui.test.hasScrollToNodeAction
import androidx.compose.ui.test.hasSetTextAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.isFocused
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performKeyPress
import androidx.compose.ui.test.performScrollToNode
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.unit.dp
import androidx.core.graphics.Insets
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.R
import xendroid.compose.patches.LivePatchCatalog
import xendroid.compose.patches.LivePatchItem
import xendroid.compose.patches.PatchApplyScope
import xendroid.compose.patches.PatchesOff
import xendroid.compose.patches.PatchesOverlayState
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.ingame.InGamePatchesOverlay

/** Patches and cheats over a running game, in pt-BR: block, conflict, search, restart and the pad. */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.LAND)
class InGamePatchesOverlayTest {
    @get:Rule val compose = createComposeRule()

    private val done = mutableListOf<String>()
    private var state by mutableStateOf(PatchesOverlayState())
    private lateinit var view: View
    private var clear = 0

    @After fun standardLook() { XdSkin.x360 = false }

    private fun text(id: Int, vararg args: Any) = Fixture.context.getString(id, *args)

    private fun item(
        name: String, enabled: Boolean = false, applied: Boolean = enabled, blocked: String? = null,
        conflict: String? = null, scope: PatchApplyScope = PatchApplyScope.LIVE_MEMORY,
    ) = LivePatchItem(name, "f", name, null, null, "fix", enabled, applied, scope, blocked, conflict, false)

    private fun show(
        vararg items: LivePatchItem, mp: String? = null, x360: Boolean = false, guide: Boolean = false,
        mode: InputMode = InputMode.TOUCH, touchMode: Boolean = false,
    ) {
        XdSkin.x360 = x360
        state = PatchesOverlayState(gameName = "Halo 3").loaded(LivePatchCatalog("4D5307E6", mp, false, items.toList()))
        compose.app(mode, keys = mode == InputMode.CONTROLLER && !touchMode, touchMode = touchMode || mode == InputMode.TOUCH) {
            view = LocalView.current
            clear = WindowInsets.safeDrawing.getLeft(LocalDensity.current, LocalLayoutDirection.current)
            InGamePatchesOverlay(
                state,
                onToggle = { id -> done += "toggle $id"; state.requestToggle(id)?.let { state = state.started(it) } },
                onImport = { done += "import" },
                onDisableAll = { done += "disable" },
                onRestart = { done += "restart" },
                onClose = { done += "close" },
                guide = guide,
            )
        }
        compose.waitForIdle()
    }

    /** The list is lazy: a row below the fold is composed only once scrolled to. */
    private fun reveal(label: String) {
        compose.onNode(hasScrollToNodeAction()).performScrollToNode(hasText(label))
        compose.waitForIdle()
    }

    private fun tap(label: String) { compose.onNodeWithText(label).performClick(); compose.waitForIdle() }

    private fun press(code: Int) {
        for (action in listOf(NativeKeyEvent.ACTION_DOWN, NativeKeyEvent.ACTION_UP)) {
            compose.onNode(isFocused()).performKeyPress(KeyEvent(NativeKeyEvent(action, code)))
        }
        compose.waitForIdle()
    }

    private fun liveBlock(x360: Boolean, guide: Boolean) {
        show(item("Munição", blocked = "BLOCKED_LIVE"), mp = "BLOCKED_LIVE", x360 = x360, guide = guide)
        reveal(text(R.string.patches_disable_all))
        compose.onNodeWithText(text(R.string.patches_mp_live)).assertExists()
        tap(text(R.string.patches_disable_all))
        assertEquals(listOf("disable"), done)
        reveal("Munição")
        compose.onNodeWithText(text(R.string.patches_blocked_live)).assertExists()
        compose.onNodeWithText("Munição").assertIsOff()
    }

    /** A phone on its side with the camera at the left: the side bar goes under it, its rows and its foot do not. */
    @Test fun theSideBarsRowsAndFootKeepClearOfTheCutout() {
        show(item("Munição"), x360 = true, mode = InputMode.CONTROLLER)
        fun left(label: String) = compose.onNodeWithText(label, ignoreCase = true, useUnmergedTree = true).getUnclippedBoundsInRoot().left
        val words = listOf("Munição", text(R.string.patches_title_ingame), text(R.string.patches_hint_toggle))
        val before = words.map(::left)
        val cutout = with(compose.density) { 60.dp.roundToPx() }
        compose.runOnUiThread {
            // Straight to Compose's own view: the window's frame would keep the inset to itself.
            ViewCompat.dispatchApplyWindowInsets(view,
                WindowInsetsCompat.Builder().setInsets(WindowInsetsCompat.Type.displayCutout(), Insets.of(cutout, 0, 0, 0)).build())
        }
        compose.waitForIdle()
        assertEquals("the cutout reached the screen", cutout, clear)
        words.forEachIndexed { i, word -> assertEquals(word, (before[i] + 60.dp).value, left(word).value, 1f) }
    }

    @Test fun xboxLiveBlockInTheStandardLook() = liveBlock(x360 = false, guide = false)

    @Test fun xboxLiveBlockOnTheSideBar() = liveBlock(x360 = true, guide = false)

    @Test fun xboxLiveBlockOnTheGuide() = liveBlock(x360 = true, guide = true)

    @Test fun aConflictNamesTheOtherPatch() {
        show(item("60 FPS (alt)", conflict = "60 FPS"))
        reveal("60 FPS (alt)")
        compose.onNodeWithText(text(R.string.patches_conflict_with, "60 FPS")).assertExists()
    }

    @Test fun aSearchWithNoMatchSaysSo() {
        show(item("Munição"))
        compose.onNode(hasSetTextAction()).performTextInput("zzz")
        compose.waitForIdle()
        compose.onNodeWithText(text(R.string.pt_search_empty)).assertExists()
        assertTrue(compose.onAllNodesWithText("Munição").fetchSemanticsNodes().isEmpty())
    }

    @Test fun twoTapsOnARowStartOneChange() {
        show(item("Munição"))
        reveal("Munição")
        tap("Munição")
        tap("Munição")
        assertEquals(mapOf("Munição" to true), state.pending)
        assertEquals(2, done.size)
    }

    @Test fun theRestartIsAskedOnceMore() {
        show(item("Tela larga", enabled = true, applied = false, scope = PatchApplyScope.NEXT_BOOT))
        tap(text(R.string.patches_restart))
        compose.onNodeWithText(text(R.string.patches_restart_warning)).assertExists()
        tap(text(R.string.common_cancel))
        assertTrue(done.isEmpty())
        tap(text(R.string.patches_restart))
        tap(text(R.string.patches_restart_now))
        assertEquals(listOf("restart"), done)
    }

    @Config(qualifiers = Phone.PORT)
    @Test fun aStartWithoutPatchesSaysWhatKeptThemOut() {
        show(item("Tela larga", enabled = true, applied = false))
        val here = text(R.string.patches_started_without)
        val settings = text(R.string.patches_off_in_settings)
        compose.onNodeWithText(here).assertDoesNotExist()
        state = state.copy(withoutPatches = PatchesOff.THIS_START)
        compose.waitForIdle()
        compose.onNodeWithText(here).assertExists()
        compose.onNodeWithText(settings).assertDoesNotExist()
        state = state.copy(withoutPatches = PatchesOff.SETTINGS)
        compose.waitForIdle()
        compose.onNodeWithText(settings).assertExists()
        compose.onNodeWithText(here).assertDoesNotExist()
        // Put in the running game, there is nothing left to restart for.
        state = state.loaded(LivePatchCatalog("4D5307E6", null, false, listOf(item("Tela larga", enabled = true))))
        compose.waitForIdle()
        compose.onNodeWithText(settings).assertDoesNotExist()
        compose.onNodeWithText(text(R.string.patches_restart)).assertDoesNotExist()
    }

    @Config(qualifiers = Phone.PORT)
    @Test fun thePadWalksTheRowsTogglesAndAsksForAFile() {
        show(item("Primeiro"), item("Segundo"), mode = InputMode.CONTROLLER)
        compose.onNodeWithText("Primeiro").assertIsFocused()
        press(NativeKeyEvent.KEYCODE_DPAD_DOWN)
        compose.onNodeWithText("Segundo").assertIsFocused()
        press(NativeKeyEvent.KEYCODE_DPAD_CENTER)
        assertEquals(listOf("toggle Segundo"), done)
        // The row keeps the focus while the core works on it.
        compose.onNodeWithText("Segundo").assertIsFocused()
        press(NativeKeyEvent.KEYCODE_BUTTON_Y)
        assertEquals("import", done.last())
    }

    /** In a game the host reads the D-pad, so the window is still in touch mode when the panel comes up. */
    @Test fun thePanelTakesTheControllerOutOfTouchMode() {
        show(item("Primeiro"), mode = InputMode.CONTROLLER, touchMode = true)
        compose.onNodeWithText("Primeiro").assertIsFocused()
        press(NativeKeyEvent.KEYCODE_DPAD_CENTER)
        assertEquals(listOf("toggle Primeiro"), done)
    }

    @Test fun theRestartQuestionTakesTheControllerOutOfTouchMode() {
        show(item("Tela larga", enabled = true, applied = false, scope = PatchApplyScope.NEXT_BOOT),
            mode = InputMode.CONTROLLER, touchMode = true)
        // A finger puts the window back in touch mode.
        InstrumentationRegistry.getInstrumentation().setInTouchMode(true)
        tap(text(R.string.patches_restart))
        compose.onNodeWithText(text(R.string.common_cancel)).assertIsFocused()
    }
}
