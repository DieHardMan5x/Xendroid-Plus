package xendroid.compose.core

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class RelativeTimeTest {
    private val now = 1_000_000_000L

    @Test fun justNowIsUnderAMinuteEitherWay() {
        assertTrue(isJustNow(now, now))
        assertTrue(isJustNow(now - 59_999, now))
        assertFalse(isJustNow(now - 60_000, now))
        assertTrue(isJustNow(now + 5_000, now))
    }

    @Test fun onlyRelativePhrasesLoseTheCapital() {
        assertEquals("há 5 min", midSentence("Há 5 min"))
        assertEquals("ontem", midSentence("Ontem"))
        assertEquals("anteontem", midSentence("Anteontem"))
        assertEquals("em 2 min", midSentence("Em 2 min"))
        assertEquals("yesterday", midSentence("Yesterday"))
        assertEquals("Dec 3", midSentence("Dec 3"))
        assertEquals("3 de dez.", midSentence("3 de dez."))
    }

    @Test fun underAMinuteNeverAsksForTheZeroMinutesText() {
        val never = { error("formatted a time under a minute") }
        assertEquals("agora mesmo", relativeText(now - 1_000, now, true, "agora mesmo", never))
        assertEquals("Agora mesmo", relativeText(now - 1_000, now, false, "agora mesmo", never))
    }

    @Test fun olderTimesFollowTheSentence() {
        assertEquals("há 38 minutos", relativeText(now - 2_280_000, now, true, "agora mesmo") { "Há 38 minutos" })
        assertEquals("Há 38 minutos", relativeText(now - 2_280_000, now, false, "agora mesmo") { "Há 38 minutos" })
    }
}
