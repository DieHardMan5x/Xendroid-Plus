package xendroid.compose.screens

import android.view.KeyEvent as NativeKeyEvent
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.getUnclippedBoundsInRoot
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.isEnabled
import androidx.compose.ui.test.isFocused
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.performKeyPress
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.test.ext.junit.runners.AndroidJUnit4
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Protocol
import okhttp3.Response
import okhttp3.ResponseBody.Companion.toResponseBody
import org.junit.After
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.AppContainer
import xendroid.compose.R
import xendroid.compose.core.InviteHandoff
import xendroid.compose.core.SystemLink
import xendroid.compose.core.XeniaWebServicesClient.TitleLiveStats
import xendroid.compose.core.XeniaWebServicesClient
import xendroid.compose.settings.ConfigStore
import xendroid.compose.settings.SettingsViewModel
import xendroid.compose.shots.FakeCore
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.SampleLibrary
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.shots.screen
import xendroid.compose.ui.compress.GameCompressViewModel
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.XdSize
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.ingame.BootTrap
import xendroid.compose.ui.ingame.BootTrapId
import xendroid.compose.ui.ingame.LaunchFailure
import xendroid.compose.ui.ingame.LaunchFailureScreen
import xendroid.compose.ui.library.GameLibraryScreen
import xendroid.compose.ui.library.GameLibraryViewModel
import xendroid.compose.ui.multiplayer.HubProfile
import xendroid.compose.ui.multiplayer.InviteSheet
import xendroid.compose.ui.multiplayer.InviteSheetState
import xendroid.compose.ui.multiplayer.MultiplayerScreen
import xendroid.compose.ui.profile.ProfileManagerViewModel
import xendroid.compose.ui.profile.ProfilesScreen
import xendroid.compose.ui.x360.X360Dashboard
import xendroid.compose.ui.x360.X360ExperienceStore
import xendroid.compose.ui.x360.X360Links

/** The online screens and the launch failure, in both looks, upright and on its side. */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class)
class OnlineShots {
    @get:Rule val compose = createComposeRule()

    @After fun standard() { XdSkin.x360 = false }

    private val games = SampleLibrary.games.map { it.game(null) }
    private val online = "0009000000001A2B"

    private fun take(name: String) {
        Fixture.settle()
        compose.waitForIdle()
        compose.screen(if ('/' in name) name else "online/$name")
    }

    /** The tabs on screen (areas and sections), by where they stand. */
    private fun tabs(extra: SemanticsMatcher = isEnabled()) =
        compose.onAllNodes(SemanticsMatcher.expectValue(SemanticsProperties.Role, Role.Tab) and extra).let { all ->
            List(all.fetchSemanticsNodes().size) { all[it].getUnclippedBoundsInRoot() }
        }

    private fun content() = hasText(Fixture.context.getString(R.string.xd_area_content))

    /** The hub's sections, the first tabs right of [from], stand one under the other. */
    private fun sectionsAreAList(from: Dp) {
        val right = tabs().filter { it.left >= from }
        val left = right.minOf { it.left }
        val sections = right.filter { it.left - left < 1.dp }
        assertTrue("$right", sections.map { it.top }.distinct().size >= 3)
    }

