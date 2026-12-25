package xendroid.compose.screens

import android.os.Environment
import android.view.InputDevice
import android.view.KeyEvent as NativeKeyEvent
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.test.assertHeightIsAtLeast
import androidx.compose.ui.test.assertIsFocused
import androidx.compose.ui.test.assertIsNotFocused
import androidx.compose.ui.test.assertIsOff
import androidx.compose.ui.test.assertIsOn
import androidx.compose.ui.test.isFocused
import androidx.compose.ui.test.hasScrollToNodeAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performKeyPress
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performScrollToNode
import androidx.compose.ui.test.performSemanticsAction
import androidx.compose.ui.unit.dp
import androidx.test.ext.junit.runners.AndroidJUnit4
import java.io.File
import java.io.RandomAccessFile
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.AppContainer
import xendroid.compose.R
import xendroid.compose.core.ContentPaths
import xendroid.compose.settings.ConfigStore
import xendroid.compose.shots.FakeCore
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.shots.screen
import xendroid.compose.ui.content.ContentFolders
import xendroid.compose.ui.content.ContentManagerViewModel
import xendroid.compose.ui.content.ContentScreen
import xendroid.compose.ui.content.ContentSections
import xendroid.compose.ui.content.DirectState
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.XdSkin

/** "Use directly from here" on a content folder, by touch and by controller, in both looks. */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.LAND)
class LooseContentScreenTest {
    @get:Rule val compose = createComposeRule()

    @After fun standard() { XdSkin.x360 = false }

    private val tid = "4D5309C9"
    private fun text(id: Int) = Fixture.context.getString(id)

    private val folder get() =
        File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS), "Xbox DLC")

    private fun listed(): String? {
        val handle = ConfigStore(Fixture.context).openLiveSnapshot()
        return try { handle.getString("Storage", "content_loose_dirs") } finally { handle.closeDiscard() }
    }

    private fun pkg(path: String) {
        val file = File(folder, path).apply { parentFile!!.mkdirs() }
        RandomAccessFile(file, "rw").use { it.setLength(0xB000); it.write("CON ".toByteArray()) }
        FakeCore.headers[file.name] = FakeCore.header(tid, ContentPaths.DLC_CONTENT_TYPE, file.name, 1024)
    }

    /** A content folder with a DLC in it and one deeper than the core looks, on this game's screen. */
    private fun open(mode: InputMode): ContentManagerViewModel {
        pkg("PACK")
        pkg("a/b/c/DEEP")
        ContentFolders.add(Fixture.context, folder.absolutePath)
        val vm = AppContainer(Fixture.context).gameContentManagerViewModelFactory(tid).create(ContentManagerViewModel::class.java)
        compose.app(mode, keys = mode == InputMode.CONTROLLER) {
            ContentScreen(vm, onBack = {}, titleId = tid, initialSection = ContentSections.INSTALL)
        }
        await { vm.found.value != null }
        return vm
    }

    private fun await(done: () -> Boolean) {
        Fixture.settleUntil(done = done)
        compose.waitForIdle()
        assertTrue(done())
    }

    private fun toggle() = compose.onNodeWithText(text(R.string.loose_switch))

    /** The list builds its lines as they are reached, so what is far down is scrolled to first. */
    private fun reach(label: String) {
        compose.onNode(hasScrollToNodeAction()).performScrollToNode(hasText(label))
        compose.onNodeWithText(label).assertExists()
    }

    private fun inUse(vm: ContentManagerViewModel) = vm.direct.value.states[File(folder, "PACK").absolutePath] == DirectState.IN_USE

    private fun assertOn(vm: ContentManagerViewModel) {
        await { inUse(vm) }
        assertEquals(folder.absolutePath, listed())
        toggle().assertIsOn()
        for (label in listOf(R.string.loose_in_use, R.string.loose_too_deep, R.string.loose_install_copy)) reach(text(label))
        reach(text(R.string.loose_switch))
    }

    private fun assertOff(vm: ContentManagerViewModel) {
        await { vm.direct.value.states.isEmpty() && listed().isNullOrEmpty() }
        reach("PACK")
        compose.onNodeWithText(text(R.string.loose_in_use)).assertDoesNotExist()
    }

    private fun byTouch(shot: String) {
        val vm = open(InputMode.TOUCH)
        toggle().assertIsOff()
        toggle().assertHeightIsAtLeast(48.dp)
        toggle().performScrollTo().performClick()
        assertOn(vm)
        compose.screen("conteudo/$shot")
        toggle().performScrollTo().performClick()
        assertOff(vm)
    }

    @Test fun switchesByTouch() = byTouch("padrao-paisagem")

    @Test @Config(qualifiers = Phone.PORT) fun switchesByTouchUpright() = byTouch("padrao-retrato")

    @Test fun switchesByTouchInTheXbox360Look() {
        XdSkin.x360 = true
        byTouch("x360-paisagem")
    }

    private fun press(code: Int) {
        fun key(action: Int) = KeyEvent(NativeKeyEvent(0L, 0L, action, code, 0, 0, 7, 0, 0, InputDevice.SOURCE_GAMEPAD))
        compose.onNode(isFocused()).performKeyPress(key(NativeKeyEvent.ACTION_DOWN))
        compose.onNode(isFocused()).performKeyPress(key(NativeKeyEvent.ACTION_UP))
        compose.waitForIdle()
    }

    private fun byController() {
        val vm = open(InputMode.CONTROLLER)
        toggle().performSemanticsAction(SemanticsActions.RequestFocus)
        compose.waitForIdle()
        toggle().assertIsFocused()
        // The D-pad leaves the row and comes back to it.
        press(NativeKeyEvent.KEYCODE_DPAD_UP)
        toggle().assertIsNotFocused()
        press(NativeKeyEvent.KEYCODE_DPAD_DOWN)
        toggle().assertIsFocused()
        press(NativeKeyEvent.KEYCODE_DPAD_CENTER)
        assertOn(vm)
    }

    @Test fun switchesByController() = byController()

    @Test fun switchesByControllerInTheXbox360Look() {
        XdSkin.x360 = true
        byController()
    }

    @Test fun removingTheFolderTakesItOffTheCoresList() {
        val vm = open(InputMode.TOUCH)
        toggle().performScrollTo().performClick()
        await { inUse(vm) }
        compose.onNodeWithContentDescription(text(R.string.common_remove)).performScrollTo().performClick()
        await { listed().isNullOrEmpty() && ContentFolders.read(Fixture.context).isEmpty() }
    }

    @Test fun aGameWithItsOwnListSaysTheSwitchDoesNotReachIt() {
        ConfigStore(Fixture.context).perGameConfigFile(tid).apply { parentFile!!.mkdirs() }
            .writeText("[Storage]\ncontent_loose_dirs = \"/storage/emulated/0/other\"\n")
        val vm = open(InputMode.TOUCH)
        await { vm.direct.value.ownList }
        compose.onNodeWithText(text(R.string.loose_own_list)).assertExists()
        toggle().performScrollTo().performClick()
        await { vm.direct.value.folders.isNotEmpty() }
        // The game's list wins: nothing of this folder is in use for it.
        reach("PACK")
        compose.onNodeWithText(text(R.string.loose_in_use)).assertDoesNotExist()
    }
}
