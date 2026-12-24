package xendroid.compose.screens

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.test.ext.junit.runners.AndroidJUnit4
import java.io.File
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.R
import xendroid.compose.savestate.SaveStateOpStatus
import xendroid.compose.savestate.SaveStateSlot
import xendroid.compose.savestate.SaveStatesSection
import xendroid.compose.savestate.SaveStatesUiState
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.ingame.SaveStatesOverlay

/** The Xbox 360 Experience's save states page by touch: every action has a button, as in the standard look. */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.LAND)
class SaveStatesTouchTest {
    @get:Rule val compose = createComposeRule()

    @Before fun x360() { XdSkin.x360 = true }
    @After fun standard() { XdSkin.x360 = false }

    private val done = mutableListOf<String>()

    private fun slot(index: Int, exists: Boolean) = SaveStateSlot(
        index = index, isQuickSlot = false, xsavFile = File("slot$index.xsav"), thumbnailFile = File("slot$index.jpg"),
        exists = exists, fileSizeBytes = if (exists) 1024 else 0, fileLastModifiedMs = 0, hasThumbnail = false,
        thumbnailLastModifiedMs = 0, metadata = null, corruptHeader = false, titleMismatch = false,
    )

    private fun page() {
        var state by mutableStateOf(SaveStatesUiState(titleId = "4D5307E6", gameName = "Halo 3",
            slots = listOf(slot(0, exists = false), slot(1, exists = true)), canSaveStatus = SaveStateOpStatus.OK))
        compose.app(InputMode.TOUCH) {
            SaveStatesOverlay(
                state, onSelectSlot = { state = state.selectSlot(it) }, onSection = { state = state.showSection(it) },
                onSave = { done += "save ${state.selectedSlot}" }, onLoad = { done += "load ${state.selectedSlot}" },
                onAskDelete = { state = state.askDeleteSelected() }, onCancelConfirm = {},
                onConfirm = { done += "confirm ${state.confirm?.kind}" }, onClose = { done += "close" }, onColumnsChanged = {}, onUndo = {},
            )
        }
    }

    private fun text(id: Int) = Fixture.context.getString(id)
    private val slotOne get() = Fixture.context.getString(R.string.savestate_slot_numbered, 1)
    private fun tap(label: String) { compose.onNodeWithText(label).performClick(); compose.waitForIdle() }

    @Test fun savesAndDeletesByTouch() {
        page()
        compose.onNodeWithText(text(R.string.savestate_action_delete)).assertIsNotEnabled()
        tap(text(R.string.savestate_action_save))
        assertEquals(listOf("save 0"), done)
        tap(slotOne)
        tap(text(R.string.savestate_action_delete))
        assertTrue("the question is up", compose.onAllNodesWithText(text(R.string.menu_cancel)).fetchSemanticsNodes().isNotEmpty())
        tap(text(R.string.savestate_action_delete))
        assertEquals("confirm DELETE", done.last())
    }

    @Test fun loadsByTouch() {
        page()
        // The skin writes its headings in lower case.
        tap(text(R.string.savestate_load_title).lowercase())
        compose.onNodeWithText(text(R.string.savestate_action_load)).assertIsNotEnabled()
        tap(slotOne)
        tap(text(R.string.savestate_action_load))
        assertEquals(listOf("load 1"), done)
    }
}
