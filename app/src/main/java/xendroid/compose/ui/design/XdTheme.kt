package xendroid.compose.ui.design

import android.content.SharedPreferences
import android.hardware.input.InputManager
import android.provider.Settings
import androidx.compose.material3.ColorScheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Typography
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.ReadOnlyComposable
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.padding
import androidx.compose.ui.draw.shadow
import androidx.compose.foundation.background
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.RectangleShape
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.compositeOver
import androidx.compose.ui.graphics.luminance
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.Font
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontVariation
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.em
import androidx.compose.ui.unit.sp
import xendroid.compose.R
import xendroid.compose.gamepad.ButtonGlyphStyle
import xendroid.compose.gamepad.ButtonGlyphs
import kotlin.math.max
import kotlin.math.min

/** Primitive -> semantic spacing scale on a 4/8 dp rhythm. */
object XdSpace {
    val xxs: Dp = 2.dp
    val xs: Dp = 4.dp
    val sm: Dp = 8.dp
    val md: Dp = 12.dp
    val lg: Dp = 16.dp
    val xl: Dp = 20.dp
    val xxl: Dp = 24.dp
}

/** Component corner radius tokens. */
object XdRadius {
    val xs: Dp = 6.dp
    val sm: Dp = 9.dp
    val md: Dp = 12.dp
    val lg: Dp = 16.dp
    val sheet: Dp = 22.dp
    val pill: Int = 50
}

/** Shared sizing & touch-target tokens (Android 48 dp minimum). */
object XdSize {
    val touchMin: Dp = 48.dp
    val iconSm: Dp = 16.dp
    val iconMd: Dp = 20.dp
    val iconLg: Dp = 24.dp
    val railWidth: Dp = 72.dp
    val railItemWidth: Dp = 60.dp
    val scrollFade: Dp = 20.dp
}

/** Motion duration tokens; pair with [rememberReducedMotion] to honor system accessibility settings. */
object XdMotion {
    const val FAST_MS: Int = 140
    const val NORMAL_MS: Int = 210
    const val EXIT_MS: Int = 160
    const val CAROUSEL_MS: Int = 260
}

/** True when Android's "Remove animations" (animator_duration_scale == 0) is active. */
@Composable
fun rememberReducedMotion(): Boolean {
    val context = LocalContext.current
    return remember(context) {
        runCatching {
            Settings.Global.getFloat(context.contentResolver, Settings.Global.ANIMATOR_DURATION_SCALE, 1f) == 0f
        }.getOrDefault(false)
    }
}

/** WCAG 2.x relative contrast ratio between two opaque colors (1.0..21.0). */
fun contrastRatio(foreground: Color, background: Color): Float {
    val fg = if (foreground.alpha < 1f) foreground.compositeOver(background) else foreground
    val l1 = fg.luminance()
    val l2 = background.luminance()
    return (max(l1, l2) + 0.05f) / (min(l1, l2) + 0.05f)
}

/**
 * The look every screen takes: the standard one, or the Xbox 360 Experience's, after the 2012
 * Metro dashboard (dark greys and Xbox green, Open Sans standing in for Segoe, lowercase titles
 * and square corners). Set at start and whenever the experience is turned on or off; it is
 * snapshot state, so the colours, text styles and shapes read from it follow it as it changes.
 */
object XdSkin {
    var x360: Boolean by mutableStateOf(false)
}

/** A rounded corner of the standard look; square in the Xbox 360 Experience, as Metro drew everything. */
fun xdRound(radius: Dp): Shape = if (XdSkin.x360) RectangleShape else RoundedCornerShape(radius)

/** [xdRound] with a radius per corner. */
fun xdRoundCorners(topStart: Dp = 0.dp, topEnd: Dp = 0.dp, bottomEnd: Dp = 0.dp, bottomStart: Dp = 0.dp): Shape =
    if (XdSkin.x360) RectangleShape
    else RoundedCornerShape(topStart = topStart, topEnd = topEnd, bottomEnd = bottomEnd, bottomStart = bottomStart)

/** Fully rounded ends in the standard look; square in the Xbox 360 Experience. */
fun xdPill(): Shape = if (XdSkin.x360) RectangleShape else RoundedCornerShape(50)

/**
 * The Xbox 360 Experience's backdrop behind every screen, the dashboard's floor: charcoal at the
 * top, grey through the middle, near white low down, and a short dark shade along the very foot
 * so white words there stay readable.
 */
val MetroFloorTop = Color(0xFF2A2D2C)
val MetroFloorMid = Color(0xFF5E6361)
val MetroFloorBottom = Color(0xFFEDEFEE)
val MetroFloorFoot = Color(0xFF2E3231)

