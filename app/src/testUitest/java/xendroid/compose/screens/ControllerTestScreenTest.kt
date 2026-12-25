package xendroid.compose.screens

import android.view.KeyEvent
import androidx.compose.ui.test.assertHeightIsAtLeast
import androidx.compose.ui.test.getUnclippedBoundsInRoot
import androidx.compose.ui.test.hasClickAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.unit.dp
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
import xendroid.compose.gamepad.ButtonGlyphStyle
import xendroid.compose.gamepad.ButtonGlyphs
import xendroid.compose.gamepad.ControllerTestModel
import xendroid.compose.gamepad.PadAxes
import xendroid.compose.gamepad.TestedDevice
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.ui.controllertest.CircularityStore
import xendroid.compose.ui.controllertest.ControllerTestScreen
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.XdSkin

/** Motor buttons, the family and its glyph choice, and the sticks' circularity, in both looks. */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.PORT)
class ControllerTestScreenTest {
    @get:Rule val compose = createComposeRule()

    @After fun restore() {
        XdSkin.x360 = false
        ButtonGlyphs.write(Fixture.context, ButtonGlyphStyle.AUTO)
    }

    private fun text(id: Int, vararg args: Any) = Fixture.context.getString(id, *args)
    private fun count(label: String) = compose.onAllNodesWithText(label).fetchSemanticsNodes().size

    private val pad = TestedDevice(7, "Xbox Wireless Controller", "desc-xb", 0x045E, 0x0B13, listOf("gamepad"),
        canVibrate = true, hasGyro = false)

    private fun screen(motors: Int, circularity: CircularityStore = CircularityStore()) {
        val model = ControllerTestModel().apply {
            connected(pad)
            key(pad.id, KeyEvent.KEYCODE_BUTTON_A, true)
            motion(pad.id, PadAxes(lx = 1f))
        }
        compose.app(InputMode.TOUCH) {
            ControllerTestScreen(onBack = {}, model = model, listen = false, circularity = circularity, motorsOf = { motors })
        }
        Fixture.settle(20)
        compose.waitForIdle()
    }

    private fun twoMotors() {
        screen(motors = 2)
        assertEquals(1, count(text(R.string.ct_motor_left)))
        assertEquals(1, count(text(R.string.ct_motor_right)))
        assertEquals(1, count(text(R.string.ct_motor_both)))
        assertEquals(0, count(text(R.string.ct_vibrate)))
    }

    @Test fun aPadWithTwoMotorsGetsThreeButtons() = twoMotors()

    @Test fun aPadWithTwoMotorsGetsThreeButtonsIn360() {
        XdSkin.x360 = true
        twoMotors()
    }

    @Test fun aSingleMotorGetsOneButton() {
        screen(motors = 1)
        assertEquals(1, count(text(R.string.ct_vibrate)))
        assertEquals(0, count(text(R.string.ct_motor_left)))
    }

    @Test fun theFamilyIsNamedAndTheGlyphChoiceIsTheGamesMenus() {
        screen(motors = 1)
        assertEquals(1, count(text(R.string.ct_family, text(R.string.ct_glyph_xbox))))
        compose.onNodeWithText(text(R.string.ct_glyph_playstation)).performScrollTo().performClick()
        compose.waitForIdle()
        assertEquals(ButtonGlyphStyle.PLAYSTATION, ButtonGlyphs.read(Fixture.context))
    }

    /** The controllers to pick from are drawn as small chips and still take a whole finger. */
    @Test fun theControllersToPickFromAreTallEnough() {
        XdSkin.x360 = true
        // Names this long take a row each, so the distance between the rows is what a finger gets.
        val names = listOf("Wireless Controller of the living room", "Wireless Controller of the bedroom")
        val model = ControllerTestModel().apply {
            names.forEachIndexed { i, name -> connected(pad.copy(id = 7 + i, name = name, descriptor = "desc-$i")) }
        }
        compose.app(InputMode.TOUCH) {
            ControllerTestScreen(onBack = {}, model = model, listen = false, circularity = CircularityStore(), motorsOf = { 1 })
        }
        Fixture.settle(20)
        compose.waitForIdle()
        val (first, second) = names.map { compose.onNode(hasText(it) and hasClickAction()).getUnclippedBoundsInRoot() }
        assertTrue("rows ${second.top - first.top} apart", second.top - first.top >= 48.dp)
        compose.onNodeWithText(text(R.string.ct_vibrate)).performScrollTo().assertHeightIsAtLeast(48.dp)
    }

    @Test fun circularityShowsTheTurnStillMissing() {
        val store = CircularityStore().apply { add(pad.id, PadAxes(lx = 1f)) }
        screen(motors = 1, circularity = store)
        assertEquals(1, count(text(R.string.ct_round_turn, 2)))
        compose.onNodeWithText(text(R.string.ct_round_reset)).performScrollTo().performClick()
        compose.waitForIdle()
        assertEquals(2, count(text(R.string.ct_round_turn, 0)))
    }
}
