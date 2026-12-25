package xendroid.compose.gamepad

import android.util.Log
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import java.util.concurrent.ConcurrentHashMap

/**
 * Corrects a Sony DualShock 4 / DualSense (`vendorId == 0x054C`) that Android reads with
 * `Generic.kl` over its plain HID report (older kernels without `hid-playstation`): there cross
 * is `BUTTON_B`, circle is `BUTTON_C` and L2/R2 move `AXIS_RX`/`AXIS_RY`.
 *
 * Correcting a pad that is right already breaks it (#281), so [isGenericLayout] wants every sign
 * of that layout and [Pad] stops at the first input that contradicts it. The game, the app's
 * screens and the controller test all read their input here, so the test shows what the game gets.
 *
 * `Generic.kl` over a kernel driver (`hid-playstation`, `hid-sony`) is the other case: its keys
 * are right, but L2/R2 are on `AXIS_Z`/`AXIS_RZ` and the right stick on `AXIS_RX`/`AXIS_RY`
 * ([Pad.triggersOnZ]).
 */
object SonyPadLayout {
    const val SONY_VENDOR_ID = 0x054C
    private const val TAG = "SonyPadLayout"

    /** What Android says about one connected pad, kept pure for JVM unit tests. */
    data class DeviceSignals(
        val vendorId: Int,
        val productId: Int = 0,
        val hasButtonC: Boolean = false,
        val hasButtonZ: Boolean = false,
        /** The axes among [TRIGGER_AXES] the pad has: a layout made for it, not `Generic.kl`. */
        val triggerAxes: Set<Int> = emptySet(),
        val hasRxOrRy: Boolean = false,
        val zIsUnsignedTrigger: Boolean = false,
        val rzIsUnsignedTrigger: Boolean = false,
    )

    private val TRIGGER_AXES = linkedMapOf(
        MotionEvent.AXIS_LTRIGGER to "LTRIGGER",
        MotionEvent.AXIS_RTRIGGER to "RTRIGGER",
        MotionEvent.AXIS_BRAKE to "BRAKE",
        MotionEvent.AXIS_GAS to "GAS",
    )

    /** `Generic.kl`'s keys for scan codes 304 (`BTN_GAMEPAD`) to 318: one key per scan code. */
    private const val FIRST_SCAN_CODE = 304
    private val GENERIC_KEYS = intArrayOf(
        KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B, KeyEvent.KEYCODE_BUTTON_C,
        KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_Y, KeyEvent.KEYCODE_BUTTON_Z,
        KeyEvent.KEYCODE_BUTTON_L1, KeyEvent.KEYCODE_BUTTON_R1, KeyEvent.KEYCODE_BUTTON_L2, KeyEvent.KEYCODE_BUTTON_R2,
        KeyEvent.KEYCODE_BUTTON_SELECT, KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_BUTTON_MODE,
        KeyEvent.KEYCODE_BUTTON_THUMBL, KeyEvent.KEYCODE_BUTTON_THUMBR,
    )

    /** An axis this close to -1 is a trigger at rest or a stick pushed all the way. */
    private const val FULLY_BACK = -0.98f

    /**
     * True when everything points at `Generic.kl` over the plain HID report: both `BUTTON_C` and
     * `BUTTON_Z` (circle and R1 there; a kernel driver sends neither), no trigger axis, and no
     * trigger on Z/RZ (the right stick there).
     */
    fun isGenericLayout(signals: DeviceSignals): Boolean =
        signals.vendorId == SONY_VENDOR_ID && signals.hasButtonC && signals.hasButtonZ &&
            signals.triggerAxes.isEmpty() && !signals.zIsUnsignedTrigger && !signals.rzIsUnsignedTrigger

    /**
     * One connected pad and the correction it gets. An input that `Generic.kl` cannot produce
     * proves another layout is in use; the correction then stays off until the pad reconnects.
     */
    class Pad(var signals: DeviceSignals) {
        private val pressed = HashMap<Long, Int>()   // scan and key code -> the key the game got

