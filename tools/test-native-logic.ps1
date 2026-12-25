# Native Windows host runner (MinGW g++ / clang++) for pure C++20 logic tests
# in emulator-core/src/test/cpp/, avoiding any dependency on WSL.
# Only in test-native-logic.sh: v060_connected_datagram_test, over POSIX sockets.
param(
  [string]$Compiler = $(if ($env:CXX) { $env:CXX } else { "g++" }),
  [string]$BuildDir = ""
)

$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if (-not $BuildDir) {
  $BuildDir = Join-Path $Root "build\native-logic-tests-win"
}
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

$Cpp = Join-Path $Root "emulator-core\src\main\cpp"
$TestDir = Join-Path $Root "emulator-core\src\test\cpp"
$Stubs = Join-Path $TestDir "stubs"
$Xenia = Join-Path $Cpp "xenia"
$XeniaSrc = Join-Path $Xenia "src"

$CommonFlags = @(
  "-std=c++20", "-O1", "-Wall", "-Wextra",
  "-Wno-unused-parameter", "-Wno-missing-field-initializers", "-Wno-attributes",
  "-mssse3",
  '-D_load_be_u32(p)=__builtin_bswap32(*(const unsigned int*)(p))',
  '-Dposix_memalign(p,a,s)=(((*(p))=_aligned_malloc((s),(a)))==nullptr?12:0)',
  "-I", $Cpp,
  "-I", $Xenia,
  "-I", $XeniaSrc,
  "-I", $Stubs
)

$PureTests = @(
  "presentation_runtime_test",
  "pipeline_cache_file_test",
  "vblank_pacer_test",
  "smart_frame_pacer_test",
  "changed_settings_test",
  "frame_stats_test",
  "audio_buffer_tuner_test",
  "audio_block_renderer_test",
  "xex_header_test",
  "fatx_package_name_test",
  "socket_option_test",
  "xnet_startup_test",
  "structured_jumps_test",
  "draw_export_tracker_test",
  "gpu_compat_perf_test",
  "xam_live_signin_test",
  "jit_frame_start_test"
)

if (Test-Path (Join-Path $TestDir "bench_tools_logic_test.cc")) {
  $PureTests += "bench_tools_logic_test"
}

$Passed = 0
foreach ($Name in $PureTests) {
  $Src = Join-Path $TestDir "$Name.cc"
  if (-not (Test-Path $Src)) { continue }
  $Exe = Join-Path $BuildDir "$Name.exe"
  & $Compiler @CommonFlags $Src -o $Exe
  if ($LASTEXITCODE -ne 0) {
    throw "Compile failed for $Name"
  }
  if ($Name -eq "pipeline_cache_file_test") {
    $Scratch = Join-Path $BuildDir "pipeline-cache-scratch"
    & $Exe $Scratch
  } else {
    & $Exe
  }
  if ($LASTEXITCODE -ne 0) {
    throw "Test failed: $Name"
  }
  $Passed++
}

# string_key_test links utf8.cc
$StringKeyExe = Join-Path $BuildDir "string_key_test.exe"
& $Compiler @CommonFlags (Join-Path $TestDir "string_key_test.cc") (Join-Path $XeniaSrc "xenia\base\utf8.cc") -o $StringKeyExe
if ($LASTEXITCODE -ne 0) { throw "Compile failed for string_key_test" }
& $StringKeyExe
if ($LASTEXITCODE -ne 0) { throw "Test failed: string_key_test" }
$Passed++

# Source-inspection tests (lote16_upstream_test, shader_translation_wait_test, hotfix_032_test, wave1_native_port_opts_test)
$Lote16Exe = Join-Path $BuildDir "lote16_upstream_test.exe"
& $Compiler @CommonFlags (Join-Path $TestDir "lote16_upstream_test.cc") (Join-Path $XeniaSrc "xenia\base\string.cc") (Join-Path $XeniaSrc "xenia\base\utf8.cc") -o $Lote16Exe
if ($LASTEXITCODE -ne 0) { throw "Compile failed for lote16_upstream_test" }
& $Lote16Exe (Join-Path $XeniaSrc "xenia\cpu\backend\a64")
if ($LASTEXITCODE -ne 0) { throw "Test failed: lote16_upstream_test" }
$Passed++

foreach ($Pair in @(
  @("shader_translation_wait_test", (Join-Path $XeniaSrc "xenia")),
  @("hotfix_032_test", $Cpp),
  @("wave1_native_port_opts_test", $Cpp),
  @("wave2_native_port_opts_test", $Cpp),
  @("wave3_jit_hle_logic_test", $Cpp),
  @("wave5_universal_perf_test", $Cpp),
  @("gpu_pipeline_async_test", $Cpp),
  @("gpu_zerocopy_upload_test", $Cpp),
  @("gpu_draw_cuts_test", $Cpp),
  @("wave6_cpu_kernel_edge_test", $Cpp),
  @("audio_adpf_logic_test", $Cpp),
  @("gpu_resolve_opts_test", $Cpp),
  @("gpu_submit_worker_test", $Cpp),
  @("gpu_pm4_ib_cache_test", $Cpp),
  @("wave6_onda4a_rt_quirks_test", $Cpp),
  @("wave6_onda4b_wx_a64_test", $Cpp),
  @("wave7_onda1a_gpu_p0_test", $Cpp),
  @("wave7_onda1b_cpu_wx_test", $Cpp),
  @("wave7_onda2a_cpu_xenios_test", $Cpp),
  @("wave7_onda2b_gpu_spirv_test", $Root),
  @("wave7_onda3a_vk_desc_rings_test", $Cpp),
  @("wave7_onda3b_mem_watch_tex_test", $Cpp),
  @("wave7_onda3c_ram_d24_arch_test", $Root),
  @("wave7_onda3d_content_disc_test", $Root),
  @("wave7_onda3e_pause_guard_test", $Root),
  @("wave7_onda3f_readback_fix_test", $Root),
  @("wave7_onda4a_gpu_mobile_test", $Cpp),
  @("wave7_onda4b_ram_pause_fix_test", $Root),
  @("wave7_onda4c_xsav_jni_contract_test", $Root),
  @("wave7_onda5b_engine_p2_test", $Cpp),
  @("fiber_crash_dladdr_test", $Cpp),
  @("gpu_float24_sample_rate_test", $Cpp),
  @("gpu_spirv_const_oob_test", $Cpp),
  @("gpu_tiling_band_merge_test", $Cpp),
  @("in_pass_resolve_logic_test", $Cpp),
  @("tiling_band_merge_logic_test", $Cpp)
)) {
  $TName = $Pair[0]
  $TArg = $Pair[1]
  $TSrc = Join-Path $TestDir "$TName.cc"
  if (-not (Test-Path $TSrc)) { continue }
  $TExe = Join-Path $BuildDir "$TName.exe"
  & $Compiler @CommonFlags $TSrc -o $TExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for $TName" }
  & $TExe $TArg
  if ($LASTEXITCODE -ne 0) { throw "Test failed: $TName" }
  $Passed++
}

# Wave 6 Onda 4C (VK_EXT_present_timing + late-swap + Android 16 Headroom VRS)
$Onda4cSrc = Join-Path $TestDir "wave6_onda4c_platform_test.cc"
if (Test-Path $Onda4cSrc) {
  $Onda4cExe = Join-Path $BuildDir "wave6_onda4c_platform_test.exe"
  $VulkanHeadersInc = Join-Path $Xenia "third_party\Vulkan-Headers\include"
  & $Compiler @CommonFlags "-I" $VulkanHeadersInc "-DXE_DISABLE_ANDROID_DLOPEN=1" $Onda4cSrc -o $Onda4cExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for wave6_onda4c_platform_test" }
  & $Onda4cExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: wave6_onda4c_platform_test" }
  $Passed++
}

# Wave 7 Onda 1C (Android 17 BTI linker-ns + VK_EXT_present_timing 6 risks + CVar parity)
$Onda1cSrc = Join-Path $TestDir "wave7_onda1c_platform_present_test.cc"
if (Test-Path $Onda1cSrc) {
  $Onda1cExe = Join-Path $BuildDir "wave7_onda1c_platform_present_test.exe"
  $VulkanHeadersInc = Join-Path $Xenia "third_party\Vulkan-Headers\include"
  & $Compiler @CommonFlags "-I" $VulkanHeadersInc "-DXE_DISABLE_ANDROID_DLOPEN=1" $Onda1cSrc -o $Onda1cExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for wave7_onda1c_platform_present_test" }
  & $Onda1cExe $Root
  if ($LASTEXITCODE -ne 0) { throw "Test failed: wave7_onda1c_platform_present_test" }
  $Passed++
}

