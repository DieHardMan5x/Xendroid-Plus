package xendroid.compose.ui.ingame

/** Known reasons for a game not to open, each with a one-tap fix on the failure screen. */
enum class BootTrapId { STOCK_ADRENO, CUSTOM_DRIVER, HIGH_RESOLUTION, SHADER_CACHE, PATCHES, OVERRIDES }

data class BootEvidence(
    val kind: LaunchFailure.Kind,
    val log: List<String> = emptyList(),          // last lines of xe.log, newest last
    val lowMemoryKill: Boolean = false,           // Android killed the process for memory
    val nativeCrash: Boolean = false,             // the process died with a signal
    val firstFrameShown: Boolean = false,
    val adrenoGpu: Boolean = false,
    val customDriver: Boolean = false,            // the driver used was installed by the user
    val resolutionScaleX: Int = 1,
    val resolutionScaleY: Int = 1,
    val shaderCacheBytes: Long = 0,
    val driverChangedSinceCache: Boolean = false,
    val activePatches: Int = 0,
    val conflictingOverrides: Int = 0,            // game settings against the recommended profile
)

/** [direct]: the log or the failure kind names the cause; otherwise only the circumstances fit. */
data class BootTrap(val id: BootTrapId, val direct: Boolean)

object BootTrapAnalyzer {
    // The patterns follow the core's XELOGE texts. They are narrow on purpose: cvar help
    // and ZeroFG's own second device also mention a lost device.
    private val deviceLost = Regex(
        "VK_ERROR_DEVICE_LOST (- GPU crashed|on Submit Worker)" +
            "|device lost observed in submission-check" +
            "|Host GPU device lost|Graphics device lost" +
            "|\\[GPU_DEVICE_LOST_REPORT]|GPU_DEVICE_LOST: no command processor" +
            "|the device has been lost" +
            "|DEVICE_LOST (polling fence|waiting on final submission)" +
            // vk::to_string spelling: fence waits, the presenter's submit.
            "|ErrorDeviceLost" +
            "|VkResult: -4 \\(" +
            "|VK_EXT_device_fault:",
    )

    // Descriptor pools are left out: they run out without the GPU being out of memory.
    private val outOfMemory = Regex(
        "VulkanPresenter: VK_ERROR_OUT_OF_DEVICE_MEMORY" +
            "|ErrorOutOfDeviceMemory" +
            "|VkResult: -2 \\(" +
            "|Failed to create graphics pipeline with .*result=-2\\)" +
            "|Shared memory: Failed to allocate (\\d+ MB of memory|sparse buffer memory)" +
            "|VulkanTextureCache: Failed to allocate (heap \\d+|the memory for the null)" +
            "|Failed to allocate \\d+ bytes of Vulkan upload buffer memory" +
            "|Failed to allocate (downscale buffer|FXAA source image) memory" +
            "|Failed to create a \\d+x\\d+ \\d+xMSAA \\S+ render target" +
            "|Failed to commit scaled resolve memory" +
            "|Failed to ensure scaled memory",
    )

    // ZeroFG runs a second device and optional paths are retried: neither stops the game.
    private val sideFailure = Regex("ZeroFG|D24S8PrecisionProbe|optional")

    // The dense buffer logs an error and then recovers with a sparse one.
    private const val DENSE_FALLBACK = "falling back to sparse device-local buffer"
    private val denseFailure = Regex("Shared memory: Failed to allocate \\d+ MB of memory")
    private const val SHARED_MEMORY_DEAD = "Failed to initialize shared memory"

    private val shaderFailure = Regex(
        "Shader [0-9A-F]{16} translation failed" +
            "|Failed to translate (the (vertex|pixel) shader|shaders for pipeline)" +
            "|ConfigurePipeline failed" +
            "|Failed to initialize the graphics pipeline cache" +
            "|Failed to (create|get|rewrite) .*([Pp]ipeline|shader)",
    )

    // Failures the core works around: the game goes on without the feature.
    private val optionalPipeline = Regex(
        "ZeroFG|optional|lazy-create|placeholder|interpreter|in-pass|pre-rotation" +
            "|create pipeline cache|coalesced|into the image|straight into images" +
            "|tessellation will not be available|descriptor|render backend (render pass|framebuffer)",
    )

    fun analyze(evidence: BootEvidence): List<BootTrap> = with(evidence) {
        // The game's data is held elsewhere: none of the fixes would help.
        if (kind == LaunchFailure.Kind.BUSY || kind == LaunchFailure.Kind.RECOVERY) return emptyList()

        val lost = log.any { deviceLost.containsMatchIn(it) && !sideFailure.containsMatchIn(it) }
        val recovered = log.any { DENSE_FALLBACK in it } && log.none { SHARED_MEMORY_DEAD in it }
        val memory = log.any {
            outOfMemory.containsMatchIn(it) && !sideFailure.containsMatchIn(it) &&
                !(recovered && denseFailure.containsMatchIn(it))
        }
        val shader = log.any { shaderFailure.containsMatchIn(it) && !optionalPipeline.containsMatchIn(it) }
        val gpuFailure = lost || memory || shader

        val traps = mutableListOf<BootTrap>()
        fun add(id: BootTrapId, applies: Boolean, direct: Boolean) {
            if (applies) traps += BootTrap(id, direct)
        }
        add(
            BootTrapId.STOCK_ADRENO,
            adrenoGpu && !customDriver && (kind == LaunchFailure.Kind.CORE || gpuFailure),
            direct = gpuFailure,
        )
        add(
            BootTrapId.CUSTOM_DRIVER,
            customDriver && !firstFrameShown &&
                (kind == LaunchFailure.Kind.DRIVER || gpuFailure || nativeCrash),
            direct = kind == LaunchFailure.Kind.DRIVER || gpuFailure,
        )
        add(
            BootTrapId.HIGH_RESOLUTION,
            (resolutionScaleX > 1 || resolutionScaleY > 1) && (memory || lost || lowMemoryKill),
            direct = memory,
        )
        add(BootTrapId.SHADER_CACHE, shaderCacheBytes > 0 && (shader || driverChangedSinceCache), direct = shader)
        add(BootTrapId.PATCHES, activePatches > 0 && !firstFrameShown, direct = false)
        add(BootTrapId.OVERRIDES, conflictingOverrides > 0, direct = false)

        // Added in enum order, and the sort is stable.
        traps.sortedByDescending { it.direct }
    }
}

/**
 * The traps the failure screen shows: those with a fix it can run, two at most (one sentence and
 * one button each). Locked game data ([LaunchFailure.Kind.BUSY], RECOVERY) shows none.
 */
fun offeredTraps(kind: LaunchFailure.Kind, traps: List<BootTrap>, fixable: Set<BootTrapId>): List<BootTrap> =
    if (kind == LaunchFailure.Kind.BUSY || kind == LaunchFailure.Kind.RECOVERY) emptyList()
    else traps.filter { it.id in fixable }.take(2)
