package xendroid.compose.core

import java.util.Locale

/** What a profile is to a game that asks for Xbox Live. */
enum class LiveIdentity { LIVE_READY, LAN, OFFLINE }

data class LiveProfileBadge(
    val identity: LiveIdentity,
    val offlineXuid: String,
    val onlineXuid: String,
)

/**
 * The badge of a profile. The online XUID always comes from the core (`Emulator.ProfileInfo.onlineXuid`):
 * an account that carries its own uses that one, so deriving it here would show the wrong number.
 */
object LiveProfileIdentity {
    const val MODE_LAN = 1
    const val MODE_XBOX_LIVE = 2

    fun badge(offlineXuid: String, onlineXuid: String, networkEnabled: Boolean, networkMode: Int): LiveProfileBadge =
        LiveProfileBadge(
            identity = when {
                !networkEnabled -> LiveIdentity.OFFLINE
                networkMode == MODE_XBOX_LIVE -> LiveIdentity.LIVE_READY
                networkMode == MODE_LAN -> LiveIdentity.LAN
                else -> LiveIdentity.OFFLINE
            },
            offlineXuid = offlineXuid,
            onlineXuid = onlineXuid,
        )

    /** "0009••••••••1A2B"; empty when [xuid] is not 16 hex digits. */
    fun masked(xuid: String): String {
        val id = xuid.trim().uppercase(Locale.ROOT)
        if (id.length != 16 || id.any { it !in '0'..'9' && it !in 'A'..'F' }) return ""
        return id.take(4) + "•".repeat(8) + id.takeLast(4)
    }
}
