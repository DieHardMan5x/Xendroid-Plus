package xendroid.compose.screens

import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.assert
import androidx.compose.ui.test.assertHeightIsAtLeast
import androidx.compose.ui.test.click
import androidx.compose.ui.test.getUnclippedBoundsInRoot
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithTag
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTouchInput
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
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.SampleMenu
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.ingame.DeckCursor
import xendroid.compose.ui.ingame.InGameAction
import xendroid.compose.ui.ingame.InGameMenu
import xendroid.compose.ui.ingame.InGameMenuModel
import xendroid.compose.ui.ingame.InGameMenuState
import xendroid.compose.ui.ingame.InGamePage
import xendroid.compose.ui.ingame.quickDeck
import xendroid.compose.ui.ingame.quickDeckTag

/**
 * Quick access on screen, in both looks. The host turns the D-pad into [InGameMenuState] calls, so
 * the tests make those calls and check what is drawn as focused.
 */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.LAND)
class QuickDeckScreenTest {
    @get:Rule val compose = createComposeRule()

    @After fun standard() { XdSkin.x360 = false }

    private var state by mutableStateOf(InGameMenuState())
    private val acted = mutableListOf<InGameAction>()
    private var offered = emptySet<InGameAction>()
    private var dismissed = 0

    private fun show(
        x360: Boolean,
        mode: InputMode = InputMode.CONTROLLER,
        guide: Boolean = false,
        page: InGamePage = InGamePage.GRAPHICS,
        model: InGameMenuModel = SampleMenu.model(art = null),
    ) {
        XdSkin.x360 = x360
        state = InGameMenuState(developer = false, guide = guide, page = page).show(pause = true).offer(model.values.keys)
        compose.app(mode) {
            InGameMenu(state = state, model = model,
                onPage = {}, onSelect = {}, onAction = { acted += it }, onAdjust = { _, _ -> }, onChoose = { _, _ -> },
                onSet = { _, _ -> }, onLogChoice = {}, onQuitChoice = {}, modifier = Modifier.fillMaxSize().testTag("menu"),
                onDismiss = { dismissed++ }, highlightSelection = mode == InputMode.CONTROLLER,
                onOffered = { offered = it })
        }
        compose.waitForIdle()
    }

    private fun tile(action: InGameAction) = compose.onNodeWithTag(quickDeckTag(action))

    private fun drive(step: InGameMenuState.() -> InGameMenuState) {
        compose.runOnIdle { state = state.step() }
        compose.waitForIdle()
    }

    private fun dpad(x360: Boolean) {
        show(x360)
        drive { move(-1) }
        tile(InGameAction.HUD_PRESET).assert(SemanticsMatcher.expectValue(DeckCursor, true))
        drive { moveDeck(1) }
        tile(InGameAction.SMART_30FPS_LOCK).assert(SemanticsMatcher.expectValue(DeckCursor, true))
        assertEquals(InGameAction.SMART_30FPS_LOCK, state.select(state.selected).action)
        drive { changePage(1) }
        tile(InGameAction.SMART_30FPS_LOCK).assert(SemanticsMatcher.expectValue(DeckCursor, true))
        assertTrue(quickDeck.all { it in offered })
    }

    @Test fun dpadStandardLandscape() = dpad(x360 = false)
    @Test fun dpadMetroLandscape() = dpad(x360 = true)
    @Config(qualifiers = Phone.PORT) @Test fun dpadStandardPortrait() = dpad(x360 = false)
    @Config(qualifiers = Phone.PORT) @Test fun dpadMetroPortrait() = dpad(x360 = true)

    @Test fun aTapOnATileRunsItsActionAndTilesAreTallEnough() {
        show(x360 = false, mode = InputMode.TOUCH)
        for (action in quickDeck) tile(action).assertHeightIsAtLeast(48.dp)
        tile(InGameAction.HUD_PRESET).performScrollTo().performClick()
        compose.waitForIdle()
        assertEquals(listOf(InGameAction.HUD_PRESET), acted)
    }

    @Test fun theStripIsOneLineInLandscape() {
        show(x360 = false)
        val tops = quickDeck.map { tile(it).getUnclippedBoundsInRoot().top }.toSet()
        assertEquals(1, tops.size)
    }

    @Config(qualifiers = Phone.PORT) @Test fun theTilesAreTwoColumnsInPortrait() {
        show(x360 = false)
        val bounds = quickDeck.map { tile(it).getUnclippedBoundsInRoot() }
        assertEquals(bounds[0].top, bounds[1].top)
        assertTrue(bounds[2].top > bounds[0].top)
        assertEquals(bounds[0].left, bounds[2].left)
    }

    @Test fun noValueNoTileAndNoRow() {
        val full = SampleMenu.model(art = null)
        show(x360 = false, page = InGamePage.SESSION,
            model = full.copy(values = full.values - InGameAction.APPLY_RECOMMENDED_PROFILE))
        assertTrue(compose.onAllNodesWithTag(quickDeckTag(InGameAction.APPLY_RECOMMENDED_PROFILE)).fetchSemanticsNodes().isEmpty())
        val label = Fixture.context.getString(R.string.quick_deck_profile)
        assertTrue(compose.onAllNodesWithText(label).fetchSemanticsNodes().isEmpty())
    }

    @Test fun theGuideListsThemAsLinesWithoutTiles() {
        show(x360 = true, guide = true, page = InGamePage.SESSION)
        for (action in quickDeck) {
            assertTrue(compose.onAllNodesWithTag(quickDeckTag(action)).fetchSemanticsNodes().isEmpty())
        }
        for (id in listOf(R.string.quick_deck_patches, R.string.quick_deck_profile)) {
            val label = Fixture.context.getString(id)
            assertTrue(label, compose.onAllNodesWithText(label, substring = true, ignoreCase = true).fetchSemanticsNodes().isNotEmpty())
        }
    }

    private fun tapOutside(x360: Boolean) {
        show(x360, mode = InputMode.TOUCH)
        compose.onRoot().performTouchInput { click(Offset(width - 8f, height / 2f)) }
        compose.waitForIdle()
        assertEquals(1, dismissed)
    }

    @Test fun aTapOutsideClosesTheStandardSideBar() = tapOutside(x360 = false)
    @Test fun aTapOutsideClosesTheMetroSideBar() = tapOutside(x360 = true)
}