/** The fixed colours of the Metro screens that stay the same in every theme. */
val MetroPaper = Color(0xFFF8F9F8)
val MetroSheetHead = Color(0xFF2E3231)
val MetroSheetFoot = Color(0xFFD5D9D8)
val MetroIconInk = Color(0xFF4A4F4D)
val MetroHairline = Color(0x24000000)
val MetroNoPicture = Color(0xFF9AA09E)
val MetroSlotGround = Color(0xFF1E2120)
val MetroBackdrop: Brush = Brush.verticalGradient(
    0f to MetroFloorTop, 0.42f to MetroFloorMid, 0.7f to MetroFloorBottom, 1f to MetroFloorFoot,
)

/**
 * The redesign's tokens (docs/ui-redesign/bc): one dark set of colours for touch (B) and a
 * second for controller mode (C), where surfaces are translucent over the cover's colour and
 * the targets are larger. Every screen reads them through [Xd]; Material components get the
 * same colours through the [ColorScheme] built from them.
 */
@Immutable
data class XdColors(
    val bg: Color,
    val s1: Color,
    val s2: Color,
    val s3: Color,
    val s4: Color,
    val sheet: Color,
    val line: Color,
    val line2: Color,
    val fg: Color,
    val fg2: Color,
    val fg3: Color,
    val acc: Color,
    val onAcc: Color,
    /** The cover's colour behind controller-mode screens. */
    val dyn: Color,
    val controller: Boolean,
    /**
     * Status colours (compatibility dots, success / warning / error words): pale on the dark
     * sets, where they read; deeper on the light Metro panel ([metroPanel]), where pale ones
     * vanish into the white.
     */
    val playable: Color = Color(0xFF7BD77D),
    val ingame: Color = Color(0xFFE8C55A),
    val intro: Color = Color(0xFFEC9B52),
    val boots: Color = Color(0xFFE8765C),
    val nothing: Color = Color(0xFFE4555C),
    val none: Color = Color(0xFF93A198),
    /** The words of an error and of a destructive button; red on dark is too dim for words. */
    val errInk: Color = Color(0xFFFF9EA2),
    val dangerInk: Color = Color(0xFFFFB3B5),
    /** Favourite star yellow. */
    val favorite: Color = Color(0xFFF3CF55),
    /** Scrim behind drawers and modal sheets; strong enough for legibility over bright scenes. */
    val scrim: Color = Color(0x99000000),
    /** Crisp edge separating floating drawers/sheets from dark scenes behind them. */
    val panelBorder: Color = Color(0x24DCE8E1),
    /** Monospace code/TOML/log container colors. */
    val codeBg: Color = Color(0xFF0A0E0C),
    val codeFg: Color = Color(0xFFD7E2DB),
    /** Transient toast surface & foreground. */
    val toastBg: Color = Color(0xF7161C19),
    val toastFg: Color = Color(0xFFEEF4EF),
    /** A setting the core already had and the app shows now ("NOVO"). */
    val exposed: Color = Color(0xFF80B8FF),
    /** Changed from the default (global screens). */
    val changed: Color = Color(0xFFC7A0FF),
    /** A mid-grey ground, where no coloured word reads: states stand on a dark plate of their own ([XdTone], [statePlate]). */
    val plates: Boolean = false,
) {
    /**
     * [acc] as a fill under [onAcc] words: the Metro greens are too pale for small white type, so there the fill is the
     * same hue darkened until it reads; elsewhere it is [acc] itself.
     */
    val accFill: Color by lazy {
        var fill = acc
        var dim = 0f
        while (onAcc == Color.White && dim < 1f && contrastRatio(onAcc, fill) < 4.5f) {
            dim += 0.01f
            fill = lerp(acc, Color.Black, dim)
        }
        fill
    }
    /** What loose words may stand on. */
    private val grounds: List<Color> by lazy { listOf(bg, s1, s2, s3, sheet).map { solid(it) } }

    /** [ink] taken towards black or white, no further than it needs to read (4.5:1) on every one of [on]. */
    private fun readable(ink: Color, on: List<Color> = grounds): Color {
        val end = if (fg.luminance() < 0.5f) Color.Black else Color.White
        var out = ink
        var step = 0
        while (step < 100 && on.any { contrastRatio(out, it) < 4.5f }) out = lerp(ink, end, ++step / 100f)
        return out
    }

    /** [acc], and the state colours, as loose words. On the grey pane they end up near white: there a state goes on its plate. */
    val accText by lazy { readable(acc) }
    val warn by lazy { readable(ingame) }
    val ok by lazy { readable(playable) }
    val errText by lazy { readable(errInk) }
    val dangerText by lazy { readable(dangerInk) }

    private fun tone(hue: Color, alpha: Float, ink: Color = hue): XdTone {
        if (plates) {
            val ground = lerp(MetroPlate, hue, 0.1f)
            val word = readable(ink, listOf(ground))
            return XdTone(ground, word, word)
        }
        val ground = hue.copy(alpha = alpha)
        return XdTone(ground, readable(ink, grounds.map { ground.compositeOver(it) }), readable(ink))
    }

    val okTone by lazy { tone(playable, 0.16f) }
    val warnTone by lazy { tone(ingame, 0.16f) }
    val errorTone by lazy { tone(nothing, 0.18f, errInk) }
    val dangerTone by lazy { tone(nothing, 0.22f, dangerInk) }
    val accTone by lazy { tone(acc, 0.18f) }
    val newTone by lazy { tone(exposed, 0.17f) }
    val changedTone by lazy { tone(changed, 0.2f) }
    private val statusTones by lazy { CompatTone.entries.map { tone(status(it), 0.15f) } }
    fun statusTone(s: CompatTone): XdTone = statusTones[s.ordinal]

    /** A line under the controller's cursor (menus, tiles, slots), its words unchanged on it. */
    val lit: Color by lazy { (if (plates) accFill.copy(alpha = 0.55f) else acc.copy(alpha = 0.16f)).compositeOver(solid(s1)) }

    /** Corner of a cover: square-ish in touch mode, rounder on the big controller carousel. */
    val coverRadius: Dp get() = if (controller) 12.dp else 7.dp

    companion object {
        val Touch = XdColors(
            bg = Color(0xFF0F1214), s1 = Color(0xFF15191C), s2 = Color(0xFF1B2024), s3 = Color(0xFF252B30),
            s4 = Color(0xFF30373D), sheet = Color(0xFF171C1F),
            line = Color(0x16CDDCE8), line2 = Color(0x2ECDDCE8),
            // fg3 lifted from #7E8A92 -> #919FA8 so normal text stays >= 4.5:1 WCAG AA even over s3 (#252B30).
            fg = Color(0xFFEDF1F3), fg2 = Color(0xFFB7C2C9), fg3 = Color(0xFF919FA8),
            acc = Color(0xFF74D863), onAcc = Color(0xFF062A08), dyn = Color(0xFF1D4F3A), controller = false,
        )
        val Controller = XdColors(
            bg = Color(0xFF050706), s1 = Color(0x13FFFFFF), s2 = Color(0x1CFFFFFF), s3 = Color(0x29FFFFFF),
            s4 = Color(0x3BFFFFFF), sheet = Color(0xFF121715),
            line = Color(0x1CFFFFFF), line2 = Color(0x38FFFFFF),
            // fg3 lifted from 0x8F -> 0xB3 (~70% alpha) for legible metadata over cover-tinted backgrounds.
            fg = Color(0xFFF5F8F6), fg2 = Color(0xD4F5F8F6), fg3 = Color(0xB3F5F8F6),
            acc = Color(0xFF9BE37F), onAcc = Color(0xFF0A1A08), dyn = Color(0xFF1D4F3A), controller = true,
        )

        /**
         * The Xbox 360 Experience's set (2012 Metro): dark greys, Xbox green with white words on
         * it, and no tint from the covers. Controller mode keeps its see-through surfaces.
         */
        val MetroTouch = XdColors(
            bg = Color(0xFF1F2221), s1 = Color(0xFF282C2B), s2 = Color(0xFF303534), s3 = Color(0xFF3B403F),
            s4 = Color(0xFF474D4B), sheet = Color(0xFF2A2E2D),
            line = Color(0x1FFFFFFF), line2 = Color(0x3DFFFFFF),
            // fg3 lifted from #8F9593 -> #A7AEAC so normal text meets WCAG AA >= 4.5:1 over s3 (#3B403F).
            fg = Color(0xFFF2F4F3), fg2 = Color(0xFFC6CBC9), fg3 = Color(0xFFA7AEAC),
            acc = Color(0xFF4A9E28), onAcc = Color.White, dyn = Color(0xFF2E3231), controller = false,
        )
        // Solid surfaces, not see-through: the floor runs to near white at the foot, and the
        // words on them stay white.
        val MetroController = MetroTouch.copy(sheet = Color(0xFF262A29), controller = true)

        fun of(mode: InputMode) = if (mode == InputMode.CONTROLLER) Controller else Touch

        /** The set for [mode] in the current skin ([XdSkin]). */
        fun current(mode: InputMode) = when {
            !XdSkin.x360 -> of(mode)
            mode == InputMode.CONTROLLER -> MetroController
            else -> MetroTouch
        }
    }

    /** Controller mode takes its accent from the cover: [dyn] behind, a readable [accent] on top. */
    fun withCover(dyn: Color, accent: Color): XdColors {
        var acc = accent
        if (acc.luminance() < 0.3f) acc = lerp(acc, Color.White, 0.48f)
        val darkOn = Color(0xFF0B0F0D)
        val lightOn = Color.White
        var on = if (contrastRatio(darkOn, acc) >= contrastRatio(lightOn, acc)) darkOn else lightOn
        // Ensure the accent/onAccent pair always meets WCAG AA (4.5:1) even for mid-tone covers.
        if (contrastRatio(on, acc) < 4.5f) {
            acc = if (on == darkOn) lerp(acc, Color.White, 0.25f) else lerp(acc, Color.Black, 0.25f)
            on = if (contrastRatio(darkOn, acc) >= contrastRatio(lightOn, acc)) darkOn else lightOn
        }
        return copy(dyn = dyn, acc = acc, onAcc = on)
    }

    /** A colour as it shows over [bg] (the translucent controller surfaces made opaque). */
    fun solid(c: Color): Color = c.compositeOver(bg)

    fun status(s: CompatTone): Color = when (s) {
        CompatTone.PLAYABLE -> playable
        CompatTone.INGAME -> ingame
        CompatTone.INTRO -> intro
        CompatTone.BOOTS -> boots
        CompatTone.NOTHING -> nothing
        CompatTone.NONE -> none
    }
}

