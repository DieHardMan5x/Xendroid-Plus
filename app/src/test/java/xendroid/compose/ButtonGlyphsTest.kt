package xendroid.compose

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import xendroid.compose.gamepad.ButtonGlyphStyle
import xendroid.compose.gamepad.ButtonGlyphs
import xendroid.compose.gamepad.ControlId
import xendroid.compose.gamepad.Kc
import xendroid.compose.gamepad.OnScreenControl
import xendroid.compose.ui.design.XdColors
import xendroid.compose.ui.design.contrastRatio

class ButtonGlyphsTest {
    private fun btn(
        id: ControlId,
        label: String,
        code: Int = Kc.A,
        comboCodes: List<Int> = emptyList(),
        customLabel: String? = null,
    ) = OnScreenControl.Button(
        id = id,
        xFraction = 0.5f,
        yFraction = 0.5f,
        scale = 1f,
        visible = true,
        baseSizeDp = 64f,
        label = label,
        keyCode = code,
        comboCodes = comboCodes,
        customLabel = customLabel,
    )

    @Test
    fun styleCycleAndParseSupportAllFourFamilies() {
        assertEquals(ButtonGlyphStyle.AUTO, ButtonGlyphStyle.parse(null))
        assertEquals(ButtonGlyphStyle.AUTO, ButtonGlyphStyle.parse("auto"))
        assertEquals(ButtonGlyphStyle.XBOX, ButtonGlyphStyle.parse("xbox"))
        assertEquals(ButtonGlyphStyle.PLAYSTATION, ButtonGlyphStyle.parse("PlayStation"))
        assertEquals(ButtonGlyphStyle.NINTENDO, ButtonGlyphStyle.parse("NINTENDO"))
        assertEquals(ButtonGlyphStyle.AUTO, ButtonGlyphStyle.parse("unknown"))

        assertEquals(ButtonGlyphStyle.XBOX, ButtonGlyphStyle.AUTO.next())
        assertEquals(ButtonGlyphStyle.PLAYSTATION, ButtonGlyphStyle.XBOX.next())
        assertEquals(ButtonGlyphStyle.NINTENDO, ButtonGlyphStyle.PLAYSTATION.next())
        assertEquals(ButtonGlyphStyle.AUTO, ButtonGlyphStyle.NINTENDO.next())

        assertEquals(ButtonGlyphStyle.NINTENDO, ButtonGlyphStyle.AUTO.previous())
        assertEquals(ButtonGlyphStyle.PLAYSTATION, ButtonGlyphStyle.NINTENDO.previous())
    }

    @Test
    fun detectsVendorIdsForSonyNintendoAndXbox() {
        assertEquals(ButtonGlyphStyle.PLAYSTATION, ButtonGlyphs.detectFromVendorProduct(0x054C, 0x0CE6))
        assertEquals(ButtonGlyphStyle.NINTENDO, ButtonGlyphs.detectFromVendorProduct(0x057E, 0x2009))
        assertEquals(ButtonGlyphStyle.XBOX, ButtonGlyphs.detectFromVendorProduct(0x045E, 0x0B13))
        assertEquals(ButtonGlyphStyle.XBOX, ButtonGlyphs.detectFromVendorProduct(0x1234, 0x5678))

        assertEquals(
            ButtonGlyphStyle.PLAYSTATION,
            ButtonGlyphs.detectFromDevices(listOf(0x9999 to 0x0001, 0x054C to 0x09CC)),
        )
        assertEquals(
            ButtonGlyphStyle.NINTENDO,
            ButtonGlyphs.detectFromDevices(listOf(0x057E to 0x2009)),
        )
        assertEquals(ButtonGlyphStyle.XBOX, ButtonGlyphs.detectFromDevices(emptyList()))
    }

