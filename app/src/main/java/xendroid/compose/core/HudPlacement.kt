package xendroid.compose.core

import java.util.Locale

/** 15g: how the HUD's text stands out: a translucent box, an outline around the letters, or plain. */
enum class HudLook(val key: String) {
    BOX("box"), OUTLINE("outline"), PLAIN("plain");

    fun next(): HudLook = entries[(ordinal + 1) % entries.size]

    companion object {
        fun parse(key: String?): HudLook = entries.firstOrNull { it.key == key } ?: BOX
    }
}

/** Where the HUD sits, how big it is and how it looks. */
data class HudPlacement(val x: Float = 0f, val y: Float = 0f, val scale: Float = 1f, val look: HudLook = HudLook.BOX)

/**
 * 15g (Bannerlator's per-game HUD): each game remembers where the player put the HUD, its size
 * and its look; a game without its own starts from the last one set anywhere. The keys live in
 * the HUD's preferences next to the old global ones ("x", "y", "scale"), which stay the
 * "last set anywhere" value, so nothing saved before moves. Reading and writing go through
 * [Store] so the rules are tested on the JVM.
 */
object HudPlacements {
    interface Store {
        fun float(key: String): Float?
        fun string(key: String): String?
        fun put(values: Map<String, Any>)
    }

    private val TITLE = Regex("[0-9A-F]{8}")

    private fun suffix(titleId: String?): String? =
        titleId?.uppercase(Locale.ROOT)?.takeIf { TITLE.matches(it) && it != "00000000" }?.let { "@$it" }

    fun read(store: Store, titleId: String?): HudPlacement {
        val own = suffix(titleId)
        fun float(name: String) = own?.let { store.float(name + it) } ?: store.float(name)
        fun string(name: String) = own?.let { store.string(name + it) } ?: store.string(name)
        return HudPlacement(
            x = float("x")?.takeIf { it.isFinite() }?.coerceAtLeast(0f) ?: 0f,
            y = float("y")?.takeIf { it.isFinite() }?.coerceAtLeast(0f) ?: 0f,
            scale = float("scale")?.takeIf { it.isFinite() }?.coerceIn(MIN_SCALE, MAX_SCALE) ?: 1f,
            look = HudLook.parse(string("look")),
        )
    }

    /** Saves for [titleId] (when there is one) and as the last set anywhere. */
    fun write(store: Store, titleId: String?, placement: HudPlacement) {
        val values = mapOf<String, Any>("x" to placement.x, "y" to placement.y, "scale" to placement.scale, "look" to placement.look.key)
        val own = suffix(titleId)
        store.put(values + (own?.let { s -> values.mapKeys { it.key + s } } ?: emptyMap()))
    }

    const val MIN_SCALE = 0.5f
    const val MAX_SCALE = 2.5f
}

/** 15g (DroidDeck `0cc3fe6`): GPU memory as KGSL counts it, for every app (the driver's total). */
object KgslMemory {
    const val PATH = "/sys/class/kgsl/kgsl/page_alloc"

    /** Bytes from the file's text ("123456789"); null when it is not a count. */
    fun parse(text: String?): Long? = text?.trim()?.split(Regex("\\s+"))?.firstOrNull()?.toLongOrNull()?.takeIf { it >= 0 }

    /** "GPU mem 1.25 GB (all apps)". */
    fun line(bytes: Long?): String = bytes?.let {
        if (it >= 1L shl 30) String.format(Locale.US, "GPU mem %.2f GB (all apps)", it / 1_073_741_824.0)
        else String.format(Locale.US, "GPU mem %.0f MB (all apps)", it / 1_048_576.0)
    } ?: "GPU mem N/A"
}

/** Round 2: the HUD as a box beside the game that the fingers move and size (vertical), or as a bar
 *  along the top or the bottom edge, every metric in a line (horizontal). */
enum class HudLayout(val key: String) {
    VERTICAL("vertical"), HORIZONTAL("horizontal");

