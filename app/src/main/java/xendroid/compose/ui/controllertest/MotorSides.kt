package xendroid.compose.ui.controllertest

/** What a vibration test button moves. The left motor is the heavy one, the right the sharp one. */
enum class MotorSide { LEFT, RIGHT, BOTH }

/** The buttons for a controller with [motors] motors: a single one never pretends to be two. */
fun motorSides(motors: Int): List<MotorSide> = when {
    motors >= 2 -> listOf(MotorSide.LEFT, MotorSide.RIGHT, MotorSide.BOTH)
    motors == 1 -> listOf(MotorSide.BOTH)
    else -> emptyList()
}

/** Left and right amplitude of a test of [side] at [amplitude]. */
fun motorAmplitudes(side: MotorSide, amplitude: Int): Pair<Int, Int> =
    (if (side == MotorSide.RIGHT) 0 else amplitude) to (if (side == MotorSide.LEFT) 0 else amplitude)
