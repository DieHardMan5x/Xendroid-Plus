package xendroid.compose.core

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import xendroid.compose.core.SigninPrompt.Kind.CANCEL
import xendroid.compose.core.SigninPrompt.Kind.NEW_PROFILE
import xendroid.compose.core.SigninPrompt.Kind.PROFILE
import xendroid.compose.core.SigninPrompt.Option

/** #281: the flags are the ones v060_host_signin_test.cc gets from the core, number by number. */
class SigninPromptTest {

    @Test
    fun `the prompt of the second controller`() {
        val prompt = SigninPrompt.from(0x0C000005, arrayOf("Bia", "caio", "Ana", "New profile", "Cancel"))!!
        assertEquals(1, prompt.user)
        assertEquals(
            listOf(Option(PROFILE, "Bia"), Option(PROFILE, "caio"), Option(PROFILE, "Ana", heldBy = 0), Option(NEW_PROFILE), Option(CANCEL)),
            prompt.options,
        )
        // B and Back: what the core pre-selects is a profile.
        assertEquals(4, prompt.cancel)
    }

    @Test
    fun `two profiles are on other controllers`() {
        val prompt = SigninPrompt.from(0x0C00004A, arrayOf("caio", "Ana", "Bia", "New profile", "Cancel"))!!
        assertEquals(2, prompt.user)
        assertEquals(listOf(null, 0, 1, null, null), prompt.options.map { it.heldBy })
    }

    @Test
    fun `without a keyboard there is no new profile`() {
        val prompt = SigninPrompt.from(0x08000005, arrayOf("Bia", "caio", "Ana", "Cancel"))!!
        assertEquals(listOf(PROFILE, PROFILE, PROFILE, CANCEL), prompt.options.map { it.kind })
        assertEquals(3, prompt.cancel)
    }

    @Test
    fun `nobody has a profile yet`() {
        val prompt = SigninPrompt.from(0x0C000000, arrayOf("New profile", "Cancel"))!!
        assertEquals(0, prompt.user)
        assertEquals(listOf(Option(NEW_PROFILE), Option(CANCEL)), prompt.options)
    }

    @Test
    fun `a message box of the game is not the prompt`() {
        // The icons and options a title may pass, and none.
        for (flags in intArrayOf(0, 1, 2, 3, 0x1000, 0x10000, 0x30003)) {
            assertFalse(SigninPrompt.isSignin(flags))
            assertNull(SigninPrompt.from(flags, arrayOf("Yes", "No")))
        }
        assertTrue(SigninPrompt.isSignin(0x08000000))
    }

    @Test
    fun `a prompt that does not add up is shown as it comes`() {
        // Three profiles on other controllers, and buttons for one.
        assertNull(SigninPrompt.from(0x0C00000D, arrayOf("Ana", "New profile", "Cancel")))
        assertNull(SigninPrompt.from(0x0C000000, arrayOf("Cancel")))
        assertNull(SigninPrompt.from(0x08000000, emptyArray()))
        assertNull(SigninPrompt.from(0x08000000, null))
    }
}
