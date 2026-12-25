package xendroid.compose.ui.library

import android.content.Context
import android.text.format.DateUtils
import androidx.compose.runtime.Composable
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.core.content.edit
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import xendroid.compose.R
import xendroid.compose.compatibility.CompatStatus
import xendroid.compose.core.XeniaWebServicesClient
import xendroid.compose.data.Game
import xendroid.compose.data.GameCollection
import xendroid.compose.data.GameFormat
import xendroid.compose.data.isFavorite
import xendroid.compose.sessions.TitleActivity

/** The library as the screens draw it: every game, and what is known about each. */
@Immutable
data class LibraryData(
    val games: List<Game>,
    val favorites: Set<String>,
    val activity: Map<String, TitleActivity>,
    val compat: Map<String, CompatStatus>,
    val collections: List<GameCollection>,
    val sort: LibrarySort,
    val liveStats: Map<String, XeniaWebServicesClient.TitleLiveStats> = emptyMap(),
    /** The one icon under a card, by upper-case Title ID. */
    val badges: Map<String, LibraryBadge> = emptyMap(),
) {
    fun favorite(game: Game) = isFavorite(game, favorites)
    fun played(game: Game): TitleActivity? = game.titleId?.uppercase()?.let { activity[it] }
    fun status(game: Game): CompatStatus? = game.titleId?.uppercase()?.let { compat[it] }
    fun liveCount(game: Game): Int = game.titleId?.uppercase()?.let { liveStats[it]?.lobbyCount } ?: 0
    fun badge(game: Game): LibraryBadge? = game.titleId?.uppercase()?.let { badges[it] }

    /** Open rooms over every title the server lists, installed or not. */
    val openRooms: Int get() = liveStats.values.sumOf { it.lobbyCount }

    /** The "online now" filter is offered while a game here has rooms, and stays while it is the chosen one. */
    fun showsOnline(current: LibraryFilter): Boolean = current == LibraryFilter.OnlineNow || games.any { liveCount(it) > 0 }

    private fun matcher(filter: LibraryFilter): (Game) -> Boolean {
        val members = (filter as? LibraryFilter.Collection)?.let { f -> collections.firstOrNull { it.name == f.name } }?.members?.toHashSet()
        return { game ->
            when (filter) {
                LibraryFilter.All -> true
                LibraryFilter.Favorites -> favorite(game)
                is LibraryFilter.Collection -> members != null && game.identityKey in members
                is LibraryFilter.Format -> game.format == filter.format
                LibraryFilter.Recent -> played(game) != null
                LibraryFilter.OnlineNow -> liveCount(game) > 0
                is LibraryFilter.Compat -> status(game) == filter.tier
            }
        }
    }

    /** [games] through [filter] and [query], in the chosen order. */
    fun shown(filter: LibraryFilter, query: String): List<Game> {
        val q = query.trim()
        val matches = matcher(filter)
        val list = games.filter { game ->
            matches(game) && (q.isEmpty() || game.name.contains(q, ignoreCase = true) || game.titleId?.contains(q, ignoreCase = true) == true)
        }
        return when {
            filter == LibraryFilter.Recent -> sortByRecent(list, activity)
            else -> sorted(list, sort)
        }
    }

    /** How many games [filter] holds; no ordering, the chips ask on every composition. */
    fun count(filter: LibraryFilter): Int = games.count(matcher(filter))

    /** Stable: equal keys fall back to the name. Without online numbers, online rooms is the name order. */
    fun sorted(list: List<Game>, sort: LibrarySort): List<Game> {
        val byName = compareBy<Game> { it.name.lowercase() }
        return when (sort) {
            LibrarySort.NAME_ASC -> list.sortedWith(byName)
            LibrarySort.NAME_DESC -> list.sortedByDescending { it.name.lowercase() }
            LibrarySort.FORMAT -> list.sortedWith(compareBy<Game> { it.format.name }.then(byName))
            LibrarySort.RECENT -> sortByRecent(list, activity)
            LibrarySort.MOST_PLAYED -> list.sortedWith(compareByDescending<Game> { played(it)?.playedMs ?: 0L }.then(byName))
            LibrarySort.ONLINE_ROOMS -> list.sortedWith(compareByDescending<Game> { liveCount(it) }.then(byName))
            // Playable first; a game nobody rated comes after every rated one.
            LibrarySort.COMPATIBILITY -> list.sortedWith(compareByDescending<Game> { status(it)?.ordinal ?: -1 }.then(byName))
        }
    }

    /** What [shown] depends on: room counts only when the filter or the order reads them. */
    fun orderKey(filter: LibraryFilter): List<Any?> = listOf(games, favorites, activity, compat, collections, sort,
        liveStats.takeIf { filter == LibraryFilter.OnlineNow || sort == LibrarySort.ONLINE_ROOMS })

    /** The formats present, in a fixed order (the format chips). */
    val formats: List<GameFormat> get() = GameFormat.entries.filter { f -> games.any { it.format == f } }
}

