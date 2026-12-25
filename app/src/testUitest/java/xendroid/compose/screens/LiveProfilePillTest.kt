package xendroid.compose.screens

import android.content.ClipboardManager
import androidx.compose.ui.test.assertHeightIsAtLeast
import androidx.compose.ui.test.hasClickAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.longClick
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.unit.dp
import androidx.test.ext.junit.runners.AndroidJUnit4
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.AppContainer
import xendroid.compose.settings.ConfigStore
import xendroid.compose.settings.SettingsViewModel
import xendroid.compose.shots.FakeCore
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.profile.ProfileManagerViewModel
import xendroid.compose.ui.profile.ProfilesScreen
import xendroid.compose.ui.x360.X360SignIn

/** The Xbox Live state on a profile, in both looks, by touch and by controller (in pt-BR, as the qualifiers are). */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.PORT)
class LiveProfilePillTest {
    @get:Rule val compose = createComposeRule()

    @After fun standard() { XdSkin.x360 = false }

    private val online = "0009000000001A2B"
    private val masked = "0009" + "\u2022".repeat(8) + "1A2B"

    private fun profiles(networkMode: String, mode: InputMode = InputMode.TOUCH) {
        FakeCore.profiles = listOf(FakeCore.profile(Fixture.P1, "Chefe", onlineXuid = online))
        ConfigStore(Fixture.context).editLiveConfig { h ->
            h.putBool("Kernel", "network_enabled", true)
            h.putString("Live", "network_mode", networkMode)
        }
        val container = AppContainer(Fixture.context)
        val vm = container.profileManagerViewModelFactory().create(ProfileManagerViewModel::class.java)
        val settings = container.settingsViewModelFactory().create(SettingsViewModel::class.java)
        Fixture.settleUntil { vm.listState.value is ProfileManagerViewModel.ListState.Loaded && settings.ready.value }
        compose.app(mode, keys = mode == InputMode.CONTROLLER) { ProfilesScreen(vm, onBack = {}, settingsVm = settings) }
        Fixture.settle(10)
        compose.waitForIdle()
    }

    private fun savedMode(): String? {
        val handle = ConfigStore(Fixture.context).openLiveSnapshot()
        return try { handle.getString("Live", "network_mode") } finally { handle.closeDiscard() }
    }

    private fun turnsLiveOn() {
        profiles("0")
        compose.onNodeWithText("Offline").assertExists()
        compose.onNodeWithText("Ativar Xbox Live").performScrollTo().assertHeightIsAtLeast(48.dp).performClick()
        compose.waitForIdle()
        compose.onNodeWithText("Xbox Live pronto").assertExists()
        compose.onNodeWithText(masked, useUnmergedTree = true).assertExists()
        compose.onNodeWithText("Ativar Xbox Live").assertDoesNotExist()
        assertEquals("2", savedMode())
    }

    @Test fun turningLiveOnChangesThePillAtOnce() = turnsLiveOn()

    @Test fun theXbox360LookHasTheSameWay() {
        XdSkin.x360 = true
        turnsLiveOn()
    }

    @Test fun systemLinkIsNamedAsSuch() {
        profiles("1")
        compose.onNodeWithText("System Link / LAN").assertExists()
        compose.onNodeWithText(masked, useUnmergedTree = true).assertDoesNotExist()
    }

    @Test fun aLongPressCopiesTheWholeXuid() {
        profiles("2")
        // The settings are read again as the screen comes up.
        Fixture.settleUntil { compose.onAllNodesWithText("Xbox Live pronto").fetchSemanticsNodes().isNotEmpty() }
        compose.onNodeWithText("Xbox Live pronto").performScrollTo().assertHeightIsAtLeast(48.dp).performTouchInput { longClick() }
        compose.waitForIdle()
        val clip = Fixture.context.getSystemService(ClipboardManager::class.java).primaryClip
        assertEquals(online, clip?.getItemAt(0)?.text?.toString())
    }

    @Test fun byControllerTheProfilesMenuTurnsLiveOn() {
        profiles("0", InputMode.CONTROLLER)
        compose.onNode(hasText("Chefe") and hasClickAction()).performClick()
        compose.waitForIdle()
        compose.onNodeWithText("Ativar Xbox Live").performClick()
        compose.waitForIdle()
        assertEquals("2", savedMode())
        compose.onAllNodesWithText("Xbox Live pronto", substring = true)[0].assertExists()
    }

    @Test fun theSignInNoticeNamesXboxLive() {
        XdSkin.x360 = true
        compose.app { X360SignIn("Chefe", onDone = {}, liveReady = true) }
        compose.onNodeWithContentDescription("Entrou no Xbox Live como Chefe").assertExists()
    }
}