    companion object {
        fun parse(key: String?): HudLayout = entries.firstOrNull { it.key == key } ?: VERTICAL
    }
}

/** Round 2: the edge the horizontal HUD sits on. */
enum class HudEdge(val key: String) {
    TOP("top"), BOTTOM("bottom");

    companion object {
        fun parse(key: String?): HudEdge = entries.firstOrNull { it.key == key } ?: TOP
    }
}

/** Graph plot metric shown in the HUD: frame time in ms (default) or frame rate in FPS. */
enum class HudGraphMode(val key: String) {
    FRAMETIME("frametime"), FPS("fps");

    fun next(): HudGraphMode = entries[(ordinal + 1) % entries.size]

    companion object {
        fun parse(key: String?): HudGraphMode =
            entries.firstOrNull { it.key.equals(key, ignoreCase = true) || it.name.equals(key, ignoreCase = true) }
                ?: FRAMETIME
    }
}

/** 1-tap HUD presets for the in-game HUD page. */
enum class HudPreset(val key: String) {
    OFF("off"),
    MINIMAL("minimal"),
    COMPACT("compact"),
    FULL("full"),
    CUSTOM("custom");

    companion object {
        fun parse(key: String?): HudPreset =
            entries.firstOrNull { it.key.equals(key, ignoreCase = true) || it.name.equals(key, ignoreCase = true) }
                ?: CUSTOM
    }
}

/** The HUD settings a 1-tap preset overwrites. */
data class HudSetup(
    val detail: HudDetail,
    val layout: HudLayout,
    val metrics: Set<HudMetric>,
    val graph: Boolean,
    val graphMode: HudGraphMode,
)

/** Pure preset definitions and frametime/ping helpers shared by the HUD and JVM tests. */
object HudPresets {
    data class Spec(
        val enabled: Boolean,
        val detail: HudDetail,
        val layout: HudLayout,
        val metrics: Set<HudMetric>,
        val graph: Boolean,
        val graphMode: HudGraphMode,
    )

    val COMPACT_METRICS: Set<HudMetric> = setOf(
        HudMetric.GPU,
        HudMetric.SOC_TEMPERATURE,
        HudMetric.POWER,
        HudMetric.BATTERY_LEVEL,
        HudMetric.P2P_PING,
    )

    val FULL_METRICS: Set<HudMetric> = HudMetric.entries.toSet()

    fun specOf(preset: HudPreset): Spec? = when (preset) {
        HudPreset.OFF -> Spec(
            enabled = false,
            detail = HudDetail.COMPACT,
            layout = HudLayout.VERTICAL,
            metrics = emptySet(),
            graph = false,
            graphMode = HudGraphMode.FRAMETIME,
        )
        HudPreset.MINIMAL -> Spec(
            enabled = true,
            detail = HudDetail.COMPACT,
            layout = HudLayout.VERTICAL,
            metrics = emptySet(),
            graph = false,
            graphMode = HudGraphMode.FRAMETIME,
        )
        HudPreset.COMPACT -> Spec(
            enabled = true,
            detail = HudDetail.FULL,
            layout = HudLayout.HORIZONTAL,
            metrics = COMPACT_METRICS,
            graph = true,
            graphMode = HudGraphMode.FRAMETIME,
        )
        HudPreset.FULL -> Spec(
            enabled = true,
            detail = HudDetail.FULL,
            layout = HudLayout.VERTICAL,
            metrics = FULL_METRICS,
            graph = true,
            graphMode = HudGraphMode.FRAMETIME,
        )
        HudPreset.CUSTOM -> null
    }

    private val FIXED = listOf(HudPreset.OFF, HudPreset.MINIMAL, HudPreset.COMPACT, HudPreset.FULL)

    fun setupOf(preset: HudPreset): HudSetup? =
        specOf(preset)?.let { HudSetup(it.detail, it.layout, it.metrics, it.graph, it.graphMode) }

