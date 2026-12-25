package xendroid.compose.driver

import java.io.File
import kotlin.math.abs
import xendroid.compose.driver.CustomDrivers.VendorFamily
import xendroid.compose.driver.DriverProbeActivity.ProbeOutcome

/**
 * The part of the driver check that only exists for `vulkan_mali_direct_icd`: a Mesa driver opened
 * without the system's Vulkan loader brings its frames to the screen with the app's own swapchain,
 * so it is only accepted after one of them was seen there.
 */
object DirectDriverProbe {
    const val SECTION = "Vulkan"
    const val OPTION = "vulkan_mali_direct_icd"
    const val KEY = "$SECTION|$OPTION"

    /** The 4th field of the native reply, when the driver was opened without the loader. */
    const val DIRECT = "direct"

    /** Whether the settings list [key] (`section|name`): the option only exists for Arm Mali. The
     *  GPU is only asked for when it matters. */
    fun showsSetting(key: String, vendor: () -> VendorFamily = { CustomDrivers.vendorFamily }): Boolean =
        key != KEY || vendor() == VendorFamily.MALI

    /** For all the others the check is the one there was, without a window. */
    fun applies(vendor: VendorFamily, optionOn: Boolean): Boolean =
        optionOn && vendor == VendorFamily.MALI

    /** Preference of a passed check of [path] without the option. */
    fun passedKey(path: String): String = "probed2_ok_$path"

    /** Preference of a check with the option on where the loader took the driver: that leaves no
     *  pass file, and a pass without the option says nothing about the direct route. */
    fun loaderKey(path: String): String = "probed2_loader_$path"

    /** Preference set when a check of the direct route starts: a failed one leaves no pass file, and
     *  the driver still needs the common check before it is used with the option off. */
    fun directKey(path: String): String = "probed2_direct_$path"

    /**
     * Whether picking [library] again may skip the check. With the option on ([direct]) the pass of
     * the direct route is the file beside the library; [loaderLine] is what [loaderKey] holds.
     */
    fun alreadyPassed(
        library: File,
        direct: Boolean,
        passedBefore: Boolean,
        loaderLine: String?,
        kernel: String? = DirectDriverApproval.kernelRelease(),
    ): Boolean =
        if (!direct) passedBefore
        else DirectDriverApproval.isApproved(library, kernel) ||
            (loaderLine != null && loaderLine == DirectDriverApproval.lineFor(library, kernel))

    fun usedDirectRoute(reply: String?): Boolean =
        reply != null && reply.startsWith("OK|") && reply.split('|').getOrNull(3)?.trim() == DIRECT

    /** The color of `kCheckFrameColor` (vulkan_frame_check_android.h), give or take the rounding. */
    fun isCheckFrameColor(argb: Int): Boolean =
        abs((argb shr 16 and 0xFF) - 51) <= TOLERANCE &&
            abs((argb shr 8 and 0xFF) - 153) <= TOLERANCE &&
            abs((argb and 0xFF) - 255) <= TOLERANCE

    /** [shownArgb] is what the screen has in the middle, null while it has nothing. */
    fun conclude(reply: String?, shownArgb: Int?): ProbeOutcome {
        val outcome = DriverProbeActivity.parseNativeProbeReply(reply)
        if (outcome !is ProbeOutcome.Passed || !usedDirectRoute(reply)) return outcome
        return when {
            shownArgb == null -> ProbeOutcome.Failed("The driver started, but no frame reached the screen")
            isCheckFrameColor(shownArgb) -> outcome
            else -> ProbeOutcome.Failed("The driver started, but its frame is wrong on the screen")
        }
    }

    /** Writes the pass the core asks for, once [outcome] is final. A pass by the direct route that
     *  can't be written is none: the game would not use it. */
    fun record(
        outcome: ProbeOutcome,
        reply: String?,
        library: File,
        kernel: String? = DirectDriverApproval.kernelRelease(),
    ): ProbeOutcome =
        if (outcome is ProbeOutcome.Passed && usedDirectRoute(reply) &&
            !DirectDriverApproval.approve(library, kernel)
        ) {
            ProbeOutcome.Failed("The driver passed, but the result could not be saved")
        } else {
            outcome
        }

    private const val TOLERANCE = 16
}
