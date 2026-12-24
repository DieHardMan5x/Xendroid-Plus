package xendroid.compose.gamepad

import android.view.KeyEvent
import android.view.MotionEvent
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import xendroid.compose.gamepad.AnalogTriggers.AxisRange
import xendroid.compose.gamepad.SonyPadLayout.DeviceSignals
import xendroid.compose.gamepad.SonyPadLayout.Pad

class SonyPadLayoutTest {
    /** A DualShock 4 on an old kernel: Generic.kl over the plain HID report. */
    private val generic = DeviceSignals(
        vendorId = SonyPadLayout.SONY_VENDOR_ID,
        productId = 0x09CC,
        hasButtonC = true,
        hasButtonZ = true,
        hasRxOrRy = true,
    )
    private val signed = AxisRange(-1f, 1f)
    /** Android centres Z, RZ, RX and RY, so all of them report -1..1 whatever they carry. */
    private val ranges = listOf(MotionEvent.AXIS_Z, MotionEvent.AXIS_RZ, MotionEvent.AXIS_RX, MotionEvent.AXIS_RY).associateWith { signed }

    private fun Pad.down(scanCode: Int, keyCode: Int, repeatCount: Int = 0, flags: Int = 0) =
        key(KeyEvent.ACTION_DOWN, scanCode, keyCode, repeatCount, flags)
    private fun Pad.up(scanCode: Int, keyCode: Int) = key(KeyEvent.ACTION_UP, scanCode, keyCode)
    private fun Pad.sample(vararg axes: Pair<Int, Float>): PadAxes = axes.toMap().let { v -> axes(ranges) { v[it] ?: 0f } }

    @Test fun onlyAPadWithEverySignOfTheGenericLayoutIsCorrected() {
        assertTrue(SonyPadLayout.isGenericLayout(generic))
        // #281: a firmware whose own layout names only one of the two, or that has real trigger axes, is right already.
        assertFalse(SonyPadLayout.isGenericLayout(generic.copy(hasButtonC = false)))
        assertFalse(SonyPadLayout.isGenericLayout(generic.copy(hasButtonZ = false)))
        for (axis in listOf(MotionEvent.AXIS_LTRIGGER, MotionEvent.AXIS_RTRIGGER, MotionEvent.AXIS_BRAKE, MotionEvent.AXIS_GAS))
            assertFalse(SonyPadLayout.isGenericLayout(generic.copy(triggerAxes = setOf(axis))))
        assertFalse(SonyPadLayout.isGenericLayout(generic.copy(zIsUnsignedTrigger = true)))
        assertFalse(SonyPadLayout.isGenericLayout(generic.copy(rzIsUnsignedTrigger = true)))
        // Xbox pads and handhelds, whatever they show.
        assertFalse(SonyPadLayout.isGenericLayout(generic.copy(vendorId = 0x045E)))
    }

    @Test fun aKernelDriverWithoutAKeyLayoutKeepsItsRightStick() {
        // hid-playstation on Generic.kl: no BUTTON_C nor BUTTON_Z, the right stick on RX/RY. Read as triggers, both rested half pulled.
        val pad = Pad(generic.copy(hasButtonC = false, hasButtonZ = false))
        assertFalse(pad.corrected)
        val axes = pad.sample(MotionEvent.AXIS_RX to 0.004f, MotionEvent.AXIS_RY to 0.004f)
        assertEquals(0f, axes.lt)
        assertEquals(0f, axes.rt)
        assertEquals(KeyEvent.KEYCODE_BUTTON_A, pad.down(304, KeyEvent.KEYCODE_BUTTON_A))
        // The camera is RX/RY and the triggers Z/RZ from the first sample, before either has come to rest.
        assertEquals(0.004f, axes.rx)
        assertTrue(pad.triggersOnZ)
        val pulled = pad.sample(MotionEvent.AXIS_RX to -0.6f, MotionEvent.AXIS_RY to 0.3f, MotionEvent.AXIS_Z to 0f, MotionEvent.AXIS_RZ to 0.5f)
        assertEquals(PadAxes(rx = -0.6f, ry = 0.3f, lt = 0f, rt = 0.75f), pulled)
        val oneUsed = pad.sample(MotionEvent.AXIS_RX to 0f, MotionEvent.AXIS_RZ to -1f)
        assertEquals(PadAxes(), oneUsed)
    }

