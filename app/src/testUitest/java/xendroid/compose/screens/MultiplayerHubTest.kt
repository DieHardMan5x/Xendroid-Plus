package xendroid.compose.screens

import android.content.ClipData
import android.content.ClipboardManager
import android.view.KeyEvent as NativeKeyEvent
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.state.ToggleableState
import androidx.compose.ui.test.assert
import androidx.compose.ui.test.assertHeightIsAtLeast
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.hasScrollToNodeAction
import androidx.compose.ui.test.hasSetTextAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.isFocused
import androidx.compose.ui.test.isToggleable
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performKeyPress
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performScrollToNode
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.unit.dp
import androidx.test.ext.junit.runners.AndroidJUnit4
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Protocol
import okhttp3.Response
import okhttp3.ResponseBody.Companion.toResponseBody
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.AppContainer
import xendroid.compose.R
import xendroid.compose.core.XeniaWebServicesClient
import xendroid.compose.data.Game
import xendroid.compose.data.GameFormat
import xendroid.compose.settings.Setting
import xendroid.compose.settings.SettingsSchema
import xendroid.compose.settings.SettingsViewModel
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.multiplayer.HubProfile
import xendroid.compose.ui.multiplayer.MultiplayerScreen
import xendroid.compose.ui.multiplayer.ROOM_CARDS_AT_FIRST

/** The three tabs of the Multiplayer hub, in pt-BR: rooms, one press to join, the whole-library picker. */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.PORT)
class MultiplayerHubTest {
    @get:Rule val compose = createComposeRule()

    @After fun standard() { XdSkin.x360 = false }

    private val played = mutableListOf<String>()
    private lateinit var settings: SettingsViewModel

    private fun text(id: Int, vararg args: Any) = Fixture.context.getString(id, *args)

    private fun game(i: Int, titleId: String = "4D53%04X".format(i), name: String = "Game %03d".format(i)) =
        Game(launchUri = "content://games/$i", name = name, format = GameFormat.ISO, titleId = titleId)

    /** A server that answers from memory: whoami, and [sessions] for everything else. */
    private fun server(sessions: String) = XeniaWebServicesClient(
        OkHttpClient.Builder().addInterceptor { chain ->
            val body = if (chain.request().url.encodedPath.endsWith("whoami")) "{\"address\":\"203.0.113.7\"}" else sessions
            Response.Builder().request(chain.request()).protocol(Protocol.HTTP_1_1).code(200).message("OK")
                .body(body.toResponseBody("application/json".toMediaType())).build()
        }.build(),
    )

