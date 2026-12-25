package xendroid.compose.ui.library

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import xendroid.compose.compatibility.CompatStatus
import xendroid.compose.core.XeniaWebServicesClient.TitleLiveStats
import xendroid.compose.data.Game
import xendroid.compose.data.GameCollection
import xendroid.compose.data.GameFormat
import xendroid.compose.sessions.TitleActivity

/** The library's filters, search and orders (the chips, the controller tabs). */
class LibraryDataTest {
    private val halo = Game("/g/halo3.iso", "Halo 3", GameFormat.ISO, titleId = "4D5307E6")
    private val forza = Game("/g/forza.zar", "Forza Horizon", GameFormat.ZAR, titleId = "4D5309C9")
    private val geo = Game("/g/geo", "Geometry Wars", GameFormat.STFS, titleId = "584108FF")
    private val noId = Game("/g/demo/default.xex", "Demo", GameFormat.XEX_FOLDER)
    private val games = listOf(halo, forza, geo, noId)

    private fun data(sort: LibrarySort = LibrarySort.NAME_ASC) = LibraryData(
        games = games,
        favorites = setOf(forza.identityKey, "/g/geo"),
        activity = mapOf(
            "4D5307E6" to TitleActivity("4D5307E6", lastPlayedAt = 100, playedMs = 1_000, runs = 1),
            "4D5309C9" to TitleActivity("4D5309C9", lastPlayedAt = 300, playedMs = 9_000, runs = 4),
        ),
        compat = mapOf("4D5307E6" to CompatStatus.PLAYABLE),
        collections = listOf(GameCollection("Racing", listOf(forza.identityKey))),
        sort = sort,
    )

    @Test fun filters() {
        val d = data()
        assertEquals(listOf("Demo", "Forza Horizon", "Geometry Wars", "Halo 3"), d.shown(LibraryFilter.All, "").map { it.name })
        // A favourite saved by launch path before identity keys existed still counts.
        assertEquals(listOf("Forza Horizon", "Geometry Wars"), d.shown(LibraryFilter.Favorites, "").map { it.name })
        assertEquals(listOf("Forza Horizon"), d.shown(LibraryFilter.Collection("Racing"), "").map { it.name })
        assertEquals(emptyList<Game>(), d.shown(LibraryFilter.Collection("Gone"), ""))
        assertEquals(listOf("Halo 3"), d.shown(LibraryFilter.Format(GameFormat.ISO), "").map { it.name })
        assertEquals(listOf("Forza Horizon", "Halo 3"), d.shown(LibraryFilter.Recent, "").map { it.name })
        assertEquals(2, d.count(LibraryFilter.Favorites))
    }

    @Test fun search_by_name_or_title_id() {
        val d = data()
        assertEquals(listOf("Halo 3"), d.shown(LibraryFilter.All, "halo").map { it.name })
        assertEquals(listOf("Forza Horizon"), d.shown(LibraryFilter.All, "4d5309").map { it.name })
        assertEquals(listOf("Geometry Wars"), d.shown(LibraryFilter.Favorites, " wars ").map { it.name })
    }

    @Test fun orders() {
        assertEquals(listOf("Halo 3", "Geometry Wars", "Forza Horizon", "Demo"), data(LibrarySort.NAME_DESC).shown(LibraryFilter.All, "").map { it.name })
        assertEquals(listOf("Forza Horizon", "Halo 3", "Demo", "Geometry Wars"), data(LibrarySort.RECENT).shown(LibraryFilter.All, "").map { it.name })
        assertEquals(setOf(GameFormat.ISO, GameFormat.ZAR, GameFormat.XEX_FOLDER, GameFormat.STFS), data().formats.toSet())
    }

    @Test fun what_is_known_about_a_game() {
        val d = data()
        assertEquals(CompatStatus.PLAYABLE, d.status(halo))
        assertEquals(null, d.status(noId))
        assertEquals(4, d.played(forza)?.runs)
        assertEquals(null, d.played(noId))
    }

    @Test fun filter_keys_survive_recreation() {
        for (f in listOf(LibraryFilter.All, LibraryFilter.Favorites, LibraryFilter.Recent, LibraryFilter.Collection("Racing: 2"),
            LibraryFilter.Format(GameFormat.GOD))) {
            assertEquals(f, LibraryFilter.parse(f.key))
        }
        assertEquals(LibraryFilter.All, LibraryFilter.parse(null))
        assertEquals(LibraryFilter.All, LibraryFilter.parse("fmt:NOPE"))
    }

    private fun rooms(vararg pairs: Pair<String, Int>) = pairs.associate { (id, n) -> id to TitleLiveStats(id, n, n * 2) }
    private fun LibraryData.names(filter: LibraryFilter = LibraryFilter.All) = shown(filter, "").map { it.name }

    @Test fun online_now_lists_only_titles_with_rooms() {
        val d = data().copy(liveStats = rooms("4D5307E6" to 2, "584108FF" to 0, "FFFFFFFF" to 5))
        assertEquals(listOf("Halo 3"), d.names(LibraryFilter.OnlineNow))
        assertEquals(1, d.count(LibraryFilter.OnlineNow))
        assertEquals(7, d.openRooms)
        assertEquals(emptyList<String>(), data().names(LibraryFilter.OnlineNow))
        assertEquals(0, data().openRooms)
    }

    @Test fun online_is_offered_with_rooms_here_or_while_chosen() {
        assertFalse(data().showsOnline(LibraryFilter.All))
        // Rooms of a title that is not installed offer nothing.
        assertFalse(data().copy(liveStats = rooms("FFFFFFFF" to 5)).showsOnline(LibraryFilter.All))
        assertTrue(data().copy(liveStats = rooms("4D5307E6" to 1)).showsOnline(LibraryFilter.All))
        assertTrue(data().showsOnline(LibraryFilter.OnlineNow))
    }