/**
 * A state in words: [ink] on [ground] for a badge, a pill or a banner; [word] for a loose line, which [statePlate] gives
 * the [ground] too where it needs one.
 */
@Immutable
class XdTone(val ground: Color, val ink: Color, val word: Color)

/** The dark ground a state's loose words need on the grey pane ([XdColors.plates]); nothing elsewhere. */
fun Modifier.statePlate(c: XdColors, tone: XdTone): Modifier =
    if (c.plates) background(tone.ground).padding(horizontal = 8.dp, vertical = 4.dp) else this

/** The five ratings of the compatibility scale, plus "not rated". */
enum class CompatTone { PLAYABLE, INGAME, INTRO, BOOTS, NOTHING, NONE }

fun lerp(a: Color, b: Color, t: Float) = Color(
    red = a.red + (b.red - a.red) * t,
    green = a.green + (b.green - a.green) * t,
    blue = a.blue + (b.blue - a.blue) * t,
    alpha = a.alpha + (b.alpha - a.alpha) * t,
)

/** One family for words (Barlow), a narrower one for titles and numbers, a mono one for IDs. */
object XdFonts {
    val body = FontFamily(
        Font(R.font.barlow_regular, FontWeight.Normal),
        Font(R.font.barlow_medium, FontWeight.Medium),
        Font(R.font.barlow_semibold, FontWeight.SemiBold),
        Font(R.font.barlow_bold, FontWeight.Bold),
    )
    val display = FontFamily(
        Font(R.font.barlow_semi_condensed_semibold, FontWeight.SemiBold),
        Font(R.font.barlow_semi_condensed_bold, FontWeight.Bold),
    )
    @OptIn(androidx.compose.ui.text.ExperimentalTextApi::class)
    val mono = FontFamily(
        Font(R.font.jetbrains_mono, FontWeight.Normal, variationSettings = FontVariation.Settings(FontVariation.weight(400))),
        Font(R.font.jetbrains_mono, FontWeight.Medium, variationSettings = FontVariation.Settings(FontVariation.weight(500))),
        Font(R.font.jetbrains_mono, FontWeight.SemiBold, variationSettings = FontVariation.Settings(FontVariation.weight(600))),
    )
    /** The Xbox 360 Experience's words: Open Sans (SIL OFL), standing in for the console's Segoe. */
    val metro = FontFamily(
        Font(R.font.x360_open_sans_light, FontWeight.Light),
        Font(R.font.x360_open_sans_regular, FontWeight.Normal),
        Font(R.font.x360_open_sans_regular, FontWeight.Medium),
        Font(R.font.x360_open_sans_semibold, FontWeight.SemiBold),
        Font(R.font.x360_open_sans_semibold, FontWeight.Bold),
        Font(R.font.x360_open_sans_semibold, FontWeight.ExtraBold),
    )
}

