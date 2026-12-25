package xendroid.compose.screens

import android.graphics.BitmapFactory
import android.view.KeyEvent as NativeKeyEvent
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.compositeOver
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.SemanticsNodeInteraction
import androidx.compose.ui.test.assertIsFocused
import androidx.compose.ui.test.assertIsNotFocused
import androidx.compose.ui.test.hasAnyAncestor
import androidx.compose.ui.test.hasClickAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.isDialog
import androidx.compose.ui.test.isEnabled
import androidx.compose.ui.test.isFocused
import androidx.compose.ui.test.isSelected
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onLast
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performKeyPress
import androidx.compose.ui.unit.Density
import androidx.test.ext.junit.runners.AndroidJUnit4
import com.github.takahirom.roborazzi.ExperimentalRoborazziApi
import com.github.takahirom.roborazzi.RoborazziOptions
import com.github.takahirom.roborazzi.RoborazziTaskType
import com.github.takahirom.roborazzi.captureRoboImage
import java.io.File
import kotlin.math.abs
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.R
import xendroid.compose.core.P2pPeerStatus
import xendroid.compose.core.P2pStatusSnapshot
import xendroid.compose.data.KeymapStore
import xendroid.compose.savestate.SaveStateOpStatus
import xendroid.compose.savestate.SaveStateRepository
import xendroid.compose.savestate.SaveStateSlot
import xendroid.compose.savestate.SaveStatesSection
import xendroid.compose.savestate.SaveStatesUiState
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.ingame.InGameMultiplayerOverlay
import xendroid.compose.ui.ingame.SaveStatesOverlay
import xendroid.compose.ui.keymap.KeymapScreen
import xendroid.compose.ui.keymap.KeymapViewModel

/**
 * The save states screens and the in-game multiplayer panel with a controller. The host turns the pad into
 * [SaveStatesUiState] calls, so the save states cases make those calls; the panel's focus is Compose's, walked
 * with keys (its B is the host's BackHandler).
 */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.LAND)
class PadFocusTest {
    @get:Rule val compose = createComposeRule()

    @After fun standard() { XdSkin.x360 = false }

    private enum class Look(val x360: Boolean, val guide: Boolean) { STANDARD(false, false), METRO(true, false), GUIDE(true, true) }

    private var state by mutableStateOf(SaveStatesUiState())
    private var busy by mutableStateOf(false)
    private var columns = 0
    private var edge = Color.Unspecified
    private var fill = Color.Unspecified
    private val done = mutableListOf<String>()

    private fun text(id: Int) = Fixture.context.getString(id)

    private fun label(index: Int) =
        if (index == SaveStateRepository.QUICK_SLOT_INDEX) text(R.string.savestate_slot_quick)
        else Fixture.context.getString(R.string.savestate_slot_numbered, index)

    private val last = SaveStateRepository.SLOT_COUNT - 1

    // Only the last slot holds a state.
    private fun slot(index: Int) = SaveStateSlot(
        index = index, isQuickSlot = index == SaveStateRepository.QUICK_SLOT_INDEX, xsavFile = File("slot$index.xsav"),
        thumbnailFile = File("slot$index.jpg"), exists = index == last, fileSizeBytes = if (index == last) 1024 else 0,
        fileLastModifiedMs = 0, hasThumbnail = false, thumbnailLastModifiedMs = 0, metadata = null, corruptHeader = false,
        titleMismatch = false,
    )

    private fun saves(look: Look, selected: Int = 0, fontScale: Float = 1f) {
        XdSkin.x360 = look.x360
        state = SaveStatesUiState(titleId = "4D5307E6", gameName = "Halo 3", slots = List(SaveStateRepository.SLOT_COUNT, ::slot),
            selectedSlot = selected, canSaveStatus = SaveStateOpStatus.OK)
        compose.app(InputMode.CONTROLLER) {
            val c = Xd.colors
            edge = c.acc
            fill = c.acc.copy(alpha = 0.16f).compositeOver(c.solid(c.s1))
            CompositionLocalProvider(LocalDensity provides Density(LocalDensity.current.density, fontScale)) {
                SaveStatesOverlay(
                    state, onSelectSlot = { state = state.selectSlot(it) }, onSection = { state = state.showSection(it) },
                    onSave = { done += "save ${state.selectedSlot}" }, onLoad = { done += "load ${state.selectedSlot}" },
                    onAskDelete = { state = state.askDeleteSelected() }, onCancelConfirm = { state = state.cancelConfirm() },
                    onConfirm = {}, onClose = { done += "close" }, onColumnsChanged = { columns = it }, onUndo = {},
                    guide = look.guide,
                )
            }
        }
    }

