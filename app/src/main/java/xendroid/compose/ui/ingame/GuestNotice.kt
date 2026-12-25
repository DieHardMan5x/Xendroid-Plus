package xendroid.compose.ui.ingame

import androidx.annotation.StringRes
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.FastOutLinearInEasing
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.displayCutout
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.BiasAbsoluteAlignment
import androidx.compose.ui.BiasAlignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.focus.focusProperties
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import kotlin.math.roundToInt
import kotlinx.coroutines.delay
import xendroid.compose.R
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdMotion
import xendroid.compose.ui.design.XdSize
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.design.XdText
import xendroid.compose.ui.design.rememberReducedMotion
import xendroid.compose.ui.design.xdRound
import xendroid.compose.ui.x360.LocalX360Sound
import xendroid.compose.ui.x360.X360Colors
import xendroid.compose.ui.x360.X360Ease
import xendroid.compose.ui.x360.X360Sound

enum class GuestNoticeKind { ACHIEVEMENT, GAME, EMULATOR }

@Immutable
data class GuestNotice(
    val id: Long,
    val kind: GuestNoticeKind,
    @StringRes val titleRes: Int?,  // wins over title
    val title: String,
    @StringRes val textRes: Int?,   // wins over text
    val text: String,
    val position: Int,
)

private const val EMULATOR_POSITION = 2
private const val NOTICE_HOLD_MS = 4_500L

/** Turns the core's numbers and English words into what the app shows; null when there is nothing to show. */
fun guestNotice(id: Long, kind: Int, message: Int, title: String?, text: String?, position: Int): GuestNotice? {
    val resolvedKind = when (kind) {
        0 -> GuestNoticeKind.ACHIEVEMENT
        1 -> GuestNoticeKind.GAME
        else -> GuestNoticeKind.EMULATOR
    }
    val cleanTitle = title?.trim().orEmpty()
    val cleanText = text?.trim().orEmpty()

    var titleRes: Int? = null
    var resolvedTitle = ""
    var textRes: Int? = null
    var resolvedText = ""

    when (resolvedKind) {
        GuestNoticeKind.ACHIEVEMENT -> {
            titleRes = R.string.notice_achievement
            resolvedText = cleanText
        }
        GuestNoticeKind.GAME -> {
            resolvedTitle = cleanTitle
            resolvedText = cleanText
        }
        GuestNoticeKind.EMULATOR -> when (message) {
            1 -> titleRes = R.string.notice_live_connected
            2 -> titleRes = R.string.notice_live_available
            3 -> titleRes = R.string.notice_live_disconnected
            4 -> titleRes = R.string.notice_live_unavailable
            5 -> {
                titleRes = R.string.notice_invites_unsupported
                resolvedText = cleanText
            }
            6 -> titleRes = R.string.notice_host_player_one
            7 -> {
                titleRes = R.string.notice_title_update_mismatch
                textRes = R.string.notice_title_update_mismatch_text
            }
            else -> {
                resolvedTitle = cleanTitle
                resolvedText = cleanText
            }
        }
    }

    if (titleRes == null && resolvedTitle.isEmpty() && textRes == null && resolvedText.isEmpty()) {
        return null
    }

    val resolvedPosition = if (resolvedKind == GuestNoticeKind.EMULATOR) EMULATOR_POSITION else position
    return GuestNotice(
        id = id,
        kind = resolvedKind,
        titleRes = titleRes,
        title = resolvedTitle,
        textRes = textRes,
        text = resolvedText,
        position = resolvedPosition,
    )
}

/** Where on the screen a console notification position (0 to 10) is. */
fun guestNoticeAlignment(position: Int): BiasAlignment = when (position) {
    0 -> BiasAlignment(0f, 0f)
    1 -> BiasAlignment(0f, -1f)
    2 -> BiasAlignment(0f, 1f)
    4 -> BiasAlignment(-1f, 0f)
    5 -> BiasAlignment(-1f, -1f)
    6 -> BiasAlignment(-1f, 1f)
    8 -> BiasAlignment(1f, 0f)
    9 -> BiasAlignment(1f, -1f)
    10 -> BiasAlignment(1f, 1f)
    else -> BiasAlignment(0f, 1f)
}

/** Announces [notice] over the game, then calls [onDone] with its id. Never takes touches or focus. */
@Composable
fun GuestNoticeHost(notice: GuestNotice?, onDone: (Long) -> Unit, modifier: Modifier = Modifier) {
    var displayed by remember { mutableStateOf<GuestNotice?>(null) }
    val progress = remember { Animatable(0f) }
    val currentOnDone by rememberUpdatedState(onDone)
    val currentSound by rememberUpdatedState(LocalX360Sound.current)
    val reduced = rememberReducedMotion()
    val isReduced by rememberUpdatedState(reduced)

    LaunchedEffect(notice?.id) {
        val target = notice
        if (target == null) {
            if (displayed != null) {
                val exitMs = (exitDurationMs(isReduced) * progress.value).roundToInt()
                if (exitMs > 0) progress.animateTo(0f, tween(exitMs, easing = FastOutLinearInEasing))
                else progress.snapTo(0f)
                displayed = null
            }
            return@LaunchedEffect
        }

        displayed = target
        if (XdSkin.x360 && target.kind == GuestNoticeKind.ACHIEVEMENT) {
            currentSound(X360Sound.NOTIFY)
        }
        progress.snapTo(0f)
        val enterEasing = if (XdSkin.x360) X360Ease else FastOutSlowInEasing
        progress.animateTo(1f, tween(enterDurationMs(isReduced), easing = enterEasing))
        delay(NOTICE_HOLD_MS)
        progress.animateTo(0f, tween(exitDurationMs(isReduced), easing = FastOutLinearInEasing))
        displayed = null
        currentOnDone(target.id)
    }

    Box(
        modifier
            .fillMaxSize()
            .focusProperties { canFocus = false }
            .windowInsetsPadding(WindowInsets.displayCutout)
            .padding(24.dp),
    ) {
        val active = displayed ?: return@Box
        val bias = guestNoticeAlignment(active.position)
        // Console positions are physical left/right and must not mirror in RTL layouts.
        val alignment = BiasAbsoluteAlignment(bias.horizontalBias, bias.verticalBias)
        val title = active.titleRes?.let { stringResource(it) } ?: active.title
        val text = active.textRes?.let { stringResource(it) } ?: active.text
        val placed = Modifier
            .align(alignment)
            .graphicsLayer {
                val p = progress.value
                alpha = p
                translationY = if (reduced) 0f else (1f - p) * 16.dp.toPx()
            }

        if (XdSkin.x360) X360NoticePill(active.kind, title, text, placed)
        else StandardNoticeCard(active.kind, title, text, placed)
    }
}

