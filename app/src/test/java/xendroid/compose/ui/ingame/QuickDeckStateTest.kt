package xendroid.compose.ui.ingame

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Quick access: what the controller does with the tiles, and that no action gets lost. */
class QuickDeckStateTest {
    private val all = InGameAction.entries.toSet()

    private fun menu(
        page: InGamePage = InGamePage.GRAPHICS,
        offered: Set<InGameAction> = all,
        guide: Boolean = false,
    ) = InGameMenuState(developer = false, guide = guide, page = page).show(pause = true).offer(offered)

    private fun InGameMenuState.on(action: InGameAction) = select(actions().indexOf(action))

    /** A on the focused entry, as the host does it: it activates "the selected row". */
    private fun InGameMenuState.pressA(): InGameAction? = select(selected).action

    @Test fun everyActionIsOnSomePageInBothLayouts() {
        for (guide in listOf(false, true)) {
            val open = InGameMenuState(developer = true, frameTrace = true, guide = guide, advanced = InGamePage.entries.toSet())
                .offer(all)
            val reachable = InGamePage.entries.flatMap { open.actions(it) }.toSet()
            assertEquals("guide=$guide", emptySet<InGameAction>(), all - reachable)
        }
    }

    @Test fun aPageListsNoActionTwice() {
        for (guide in listOf(false, true)) for (page in InGamePage.entries) {
            val rows = menu(guide = guide, offered = all).actions(page)
            assertEquals("guide=$guide $page", rows.size, rows.toSet().size)
        }
    }

    @Test fun theTwoNewActionsShowOnlyWhenTheHostHasAValue() {
        val without = menu(InGamePage.SESSION, offered = setOf(InGameAction.SAVE_STATES))
        assertTrue(InGameAction.PATCHES_CHEATS !in without.actions())
        assertTrue(InGameAction.APPLY_RECOMMENDED_PROFILE !in without.actions())
        assertEquals(listOf(InGameAction.SAVE_STATES), without.deckActions)
        val with = menu(InGamePage.SESSION)
        assertEquals(listOf(InGameAction.SAVE_STATES, InGameAction.PATCHES_CHEATS, InGameAction.APPLY_RECOMMENDED_PROFILE),
            with.actions().take(3))
        assertEquals(quickDeck, with.deckActions)
    }

    @Test fun upFromTheFirstRowEntersTheTilesAndDownReturnsToThatRow() {
        val rows = menu(InGamePage.SYSTEM)
        val deck = rows.move(-1)
        assertEquals(InGameAction.HUD_PRESET, deck.action)
        assertEquals(-1, deck.selected)
        val back = deck.move(1)
        assertNull(back.deckFocus)
        assertEquals(rows.action, back.action)
        assertEquals("up again on the tiles stays there", deck, deck.move(-1))
    }

    @Test fun upFromAnyOtherRowJustGoesUp() {
        val second = menu(InGamePage.SYSTEM).move(1)
        assertNull(second.move(-1).deckFocus)
        assertEquals(0, second.move(-1).selected)
    }

    @Test fun hudAndSmart30AreWithinThreePresses() {
        val open = menu()
        val up = open.move(-1)
        assertEquals("up, A", InGameAction.HUD_PRESET, up.pressA())
        assertEquals("up, right, A", InGameAction.SMART_30FPS_LOCK, up.moveDeck(1).pressA())
    }

    @Test fun inTheGuideTheyAreOneBladeAway() {
        val open = menu(guide = true)
        assertEquals(InGameAction.RESUME, open.action)
        assertEquals("RB, A", InGameAction.HUD_PRESET, open.changePage(1).pressA())
        assertEquals("LB, down, A", InGameAction.SMART_30FPS_LOCK, open.changePage(-1).move(1).pressA())
    }

    @Test fun leftAndRightWalkTheTilesRoundBothEnds() {
        val deck = menu().move(-1)
        assertEquals(InGameAction.SAVE_STATES, deck.moveDeck(-2).action)
        assertEquals(InGameAction.APPLY_RECOMMENDED_PROFILE, deck.moveDeck(-3).action)
        assertEquals(InGameAction.SAVE_STATES, deck.moveDeck(-3).moveDeck(1).action)
        val rows = menu()
        assertEquals("nothing to walk on the rows", rows, rows.moveDeck(1))
    }

