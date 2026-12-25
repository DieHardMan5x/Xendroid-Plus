#!/usr/bin/env bash
# Pure-logic native tests (no Vulkan): presentation policy, frame-generation
# schedule, the pipeline cache file store, the guest vblank pacer, the native crash
# record (written from a real fault handler), the changed-settings lines, the guest
# frame stats, the adaptive audio buffer, the audio drivers' block processing,
# the XEX header and title update patch bounds, the names installed content
# packages take, the socket option values, the XNet startup parameters, the shader
# jumps translated as if and else, the barriers between exporting draws, and the
# software RTZ ALU / EDRAM alias / centroid clamp helpers.
# They need only a C++20 compiler.
# With XENDROID_NDK, also host threads: APCs alerted at once to several threads,
# and waits given the same handle twice.
#
# Compiler: $CXX (default c++). On a host without one (no libstdc++/glibc headers,
# as in a bare WSL), set XENDROID_NDK to an NDK root: the tests are then built as
# static x86_64 Android executables, which a Linux kernel runs directly.
set -euo pipefail
root="$(realpath "$(dirname "${BASH_SOURCE[0]}")/..")"
build="${XENDROID_HOST_TEST_BUILD:-$root/build/native-logic-tests}"
mkdir -p "$build"
cpp="$root/emulator-core/src/main/cpp"
test="$root/emulator-core/src/test/cpp"
if [[ -n "${XENDROID_NDK:-}" ]]; then
    cxx=("$XENDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/x86_64-linux-android29-clang++" -static)
    export TMPDIR="${TMPDIR:-/tmp}"
    dl=()
else
    cxx=("${CXX:-c++}")
    dl=(-ldl)   # dladdr/dl_iterate_phdr before glibc 2.34
fi
# SSSE3 is not part of the x86-64 baseline, and conversion.h uses
# _mm_shuffle_epi8 for the 5.1 -> 2.0 downmix.
arch=()
if [[ "$(uname -m)" == "x86_64" ]]; then
    arch=(-mssse3)
fi
flags=(-std=c++20 -O1 -Wall "${arch[@]}" -I "$cpp" -I "$cpp/xenia" -I "$cpp/xenia/src" -I "$test/stubs")
for name in presentation_runtime_test pipeline_cache_file_test vblank_pacer_test smart_frame_pacer_test changed_settings_test frame_stats_test audio_buffer_tuner_test audio_block_renderer_test xex_header_test fatx_package_name_test socket_option_test xnet_startup_test structured_jumps_test draw_export_tracker_test gpu_compat_perf_test xam_live_signin_test jit_frame_start_test bench_tools_logic_test; do
    "${cxx[@]}" "${flags[@]}" "$test/$name.cc" -o "$build/$name"
done
# C01: the crash record is a source file of its own (signal-handler code).
"${cxx[@]}" "${flags[@]}" "$test/crash_record_test.cc" "$cpp/xe_crash_record.cpp" -o "$build/crash_record_test" "${dl[@]}"
"${cxx[@]}" "${flags[@]}" "$test/string_key_test.cc" "$cpp/xenia/src/xenia/base/utf8.cc" -o "$build/string_key_test"
"$build/presentation_runtime_test"
"$build/pipeline_cache_file_test" "$build/pipeline-cache-scratch"
"$build/vblank_pacer_test"
"$build/smart_frame_pacer_test"
"$build/changed_settings_test"
"$build/frame_stats_test"
"$build/audio_buffer_tuner_test"
"$build/audio_block_renderer_test"
"$build/xex_header_test"
"$build/fatx_package_name_test"
"$build/socket_option_test"
"$build/xnet_startup_test"
"$build/structured_jumps_test"
"$build/draw_export_tracker_test"
"$build/gpu_compat_perf_test"
"$build/xam_live_signin_test"
"$build/jit_frame_start_test"
"$build/bench_tools_logic_test"
"$build/crash_record_test" "$build/crash-record-scratch"
"$build/string_key_test"
"${cxx[@]}" "${flags[@]}" "$test/lote16_upstream_test.cc" \
    "$cpp/xenia/src/xenia/base/string.cc" \
    "$cpp/xenia/src/xenia/base/utf8.cc" -o "$build/lote16_upstream_test"
