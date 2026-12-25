package xendroid.compose.ui.controllertest

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.setValue
import xendroid.compose.gamepad.PadAxes
import xendroid.compose.gamepad.StickCircularity

/** Each controller's two sticks over the test, left then right. */
class CircularityStore {
    private val sticks = HashMap<Int, List<StickCircularity>>()

    /** Read by the screen so a reset redraws; new samples come with the new axes. */
    var version by mutableIntStateOf(0)
        private set

    fun of(id: Int): List<StickCircularity> = sticks.getOrPut(id) { listOf(StickCircularity(), StickCircularity()) }

    fun add(id: Int, axes: PadAxes) {
        val (left, right) = of(id)
        left.add(axes.lx, axes.ly)
        right.add(axes.rx, axes.ry)
    }

    fun reset(id: Int) {
        of(id).forEach { it.reset() }
        version++
    }
}
