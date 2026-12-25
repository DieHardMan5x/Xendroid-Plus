package xendroid.compose.screens

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Looper
import androidx.activity.compose.LocalActivityResultRegistryOwner
import androidx.activity.result.ActivityResultRegistry
import androidx.activity.result.ActivityResultRegistryOwner
import androidx.activity.result.contract.ActivityResultContract
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.ExperimentalComposeUiApi
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.test.ExperimentalTestApi
import androidx.compose.ui.test.SemanticsNodeInteraction
import androidx.compose.ui.test.SemanticsNodeInteractionCollection
import androidx.compose.ui.test.assertCountEquals
import androidx.compose.ui.test.assertHasNoClickAction
import androidx.compose.ui.test.assertHeightIsAtLeast
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsFocused
import androidx.compose.ui.test.hasAnyAncestor
import androidx.compose.ui.test.hasClickAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.isDialog
import androidx.compose.ui.test.isEnabled
import androidx.compose.ui.test.isFocused
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onFirst
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performKeyInput
import androidx.compose.ui.test.performSemanticsAction
import androidx.compose.ui.test.pressKey
import androidx.compose.ui.unit.dp
import androidx.core.app.ActivityOptionsCompat
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleOwner
import androidx.lifecycle.LifecycleRegistry
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.test.ext.junit.runners.AndroidJUnit4
import java.io.File
import java.time.Duration
import java.util.concurrent.CopyOnWriteArrayList
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream
import kotlinx.coroutines.test.StandardTestDispatcher
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Robolectric
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.AppContainer
import xendroid.compose.R
import xendroid.compose.driver.CustomDrivers
import xendroid.compose.driver.DirectDriverApproval
import xendroid.compose.driver.DirectDriverProbe
import xendroid.compose.driver.DriverPackageInstaller
import xendroid.compose.driver.DriverProbeActivity
import xendroid.compose.driver.DriverProbeActivity.ProbeOutcome
import xendroid.compose.driver.DriverProbeActivity.ProbeRequest
import xendroid.compose.driver.InstalledDrivers
import xendroid.compose.settings.ConfigStore
import xendroid.compose.settings.SettingsSchema
import xendroid.compose.settings.SettingsViewModel
import xendroid.compose.settings.setRaw
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.LocalXdToast
import xendroid.compose.ui.design.XdToastState
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.drivers.DriversScreen
import xendroid.compose.ui.settings.driverName

/** Arm Mali with `vulkan_mali_direct_icd`: which driver is checked, and what the answer changes. */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.LAND)
class DriverDirectCheckScreenTest {
    /**
     * As on a phone, a coroutine of the screen goes on in the main thread after it read files. With the
     * default dispatcher it goes on in the thread that read them, and what it writes while the screen is
     * being composed can be missed.
     */
    @OptIn(ExperimentalTestApi::class)
    @get:Rule val compose = createComposeRule(StandardTestDispatcher())

    private val TITLE = "4D5307E6"
    private val OTHER_TITLE = "4D5309C9"
    private val KEY = "Vulkan|vulkan_lib_path"

    /** What the screen asked `:driver_probe` to check; the test answers in its place. */
    private val requests = CopyOnWriteArrayList<ProbeRequest>()
    @Volatile private var probeCode = 0
    @Volatile private var pickCode = -1
    private val registry = object : ActivityResultRegistry() {
        override fun <I, O> onLaunch(
            requestCode: Int,
            contract: ActivityResultContract<I, O>,
            input: I,
            options: ActivityOptionsCompat?,
        ) {
            if (input is ProbeRequest) {
                probeCode = requestCode
                requests += input
            } else {
                pickCode = requestCode
            }
        }
    }
    private val owner = object : ActivityResultRegistryOwner {
        override val activityResultRegistry: ActivityResultRegistry = registry
    }

    @After fun reset() {
        CustomDrivers.forced = null
        CustomDrivers.forcedFamily = null
        XdSkin.x360 = false
        InstalledDrivers.forget()
    }

    private fun text(id: Int) = Fixture.context.getString(id)
    private fun root(): File = xendroid.compose.Application.get_custom_driver_dir()
    private fun prefs() = Fixture.context.getSharedPreferences("xendroid_driver_manager", Context.MODE_PRIVATE)