    @Test fun aLayoutThatNamesItsTriggersKeepsTheRightStickOnZAndRz() {
        val pad = Pad(generic.copy(hasButtonC = false, hasButtonZ = false, triggerAxes = setOf(MotionEvent.AXIS_LTRIGGER, MotionEvent.AXIS_RTRIGGER)))
        val own = ranges + mapOf(MotionEvent.AXIS_LTRIGGER to AxisRange(0f, 1f), MotionEvent.AXIS_RTRIGGER to AxisRange(0f, 1f))
        val values = mapOf(MotionEvent.AXIS_Z to -1f, MotionEvent.AXIS_RZ to -1f, MotionEvent.AXIS_LTRIGGER to 0.4f)
        assertEquals(PadAxes(rx = -1f, ry = -1f, lt = 0.4f), pad.axes(own) { values[it] ?: 0f })
        assertFalse(pad.triggersOnZ)
    }

    @Test fun theGenericLayoutBecomesTheXboxOneAndEveryKeyKeepsItOn() {
        val pad = Pad(generic)
        // Scan code, Generic.kl's key, the button printed there: square, cross, circle, triangle, L1, R1, L2, R2, share, options, L3, R3, PS, touchpad.
        val keys = listOf(
            Triple(304, KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_X),
            Triple(305, KeyEvent.KEYCODE_BUTTON_B, KeyEvent.KEYCODE_BUTTON_A),
            Triple(306, KeyEvent.KEYCODE_BUTTON_C, KeyEvent.KEYCODE_BUTTON_B),
            Triple(307, KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_Y),
            Triple(308, KeyEvent.KEYCODE_BUTTON_Y, KeyEvent.KEYCODE_BUTTON_L1),
            Triple(309, KeyEvent.KEYCODE_BUTTON_Z, KeyEvent.KEYCODE_BUTTON_R1),
            Triple(310, KeyEvent.KEYCODE_BUTTON_L1, KeyEvent.KEYCODE_BUTTON_L2),
            Triple(311, KeyEvent.KEYCODE_BUTTON_R1, KeyEvent.KEYCODE_BUTTON_R2),
            Triple(312, KeyEvent.KEYCODE_BUTTON_L2, KeyEvent.KEYCODE_BUTTON_SELECT),
            Triple(313, KeyEvent.KEYCODE_BUTTON_R2, KeyEvent.KEYCODE_BUTTON_START),
            Triple(314, KeyEvent.KEYCODE_BUTTON_SELECT, KeyEvent.KEYCODE_BUTTON_THUMBL),
            Triple(315, KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_BUTTON_THUMBR),
            Triple(316, KeyEvent.KEYCODE_BUTTON_MODE, KeyEvent.KEYCODE_BUTTON_MODE),
            Triple(317, KeyEvent.KEYCODE_BUTTON_THUMBL, KeyEvent.KEYCODE_BUTTON_THUMBL),
            Triple(318, KeyEvent.KEYCODE_BUTTON_THUMBR, KeyEvent.KEYCODE_BUTTON_THUMBR),
        )
        for ((scanCode, raw, game) in keys) {
            assertEquals(game, pad.down(scanCode, raw))
            assertEquals(game, pad.up(scanCode, raw))
        }
        // A D-pad key, a key an app injected and a key outside the gamepad range say nothing about the layout.
        assertEquals(KeyEvent.KEYCODE_DPAD_UP, pad.down(103, KeyEvent.KEYCODE_DPAD_UP))
        assertEquals(KeyEvent.KEYCODE_BUTTON_X, pad.down(0, KeyEvent.KEYCODE_BUTTON_A))
        assertTrue(pad.corrected)
    }

