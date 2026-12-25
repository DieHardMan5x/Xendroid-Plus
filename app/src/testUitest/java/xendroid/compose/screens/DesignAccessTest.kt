package xendroid.compose.screens

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.compositeOver
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.semantics.getOrNull
import androidx.compose.ui.state.ToggleableState
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.SemanticsNodeInteraction
import androidx.compose.ui.test.assert
import androidx.compose.ui.test.assertHeightIsAtLeast
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.assertIsOn
import androidx.compose.ui.test.click
import androidx.compose.ui.test.getUnclippedBoundsInRoot
import androidx.compose.ui.test.hasAnyAncestor
import androidx.compose.ui.test.hasClickAction
import androidx.compose.ui.test.hasContentDescription
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.isToggleable
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performSemanticsAction
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.text.TextLayoutResult
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.test.ext.junit.runners.AndroidJUnit4
import com.github.takahirom.roborazzi.ExperimentalRoborazziApi
import com.github.takahirom.roborazzi.RoborazziOptions
import com.github.takahirom.roborazzi.RoborazziTaskType
import com.github.takahirom.roborazzi.captureRoboImage
import java.io.File
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.R
import xendroid.compose.gamepad.underEditorBar
import xendroid.compose.savestate.SaveStateSlot
import xendroid.compose.savestate.SaveStatesUiState
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.SampleMenu
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.ui.design.CHints
import xendroid.compose.ui.design.CompatTone
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.MetroFloorBottom
import xendroid.compose.ui.design.MetroFootShade
import xendroid.compose.ui.design.XdColors
import xendroid.compose.ui.design.XdHint
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdLayout
import xendroid.compose.ui.design.XdSection
import xendroid.compose.ui.design.XdSectionedScreen
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.design.XdTheme
import xendroid.compose.ui.design.contrastRatio
import xendroid.compose.ui.design.metroBackdrop
import xendroid.compose.ui.design.metroGreyPane
import xendroid.compose.ui.design.metroPanel
import xendroid.compose.ui.ingame.DeckCursor
import xendroid.compose.ui.ingame.InGameAction
import xendroid.compose.ui.ingame.InGameMenu
import xendroid.compose.ui.ingame.InGameMenuState
import xendroid.compose.ui.ingame.InGamePage
import xendroid.compose.ui.ingame.SaveStatesGuide
import xendroid.compose.ui.ingame.metroTabFill
import xendroid.compose.ui.ingame.quickDeckTag
import xendroid.compose.ui.x360.PictureSlot
import xendroid.compose.ui.x360.X360Colors
import xendroid.compose.ui.x360.X360Guide
import xendroid.compose.ui.x360.X360GuideItem
import xendroid.compose.ui.x360.X360GuideTab
import xendroid.compose.ui.x360.X360Legend
import xendroid.compose.ui.x360.X360Metrics
import xendroid.compose.ui.x360.X360PageButton
import xendroid.compose.ui.x360.X360Tabs
import xendroid.compose.ui.x360.X360_LIST_FONT_SCALE
import xendroid.compose.ui.x360.x360Style

/** An open foldable's window, nearly square and a little upright. */
private const val NEAR_SQUARE = "pt-rBR-w340dp-h380dp-port-night-hdpi"

/** Readable colours, type that follows the font size, and what screen readers and the keyboard get. */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.LAND)
class DesignAccessTest {
    @get:Rule val compose = createComposeRule()

    @After fun standard() { XdSkin.x360 = false }

    private val light = XdColors.MetroTouch.metroPanel()
    private val grey = light.metroGreyPane()

    /** Every set of colours the screens are drawn with; the last three take their accent from a cover. */
    private val themes = mapOf(
        "touch" to XdColors.Touch, "controller" to XdColors.Controller,
        "360 touch" to XdColors.MetroTouch, "360 controller" to XdColors.MetroController, "360 panel" to light, "360 grey pane" to grey,
        "red cover" to XdColors.Controller.withCover(Color(0xFF4A1512), Color(0xFFC8382E)),
        "blue cover" to XdColors.Controller.withCover(Color(0xFF12284A), Color(0xFF3C6FD8)),
        "pale cover" to XdColors.Controller.withCover(Color(0xFF3A3A30), Color(0xFFE8E0B0)),
    )

