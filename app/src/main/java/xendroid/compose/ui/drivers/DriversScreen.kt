package xendroid.compose.ui.drivers

import android.content.Context
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.width
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import xendroid.compose.R
import xendroid.compose.driver.CustomDrivers
import xendroid.compose.driver.DirectDriverApproval
import xendroid.compose.driver.DirectDriverProbe
import xendroid.compose.driver.DriverChecks
import xendroid.compose.driver.DriverInfo
import xendroid.compose.driver.DriverPackageIO
import xendroid.compose.driver.DriverProbeActivity
import xendroid.compose.driver.DriverRepository
import xendroid.compose.driver.DriverSources
import xendroid.compose.driver.DriverSuggestion
import xendroid.compose.driver.InstalledDriverPackage
import xendroid.compose.driver.InstalledDrivers
import xendroid.compose.driver.ProbeQueue
import xendroid.compose.settings.ConfigValueShape
import xendroid.compose.settings.SettingsSchema
import xendroid.compose.settings.SettingsViewModel
import xendroid.compose.settings.TurnipFlags
import xendroid.compose.settings.setRaw
import xendroid.compose.ui.design.BadgeTone
import xendroid.compose.ui.design.GameCover
import xendroid.compose.ui.design.LocalXdToast
import xendroid.compose.ui.design.NoteTone
import xendroid.compose.ui.design.XdToastState
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdArea
import xendroid.compose.ui.design.XdBadge
import xendroid.compose.ui.design.XdBar
import xendroid.compose.ui.design.XdButton
import xendroid.compose.ui.design.XdButtonKind
import xendroid.compose.ui.design.XdButtonSize
import xendroid.compose.ui.design.XdCard
import xendroid.compose.ui.design.XdEmpty
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdKv
import xendroid.compose.ui.design.XdListRow
import xendroid.compose.ui.design.XdNote
import xendroid.compose.ui.design.XdSection
import xendroid.compose.ui.design.XdSectionedScreen
import xendroid.compose.ui.design.XdSheet
import xendroid.compose.ui.design.XdSwitch
import xendroid.compose.ui.design.XdText
import xendroid.compose.ui.design.XdTextInput
import xendroid.compose.ui.library.formatSize
import xendroid.compose.ui.settings.driverName

private const val PREFS = "xendroid_driver_manager"
private const val KEY = "Vulkan|vulkan_lib_path"
private const val TURNIP = "Vulkan|turnip_debug"
private const val NO_ANSWER_MS = 10_000L
private const val WRITE_MS = 3_000L

/**
 * The driver manager's state: the choice of every game ([global] config), what the last run
 * loaded, the installed packages, what the sources offer, a download in flight. Same files and
 * preferences as the older manager (selection history per scope, installed downloads by URL).
 */
