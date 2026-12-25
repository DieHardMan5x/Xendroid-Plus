package xendroid.compose.ui.multiplayer

import org.junit.Assert.assertEquals
import org.junit.Test

class MultiplayerTabsTest {
    @Test fun oldSectionNamesLandOnTheMergedTabs() {
        val expected = mapOf(
            "live" to MultiplayerTab.LIVE, "lobbies" to MultiplayerTab.LIVE,
            "p2p" to MultiplayerTab.SYSTEM_LINK, "lan" to MultiplayerTab.SYSTEM_LINK,
            "diagnostics" to MultiplayerTab.NETWORK,
        )
        for ((name, tab) in expected) {
            assertEquals(name, tab, MultiplayerTabs.resolve(name))
            assertEquals(name, tab, MultiplayerTabs.resolve(name.uppercase()))
        }
    }

    @Test fun newIdsRoundTripAndUnknownIsLive() {
        for (tab in MultiplayerTab.entries) assertEquals(tab, MultiplayerTabs.resolve(tab.id))
        for (name in listOf(null, "", "  ", "relay", "xyz")) assertEquals(MultiplayerTab.LIVE, MultiplayerTabs.resolve(name))
    }

    @Test fun createRoomPrefersTheWorkerThenTheRunningGame() {
        assertEquals(CreateRoomRoute.WORKER_ROOM, MultiplayerTabs.createRoomRoute("https://w.example", true, true))
        assertEquals(CreateRoomRoute.OFFER_IN_RUNNING_GAME, MultiplayerTabs.createRoomRoute("", true, false))
        assertEquals(CreateRoomRoute.LAUNCH_AS_HOST, MultiplayerTabs.createRoomRoute(" ", false, true))
        assertEquals(CreateRoomRoute.PICK_GAME, MultiplayerTabs.createRoomRoute("", false, false))
    }

    @Test fun theRoomListIsNotAskedForBeforeItsInterval() {
        assertEquals(0L, MultiplayerTabs.roomsDueInMs(1_000, null, 300))
        assertEquals(300L, MultiplayerTabs.roomsDueInMs(1_000, 1_000, 300))
        assertEquals(100L, MultiplayerTabs.roomsDueInMs(1_200, 1_000, 300))
        assertEquals(0L, MultiplayerTabs.roomsDueInMs(1_300, 1_000, 300))
        assertEquals(0L, MultiplayerTabs.roomsDueInMs(9_000, 1_000, 300))
        // A clock set back never waits longer than one interval.
        assertEquals(300L, MultiplayerTabs.roomsDueInMs(10, 1_000, 300))
    }

    @Test fun searchCoversTheWholeListByAnyText() {
        val games = (1..200).map { "Game $it" to "4D53%04X".format(it) }
        fun find(q: String) = MultiplayerTabs.search(games, q) { listOf(it.first, it.second, null) }
        assertEquals(200, find("  ").size)
        assertEquals(listOf("Game 200"), find("game 200").map { it.first })
        assertEquals(listOf("Game 13"), find("4d53000d").map { it.first })
        assertEquals(emptyList<Pair<String, String>>(), find("zzz"))
    }
}
