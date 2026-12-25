package xendroid.compose.ui.ingame

import org.junit.Assert.assertEquals
import org.junit.Test
import xendroid.compose.ui.ingame.BootTrapId.CUSTOM_DRIVER
import xendroid.compose.ui.ingame.BootTrapId.HIGH_RESOLUTION
import xendroid.compose.ui.ingame.BootTrapId.OVERRIDES
import xendroid.compose.ui.ingame.BootTrapId.PATCHES
import xendroid.compose.ui.ingame.BootTrapId.SHADER_CACHE
import xendroid.compose.ui.ingame.BootTrapId.STOCK_ADRENO
import xendroid.compose.ui.ingame.LaunchFailure.Kind

class BootTrapAnalyzerTest {
    private fun error(message: String) = "!> f:0000012 00001A2B $message"
    private fun warning(message: String) = "w> f:0000012 00001A2B $message"

    private val lostLine = error(
        "VK_ERROR_DEVICE_LOST - GPU crashed or hung. This may be caused by an invalid shader, " +
            "out-of-bounds memory access, or driver bug.")
    private val memoryLine = error("VulkanPresenter: VK_ERROR_OUT_OF_DEVICE_MEMORY")
    private val shaderLine = error(
        "Failed to create graphics pipeline with VS 0123456789ABCDEF, PS FEDCBA9876543210 " +
            "(tessellated=false, result=-13)")
    private val harmlessLine = "i> f:0000001 00001A2B Vulkan device: Adreno (TM) 740"

    private fun run(evidence: BootEvidence) = BootTrapAnalyzer.analyze(evidence)

    private fun trap(evidence: BootEvidence, id: BootTrapId) = run(evidence).firstOrNull { it.id == id }

    private fun assertDirect(id: BootTrapId, direct: Boolean, evidence: BootEvidence) =
        assertEquals(BootTrap(id, direct), trap(evidence, id))

    private fun assertAbsent(id: BootTrapId, evidence: BootEvidence) =
        assertEquals(null, trap(evidence, id))

    /** Which of the three GPU failures a line counts as, seen through the traps. */
    private fun classify(vararg log: String): Triple<Boolean, Boolean, Boolean> {
        val e = BootEvidence(Kind.OTHER, log.toList(), adrenoGpu = true, resolutionScaleX = 2, shaderCacheBytes = 1)
        val gpu = trap(e, STOCK_ADRENO) != null
        val memory = trap(e, HIGH_RESOLUTION)?.direct == true
        val shader = trap(e, SHADER_CACHE) != null
        return Triple(gpu, memory, shader)
    }

    @Test fun nothingToSayWithoutEvidence() {
        Kind.values().forEach { assertEquals(emptyList<BootTrap>(), run(BootEvidence(it))) }
    }

    @Test fun deviceLostLines() {
        listOf(
            lostLine,
            error("VK_ERROR_DEVICE_LOST on Submit Worker - GPU crashed or hung. WaitUntilSubmitted waiters awakened without deadlock."),
            error("VulkanCommandProcessor: device lost observed in submission-check - awaiting submission 5, current 6"),
            error("GraphicsSystem: Host GPU device lost (responsible=true); shutting down cleanly"),
            "[GPU_DEVICE_LOST_REPORT]",
            "x> f:0000012 00001A2B Graphics device lost (probably due to an internal error)",
            error("VulkanPresenter: VK_ERROR_DEVICE_LOST - GPU crashed or hung"),
            error("VulkanPresenter: Failed to acquire the swapchain image as the device has been lost"),
            error("VulkanGPUCompletionTimeline[gpu]: DEVICE_LOST polling fence for submission 7 (1 fences pending)"),
            error("VulkanGPUCompletionTimeline[gpu]: vkWaitForFences -> ErrorDeviceLost (awaited submission 7"),
            error("GPU Submit Worker: Failed to submit Vulkan command buffer - VkResult: -4 (0xFFFFFFFC), submission: 9"),
            error("VK_EXT_device_fault: \"page fault\" - 1 address(es), 0 vendor code(s)"),
        ).forEach { assertEquals(it, Triple(true, false, false), classify(it)) }
    }

