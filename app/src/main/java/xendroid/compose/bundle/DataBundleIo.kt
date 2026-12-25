package xendroid.compose.bundle

import android.content.Context
import android.net.Uri
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.Json
import xendroid.compose.Application
import xendroid.compose.BuildConfig
import xendroid.compose.compatibility.CompatibilityStore
import xendroid.compose.core.EmulatorRuntime
import xendroid.compose.data.PreferencesStore
import xendroid.compose.gamepad.GamepadConfigDto
import xendroid.compose.gamepad.GamepadConfigSerializer
import xendroid.compose.gamepad.GamepadLayoutStore
import xendroid.compose.settings.ConfigFileTransaction
import xendroid.compose.settings.ConfigHandle
import xendroid.compose.settings.ConfigStore

/** Android side of [DataBundles]: where each part lives, export/import through SAF, backups. */
object DataBundleIo {
    private val json = Json { ignoreUnknownKeys = true; encodeDefaults = true }
    private val gameConfigName = Regex("([0-9A-Fa-f]{8})\\.config\\.toml")
    private const val KEEP_BACKUPS = 5

    /** [text] with the [DEVICE_PATHS] taken from [local] (removed when [local] has none); as it is when neither has any. */
    internal fun withPathsOf(text: String, local: String?): String {
        val values = local?.let { source ->
            val handle = ConfigHandle.openString(source)
            try { DEVICE_PATHS.associateWith { (section, name) -> handle.getString(section, name) } } finally { handle.closeDiscard() }
        }.orEmpty()
        val handle = ConfigHandle.openString(text)
        try {
            if (values.values.all { it == null } && DEVICE_PATHS.all { (section, name) -> handle.getString(section, name) == null }) {
                handle.closeDiscard()
                return text
            }
            DEVICE_PATHS.forEach { key ->
                val value = values[key]
                if (value != null) handle.putString(key.first, key.second, value) else handle.remove(key.first, key.second)
            }
        } catch (e: Exception) {
            handle.closeDiscard()
            throw e
        }
        return handle.closeString()
    }

    private fun compatibility() = CompatibilityStore(File(Application.get_internal_data_dir(), "compatibility"))
    private fun backupDir(context: Context) = File(context.filesDir, "data-bundles")

    /** The current settings, layout and library metadata, as a bundle. */
    suspend fun snapshot(context: Context): DataBundle = withContext(Dispatchers.IO) {
        val config = ConfigStore(context)
        val global = config.globalConfigFile()
        val games = File(global.parentFile, "config").listFiles().orEmpty()
            .mapNotNull { f -> gameConfigName.matchEntire(f.name)?.let { it.groupValues[1].uppercase() to f } }
            .filter { (id, f) -> id != "00000000" && f.isFile && f.length() <= 1024 * 1024 }
            .associate { (id, f) -> id to f.readText() }
        val prefs = PreferencesStore(context)
        val layout = GamepadLayoutStore(context).config.first()
        DataBundle(
            globalConfig = global.takeIf { it.isFile && it.length() <= 1024 * 1024 }?.readText(),
            gameConfigs = games,
            gamepadLayout = json.encodeToString(GamepadConfigDto.serializer(), layout),
            favorites = prefs.favoriteIds.first(),
            librarySort = prefs.librarySort.first(),
            compatibility = compatibility().all(),
            collections = prefs.collections.first(),
        )
    }

    /** Writes the current state to [uri], without device paths; returns how many parts went in. */
    suspend fun export(context: Context, uri: Uri): Int = withContext(Dispatchers.IO) {
        EmulatorRuntime.ensureLoaded()
        val current = snapshot(context)
        val bundle = current.copy(
            globalConfig = current.globalConfig?.let { withPathsOf(it, null) },
            gameConfigs = current.gameConfigs.mapValues { (_, text) -> withPathsOf(text, null) },
        )
        write(context, uri, bundle)
        parts(bundle)
    }

    /** "wt": a plain "w" may leave the end of a longer older file behind the new one. */
    internal fun write(context: Context, uri: Uri, bundle: DataBundle) {
        context.contentResolver.openOutputStream(uri, "wt")?.use {
            DataBundles.write(it, bundle, BuildConfig.VERSION_NAME, System.currentTimeMillis())
        } ?: throw BundleException(BundleException.Why.CANNOT_WRITE)
    }

