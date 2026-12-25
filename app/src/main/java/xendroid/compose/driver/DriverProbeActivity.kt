package xendroid.compose.driver

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.graphics.SurfaceTexture
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.Process
import android.util.Log
import android.view.Surface
import android.view.TextureView
import androidx.activity.ComponentActivity
import androidx.activity.addCallback
import androidx.activity.result.contract.ActivityResultContract
import java.io.File
import java.util.concurrent.Executors
import xendroid.compose.core.EmulatorRuntime

/**
 * Isolated `:driver_probe` process check for imported or downloaded custom `.zip` Vulkan drivers
 * (Turnip on Adreno, PanVK on Arm Mali/Immortalis, ExynosTools on Samsung Xclipse).
 *
 * Loading an incompatible or damaged Vulkan ICD directly in the main process or `:emu` can trigger
 * an unrecoverable native `SIGSEGV` / `SIGABRT` inside `dlopen`, `vkCreateInstance`, or
 * `vkCreateDevice`. Running that handshake inside `:driver_probe` guarantees that a crash dies
 * harmlessly in the child process (`RESULT_CANCELED`), keeping the UI alive and preventing a
 * broken driver from ever being persisted as the active `vulkan_lib_path`.
 */
class DriverProbeActivity : ComponentActivity() {

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val path = intent?.getStringExtra(EXTRA_DRIVER_PATH).orEmpty()
        val root = runCatching { xendroid.compose.Application.get_custom_driver_dir() }.getOrNull()
        if (path.isBlank() || !isAllowedDriverFile(path, root)) {
            finishWithResult(ProbeOutcome.Failed("Driver library is outside the verified driver store"))
            return
        }
        // The screen asks for the direct route (Arm Mali with the option on); only then is the GPU read.
        val direct = intent?.getBooleanExtra(EXTRA_DIRECT, false) == true
        if (direct && DirectDriverProbe.applies(CustomDrivers.vendorFamily, direct)) {
            probeWithWindow(path)
        } else {
            finishWithResult(probeWithoutWindow(path))
        }
    }

    private fun probeWithoutWindow(path: String): ProbeOutcome =
        try {
            EmulatorRuntime.ensureLoaded()
            EmulatorRuntime.emulator?.setup_context(applicationContext)
            val nativeLibDir = applicationInfo?.nativeLibraryDir.orEmpty()
            val raw = nativeProbeVulkanDriver(path, nativeLibDir)
            parseNativeProbeReply(raw)
        } catch (t: Throwable) {
            ProbeOutcome.Failed(t.message ?: t.javaClass.simpleName)
        }

    private val handler = Handler(Looper.getMainLooper())
    private var driverStarted = false

    /** The frames of the driver go to a TextureView, which can tell what it shows. */
    private fun probeWithWindow(path: String) {
        // Armed before anything that can stall: whatever happens, the caller gets an answer.
        handler.postDelayed(
            { finishWithResult(ProbeOutcome.Failed("The driver did not answer in time")) },
            DRIVER_TIMEOUT_MS,
        )
        onBackPressedDispatcher.addCallback(this) {
            finishWithResult(ProbeOutcome.Failed("The driver check was cancelled"))
        }
        val view = TextureView(this)
        view.surfaceTextureListener = object : TextureView.SurfaceTextureListener {
            override fun onSurfaceTextureAvailable(texture: SurfaceTexture, width: Int, height: Int) =
                runDriver(path, view, texture)

            override fun onSurfaceTextureSizeChanged(texture: SurfaceTexture, width: Int, height: Int) = Unit

            // The queue behind it outlives it: the driver gets an error, not a freed window.
            override fun onSurfaceTextureDestroyed(texture: SurfaceTexture): Boolean = true

            override fun onSurfaceTextureUpdated(texture: SurfaceTexture) = Unit
        }
        setContentView(view)
    }

    private fun runDriver(path: String, view: TextureView, texture: SurfaceTexture) {
        // The view gets another texture when the app comes back from the background.
        if (driverStarted) return
        driverStarted = true
        val surface = Surface(texture)
        process.driverStarts()
        worker.execute {
            // The main thread has to stay free: it takes the frames that the driver waits to be taken.
            val reply = try {
                // A driver that takes this process down, or never answers, is left without a pass.
                check(DirectDriverApproval.revoke(File(path))) { "The old check of this driver can't be removed" }
                EmulatorRuntime.ensureLoaded()
                EmulatorRuntime.emulator?.setup_context(applicationContext)
                nativeProbeDirectDriver(path, applicationInfo?.nativeLibraryDir.orEmpty(), surface)
            } catch (t: Throwable) {
                "ERR|${t.message ?: t.javaClass.simpleName}"
            } finally {
                surface.release()
            }
            handler.post { confirmFrame(path, reply, view, FRAME_CHECKS) }
        }
    }

    /** The last frame may still be on its way to the view when the driver is done. */
    private fun confirmFrame(path: String, reply: String, view: TextureView, checksLeft: Int) {
        if (isFinishing || isDestroyed) return
        val shown = if (DirectDriverProbe.usedDirectRoute(reply)) centerColor(view) else null
        val outcome = DirectDriverProbe.conclude(reply, shown)
        if (outcome is ProbeOutcome.Failed && DirectDriverProbe.usedDirectRoute(reply) && checksLeft > 0) {
            handler.postDelayed({ confirmFrame(path, reply, view, checksLeft - 1) }, FRAME_CHECK_INTERVAL_MS)
            return
        }
        finishWithResult(DirectDriverProbe.record(outcome, reply, File(path)))
    }

    /** Null while the view has no frame: its bitmap is transparent then. */
    private fun centerColor(view: TextureView): Int? {
        val bitmap = view.getBitmap(16, 16) ?: return null
        val color = bitmap.getPixel(8, 8)
        bitmap.recycle()
        return color.takeIf { it ushr 24 != 0 }
    }

    override fun onDestroy() {
        handler.removeCallbacksAndMessages(null)
        super.onDestroy()
        // For an Activity that ends without a result of its own.
        process.activityDestroyed(isChangingConfigurations)
    }

    private fun finishWithResult(outcome: ProbeOutcome) {
        if (isFinishing) return
        val data = Intent().apply {
            // The caller only takes the answer to what it asked.
            putExtra(EXTRA_DRIVER_PATH, intent?.getStringExtra(EXTRA_DRIVER_PATH))
            putExtra(EXTRA_DIRECT, intent?.getBooleanExtra(EXTRA_DIRECT, false) == true)
            putExtra(EXTRA_PROBE_OK, outcome is ProbeOutcome.Passed)
            when (outcome) {
                is ProbeOutcome.Passed -> {
                    putExtra(EXTRA_DEVICE_NAME, outcome.deviceName)
                    putExtra(EXTRA_API_VERSION, outcome.apiVersion)
                    putExtra(EXTRA_WITHOUT_LOADER, outcome.withoutLoader)
                }
                is ProbeOutcome.Failed -> {
                    putExtra(EXTRA_ERROR_REASON, outcome.reason)
                }
            }
        }
        process.handOver {
            setResult(Activity.RESULT_OK, data)
            finish()
            overridePendingTransition(0, 0)
        }
    }

    sealed interface ProbeOutcome {
        /** [withoutLoader]: the driver ran by the direct route, and its pass is a file ([DirectDriverApproval]). */
        data class Passed(val deviceName: String, val apiVersion: String, val withoutLoader: Boolean = false) : ProbeOutcome
        data class Failed(val reason: String) : ProbeOutcome
    }

    /** [direct]: check the route without the loader too (Arm Mali with `vulkan_mali_direct_icd`). */
    data class ProbeRequest(val driverPath: String, val direct: Boolean = false)

    /** [request]: what was checked; null when the process ended before it could say. */
    data class ProbeReply(val request: ProbeRequest?, val outcome: ProbeOutcome)

    class Contract : ActivityResultContract<ProbeRequest, ProbeReply>() {
        override fun createIntent(context: Context, input: ProbeRequest): Intent =
            Intent(context, DriverProbeActivity::class.java)
                .putExtra(EXTRA_DRIVER_PATH, input.driverPath)
                .putExtra(EXTRA_DIRECT, input.direct)

        override fun parseResult(resultCode: Int, intent: Intent?): ProbeReply {
            val path = intent?.getStringExtra(EXTRA_DRIVER_PATH)
            if (resultCode != Activity.RESULT_OK || intent == null || path == null) {
                return ProbeReply(null,
                    ProbeOutcome.Failed("Driver crashed during isolated Vulkan probe (vkCreateInstance/vkCreateDevice)"))
            }
            val outcome = if (intent.getBooleanExtra(EXTRA_PROBE_OK, false)) {
                ProbeOutcome.Passed(
                    deviceName = intent.getStringExtra(EXTRA_DEVICE_NAME).orEmpty().ifBlank { "Vulkan GPU" },
                    apiVersion = intent.getStringExtra(EXTRA_API_VERSION).orEmpty().ifBlank { "1.0" },
                    withoutLoader = intent.getBooleanExtra(EXTRA_WITHOUT_LOADER, false),
                )
            } else {
                ProbeOutcome.Failed(
                    intent.getStringExtra(EXTRA_ERROR_REASON).orEmpty().ifBlank { "Vulkan device creation failed" }
                )
            }
            return ProbeReply(ProbeRequest(path, intent.getBooleanExtra(EXTRA_DIRECT, false)), outcome)
        }
    }

    companion object {
        const val EXTRA_DRIVER_PATH = "driver_path"
        const val EXTRA_DIRECT = "direct_route"
        const val EXTRA_PROBE_OK = "probe_ok"
        const val EXTRA_DEVICE_NAME = "device_name"
        const val EXTRA_API_VERSION = "api_version"
        const val EXTRA_WITHOUT_LOADER = "without_loader"
        const val EXTRA_ERROR_REASON = "error_reason"

        /** Pure check: only `.so` files installed inside the app's private `driver/` root may be probed. */
        fun isAllowedDriverFile(path: String, driverRoot: File?): Boolean {
            if (driverRoot == null || !path.endsWith(".so")) return false
            return runCatching {
                val target = File(path).canonicalFile
                val base = driverRoot.canonicalFile
                target.isFile && target.toPath().startsWith(base.toPath()) && target != base
            }.getOrDefault(false)
        }

        /** Pure parser for `"OK|<deviceName>|<apiVersion>"` or `"ERR|<reason>"` from JNI. The former
         *  may have a 4th field ([DirectDriverProbe.DIRECT]). */
        fun parseNativeProbeReply(raw: String?): ProbeOutcome {
            if (raw.isNullOrBlank()) return ProbeOutcome.Failed("Empty response from native Vulkan probe")
            val parts = raw.split('|', limit = 4)
            return when (parts.firstOrNull()) {
                "OK" -> ProbeOutcome.Passed(
                    deviceName = parts.getOrNull(1)?.trim().orEmpty().ifEmpty { "Vulkan GPU" },
                    apiVersion = parts.getOrNull(2)?.trim().orEmpty().ifEmpty { "1.0" },
                    withoutLoader = DirectDriverProbe.usedDirectRoute(raw),
                )
                "ERR" -> ProbeOutcome.Failed(
                    parts.getOrNull(1)?.trim().orEmpty().ifEmpty { "Vulkan probe failed" }
                )
                else -> ProbeOutcome.Failed(raw.take(200))
            }
        }

        private const val DRIVER_TIMEOUT_MS = 20_000L
        private const val FRAME_CHECKS = 20
        private const val FRAME_CHECK_INTERVAL_MS = 50L

        /** One for the process: a check restarted by a rotation waits for the one before it. */
        private val worker = Executors.newSingleThreadExecutor { Thread(it, "driver-probe") }
        private val process = ProbeProcess { Process.killProcess(Process.myPid()) }

        @JvmStatic
        private external fun nativeProbeVulkanDriver(driverPath: String, nativeLibDir: String): String

        /** [nativeProbeVulkanDriver] with `vulkan_mali_direct_icd` on. When the driver was opened
         *  without the loader, it also draws on [surface] and answers with [DirectDriverProbe.DIRECT]. */
        @JvmStatic
        private external fun nativeProbeDirectDriver(
            driverPath: String,
            nativeLibDir: String,
            surface: Surface,
        ): String
    }
}