    private fun drive(step: SaveStatesUiState.() -> SaveStatesUiState) {
        compose.runOnIdle { state = state.step() }
        compose.waitForIdle()
    }

    private fun chosen(index: Int): SemanticsNodeInteraction =
        compose.onNode(isSelected() and hasText(label(index), ignoreCase = true))

    /** Most of the chosen slot is inside its list: the bounds are what the scroll leaves of it. */
    private fun assertOnScreen(index: Int) {
        val node = chosen(index).fetchSemanticsNode()
        val visible = node.boundsInRoot.height
        assertTrue("slot $index: $visible of ${node.size.height} px on screen", visible >= node.size.height * 0.75f)
    }

    // A hint of the bar or the button it stands for: the standard look keeps a button that cannot act, disabled.
    private fun hint(id: Int) = compose.onAllNodes(hasText(text(id), ignoreCase = true) and hasClickAction() and isEnabled())

    private fun walk(look: Look, expected: Int) {
        saves(look)
        assertEquals(expected, columns)
        assertOnScreen(0)
        repeat(SaveStateRepository.SLOT_COUNT) {
            drive { moveGrid(0, 1, columns) }
            assertOnScreen(state.selectedSlot)
        }
        assertEquals(last / columns * columns, state.selectedSlot)
        repeat(columns - 1) {
            drive { moveGrid(1, 0, columns) }
            assertOnScreen(state.selectedSlot)
        }
        assertEquals(last, state.selectedSlot)

        // A saves where states are saved.
        hint(R.string.savestate_hint_save).onLast().performClick()
        compose.waitForIdle()
        assertEquals("save $last", done.last())

        // B steps back out of the question, then out of the screen.
        drive { askDeleteSelected() }
        compose.onNodeWithText(text(R.string.savestate_delete_body)).assertExists()
        drive { cancelConfirm() }
        compose.onNodeWithText(text(R.string.savestate_delete_body)).assertDoesNotExist()
        assertOnScreen(last)

        // LB / RB: the other section loads, and only a slot with a state offers it.
        drive { showSection(SaveStatesSection.LOAD) }
        hint(R.string.savestate_hint_load).onLast().performClick()
        compose.waitForIdle()
        assertEquals("load $last", done.last())
        drive { moveGrid(0, -1, columns) }
        assertOnScreen(state.selectedSlot)
        assertTrue(hint(R.string.savestate_hint_load).fetchSemanticsNodes().isEmpty())

        hint(R.string.xd_hint_back).onLast().performClick()
        compose.waitForIdle()
        assertEquals("close", done.last())
    }

    @Test fun savesStandardLandscape() = walk(Look.STANDARD, 3)
    @Test fun savesMetroLandscape() = walk(Look.METRO, 1)
    @Test fun savesGuideLandscape() = walk(Look.GUIDE, 1)
    @Config(qualifiers = Phone.PORT) @Test fun savesStandardPortrait() = walk(Look.STANDARD, 2)
    @Config(qualifiers = Phone.PORT) @Test fun savesMetroPortrait() = walk(Look.METRO, 1)
    @Config(qualifiers = Phone.PORT) @Test fun savesGuidePortrait() = walk(Look.GUIDE, 1)

    /** With the clock held, no scroll run after the first frame can have moved the list. */
    private fun opensAtTheChosenSlot(look: Look, fontScale: Float = 1f) {
        compose.mainClock.autoAdvance = false
        saves(look, selected = last, fontScale = fontScale)
        assertOnScreen(last)
    }

    @Test fun opensAtTheChosenSlotStandard() = opensAtTheChosenSlot(Look.STANDARD)
    @Test fun opensAtTheChosenSlotMetro() = opensAtTheChosenSlot(Look.METRO)
    // At 1x the Guide's six lines fit.
    @Test fun opensAtTheChosenSlotGuide() = opensAtTheChosenSlot(Look.GUIDE, fontScale = 2f)

