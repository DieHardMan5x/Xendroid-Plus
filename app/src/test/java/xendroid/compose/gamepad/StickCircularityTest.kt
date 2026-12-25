package xendroid.compose.gamepad

import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.max
import kotlin.math.abs
import kotlin.math.sin
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Test

class StickCircularityTest {
    private fun turn(samples: Int = 720, until: Float = 1f, shape: (Float, Float) -> Pair<Float, Float>): StickCircularity {
        val stick = StickCircularity()
        for (i in 0 until (samples * until).toInt()) {
            val a = (i + 0.5f) / samples * 2f * PI.toFloat() - PI.toFloat()
            val (x, y) = shape(cos(a), sin(a))
            stick.add(x, y)
        }
        return stick
    }

    @Test fun aPerfectCircleHasNoError() {
        val stick = turn { c, s -> c to s }
        assertEquals(36, stick.visited)
        assertEquals(0f, stick.error()!!, 0.01f)
    }

    @Test fun aSquareGateReadsAsFarFromRound() {
        // Each axis reaches 1 by itself, so the corners go out to 1.41.
        val error = turn { c, s -> val m = max(abs(c), abs(s)); c / m to s / m }.error()!!
        assertEquals(16.3f, error, 0.5f)
        assertEquals(StickCircularity.Grade.POOR, StickCircularity.grade(error))
    }

    @Test fun anEllipseReadsItsShortAxis() {
        val error = turn { c, s -> c to s * 0.7f }.error()!!
        assertEquals(16f, error, 3f)
        assertEquals(StickCircularity.Grade.POOR, StickCircularity.grade(error))
    }

    @Test fun noNumberUntilNinetyPercentOfTheTurn() {
        val short = turn(until = 32f / 36f) { c, s -> c to s }
        assertEquals(32, short.visited)
        assertNull(short.error())
        assertNotNull(turn(until = 33f / 36f) { c, s -> c to s }.error())
    }

    @Test fun noiseAtTheCenterAndJunkAreIgnored() {
        val stick = turn { c, s -> c * 0.2f to s * 0.2f }
        stick.add(Float.NaN, 1f)
        assertEquals(0, stick.visited)
    }

    @Test fun resetStartsOver() {
        val stick = turn { c, s -> c to s }
        stick.reset()
        assertEquals(0f, stick.coverage, 0f)
        assertNull(stick.error())
    }

    @Test fun theGradeBoundaries() {
        assertEquals(StickCircularity.Grade.GOOD, StickCircularity.grade(8f))
        assertEquals(StickCircularity.Grade.FAIR, StickCircularity.grade(8.01f))
        assertEquals(StickCircularity.Grade.FAIR, StickCircularity.grade(15f))
        assertEquals(StickCircularity.Grade.POOR, StickCircularity.grade(15.01f))
    }
}
