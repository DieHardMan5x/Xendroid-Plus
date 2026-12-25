package xendroid.compose.saves

import java.io.IOException
import java.io.InputStream
import java.io.OutputStream

/**
 * The document the system's file screen gave for a backup: a new, empty one it just created, or
 * an older backup the player chose to replace. The older one is only lost to a finished backup or
 * to one that had already begun to overwrite it.
 */
class BackupDocument(
    private val output: () -> OutputStream?,
    private val input: () -> InputStream?,
    private val delete: () -> Unit,
) {
    @Volatile private var overwriting = false

    fun write(copy: (OutputStream) -> Unit) {
        val stream = try { output() } catch (e: Exception) { throw cannotWrite(e) } ?: throw cannotWrite(null)
        overwriting = true
        try { stream.use(copy) } catch (e: IOException) { throw cannotWrite(e) }
    }

    /** After a failure: removes what this backup created or left half-written. Call off the main thread. */
    fun discard() {
        if (overwriting || isEmpty()) runCatching(delete)
    }

    /** False when it cannot be told: an empty file left behind is better than a backup lost. */
    private fun isEmpty(): Boolean = runCatching { input()?.use { it.read() == -1 } }.getOrNull() == true

    private fun cannotWrite(cause: Exception?) =
        BackupRefusedException(BackupFailure.CANNOT_WRITE, "Cannot write the backup file", cause)
}