    private fun arm() {
        CustomDrivers.forced = true
        CustomDrivers.forcedFamily = CustomDrivers.VendorFamily.MALI
    }

    private fun installed(folder: String = "panvk", name: String = "PanVK", version: String = "v25.3"): File {
        val dir = File(root(), folder).apply { mkdirs() }
        File(dir, "meta.json").writeText("""{"name":"$name","driverVersion":"$version","libraryName":"libvulkan_panfrost.so"}""")
        return File(dir, "libvulkan_panfrost.so").apply { writeText("elf") }
    }

    /** A package that the installer accepts. */
    private fun zip(): File {
        val elf = ByteArray(128)
        byteArrayOf(0x7f, 'E'.code.toByte(), 'L'.code.toByte(), 'F'.code.toByte(), 2, 1, 1).copyInto(elf)
        elf[16] = 3
        elf[18] = 183.toByte()
        return File(Fixture.context.cacheDir, "novo.zip").also { file ->
            ZipOutputStream(file.outputStream()).use {
                it.putNextEntry(ZipEntry("meta.json"))
                it.write("""{"name":"Novo","driverVersion":"v1","libraryName":"libvulkan.so"}""".toByteArray())
                it.closeEntry()
                it.putNextEntry(ZipEntry("libvulkan.so"))
                it.write(elf)
                it.closeEntry()
            }
        }
    }

    private fun model(): SettingsViewModel {
        val vm = AppContainer(Fixture.context).settingsViewModelFactory().create(SettingsViewModel::class.java)
        Fixture.settleUntil { vm.ready.value }
        return vm
    }

    private fun game(title: String, option: Boolean, driver: File? = null) {
        ConfigStore(Fixture.context).editGameConfig(title) { h ->
            driver?.let { h.putString("Vulkan", "vulkan_lib_path", it.absolutePath) }
            h.putBool("Vulkan", "vulkan_mali_direct_icd", option)
        }
    }

    private fun choose(library: File?, optionOn: Boolean) {
        ConfigStore(Fixture.context).editLiveConfig { h ->
            h.putString("Vulkan", "vulkan_lib_path", library?.absolutePath.orEmpty())
            h.putBool("Vulkan", "vulkan_mali_direct_icd", optionOn)
        }
    }

    /** One installed driver, which is the choice of every game unless not [chosen]. */
    private fun world(optionOn: Boolean, chosen: Boolean = true): Pair<SettingsViewModel, File> {
        arm()
        val library = installed()
        choose(library.takeIf { chosen }, optionOn)
        return model() to library
    }

    private fun show(vm: SettingsViewModel, mode: InputMode = InputMode.TOUCH, section: String = "drv:now") {
        compose.app(mode, keys = mode == InputMode.CONTROLLER) {
            CompositionLocalProvider(LocalActivityResultRegistryOwner provides owner) {
                DriversScreen(vm, onBack = {}, initialSection = section)
            }
        }
    }

    /** The reason a choice was refused is said in the app's language. */
    @Test fun aRefusedChoiceSaysWhy() {
        val (vm, _) = world(optionOn = false, chosen = false)
        val toast = XdToastState()
        compose.app {
            CompositionLocalProvider(LocalActivityResultRegistryOwner provides owner, LocalXdToast provides toast) {
                DriversScreen(vm, onBack = {}, initialSection = "drv:inst")
            }
        }
        ready { useButtons() }.press()
        waitFor { requests.size == 1 }
        choose(null, optionOn = true)
        passes()
        val refused = Fixture.context.getString(R.string.drv_probe_failed, text(R.string.drv_probe_option_changed))
        waitFor { toast.current?.message == refused }
    }

    @Test fun settingsThatCannotBeReadAreSaidAndTheWarningCloses() {
        val (vm, _) = world(optionOn = false)
        // A folder where the file was: every read of it fails from here on.
        val config = xendroid.compose.Application.get_global_config_file()
        assertTrue(config.delete() && config.mkdir())
        show(vm)
        waitForCount(1) { compose.onAllNodesWithText(text(R.string.set_config_failed)) }
        compose.onNodeWithText(text(R.string.common_close)).performClick()
        waitForCount(0) { compose.onAllNodesWithText(text(R.string.set_config_failed)) }
    }

    /** The screen of the drawer: left and come back to, with its model kept. */
    private val drawer = object : LifecycleOwner {
        override val lifecycle = LifecycleRegistry(this)
    }

