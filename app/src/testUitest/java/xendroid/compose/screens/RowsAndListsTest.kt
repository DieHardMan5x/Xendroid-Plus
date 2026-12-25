package xendroid.compose.screens

import android.content.Context
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.assert
import androidx.compose.ui.test.assertHeightIsAtLeast
import androidx.compose.ui.test.assertIsOff
import androidx.compose.ui.test.assertIsOn
import androidx.compose.ui.test.hasScrollToNodeAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.isToggleable
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithText

import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performScrollToIndex
import androidx.compose.ui.test.performScrollToNode
import androidx.compose.ui.unit.dp
import androidx.test.ext.junit.runners.AndroidJUnit4
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.AppContainer
import xendroid.compose.R
import xendroid.compose.data.ProfilePick
import xendroid.compose.patches.LivePatchItem
import xendroid.compose.patches.PatchApplyScope
import xendroid.compose.patches.PatchFilter
import xendroid.compose.shots.FakeCore
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.Phone
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.ui.content.ContentManagerViewModel
import xendroid.compose.ui.content.ContentManagerViewModel.ContentEntry
import xendroid.compose.ui.content.ContentManagerViewModel.GameContent
import xendroid.compose.ui.content.ContentManagerViewModel.ListState
import xendroid.compose.ui.content.FoundPackage
import xendroid.compose.ui.content.InstallBody
import xendroid.compose.ui.content.InstalledAll
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.patches.XdPatchesList
import xendroid.compose.ui.profile.ProfileManagerViewModel
import xendroid.compose.ui.profile.ProfilesScreen
import xendroid.compose.ui.profile.ProfilesSections
import xendroid.compose.ui.saves.SaveManagerScreen
import xendroid.compose.ui.saves.SaveManagerViewModel
import xendroid.compose.ui.saves.SavesSections
import xendroid.compose.ui.content.PackageList
import xendroid.compose.ui.content.TrashBody
import xendroid.compose.saves.TrashedContent

/** Switches that are whole rows, and long lists that build and sort only what they must. */
@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.PORT)
class RowsAndListsTest {
    @get:Rule val compose = createComposeRule()

    private val prefs get() = Fixture.context.getSharedPreferences("backup-sync", Context.MODE_PRIVATE)

    @After fun standard() {
        XdSkin.x360 = false
        prefs.edit().clear().commit()
        Fixture.context.getSharedPreferences(ProfilePick.PREFS, Context.MODE_PRIVATE).edit().clear().commit()
    }

    private fun text(id: Int) = Fixture.context.getString(id)

    /** One node with the name and the state, tall enough, that moves when pressed. */
    private fun isASwitchRow(title: Int, startsOn: Boolean) {
        val row = compose.onNode(hasText(text(title), ignoreCase = true) and isToggleable())
        row.performScrollTo().assertHeightIsAtLeast(48.dp).assert(SemanticsMatcher.expectValue(SemanticsProperties.Role, Role.Switch))
        if (startsOn) row.assertIsOn() else row.assertIsOff()
        row.performClick()
        compose.waitForIdle()
        if (startsOn) row.assertIsOff() else row.assertIsOn()
    }

    private fun savesByThemselves() {
        prefs.edit().putString("tree_4D5307E6", "content://test.documents/tree/saves").commit()
        val vm = AppContainer(Fixture.context).saveManagerViewModelFactory("4D5307E6").create(SaveManagerViewModel::class.java)
        compose.app { SaveManagerScreen(vm, "Halo 3", onBack = {}, initialSection = SavesSections.SYNC) }
        Fixture.settle(10)
        compose.waitForIdle()
        isASwitchRow(R.string.xd_sv_auto, startsOn = false)
        assertTrue(prefs.getBoolean("auto_4D5307E6", false))
    }

    @Test fun savingByItselfIsASwitchRow() = savesByThemselves()

    @Test fun savingByItselfIsASwitchRowIn360() {
        XdSkin.x360 = true
        savesByThemselves()
    }

