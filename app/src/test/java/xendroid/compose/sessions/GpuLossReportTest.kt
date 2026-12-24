package xendroid.compose.sessions

import java.io.File
import java.nio.file.Files
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class GpuLossReportTest {
    private val runs = listOf("old" to 1_000L, "lost" to 5_000L, "after" to 9_000L)

    @Test fun theReportBelongsToTheNewestRunStartedBeforeIt() {
        assertEquals("lost", GpuLossReport.runToBlame(6_000L, runs))
        assertEquals("after", GpuLossReport.runToBlame(20_000L, runs))
    }

    @Test fun aReportOlderThanEveryRunBlamesNone() {
        assertNull(GpuLossReport.runToBlame(500L, runs))
        assertNull(GpuLossReport.runToBlame(null, runs))
    }

    @Test fun aReportGoesWithTheFirstSessionShelvedAfterItOnly() {
        val dir = Files.createTempDirectory("gpu-loss").toFile()
        try {
            val logs = File(dir, "logs").apply { mkdirs() }
            val report = File(dir, GpuLossReport.FILE_NAME)
            assertNull(GpuLossReport.unshelved(report, logs))
            report.writeText("context=poll-completed")
            report.setLastModified(2_000_000L)
            assertEquals(report, GpuLossReport.unshelved(report, logs))
            File(logs, "session_20260101-000000.zip").apply { writeText("z"); setLastModified(3_000_000L) }
            assertNull(GpuLossReport.unshelved(report, logs))
            report.setLastModified(4_000_000L)
            assertEquals(report, GpuLossReport.unshelved(report, logs))
        } finally {
            dir.deleteRecursively()
        }
    }
}
