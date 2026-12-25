package xendroid.compose

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import xendroid.compose.core.FrameTimeWorst
import xendroid.compose.core.FrametimeGraphMath
import xendroid.compose.core.HudDetail
import xendroid.compose.core.HudGraphMode
import xendroid.compose.core.HudLayout
import xendroid.compose.core.HudMetric
import xendroid.compose.core.HudPlacements
import xendroid.compose.core.HudPreset
import xendroid.compose.core.HudPresets
import xendroid.compose.core.HudSetup
import xendroid.compose.core.HudStyle

class HudPresetAndFrametimeTest {
    private class MemoryStore : HudPlacements.Store {
        private val data = HashMap<String, Any>()
        override fun float(key: String): Float? = data[key] as? Float
        override fun string(key: String): String? = data[key] as? String
        override fun put(values: Map<String, Any>) {
            data.putAll(values)
        }
    }

    @Test
    fun presetsRoundTripAndDetectCustom() {
        for (preset in listOf(HudPreset.OFF, HudPreset.MINIMAL, HudPreset.COMPACT, HudPreset.FULL)) {
            val spec = HudPresets.specOf(preset)
            assertNotNull(spec)
            spec!!
            assertEquals(
                preset,
                HudPresets.detect(spec.enabled, spec.detail, spec.layout, spec.metrics, spec.graph, spec.graphMode),
            )
        }
        assertNull(HudPresets.specOf(HudPreset.CUSTOM))

        // Compact includes P2P_PING and frametime graph on horizontal bar.
        val compact = HudPresets.specOf(HudPreset.COMPACT)!!
        assertEquals(HudLayout.HORIZONTAL, compact.layout)
        assertTrue(compact.graph)
        assertEquals(HudGraphMode.FRAMETIME, compact.graphMode)
        assertTrue(HudMetric.P2P_PING in compact.metrics)
        assertTrue(HudMetric.SOC_TEMPERATURE in compact.metrics)

        // Switching graph mode to FPS or dropping one metric produces CUSTOM.
        assertEquals(
            HudPreset.CUSTOM,
            HudPresets.detect(
                enabled = true,
                detail = HudDetail.FULL,
                layout = HudLayout.HORIZONTAL,
                metrics = compact.metrics - HudMetric.GPU,
                graph = true,
                graphMode = HudGraphMode.FRAMETIME,
            ),
        )
        assertEquals(
            HudPreset.CUSTOM,
            HudPresets.detect(
                enabled = true,
                detail = HudDetail.FULL,
                layout = HudLayout.HORIZONTAL,
                metrics = compact.metrics,
                graph = true,
                graphMode = HudGraphMode.FPS,
            ),
        )
    }

    @Test
    fun hudStyleDefaultsToFrametimeGraphAndPersistsMode() {
        val store = MemoryStore()
        val initial = HudStyle.read(store)
        assertEquals(HudGraphMode.FRAMETIME, initial.graphMode)

        HudStyle.write(store, initial.copy(graphMode = HudGraphMode.FPS))
        assertEquals(HudGraphMode.FPS, HudStyle.read(store).graphMode)

        HudStyle.write(store, initial.copy(graphMode = HudGraphMode.FRAMETIME))
        assertEquals(HudGraphMode.FRAMETIME, HudStyle.read(store).graphMode)
    }

    @Test
    fun frametimeGraphMathNormalizesRangeAndDetectsSpikes() {
        assertEquals(1f, FrametimeGraphMath.normalizedY(0f), 1e-4f)
        assertEquals(0f, FrametimeGraphMath.normalizedY(50f), 1e-4f)
        assertEquals(0f, FrametimeGraphMath.normalizedY(120f), 1e-4f)
        assertEquals(1f, FrametimeGraphMath.normalizedY(-5f), 1e-4f)
        assertEquals(1f, FrametimeGraphMath.normalizedY(Float.NaN), 1e-4f)

        val y60 = FrametimeGraphMath.normalizedY(FrametimeGraphMath.GUIDE_60_FPS_MS)
        val y30 = FrametimeGraphMath.normalizedY(FrametimeGraphMath.GUIDE_30_FPS_MS)
        assertEquals(2f / 3f, y60, 0.01f)
        assertEquals(1f / 3f, y30, 0.01f)
        assertTrue(y30 < y60)

        assertFalse(FrametimeGraphMath.isSpike(16.7f))
        assertFalse(FrametimeGraphMath.isSpike(33.3f))
        assertTrue(FrametimeGraphMath.isSpike(34.0f))

        assertEquals(0, FrametimeGraphMath.pingSeverity(25))
        assertEquals(0, FrametimeGraphMath.pingSeverity(59))
        assertEquals(1, FrametimeGraphMath.pingSeverity(60))
        assertEquals(1, FrametimeGraphMath.pingSeverity(120))
        assertEquals(2, FrametimeGraphMath.pingSeverity(121))
    }

