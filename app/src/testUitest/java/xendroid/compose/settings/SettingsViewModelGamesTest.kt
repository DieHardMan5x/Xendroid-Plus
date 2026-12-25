package xendroid.compose.settings

import androidx.test.ext.junit.runners.AndroidJUnit4
import java.io.File
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config
import xendroid.compose.shots.Fixture
import xendroid.compose.shots.ShotApp

@RunWith(AndroidJUnit4::class)
@Config(sdk = [34], application = ShotApp::class)
class SettingsViewModelGamesTest {
    /** The first read is slow and has the values from before a change; the second one saw it. */
    @Test fun aSlowReadDoesNotUndoTheOneAfterIt() {
        val dir = File(Fixture.context.cacheDir, "games").apply { mkdirs() }
        File(dir, "4D5307E6.config.toml").writeText("x")
        val reads = AtomicInteger()
        val slowStarted = CountDownLatch(1)
        val letSlowEnd = CountDownLatch(1)
        val index = GameOverridesIndex({ dir }) {
            if (reads.incrementAndGet() == 1) {
                slowStarted.countDown()
                letSlowEnd.await(20, TimeUnit.SECONDS)
                mapOf("GPU|vsync" to "true")
            } else {
                mapOf("GPU|vsync" to "false")
            }
        }
        val vm = SettingsViewModel(SettingsRepository(ConfigStore(Fixture.context)), index)
        assertTrue(slowStarted.await(20, TimeUnit.SECONDS))
        vm.reloadGameValues()
        Fixture.settle(20)
        letSlowEnd.countDown()
        Fixture.settleUntil { reads.get() == 2 }
        Fixture.settle(20)
        assertEquals(mapOf("4D5307E6" to mapOf("GPU|vsync" to "false")), vm.gameValues.value)
    }
}
