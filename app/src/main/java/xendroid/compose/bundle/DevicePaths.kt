package xendroid.compose.bundle

/**
 * Settings (section to name) whose value is a file or folder of the device that wrote them:
 * storage roots (content_root redirects saves), the custom driver, dumps, traces, fonts and
 * sounds. They never leave in a bundle, and an import keeps this device's own values.
 * DevicePathsTest compares the list with the core's own path settings.
 */
internal val DEVICE_PATHS: List<Pair<String, String>> = listOf(
    "Storage" to "cache_root", "Storage" to "content_root", "Storage" to "storage_root",
    "Storage" to "content_loose_dirs", "Storage" to "content_root_secondary",
    "Vulkan" to "vulkan_lib_path", "Vulkan" to "turnip_perf_sampler_file",
    "CPU" to "trace_function_data_path", "CPU" to "load_module_map",
    "GPU" to "dump_shaders", "GPU" to "trace_gpu_prefix", "GPU" to "gpu_trace_bench",
    "UI" to "achievement_sound_path", "UI" to "custom_font_path",
    "Logging" to "log_file", "General" to "target", "SDL" to "mappings_file",
    // What achievement_sound_path was called; older files still have it.
    "General" to "notification_sound_path",
)
