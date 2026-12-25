package xendroid.compose.ui

import java.io.File
import javax.xml.parsers.DocumentBuilderFactory
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.w3c.dom.Element

/**
 * U02: every language has every text, with the same placeholders, so switching the phone to
 * Portuguese never shows a missing string or crashes a String.format.
 */
class StringResourcesTest {
    private val res = listOf(File("src/main/res"), File("app/src/main/res")).first { it.isDirectory }

    /** Every strings*.xml of [dir]: the redesign keeps its texts in strings_xd.xml. */
    private fun files(dir: String): List<File> =
        File(res, dir).listFiles { f -> f.name.startsWith("strings") && f.name.endsWith(".xml") }.orEmpty().sortedBy { it.name }

    private fun strings(dir: String): Map<String, Pair<String, Boolean>> = files(dir).flatMap { file ->
        val doc = DocumentBuilderFactory.newInstance().newDocumentBuilder().parse(file)
        val nodes = doc.getElementsByTagName("string")
        (0 until nodes.length).map { i ->
            val node = nodes.item(i) as Element
            node.getAttribute("name") to (node.textContent to (node.getAttribute("formatted") != "false"))
        }
    }.toMap()

    /** Plural name to its items by quantity ("one", "other"…). */
    private fun plurals(dir: String): Map<String, Map<String, String>> = files(dir).flatMap { file ->
        val doc = DocumentBuilderFactory.newInstance().newDocumentBuilder().parse(file)
        val nodes = doc.getElementsByTagName("plurals")
        (0 until nodes.length).map { i ->
            val node = nodes.item(i) as Element
            val items = node.getElementsByTagName("item")
            node.getAttribute("name") to (0 until items.length).associate { j ->
                val item = items.item(j) as Element
                item.getAttribute("quantity") to item.textContent
            }
        }
    }.toMap()

    private val placeholder = Regex("%(\\d+\\$)?[-#+ 0,(]*\\d*(\\.\\d+)?[sdfxXc%]")

    private fun placeholders(text: String) = placeholder.findAll(text).map { it.value }.sorted().toList()

    @Test fun portugueseHasEveryTextWithTheSamePlaceholders() {
        val english = strings("values")
        val portuguese = strings("values-pt-rBR")
        assertEquals(english.keys, portuguese.keys)
        for ((name, en) in english) {
            val pt = portuguese.getValue(name)
            assertTrue("$name is empty", en.first.isNotBlank() && pt.first.isNotBlank())
            assertEquals("$name: formatted", en.second, pt.second)
            if (en.second) assertEquals("$name: placeholders", placeholders(en.first), placeholders(pt.first))
        }
    }

    @Test fun formattedTextsUsePositionalPlaceholdersAndEscapes() {
        for (dir in listOf("values", "values-pt-rBR")) {
            for ((name, value) in strings(dir)) {
                val (text, formatted) = value
                if (!formatted) continue
                val found = placeholders(text).filter { it != "%%" }
                // Several arguments must say which is which, or a translation cannot reorder them.
                if (found.size > 1) assertTrue("$dir/$name: use %1\$s, %2\$s…", found.all { it.contains('$') })
                // A lone % that is not a placeholder breaks String.format at run time.
                val stray = text.replace(placeholder, "")
                assertTrue("$dir/$name has a stray %", !stray.contains('%'))
                assertTrue("$dir/$name has an unescaped apostrophe", !Regex("(?<!\\\\)'").containsMatchIn(text))
            }
        }
    }

    /** aapt drops spaces at either end of a text, so a separator there silently disappears. */
    @Test fun noTextStartsOrEndsWithASpace() {
        for (dir in listOf("values", "values-pt-rBR")) {
            for ((name, value) in strings(dir)) {
                assertTrue("$dir/$name starts or ends with a space", value.first == value.first.trim())
            }
        }
    }