"$build/lote16_upstream_test" "$cpp/xenia/src/xenia/cpu/backend/a64"
"${cxx[@]}" "${flags[@]}" -pthread "$test/shader_translation_wait_test.cc" -o "$build/shader_translation_wait_test"
"$build/shader_translation_wait_test" "$cpp/xenia/src/xenia"
"${cxx[@]}" "${flags[@]}" -pthread "$test/hotfix_032_test.cc" -o "$build/hotfix_032_test"
"$build/hotfix_032_test" "$cpp"
"${cxx[@]}" "${flags[@]}" "$test/wave1_native_port_opts_test.cc" -o "$build/wave1_native_port_opts_test"
"$build/wave1_native_port_opts_test" "$cpp"
"${cxx[@]}" "${flags[@]}" "$test/wave2_native_port_opts_test.cc" -o "$build/wave2_native_port_opts_test"
"$build/wave2_native_port_opts_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -DXE_DISABLE_ANDROID_DLOPEN=1 "$test/wave3_jit_hle_logic_test.cc" -o "$build/wave3_jit_hle_logic_test"
"$build/wave3_jit_hle_logic_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -DXE_DISABLE_ANDROID_DLOPEN=1 "$test/wave4_crossblock_jprof_logic_test.cc" -o "$build/wave4_crossblock_jprof_logic_test"
"$build/wave4_crossblock_jprof_logic_test" "$cpp" "$build/wave4-scratch"
"${cxx[@]}" "${flags[@]}" "$test/wave5_universal_perf_test.cc" -o "$build/wave5_universal_perf_test"
"$build/wave5_universal_perf_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -pthread "$test/gpu_pipeline_async_test.cc" -o "$build/gpu_pipeline_async_test"
"$build/gpu_pipeline_async_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -pthread "$test/gpu_zerocopy_upload_test.cc" -o "$build/gpu_zerocopy_upload_test"
"$build/gpu_zerocopy_upload_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -pthread "$test/gpu_draw_cuts_test.cc" -o "$build/gpu_draw_cuts_test"
"$build/gpu_draw_cuts_test" "$cpp"
"${cxx[@]}" "${flags[@]}" "$test/wave6_cpu_kernel_edge_test.cc" -o "$build/wave6_cpu_kernel_edge_test"
"$build/wave6_cpu_kernel_edge_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -DXE_DISABLE_ANDROID_DLOPEN=1 "$test/audio_adpf_logic_test.cc" -o "$build/audio_adpf_logic_test"
"$build/audio_adpf_logic_test" "$cpp"
"${cxx[@]}" "${flags[@]}" "$test/gpu_resolve_opts_test.cc" -o "$build/gpu_resolve_opts_test"
"$build/gpu_resolve_opts_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -pthread "$test/gpu_submit_worker_test.cc" -o "$build/gpu_submit_worker_test"
"$build/gpu_submit_worker_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -pthread "$test/gpu_pm4_ib_cache_test.cc" -o "$build/gpu_pm4_ib_cache_test"
"$build/gpu_pm4_ib_cache_test" "$cpp"
"${cxx[@]}" "${flags[@]}" "$test/wave6_onda4a_rt_quirks_test.cc" -o "$build/wave6_onda4a_rt_quirks_test"
"$build/wave6_onda4a_rt_quirks_test" "$cpp"
"${cxx[@]}" "${flags[@]}" "$test/wave6_onda4b_wx_a64_test.cc" -o "$build/wave6_onda4b_wx_a64_test"
"$build/wave6_onda4b_wx_a64_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -I "$cpp/xenia/third_party/Vulkan-Headers/include" -DXE_DISABLE_ANDROID_DLOPEN=1 "$test/wave6_onda4c_platform_test.cc" -o "$build/wave6_onda4c_platform_test"
"$build/wave6_onda4c_platform_test" "$cpp"
# Wave 7 Onda 1 (1A GPU P0 hardening, 1B CPU/W^X/POSIX P0, 1C platform/present_timing P0).
"${cxx[@]}" "${flags[@]}" -pthread "$test/wave7_onda1a_gpu_p0_test.cc" -o "$build/wave7_onda1a_gpu_p0_test"
"$build/wave7_onda1a_gpu_p0_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -pthread "$test/wave7_onda1b_cpu_wx_test.cc" -o "$build/wave7_onda1b_cpu_wx_test"
"$build/wave7_onda1b_cpu_wx_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -I "$cpp/xenia/third_party/Vulkan-Headers/include" -DXE_DISABLE_ANDROID_DLOPEN=1 "$test/wave7_onda1c_platform_present_test.cc" -o "$build/wave7_onda1c_platform_present_test"
"$build/wave7_onda1c_platform_present_test" "$root"
# Wave 7 Onda 2 (2A CPU/XeniOS/clock/watchdog, 2B GPU/SPIR-V/TBDR/memexport, 2C platform hygiene/pre-rotation).
"${cxx[@]}" "${flags[@]}" -Wno-attributes -pthread "$test/wave7_onda2a_cpu_xenios_test.cc" -o "$build/wave7_onda2a_cpu_xenios_test"
"$build/wave7_onda2a_cpu_xenios_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -Wno-attributes -pthread "$test/wave7_onda2b_gpu_spirv_test.cc" -o "$build/wave7_onda2b_gpu_spirv_test"
"$build/wave7_onda2b_gpu_spirv_test" "$root"
"${cxx[@]}" "${flags[@]}" -Wno-attributes -pthread -I "$cpp/xenia/third_party/Vulkan-Headers/include" -DXE_DISABLE_ANDROID_DLOPEN=1 "$test/wave7_onda2c_platform_hygiene_test.cc" -o "$build/wave7_onda2c_platform_hygiene_test"
(cd "$root" && "$build/wave7_onda2c_platform_hygiene_test")
# Wave 7 Onda 3 (3A desc buffer/rings, 3B mem watch/tex XXH3, 3C OPAQUE_FD/D24S8/ARMv8.2, 3D content/disc/UI, 3E #153 pause guard).
"${cxx[@]}" "${flags[@]}" -Wno-attributes "$test/wave7_onda3a_vk_desc_rings_test.cc" -o "$build/wave7_onda3a_vk_desc_rings_test"
"$build/wave7_onda3a_vk_desc_rings_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -Wno-attributes -pthread "$test/wave7_onda3b_mem_watch_tex_test.cc" -o "$build/wave7_onda3b_mem_watch_tex_test"
"$build/wave7_onda3b_mem_watch_tex_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -Wno-attributes "$test/wave7_onda3c_ram_d24_arch_test.cc" -o "$build/wave7_onda3c_ram_d24_arch_test"
"$build/wave7_onda3c_ram_d24_arch_test" "$root"
"${cxx[@]}" "${flags[@]}" -Wno-attributes "$test/wave7_onda3d_content_disc_test.cc" -o "$build/wave7_onda3d_content_disc_test"
"$build/wave7_onda3d_content_disc_test" "$root"
"${cxx[@]}" "${flags[@]}" -Wno-attributes -pthread "$test/wave7_onda3e_pause_guard_test.cc" -o "$build/wave7_onda3e_pause_guard_test"
"$build/wave7_onda3e_pause_guard_test" "$root"
"${cxx[@]}" "${flags[@]}" -Wno-attributes -pthread "$test/wave7_onda3f_readback_fix_test.cc" -o "$build/wave7_onda3f_readback_fix_test"
"$build/wave7_onda3f_readback_fix_test" "$root"
# Wave 7 Onda 4 (4A FP16 CAS/SGSR + D24S8 + Mali/PanVK, 4B Pause/XMA fix + OPAQUE_FD Ph2, 4C XSAV JNI + Android clean-room).
"${cxx[@]}" "${flags[@]}" -Wno-attributes "$test/wave7_onda4a_gpu_mobile_test.cc" -o "$build/wave7_onda4a_gpu_mobile_test"
"$build/wave7_onda4a_gpu_mobile_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -Wno-attributes -pthread "$test/wave7_onda4b_ram_pause_fix_test.cc" -o "$build/wave7_onda4b_ram_pause_fix_test"
"$build/wave7_onda4b_ram_pause_fix_test" "$root"
"${cxx[@]}" "${flags[@]}" -Wno-attributes "$test/wave7_onda4c_xsav_jni_contract_test.cc" -o "$build/wave7_onda4c_xsav_jni_contract_test"
"$build/wave7_onda4c_xsav_jni_contract_test" "$root"
# Wave 7 Onda 5 (5B ZeroFG FP16 parity + CAS 5-tap docs + ARLC V2 A64 codegen fingerprint).
"${cxx[@]}" "${flags[@]}" -Wno-attributes "$test/wave7_onda5b_engine_p2_test.cc" -o "$build/wave7_onda5b_engine_p2_test"
"$build/wave7_onda5b_engine_p2_test" "$cpp"
# RC 0.5.0 pre-PR fix #160 (Android/Linux dladdr fiber crash symbolization).
"${cxx[@]}" "${flags[@]}" -Wno-attributes "$test/fiber_crash_dladdr_test.cc" -o "$build/fiber_crash_dladdr_test"
"$build/fiber_crash_dladdr_test" "$cpp"
# RC 0.5.0 root fix: Fable II MSAA float24 sample-rate shading & D24S8 probe.
"${cxx[@]}" "${flags[@]}" -Wno-attributes "$test/gpu_float24_sample_rate_test.cc" -o "$build/gpu_float24_sample_rate_test"
"$build/gpu_float24_sample_rate_test" "$cpp"
# RC 0.5.0 root fix: WWE 2K15 (#174) SPIR-V dynamic float constant OOB bounds check.
"${cxx[@]}" "${flags[@]}" -Wno-attributes "$test/gpu_spirv_const_oob_test.cc" -o "$build/gpu_spirv_const_oob_test"
"$build/gpu_spirv_const_oob_test" "$cpp"
# RC 0.5.0 root fix: Forza Horizon 1 & 2 (#65) merge_tiling_bands intra-band replay & 64-bit bin select.
"${cxx[@]}" "${flags[@]}" -Wno-attributes "$test/gpu_tiling_band_merge_test.cc" -o "$build/gpu_tiling_band_merge_test"
"$build/gpu_tiling_band_merge_test" "$cpp"
# v0.5.1 Wave A & B: UMA/ADPF/SPIR-V non-finite (BUG-09/10/16/20), in-pass resolve (BUG-01..04/12), merge_tiling_bands (BUG-05..08).
"${cxx[@]}" "${flags[@]}" -Wno-attributes -pthread "$test/v051_wave_a_logic_test.cc" -o "$build/v051_wave_a_logic_test"
"$build/v051_wave_a_logic_test" "$root"
"${cxx[@]}" "${flags[@]}" -Werror "$test/in_pass_resolve_logic_test.cc" -o "$build/in_pass_resolve_logic_test"
"$build/in_pass_resolve_logic_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -Werror "$test/tiling_band_merge_logic_test.cc" -o "$build/tiling_band_merge_logic_test"
"$build/tiling_band_merge_logic_test" "$cpp"
# RC 0.5.0 root fix: XmaContextNew concurrency/atomics/parser & GuestScheduler XMA fiber fairness (#66/#167/COD).
"${cxx[@]}" "${flags[@]}" -Wno-attributes -pthread "$test/xma_context_concurrency_test.cc" -o "$build/xma_context_concurrency_test"
"$build/xma_context_concurrency_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -Wno-attributes -pthread "$test/guest_scheduler_fairness_xma_test.cc" -o "$build/guest_scheduler_fairness_xma_test"
"$build/guest_scheduler_fairness_xma_test" "$cpp"
# v0.5.1 Wave C CPU/Kernel (BUG-18 direct-ready WakeForSignal/WakeCpu/XEvent::Pulse, BUG-17 HLE fast-paths & A64 inline).
"${cxx[@]}" "${flags[@]}" -Wno-attributes -pthread "$test/v051_wave_c_cpu_test.cc" -o "$build/v051_wave_c_cpu_test"
"$build/v051_wave_c_cpu_test" "$cpp"
# v0.5.1 Wave C GPU (BUG-19 strict ZPD on-demand lock-free physical read-watch).
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/zpd_strict_watch_logic_test.cc" -o "$build/zpd_strict_watch_logic_test"
"$build/zpd_strict_watch_logic_test" "$cpp"
# v0.5.1 Wave D (BUG-14/15 resolve-dest promotion/columns/2D arrays).
"${cxx[@]}" "${flags[@]}" -Werror "$test/v051_wave_d_resolve_dest_test.cc" -o "$build/v051_wave_d_resolve_dest_test"
"$build/v051_wave_d_resolve_dest_test" "$cpp"
# v0.5.1 Wave D (BUG-13 split D24S8 precision probe & aliasing guard).
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/v051_wave_d_d24s8_probe_test.cc" -o "$build/v051_wave_d_d24s8_probe_test"
"$build/v051_wave_d_d24s8_probe_test" "$cpp"
# v0.5.1 Wave D (BUG-21 VK_EXT_sample_locations & depth_bias auto-fallback).
"${cxx[@]}" "${flags[@]}" -Werror "$test/v051_wave_d_sample_locations_test.cc" -o "$build/v051_wave_d_sample_locations_test"
"$build/v051_wave_d_sample_locations_test" "$cpp"
# v0.5.1 Wave D (BUG-22 DrawReplacesArea multi-RT, depth/stencil aspect split & 4x->2x clear).
"${cxx[@]}" "${flags[@]}" -Werror "$test/v051_wave_d_draw_replaces_test.cc" -o "$build/v051_wave_d_draw_replaces_test"
"$build/v051_wave_d_draw_replaces_test" "$cpp"
# v0.5.1 Wave D (BUG-23 VFS cache partition isolation, LRU quota & 6 GiB guard).
"${cxx[@]}" "${flags[@]}" -Werror "$test/v051_wave_d_vfs_cache_test.cc" -o "$build/v051_wave_d_vfs_cache_test"
"$build/v051_wave_d_vfs_cache_test" "$cpp"
# v0.5.1 Xenolith Lote 1 (A2: SPIR-V translator fixes + kLineLoop IB).
"${cxx[@]}" "${flags[@]}" -Werror "$test/xenolith_spirv_lineloop_test.cc" -o "$build/xenolith_spirv_lineloop_test"
"$build/xenolith_spirv_lineloop_test" "$cpp"
# v0.5.1 Xenolith Lote 1 (A6: AAudio DrainWhileDisconnected deadlock fix + stall watchdog).
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/xenolith_aaudio_watchdog_test.cc" -o "$build/xenolith_aaudio_watchdog_test"
"$build/xenolith_aaudio_watchdog_test" "$cpp"
# v0.5.1 Xenolith Lote 1 (A7/B8/B9/B10/B15: Mali stability, acquire semaphore, held signals, CMake glob, CP Pause).
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/xenolith_mali_stability_cp_test.cc" -o "$build/xenolith_mali_stability_cp_test"
"$build/xenolith_mali_stability_cp_test" "$cpp"
# v0.5.1 Xenolith Lote 1 (A1/A9/B14/B16/B17: Qualcomm zero-copy guard, submission budget, resolution scale, host_condition quirks, probe).
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/xenolith_gpu_quirks_budget_test.cc" -o "$build/xenolith_gpu_quirks_budget_test"
"$build/xenolith_gpu_quirks_budget_test" "$cpp"
# v0.5.1 Xenolith Lote 1 (A8: bit_range::AnySetInRange, arm64_simd CopyAndSwap/scanners, Guard D3/D4).
"${cxx[@]}" "${flags[@]}" -Werror "$test/xenolith_simd_bitrange_test.cc" -o "$build/xenolith_simd_bitrange_test"
"$build/xenolith_simd_bitrange_test" "$cpp"
# v0.5.1 Xenolith Lote 2 (A8 LDAPR, A3 [membase, wN, uxtw]+FP swap, A4 cross-block FPCR + TryEmitInlineHleSync guard).
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/xenolith_a64_fpcr_codegen_test.cc" -o "$build/xenolith_a64_fpcr_codegen_test"
"$build/xenolith_a64_fpcr_codegen_test" "$cpp"
# v0.5.1 Xenolith Lote 2 (B1 vexptefp/vlogefp leaf helpers, B2 vmrghb/lb, B3 LoadV128Const, B5 A64/PPC opts & Guard D4).
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/xenolith_a64_b1_b5_test.cc" -o "$build/xenolith_a64_b1_b5_test"
"$build/xenolith_a64_b1_b5_test" "$cpp"
# v0.5.1 Xenolith Lote 2 (B4 Mbed TLS ARMv8 crypto + RtlComputeCrc32 HW + Guards D3/D6).
mbed_dir="$cpp/xenia/third_party/mbedtls"
mbed_xenia="$cpp/xenia/third_party/mbedtls-xenia"
mbed_objs=()
for mbed_c in "$mbed_dir/library/aes.c" "$mbed_dir/library/aesce.c" "$mbed_dir/library/sha1.c" "$mbed_dir/library/sha256.c" "$mbed_dir/library/platform_util.c" "$mbed_xenia/sha1_armv8.c"; do
    mbed_obj="$build/mbedtls_$(basename "${mbed_c%.c}").o"
    "${cxx[@]}" -x c -std=c17 -O1 -Wall -Wextra -Wno-unused-parameter -I "$mbed_dir/include" -I "$mbed_xenia" '-DMBEDTLS_CONFIG_FILE="xenia_mbedtls_config.h"' -c "$mbed_c" -o "$mbed_obj"
    mbed_objs+=("$mbed_obj")
