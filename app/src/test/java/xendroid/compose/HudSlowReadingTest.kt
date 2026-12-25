package xendroid.compose

import org.junit.Assert.assertEquals
import org.junit.Test

class HudSlowReadingTest {
    private var reads = 0
    private fun reading(pollHz: Int) = OncePerSecond(pollHz, 0) { ++reads }

    @Test fun at_four_hz_it_reads_once_a_second_and_holds_the_value() {
        val slow = reading(4)
        assertEquals(listOf(1, 1, 1, 1, 2, 2, 2, 2), (0L..7L).map { slow.at(it) })
        assertEquals(2, reads)
    }

    @Test fun a_rate_of_zero_reads_on_every_tick() {
        val slow = reading(0)
        assertEquals(listOf(1, 2, 3), (0L..2L).map { slow.at(it) })
    }

    @Test fun a_rate_above_ten_still_reads_every_tenth_tick() {
        val slow = reading(50)
        (0L..19L).forEach { slow.at(it) }
        assertEquals(2, reads)
    }

    @Test fun between_seconds_the_first_value_stands_without_reading() {
        assertEquals(0, reading(4).at(1))
        assertEquals(0, reads)
    }
}