    /** aapt folds a line break typed inside a text into a space; a new line is written \n. */
    @Test fun noTextHasARawLineBreak() {
        for (dir in listOf("values", "values-pt-rBR")) {
            for ((name, value) in strings(dir)) {
                assertTrue("$dir/$name has a raw line break (write \\n)", !value.first.contains('\n'))
            }
        }
    }

    /** U02: a count's word agrees with it in both languages ("1 game", "2 games"); every form
     *  has the same placeholders, so whatever form Android picks formats the same arguments. */
    @Test fun pluralsHaveTheFormsEachLanguageNeeds() {
        val english = plurals("values")
        val portuguese = plurals("values-pt-rBR")
        assertTrue("there are plurals", english.isNotEmpty())
        assertEquals(english.keys, portuguese.keys)
        for ((name, forms) in english) {
            val pt = portuguese.getValue(name)
            assertTrue("$name: en needs one and other", forms.keys.containsAll(listOf("one", "other")))
            assertTrue("$name: pt-BR needs one and other", pt.keys.containsAll(listOf("one", "other")))
            // "many" is a form only Portuguese has (millions); every other quantity exists in both.
            assertEquals("$name: quantities", forms.keys - "many", pt.keys - "many")
            val expected = placeholders(forms.getValue("other"))
            for ((dir, items) in listOf("values" to forms, "values-pt-rBR" to pt)) {
                for ((quantity, text) in items) {
                    val where = "$dir/$name[$quantity]"
                    assertTrue("$where is empty", text.isNotBlank())
                    assertEquals("$where: placeholders", expected, placeholders(text))
                    if (expected.size > 1) assertTrue("$where: use %1\$s, %2\$s…", expected.all { it.contains('$') })
                    assertTrue("$where has a stray %", !text.replace(placeholder, "").contains('%'))
                    assertTrue("$where has an unescaped apostrophe", !Regex("(?<!\\\\)'").containsMatchIn(text))
                    assertTrue("$where starts or ends with a space", text == text.trim())
                    assertTrue("$where has a raw line break", !text.contains('\n'))
                }
            }
        }
    }

    /** The screens of the online, patches, backup, touch and content work: no text typed in Kotlin. */
    private val screens = listOf(
        "gamepad/GamepadEditorScreen.kt", "gamepad/GamepadOverlay.kt", "gamepad/LayoutPresetsDialog.kt",
        "ui/content/ContentScreen.kt", "ui/controllertest/ControllerTestScreen.kt", "ui/design/XdCover.kt",
        "ui/game/GameCards.kt", "ui/game/GameScreen.kt", "ui/ingame/InGameGuide.kt", "ui/ingame/InGameMenu.kt",
        "ui/ingame/InGameMultiplayerOverlay.kt", "ui/ingame/InGamePatchesOverlay.kt",
        "ui/ingame/LaunchFailureScreen.kt", "ui/ingame/QuickDeck.kt", "ui/library/GameLibraryScreen.kt",
        "ui/library/LibraryController.kt", "ui/library/LibraryTouch.kt", "ui/multiplayer/InviteSheet.kt",
        "ui/multiplayer/LiveRoomsTab.kt", "ui/multiplayer/MultiplayerScreen.kt",
        "ui/multiplayer/MultiplayerTabs.kt", "ui/multiplayer/NetworkSwitches.kt", "ui/multiplayer/NetworkTab.kt",
        "ui/multiplayer/SystemLinkTab.kt", "ui/patches/GamePatchesScreen.kt", "ui/patches/XdPatchesList.kt",
        "ui/profile/ProfilesScreen.kt", "ui/saves/GameBackupUi.kt", "ui/saves/SaveManagerScreen.kt",
        "ui/x360/X360Dashboard.kt", "ui/x360/X360GameDetail.kt", "ui/x360/X360GamesView.kt",
        "ui/x360/X360Guide.kt", "ui/x360/X360Pages.kt", "ui/x360/X360ProfilePicker.kt",
        "ui/x360/X360SignIn.kt", "ui/x360/X360SignedIn.kt",
    )

