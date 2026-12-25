package xendroid.compose.ui.design

import org.junit.Assert.assertEquals
import org.junit.Test

class HintFitTest {
    private val menu = listOf("A", "\u25C0/\u25B6", "LB/RB", "Y", "B")
    private val widths = listOf(100, 120, 140, 110, 90)

    private fun shown(room: Int) = hintsThatFit(widths, menu.map(::hintRank), 10, room)
        .mapIndexedNotNull { i, kept -> menu[i].takeIf { kept } }

    @Test fun everythingStaysWhereItFits() = assertEquals(menu, shown(600))

    @Test fun whatMovesByPagesGoesFirstAndAWholeHintAtATime() {
        assertEquals(listOf("A", "LB/RB", "Y", "B"), shown(599))
        assertEquals(listOf("A", "Y", "B"), shown(469))
        assertEquals(listOf("A", "B"), shown(319))
    }

    @Test fun selectAndBackAlwaysStay() = assertEquals(listOf("A", "B"), shown(50))

    @Test fun theMenuOutlivesThePages() {
        val screen = listOf("A", "B", "LB/RB", "LT/RT", "\u2261")
        val kept = hintsThatFit(List(5) { 100 }, screen.map(::hintRank), 0, 400)
        assertEquals(listOf(true, true, true, false, true), kept)
    }

    @Test fun withoutRanksNothingIsLeftOut() = assertEquals(listOf(true, true), hintsThatFit(listOf(80, 80), emptyList(), 0, 100))
}
