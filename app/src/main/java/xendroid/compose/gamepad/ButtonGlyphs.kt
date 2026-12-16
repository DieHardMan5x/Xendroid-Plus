package xendroid.compose.gamepad

import android.content.Context
import android.view.InputDevice
import androidx.core.content.edit

/** Visual glyph family for on-screen touch controls and UI controller hints. */
enum class ButtonGlyphStyle(val key: String) {
    AUTO("auto"),
    XBOX("xbox"),
    PLAYSTATION("playstation"),
    NINTENDO("nintendo");

    fun next(): ButtonGlyphStyle = entries[(ordinal + 1) % entries.size]

    fun previous(): ButtonGlyphStyle = entries[(ordinal - 1 + entries.size) % entries.size]

    companion object {
        fun parse(raw: String?): ButtonGlyphStyle =
            entries.firstOrNull { it.key.equals(raw, ignoreCase = true) || it.name.equals(raw, ignoreCase = true) }
                ?: AUTO
    }
}

/**
 * Unified glyph resolver & label mapper supporting Auto (USB/BT VID/PID detection), Xbox,
 * PlayStation (`✕/○/□/△`, `L1/R1/L2/R2`, `Share/Options`), and Nintendo (`B/A/Y/X`,
 * `L/R/ZL/ZR`, `−/+`), shared across touch overlay, editor, `CHints`, Guide, TestPad, and Keymap.
 */
object ButtonGlyphs {
    const val PREFS = "button_glyphs"
    const val KEY_STYLE = "button_glyph_style"

    const val VENDOR_SONY = 0x054C
    const val VENDOR_NINTENDO = 0x057E
    const val VENDOR_MICROSOFT = 0x045E

    fun read(context: Context): ButtonGlyphStyle {
        val raw = context.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .getString(KEY_STYLE, null)
        return ButtonGlyphStyle.parse(raw)
    }

    fun write(context: Context, style: ButtonGlyphStyle) {
        context.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .edit { putString(KEY_STYLE, style.key) }
    }

    /** Detects glyph family from a single controller's USB/Bluetooth vendor & product IDs. */
    fun detectFromVendorProduct(vendorId: Int, productId: Int = 0): ButtonGlyphStyle {
        // Explicit productId parameter kept for future per-device overrides (e.g. 8BitDo Switch mode).
        @Suppress("UNUSED_VARIABLE")
        val unusedPid = productId
        return when (vendorId) {
            VENDOR_SONY -> ButtonGlyphStyle.PLAYSTATION
            VENDOR_NINTENDO -> ButtonGlyphStyle.NINTENDO
            VENDOR_MICROSOFT -> ButtonGlyphStyle.XBOX
            else -> ButtonGlyphStyle.XBOX
        }
    }

    /**
     * Pure, JVM-testable detection across connected `(vendorId, productId)` pairs.
     * Prefers the first explicitly recognized Sony/Nintendo/Microsoft device; defaults to Xbox.
     */
    fun detectFromDevices(devices: List<Pair<Int, Int>>): ButtonGlyphStyle {
        for ((vid, pid) in devices) {
            when (vid) {
                VENDOR_SONY -> return detectFromVendorProduct(vid, pid)
                VENDOR_NINTENDO -> return detectFromVendorProduct(vid, pid)
                VENDOR_MICROSOFT -> return detectFromVendorProduct(vid, pid)
            }
        }
        return ButtonGlyphStyle.XBOX
    }

