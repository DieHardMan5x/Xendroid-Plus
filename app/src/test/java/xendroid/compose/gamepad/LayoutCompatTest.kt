package xendroid.compose.gamepad

import java.io.ByteArrayOutputStream
import kotlinx.coroutines.runBlocking
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** The stored layout is the player's: what a 0.5.x build wrote is written back field for field. */
class LayoutCompatTest {
    private val globals = """"globals":{"enabled":true,"opacity":0.65,"autoHideSeconds":8.0,"hapticsEnabled":false,"cameraSensitivity":1.0,""" +
        """"cameraAreaStart":0.5,"hideWithController":true,"splitScreen":"off","slideButtons":false,"slideSticks":false,"style":"modern"}"""

    /** As 0.5.2 to 0.5.6 wrote it: every field, nulls included, and one of a newer build. */
    private val v056 = """{"version":2,$globals,
        "portrait":{"controls":[{"id":"A","x":0.8864,"y":0.55,"scale":0.75,"visible":true,"deadZone":null,"comboCodes":null,"customLabel":null}]},
        "landscape":{"controls":[
            {"id":"DPAD","x":0.1364,"y":0.8,"scale":0.8,"visible":true,"deadZone":0.25,"comboCodes":null,"customLabel":null,"future":7},
            {"id":"MACRO_1","x":0.5,"y":0.5,"scale":1.0,"visible":true,"deadZone":null,"comboCodes":[6,4],"customLabel":"Jump"}]},
        "titles":{"4D5307E6":{"portrait":null,"landscape":{"controls":[{"id":"B","x":0.9,"y":0.4,"scale":1.0,"visible":false,"deadZone":null,"comboCodes":null,"customLabel":null}]}}},
        "presets":[{"name":"Mine","portrait":null,"landscape":{"controls":[]},"savedAt":5}]}"""

    private fun read(text: String): GamepadConfigDto = runBlocking { GamepadConfigSerializer.readFrom(text.byteInputStream()) }

    private fun write(config: GamepadConfigDto): String = runBlocking {
        ByteArrayOutputStream().also { GamepadConfigSerializer.writeTo(config, it) }.toString("UTF-8")
    }

    private fun tree(text: String): JsonElement = Json.parseToJsonElement(text)

    @Test fun aLayoutOf056IsWrittenBackWithTheSameFields() {
        val written = write(read(v056))
        assertEquals(tree(v056), tree(written))
        assertFalse(written.contains("\"opacity\":null"))
    }

    /** 0.5.0 and 0.5.1 had no macro fields; later builds already add them as null. */
    @Test fun aLayoutOf050GainsNoFieldOfThisBuild() {
        val old = """{"version":2,$globals,"portrait":{"controls":[{"id":"A","x":0.5,"y":0.5,"scale":1.0,"visible":true,"deadZone":null}]},""" +
            """"landscape":{"controls":[]},"titles":{},"presets":[]}"""
        assertEquals(tree(old), tree(write(read(old))).withoutNulls("comboCodes", "customLabel"))
    }

    @Test fun anOpacityIsKeptAndItsAbsenceStaysAbsent() {
        val config = read(v056)
        val controls = config.layoutFor(null, landscape = true).applyTo(defaultLayout(true))
        assertNull(controls.first { it.id == ControlId.DPAD }.opacity)
        val changed = controls.map { if (it.id == ControlId.DPAD) it.withOpacity(0.4f) else it }
        val stored = changed.toDto().preserving(config.landscape)
        val written = write(config.withLayout(null, true, stored))
        assertEquals(1, Regex("\"opacity\":0.4[,}]").findAll(written).count())
        val again = read(written).landscape
        assertEquals(0.4f, again.applyTo(defaultLayout(true)).first { it.id == ControlId.DPAD }.opacity!!, 0f)
        assertTrue("the newer build's field stays", written.contains("\"future\":7"))
    }

    @Test fun anOpacityOutOfRangeIsHeldWhenApplied() {
        val layout = OrientationLayoutDto(listOf(ControlLayoutDto("A", 0.5f, 0.5f, opacity = 0.01f)))
        assertEquals(ControlOpacity.MIN, layout.applyTo(defaultLayout(true)).first { it.id == ControlId.A }.opacity!!, 0f)
    }

    private fun JsonElement.withoutNulls(vararg keys: String): JsonElement = when (this) {
        is JsonObject -> JsonObject(filterNot { it.key in keys && it.value == JsonNull }.mapValues { it.value.withoutNulls(*keys) })
        is JsonArray -> JsonArray(map { it.withoutNulls(*keys) })
        else -> this
    }
}
