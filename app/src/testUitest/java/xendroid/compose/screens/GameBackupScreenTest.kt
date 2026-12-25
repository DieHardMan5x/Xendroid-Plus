package xendroid.compose.screens

import android.content.ContentProvider
import android.content.ContentValues
import android.database.Cursor
import android.net.Uri
import android.os.Looper
import android.os.ParcelFileDescriptor
import android.view.InputDevice
import android.view.KeyEvent as NativeKeyEvent
import androidx.compose.foundation.layout.Column
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.test.assertHeightIsAtLeast
import androidx.compose.ui.test.assertIsFocused
import androidx.compose.ui.test.isFocused
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performKeyPress
import androidx.compose.ui.unit.dp
import androidx.test.ext.junit.runners.AndroidJUnit4
import java.io.File
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Robolectric
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.R
import xendroid.compose.bundle.DataBundle
import xendroid.compose.bundle.DataBundleIo
import xendroid.compose.core.ContentPaths
import xendroid.compose.core.StorageAccess
import xendroid.compose.gamepad.ControlLayoutDto
import xendroid.compose.gamepad.OrientationLayoutDto
import xendroid.compose.gamepad.TitleLayoutDto
import xendroid.compose.saves.BackupDocument
import xendroid.compose.saves.BackupFailure
import xendroid.compose.settings.ConfigStore
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.SampleLibrary
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.shots.screen
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.library.CoverArt
import xendroid.compose.ui.saves.DevicePortableEnvironment
import xendroid.compose.ui.saves.GameBackupCard
import xendroid.compose.ui.saves.GameBackupViewModel
import xendroid.compose.ui.saves.SaveManagerViewModel
import xendroid.compose.ui.x360.X360GameDetail

/**
 * The whole-game backup through its card and the Xbox 360 game page, on the device's real stores
 * (settings folder, shared layout store, content folder), by touch and by controller.
 */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.LAND)
class GameBackupScreenTest {
    @get:Rule val compose = createComposeRule()

    @After fun standard() { XdSkin.x360 = false }

    private val tid = "4D5309C9"
    private fun text(id: Int) = Fixture.context.getString(id)
    private val save get() = File(ContentPaths.contentRoot(), "${Fixture.P1}/$tid/00000001/slot/save.dat")
    private val config get() = ConfigStore(Fixture.context).perGameConfigFile(tid)
    /** Read off the main thread, as the app does: the layout store is never awaited on it. */
    private val layout: String?
        get() {
            var own: String? = null
            Fixture.io { own = DevicePortableEnvironment.create().touch.read(tid) }
            return own
        }

    private fun layoutAt(x: Float) {
        val own = TitleLayoutDto(landscape = OrientationLayoutDto(listOf(ControlLayoutDto("A", x, 0.5f))))
        Fixture.io {
            xendroid.compose.gamepad.GamepadLayoutStore(Fixture.context).update { it.copy(titles = it.titles + (tid to own)) }
        }
    }

    private fun world(value: String, x: Float) {
        save.parentFile!!.mkdirs()
        save.writeText("save $value")
        config.parentFile!!.mkdirs()
        config.writeText("[GPU]\ndraw_resolution_scale_x = $value\n")
        layoutAt(x)
    }

    private fun await(vm: GameBackupViewModel, wanted: (GameBackupViewModel.State) -> Boolean) {
        Fixture.settleUntil { wanted(vm.state.value) }
        compose.waitForIdle()
        assertTrue("state is ${vm.state.value}", wanted(vm.state.value))
    }

    /** A backup of the first state, then the device moves on and the backup is picked for restore. */
    private fun reviewing(mode: InputMode): GameBackupViewModel {
        world("1", 0.1f)
        val vm = GameBackupViewModel(Fixture.context, tid)
        compose.app(mode, keys = mode == InputMode.CONTROLLER) { Column { GameBackupCard(vm, "Forza Horizon") } }
        compose.onNodeWithText(text(R.string.game_backup_make)).assertExists()
        val archive = File(Fixture.context.cacheDir, "picked.zip")
        vm.export(Uri.fromFile(archive))
        await(vm) { it !is GameBackupViewModel.State.Busy }
        assertTrue(archive.length() > 0)
        world("2", 0.9f)
        vm.import(Uri.fromFile(archive))
        await(vm) { it is GameBackupViewModel.State.Review }
        compose.onNodeWithText(text(R.string.game_backup_item_saves)).assertExists()
        compose.onNodeWithText(text(R.string.game_backup_item_settings)).assertExists()
        compose.onNodeWithText(text(R.string.game_backup_item_touch)).assertExists()
        return vm
    }