    private fun showInDrawer(vm: SettingsViewModel, section: String) {
        compose.runOnUiThread { drawer.lifecycle.currentState = Lifecycle.State.RESUMED }
        compose.app(InputMode.TOUCH) {
            CompositionLocalProvider(LocalActivityResultRegistryOwner provides owner, LocalLifecycleOwner provides drawer) {
                DriversScreen(vm, onBack = {}, initialSection = section)
            }
        }
    }

    private fun leaves() = compose.runOnIdle { drawer.lifecycle.currentState = Lifecycle.State.STARTED }
    private fun comesBack() = compose.runOnIdle { drawer.lifecycle.currentState = Lifecycle.State.RESUMED }

    private fun choice(vm: SettingsViewModel) = vm.values.value[KEY]?.raw.orEmpty()

    /** The screen reads the files of the drivers off the main thread. */
    private fun waitFor(done: () -> Boolean) = compose.waitUntil(10_000) {
        Fixture.settle(1)
        done()
    }

    private fun waitForCount(count: Int, nodes: () -> SemanticsNodeInteractionCollection) =
        waitFor { nodes().fetchSemanticsNodes().size == count }

    private fun warnings() = compose.onAllNodesWithText(text(R.string.xd_drv_direct_unchecked))
    private fun commonWarnings() = compose.onAllNodesWithText(text(R.string.xd_drv_common_unchecked))
    private fun gameWarning(id: Int, library: File) = compose.onAllNodesWithText(
        Fixture.context.getString(id, driverName(Fixture.context, library.absolutePath), TITLE))
    private fun enabled(label: String) = compose.onAllNodes(hasText(label) and isEnabled())
    private fun checkButtons() = enabled(text(R.string.xd_drv_direct_check))
    private fun useButtons() = enabled(text(R.string.drv_use))
    private fun importButtons() = enabled(text(R.string.drv_import_zip))
    private fun rowThatChecks() = compose.onAllNodes(hasText("PanVK v25.3") and hasClickAction())

    /** The button once it is there, which is after the files were read. */
    private fun ready(nodes: () -> SemanticsNodeInteractionCollection): SemanticsNodeInteraction {
        waitForCount(1, nodes)
        return nodes().onFirst()
    }

    private fun SemanticsNodeInteraction.press() = performSemanticsAction(SemanticsActions.OnClick)

    /** As `:driver_probe` answers, through the contract of the screen. */
    private fun answer(outcome: ProbeOutcome, request: ProbeRequest = requests.last()) {
        val data = Intent()
            .putExtra(DriverProbeActivity.EXTRA_DRIVER_PATH, request.driverPath)
            .putExtra(DriverProbeActivity.EXTRA_DIRECT, request.direct)
            .putExtra(DriverProbeActivity.EXTRA_PROBE_OK, outcome is ProbeOutcome.Passed)
        when (outcome) {
            is ProbeOutcome.Passed -> data.putExtra(DriverProbeActivity.EXTRA_DEVICE_NAME, outcome.deviceName)
                .putExtra(DriverProbeActivity.EXTRA_API_VERSION, outcome.apiVersion)
                .putExtra(DriverProbeActivity.EXTRA_WITHOUT_LOADER, outcome.withoutLoader)
            is ProbeOutcome.Failed -> data.putExtra(DriverProbeActivity.EXTRA_ERROR_REASON, outcome.reason)
        }
        compose.runOnIdle { registry.dispatchResult(probeCode, Activity.RESULT_OK, data) }
    }

    private fun fails() = answer(ProbeOutcome.Failed("no frame"))

    private fun passes(request: ProbeRequest = requests.last()) {
        // What the probe process does once it saw the frame.
        if (request.direct) assertTrue(DirectDriverApproval.approve(File(request.driverPath)))
        answer(ProbeOutcome.Passed("Mali-G715", "1.4", withoutLoader = request.direct), request)
    }

    private fun warningGoesAfterTheCheckPasses() {
        val (vm, library) = world(optionOn = true)
        show(vm)
        waitForCount(1) { warnings() }
        ready { checkButtons() }.assertIsDisplayed().assertHeightIsAtLeast(48.dp).performClick()
        waitFor { requests.size == 1 }
        assertEquals(ProbeRequest(library.absolutePath, direct = true), requests.single())
        passes()
        waitForCount(0) { warnings() }
    }