    /** Acronyms, product names and units that read the same in both languages. */
    private val sameInEveryLanguage = setOf(
        "Auto", "P2P", "LAN", "Relay", "P2P / Live", "Xbox Live", "NAT", "Title ID", "LB/RB", "LT/RT", "DLC", "FPS", "ms",
        // The default gamertag.
        "XenPlayer",
    )

    /** Ids the scanner cannot tell from text: section, option, key and semantics names. */
    private val ids = mapOf(
        "ui/game/GameScreen.kt" to setOf("play", "launch", "quick", "set", "perf", "cont", "data", "compat"),
        "ui/library/GameLibraryScreen.kt" to setOf("Vulkan|vulkan_lib_path"),
        "ui/multiplayer/SystemLinkTab.kt" to setOf("auto", "lan", "relay"),
        "ui/x360/X360Dashboard.kt" to setOf("x360-view"),
        "ui/x360/X360Pages.kt" to setOf("search:none", "social:me"),
    )

    @Test fun screensTakeTheirTextFromResources() {
        val sources = File(res, "../java/xendroid/compose")
        val found = screens.flatMap { name ->
            val file = File(sources, name)
            assertTrue("$name moved: update the list", file.isFile)
            HardcodedText(file.readText()).find()
                .filter { it.second !in sameInEveryLanguage && it.second !in ids[name].orEmpty() }
                .map { "$name:${it.first} \"${it.second}\"" }
        }
        assertEquals("texts typed in Kotlin (put them in strings_*.xml)", "", found.joinToString("\n"))
    }

    @Test fun theScannerSeesTextsInCallsAndIgnoresIds() {
        val code = """
            @Composable fun A(on: Boolean) {
                // Text("in a comment")
                Text("Hello there")
                Text(text = if (on) "Turned on" else stringResource(R.string.off))
                XdKv(rows = listOfNotNull(ip?.let { "Virtual IP" to it }, "Live" to "${'$'}{if (on) "Online" else state} now"))
                XdCard(title = "Card ${'$'}name") {}
                val title = "Assigned"
                Text("%04X · ${'$'}{peer.name} \\n".format(1), maxLines = 1)
                Text(json.text("description"), modifier = Modifier.testTag(tag("row")))
                XdButton(stringResource(R.string.ok), onClick = { open("all") })
                animateFloatAsState(1f, label = "menuRow")
                setPrimaryClip(ClipData.newPlainText("XenDroid", token))
            }
        """.trimIndent()
        assertEquals(
            listOf("Hello there", "Turned on", "Virtual IP", "Live", "Online", "now", "Card", "Assigned"),
            HardcodedText(code).find().map { it.second },
        )
    }

    @Test fun theAppDeclaresTheLanguagesItShips() {
        val config = File(res, "xml/locales_config.xml").readText()
        assertTrue(config.contains("android:name=\"en\"") && config.contains("android:name=\"pt-BR\""))
        assertTrue(File(res, "values-pt-rBR/strings.xml").isFile)
    }
}

/**
 * A small reading of Kotlin source that finds the words typed into a screen: string literals passed
 * to a composable that draws text (directly or through lists, `let` and `if`), or named `title =`.
 * Comments, ids of other calls and click handlers do not count.
 */
private class HardcodedText(private val code: String) {
    private class Frame(val call: String?, var argument: String? = null)

    private val frames = ArrayList<Frame>()
    private val tokens = ArrayList<String>()
    private val found = ArrayList<Pair<Int, String>>()
    private var at = 0

    /** Line number and words of each literal, in source order. */
    fun find(): List<Pair<Int, String>> {
        scan(stopAtBrace = false)
        return found.sortedBy { it.first }
    }

