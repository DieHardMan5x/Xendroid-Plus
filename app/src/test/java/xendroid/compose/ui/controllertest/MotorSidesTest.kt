package xendroid.compose.ui.controllertest

import org.junit.Assert.assertEquals
import org.junit.Test

class MotorSidesTest {
    @Test fun twoMotorsGetThreeButtonsAndOneMotorOnlyOne() {
        assertEquals(listOf(MotorSide.LEFT, MotorSide.RIGHT, MotorSide.BOTH), motorSides(2))
        assertEquals(listOf(MotorSide.BOTH), motorSides(1))
        assertEquals(emptyList<MotorSide>(), motorSides(0))
    }

    @Test fun eachSideMovesOnlyItsMotor() {
        assertEquals(200 to 0, motorAmplitudes(MotorSide.LEFT, 200))
        assertEquals(0 to 200, motorAmplitudes(MotorSide.RIGHT, 200))
        assertEquals(200 to 200, motorAmplitudes(MotorSide.BOTH, 200))
    }
}