# Wave 7 Onda 2C (Clean-room present pre-rotation + Adreno detection + Android 15 platform hygiene)
$Onda2cSrc = Join-Path $TestDir "wave7_onda2c_platform_hygiene_test.cc"
if (Test-Path $Onda2cSrc) {
  $Onda2cExe = Join-Path $BuildDir "wave7_onda2c_platform_hygiene_test.exe"
  $VulkanHeadersInc = Join-Path $Xenia "third_party\Vulkan-Headers\include"
  & $Compiler @CommonFlags "-I" $VulkanHeadersInc "-DXE_DISABLE_ANDROID_DLOPEN=1" $Onda2cSrc -o $Onda2cExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for wave7_onda2c_platform_hygiene_test" }
  Push-Location $Root
  try {
    & $Onda2cExe
    $Onda2cRc = $LASTEXITCODE
  } finally {
    Pop-Location
  }
  if ($Onda2cRc -ne 0) { throw "Test failed: wave7_onda2c_platform_hygiene_test" }
  $Passed++
}

# RC 0.5.0 root fix: XmaContextNew concurrency/atomics/parser & GuestScheduler XMA fiber fairness (#66/#167/COD).
foreach ($XmaSchedName in @("xma_context_concurrency_test", "guest_scheduler_fairness_xma_test")) {
  $XmaSchedSrc = Join-Path $TestDir "$XmaSchedName.cc"
  if (Test-Path $XmaSchedSrc) {
    $XmaSchedExe = Join-Path $BuildDir "$XmaSchedName.exe"
    & $Compiler @CommonFlags "-pthread" $XmaSchedSrc -o $XmaSchedExe
    if ($LASTEXITCODE -ne 0) { throw "Compile failed for $XmaSchedName" }
    & $XmaSchedExe $Cpp
    if ($LASTEXITCODE -ne 0) { throw "Test failed: $XmaSchedName" }
    $Passed++
  }
}

# v0.5.1 Wave A (BUG-09/10 UMA read-watch & drained priming, BUG-16 ADPF deadline/active TIDs, BUG-20 2-bit SPIR-V non-finite analysis).
$WaveASrc = Join-Path $TestDir "v051_wave_a_logic_test.cc"
if (Test-Path $WaveASrc) {
  $WaveAExe = Join-Path $BuildDir "v051_wave_a_logic_test.exe"
  & $Compiler @CommonFlags "-pthread" $WaveASrc -o $WaveAExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v051_wave_a_logic_test" }
  & $WaveAExe $Root
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v051_wave_a_logic_test" }
  $Passed++
}

# v0.5.1 Wave C CPU/Kernel (BUG-18 direct-ready WakeForSignal/WakeCpu/XEvent::Pulse, BUG-17 HLE fast-paths & A64 inline).
$WaveCSrc = Join-Path $TestDir "v051_wave_c_cpu_test.cc"
if (Test-Path $WaveCSrc) {
  $WaveCExe = Join-Path $BuildDir "v051_wave_c_cpu_test.exe"
  & $Compiler @CommonFlags "-pthread" $WaveCSrc -o $WaveCExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v051_wave_c_cpu_test" }
  & $WaveCExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v051_wave_c_cpu_test" }
  $Passed++
}

# v0.5.1 Wave C GPU (BUG-19 strict ZPD on-demand lock-free physical read-watch).
$ZpdWatchSrc = Join-Path $TestDir "zpd_strict_watch_logic_test.cc"
if (Test-Path $ZpdWatchSrc) {
  $ZpdWatchExe = Join-Path $BuildDir "zpd_strict_watch_logic_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" $ZpdWatchSrc -o $ZpdWatchExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for zpd_strict_watch_logic_test" }
  & $ZpdWatchExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: zpd_strict_watch_logic_test" }
  $Passed++
}

# v0.5.1 Wave D (BUG-14/15 resolve-dest promotion/columns/2D arrays).
$WaveDResolveSrc = Join-Path $TestDir "v051_wave_d_resolve_dest_test.cc"
if (Test-Path $WaveDResolveSrc) {
  $WaveDResolveExe = Join-Path $BuildDir "v051_wave_d_resolve_dest_test.exe"
  & $Compiler @CommonFlags "-Werror" $WaveDResolveSrc -o $WaveDResolveExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v051_wave_d_resolve_dest_test" }
  & $WaveDResolveExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v051_wave_d_resolve_dest_test" }
  $Passed++
}

# v0.5.1 Wave D (BUG-13 split D24S8 precision probe & aliasing guard).
$WaveDD24Src = Join-Path $TestDir "v051_wave_d_d24s8_probe_test.cc"
if (Test-Path $WaveDD24Src) {
  $WaveDD24Exe = Join-Path $BuildDir "v051_wave_d_d24s8_probe_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" $WaveDD24Src -o $WaveDD24Exe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v051_wave_d_d24s8_probe_test" }
  & $WaveDD24Exe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v051_wave_d_d24s8_probe_test" }
  $Passed++
}

# v0.5.1 Wave D (BUG-21 VK_EXT_sample_locations & depth_bias auto-fallback).
$WaveDSlSrc = Join-Path $TestDir "v051_wave_d_sample_locations_test.cc"
if (Test-Path $WaveDSlSrc) {
  $WaveDSlExe = Join-Path $BuildDir "v051_wave_d_sample_locations_test.exe"
  & $Compiler @CommonFlags "-Werror" $WaveDSlSrc -o $WaveDSlExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v051_wave_d_sample_locations_test" }
  & $WaveDSlExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v051_wave_d_sample_locations_test" }
  $Passed++
}

# v0.5.1 Wave D (BUG-22 DrawReplacesArea multi-RT, depth/stencil aspect split & 4x->2x clear).
$WaveDDrawSrc = Join-Path $TestDir "v051_wave_d_draw_replaces_test.cc"
if (Test-Path $WaveDDrawSrc) {
  $WaveDDrawExe = Join-Path $BuildDir "v051_wave_d_draw_replaces_test.exe"
  & $Compiler @CommonFlags "-Werror" $WaveDDrawSrc -o $WaveDDrawExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v051_wave_d_draw_replaces_test" }
  & $WaveDDrawExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v051_wave_d_draw_replaces_test" }
  $Passed++
}

# v0.5.1 Wave D (BUG-23 VFS cache partition isolation, LRU quota & 6 GiB guard).
$WaveDVfsSrc = Join-Path $TestDir "v051_wave_d_vfs_cache_test.cc"
if (Test-Path $WaveDVfsSrc) {
  $WaveDVfsExe = Join-Path $BuildDir "v051_wave_d_vfs_cache_test.exe"
  & $Compiler @CommonFlags "-Werror" $WaveDVfsSrc -o $WaveDVfsExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v051_wave_d_vfs_cache_test" }
  & $WaveDVfsExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v051_wave_d_vfs_cache_test" }
  $Passed++
}

# v0.5.1 Xenolith Lote 1 (A2: SPIR-V translator fixes + kLineLoop IB).
$XenolithA2Src = Join-Path $TestDir "xenolith_spirv_lineloop_test.cc"
if (Test-Path $XenolithA2Src) {
  $XenolithA2Exe = Join-Path $BuildDir "xenolith_spirv_lineloop_test.exe"
  & $Compiler @CommonFlags "-Werror" $XenolithA2Src -o $XenolithA2Exe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for xenolith_spirv_lineloop_test" }
  & $XenolithA2Exe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: xenolith_spirv_lineloop_test" }
  $Passed++
}

# v0.5.1 Xenolith Lote 1 (A6: AAudio DrainWhileDisconnected deadlock fix + stall watchdog).
$XenolithA6Src = Join-Path $TestDir "xenolith_aaudio_watchdog_test.cc"
if (Test-Path $XenolithA6Src) {
  $XenolithA6Exe = Join-Path $BuildDir "xenolith_aaudio_watchdog_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" $XenolithA6Src -o $XenolithA6Exe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for xenolith_aaudio_watchdog_test" }
  & $XenolithA6Exe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: xenolith_aaudio_watchdog_test" }
  $Passed++
}

# v0.5.1 Xenolith Lote 1 (A7/B8/B9/B10/B15: Mali stability, acquire semaphore, held signals, CMake glob, CP Pause).
$XenolithA7Src = Join-Path $TestDir "xenolith_mali_stability_cp_test.cc"
if (Test-Path $XenolithA7Src) {
  $XenolithA7Exe = Join-Path $BuildDir "xenolith_mali_stability_cp_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" $XenolithA7Src -o $XenolithA7Exe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for xenolith_mali_stability_cp_test" }
  & $XenolithA7Exe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: xenolith_mali_stability_cp_test" }
  $Passed++
}

