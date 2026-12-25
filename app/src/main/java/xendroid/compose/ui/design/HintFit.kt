package xendroid.compose.ui.design

/** How soon a hint leaves a bar too narrow for all of them: A and B never, what moves by pages first. */
internal fun hintRank(buttons: String): Int = when (buttons) {
    "A", "B" -> 0
    "\u2261" -> 1
    "LB/RB" -> 3
    "\u25C0/\u25B6" -> 4
    "LT/RT" -> 5
    else -> 2
}

/**
 * Which hints, [widths] wide and [gap] apart, stay in [room]. The highest of [ranks] goes first (the last one among equals);
 * rank 0, or none given, never goes.
 */
internal fun hintsThatFit(widths: List<Int>, ranks: List<Int>, gap: Int, room: Int): List<Boolean> {
    val kept = MutableList(widths.size) { true }
    fun total(): Int {
        val on = widths.indices.filter { kept[it] }
        return on.sumOf { widths[it] } + gap * (on.size - 1).coerceAtLeast(0)
    }
    while (total() > room) {
        val drop = widths.indices.reversed().filter { kept[it] && ranks.getOrElse(it) { 0 } > 0 }.maxByOrNull { ranks[it] } ?: break
        kept[drop] = false
    }
    return kept
}
