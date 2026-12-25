package xendroid.compose.ui.ingame

import androidx.compose.ui.BiasAlignment
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test
import xendroid.compose.R

class GuestNoticeTest {
    @Test fun achievementAlwaysUsesResourceTitleAndKeepsPosition() {
        val notice = guestNotice(
            id = 7L,
            kind = 0,
            message = 0,
            title = "Core English title",
            text = "  30G - Free to go!  ",
            position = 9,
        )
        assertEquals(
            GuestNotice(
                id = 7L,
                kind = GuestNoticeKind.ACHIEVEMENT,
                titleRes = R.string.notice_achievement,
                title = "",
                textRes = null,
                text = "30G - Free to go!",
                position = 9,
            ),
            notice,
        )
    }

    @Test fun gameNoticeTrimsWordsAndKeepsPosition() {
        val notice = guestNotice(
            id = 12L,
            kind = 1,
            message = 3,
            title = "  Checkpoint  ",
            text = "\tProgress saved\n",
            position = 5,
        )
        assertEquals(
            GuestNotice(
                id = 12L,
                kind = GuestNoticeKind.GAME,
                titleRes = null,
                title = "Checkpoint",
                textRes = null,
                text = "Progress saved",
                position = 5,
            ),
            notice,
        )
    }

    @Test fun emulatorMessagesMapEveryTableRowAndForcePositionTwo() {
        val expected = listOf(
            Triple(1, R.string.notice_live_connected, null to ""),
            Triple(2, R.string.notice_live_available, null to ""),
            Triple(3, R.string.notice_live_disconnected, null to ""),
            Triple(4, R.string.notice_live_unavailable, null to ""),
            Triple(5, R.string.notice_invites_unsupported, null to "From Alex"),
            Triple(6, R.string.notice_host_player_one, null to ""),
            Triple(7, R.string.notice_title_update_mismatch, R.string.notice_title_update_mismatch_text to ""),
        )
        for ((message, titleRes, textPair) in expected) {
            val (textRes, text) = textPair
            val notice = guestNotice(
                id = message.toLong(),
                kind = 2,
                message = message,
                title = "Core title $message",
                text = "  From Alex  ",
                position = 9,
            )
            assertEquals(
                "message $message",
                GuestNotice(
                    id = message.toLong(),
                    kind = GuestNoticeKind.EMULATOR,
                    titleRes = titleRes,
                    title = "",
                    textRes = textRes,
                    text = text,
                    position = 2,
                ),
                notice,
            )
        }
    }

    @Test fun unknownKindAndUnknownEmulatorMessageKeepTrimmedCoreWordsAtPositionTwo() {
        val notice = guestNotice(
            id = 42L,
            kind = 99,
            message = 77,
            title = "  Core warning  ",
            text = "  Something happened  ",
            position = 6,
        )
        assertEquals(
            GuestNotice(
                id = 42L,
                kind = GuestNoticeKind.EMULATOR,
                titleRes = null,
                title = "Core warning",
                textRes = null,
                text = "Something happened",
                position = 2,
            ),
            notice,
        )
    }

    @Test fun blankTitleAndBlankTextReturnNull() {
        assertNull(guestNotice(1L, kind = 1, message = 0, title = null, text = null, position = 2))
        assertNull(guestNotice(2L, kind = 1, message = 0, title = "   ", text = "\n\t ", position = 2))
        assertNull(guestNotice(3L, kind = 2, message = 99, title = "", text = "   ", position = 5))
    }

    @Test fun everyConsolePositionMapsToExpectedBias() {
        val expected = mapOf(
            0 to BiasAlignment(0f, 0f),
            1 to BiasAlignment(0f, -1f),
            2 to BiasAlignment(0f, 1f),
            3 to BiasAlignment(0f, 1f),
            4 to BiasAlignment(-1f, 0f),
            5 to BiasAlignment(-1f, -1f),
            6 to BiasAlignment(-1f, 1f),
            7 to BiasAlignment(0f, 1f),
            8 to BiasAlignment(1f, 0f),
            9 to BiasAlignment(1f, -1f),
            10 to BiasAlignment(1f, 1f),
            11 to BiasAlignment(0f, 1f),
        )
        for ((pos, bias) in expected) {
            assertEquals("position $pos", bias, guestNoticeAlignment(pos))
        }
        assertEquals(BiasAlignment(0f, 1f), guestNoticeAlignment(-1))
    }
}