# v0.5.1 Xenolith Lote 1 (A1/A9/B14/B16/B17: Qualcomm zero-copy guard, submission budget, resolution scale, host_condition quirks, probe).
$XenolithA1Src = Join-Path $TestDir "xenolith_gpu_quirks_budget_test.cc"
if (Test-Path $XenolithA1Src) {
  $XenolithA1Exe = Join-Path $BuildDir "xenolith_gpu_quirks_budget_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" $XenolithA1Src -o $XenolithA1Exe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for xenolith_gpu_quirks_budget_test" }
  & $XenolithA1Exe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: xenolith_gpu_quirks_budget_test" }
  $Passed++
}

# v0.5.1 Xenolith Lote 1 (A8: bit_range::AnySetInRange, arm64_simd CopyAndSwap/scanners, Guard D3/D4).
$XenolithA8Src = Join-Path $TestDir "xenolith_simd_bitrange_test.cc"
if (Test-Path $XenolithA8Src) {
  $XenolithA8Exe = Join-Path $BuildDir "xenolith_simd_bitrange_test.exe"
  & $Compiler @CommonFlags "-Werror" $XenolithA8Src -o $XenolithA8Exe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for xenolith_simd_bitrange_test" }
  & $XenolithA8Exe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: xenolith_simd_bitrange_test" }
  $Passed++
}

# v0.5.1 Xenolith Lote 2 (A8 LDAPR, A3 [membase, wN, uxtw]+FP swap, A4 cross-block FPCR + TryEmitInlineHleSync guard).
$XenolithA4Src = Join-Path $TestDir "xenolith_a64_fpcr_codegen_test.cc"
if (Test-Path $XenolithA4Src) {
  $XenolithA4Exe = Join-Path $BuildDir "xenolith_a64_fpcr_codegen_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" $XenolithA4Src -o $XenolithA4Exe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for xenolith_a64_fpcr_codegen_test" }
  & $XenolithA4Exe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: xenolith_a64_fpcr_codegen_test" }
  $Passed++
}

# v0.5.1 Xenolith Lote 2 (B1 vexptefp/vlogefp leaf helpers, B2 vmrghb/lb, B3 LoadV128Const, B5 A64/PPC opts & Guard D4).
$XenolithB1Src = Join-Path $TestDir "xenolith_a64_b1_b5_test.cc"
if (Test-Path $XenolithB1Src) {
  $XenolithB1Exe = Join-Path $BuildDir "xenolith_a64_b1_b5_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" $XenolithB1Src -o $XenolithB1Exe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for xenolith_a64_b1_b5_test" }
  & $XenolithB1Exe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: xenolith_a64_b1_b5_test" }
  $Passed++
}

# v0.5.1 Xenolith Lote 2 (B4 Mbed TLS ARMv8 crypto + RtlComputeCrc32 HW + Guards D3/D6).
$XenolithB4Src = Join-Path $TestDir "xenolith_crypto_crc32_test.cc"
if (Test-Path $XenolithB4Src) {
  $MbedDir = Join-Path $Xenia "third_party\mbedtls"
  $MbedXeniaDir = Join-Path $Xenia "third_party\mbedtls-xenia"
  $MbedInc = Join-Path $MbedDir "include"
  $MbedLib = Join-Path $MbedDir "library"
  $MbedCfgDef = '-DMBEDTLS_CONFIG_FILE=\"xenia_mbedtls_config.h\"'
  $MbedCFiles = @(
    (Join-Path $MbedLib "aes.c"),
    (Join-Path $MbedLib "aesce.c"),
    (Join-Path $MbedLib "sha1.c"),
    (Join-Path $MbedLib "sha256.c"),
    (Join-Path $MbedLib "platform_util.c"),
    (Join-Path $MbedXeniaDir "sha1_armv8.c")
  )
  $MbedObjs = @()
  foreach ($CFile in $MbedCFiles) {
    $Obj = Join-Path $BuildDir ("mbedtls_" + [System.IO.Path]::GetFileNameWithoutExtension($CFile) + ".o")
    & $Compiler -x c -std=c17 -O1 -Wall -Wextra -Wno-unused-parameter -DMBEDTLS_PLATFORM_C -I $MbedInc -I $MbedXeniaDir $MbedCfgDef -c $CFile -o $Obj
    if ($LASTEXITCODE -ne 0) { throw "Compile failed for $CFile" }
    $MbedObjs += $Obj
  }
  $XenolithB4Exe = Join-Path $BuildDir "xenolith_crypto_crc32_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" "-DMBEDTLS_PLATFORM_C" "-I" $MbedInc "-I" $MbedXeniaDir $MbedCfgDef $XenolithB4Src @MbedObjs -o $XenolithB4Exe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for xenolith_crypto_crc32_test" }
  & $XenolithB4Exe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: xenolith_crypto_crc32_test" }
  $Passed++
}

# v0.5.1 Xenolith Lote 2 (A5 VFS cache0/cache1 + Guards D5/D7, B6 XTimer ABBA, B7 Relaunch, B11 STFS save_xuid).
$XenolithA5Src = Join-Path $TestDir "xenolith_vfs_xtimer_relaunch_test.cc"
if (Test-Path $XenolithA5Src) {
  $XenolithA5Exe = Join-Path $BuildDir "xenolith_vfs_xtimer_relaunch_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" $XenolithA5Src -o $XenolithA5Exe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for xenolith_vfs_xtimer_relaunch_test" }
  & $XenolithA5Exe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: xenolith_vfs_xtimer_relaunch_test" }
  $Passed++
}

# XSAV v2/v3 logic & adversarial tests (links lz4.c + byte_stream.cc + xxhash header-only)
foreach ($XsavName in @("xsav_v2_logic_test", "xsav_v2_adversarial_test")) {
  $XsavSrc = Join-Path $TestDir "$XsavName.cc"
  if (Test-Path $XsavSrc) {
    $XsavExe = Join-Path $BuildDir "$XsavName.exe"
    & $Compiler @CommonFlags "-pthread" `
      $XsavSrc `
      (Join-Path $XeniaSrc "xenia\base\byte_stream.cc") `
      (Join-Path $Xenia "third_party\lz4\lz4.c") `
      -o $XsavExe
    if ($LASTEXITCODE -ne 0) { throw "Compile failed for $XsavName" }
    & $XsavExe $Cpp
    if ($LASTEXITCODE -ne 0) { throw "Test failed: $XsavName" }
    $Passed++
  }
}

# RC 0.5.1 #187: fiber TLS pin across RunBlockingIo/BlockCurrentThread & xe_global_mutex multi-thread stress.
$FiberTlsSrc = Join-Path $TestDir "fiber_tls_migration_test.cc"
if (Test-Path $FiberTlsSrc) {
  $FiberTlsExe = Join-Path $BuildDir "fiber_tls_migration_test.exe"
  & $Compiler @CommonFlags "-Wno-unused-function" "-Wno-sign-compare" "-Werror" "-pthread" $FiberTlsSrc (Join-Path $XeniaSrc "xenia\base\mutex.cc") -o $FiberTlsExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for fiber_tls_migration_test" }
  & $FiberTlsExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: fiber_tls_migration_test" }
  $Passed++
}

# v0.5.2 PR #193: ZPD slot report handle index.
$ZpdSlotSrc = Join-Path $TestDir "zpd_slot_index_test.cc"
if (Test-Path $ZpdSlotSrc) {
  $ZpdSlotExe = Join-Path $BuildDir "zpd_slot_index_test.exe"
  & $Compiler @CommonFlags "-Werror" $ZpdSlotSrc -o $ZpdSlotExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for zpd_slot_index_test" }
  & $ZpdSlotExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: zpd_slot_index_test" }
  $Passed++
}

# v0.5.1 #181: System Link UDP room-code relay (XDR1 codec & transport wiring).
$RelaySrc = Join-Path $TestDir "systemlink_relay_test.cc"
if (Test-Path $RelaySrc) {
  $RelayExe = Join-Path $BuildDir "systemlink_relay_test.exe"
  & $Compiler @CommonFlags "-Werror" $RelaySrc -o $RelayExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for systemlink_relay_test" }
  & $RelayExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: systemlink_relay_test" }
  $Passed++
}

