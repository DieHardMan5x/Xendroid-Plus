package xendroid.compose.driver

import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import xendroid.compose.driver.CustomDrivers.VendorFamily
import xendroid.compose.driver.DriverProbeActivity.ProbeOutcome

class DirectDriverProbeTest {
    @get:Rule val folder = TemporaryFolder()
    private val blue = 0xFF3399FF.toInt()
    private val direct = "OK|Mali-G715|1.4.335|direct"
    private val passed = ProbeOutcome.Passed("Mali-G715", "1.4.335")
    private val passedDirect = ProbeOutcome.Passed("Mali-G715", "1.4.335", withoutLoader = true)

    @Test fun onlyMaliWithTheOptionOnShowsAFrame() {
        for (vendor in VendorFamily.entries) {
            assertFalse(DirectDriverProbe.applies(vendor, optionOn = false))
            assertEquals(vendor == VendorFamily.MALI, DirectDriverProbe.applies(vendor, optionOn = true))
        }
    }

    @Test fun theOptionIsOnlyListedOnMali() {
        for (vendor in VendorFamily.entries) {
            assertEquals(vendor == VendorFamily.MALI, DirectDriverProbe.showsSetting("Vulkan|vulkan_mali_direct_icd") { vendor })
        }
        assertTrue(DirectDriverProbe.showsSetting("Vulkan|vulkan_lib_path") { error("no need for the GPU") })
    }

    @Test fun aDirectDriverIsOnlyAcceptedWithItsFrameOnTheScreen() {
        assertEquals(passedDirect, DirectDriverProbe.conclude(direct, blue))
        assertTrue(DirectDriverProbe.conclude(direct, null) is ProbeOutcome.Failed)
        assertTrue(DirectDriverProbe.conclude(direct, 0xFF000000.toInt()) is ProbeOutcome.Failed)
        // Red and blue exchanged.
        assertTrue(DirectDriverProbe.conclude(direct, 0xFFFF9933.toInt()) is ProbeOutcome.Failed)
    }

    @Test fun aDriverOpenedByTheLoaderNeedsNoFrame() {
        assertEquals(passed, DirectDriverProbe.conclude("OK|Mali-G715|1.4.335", null))
        assertFalse(DirectDriverProbe.usedDirectRoute("OK|Mali-G715|1.4.335"))
        assertFalse(DirectDriverProbe.usedDirectRoute(null))
    }

    private fun library(): File = folder.newFile("libvulkan_panvk.so").apply { writeText("elf") }

    @Test fun passingWithoutTheOptionDoesNotCountForTheDirectRoute() {
        val library = library()
        assertTrue(DirectDriverProbe.alreadyPassed(library, direct = false, passedBefore = true, loaderLine = null, kernel = "6.1"))
        assertFalse(DirectDriverProbe.alreadyPassed(library, direct = false, passedBefore = false, loaderLine = null, kernel = "6.1"))
        assertFalse(DirectDriverProbe.alreadyPassed(library, direct = true, passedBefore = true, loaderLine = null, kernel = "6.1"))
        DirectDriverApproval.approve(library, "6.1")
        assertTrue(DirectDriverProbe.alreadyPassed(library, direct = true, passedBefore = false, loaderLine = null, kernel = "6.1"))
        // The pass of the direct route says nothing about the common one.
        assertFalse(DirectDriverProbe.alreadyPassed(library, direct = false, passedBefore = false, loaderLine = null, kernel = "6.1"))
    }

    @Test fun whatTheLoaderTookWithTheOptionOnLastsUntilSomethingChanges() {
        val library = library()
        val line = DirectDriverApproval.lineFor(library, "6.1")
        assertTrue(DirectDriverProbe.alreadyPassed(library, direct = true, passedBefore = false, loaderLine = line, kernel = "6.1"))
        assertFalse(DirectDriverProbe.alreadyPassed(library, direct = true, passedBefore = false, loaderLine = line, kernel = "6.2"))
        library.appendText("new")
        assertFalse(DirectDriverProbe.alreadyPassed(library, direct = true, passedBefore = false, loaderLine = line, kernel = "6.1"))
        assertFalse(DirectDriverProbe.passedKey("/d/a.so") == DirectDriverProbe.loaderKey("/d/a.so"))
        assertEquals("probed2_ok_/d/a.so", DirectDriverProbe.passedKey("/d/a.so"))
    }

    @Test fun onlyAPassByTheDirectRouteWritesTheFile() {
        val library = library()
        val file = DirectDriverApproval.fileFor(library)
        val failed = ProbeOutcome.Failed("no frame")
        assertEquals(failed, DirectDriverProbe.record(failed, direct, library, "6.1"))
        assertFalse(file.exists())
        assertEquals(passed, DirectDriverProbe.record(passed, "OK|Mali-G715|1.4.335", library, "6.1"))
        assertFalse(file.exists())
        assertEquals(passedDirect, DirectDriverProbe.record(passedDirect, direct, library, "6.1"))
        assertTrue(DirectDriverApproval.isApproved(library, "6.1"))
    }

    @Test fun aPassThatCannotBeWrittenIsNoPass() {
        val library = library()
        // A folder where the file goes: the rename can't replace it.
        File(DirectDriverApproval.fileFor(library), "x").apply { parentFile!!.mkdirs(); writeText("x") }
        assertTrue(DirectDriverProbe.record(passedDirect, direct, library, "6.1") is ProbeOutcome.Failed)
    }

    @Test fun theProcessThatOpenedADriverEndsWithItsActivity() {
        var kills = 0
        val common = ProbeProcess { kills++ }
        common.activityDestroyed(changingConfigurations = false)
        assertEquals("the check without a window keeps the process", 0, kills)
        val process = ProbeProcess { kills++ }
        process.driverStarts()
        process.activityDestroyed(changingConfigurations = true)
        assertEquals("the next Activity takes over", 0, kills)
        // Time limit, Back or destruction of whichever Activity is left.
        process.activityDestroyed(changingConfigurations = false)
        assertEquals(1, kills)
    }

    /** The time limit and the driver call must not be lost to a rotation. */
    @Test fun theProbeActivityIsNotRecreatedByAConfigurationChange() {
        val manifest = listOf(File("src/main/AndroidManifest.xml"), File("app/src/main/AndroidManifest.xml"))
            .first { it.isFile }.readText()
        val activity = manifest.substringAfter("android:name=\"xendroid.compose.driver.DriverProbeActivity\"")
            .substringBefore("/>")
        val handled = Regex("android:configChanges=\"([^\"]*)\"").find(activity)?.groupValues?.get(1).orEmpty().split('|')
        for (change in listOf("orientation", "screenSize", "screenLayout", "smallestScreenSize", "keyboard",
            "keyboardHidden", "uiMode", "density", "fontScale", "locale")) {
            assertTrue(change, change in handled)
        }
    }

    @Test fun aFrameDoesNotHideAnError() {
        assertEquals(
            ProbeOutcome.Failed("vkCreateDevice returned -7"),
            DirectDriverProbe.conclude("ERR|vkCreateDevice returned -7", blue),
        )
        assertTrue(DirectDriverProbe.conclude("", blue) is ProbeOutcome.Failed)
    }

    @Test fun theColorAllowsForRounding() {
        assertTrue(DirectDriverProbe.isCheckFrameColor(0xFF3499FE.toInt()))
        assertTrue(DirectDriverProbe.isCheckFrameColor(0xFF3399FF.toInt()))
        assertFalse(DirectDriverProbe.isCheckFrameColor(0xFFFFFFFF.toInt()))
        assertFalse(DirectDriverProbe.isCheckFrameColor(0))
    }
}
