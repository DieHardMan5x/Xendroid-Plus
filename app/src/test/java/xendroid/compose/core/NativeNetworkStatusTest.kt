package xendroid.compose.core

import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** The file that carries the running game's network state from `:emu` to `:main`. */
class NativeNetworkStatusTest {
    private fun encoded(titleId: String = "4D5307E6", lastInvite: String = "XDP2O:a") = LiveP2pBridgeStore.encode(
        pid = 42,
        updatedAtMs = 1_000L,
        p2pJson = """{"active":true,"role":"host","virtual_ip":"10.0.0.1","last_invite":"XDP2A:b"}""",
        netplayJson = """{"network_enabled":true,"network_mode":2,"connected":true}""",
        lastInvite = lastInvite,
        workerRoom = "ABCD",
        workerStatus = "1 peer",
        titleId = titleId,
    )

    @Test fun theBridgeRoundTrips() {
        val s = LiveP2pBridgeStore.decode(encoded())!!
        assertEquals(42, s.pid)
        assertEquals(1_000L, s.updatedAtMs)
        assertEquals("4D5307E6", s.titleId)
        assertEquals("XDP2O:a", s.lastInvite)
        assertEquals("ABCD", s.workerRoom)
        assertEquals("1 peer", s.workerStatus)
        assertEquals("host", s.p2p?.role)
        assertEquals(2, s.netplay?.networkMode)
    }

    @Test fun aBlankInviteFallsBackToTheCores() {
        assertEquals("XDP2A:b", LiveP2pBridgeStore.decode(encoded(lastInvite = ""))?.lastInvite)
    }

    @Test fun aBridgeWrittenWithoutTitleHasAnEmptyOne() {
        val old = """{"pid":42,"updated_at_ms":1000,"p2p_json":"","netplay_json":""}"""
        val s = LiveP2pBridgeStore.decode(old)
        assertNotNull(s)
        assertEquals("", s!!.titleId)
        assertNull(s.p2p)
        assertNull(s.netplay)
    }

    @Test fun textThatIsNotABridgeIsNull() {
        assertNull(LiveP2pBridgeStore.decode(""))
        assertNull(LiveP2pBridgeStore.decode("{\"pid\":"))
        assertNull(LiveP2pBridgeStore.decode("[1]"))
    }

    @Test fun onlyALiveAndRecentWriterCounts() {
        val s = LiveP2pBridgeStore.decode(encoded())!!
        assertTrue(LiveP2pBridgeStore.isFresh(s, setOf(42), 31_000L))
        assertFalse(LiveP2pBridgeStore.isFresh(s, setOf(42), 31_001L))
        assertFalse(LiveP2pBridgeStore.isFresh(s, setOf(7), 1_000L))
        assertFalse(LiveP2pBridgeStore.isFresh(s.copy(pid = -1), setOf(-1), 1_000L))
    }

    /** Android freezes a game in the background: it writes nothing, and is still the game that is open. */
    @Test fun aLiveGamesBridgeCountsAtAnyAge() {
        val file = File.createTempFile("bridge", ".json").apply { writeText(encoded()); deleteOnExit() }
        // Its age is not asked for: the process being alive is what counts.
        assertEquals("4D5307E6", LiveP2pBridgeStore.read(file, setOf(42))?.titleId)
        assertNull(LiveP2pBridgeStore.read(file, setOf(7)))
        assertTrue("never erased while a game is alive", file.exists())
        assertNull(LiveP2pBridgeStore.read(file, emptySet()))
        assertFalse(file.exists())
    }
}