    @Test
    fun resolveUsesConnectedDevicesOnlyForAuto() {
        val sonyOnly = listOf(0x054C to 0x0CE6)
        assertEquals(ButtonGlyphStyle.PLAYSTATION, ButtonGlyphs.resolve(ButtonGlyphStyle.AUTO, sonyOnly))
        assertEquals(ButtonGlyphStyle.XBOX, ButtonGlyphs.resolve(ButtonGlyphStyle.XBOX, sonyOnly))
        assertEquals(ButtonGlyphStyle.NINTENDO, ButtonGlyphs.resolve(ButtonGlyphStyle.NINTENDO, sonyOnly))
    }

    @Test
    fun mapsPlayStationAndNintendoLabelsAndMacros() {
        assertEquals("✕", ButtonGlyphs.mapLabel("A", ButtonGlyphStyle.PLAYSTATION))
        assertEquals("○", ButtonGlyphs.mapLabel("B", ButtonGlyphStyle.PLAYSTATION))
        assertEquals("□", ButtonGlyphs.mapLabel("X", ButtonGlyphStyle.PLAYSTATION))
        assertEquals("△", ButtonGlyphs.mapLabel("Y", ButtonGlyphStyle.PLAYSTATION))
        assertEquals("L1", ButtonGlyphs.mapLabel("LB", ButtonGlyphStyle.PLAYSTATION))
        assertEquals("R1", ButtonGlyphs.mapLabel("RB", ButtonGlyphStyle.PLAYSTATION))
        assertEquals("L2", ButtonGlyphs.mapLabel("LT", ButtonGlyphStyle.PLAYSTATION))
        assertEquals("R2", ButtonGlyphs.mapLabel("RT", ButtonGlyphStyle.PLAYSTATION))
        assertEquals("Share", ButtonGlyphs.mapLabel("Back", ButtonGlyphStyle.PLAYSTATION))
        assertEquals("Options", ButtonGlyphs.mapLabel("Start", ButtonGlyphStyle.PLAYSTATION))

        assertEquals("B", ButtonGlyphs.mapLabel("A", ButtonGlyphStyle.NINTENDO))
        assertEquals("A", ButtonGlyphs.mapLabel("B", ButtonGlyphStyle.NINTENDO))
        assertEquals("Y", ButtonGlyphs.mapLabel("X", ButtonGlyphStyle.NINTENDO))
        assertEquals("X", ButtonGlyphs.mapLabel("Y", ButtonGlyphStyle.NINTENDO))
        assertEquals("L", ButtonGlyphs.mapLabel("LB", ButtonGlyphStyle.NINTENDO))
        assertEquals("R", ButtonGlyphs.mapLabel("RB", ButtonGlyphStyle.NINTENDO))
        assertEquals("ZL", ButtonGlyphs.mapLabel("LT", ButtonGlyphStyle.NINTENDO))
        assertEquals("ZR", ButtonGlyphs.mapLabel("RT", ButtonGlyphStyle.NINTENDO))
        assertEquals("−", ButtonGlyphs.mapLabel("Back", ButtonGlyphStyle.NINTENDO))
        assertEquals("+", ButtonGlyphs.mapLabel("Start", ButtonGlyphStyle.NINTENDO))

        val macro = btn(ControlId.MACRO_1, "M1", comboCodes = listOf(Kc.LB, Kc.RB, Kc.A))
        assertEquals("L1+R1+✕", ButtonGlyphs.controlLabel(macro, ButtonGlyphStyle.PLAYSTATION))
        assertEquals("L+R+B", ButtonGlyphs.controlLabel(macro, ButtonGlyphStyle.NINTENDO))

        val customMacro = btn(ControlId.MACRO_2, "M2", comboCodes = listOf(Kc.X, Kc.Y), customLabel = "DASH")
        assertEquals("DASH", ButtonGlyphs.controlLabel(customMacro, ButtonGlyphStyle.NINTENDO))
    }

    @Test
    fun metroTouchFg3MeetsWcagAaContrastOverS3() {
        val ratio = contrastRatio(XdColors.MetroTouch.fg3, XdColors.MetroTouch.s3)
        assertTrue("Expected MetroTouch fg3/s3 contrast >= 4.5, got $ratio", ratio >= 4.5f)
    }
}
