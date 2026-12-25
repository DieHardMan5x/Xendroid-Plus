package xendroid.compose.core

import org.junit.Assert.assertEquals
import org.junit.Test

class LiveProfileIdentityTest {
    private val offline = "E03000000A1B2C3D"
    private val online = "0009000000001A2B"

    private fun identity(enabled: Boolean, mode: Int) = LiveProfileIdentity.badge(offline, online, enabled, mode).identity

    @Test fun theModeSaysWhatTheProfileIs() {
        assertEquals(LiveIdentity.OFFLINE, identity(true, 0))
        assertEquals(LiveIdentity.LAN, identity(true, 1))
        assertEquals(LiveIdentity.LIVE_READY, identity(true, 2))
    }

    @Test fun withNetworkingOffEveryModeIsOffline() {
        for (mode in 0..2) assertEquals(LiveIdentity.OFFLINE, identity(false, mode))
    }

    @Test fun anUnknownModeIsOffline() {
        assertEquals(LiveIdentity.OFFLINE, identity(true, 3))
        assertEquals(LiveIdentity.OFFLINE, identity(true, -1))
    }

    @Test fun theBadgeCarriesBothIdsAsGiven() {
        val badge = LiveProfileIdentity.badge(offline, online, true, 2)
        assertEquals(offline, badge.offlineXuid)
        assertEquals(online, badge.onlineXuid)
    }

    @Test fun maskingKeepsTheEnds() {
        assertEquals("0009\u2022\u2022\u2022\u2022\u2022\u2022\u2022\u20221A2B", LiveProfileIdentity.masked(online))
    }

    @Test fun lowercaseIsShownInCapitals() {
        assertEquals(LiveProfileIdentity.masked(online), LiveProfileIdentity.masked(online.lowercase()))
    }

    @Test fun whatIsNotSixteenHexDigitsIsNotShown() {
        for (bad in listOf("", "0009", online.dropLast(1), online + "0", "000900000000XY2B")) {
            assertEquals(bad, "", LiveProfileIdentity.masked(bad))
        }
    }
}
