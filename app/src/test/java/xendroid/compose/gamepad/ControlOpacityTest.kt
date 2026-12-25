package xendroid.compose.gamepad

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class ControlOpacityTest {
    @Test fun valuesOutOfRangeAreHeldAndJunkFollowsTheGlobal() {
        assertNull(ControlOpacity.clean(null))
        assertNull(ControlOpacity.clean(Float.NaN))
        assertEquals(0.15f, ControlOpacity.clean(0f)!!, 0f)
        assertEquals(1f, ControlOpacity.clean(3f)!!, 0f)
        assertEquals(0.4f, ControlOpacity.clean(0.4f)!!, 0f)
    }

    @Test fun aControlsOwnOpacityWinsOverTheGlobal() {
        assertEquals(0.65f, ControlOpacity.drawn(null, 0.65f, 0.65f), 0f)
        assertEquals(1f, ControlOpacity.drawn(1f, 0.65f, 0.65f), 0f)
        assertEquals(0.2f, ControlOpacity.drawn(0.2f, 0.65f, 0.65f), 0f)
    }

    @Test fun autoHideFadesAControlWithItsOwnOpacityToo() {
        assertEquals(0.5f, ControlOpacity.drawn(1f, 0.3f, 0.6f), 1e-6f)
        assertEquals(0f, ControlOpacity.drawn(1f, 0f, 0.6f), 0f)
        assertEquals(0.8f, ControlOpacity.drawn(0.8f, 0f, 0f), 0f)
    }

    @Test fun stepsStartFromTheGlobalAndStopAtTheEnds() {
        assertEquals(0.7f, ControlOpacity.step(null, 0.65f, 1), 1e-6f)
        assertEquals(0.6f, ControlOpacity.step(null, 0.65f, -1), 1e-6f)
        assertEquals(0.15f, ControlOpacity.step(0.15f, 0.65f, -1), 1e-6f)
        assertEquals(1f, ControlOpacity.step(1f, 0.65f, 1), 1e-6f)
    }

    @Test fun layoutChangesKeepTheOpacity() {
        val button = OnScreenControl.Button(ControlId.A, Kc.A, "A", 0.5f, 0.5f).withOpacity(0.3f)
        assertEquals(0.3f, button.withLayout(x = 0.1f).opacity!!, 0f)
        assertNull(button.withOpacity(null).opacity)
    }
}