        /** The first input that proved another layout, in words for the log; null while none has. */
        var proof: String? = null
            private set

        val corrected: Boolean get() = proof == null && isGenericLayout(signals)

        private var restedAtMinusOne = false

        /**
         * L2/R2 are on Z/RZ and the right stick on RX/RY: a kernel driver, which sends neither
         * `BUTTON_C` nor `BUTTON_Z`, without a layout of its own (one names the trigger axes), or
         * a pad whose Z and RZ were seen at a trigger's rest.
         */
        val triggersOnZ: Boolean
            get() = signals.triggerAxes.isEmpty() &&
                (restedAtMinusOne || (signals.hasRxOrRy && !signals.hasButtonC && !signals.hasButtonZ))

        val summary: String
            get() = "%04X:%04X BUTTON_C %s, BUTTON_Z %s, trigger axes %s, Sony correction %s%s".format(
                signals.vendorId, signals.productId, yesNo(signals.hasButtonC), yesNo(signals.hasButtonZ),
                TRIGGER_AXES.filterKeys { it in signals.triggerAxes }.values.joinToString("+").ifEmpty { "none" },
                if (corrected) "on" else "off", if (triggersOnZ) ", triggers on Z/RZ" else "",
            )

        /** The key code the game gets for a raw key event. A release always matches its press. */
        fun key(action: Int, scanCode: Int, keyCode: Int, repeatCount: Int = 0, flags: Int = 0): Int {
            // Android's own fallback for an unused key keeps the scan code under another key code.
            if (flags and KeyEvent.FLAG_FALLBACK != 0) return keyCode
            val expected = GENERIC_KEYS.getOrNull(scanCode - FIRST_SCAN_CODE)
            if (proof == null && expected != null && keyCode != expected) {
                proof = "scan code $scanCode is key $keyCode, Generic.kl has $expected"
            }
            val code = if (corrected) remapKeyCode(keyCode) else keyCode
            val id = (scanCode.toLong() shl 32) or (keyCode.toLong() and 0xffffffffL)
            if (action == KeyEvent.ACTION_UP) return pressed.remove(id) ?: code
            if (repeatCount > 0) return pressed[id] ?: code
            pressed[id] = code
            return code
        }

        /** The sticks and triggers the game gets from one raw motion sample. */
        fun axes(ranges: Map<Int, AnalogTriggers.AxisRange>, axis: (Int) -> Float): PadAxes {
            // Android reports Z and RZ as -1..1 for sticks and triggers alike, so only their rest tells: a stick's round
            // gate never lets both reach -1 together, two released triggers do.
            if (signals.triggerAxes.isEmpty() && axis(MotionEvent.AXIS_Z) <= FULLY_BACK && axis(MotionEvent.AXIS_RZ) <= FULLY_BACK) {
                restedAtMinusOne = true
                if (proof == null) proof = "Z and RZ rest at -1, they are triggers"
            }
            fun stick(a: Int) = if (ranges[a]?.isSignedStick == true) axis(a) else 0f
            fun trigger(a: Int) = normalizeTrigger(axis(a), ranges[a])
            val base = AnalogTriggers.resolvePadAxes(ranges, axis)
            return when {
                triggersOnZ -> base.copy(
                    rx = stick(MotionEvent.AXIS_RX), ry = stick(MotionEvent.AXIS_RY),
                    lt = trigger(MotionEvent.AXIS_Z), rt = trigger(MotionEvent.AXIS_RZ),
                )
                corrected && signals.hasRxOrRy -> base.copy(
                    rx = stick(MotionEvent.AXIS_Z), ry = stick(MotionEvent.AXIS_RZ),
                    lt = trigger(MotionEvent.AXIS_RX), rt = trigger(MotionEvent.AXIS_RY),
                )
                else -> base
            }
        }

        /**
         * Android makes its fallback (the Back or click of a key nothing took) from the raw key: the
         * wrong one on a corrected pad. It keeps the button's scan code; the arrows Android makes of
         * the D-pad and the left stick carry the same flag without one, and move the focus.
         */
        fun isWrongFallback(scanCode: Int, flags: Int): Boolean =
            corrected && scanCode != 0 && flags and KeyEvent.FLAG_FALLBACK != 0

