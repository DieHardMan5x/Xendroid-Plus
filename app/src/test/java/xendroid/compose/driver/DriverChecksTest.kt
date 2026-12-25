package xendroid.compose.driver

import org.junit.Assert.assertEquals
import org.junit.Test
import xendroid.compose.driver.DriverChecks.Facts
import xendroid.compose.driver.DriverChecks.Game
import xendroid.compose.driver.DriverChecks.Pending
import xendroid.compose.driver.DriverChecks.Probe

class DriverChecksTest {
    private val none = Facts(exists = true, directPassed = false, commonPassed = false, directSeen = false)
    private val directOnly = Facts(exists = true, directPassed = true, commonPassed = false, directSeen = true)
    private val failedDirect = directOnly.copy(directPassed = false)
    private val commonOnly = none.copy(commonPassed = true)
    private val both = directOnly.copy(commonPassed = true)
    private val gone = directOnly.copy(exists = false)

    private fun pending(
        globalDriver: String,
        globalOn: Boolean,
        games: List<Game> = emptyList(),
        mali: Boolean = true,
        facts: Map<String, Facts>,
    ) = DriverChecks.pending(globalDriver, globalOn, games, mali) { facts.getValue(it) }

    @Test fun whichCheckADriverStillNeeds() {
        // facts to (with the option on, with it off)
        val table = listOf(
            none to (Probe.DIRECT to null),
            directOnly to (null to Probe.COMMON),
            failedDirect to (Probe.DIRECT to Probe.COMMON),
            commonOnly to (Probe.DIRECT to null),
            both to (null to null),
            gone to (null to null),
        )
        for ((facts, expected) in table) {
            assertEquals("on $facts", expected.first, DriverChecks.needed(true, facts))
            assertEquals("off $facts", expected.second, DriverChecks.needed(false, facts))
        }
    }

    @Test fun theGlobalChoiceIsCheckedAsTheGlobalOptionSays() {
        assertEquals(listOf(Pending("d", Probe.DIRECT, true, emptyList())), pending("d", true, facts = mapOf("d" to none)))
        // Turned off with a driver that only the direct check accepted.
        assertEquals(listOf(Pending("d", Probe.COMMON, true, emptyList())), pending("d", false, facts = mapOf("d" to directOnly)))
        assertEquals(listOf(Pending("d", Probe.COMMON, true, emptyList())), pending("d", false, facts = mapOf("d" to failedDirect)))
        // Never near the direct route: as before the option.
        assertEquals(emptyList<Pending>(), pending("d", false, facts = mapOf("d" to none)))
    }

    @Test fun aGameWithTheOptionOnAsksForTheDirectCheckOfItsDriver() {
        val games = listOf(Game("A", option = true, driver = "e"))
        assertEquals(listOf(Pending("e", Probe.DIRECT, false, listOf("A"))),
            pending("d", false, games, facts = mapOf("d" to commonOnly, "e" to none)))
        // The driver inherited from the global choice.
        assertEquals(listOf(Pending("d", Probe.DIRECT, false, listOf("A"))),
            pending("d", false, listOf(Game("A", option = true, driver = null)), facts = mapOf("d" to commonOnly)))
        // The option inherited, the driver its own.
        assertEquals(listOf(Pending("e", Probe.DIRECT, false, listOf("B"))),
            pending("d", true, listOf(Game("B", option = null, driver = "e")), facts = mapOf("d" to directOnly, "e" to commonOnly)))
    }

    @Test fun aGameWithTheOptionOffAsksForTheCommonCheck() {
        assertEquals(listOf(Pending("d", Probe.COMMON, false, listOf("A"))),
            pending("d", true, listOf(Game("A", option = false, driver = null)), facts = mapOf("d" to directOnly)))
    }

    @Test fun oneEntryForEachDriverNotForEachGame() {
        val games = listOf(
            Game("A", option = true, driver = "e"),
            Game("B", option = true, driver = "e"),
            Game("C", option = true, driver = ""),
        )
        var reads = 0
        val result = DriverChecks.pending("d", false, games, true) { reads++; if (it == "e") none else commonOnly }
        assertEquals(listOf(Pending("e", Probe.DIRECT, false, listOf("A", "B"))), result)
        assertEquals("each file once, the system's driver never", 2, reads)
    }

    @Test fun theCheckOfTheGlobalChoiceGoesFirst() {
        val games = listOf(Game("A", option = false, driver = null))
        assertEquals(listOf(Pending("d", Probe.DIRECT, true, listOf("A"))),
            pending("d", true, games, facts = mapOf("d" to failedDirect)))
        // Once it passed, the other one is left for the game.
        assertEquals(listOf(Pending("d", Probe.COMMON, false, listOf("A"))),
            pending("d", true, games, facts = mapOf("d" to directOnly)))
        assertEquals(emptyList<Pending>(), pending("d", true, games, facts = mapOf("d" to both)))
    }

    @Test fun theOptionDoesNothingWithoutAMali() {
        val games = listOf(Game("A", option = true, driver = "e"))
        assertEquals(emptyList<Pending>(), pending("d", true, games, mali = false, facts = mapOf("d" to none, "e" to none)))
        assertEquals(emptySet<String>(), DriverChecks.openedDirect("d", true, games, mali = false))
    }

    @Test fun theDriversOpenedWithTheOptionOn() {
        val games = listOf(Game("A", option = true, driver = "e"), Game("B", option = false, driver = "f"),
            Game("C", option = null, driver = "g"))
        assertEquals(setOf("e"), DriverChecks.openedDirect("d", false, games, true))
        assertEquals(setOf("d", "e", "g"), DriverChecks.openedDirect("d", true, games, true))
        assertEquals(emptySet<String>(), DriverChecks.openedDirect("", true, emptyList(), true))
    }

    @Test fun onlyTheGamesThatDoNotFollowTheGlobalValuesAreListed() {
        val values = mapOf(
            "A" to mapOf("lib" to "e"),
            "B" to mapOf("opt" to "false"),
            "C" to mapOf("fps" to "30"),
            "D" to mapOf("opt" to "true", "lib" to ""),
            "E" to mapOf("opt" to "maybe"),
        )
        assertEquals(listOf(Game("A", null, "e"), Game("B", false, null), Game("D", true, "")),
            DriverChecks.games(values, "lib", "opt"))
    }

    @Test fun theProcessEndsAfterTheResultAndBeforeAnythingElse() {
        val events = mutableListOf<String>()
        val common = ProbeProcess { events += "kill" }
        common.handOver { events += "result" }
        assertEquals("the check without a window keeps the process", listOf("result"), events)
        events.clear()
        val direct = ProbeProcess { events += "kill" }
        direct.driverStarts()
        // The system must have the result before the process is gone.
        direct.handOver { events += "result" }
        assertEquals(listOf("result", "kill"), events)
    }
}
