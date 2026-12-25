package xendroid.compose.screens

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.assertHeightIsAtLeast
import androidx.compose.ui.test.assertIsFocused
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.assertIsOff
import androidx.compose.ui.test.assertIsOn
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.unit.dp
import androidx.test.ext.junit.runners.AndroidJUnit4
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.R
import xendroid.compose.core.InviteHandoff
import xendroid.compose.core.SystemLink
import xendroid.compose.data.Game
import xendroid.compose.data.GameFormat
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.multiplayer.InviteSheet
import xendroid.compose.ui.multiplayer.InviteSheetState

/** The invite sheet in both looks, by touch and by controller (in pt-BR, as the phone qualifiers are). */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.PORT)
class InviteSheetTest {
    @get:Rule val compose = createComposeRule()

    @After fun standard() { XdSkin.x360 = false }

    private val done = mutableListOf<String>()
    private val game = Game("/games/halo.iso", "Halo 3", GameFormat.ISO, titleId = "4D5307E6")
    private val room = SystemLink.JoinInvite.WorkerRoom("ABCD", "https://signal.example", "4D5307E6")

    private var state by mutableStateOf(InviteSheetState(room, handoff = null))

    private fun sheet(initial: InviteSheetState, mode: InputMode = InputMode.TOUCH) {
        state = initial
        compose.app(mode, keys = mode == InputMode.CONTROLLER) {
            InviteSheet(
                state,
                onDisablePatchesChange = { state = state.copy(disablePatches = it) },
                onPrimary = { done += "primary" },
                onConfigure = { done += "configure" },
                onDismiss = { done += "dismiss" },
            )
        }
    }

    private fun text(id: Int, vararg args: Any) = Fixture.context.getString(id, *args)
    private fun node(id: Int, vararg args: Any) = compose.onNodeWithText(text(id, *args))

    private val running = InviteSheetState(room, InviteHandoff.JoinRunning("4D5307E6"), "Halo 3")
    private val launching = InviteSheetState(
        room, InviteHandoff.Launch(game, replacesRunning = true), "Halo 3",
        desyncPatches = listOf("60 FPS"), disablePatches = true,
    )

    @Test fun theRunningMatchIsOfferedByTouch() {
        sheet(running)
        node(R.string.invite_same_game).assertExists()
        node(R.string.invite_connect_current).assertHeightIsAtLeast(48.dp).performClick()
        node(R.string.invite_configure).assertHeightIsAtLeast(48.dp).performClick()
        assertEquals(listOf("primary", "configure"), done)
    }

    @Test fun aControllerStartsOnTheMainButton() {
        sheet(running, InputMode.CONTROLLER)
        node(R.string.invite_connect_current).assertIsFocused()
    }

    @Test fun aControllerStartsOnTheMainButtonInTheX360Look() {
        XdSkin.x360 = true
        sheet(launching, InputMode.CONTROLLER)
        node(R.string.invite_join_play).assertIsFocused()
    }

    @Test fun launchingWarnsAndLetsThePatchesStay() {
        XdSkin.x360 = true
        sheet(launching)
        node(R.string.invite_replaces).assertExists()
        node(R.string.invite_patches_off).assertIsOn().assertHeightIsAtLeast(48.dp).performClick()
        node(R.string.invite_patches_off).assertIsOff()
        node(R.string.invite_join_play).performClick()
        assertEquals(listOf("primary"), done)
    }

    @Test fun nothingToStartLeadsToTheHub() {
        sheet(InviteSheetState(room, InviteHandoff.NotInLibrary("4D5307E6")))
        node(R.string.invite_not_installed, "4D5307E6").assertExists()
        node(R.string.invite_configure).assertDoesNotExist()
        node(R.string.invite_open_hub).performClick()
        assertEquals(listOf("configure"), done)
    }

    @Test fun busyBlocksASecondTapAndAFailureIsSaid() {
        sheet(launching.copy(busy = true))
        node(R.string.invite_join_play).assertIsNotEnabled()
        node(R.string.invite_working).assertExists()
        state = launching.copy(error = R.string.invite_join_failed)
        compose.waitForIdle()
        node(R.string.invite_join_failed).assertExists()
    }
}
