package xendroid.compose.core

import android.content.Context
import android.content.SharedPreferences
import androidx.core.content.edit

/**
 * Whether the in-game notice before the phone slows down for heat is shown (Settings -> Interface:
 * Heat warning). On by default; turning it off is meant for devices whose thermal readings are
 * wrong, so the option asks first. Kept with the app's other looks in "ui_look".
 */
object HeatWarningPrefs {
    private const val PREFS = "ui_look"
    private const val KEY = "heat_warning"

    fun prefs(context: Context): SharedPreferences =
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    fun enabled(context: Context): Boolean = prefs(context).getBoolean(KEY, true)

    fun setEnabled(context: Context, enabled: Boolean) {
        prefs(context).edit { putBoolean(KEY, enabled) }
    }
}