    @Test fun outOfMemoryLines() {
        listOf(
            memoryLine,
            error("VulkanCommandProcessor: Failed to submit a Vulkan command buffer - VkResult: -2 (0xFFFFFFFE), submission: 3"),
            error("Shared memory: Failed to allocate 512 MB of memory for the Vulkan buffer"),
            error("Shared memory: Failed to allocate sparse buffer memory"),
            error("VulkanTextureCache: Failed to allocate heap 3: error -2"),
            error("Failed to allocate 4194304 bytes of Vulkan upload buffer memory"),
            error("VulkanCommandProcessor: Failed to allocate downscale buffer memory"),
            error("Failed to allocate FXAA source image memory"),
            error("Failed to create a 2560x1440 4xMSAA color render target with guest format 0 at EDRAM base 0"),
            error("Failed to commit scaled resolve memory for resolve dest at 0x1F000000"),
        ).forEach { assertEquals(it, Triple(true, true, false), classify(it)) }
    }

    @Test fun shaderAndPipelineLines() {
        listOf(
            shaderLine,
            error("Failed to create graphics pipeline with VS 0123456789ABCDEF (tessellated=false, result=-13)"),
            error("Failed to create Vulkan pipeline"),
            error("Failed to translate the vertex shader!"),
            error("Failed to translate the pixel shader!"),
            error("Failed to translate shaders for pipeline creation"),
            error("Shader 0123456789ABCDEF translation failed; marking as ignored"),
            error("VulkanShader::VulkanTranslation: Failed to create a Vulkan shader module for shader 0123456789ABCDEF modification 0000000000000001"),
            error("IssueDraw: ConfigurePipeline failed for VS=0123456789ABCDEF PS=FEDCBA9876543210"),
            error("Failed to create the FXAA compute pipelines"),
            error("VulkanRenderTargetCache: Failed to create the resolve copy pipeline 2"),
        ).forEach { assertEquals(it, Triple(true, false, true), classify(it)) }
    }

    @Test fun pipelineOutOfMemoryCountsAsBoth() {
        val line = error("Failed to create graphics pipeline with VS 0123456789ABCDEF (tessellated=false, result=-2)")
        assertEquals(Triple(true, true, true), classify(line))
    }

    @Test fun workedAroundFailuresDoNotCount() {
        listOf(
            warning("VulkanRenderTargetCache: Failed to create optional direct host resolve pipeline 1"),
            warning("VulkanPipelineCache: Failed to create pipeline cache with initial data, creating empty cache"),
            warning("VulkanPipelineCache: Failed to create placeholder pixel shader - pipeline hot-swap will not be available"),
            error("VulkanRenderTargetCache: Failed to create the in-pass resolve pipeline layout or shaders, disabling in-pass resolves"),
            warning("D24S8PrecisionProbe: failed to create the fragment depth pipeline"),
            warning("Vulkan: VK_EXT_descriptor_buffer buffer allocation failed, falling back to traditional VkDescriptorSet path"),
            error("LinkedTypeDescriptorSetAllocator: Failed to allocate descriptors"),
            error("ZeroFGDeviceB lost reason=Vulkan_device_lost Source_device_A_untouched=true"),
            "Prevents kgsl ~2 s gpu timeout / VK_ERROR_DEVICE_LOST on Adreno",
            harmlessLine,
        ).forEach { assertEquals(it, Triple(false, false, false), classify(it)) }
    }

    @Test fun denseSharedMemoryFailureRecoveredBySparseDoesNotCount() {
        val dense = error("Shared memory: Failed to allocate 512 MB of memory for the Vulkan buffer")
        val fallback = warning("Shared memory: dense 512 MB allocation failed; falling back to sparse device-local buffer (zero-copy upload / direct host mapping disabled for this session)")
        assertEquals(Triple(false, false, false), classify(dense, fallback))
        assertEquals(Triple(true, true, false), classify(dense, fallback, error("Failed to initialize shared memory")))
    }

    @Test fun stockAdreno() {
        val core = BootEvidence(Kind.CORE, adrenoGpu = true)
        assertDirect(STOCK_ADRENO, false, core)
        listOf(lostLine, memoryLine, shaderLine).forEach {
            assertDirect(STOCK_ADRENO, true, core.copy(log = listOf(it)))
            assertDirect(STOCK_ADRENO, true, core.copy(kind = Kind.OTHER, log = listOf(it)))
        }
        val failed = core.copy(log = listOf(lostLine))
        assertAbsent(STOCK_ADRENO, failed.copy(adrenoGpu = false))
        assertAbsent(STOCK_ADRENO, failed.copy(customDriver = true))
        assertAbsent(STOCK_ADRENO, core.copy(kind = Kind.OTHER, log = listOf(harmlessLine)))
        assertAbsent(STOCK_ADRENO, core.copy(kind = Kind.DRIVER))
    }