    @Test fun theWarningGoesAfterTheCheckPasses() = warningGoesAfterTheCheckPasses()

    @Test fun theWarningGoesAfterTheCheckPassesIn360() {
        XdSkin.x360 = true
        warningGoesAfterTheCheckPasses()
    }

    @Test fun aFailedCheckKeepsTheWarningAndTheChoice() {
        val (vm, library) = world(optionOn = true)
        show(vm)
        ready { checkButtons() }.performClick()
        // Disabled, and saying why, until the answer.
        waitForCount(1) { compose.onAllNodesWithText(text(R.string.xd_drv_checking)) }
        fails()
        ready { checkButtons() }
        warnings().assertCountEquals(1)
        assertEquals(library.absolutePath, choice(vm))
    }

    @OptIn(ExperimentalTestApi::class, ExperimentalComposeUiApi::class)
    @Test fun aControllerReachesTheCheckAndIsBackOnItAfterwards() {
        val (vm, _) = world(optionOn = true)
        show(vm, InputMode.CONTROLLER)
        ready { checkButtons() }.performSemanticsAction(SemanticsActions.RequestFocus)
        checkButtons().onFirst().assertIsFocused().performKeyInput { pressKey(Key.DirectionCenter) }
        waitFor { requests.size == 1 }
        fails()
        waitForCount(1) { compose.onAllNodes(hasText(text(R.string.xd_drv_direct_check)) and isFocused()) }
    }

    @Test fun tappingTheDriverInUseChecksItAgain() {
        val (vm, library) = world(optionOn = true)
        assertTrue(DirectDriverApproval.approve(library))
        show(vm, section = "drv:inst")
        // The row only takes a tap once the drivers were looked at: the warnings are final then.
        val row = ready { rowThatChecks() }
        warnings().assertCountEquals(0)
        row.performClick()
        waitFor { requests.size == 1 }
        assertEquals(ProbeRequest(library.absolutePath, direct = true), requests.single())
    }

    @Test fun withTheOptionOffThereIsNoWarningAndNoCheck() {
        arm()
        choose(installed(), optionOn = false)
        // A game with a driver and an option of its own: its warning tells that the check of all ended.
        val other = installed("outro", "Outro", "v1")
        game(TITLE, option = true, driver = other)
        val vm = model()
        show(vm, section = "drv:inst")
        waitForCount(1) { gameWarning(R.string.xd_drv_direct_unchecked_game, other) }
        warnings().assertCountEquals(0)
        commonWarnings().assertCountEquals(0)
        checkButtons().assertCountEquals(1)
        waitForCount(1) { compose.onAllNodesWithText("PanVK v25.3") }
        compose.onNodeWithText("PanVK v25.3").assertHasNoClickAction()
        assertTrue(requests.isEmpty())
    }

    /** Turned off with a driver that only the direct check accepted: the common one is asked for. */
    @Test fun withTheOptionOffADriverOfTheDirectRouteNeedsTheCommonCheck() {
        val (vm, library) = world(optionOn = false)
        assertTrue(DirectDriverApproval.approve(library))
        show(vm)
        waitForCount(1) { commonWarnings() }
        // Without the option nothing falls back to the system's driver.
        warnings().assertCountEquals(0)
        ready { checkButtons() }.performClick()
        waitFor { requests.size == 1 }
        assertEquals(ProbeRequest(library.absolutePath, direct = false), requests.single())
        fails()
        ready { checkButtons() }.performClick()
        waitFor { requests.size == 2 }
        passes()
        waitForCount(0) { commonWarnings() }
    }

    @Test fun aGameWithTheOptionOnHasItsDriverCheckedWithoutChangingTheChoice() {
        arm()
        val library = installed()
        game(TITLE, option = true, driver = library)
        val vm = model()
        show(vm)
        waitForCount(1) { gameWarning(R.string.xd_drv_direct_unchecked_game, library) }
        ready { checkButtons() }.assertHeightIsAtLeast(48.dp).performClick()
        waitFor { requests.size == 1 }
        assertEquals(ProbeRequest(library.absolutePath, direct = true), requests.single())
        passes()
        waitForCount(0) { gameWarning(R.string.xd_drv_direct_unchecked_game, library) }
        assertEquals("", choice(vm))
        assertFalse(prefs().contains("selected_at_global_$KEY"))
    }