# XSAV restore guards: CloseOpenedFilesFromContent, CloseSavedGamePackagesForRestore, PrepareForRestore, xboxkrnl_io_info.cc.
$XsavGuardSrc = Join-Path $TestDir "xsav_content_xfile_guard_test.cc"
if (Test-Path $XsavGuardSrc) {
  $XsavGuardExe = Join-Path $BuildDir "xsav_content_xfile_guard_test.exe"
  & $Compiler @CommonFlags "-Werror" $XsavGuardSrc -o $XsavGuardExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for xsav_content_xfile_guard_test" }
  & $XsavGuardExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: xsav_content_xfile_guard_test" }
  $Passed++
}

# v0.5.2 Stage 4A: upstream ecosystem ports & AAudio persistent backlog drain.
$V052UpstreamSrc = Join-Path $TestDir "v052_upstream_ecosystem_test.cc"
if (Test-Path $V052UpstreamSrc) {
  $V052UpstreamExe = Join-Path $BuildDir "v052_upstream_ecosystem_test.exe"
  & $Compiler @CommonFlags "-Werror" $V052UpstreamSrc -o $V052UpstreamExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v052_upstream_ecosystem_test" }
  & $V052UpstreamExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v052_upstream_ecosystem_test" }
  $Passed++
}

# v0.5.2 Phase 1A: RFC 5389 STUN probe & NAT classification.
$StunProbeSrc = Join-Path $TestDir "stun_probe_codec_test.cc"
if (Test-Path $StunProbeSrc) {
  $StunProbeExe = Join-Path $BuildDir "stun_probe_codec_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" `
    $StunProbeSrc `
    (Join-Path $XeniaSrc "xenia\kernel\net\stun_probe.cc") `
    "-lws2_32" -o $StunProbeExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for stun_probe_codec_test" }
  & $StunProbeExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: stun_probe_codec_test" }
  $Passed++
}

# v0.5.2 Phase 1A: Direct P2P (XDP2/XDL2) codec, invite tokens & loopback guard.
$P2pCodecSrc = Join-Path $TestDir "systemlink_p2p_codec_test.cc"
if (Test-Path $P2pCodecSrc) {
  $P2pCodecExe = Join-Path $BuildDir "systemlink_p2p_codec_test.exe"
  & $Compiler @CommonFlags "-Werror" $P2pCodecSrc "-lws2_32" -o $P2pCodecExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for systemlink_p2p_codec_test" }
  & $P2pCodecExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: systemlink_p2p_codec_test" }
  $Passed++
}

# v0.5.2 Phase 1B: Netplay RFC 3986 URL utils, XLiveAPI JSON helpers, CSV & NAT mapping.
$NetplaySrc = Join-Path $TestDir "netplay_url_xlive_test.cc"
if (Test-Path $NetplaySrc) {
  $NetplayExe = Join-Path $BuildDir "netplay_url_xlive_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" `
    $NetplaySrc `
    (Join-Path $XeniaSrc "xenia\kernel\util\url_utils.cc") `
    (Join-Path $XeniaSrc "xenia\kernel\json\base_object_json.cc") `
    (Join-Path $XeniaSrc "xenia\kernel\json\http_response_object_json.cc") `
    (Join-Path $XeniaSrc "xenia\kernel\net\stun_probe.cc") `
    "-lws2_32" -o $NetplayExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for netplay_url_xlive_test" }
  & $NetplayExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: netplay_url_xlive_test" }
  $Passed++
}

# v0.5.2 pre-merge: XLiveAPI async init/cancel/shutdown controller & API address normalization.
$XliveInitSrc = Join-Path $TestDir "xlive_init_controller_test.cc"
if (Test-Path $XliveInitSrc) {
  $XliveInitExe = Join-Path $BuildDir "xlive_init_controller_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" $XliveInitSrc -o $XliveInitExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for xlive_init_controller_test" }
  & $XliveInitExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: xlive_init_controller_test" }
  $Passed++
}

# v0.5.4: NetworkAdapterManager Android adapter discovery & lock-protected getters race test.
$NetAdapterSrc = Join-Path $TestDir "network_adapter_manager_test.cc"
if (Test-Path $NetAdapterSrc) {
  $NetAdapterExe = Join-Path $BuildDir "network_adapter_manager_test.exe"
  $NetAdapterStubs = Join-Path $TestDir "stubs_net_adapter"
  $FmtInc = Join-Path $Xenia "third_party\fmt\include"
  & $Compiler "-I" $NetAdapterStubs @CommonFlags "-I" $FmtInc "-DFMT_HEADER_ONLY" "-Werror" "-pthread" `
    $NetAdapterSrc `
    (Join-Path $XeniaSrc "xenia\kernel\util\network_adapter_manager_android.cc") `
    "-lws2_32" -o $NetAdapterExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for network_adapter_manager_test" }
  & $NetAdapterExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: network_adapter_manager_test" }
  $Passed++
}