    /** What words may stand on. */
    private fun grounds(c: XdColors) = listOf(c.bg, c.s1, c.s2, c.s3, c.sheet).map { c.solid(it) }

    private fun tones(c: XdColors) = mapOf("ok" to c.okTone, "warn" to c.warnTone, "error" to c.errorTone, "danger" to c.dangerTone,
        "accent" to c.accTone, "new" to c.newTone, "changed" to c.changedTone) + CompatTone.entries.associate { it.name to c.statusTone(it) }

    private fun aa(name: String, fg: Color, bg: Color) =
        assertTrue("$name is ${contrastRatio(fg, bg)}:1", contrastRatio(fg, bg) >= 4.5f)

    @Test fun whiteWordsReadOnEveryFilledGreen() {
        for (c in listOf(XdColors.MetroTouch, XdColors.MetroController, light, grey)) aa("onAcc on accFill", c.onAcc, c.accFill)
        // Where the accent already reads, the fill is the accent itself.
        for (c in listOf(XdColors.Touch, XdColors.Controller)) assertEquals(c.acc, c.accFill)
    }

    @Test fun everyLooseWordReadsInEveryTheme() {
        for ((theme, c) in themes) {
            val words = mapOf("fg" to c.fg, "fg2" to c.fg2, "fg3" to c.fg3, "accent" to c.accText, "ok" to c.ok, "warn" to c.warn,
                "error" to c.errText, "danger" to c.dangerText)
            for ((name, word) in words) grounds(c).forEachIndexed { i, ground -> aa("$theme: $name on ground $i", word, ground) }
        }
    }

    @Test fun everyBadgePillAndNoteReadsInEveryTheme() {
        for ((theme, c) in themes) for ((name, tone) in tones(c)) grounds(c).forEachIndexed { i, ground ->
            aa("$theme: $name badge on ground $i", tone.ink, tone.ground.compositeOver(ground))
            // A loose line stands on the plate where there is one, on the page itself elsewhere.
            aa("$theme: $name line on ground $i", tone.word, if (c.plates) tone.ground else ground)
        }
    }

    @Test fun statesKeepTheirColourOnTheGreyPane() {
        for ((name, tone) in tones(grey) - CompatTone.NONE.name) {
            assertEquals("$name stands on a plate of its own", 1f, tone.ground.alpha)
            val ink = tone.ink
            val spread = maxOf(ink.red, ink.green, ink.blue) - minOf(ink.red, ink.green, ink.blue)
            assertTrue("$name is nearly white: $spread", spread > 0.2f)
        }
    }

    @Test fun wordsReadOnTheLineUnderTheCursor() {
        for (c in listOf(XdColors.Touch, XdColors.Controller, grey)) for (word in listOf(c.fg, c.fg2, c.fg3)) aa("words on the lit line", word, c.lit)
    }

    /** The tab as it is drawn, not the token: its fill is a gradient. */
    @OptIn(ExperimentalRoborazziApi::class)
    @Test fun whiteReadsOnTheWholeChosenTab() {
        XdSkin.x360 = true
        compose.setContent {
            XdTheme(InputMode.TOUCH, colors = light) { Box(Modifier.testTag("tab").size(60.dp, 40.dp).metroTabFill(true)) }
        }
        compose.waitForIdle()
        val file = File.createTempFile("tab", ".png")
        try {
            compose.onNodeWithTag("tab").captureRoboImage(file.absolutePath, RoborazziOptions(taskType = RoborazziTaskType.Record))
            val drawn = BitmapFactory.decodeFile(file.absolutePath)
            for (y in 0 until drawn.height) aa("tab row $y", Color.White, Color(drawn.getPixel(drawn.width / 2, y)))
        } finally { file.delete() }
    }