@Stable
class DriversState(private val context: Context, private val global: SettingsViewModel, private val scope: CoroutineScope,
                   private val toast: XdToastState) {
    private val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
    private val root = xendroid.compose.Application.get_custom_driver_dir()
    var installed by mutableStateOf<List<InstalledDriverPackage>?>(null)
        private set
    var available by mutableStateOf<List<DriverInfo>?>(null)
        private set
    var loading by mutableStateOf(false)
        private set
    var downloading by mutableStateOf<String?>(null)
        private set
    var progress by mutableIntStateOf(0)
        private set
    var sources by mutableStateOf(DriverSources.decode(prefs.getString("sources", null)))
        private set
    var lastRun by mutableStateOf<xendroid.compose.sessions.SessionRun?>(null)
        private set
    var previous by mutableStateOf(prefs.getString("previous_global_$KEY", null))
        private set
    var selectedAt by mutableStateOf(prefs.getLong("selected_at_global_$KEY", 0L).takeIf { it > 0 })
        private set
    val gpu: String? = xendroid.compose.core.EmulatorRuntime.gpuDeviceName
    /** Launches isolated `:driver_probe` verification before persisting a newly imported/downloaded custom driver. */
    internal var launchProbe: (DriverProbeActivity.ProbeRequest) -> Unit = { error("No screen to check the driver from") }
    private val queue = ProbeQueue(::startTurn, ::openCheck)
    private var noAnswer: Job? = null
    /** A driver is being checked: until it ends, nothing else is chosen, checked, downloaded or removed. */
    var probing by mutableStateOf(false)
        private set
    /** The drivers that are opened with `vulkan_mali_direct_icd` on, globally or by a game. */
    var openedDirect by mutableStateOf(emptySet<String>())
        private set
    /** The chosen drivers that still lack a check. */
    var pending by mutableStateOf(emptyList<DriverChecks.Pending>())
        private set
    /** Grows when a check ended or the installed files changed, to read them again. */
    var checks by mutableIntStateOf(0)
        private set

    fun refresh() {
        scope.launch {
            installed = withContext(Dispatchers.IO) { runCatching { InstalledDrivers.list(root) }.getOrDefault(emptyList()) }
            checks++
            lastRun = withContext(Dispatchers.IO) {
                runCatching { xendroid.compose.sessions.SessionRuns.store().runs().firstOrNull { it.driver != null } }.getOrNull()
            }
        }
    }

    private fun chosen() = global.values.value[KEY]?.raw.orEmpty()

    /** The system's driver is never checked. */
    fun useSystem() {
        if (!queue.busy) select("")
    }

    /** Every game's driver from the next launch on; the previous choice stays one tap away. */
    private fun select(path: String) {
        val current = chosen()
        if (path == current) return
        val now = System.currentTimeMillis()
        previous = current
        selectedAt = now
        prefs.edit().putString("previous_global_$KEY", current).putLong("selected_at_global_$KEY", now).apply()
        SettingsSchema.byKey[KEY]?.let { global.setRaw(it, path) }
        toast.show(context.getString(R.string.drv_next_launch, driverName(context, path)))
    }

    /** The option of every game. A game's own value never decides the check of the global choice. */
    private fun globalOption() = ConfigValueShape.parseBool(global.values.value[DirectDriverProbe.KEY]?.raw, false)

    /** Whether the check of the global choice is the direct one. The GPU is only read with the option on. */
    private suspend fun globalDirect() = globalOption() &&
        withContext(Dispatchers.IO) { DirectDriverProbe.applies(CustomDrivers.vendorFamily, true) }

    suspend fun refreshChecks(current: String, globalOn: Boolean, games: List<DriverChecks.Game>) {
        val anyOn = globalOn || games.any { it.option == true }
        val (opened, lacking) = withContext(Dispatchers.IO) {
            val mali = anyOn && DirectDriverProbe.applies(CustomDrivers.vendorFamily, true)
            DriverChecks.openedDirect(current, globalOn, games, mali) to
                DriverChecks.pending(current, globalOn, games, mali, ::facts)
        }
        pending = lacking
        openedDirect = opened
    }

    /** Reads files: not on the main thread. */
    private fun facts(path: String): DriverChecks.Facts {
        val library = java.io.File(path)
        return DriverChecks.Facts(
            exists = library.isFile,
            directPassed = hasPassed(path, direct = true),
            commonPassed = hasPassed(path, direct = false),
            directSeen = prefs.getBoolean(DirectDriverProbe.directKey(path), false) ||
                DirectDriverApproval.fileFor(library).isFile ||
                prefs.getString(DirectDriverProbe.loaderKey(path), null) != null,
        )
    }

    /** With [direct] this reads files: not on the main thread. */
    private fun hasPassed(path: String, direct: Boolean): Boolean = DirectDriverProbe.alreadyPassed(
        java.io.File(path), direct, prefs.getBoolean(DirectDriverProbe.passedKey(path), false),
        prefs.getString(DirectDriverProbe.loaderKey(path), null),
    )

    /** Probes [path] in `:driver_probe` before persisting selection; skips repeat probes once verified on this device. */
    fun use(path: String) {
        if (!queue.busy) queue.ask(ProbeQueue.Turn(path, ProbeQueue.Goal.CHOOSE))
    }

    /** For a choice that needed no check before (a listed download, the previous driver): it does with
     *  the option on, and for a driver that only the direct check has seen. */
    fun useAgain(path: String) {
        if (path.isBlank()) useSystem()
        else if (!queue.busy) queue.ask(ProbeQueue.Turn(path, ProbeQueue.Goal.CHOOSE_AGAIN))
    }

    /** Checks a chosen driver, whether or not it passed before. No choice changes. */
    fun verify(path: String, probe: DriverChecks.Probe) {
        if (!queue.busy) queue.ask(ProbeQueue.Turn(path, ProbeQueue.Goal.CHECK, probe))
    }

    private fun startTurn(turn: ProbeQueue.Turn) {
        val probe = turn.probe
        if (probe != null) queue.check(turn, probe)
        else inTurn(turn) {
            val lacking = lacking(turn)
            if (lacking == null) take(turn) else queue.check(turn, lacking)
        }
    }

    /** The check that a choice still needs; null for none. The option may have changed in Settings. */
    private suspend fun lacking(turn: ProbeQueue.Turn): DriverChecks.Probe? {
        check(global.readAgain()) { context.getString(R.string.drv_probe_no_settings) }
        val direct = globalDirect()
        return withContext(Dispatchers.IO) {
            when {
                turn.goal == ProbeQueue.Goal.CHOOSE_AGAIN && !direct -> DriverChecks.needed(false, facts(turn.path))
                hasPassed(turn.path, direct) -> null
                direct -> DriverChecks.Probe.DIRECT
                else -> DriverChecks.Probe.COMMON
            }
        }
    }

    /** Whatever breaks in [block] ends [turn], so that the next one starts. */
    private fun inTurn(turn: ProbeQueue.Turn, block: suspend () -> Unit) {
        scope.launch {
            try {
                block()
            } catch (e: Exception) {
                if (e is CancellationException) throw e
                fail(turn, e.message ?: e.javaClass.simpleName)
            }
        }
    }

    private fun openCheck(turn: ProbeQueue.Turn, probe: DriverChecks.Probe) {
        val direct = probe == DriverChecks.Probe.DIRECT
        probing = true
        // The check deletes the pass file before it runs; what the loader took before goes with it.
        if (direct) prefs.edit().remove(DirectDriverProbe.loaderKey(turn.path))
            .putBoolean(DirectDriverProbe.directKey(turn.path), true).apply()
        awaitAnswer()
        try {
            launchProbe(DriverProbeActivity.ProbeRequest(turn.path, direct))
        } catch (e: Exception) {
            fail(turn, e.message ?: e.javaClass.simpleName)
        }
    }

    fun screenInFront(value: Boolean) {
        queue.screenInFront(value)
        if (value) awaitAnswer() else noAnswer?.cancel()
    }

    /** An open check covers this screen: with the screen in front for this long, no answer will come. */
    private fun awaitAnswer() {
        noAnswer?.cancel()
        val turn = queue.open ?: return
        noAnswer = scope.launch {
            delay(NO_ANSWER_MS)
            if (queue.lost(turn)) fail(turn, context.getString(R.string.drv_probe_no_answer))
        }
    }

    fun onProbeFinished(reply: DriverProbeActivity.ProbeReply) {
        val asked = reply.request
        val turn = queue.answer(asked?.driverPath, asked?.let { if (it.direct) DriverChecks.Probe.DIRECT else DriverChecks.Probe.COMMON })
        // Not what this screen waits for: no choice changes, but the files may have.
        if (turn == null) { checks++; return }
        noAnswer?.cancel()
        when (val outcome = reply.outcome) {
            is DriverProbeActivity.ProbeOutcome.Failed -> fail(turn, outcome.reason)
            is DriverProbeActivity.ProbeOutcome.Passed -> when {
                asked == null -> fail(turn, context.getString(R.string.drv_probe_unknown_answer))
                !asked.direct -> {
                    prefs.edit().putBoolean(DirectDriverProbe.passedKey(turn.path), true).apply()
                    pass(turn, outcome)
                }
                else -> inTurn(turn) {
                    if (keepDirectPass(turn.path, outcome)) pass(turn, outcome)
                    else fail(turn, context.getString(R.string.drv_probe_driver_changed))
                }
            }
        }
    }

    /** False when the pass is gone already: the same package was installed again during the check. */
    private suspend fun keepDirectPass(path: String, outcome: DriverProbeActivity.ProbeOutcome.Passed): Boolean {
        if (!outcome.withoutLoader) {
            // The loader took the driver, which leaves no file.
            val line = withContext(Dispatchers.IO) { DirectDriverApproval.lineFor(java.io.File(path)) } ?: return false
            prefs.edit().putBoolean(DirectDriverProbe.passedKey(path), true)
                .putString(DirectDriverProbe.loaderKey(path), line).apply()
        }
        return withContext(Dispatchers.IO) { hasPassed(path, direct = true) }
    }

    private fun pass(turn: ProbeQueue.Turn, outcome: DriverProbeActivity.ProbeOutcome.Passed) {
        prefs.edit().putString("probed_gpu_${turn.path}", "${outcome.deviceName} (Vulkan ${outcome.apiVersion})").apply()
        checks++
        val passed = context.getString(R.string.drv_probe_passed, outcome.deviceName, outcome.apiVersion)
        if (turn.goal == ProbeQueue.Goal.CHECK) take(turn, passed)
        else inTurn(turn) {
            if (lacking(turn) == null) take(turn, passed)
            else fail(turn, context.getString(R.string.drv_probe_option_changed))
        }
    }

    /** The driver of [turn] is good: chooses it, when the turn was for that. */
    private fun take(turn: ProbeQueue.Turn, passed: String? = null) {
        val chooses = turn.goal != ProbeQueue.Goal.CHECK
        if (chooses) select(turn.path)
        (turn.message?.let { context.getString(it) } ?: passed)?.let { toast.show(it) }
        if (chooses && queue.someoneWaits) inTurn(turn) {
            // The choice is written off the main thread: the next one must not get there first.
            withTimeoutOrNull(WRITE_MS) { global.values.first { it[KEY]?.raw.orEmpty() == turn.path } }
            end(turn)
        } else end(turn)
    }

    private fun fail(turn: ProbeQueue.Turn, reason: String) {
        toast.show(context.getString(R.string.drv_probe_failed, reason))
        checks++
        end(turn)
    }

    private fun end(turn: ProbeQueue.Turn) {
        queue.end(turn)
        // With another turn already going, its buttons stay as they are.
        if (!queue.busy) probing = false
    }

    fun loadAvailable(force: Boolean = false) {
        if (loading || (available != null && !force)) return
        loading = true
        scope.launch {
            runCatching { DriverRepository.loadDrivers(sources) }
                .onSuccess { listing ->
                    available = listing.drivers
                    listing.failures.forEach { (source, reason) -> toast.show(context.getString(R.string.drv_source_failed, source, reason)) }
                }
                .onFailure { toast.show(context.getString(R.string.drv_load_failed, it.message)) }
            loading = false
        }
    }

    /** The installed copy of a listed download, when it is still there and matches its checksum. */
    fun installedPath(driver: DriverInfo): String? = prefs.getString("installed_${driver.url}", null)?.takeIf {
        java.io.File(it).isFile && (driver.sha256.isEmpty() || prefs.getString("digest_${driver.url}", "") == driver.sha256.lowercase())
    }

    fun download(driver: DriverInfo) {
        if (downloading != null || queue.busy) return
        installedPath(driver)?.let { useAgain(it); return }
        downloading = driver.url
        progress = 0
        scope.launch {
            runCatching { DriverRepository.downloadDriver(context, driver) { progress = it } }
                .onSuccess { file ->
                    runCatching { DriverPackageIO.install(file, driver.sha256.takeIf { it.isNotBlank() }) }
                        .onSuccess { result ->
                            prefs.edit().putString("installed_${driver.url}", result.library.absolutePath)
                                .putString("digest_${driver.url}", result.sha256).apply()
                            InstalledDrivers.forget()
                            useInstalled(result.library,
                                if (result.verifiedDownload) R.string.drv_installed_verified else R.string.drv_installed_unverified)
                        }
                        .onFailure { toast.show(context.getString(R.string.drv_install_failed, it.message)) }
                }
                .onFailure { toast.show(context.getString(R.string.drv_download_failed, it.message)) }
            downloading = null
            progress = 0
            refresh()
        }
    }

    /** What was just installed becomes the choice too, after the check that may be open. */
    private fun useInstalled(library: java.io.File, message: Int) =
        queue.ask(ProbeQueue.Turn(library.absolutePath, ProbeQueue.Goal.CHOOSE, message = message))

    fun import(uri: android.net.Uri) {
        if (downloading != null) return
        downloading = "import"
        scope.launch {
            try {
                val result = DriverPackageIO.import(context, uri)
                InstalledDrivers.forget()
                useInstalled(result.library, R.string.drv_imported)
            } catch (e: Exception) {
                if (e is kotlinx.coroutines.CancellationException) throw e
                toast.show(context.getString(R.string.drv_import_failed, e.message))
            } finally {
                downloading = null
                refresh()
            }
        }
    }

    /** Removes an installed package that nothing selects (the global choice is checked by the caller). */
    fun remove(pkg: InstalledDriverPackage) {
        if (queue.busy) return
        scope.launch {
            val ok = withContext(Dispatchers.IO) {
                runCatching {
                    xendroid.compose.archive.ContentLease.acquire(root).use { xendroid.compose.archive.ArchiveFiles.deleteTree(pkg.dir) }
                }.isSuccess
            }
            InstalledDrivers.forget()
            if (ok) {
                // At once: its warning would offer to check a file that is gone.
                val gone = pkg.library.absolutePath
                pending = pending.filter { it.driver != gone }
                openedDirect = openedDirect - gone
            }
            toast.show(context.getString(if (ok) R.string.xd_drv_removed else R.string.xd_drv_remove_failed, pkg.name))
            refresh()
        }
    }

    fun changeSources(next: List<String>) {
        sources = next
        prefs.edit().putString("sources", DriverSources.encode(next)).apply()
        available = null
    }
}

