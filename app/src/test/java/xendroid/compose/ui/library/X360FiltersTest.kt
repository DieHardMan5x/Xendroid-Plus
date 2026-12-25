package xendroid.compose.ui.library

import org.junit.Assert.assertEquals
import org.junit.Test
import xendroid.compose.compatibility.CompatStatus
import xendroid.compose.core.XeniaWebServicesClient.TitleLiveStats
import xendroid.compose.data.Game
import xendroid.compose.data.GameFormat
import xendroid.compose.ui.x360.x360Filters

/** The Xbox 360 "show me" offers what the library filters by. */
class X360FiltersTest {
    private val halo = Game("/g/halo3.iso", "Halo 3", GameFormat.ISO, titleId = "4D5307E6")
    private val forza = Game("/g/forza.zar", "Forza Horizon", GameFormat.ZAR, titleId = "4D5309C9")
    private val data = LibraryData(listOf(halo, forza), emptySet(), emptyMap(), emptyMap(), emptyList(), LibrarySort.NAME_ASC)
    private val base = listOf(LibraryFilter.All, LibraryFilter.Favorites, LibraryFilter.Recent)
    private val formats = listOf(LibraryFilter.Format(GameFormat.ISO), LibraryFilter.Format(GameFormat.ZAR))

    @Test fun rooms_and_ratings_appear_only_when_there_are_any() {
        assertEquals(base + formats, x360Filters(data, LibraryFilter.All))
        val known = data.copy(liveStats = mapOf("4D5307E6" to TitleLiveStats("4D5307E6", 1, 1)),
            compat = mapOf("4D5309C9" to CompatStatus.PLAYABLE))
        assertEquals(base + LibraryFilter.OnlineNow + formats + LibraryFilter.Compat(CompatStatus.PLAYABLE),
            x360Filters(known, LibraryFilter.All))
    }

    @Test fun the_chosen_filter_stays_after_what_it_lists_is_gone() {
        assertEquals(base + LibraryFilter.OnlineNow + formats, x360Filters(data, LibraryFilter.OnlineNow))
        val gone = LibraryFilter.Compat(CompatStatus.BOOTS)
        assertEquals(base + formats + gone, x360Filters(data, gone))
    }
}
