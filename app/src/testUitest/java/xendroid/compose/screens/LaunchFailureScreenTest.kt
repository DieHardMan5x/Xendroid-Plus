package xendroid.compose.screens

import androidx.compose.ui.test.assertIsFocused
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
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
import xendroid.compose.shots.Phone
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.ingame.BootTrap
import xendroid.compose.ui.ingame.BootTrapId
import xendroid.compose.ui.ingame.LaunchFailure
import xendroid.compose.ui.ingame.LaunchFailureScreen

/** The launch failure screen with the causes BootTrapAnalyzer found: what is offered, in order. */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.LAND)
class LaunchFailureScreenTest {
    @get:Rule val compose = createComposeRule()

    private val ran = mutableListOf<String>()

    @After fun standardLook() { XdSkin.x360 = false }

    private fun text(id: Int, vararg args: Any) =
        InstrumentationRegistry.getInstrumentation().targetContext.getString(id, *args)

    private fun show(traps: List<BootTrap>, x360: Boolean = false, kind: LaunchFailure.Kind = LaunchFailure.Kind.CORE,
                     turnip: Boolean = true, developer: Boolean = false) {
        XdSkin.x360 = x360
        compose.app(InputMode.CONTROLLER, keys = true) {
            LaunchFailureScreen(
                LaunchFailure("boom", kind, listOf("last log line")),
                null, onBack = { ran += "back" }, onRetry = { ran += "retry" }, onShareLogs = { ran += "share" },
                traps = traps,
                trapActions = BootTrapId.values().associateWith { id -> { ran += id.name; Unit } },
                turnipInstalled = turnip,
                developer = developer,
            )
        }
        compose.waitForIdle()
    }

    private fun exists(label: String) = compose.onAllNodes(androidx.compose.ui.test.hasText(label)).fetchSemanticsNodes().isNotEmpty()

    /** The buttons of [labels] read left to right, top to bottom, in that order. */
    private fun assertOrder(vararg labels: String) {
        // The hint bar at the foot may repeat a label: the button is the first one.
        val places = labels.map { compose.onAllNodes(androidx.compose.ui.test.hasText(it))[0].fetchSemanticsNode().positionInRoot }
        places.zipWithNext().forEachIndexed { i, (a, b) ->
            assertTrue("${labels[i]} before ${labels[i + 1]}", b.y > a.y + 1f || (b.y >= a.y - 1f && b.x > a.x))
        }
    }

    private fun noTraps(x360: Boolean) {
        show(emptyList(), x360)
        compose.onNodeWithText(text(R.string.host_try_again)).assertIsFocused()
        assertOrder(text(R.string.host_try_again), text(R.string.menu_share_logs), text(R.string.common_back))
    }

    private fun oneTrap(x360: Boolean) {
        show(listOf(BootTrap(BootTrapId.PATCHES, false)), x360)
        // Only circumstances: the focus stays on Try again.
        compose.onNodeWithText(text(R.string.host_try_again)).assertIsFocused()
        assertTrue(exists(text(R.string.launch_fail_patches)))
        assertOrder(text(R.string.launch_fail_no_patches), text(R.string.host_try_again), text(R.string.menu_share_logs),
            text(R.string.common_back))
        compose.onNodeWithText(text(R.string.launch_fail_no_patches)).performClick()
        assertEquals(listOf("PATCHES"), ran)
    }

    private fun twoTraps(x360: Boolean) {
        show(listOf(BootTrap(BootTrapId.STOCK_ADRENO, true), BootTrap(BootTrapId.HIGH_RESOLUTION, true),
            BootTrap(BootTrapId.OVERRIDES, false)), x360)
        compose.onNodeWithText(text(R.string.launch_fail_use_turnip)).assertIsFocused()
        assertOrder(text(R.string.launch_fail_use_turnip), text(R.string.launch_fail_one_x), text(R.string.host_try_again),
            text(R.string.menu_share_logs), text(R.string.common_back))
        // Two at most: the third cause is not shown.
        assertTrue(!exists(text(R.string.launch_fail_restore)))
        assertTrue(!exists(text(R.string.launch_fail_overrides)))
        compose.onNodeWithText(text(R.string.launch_fail_one_x)).performClick()
        assertEquals(listOf("HIGH_RESOLUTION"), ran)
    }

    @Test fun noTrapsStandard() = noTraps(false)
    @Test fun noTrapsX360() = noTraps(true)
    @Test fun oneTrapStandard() = oneTrap(false)
    @Test fun oneTrapX360() = oneTrap(true)
    @Test fun twoTrapsStandard() = twoTraps(false)
    @Test fun twoTrapsX360() = twoTraps(true)
    @Config(qualifiers = Phone.PORT) @Test fun twoTrapsPortrait() = twoTraps(false)

    @Test fun lockedDataShowsNoTrap() {
        show(listOf(BootTrap(BootTrapId.PATCHES, false)), kind = LaunchFailure.Kind.BUSY)
        assertTrue(!exists(text(R.string.launch_fail_no_patches)))
        compose.onNodeWithText(text(R.string.host_try_again)).assertIsFocused()
    }

    @Test fun withoutTurnipTheStockDriverFixOpensDrivers() {
        show(listOf(BootTrap(BootTrapId.STOCK_ADRENO, true)), turnip = false)
        compose.onNodeWithText(text(R.string.launch_fail_open_drivers)).assertIsFocused().performClick()
        assertEquals(listOf("STOCK_ADRENO"), ran)
    }

    @Test fun logIsFoldedUntilAsked() {
        show(emptyList())
        assertTrue(!exists("last log line"))
        compose.onNodeWithText(text(R.string.launch_fail_show_log)).performScrollTo().performClick()
        assertTrue(exists("last log line"))
    }

    @Test fun developerModeOpensTheLog() {
        show(emptyList(), developer = true)
        assertTrue(exists("last log line"))
    }
}