    /** What is on screen, in pixels, and how many there are to a dp. */
    @OptIn(ExperimentalRoborazziApi::class)
    private fun drawn(): Pair<Bitmap, Float> {
        compose.waitForIdle()
        val file = File.createTempFile("screen", ".png")
        try {
            compose.onRoot().captureRoboImage(file.absolutePath, RoborazziOptions(taskType = RoborazziTaskType.Record))
            val picture = BitmapFactory.decodeFile(file.absolutePath)
            return picture to picture.width / compose.onRoot().getUnclippedBoundsInRoot().right.value
        } finally { file.delete() }
    }

    /** [ink] over every pixel looked at of [picture] between these edges (in dp). */
    private fun readsOver(name: String, ink: Color, picture: Pair<Bitmap, Float>, left: Dp, top: Dp, right: Dp, bottom: Dp) {
        val (map, scale) = picture
        val xs = (left.value * scale).toInt().coerceAtLeast(0)..(right.value * scale).toInt().coerceAtMost(map.width - 1)
        val ys = (top.value * scale).toInt().coerceAtLeast(0)..(bottom.value * scale).toInt().coerceAtMost(map.height - 1)
        for (y in ys) for (x in xs step 5) aa("$name at $x, $y", ink, Color(map.getPixel(x, y)))
    }

    private fun inkOf(text: String): Color {
        val layout = mutableListOf<TextLayoutResult>()
        compose.onNodeWithText(text, useUnmergedTree = true).performSemanticsAction(SemanticsActions.GetTextLayoutResult) { it(layout) }
        return layout.single().layoutInput.style.color
    }

    /** The subtitle, the hints and the channels of the dashboard, each over the part of the drawn floor it stands on. */
    private fun wordsReadOnTheFloor(mode: InputMode) {
        XdSkin.x360 = true
        val hint = "one hint"
        var bare by mutableStateOf(false)
        compose.app(mode) {
            if (bare) Box(Modifier.fillMaxSize().metroBackdrop())
            else XdSectionedScreen(title = "Hub", subtitle = "the subtitle", selected = "one", onSelect = {}, hints = listOf(XdHint("A", hint)),
                sections = listOf(XdSection("one", "One", XdIcons.wifi) {}))
        }
        val subtitle = compose.onNodeWithText("the subtitle").getUnclippedBoundsInRoot()
        val subtitleInk = inkOf("the subtitle")
        val screen = compose.onRoot().getUnclippedBoundsInRoot()
        if (mode == InputMode.CONTROLLER) {
            val label = compose.onNodeWithText(hint, useUnmergedTree = true).getUnclippedBoundsInRoot()
            // The bar's own ground, beside the words: the shade under the hints is part of it.
            readsOver("the hint", inkOf(hint), drawn(), label.right + 8.dp, label.top, screen.right, label.bottom)
        }
        bare = true
        val floor = drawn()
        readsOver("the subtitle", subtitleInk, floor, subtitle.left, subtitle.top, subtitle.right, subtitle.bottom)
        val m = X360Metrics.of(screen.right, screen.bottom)
        val tabs = m.canvasY + m.tabTop
        readsOver("an idle channel", X360Colors.channelIdle, floor, m.canvasX + m.margin, tabs, m.canvasX + m.canvasW - m.margin, tabs + m.tabSize * 1.6f)
        val corner = m.canvasY + m.profileTop
        readsOver("the line under the player's name", X360Colors.textSoft, floor, m.canvasX + m.canvasW * 0.6f, corner, m.canvasX + m.canvasW, corner + m.picSize)
    }

    @Test fun wordsReadOnTheFloorByTouch() = wordsReadOnTheFloor(InputMode.TOUCH)
    @Test fun wordsReadOnTheFloorByController() = wordsReadOnTheFloor(InputMode.CONTROLLER)
    @Test @Config(qualifiers = Phone.PORT) fun wordsReadOnTheFloorByTouchUpright() = wordsReadOnTheFloor(InputMode.TOUCH)
    @Test @Config(qualifiers = Phone.PORT) fun wordsReadOnTheFloorByControllerUpright() = wordsReadOnTheFloor(InputMode.CONTROLLER)
    @Test @Config(qualifiers = Phone.TABLET) fun wordsReadOnTheFloorOfATablet() = wordsReadOnTheFloor(InputMode.CONTROLLER)