/**
 * Drivers (docs/ui-redesign/bc, batch 1): what every game uses and what the last session really
 * loaded, the installed packages, the downloads of the sources, the sources and the Turnip flags.
 */
@Composable
fun DriversScreen(
    global: SettingsViewModel,
    onBack: () -> Unit,
    onGameSettings: ((String) -> Unit)? = null,
    gameName: (String) -> String? = { null },
    gameArt: (String) -> Any? = { null },
    initialSection: String = "drv:now",
) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val toast = LocalXdToast.current
    val values by global.values.collectAsStateWithLifecycle()
    val gameValues by global.gameValues.collectAsStateWithLifecycle()
    // A game's settings opened from here may have changed its driver: read the games' values
    // again on return, so the badges and the removal warning name it.
    val owner = LocalLifecycleOwner.current
    val state = remember(global) { DriversState(context, global, scope, toast) }
    DisposableEffect(owner, state) {
        val observer = LifecycleEventObserver { _, e ->
            if (e == Lifecycle.Event.ON_RESUME) {
                // So may Settings have changed the option that decides the checks.
                scope.launch { global.readAgain() }
                global.reloadGameValues()
                state.screenInFront(true)
            } else if (e == Lifecycle.Event.ON_PAUSE) {
                // The Turnip flags: the next game reads them from the file.
                global.flush()
                state.screenInFront(false)
            }
        }
        owner.lifecycle.addObserver(observer)
        onDispose {
            owner.lifecycle.removeObserver(observer)
            global.flush()
            state.screenInFront(false)
        }
    }
    LaunchedEffect(state) { state.refresh() }
    val current = values[KEY]?.raw.orEmpty()
    var section by rememberSaveable { mutableStateOf(initialSection) }
    LaunchedEffect(section) { if (section == "drv:avail") state.loadAvailable() }
    val probeLauncher = rememberLauncherForActivityResult(remember { DriverProbeActivity.Contract() }) { state.onProbeFinished(it) }
    state.launchProbe = { request -> probeLauncher.launch(request) }
    val pickZip = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri -> if (uri != null) state.import(uri) }
    var removing by remember { mutableStateOf<InstalledDriverPackage?>(null) }
    val gamesWithDriver = gameValues.filterValues { KEY in it }
    val directOption = ConfigValueShape.parseBool(values[DirectDriverProbe.KEY]?.raw, false)
    val gameChoices = DriverChecks.games(gameValues, KEY, DirectDriverProbe.KEY)
    LaunchedEffect(state, current, directOption, gameChoices, state.checks) {
        state.refreshChecks(current, directOption, gameChoices)
    }

    val sections = listOf(
        XdSection("drv:now", stringResource(R.string.xd_drv_now), XdIcons.chip, group = stringResource(R.string.xd_drv_group_driver)) {
            NowBody(state, current, gamesWithDriver, onGameSettings, gameName, gameArt, onSection = { section = it })
        },
        XdSection("drv:inst", stringResource(R.string.xd_drv_installed), XdIcons.check, badge = state.installed?.let { (it.size + 1).toString() }) {
            InstalledBody(state, current, gamesWithDriver, gameName, onImport = { pickZip.launch(arrayOf("application/zip")) }, onRemove = { removing = it })
        },
        XdSection("drv:avail", stringResource(R.string.xd_drv_available), XdIcons.download,
            badge = state.available?.count { state.installedPath(it) == null }?.takeIf { it > 0 }?.toString()) {
            AvailableBody(state, current)
        },
        XdSection("drv:src", stringResource(R.string.xd_drv_sources), XdIcons.cloud, group = stringResource(R.string.xd_drv_group_advanced),
            badge = state.sources.size.toString()) { SourcesBody(state) },
        XdSection("drv:tu", stringResource(R.string.xd_drv_turnip), XdIcons.flask) { TurnipBody(global, values[TURNIP]?.raw ?: "sysmem") },
    )
    XdSectionedScreen(
        title = stringResource(R.string.xd_drv_title),
        sections = sections, selected = section, onSelect = { section = it },
        area = XdArea.DRIVERS,
        subtitle = state.gpu?.let { stringResource(R.string.xd_drv_subtitle, it) },
        onBack = onBack, headIcon = XdIcons.chip,
    )
    // A choice that could not be written must not be lost in silence.
    val configError by global.error.collectAsStateWithLifecycle()
    configError?.let {
        XdSheet(onDismiss = global::clearError, title = null, actions = {
            XdButton(stringResource(R.string.common_close), global::clearError, kind = XdButtonKind.GHOST)
            XdButton(stringResource(R.string.set_retry_save), { global.clearError(); global.flush() }, kind = XdButtonKind.PRIMARY)
        }) { XdNote(stringResource(R.string.set_config_failed), tone = NoteTone.ERROR) }
    }
    removing?.let { pkg ->
        val users = gamesWithDriver.filterValues { it[KEY] == pkg.library.absolutePath }.keys
        XdSheet(onDismiss = { removing = null }, title = stringResource(R.string.xd_drv_remove_title, pkg.name),
            actions = {
                XdButton(stringResource(R.string.common_cancel), { removing = null }, kind = XdButtonKind.GHOST)
                XdButton(stringResource(R.string.common_remove), { removing = null; state.remove(pkg) }, kind = XdButtonKind.DANGER,
                    enabled = !state.probing)
            }) {
            Text(stringResource(R.string.xd_drv_remove_text), style = XdText.bodySm, color = Xd.colors.fg2)
            if (users.isNotEmpty()) XdNote(pluralStringResource(R.plurals.xd_drv_remove_games, users.size, users.size,
                users.joinToString(", ") { gameName(it) ?: it }), tone = NoteTone.WARN)
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun NowBody(
    state: DriversState,
    current: String,
    games: Map<String, Map<String, String>>,
    onGameSettings: ((String) -> Unit)?,
    gameName: (String) -> String?,
    gameArt: (String) -> Any?,
    onSection: (String) -> Unit,
) {
    val context = LocalContext.current
    val c = Xd.colors
    val pkg = state.installed?.firstOrNull { it.library.absolutePath == current }
    val last = state.lastRun
    Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
        if (!xendroid.compose.driver.CustomDrivers.supported) XdNote(stringResource(R.string.xd_drv_unsupported), tone = NoteTone.WARN)
        DirectCheckNotes(state, current, gameName)
        XdCard(title = stringResource(R.string.xd_drv_chosen_all), icon = XdIcons.chip) {
            FlowRow(horizontalArrangement = Arrangement.spacedBy(12.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(driverName(context, current), style = XdText.h2, color = c.fg, modifier = Modifier.align(Alignment.CenterVertically))
                when {
                    current.isBlank() -> XdBadge(stringResource(R.string.xd_drv_badge_system), Modifier.align(Alignment.CenterVertically))
                    pkg?.verifiedLayout == true -> XdBadge(stringResource(R.string.xd_drv_badge_checked), Modifier.align(Alignment.CenterVertically),
                        tone = BadgeTone.OK, icon = XdIcons.check)
                    pkg != null -> XdBadge(stringResource(R.string.xd_drv_older_import), Modifier.align(Alignment.CenterVertically), tone = BadgeTone.WARN)
                    state.installed != null -> XdBadge(stringResource(R.string.xd_drv_badge_missing), Modifier.align(Alignment.CenterVertically), tone = BadgeTone.ERROR)
                }
            }
            XdKv(listOfNotNull(
                state.selectedAt?.let { stringResource(R.string.xd_drv_chosen_at) to java.text.DateFormat.getDateTimeInstance(java.text.DateFormat.MEDIUM,
                    java.text.DateFormat.SHORT).format(java.util.Date(it)) },
                stringResource(R.string.xd_set_driver_last) to (last?.driver?.label ?: "—"),
            ))
            val loaded = last?.driver
            when (xendroid.compose.driver.DriverIdentity.effective(current, loaded, last?.startedAt, state.selectedAt)) {
                xendroid.compose.driver.DriverIdentity.Companion.Effective.NOT_RUN_YET ->
                    XdNote(stringResource(R.string.xd_drv_eff_not_yet, loaded?.label.orEmpty()), tone = NoteTone.INFO)
                xendroid.compose.driver.DriverIdentity.Companion.Effective.CUSTOM_DID_NOT_LOAD ->
                    XdNote(stringResource(R.string.xd_drv_eff_not_loaded), tone = NoteTone.WARN)
                xendroid.compose.driver.DriverIdentity.Companion.Effective.OTHER_LIBRARY ->
                    XdNote(stringResource(R.string.xd_drv_eff_other, current.substringAfterLast('/')), tone = NoteTone.WARN)
                xendroid.compose.driver.DriverIdentity.Companion.Effective.CUSTOM_THEN -> XdNote(stringResource(R.string.xd_drv_eff_custom_then), tone = NoteTone.INFO)
                xendroid.compose.driver.DriverIdentity.Companion.Effective.RAN -> XdNote(stringResource(R.string.xd_drv_eff_ran), tone = NoteTone.OK)
                null -> {}
            }
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                state.previous?.takeIf { it != current }?.let { previous ->
                    val there = previous.isEmpty() || java.io.File(previous).isFile
                    XdButton(if (there) stringResource(R.string.xd_drv_back_to, driverName(context, previous)) else stringResource(R.string.drv_previous_gone),
                        { state.useAgain(previous) }, Modifier.keepFocus(state.probing), size = XdButtonSize.SM, icon = XdIcons.reset,
                        enabled = there && !state.probing)
                }
                if (current.isNotBlank()) XdButton(stringResource(R.string.xd_drv_use_system), { state.useSystem() }, Modifier.keepFocus(state.probing),
                    size = XdButtonSize.SM, kind = XdButtonKind.GHOST, enabled = !state.probing)
            }
        }
        val suggested = state.available?.let { DriverSuggestion.suggest(it, state.gpu) }
        val model = DriverSuggestion.gpuBadgeLabel(state.gpu)
        if (suggested != null && model != null) XdCard(title = stringResource(R.string.drv_suggested_gpu, model), icon = XdIcons.spark) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                Text(suggested.name, style = XdText.label, color = c.fg)
                if (suggested.sha256.isNotBlank()) XdBadge(stringResource(R.string.xd_drv_badge_sha), tone = BadgeTone.OK)
            }
            Text(stringResource(R.string.drv_suggested_note), style = XdText.note, color = c.fg3)
            XdButton(stringResource(R.string.drv_download_install), { state.download(suggested) }, Modifier.keepFocus(state.probing),
                size = XdButtonSize.SM, icon = XdIcons.download, enabled = state.downloading == null && !state.probing)
        } else if (state.available == null) XdCard(title = stringResource(R.string.xd_drv_suggestion), icon = XdIcons.spark) {
            Text(stringResource(R.string.xd_drv_suggestion_note), style = XdText.note, color = c.fg3)
            XdButton(stringResource(R.string.xd_drv_look), { onSection("drv:avail") }, size = XdButtonSize.SM, kind = XdButtonKind.GHOST)
        }
        XdCard(title = stringResource(R.string.xd_drv_games), icon = XdIcons.gamepad, trailing = games.size.toString()) {
            if (games.isEmpty()) Text(stringResource(R.string.xd_drv_games_none), style = XdText.note, color = c.fg3)
            games.entries.forEachIndexed { i, (title, own) ->
                XdListRow(gameName(title) ?: title, divider = i < games.size - 1, subtitle = driverName(context, own.getValue(KEY)),
                    lead = { Box(Modifier.width(30.dp)) { GameCover(gameArt(title) ?: xendroid.compose.core.R.drawable.app_icon, gameName(title) ?: title, true, radius = 4.dp) } }) {
                    if (onGameSettings != null && gameName(title) != null) XdButton(stringResource(R.string.xd_set_overriding_open), { onGameSettings(title) },
                        size = XdButtonSize.SM, kind = XdButtonKind.GHOST)
                }
            }
        }
    }
}

