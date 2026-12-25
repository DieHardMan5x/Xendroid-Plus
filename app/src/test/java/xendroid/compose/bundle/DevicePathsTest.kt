package xendroid.compose.bundle

import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** The core's own sources: a new path setting there fails here, not on a phone that got another phone's folder. */
class DevicePathsTest {
    private val core = listOf(File("../emulator-core/src/main/cpp"), File("emulator-core/src/main/cpp")).first { it.isDirectory }

    /** Programs of their own, for a computer: their settings are not in the app. */
    private val tools = setOf("shader_compiler_main.cc", "ppc_testing_main.cc", "ppc_testing_native_main.cc", "trace_dump.cc",
        "vfs_dump.cc", "xex_metadata_main.cc", "api_scanner_main.cc", "host_glue.cc")

    private data class Setting(val type: String, val key: Pair<String, String>)

    private val settings: List<Setting> by lazy {
        val start = Regex("""^\s*DEFINE_(?:transient_)?(path|string)(?:_advanced)?\s*\(\s*(\w+)\s*,""", RegexOption.MULTILINE)
        core.walkTopDown().onEnter { it.name != "third_party" }
            .filter { it.isFile && it.extension in setOf("cc", "cpp", "h") && it.name !in tools }
            .flatMap { file ->
                val text = file.readText()
                start.findAll(text).map { Setting(it.groupValues[1], lastText(text, it.range.last + 1) to it.groupValues[2]) }
            }.toList()
    }

    /** The section is the last text of the macro call that goes on at [from]. */
    private fun lastText(source: String, from: Int): String {
        var depth = 1
        var at = from
        var last = ""
        while (depth > 0) {
            when (source[at]) {
                '(' -> depth++
                ')' -> depth--
                '"' -> {
                    val begin = ++at
                    while (source[at] != '"') at += if (source[at] == '\\') 2 else 1
                    last = source.substring(begin, at)
                }
            }
            at++
        }
        return last
    }

    @Test fun everyPathSettingOfTheCoreIsKnown() {
        val paths = settings.filter { it.type == "path" }.map { it.key }.toSet()
        assertTrue("$paths", paths.size >= 10 && ("Storage" to "content_root") in paths && ("GPU" to "dump_shaders") in paths)
        assertEquals(emptySet<Pair<String, String>>(), paths - DEVICE_PATHS.toSet())
    }

    @Test fun everyKnownPathIsASettingOfTheCoreUnderThatSection() {
        // Renamed in the core, still in older files.
        val old = setOf("General" to "notification_sound_path")
        assertTrue(DEVICE_PATHS.containsAll(old))
        assertEquals(emptySet<Pair<String, String>>(), DEVICE_PATHS.toSet() - old - settings.map { it.key }.toSet())
        assertEquals(DEVICE_PATHS.size, DEVICE_PATHS.toSet().size)
    }
}
