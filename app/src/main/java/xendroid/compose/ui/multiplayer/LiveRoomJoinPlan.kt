package xendroid.compose.ui.multiplayer

/** What one press of "Join & Play" on a public room has to do. */
sealed interface LiveRoomJoinPlan {
    data object GameMissing : LiveRoomJoinPlan

    /** Nothing to ask: turn Live on first if [switchOnLive], then open the game. */
    data class Launch(val switchOnLive: Boolean) : LiveRoomJoinPlan

    /** Patches or plugins that can desync the match: warn before opening. */
    data class ConfirmRisk(val switchOnLive: Boolean, val patches: List<String>, val plugins: Int) : LiveRoomJoinPlan

    companion object {
        fun of(
            installed: Boolean,
            networkEnabled: Boolean,
            networkMode: String,
            riskyPatches: List<String>,
            riskyPlugins: Int = 0,
        ): LiveRoomJoinPlan {
            if (!installed) return GameMissing
            val switchOn = !networkEnabled || networkMode.trim().trim('"') != "2"
            return if (riskyPatches.isEmpty() && riskyPlugins <= 0) Launch(switchOn)
            else ConfirmRisk(switchOn, riskyPatches, riskyPlugins)
        }
    }
}