# v0.5.5: HostTransport 64-bit native socket sentinel & GoW3 Netplay contracts.
$HostAcceptSrc = Join-Path $TestDir "host_transport_accept_test.cc"
if (Test-Path $HostAcceptSrc) {
  $HostAcceptExe = Join-Path $BuildDir "host_transport_accept_test.exe"
  $HostAcceptStubs = Join-Path $TestDir "stubs_host_transport"
  & $Compiler "-I" $HostAcceptStubs @CommonFlags "-Werror" `
    $HostAcceptSrc -o $HostAcceptExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for host_transport_accept_test" }
  & $HostAcceptExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: host_transport_accept_test" }
  $Passed++
}

# v0.5.6: Persistent POSIX worker pool for JNI calls originating on guest fibers.
$JniPoolSrc = Join-Path $TestDir "jni_worker_pool_test.cc"
if (Test-Path $JniPoolSrc) {
  $JniPoolExe = Join-Path $BuildDir "jni_worker_pool_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" $JniPoolSrc -o $JniPoolExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for jni_worker_pool_test" }
  & $JniPoolExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: jni_worker_pool_test" }
  $Passed++
}

# v0.5.6: XamLoaderLaunchTitle target resolution (XLAUNCH_KEYWORD_DEFAULT_APP "" vs DASH).
$XamLoaderSrc = Join-Path $TestDir "xam_loader_util_test.cc"
if (Test-Path $XamLoaderSrc) {
  $XamLoaderExe = Join-Path $BuildDir "xam_loader_util_test.exe"
  & $Compiler @CommonFlags "-Werror" $XamLoaderSrc -o $XamLoaderExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for xam_loader_util_test" }
  & $XamLoaderExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: xam_loader_util_test" }
  $Passed++
}

# v0.5.6: XStorage backend compatibility filtering (RDR TU0 vs 2014 TMS archive).
$XStorageCompatSrc = Join-Path $TestDir "xstorage_compat_test.cc"
if (Test-Path $XStorageCompatSrc) {
  $XStorageCompatExe = Join-Path $BuildDir "xstorage_compat_test.exe"
  & $Compiler @CommonFlags "-Werror" $XStorageCompatSrc -o $XStorageCompatExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for xstorage_compat_test" }
  & $XStorageCompatExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: xstorage_compat_test" }
  $Passed++
}

# v0.6.0 Onda 1: Core CPU topology, PM4 NOP skipper, Audio pacer, Log sink, Input latch, Vulkan tier,
# GPU/Kernel/XAM/Halo 3 structural fixes, and LivePatchController (15 suites).
$V060CpuSrc = Join-Path $TestDir "v060_cpu_topology_affinity_test.cc"
if (Test-Path $V060CpuSrc) {
  $V060CpuExe = Join-Path $BuildDir "v060_cpu_topology_affinity_test.exe"
  & $Compiler @CommonFlags "-Werror" $V060CpuSrc (Join-Path $XeniaSrc "xenia\base\cpu_topology.cc") -o $V060CpuExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_cpu_topology_affinity_test" }
  & $V060CpuExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_cpu_topology_affinity_test" }
  $Passed++
}

$V060LivePatchSrc = Join-Path $TestDir "v060_live_patch_controller_test.cc"
if (Test-Path $V060LivePatchSrc) {
  $V060LivePatchExe = Join-Path $BuildDir "v060_live_patch_controller_test.exe"
  & $Compiler @CommonFlags "-Werror" $V060LivePatchSrc (Join-Path $XeniaSrc "xenia\patcher\live_patch_controller.cc") -o $V060LivePatchExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_live_patch_controller_test" }
  & $V060LivePatchExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_live_patch_controller_test" }
  $Passed++
}

$LivePatchRestoreSrc = Join-Path $TestDir "live_patch_restore_test.cc"
if (Test-Path $LivePatchRestoreSrc) {
  $LivePatchRestoreExe = Join-Path $BuildDir "live_patch_restore_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" $LivePatchRestoreSrc (Join-Path $XeniaSrc "xenia\patcher\live_patch_controller.cc") -o $LivePatchRestoreExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for live_patch_restore_test" }
  & $LivePatchRestoreExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: live_patch_restore_test" }
  $Passed++
}

foreach ($Entry in @(
  @("v060_pm4_nop_skipper_test", $false, $false),
  @("v060_audio_pacer_exact_test", $false, $true),
  @("v060_batched_log_sink_test", $true, $true),
  @("v060_input_press_latch_test", $false, $true),
  @("v060_vulkan_tier_test", $false, $true),
  @("v060_resolve_number_format_test", $false, $true),
  @("d24s8_precision_probe_test", $true, $true),
  @("v060_xboxkrnl_io_memory_test", $false, $true),
  @("v060_command_processor_telemetry_test", $false, $true),
  @("v060_texture_native_resolve_test", $false, $true),
  @("v060_gpu_accuracy_w1_test", $false, $true),
  @("v060_kernel_net_vfs_test", $true, $true),
  @("v060_halo3_io_regression_test", $false, $true)
)) {
  $Name = $Entry[0]
  $UsePthread = $Entry[1]
  $PassCppArg = $Entry[2]
  $Src = Join-Path $TestDir "$Name.cc"
  if (-not (Test-Path $Src)) { continue }
  $Exe = Join-Path $BuildDir "$Name.exe"
  $Extra = @("-Werror")
  if ($UsePthread) { $Extra += "-pthread" }
  & $Compiler @CommonFlags @Extra $Src -o $Exe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for $Name" }
  if ($PassCppArg) {
    & $Exe $Cpp
  } else {
    & $Exe
  }
  if ($LASTEXITCODE -ne 0) { throw "Test failed: $Name" }
  $Passed++
}

# v0.6.0 Wave 1.5: Netplay session discovery, port routing, UPnP & UDP loopback E2E.
$V060NetplaySrc = Join-Path $TestDir "v060_netplay_session_join_e2e_test.cc"
if (Test-Path $V060NetplaySrc) {
  $V060NetplayExe = Join-Path $BuildDir "v060_netplay_session_join_e2e_test.exe"
  & $Compiler @CommonFlags "-Werror" $V060NetplaySrc "-lws2_32" -o $V060NetplayExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_netplay_session_join_e2e_test" }
  & $V060NetplayExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_netplay_session_join_e2e_test" }
  $Passed++
}

# v0.6.0 Wave 2: Deep GPU opts (texel hash, TBDR early submit + Mali/PanVK, float24 depth range, RB/VFetch/ResScale)
# + CPU/Scheduling/Timing/Kernel (Prime Arbiter, SpinPark AutoTuner, VSCR[SAT], DOA4 throttle/#244, MU & FPU state).
$V060SpinSrc = Join-Path $TestDir "v060_spin_park_prime_arbiter_test.cc"
if (Test-Path $V060SpinSrc) {
  $V060SpinExe = Join-Path $BuildDir "v060_spin_park_prime_arbiter_test.exe"
  & $Compiler @CommonFlags "-Werror" $V060SpinSrc (Join-Path $XeniaSrc "xenia\base\cpu_topology.cc") -o $V060SpinExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_spin_park_prime_arbiter_test" }
  & $V060SpinExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_spin_park_prime_arbiter_test" }
  $Passed++
}

# Runs the real shader microcode data flow analysis, so it links the emulator sources (which have
# MSVC pragmas, hence no -Wall; string_buffer.cc needs SSE4.1).
$V060DataflowSrc = Join-Path $TestDir "v060_shader_dataflow_test.cc"
if (Test-Path $V060DataflowSrc) {
  $V060DataflowExe = Join-Path $BuildDir "v060_shader_dataflow_test.exe"
  $V060DataflowLinked = @("gpu\shader.cc", "gpu\shader_translator.cc", "gpu\shader_translator_disasm.cc",
    "gpu\ucode.cc", "base\string_buffer.cc") | ForEach-Object { Join-Path $XeniaSrc "xenia\$_" }
  & $Compiler @CommonFlags "-O0" "-w" "-msse4.1" "-DFMT_HEADER_ONLY" $V060DataflowSrc @V060DataflowLinked -o $V060DataflowExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_shader_dataflow_test" }
  & $V060DataflowExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_shader_dataflow_test" }
  $Passed++
}

# v0.6.0: the guest clock with the production clock.cc on a fake host counter. No
# -Werror: clock.cc includes headers of the emulator that have warnings.
$V060ClockSrc = Join-Path $TestDir "v060_guest_clock_test.cc"
if (Test-Path $V060ClockSrc) {
  $V060ClockExe = Join-Path $BuildDir "v060_guest_clock_test.exe"
  $V060ClockStubs = Join-Path $TestDir "stubs_clock"
  & $Compiler "-I" $V060ClockStubs @CommonFlags "-pthread" $V060ClockSrc `
    (Join-Path $XeniaSrc "xenia\base\clock.cc") -o $V060ClockExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_guest_clock_test" }
  & $V060ClockExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_guest_clock_test" }
  $Passed++
}