    private fun rooms(titleId: String, vararg players: Int): String {
        val list = players.mapIndexed { i, n ->
            "{\"id\":\"s$i\",\"host_gamertag\":\"Host$i\",\"players\":[${(1..n).joinToString(",") { "\"p$it\"" }}],\"total\":16}"
        }.joinToString(",")
        return "[{\"titleId\":\"$titleId\",\"name\":\"Room game\",\"sessions\":[$list]}]"
    }

    private fun hub(
        games: List<Game>,
        sessions: String = "[]",
        tab: String? = null,
        mode: InputMode = InputMode.TOUCH,
        profile: HubProfile? = null,
    ) {
        settings = AppContainer(Fixture.context).settingsViewModelFactory().create(SettingsViewModel::class.java)
        Fixture.settleUntil { settings.ready.value }
        val client = server(sessions)
        compose.app(mode, keys = mode == InputMode.CONTROLLER) {
            MultiplayerScreen(
                settingsVm = settings, games = games, onBack = {},
                onPlayGame = { g, host -> played += "${g.name} host=$host" },
                initialTab = tab, profile = profile, webServicesClient = client,
            )
        }
        Fixture.settle()
        compose.waitForIdle()
    }

    private fun await(label: String) {
        Fixture.settleUntil { compose.onAllNodesWithText(label).fetchSemanticsNodes().isNotEmpty() }
        compose.waitForIdle()
    }

    private fun raw(key: String) = settings.values.value[key]?.raw?.trim('"')

    @Test fun joiningARoomTurnsLiveOnAndOpensTheGame() {
        hub(
            listOf(game(1, "4D5307E6", "Halo 3")),
            rooms("4D5307E6", 1),
            profile = HubProfile("ChefeMaster117", Fixture.P1, "000900000A1B2C3D"),
        )
        await("1 sala · 1 jogador")
        compose.onNodeWithText("ChefeMaster117").assertExists()
        compose.onNodeWithText(text(R.string.mp_installed)).assertExists()
        compose.onNodeWithText(text(R.string.mp_lobbies_join_play)).performScrollTo().performClick()
        // The clock of the composition only moves when asked: the plan is made in one of its effects.
        Fixture.settleUntil { compose.waitForIdle(); played.isNotEmpty() }
        assertEquals(listOf("Halo 3 host=false"), played)
        assertEquals("2", raw("Live|network_mode"))
        assertEquals("true", raw("Kernel|network_enabled"))
    }

    @Test fun manyRoomsAreCountedAndAMissingGameHasNoJoinButton() {
        XdSkin.x360 = true
        hub(listOf(game(1)), rooms("4D5307E6", 4, 4, 3))
        await("3 salas · 11 jogadores")
        compose.onNodeWithText(text(R.string.mp_lobbies_not_installed)).assertExists()
        assertEquals(0, compose.onAllNodesWithText(text(R.string.mp_lobbies_join_play)).fetchSemanticsNodes().size)
    }

    @Test fun noRoomsSaysSo() {
        hub(listOf(game(1)))
        await(text(R.string.mp_lobbies_empty))
    }

    @Test fun anOldLinkLandsOnTheMergedTabAndAWrongPasteKeepsTheText() {
        hub(listOf(game(1)), tab = "lan")
        compose.onNodeWithText(text(R.string.mp_paste_join)).assertExists()
        // The invite field comes first; the peers field of the local network card is the other one.
        compose.onAllNodes(hasSetTextAction())[0].performTextInput("not-an-invite")
        Fixture.context.getSystemService(ClipboardManager::class.java)
            .setPrimaryClip(ClipData.newPlainText("x", "garbage"))
        compose.onNodeWithText(text(R.string.mp_paste_join)).performScrollTo().performClick()
        compose.waitForIdle()
        compose.onNodeWithText(text(R.string.mp_p2p_invalid_token)).assertExists()
        compose.onNodeWithText("not-an-invite").assertExists()
    }

    @Test fun theInviteActionsWaitForAnInvite() {
        hub(listOf(game(1)), tab = "system_link")
        fun has(id: Int) = compose.onAllNodesWithText(text(id)).fetchSemanticsNodes().isNotEmpty()
        assertEquals(false, has(R.string.mp_p2p_connect) || has(R.string.mp_p2p_copy_code) || has(R.string.mp_p2p_generate_host))
        compose.onAllNodes(hasSetTextAction())[0].performTextInput("XDP2O:abc")
        compose.waitForIdle()
        assertEquals(true, has(R.string.mp_p2p_connect) && has(R.string.mp_p2p_copy_code))
        // The codes traded by hand stay reachable, one press away.
        compose.onNodeWithText(text(R.string.mp_manual_code)).performScrollTo().performClick()
        compose.waitForIdle()
        assertEquals(true, has(R.string.mp_p2p_generate_host) && has(R.string.mp_p2p_preview_offer))
    }

    @Test fun thePickerReachesTheTwoHundredthGame() {
        hub((1..200).map { game(it) }, tab = "diagnostics")
        compose.onNodeWithText(text(R.string.mp_pick_game_current, "Game 001")).performScrollTo().performClick()
        compose.waitForIdle()
        // The sheet merges what it holds, so the list is only there unmerged.
        compose.onNode(hasScrollToNodeAction(), useUnmergedTree = true).performScrollToNode(hasText("Game 200"))
        compose.onNodeWithText("Game 200").performClick()
        compose.waitForIdle()
        compose.onNodeWithText(text(R.string.mp_pick_game_current, "Game 200")).assertExists()
    }

    @Test fun eachServerSwitchIsARowThatSaysWhatItToggles() {
        hub(listOf(game(1)))
        compose.onNodeWithText(text(R.string.mp_server_advanced)).performScrollTo().performClick()
        compose.waitForIdle()
        for (title in listOf(R.string.mp_live_upnp, R.string.st_t_live_xstorage_backend,
            R.string.st_t_live_log_mask_ips, R.string.st_t_live_bind_interface)) {
            // One node: the row carries both the name and the switch state.
            compose.onNodeWithText(text(title)).assert(isToggleable())
        }
        val upnp = compose.onNodeWithText(text(R.string.mp_live_upnp))
        val wasOn = upnp.fetchSemanticsNode().config[SemanticsProperties.ToggleableState] == ToggleableState.On
        upnp.performScrollTo().performClick()
        compose.waitForIdle()
        assertEquals((!wasOn).toString(), raw("Live|upnp"))
    }

    @Test fun theServersToPickFromAreTallEnough() {
        hub(listOf(game(1)))
        val servers = listOf("https://one.example/", "https://two.example/")
        settings.onTextChanged(SettingsSchema.byKey["Live|api_list"] as Setting.Text, servers.joinToString(","))
        Fixture.settle()
        compose.onNodeWithText(text(R.string.mp_server_advanced)).performScrollTo().performClick()
        compose.waitForIdle()
        for (action in listOf(R.string.mp_live_save_server, R.string.mp_live_remove_server)) {
            compose.onNodeWithText(text(action)).performScrollTo().assertHeightIsAtLeast(48.dp)
        }
        for (server in servers) {
            // The address field shows it with its https://, the chip without.
            compose.onNodeWithText(server.removePrefix("https://").removePrefix("http://").trimEnd('/'))
                .performScrollTo().assertHeightIsAtLeast(48.dp)
        }
    }

    @Test fun aLongListOfRoomsStartsShortAndGrowsOnRequest() {
        val many = (1..14).joinToString(",", "[", "]") {
            "{\"titleId\":\"AAAA%04X\",\"name\":\"Room %d\",\"sessions\":[{\"id\":\"s\",\"host_gamertag\":\"Host\",\"players\":[\"p\"],\"total\":4}]}".format(it, it)
        }
        hub(listOf(game(1)), many)
        val more = text(R.string.mp_lobbies_show_more, 14 - ROOM_CARDS_AT_FIRST)
        await(more)
        fun cards() = compose.onAllNodesWithText(text(R.string.mp_lobbies_not_installed)).fetchSemanticsNodes().size
        assertEquals(ROOM_CARDS_AT_FIRST, cards())
        compose.onNodeWithText(more).performScrollTo().performClick()
        compose.waitForIdle()
        assertEquals(14, cards())
        // The button stays, so a controller's focus is not dropped.
        compose.onNodeWithText(text(R.string.mp_lobbies_show_less)).performScrollTo().performClick()
        compose.waitForIdle()
        assertEquals(ROOM_CARDS_AT_FIRST, cards())
    }

    @Test fun aNetworkTestThatGivesNothingSaysSoInTheAppsLanguage() {
        hub(listOf(game(1)), tab = "diagnostics")
        compose.onNodeWithText(text(R.string.mp_nat_test_btn)).performScrollTo().performClick()
        // There is no native core here, so the probe either returns nothing or throws.
        val said = listOf(text(R.string.mp_nat_unavailable), text(R.string.mp_nat_failed))
        fun shown() = said.sumOf { compose.onAllNodesWithText(it).fetchSemanticsNodes().size }
        Fixture.settleUntil { compose.waitForIdle(); shown() > 0 }
        assertEquals(1, shown())
    }

    @Test fun theShoulderButtonsWalkTheThreeTabs() {
        hub(listOf(game(1)), mode = InputMode.CONTROLLER)
        fun press(code: Int) {
            for (action in listOf(NativeKeyEvent.ACTION_DOWN, NativeKeyEvent.ACTION_UP)) {
                compose.onNode(isFocused()).performKeyPress(androidx.compose.ui.input.key.KeyEvent(NativeKeyEvent(action, code)))
            }
            compose.waitForIdle()
        }
        press(NativeKeyEvent.KEYCODE_BUTTON_R1)
        compose.onNodeWithText(text(R.string.mp_friends_card).uppercase()).assertIsDisplayed()
        press(NativeKeyEvent.KEYCODE_BUTTON_R1)
        compose.onNodeWithText(text(R.string.mp_guard_card).uppercase()).assertExists()
        press(NativeKeyEvent.KEYCODE_BUTTON_L1)
        compose.onNodeWithText(text(R.string.mp_friends_card).uppercase()).assertExists()
    }
}
