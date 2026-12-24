package xendroid.compose.screens

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.material3.Button
import androidx.compose.material3.Text
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.RectangleShape
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.click
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performTouchInput
import androidx.test.ext.junit.runners.AndroidJUnit4
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import xendroid.compose.shots.Phone
import xendroid.compose.shots.ShotApp
import xendroid.compose.shots.app
import xendroid.compose.ui.design.InputMode
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.ingame.GuestNotice
import xendroid.compose.ui.ingame.GuestNoticeHost
import xendroid.compose.ui.ingame.guestNotice
import xendroid.compose.ui.x360.LocalX360Sound
import xendroid.compose.ui.x360.X360Sound

@RunWith(AndroidJUnit4::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], application = ShotApp::class, qualifiers = Phone.LAND)
class GuestNoticeScreenTest {
    @get:Rule val compose = createComposeRule()

    @After fun resetSkin() {
        XdSkin.x360 = false
    }

    @Test fun standardNoticeShowsPassesTouchesFinishesAndRepeatsWithNewId() {
        verifyNoticeLifecycle(x360 = false)
    }

    @Test fun x360NoticeShowsPassesTouchesPlaysSoundFinishesAndRepeatsWithNewId() {
        verifyNoticeLifecycle(x360 = true)
    }

    @Test fun ptBrEmulatorNoticeRendersLocalizedStringsInBothLooks() {
        XdSkin.x360 = false
        compose.mainClock.autoAdvance = false
        var notice by mutableStateOf(
            guestNotice(id = 10L, kind = 2, message = 7, title = "EN", text = "EN", position = 5),
        )
        compose.app(InputMode.TOUCH) {
            GuestNoticeHost(notice = notice, onDone = { notice = null })
        }

        compose.mainClock.advanceTimeBy(500L)
        compose.waitForIdle()
        compose.onNodeWithText("Esta atualização é de outra versão do jogo").assertIsDisplayed()
        compose.onNodeWithText("O jogo pode falhar ou fechar.").assertIsDisplayed()

        compose.runOnIdle { XdSkin.x360 = true }
        compose.waitForIdle()
        compose.onNodeWithText("Esta atualização é de outra versão do jogo").assertIsDisplayed()
        compose.onNodeWithText("O jogo pode falhar ou fechar.").assertIsDisplayed()
    }

    @Test fun clearingNoticeHidesWithoutCallingOnDone() {
        XdSkin.x360 = false
        compose.mainClock.autoAdvance = false
        var notice by mutableStateOf(
            guestNotice(id = 5L, kind = 1, message = 0, title = "Game tip", text = "Hold LT to aim", position = 2),
        )
        val done = mutableListOf<Long>()
        compose.app(InputMode.TOUCH) {
            GuestNoticeHost(notice = notice, onDone = { done += it })
        }

        compose.mainClock.advanceTimeBy(500L)
        compose.waitForIdle()
        compose.onNodeWithText("Game tip").assertIsDisplayed()

        compose.runOnIdle { notice = null }
        compose.mainClock.advanceTimeBy(50L)
        compose.waitForIdle()
        // Keeps its content while the exit animation runs.
        compose.onNodeWithText("Game tip").assertIsDisplayed()

        compose.mainClock.advanceTimeBy(500L)
        compose.waitForIdle()
        assertTrue(compose.onAllNodesWithText("Game tip").fetchSemanticsNodes().isEmpty())
        assertTrue("onDone must not be called when notice is cleared", done.isEmpty())
    }

    private fun verifyNoticeLifecycle(x360: Boolean) {
        XdSkin.x360 = x360
        compose.mainClock.autoAdvance = false

        val first = guestNotice(
            id = 1L,
            kind = 0,
            message = 0,
            title = "Achievement unlocked",
            text = "30G - Free to go!",
            position = 2,
        )
        val second = guestNotice(
            id = 2L,
            kind = 0,
            message = 0,
            title = "Achievement unlocked",
            text = "30G - Free to go!",
            position = 2,
        )
        val ptTitle = "Conquista desbloqueada"
        val body = "30G - Free to go!"

        var notice by mutableStateOf<GuestNotice?>(first)
        val done = mutableListOf<Long>()
        var behindClicks = 0
        var notifySounds = 0

        compose.app(InputMode.TOUCH) {
            CompositionLocalProvider(
                LocalX360Sound provides { sound ->
                    if (sound == X360Sound.NOTIFY) notifySounds++
                    true
                },
            ) {
                Box(Modifier.fillMaxSize()) {
                    Button(
                        onClick = { behindClicks++ },
                        shape = RectangleShape,
                        modifier = Modifier.fillMaxSize(),
                    ) {
                        Text("Behind")
                    }
                    GuestNoticeHost(
                        notice = notice,
                        onDone = { id ->
                            done += id
                            if (notice?.id == id) notice = null
                        },
                    )
                }
            }
        }

        // Enter animation finishes; PT-BR achievement title and core text are visible.
        compose.mainClock.advanceTimeBy(500L)
        compose.waitForIdle()
        compose.onNodeWithText(ptTitle).assertIsDisplayed()
        compose.onNodeWithText(body).assertIsDisplayed()
        assertEquals(if (x360) 1 else 0, notifySounds)

        // Tapping the middle of the notice clicks the button behind it.
        compose.onNodeWithText(ptTitle).performTouchInput { click() }
        compose.mainClock.advanceTimeBy(50L)
        compose.waitForIdle()
        assertEquals(1, behindClicks)

        // Hold (4,500 ms) + exit animation finish: onDone fires once and the text disappears.
        compose.mainClock.advanceTimeBy(5_000L)
        compose.waitForIdle()
        assertEquals(listOf(1L), done)
        assertTrue(compose.onAllNodesWithText(ptTitle).fetchSemanticsNodes().isEmpty())
        assertTrue(compose.onAllNodesWithText(body).fetchSemanticsNodes().isEmpty())

        // A second notice with the same words and a new id is shown again.
        compose.runOnIdle { notice = second }
        // The change reaches the composition through the main looper, before the clock moves.
        compose.waitForIdle()
        compose.mainClock.advanceTimeBy(500L)
        compose.waitForIdle()
        compose.onNodeWithText(ptTitle).assertIsDisplayed()
        compose.onNodeWithText(body).assertIsDisplayed()
        assertEquals(if (x360) 2 else 0, notifySounds)

        compose.mainClock.advanceTimeBy(5_000L)
        compose.waitForIdle()
        assertEquals(listOf(1L, 2L), done)
        assertTrue(compose.onAllNodesWithText(ptTitle).fetchSemanticsNodes().isEmpty())
    }
}
