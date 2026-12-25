package xendroid.compose.ui.multiplayer

/** The three tabs of the Multiplayer hub. [id] is what routes and saved state carry. */
enum class MultiplayerTab(val id: String) {
    LIVE("live"),
    SYSTEM_LINK("system_link"),
    NETWORK("network"),
}

/** The player shown on the Live tab's identity strip. */
data class HubProfile(val gamertag: String, val offlineXuid: String, val onlineXuid: String)

/** What "Create Room" does, given what is configured and running. */
enum class CreateRoomRoute { WORKER_ROOM, OFFER_IN_RUNNING_GAME, LAUNCH_AS_HOST, PICK_GAME }

object MultiplayerTabs {
    /** Takes the five old section names too, so links made before the merge still land. */
    fun resolve(name: String?): MultiplayerTab = when (name?.trim()?.lowercase()) {
        "live", "lobbies" -> MultiplayerTab.LIVE
        "p2p", "lan", "system_link" -> MultiplayerTab.SYSTEM_LINK
        "diagnostics", "network" -> MultiplayerTab.NETWORK
        else -> MultiplayerTab.LIVE
    }

    /** A Worker carries the room code by itself; without one the running (or launched) game makes the offer. */
    fun createRoomRoute(signalingUrl: String, emuRunning: Boolean, hasGame: Boolean): CreateRoomRoute = when {
        signalingUrl.isNotBlank() -> CreateRoomRoute.WORKER_ROOM
        emuRunning -> CreateRoomRoute.OFFER_IN_RUNNING_GAME
        hasGame -> CreateRoomRoute.LAUNCH_AS_HOST
        else -> CreateRoomRoute.PICK_GAME
    }

    /**
     * How long before the room list may be asked for again (0: now). Returning to the tab or the
     * app must not ask a volunteer-run server more often than the library does (#283).
     */
    fun roomsDueInMs(nowMs: Long, lastFetchMs: Long?, intervalMs: Long): Long =
        if (lastFetchMs == null) 0L else (intervalMs - (nowMs - lastFetchMs)).coerceIn(0L, intervalMs)

    /** [items] with [query] in any of their [texts], ignoring case; a blank query keeps them all. */
    fun <T> search(items: List<T>, query: String, texts: (T) -> List<String?>): List<T> {
        val q = query.trim()
        if (q.isEmpty()) return items
        return items.filter { item -> texts(item).any { it?.contains(q, ignoreCase = true) == true } }
    }
}
