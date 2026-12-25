package xendroid.compose.core

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** Keys while a panel is over the game's menu. */
class PanelKeysTest {
    private val a = 1L
    private val b = 2L

    @Test fun thePressThatOpenedThePanelIsNotThePanels() {
        val consumed = mutableSetOf(a)
        assertTrue("held", PanelKeys.belongsToMenu(consumed, a, released = false, repeatCount = 3))
        assertTrue("its release", PanelKeys.belongsToMenu(consumed, a, released = true, repeatCount = 0))
        // Off the list: the next press and release reach the panel, and later the game.
        assertEquals(emptySet<Long>(), consumed)
        assertFalse(PanelKeys.belongsToMenu(consumed, a, released = false, repeatCount = 0))
        assertFalse(PanelKeys.belongsToMenu(consumed, a, released = true, repeatCount = 0))
    }

    @Test fun aFreshPressIsThePanelsEvenIfTheLastReleaseNeverCame() {
        val consumed = mutableSetOf(a, b)
        assertFalse(PanelKeys.belongsToMenu(consumed, a, released = false, repeatCount = 0))
        assertFalse(PanelKeys.belongsToMenu(consumed, a, released = false, repeatCount = 1))
        assertFalse(PanelKeys.belongsToMenu(consumed, a, released = true, repeatCount = 0))
        assertEquals(setOf(b), consumed)
    }
}