    /** Reads and validates [uri] and compares it with the current state; nothing is written. */
    suspend fun preview(context: Context, uri: Uri): Pair<DataBundle, ImportPlan> = withContext(Dispatchers.IO) {
        val incoming = context.contentResolver.openInputStream(uri)?.use(DataBundles::read)
            ?: throw BundleException(BundleException.Why.CANNOT_READ)
        validate(incoming)
        incoming to DataBundles.plan(snapshot(context), incoming)
    }

    /**
     * Applies [incoming] (already previewed). Every part is validated before anything is
     * written, and the current state is saved first as a backup bundle the user can
     * import to go back. Returns the backup's name.
     */
    suspend fun import(context: Context, incoming: DataBundle): String = withContext(Dispatchers.IO) {
        validate(incoming)
        val current = snapshot(context)
        val backup = writeBackup(context, current)
        val config = ConfigStore(context)
        // Under each file's lock: this device's paths are re-read from the file being replaced.
        incoming.globalConfig?.let { text ->
            ConfigFileTransaction.update(config.globalConfigFile()) { original -> withPathsOf(text, original) }
        }
        incoming.gameConfigs.forEach { (id, text) ->
            ConfigFileTransaction.update(config.perGameConfigFile(id)) { original -> withPathsOf(text, original) }
        }
        incoming.gamepadLayout?.let {
            GamepadLayoutStore(context).save(json.decodeFromString(GamepadConfigDto.serializer(), it))
        }
        val prefs = PreferencesStore(context)
        prefs.addFavorites(incoming.favorites)
        prefs.mergeCollections(incoming.collections)
        incoming.librarySort?.let { prefs.setLibrarySort(it) }
        val store = compatibility()
        val merged = DataBundles.merged(current, incoming)
        incoming.compatibility.keys.forEach { id -> merged.compatibility[id]?.let { store.replace(id, it) } }
        backup.name
    }

    /** TOML through the emulator's own parser and the layout through its schema, before any write. */
    private fun validate(bundle: DataBundle) {
        EmulatorRuntime.ensureLoaded()
        // null: the emulator settings; else the Title ID whose settings they are.
        val tomls = listOfNotNull(bundle.globalConfig?.let { null to it }) +
            bundle.gameConfigs.map { (id, text) -> id to text }
        tomls.forEach { (id, text) ->
            val handle = try {
                ConfigHandle.openString(text)
            } catch (e: Exception) {
                throw if (id == null) BundleException(BundleException.Why.BAD_GLOBAL_TOML)
                    else BundleException(BundleException.Why.BAD_GAME_TOML, id)
            }
            handle.closeDiscard()
        }
        bundle.gamepadLayout?.let {
            // Encoded as the store will write it: one it could not read back is refused before any write.
            runCatching { GamepadConfigSerializer.encode(json.decodeFromString(GamepadConfigDto.serializer(), it)) }
                .getOrElse { throw BundleException(BundleException.Why.BAD_LAYOUT) }
        }
    }

    private fun writeBackup(context: Context, current: DataBundle): File {
        val dir = backupDir(context).apply { mkdirs() }
        val stamp = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
        val file = File(dir, "backup-$stamp.zip")
        val temporary = File(dir, ".${file.name}.tmp")
        try {
            temporary.outputStream().use { DataBundles.write(it, current, BuildConfig.VERSION_NAME, System.currentTimeMillis()) }
            check(temporary.renameTo(file)) { "Could not keep a backup of the current settings" }
        } finally {
            temporary.delete()
        }
        dir.listFiles { f -> f.name.startsWith("backup-") && f.name.endsWith(".zip") }.orEmpty()
            .sortedByDescending { it.name }.drop(KEEP_BACKUPS).forEach { it.delete() }
        return file
    }

    private fun parts(bundle: DataBundle): Int =
        (if (bundle.globalConfig != null) 1 else 0) + bundle.gameConfigs.size + (if (bundle.gamepadLayout != null) 1 else 0) +
            (if (bundle.favorites.isNotEmpty() || bundle.librarySort != null || bundle.collections.isNotEmpty()) 1 else 0) +
            bundle.compatibility.size
}