private fun xdStyle(family: FontFamily, size: TextUnit, weight: FontWeight, line: TextUnit = TextUnit.Unspecified,
                    spacing: TextUnit = TextUnit.Unspecified, features: String? = null) =
    TextStyle(fontFamily = family, fontSize = size, fontWeight = weight, lineHeight = line, letterSpacing = spacing,
        fontFeatureSettings = features)

/**
 * The text styles the screens use, named after the prototype's classes. In the Xbox 360
 * Experience ([XdSkin]) they come in Open Sans, titles lighter, as the 2012 dashboard wrote them.
 */
object XdText {
    private class Styles(b: FontFamily, d: FontFamily, metro: Boolean) {
        /** Titles: bold in the standard look, regular or light in Metro's. */
        private val title = if (metro) FontWeight.Normal else FontWeight.Bold
        private val big = if (metro) FontWeight.Light else FontWeight.Bold
        val body = xdStyle(b, 14.sp, FontWeight.Normal, 19.6.sp)
        val bodySm = xdStyle(b, 13.sp, FontWeight.Normal, 18.sp)
        val note = xdStyle(b, 12.5.sp, FontWeight.Normal, 17.sp)
        val small = xdStyle(b, 12.sp, FontWeight.Normal, 16.sp)
        val smallNum = xdStyle(b, 12.sp, FontWeight.Normal, 16.sp, features = "tnum")
        val tiny = xdStyle(b, 11.5.sp, FontWeight.Normal, 15.sp)
        val tinyNum = xdStyle(b, 11.5.sp, FontWeight.Normal, 15.sp, features = "tnum")
        val noteNum = xdStyle(b, 12.5.sp, FontWeight.Normal, 17.sp, features = "tnum")
        val label = xdStyle(b, 14.sp, FontWeight.SemiBold, 18.sp)
        val labelSm = xdStyle(b, 13.sp, FontWeight.SemiBold, 17.sp)
        val button = xdStyle(b, 13.5.sp, FontWeight.SemiBold, 16.sp)
        val chip = xdStyle(b, 12.5.sp, FontWeight.SemiBold, 15.sp)
        val eyebrow = xdStyle(b, 11.5.sp, FontWeight.Bold, 14.sp, if (metro) 0.04.em else 0.13.em)
        val cardHead = xdStyle(b, 11.5.sp, FontWeight.Bold, 14.sp, if (metro) 0.04.em else 0.1.em)
        val railLabel = xdStyle(b, 10.5.sp, FontWeight.SemiBold, 12.5.sp)
        val h1 = xdStyle(d, if (metro) 22.sp else 21.sp, title, if (metro) 27.sp else 22.sp)
        val h2 = xdStyle(d, if (metro) 23.sp else 22.sp, title, if (metro) 28.sp else 24.sp)
        val h2c = xdStyle(d, if (metro) 24.sp else 23.sp, title, if (metro) 29.sp else 25.sp)
        val hero = xdStyle(d, if (metro) 38.sp else 34.sp, big, if (metro) 44.sp else 35.sp)
        val heroSm = xdStyle(d, if (metro) 28.sp else 26.sp, big, if (metro) 33.sp else 27.sp)
        val sheetTitle = xdStyle(d, if (metro) 24.sp else 22.sp, title, if (metro) 29.sp else 24.sp)
        val kpi = xdStyle(d, 24.sp, if (metro) FontWeight.SemiBold else FontWeight.Bold, if (metro) 29.sp else 25.sp, features = "tnum")
        val blade = xdStyle(d, 15.5.sp, FontWeight.SemiBold, if (metro) 19.sp else 16.sp, if (metro) 0.02.em else 0.06.em)
        /** A Metro page's name: big, light and lowercase ("system settings"). */
        val page = xdStyle(d, if (metro) 34.sp else 21.sp, big, if (metro) 40.sp else 22.sp)
        val mono = xdStyle(XdFonts.mono, 11.5.sp, FontWeight.Medium, 15.sp, features = "tnum")
        val monoSm = xdStyle(XdFonts.mono, 10.5.sp, FontWeight.Medium, 13.sp, features = "tnum")
        val monoNum = xdStyle(XdFonts.mono, 11.sp, FontWeight.SemiBold, 13.sp, features = "tnum")
    }