    @Test fun aGameWithTheOptionOffHasTheCommonCheck() {
        game(TITLE, option = false)
        val (vm, library) = world(optionOn = true)
        assertTrue(DirectDriverApproval.approve(library))
        show(vm)
        waitForCount(1) { gameWarning(R.string.xd_drv_common_unchecked_game, library) }
        ready { checkButtons() }.performClick()
        waitFor { requests.size == 1 }
        assertEquals(ProbeRequest(library.absolutePath, direct = false), requests.single())
    }

    /** Drivers, Settings, Drivers: the model of the first visit is still there, with its open copy. */
    @Test fun theOptionTurnedOnInSettingsCountsOnTheWayBack() {
        val (vm, library) = world(optionOn = false)
        showInDrawer(vm, "drv:now")
        waitFor { choice(vm) == library.absolutePath }
        leaves()
        choose(library, optionOn = true)
        comesBack()
        waitForCount(1) { warnings() }
        ready { checkButtons() }.performClick()
        waitFor { requests.size == 1 }
        assertEquals(ProbeRequest(library.absolutePath, direct = true), requests.single())
    }

    @Test fun theOptionTurnedOffInSettingsCountsOnTheWayBack() {
        val (vm, library) = world(optionOn = true)
        showInDrawer(vm, "drv:now")
        waitForCount(1) { warnings() }
        leaves()
        choose(library, optionOn = false)
        comesBack()
        waitForCount(0) { warnings() }
        assertEquals(library.absolutePath, choice(vm))
    }

    /** The pass of the common check is there already: only the option of now asks for the direct one. */
    @Test fun aChoiceReadsTheOptionOfNow() {
        val (vm, library) = world(optionOn = false, chosen = false)
        prefs().edit().putBoolean(DirectDriverProbe.passedKey(library.absolutePath), true).commit()
        show(vm, section = "drv:inst")
        ready { useButtons() }
        choose(null, optionOn = true)
        useButtons().onFirst().press()
        theCheckDecides(vm, optionOn = true, passes = false) { useButtons() }
    }

    @Test fun theOptionTurnedOnDuringTheCommonCheckChoosesNothing() {
        val (vm, _) = world(optionOn = false, chosen = false)
        show(vm, section = "drv:inst")
        ready { useButtons() }.press()
        waitFor { requests.size == 1 }
        assertFalse(requests.single().direct)
        choose(null, optionOn = true)
        passes()
        ready { useButtons() }
        assertEquals("", choice(vm))
        assertFalse(prefs().contains("selected_at_global_$KEY"))
    }

    /** The next game reads them from the file, and the drawer keeps the model of this screen. */
    @Test fun theTurnipFlagsAreSavedOnLeaving() {
        val (vm, _) = world(optionOn = false)
        showInDrawer(vm, "drv:tu")
        val flags = SettingsSchema.byKey["Vulkan|turnip_debug"]!!
        // The read of the first visit is over: only leaving writes the edit.
        Fixture.settle(30)
        compose.runOnIdle { vm.setRaw(flags, "nolrz") }
        leaves()
        val saved = ConfigStore(Fixture.context).openLiveSnapshot()
        try {
            assertEquals("nolrz", saved.getString(flags.section, flags.name))
        } finally {
            saved.closeDiscard()
        }
    }

    private fun severalGames(option: Boolean, id: Int) {
        game(TITLE, option)
        game(OTHER_TITLE, option)
        val (vm, library) = world(optionOn = !option)
        // The global choice needs nothing: only the games do.
        if (!option) assertTrue(DirectDriverApproval.approve(library))
        show(vm)
        waitForCount(1) {
            compose.onAllNodesWithText(Fixture.context.resources.getQuantityString(id, 2,
                driverName(Fixture.context, library.absolutePath), 2))
        }
    }

    @Test fun severalGamesWithoutTheDirectCheck() = severalGames(true, R.plurals.xd_drv_direct_unchecked_games)

    @Test fun severalGamesWithoutTheCommonCheck() = severalGames(false, R.plurals.xd_drv_common_unchecked_games)