    @Test fun oneKeyOutsideGenericKlStopsTheCorrectionUntilThePadReconnects() {
        // A DualSense driven by hid-playstation shares cross, circle, L1, R1... with Generic.kl; square and triangle tell them apart.
        val pad = Pad(generic)
        assertEquals(KeyEvent.KEYCODE_BUTTON_X, pad.down(304, KeyEvent.KEYCODE_BUTTON_A))       // cross, still taken for square
        assertEquals(KeyEvent.KEYCODE_BUTTON_X, pad.up(304, KeyEvent.KEYCODE_BUTTON_A))
        assertEquals(KeyEvent.KEYCODE_BUTTON_X, pad.down(308, KeyEvent.KEYCODE_BUTTON_X))       // square: Generic.kl has Y there
        assertFalse(pad.corrected)
        assertEquals(KeyEvent.KEYCODE_BUTTON_X, pad.up(308, KeyEvent.KEYCODE_BUTTON_X))
        assertEquals(KeyEvent.KEYCODE_BUTTON_A, pad.down(304, KeyEvent.KEYCODE_BUTTON_A))
        assertEquals(KeyEvent.KEYCODE_BUTTON_START, pad.down(315, KeyEvent.KEYCODE_BUTTON_START))
        // Its triggers are not on RX/RY either.
        assertEquals(0f, pad.sample(MotionEvent.AXIS_RX to 1f).lt)
        // Android re-describing the same connection changes nothing.
        pad.signals = generic
        assertFalse(pad.corrected)
        assertTrue(Pad(generic).corrected)
    }

    @Test fun aReleaseMatchesItsPressEvenWhenTheCorrectionStopsInBetween() {
        val pad = Pad(generic)
        assertEquals(KeyEvent.KEYCODE_BUTTON_X, pad.down(304, KeyEvent.KEYCODE_BUTTON_A))
        assertEquals(KeyEvent.KEYCODE_BUTTON_THUMBR, pad.down(315, KeyEvent.KEYCODE_BUTTON_START))
        pad.down(307, KeyEvent.KEYCODE_BUTTON_Y)                                                  // the proof
        assertEquals(KeyEvent.KEYCODE_BUTTON_X, pad.down(304, KeyEvent.KEYCODE_BUTTON_A, repeatCount = 3))
        assertEquals(KeyEvent.KEYCODE_BUTTON_X, pad.up(304, KeyEvent.KEYCODE_BUTTON_A))
        assertEquals(KeyEvent.KEYCODE_BUTTON_THUMBR, pad.up(315, KeyEvent.KEYCODE_BUTTON_START))
        // The next presses are the pad's own.
        assertEquals(KeyEvent.KEYCODE_BUTTON_A, pad.down(304, KeyEvent.KEYCODE_BUTTON_A))
        assertEquals(KeyEvent.KEYCODE_BUTTON_A, pad.up(304, KeyEvent.KEYCODE_BUTTON_A))
    }

    @Test fun aPressWhoseReleaseWasLostDoesNotHoldItsOldMeaning() {
        val pad = Pad(generic)
        assertEquals(KeyEvent.KEYCODE_BUTTON_X, pad.down(304, KeyEvent.KEYCODE_BUTTON_A))       // its release went to another window
        pad.down(307, KeyEvent.KEYCODE_BUTTON_Y)
        assertEquals(KeyEvent.KEYCODE_BUTTON_A, pad.down(304, KeyEvent.KEYCODE_BUTTON_A))
        assertEquals(KeyEvent.KEYCODE_BUTTON_A, pad.up(304, KeyEvent.KEYCODE_BUTTON_A))
    }

    @Test fun androidsFallbackKeysProveNothing() {
        // Generic.kcm turns an unused BUTTON_A into DPAD_CENTER with the same scan code.
        val pad = Pad(generic)
        assertEquals(KeyEvent.KEYCODE_DPAD_CENTER, pad.down(304, KeyEvent.KEYCODE_DPAD_CENTER, flags = KeyEvent.FLAG_FALLBACK))
        assertTrue(pad.corrected)
        // It is the raw key's click, or Back, all the same: a corrected pad's screens drop it, any other pad's keep it.
        assertTrue(pad.isWrongFallback(304, KeyEvent.FLAG_FALLBACK))
        assertFalse(pad.isWrongFallback(304, 0))
        assertFalse(Pad(generic.copy(hasButtonC = false)).isWrongFallback(304, KeyEvent.FLAG_FALLBACK))
        // The arrows Android makes of the D-pad and the left stick (no scan code) still move the focus.
        assertFalse(pad.isWrongFallback(0, KeyEvent.FLAG_FALLBACK))
        assertEquals(KeyEvent.KEYCODE_DPAD_UP, pad.down(0, KeyEvent.KEYCODE_DPAD_UP, flags = KeyEvent.FLAG_FALLBACK))
        assertTrue(pad.corrected)
    }