    private val standard by lazy { Styles(XdFonts.body, XdFonts.display, metro = false) }
    private val metro by lazy { Styles(XdFonts.metro, XdFonts.metro, metro = true) }
    private val on: Styles get() = if (XdSkin.x360) metro else standard

    val body: TextStyle get() = on.body
    val bodySm: TextStyle get() = on.bodySm
    val note: TextStyle get() = on.note
    val small: TextStyle get() = on.small
    val smallNum: TextStyle get() = on.smallNum
    val tiny: TextStyle get() = on.tiny
    val tinyNum: TextStyle get() = on.tinyNum
    val noteNum: TextStyle get() = on.noteNum
    val label: TextStyle get() = on.label
    val labelSm: TextStyle get() = on.labelSm
    val button: TextStyle get() = on.button
    val chip: TextStyle get() = on.chip
    val eyebrow: TextStyle get() = on.eyebrow
    val cardHead: TextStyle get() = on.cardHead
    val railLabel: TextStyle get() = on.railLabel
    val h1: TextStyle get() = on.h1
    val h2: TextStyle get() = on.h2
    val h2c: TextStyle get() = on.h2c
    val hero: TextStyle get() = on.hero
    val heroSm: TextStyle get() = on.heroSm
    val sheetTitle: TextStyle get() = on.sheetTitle
    val kpi: TextStyle get() = on.kpi
    val blade: TextStyle get() = on.blade
    val page: TextStyle get() = on.page
    val mono: TextStyle get() = on.mono
    val monoSm: TextStyle get() = on.monoSm
    val monoNum: TextStyle get() = on.monoNum
}