    /** Queries Android's connected physical gamepads and detects the active glyph family. */
    fun detectConnectedControllerStyle(): ButtonGlyphStyle = runCatching {
        val pads = ArrayList<Pair<Int, Int>>()
        for (id in InputDevice.getDeviceIds()) {
            val dev = InputDevice.getDevice(id) ?: continue
            if (dev.isVirtual) continue
            val src = dev.sources
            val isPad = (src and InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD ||
                (src and InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
            if (!isPad) continue
            pads.add(dev.vendorId to dev.productId)
        }
        detectFromDevices(pads)
    }.getOrDefault(ButtonGlyphStyle.XBOX)

    /** Resolves [style] to a concrete family (`XBOX`, `PLAYSTATION`, or `NINTENDO`). */
    fun resolve(
        style: ButtonGlyphStyle,
        connectedDevices: List<Pair<Int, Int>>? = null,
    ): ButtonGlyphStyle = when (style) {
        ButtonGlyphStyle.AUTO -> connectedDevices?.let(::detectFromDevices) ?: detectConnectedControllerStyle()
        ButtonGlyphStyle.XBOX,
        ButtonGlyphStyle.PLAYSTATION,
        ButtonGlyphStyle.NINTENDO -> style
    }

    /** Reads the saved preference and resolves `AUTO` against currently connected controllers. */
    fun resolve(context: Context): ButtonGlyphStyle = resolve(read(context))

    /** Maps a single Xbox 360 button label (e.g. `"A"`, `"LB"`, `"Back"`) into [style]. */
    fun mapLabel(label: String, style: ButtonGlyphStyle): String {
        val concrete = if (style == ButtonGlyphStyle.AUTO) ButtonGlyphStyle.XBOX else style
        return when (concrete) {
            ButtonGlyphStyle.XBOX, ButtonGlyphStyle.AUTO -> label
            ButtonGlyphStyle.PLAYSTATION -> when (label) {
                "A" -> "✕"
                "B" -> "○"
                "X" -> "□"
                "Y" -> "△"
                "LB" -> "L1"
                "RB" -> "R1"
                "LT" -> "L2"
                "RT" -> "R2"
                "Back" -> "Share"
                "Start" -> "Options"
                else -> label
            }
            ButtonGlyphStyle.NINTENDO -> when (label) {
                "A" -> "B"
                "B" -> "A"
                "X" -> "Y"
                "Y" -> "X"
                "LB" -> "L"
                "RB" -> "R"
                "LT" -> "ZL"
                "RT" -> "ZR"
                "Back" -> "−"
                "Start" -> "+"
                else -> label
            }
        }
    }

    /** Returns the label to draw on [button] for [style], preserving custom labels. */
    fun controlLabel(button: OnScreenControl.Button, style: ButtonGlyphStyle): String {
        val concrete = if (style == ButtonGlyphStyle.AUTO) ButtonGlyphStyle.XBOX else style
        if (concrete == ButtonGlyphStyle.XBOX) return button.displayLabel()
        if (!button.customLabel.isNullOrBlank()) return button.customLabel
        if (button.id.isMacro && button.comboCodes.isNotEmpty()) {
            val formatted = MacroButtons.sanitizeCombo(button.comboCodes)
                .map { macroCodeLabel(it, concrete) }
                .filter { it.isNotEmpty() }
                .joinToString("+")
            if (formatted.isNotEmpty()) return formatted
        }
        return when (concrete) {
            ButtonGlyphStyle.PLAYSTATION -> when (button.id) {
                ControlId.A -> "✕"
                ControlId.B -> "○"
                ControlId.X -> "□"
                ControlId.Y -> "△"
                ControlId.LB -> "L1"
                ControlId.RB -> "R1"
                ControlId.LT -> "L2"
                ControlId.RT -> "R2"
                ControlId.BACK -> "Share"
                ControlId.START -> "Options"
                ControlId.LS_CLICK -> "L3"
                ControlId.RS_CLICK -> "R3"
                else -> mapLabel(button.displayLabel(), concrete)
            }
            ButtonGlyphStyle.NINTENDO -> when (button.id) {
                ControlId.A -> "B"
                ControlId.B -> "A"
                ControlId.X -> "Y"
                ControlId.Y -> "X"
                ControlId.LB -> "L"
                ControlId.RB -> "R"
                ControlId.LT -> "ZL"
                ControlId.RT -> "ZR"
                ControlId.BACK -> "−"
                ControlId.START -> "+"
                ControlId.LS_CLICK -> "L3"
                ControlId.RS_CLICK -> "R3"
                else -> mapLabel(button.displayLabel(), concrete)
            }
            ButtonGlyphStyle.XBOX, ButtonGlyphStyle.AUTO -> button.displayLabel()
        }
    }

    /** Formats a digital [Kc] code for macro labels in [style]. */
    fun macroCodeLabel(code: Int, style: ButtonGlyphStyle): String =
        mapLabel(MacroButtons.labelOf(code), style)
}