        private fun yesNo(value: Boolean) = if (value) "yes" else "no"
    }

    /**
     * Remaps `Generic.kl` Sony HID buttons to standard Android Xbox-compatible keycodes:
     * - Square (`BUTTON_A`) -> `BUTTON_X`
     * - Cross (`BUTTON_B`) -> `BUTTON_A`
     * - Circle (`BUTTON_C`) -> `BUTTON_B`
     * - Triangle (`BUTTON_X`) -> `BUTTON_Y`
     * - L1 (`BUTTON_Y`) -> `BUTTON_L1`
     * - R1 (`BUTTON_Z`) -> `BUTTON_R1`
     * - L2 (`BUTTON_L1`) -> `BUTTON_L2`
     * - R2 (`BUTTON_R1`) -> `BUTTON_R2`
     * - Share (`BUTTON_L2`) -> `BUTTON_SELECT`
     * - Options (`BUTTON_R2`) -> `BUTTON_START`
     * - L3 (`BUTTON_SELECT`) -> `BUTTON_THUMBL`
     * - R3 (`BUTTON_START`) -> `BUTTON_THUMBR`
     */
    private fun remapKeyCode(keyCode: Int): Int = when (keyCode) {
        KeyEvent.KEYCODE_BUTTON_A -> KeyEvent.KEYCODE_BUTTON_X
        KeyEvent.KEYCODE_BUTTON_B -> KeyEvent.KEYCODE_BUTTON_A
        KeyEvent.KEYCODE_BUTTON_C -> KeyEvent.KEYCODE_BUTTON_B
        KeyEvent.KEYCODE_BUTTON_X -> KeyEvent.KEYCODE_BUTTON_Y
        KeyEvent.KEYCODE_BUTTON_Y -> KeyEvent.KEYCODE_BUTTON_L1
        KeyEvent.KEYCODE_BUTTON_Z -> KeyEvent.KEYCODE_BUTTON_R1
        KeyEvent.KEYCODE_BUTTON_L1 -> KeyEvent.KEYCODE_BUTTON_L2
        KeyEvent.KEYCODE_BUTTON_R1 -> KeyEvent.KEYCODE_BUTTON_R2
        KeyEvent.KEYCODE_BUTTON_L2 -> KeyEvent.KEYCODE_BUTTON_SELECT
        KeyEvent.KEYCODE_BUTTON_R2 -> KeyEvent.KEYCODE_BUTTON_START
        KeyEvent.KEYCODE_BUTTON_SELECT -> KeyEvent.KEYCODE_BUTTON_THUMBL
        KeyEvent.KEYCODE_BUTTON_START -> KeyEvent.KEYCODE_BUTTON_THUMBR
        else -> keyCode
    }

    /** Normalizes a trigger axis value within [range] (`-1..1` or `0..1`) to `0f..1f`. */
    fun normalizeTrigger(value: Float, range: AnalogTriggers.AxisRange?): Float {
        // An axis reads exactly 0 until it first moves (Android starts every axis there), and a released trigger has not moved yet.
        if (range == null || !value.isFinite() || value == 0f) return 0f
        val span = range.max - range.min
        if (!span.isFinite() || span <= 0f) return 0f
        return ((value - range.min) / span).coerceIn(0f, 1f)
    }

    private val pads = ConcurrentHashMap<Int, Pad>()

    /** Told once per pad, in words, when an input stops its correction; the game's screen puts it in the session log. */
    @Volatile var onCorrectionStopped: ((deviceId: Int, why: String) -> Unit)? = null

    /** The pad disconnected: what it proved goes with it. */
    fun forgetDevice(deviceId: Int) {
        pads.remove(deviceId)
    }

    /** Android described the same connection again: its signals are read again, what it proved stays. */
    fun refreshDevice(deviceId: Int) {
        val pad = pads[deviceId] ?: return
        InputDevice.getDevice(deviceId)?.let { pad.signals = inspectDevice(it) }
    }