    /** The driver is only chosen if the check of the global option passes. [again]: what is enabled once it ended. */
    private fun theCheckDecides(vm: SettingsViewModel, optionOn: Boolean, passes: Boolean, again: () -> SemanticsNodeInteractionCollection) {
        waitFor { requests.size == 1 }
        val request = requests.single()
        assertEquals(optionOn, request.direct)
        assertEquals("", choice(vm))
        if (passes) {
            passes()
            waitFor { choice(vm) == request.driverPath }
        } else {
            fails()
            ready(again)
            assertEquals("", choice(vm))
            // Written before the choice itself, on the main thread.
            assertFalse(prefs().contains("selected_at_global_$KEY"))
        }
        assertEquals(1, requests.size)
    }

    private fun using(optionOn: Boolean, passes: Boolean) {
        val (vm, library) = world(optionOn, chosen = false)
        show(vm, section = "drv:inst")
        ready { useButtons() }.press()
        theCheckDecides(vm, optionOn, passes) { useButtons() }
        assertEquals(library.absolutePath, requests.single().driverPath)
    }

    @Test fun usingADriverThatPassesTheDirectCheck() = using(optionOn = true, passes = true)
    @Test fun usingADriverThatFailsTheDirectCheck() = using(optionOn = true, passes = false)
    @Test fun usingADriverThatPassesTheCommonCheck() = using(optionOn = false, passes = true)
    @Test fun usingADriverThatFailsTheCommonCheck() = using(optionOn = false, passes = false)

    /** The common pass was enough before the option was turned on. */
    @Test fun aDriverThatOnlyPassedTheCommonCheckIsCheckedAgainWithTheOptionOn() {
        val (vm, library) = world(optionOn = true, chosen = false)
        prefs().edit().putBoolean(DirectDriverProbe.passedKey(library.absolutePath), true).commit()
        show(vm, section = "drv:inst")
        ready { useButtons() }.press()
        theCheckDecides(vm, optionOn = true, passes = false) { useButtons() }
    }

    private fun backButtons(library: File) =
        enabled(Fixture.context.getString(R.string.xd_drv_back_to, driverName(Fixture.context, library.absolutePath)))

    private fun previousDriver(optionOn: Boolean): Pair<SettingsViewModel, File> {
        val (vm, library) = world(optionOn, chosen = false)
        prefs().edit().putString("previous_global_$KEY", library.absolutePath).commit()
        show(vm)
        ready { backButtons(library) }.press()
        return vm to library
    }

    @Test fun goingBackWithTheOptionOnToADriverThatPasses() {
        val (vm, library) = previousDriver(optionOn = true)
        theCheckDecides(vm, optionOn = true, passes = true) { backButtons(library) }
    }

    @Test fun goingBackWithTheOptionOnToADriverThatFails() {
        val (vm, library) = previousDriver(optionOn = true)
        theCheckDecides(vm, optionOn = true, passes = false) { backButtons(library) }
    }

    /** As before the option existed. */
    @Test fun goingBackWithTheOptionOffNeedsNoCheck() {
        val (vm, library) = previousDriver(optionOn = false)
        waitFor { choice(vm) == library.absolutePath }
        assertTrue(requests.isEmpty())
    }

    private fun pick(file: File) = compose.runOnIdle { registry.dispatchResult(pickCode, Uri.fromFile(file)) }

    private fun importing(optionOn: Boolean, passes: Boolean) {
        val (vm, _) = world(optionOn, chosen = false)
        show(vm, section = "drv:inst")
        ready { importButtons() }.press()
        waitFor { pickCode >= 0 }
        pick(zip())
        theCheckDecides(vm, optionOn, passes) { importButtons() }
        assertEquals("Novo", InstalledDrivers.read(File(requests.single().driverPath).parentFile!!)!!.name)
    }

    @Test fun importingADriverThatPassesTheDirectCheck() = importing(optionOn = true, passes = true)
    @Test fun importingADriverThatFailsTheDirectCheck() = importing(optionOn = true, passes = false)
    @Test fun importingADriverThatPassesTheCommonCheck() = importing(optionOn = false, passes = true)
    @Test fun importingADriverThatFailsTheCommonCheck() = importing(optionOn = false, passes = false)