/** The one icon of a card's second line. */
sealed interface LibraryBadge {
    /** A recommended settings profile exists for the title. */
    data object Recommended : LibraryBadge
    /** Patches and plugins switched on. */
    data class Active(val count: Int) : LibraryBadge
}

/** The profile wins over the count; neither is no icon. */
fun libraryBadge(recommended: Boolean, active: Int): LibraryBadge? = when {
    recommended -> LibraryBadge.Recommended
    active > 0 -> LibraryBadge.Active(active)
    else -> null
}

/** What the library lists: everything, the favorites, one collection, one format, recents (controller tabs),
 *  games with open rooms, or one compatibility rating. */
sealed interface LibraryFilter {
    data object All : LibraryFilter
    data object Favorites : LibraryFilter
    data object Recent : LibraryFilter
    data class Collection(val name: String) : LibraryFilter
    data class Format(val format: GameFormat) : LibraryFilter
    data object OnlineNow : LibraryFilter
    data class Compat(val tier: CompatStatus) : LibraryFilter

    /** Kept across recreation as text. */
    val key: String get() = when (this) {
        All -> "all"; Favorites -> "fav"; Recent -> "recent"
        is Collection -> "col:$name"; is Format -> "fmt:${format.name}"
        OnlineNow -> "online"; is Compat -> "compat:${tier.name}"
    }

    companion object {
        fun parse(key: String?): LibraryFilter = when {
            key == "fav" -> Favorites
            key == "recent" -> Recent
            key == "online" -> OnlineNow
            key?.startsWith("compat:") == true -> CompatStatus.entries.firstOrNull { it.name == key.removePrefix("compat:") }?.let { Compat(it) } ?: All
            key?.startsWith("col:") == true -> Collection(key.removePrefix("col:"))
            key?.startsWith("fmt:") == true -> GameFormat.entries.firstOrNull { it.name == key.removePrefix("fmt:") }?.let { Format(it) } ?: All
            else -> All
        }
    }
}

/** Cover size of the touch grid: small, medium, large (minimum column width in dp). */
enum class CoverDensity(val minWidth: Int) { SMALL(86), MEDIUM(110), LARGE(144) }

/** The grid's cover size, an app preference. */
object CoverDensityStore {
    private const val PREFS = "ui_look"
    private const val KEY = "cover_density"
    fun read(context: Context): CoverDensity =
        CoverDensity.entries.firstOrNull { it.name == context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString(KEY, null) } ?: CoverDensity.MEDIUM
    fun write(context: Context, density: CoverDensity) =
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit { putString(KEY, density.name) }
}

/** Up to this many games the filter and order are cheap enough to run while composing. */
private const val INLINE_SHOWN_LIMIT = 150

/**
 * [LibraryData.shown] for the screen: off the main thread on a long library, null until the first
 * result, and computed again only when [LibraryData.orderKey] changes.
 */
@Composable
fun rememberShown(data: LibraryData, filter: LibraryFilter, query: String, sortShown: Boolean = false): List<Game>? {
    val inline = data.games.size <= INLINE_SHOWN_LIMIT
    val key = data.orderKey(filter)
    fun compute() = data.shown(filter, query).let { if (sortShown) data.sorted(it, data.sort) else it }
    val now = remember(inline, key, filter, query, sortShown) { if (inline) compute() else null }
    val later by produceState<List<Game>?>(null, inline, key, filter, query, sortShown) {
        if (!inline) value = withContext(Dispatchers.Default) { compute() }
    }
    return now ?: later
}

/** A format as the chips and the sheet name it. */
@Composable
fun formatLabel(format: GameFormat): String = when (format) {
    GameFormat.ISO -> "ISO"
    GameFormat.ZAR -> "ZAR"
    GameFormat.GOD -> "GOD"
    GameFormat.XEX_FOLDER -> stringResource(R.string.xd_fmt_xex)
    GameFormat.STFS -> "XBLA"
}

/** "2 h ago", "yesterday": when the game was last played, in the shown language. */
@Composable
fun playedAgo(played: TitleActivity?): String? {
    played ?: return null
    LocalContext.current
    return DateUtils.getRelativeTimeSpanString(played.lastPlayedAt, System.currentTimeMillis(),
        DateUtils.MINUTE_IN_MILLIS, DateUtils.FORMAT_ABBREV_RELATIVE).toString()
}

/** "14 h 32 min": total play time. */
fun playTime(played: TitleActivity?): String? = played?.let { xendroid.compose.sessions.formatPlayTime(it.playedMs) }

/** The short disc badge on a cover ("Disc 1/3"). */
@Composable
fun discBadge(game: Game): String? = if (game.isMultiDisc) stringResource(R.string.xd_lib_disc_badge, game.discNumber, game.discCount) else null