# v0.6.0 (#187, #245, #272): the production guest scheduler, on its fibers and
# dispatch threads. No -Werror, as above.
$SchedulerSrc = Join-Path $TestDir "guest_scheduler_fiber_test.cc"
if (Test-Path $SchedulerSrc) {
  $SchedulerExe = Join-Path $BuildDir "guest_scheduler_fiber_test.exe"
  $SchedulerStubs = Join-Path $TestDir "stubs_guest_scheduler"
  $FiberAsm = Join-Path $Xenia "third_party\boost_context\context\src\asm"
  & $Compiler "-I" $SchedulerStubs @CommonFlags "-w" "-DFMT_HEADER_ONLY" "-pthread" $SchedulerSrc `
    (Join-Path $XeniaSrc "xenia\kernel\guest_scheduler.cc") `
    (Join-Path $XeniaSrc "xenia\base\threading_fiber.cc") `
    (Join-Path $XeniaSrc "xenia\base\mutex.cc") `
    (Join-Path $FiberAsm "make_x86_64_ms_pe_clang_gas.S") `
    (Join-Path $FiberAsm "jump_x86_64_ms_pe_clang_gas.S") -o $SchedulerExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for guest_scheduler_fiber_test" }
  & $SchedulerExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: guest_scheduler_fiber_test" }
  $Passed++
}

foreach ($Wave2Name in @(
  "v060_texture_hash_compare_test",
  "v060_early_submit_tbdr_mali_test",
  "v060_depth_float24_range_test",
  "v060_gpu_rb_vfetch_pack_test",
  "v060_vscr_sat_test",
  "v060_cp_throttle_vblank_test",
  "v060_xam_mu_fpu_state_test"
)) {
  $Src = Join-Path $TestDir "$Wave2Name.cc"
  if (-not (Test-Path $Src)) { continue }
  $Exe = Join-Path $BuildDir "$Wave2Name.exe"
  & $Compiler @CommonFlags "-Werror" $Src -o $Exe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for $Wave2Name" }
  Push-Location $Root
  try {
    & $Exe
    $Wave2Rc = $LASTEXITCODE
  } finally {
    Pop-Location
  }
  if ($Wave2Rc -ne 0) { throw "Test failed: $Wave2Name" }
  $Passed++
}

# PM4 streams through the production packet code, over a fake guest memory (MSVC pragmas, hence no -Wall).
$V060Pm4DrainSrc = Join-Path $TestDir "v060_pm4_drain_test.cc"
if (Test-Path $V060Pm4DrainSrc) {
  $V060Pm4DrainExe = Join-Path $BuildDir "v060_pm4_drain_test.exe"
  $V060Pm4DrainLinked = @("base\ring_buffer.cc", "gpu\register_file.cc") | ForEach-Object { Join-Path $XeniaSrc "xenia\$_" }
  & $Compiler @CommonFlags "-O0" "-w" "-DFMT_HEADER_ONLY" "-pthread" $V060Pm4DrainSrc @V060Pm4DrainLinked -o $V060Pm4DrainExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_pm4_drain_test" }
  & $V060Pm4DrainExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_pm4_drain_test" }
  $Passed++
}

# What happens to a title's VkPipelineCache over the runs of a game (#274).
$V060CacheBudgetSrc = Join-Path $TestDir "v060_pipeline_cache_budget_test.cc"
if (Test-Path $V060CacheBudgetSrc) {
  $V060CacheBudgetExe = Join-Path $BuildDir "v060_pipeline_cache_budget_test.exe"
  & $Compiler @CommonFlags "-Werror" $V060CacheBudgetSrc -o $V060CacheBudgetExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_pipeline_cache_budget_test" }
  & $V060CacheBudgetExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_pipeline_cache_budget_test" }
  $Passed++
}

# The file of the pipelines' binaries (vulkan_pipeline_binary), and the order of the calls to the driver.
$V060BinaryStoreSrc = Join-Path $TestDir "v060_pipeline_binary_store_test.cc"
if (Test-Path $V060BinaryStoreSrc) {
  $V060BinaryStoreExe = Join-Path $BuildDir "v060_pipeline_binary_store_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" $V060BinaryStoreSrc -o $V060BinaryStoreExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_pipeline_binary_store_test" }
  & $V060BinaryStoreExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_pipeline_binary_store_test" }
  $Passed++
}

# The calls of vulkan_pipeline_binary to the driver, over vk* functions made up by the test.
$V060BinaryDriverSrc = Join-Path $TestDir "v060_pipeline_binary_driver_test.cc"
if (Test-Path $V060BinaryDriverSrc) {
  $V060BinaryDriverExe = Join-Path $BuildDir "v060_pipeline_binary_driver_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" `
    "-I" (Join-Path $Xenia "third_party\Vulkan-Headers\include") `
    $V060BinaryDriverSrc -o $V060BinaryDriverExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_pipeline_binary_driver_test" }
  & $V060BinaryDriverExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_pipeline_binary_driver_test" }
  $Passed++
}

# Per-title settings through the production config loader: over the defaults, under the title's own file.
$V060QuirksSrc = Join-Path $TestDir "v060_game_quirks_test.cc"
if (Test-Path $V060QuirksSrc) {
  $V060QuirksExe = Join-Path $BuildDir "v060_game_quirks_test.exe"
  & $Compiler @CommonFlags "-O0" "-w" "-msse4.1" "-DFMT_HEADER_ONLY" $V060QuirksSrc -o $V060QuirksExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_game_quirks_test" }
  & $V060QuirksExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_game_quirks_test" }
  $Passed++
}

# Host viewport of the draws aimed at a Xenos MSAA sample position, from the production draw_util.cc.
$V060ViewportSrc = Join-Path $TestDir "v060_viewport_sample_positions_test.cc"
if (Test-Path $V060ViewportSrc) {
  $V060ViewportExe = Join-Path $BuildDir "v060_viewport_sample_positions_test.exe"
  $V060ViewportLinked = @("register_file.cc", "registers.cc", "xenos.cc") | ForEach-Object { Join-Path $XeniaSrc "xenia\gpu\$_" }
  & $Compiler @CommonFlags "-O0" "-w" "-msse4.1" "-DFMT_HEADER_ONLY" $V060ViewportSrc @V060ViewportLinked -o $V060ViewportExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_viewport_sample_positions_test" }
  & $V060ViewportExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_viewport_sample_positions_test" }
  $Passed++
}

# Where the log of a pause that times out says the command processor is stuck.
$V060PauseReportSrc = Join-Path $TestDir "v060_pause_report_test.cc"
if (Test-Path $V060PauseReportSrc) {
  $V060PauseReportExe = Join-Path $BuildDir "v060_pause_report_test.exe"
  & $Compiler @CommonFlags "-Werror" "-DFMT_HEADER_ONLY" "-pthread" $V060PauseReportSrc -o $V060PauseReportExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_pause_report_test" }
  & $V060PauseReportExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_pause_report_test" }
  $Passed++
}

# v0.6.0 (#271, #272): the UI loop of the Android app context, with threads that
# queue while the UI waits for them. -w: the headers of Xenia warn with g++.
$V060UiLoopSrc = Join-Path $TestDir "v060_ui_loop_test.cc"
if (Test-Path $V060UiLoopSrc) {
  $V060UiLoopExe = Join-Path $BuildDir "v060_ui_loop_test.exe"
  & $Compiler @CommonFlags "-w" "-pthread" $V060UiLoopSrc `
    (Join-Path $XeniaSrc "xenia\ui\windowed_app_context.cc") -o $V060UiLoopExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_ui_loop_test" }
  & $V060UiLoopExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_ui_loop_test" }
  $Passed++
}

# v0.6.0 (#241): the lines logged right before a quick_exit, an abort or a crash
# reach the log file, through the production logger.
$V060LogFlushSrc = Join-Path $TestDir "v060_log_flush_test.cc"
if (Test-Path $V060LogFlushSrc) {
  $V060LogFlushExe = Join-Path $BuildDir "v060_log_flush_test.exe"
  & $Compiler @CommonFlags "-w" "-DFMT_HEADER_ONLY" "-pthread" $V060LogFlushSrc -o $V060LogFlushExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_log_flush_test" }
  & $V060LogFlushExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_log_flush_test" }
  $Passed++
}

# v0.6.0 (#78): NtAllocateVirtualMemory and NtFreeVirtualMemory over the production
# heaps, parts of a reservation and addresses outside the page table included.
$V060VirtualMemorySrc = Join-Path $TestDir "v060_virtual_memory_test.cc"
if (Test-Path $V060VirtualMemorySrc) {
  $V060VirtualMemoryExe = Join-Path $BuildDir "v060_virtual_memory_test.exe"
  & $Compiler @CommonFlags "-w" "-DFMT_HEADER_ONLY" "-pthread" $V060VirtualMemorySrc `
    (Join-Path $XeniaSrc "xenia\base\mutex.cc") -o $V060VirtualMemoryExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_virtual_memory_test" }
  & $V060VirtualMemoryExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_virtual_memory_test" }
  $Passed++
}

# v0.6.0: NtQueryInformationFile(XFileXctdCompressionInformation), with short and
# valid buffers.
$V060QueryFileInformationSrc = Join-Path $TestDir "v060_query_file_information_test.cc"
if (Test-Path $V060QueryFileInformationSrc) {
  $V060QueryFileInformationExe = Join-Path $BuildDir "v060_query_file_information_test.exe"
  & $Compiler @CommonFlags "-w" "-DFMT_HEADER_ONLY" "-pthread" $V060QueryFileInformationSrc -o $V060QueryFileInformationExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_query_file_information_test" }
  & $V060QueryFileInformationExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_query_file_information_test" }
  $Passed++
}

# v0.6.0: KeSaveFloatingPointState and KeRestoreFloatingPointState, f0-f31 and the
# FPSCR with its rounding mode.
$V060FpuStateSrc = Join-Path $TestDir "v060_fpu_state_test.cc"
if (Test-Path $V060FpuStateSrc) {
  $V060FpuStateExe = Join-Path $BuildDir "v060_fpu_state_test.exe"
  & $Compiler @CommonFlags "-w" "-DFMT_HEADER_ONLY" "-pthread" $V060FpuStateSrc -o $V060FpuStateExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_fpu_state_test" }
  & $V060FpuStateExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_fpu_state_test" }
  $Passed++
}

# v0.6.0: the check of a custom driver agrees with the core's own start of Vulkan,
# both on the Android path over fake drivers.
$V060DriverProbeSrc = Join-Path $TestDir "v060_driver_probe_test.cc"
if (Test-Path $V060DriverProbeSrc) {
  $V060DriverProbeExe = Join-Path $BuildDir "v060_driver_probe_test.exe"
  & $Compiler @CommonFlags "-w" "-DFMT_HEADER_ONLY" "-pthread" `
    "-I" (Join-Path $Xenia "third_party\Vulkan-Headers\include") `
    "-I" (Join-Path $TestDir "stubs\android_host") `
    $V060DriverProbeSrc -o $V060DriverProbeExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_driver_probe_test" }
  & $V060DriverProbeExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_driver_probe_test" }
  $Passed++
}

