xe_test_suite(xenia-cpu-tests ${CMAKE_CURRENT_SOURCE_DIR}
  LINKS
    capstone fmt imgui
    xenia-apu xenia-base xenia-core xenia-cpu xenia-gpu
    xenia-hid-portal xenia-kernel xenia-ui xenia-patcher
)
if(TARGET xenia-cpu-tests)
  target_include_directories(xenia-cpu-tests PRIVATE
    ${PROJECT_SOURCE_DIR}/third_party/llvm/include
  )
endif()
if(XE_TARGET_X86_64 AND TARGET xenia-cpu-tests)
  target_link_libraries(xenia-cpu-tests PRIVATE xenia-cpu-backend-x64)
elseif(XE_TARGET_AARCH64 AND TARGET xenia-cpu-tests)
  target_link_libraries(xenia-cpu-tests PRIVATE xenia-cpu-backend-a64)
endif()
# xenia-apu pulls in xenia-apu-sdl on Linux (see src/xenia/apu/CMakeLists.txt).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET xenia-cpu-tests)
  target_link_libraries(xenia-cpu-tests PRIVATE xenia-apu-sdl)
endif()
if(ANDROID AND TARGET xenia-cpu-tests)
  # Link statically so the Android arm64 test binary runs under qemu-aarch64-static
  # on x86_64 Linux without an Android sysroot or dynamic linker.
  set(_xe_android_stub_libs_dir "${CMAKE_CURRENT_BINARY_DIR}/android_stub_libs")
  file(MAKE_DIRECTORY "${_xe_android_stub_libs_dir}")
  foreach(_xe_stub_lib IN ITEMS android log OpenSLES aaudio vulkan)
    set(_xe_stub_archive "${_xe_android_stub_libs_dir}/lib${_xe_stub_lib}.a")
    if(NOT EXISTS "${_xe_stub_archive}")
      file(WRITE "${_xe_stub_archive}" "!<arch>\n")
    endif()
  endforeach()
  target_sources(xenia-cpu-tests PRIVATE
    android/host_glue.cc
    android/bionic_stubs.c
  )
  target_link_directories(xenia-cpu-tests BEFORE PRIVATE
    "${_xe_android_stub_libs_dir}"
  )
  target_link_options(xenia-cpu-tests PRIVATE -static)
  target_link_libraries(xenia-cpu-tests PRIVATE
    xenia-apu-nop
    xenia-gpu-null
    xenia-hid-nop
    xxhash
    android
    log
  )
endif()