    /** Rooms for a game of the library and for one that is not installed. */
    private fun server(): XeniaWebServicesClient {
        fun session(id: String, host: String, n: Int) =
            "{\"id\":\"$id\",\"host_gamertag\":\"$host\",\"players\":[${(1..n).joinToString(",") { "\"p$it\"" }}],\"total\":16}"
        val body = "[{\"titleId\":\"4D5307E6\",\"name\":\"Halo 3\",\"sessions\":[${session("a", "ChefeMaster117", 4)},${session("b", "Cortana", 11)}]}," +
            "{\"titleId\":\"41560817\",\"name\":\"Call of Duty: Modern Warfare 2\",\"sessions\":[${session("c", "Ghost", 6)}]}]"
        return XeniaWebServicesClient(OkHttpClient.Builder().addInterceptor { chain ->
            val text = if (chain.request().url.encodedPath.endsWith("whoami")) "{\"address\":\"203.0.113.7\"}" else body
            Response.Builder().request(chain.request()).protocol(Protocol.HTTP_1_1).code(200).message("OK")
                .body(text.toResponseBody("application/json".toMediaType())).build()
        }.build())
    }

    private fun live() = ConfigStore(Fixture.context).editLiveConfig { h ->
        h.putBool("Kernel", "network_enabled", true)
        h.putString("Live", "network_mode", "2")
    }

    private fun hub(x360: Boolean, name: String, tab: String) {
        XdSkin.x360 = x360
        live()
        val settings = AppContainer(Fixture.context).settingsViewModelFactory().create(SettingsViewModel::class.java)
        Fixture.settleUntil { settings.ready.value }
        val client = server()
        compose.app(if (x360) InputMode.CONTROLLER else InputMode.TOUCH) {
            MultiplayerScreen(settingsVm = settings, games = games, onBack = {}, onPlayGame = { _, _ -> }, initialTab = tab,
                profile = HubProfile("ChefeMaster117", Fixture.P1, online), webServicesClient = client)
        }
        take(name)
    }
    private fun hubLive(x360: Boolean, name: String) = hub(x360, name, "live")
    private fun hubLink(x360: Boolean, name: String) = hub(x360, name, "system_link")
    private fun hubNetwork(x360: Boolean, name: String) = hub(x360, name, "network")

    private fun invite(x360: Boolean, name: String) {
        XdSkin.x360 = x360
        compose.app(if (x360) InputMode.CONTROLLER else InputMode.TOUCH) {
            InviteSheet(
                InviteSheetState(
                    invite = SystemLink.JoinInvite.WorkerRoom("HALO42", "https://signal.example.org", "4D5307E6"),
                    handoff = InviteHandoff.Launch(games[0], replacesRunning = true),
                    gameName = games[0].name,
                    desyncPatches = listOf("60 FPS", "Disable Motion Blur"),
                    disablePatches = true,
                ),
                onDisablePatchesChange = {}, onPrimary = {}, onConfigure = {}, onDismiss = {},
            )
        }
        take(name)
    }

    private fun profiles(x360: Boolean, name: String) {
        XdSkin.x360 = x360
        FakeCore.profiles = listOf(
            FakeCore.profile(Fixture.P1, "ChefeMaster117", onlineXuid = online),
            FakeCore.profile("E0300000DEADBEEF", "Convidado"),
        )
        live()
        val container = AppContainer(Fixture.context)
        val vm = container.profileManagerViewModelFactory().create(ProfileManagerViewModel::class.java)
        val settings = container.settingsViewModelFactory().create(SettingsViewModel::class.java)
        Fixture.settleUntil { vm.listState.value is ProfileManagerViewModel.ListState.Loaded && settings.ready.value }
        compose.app(if (x360) InputMode.CONTROLLER else InputMode.TOUCH) { ProfilesScreen(vm, onBack = {}, settingsVm = settings) }
        take(name)
    }

    private fun withRooms(): Pair<AppContainer, GameLibraryViewModel> {
        val container = AppContainer(Fixture.context)
        val vm = Fixture.library(container)
        vm.javaClass.getDeclaredField("lastLiveStatsFetchMs").apply { isAccessible = true }
            .setLong(vm, android.os.SystemClock.elapsedRealtime())
        Fixture.flow<Map<String, TitleLiveStats>>(vm, "_liveStats").value =
            mapOf("4D5307E6" to 3, "4D5309C9" to 1).mapValues { (id, n) -> TitleLiveStats(id, n, n * 4) }
        return container to vm
    }

    private fun library(@Suppress("UNUSED_PARAMETER") x360: Boolean, name: String) {
        val (container, vm) = withRooms()
        val compress = container.gameCompressViewModelFactory().create(GameCompressViewModel::class.java)
        compose.app(if (name.endsWith("paisagem")) InputMode.CONTROLLER else InputMode.TOUCH) {
            GameLibraryScreen(vm, {}, {}, {}, {}, {}, { _, _, _, _ -> }, { _, _ -> }, { _, _ -> }, { _, _ -> }, {}, {}, {}, compress)
        }
        take(name)
    }

    private fun dashboard(name: String) {
        X360ExperienceStore.startupPending = false
        X360ExperienceStore.profilePickPending = false
        X360ExperienceStore.signInPending = false
        XdSkin.x360 = true
        val (container, vm) = withRooms()
        val compress = container.gameCompressViewModelFactory().create(GameCompressViewModel::class.java)
        val links = X360Links(
            onOpenGameSettings = {}, onOpenSettings = {}, onOpenSettingsSection = {}, onOpenProfiles = {},
            onOpenControls = {}, onOpenDrivers = {}, onOpenContent = {}, onOpenInstallContent = {},
            onOpenGameFolders = {}, onOpenDiagnostics = {}, onOpenBenchmark = {}, onOpenPhoneController = {},
            onOpenControllerTest = {}, onOpenTouchEditor = {}, onOpenUpdates = {}, onOpenAbout = {},
            onInstallFromDisc = {}, onExitExperience = {},
        )
        compose.app(InputMode.CONTROLLER, keys = true) { X360Dashboard(vm, compress, links) }
        Fixture.settle()
        compose.waitForIdle()
        for (action in listOf(NativeKeyEvent.ACTION_DOWN, NativeKeyEvent.ACTION_UP)) {
            compose.onNode(isFocused()).performKeyPress(KeyEvent(NativeKeyEvent(action, NativeKeyEvent.KEYCODE_BUTTON_R1)))
        }
        compose.mainClock.advanceTimeBy(1500)
        take(name)
    }

    private fun failure(x360: Boolean, name: String) {
        XdSkin.x360 = x360
        compose.app(if (x360) InputMode.CONTROLLER else InputMode.TOUCH) {
            LaunchFailureScreen(
                LaunchFailure("O núcleo do emulador não iniciou: vkCreateDevice falhou", LaunchFailure.Kind.CORE, listOf("last log line")),
                null, onBack = {}, onRetry = {}, onShareLogs = {},
                traps = listOf(BootTrap(BootTrapId.STOCK_ADRENO, true), BootTrap(BootTrapId.HIGH_RESOLUTION, true)),
                trapActions = BootTrapId.values().associateWith { {} },
                turnipInstalled = true,
            )
        }
        take(name)
    }

    @Config(qualifiers = Phone.PORT) @Test fun hubLivePort() = hubLive(false, "hub-live-padrao-retrato")
    @Config(qualifiers = Phone.LAND) @Test fun hubLiveLand() = hubLive(false, "hub-live-padrao-paisagem")
    @Config(qualifiers = Phone.PORT) @Test fun hubLiveX360Port() = hubLive(true, "hub-live-x360-retrato")
    @Config(qualifiers = Phone.LAND) @Test fun hubLiveX360Land() = hubLive(true, "hub-live-x360-paisagem")
    @Config(qualifiers = Phone.PORT) @Test fun hubLinkPort() = hubLink(false, "hub-rede-local-padrao-retrato")
    @Config(qualifiers = Phone.LAND) @Test fun hubLinkLand() = hubLink(false, "hub-rede-local-padrao-paisagem")
    @Config(qualifiers = Phone.PORT) @Test fun hubLinkX360Port() = hubLink(true, "hub-rede-local-x360-retrato")
    @Config(qualifiers = Phone.LAND) @Test fun hubLinkX360Land() = hubLink(true, "hub-rede-local-x360-paisagem")
    @Config(qualifiers = Phone.PORT) @Test fun hubNetworkPort() = hubNetwork(false, "hub-diagnostico-padrao-retrato")
    @Config(qualifiers = Phone.LAND) @Test fun hubNetworkLand() = hubNetwork(false, "hub-diagnostico-padrao-paisagem")
    @Config(qualifiers = Phone.PORT) @Test fun hubNetworkX360Port() = hubNetwork(true, "hub-diagnostico-x360-retrato")
    @Config(qualifiers = Phone.LAND) @Test fun hubNetworkX360Land() = hubNetwork(true, "hub-diagnostico-x360-paisagem")
    @Config(qualifiers = Phone.PORT) @Test fun invitePort() = invite(false, "convite-padrao-retrato")
    @Config(qualifiers = Phone.LAND) @Test fun inviteLand() = invite(false, "convite-padrao-paisagem")
    @Config(qualifiers = Phone.PORT) @Test fun inviteX360Port() = invite(true, "convite-x360-retrato")
    @Config(qualifiers = Phone.LAND) @Test fun inviteX360Land() = invite(true, "convite-x360-paisagem")
    @Config(qualifiers = Phone.PORT) @Test fun profilesPort() = profiles(false, "perfis-padrao-retrato")
    @Config(qualifiers = Phone.LAND) @Test fun profilesLand() = profiles(false, "perfis-padrao-paisagem")
    @Config(qualifiers = Phone.PORT) @Test fun profilesX360Port() = profiles(true, "perfis-x360-retrato")
    @Config(qualifiers = Phone.LAND) @Test fun profilesX360Land() = profiles(true, "perfis-x360-paisagem")
    @Config(qualifiers = Phone.PORT) @Test fun libraryPort() {
        library(false, "biblioteca-padrao-retrato")
        assertTrue("an upright phone keeps its areas along the bottom", tabs(content()).single().top > 800.dp)
    }
    @Config(qualifiers = Phone.TABLET) @Test fun libraryOnATablet() {
        library(false, "tablet/biblioteca-retrato")
        assertTrue("the areas are the rail", tabs(content()).single().right <= XdSize.railWidth)
    }
    @Config(qualifiers = Phone.TABLET) @Test fun hubOnATablet() {
        hubLive(false, "tablet/multiplayer-retrato")
        assertTrue("the areas are the rail", tabs(content()).single().right <= XdSize.railWidth)
        sectionsAreAList(from = XdSize.railWidth)
    }
    @Config(qualifiers = Phone.TABLET) @Test fun hub360OnATablet() {
        hubLive(true, "tablet/multiplayer-x360-retrato")
        sectionsAreAList(from = 0.dp)
    }
    @Config(qualifiers = Phone.LAND) @Test fun libraryLand() = library(false, "biblioteca-padrao-paisagem")
    @Config(qualifiers = Phone.PORT) @Test fun failurePort() = failure(false, "falha-padrao-retrato")
    @Config(qualifiers = Phone.LAND) @Test fun failureLand() = failure(false, "falha-padrao-paisagem")
    @Config(qualifiers = Phone.PORT) @Test fun failureX360Port() = failure(true, "falha-x360-retrato")
    @Config(qualifiers = Phone.LAND) @Test fun failureX360Land() = failure(true, "falha-x360-paisagem")
    @Config(qualifiers = Phone.PORT) @Test fun dashboardPort() = dashboard("social-x360-retrato")
    @Config(qualifiers = Phone.LAND) @Test fun dashboardLand() = dashboard("social-x360-paisagem")
}