@Composable
private fun InstalledBody(state: DriversState, current: String, games: Map<String, Map<String, String>>,
                          gameName: (String) -> String?, onImport: () -> Unit, onRemove: (InstalledDriverPackage) -> Unit) {
    val c = Xd.colors
    val context = LocalContext.current
    BoxWithConstraints {
        val narrow = maxWidth < NARROW
        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
            DirectCheckNotes(state, current, gameName)
            XdButton(stringResource(R.string.drv_import_zip), onImport, Modifier.keepFocus(state.probing), size = XdButtonSize.SM,
                icon = XdIcons.upload, enabled = state.downloading == null && !state.probing)
            if (state.downloading == "import") XdBar(0.3f)
            XdCard {
                XdListRow(stringResource(R.string.drv_system), icon = XdIcons.cpu, subtitle = stringResource(R.string.xd_drv_system_always),
                    badges = { if (current.isBlank()) XdBadge(stringResource(R.string.xd_drv_in_use), tone = BadgeTone.ACCENT) }) {
                    if (current.isNotBlank()) XdButton(stringResource(R.string.drv_use), { state.useSystem() }, Modifier.keepFocus(state.probing),
                        size = XdButtonSize.SM, enabled = !state.probing)
                }
                val list = state.installed
                if (list == null) XdEmpty(stringResource(R.string.xd_game_loading))
                list?.forEachIndexed { i, d ->
                    val path = d.library.absolutePath
                    val inUse = path == current
                    val usedByGames = games.values.any { it[KEY] == path }
                    XdListRow(listOfNotNull(d.name, d.version).joinToString(" "), icon = XdIcons.chip, divider = i < list.lastIndex, actionsBelow = narrow,
                        subtitle = listOf(formatSize(d.bytes), java.text.DateFormat.getDateInstance(java.text.DateFormat.MEDIUM).format(java.util.Date(d.installedAt)))
                            .joinToString(" · "),
                        // Tapping the driver already in use checks it again (nothing while a check is open).
                        onClick = if (inUse && path in state.openedDirect) ({ state.verify(path, DriverChecks.Probe.DIRECT) }) else null,
                        badges = {
                            if (inUse) XdBadge(stringResource(R.string.xd_drv_in_use), tone = BadgeTone.ACCENT)
                            if (d.verifiedLayout) XdBadge(stringResource(R.string.xd_drv_badge_checked), tone = BadgeTone.OK)
                            else XdBadge(stringResource(R.string.xd_drv_older_import), tone = BadgeTone.WARN)
                            if (usedByGames) XdBadge(stringResource(R.string.xd_drv_badge_games))
                        }) {
                        if (!inUse) {
                            XdButton(stringResource(R.string.drv_use), { state.use(path) }, Modifier.keepFocus(state.probing), size = XdButtonSize.SM,
                                enabled = !state.probing)
                            XdButton(stringResource(R.string.common_remove), { onRemove(d) }, Modifier.keepFocus(state.probing), size = XdButtonSize.SM,
                                kind = XdButtonKind.GHOST, enabled = !state.probing)
                        }
                    }
                }
            }
            Text(stringResource(R.string.xd_drv_installed_note), style = XdText.note, color = c.fg3)
            if (state.installed?.isEmpty() == true) Text(driverName(context, current), style = XdText.tiny, color = c.fg3)
        }
    }
}

