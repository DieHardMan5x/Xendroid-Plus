package xendroid.compose.saves

import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Test
import xendroid.compose.gamepad.ControlLayoutDto
import xendroid.compose.gamepad.GamepadConfigDto
import xendroid.compose.gamepad.GamepadConfigSerializer
import xendroid.compose.gamepad.OrientationLayoutDto
import xendroid.compose.gamepad.TitleLayoutDto

/** One file holds every game's touch layout: it is never written larger than it can be read. */
class SharedLayoutLimitTest {
    private fun config(label: Int) = GamepadConfigDto(version = 2, titles = mapOf("4D5309C9" to TitleLayoutDto(
        landscape = OrientationLayoutDto(listOf(ControlLayoutDto("A", 0.5f, 0.5f, customLabel = "x".repeat(label)))))))

    @Test fun whatIsWrittenCanAlwaysBeReadBack() = runTest {
        val empty = GamepadConfigSerializer.encode(config(0)).size
        val largest = config(GamepadConfigSerializer.MAX_BYTES - empty)
        val output = ByteArrayOutputStream()
        GamepadConfigSerializer.writeTo(largest, output)
        assertEquals(GamepadConfigSerializer.MAX_BYTES, output.size())
        assertEquals(largest, GamepadConfigSerializer.readFrom(ByteArrayInputStream(output.toByteArray())))
        assertThrows(IllegalArgumentException::class.java) {
            GamepadConfigSerializer.encode(config(GamepadConfigSerializer.MAX_BYTES - empty + 1))
        }
    }
}