    fun detect(enabled: Boolean, setup: HudSetup): HudPreset =
        detect(enabled, setup.detail, setup.layout, setup.metrics, setup.graph, setup.graphMode)

    /** Worth keeping before a preset overwrites it: no preset gives it back. That includes metrics
     *  picked by hand and only hidden by "FPS only", which [detect] reports as Minimal. */
    private fun isPersonal(setup: HudSetup): Boolean = when (detect(true, setup)) {
        HudPreset.CUSTOM -> true
        HudPreset.MINIMAL -> setup.metrics.isNotEmpty() && setup.metrics != FULL_METRICS && setup.metrics != COMPACT_METRICS
        else -> false
    }

    /** The presets row: Custom only when there is a custom HUD, in use or saved. */
    fun choices(current: HudSetup, saved: HudSetup?): List<HudPreset> =
        if (saved != null || detect(true, current) == HudPreset.CUSTOM) FIXED + HudPreset.CUSTOM else FIXED

    /** What choosing a preset writes: [keep] is saved as the custom HUD first, then [apply] (if any). */
    data class Change(val enabled: Boolean, val apply: HudSetup? = null, val keep: HudSetup? = null)

    fun choose(preset: HudPreset, current: HudSetup, saved: HudSetup?): Change = when (preset) {
        // Off only hides the HUD, so turning it on again shows the same one.
        HudPreset.OFF -> Change(enabled = false)
        // A custom HUD in use is already the one asked for: an older saved one must not replace it.
        HudPreset.CUSTOM -> Change(enabled = true, apply = saved.takeIf { detect(true, current) != HudPreset.CUSTOM })
        else -> Change(enabled = true, apply = setupOf(preset), keep = current.takeIf(::isPersonal))
    }

    fun readCustom(store: HudPlacements.Store): HudSetup? {
        val detail = HudDetail.entries.firstOrNull { it.key == store.string("custom_detail") } ?: return null
        val metrics = store.string("custom_metrics").orEmpty().split(',')
        return HudSetup(
            detail = detail,
            layout = HudLayout.parse(store.string("custom_layout")),
            metrics = HudMetric.entries.filter { it.name in metrics }.toSet(),
            graph = store.string("custom_graph") != "off",
            graphMode = HudGraphMode.parse(store.string("custom_graph_mode")),
        )
    }

    fun writeCustom(store: HudPlacements.Store, setup: HudSetup) = store.put(mapOf(
        "custom_detail" to setup.detail.key,
        "custom_layout" to setup.layout.key,
        "custom_metrics" to setup.metrics.joinToString(",") { it.name },
        "custom_graph" to if (setup.graph) "on" else "off",
        "custom_graph_mode" to setup.graphMode.key,
    ))

    /** Infers which 1-tap preset matches the current HUD settings (or [HudPreset.CUSTOM]). */
    fun detect(
        enabled: Boolean,
        detail: HudDetail,
        layout: HudLayout,
        metrics: Set<HudMetric>,
        graph: Boolean,
        graphMode: HudGraphMode = HudGraphMode.FRAMETIME,
    ): HudPreset {
        if (!enabled) return HudPreset.OFF
        if (detail == HudDetail.COMPACT && !graph) return HudPreset.MINIMAL
        if (detail == HudDetail.FULL &&
            layout == HudLayout.HORIZONTAL &&
            metrics == COMPACT_METRICS &&
            graph &&
            graphMode == HudGraphMode.FRAMETIME
        ) {
            return HudPreset.COMPACT
        }
        if (detail == HudDetail.FULL &&
            layout == HudLayout.VERTICAL &&
            metrics == FULL_METRICS &&
            graph &&
            graphMode == HudGraphMode.FRAMETIME
        ) {
            return HudPreset.FULL
        }
        return HudPreset.CUSTOM
    }
}

/**
 * The frame-time graph's samples, from the core's cumulative 1 ms frame-time counts: the slowest
 * frame since the last reading, so a hitch shows even when the HUD reads a few times a second.
 */