    @Test fun askingWhoPlaysIsASwitchRow() {
        FakeCore.profiles = listOf(FakeCore.profile(Fixture.P1, "Chefe"))
        val vm = AppContainer(Fixture.context).profileManagerViewModelFactory().create(ProfileManagerViewModel::class.java)
        Fixture.settleUntil { vm.listState.value is ProfileManagerViewModel.ListState.Loaded }
        compose.app { ProfilesScreen(vm, onBack = {}, initialSection = ProfilesSections.PLAYERS) }
        Fixture.settle(10)
        compose.waitForIdle()
        isASwitchRow(R.string.pf_ask, startsOn = true)
    }

    @Test fun thePatchesAreFilteredOnlyWhenSomethingOfThemChanges() {
        val items = List(40) { LivePatchItem("p$it", "file.patch.toml", "Patch $it", null, null, "", false, false, PatchApplyScope.NEXT_BOOT, null, null, false) }
        var showScope by mutableStateOf(true)
        var query by mutableStateOf("zzz")
        var read = 0
        compose.app {
            XdPatchesList(items, PatchFilter.ALL, query, onToggle = {}, onImport = {}, onFilter = {}, onQuery = {}, showScope = showScope,
                labelOf = { read++; it.fileName })
        }
        fun rows() = compose.onAllNodes(isToggleable()).fetchSemanticsNodes().size
        assertEquals(0, rows())
        read = 0
        showScope = false
        compose.waitForIdle()
        assertEquals("only the names are read again", items.size, read)
        query = "Patch 7"
        compose.waitForIdle()
        assertEquals(1, rows())
    }

    @Test fun theContentOfManyGamesIsBuiltAsItIsReached() {
        // The library hands them in another order; the list goes by name.
        val games = (1..200).reversed().map { i ->
            val id = "4D53%04X".format(i)
            GameContent(id, listOf(ContentEntry("dlc$i", "Package %03d".format(i), 1024, 2, id)), emptyList())
        }
        val state = ListState.Loaded(dlc = games.flatMap { it.dlc }, updates = emptyList(), games = games)
        compose.app {
            InstalledAll(state, name = { "Game %03d".format(it.takeLast(4).toInt(16)) }, art = { null }, size = { "$it B" }, busy = false,
                onOpen = {}, onRemove = {}, onInstall = {})
        }
        fun shown(name: String) = compose.onAllNodesWithText(name).fetchSemanticsNodes().size
        assertEquals(1, shown("Game 001"))
        assertEquals("the last game is not built yet", 0, shown("Game 200"))
        compose.onNode(hasScrollToNodeAction()).performScrollToNode(hasText("Game 200"))
        assertEquals(1, shown("Game 200"))
    }

    @Test fun oneGamesContentInTheListOfAllIsBuiltAsItIsReached() {
        fun entry(dir: String, name: String, type: Int, id: String) = ContentEntry(dir, name, 1024, type, id)
        val big = GameContent("4D5307E6", (1..200).map { entry("dlc$it", "Song %03d".format(it), 2, "4D5307E6") },
            listOf(entry("tu", "Update 9", 0xB0000, "4D5307E6")))
        // The same folder name under another game must not clash as a list key.
        val other = GameContent("4D530800", listOf(entry("dlc1", "Other pack", 2, "4D530800")), emptyList())
        val games = listOf(other, big)
        val state = ListState.Loaded(dlc = games.flatMap { it.dlc }, updates = big.updates, games = games)
        compose.app {
            InstalledAll(state, name = { if (it == "4D5307E6") "Band" else "Zoo" }, art = { null }, size = { "$it B" }, busy = false,
                onOpen = {}, onRemove = {}, onInstall = {})
        }
        fun top(name: String) = compose.onNodeWithText(name).fetchSemanticsNode().positionInRoot.y
        assertTrue("the game, its update, then its DLC", top("Band") < top("Update 9") && top("Update 9") < top("Song 001"))
        builtAsReached("Song 001", "Song 200")
        compose.onNode(hasScrollToNodeAction()).performScrollToNode(hasText("Other pack"))
        compose.onNodeWithText("Other pack").assertExists()
    }