done
"${cxx[@]}" "${flags[@]}" -Werror -pthread -I "$mbed_dir/include" -I "$mbed_xenia" '-DMBEDTLS_CONFIG_FILE="xenia_mbedtls_config.h"' "$test/xenolith_crypto_crc32_test.cc" "${mbed_objs[@]}" -o "$build/xenolith_crypto_crc32_test"
"$build/xenolith_crypto_crc32_test" "$cpp"
# v0.5.1 Xenolith Lote 2 (A5 VFS cache0/cache1 + Guards D5/D7, B6 XTimer ABBA, B7 Relaunch, B11 STFS save_xuid).
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/xenolith_vfs_xtimer_relaunch_test.cc" -o "$build/xenolith_vfs_xtimer_relaunch_test"
"$build/xenolith_vfs_xtimer_relaunch_test" "$cpp"
# XSAV v2/v3 core + adversarial suites (lz4.c + byte_stream.cc + xxhash header-only).
for xsav_name in xsav_v2_logic_test xsav_v2_adversarial_test; do
    if [[ -f "$test/$xsav_name.cc" ]]; then
        "${cxx[@]}" "${flags[@]}" -Wno-attributes -pthread \
            "$test/$xsav_name.cc" \
            "$cpp/xenia/src/xenia/base/byte_stream.cc" \
            "$cpp/xenia/third_party/lz4/lz4.c" \
            -o "$build/$xsav_name"
        "$build/$xsav_name" "$cpp"
    fi
