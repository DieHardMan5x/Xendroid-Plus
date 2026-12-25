package xendroid.compose.ui.multiplayer

import org.junit.Assert.assertEquals
import org.junit.Test

class LiveRoomJoinPlanTest {
    @Test fun aMissingGameIsNeverLaunched() {
        assertEquals(LiveRoomJoinPlan.GameMissing, LiveRoomJoinPlan.of(false, true, "2", listOf("60 FPS"), 2))
    }

    @Test fun readyNetworkLaunchesAsIs() {
        assertEquals(LiveRoomJoinPlan.Launch(false), LiveRoomJoinPlan.of(true, true, "2", emptyList()))
        assertEquals(LiveRoomJoinPlan.Launch(false), LiveRoomJoinPlan.of(true, true, "\"2\"", emptyList()))
    }

    @Test fun networkOffOrTheWrongModeSwitchesLiveOn() {
        assertEquals(LiveRoomJoinPlan.Launch(true), LiveRoomJoinPlan.of(true, false, "2", emptyList()))
        for (mode in listOf("0", "1", "")) {
            assertEquals(mode, LiveRoomJoinPlan.Launch(true), LiveRoomJoinPlan.of(true, true, mode, emptyList()))
        }
    }

    @Test fun riskyPatchesOrPluginsAreConfirmedFirst() {
        assertEquals(
            LiveRoomJoinPlan.ConfirmRisk(false, listOf("60 FPS"), 0),
            LiveRoomJoinPlan.of(true, true, "2", listOf("60 FPS")),
        )
        assertEquals(
            LiveRoomJoinPlan.ConfirmRisk(true, emptyList(), 1),
            LiveRoomJoinPlan.of(true, false, "0", emptyList(), 1),
        )
    }
}
