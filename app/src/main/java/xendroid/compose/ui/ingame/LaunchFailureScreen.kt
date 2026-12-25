package xendroid.compose.ui.ingame

import android.text.format.Formatter
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.focusable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import java.io.File
import xendroid.compose.R
import xendroid.compose.ui.design.CBackground
import xendroid.compose.ui.design.CHints
import xendroid.compose.ui.design.LocalSwapConfirm
import xendroid.compose.ui.design.WithCoverColors
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdButton
import xendroid.compose.ui.design.XdButtonKind
import xendroid.compose.ui.design.XdHint
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdPanel
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.design.XdText
import xendroid.compose.ui.design.rememberCoverColors
import xendroid.compose.ui.design.xdRound
import xendroid.compose.ui.x360.GuideHint
import xendroid.compose.ui.x360.X360Metrics
import xendroid.compose.ui.x360.x360Tap

/** Why the game did not start (batch 2), in the shown language, with the log lines around it. */
data class LaunchFailure(val message: String, val kind: Kind, val log: List<String> = emptyList(),
                         /** The run that failed was in the Vulkan 1.1 compatibility mode. */
                         val compatibilityMode: Boolean = false) {
    enum class Kind {
        /** The core did not start. */
        CORE,
        /** The core did not start with a custom driver selected: the system one may work. */
        DRIVER,
        /** Another save, profile or content operation holds the game's data. */
        BUSY,
        /** An interrupted save restore must be recovered first. */
        RECOVERY,
        OTHER,
    }
}