done
# RC 0.5.1 #187: fiber TLS pin across RunBlockingIo/BlockCurrentThread & xe_global_mutex multi-thread stress.
"${cxx[@]}" "${flags[@]}" -Wno-attributes -Wno-unused-function -Wno-sign-compare -Werror -pthread "$test/fiber_tls_migration_test.cc" \
    "$cpp/xenia/src/xenia/base/mutex.cc" -o "$build/fiber_tls_migration_test"
"$build/fiber_tls_migration_test" "$cpp"
# v0.5.2 PR #193: ZPD slot report handle index.
"${cxx[@]}" "${flags[@]}" -Werror "$test/zpd_slot_index_test.cc" -o "$build/zpd_slot_index_test"
"$build/zpd_slot_index_test" "$cpp"
# v0.5.1 #181: System Link UDP room-code relay (XDR1 codec & transport wiring).
"${cxx[@]}" "${flags[@]}" -Werror "$test/systemlink_relay_test.cc" -o "$build/systemlink_relay_test"
"$build/systemlink_relay_test" "$cpp"
# v0.5.2 Phase 1A: RFC 5389 STUN probe & NAT classification.
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/stun_probe_codec_test.cc" \
    "$cpp/xenia/src/xenia/kernel/net/stun_probe.cc" -o "$build/stun_probe_codec_test"
"$build/stun_probe_codec_test"
# v0.5.2 Phase 1A: Direct P2P (XDP2/XDL2) codec, invite tokens & loopback guard.
"${cxx[@]}" "${flags[@]}" -Werror "$test/systemlink_p2p_codec_test.cc" -o "$build/systemlink_p2p_codec_test"
"$build/systemlink_p2p_codec_test" "$cpp"
# v0.5.2 Phase 1B: Netplay RFC 3986 URL utils, XLiveAPI JSON helpers, CSV & NAT mapping.
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/netplay_url_xlive_test.cc" \
    "$cpp/xenia/src/xenia/kernel/util/url_utils.cc" \
    "$cpp/xenia/src/xenia/kernel/json/base_object_json.cc" \
    "$cpp/xenia/src/xenia/kernel/json/http_response_object_json.cc" \
    "$cpp/xenia/src/xenia/kernel/net/stun_probe.cc" \
    -o "$build/netplay_url_xlive_test"
"$build/netplay_url_xlive_test" "$cpp"
# v0.5.2 pre-merge: XLiveAPI async init/cancel/shutdown controller & API address normalization.
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/xlive_init_controller_test.cc" \
    -o "$build/xlive_init_controller_test"
"$build/xlive_init_controller_test"
# v0.5.4: NetworkAdapterManager Android adapter discovery & lock-protected getters race test.
"${cxx[@]}" -I "$test/stubs_net_adapter" "${flags[@]}" \
    -I "$cpp/xenia/third_party/fmt/include" -DFMT_HEADER_ONLY -Werror -pthread \
    "$test/network_adapter_manager_test.cc" \
    "$cpp/xenia/src/xenia/kernel/util/network_adapter_manager_android.cc" \
    -o "$build/network_adapter_manager_test"