    private fun comesBackFromTheQuestionAtTheChosenSlot(look: Look) {
        saves(look, selected = last, fontScale = 2f)
        drive { askDeleteSelected() }
        drive { cancelConfirm() }
        assertOnScreen(last)
    }

    @Test fun comesBackFromTheQuestionMetro() = comesBackFromTheQuestionAtTheChosenSlot(Look.METRO)
    @Test fun comesBackFromTheQuestionGuide() = comesBackFromTheQuestionAtTheChosenSlot(Look.GUIDE)

    @OptIn(ExperimentalRoborazziApi::class)
    @Test fun theChosenCardOfTheSecondRowIsDrawnWithItsFillAndEdge() {
        saves(Look.STANDARD, selected = 3)
        assertOnScreen(3)
        val card = chosen(3).fetchSemanticsNode().boundsInRoot
        val file = File.createTempFile("saves", ".png")
        try {
            compose.onRoot().captureRoboImage(file.absolutePath, RoborazziOptions(taskType = RoborazziTaskType.Record))
            val picture = BitmapFactory.decodeFile(file.absolutePath)
            val scale = picture.width / compose.onRoot().fetchSemanticsNode().size.width.toFloat()
            fun at(x: Float) = Color(picture.getPixel((x * scale).toInt(), (card.center.y * scale).toInt()))
            fun assertColor(what: String, expected: Color, actual: Color) = assertTrue("$what: $actual, not $expected",
                abs(expected.red - actual.red) < 0.06f && abs(expected.green - actual.green) < 0.06f &&
                    abs(expected.blue - actual.blue) < 0.06f)
            // The edge is 2 dp (3 px here); the card's padding, past it, shows the fill.
            assertColor("edge", edge, at(card.left + 1f))
            assertColor("fill", fill, at(card.left + 5f))
        } finally { file.delete() }
    }

    private fun panel(x360: Boolean, touchMode: Boolean = false) {
        XdSkin.x360 = x360
        val peer = P2pPeerStatus("10.0.0.2", "connected", "local", "remote", 0, 0)
        val status = P2pStatusSnapshot(active = true, role = "host", virtualIp = "10.0.0.1", portOffset = 0, injectorPort = 0,
            peers = listOf(peer))
        val overlay = @Composable {
            InGameMultiplayerOverlay(
                p2pStatus = status, netplayStatus = null, generatedInvite = null, workerSummary = null, busy = busy,
                feedbackMessage = null, feedbackIsError = false, onCreateOffer = { done += "offer" }, onApplyToken = {},
                onRemovePeer = { done += "remove $it" }, onResetP2p = {}, onRefreshStatus = {}, onClose = { done += "close" },
            )
        }
        compose.app(InputMode.CONTROLLER, keys = !touchMode, touchMode = touchMode) { overlay() }
        compose.waitForIdle()
    }

    private fun press(code: Int) {
        for (action in listOf(NativeKeyEvent.ACTION_DOWN, NativeKeyEvent.ACTION_UP)) {
            compose.onNode(isFocused(), useUnmergedTree = true).performKeyPress(KeyEvent(NativeKeyEvent(action, code)))
        }
        compose.waitForIdle()
    }

    private fun downTo(id: Int) {
        val wanted = isFocused() and hasText(text(id), ignoreCase = true)
        var steps = 0
        while (compose.onAllNodes(wanted).fetchSemanticsNodes().isEmpty() && steps++ < 4) press(NativeKeyEvent.KEYCODE_DPAD_DOWN)
        compose.onNode(wanted).assertExists()
    }

    private fun walkThePanel(x360: Boolean) {
        panel(x360)
        compose.onNodeWithText(text(R.string.mp_p2p_generate_offer)).assertIsFocused()
        press(NativeKeyEvent.KEYCODE_DPAD_CENTER)
        assertEquals("offer", done.last())
        downTo(R.string.mp_p2p_paste_code)
        downTo(R.string.mp_p2p_disconnect_peer)
        press(NativeKeyEvent.KEYCODE_DPAD_CENTER)
        assertEquals("remove 10.0.0.2", done.last())
    }