    @Test fun installingAPackageLeavesTheListWhereItWas() {
        var found by mutableStateOf((1..60).map { i ->
            FoundPackage("/storage/dlc/pack$i", "PACK%03d".format(i), "4D5307E6", 2, "Package $i", 1024, modified = 1000L - i)
        })
        compose.app {
            InstallBody(all = true, found = found, folders = emptyList(), direct = ContentManagerViewModel.DirectView(), free = null, busy = false,
                name = { it }, size = { "$it B" }, onPick = {}, onInstall = {}, onLookAgain = {}, onAddFolder = {}, onRemoveFolder = {}, onDirect = { _, _ -> })
        }
        fun shown(name: String) = compose.onAllNodesWithText(name).fetchSemanticsNodes().size
        // Two items come before the packages: PACK021 ends up on top.
        compose.onNode(hasScrollToNodeAction()).performScrollToIndex(22)
        assertEquals(1, shown("PACK022"))
        found = found.map { if (it.fileName == "PACK021") it.copy(installed = true) else it }
        compose.waitForIdle()
        assertEquals("the next one is still there", 1, shown("PACK022"))
        assertEquals("the installed one left for the end", 0, shown("PACK021"))
    }

    @Test fun theFoundPackagesAreBuiltAsTheyAreReached() {
        val found = (1..200).map { i ->
            FoundPackage("/storage/dlc/pack$i", "PACK%03d".format(i), "4D5307E6", 2, "Package $i", 1024, modified = 1000L - i)
        }
        compose.app {
            InstallBody(all = true, found = found, folders = emptyList(), direct = ContentManagerViewModel.DirectView(), free = null, busy = false,
                name = { it }, size = { "$it B" }, onPick = {}, onInstall = {}, onLookAgain = {}, onAddFolder = {}, onRemoveFolder = {}, onDirect = { _, _ -> })
        }
        fun shown(name: String) = compose.onAllNodesWithText(name).fetchSemanticsNodes().size
        assertEquals("the last package is not built yet", 0, shown("PACK200"))
        // One list scrolls, the newest first.
        val list = compose.onNode(hasScrollToNodeAction())
        list.performScrollToNode(hasText("PACK001"))
        assertEquals(1, shown("PACK001"))
        list.performScrollToNode(hasText("PACK200"))
        assertEquals(1, shown("PACK200"))
        assertEquals("the first ones are let go", 0, shown("PACK001"))
    }

    @Test fun oneGamesPackagesAreBuiltAsTheyAreReached() {
        val dlc = (1..200).map { ContentEntry("dlc$it", "Song %03d".format(it), 1024, 2, "4D5307E6") }
        compose.app { PackageList(dlc, "none", size = { "$it B" }, busy = false, onRemove = {}) }
        builtAsReached("Song 001", "Song 200")
    }

    @Test fun theTrashIsBuiltAsItIsReached() {
        val trashed = (1..200).map { TrashedContent("t$it", "4D5307E6", 2, "dlc$it", "Song %03d".format(it), 1024, 0) }
        compose.app {
            TrashBody(ListState.Loaded(dlc = emptyList(), updates = emptyList(), games = emptyList(), trashed = trashed), all = true, name = { it },
                size = { "$it B" }, busy = false, onEmpty = {}, onRestore = {}, onPurge = {})
        }
        builtAsReached("Song 001", "Song 200")
    }

    private fun builtAsReached(first: String, last: String) {
        fun shown(name: String) = compose.onAllNodesWithText(name).fetchSemanticsNodes().size
        assertEquals(1, shown(first))
        assertEquals("the last line is not built yet", 0, shown(last))
        compose.onNode(hasScrollToNodeAction()).performScrollToNode(hasText(last))
        assertEquals(1, shown(last))
    }
}