# Mesa drivers opened without the system's Vulkan loader on Mali: the route, the
# swapchain over native buffers and the fallback, over a fake driver and window.
$V060MesaIcdSrc = Join-Path $TestDir "v060_mesa_icd_routing_test.cc"
if (Test-Path $V060MesaIcdSrc) {
  $V060MesaIcdExe = Join-Path $BuildDir "v060_mesa_icd_routing_test.exe"
  & $Compiler @CommonFlags "-w" "-DFMT_HEADER_ONLY" "-pthread" `
    "-I" (Join-Path $Xenia "third_party\Vulkan-Headers\include") `
    "-I" (Join-Path $TestDir "stubs\android_host") `
    $V060MesaIcdSrc -o $V060MesaIcdExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_mesa_icd_routing_test" }
  & $V060MesaIcdExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_mesa_icd_routing_test" }
  $Passed++
}

# v0.6.0: the production shader translator and its interpreters, linked by the
# tests that run translated shaders on this PC. -w: the headers of Xenia and
# glslang warn with g++. The parameters keep GCC below 1 GB of memory.
$ShaderHostSrc = Join-Path $TestDir "xenos_shader_host.cc"
$ShaderHostObj = Join-Path $BuildDir "xenos_shader_host.o"
$ShaderHostFlags = @(
  "-w", "-msse4.1", "-DFMT_HEADER_ONLY",
  "-I", (Join-Path $Xenia "third_party\glslang"),
  "-I", (Join-Path $Xenia "third_party\Vulkan-Headers\include"),
  "-I", $TestDir
)
if (Test-Path $ShaderHostSrc) {
  & $Compiler @CommonFlags @ShaderHostFlags "-O0" `
    "--param" "ggc-min-expand=20" "--param" "ggc-min-heapsize=65536" `
    "-c" $ShaderHostSrc -o $ShaderHostObj
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for xenos_shader_host" }
}

# v0.6.0: the SPIR-V evaluator used by the shader tests, with translated shaders
# of known results.
$V060SpirvEvalSrc = Join-Path $TestDir "v060_spirv_eval_test.cc"
if (Test-Path $V060SpirvEvalSrc) {
  $V060SpirvEvalExe = Join-Path $BuildDir "v060_spirv_eval_test.exe"
  & $Compiler @CommonFlags @ShaderHostFlags $V060SpirvEvalSrc $ShaderHostObj -o $V060SpirvEvalExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_spirv_eval_test" }
  & $V060SpirvEvalExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_spirv_eval_test" }
  $Passed++
}

# v0.6.0 (Xenia Edge d4406a27a, d8572d792, 49a63c978, e4254f50f): what vertex and
# texture fetches and dot products give in translated shaders and in the
# interpreters. The one on the GPU only if the build has generated its bytecode.
$V060ShaderFetchSrc = Join-Path $TestDir "v060_shader_fetch_test.cc"
if (Test-Path $V060ShaderFetchSrc) {
  $V060ShaderFetchExe = Join-Path $BuildDir "v060_shader_fetch_test.exe"
  & $Compiler @CommonFlags @ShaderHostFlags $V060ShaderFetchSrc $ShaderHostObj -o $V060ShaderFetchExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_shader_fetch_test" }
  $V060ShaderFetchArgs = @()
  $GpuShaders = Join-Path $XeniaSrc "xenia\gpu\shaders"
  $GpuInterpreter = Join-Path $GpuShaders "bytecode\vulkan_spirv\ucode_interpreter_vs.h"
  if ((Test-Path $GpuInterpreter) -and (Get-Item $GpuInterpreter).LastWriteTime -ge
      (Get-Item (Join-Path $GpuShaders "ucode_interpreter.vs.glsl")).LastWriteTime) {
    $V060ShaderFetchArgs += $GpuInterpreter
  }
  & $V060ShaderFetchExe @V060ShaderFetchArgs
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_shader_fetch_test" }
  $Passed++
}

# v0.6.0 (Xenia Edge 84cebe4e0, f5540028d): when blending in a 16-bit fixed
# render target remapped to SNORM needs the source without the remap.
$V060Fixed16BlendSrc = Join-Path $TestDir "v060_fixed16_remap_blend_test.cc"
if (Test-Path $V060Fixed16BlendSrc) {
  $V060Fixed16BlendExe = Join-Path $BuildDir "v060_fixed16_remap_blend_test.exe"
  & $Compiler @CommonFlags "-Werror" "-Wno-unused-function" "-Wno-sign-compare" `
    "-I" (Join-Path $Xenia "third_party\Vulkan-Headers\include") `
    $V060Fixed16BlendSrc -o $V060Fixed16BlendExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_fixed16_remap_blend_test" }
  & $V060Fixed16BlendExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_fixed16_remap_blend_test" }
  $Passed++
}

# v0.6.0 (Xenia Edge e43f102a8): which image of a 7e3 render target has the
# current alpha, and the rows, attachments and blending of its 2-bit companion.
$V060Alpha7e3Src = Join-Path $TestDir "v060_alpha_7e3_companion_test.cc"
if (Test-Path $V060Alpha7e3Src) {
  $V060Alpha7e3Exe = Join-Path $BuildDir "v060_alpha_7e3_companion_test.exe"
  & $Compiler @CommonFlags "-Werror" "-Wno-unused-function" "-Wno-sign-compare" `
    "-I" (Join-Path $Xenia "third_party\Vulkan-Headers\include") `
    $V060Alpha7e3Src -o $V060Alpha7e3Exe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_alpha_7e3_companion_test" }
  & $V060Alpha7e3Exe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_alpha_7e3_companion_test" }
  $Passed++
}

# v0.6.0: the blending and write masks of all the attachments of a draw are set in
# the command buffer with VK_EXT_extended_dynamic_state3.
$V060ColorAttachmentStateSrc = Join-Path $TestDir "v060_color_attachment_dynamic_state_test.cc"
if (Test-Path $V060ColorAttachmentStateSrc) {
  $V060ColorAttachmentStateExe = Join-Path $BuildDir "v060_color_attachment_dynamic_state_test.exe"
  & $Compiler @CommonFlags "-Werror" `
    "-I" (Join-Path $Xenia "third_party\Vulkan-Headers\include") `
    $V060ColorAttachmentStateSrc -o $V060ColorAttachmentStateExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_color_attachment_dynamic_state_test" }
  & $V060ColorAttachmentStateExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_color_attachment_dynamic_state_test" }
  $Passed++
}

# v0.6.0 (Xenia Edge 84cebe4e0, f5540028d, e43f102a8): the colors the translated
# pixel shaders give to the render targets, run on this PC. After the block
# compiling xenos_shader_host.o.
$V060ColorOutputSrc = Join-Path $TestDir "v060_color_output_test.cc"
if (Test-Path $V060ColorOutputSrc) {
  $V060ColorOutputExe = Join-Path $BuildDir "v060_color_output_test.exe"
  & $Compiler @CommonFlags @ShaderHostFlags $V060ColorOutputSrc $ShaderHostObj -o $V060ColorOutputExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_color_output_test" }
  & $V060ColorOutputExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_color_output_test" }
  $Passed++
}

# v0.6.0 (#281): who is asked for a profile when a title wants a sign-in, and the
# prompt with real threads over the production message box and text providers.
$V060SigninSrc = Join-Path $TestDir "v060_host_signin_test.cc"
if (Test-Path $V060SigninSrc) {
  $V060SigninExe = Join-Path $BuildDir "v060_host_signin_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" $V060SigninSrc `
    (Join-Path $Cpp "xe_android_message_box.cpp") (Join-Path $Cpp "xe_android_text_input.cpp") `
    (Join-Path $XeniaSrc "xenia\ui\host_message_box.cc") `
    (Join-Path $XeniaSrc "xenia\ui\host_text_input.cc") -o $V060SigninExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_host_signin_test" }
  & $V060SigninExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_host_signin_test" }
  $Passed++
}

# v0.6.0: XInputGetKeystroke through the production Android driver and InputSystem:
# taps, repeats, sticks, players, disconnection and UI.
$V060KeystrokesSrc = Join-Path $TestDir "v060_keystrokes_test.cc"
if (Test-Path $V060KeystrokesSrc) {
  $V060KeystrokesExe = Join-Path $BuildDir "v060_keystrokes_test.exe"
  & $Compiler @CommonFlags "-w" "-DFMT_HEADER_ONLY" "-pthread" $V060KeystrokesSrc -o $V060KeystrokesExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_keystrokes_test" }
  & $V060KeystrokesExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_keystrokes_test" }
  $Passed++
}