val LocalXd = compositionLocalOf { XdColors.Touch }

/** Resolved concrete button glyph family (`XBOX`, `PLAYSTATION`, or `NINTENDO`) for all UI chrome. */
val LocalButtonGlyphStyle = compositionLocalOf { ButtonGlyphStyle.XBOX }

/** Observes both the saved glyph preference and USB/BT gamepad hotplug events for `AUTO` resolution. */
@Composable
fun rememberResolvedButtonGlyphStyle(overrideStyle: ButtonGlyphStyle? = null): ButtonGlyphStyle {
    val context = LocalContext.current
    var revision by remember { mutableIntStateOf(0) }
    DisposableEffect(context, overrideStyle) {
        val appCtx = context.applicationContext
        val prefs = runCatching { appCtx.getSharedPreferences(ButtonGlyphs.PREFS, android.content.Context.MODE_PRIVATE) }.getOrNull()
        val prefListener = SharedPreferences.OnSharedPreferenceChangeListener { _, key ->
            if (key == null || key == ButtonGlyphs.KEY_STYLE) revision++
        }
        prefs?.registerOnSharedPreferenceChangeListener(prefListener)
        val inputManager = runCatching { appCtx.getSystemService(InputManager::class.java) }.getOrNull()
        val deviceListener = object : InputManager.InputDeviceListener {
            override fun onInputDeviceAdded(deviceId: Int) { revision++ }
            override fun onInputDeviceRemoved(deviceId: Int) { revision++ }
            override fun onInputDeviceChanged(deviceId: Int) { revision++ }
        }
        runCatching { inputManager?.registerInputDeviceListener(deviceListener, null) }
        onDispose {
            runCatching { prefs?.unregisterOnSharedPreferenceChangeListener(prefListener) }
            runCatching { inputManager?.unregisterInputDeviceListener(deviceListener) }
        }
    }
    return remember(context, overrideStyle, revision) {
        val raw = overrideStyle ?: runCatching { ButtonGlyphs.read(context) }.getOrDefault(ButtonGlyphStyle.AUTO)
        ButtonGlyphs.resolve(raw)
    }
}

/** The current tokens: `Xd.colors.acc`, `Xd.controller`… */
object Xd {
    val colors: XdColors
        @Composable @ReadOnlyComposable get() = LocalXd.current
    val controller: Boolean
        @Composable @ReadOnlyComposable get() = LocalXd.current.controller
}

private fun scheme(c: XdColors): ColorScheme {
    val s1 = c.solid(c.s1)
    val s2 = c.solid(c.s2)
    val s3 = c.solid(c.s3)
    return darkColorScheme(
        // On the light panel the accent is words as often as a fill: the darker green does for both.
        primary = if (c.fg.luminance() < 0.5f) c.accFill else c.acc, onPrimary = c.onAcc,
        primaryContainer = c.acc.copy(alpha = 0.2f).compositeOver(s2), onPrimaryContainer = c.fg,
        inversePrimary = Color(0xFF107C10),
        secondary = c.fg2, onSecondary = c.bg,
        secondaryContainer = s3, onSecondaryContainer = c.fg,
        tertiary = c.exposed, onTertiary = c.bg,
        tertiaryContainer = c.exposed.copy(alpha = 0.2f).compositeOver(s2), onTertiaryContainer = c.fg,
        background = c.bg, onBackground = c.fg,
        surface = c.bg, onSurface = c.fg,
        surfaceVariant = s2, onSurfaceVariant = c.fg2,
        surfaceTint = Color.Transparent,
        inverseSurface = c.fg, inverseOnSurface = c.bg,
        error = c.errText, onError = Color(0xFF3A0508),
        errorContainer = c.nothing.copy(alpha = 0.22f).compositeOver(s2), onErrorContainer = c.dangerText,
        outline = c.solid(c.line2), outlineVariant = c.solid(c.line),
        scrim = Color.Black,
        surfaceBright = s3, surfaceDim = c.bg,
        surfaceContainerLowest = c.bg, surfaceContainerLow = s1, surfaceContainer = s1,
        surfaceContainerHigh = c.sheet, surfaceContainerHighest = s3,
    )
}