    /** Navigation buttons under the bar lift it towards the lightest band of the floor. */
    @Test fun theHintsReadOverTheLightestBandOfTheFloor() {
        aa("a hint", XdColors.MetroController.fg, MetroFootShade.compositeOver(MetroFloorBottom))
    }

    /** Upright, the profile picker's hints fall on the palest band of its floor. */
    @Test fun thePickersHintsReadOverItsPaleFloor() {
        aa("a hint", X360Colors.text, MetroFootShade.compositeOver(Color(0xFF969698)))
    }

    @Test fun theCurrentChannelIsToldByMoreThanItsShade() {
        compose.app(InputMode.CONTROLLER) { X360Tabs(X360Metrics.of(914.dp, 411.dp), listOf("home", "games", "social"), 1, onTab = {}) }
        fun weight(text: String): FontWeight? {
            val layout = mutableListOf<TextLayoutResult>()
            compose.onNodeWithText(text).performSemanticsAction(SemanticsActions.GetTextLayoutResult) { it(layout) }
            return layout.single().layoutInput.style.fontWeight
        }
        assertEquals(FontWeight.SemiBold, weight("games"))
        for (idle in listOf("home", "social")) assertEquals(FontWeight.Normal, weight(idle))
    }

    /** At the system's largest font the line's words are twice as tall, whole, and the last line can still be reached. */
    private fun theLinesGrowToTwice(first: String, last: String, content: @Composable () -> Unit) {
        XdSkin.x360 = true
        var scale by mutableStateOf(1f)
        compose.app(InputMode.CONTROLLER) {
            CompositionLocalProvider(LocalDensity provides Density(LocalDensity.current.density, scale), content = content)
        }
        fun height() = compose.onNodeWithText(first, useUnmergedTree = true).getUnclippedBoundsInRoot().let { it.bottom - it.top }
        val normal = height()
        scale = 2f
        compose.waitForIdle()
        assertTrue("$normal to ${height()}", height() > normal * 1.9f)
        val end = compose.onNodeWithText(last, useUnmergedTree = true)
        end.performScrollTo().assertIsDisplayed()
        val layout = mutableListOf<TextLayoutResult>()
        end.performSemanticsAction(SemanticsActions.GetTextLayoutResult) { it(layout) }
        // Not hasVisualOverflow: it is also true of a whole text narrower than the room it was given.
        val laid = layout.single()
        val lastLine = laid.lineCount - 1
        assertTrue("$last is cut: ${laid.size}, ${laid.multiParagraph.height}",
            !laid.isLineEllipsized(lastLine) && !laid.multiParagraph.didExceedMaxLines && laid.getLineBottom(lastLine) <= laid.size.height + 1f &&
                (0..lastLine).all { laid.getLineRight(it) <= laid.size.width + 1f })
    }

    @Test fun theDashboardGuidesLinesGrowToTwice() {
        val tab = X360GuideTab("Games", (1..9).map { X360GuideItem("Line $it", XdIcons.gear, detail = "On") {} })
        theLinesGrowToTwice("Line 1", "Line 9") { X360Guide(X360Metrics.of(914.dp, 411.dp), "Player", "Online", listOf(tab), onClose = {}) }
    }

    @Test fun theSavedStatesLinesGrowToTwice() {
        val slots = (1..8).map { i ->
            SaveStateSlot(index = i, isQuickSlot = false, xsavFile = File("slot$i.xsav"), thumbnailFile = File("slot$i.jpg"), exists = false,
                fileSizeBytes = 0, fileLastModifiedMs = 0, hasThumbnail = false, thumbnailLastModifiedMs = 0, metadata = null,
                corruptHeader = false, titleMismatch = false)
        }
        fun name(i: Int) = Fixture.context.getString(R.string.savestate_slot_numbered, i)
        theLinesGrowToTwice(name(1), name(8)) {
            SaveStatesGuide(SaveStatesUiState(titleId = "4D5307E6", gameName = "Halo 3", slots = slots), controller = true, player = null,
                onSelectSlot = {}, onSection = {}, onSave = {}, onLoad = {}, onAskDelete = {}, onCancelConfirm = {}, onConfirm = {},
                onClose = {}, onColumnsChanged = {}, onUndo = {})
        }
    }

