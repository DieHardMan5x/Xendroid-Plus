package xendroid.compose.screens

import android.view.KeyEvent as NativeKeyEvent
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.test.assertIsSelected
import androidx.compose.ui.test.isFocused
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performKeyPress
import androidx.test.ext.junit.runners.AndroidJUnit4
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.AppContainer
import xendroid.compose.core.XeniaWebServicesClient.TitleLiveStats
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.ui.compress.GameCompressViewModel
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.library.GameLibraryScreen
import xendroid.compose.ui.library.GameLibraryViewModel
import xendroid.compose.ui.x360.X360Dashboard
import xendroid.compose.ui.x360.X360ExperienceStore
import xendroid.compose.ui.x360.X360Links

/** Open rooms in the library: the "Online" filter, and the hub's tile on the dashboard's social channel. */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.LAND)
class LibraryOnlineScreenTest {
    @get:Rule val compose = createComposeRule()

    private var hubOpened = mutableListOf<String?>()

    @After fun standard() { XdSkin.x360 = false }

    private fun library(rooms: Map<String, Int>): Pair<AppContainer, GameLibraryViewModel> {
        val container = AppContainer(Fixture.context)
        val vm = Fixture.library(container)
        // As if just asked: the screens' own refresh stays throttled and never reaches the network.
        vm.javaClass.getDeclaredField("lastLiveStatsFetchMs").apply { isAccessible = true }
            .setLong(vm, android.os.SystemClock.elapsedRealtime())
        Fixture.flow<Map<String, TitleLiveStats>>(vm, "_liveStats").value =
            rooms.mapValues { (id, n) -> TitleLiveStats(id, n, n) }
        return container to vm
    }

    private fun standardLibrary(rooms: Map<String, Int>) {
        val (container, vm) = library(rooms)
        val compress = container.gameCompressViewModelFactory().create(GameCompressViewModel::class.java)
        compose.app {
            GameLibraryScreen(vm, {}, {}, {}, {}, {}, { _, _, _, _ -> }, { _, _ -> }, { _, _ -> }, { _, _ -> }, {}, {}, {}, compress)
        }
        Fixture.settle()
        compose.waitForIdle()
    }

    @Test fun noRoomsOffersNoOnlineFilter() {
        standardLibrary(emptyMap())
        assertEquals(0, compose.onAllNodesWithText("Online").fetchSemanticsNodes().size)
    }

    @Test fun onlineFilterKeepsOnlyGamesWithRooms() {
        standardLibrary(mapOf("4D5309C9" to 2))
        compose.onNodeWithText("Online").performClick()
        compose.waitForIdle()
        compose.onNodeWithContentDescription("Forza Horizon").assertExists()
        compose.onNodeWithContentDescription("Halo 3").assertDoesNotExist()
    }

    private fun dashboard(rooms: Map<String, Int>) {
        X360ExperienceStore.startupPending = false
        X360ExperienceStore.profilePickPending = false
        X360ExperienceStore.signInPending = false
        XdSkin.x360 = true
        val (container, vm) = library(rooms)
        val compress = container.gameCompressViewModelFactory().create(GameCompressViewModel::class.java)
        val links = X360Links(
            onOpenGameSettings = {}, onOpenSettings = {}, onOpenSettingsSection = {}, onOpenProfiles = {},
            onOpenControls = {}, onOpenDrivers = {}, onOpenContent = {}, onOpenInstallContent = {},
            onOpenGameFolders = {}, onOpenDiagnostics = {}, onOpenBenchmark = {}, onOpenPhoneController = {},
            onOpenControllerTest = {}, onOpenTouchEditor = {}, onOpenUpdates = {}, onOpenAbout = {},
            onInstallFromDisc = {}, onExitExperience = {}, onOpenMultiplayer = { hubOpened += it },
        )
        compose.app(InputMode.CONTROLLER, keys = true) { X360Dashboard(vm, compress, links) }
        Fixture.settle()
        compose.waitForIdle()
    }

    private fun press(keyCode: Int) {
        for (action in listOf(NativeKeyEvent.ACTION_DOWN, NativeKeyEvent.ACTION_UP)) {
            compose.onNode(isFocused()).performKeyPress(KeyEvent(NativeKeyEvent(action, keyCode)))
        }
        compose.waitForIdle()
    }

    private fun reachTheHubTile(detail: String) {
        press(NativeKeyEvent.KEYCODE_BUTTON_R1)
        // The channel opens on its first tile (profiles); the hub is two below.
        compose.onNodeWithContentDescription("perfis", substring = true, ignoreCase = true).assertIsSelected()
        press(NativeKeyEvent.KEYCODE_DPAD_DOWN)
        press(NativeKeyEvent.KEYCODE_DPAD_DOWN)
        compose.onNodeWithContentDescription("multiplayer, $detail").assertIsSelected()
        press(NativeKeyEvent.KEYCODE_DPAD_CENTER)
        assertEquals(listOf<String?>(null), hubOpened)
    }

    @Test fun socialChannelOpensTheHubWithNoRooms() {
        dashboard(emptyMap())
        reachTheHubTile("nenhuma sala aberta")
    }

    @Test fun socialChannelCountsTheRooms() {
        dashboard(mapOf("4D5309C9" to 2, "4D5307E6" to 1))
        reachTheHubTile("3 salas abertas")
        assertTrue(hubOpened.isNotEmpty())
    }
}
