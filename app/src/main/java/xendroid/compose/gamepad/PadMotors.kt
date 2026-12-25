package xendroid.compose.gamepad

import android.content.Context
import android.os.Build
import android.os.CombinedVibration
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager
import android.view.InputDevice

/**
 * Which motor a controller rumbles with. A pad on a cable or Bluetooth has its own, which Android
 * lists on the controller. The pad built into a handheld (the Odin) lists none: it rumbles through
 * the handheld's vibration motor, the one the player feels in the grips. A pad the app cannot tell
 * is built in can be set by the player to use it too.
 */
object PadMotors {
    const val PREFS = "pad_motors"
    private const val BORROW_KEY = "borrow"

    /** The key a controller is known by: its Android descriptor. */
    fun keyOf(device: InputDevice): String = device.descriptor ?: "device:${device.id}"

    /** The motor Android lists on the controller itself, or null. */
    fun own(device: InputDevice): Vibrator? = runCatching {
        if (Build.VERSION.SDK_INT >= 31) device.vibratorManager.takeIf { it.vibratorIds.isNotEmpty() }?.defaultVibrator
        else @Suppress("DEPRECATION") device.vibrator.takeIf { it.hasVibrator() }
    }.getOrNull()

    /** The handheld's own vibration motor, or null when it has none (a TV, say). */
    fun handheld(context: Context): Vibrator? = runCatching {
        val app = context.applicationContext
        if (Build.VERSION.SDK_INT >= 31) (app.getSystemService(Context.VIBRATOR_MANAGER_SERVICE) as VibratorManager).defaultVibrator
        else @Suppress("DEPRECATION") (app.getSystemService(Context.VIBRATOR_SERVICE) as Vibrator)
    }.getOrNull()?.takeIf { it.hasVibrator() }

    /** True for a pad that is part of the handheld itself, not on a cable or Bluetooth. */
    fun isBuiltIn(device: InputDevice): Boolean {
        if (device.isVirtual) return false
        if (Build.VERSION.SDK_INT >= 29 && !device.isExternal) return true
        // Some handhelds list their pad as external; it is then named for the handheld.
        val name = squash(device.name.orEmpty())
        return listOf(Build.MANUFACTURER, Build.MODEL, Build.DEVICE).map(::squash).filter { it.length >= 3 }.any { name.contains(it) }
    }

    private fun squash(s: String): String = s.lowercase().filter { it.isLetterOrDigit() }

    private fun prefs(context: Context) = context.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    /** True when the player has this controller rumble through the handheld's motor. */
    fun isBorrowed(context: Context, key: String): Boolean = key in prefs(context).getStringSet(BORROW_KEY, null).orEmpty()

    fun setBorrowed(context: Context, key: String, on: Boolean) {
        val p = prefs(context)
        val next = p.getStringSet(BORROW_KEY, null).orEmpty().toMutableSet()
        if (on) next.add(key) else next.remove(key)
        p.edit().putStringSet(BORROW_KEY, next).apply()
    }

    /** Motors a test can move one by one: 2 when the pad lists its own pair, else 1 or none. */
    fun motorCount(context: Context, device: InputDevice): Int {
        if (Build.VERSION.SDK_INT >= 31 && own(device) != null) return device.vibratorManager.vibratorIds.size.coerceIn(1, 2)
        return if (vibratorOf(context, device) != null) 1 else 0
    }

    /** The pad's own pair: Android lists the heavy (left) motor first and the sharp one second. */
    fun vibrateSides(device: InputDevice, left: Int, right: Int, durationMs: Long) {
        if (Build.VERSION.SDK_INT < 31) return
        runCatching {
            val manager = device.vibratorManager
            val ids = manager.vibratorIds
            val moved = ids.take(2).zip(listOf(left, right)).filter { it.second > 0 }
            if (ids.size < 2 || moved.isEmpty()) return
            val combined = CombinedVibration.startParallel()
            for ((id, amplitude) in moved) {
                val effective = effectiveVibrationAmplitude(amplitude, manager.getVibrator(id).hasAmplitudeControl())
                combined.addVibrator(id, VibrationEffect.createOneShot(durationMs, effective))
            }
            manager.vibrate(combined.combine())
        }
    }

    /** The motor that moves [device]: its own, else (built in, or chosen by the player) the handheld's. */
    fun vibratorOf(context: Context, device: InputDevice): Vibrator? =
        own(device) ?: handheld(context)?.takeIf { isBuiltIn(device) || isBorrowed(context, keyOf(device)) }
}