    private val personal = HudSetup(
        detail = HudDetail.PANEL,
        layout = HudLayout.HORIZONTAL,
        metrics = setOf(HudMetric.CPU, HudMetric.RAM),
        graph = true,
        graphMode = HudGraphMode.FPS,
    )
    private val fixed = listOf(HudPreset.OFF, HudPreset.MINIMAL, HudPreset.COMPACT, HudPreset.FULL)

    /** The activity's use of [HudPresets.choose]: keep first, then apply. */
    private class Hud(var enabled: Boolean, var setup: HudSetup, val store: HudPlacements.Store) {
        fun saved() = HudPresets.readCustom(store)
        fun selected() = HudPresets.detect(enabled, setup)
        fun choose(preset: HudPreset) {
            val change = HudPresets.choose(preset, setup, saved())
            change.keep?.let { HudPresets.writeCustom(store, it) }
            change.apply?.let { setup = it }
            enabled = change.enabled
        }
        fun step(delta: Int) {
            val list = HudPresets.choices(setup, saved())
            choose(list[(list.indexOf(selected()) + delta).coerceIn(0, list.lastIndex)])
        }
    }

    @Test
    fun offOnlyTurnsTheHudOff() {
        val hud = Hud(true, personal, MemoryStore())
        hud.choose(HudPreset.OFF)
        assertFalse(hud.enabled)
        assertEquals(personal, hud.setup)
        assertNull(hud.saved())
        assertEquals(HudPreset.OFF, hud.selected())
    }

    @Test
    fun presetOverAPersonalHudKeepsItAndCustomBringsItBack() {
        for (preset in listOf(HudPreset.MINIMAL, HudPreset.COMPACT, HudPreset.FULL)) {
            val hud = Hud(true, personal, MemoryStore())
            hud.choose(preset)
            assertEquals(preset, hud.selected())
            assertEquals(personal, hud.saved())
            assertEquals(fixed + HudPreset.CUSTOM, HudPresets.choices(hud.setup, hud.saved()))
            hud.choose(HudPreset.CUSTOM)
            assertTrue(hud.enabled)
            assertEquals(personal, hud.setup)
        }
    }

    @Test
    fun customIsOfferedOnlyWhenThereIsOne() {
        val full = HudPresets.setupOf(HudPreset.FULL)!!
        assertEquals(fixed, HudPresets.choices(full, null))
        assertEquals(fixed + HudPreset.CUSTOM, HudPresets.choices(personal, null))
        val hud = Hud(true, full, MemoryStore())
        hud.choose(HudPreset.MINIMAL)
        assertNull(hud.saved())
    }

    @Test
    fun steppingThroughThePresetsLosesNothing() {
        val hud = Hud(true, personal, MemoryStore())
        repeat(5) { hud.step(-1) }
        assertFalse(hud.enabled)
        repeat(5) { hud.step(1) }
        assertEquals(HudPreset.CUSTOM, hud.selected())
        assertEquals(personal, hud.setup)
    }

    @Test
    fun aCustomHudInUseIsNotReplacedByAnOlderSavedOne() {
        val store = MemoryStore()
        HudPresets.writeCustom(store, personal.copy(metrics = setOf(HudMetric.GPU)))
        val hud = Hud(false, personal, store)
        hud.choose(HudPreset.CUSTOM)
        assertTrue(hud.enabled)
        assertEquals(personal, hud.setup)
    }