"$build/network_adapter_manager_test"
# v0.5.5: HostTransport 64-bit native socket sentinel & non-blocking Accept EAGAIN behavior test.
"${cxx[@]}" -I "$test/stubs_host_transport" "${flags[@]}" \
    -Wno-sign-compare -Wno-unused-function -Werror -pthread \
    "$test/host_transport_accept_test.cc" \
    "$cpp/xenia/src/xenia/kernel/host_transport.cc" \
    "$cpp/xenia/src/xenia/kernel/host_transport_posix.cc" \
    -o "$build/host_transport_accept_test"
"$build/host_transport_accept_test" "$cpp"
# v0.5.6: Persistent POSIX worker pool for JNI calls originating on guest fibers.
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/jni_worker_pool_test.cc" \
    -o "$build/jni_worker_pool_test"
"$build/jni_worker_pool_test"
# v0.5.6: XamLoaderLaunchTitle target resolution (XLAUNCH_KEYWORD_DEFAULT_APP "" vs DASH).
"${cxx[@]}" "${flags[@]}" -Werror "$test/xam_loader_util_test.cc" \
    -o "$build/xam_loader_util_test"
"$build/xam_loader_util_test"
# v0.5.6: XStorage backend compatibility filtering (RDR TU0 vs 2014 TMS archive).
"${cxx[@]}" "${flags[@]}" -Werror "$test/xstorage_compat_test.cc" \
    -o "$build/xstorage_compat_test"
"$build/xstorage_compat_test"
# v0.5.2 pre-merge: Lossless.dll PeImage::open status classification (NotInstalled vs UnreadableFile vs NotPE).
cat > "$build/lsfg_dxbc_stub.cc" <<'EOF'
#include "lsfg_dxbc.h"
namespace lsfg {
bool translateDxbc(const uint8_t*, uint32_t, std::vector<uint32_t>&) { return false; }
}
EOF
"${cxx[@]}" -std=c++20 -O1 -Wall -Wextra -Werror \
    -I "$cpp/third_party/lsfg" -I "$test/stubs" \
    "$test/lsfg_dll_status_test.cc" "$cpp/third_party/lsfg/lsfg_dll.cpp" "$build/lsfg_dxbc_stub.cc" \
    -o "$build/lsfg_dll_status_test"
"$build/lsfg_dll_status_test"
# v0.6.0 Onda 1: Core CPU topology, PM4 NOP skipper, Audio pacer, Log sink, Input latch, Vulkan tier,
# GPU/Kernel/XAM/Halo 3 structural fixes, and LivePatchController (15 suites).
"${cxx[@]}" "${flags[@]}" -Werror "$test/v060_cpu_topology_affinity_test.cc" \
    "$cpp/xenia/src/xenia/base/cpu_topology.cc" -o "$build/v060_cpu_topology_affinity_test"
"$build/v060_cpu_topology_affinity_test" "$cpp"
"${cxx[@]}" "${flags[@]}" -Werror "$test/v060_live_patch_controller_test.cc" \
    "$cpp/xenia/src/xenia/patcher/live_patch_controller.cc" -o "$build/v060_live_patch_controller_test"
"$build/v060_live_patch_controller_test"
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/live_patch_restore_test.cc" \
    "$cpp/xenia/src/xenia/patcher/live_patch_controller.cc" -o "$build/live_patch_restore_test"
"$build/live_patch_restore_test"
"${cxx[@]}" "${flags[@]}" -Werror "$test/v060_pm4_nop_skipper_test.cc" -o "$build/v060_pm4_nop_skipper_test"
"$build/v060_pm4_nop_skipper_test"
"${cxx[@]}" "${flags[@]}" -Werror "$test/v060_netplay_session_join_e2e_test.cc" -o "$build/v060_netplay_session_join_e2e_test"
"$build/v060_netplay_session_join_e2e_test" "$cpp"
for entry in \
    "v060_audio_pacer_exact_test:0" \
    "v060_batched_log_sink_test:1" \
    "v060_input_press_latch_test:0" \
    "v060_vulkan_tier_test:0" \
    "v060_resolve_number_format_test:0" \
    "d24s8_precision_probe_test:1" \
    "v060_xboxkrnl_io_memory_test:0" \
    "v060_command_processor_telemetry_test:0" \
    "v060_texture_native_resolve_test:0" \
    "v060_gpu_accuracy_w1_test:0" \
    "v060_kernel_net_vfs_test:1" \
    "v060_halo3_io_regression_test:0"; do
    name="${entry%%:*}"
    use_pthread="${entry##*:}"
    if [[ "$use_pthread" == "1" ]]; then
        "${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/${name}.cc" -o "$build/${name}"
    else
        "${cxx[@]}" "${flags[@]}" -Werror "$test/${name}.cc" -o "$build/${name}"
    fi
    "$build/${name}" "$cpp"
done
# v0.6.0 Wave 2: Deep GPU opts + CPU/Scheduling/Timing/Kernel (9 suites).
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/v060_spin_park_prime_arbiter_test.cc" \
    "$cpp/xenia/src/xenia/base/cpu_topology.cc" -o "$build/v060_spin_park_prime_arbiter_test"
"$build/v060_spin_park_prime_arbiter_test"
# Runs the real shader microcode data flow analysis, so it links the emulator
# sources (which have MSVC pragmas, hence no -Wall; string_buffer.cc needs
# SSE4.1 on x86).
"${cxx[@]}" "${flags[@]}" -O0 -w ${arch[@]:+-msse4.1} -DFMT_HEADER_ONLY \
    "$test/v060_shader_dataflow_test.cc" \
    "$cpp/xenia/src/xenia/gpu/shader.cc" \
    "$cpp/xenia/src/xenia/gpu/shader_translator.cc" \
    "$cpp/xenia/src/xenia/gpu/shader_translator_disasm.cc" \
    "$cpp/xenia/src/xenia/gpu/ucode.cc" \
    "$cpp/xenia/src/xenia/base/string_buffer.cc" \
    -o "$build/v060_shader_dataflow_test"
"$build/v060_shader_dataflow_test"
# v0.6.0: the guest clock with the production clock.cc on a fake host counter. No
# -Werror: clock.cc includes headers of the emulator that have warnings.
"${cxx[@]}" -I "$test/stubs_clock" "${flags[@]}" -pthread "$test/v060_guest_clock_test.cc" \
    "$cpp/xenia/src/xenia/base/clock.cc" -o "$build/v060_guest_clock_test"
