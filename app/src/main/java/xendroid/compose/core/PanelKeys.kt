package xendroid.compose.core

/** Which keys a panel over the game may not have. Pure, so the JVM tests hold the rule. */
object PanelKeys {
    /**
     * The press that opened the panel belongs to the menu: held, it must not act on the panel's first
     * row, and its release has to leave [consumed] or the next one is lost to the game. True when the
     * key stops here; a fresh press is the panel's.
     */
    fun belongsToMenu(consumed: MutableSet<Long>, key: Long, released: Boolean, repeatCount: Int): Boolean = when {
        released -> consumed.remove(key)
        repeatCount > 0 -> key in consumed
        else -> { consumed.remove(key); false }
    }
}
