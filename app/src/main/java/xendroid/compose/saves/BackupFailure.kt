package xendroid.compose.saves

import java.io.EOFException
import java.io.File
import java.io.IOException
import java.util.zip.ZipException
import java.util.zip.ZipFile
import xendroid.compose.archive.ContentBusyException

/** The failures of a backup or restore a player can do something about; the screen has a text for each. */
enum class BackupFailure {
    NOT_A_BACKUP, WRONG_GAME, NEWER, DAMAGED, TOO_LARGE, NOTHING_TO_SAVE, CANNOT_READ, CANNOT_WRITE,
    NO_SPACE, IN_USE, CHANGED, RECOVERY_PENDING, WHOLE_GAME;

    companion object {
        /** Null for one nobody foresaw: its message is for the log only. */
        fun of(error: Throwable): BackupFailure? = when {
            // First: a full disk shows up inside any other failure.
            generateSequence(error) { it.cause }.take(8).any { it is IOException && isNoSpace(it.message) } -> NO_SPACE
            error is BackupRefusedException -> error.why
            error is ContentBusyException -> IN_USE
            error is PortableChangedException -> CHANGED
            error is SaveRecoveryException -> RECOVERY_PENDING
            else -> null
        }

        private fun isNoSpace(message: String?) =
            message != null && ("ENOSPC" in message || "No space left on device" in message)
    }
}

/** [message] is in English, for logs and tests. */
class BackupRefusedException(val why: BackupFailure, message: String, cause: Throwable? = null) :
    IllegalArgumentException(message, cause)

internal inline fun accept(condition: Boolean, why: BackupFailure, message: () -> String) {
    if (!condition) throw BackupRefusedException(why, message())
}

/** For the saves screen, before anything is unpacked: it only takes the archive it makes itself. */
fun requireSavesArchive(archive: File) {
    val (saves, whole) = try {
        ZipFile(archive).use { (it.getEntry("manifest.json") != null) to (it.getEntry("portable.json") != null) }
    } catch (e: ZipException) {
        throw BackupRefusedException(BackupFailure.NOT_A_BACKUP, "This file is not a zip", e)
    }
    if (saves) return
    accept(!whole, BackupFailure.WHOLE_GAME) { "A whole-game backup, restored from the game's page" }
    throw BackupRefusedException(BackupFailure.NOT_A_BACKUP, "This file is not a save backup")
}

/** Runs a step that only reads the backup: what it refuses means the backup itself is bad. */
internal inline fun <T> readingBackup(block: () -> T): T = try {
    block()
} catch (e: BackupRefusedException) {
    throw e
} catch (e: IllegalArgumentException) {
    throw BackupRefusedException(BackupFailure.DAMAGED, e.message ?: "Damaged backup", e)
} catch (e: ZipException) {
    throw BackupRefusedException(BackupFailure.DAMAGED, e.message ?: "Damaged backup", e)
} catch (e: EOFException) {
    // Compressed data that stops early.
    throw BackupRefusedException(BackupFailure.DAMAGED, e.message ?: "Damaged backup", e)
}