"$build/v060_guest_clock_test"
# v0.6.0 (#187, #245, #272): the production guest scheduler, on its fibers and
# dispatch threads. No -Werror, as above.
fiber_asm="$cpp/xenia/third_party/boost_context/context/src/asm"
fiber_abi=arm64_aapcs_elf_gas.S
if [[ "$(uname -m)" == "x86_64" ]]; then
    fiber_abi=x86_64_sysv_elf_gas.S
fi
"${cxx[@]}" -I "$test/stubs_guest_scheduler" "${flags[@]}" -w -DFMT_HEADER_ONLY -pthread \
    "$test/guest_scheduler_fiber_test.cc" \
    "$cpp/xenia/src/xenia/kernel/guest_scheduler.cc" \
    "$cpp/xenia/src/xenia/base/threading_fiber.cc" \
    "$cpp/xenia/src/xenia/base/mutex.cc" \
    "$fiber_asm/make_$fiber_abi" "$fiber_asm/jump_$fiber_abi" -ldl -o "$build/guest_scheduler_fiber_test"
"$build/guest_scheduler_fiber_test"
for wave2_name in \
    "v060_texture_hash_compare_test" \
    "v060_early_submit_tbdr_mali_test" \
    "v060_depth_float24_range_test" \
    "v060_gpu_rb_vfetch_pack_test" \
    "v060_vscr_sat_test" \
    "v060_cp_throttle_vblank_test" \
    "v060_xam_mu_fpu_state_test"; do
    # xenos.h has warnings of its own with g++.
    "${cxx[@]}" "${flags[@]}" -Werror -Wno-attributes -Wno-unused-function -Wno-sign-compare \
        "$test/${wave2_name}.cc" -o "$build/${wave2_name}"
    (cd "$root" && "$build/${wave2_name}")
done
# PM4 streams through the production packet code, over a fake guest memory (MSVC pragmas, hence no -Wall).
"${cxx[@]}" "${flags[@]}" -O0 -w -DFMT_HEADER_ONLY -pthread "$test/v060_pm4_drain_test.cc" \
    "$cpp/xenia/src/xenia/base/ring_buffer.cc" \
    "$cpp/xenia/src/xenia/gpu/register_file.cc" -o "$build/v060_pm4_drain_test"
"$build/v060_pm4_drain_test"
# What happens to a title's VkPipelineCache over the runs of a game (#274).
"${cxx[@]}" "${flags[@]}" -Werror "$test/v060_pipeline_cache_budget_test.cc" -o "$build/v060_pipeline_cache_budget_test"
"$build/v060_pipeline_cache_budget_test"
# The file of the pipelines' binaries (vulkan_pipeline_binary), and the order of the calls to the driver.
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/v060_pipeline_binary_store_test.cc" -o "$build/v060_pipeline_binary_store_test"
"$build/v060_pipeline_binary_store_test"
# The calls of vulkan_pipeline_binary to the driver, over vk* functions made up by the test.
"${cxx[@]}" "${flags[@]}" -Werror -pthread -I "$cpp/xenia/third_party/Vulkan-Headers/include" \
    "$test/v060_pipeline_binary_driver_test.cc" -o "$build/v060_pipeline_binary_driver_test"
"$build/v060_pipeline_binary_driver_test"
# Per-title settings through the production config loader: over the defaults, under the title's own file.
"${cxx[@]}" "${flags[@]}" ${arch[@]:+-msse4.1} -O0 -w -DFMT_HEADER_ONLY "$test/v060_game_quirks_test.cc" -o "$build/v060_game_quirks_test"
"$build/v060_game_quirks_test" "$cpp"
# Host viewport of the draws aimed at a Xenos MSAA sample position, from the production draw_util.cc.
"${cxx[@]}" "${flags[@]}" ${arch[@]:+-msse4.1} -O0 -w -DFMT_HEADER_ONLY "$test/v060_viewport_sample_positions_test.cc" \
    "$cpp/xenia/src/xenia/gpu/register_file.cc" "$cpp/xenia/src/xenia/gpu/registers.cc" \
    "$cpp/xenia/src/xenia/gpu/xenos.cc" -o "$build/v060_viewport_sample_positions_test"
"$build/v060_viewport_sample_positions_test"
# Where the log of a pause that times out says the command processor is stuck.
"${cxx[@]}" "${flags[@]}" -Werror -DFMT_HEADER_ONLY -pthread "$test/v060_pause_report_test.cc" -o "$build/v060_pause_report_test"
"$build/v060_pause_report_test"
# v0.6.0 (#271, #272): the UI loop of the Android app context, with threads that
# queue while the UI waits for them. -w: the headers of Xenia warn with g++.
"${cxx[@]}" "${flags[@]}" -w -pthread "$test/v060_ui_loop_test.cc" \
    "$cpp/xenia/src/xenia/ui/windowed_app_context.cc" -o "$build/v060_ui_loop_test"
"$build/v060_ui_loop_test"
# v0.6.0 (#241): the lines logged right before a quick_exit, an abort or a crash
# reach the log file, through the production logger.
"${cxx[@]}" "${flags[@]}" -w -DFMT_HEADER_ONLY -pthread "$test/v060_log_flush_test.cc" -o "$build/v060_log_flush_test"
"$build/v060_log_flush_test"
# v0.6.0 (#78): NtAllocateVirtualMemory and NtFreeVirtualMemory over the production
# heaps, parts of a reservation and addresses outside the page table included.
"${cxx[@]}" "${flags[@]}" -w -DFMT_HEADER_ONLY -pthread "$test/v060_virtual_memory_test.cc" \
    "$cpp/xenia/src/xenia/base/mutex.cc" -o "$build/v060_virtual_memory_test"
"$build/v060_virtual_memory_test"
# v0.6.0: NtQueryInformationFile(XFileXctdCompressionInformation), with short and
# valid buffers.
"${cxx[@]}" "${flags[@]}" -w -DFMT_HEADER_ONLY -pthread "$test/v060_query_file_information_test.cc" -o "$build/v060_query_file_information_test"
"$build/v060_query_file_information_test"
# v0.6.0: KeSaveFloatingPointState and KeRestoreFloatingPointState, f0-f31 and the
# FPSCR with its rounding mode.
"${cxx[@]}" "${flags[@]}" -w -DFMT_HEADER_ONLY -pthread "$test/v060_fpu_state_test.cc" -o "$build/v060_fpu_state_test"
"$build/v060_fpu_state_test"
# v0.6.0: the check of a custom driver agrees with the core's own start of Vulkan,
# both on the Android path over fake drivers.
"${cxx[@]}" "${flags[@]}" -w -DFMT_HEADER_ONLY -pthread \
    -I "$cpp/xenia/third_party/Vulkan-Headers/include" -I "$test/stubs/android_host" \
    "$test/v060_driver_probe_test.cc" -o "$build/v060_driver_probe_test"