    /** The one log line of a controller: vendor:product, BUTTON_C, BUTTON_Z, trigger axes and whether it is corrected. */
    fun describe(device: InputDevice): String = (padOf(device.id, device) ?: Pad(inspectDevice(device))).summary

    /** The state of a Sony pad; null for any other device. A pad that just disconnected still answers for its last releases. */
    private fun padOf(deviceId: Int, device: InputDevice?): Pad? {
        pads[deviceId]?.let { return it }
        if (device == null || device.vendorId != SONY_VENDOR_ID) return null
        return Pad(inspectDevice(device)).also { pads[deviceId] = it }
    }

    private fun inspectDevice(device: InputDevice): DeviceSignals {
        fun range(axis: Int) = device.getMotionRange(axis, InputDevice.SOURCE_JOYSTICK) ?: device.getMotionRange(axis)
        fun unsigned(axis: Int) = range(axis)?.let { AnalogTriggers.AxisRange(it.min, it.max).isUnsignedTrigger } == true
        val keys = runCatching { device.hasKeys(KeyEvent.KEYCODE_BUTTON_C, KeyEvent.KEYCODE_BUTTON_Z) }.getOrNull()
        return DeviceSignals(
            vendorId = device.vendorId,
            productId = device.productId,
            hasButtonC = keys?.getOrNull(0) == true,
            hasButtonZ = keys?.getOrNull(1) == true,
            triggerAxes = TRIGGER_AXES.keys.filterTo(LinkedHashSet()) { range(it) != null },
            hasRxOrRy = range(MotionEvent.AXIS_RX) != null || range(MotionEvent.AXIS_RY) != null,
            zIsUnsignedTrigger = unsigned(MotionEvent.AXIS_Z),
            rzIsUnsignedTrigger = unsigned(MotionEvent.AXIS_RZ),
        )
    }

    /** Runs [read] and reports, once, the correction it stopped. */
    private inline fun <T> Pad.reporting(deviceId: Int, read: Pad.() -> T): T {
        val before = corrected
        val result = read()
        val why = proof
        if (before && why != null) {
            val line = "%04X:%04X Sony correction off: %s".format(signals.vendorId, signals.productId, why)
            Log.i(TAG, line)
            onCorrectionStopped?.invoke(deviceId, line)
        }
        return result
    }

    /** The key event the game gets: [event] itself, or its corrected copy for a Sony pad on the generic layout. */
    fun remapKeyEvent(event: KeyEvent): KeyEvent {
        val pad = padOf(event.deviceId, event.device) ?: return event
        val code = pad.reporting(event.deviceId) { key(event.action, event.scanCode, event.keyCode, event.repeatCount, event.flags) }
        if (code == event.keyCode) return event
        return KeyEvent(
            event.downTime,
            event.eventTime,
            event.action,
            code,
            event.repeatCount,
            event.metaState,
            event.deviceId,
            event.scanCode,
            event.flags,
            event.source,
        )
    }

    /**
     * The key event a window of the app's own screens gets: [remapKeyEvent]'s, or null for a
     * fallback Android made from the wrong key. Each window corrects what the system hands it,
     * once: a corrected key read again would look like another layout.
     */
    fun screenKeyEvent(event: KeyEvent): KeyEvent? =
        if (padOf(event.deviceId, event.device)?.isWrongFallback(event.scanCode, event.flags) == true) null else remapKeyEvent(event)

    /** The [PadAxes] the game gets from [event], with a Sony pad's sticks and triggers where they are. */
    fun readPadAxes(event: MotionEvent): PadAxes {
        val device = event.device
        val pad = padOf(event.deviceId, device)
        if (device == null || pad == null) return AnalogTriggers.readPadAxes(event)
        val ranges = AnalogTriggers.rangesOf(device, event.source)
        return pad.reporting(event.deviceId) { axes(ranges) { event.getAxisValue(it) } }
    }
}