    @Test fun compatibility_filter_takes_one_rating() {
        val d = data().copy(compat = mapOf("4D5307E6" to CompatStatus.PLAYABLE, "4D5309C9" to CompatStatus.IN_GAME))
        assertEquals(listOf("Halo 3"), d.names(LibraryFilter.Compat(CompatStatus.PLAYABLE)))
        assertEquals(listOf("Forza Horizon"), d.names(LibraryFilter.Compat(CompatStatus.IN_GAME)))
        assertEquals(emptyList<String>(), d.names(LibraryFilter.Compat(CompatStatus.NOTHING)))
    }

    @Test fun most_played_with_ties_and_missing_times_falls_back_to_the_name() {
        assertEquals(listOf("Forza Horizon", "Halo 3", "Demo", "Geometry Wars"), data(LibrarySort.MOST_PLAYED).names())
    }

    @Test fun online_rooms_order_ties_by_name_and_is_the_name_order_without_numbers() {
        val d = data(LibrarySort.ONLINE_ROOMS)
        assertEquals(listOf("Demo", "Forza Horizon", "Geometry Wars", "Halo 3"), d.names())
        assertEquals(listOf("Geometry Wars", "Forza Horizon", "Halo 3", "Demo"),
            d.copy(liveStats = rooms("584108FF" to 3, "4D5307E6" to 1, "4D5309C9" to 1)).names())
    }

    @Test fun compatibility_order_is_playable_first_and_unrated_last() {
        val d = data(LibrarySort.COMPATIBILITY).copy(compat = mapOf(
            "4D5307E6" to CompatStatus.NOTHING, "4D5309C9" to CompatStatus.PLAYABLE, "584108FF" to CompatStatus.PLAYABLE))
        assertEquals(listOf("Forza Horizon", "Geometry Wars", "Halo 3", "Demo"), d.names())
    }

    @Test fun equal_names_keep_their_place() {
        val twin = Game("/g/halo3-b.iso", "halo 3", GameFormat.ISO, titleId = "4D5307E6")
        val d = data().copy(games = listOf(twin, halo))
        for (sort in LibrarySort.entries) assertEquals(sort.name, listOf(twin, halo), d.sorted(d.games, sort))
    }

    @Test fun stored_order_names_survive_and_unknown_ones_are_the_default() {
        // What older builds wrote.
        for (name in listOf("NAME_ASC", "NAME_DESC", "FORMAT", "RECENT")) assertEquals(name, LibrarySort.fromStored(name).name)
        assertEquals(LibrarySort.NAME_ASC, LibrarySort.fromStored(null))
        assertEquals(LibrarySort.NAME_ASC, LibrarySort.fromStored("SIZE"))
        assertEquals(LibrarySort.NAME_ASC, LibrarySort.fromStored("name_desc"))
        assertEquals(7, LibrarySort.entries.size)
    }

    @Test fun online_and_rating_keys_survive_recreation_and_bad_ones_are_everything() {
        for (f in listOf(LibraryFilter.OnlineNow) + CompatStatus.entries.map { LibraryFilter.Compat(it) }) {
            assertEquals(f, LibraryFilter.parse(f.key))
        }
        assertEquals(LibraryFilter.All, LibraryFilter.parse("compat:PERFECT"))
        assertEquals(LibraryFilter.All, LibraryFilter.parse("compat:"))
        assertEquals(LibraryFilter.All, LibraryFilter.parse("Online"))
    }

    @Test fun room_updates_reorder_only_when_the_screen_reads_them() {
        val before = data()
        val after = before.copy(liveStats = rooms("4D5307E6" to 2))
        assertEquals(before.orderKey(LibraryFilter.All), after.orderKey(LibraryFilter.All))
        assertNotEquals(before.orderKey(LibraryFilter.OnlineNow), after.orderKey(LibraryFilter.OnlineNow))
        val byRooms = data(LibrarySort.ONLINE_ROOMS)
        assertNotEquals(byRooms.orderKey(LibraryFilter.All), byRooms.copy(liveStats = after.liveStats).orderKey(LibraryFilter.All))
    }

    @Test fun one_icon_the_profile_first() {
        assertEquals(LibraryBadge.Recommended, libraryBadge(recommended = true, active = 3))
        assertEquals(LibraryBadge.Active(2), libraryBadge(recommended = false, active = 2))
        assertEquals(null, libraryBadge(recommended = false, active = 0))
        val d = data().copy(badges = mapOf("4D5307E6" to LibraryBadge.Recommended))
        assertEquals(LibraryBadge.Recommended, d.badge(halo))
        assertEquals(null, d.badge(noId))
    }

    @Test fun controller_tabs_add_online_with_rooms_and_the_picked_format_or_rating() {
        val d = data().copy(liveStats = rooms("4D5307E6" to 1))
        val base = listOf(LibraryFilter.Recent, LibraryFilter.Favorites, LibraryFilter.All, LibraryFilter.OnlineNow,
            LibraryFilter.Collection("Racing"))
        assertEquals(base, controllerTabs(d))
        val rating = LibraryFilter.Compat(CompatStatus.PLAYABLE)
        assertEquals(base + rating, controllerTabs(d, rating))
        assertEquals(LibraryFilter.OnlineNow, controllerTabs(data(), LibraryFilter.OnlineNow)[3])
    }

    @Test fun controller_tabs_are_recents_favourites_everything_then_collections() {
        assertEquals(listOf(LibraryFilter.Recent, LibraryFilter.Favorites, LibraryFilter.All, LibraryFilter.Collection("Racing")),
            controllerTabs(data()))
    }
}