"$build/v060_driver_probe_test"
# Mesa drivers opened without the system's Vulkan loader on Mali: the route, the
# swapchain over native buffers and the fallback, over a fake driver and window.
"${cxx[@]}" "${flags[@]}" -w -DFMT_HEADER_ONLY -pthread \
    -I "$cpp/xenia/third_party/Vulkan-Headers/include" -I "$test/stubs/android_host" \
    "$test/v060_mesa_icd_routing_test.cc" -o "$build/v060_mesa_icd_routing_test"
"$build/v060_mesa_icd_routing_test"
# v0.6.0: the production shader translator and its interpreters, linked by the
# tests that run translated shaders on this host. The parameters keep GCC below
# 1 GB of memory, clang ignores them.
shader_host_flags=(-w ${arch[@]:+-msse4.1} -DFMT_HEADER_ONLY
    -I "$cpp/xenia/third_party/glslang"
    -I "$cpp/xenia/third_party/Vulkan-Headers/include" -I "$test")
"${cxx[@]}" "${flags[@]}" "${shader_host_flags[@]}" -O0 \
    --param ggc-min-expand=20 --param ggc-min-heapsize=65536 \
    -c "$test/xenos_shader_host.cc" -o "$build/xenos_shader_host.o"
# v0.6.0: the SPIR-V evaluator used by the shader tests, with translated shaders
# of known results.
"${cxx[@]}" "${flags[@]}" "${shader_host_flags[@]}" "$test/v060_spirv_eval_test.cc" \
    "$build/xenos_shader_host.o" -o "$build/v060_spirv_eval_test"
"$build/v060_spirv_eval_test"
# v0.6.0 (Xenia Edge d4406a27a, d8572d792, 49a63c978, e4254f50f): what vertex and
# texture fetches and dot products give in translated shaders and in the
# interpreters. The one on the GPU only if there's glslang to compile it.
"${cxx[@]}" "${flags[@]}" "${shader_host_flags[@]}" "$test/v060_shader_fetch_test.cc" \
    "$build/xenos_shader_host.o" -o "$build/v060_shader_fetch_test"
gpu_interpreter=()
if command -v glslangValidator >/dev/null; then
    glslangValidator -V -S vert -DSHADING_LANGUAGE_GLSL_XE=1 \
        "$cpp/xenia/src/xenia/gpu/shaders/ucode_interpreter.vs.glsl" \
        -o "$build/ucode_interpreter_vs.spv" >/dev/null
    gpu_interpreter=("$build/ucode_interpreter_vs.spv")
fi
"$build/v060_shader_fetch_test" "${gpu_interpreter[@]}"
# v0.6.0 (Xenia Edge 84cebe4e0, f5540028d): when blending in a 16-bit fixed
# render target remapped to SNORM needs the source without the remap.
"${cxx[@]}" "${flags[@]}" -Werror -Wno-attributes -Wno-unused-function -Wno-sign-compare \
    -I "$cpp/xenia/third_party/Vulkan-Headers/include" \
    "$test/v060_fixed16_remap_blend_test.cc" -o "$build/v060_fixed16_remap_blend_test"
"$build/v060_fixed16_remap_blend_test"
# v0.6.0 (Xenia Edge e43f102a8): which image of a 7e3 render target has the
# current alpha, and the rows, attachments and blending of its 2-bit companion.
"${cxx[@]}" "${flags[@]}" -Werror -Wno-attributes -Wno-unused-function -Wno-sign-compare \
    -I "$cpp/xenia/third_party/Vulkan-Headers/include" \
    "$test/v060_alpha_7e3_companion_test.cc" -o "$build/v060_alpha_7e3_companion_test"
"$build/v060_alpha_7e3_companion_test"
# v0.6.0 (Xenia Edge 84cebe4e0, f5540028d, e43f102a8): the colors the translated
# pixel shaders give to the render targets, run on this host. After the block
# compiling xenos_shader_host.o.
"${cxx[@]}" "${flags[@]}" "${shader_host_flags[@]}" "$test/v060_color_output_test.cc" \
    "$build/xenos_shader_host.o" -o "$build/v060_color_output_test"
"$build/v060_color_output_test"
# v0.6.0 (#281): who is asked for a profile when a title wants a sign-in, and the
# prompt with real threads over the production message box and text providers.
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/v060_host_signin_test.cc" \
    "$cpp/xe_android_message_box.cpp" "$cpp/xe_android_text_input.cpp" \
    "$cpp/xenia/src/xenia/ui/host_message_box.cc" \
    "$cpp/xenia/src/xenia/ui/host_text_input.cc" -o "$build/v060_host_signin_test"
"$build/v060_host_signin_test"
# v0.6.0: XInputGetKeystroke through the production Android driver and InputSystem:
# taps, repeats, sticks, players, disconnection and UI.
"${cxx[@]}" "${flags[@]}" -w -DFMT_HEADER_ONLY -pthread \
    "$test/v060_keystrokes_test.cc" -o "$build/v060_keystrokes_test"
"$build/v060_keystrokes_test"
# v0.6.0 (#275): the notices of the core that the Android app shows, through the
# production provider: the queue, its limit, and several threads.
"${cxx[@]}" "${flags[@]}" -Werror -pthread "$test/v060_host_notification_test.cc" \
    "$cpp/xenia/src/xenia/ui/host_notification.cc" \
    "$cpp/xe_android_notification.cpp" \
    -o "$build/v060_host_notification_test"
"$build/v060_host_notification_test"
# v0.6.0: properties and settings of other players, whose size and type are whatever
# the sender declared, from the JSON of the server to the memory of the title.
"${cxx[@]}" "${flags[@]}" -w -DFMT_HEADER_ONLY -pthread "$test/v060_received_user_data_test.cc" \
    "$cpp/xenia/src/xenia/base/string.cc" \
    "$cpp/xenia/src/xenia/base/utf8.cc" \
    -o "$build/v060_received_user_data_test"
"$build/v060_received_user_data_test"
# v0.6.0: a settings file with the key of a CVar that is gone, such as xhttp, through
# the production loader.
"${cxx[@]}" "${flags[@]}" -w -O0 ${arch[@]:+-msse4.1} -DFMT_HEADER_ONLY -pthread "$test/v060_retired_cvar_test.cc" \
    -o "$build/v060_retired_cvar_test"
