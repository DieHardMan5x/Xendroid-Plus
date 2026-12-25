package xendroid.compose

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test
import xendroid.compose.core.FrontendLaunch
import java.io.File

class FrontendLaunchColorModeTest {
    @Test
    fun colorModeDefaultIsZeroAndGammaPrecedenceIsDeterministic() {
        assertEquals(0, FrontendLaunch.WINDOW_COLOR_MODE_DEFAULT)

        // Per-game override wins over global.
        val perGame = FrontendLaunch.resolveLaunchDisplayConfig(
            globalGammaType = 1,
            perGameGammaType = 3,
            fromExternalFrontend = true,
        )
        assertEquals(0, perGame.windowColorMode)
        assertEquals(3, perGame.kernelDisplayGammaType)
        assertTrue(perGame.fromExternalFrontend)
        assertEquals(listOf("--kernel_display_gamma_type=3"), perGame.toLaunchArgs())

        // Invalid per-game falls back to valid global.
        val globalFallback = FrontendLaunch.resolveLaunchDisplayConfig(
            globalGammaType = 1,
            perGameGammaType = 99,
            fromExternalFrontend = false,
        )
        assertEquals(1, globalFallback.kernelDisplayGammaType)

        // Does not duplicate if caller already supplied --kernel_display_gamma_type=...
        assertEquals(
            emptyList<String>(),
            perGame.toLaunchArgs(listOf("--kernel_display_gamma_type=0")),
        )
    }

    @Test
    fun unreadGammaPassesNothingSoTheCoreDefaultStands() {
        for ((global, perGame) in listOf(null to null, null to -1, 99 to null)) {
            val config = FrontendLaunch.resolveLaunchDisplayConfig(
                globalGammaType = global,
                perGameGammaType = perGame,
                fromExternalFrontend = true,
            )
            assertEquals(null, config.kernelDisplayGammaType)
            assertEquals(emptyList<String>(), config.toLaunchArgs())
        }
        assertEquals(emptyList<String>(), FrontendLaunch.LaunchDisplayConfig().toLaunchArgs())
    }

    @Test
    fun globalGammaIsNotForcedOnATitleWhoseOwnFileWasNotRead() {
        val config = FrontendLaunch.resolveLaunchDisplayConfig(
            globalGammaType = 1,
            perGameGammaType = null,
            fromExternalFrontend = true,
            titleKnown = false,
        )
        assertEquals(emptyList<String>(), config.toLaunchArgs())
    }

    @Test
    fun shortcutMimeDoesNotMakeAndroidAppendAnExtension() {
        // text/plain made the document picker save "Game.xendroid.txt".
        assertEquals("application/octet-stream", FrontendLaunch.SHORTCUT_MIME)
    }

    @Test
    fun distinguishesExternalFrontendLaunchesFromInternalLibraryLaunches() {
        assertTrue(
            FrontendLaunch.isExternalFrontendLaunch(
                hasGameUriExtra = false,
                hasAutoStartExtra = true,
                hasDataUri = false,
                hasInternalLaunchToken = false,
            ),
        )
        assertTrue(
            FrontendLaunch.isExternalFrontendLaunch(
                hasGameUriExtra = false,
                hasAutoStartExtra = false,
                hasDataUri = true,
                hasInternalLaunchToken = false,
            ),
        )
        assertFalse(
            FrontendLaunch.isExternalFrontendLaunch(
                hasGameUriExtra = true,
                hasAutoStartExtra = false,
                hasDataUri = false,
                hasInternalLaunchToken = true,
                hasTitleIdExtra = true,
            ),
        )
    }

    @Test
    fun xendroidShortcutExportRoundTripsCleanly() {
        val suggested = FrontendLaunch.suggestShortcutFileName("Halo 3: ODST", "4D530877")
        assertTrue(suggested.endsWith(".xendroid"))
        assertFalse(suggested.contains(':'))

        val payload = FrontendLaunch.formatShortcut(
            path = "/storage/emulated/0/Games/Halo3ODST.iso",
            titleId = "4D530877",
            name = "Halo 3: ODST",
        )
        val parsed = FrontendLaunch.parseShortcut(payload)
        assertNotNull(parsed)
        assertEquals("/storage/emulated/0/Games/Halo3ODST.iso", parsed!!.path)
        assertEquals("4D530877", parsed.titleId)
        assertEquals("Halo 3: ODST", parsed.name)
    }

    @Test
    fun emulatorHostActivitySetsColorModeDefaultInOnCreateBeforeSurfaceView() {
        val candidates = listOf(
            File("src/main/java/xendroid/compose/EmulatorHostActivity.kt"),
            File("app/src/main/java/xendroid/compose/EmulatorHostActivity.kt"),
        )
        val hostFile = candidates.firstOrNull { it.isFile }
            ?: error("Could not locate EmulatorHostActivity.kt from ${File(".").absolutePath}")
        val src = hostFile.readText()
        val onCreateIdx = src.indexOf("override fun onCreate(")
        val colorModeIdx = src.indexOf("window.colorMode = ActivityInfo.COLOR_MODE_DEFAULT", startIndex = onCreateIdx)
        val installSurfaceIdx = src.indexOf("installSurfaceView()", startIndex = onCreateIdx)

        assertTrue("onCreate must be found", onCreateIdx >= 0)
        assertTrue("COLOR_MODE_DEFAULT must be set in onCreate", colorModeIdx in (onCreateIdx + 1) until installSurfaceIdx)
    }
}