    @Test fun customDriver() {
        val base = BootEvidence(Kind.OTHER, customDriver = true)
        assertDirect(CUSTOM_DRIVER, true, base.copy(kind = Kind.DRIVER))
        listOf(lostLine, memoryLine, shaderLine).forEach {
            assertDirect(CUSTOM_DRIVER, true, base.copy(log = listOf(it)))
        }
        assertDirect(CUSTOM_DRIVER, false, base.copy(nativeCrash = true))

        val failed = base.copy(kind = Kind.DRIVER, log = listOf(lostLine), nativeCrash = true)
        assertAbsent(CUSTOM_DRIVER, failed.copy(customDriver = false))
        assertAbsent(CUSTOM_DRIVER, failed.copy(firstFrameShown = true))
        assertAbsent(CUSTOM_DRIVER, base)
        assertAbsent(CUSTOM_DRIVER, base.copy(kind = Kind.CORE))
    }

    @Test fun highResolution() {
        val base = BootEvidence(Kind.OTHER, resolutionScaleX = 2, resolutionScaleY = 2)
        assertDirect(HIGH_RESOLUTION, true, base.copy(log = listOf(memoryLine)))
        assertDirect(HIGH_RESOLUTION, false, base.copy(log = listOf(lostLine)))
        assertDirect(HIGH_RESOLUTION, false, base.copy(lowMemoryKill = true))
        assertDirect(HIGH_RESOLUTION, false, BootEvidence(Kind.OTHER, lowMemoryKill = true, resolutionScaleX = 2))
        assertDirect(HIGH_RESOLUTION, false, BootEvidence(Kind.OTHER, lowMemoryKill = true, resolutionScaleY = 2))

        assertAbsent(HIGH_RESOLUTION, BootEvidence(Kind.OTHER, listOf(memoryLine, lostLine), lowMemoryKill = true))
        assertAbsent(HIGH_RESOLUTION, base)
        assertAbsent(HIGH_RESOLUTION, base.copy(log = listOf(shaderLine), nativeCrash = true))
    }

    @Test fun shaderCache() {
        val base = BootEvidence(Kind.OTHER, shaderCacheBytes = 1024)
        assertDirect(SHADER_CACHE, true, base.copy(log = listOf(shaderLine)))
        assertDirect(SHADER_CACHE, false, base.copy(driverChangedSinceCache = true))
        assertDirect(SHADER_CACHE, true, base.copy(log = listOf(shaderLine), driverChangedSinceCache = true))

        assertAbsent(SHADER_CACHE, base.copy(shaderCacheBytes = 0, log = listOf(shaderLine), driverChangedSinceCache = true))
        assertAbsent(SHADER_CACHE, base)
        assertAbsent(SHADER_CACHE, base.copy(log = listOf(lostLine, memoryLine)))
    }

    @Test fun patches() {
        val base = BootEvidence(Kind.OTHER, activePatches = 1)
        assertDirect(PATCHES, false, base)
        assertDirect(PATCHES, false, base.copy(kind = Kind.CORE, log = listOf(lostLine), nativeCrash = true))
        assertAbsent(PATCHES, base.copy(activePatches = 0))
        assertAbsent(PATCHES, base.copy(firstFrameShown = true))
    }

    @Test fun overrides() {
        val base = BootEvidence(Kind.OTHER, conflictingOverrides = 1)
        assertDirect(OVERRIDES, false, base)
        assertDirect(OVERRIDES, false, base.copy(firstFrameShown = true, log = listOf(lostLine)))
        assertAbsent(OVERRIDES, base.copy(conflictingOverrides = 0))
    }

    @Test fun busyAndRecoveryAreSilent() {
        val everything = BootEvidence(
            Kind.CORE, listOf(lostLine, memoryLine, shaderLine), lowMemoryKill = true, nativeCrash = true,
            adrenoGpu = true, resolutionScaleX = 2, shaderCacheBytes = 1, driverChangedSinceCache = true,
            activePatches = 1, conflictingOverrides = 1)
        assertEquals(false, run(everything).isEmpty())
        assertEquals(emptyList<BootTrap>(), run(everything.copy(kind = Kind.BUSY)))
        assertEquals(emptyList<BootTrap>(), run(everything.copy(kind = Kind.RECOVERY)))
    }