    private fun menu(guide: Boolean, onAction: (InGameAction) -> Unit) {
        val model = SampleMenu.model(art = null)
        val state = InGameMenuState(developer = false, guide = guide, page = InGamePage.CONTROLS).show(pause = true)
            .goTo(InGamePage.CONTROLS) // The Guide always opens on its session page.
        compose.app(InputMode.TOUCH) {
            InGameMenu(state = state, model = model, onPage = {}, onSelect = {}, onAction = onAction, onAdjust = { _, _ -> },
                onChoose = { _, _ -> }, onSet = { _, _ -> }, onLogChoice = {}, onQuitChoice = {},
                modifier = Modifier.fillMaxSize(), onDismiss = {}, highlightSelection = true, onOffered = {})
        }
    }

    /** The row is the switch, by name and with its state, and nothing inside it is a second one. */
    private fun aMenuSwitchIsOneNamedRow(guide: Boolean) {
        val pressed = mutableListOf<InGameAction>()
        menu(guide) { pressed += it }
        val title = Fixture.context.getString(R.string.menu_t_touch)
        val row = compose.onNode(hasText(title, substring = true, ignoreCase = true) and isToggleable())
        row.assertIsOn().assert(SemanticsMatcher.expectValue(SemanticsProperties.Role, Role.Switch))
        val nameless = compose.onAllNodes(isToggleable()).fetchSemanticsNodes()
            .count { it.config.getOrNull(SemanticsProperties.Text).isNullOrEmpty() }
        assertEquals("switches without a name", 0, nameless)
        row.performScrollTo().performSemanticsAction(SemanticsActions.OnClick)
        compose.waitForIdle()
        assertEquals(listOf(InGameAction.TOUCH_CONTROLS), pressed)
    }

    @Test fun aMenuSwitchIsOneNamedRowInTheStandardLook() = aMenuSwitchIsOneNamedRow(guide = false)

    @Test fun aMenuSwitchIsOneNamedRowIn360() {
        XdSkin.x360 = true
        aMenuSwitchIsOneNamedRow(guide = false)
    }

    @Test fun aMenuSwitchIsOneNamedRowInTheGuide() {
        XdSkin.x360 = true
        aMenuSwitchIsOneNamedRow(guide = true)
    }

    /** A finger's line: a button by name, 48 dp tall at least, that a screen reader can press. */
    private fun aButton(matcher: SemanticsMatcher, role: Role = Role.Button) =
        compose.onNode(matcher and hasClickAction()).assert(SemanticsMatcher.expectValue(SemanticsProperties.Role, role))

    private fun SemanticsNodeInteraction.press() {
        performSemanticsAction(SemanticsActions.OnClick)
        compose.waitForIdle()
    }

    /** A tap 20 dp away from the middle, outside what is drawn. */
    private fun SemanticsNodeInteraction.tapBeside(way: (Float) -> Offset) {
        performTouchInput {
            val to = center + way(20.dp.toPx())
            assertFalse("the tap falls on the drawing itself", to.x in 0f..width.toFloat() && to.y in 0f..height.toFloat())
            click(to)
        }
        compose.waitForIdle()
    }

