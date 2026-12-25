package xendroid.compose.ui.content

import java.io.File

/**
 * "Use directly from here": the folders of [SECTION]|[NAME], which the core reads title updates and DLC
 * from without installing them (ContentManager::LoosePackages in content_manager.cc). The only place that
 * knows the list's format and what the core takes from it.
 */
object LooseContent {
    const val SECTION = "Storage"
    const val NAME = "content_loose_dirs"

    /** Subfolder levels the core looks into below each folder of the list. */
    const val CORE_DEPTH = 2

    /** XCONTENT_DATA::file_name_raw: the core skips a file with a longer name. */
    const val CORE_NAME_BYTES = 42

    /** IsLooseContentType: saves, profiles and whole games are never read from these folders. */
    const val DLC_TYPE = 0x00000002
    const val UPDATE_TYPE = 0x000B0000

    private const val REFUSED = "\"*+,/:;<=>?|\\"

    /** A found package, as far as these rules need it. */
    data class Candidate(val path: String, val titleId: String?, val contentType: Int, val installed: Boolean)

    fun parse(list: String?): List<String> = list.orEmpty().split(';').filter { it.isNotEmpty() }

    /** One spelling per folder, with or without the slash at the end. */
    private fun key(folder: String): String = folder.trimEnd('/').ifEmpty { "/" }

    /** The list is ';' separated and has no escape, so such a path cannot be kept in it. */
    fun canStore(folder: String): Boolean = folder.isNotEmpty() && ';' !in folder

    fun contains(list: String?, folder: String): Boolean = parse(list).any { key(it) == key(folder) }

    /** [list] with [folder] on or off. The other entries, typed by hand included, stay as they are. */
    fun with(list: String?, folder: String, on: Boolean): String {
        val entries = parse(list)
        val next = when {
            !on -> entries.filterNot { key(it) == key(folder) }
            !canStore(folder) || contains(list, folder) -> entries
            else -> entries + key(folder)
        }
        return next.joinToString(";")
    }

    /** The core's IsValidPackageFileName (and the installer's own ".xd-" names, which it skips). */
    fun coreTakesName(name: String): Boolean =
        name.isNotEmpty() && name != "." && name != ".." && !name.startsWith(".xd-") &&
            name.length <= CORE_NAME_BYTES && name == name.trim() &&
            name.all { it.code in 0x20..0x7F && it !in REFUSED }

    /** Subfolders between [folder] and [file]: 0 for a file right in it, null when it is not under it. */
    fun levelsBelow(folder: String, file: String): Int? {
        val base = key(folder).let { if (it.endsWith('/')) it else "$it/" }
        val path = file.replace(File.separatorChar, '/')
        if (!path.startsWith(base)) return null
        return path.substring(base.length).count { it == '/' }
    }

    /** What the core makes of [file] with [list]: null when no folder of the list holds it. */
    fun reach(list: String?, file: String): DirectState? {
        val levels = parse(list).mapNotNull { levelsBelow(it, file) }.minOrNull() ?: return null
        return when {
            levels > CORE_DEPTH -> DirectState.TOO_DEEP
            !coreTakesName(fileName(file)) -> DirectState.BAD_NAME
            else -> DirectState.IN_USE
        }
    }

    private fun fileName(path: String): String = path.replace(File.separatorChar, '/').substringAfterLast('/')

    /**
     * What to say of each package that lies in a folder of its game's list, by path. [listFor] and
     * [updatesOn] are the game's effective settings (its own config wins over the global one);
     * [installedUpdates] the names of the title updates installed for it.
     */
    fun states(
        packages: List<Candidate>,
        listFor: (titleId: String) -> String?,
        updatesOn: (titleId: String) -> Boolean,
        installedUpdates: (titleId: String) -> List<String>,
    ): Map<String, DirectState> {
        val out = LinkedHashMap<String, DirectState>()
        val reached = packages.filter { p ->
            val title = p.titleId ?: return@filter false
            if (p.contentType != DLC_TYPE && p.contentType != UPDATE_TYPE) return@filter false
            val reach = reach(listFor(title), p.path) ?: return@filter false
            out[p.path] = reach
            reach == DirectState.IN_USE
        }
        // Of two files with one name the core keeps the first it finds, whatever their versions.
        val named = reached.groupingBy { Triple(it.titleId!!.uppercase(), it.contentType, fileName(it.path).lowercase()) }.eachCount()
        // Only one title update is applied to a game, picked by version among those listed for it.
        val updates = reached.filter { it.contentType == UPDATE_TYPE }.groupBy { it.titleId!!.uppercase() }
            .mapValues { (title, found) -> (found.map { fileName(it.path) } + installedUpdates(title)).map { it.lowercase() }.toSet() }
        for (p in reached) {
            val title = p.titleId!!.uppercase()
            out[p.path] = when {
                p.contentType == UPDATE_TYPE && !updatesOn(title) -> DirectState.UPDATES_OFF
                p.installed -> DirectState.INSTALLED_WINS
                named.getValue(Triple(title, p.contentType, fileName(p.path).lowercase())) > 1 -> DirectState.SAME_NAME
                p.contentType == UPDATE_TYPE && updates.getValue(title).size > 1 -> DirectState.ONE_OF_UPDATES
                else -> DirectState.IN_USE
            }
        }
        return out
    }
}

/** A package in a "use directly" folder, as the screen says it. */
enum class DirectState { IN_USE, ONE_OF_UPDATES, INSTALLED_WINS, SAME_NAME, TOO_DEEP, BAD_NAME, UPDATES_OFF }