    @Test fun directOnesComeFirstThenEnumOrder() {
        val evidence = BootEvidence(
            Kind.CORE, listOf(shaderLine), lowMemoryKill = true, adrenoGpu = true, resolutionScaleX = 2,
            shaderCacheBytes = 1, activePatches = 1, conflictingOverrides = 1)
        assertEquals(
            listOf(
                BootTrap(STOCK_ADRENO, true), BootTrap(SHADER_CACHE, true),
                BootTrap(HIGH_RESOLUTION, false), BootTrap(PATCHES, false), BootTrap(OVERRIDES, false),
            ),
            run(evidence))
    }

    @Test fun vkToStringSpellings() {
        val lost = error(
            "VulkanPresenter: Failed to submit the presentation command buffer: ErrorDeviceLost " +
                "- submission: 4 (completed: 2, in-flight: 2), swapchain image_index: 1")
        assertEquals(Triple(true, false, false), classify(lost))
        val memory = error("VulkanPresenter: Failed to submit the presentation command buffer: ErrorOutOfDeviceMemory")
        assertEquals(Triple(true, true, false), classify(memory))
        val host = error("VulkanPresenter: Failed to submit the presentation command buffer: ErrorOutOfHostMemory")
        assertEquals(Triple(false, false, false), classify(host))
    }

    @Test fun renderTargetImageFailureIsMemoryWhateverTheFormat() {
        val line = error("VulkanRenderTarget: Failed to create a 2560x1440 4xMSAA k_8_8_8_8 render target image")
        assertEquals(Triple(true, true, false), classify(line))
    }

    @Test fun sideDeviceAndOptionalFailuresAreNotTheGpu() {
        listOf(
            warning("ZeroFG: vkWaitForFences -> ErrorDeviceLost on the second device"),
            warning("ZeroFG: allocation failed: ErrorOutOfDeviceMemory"),
        ).forEach { assertEquals(it, Triple(false, false, false), classify(it)) }
    }

    @Test fun hostMemoryIsNotGpuMemory() {
        assertEquals(Triple(false, false, false), classify(error("VulkanPresenter: VK_ERROR_OUT_OF_HOST_MEMORY")))
    }

    @Test fun twoFixableTrapsAtMostInTheAnalyzersOrder() {
        val traps = listOf(BootTrap(CUSTOM_DRIVER, true), BootTrap(HIGH_RESOLUTION, true), BootTrap(PATCHES, false))
        val all = BootTrapId.values().toSet()
        assertEquals(traps.take(2), offeredTraps(Kind.OTHER, traps, all))
        assertEquals(traps.drop(1), offeredTraps(Kind.DRIVER, traps, all - CUSTOM_DRIVER))
        assertEquals(traps.takeLast(1), offeredTraps(Kind.CORE, traps, setOf(PATCHES)))
        assertEquals(emptyList<BootTrap>(), offeredTraps(Kind.CORE, traps, emptySet()))
        assertEquals(emptyList<BootTrap>(), offeredTraps(Kind.BUSY, traps, all))
        assertEquals(emptyList<BootTrap>(), offeredTraps(Kind.RECOVERY, traps, all))
    }

    /** One evidence per trap, each with a real log line of the failure that leads to it. */
    @Test fun eachTrapHasALogThatLightsIt() {
        val cases = mapOf(
            STOCK_ADRENO to BootEvidence(Kind.OTHER, listOf(lostLine), adrenoGpu = true),
            CUSTOM_DRIVER to BootEvidence(Kind.OTHER, listOf(lostLine), customDriver = true),
            HIGH_RESOLUTION to BootEvidence(Kind.OTHER, listOf(memoryLine), resolutionScaleX = 2),
            SHADER_CACHE to BootEvidence(Kind.OTHER, listOf(shaderLine), shaderCacheBytes = 1),
            PATCHES to BootEvidence(Kind.OTHER, listOf(lostLine), activePatches = 1),
            OVERRIDES to BootEvidence(Kind.OTHER, listOf(lostLine), conflictingOverrides = 1),
        )
        assertEquals(BootTrapId.values().toSet(), cases.keys)
        cases.forEach { (id, evidence) -> assertEquals(listOf(id), run(evidence).map { it.id }) }
    }
}