    @Test fun anEmptyDeckIsNeverEntered() {
        val none = menu(offered = emptySet())
        val up = none.move(-1)
        assertNull(up.deckFocus)
        assertEquals("up still wraps to the last row", none.count - 1, up.selected)
    }

    @Test fun lbAndRbKeepTheFocusOnTheTiles() {
        val deck = menu().move(-1).moveDeck(1)
        val next = deck.changePage(1)
        assertEquals(InGamePage.SYSTEM, next.page)
        assertEquals(InGameAction.SMART_30FPS_LOCK, next.action)
        assertEquals("down lands on the new page's row", InGameAction.FPS_LIMIT, next.move(1).action)
    }

    @Test fun aTileThatGoesWhileFocusedHandsTheFocusToANeighbour() {
        val last = menu().move(-1).moveDeck(-3)
        assertEquals(InGameAction.APPLY_RECOMMENDED_PROFILE, last.action)
        val fewer = last.offer(all - InGameAction.APPLY_RECOMMENDED_PROFILE)
        assertEquals(InGameAction.TOUCH_PRESET, fewer.action)
        val hud = menu().move(-1)
        assertEquals("the same tile, one place earlier", InGameAction.HUD_PRESET,
            hud.offer(all - InGameAction.PATCHES_CHEATS).action)
        val gone = hud.offer(emptySet())
        assertNull(gone.deckFocus)
        assertEquals(InGameAction.DISPLAY_MODE, gone.action)
    }

    @Test fun rowsThatAppearKeepTheSelectionOnTheSameAction() {
        val before = menu(InGamePage.SESSION, offered = emptySet()).on(InGameAction.VOLUME)
        assertEquals(InGameAction.VOLUME, before.offer(all).action)
        assertEquals(InGameAction.VOLUME, before.offer(all).offer(emptySet()).action)
        val guide = menu(InGamePage.SESSION, guide = true).on(InGameAction.MULTIPLAYER_P2P)
        assertEquals(InGameAction.MULTIPLAYER_P2P, guide.withGuide(false).action)
        assertEquals(InGameAction.MULTIPLAYER_P2P, guide.withGuide(false).withGuide(true).action)
    }

    @Test fun theGuideSessionStartsWithTheShortListAndHasNoTiles() {
        val guide = menu(InGamePage.SESSION, guide = true)
        assertEquals(guideSessionTop, guide.actions().take(guideSessionTop.size))
        assertTrue(guide.deckActions.isEmpty())
        assertNull(guide.move(-1).deckFocus)
        assertTrue(guide.isGuideTop(InGameAction.HUD_PRESET))
        assertTrue(!guide.isGuideTop(InGameAction.VOLUME))
        assertEquals(InGameAction.SAVE_STATES, menu(InGamePage.SESSION).actions().first())
    }

    @Test fun dialogsTakeTheFocusFromTheTiles() {
        val deck = menu().move(-1)
        val asking = deck.askToQuit()
        assertNull(asking.deckFocus)
        assertNull(asking.action)
        assertEquals(1, asking.move(1).selected)
        assertEquals(InGameAction.HUD_PRESET, asking.cancelQuit().action)
        val logs = deck.showLogs(2)
        assertNull(logs.deckFocus)
        assertEquals(1, logs.move(1).selected)
    }

    @Test fun aTouchOnARowLeavesTheTilesAndReopeningStartsOnTheRows() {
        val deck = menu().move(-1)
        assertNull(deck.select(1).deckFocus)
        assertNull(deck.hide().show(pause = false).deckFocus)
        assertEquals(InGameAction.DISPLAY_MODE, deck.hide().show(pause = false).action)
    }

    @Test fun theHudPageShowsOnlyThePresetAndThePosition() {
        val closed = menu(InGamePage.HUD).actions()
        assertEquals(listOf(InGameAction.HUD_PRESET, InGameAction.HUD_POSITION, InGameAction.MORE_OPTIONS), closed)
        val open = menu(InGamePage.HUD).on(InGameAction.MORE_OPTIONS).toggleAdvanced().actions()
        assertTrue(open.containsAll(listOf(InGameAction.HUD_LAYOUT, InGameAction.HUD_METRICS, InGameAction.PERFORMANCE_HUD)))
    }
}
