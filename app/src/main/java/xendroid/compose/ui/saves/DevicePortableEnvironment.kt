package xendroid.compose.ui.saves

import kotlinx.coroutines.runBlocking
import kotlinx.serialization.json.Json
import xendroid.compose.Application
import xendroid.compose.bundle.DataBundleIo
import xendroid.compose.core.EmulatorRuntime
import xendroid.compose.core.StorageAccess
import xendroid.compose.driver.InstalledDrivers
import xendroid.compose.gamepad.GamepadLayoutStore
import xendroid.compose.gamepad.TitleLayoutDto
import xendroid.compose.patches.AssetPatchAssets
import xendroid.compose.patches.PatchPaths
import xendroid.compose.saves.GamePortableBackup
import xendroid.compose.saves.PortableEnvironment
import xendroid.compose.saves.PortableTouchStore
import xendroid.compose.settings.ConfigHandle
import xendroid.compose.settings.ConfigStore

/** Where the whole-game backup reads and writes on this device. Call off the main thread. */
object DevicePortableEnvironment {
    fun create(): PortableEnvironment {
        val context = Application.ctx
        return PortableEnvironment(
            configDir = ConfigStore(context).perGameConfigDir(),
            patchesDir = PatchPaths.patchesDir(),
            bundledPatches = { AssetPatchAssets(context).list() },
            checkConfig = { text ->
                EmulatorRuntime.ensureLoaded()
                ConfigHandle.openString(text).closeDiscard()
            },
            touch = DeviceTouchStore(GamepadLayoutStore(context)),
            adaptConfig = ::adapted,
        )
    }

    /** The settings of a backup with this phone's own paths: a driver file or folder of another one is not used.
     *  The driver the backup names stays when it is one installed here, as after a reset on the same phone. */
    private fun adapted(incoming: String, here: String?): String {
        EmulatorRuntime.ensureLoaded()
        val driver = ConfigHandle.openString(incoming).let { h -> try { h.getString("Vulkan", "vulkan_lib_path") } finally { h.closeDiscard() } }
        val text = DataBundleIo.withPathsOf(incoming, here)
        val installed = !driver.isNullOrBlank() &&
            InstalledDrivers.list(Application.get_custom_driver_dir()).any { it.library.path == driver || it.library.canonicalPath == driver }
        if (!installed) return text
        val handle = ConfigHandle.openString(text)
        try { handle.putString("Vulkan", "vulkan_lib_path", driver!!) } catch (e: Exception) { handle.closeDiscard(); throw e }
        return handle.closeString()
    }

    fun backup(): GamePortableBackup = GamePortableBackup(StorageAccess.saveStore(), ::create)
}

/** One game's entry of the shared layout store; written through it so both processes see it. */
internal class DeviceTouchStore(private val store: GamepadLayoutStore) : PortableTouchStore {
    private val json = Json { ignoreUnknownKeys = true; encodeDefaults = true }

    override fun read(titleId: String): String? = runBlocking {
        var layout: TitleLayoutDto? = null
        // Through update, not the flow: the flow shows an unreadable file as an empty one.
        store.update { layout = it.titles[titleId]; it }
        layout?.let { json.encodeToString(TitleLayoutDto.serializer(), it) }
    }

    override fun write(titleId: String, layout: String?) {
        val own = layout?.let { json.decodeFromString(TitleLayoutDto.serializer(), it) }
        runBlocking {
            store.update { it.copy(titles = if (own == null) it.titles - titleId else it.titles + (titleId to own)) }
        }
    }

    override fun check(layout: String) {
        json.decodeFromString(TitleLayoutDto.serializer(), layout)
    }
}
