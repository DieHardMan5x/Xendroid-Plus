package xendroid.compose.gamepad

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class AlignmentGuidesTest {
    private fun snap(x: Float, y: Float, vararg others: GuidePoint) =
        AlignmentGuides.snap(GuidePoint(x, y), others.toList(), 1000f, 500f, 10f)

    @Test fun pullsOntoTheScreenCenterOnBothAxes() {
        val r = snap(494f, 257f)
        assertEquals(GuidePoint(500f, 250f), r.position)
        assertEquals(listOf(Guide(true, 500f), Guide(false, 250f)), r.guides)
    }

    @Test fun alignsWithANeighbour() {
        val r = snap(205f, 93f, GuidePoint(200f, 100f))
        assertEquals(GuidePoint(200f, 100f), r.position)
        assertEquals(2, r.guides.size)
    }

    @Test fun alignsWithTheMirrorImageHorizontallyOnly() {
        val r = snap(796f, 396f, GuidePoint(200f, 100f))
        assertEquals(GuidePoint(800f, 396f), r.position)
        assertEquals(listOf(Guide(true, 800f)), r.guides)
    }

    @Test fun theNearestOfTwoCandidatesWins() {
        assertEquals(312f, snap(311f, 0f, GuidePoint(302f, 400f), GuidePoint(312f, 400f)).position.x, 0f)
        assertEquals(302f, snap(304f, 0f, GuidePoint(302f, 400f), GuidePoint(312f, 400f)).position.x, 0f)
    }

    @Test fun theToleranceIsTheBoundary() {
        assertEquals(500f, snap(510f, 0f).position.x, 0f)
        val out = snap(510.5f, 0f)
        assertEquals(510.5f, out.position.x, 0f)
        assertTrue(out.guides.isEmpty())
    }

    @Test fun aBuzzOnlyWhenALineIsCaught() {
        val one = listOf(Guide(true, 500f))
        assertTrue(AlignmentGuides.caught(emptyList(), one))
        assertFalse(AlignmentGuides.caught(one, one))
        assertFalse(AlignmentGuides.caught(one, emptyList()))
        assertTrue(AlignmentGuides.caught(one, listOf(Guide(true, 800f))))
    }

    @Test fun releaseKeepsTheGuideAndOtherwiseUsesTheGrid() {
        assertEquals(0.333f, AlignmentGuides.released(0.34f, 0.333f, 20), 0f)
        assertEquals(0.35f, AlignmentGuides.released(0.34f, null, 20), 1e-6f)
        assertEquals(0.34f, AlignmentGuides.released(0.34f, null, 0), 0f)
        assertEquals(0.05f, AlignmentGuides.released(0.001f, null, 20), 1e-6f)
    }

    @Test fun theGridChoicesAndTheirCells() {
        assertEquals(listOf(28, 20, 12, 0), EditorGrid.entries.map { it.steps })
        assertEquals(EditorGrid.FINE, EditorGrid.FREE.next())
        assertEquals(40 to 20, EditorGrid.STANDARD.cells(2000, 1000))
        assertEquals(12 to 24, EditorGrid.WIDE.cells(500, 1000))
        assertEquals(0 to 0, EditorGrid.FREE.cells(2000, 1000))
        assertEquals(112 to 56, EditorGrid.FREE.nudgeCells(2000, 1000))
    }
}