/** The chosen drivers without the check that games depend on, one warning and button for each. */
@Composable
private fun DirectCheckNotes(state: DriversState, current: String, gameName: (String) -> String?) {
    val context = LocalContext.current
    // A global entry can still be the one of the choice before this one.
    state.pending.filter { !it.global || it.driver == current }.forEach { check ->
        key(check.driver) {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                XdNote(missingCheck(check, driverName(context, check.driver), gameName), tone = NoteTone.WARN)
                XdButton(stringResource(if (state.probing) R.string.xd_drv_checking else R.string.xd_drv_direct_check),
                    { state.verify(check.driver, check.probe) }, Modifier.keepFocus(state.probing).heightIn(min = 48.dp),
                    icon = XdIcons.check, enabled = !state.probing)
            }
        }
    }
}

/** What may happen without the check: the system's driver instead, or, without the direct route, no game at all. */
@Composable
private fun missingCheck(check: DriverChecks.Pending, driver: String, gameName: (String) -> String?): String {
    val direct = check.probe == DriverChecks.Probe.DIRECT
    return when {
        check.global -> stringResource(if (direct) R.string.xd_drv_direct_unchecked else R.string.xd_drv_common_unchecked)
        check.games.size == 1 -> stringResource(if (direct) R.string.xd_drv_direct_unchecked_game else R.string.xd_drv_common_unchecked_game,
            driver, gameName(check.games[0]) ?: check.games[0])
        else -> pluralStringResource(if (direct) R.plurals.xd_drv_direct_unchecked_games else R.plurals.xd_drv_common_unchecked_games,
            check.games.size, driver, check.games.size)
    }
}

