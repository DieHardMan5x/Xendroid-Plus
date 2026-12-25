package xendroid.compose.driver

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Test
import xendroid.compose.driver.DriverChecks.Probe
import xendroid.compose.driver.ProbeQueue.Goal
import xendroid.compose.driver.ProbeQueue.Turn

class ProbeQueueTest {
    /** A queue and what it did. Turns go by the name of their driver. */
    private class Desk {
        val log = mutableListOf<String>()
        private val turns = mutableMapOf<String, Turn>()
        private val queue: ProbeQueue = ProbeQueue(
            start = { turns[it.path] = it; log += "start ${it.path}" },
            launch = { turn, probe -> log += "open ${turn.path} $probe" },
        )

        /** One step: a verb and its words. */
        fun step(line: String) {
            val word = line.split(' ')
            when (word[0]) {
                "ask" -> queue.ask(Turn(word[1], Goal.CHOOSE))
                "direct" -> queue.check(turns.getValue(word[1]), Probe.DIRECT)
                "common" -> queue.check(turns.getValue(word[1]), Probe.COMMON)
                "answer" -> log += "for " + (queue.answer(word[1], Probe.valueOf(word[2]))?.path ?: "nobody")
                "died" -> log += "for " + (queue.answer(null, null)?.path ?: "nobody")
                "lost" -> log += "lost " + queue.lost(turns.getValue(word[1]))
                "end" -> queue.end(turns.getValue(word[1]))
                "front" -> queue.screenInFront(true)
                "back" -> queue.screenInFront(false)
                "state" -> log += if (queue.busy) "busy" else "free"
                else -> error(line)
            }
        }
    }

    private class Case(val name: String, val steps: String, val expected: String)

    @Test fun oneCheckAtATimeAndEachAnswerForItsOwn() {
        val table = listOf(
            Case("one check",
                "ask x, direct x, answer x DIRECT, end x, state",
                "start x, open x DIRECT, for x, free"),
            Case("a second one waits for the first to end",
                "ask x, direct x, ask b, answer x DIRECT, end x, direct b, answer b DIRECT, end b, state",
                "start x, open x DIRECT, for x, start b, open b DIRECT, for b, free"),
            Case("a download that ends during a check goes on after a failed one too",
                "ask x, direct x, ask b, died, end x, common b, state",
                "start x, open x DIRECT, for x, start b, open b COMMON, busy"),
            Case("the pass of another driver",
                "ask x, direct x, answer b DIRECT, answer x DIRECT",
                "start x, open x DIRECT, for nobody, for x"),
            Case("the pass of the other check of the same driver",
                "ask x, direct x, answer x COMMON, answer x DIRECT",
                "start x, open x DIRECT, for nobody, for x"),
            Case("the answer comes twice",
                "ask x, direct x, ask b, answer x DIRECT, answer x DIRECT, end x, answer x DIRECT",
                "start x, open x DIRECT, for x, for nobody, start b, for nobody"),
            Case("the first answer comes once the next one is open",
                "ask x, direct x, lost x, ask b, end x, direct b, answer x DIRECT, answer b DIRECT",
                "start x, open x DIRECT, lost true, start b, open b DIRECT, for nobody, for b"),
            Case("no answer ever",
                "ask x, direct x, ask b, lost x, end x, state",
                "start x, open x DIRECT, lost true, start b, busy"),
            Case("nothing is lost once the answer came",
                "ask x, direct x, answer x DIRECT, lost x",
                "start x, open x DIRECT, for x, lost false"),
            Case("the same asked again",
                "ask x, ask x, direct x, ask b, ask b, ask x, answer x DIRECT, end x, end b, state",
                "start x, open x DIRECT, for x, start b, free"),
            Case("a turn that ends without a check",
                "ask x, ask b, end x, end b, state",
                "start x, start b, free"),
            Case("ended twice: the next one keeps its turn",
                "ask x, ask b, end x, end x, direct b, state",
                "start x, start b, open b DIRECT, busy"),
            Case("an old turn can't open a check",
                "ask x, ask b, end x, direct x, state",
                "start x, start b, busy"),
            Case("asked for again after it ended",
                "ask x, direct x, died, end x, ask x, common x, answer x COMMON, end x, state",
                "start x, open x DIRECT, for x, start x, open x COMMON, for x, free"),
            Case("behind another app the check waits for the screen",
                "back, ask x, direct x, answer x DIRECT, lost x, front, front, answer x DIRECT",
                "start x, for nobody, lost false, open x DIRECT, for x"),
            Case("a check covers the screen without being opened again",
                "ask x, direct x, back, front, answer x DIRECT",
                "start x, open x DIRECT, for x"),
        )
        for (case in table) {
            val desk = Desk()
            desk.step("front")
            case.steps.split(", ").forEach(desk::step)
            assertEquals(case.name, case.expected, desk.log.joinToString(", "))
        }
    }

    @Test fun aCheckThatCannotOpenDoesNotHoldTheOthers() {
        val started = mutableListOf<String>()
        lateinit var queue: ProbeQueue
        queue = ProbeQueue(
            start = { started += it.path; queue.check(it, Probe.DIRECT) },
            launch = { turn, _ -> queue.end(turn) },
        )
        queue.ask(Turn("x", Goal.CHOOSE))
        queue.ask(Turn("b", Goal.CHOOSE))
        assertEquals(listOf("x"), started)
        queue.screenInFront(true)
        assertEquals(listOf("x", "b"), started)
        assertFalse(queue.busy)
    }

    @Test fun aCheckAndAChoiceOfTheSameDriverAreTwoTurns() {
        val started = mutableListOf<Goal>()
        val queue = ProbeQueue(start = { started += it.goal }, launch = { _, _ -> })
        val check = Turn("x", Goal.CHECK, Probe.DIRECT)
        queue.ask(check)
        queue.ask(Turn("x", Goal.CHOOSE))
        queue.end(check)
        assertEquals(listOf(Goal.CHECK, Goal.CHOOSE), started)
    }
}
