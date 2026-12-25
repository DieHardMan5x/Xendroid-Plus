package xendroid.compose.gamepad

import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.atan2
import kotlin.math.hypot

/** How round a stick's full travel is: the farthest reach in each direction of a turn. */
class StickCircularity {
    private val reach = FloatArray(SECTORS)

    /** One raw sample, -1..1 per axis. Samples near the center (rest, noise) say nothing of the rim. */
    fun add(x: Float, y: Float) {
        if (!x.isFinite() || !y.isFinite()) return
        val r = hypot(x, y)
        if (r < RIM) return
        val turn = (atan2(y, x) + PI.toFloat()) / (2f * PI.toFloat())
        val sector = (turn * SECTORS).toInt().mod(SECTORS)
        if (r > reach[sector]) reach[sector] = r
    }

    val visited: Int get() = reach.count { it > 0f }

    /** Share of the turn covered so far, 0..1. */
    val coverage: Float get() = visited.toFloat() / SECTORS

    /** Mean distance from a perfect circle in percent; null until 90% of the turn was covered. */
    fun error(): Float? {
        val seen = visited
        if (seen < NEEDED) return null
        var sum = 0f
        for (r in reach) if (r > 0f) sum += abs(r - 1f)
        return sum / seen * 100f
    }

    /** The farthest reach of [sector], 0 when it was not visited. */
    fun reachOf(sector: Int): Float = reach[sector]

    fun reset() = reach.fill(0f)

    enum class Grade { GOOD, FAIR, POOR }

    companion object {
        const val SECTORS = 36
        /** 90% of the sectors, rounded up. */
        const val NEEDED = 33
        private const val RIM = 0.5f

        fun grade(errorPercent: Float): Grade = when {
            errorPercent <= 8f -> Grade.GOOD
            errorPercent <= 15f -> Grade.FAIR
            else -> Grade.POOR
        }

        /** The angle of a sector's middle, radians, in the stick's own axes. */
        fun angleOf(sector: Int): Float = ((sector + 0.5f) / SECTORS) * 2f * PI.toFloat() - PI.toFloat()
    }
}