# v0.6.0 (#275): the notices of the core that the Android app shows, through the
# production provider: the queue, its limit, and several threads.
$V060HostNotificationSrc = Join-Path $TestDir "v060_host_notification_test.cc"
if (Test-Path $V060HostNotificationSrc) {
  $V060HostNotificationExe = Join-Path $BuildDir "v060_host_notification_test.exe"
  & $Compiler @CommonFlags "-Werror" "-pthread" $V060HostNotificationSrc `
    (Join-Path $XeniaSrc "xenia\ui\host_notification.cc") `
    (Join-Path $Cpp "xe_android_notification.cpp") `
    -o $V060HostNotificationExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_host_notification_test" }
  & $V060HostNotificationExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_host_notification_test" }
  $Passed++
}

# v0.6.0: properties and settings of other players, whose size and type are whatever
# the sender declared, from the JSON of the server to the memory of the title.
$V060ReceivedUserDataSrc = Join-Path $TestDir "v060_received_user_data_test.cc"
if (Test-Path $V060ReceivedUserDataSrc) {
  $V060ReceivedUserDataExe = Join-Path $BuildDir "v060_received_user_data_test.exe"
  & $Compiler @CommonFlags "-w" "-DFMT_HEADER_ONLY" "-pthread" $V060ReceivedUserDataSrc `
    (Join-Path $XeniaSrc "xenia\base\string.cc") `
    (Join-Path $XeniaSrc "xenia\base\utf8.cc") `
    -o $V060ReceivedUserDataExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_received_user_data_test" }
  & $V060ReceivedUserDataExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_received_user_data_test" }
  $Passed++
}

# v0.6.0: a settings file with the key of a CVar that is gone, such as xhttp, through
# the production loader.
$V060RetiredCvarSrc = Join-Path $TestDir "v060_retired_cvar_test.cc"
if (Test-Path $V060RetiredCvarSrc) {
  $V060RetiredCvarExe = Join-Path $BuildDir "v060_retired_cvar_test.exe"
  & $Compiler @CommonFlags "-w" "-O0" "-msse4.1" "-DFMT_HEADER_ONLY" "-pthread" $V060RetiredCvarSrc `
    -o $V060RetiredCvarExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_retired_cvar_test" }
  & $V060RetiredCvarExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_retired_cvar_test" }
  $Passed++
}

# v0.6.0 (#260): which HIR ops can switch the FPCR to the VMX mode, against the sequences.
$V060FpcrVmxOpsSrc = Join-Path $TestDir "v060_fpcr_vmx_ops_test.cc"
if (Test-Path $V060FpcrVmxOpsSrc) {
  $V060FpcrVmxOpsExe = Join-Path $BuildDir "v060_fpcr_vmx_ops_test.exe"
  & $Compiler @CommonFlags "-w" $V060FpcrVmxOpsSrc `
    (Join-Path $XeniaSrc "xenia\cpu\hir\opcodes.cc") `
    -o $V060FpcrVmxOpsExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_fpcr_vmx_ops_test" }
  & $V060FpcrVmxOpsExe $Cpp
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_fpcr_vmx_ops_test" }
  $Passed++
}

# v0.6.0: the sessions of Xbox Live, from a title's create to another's search,
# over the production XLiveAPI, XSession and JSON.
$V060LiveSessionsSrc = Join-Path $TestDir "v060_live_sessions_test.cc"
if (Test-Path $V060LiveSessionsSrc) {
  $V060LiveSessionsExe = Join-Path $BuildDir "v060_live_sessions_test.exe"
  & $Compiler @CommonFlags "-w" "-DFMT_HEADER_ONLY" "-pthread" $V060LiveSessionsSrc `
    (Join-Path $XeniaSrc "xenia\base\string.cc") `
    (Join-Path $XeniaSrc "xenia\base\utf8.cc") `
    "-lws2_32" -o $V060LiveSessionsExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_live_sessions_test" }
  & $V060LiveSessionsExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_live_sessions_test" }
  $Passed++
}

# The profiles as the app lists them, with the online XUID a title is given.
$ProfileStandaloneSrc = Join-Path $TestDir "profile_standalone_test.cc"
if (Test-Path $ProfileStandaloneSrc) {
  $ProfileStandaloneExe = Join-Path $BuildDir "profile_standalone_test.exe"
  & $Compiler @CommonFlags "-w" "-DFMT_HEADER_ONLY" "-pthread" $ProfileStandaloneSrc `
    (Join-Path $XeniaSrc "xenia\kernel\xam\profile_standalone.cc") `
    (Join-Path $XeniaSrc "xenia\base\string.cc") `
    (Join-Path $XeniaSrc "xenia\base\utf8.cc") `
    -o $ProfileStandaloneExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for profile_standalone_test" }
  & $ProfileStandaloneExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: profile_standalone_test" }
  $Passed++
}

# v0.6.0: gamer pictures read by image ID, within the title's texture.
$V060GamerpicTileSrc = Join-Path $TestDir "v060_gamerpic_tile_test.cc"
if (Test-Path $V060GamerpicTileSrc) {
  $V060GamerpicTileExe = Join-Path $BuildDir "v060_gamerpic_tile_test.exe"
  & $Compiler @CommonFlags "-w" $V060GamerpicTileSrc -o $V060GamerpicTileExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_gamerpic_tile_test" }
  & $V060GamerpicTileExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_gamerpic_tile_test" }
  $Passed++
}

# v0.6.0 (#242): the startup of XHttp and the tokens of XAuth, as a title calls them.
$V060XamNetExportsSrc = Join-Path $TestDir "v060_xam_net_exports_test.cc"
if (Test-Path $V060XamNetExportsSrc) {
  $V060XamNetExportsExe = Join-Path $BuildDir "v060_xam_net_exports_test.exe"
  & $Compiler @CommonFlags "-w" "-DFMT_HEADER_ONLY" "-pthread" $V060XamNetExportsSrc `
    (Join-Path $XeniaSrc "xenia\base\string.cc") `
    (Join-Path $XeniaSrc "xenia\base\utf8.cc") `
    "-lws2_32" -o $V060XamNetExportsExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_xam_net_exports_test" }
  & $V060XamNetExportsExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_xam_net_exports_test" }
  $Passed++
}

# v0.6.0 (Xenia Edge 5eede7b21): the actions a title adds to gamercards (XCustom).
$V060XamInfoExportsSrc = Join-Path $TestDir "v060_xam_info_exports_test.cc"
if (Test-Path $V060XamInfoExportsSrc) {
  $V060XamInfoExportsExe = Join-Path $BuildDir "v060_xam_info_exports_test.exe"
  & $Compiler @CommonFlags "-w" "-DFMT_HEADER_ONLY" "-pthread" $V060XamInfoExportsSrc `
    (Join-Path $XeniaSrc "xenia\base\string.cc") `
    (Join-Path $XeniaSrc "xenia\base\utf8.cc") `
    -o $V060XamInfoExportsExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_xam_info_exports_test" }
  & $V060XamInfoExportsExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_xam_info_exports_test" }
  $Passed++
}

# v0.6.0: the round trip to each P2P peer in the status the app reads, between two
# production managers over libjuice on the loopback network.
$V060P2pRttSrc = Join-Path $TestDir "v060_p2p_rtt_test.cc"
if (Test-Path $V060P2pRttSrc) {
  $V060P2pRttExe = Join-Path $BuildDir "v060_p2p_rtt_test.exe"
  $Juice = Join-Path $Xenia "third_party\libjuice"
  $JuiceObjs = @()
  foreach ($JuiceSrc in Get-ChildItem (Join-Path $Juice "src\*.c")) {
    $JuiceObj = Join-Path $BuildDir ("juice_" + $JuiceSrc.BaseName + ".o")
    & $Compiler "-x" "c" "-std=gnu11" "-O1" "-w" "-DJUICE_STATIC" "-DJUICE_EXPORTS" `
      "-I" (Join-Path $Juice "include") "-I" (Join-Path $Juice "include\juice") "-I" (Join-Path $Juice "src") `
      "-c" $JuiceSrc.FullName -o $JuiceObj
    if ($LASTEXITCODE -ne 0) { throw "Compile failed for libjuice $($JuiceSrc.Name)" }
    $JuiceObjs += $JuiceObj
  }
  & $Compiler @CommonFlags "-w" "-DFMT_HEADER_ONLY" "-DJUICE_STATIC" "-pthread" "-I" (Join-Path $Juice "include") `
    $V060P2pRttSrc (Join-Path $XeniaSrc "xenia\kernel\net\stun_probe.cc") `
    @JuiceObjs "-lws2_32" "-lbcrypt" "-liphlpapi" -o $V060P2pRttExe
  if ($LASTEXITCODE -ne 0) { throw "Compile failed for v060_p2p_rtt_test" }
  & $V060P2pRttExe
  if ($LASTEXITCODE -ne 0) { throw "Test failed: v060_p2p_rtt_test" }
  $Passed++
}

Write-Output "test-native-logic.ps1: PASS ($Passed suite(s) passed on Windows host via $Compiler)"