/** A button loses the controller's focus when it is disabled; this gives it back once it is enabled again. */
@Composable
private fun Modifier.keepFocus(disabled: Boolean): Modifier {
    val requester = remember { FocusRequester() }
    val off by rememberUpdatedState(disabled)
    var had by remember { mutableStateOf(false) }
    LaunchedEffect(disabled) { if (!disabled && had) runCatching { requester.requestFocus() } }
    return onFocusChanged { if (it.hasFocus || !off) had = it.hasFocus }.focusRequester(requester)
}

@Composable
private fun AvailableBody(state: DriversState, current: String) {
    val c = Xd.colors
    // A phone in portrait: the download button goes under the name instead of squeezing it.
    BoxWithConstraints {
        val narrow = maxWidth < NARROW
        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                XdButton(stringResource(R.string.xd_drv_refresh), { state.loadAvailable(force = true) }, size = XdButtonSize.SM, kind = XdButtonKind.GHOST,
                    icon = XdIcons.refresh, enabled = !state.loading)
                Text(pluralStringResource(R.plurals.xd_drv_from_sources, state.sources.size, state.sources.size, state.sources.joinToString(", ")),
                    style = XdText.note, color = c.fg3, modifier = Modifier.weight(1f))
            }
            val list = state.available
            val suggested = list?.let { DriverSuggestion.suggest(it, state.gpu) }
            when {
                state.loading -> XdBar(0.3f)
                list == null -> {}
                list.isEmpty() -> XdEmpty(stringResource(if (state.sources.isEmpty()) R.string.drv_sources_none else R.string.drv_none))
                else -> XdCard {
                    val ordered = listOfNotNull(suggested) + list.filter { it != suggested }
                    ordered.forEachIndexed { i, d ->
                        val installed = state.installedPath(d)
                        XdListRow(d.name, icon = XdIcons.download, divider = i < ordered.lastIndex, actionsBelow = narrow,
                            subtitle = listOfNotNull(d.version, d.source.takeIf { it.isNotEmpty() && state.sources.size > 1 }?.let { stringResource(R.string.drv_from, it) },
                                d.publishedAt.take(10).ifEmpty { null }).joinToString(" · "),
                            badges = {
                                if (d == suggested) DriverSuggestion.gpuBadgeLabel(state.gpu)?.let { XdBadge(stringResource(R.string.drv_suggested_gpu, it), tone = BadgeTone.ACCENT) }
                                if (d.sha256.isNotBlank()) XdBadge(stringResource(R.string.xd_drv_badge_sha), tone = BadgeTone.OK)
                                else XdBadge(stringResource(R.string.drv_no_checksum), tone = BadgeTone.WARN)
                            }) {
                            if (state.downloading == d.url) {
                                Column(Modifier.width(120.dp)) {
                                    XdBar(state.progress / 100f)
                                    Text("${state.progress}%", style = XdText.tiny, color = c.fg3)
                                }
                            } else XdButton(stringResource(if (installed != null) R.string.drv_use else R.string.drv_download_install), { state.download(d) },
                                Modifier.keepFocus(state.probing), size = XdButtonSize.SM,
                                enabled = state.downloading == null && !state.probing && installed != current)
                        }
                    }
                }
            }
            Text(stringResource(R.string.xd_drv_available_note), style = XdText.note, color = c.fg3)
        }
    }
}

