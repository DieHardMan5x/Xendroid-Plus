package xendroid.compose.ui.design

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** Which window gets the upright phone's page. */
class XdLayoutTest {
    @Test fun aPhoneIsAsBefore() {
        // Below 600 dp the only question is, as it always was, whether the window is taller than wide.
        for (w in 280..599 step 7) for (h in 280..1300 step 9)
            assertEquals("$w x $h", h > w, XdLayout.phonePortrait(w.toFloat(), h.toFloat()))
    }

    @Test fun aWindowOnItsSideNeverGetsThePhonesPage() {
        for ((w, h) in listOf(640f to 360f, 914f to 411f, 1280f to 800f, 600f to 600f)) {
            assertFalse("$w x $h", XdLayout.phonePortrait(w, h))
            assertTrue("$w x $h", XdLayout.detailBeside(w, h))
        }
    }

    @Test fun anUprightTabletOrOpenFoldableHasTheRail() {
        assertTrue(XdLayout.phonePortrait(599.9f, 960f))
        for ((w, h) in listOf(600f to 960f, 673f to 841f, 800f to 1280f, 1024f to 1366f)) assertFalse("$w x $h", XdLayout.phonePortrait(w, h))
    }

    @Test fun theGamesPanelNeedsAnExpandedWidthWhenUpright() {
        assertFalse(XdLayout.detailBeside(411f, 914f))
        assertFalse(XdLayout.detailBeside(800f, 1280f))
        assertTrue(XdLayout.detailBeside(1024f, 1366f))
    }
}
