package xendroid.compose.ui.saves

import android.content.Context
import android.net.Uri
import android.provider.DocumentsContract
import android.util.Log
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import java.io.File
import java.io.IOException
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import xendroid.compose.R
import xendroid.compose.saves.BackupDocument
import xendroid.compose.saves.BackupFailure
import xendroid.compose.saves.BackupRefusedException
import xendroid.compose.saves.GamePortableBackup
import xendroid.compose.saves.PortableReceipt
import xendroid.compose.saves.PortableRestoreOptions
import xendroid.compose.saves.PortableSummary
import xendroid.compose.saves.PreparedPortableRestore

class GameBackupViewModel(
    context: Context,
    val titleId: String,
    private val engine: () -> GamePortableBackup = DevicePortableEnvironment::backup,
    private val document: (Uri) -> BackupDocument = { picked(context.applicationContext, it) },
) : ViewModel() {
    private val context = context.applicationContext

    sealed interface State {
        data object Idle : State
        data class Busy(val message: Int, val cancellable: Boolean) : State
        data class Review(val backup: PreparedPortableRestore) : State
        data object Exported : State
        /** Exported, but [files] were left out. */
        data class ExportedWithout(val files: List<String>) : State
        data object Restored : State
        data object Undone : State
        /** [message] is a text resource; what was thrown goes to the log. */
        data class Failed(val message: Int) : State
    }

    private val _state = MutableStateFlow<State>(State.Idle)
    val state = _state.asStateFlow()
    private val _summary = MutableStateFlow<PortableSummary?>(null)
    val summary = _summary.asStateFlow()
    /** The last restore of this game, while it can still be undone. */
    private val _receipt = MutableStateFlow<PortableReceipt?>(null)
    val receipt = _receipt.asStateFlow()
    private var prepared: PreparedPortableRestore? = null
    private var job: Job? = null
    private var lookup: Job? = null

    private val busy: Boolean get() = _state.value is State.Busy

    fun refresh() {
        lookup?.cancel()
        lookup = viewModelScope.launch {
            _summary.value = withContext(Dispatchers.IO) { runCatching { engine().summary(titleId) }.getOrNull() }
            _receipt.value = withContext(Dispatchers.IO) { runCatching { engine().lastRestore(titleId) }.getOrNull() }
        }
    }

    fun export(uri: Uri) {
        if (busy) return
        _state.value = State.Busy(R.string.game_backup_busy_export, cancellable = true)
        val previous = job
        job = viewModelScope.launch {
            val target = document(uri)
            try {
                // A cancelled backup may still be removing this same document.
                withContext(NonCancellable) { previous?.join() }
                val skipped = withContext(Dispatchers.IO) {
                    val coroutine = currentCoroutineContext()
                    val temporary = File.createTempFile("game-backup-", ".zip", context.cacheDir)
                    try {
                        val result = engine().export(titleId, temporary) { coroutine.ensureActive() }
                        target.write { output ->
                            temporary.inputStream().use { copy(it, output, Long.MAX_VALUE) { coroutine.ensureActive() } }
                        }
                        result.skipped
                    } finally { temporary.delete() }
                }
                _state.value = if (skipped.isEmpty()) State.Exported else State.ExportedWithout(skipped)
            } catch (e: Exception) {
                withContext(NonCancellable + Dispatchers.IO) { target.discard() }
                fail(e)
            }
        }
    }

    fun import(uri: Uri) {
        if (busy) return
        discardPreview()
        _state.value = State.Busy(R.string.game_backup_busy_check, cancellable = true)
        job = viewModelScope.launch {
            var staged: PreparedPortableRestore? = null
            try {
                withContext(Dispatchers.IO) {
                    val coroutine = currentCoroutineContext()
                    val temporary = File.createTempFile("game-restore-", ".zip", context.cacheDir)
                    try {
                        try {
                            context.contentResolver.openInputStream(uri)?.use { input ->
                                temporary.outputStream().use { copy(input, it, MAX_PICKED_BYTES) { coroutine.ensureActive() } }
                            } ?: throw IOException("The provider returned no data")
                        } catch (e: IOException) {
                            throw BackupRefusedException(BackupFailure.CANNOT_READ, "Cannot read the picked file", e)
                        } catch (e: SecurityException) {
                            throw BackupRefusedException(BackupFailure.CANNOT_READ, "No access to the picked file", e)
                        }
                        staged = engine().prepare(temporary, titleId) { coroutine.ensureActive() }
                    } finally { temporary.delete() }
                }
                val ready = checkNotNull(staged)
                prepared = ready
                _state.value = State.Review(ready)
            } catch (e: Exception) {
                if (e is CancellationException) staged?.let(::discardLater)
                fail(e)
            }
        }
    }

    fun restore(options: PortableRestoreOptions) {
        val preview = prepared ?: return
        if (busy) return
        // The restore owns the preview from here: leaving the screen must not delete what it moves.
        prepared = null
        _state.value = State.Busy(R.string.game_backup_busy_restore, cancellable = false)
        // One that started before would show the undo as it was then.
        lookup?.cancel()
        job = viewModelScope.launch {
            try {
                _receipt.value = withContext(Dispatchers.IO) { engine().restore(preview, options) }
                _state.value = State.Restored
            } catch (e: Exception) {
                discardLater(preview)
                fail(e)
            }
            refresh()
        }
    }

    fun undo() {
        val last = _receipt.value ?: return
        if (busy) return
        _state.value = State.Busy(R.string.game_backup_busy_undo, cancellable = false)
        lookup?.cancel()
        job = viewModelScope.launch {
            try {
                withContext(Dispatchers.IO) { engine().undo(last) }
                _receipt.value = null
                _state.value = State.Undone
            } catch (e: Exception) {
                fail(e)
            }
            // Also after a failure: only the files tell whether it can still be undone.
            refresh()
        }
    }

    /** Stops a backup or a check; restores and undos run to the end. */
    fun cancel() {
        if ((_state.value as? State.Busy)?.cancellable != true) return
        job?.cancel()
        _state.value = State.Idle
    }

    fun dismiss() {
        if (busy) return
        discardPreview()
        _state.value = State.Idle
    }

    private fun discardPreview() {
        prepared?.let(::discardLater)
        prepared = null
    }

    private fun discardLater(preview: PreparedPortableRestore) {
        val cleanup = CoroutineScope(SupervisorJob() + Dispatchers.IO)
        cleanup.launch { try { engine().discard(preview) } catch (_: Exception) { } finally { cleanup.cancel() } }
    }

    private fun fail(e: Exception) {
        if (e is CancellationException) throw e
        Log.w(TAG, "Backup of $titleId failed", e)
        _state.value = State.Failed(textOf(BackupFailure.of(e)))
    }

    private fun copy(input: java.io.InputStream, output: java.io.OutputStream, limit: Long, checkCancelled: () -> Unit) {
        val buffer = ByteArray(64 * 1024)
        var total = 0L
        while (true) {
            checkCancelled()
            val n = input.read(buffer)
            if (n < 0) break
            total += n
            if (total > limit) throw BackupRefusedException(BackupFailure.TOO_LARGE, "The picked file is too large")
            output.write(buffer, 0, n)
        }
    }

    override fun onCleared() = discardPreview()

    internal companion object {
        private const val TAG = "GameBackup"
        private const val MAX_PICKED_BYTES = 576L * 1024 * 1024

        /** Opened with "wt": a plain "w" may leave the end of a longer older file behind the new one. */
        fun picked(context: Context, uri: Uri): BackupDocument {
            val resolver = context.contentResolver
            return BackupDocument({ resolver.openOutputStream(uri, "wt") }, { resolver.openInputStream(uri) },
                { DocumentsContract.deleteDocument(resolver, uri) })
        }

        fun textOf(failure: BackupFailure?): Int = when (failure) {
            BackupFailure.NOT_A_BACKUP -> R.string.game_backup_not_a_backup
            BackupFailure.WRONG_GAME -> R.string.game_backup_wrong_game
            BackupFailure.NEWER -> R.string.game_backup_newer
            BackupFailure.DAMAGED -> R.string.game_backup_damaged
            BackupFailure.TOO_LARGE -> R.string.game_backup_too_large
            BackupFailure.NOTHING_TO_SAVE -> R.string.game_backup_nothing
            BackupFailure.CANNOT_READ -> R.string.game_backup_read_failed
            BackupFailure.CANNOT_WRITE -> R.string.game_backup_write_failed
            BackupFailure.NO_SPACE -> R.string.game_backup_no_space
            BackupFailure.IN_USE -> R.string.game_backup_in_use
            BackupFailure.CHANGED -> R.string.game_backup_undo_changed
            BackupFailure.RECOVERY_PENDING -> R.string.game_backup_recovery_pending
            BackupFailure.WHOLE_GAME -> R.string.game_backup_whole_game
            null -> R.string.game_backup_unexpected
        }
    }
}
