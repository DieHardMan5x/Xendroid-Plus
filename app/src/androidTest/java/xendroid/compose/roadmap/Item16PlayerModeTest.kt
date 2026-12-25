package xendroid.compose.roadmap

import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.assertCountEquals
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.test.ext.junit.runners.AndroidJUnit4
import java.io.File
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import xendroid.compose.R
import xendroid.compose.core.EmulatorRuntime
import xendroid.compose.settings.ConfigStore
import xendroid.compose.settings.Setting
import xendroid.compose.settings.SettingLevel
import xendroid.compose.settings.SettingLevelStore
import xendroid.compose.settings.SettingsSchema
import xendroid.compose.settings.UiMode
import xendroid.compose.settings.UiModeStore
import xendroid.compose.ui.ingame.InGameMenu
import xendroid.compose.ui.ingame.InGameMenuState
import xendroid.compose.ui.ingame.InGamePage
import xendroid.compose.ui.ingame.InGameMenuModel
import xendroid.compose.ui.settings.SettingLevelOption
import xendroid.compose.ui.theme.xendroidTheme

/**
 * Roadmap item 16 (L02, Player mode): Settings → App → Interface, the level "Essential" makes the
 * app Player and "All" makes it Developer again; the values set before are kept. The in-game menu
 * in Player has no ADPF hints, background pause, sustained performance or unbuffered input
 * (Developer has them); frame generation is in both.
 *
 * Left for the phone: the in-game menu inside a running game (group C).
 */
@RunWith(AndroidJUnit4::class)
class Item16PlayerModeTest {
    @get:Rule val compose = createComposeRule()

    private val context = Device.context
    private val fps = SettingsSchema.byKey.getValue("GPU|framerate_limit") as Setting.ListChoice
    private val validation = SettingsSchema.byKey.getValue("Vulkan|vulkan_validation") as Setting.Bool
    private lateinit var global: File
    private var saved: ByteArray? = null

    @Before fun setUp() {
        Device.requireTestPackage()
        EmulatorRuntime.ensureLoaded()
        val store = ConfigStore(context)
        global = store.globalConfigFile()
        saved = global.takeIf { it.isFile }?.readBytes()
        store.editLiveConfig { it.putSetting(fps, "60"); it.putSetting(validation, "true") }
        UiModeStore.write(context, UiMode.DEVELOPER)
    }

    @After fun tearDown() {
        saved?.let { global.writeBytes(it) }
        // Also puts UiModeStore back to Developer.
        SettingLevelStore.write(context, SettingLevel.ALL)
    }

    private fun live(s: Setting): String? = ConfigStore(context).openLiveSnapshot().let { h ->
        try { h.getString(s.section, s.name) } finally { h.closeDiscard() }
    }

    @Test fun theLevelSwitchesPlayerAndDeveloperAndEveryValueIsKept() {
        var level by mutableStateOf(SettingLevel.ALL)
        compose.setContent { xendroidTheme { SettingLevelOption(level) { level = it } } }
        compose.onNodeWithText(Device.string(R.string.xd_set_level_essential)).performClick()
        compose.waitForIdle()
        assertEquals(SettingLevel.ESSENTIAL, level)
        assertEquals(UiMode.PLAYER, UiModeStore.read(context))

        compose.onNodeWithText(Device.string(R.string.xd_set_level_all)).performClick()
        compose.waitForIdle()
        assertEquals(SettingLevel.ALL, SettingLevelStore.read(context))
        assertEquals(UiMode.DEVELOPER, UiModeStore.read(context))
        assertEquals("60", live(fps))
        assertEquals("true", live(validation))
    }

    @Test fun theInGameMenuInPlayerHasNoEngineOptions() {
        var state by mutableStateOf(InGameMenuState(open = true, developer = false, advanced = InGamePage.entries.toSet()))
        compose.setContent { xendroidTheme { Menu(state) } }
        val developerOnly = mapOf(
            InGamePage.SYSTEM to listOf(R.string.menu_t_sustained, R.string.menu_hints, R.string.menu_background),
            InGamePage.CONTROLS to listOf(R.string.menu_unbuffered_title),
        ).mapValues { (_, ids) -> ids.map { Device.string(it) } }
        for (developer in listOf(false, true)) {
            for ((page, labels) in developerOnly) {
                state = state.copy(page = page, developer = developer)
                compose.waitForIdle()
                labels.forEach { label ->
                    compose.onAllNodesWithText(label).assertCountEquals(if (developer) 1 else 0)
                }
            }
        }
        // Player: Image keeps "More options" (dither, colour filter, stretch, LSFG import); Performance has none.
        state = InGameMenuState(open = true, developer = false, page = InGamePage.GRAPHICS)
        compose.onNodeWithText(Device.string(R.string.menu_more_options, 4)).assertExists()
        state = InGameMenuState(open = true, developer = false, page = InGamePage.SYSTEM, advanced = setOf(InGamePage.SYSTEM))
        compose.waitForIdle()
        compose.onAllNodesWithText(Device.string(R.string.menu_fewer_options)).assertCountEquals(0)
    }
}

/** The in-game menu as the game process shows it, with a game's ordinary state. */
@Composable
internal fun Menu(state: InGameMenuState, sessionInfo: String = "") = InGameMenu(
    state = state, model = InGameMenuModel(notes = mapOf(InGamePage.SESSION to listOf(sessionInfo))),
    onPage = {}, onSelect = {}, onAction = {}, onAdjust = { _, _ -> }, onChoose = { _, _ -> }, onSet = { _, _ -> },
    onLogChoice = {}, onQuitChoice = {},
)