    @Test fun theGuidesControlsAreNamedButtonsBigEnoughForAFinger() {
        XdSkin.x360 = true
        val did = mutableListOf<String>()
        val state = InGameMenuState(developer = false, guide = true, page = InGamePage.GRAPHICS).show(pause = true).goTo(InGamePage.GRAPHICS)
        compose.app(InputMode.TOUCH) {
            InGameMenu(state = state, model = SampleMenu.model(art = null), onPage = { did += "page $it" }, onSelect = {},
                onAction = { did += "action $it" }, onAdjust = { a, d -> did += "adjust $a $d" }, onChoose = { a, i -> did += "choose $a $i" },
                onSet = { _, _ -> }, onLogChoice = {}, onQuitChoice = {}, modifier = Modifier.fillMaxSize(), onDismiss = {},
                highlightSelection = true, onOffered = {})
        }
        fun text(id: Int) = Fixture.context.getString(id)
        aButton(hasText("FXAA")).assertHeightIsAtLeast(48.dp)
        aButton(hasText("Preencher"), Role.RadioButton).assertHeightIsAtLeast(48.dp).press()
        aButton(hasContentDescription(text(R.string.xd_step_previous)) and hasAnyAncestor(hasText("FXAA"))).press()
        aButton(hasContentDescription(text(R.string.xd_step_next)) and hasAnyAncestor(hasText("FXAA"))).press()
        aButton(hasText(Fixture.context.resources.getQuantityString(R.plurals.menu_saved_chip, 3, 3))).press()
        aButton(hasText(text(R.string.menu_continue), ignoreCase = true)).press()
        assertEquals(listOf("choose DISPLAY_MODE 1", "adjust ANTIALIASING -1", "adjust ANTIALIASING 1", "page SESSION", "action RESUME"), did)
        // Small as they are drawn, the arrows and the foot's buttons take a finger that lands within 48 dp of their middle.
        did.clear()
        aButton(hasContentDescription(text(R.string.xd_step_previous)) and hasAnyAncestor(hasText("FXAA"))).tapBeside { Offset(-it, 0f) }
        aButton(hasText(text(R.string.menu_continue), ignoreCase = true)).tapBeside { Offset(0f, it) }
        assertEquals(listOf("adjust ANTIALIASING -1", "action RESUME"), did)
    }

    /** Nine lines of 48 dp run past the blade on a phone: a bar down its edge says so, and the last one is reached. */
    @Test fun theDashboardGuideShowsThatItGoesOn() {
        XdSkin.x360 = true
        var lines by mutableStateOf(2)
        compose.app(InputMode.TOUCH) {
            val tab = X360GuideTab("Games", (1..lines).map { X360GuideItem("Line $it", XdIcons.gear) {} })
            X360Guide(X360Metrics.of(914.dp, 411.dp), "Player", "Online", listOf(tab), onClose = {})
        }
        // Beside the first line's words, near its right edge: where the bar's top is, whatever the line's own colour.
        fun edge(): List<Int> {
            val line = compose.onNodeWithText("Line 1").getUnclippedBoundsInRoot()
            val (shot, px) = drawn()
            val y = ((line.top + 10.dp).value * px).toInt()
            return ((line.right - 5.dp).value * px).toInt().rangeTo((line.right.value * px).toInt() - 1).map { shot.getPixel(it, y) }
        }
        assertEquals("nothing more to see, no bar", 1, edge().toSet().size)
        lines = 9
        compose.waitForIdle()
        assertTrue("the bar is drawn", edge().toSet().size > 1)
        compose.onNodeWithText("Line 9").performScrollTo().assertIsDisplayed()
    }

    @Test fun theDashboardGuidesLinesAndLegendAreButtonsForAFinger() {
        var pressed = 0
        val tab = X360GuideTab("Games", listOf(X360GuideItem("Line 1", XdIcons.gear) {}))
        var legend by mutableStateOf(false)
        compose.app(InputMode.TOUCH) {
            val m = X360Metrics.of(914.dp, 411.dp)
            if (legend) X360Legend(m, listOf(Triple("A", "Pick") { pressed++ }))
            else X360Guide(m, "Player", "Online", listOf(tab), onClose = {})
        }
        aButton(hasText("Line 1", ignoreCase = true)).assertHeightIsAtLeast(48.dp)
        legend = true
        compose.waitForIdle()
        aButton(hasText("Pick")).press()
        assertEquals(1, pressed)
    }

