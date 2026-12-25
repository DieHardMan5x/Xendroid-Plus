package xendroid.compose.screens

import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.test.assertHeightIsAtLeast
import androidx.compose.ui.test.click
import androidx.compose.ui.test.getUnclippedBoundsInRoot
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithContentDescription
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.height
import androidx.test.ext.junit.runners.AndroidJUnit4
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.R
import xendroid.compose.gamepad.ControlId
import xendroid.compose.gamepad.GamepadController
import xendroid.compose.gamepad.GamepadEditorScreen
import xendroid.compose.gamepad.defaultLayout
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.XdSkin

/** The touch editor's per-game scope, grid and per-control opacity, in both looks. */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.LAND)
class TouchEditorScreenTest {
    @get:Rule val compose = createComposeRule()

    @After fun standard() { XdSkin.x360 = false }

    private fun text(id: Int, vararg args: Any) = Fixture.context.getString(id, *args)

    private fun editor(titleId: String?, gameName: String?, open: Boolean = true) {
        compose.app(InputMode.TOUCH) {
            GamepadEditorScreen(GamepadController(Fixture.context), onDone = {}, titleId = titleId, gameName = gameName)
        }
        Fixture.settle(40)
        compose.waitForIdle()
        if (open) tap(text(R.string.xd_te_tools))
    }

    /** The tools open folded: spread out they hide the lower controls, the ones people come to move. */
    private fun startsFolded() {
        editor("4D5307E6", "Halo 3", open = false)
        val tools = compose.onNodeWithText(text(R.string.xd_te_tools))
        assertEquals(0, count(text(R.string.ge_save_quit)))
        tools.assertHeightIsAtLeast(48.dp)
        val screen = compose.onRoot().getUnclippedBoundsInRoot()
        val bar = screen.bottom - tools.getUnclippedBoundsInRoot().top
        assertTrue("the folded bar takes $bar of ${screen.height}", bar < screen.height * 0.2f)
        tap(text(R.string.xd_te_tools))
        for (label in listOf(R.string.te_customize, R.string.ge_globals, R.string.ge_reset, R.string.common_cancel, R.string.ge_save_quit)) {
            compose.onNodeWithText(text(label)).assertHeightIsAtLeast(48.dp)
        }
    }

    @Test fun theToolsOpenFolded() = startsFolded()

    @Test fun theToolsOpenFoldedIn360() {
        XdSkin.x360 = true
        startsFolded()
    }

    private fun tap(label: String) {
        compose.onNodeWithText(label).performClick()
        compose.waitForIdle()
    }

    private fun count(label: String) = compose.onAllNodesWithText(label).fetchSemanticsNodes().size

    private fun scope() {
        editor("4D5307E6", "Halo 3")
        assertEquals(1, count(text(R.string.te_scope_all)))
        tap(text(R.string.te_customize))
        assertEquals(1, count(text(R.string.xd_te_only_game, "Halo 3")))
        tap(text(R.string.te_use_all))
        assertEquals(1, count(text(R.string.te_scope_all)))
    }

    @Test fun aGameGetsItsOwnLayoutAndGoesBack() = scope()

    @Test fun aGameGetsItsOwnLayoutAndGoesBackIn360() {
        XdSkin.x360 = true
        scope()
    }

    @Test fun withoutAGameThereIsNoScopeToChoose() {
        editor(null, null)
        assertEquals(0, count(text(R.string.te_scope_all)))
        assertEquals(0, count(text(R.string.te_customize)))
    }

    @Test fun theGridCyclesThroughItsSizes() {
        editor(null, null)
        fun chip(level: Int) = text(R.string.te_snap_value, text(R.string.ge_snap), text(level))
        tap(chip(R.string.te_grid_standard))
        tap(chip(R.string.te_grid_wide))
        tap(chip(R.string.te_grid_free))
        assertEquals(1, count(chip(R.string.te_grid_fine)))
    }

    private fun opacity() {
        editor(null, null, open = false)
        val a = defaultLayout(true).first { it.id == ControlId.A }
        compose.onRoot().performTouchInput { click(Offset(width * a.xFraction, height * a.yFraction)) }
        compose.waitForIdle()
        assertEquals(1, count(text(R.string.te_opacity_global)))
        // The panel's steppers: size first, opacity second (a button has no dead zone).
        compose.onAllNodesWithContentDescription(text(R.string.xd_step_next))[1].performClick()
        compose.waitForIdle()
        assertEquals(1, count("70%"))
        tap(text(R.string.te_opacity_reset))
        assertEquals(1, count(text(R.string.te_opacity_global)))
    }

    @Test fun aControlTakesItsOwnOpacityAndReturnsToTheGlobal() = opacity()

    @Test fun aControlTakesItsOwnOpacityIn360() {
        XdSkin.x360 = true
        opacity()
    }
}