    private fun assertState(value: String, x: Float) {
        assertEquals("save $value", save.readText())
        assertEquals("[GPU]\ndraw_resolution_scale_x = $value\n", config.readText())
        val own = layout.orEmpty()
        assertTrue(own, own.contains("\"x\":$x"))
    }

    private fun restoreAndUndoByTouch(shot: String) {
        val vm = reviewing(InputMode.TOUCH)
        compose.screen("backup/$shot-revisao")
        compose.onNodeWithText(text(R.string.game_backup_apply)).performClick()
        await(vm) { it == GameBackupViewModel.State.Restored }
        compose.screen("backup/$shot-restaurado")
        assertState("1", 0.1f)
        compose.onAllNodes(androidx.compose.ui.test.hasText(text(R.string.game_backup_undo)))[1].performClick()
        await(vm) { it == GameBackupViewModel.State.Idle }
        assertState("2", 0.9f)
    }

    @Test fun restoresAndUndoesByTouch() = restoreAndUndoByTouch("padrao-paisagem")

    @Test @Config(qualifiers = Phone.PORT) fun restoresAndUndoesByTouchUpright() = restoreAndUndoByTouch("padrao-retrato")

    @Test fun restoresAndUndoesByTouchInTheXbox360Look() {
        XdSkin.x360 = true
        restoreAndUndoByTouch("x360-paisagem")
    }

    /** The older backup picked as the destination is only at risk once this one starts to be written. */
    @Test fun aBackupThatCannotStartKeepsTheOlderOne() {
        world("1", 0.1f)
        val older = File(Fixture.context.cacheDir, "older.zip").apply { writeText("a good backup") }
        val created = File(Fixture.context.cacheDir, "created.zip").apply { writeText("") }
        var onMain = false
        val vm = GameBackupViewModel(Fixture.context, tid, document = { uri ->
            val file = File(uri.path!!)
            BackupDocument({ file.outputStream() }, { file.inputStream() },
                { onMain = Looper.myLooper() == Looper.getMainLooper(); file.delete() })
        })
        StorageAccess.acquire().use {
            for (file in listOf(older, created)) {
                vm.export(Uri.fromFile(file))
                await(vm) { it == GameBackupViewModel.State.Failed(R.string.game_backup_in_use) }
                vm.dismiss()
            }
        }
        assertEquals("a good backup", older.readText())
        assertFalse(created.exists())
        assertFalse(onMain)
    }

    @Test fun undoIsOfferedAgainWhenTheGameIsReopened() {
        val vm = reviewing(InputMode.TOUCH)
        compose.onNodeWithText(text(R.string.game_backup_apply)).performClick()
        await(vm) { it == GameBackupViewModel.State.Restored }
        val reopened = GameBackupViewModel(Fixture.context, tid)
        reopened.refresh()
        Fixture.settleUntil { reopened.receipt.value != null }
        reopened.undo()
        await(reopened) { it == GameBackupViewModel.State.Undone }
        assertState("2", 0.9f)
    }

    @Test fun aFileThatIsNoBackupIsRefusedInTheAppsLanguage() {
        world("1", 0.1f)
        val vm = GameBackupViewModel(Fixture.context, tid)
        compose.app(InputMode.TOUCH) { Column { GameBackupCard(vm, "Forza Horizon") } }
        val photo = File(Fixture.context.cacheDir, "photo.zip").apply { writeText("not a zip") }
        vm.import(Uri.fromFile(photo))
        await(vm) { it is GameBackupViewModel.State.Failed }
        compose.onNodeWithText(text(R.string.game_backup_not_a_backup)).assertExists()
        // Every failure has its own text, the one nobody foresaw included.
        val texts = BackupFailure.entries.map { GameBackupViewModel.textOf(it) } + GameBackupViewModel.textOf(null)
        assertEquals(texts.size, texts.toSet().size)
    }

    /** Without a receipt the button would do nothing, so neither the card nor the sheet shows it. */
    @Test fun theUndoButtonGoesAwayWithTheReceipt() {
        val vm = reviewing(InputMode.TOUCH)
        compose.onNodeWithText(text(R.string.game_backup_apply)).performClick()
        await(vm) { it == GameBackupViewModel.State.Restored }
        save.writeText("played")
        vm.refresh()
        Fixture.settleUntil { vm.receipt.value == null }
        compose.waitForIdle()
        compose.onNodeWithText(text(R.string.game_backup_restored)).assertExists()
        compose.onNodeWithText(text(R.string.game_backup_undo)).assertDoesNotExist()
    }