    private fun scan(stopAtBrace: Boolean) {
        var braces = 0
        while (at < code.length) {
            val ch = code[at]
            when {
                code.startsWith("//", at) -> at = code.indexOf('\n', at).let { if (it < 0) code.length else it }
                code.startsWith("/*", at) -> at = code.indexOf("*/", at + 2).let { if (it < 0) code.length else it + 2 }
                code.startsWith("\"\"\"", at) -> at = code.indexOf("\"\"\"", at + 3).let { if (it < 0) code.length else it + 3 }
                ch == '"' -> literal()
                ch == '\'' -> {
                    at += if (code.getOrNull(at + 1) == '\\') 3 else 2
                    while (at < code.length && code[at - 1] != '\'') at++
                }
                ch.isLetter() || ch == '_' -> {
                    val start = at
                    while (at < code.length && (code[at].isLetterOrDigit() || code[at] == '_')) at++
                    tokens += code.substring(start, at)
                }
                else -> {
                    at++
                    if (ch.isWhitespace()) continue
                    when (ch) {
                        '(', '[' -> frames += Frame(tokens.lastOrNull()?.takeIf { ch == '(' && isName(it) && it !in keywords })
                        '{' -> {
                            braces++
                            frames += Frame(null)
                        }
                        ')', ']' -> frames.removeLastOrNull()
                        '}' -> {
                            if (stopAtBrace && braces == 0) return
                            braces--
                            frames.removeLastOrNull()
                        }
                        ',' -> frames.lastOrNull()?.argument = null
                        '=' -> if (code.getOrNull(at) != '=' && code.getOrNull(at - 2) !in listOf('=', '!', '<', '>')) {
                            val before = tokens.getOrNull(tokens.size - 2)
                            if (before == "(" || before == ",") frames.lastOrNull()?.argument = tokens.last()
                        }
                    }
                    tokens += ch.toString()
                }
            }
        }
    }

    private fun literal() {
        val line = 1 + code.substring(0, at).count { it == '\n' }
        val assignedTitle = tokens.takeLast(2) == listOf("title", "=")
        val shown = assignedTitle || isShown()
        val text = StringBuilder()
        at++
        while (at < code.length && code[at] != '"') {
            when {
                code[at] == '\\' -> {
                    at += if (code.getOrNull(at + 1) == 'u') 6 else 2
                    text.append(' ')
                }
                code.startsWith("\${", at) -> {
                    at += 2
                    scan(stopAtBrace = true)
                    text.append(' ')
                }
                code[at] == '$' && code.getOrNull(at + 1)?.isLetter() == true -> {
                    at++
                    while (at < code.length && (code[at].isLetterOrDigit() || code[at] == '_')) at++
                    text.append(' ')
                }
                else -> text.append(code[at++])
            }
        }
        at++
        tokens += "\"\""
        val words = text.toString().replace(format, " ").trim { !it.isLetter() }
        if (shown && word.containsMatchIn(words)) found += line to words
    }

    /** Walks out from the literal to the first call that is not just carrying it along. */
    private fun isShown(): Boolean {
        for (frame in frames.asReversed()) {
            val argument = frame.argument
            if (argument != null && argument.startsWith("on") && argument.getOrNull(2)?.isUpperCase() == true) return false
            if (argument in textArguments && frame.call?.startsWith("animate") != true) return true
            val call = frame.call ?: continue
            if (call in carriers) continue
            return call in textCalls || call.startsWith("Xd") || call.startsWith("X360")
        }
        return false
    }

    private fun isName(token: String) = token.first().isLetter() || token.first() == '_'

    private companion object {
        val keywords = setOf("if", "when", "for", "while")
        val carriers = setOf(
            "listOf", "listOfNotNull", "mapOf", "Pair", "let", "also", "run", "takeIf", "to", "format",
            "joinToString", "ifBlank", "ifEmpty", "plus", "uppercase",
        )
        val textCalls = setOf("Text", "BasicText", "GuideHint", "CHints", "makeText", "show")
        val textArguments = setOf("title", "subtitle", "text", "label", "placeholder", "message", "contentDescription")
        val format = Regex("%(\\d+\\$)?[-#+ 0,(]*\\d*(\\.\\d+)?[sdfxXc%]")
        val word = Regex("\\p{L}{2,}")
    }
}