    /** The corner that clears a picture says what it does and to which one; a button that is off says so. */
    @Test fun theArtPagesClearCornerHasAName() {
        XdSkin.x360 = true
        var cleared = 0
        compose.app(InputMode.TOUCH) {
            val m = X360Metrics.of(914.dp, 411.dp)
            Column {
                PictureSlot(m, focused = false, label = "Cover", use = "", image = 1, icon = XdIcons.image, fill = ContentScale.Crop, height = 120.dp, width = 90.dp,
                    onTap = {}, onClear = { cleared++ })
                X360PageButton(m, "Restore", focused = false, enabled = false) {}
            }
        }
        aButton(hasContentDescription(Fixture.context.getString(R.string.x360_art_clear), substring = true) and hasContentDescription("Cover", substring = true)).press()
        assertEquals(1, cleared)
        compose.onNodeWithText("Restore").assertIsNotEnabled()
    }

    @Test fun theSavedStatesGuideLinesAndFootAreButtonsForAFinger() {
        XdSkin.x360 = true
        var closed = 0
        val slot = SaveStateSlot(index = 1, isQuickSlot = false, xsavFile = File("slot1.xsav"), thumbnailFile = File("slot1.jpg"), exists = false,
            fileSizeBytes = 0, fileLastModifiedMs = 0, hasThumbnail = false, thumbnailLastModifiedMs = 0, metadata = null,
            corruptHeader = false, titleMismatch = false)
        compose.app(InputMode.TOUCH) {
            SaveStatesGuide(SaveStatesUiState(titleId = "4D5307E6", gameName = "Halo 3", slots = listOf(slot)), controller = false, player = null,
                onSelectSlot = {}, onSection = {}, onSave = {}, onLoad = {}, onAskDelete = {}, onCancelConfirm = {}, onConfirm = {},
                onClose = { closed++ }, onColumnsChanged = {}, onUndo = {})
        }
        aButton(hasText(Fixture.context.getString(R.string.savestate_slot_numbered, 1), ignoreCase = true)).assertHeightIsAtLeast(48.dp)
        aButton(hasText(Fixture.context.getString(R.string.xd_close), ignoreCase = true)).press()
        assertEquals(1, closed)
    }

    @Test fun theHintsBarNeverCutsAHint() {
        XdSkin.x360 = true
        val labels = listOf("Selecionar", "Ajustar", "Categorias", "Guia Xbox", "Fechar")
        val buttons = listOf("A", "\u25C0/\u25B6", "LB/RB", "Y", "B")
        var width by mutableStateOf(900.dp)
        compose.app(InputMode.CONTROLLER) {
            Box(Modifier.testTag("bar").width(width)) { CHints(buttons.zip(labels) { b, l -> XdHint(b, l) }, scrim = false, height = 30.dp) }
        }
        fun shown(): List<String> {
            compose.waitForIdle()
            val bar = compose.onNodeWithTag("bar").getUnclippedBoundsInRoot()
            return labels.filter { label ->
                val hint = compose.onNode(hasText(label, ignoreCase = true), useUnmergedTree = true)
                // A hint left out is not placed; one that stays is inside the bar, whole.
                val on = runCatching { hint.assertIsDisplayed() }.isSuccess
                if (on) assertTrue("$label runs past the bar", hint.getUnclippedBoundsInRoot().right <= bar.right)
                on
            }
        }
        assertEquals(labels, shown())
        width = 330.dp
        val narrow = shown()
        assertTrue("$narrow", "Selecionar" in narrow && "Fechar" in narrow && "Ajustar" !in narrow)
    }

    @Test fun dashboardTypeFollowsTheFontSizeUpToACap() {
        var scale by mutableStateOf(1f)
        var drawn = 0f
        var inList = 0f
        compose.setContent {
            CompositionLocalProvider(LocalDensity provides Density(2f, scale)) {
                val size = x360Style(20.dp).fontSize
                val listSize = x360Style(20.dp, maxScale = X360_LIST_FONT_SCALE).fontSize
                with(LocalDensity.current) { drawn = size.toDp().value; inList = listSize.toDp().value }
            }
        }
        // The tiles stop at 1.3; what stands in a list that scrolls goes all the way.
        for ((system, tile, line) in listOf(Triple(1f, 20f, 20f), Triple(1.15f, 23f, 23f), Triple(1.3f, 26f, 26f), Triple(2f, 26f, 40f))) {
            compose.runOnIdle { scale = system }
            compose.waitForIdle()
            assertEquals("font scale $system", tile, drawn, 0.2f)
            assertEquals("font scale $system in a list", line, inList, 0.2f)
        }
    }

