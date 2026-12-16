package xendroid.compose.core

import java.io.File
import java.util.Locale

/**
 * Which of the kernel's thermal zones say how hot the SoC is. The zones' names differ by vendor
 * ("cpu-1-3-usr" and "gpu-usr" on Qualcomm, "cpu-big-core1" and "soc_max" on MediaTek, "BIG" and
 * "G3D" on Exynos/Tensor), and some names mislead: Qualcomm's zone called exactly "soc" is the
 * battery's state of charge in percent, not a temperature (a full battery read as "100 °C").
 */
object ThermalZones {
    /**
     * The zones to read, as indices into [types]; the HUD shows the hottest of them. The CPU and
     * GPU sensors on the die when the kernel names them; otherwise a zone for the SoC as a whole;
     * none when nothing says what it measures.
     */
    fun socZones(types: List<String>): List<Int> {
        val named = types.map { it.trim().lowercase(Locale.ROOT) }
        val usable = named.indices.filter { i ->
            named[i].isNotEmpty() && NOT_A_SOC_TEMPERATURE.none { it in named[i] } && named[i] != "soc"
        }
        val die = usable.filter { i -> "cpu" in named[i] || "gpu" in named[i] || named[i] in EXYNOS_DIE }
        if (die.isNotEmpty()) {
            // Qualcomm mirrors each sensor as "-step" and "-lowf" zones (other polling, same sensor).
            val real = die.filter { i -> MIRRORS.none { named[i].endsWith(it) } }
            return real.ifEmpty { die }
        }
        return usable.filter { i -> "soc" in named[i] || "tsens" in named[i] }
    }

    /**
     * Degrees Celsius from a zone's "temp" (millidegrees on almost every kernel, whole degrees on a
     * few); null for what a running SoC cannot be (a disconnected sensor's -40, a stuck 0).
     */
    fun celsius(raw: String?): Float? {
        val value = raw?.trim()?.toFloatOrNull() ?: return null
        val degrees = if (value >= 1000f || value <= -1000f) value / 1000f else value
        return degrees.takeIf { it in 10f..125f }
    }

    /** Battery, charger and limit zones whose names also hold "cpu", "gpu" or "soc". */
    private val NOT_A_SOC_TEMPERATURE = listOf("bcl", "socd", "batt", "ibat", "vbat", "lmh")
    private val EXYNOS_DIE = setOf("big", "mid", "little", "g3d")
    private val MIRRORS = listOf("-step", "-lowf")
}

/**
 * Exponential moving average (`alpha = 0.35f`) with rate-of-change spike rejection (`> 20 °C/s`)
 * to suppress brief thermal-sensor read glitches on Android SoCs.
 */
class SocTemperatureFilter(
    val alpha: Float = DEFAULT_ALPHA,
    val maxJumpPerSecond: Float = DEFAULT_MAX_JUMP_PER_SECOND,
) {
    private var smoothed: Float? = null
    private var lastTimestampMs: Long? = null

    val current: Float?
        get() = smoothed

    fun reset() {
        smoothed = null
        lastTimestampMs = null
    }

    /**
     * Feeds a raw Celsius reading observed at [nowMs] (monotonic milliseconds).
     * Rejects unphysical jumps exceeding [maxJumpPerSecond] °C/s and smooths valid samples via EMA.
     */
    fun sample(rawCelsius: Float?, nowMs: Long): Float? {
        if (rawCelsius == null || !rawCelsius.isFinite()) return smoothed
        val prev = smoothed
        val prevTs = lastTimestampMs
        if (prev == null || prevTs == null) {
            smoothed = rawCelsius
            lastTimestampMs = nowMs
            return rawCelsius
        }
        val dtMs = nowMs - prevTs
        val maxAllowedJump = if (dtMs <= 0L) maxJumpPerSecond else maxJumpPerSecond * (dtMs / 1000f)
        if (kotlin.math.abs(rawCelsius - prev) > maxAllowedJump) {
            return prev
        }
        val next = alpha * rawCelsius + (1f - alpha) * prev
        smoothed = next
        lastTimestampMs = nowMs
        return next
    }

    companion object {
        const val DEFAULT_ALPHA = 0.35f
        const val DEFAULT_MAX_JUMP_PER_SECOND = 20f
    }
}

/** The SoC's temperature: its zones are chosen once ([ThermalZones.socZones]), then only read. */
class SocThermometer(
    private val root: File = File("/sys/class/thermal"),
    private val filter: SocTemperatureFilter = SocTemperatureFilter(),
) {
    private val zones: List<File> by lazy {
        runCatching {
            val all = root.listFiles { f -> f.name.startsWith("thermal_zone") }.orEmpty()
                .sortedBy { it.name.removePrefix("thermal_zone").toIntOrNull() ?: Int.MAX_VALUE }
            val types = all.map { runCatching { File(it, "type").readText() }.getOrDefault("") }
            ThermalZones.socZones(types).map { File(all[it], "temp") }
        }.getOrDefault(emptyList())
    }

    /** The hottest of the SoC's sensors now (raw); null where the phone lets no app read them. */
    fun read(): Float? =
        zones.mapNotNull { zone -> ThermalZones.celsius(runCatching { zone.readText() }.getOrNull()) }.maxOrNull()

    /** EMA-filtered SoC temperature rejecting transient jumps `> 20 °C/s`. */
    fun readSmoothed(nowMs: Long): Float? = filter.sample(read(), nowMs)
}