    @Test fun genericTriggersOnRxAndRyBecomeTravelAndTheStickStaysOnZAndRz() {
        val pad = Pad(generic)
        val axes = pad.sample(
            MotionEvent.AXIS_X to 0.25f,
            MotionEvent.AXIS_Y to -0.5f,
            MotionEvent.AXIS_Z to 0.7f,
            MotionEvent.AXIS_RZ to -0.3f,
            MotionEvent.AXIS_RX to 0.004f,
            MotionEvent.AXIS_RY to 1f,
        )
        assertEquals(0.25f, axes.lx, 0.001f)
        assertEquals(-0.5f, axes.ly, 0.001f)
        assertEquals(0.7f, axes.rx, 0.001f)
        assertEquals(-0.3f, axes.ry, 0.001f)
        assertEquals(0.5f, axes.lt, 0.01f)
        assertEquals(1.0f, axes.rt, 0.001f)

        val rest = pad.sample(MotionEvent.AXIS_RX to -1f, MotionEvent.AXIS_RY to -1f)
        assertEquals(0f, rest.lt, 0.001f)
        assertEquals(0f, rest.rt, 0.001f)
        // Android reads exactly 0 until an axis first moves: an untouched trigger is not half pulled.
        val untouched = pad.sample(MotionEvent.AXIS_Z to 0.004f, MotionEvent.AXIS_RZ to 0.004f)
        assertEquals(0f, untouched.lt)
        assertEquals(0f, untouched.rt)

        // Unsigned 0..1 RX/RY also normalize cleanly
        assertEquals(0.4f, SonyPadLayout.normalizeTrigger(0.4f, AxisRange(0f, 1f)), 0.001f)
        assertEquals(0f, SonyPadLayout.normalizeTrigger(Float.NaN, AxisRange(-1f, 1f)), 0.001f)
    }

    @Test fun twoTriggersRestingOnZAndRzStopTheCorrection() {
        val pad = Pad(generic)
        // One stick in its round gate: full left, or up and left at once.
        pad.sample(MotionEvent.AXIS_Z to -1f, MotionEvent.AXIS_RZ to 0.05f)
        pad.sample(MotionEvent.AXIS_Z to -0.86f, MotionEvent.AXIS_RZ to -0.84f)
        assertTrue(pad.corrected)
        // At rest: the camera is still, and RX/RY move it from now on.
        assertEquals(PadAxes(), pad.sample(MotionEvent.AXIS_Z to -1f, MotionEvent.AXIS_RZ to -1f))
        assertFalse(pad.corrected)
        assertEquals(PadAxes(rx = 0.7f, ry = -0.2f, lt = 1f, rt = 0f),
            pad.sample(MotionEvent.AXIS_Z to 1f, MotionEvent.AXIS_RZ to -1f, MotionEvent.AXIS_RX to 0.7f, MotionEvent.AXIS_RY to -0.2f))
        assertEquals(KeyEvent.KEYCODE_BUTTON_A, pad.down(304, KeyEvent.KEYCODE_BUTTON_A))
    }

    @Test fun theLogSaysWhoThePadIsAndWhatWasDecided() {
        assertEquals("054C:09CC BUTTON_C yes, BUTTON_Z yes, trigger axes none, Sony correction on", Pad(generic).summary)
        val official = DeviceSignals(SonyPadLayout.SONY_VENDOR_ID, 0x0CE6, hasButtonC = true,
            triggerAxes = setOf(MotionEvent.AXIS_LTRIGGER, MotionEvent.AXIS_RTRIGGER))
        assertEquals("054C:0CE6 BUTTON_C yes, BUTTON_Z no, trigger axes LTRIGGER+RTRIGGER, Sony correction off", Pad(official).summary)
        assertEquals("054C:09CC BUTTON_C no, BUTTON_Z no, trigger axes none, Sony correction off, triggers on Z/RZ",
            Pad(generic.copy(hasButtonC = false, hasButtonZ = false)).summary)
        val pad = Pad(generic)
        assertEquals(null, pad.proof)
        pad.down(308, KeyEvent.KEYCODE_BUTTON_X)
        assertEquals("scan code 308 is key 99, Generic.kl has 100", pad.proof)
        pad.down(307, KeyEvent.KEYCODE_BUTTON_Y)
        assertEquals("the first proof stays", "scan code 308 is key 99, Generic.kl has 100", pad.proof)
    }
}