    @Test fun aQuickAccessTileSaysWhatItsActionIsNotWhereTheCursorIs() {
        val model = SampleMenu.model(art = null)
        val state = InGameMenuState(developer = false, guide = false, page = InGamePage.GRAPHICS)
            .show(pause = true).offer(model.values.keys).move(-1)
        compose.app(InputMode.CONTROLLER) {
            InGameMenu(state = state, model = model, onPage = {}, onSelect = {}, onAction = {}, onAdjust = { _, _ -> },
                onChoose = { _, _ -> }, onSet = { _, _ -> }, onLogChoice = {}, onQuitChoice = {},
                modifier = Modifier.fillMaxSize(), onDismiss = {}, highlightSelection = true, onOffered = {})
        }
        val noSelected = SemanticsMatcher.keyNotDefined(SemanticsProperties.Selected)
        compose.onNodeWithTag(quickDeckTag(InGameAction.HUD_PRESET))
            .assert(noSelected).assert(SemanticsMatcher.expectValue(DeckCursor, true))
            .assert(SemanticsMatcher.keyNotDefined(SemanticsProperties.ToggleableState))
        val on = model.values.getValue(InGameAction.SMART_30FPS_LOCK).on
        compose.onNodeWithTag(quickDeckTag(InGameAction.SMART_30FPS_LOCK))
            .assert(noSelected).assert(SemanticsMatcher.expectValue(DeckCursor, false))
            .assert(SemanticsMatcher.expectValue(SemanticsProperties.ToggleableState, ToggleableState(on)))
    }

    /** An open foldable, nearly square: the page gives the keyboard all its height and stays the portrait one, its field alive. */
    private fun theKeyboardKeepsThePage(mode: InputMode) {
        var keyboard by mutableStateOf(0.dp)
        var built = 0
        compose.app(mode) {
            Box(Modifier.size(340.dp, 380.dp)) {
                XdSectionedScreen(
                    title = "Hub", selected = "one", onSelect = {}, modifier = Modifier.padding(bottom = keyboard),
                    // As the multiplayer screen asks: by the window, which the keyboard does not change.
                    portraitPage = LocalConfiguration.current.let { XdLayout.phonePortrait(it.screenWidthDp.toFloat(), it.screenHeightDp.toFloat()) },
                    sections = listOf(XdSection("one", "One", XdIcons.wifi) {
                        remember { built++ }
                        Box(Modifier.testTag("page").fillMaxWidth().height(20.dp))
                    }),
                )
            }
        }
        assertEquals(1, built)
        keyboard = 160.dp
        compose.waitForIdle()
        compose.onNodeWithTag("page").assertExists()
        keyboard = 0.dp
        compose.waitForIdle()
        assertEquals("the page was built anew", 1, built)
    }

    @Test @Config(qualifiers = NEAR_SQUARE) fun theKeyboardKeepsThePortraitPage() = theKeyboardKeepsThePage(InputMode.TOUCH)

    @Test @Config(qualifiers = NEAR_SQUARE) fun theKeyboardKeepsThePortraitPageByController() = theKeyboardKeepsThePage(InputMode.CONTROLLER)

    @Test fun theEditorBarKnowsWhatItCovers() {
        assertTrue(underEditorBar(yFraction = 0.9f, height = 1000, barHeight = 250, reach = 80f))
        // Its centre is above the bar, its lower half is not.
        assertTrue(underEditorBar(yFraction = 0.7f, height = 1000, barHeight = 250, reach = 80f))
        assertFalse(underEditorBar(yFraction = 0.45f, height = 1000, barHeight = 250, reach = 80f))
        assertFalse(underEditorBar(yFraction = 0.9f, height = 1000, barHeight = 0, reach = 80f))
    }
}
