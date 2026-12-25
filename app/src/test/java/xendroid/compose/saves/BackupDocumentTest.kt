package xendroid.compose.saves

import java.io.File
import java.io.IOException
import java.io.OutputStream
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class BackupDocumentTest {
    @get:Rule val folder = TemporaryFolder()

    private fun document(file: File, output: () -> OutputStream? = { file.outputStream() }) =
        BackupDocument(output, { file.inputStream() }, { file.delete() })

    @Test fun anOlderBackupSurvivesAFailureBeforeTheFirstByte() {
        val old = folder.newFile("old.zip").apply { writeText("a good backup") }
        document(old).discard()
        assertEquals("a good backup", old.readText())
    }

    @Test fun anOlderBackupSurvivesADocumentThatCannotBeOpened() {
        val old = folder.newFile("old.zip").apply { writeText("a good backup") }
        for (output in listOf<() -> OutputStream?>({ null }, { throw SecurityException("no access") })) {
            val target = document(old, output)
            val error = assertThrows(BackupRefusedException::class.java) { target.write { it.write(1) } }
            assertEquals(BackupFailure.CANNOT_WRITE, error.why)
            target.discard()
            assertEquals("a good backup", old.readText())
        }
    }

    @Test fun theEmptyDocumentOfTheFileScreenIsRemoved() {
        val created = folder.newFile("new.zip")
        document(created).discard()
        assertFalse(created.exists())
    }

    @Test fun aHalfWrittenBackupIsRemoved() {
        val half = folder.newFile("half.zip").apply { writeText("an older one") }
        val target = document(half)
        assertThrows(BackupRefusedException::class.java) { target.write { it.write(1); throw IOException("EIO") } }
        target.discard()
        assertFalse(half.exists())
    }

    @Test fun oneThatCannotBeReadIsLeftAlone() {
        var deleted = false
        BackupDocument({ null }, { throw IOException("offline") }, { deleted = true }).discard()
        BackupDocument({ null }, { null }, { deleted = true }).discard()
        assertFalse(deleted)
    }

    @Test fun aFinishedBackupHoldsWhatWasWritten() {
        val file = folder.newFile("done.zip")
        document(file).write { it.write("backup".toByteArray()) }
        assertTrue(file.readText() == "backup")
    }
}
