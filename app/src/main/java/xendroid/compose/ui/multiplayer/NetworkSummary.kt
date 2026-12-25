package xendroid.compose.ui.multiplayer

import android.content.Context
import xendroid.compose.R
import xendroid.compose.core.NativeNetworkStatus
import xendroid.compose.core.NetplayStatusSnapshot
import xendroid.compose.core.P2pStatusSnapshot

/** The connection in one line, in the app's language; null when nothing is connected. */
fun networkSummary(context: Context, p2p: P2pStatusSnapshot?, netplay: NetplayStatusSnapshot?): String? =
    NativeNetworkStatus.formatCompactSummary(p2p, netplay, NativeNetworkStatus.SummaryWords(
        state = { networkStateText(context, it) },
        natOpen = context.getString(R.string.mp_summary_nat_open),
        natModerate = context.getString(R.string.mp_summary_nat_moderate),
        natStrict = context.getString(R.string.mp_summary_nat_strict),
        direct = { connected, total, address -> context.getString(R.string.mp_summary_direct, connected, total, address) },
        systemLink = context.getString(R.string.mp_summary_system_link),
    ))

/** A state of the core's network JSON; one this app does not know is shown as it came. */
internal fun networkStateText(context: Context, state: String): String = when (state) {
    "pending", "connecting" -> context.getString(R.string.mp_overlay_pending)
    "success", "connected" -> context.getString(R.string.mp_overlay_connected)
    "failed" -> context.getString(R.string.mp_overlay_failed)
    "disconnected" -> context.getString(R.string.mp_overlay_offline)
    else -> state
}
