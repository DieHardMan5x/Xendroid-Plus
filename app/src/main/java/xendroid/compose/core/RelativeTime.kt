package xendroid.compose.core

import android.content.Context
import android.text.format.DateUtils
import xendroid.compose.R
import kotlin.math.abs

/** Under a minute DateUtils says "0 minutes ago"; the clock may also be slightly behind the file. */
internal fun isJustNow(thenMs: Long, nowMs: Long): Boolean = abs(nowMs - thenMs) < 60_000

private val RELATIVE_OPENINGS = listOf("Há ", "Ontem", "Anteontem", "Em ", "Yesterday", "In ")

/** DateUtils capitalizes its phrases; dates ("Dec 3") are left as they are. */
internal fun midSentence(text: String): String =
    if (RELATIVE_OPENINGS.any { text.startsWith(it) }) text.replaceFirstChar { it.lowercase() } else text

internal fun relativeText(thenMs: Long, nowMs: Long, inSentence: Boolean, justNow: String, format: () -> String): String = when {
    isJustNow(thenMs, nowMs) -> if (inSentence) justNow else justNow.replaceFirstChar { it.uppercase() }
    inSentence -> midSentence(format())
    else -> format()
}

/** "just now", "5 minutes ago": [inSentence] when other words come before it. The default flags are DateUtils' own. */
fun relativeAgo(
    context: Context,
    thenMs: Long,
    inSentence: Boolean,
    flags: Int = DateUtils.FORMAT_SHOW_DATE or DateUtils.FORMAT_SHOW_YEAR or DateUtils.FORMAT_ABBREV_MONTH,
    nowMs: Long = System.currentTimeMillis(),
): String = relativeText(thenMs, nowMs, inSentence, context.getString(R.string.time_just_now)) {
    DateUtils.getRelativeTimeSpanString(thenMs, nowMs, DateUtils.MINUTE_IN_MILLIS, flags).toString()
}