class FrameTimeWorst {
    private var previous: LongArray? = null
    private var lastFrameAtMs = -1L

    /** [counts] as read at [nowMs]; the ms to plot (the time since the last frame when there is no
     *  new one), or null while there is nothing to compare with. */
    fun sample(counts: LongArray?, nowMs: Long): Float? {
        if (counts == null || counts.isEmpty()) return null
        val before = previous
        previous = counts.copyOf()
        // The first reading, or counts that started again with the game.
        if (before == null || before.size != counts.size || counts.indices.any { counts[it] < before[it] }) {
            lastFrameAtMs = if (before == null && counts.any { it > 0 }) nowMs else -1L
            return null
        }
        val worst = counts.indices.lastOrNull { counts[it] > before[it] }
        if (worst != null) {
            lastFrameAtMs = nowMs
            return worst.toFloat()
        }
        return if (lastFrameAtMs < 0) null else (nowMs - lastFrameAtMs).toFloat()
    }
}

/** Pure geometry & threshold helpers for the 0–50 ms frametime graph and P2P ping indicator. */
object FrametimeGraphMath {
    const val MIN_MS: Float = 0f
    const val MAX_MS: Float = 50f
    const val GUIDE_60_FPS_MS: Float = 16.6667f
    const val GUIDE_30_FPS_MS: Float = 33.3333f
    const val MINIMAL_THERMAL_WARN_C: Float = 85f
    const val MINIMAL_THERMAL_HOT_C: Float = 95f

    /** Normalized Y coordinate in `[0f, 1f]` where `0f` is top (`50 ms`) and `1f` is bottom (`0 ms`). */
    fun normalizedY(frameMs: Float): Float {
        if (!frameMs.isFinite()) return 1f
        val clamped = frameMs.coerceIn(MIN_MS, MAX_MS)
        return 1f - clamped / MAX_MS
    }

    /** True when [frameMs] exceeds the 33.3 ms (30 FPS) budget line. */
    fun isSpike(frameMs: Float): Boolean = frameMs.isFinite() && frameMs > GUIDE_30_FPS_MS

    /** Latency severity level for [pingMs]: 0 = good (`<60 ms`), 1 = warn (`60..120 ms`), 2 = bad (`>120 ms`). */
    fun pingSeverity(pingMs: Int): Int = when {
        pingMs < 60 -> 0
        pingMs <= 120 -> 1
        else -> 2
    }
}

/**
 * Round 2: how the HUD is drawn, every game's: its layout and edge, the background's opacity, how
 * strongly labels and the graph are coloured (0 = white), whether the graph shows, and its mode.
 */
data class HudStyle(
    val layout: HudLayout = HudLayout.VERTICAL,
    val edge: HudEdge = HudEdge.TOP,
    val opacity: Float = DEFAULT_OPACITY,
    val colors: Float = 1f,
    val graph: Boolean = true,
    val graphMode: HudGraphMode = HudGraphMode.FRAMETIME,
) {
    companion object {
        const val DEFAULT_OPACITY = 0.58f

        fun read(store: HudPlacements.Store): HudStyle = HudStyle(
            layout = HudLayout.parse(store.string("layout")),
            edge = HudEdge.parse(store.string("edge")),
            opacity = store.float("opacity")?.takeIf { it.isFinite() }?.coerceIn(0f, 1f) ?: DEFAULT_OPACITY,
            colors = store.float("colors")?.takeIf { it.isFinite() }?.coerceIn(0f, 1f) ?: 1f,
            graph = store.string("graph") != "off",
            graphMode = HudGraphMode.parse(store.string("graph_mode")),
        )

        fun write(store: HudPlacements.Store, style: HudStyle) = store.put(mapOf(
            "layout" to style.layout.key, "edge" to style.edge.key, "opacity" to style.opacity, "colors" to style.colors,
            "graph" to if (style.graph) "on" else "off", "graph_mode" to style.graphMode.key,
        ))
    }
}