    /** The saves screen says where a whole-game backup is restored, instead of calling it damaged. */
    @Test fun theSavesScreenSendsAWholeGameBackupToTheGamePage() {
        world("1", 0.1f)
        val whole = GameBackupViewModel(Fixture.context, tid)
        val archive = File(Fixture.context.cacheDir, "whole.zip")
        whole.export(Uri.fromFile(archive))
        Fixture.settleUntil { whole.state.value == GameBackupViewModel.State.Exported }
        val saves = SaveManagerViewModel(Fixture.context, tid)
        saves.import(Uri.fromFile(archive))
        Fixture.settleUntil { saves.operation.value is SaveManagerViewModel.Operation.Result }
        assertEquals(SaveManagerViewModel.Operation.Result(text(R.string.game_backup_whole_game), false), saves.operation.value)
    }

    /** A chosen older file must be truncated: with a plain "w" its end may stay behind the new zip. */
    @Test fun savesAndDataBundlesOpenTheirDocumentTruncating() {
        world("1", 0.1f)
        val documents = Robolectric.setupContentProvider(RecordingDocuments::class.java, "xendroid.test.documents")
        val saves = SaveManagerViewModel(Fixture.context, tid)
        saves.export(Uri.parse("content://xendroid.test.documents/saves.zip"), listOf(Fixture.P1), false)
        Fixture.settleUntil { saves.operation.value is SaveManagerViewModel.Operation.Result }
        assertEquals(SaveManagerViewModel.Operation.Result(text(R.string.sv_backed_up), true), saves.operation.value)
        Fixture.io { DataBundleIo.write(Fixture.context, Uri.parse("content://xendroid.test.documents/data.zip"), DataBundle()) }
        assertEquals(listOf("wt", "wt"), documents.modes)
    }

    private fun press(code: Int) {
        fun key(action: Int) = KeyEvent(NativeKeyEvent(0L, 0L, action, code, 0, 0, 7, 0, 0, InputDevice.SOURCE_GAMEPAD))
        compose.onNode(isFocused()).performKeyPress(key(NativeKeyEvent.ACTION_DOWN))
        compose.onNode(isFocused()).performKeyPress(key(NativeKeyEvent.ACTION_UP))
        compose.waitForIdle()
    }

    private fun restoreByController() {
        val vm = reviewing(InputMode.CONTROLLER)
        compose.onNodeWithText(text(R.string.game_backup_apply)).assertIsFocused()
        press(NativeKeyEvent.KEYCODE_DPAD_CENTER)
        await(vm) { it == GameBackupViewModel.State.Restored }
        assertState("1", 0.1f)
    }

    @Test fun theRestoreButtonHasTheFirstFocus() = restoreByController()

    @Test fun theRestoreButtonHasTheFirstFocusInTheXbox360Look() {
        XdSkin.x360 = true
        restoreByController()
    }

    @Test fun theXbox360GamePageOffersItUnderTheDetails() {
        XdSkin.x360 = true
        world("1", 0.1f)
        val game = SampleLibrary.byId(tid).game(null)
        compose.app(InputMode.CONTROLLER, keys = true) {
            X360GameDetail(game, CoverArt(File(Fixture.context.cacheDir, "none.png"), false), pinned = false, played = null,
                paused = false, startTile = 0, onPlay = {}, onPin = {}, onSettings = {}, onArt = {}, onDismiss = {})
        }
        press(NativeKeyEvent.KEYCODE_BUTTON_R1)
        press(NativeKeyEvent.KEYCODE_DPAD_DOWN)
        val action = compose.onNodeWithContentDescription(text(R.string.game_backup_title))
        action.assertHeightIsAtLeast(48.dp)
        press(NativeKeyEvent.KEYCODE_DPAD_CENTER)
        compose.onNodeWithText(text(R.string.game_backup_make)).assertExists()
        compose.onNodeWithText(text(R.string.game_backup_restore)).assertExists()
        compose.screen("backup/ficha-x360-paisagem")
    }
}

/** A document provider that keeps the mode each document was opened with. */
class RecordingDocuments : ContentProvider() {
    val modes = mutableListOf<String>()
    override fun onCreate() = true
    override fun openFile(uri: Uri, mode: String): ParcelFileDescriptor {
        modes.add(mode)
        val file = File(context!!.cacheDir, uri.lastPathSegment!!)
        return ParcelFileDescriptor.open(file, ParcelFileDescriptor.parseMode(mode))
    }
    override fun query(uri: Uri, projection: Array<out String>?, selection: String?, selectionArgs: Array<out String>?,
                       sortOrder: String?): Cursor? = null
    override fun getType(uri: Uri): String? = null
    override fun insert(uri: Uri, values: ContentValues?): Uri? = null
    override fun delete(uri: Uri, selection: String?, selectionArgs: Array<out String>?) = 0
    override fun update(uri: Uri, values: ContentValues?, selection: String?, selectionArgs: Array<out String>?) = 0
}