private fun typographyOf(display: FontFamily, body: FontFamily) = Typography(
    displayLarge = TextStyle(fontFamily = display, fontWeight = FontWeight.Bold, fontSize = 48.sp, lineHeight = 50.sp),
    displayMedium = TextStyle(fontFamily = display, fontWeight = FontWeight.Bold, fontSize = 40.sp, lineHeight = 42.sp),
    displaySmall = TextStyle(fontFamily = display, fontWeight = FontWeight.Bold, fontSize = 34.sp, lineHeight = 36.sp),
    headlineLarge = TextStyle(fontFamily = display, fontWeight = FontWeight.Bold, fontSize = 30.sp, lineHeight = 32.sp),
    headlineMedium = TextStyle(fontFamily = display, fontWeight = FontWeight.Bold, fontSize = 26.sp, lineHeight = 28.sp),
    headlineSmall = TextStyle(fontFamily = display, fontWeight = FontWeight.Bold, fontSize = 23.sp, lineHeight = 25.sp),
    titleLarge = TextStyle(fontFamily = display, fontWeight = FontWeight.Bold, fontSize = 22.sp, lineHeight = 24.sp),
    titleMedium = TextStyle(fontFamily = body, fontWeight = FontWeight.SemiBold, fontSize = 15.sp, lineHeight = 20.sp),
    titleSmall = TextStyle(fontFamily = body, fontWeight = FontWeight.SemiBold, fontSize = 13.5.sp, lineHeight = 18.sp),
    bodyLarge = TextStyle(fontFamily = body, fontWeight = FontWeight.Normal, fontSize = 15.sp, lineHeight = 21.sp),
    bodyMedium = TextStyle(fontFamily = body, fontWeight = FontWeight.Normal, fontSize = 14.sp, lineHeight = 19.6.sp),
    bodySmall = TextStyle(fontFamily = body, fontWeight = FontWeight.Normal, fontSize = 12.5.sp, lineHeight = 17.sp),
    labelLarge = TextStyle(fontFamily = body, fontWeight = FontWeight.SemiBold, fontSize = 13.5.sp, lineHeight = 17.sp),
    labelMedium = TextStyle(fontFamily = body, fontWeight = FontWeight.SemiBold, fontSize = 12.5.sp, lineHeight = 16.sp),
    labelSmall = TextStyle(fontFamily = body, fontWeight = FontWeight.SemiBold, fontSize = 11.sp, lineHeight = 14.sp),
)

private val typography by lazy { typographyOf(XdFonts.display, XdFonts.body) }
private val metroTypography by lazy { typographyOf(XdFonts.metro, XdFonts.metro) }

/** The Material typography of the current skin. */
private val currentTypography: Typography get() = if (XdSkin.x360) metroTypography else typography

/**
 * Tokens for [mode], with the Material theme built from them. [colors] replaces the set (a
 * controller screen tinted by its cover, see [XdColors.withCover]).
 */
@Composable
fun XdTheme(
    mode: InputMode,
    colors: XdColors? = null,
    glyphStyle: ButtonGlyphStyle? = null,
    content: @Composable () -> Unit,
) {
    val c = colors ?: XdColors.current(mode)
    val scheme = remember(c) { scheme(c) }
    val resolvedGlyphs = rememberResolvedButtonGlyphStyle(glyphStyle)
    CompositionLocalProvider(
        LocalXd provides c,
        LocalInputMode provides mode,
        LocalButtonGlyphStyle provides resolvedGlyphs,
    ) {
        MaterialTheme(colorScheme = scheme, typography = currentTypography, content = content)
    }
}

/**
 * The Xbox 360 Experience's panels, as the 2012 console's settings stood on its backdrop: a
 * light box with a drop shadow, white boxes in it, dark words. Everything drawn inside takes
 * these tokens; outside the panel (the page's name on the backdrop) the experience's own stay.
 */
