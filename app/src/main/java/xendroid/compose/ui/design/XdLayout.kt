package xendroid.compose.ui.design

/**
 * Pure responsive sizing math for rails, sidebars, drawers, and detail panes across compact
 * phones, wide landscape handhelds (e.g. 2772x1280), and tablets.
 */
object XdLayout {
    /** Narrower than this a window is a phone's (Android's compact width). */
    const val COMPACT_WIDTH_DP = 600f

    /**
     * An upright phone: areas along the bottom, sections in a row on top. An upright tablet or open foldable has the width
     * for the rail and the section list, so it takes the same page as on its side.
     */
    fun phonePortrait(widthDp: Float, heightDp: Float): Boolean = heightDp > widthDp && widthDp < COMPACT_WIDTH_DP

    /** Whether the library has room for the chosen game beside the covers: on its side, or upright from Android's expanded width on. */
    fun detailBeside(widthDp: Float, heightDp: Float): Boolean = widthDp >= heightDp || widthDp >= 840f

    fun sectionSidebarWidthDp(windowWidthDp: Float): Float =
        (windowWidthDp * 0.24f).coerceIn(176f, 232f)

    fun controllerSidebarWidthDp(windowWidthDp: Float): Float =
        (windowWidthDp * 0.30f).coerceIn(244f, 316f)

    fun guideDrawerWidthDp(windowWidthDp: Float): Float {
        val safeMax = (windowWidthDp * 0.86f).coerceAtLeast(220f.coerceAtMost(windowWidthDp))
        return safeMax.coerceAtMost(340f)
    }

    fun inGameDrawerWidthDp(windowWidthDp: Float, controller: Boolean = false): Float {
        val cap = if (controller) 648f else 608f
        val maxSafe = (windowWidthDp - 56f).coerceAtLeast(300f.coerceAtMost(windowWidthDp))
        return (windowWidthDp * 0.72f).coerceIn(360f, cap).coerceAtMost(maxSafe)
    }

    fun detailPanelWidthDp(windowWidthDp: Float): Float =
        (windowWidthDp * 0.36f).coerceIn(284f, 384f)

    fun shouldStackOptionRow(containerWidthDp: Float): Boolean = containerWidthDp < 440f
}
