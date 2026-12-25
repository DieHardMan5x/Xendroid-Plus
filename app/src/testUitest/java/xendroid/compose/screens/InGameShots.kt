package xendroid.compose.screens

import android.view.KeyEvent
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.ui.Modifier
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.test.ext.junit.runners.AndroidJUnit4
import org.junit.After
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.gamepad.ControllerTestModel
import xendroid.compose.gamepad.GamepadController
import xendroid.compose.gamepad.GamepadEditorScreen
import xendroid.compose.gamepad.PadAxes
import xendroid.compose.gamepad.TestedDevice
import xendroid.compose.patches.LivePatchCatalog
import xendroid.compose.patches.LivePatchItem
import xendroid.compose.patches.PatchApplyScope
import xendroid.compose.patches.PatchesOverlayState
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.SampleMenu
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.shots.screen
import xendroid.compose.ui.controllertest.CircularityStore
import xendroid.compose.ui.controllertest.ControllerTestScreen
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.ingame.InGameMenu
import xendroid.compose.ui.ingame.InGameMenuState
import xendroid.compose.ui.ingame.InGamePage
import xendroid.compose.ui.ingame.InGamePatchesOverlay

/** Quick access, patches over the game, the touch editor and the pad tester, in both looks, upright and on their side. */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class)
class InGameShots {
    @get:Rule val compose = createComposeRule()

    @After fun standard() { XdSkin.x360 = false }

    private fun mode(x360: Boolean) = if (x360) InputMode.CONTROLLER else InputMode.TOUCH

    private fun take(name: String) {
        Fixture.settle()
        compose.waitForIdle()
        compose.screen("ingame/$name")
    }

    private fun menu(x360: Boolean, name: String, guide: Boolean = false) {
        XdSkin.x360 = x360
        val model = SampleMenu.model(art = null)
        val opened = InGameMenuState(developer = false, guide = guide, page = if (guide) InGamePage.SESSION else InGamePage.GRAPHICS)
            .show(pause = true).offer(model.values.keys)
        val state = if (x360 && !guide) opened.move(-1) else opened
        compose.app(mode(x360)) {
            InGameMenu(state = state, model = model, onPage = {}, onSelect = {}, onAction = {}, onAdjust = { _, _ -> },
                onChoose = { _, _ -> }, onSet = { _, _ -> }, onLogChoice = {}, onQuitChoice = {},
                modifier = Modifier.fillMaxSize(), highlightSelection = x360)
        }
        take(name)
    }

    private fun patch(
        name: String, desc: String, enabled: Boolean = false, scope: PatchApplyScope = PatchApplyScope.LIVE_MEMORY,
        blocked: String? = null, conflict: String? = null, live: Boolean = enabled,
    ) = LivePatchItem(name, "4D5307E6 - Halo 3.patch.toml", name, desc, "illusion", "fix", enabled, live, scope, blocked, conflict, false)

    private fun patches(x360: Boolean, name: String, guide: Boolean = false, blocked: Boolean = false) {
        XdSkin.x360 = x360
        val why = if (blocked) "BLOCKED_LIVE" else null
        val state = PatchesOverlayState(gameName = "Halo 3").loaded(LivePatchCatalog("4D5307E6", why, false, listOf(
            patch("60 FPS", "Unlocks the frame rate in campaign.", enabled = true),
            patch("60 FPS (alternative)", "For drivers that drop frames.", conflict = "60 FPS"),
            patch("Infinite ammo", "Weapons never run out.", blocked = why),
            patch("Ultrawide 21:9", "Wider field of view.", enabled = true, live = false, scope = PatchApplyScope.NEXT_BOOT),
        )))
        compose.app(mode(x360)) {
            InGamePatchesOverlay(state, onToggle = {}, onImport = {}, onDisableAll = {}, onRestart = {}, onClose = {},
                guide = guide, menu = SampleMenu.model(art = null))
        }
        take(name)
    }

    private fun editor(x360: Boolean, name: String) {
        XdSkin.x360 = x360
        compose.app(InputMode.TOUCH) {
            GamepadEditorScreen(GamepadController(Fixture.context), onDone = {}, titleId = "4D5307E6", gameName = "Halo 3")
        }
        take(name)
    }

    private fun tester(x360: Boolean, name: String) {
        XdSkin.x360 = x360
        val pad = TestedDevice(7, "Xbox Wireless Controller", "desc-xb", 0x045E, 0x0B13, listOf("gamepad"), canVibrate = true, hasGyro = false)
        val model = ControllerTestModel().apply {
            connected(pad)
            key(pad.id, KeyEvent.KEYCODE_BUTTON_A, true)
            motion(pad.id, PadAxes(lx = 1f))
        }
        compose.app(InputMode.TOUCH) {
            ControllerTestScreen(onBack = {}, model = model, listen = false, circularity = CircularityStore(), motorsOf = { 2 })
        }
        take(name)
    }

    @Test @Config(qualifiers = Phone.LAND) fun menuLand() = menu(false, "menu-padrao-paisagem")
    @Test @Config(qualifiers = Phone.PORT) fun menuPort() = menu(false, "menu-padrao-retrato")
    @Test @Config(qualifiers = Phone.LAND) fun menu360Land() = menu(true, "menu-x360-paisagem")
    @Test @Config(qualifiers = Phone.PORT) fun menu360Port() = menu(true, "menu-x360-retrato")
    @Test @Config(qualifiers = Phone.LAND) fun guide360Land() = menu(true, "guia-x360-paisagem", guide = true)
    @Test @Config(qualifiers = Phone.LAND) fun patchesLand() = patches(false, "patches-padrao-paisagem")
    @Test @Config(qualifiers = Phone.PORT) fun patchesPort() = patches(false, "patches-padrao-retrato", blocked = true)
    @Test @Config(qualifiers = Phone.LAND) fun patches360Land() = patches(true, "patches-x360-paisagem")
    @Test @Config(qualifiers = Phone.PORT) fun patches360Port() = patches(true, "patches-x360-retrato")
    @Test @Config(qualifiers = Phone.LAND) fun patchesGuideLand() = patches(true, "patches-guia-paisagem", guide = true)
    @Test @Config(qualifiers = Phone.LAND) fun editorLand() = editor(false, "editor-padrao-paisagem")
    @Test @Config(qualifiers = Phone.PORT) fun editorPort() = editor(false, "editor-padrao-retrato")
    @Test @Config(qualifiers = Phone.LAND) fun editor360Land() = editor(true, "editor-x360-paisagem")
    @Test @Config(qualifiers = Phone.LAND) fun testerLand() = tester(false, "testador-padrao-paisagem")
    @Test @Config(qualifiers = Phone.PORT) fun testerPort() = tester(false, "testador-padrao-retrato")
    @Test @Config(qualifiers = Phone.LAND) fun tester360Land() = tester(true, "testador-x360-paisagem")
}