/** Below this width a row's buttons go under its text. */
private val NARROW = 520.dp

@Composable
private fun SourcesBody(state: DriversState) {
    val c = Xd.colors
    var input by remember { mutableStateOf("") }
    var problem by remember { mutableStateOf<String?>(null) }
    val invalid = stringResource(R.string.drv_source_invalid)
    val duplicate = stringResource(R.string.drv_source_duplicate)
    val full = stringResource(R.string.drv_source_full, DriverSources.MAX)
    Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
        XdCard {
            if (state.sources.isEmpty()) Text(stringResource(R.string.drv_sources_none), style = XdText.note, color = c.fg3)
            state.sources.forEachIndexed { i, s ->
                XdListRow(s, icon = XdIcons.cloud, divider = i < state.sources.lastIndex,
                    subtitle = stringResource(if (s.equals(DriverSources.DEFAULT, ignoreCase = true)) R.string.xd_drv_source_usual else R.string.xd_drv_source_yours)) {
                    XdButton(stringResource(R.string.common_remove), { state.changeSources(DriverSources.remove(state.sources, s)) }, size = XdButtonSize.SM,
                        kind = XdButtonKind.GHOST)
                }
            }
        }
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            XdTextInput(input, { input = it; problem = null }, placeholder = stringResource(R.string.drv_source_hint), width = 300.dp,
                modifier = Modifier.weight(1f, fill = false))
            XdButton(stringResource(R.string.drv_source_add), {
                val (next, result) = DriverSources.add(state.sources, input)
                problem = when (result) {
                    DriverSources.Added.ADDED -> { state.changeSources(next); input = ""; null }
                    DriverSources.Added.INVALID -> invalid
                    DriverSources.Added.ALREADY_THERE -> duplicate
                    DriverSources.Added.FULL -> full
                }
            }, size = XdButtonSize.SM, icon = XdIcons.plus)
        }
        problem?.let { XdNote(it, tone = NoteTone.ERROR) }
        if (state.sources.none { it.equals(DriverSources.DEFAULT, ignoreCase = true) }) {
            XdButton(stringResource(R.string.drv_source_default), { state.changeSources(DriverSources.add(state.sources, DriverSources.DEFAULT).first) },
                size = XdButtonSize.SM, kind = XdButtonKind.GHOST)
        }
        Text(stringResource(R.string.drv_sources_note), style = XdText.note, color = c.fg3)
    }
}