"$build/v060_retired_cvar_test"
# v0.6.0 (#260): which HIR ops can switch the FPCR to the VMX mode, against the sequences.
"${cxx[@]}" "${flags[@]}" -w "$test/v060_fpcr_vmx_ops_test.cc" \
    "$cpp/xenia/src/xenia/cpu/hir/opcodes.cc" \
    -o "$build/v060_fpcr_vmx_ops_test"
"$build/v060_fpcr_vmx_ops_test" "$cpp"
# v0.6.0: the sessions of Xbox Live, from a title's create to another's search,
# over the production XLiveAPI, XSession and JSON.
"${cxx[@]}" "${flags[@]}" -w -DFMT_HEADER_ONLY -pthread "$test/v060_live_sessions_test.cc" \
    "$cpp/xenia/src/xenia/base/string.cc" \
    "$cpp/xenia/src/xenia/base/utf8.cc" \
    -o "$build/v060_live_sessions_test"
"$build/v060_live_sessions_test"
# The profiles as the app lists them, with the online XUID a title is given.
"${cxx[@]}" "${flags[@]}" -w -DFMT_HEADER_ONLY -pthread "$test/profile_standalone_test.cc" \
    "$cpp/xenia/src/xenia/kernel/xam/profile_standalone.cc" \
    "$cpp/xenia/src/xenia/base/string.cc" \
    "$cpp/xenia/src/xenia/base/utf8.cc" \
    -o "$build/profile_standalone_test"
"$build/profile_standalone_test"
# v0.6.0: gamer pictures read by image ID, within the title's texture.
"${cxx[@]}" "${flags[@]}" -w "$test/v060_gamerpic_tile_test.cc" \
    -o "$build/v060_gamerpic_tile_test"
"$build/v060_gamerpic_tile_test"
# v0.6.0 (#242): the startup of XHttp and the tokens of XAuth, as a title calls them.
"${cxx[@]}" "${flags[@]}" -w -DFMT_HEADER_ONLY -pthread "$test/v060_xam_net_exports_test.cc" \
    "$cpp/xenia/src/xenia/base/string.cc" \
    "$cpp/xenia/src/xenia/base/utf8.cc" \
    -o "$build/v060_xam_net_exports_test"
"$build/v060_xam_net_exports_test"
# v0.6.0 (Xenia Edge 5eede7b21): the actions a title adds to gamercards (XCustom).
"${cxx[@]}" "${flags[@]}" -w -DFMT_HEADER_ONLY -pthread "$test/v060_xam_info_exports_test.cc" \
    "$cpp/xenia/src/xenia/base/string.cc" \
    "$cpp/xenia/src/xenia/base/utf8.cc" \
    -o "$build/v060_xam_info_exports_test"
"$build/v060_xam_info_exports_test"
# v0.6.0: datagram sockets that a title connects, whose peer can answer from two
# ports, over real sockets on the loopback network. POSIX sockets only.
"${cxx[@]}" "${flags[@]}" -w -DFMT_HEADER_ONLY -pthread "$test/v060_connected_datagram_test.cc" \
    -o "$build/v060_connected_datagram_test"
"$build/v060_connected_datagram_test"
# v0.6.0: the round trip to each P2P peer in the status the app reads, between two
# production managers over libjuice on the loopback network.
juice="$cpp/xenia/third_party/libjuice"
juice_objects=()
for source in "$juice"/src/*.c; do
    object="$build/juice_$(basename "$source" .c).o"
    "${cxx[@]}" -x c -std=gnu11 -O1 -w -DJUICE_STATIC -DJUICE_EXPORTS \
        -I "$juice/include" -I "$juice/include/juice" -I "$juice/src" -c "$source" -o "$object"
    juice_objects+=("$object")
done
"${cxx[@]}" "${flags[@]}" -w -DFMT_HEADER_ONLY -DJUICE_STATIC -pthread -I "$juice/include" \
    "$test/v060_p2p_rtt_test.cc" "$cpp/xenia/src/xenia/kernel/net/stun_probe.cc" \
    "${juice_objects[@]}" -o "$build/v060_p2p_rtt_test"
"$build/v060_p2p_rtt_test"
# Host threads and APC delivery (Thread::QueueUserCallback) on the fork's Android
# path (XE_PLATFORM_xendroid), so only with the NDK; Xenia's headers need clang.
if [[ -n "${XENDROID_NDK:-}" ]]; then
    xbase="$cpp/xenia/src/xenia/base"
    xvfs="$cpp/xenia/src/xenia/vfs"
    "${cxx[@]}" "${flags[@]}" -DFMT_HEADER_ONLY "$test/threading_apc_test.cc" "$xbase/threading_posix.cc" \
        "$xbase/threading.cc" "$xbase/threading_timer_queue.cc" "$xbase/clock_posix.cc" \
        "$xbase/cpu_topology.cc" -o "$build/threading_apc_test"
    "$build/threading_apc_test"
    "${cxx[@]}" "${flags[@]}" -I "$cpp/xenia/third_party/fmt/include" -DFMT_HEADER_ONLY \
        -ffunction-sections -fdata-sections -Wl,--gc-sections \
        "$test/vfs_save_cache_test.cc" \
        "$xvfs/virtual_file_system.cc" "$xvfs/device.cc" "$xvfs/entry.cc" \
        "$xvfs/devices/host_path_device.cc" "$xvfs/devices/host_path_entry.cc" "$xvfs/devices/host_path_file.cc" \
        "$xvfs/devices/null_device.cc" "$xvfs/devices/null_entry.cc" "$xvfs/devices/null_file.cc" \
        "$xbase/filesystem.cc" "$xbase/filesystem_posix.cc" "$xbase/filesystem_wildcard.cc" \
        "$xbase/mapped_memory_posix.cc" "$xbase/mutex.cc" "$xbase/string.cc" "$xbase/string_buffer.cc" \
        "$xbase/utf8.cc" "$xbase/cvar.cc" "$xbase/clock_posix.cc" \
        -o "$build/vfs_save_cache_test"
    "$build/vfs_save_cache_test" "$build/vfs-save-cache-scratch"
else
    echo "threading_apc_test: skipped (set XENDROID_NDK: it tests the Android build's code path)"
fi

# v0.6.0: the blending and write masks of all the attachments of a draw are set in
# the command buffer with VK_EXT_extended_dynamic_state3.
"${cxx[@]}" "${flags[@]}" -Werror \
    -I "$cpp/xenia/third_party/Vulkan-Headers/include" \
    "$test/v060_color_attachment_dynamic_state_test.cc" -o "$build/v060_color_attachment_dynamic_state_test"
"$build/v060_color_attachment_dynamic_state_test"
