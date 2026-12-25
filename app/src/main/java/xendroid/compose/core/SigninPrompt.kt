package xendroid.compose.core

/**
 * #281: the core's "who plays on controller N?" (xenia/ui/host_signin.h). It comes as a message box with English
 * texts, and its flags say what each button is, for the panel to write it in the player's language. The buttons
 * keep their order: an option is answered by its index.
 */
class SigninPrompt private constructor(
    /** The controller asked, from 0. */
    val user: Int,
    val options: List<Option>,
) {
    enum class Kind { PROFILE, NEW_PROFILE, CANCEL }

    /** [heldBy]: the controller, from 0, that plays with this profile now and loses it to [user] if it is chosen. */
    data class Option(val kind: Kind, val gamertag: String = "", val heldBy: Int? = null)

    /** What B and Back answer. */
    val cancel: Int get() = options.lastIndex

    companion object {
        private const val FLAG = 1 shl 27
        private const val NEW_PROFILE_FLAG = 1 shl 26
        private const val HELD_COUNT_SHIFT = 2
        private const val HELD_BY_SHIFT = 4
        private const val USER_MASK = 3

        /** For the name of the new profile too, which comes as a text request. No title's own request has it. */
        fun isSignin(flags: Int): Boolean = flags and FLAG != 0

        /** Null for a message box of the game. */
        fun from(flags: Int, buttons: Array<String>?): SigninPrompt? {
            if (!isSignin(flags) || buttons == null) return null
            val fixed = if (flags and NEW_PROFILE_FLAG != 0) listOf(Option(Kind.NEW_PROFILE), Option(Kind.CANCEL)) else listOf(Option(Kind.CANCEL))
            val profiles = buttons.size - fixed.size
            // The profiles that play on another controller are the last ones.
            val free = profiles - ((flags shr HELD_COUNT_SHIFT) and USER_MASK)
            if (free < 0) return null
            return SigninPrompt(
                user = flags and USER_MASK,
                options = List(profiles) { i ->
                    Option(Kind.PROFILE, buttons[i], if (i < free) null else (flags shr (HELD_BY_SHIFT + 2 * (i - free))) and USER_MASK)
                } + fixed,
            )
        }
    }
}