fun XdColors.metroPanel(): XdColors = copy(
    bg = Color(0xFFECEEED), s1 = Color.White, s2 = Color(0xFFF3F4F3), s3 = Color(0xFFE2E5E3), s4 = Color(0xFFD3D7D5),
    sheet = Color(0xFFF3F4F3), line = Color(0x1F000000), line2 = Color(0x38000000),
    fg = Color(0xFF1E2120), fg2 = Color(0xFF474C4A), fg3 = Color(0xFF5E6461),
    acc = Color(0xFF4A9E28), onAcc = Color.White, dyn = Color(0xFFE2E5E3),
    playable = Color(0xFF246328), ingame = Color(0xFF8A5A00), intro = Color(0xFFB45309), boots = Color(0xFFB4412E),
    nothing = Color(0xFFC62828), none = Color(0xFF5F6663), errInk = Color(0xFFB3261E), dangerInk = Color(0xFFB3261E),
    exposed = Color(0xFF1F5FBF), changed = Color(0xFF6B3FB0),
    // A sheet opened from the grey pane is light again.
    plates = false,
)

/**
 * The grey right-hand side of a Metro panel (what the chosen line holds), as the console's was:
 * a darker grey with white words, its rows lighter grey boxes.
 */
val MetroGreyPane = Color(0xFF5C6160)

/** What a state stands on over the grey pane, before its own tint. */
private val MetroPlate = Color(0xFF1E2221)

fun XdColors.metroGreyPane(): XdColors = copy(
    // No lighter than white words read on.
    bg = MetroGreyPane, s1 = Color(0xFF686D6B), s2 = Color(0xFF6B706E), s3 = Color(0xFF6F7472), s4 = Color(0xFF727775),
    sheet = Color(0xFF2A2E2D), line = Color(0x29FFFFFF), line2 = Color(0x47FFFFFF),
    fg = Color.White, fg2 = Color(0xFFFCFDFC), fg3 = Color(0xFFFAFBFA),
    acc = Color(0xFF5DB12F), onAcc = Color.White, dyn = MetroGreyPane,
    playable = Color(0xFF9BE37F), ingame = Color(0xFFF0CB5E), intro = Color(0xFFF5AE6C), boots = Color(0xFFF08F78),
    nothing = Color(0xFFF07178), none = Color(0xFFC3CBC6), errInk = Color(0xFFFF9EA2), dangerInk = Color(0xFFFFB3B5),
    exposed = Color(0xFFA8D0FF), changed = Color(0xFFD9BFFF), plates = true,
)

/** [content] in a Metro panel's tokens (only in the Xbox 360 Experience). */
@Composable
fun XdMetroPanelColors(grey: Boolean = false, content: @Composable () -> Unit) {
    if (!XdSkin.x360) { content(); return }
    val base = LocalXd.current
    val c = remember(base, grey) { if (grey) base.metroPanel().metroGreyPane() else base.metroPanel() }
    val scheme = remember(c) { scheme(c) }
    CompositionLocalProvider(LocalXd provides c) {
        MaterialTheme(colorScheme = scheme, typography = currentTypography, content = content)
    }
}

/**
 * A Metro panel (the Xbox 360 Experience): its light box with a drop shadow, and its tokens for
 * what is inside. In the standard look, just a box.
 */
@Composable
fun XdPanel(modifier: Modifier = Modifier, content: @Composable BoxScope.() -> Unit) {
    if (!XdSkin.x360) { Box(modifier, content = content); return }
    XdMetroPanelColors {
        Box(
            modifier.shadow(14.dp, RectangleShape, clip = false, ambientColor = Color.Black, spotColor = Color.Black)
                .background(Color(0xFFECEEED)),
            content = content,
        )
    }
}

/**
 * Re-provides the tokens tinted by a cover (controller mode); touch mode keeps its set, and so
 * does the Xbox 360 Experience, whose green stays the same on every screen.
 *
 * [content] is always composed at the same place, tinted or not: the colours of a cover not seen
 * yet arrive after the screen is up, and a second call site rebuilt everything under it, which
 * dropped the controller's focus at each new cover (#280).
 */
@Composable
fun WithCoverColors(dyn: Color?, accent: Color?, content: @Composable () -> Unit) {
    val base = LocalXd.current
    val plain = XdSkin.x360 || !base.controller
    val tinted = remember(base, plain, dyn, accent) {
        if (plain || dyn == null || accent == null) base else base.withCover(dyn, accent)
    }
    val scheme = remember(tinted) { scheme(tinted) }
    CompositionLocalProvider(LocalXd provides tinted) {
        MaterialTheme(colorScheme = scheme, typography = currentTypography, content = content)
    }
}
