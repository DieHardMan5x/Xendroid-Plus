package xendroid.compose

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import xendroid.compose.core.SocTemperatureFilter
import xendroid.compose.core.SocThermometer
import java.io.File

class SocThermometerEmaTest {
    @get:Rule
    val temp = TemporaryFolder()

    @Test
    fun appliesEmaWithAlpha035() {
        val filter = SocTemperatureFilter()
        assertEquals(0.35f, filter.alpha, 1e-6f)
        assertEquals(20f, filter.maxJumpPerSecond, 1e-6f)

        assertEquals(50.0f, filter.sample(50.0f, 1_000L)!!, 1e-4f)
        // Next sample +10 C after 1 s (<= 20 C/s): 0.35 * 60 + 0.65 * 50 = 53.5
        assertEquals(53.5f, filter.sample(60.0f, 2_000L)!!, 1e-4f)
        // Next sample 60 C after another 1 s: 0.35 * 60 + 0.65 * 53.5 = 55.775
        assertEquals(55.775f, filter.sample(60.0f, 3_000L)!!, 1e-4f)
    }

    @Test
    fun rejectsSpikesExceeding20DegreesPerSecond() {
        val filter = SocTemperatureFilter()
        assertEquals(58.0f, filter.sample(58.0f, 1_000L)!!, 1e-4f)

        // +35 C in 1 second -> 35 C/s > 20 C/s: rejected, holds 58.0
        assertEquals(58.0f, filter.sample(93.0f, 2_000L)!!, 1e-4f)
        // +15 C in 0.5 second -> 30 C/s > 20 C/s: rejected, holds 58.0
        assertEquals(58.0f, filter.sample(73.0f, 1_500L)!!, 1e-4f)

        // Normal reading +4 C in 1 s -> accepted: 0.35 * 62 + 0.65 * 58 = 59.4
        assertEquals(59.4f, filter.sample(62.0f, 2_000L)!!, 1e-4f)
    }

    @Test
    fun nullAndNaNSamplesHoldStateAndResetClears() {
        val filter = SocTemperatureFilter()
        assertNull(filter.sample(null, 1_000L))
        assertEquals(65.0f, filter.sample(65.0f, 2_000L)!!, 1e-4f)
        assertEquals(65.0f, filter.sample(null, 3_000L)!!, 1e-4f)
        assertEquals(65.0f, filter.sample(Float.NaN, 4_000L)!!, 1e-4f)

        filter.reset()
        assertNull(filter.current)
        assertEquals(72.0f, filter.sample(72.0f, 5_000L)!!, 1e-4f)
    }

    @Test
    fun thermometerReadSmoothedFiltersTransientSysfsSpikeWhileReadStaysRaw() {
        val zone = File(temp.root, "thermal_zone0").apply { mkdirs() }
        File(zone, "type").writeText("cpu-1-0-usr\n")
        val tempFile = File(zone, "temp")

        val thermo = SocThermometer(temp.root)
        tempFile.writeText("60000\n")
        assertEquals(60.0f, thermo.readSmoothed(1_000L)!!, 1e-4f)

        // Glitch spike to 99 C in 1 s: raw read returns 99, smoothed rejects it and holds 60.
        tempFile.writeText("99000\n")
        assertEquals(99.0f, thermo.read()!!, 1e-4f)
        assertEquals(60.0f, thermo.readSmoothed(2_000L)!!, 1e-4f)

        // Back to 64 C at t=2s: accepted and EMA-smoothed.
        tempFile.writeText("64000\n")
        val smoothed = thermo.readSmoothed(2_000L)
        assertNotNull(smoothed)
        assertEquals(0.35f * 64f + 0.65f * 60f, smoothed!!, 1e-4f)
    }
}
