package xendroid.compose

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import xendroid.compose.core.FrametimeGraphMath
import xendroid.compose.core.HudDetail
import xendroid.compose.core.HudGraphMode
import xendroid.compose.core.HudLayout
import xendroid.compose.core.HudMetric
import xendroid.compose.core.HudPlacements
import xendroid.compose.core.HudPreset
import xendroid.compose.core.HudPresets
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