@Composable
private fun TurnipBody(global: SettingsViewModel, raw: String) {
    val c = Xd.colors
    val s = SettingsSchema.byKey[TURNIP] ?: return
    val on = TurnipFlags.parse(raw)
    Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
        Text(stringResource(R.string.xd_drv_turnip_note), style = XdText.note, color = c.fg3)
        XdCard {
            TurnipFlags.KNOWN.forEachIndexed { i, flag ->
                XdListRow(flag.name, subtitle = turnipHelp(flag.name) ?: flag.help, divider = i < TurnipFlags.KNOWN.lastIndex,
                    lead = { Text("TU", style = XdText.monoSm, color = c.fg3) }) {
                    XdSwitch(flag.name in on, { global.setRaw(s, TurnipFlags.toggle(raw, flag.name)) }, contentDescription = flag.name)
                }
            }
        }
        TurnipFlags.unknown(raw).takeIf { it.isNotEmpty() }?.let { XdNote(stringResource(R.string.xd_drv_turnip_kept, it.joinToString(","))) }
        Text(stringResource(R.string.xd_drv_turnip_result, on.joinToString(",").ifEmpty { stringResource(R.string.xd_drv_turnip_none) }),
            style = XdText.mono, color = c.fg2)
    }
}

/** The flags' help in the shown language (the English one stays in [TurnipFlags]). */
@Composable
private fun turnipHelp(flag: String): String? = when (flag) {
    "sysmem" -> stringResource(R.string.xd_tu_sysmem)
    "gmem" -> stringResource(R.string.xd_tu_gmem)
    "nolrz" -> stringResource(R.string.xd_tu_nolrz)
    "nolrzfc" -> stringResource(R.string.xd_tu_nolrzfc)
    "noubwc" -> stringResource(R.string.xd_tu_noubwc)
    "nomultipos" -> stringResource(R.string.xd_tu_nomultipos)
    "noconcurrentresolves" -> stringResource(R.string.xd_tu_noconcurrentresolves)
    "noconcurrentunresolves" -> stringResource(R.string.xd_tu_noconcurrentunresolves)
    "forcebin" -> stringResource(R.string.xd_tu_forcebin)
    "flushall" -> stringResource(R.string.xd_tu_flushall)
    "syncdraw" -> stringResource(R.string.xd_tu_syncdraw)
    else -> null
}