    /** The pass of the driver in use must not choose the one that was installed meanwhile. */
    @Test fun aDriverInstalledDuringACheckWaitsForItsOwn() {
        val (vm, library) = world(optionOn = true)
        show(vm, section = "drv:inst")
        ready { importButtons() }.press()
        waitFor { pickCode >= 0 }
        ready { checkButtons() }.press()
        waitFor { requests.size == 1 }
        pick(zip())
        waitForCount(1) { compose.onAllNodesWithText("Novo v1") }
        assertEquals("one check at a time", 1, requests.size)
        useButtons().assertCountEquals(0)
        passes()
        waitFor { requests.size == 2 }
        val second = requests[1]
        assertTrue(second.direct)
        assertEquals("Novo", InstalledDrivers.read(File(second.driverPath).parentFile!!)!!.name)
        assertEquals(library.absolutePath, choice(vm))
        // Its process dies: an answer without a name, which only says that the open check failed.
        compose.runOnIdle { registry.dispatchResult(probeCode, Activity.RESULT_CANCELED, null) }
        // Enabled again once no check is open.
        ready { importButtons() }
        assertEquals(library.absolutePath, choice(vm))
        assertFalse(prefs().contains("selected_at_global_$KEY"))
    }

    /** Neither the pass of another driver nor silence chooses anything, and the screen goes on. */
    @Test fun thePassOfAnotherDriverChoosesNothing() {
        val (vm, library) = world(optionOn = true, chosen = false)
        val other = installed("outro", "Outro", "v1")
        show(vm, section = "drv:inst")
        waitForCount(2) { useButtons() }
        useButtons().onFirst().press()
        waitFor { requests.size == 1 }
        val asked = File(requests.single().driverPath)
        val another = if (asked == library) other else library
        passes(ProbeRequest(another.absolutePath, direct = true))
        useButtons().assertCountEquals(0)
        compose.mainClock.advanceTimeBy(11_000)
        waitForCount(2) { useButtons() }
        assertEquals("", choice(vm))
        assertFalse(prefs().contains("selected_at_global_$KEY"))
    }

    @Test fun aRemovedDriverHasNoWarning() {
        arm()
        choose(installed(), optionOn = false)
        val other = installed("outro", "Outro", "v1")
        game(TITLE, option = true, driver = other)
        val vm = model()
        show(vm, section = "drv:inst")
        waitForCount(1) { gameWarning(R.string.xd_drv_direct_unchecked_game, other) }
        ready { enabled(text(R.string.common_remove)) }.press()
        ready { compose.onAllNodes(hasText(text(R.string.common_remove)) and isEnabled() and hasAnyAncestor(isDialog())) }.press()
        waitForCount(0) { checkButtons() }
        waitFor { !other.exists() }
    }

    /** Installing the same package again takes its pass away: the game that needs it is warned. */
    @Test fun aDriverInstalledAgainHasItsWarningBack() {
        arm()
        val archive = zip()
        val library = DriverPackageInstaller(root()).install(archive).library
        assertTrue(DirectDriverApproval.approve(library))
        prefs().edit().putBoolean(DirectDriverProbe.passedKey(library.absolutePath), true).commit()
        choose(library, optionOn = false)
        game(TITLE, option = true)
        val vm = model()
        show(vm, section = "drv:inst")
        waitForCount(1) { compose.onAllNodes(hasText("Novo v1") and hasClickAction()) }
        checkButtons().assertCountEquals(0)
        ready { importButtons() }.press()
        waitFor { pickCode >= 0 }
        pick(archive)
        waitForCount(1) { gameWarning(R.string.xd_drv_direct_unchecked_game, library) }
        assertTrue(requests.isEmpty())
        assertEquals(library.absolutePath, choice(vm))
    }

    /** The limit is armed from onCreate: with no window ever, the caller still gets an answer. */
    @Test fun theProbeActivityAnswersWhenNothingEverHappens() {
        arm()
        val library = installed()
        val contract = DriverProbeActivity.Contract()
        val request = ProbeRequest(library.absolutePath, direct = true)
        val activity = Robolectric.buildActivity(DriverProbeActivity::class.java, contract.createIntent(Fixture.context, request)).create().get()
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofSeconds(21))
        assertTrue(activity.isFinishing)
        assertEquals(DriverProbeActivity.ProbeReply(request, ProbeOutcome.Failed("The driver did not answer in time")),
            contract.parseResult(shadowOf(activity).resultCode, shadowOf(activity).resultIntent))
    }
}
