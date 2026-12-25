package xendroid.compose.ui.x360

import android.content.Context
import android.util.Log
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.produceState
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import xendroid.compose.core.ContentPaths
import xendroid.compose.core.EmulatorRuntime
import xendroid.compose.R
import xendroid.compose.core.LiveIdentity
import xendroid.compose.core.LiveProfileIdentity
import xendroid.compose.data.ProfileSlots
import xendroid.compose.settings.ConfigStore

/** A profile's id and gamertag. */
internal data class X360SignedIn(val xuid: String, val gamertag: String)

/**
 * Who is signed in as P1 now (the profile the console starts games as), read from the settings and the profile list;
 * null when nobody is, or the profiles cannot be read. For the screens that have no library view model to ask.
 */
internal suspend fun x360SignedIn(context: Context): X360SignedIn? = withContext(Dispatchers.IO) {
    runCatching {
        EmulatorRuntime.ensureLoaded()
        val handle = ConfigStore(context.applicationContext).openLiveSnapshot()
        val xuid = try {
            ProfileSlots.normalize(List(ProfileSlots.COUNT) { slot -> handle.getString(ProfileSlots.SECTION, ProfileSlots.key(slot)) })[0]
        } finally { handle.closeDiscard() }
        EmulatorRuntime.emulator
            ?.list_profiles(ContentPaths.contentRoot().absolutePath)
            ?.toList().orEmpty()
            .firstOrNull { it.xuid.equals(xuid, ignoreCase = true) }
            ?.let { X360SignedIn(it.xuid, it.gamertag.orEmpty()) }
    }.onFailure { Log.w("X360SignedIn", "Reading who is signed in failed", it) }.getOrNull()
}

/** `network_mode` as the config holds it (it may come quoted); 0 (offline) when unset or unreadable. */
internal fun liveNetworkMode(raw: String?): Int = raw?.trim()?.trim('"')?.toIntOrNull() ?: 0

/** Whether the saved settings put a profile on Xbox Live. */
internal suspend fun x360LiveReady(context: Context): Boolean = withContext(Dispatchers.IO) {
    runCatching {
        EmulatorRuntime.ensureLoaded()
        val handle = ConfigStore(context.applicationContext).openLiveSnapshot()
        try {
            LiveProfileIdentity.badge("", "", handle.getBool("Kernel", "network_enabled", true),
                liveNetworkMode(handle.getString("Live", "network_mode"))).identity == LiveIdentity.LIVE_READY
        } finally { handle.closeDiscard() }
    }.onFailure { Log.w("X360SignedIn", "Reading the network settings failed", it) }.getOrDefault(false)
}

/** [x360LiveReady] for a composable: null while it is being read. */
@Composable
internal fun rememberX360LiveReady(): Boolean? {
    val context = LocalContext.current
    val ready by produceState<Boolean?>(null) { value = x360LiveReady(context) }
    return ready
}

/** The "LIVE" seal beside a gamertag: white on a green dark enough to read it. */
@Composable
internal fun X360LiveSeal(m: X360Metrics) {
    Text(
        stringResource(R.string.live_profile_seal),
        style = x360Style(m.px(12f).coerceAtLeast(9.dp), FontWeight.SemiBold),
        color = Color.White,
        maxLines = 1,
        modifier = Modifier.background(X360Colors.seal).padding(horizontal = m.px(5f)),
    )
}