    @Test fun panelStandardLandscape() = walkThePanel(x360 = false)
    @Test fun panel360Landscape() = walkThePanel(x360 = true)
    @Config(qualifiers = Phone.PORT) @Test fun panelStandardPortrait() = walkThePanel(x360 = false)
    @Config(qualifiers = Phone.PORT) @Test fun panel360Portrait() = walkThePanel(x360 = true)

    /** In a game the host reads the D-pad, so the window is still in touch mode when the panel comes up. */
    @Test fun thePanelTakesTheControllerOutOfTouchMode() {
        panel(x360 = false, touchMode = true)
        compose.onNodeWithText(text(R.string.mp_p2p_generate_offer)).assertIsFocused()
        press(NativeKeyEvent.KEYCODE_DPAD_CENTER)
        assertEquals("offer", done.last())
    }

    @Test fun theKeyMapOverAGameTakesTheController() = keyMapOverAGame(x360 = false)

    @Test fun theKeyMapOverAGameTakesTheControllerInTheMetroLook() = keyMapOverAGame(x360 = true)

    /** The first button's row has the focus as the screen comes up, and the D-pad walks the list from there. */
    private fun keyMapOverAGame(x360: Boolean) {
        XdSkin.x360 = x360
        val vm = KeymapViewModel(KeymapStore(Fixture.context))
        compose.app(InputMode.CONTROLLER, touchMode = true) { KeymapScreen(vm, onBack = {}, inGame = true) }
        Fixture.settle(40)
        compose.waitForIdle()
        fun rowText() = compose.onNode(isFocused()).fetchSemanticsNode().config[SemanticsProperties.Text].map { it.text }
        val row = rowText()
        assertEquals(2, row.size)
        press(NativeKeyEvent.KEYCODE_DPAD_DOWN)
        assertTrue("$row", rowText().size == 2 && rowText() != row)
        // The confirm button given to this one: the sheet goes away only once it is let go, or the row opens it again.
        press(NativeKeyEvent.KEYCODE_DPAD_CENTER)
        val sheet = compose.onNode(isFocused() and hasAnyAncestor(isDialog()), useUnmergedTree = true)
        fun send(action: Int) {
            sheet.performKeyPress(KeyEvent(NativeKeyEvent(action, NativeKeyEvent.KEYCODE_BUTTON_A)))
            compose.waitForIdle()
        }
        send(NativeKeyEvent.ACTION_DOWN)
        sheet.assertExists()
        send(NativeKeyEvent.ACTION_UP)
        sheet.assertDoesNotExist()
        // Written to the store and read back from it.
        for (i in 1..40) {
            if (rowText()[1].startsWith("BUTTON_A")) break
            Fixture.settle(5)
            compose.waitForIdle()
        }
        assertTrue(rowText().toString(), rowText()[1].startsWith("BUTTON_A"))
    }

    @Test fun theOfferGetsTheControllerBackOnceItIsMade() {
        panel(x360 = false)
        busy = true
        compose.waitForIdle()
        compose.onNodeWithContentDescription(text(R.string.xd_close)).assertIsFocused()
        busy = false
        compose.waitForIdle()
        compose.onNodeWithText(text(R.string.mp_p2p_generate_offer)).assertIsFocused()
    }

    @Test fun aPlayerWhoMovedOnKeepsTheirPlace() {
        busy = true
        panel(x360 = false)
        press(NativeKeyEvent.KEYCODE_DPAD_DOWN)
        compose.onNodeWithContentDescription(text(R.string.xd_close)).assertIsNotFocused()
        busy = false
        compose.waitForIdle()
        compose.onNodeWithText(text(R.string.mp_p2p_generate_offer)).assertIsNotFocused()
        compose.onNodeWithContentDescription(text(R.string.xd_close)).assertIsNotFocused()
        compose.onNode(isFocused(), useUnmergedTree = true).assertExists()
    }

    @Test fun aBusyPanelKeepsTheControllerOnClose() {
        busy = true
        panel(x360 = false)
        compose.onNodeWithContentDescription(text(R.string.xd_close)).assertIsFocused()
        press(NativeKeyEvent.KEYCODE_DPAD_CENTER)
        assertEquals("close", done.last())
    }

    @Test fun theControllerStaysSomewhereWhenTheOfferStartsWorking() {
        panel(x360 = false)
        busy = true
        compose.waitForIdle()
        compose.onNodeWithContentDescription(text(R.string.xd_close)).assertIsFocused()
    }
}
