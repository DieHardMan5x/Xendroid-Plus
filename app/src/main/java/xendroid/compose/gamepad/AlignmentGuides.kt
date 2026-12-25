package xendroid.compose.gamepad

import kotlin.math.abs
import kotlin.math.roundToInt

/** Snap grid: cells along the SHORTER screen edge. The longer edge gets proportionally more
 *  cells of the same pixel pitch, so the cells are square. Higher = smaller (finer) cells. */
const val EDITOR_GRID_STEPS = 20

/** Rounds a fraction to the [EDITOR_GRID_STEPS] grid (a visible, coarse grid so "Snap"
 *  actually aligns controls). steps<=0 is identity. */
fun snapFrac(f: Float, steps: Int = EDITOR_GRID_STEPS): Float {
    if (steps <= 0) return f
    return (f * steps).roundToInt() / steps.toFloat()
}

/** The editor's grid choices; [FREE] has no grid and no magnetic guides. */
enum class EditorGrid(val steps: Int) {
    FINE(28), STANDARD(EDITOR_GRID_STEPS), WIDE(12), FREE(0);

    fun next(): EditorGrid = entries[(ordinal + 1) % entries.size]

    /** Cells across and down a [width] x [height] surface; 0 x 0 = no grid. */
    fun cells(width: Int, height: Int): Pair<Int, Int> {
        if (steps <= 0) return 0 to 0
        if (width <= 0 || height <= 0) return steps to steps
        val cell = minOf(width, height).toFloat() / steps
        return (width / cell).roundToInt().coerceAtLeast(2) to (height / cell).roundToInt().coerceAtLeast(2)
    }

    /** Cells a D-pad press is one of: a free layout still moves in small steps. */
    fun nudgeCells(width: Int, height: Int): Pair<Int, Int> =
        if (this == FREE) FINE.cells(width, height).let { it.first * 2 to it.second * 2 } else cells(width, height)
}

data class GuidePoint(val x: Float, val y: Float)

/** A line shown while dragging: [vertical] at x = [at], else horizontal at y = [at] (pixels). */
data class Guide(val vertical: Boolean, val at: Float)

data class SnapResult(val position: GuidePoint, val guides: List<Guide>)

/** Magnetic alignment of a dragged control's center, in pixels. */
object AlignmentGuides {
    /**
     * [moving] pulled onto the nearest line within [tolerancePx] on each axis: the screen's center,
     * another control's center or, horizontally, that center's mirror image. On a tie the
     * screen's center wins, then another control, then a mirror.
     */
    fun snap(moving: GuidePoint, others: List<GuidePoint>, width: Float, height: Float, tolerancePx: Float): SnapResult {
        val x = nearest(moving.x, listOf(width / 2f) + others.map { it.x } + others.map { width - it.x }, tolerancePx)
        val y = nearest(moving.y, listOf(height / 2f) + others.map { it.y }, tolerancePx)
        return SnapResult(
            GuidePoint(x ?: moving.x, y ?: moving.y),
            listOfNotNull(x?.let { Guide(true, it) }, y?.let { Guide(false, it) }),
        )
    }

    private fun nearest(value: Float, lines: List<Float>, tolerance: Float): Float? =
        lines.filter { abs(it - value) <= tolerance }.minByOrNull { abs(it - value) }

    /** True when [next] caught a line [previous] did not hold: the moment for one short buzz. */
    fun caught(previous: List<Guide>, next: List<Guide>): Boolean = next.any { it !in previous }

    /** Where one axis ends on release: on its guide, else on the grid (inside the screen), else as dragged. */
    fun released(dragged: Float, guided: Float?, cells: Int): Float = when {
        guided != null -> guided
        cells <= 0 -> dragged
        else -> snapFrac(dragged, cells).coerceIn(1f / cells, (cells - 1f) / cells)
    }
}