private fun enterDurationMs(reduced: Boolean): Int = if (reduced) XdMotion.FAST_MS else XdMotion.NORMAL_MS
private fun exitDurationMs(reduced: Boolean): Int = if (reduced) XdMotion.FAST_MS else XdMotion.EXIT_MS

private fun GuestNoticeKind.icon(): ImageVector = when (this) {
    GuestNoticeKind.ACHIEVEMENT -> XdIcons.trophy
    GuestNoticeKind.GAME -> XdIcons.gamepad
    GuestNoticeKind.EMULATOR -> XdIcons.info
}

@Composable
private fun StandardNoticeCard(
    kind: GuestNoticeKind,
    title: String,
    text: String,
    modifier: Modifier = Modifier,
) {
    val c = Xd.colors
    val shape = xdRound(12.dp)
    val iconTint = when (kind) {
        GuestNoticeKind.ACHIEVEMENT -> c.acc
        GuestNoticeKind.GAME -> c.toastFg
        GuestNoticeKind.EMULATOR -> c.fg2
    }
    Row(
        modifier
            .widthIn(max = 420.dp)
            .clip(shape)
            .background(c.toastBg)
            .border(1.dp, c.panelBorder, shape)
            .semantics(mergeDescendants = true) { liveRegion = LiveRegionMode.Polite }
            .padding(horizontal = 14.dp, vertical = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Icon(kind.icon(), contentDescription = null, modifier = Modifier.size(XdSize.iconMd), tint = iconTint)
        NoticeCopy(
            title = title,
            text = text,
            titleColor = c.toastFg,
            textColor = if (title.isNotEmpty()) c.fg2 else c.toastFg,
        )
    }
}

private val X360PillBg = Color(0xFF535152)
private val X360PillEdge = Color(0xFF3F3D3E)
private val X360BadgeBg = Color(0xFF161416)
private val X360BadgeRing = Color(0xFF9D9B9C)
private val X360BadgeGreen = Color(0xFF8CD24A)
private val X360PillTextSoft = Color(0xFFE0E2E1)

@Composable
private fun X360NoticePill(
    kind: GuestNoticeKind,
    title: String,
    text: String,
    modifier: Modifier = Modifier,
) {
    val radius = 32.dp
    val shape = RoundedCornerShape(radius)
    val badgeAccent = if (kind == GuestNoticeKind.ACHIEVEMENT) X360BadgeGreen else X360BadgeRing
    val iconTint = if (kind == GuestNoticeKind.ACHIEVEMENT) X360BadgeGreen else X360Colors.text
    Row(
        modifier
            .widthIn(max = 420.dp)
            .drawBehind {
                val step = 1.1.dp.toPx()
                val corner = minOf(radius.toPx(), size.height / 2f)
                for (i in 4 downTo 1) {
                    val g = i * step
                    drawRoundRect(
                        Color.White.copy(alpha = 0.03f),
                        topLeft = Offset(-g, -g),
                        size = Size(size.width + 2f * g, size.height + 2f * g),
                        cornerRadius = CornerRadius(corner + g),
                    )
                }
            }
            .clip(shape)
            .background(X360PillBg)
            .border(1.dp, X360PillEdge, shape)
            .semantics(mergeDescendants = true) { liveRegion = LiveRegionMode.Polite }
            .padding(start = 6.dp, end = 22.dp, top = 6.dp, bottom = 6.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Box(
            Modifier
                .size(44.dp)
                .clip(CircleShape)
                .background(X360BadgeBg)
                .border(2.dp, badgeAccent, CircleShape),
            contentAlignment = Alignment.Center,
        ) {
            Icon(kind.icon(), contentDescription = null, modifier = Modifier.size(22.dp), tint = iconTint)
        }
        NoticeCopy(
            title = title,
            text = text,
            titleColor = X360Colors.text,
            textColor = if (title.isNotEmpty()) X360PillTextSoft else X360Colors.text,
        )
    }
}

@Composable
private fun NoticeCopy(
    title: String,
    text: String,
    titleColor: Color,
    textColor: Color,
) {
    Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
        if (title.isNotEmpty()) {
            Text(
                text = title,
                style = XdText.label,
                color = titleColor,
                maxLines = 2,
                overflow = TextOverflow.Ellipsis,
            )
        }
        if (text.isNotEmpty()) {
            Text(
                text = text,
                style = XdText.bodySm,
                color = textColor,
                maxLines = 3,
                overflow = TextOverflow.Ellipsis,
            )
        }
    }
}
