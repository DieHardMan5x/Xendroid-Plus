package xendroid.compose.driver

import xendroid.compose.driver.DriverChecks.Probe

/**
 * With `vulkan_mali_direct_icd`, which chosen drivers still lack the check that a game depends on,
 * and which check settles it. The option and the driver can each be a game's own.
 */
object DriverChecks {
    enum class Probe { DIRECT, COMMON }

    /** What is known of one driver file. [directSeen]: it went through a direct check, passed or not. */
    data class Facts(
        val exists: Boolean,
        val directPassed: Boolean,
        val commonPassed: Boolean,
        val directSeen: Boolean,
    )

    /** A game's own values; null follows the global one. */
    data class Game(val title: String, val option: Boolean?, val driver: String?)

    /**
     * One warning for [driver]. [global]: the choice of every game needs [probe]; otherwise only
     * [games] do, the titles with values of their own.
     */
    data class Pending(val driver: String, val probe: Probe, val global: Boolean, val games: List<String>)

    /** The games that don't follow the global driver or option. */
    fun games(values: Map<String, Map<String, String>>, driverKey: String, optionKey: String): List<Game> =
        values.mapNotNull { (title, own) ->
            val option = own[optionKey]?.toBooleanStrictOrNull()
            val driver = own[driverKey]
            if (option == null && driver == null) null else Game(title, option, driver)
        }

    /**
     * The check still needed to open a driver with the option on or off. With it off, only a driver
     * that the direct check has seen needs one: the others were picked as before the option existed.
     */
    fun needed(optionOn: Boolean, facts: Facts): Probe? = when {
        !facts.exists -> null
        optionOn -> Probe.DIRECT.takeIf { !facts.directPassed }
        else -> Probe.COMMON.takeIf { facts.directSeen && !facts.commonPassed }
    }

    private data class Use(val driver: String, val optionOn: Boolean, val title: String?)

    /** The global choice first, then the games. The option does nothing without [mali]. */
    private fun uses(globalDriver: String, globalOn: Boolean, games: List<Game>, mali: Boolean): List<Use> =
        (listOf(Use(globalDriver, mali && globalOn, null)) +
            games.map { Use(it.driver ?: globalDriver, mali && (it.option ?: globalOn), it.title) })
            // The system's driver is never checked.
            .filter { it.driver.isNotBlank() }

    /** The drivers that are opened with the option on. */
    fun openedDirect(globalDriver: String, globalOn: Boolean, games: List<Game>, mali: Boolean): Set<String> =
        uses(globalDriver, globalOn, games, mali).filter { it.optionOn }.map { it.driver }.toSet()

    /** One entry per driver. When both checks are missing, the next one shows after the first passes. */
    fun pending(
        globalDriver: String,
        globalOn: Boolean,
        games: List<Game>,
        mali: Boolean,
        facts: (String) -> Facts,
    ): List<Pending> =
        uses(globalDriver, globalOn, games, mali).groupBy { it.driver }.mapNotNull { (driver, uses) ->
            val known = facts(driver)
            val lacking = uses.mapNotNull { use -> needed(use.optionOn, known)?.let { use to it } }
            lacking.firstOrNull()?.let { (first, probe) ->
                Pending(driver, probe, global = first.title == null, games = lacking.mapNotNull { it.first.title })
            }
        }
}

/**
 * One driver check at a time, on the main thread. Whoever needs one takes a [Turn], and the next
 * turn starts when the one before it ends. An answer only counts for the check that is open: the
 * pass of one driver must never make another one the choice of every game.
 *
 * [start] finds out what a turn needs and calls [check] or [end]; [launch] opens the check.
 */
class ProbeQueue(private val start: (Turn) -> Unit, private val launch: (Turn, Probe) -> Unit) {
    enum class Goal {
        /** Only checks, by [Turn.probe]: no choice changes. */
        CHECK,

        /** Makes the driver the choice of every game once it passed. */
        CHOOSE,

        /** [CHOOSE], for a driver that needed no check before the direct route existed. */
        CHOOSE_AGAIN,
    }

    /** [probe] is only given with [Goal.CHECK]. [message]: the string to show after a pass. */
    data class Turn(val path: String, val goal: Goal, val probe: Probe? = null, val message: Int? = null)

    private enum class Stage { DECIDING, READY, OPEN, ANSWERED }

    private val waiting = ArrayDeque<Turn>()
    private var current: Turn? = null
    private var stage = Stage.DECIDING
    private var probe: Probe? = null
    private var inFront = false

    val busy: Boolean get() = current != null
    val someoneWaits: Boolean get() = waiting.isNotEmpty()

    /** The turn whose check was launched and has no answer yet. */
    val open: Turn? get() = current?.takeIf { stage == Stage.OPEN }

    /** Starts [turn] now, or after the ones before it. Asking again for the same changes nothing. */
    fun ask(turn: Turn) {
        if (turn == current || turn in waiting) return
        if (current == null) begin(turn) else waiting.addLast(turn)
    }

    /** [turn] can't go on without [probe]. */
    fun check(turn: Turn, probe: Probe) {
        if (turn !== current || stage != Stage.DECIDING) return
        this.probe = probe
        stage = Stage.READY
        launchIfReady()
    }

    /** Android only opens a check from a screen in front, and a check covers the screen until it answers. */
    fun screenInFront(value: Boolean) {
        inFront = value
        launchIfReady()
    }

    /**
     * The turn that this answer belongs to, null when it is for no check that is open. A null
     * [path] is the end of the check's process, which has no name: only for a failure.
     */
    fun answer(path: String?, probe: Probe?): Turn? =
        open?.takeIf { path == null || (path == it.path && probe == this.probe) }?.also { stage = Stage.ANSWERED }

    /** No answer will come for [turn]. False when one came. */
    fun lost(turn: Turn): Boolean = (turn === open).also { if (it) stage = Stage.ANSWERED }

    /** [turn] is over, whatever came of it. Late calls for an older turn do nothing. */
    fun end(turn: Turn) {
        if (turn !== current) return
        current = null
        waiting.removeFirstOrNull()?.let(::begin)
    }

    private fun begin(turn: Turn) {
        current = turn
        stage = Stage.DECIDING
        probe = null
        start(turn)
    }

    private fun launchIfReady() {
        val turn = current ?: return
        val needed = probe ?: return
        if (stage != Stage.READY || !inFront) return
        stage = Stage.OPEN
        launch(turn, needed)
    }
}
