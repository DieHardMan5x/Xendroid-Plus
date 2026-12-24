package xendroid.compose.data

import java.util.concurrent.CancellationException
import xendroid.compose.archive.ContentBusyException

/** A library folder the user dropped, waiting for its caches to be swept. */
data class PendingCleanup(
    val root: String,
    val titleIds: Set<String>,
    val dueAtMs: Long,
    /** Put off (game running, scan not done): its Undo window is long closed. */
    val postponed: Boolean = false,
)

/**
 * Removed or replaced folders waiting for [OrphanArtifactCleaner], each with its own due time,
 * so a second removal never cancels the first one. Pure: the caller gives the clock, the folder
 * list and the sweep itself. Main thread only.
 */
class OrphanCleanupQueue(
    private val graceMs: Long = OrphanArtifactCleaner.UNDO_GRACE_DELAY_MS,
    private val retryMs: Long = 30_000L,
) {
    private val pending = LinkedHashMap<String, PendingCleanup>()

    val isEmpty: Boolean get() = pending.isEmpty()

    fun nextDueAt(): Long? = pending.values.minOfOrNull { it.dueAtMs }

    /** True while an Undo toast may still be up, so nothing should replace it. */
    fun undoWindowOpen(nowMs: Long): Boolean = pending.values.any { !it.postponed && it.dueAtMs > nowMs }

    fun add(root: String, titleIds: Set<String>, nowMs: Long) {
        val key = key(root)
        val known = pending[key]?.titleIds.orEmpty()
        pending[key] = PendingCleanup(root, known + titleIds, nowMs + graceMs)
    }

    /** Folders that are (back) in the library, by Undo or any other path, are never swept. */
    fun restored(folders: Collection<String>) {
        folders.forEach { pending.remove(key(it)) }
    }

    /**
     * Sweeps everything due in one pass. [scannedFolders] is the list the last finished scan
     * covered: until it matches [folders] the live Title IDs are unknown, so due entries wait.
     * A running game ([ContentBusyException]) also postpones them; nothing is dropped. Any other
     * failure drops the swept entries and is rethrown. Null when nothing was swept.
     */
    suspend fun runDue(
        nowMs: Long,
        folders: List<String>,
        scannedFolders: List<String>?,
        clean: suspend (roots: List<String>, titleIds: Set<String>) -> OrphanCleanupReport,
    ): OrphanCleanupReport? {
        restored(folders)
        val due = pending.values.filter { it.dueAtMs <= nowMs }
        if (due.isEmpty()) return null
        if (folders.isNotEmpty() && scannedFolders?.map(::key)?.toSet() != folders.map(::key).toSet()) {
            postpone(due, nowMs)
            return null
        }
        return try {
            clean(due.map { it.root }, due.flatMapTo(LinkedHashSet()) { it.titleIds }).also { done(due) }
        } catch (e: ContentBusyException) {
            postpone(due, nowMs)
            null
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            done(due)
            throw e
        }
    }

    // Only the instances that were swept: the same folder may have been removed again meanwhile.
    private fun done(entries: List<PendingCleanup>) {
        for (entry in entries) if (pending[key(entry.root)] === entry) pending.remove(key(entry.root))
    }

    private fun postpone(entries: List<PendingCleanup>, nowMs: Long) {
        for (entry in entries) {
            val key = key(entry.root)
            if (pending[key] === entry) pending[key] = entry.copy(dueAtMs = nowMs + retryMs, postponed = true)
        }
    }

    private fun key(root: String): String = root.replace('\\', '/').trim().trimEnd('/')
}