    @Test
    fun handPickedMetricsHiddenByFpsOnlyAreKeptToo() {
        val hidden = personal.copy(detail = HudDetail.COMPACT, graph = false)
        val hud = Hud(true, hidden, MemoryStore())
        hud.choose(HudPreset.FULL)
        assertEquals(hidden, hud.saved())
    }

    @Test
    fun savedCustomWithNoMetricsRoundTrips() {
        val store = MemoryStore()
        assertNull(HudPresets.readCustom(store))
        val none = personal.copy(metrics = emptySet(), graph = false)
        HudPresets.writeCustom(store, none)
        assertEquals(none, HudPresets.readCustom(store))
    }

    private fun histogram(vararg frames: Int) = LongArray(251).also { h -> frames.forEach { h[it]++ } }
    private fun LongArray.plus(vararg frames: Int) = copyOf().also { h -> frames.forEach { h[it]++ } }

    @Test
    fun oneSlowFrameAmongFastOnesIsTheSample() {
        val worst = FrameTimeWorst()
        val start = histogram(33)
        assertNull(worst.sample(start, 1000))
        val next = start.plus(33, 33, 33, 80, 33, 33, 33, 33)
        assertEquals(80f, worst.sample(next, 1250)!!, 0f)
        assertEquals(33f, worst.sample(next.plus(33), 1500)!!, 0f)
    }

    @Test
    fun withoutANewFrameTheSampleIsTheTimeSinceTheLastOne() {
        val worst = FrameTimeWorst()
        val start = histogram(16)
        worst.sample(start, 1000)
        val next = start.plus(16)
        worst.sample(next, 1250)
        assertEquals(250f, worst.sample(next, 1500)!!, 0f)
        assertEquals(2000f, worst.sample(next, 3250)!!, 0f)
    }

    @Test
    fun aCounterThatStartsAgainIsANewBaseline() {
        val worst = FrameTimeWorst()
        worst.sample(histogram(100, 100), 1000)
        assertNull(worst.sample(LongArray(251), 1250))
        assertNull(worst.sample(LongArray(251), 1500))
        assertEquals(20f, worst.sample(histogram(20), 1750)!!, 0f)
        assertNull(worst.sample(null, 2000))
    }

    @Test
    fun parsesP2pPingOnlyWhenMultiplayerSessionIsActive() {
        assertNull(parseP2pPingMs(null, null))
        assertNull(parseP2pPingMs("""{"active":false,"peers":[{"state":"connected","rtt_ms":35}]}"""))
        assertNull(parseP2pPingMs("""{"active":true,"peers":[{"state":"disconnected","rtt_ms":35}]}"""))

        val activeP2p = """{"active":true,"peers":[{"state":"connected","rtt_ms":38},{"state":"connected","rtt_ms":74}]}"""
        assertEquals(74, parseP2pPingMs(activeP2p))

        val activeP2pWithRealStatusShape =
            """{"active":true,"role":"host","local_virtual_ip":"10.251.0.1","peers":[{"virtual_ip":"10.251.0.2","state":"connected","local":"192.168.1.5:1234","remote":"198.51.100.2:5678","bytes_sent":120,"bytes_recv":96}]}"""
        val realNetplayWithStun =
            """{"network_enabled":true,"network_mode":0,"init_state":"pending","connected":false,"p2p_active":true,"systemlink_active":true,"nat":{"port_offset":0,"xbox_nat":2,"upnp_status":"NoIgd","upnp_double_nat":false,"upnp_mappings":0,"stun":{"valid_v4":true,"rtt_ms":42}}}"""
        assertEquals(42, parseP2pPingMs(activeP2pWithRealStatusShape, realNetplayWithStun))

        val netplayConnected = """{"connected":true,"p2p_active":false,"systemlink_active":false,"nat":{"rtt_ms":46}}"""
        assertEquals(46, parseP2pPingMs(null, netplayConnected))

        val netplayOfflineWithStun = """{"connected":false,"p2p_active":false,"systemlink_active":false,"nat":{"stun":{"rtt_ms":46}}}"""
        assertNull(parseP2pPingMs(null, netplayOfflineWithStun))
    }
}
