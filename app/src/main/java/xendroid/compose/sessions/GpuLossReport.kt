package xendroid.compose.sessions

import java.io.File

/**
 * The report the core leaves in the storage root when the GPU is lost, just before it exits
 * (code 86). Android 10 does not tell the exit code, so the file's time says which run and
 * which log session it belongs to; an old file is never blamed on a new one.
 */
object GpuLossReport {
    const val FILE_NAME = "gpu_device_lost_report.txt"
    const val REASON = "GPU device lost (VK_ERROR_DEVICE_LOST)"

    /** The id of the newest run started before the report was written; [runs] are (id, startedAt). */
    fun runToBlame(reportAt: Long?, runs: List<Pair<String, Long>>): String? = reportAt?.let { at ->
        runs.filter { it.second <= at }.maxByOrNull { it.second }?.first
    }

    /** [report] when it is newer than the last shelved session in [logsDir], else null. */
    fun unshelved(report: File, logsDir: File): File? {
        if (!report.isFile || report.length() == 0L) return null
        val lastShelve = logsDir.listFiles { f -> f.name.startsWith("session_") && f.name.endsWith(".zip") }
            ?.maxOfOrNull { it.lastModified() } ?: 0L
        return report.takeIf { it.lastModified() > lastShelve }
    }
}
