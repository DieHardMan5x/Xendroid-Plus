package xendroid.compose.screens

import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performSemanticsAction
import androidx.compose.ui.text.TextLayoutResult
import androidx.compose.ui.unit.Density
import androidx.test.ext.junit.runners.AndroidJUnit4
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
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
import xendroid.compose.ui.ingame.InGameAction
import xendroid.compose.ui.ingame.InGameMenu
import xendroid.compose.ui.ingame.InGameMenuState
import xendroid.compose.ui.ingame.InGamePage
import xendroid.compose.ui.ingame.MenuValue

private const val SHORT_LAND = "pt-rBR-w800dp-h360dp-land-night-hdpi"

/** The Xbox 360 menu in Portuguese: its longest category and row names stay whole. */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class)
class InGameMenuTextTest {
    @get:Rule val compose = createComposeRule()

    @After fun standard() { XdSkin.x360 = false }

    private fun string(id: Int) = Fixture.context.getString(id)

    private fun menu(scale: Float, guide: Boolean = false, antialiasing: MenuValue? = null) {
        XdSkin.x360 = true
        val sample = SampleMenu.model(art = null)
        val model = if (antialiasing == null) sample
        else sample.copy(values = sample.values + (InGameAction.ANTIALIASING to antialiasing))
        val state = InGameMenuState(developer = false, guide = guide, page = InGamePage.GRAPHICS)
            // The Guide opens on its Session blade.
            .show(pause = true).offer(model.values.keys).copy(page = InGamePage.GRAPHICS)
        compose.app(InputMode.CONTROLLER) {
            CompositionLocalProvider(LocalDensity provides Density(LocalDensity.current.density, scale)) {
                InGameMenu(state = state, model = model, onPage = {}, onSelect = {}, onAction = {}, onAdjust = { _, _ -> },
                    onChoose = { _, _ -> }, onSet = { _, _ -> }, onLogChoice = {}, onQuitChoice = {},
                    modifier = Modifier.fillMaxSize(), highlightSelection = true)
            }
        }
    }

    private fun whole(text: String) {
        val found = mutableListOf<TextLayoutResult>()
        compose.onNodeWithText(text, useUnmergedTree = true)
            .performSemanticsAction(SemanticsActions.GetTextLayoutResult) { it(found) }
        val laid = found.single()
        assertEquals("$text is broken", 1, laid.lineCount)
        assertFalse("$text is cut", laid.isLineEllipsized(0))
    }

    private fun namesStayWhole(scale: Float) {
        // The widest value the stepper gets, on the row with the longest name.
        val value = string(R.string.menu_from_settings)
        menu(scale, antialiasing = MenuValue(text = value, own = true))
        whole(string(R.string.menu_tab_system).lowercase())
        whole(string(R.string.menu_t_aa))
        if (scale == 1f) whole(value)
    }

    @Test @Config(qualifiers = SHORT_LAND) fun shortLandscape() = namesStayWhole(1f)
    @Test @Config(qualifiers = SHORT_LAND) fun shortLandscapeLargerFont() = namesStayWhole(1.3f)
    @Test @Config(qualifiers = Phone.PORT) fun upright() = namesStayWhole(1f)
    @Test @Config(qualifiers = Phone.PORT) fun uprightLargerFont() = namesStayWhole(1.3f)

    @Test @Config(qualifiers = SHORT_LAND) fun theGuideKeepsTheRowNameWhole() {
        menu(1.3f, guide = true)
        whole(string(R.string.menu_t_aa))
    }
}