/**
 * When the game does not start: the reason in a sentence, the last lines of the log, and the
 * right next step for that reason (the system driver once, the saves, try again in a new
 * process), with sharing the logs and going back. Replaces the old dialog.
 *
 * With [traps] (BootTrapAnalyzer) the known causes come first, two at most, each with its fix;
 * the system driver and the shader cache fixes are then the ones of their traps. A fix with no
 * action in [trapActions] is not offered. [developer] opens the log lines.
 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun LaunchFailureScreen(
    failure: LaunchFailure,
    art: File?,
    onBack: () -> Unit,
    onRetry: () -> Unit,
    onShareLogs: () -> Unit,
    modifier: Modifier = Modifier,
    onRetrySystemDriver: (() -> Unit)? = null,
    shaderCacheBytes: Long = 0L,
    onClearShaderCacheAndRetry: (() -> Unit)? = null,
    traps: List<BootTrap> = emptyList(),
    trapActions: Map<BootTrapId, () -> Unit> = emptyMap(),
    /** False: the stock-driver fix has no Turnip to switch to and opens the Drivers area. */
    turnipInstalled: Boolean = true,
    developer: Boolean = false,
) {
    BackHandler(onBack = onBack)
    val actions = buildMap {
        onRetrySystemDriver?.let { put(BootTrapId.CUSTOM_DRIVER, it) }
        onClearShaderCacheAndRetry?.takeIf { shaderCacheBytes > 0L }?.let { put(BootTrapId.SHADER_CACHE, it) }
        putAll(trapActions)
    }
    val offered = offeredTraps(failure.kind, traps, actions.keys)
    // The focus: the first fix whose cause the log names; else Try again (or the system driver below).
    val direct = offered.firstOrNull()?.takeIf { it.direct }?.id
    var logOpen by rememberSaveable { mutableStateOf(developer) }
    val colors = rememberCoverColors(art)
    val first = remember { FocusRequester() }
    WithCoverColors(colors?.dyn, colors?.accent) {
        val x360 = XdSkin.x360
        Box(modifier.fillMaxSize().background(Color.Black)) {
            CBackground(art)
            // In the Xbox 360 Experience the panel is Metro's light box, with its own colours.
            XdPanel(Modifier.align(Alignment.Center).windowInsetsPadding(WindowInsets.safeDrawing)
                .padding(bottom = if (Xd.controller) 34.dp else 0.dp).widthIn(max = 720.dp).fillMaxWidth().padding(20.dp)) {
                val c = Xd.colors
                Column(
                    Modifier.fillMaxWidth().clip(xdRound(20.dp))
                        .background(if (x360) Color.Transparent else c.solid(c.sheet))
                        .verticalScroll(rememberScrollState()),
                ) {
                    val title = stringResource(when (failure.kind) {
                        LaunchFailure.Kind.BUSY -> R.string.xd_fail_busy_title
                        LaunchFailure.Kind.RECOVERY -> R.string.xd_fail_recovery_title
                        else -> R.string.host_launch_failed
                    })
                    Row(
                        Modifier.fillMaxWidth().background(if (x360) AlertBand else Color.Transparent)
                            .padding(start = 22.dp, end = 22.dp, top = if (x360) 12.dp else 22.dp, bottom = if (x360) 12.dp else 0.dp),
                        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp),
                    ) {
                        Icon(XdIcons.alert, null, Modifier.size(26.dp), tint = if (x360) Color.White else c.errText)
                        Text(title, style = XdText.h1, color = if (x360) Color.White else c.fg)
                    }
                    Column(Modifier.fillMaxWidth().padding(start = 22.dp, end = 22.dp, top = 12.dp, bottom = 22.dp),
                        verticalArrangement = Arrangement.spacedBy(12.dp)) {
                        Text(failure.message, style = XdText.body, color = c.fg2)
                        if (failure.compatibilityMode) Text(stringResource(R.string.host_vulkan11_mode), style = XdText.note, color = c.warn)
                        offered.forEach { trap -> Text(stringResource(causeText(trap.id)), style = XdText.body, color = c.fg) }
                        FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                            val target = Modifier.heightIn(min = 48.dp)
                            offered.forEach { trap ->
                                val label = when (trap.id) {
                                    BootTrapId.STOCK_ADRENO ->
                                        stringResource(if (turnipInstalled) R.string.launch_fail_use_turnip else R.string.launch_fail_open_drivers)
                                    BootTrapId.CUSTOM_DRIVER -> stringResource(R.string.xd_fail_system_driver)
                                    BootTrapId.HIGH_RESOLUTION -> stringResource(R.string.launch_fail_one_x)
                                    BootTrapId.SHADER_CACHE -> stringResource(R.string.xd_fail_clear_shader_cache,
                                        Formatter.formatShortFileSize(LocalContext.current, shaderCacheBytes))
                                    BootTrapId.PATCHES -> stringResource(R.string.launch_fail_no_patches)
                                    BootTrapId.OVERRIDES -> stringResource(R.string.launch_fail_restore)
                                }
                                XdButton(label, actions.getValue(trap.id),
                                    kind = if (trap.id == direct) XdButtonKind.PRIMARY else XdButtonKind.SECONDARY,
                                    modifier = if (trap.id == direct) target.focusRequester(first) else target)
                            }
                            val driver = onRetrySystemDriver?.takeIf { failure.kind == LaunchFailure.Kind.DRIVER && offered.isEmpty() }
                            if (driver != null) XdButton(stringResource(R.string.xd_fail_system_driver), driver, kind = XdButtonKind.PRIMARY,
                                icon = XdIcons.chip, modifier = target.focusRequester(first))
                            val retryFirst = driver == null && direct == null
                            XdButton(stringResource(R.string.host_try_again), onRetry,
                                kind = if (retryFirst) XdButtonKind.PRIMARY else XdButtonKind.SECONDARY,
                                icon = XdIcons.refresh, modifier = if (retryFirst) target.focusRequester(first) else target)
                            val clearCache = onClearShaderCacheAndRetry?.takeIf {
                                offered.isEmpty() && shouldShowClearShaderCache(failure.kind, shaderCacheBytes, hasAction = true)
                            }
                            if (clearCache != null) {
                                val sizeText = Formatter.formatShortFileSize(LocalContext.current, shaderCacheBytes)
                                XdButton(
                                    stringResource(R.string.xd_fail_clear_shader_cache, sizeText),
                                    clearCache,
                                    kind = XdButtonKind.SECONDARY,
                                    icon = XdIcons.reset,
                                    modifier = target,
                                )
                            }
                            XdButton(stringResource(R.string.menu_share_logs), onShareLogs, target, kind = XdButtonKind.GHOST, icon = XdIcons.share)
                            XdButton(stringResource(R.string.common_back), onBack, target, kind = XdButtonKind.GHOST)
                        }
                        if (offered.any { it.id != BootTrapId.OVERRIDES && (it.id != BootTrapId.STOCK_ADRENO || turnipInstalled) && it.id != BootTrapId.SHADER_CACHE }) {
                            Text(stringResource(R.string.launch_fail_once_note), style = XdText.note, color = c.fg3)
                        }
                        if (offered.any { it.id == BootTrapId.OVERRIDES }) {
                            Text(stringResource(R.string.launch_fail_restore_note), style = XdText.note, color = c.fg3)
                        }
                        Text(stringResource(R.string.xd_fail_note) + if (failure.kind == LaunchFailure.Kind.DRIVER) " " + stringResource(R.string.xd_fail_note_driver) else "",
                            style = XdText.note, color = c.fg3)
                        if (failure.log.isNotEmpty()) {
                            XdButton(stringResource(if (logOpen) R.string.launch_fail_hide_log else R.string.launch_fail_show_log),
                                { logOpen = !logOpen }, Modifier.heightIn(min = 48.dp), kind = XdButtonKind.GHOST)
                            // Focusable so the D-pad can scroll down to it.
                            if (logOpen) Text(failure.log.joinToString("\n"), style = XdText.monoSm, color = c.codeFg,
                                modifier = Modifier.fillMaxWidth().clip(xdRound(12.dp)).background(c.codeBg).focusable().padding(14.dp))
                        }
                    }
                }
            }
            if (Xd.controller) {
                val swap = LocalSwapConfirm.current
                val select = stringResource(R.string.xd_hint_select)
                val back = stringResource(R.string.xd_back)
                Box(Modifier.align(Alignment.BottomCenter).windowInsetsPadding(WindowInsets.safeDrawing)) {
                    if (x360) {
                        val screen = LocalConfiguration.current
                        val m = remember(screen.screenWidthDp, screen.screenHeightDp) {
                            X360Metrics.of(screen.screenWidthDp.dp, screen.screenHeightDp.dp)
                        }
                        Row(Modifier.padding(8.dp), horizontalArrangement = Arrangement.spacedBy(22.dp)) {
                            GuideHint(m, if (swap) "B" else "A", select)
                            Box(Modifier.x360Tap(tap = onBack)) {
                                GuideHint(m, if (swap) "A" else "B", back)
                            }
                        }
                    } else {
                        CHints(listOf(XdHint(if (swap) "B" else "A", select), XdHint(if (swap) "A" else "B", back, onBack)))
                    }
                }
            }
        }
    }
    LaunchedEffect(Unit) { runCatching { first.requestFocus() } }
}

private val AlertBand = Color(0xFFB3261E)

private fun causeText(id: BootTrapId): Int = when (id) {
    BootTrapId.STOCK_ADRENO -> R.string.launch_fail_stock_adreno
    BootTrapId.CUSTOM_DRIVER -> R.string.launch_fail_custom_driver
    BootTrapId.HIGH_RESOLUTION -> R.string.launch_fail_high_resolution
    BootTrapId.SHADER_CACHE -> R.string.launch_fail_shader_cache
    BootTrapId.PATCHES -> R.string.launch_fail_patches
    BootTrapId.OVERRIDES -> R.string.launch_fail_overrides
}

internal fun shouldShowClearShaderCache(
    kind: LaunchFailure.Kind,
    shaderCacheBytes: Long,
    hasAction: Boolean,
): Boolean = (kind == LaunchFailure.Kind.CORE || kind == LaunchFailure.Kind.DRIVER) &&
    shaderCacheBytes > 0L && hasAction
