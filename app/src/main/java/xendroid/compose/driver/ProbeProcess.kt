package xendroid.compose.driver

/**
 * What the `:driver_probe` process has done, for when an Activity of the check is gone. Not kept by
 * the Activity: a driver call that never returns outlives it, and a driver opened without the loader
 * stays loaded after it returns. Only the end of the process gets rid of either.
 */
class ProbeProcess(private val kill: () -> Unit) {
    @Volatile private var openedDriver = false

    fun driverStarts() {
        openedDriver = true
    }

    /**
     * [give] hands the result to the system (`setResult` and `finish`). A process that opened a
     * driver ends right there, before it can pause: the screen is only resumed once the system saw
     * it gone, so its next check can't start here and die with this Activity's late onDestroy.
     */
    fun handOver(give: () -> Unit) {
        give()
        if (openedDriver) kill()
    }

    /** While configurations change the next Activity takes the check over. */
    fun activityDestroyed(changingConfigurations: Boolean) {
        if (openedDriver && !changingConfigurations) kill()
    }
}
