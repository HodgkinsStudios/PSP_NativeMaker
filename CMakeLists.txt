cmake_minimum_required(VERSION 3.20)
project(PSP_NativeMaker VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(PSPRECOMP_BUILD_TESTS "Build reusable PSP_NativeMaker tests" ON)

set(PSPRECOMP_GENERATED_OPT_LEVEL "2" CACHE STRING
    "Optimization level for generated AOT units (0, 1, 2 or 3)")
set_property(CACHE PSPRECOMP_GENERATED_OPT_LEVEL PROPERTY STRINGS 0 1 2 3)
if(NOT PSPRECOMP_GENERATED_OPT_LEVEL MATCHES "^[0-3]$")
    message(FATAL_ERROR "PSPRECOMP_GENERATED_OPT_LEVEL must be 0, 1, 2 or 3")
endif()

option(PSPRECOMP_LTO "Enable link-time/whole-program optimization" OFF)
option(PSPRECOMP_NATIVE_AVX2 "Use AVX2 code generation for optimized MSVC builds" OFF)
option(PSPRECOMP_HOST_AVX "Use AVX for host-side scalar floor/ceil hot paths on MSVC" ON)
option(PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH
    "Remove per-store write-watch branch from production AOT fast memory" OFF)
option(PSPRECOMP_AOT_PRODUCTION_FASTPATHS
    "Compile out AOT chain diagnostic/counter branches for production builds" OFF)
set(PSPRECOMP_MSVC_CGTHREADS "0" CACHE STRING
    "MSVC LTCG code-generation threads (0 = compiler default)")
if(NOT PSPRECOMP_MSVC_CGTHREADS MATCHES "^[0-9]+$")
    message(FATAL_ERROR "PSPRECOMP_MSVC_CGTHREADS must be a non-negative integer")
endif()

# Bare /MP lets cl.exe spawn one front-end per logical core, and MSBuild /m
# multiplies that by the number of projects it builds in parallel.  On a large title
# profile each generated AOT unit costs well over a gigabyte at /Ox /Ob3, so the
# unbounded product exhausts physical memory.  Cap the per-cl.exe degree here and
# let the build scripts pick a memory-aware value.
set(PSPRECOMP_MSVC_MP_JOBS "0" CACHE STRING
    "Max cl.exe front-ends (0 = logical-core default, 1 = disable /MP)")
if(NOT PSPRECOMP_MSVC_MP_JOBS MATCHES "^[0-9]+$")
    message(FATAL_ERROR "PSPRECOMP_MSVC_MP_JOBS must be a non-negative integer")
endif()
if(PSPRECOMP_MSVC_MP_JOBS STREQUAL "0")
    set(PSPRECOMP_MSVC_MP_FLAG "/MP")
elseif(PSPRECOMP_MSVC_MP_JOBS STREQUAL "1")
    # Omitting /MP is materially different from /MP1: the latter still creates
    # and communicates with a child compiler process and can fail with D8040.
    set(PSPRECOMP_MSVC_MP_FLAG "")
else()
    set(PSPRECOMP_MSVC_MP_FLAG "/MP${PSPRECOMP_MSVC_MP_JOBS}")
endif()

if(PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH)
    add_compile_definitions(PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH=1)
endif()
if(PSPRECOMP_AOT_PRODUCTION_FASTPATHS)
    add_compile_definitions(PSPRECOMP_AOT_PRODUCTION_FASTPATHS=1)
endif()
if(MSVC AND PSPRECOMP_NATIVE_AVX2)
    add_compile_options($<$<CONFIG:Release>:/arch:AVX2>
                        $<$<CONFIG:RelWithDebInfo>:/arch:AVX2>)
endif()

if(PSPRECOMP_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT PSPRECOMP_LTO_SUPPORTED OUTPUT PSPRECOMP_LTO_REASON)
    if(PSPRECOMP_LTO_SUPPORTED)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_MINSIZEREL ON)
    else()
        message(WARNING "Whole-program optimization unavailable: ${PSPRECOMP_LTO_REASON}")
    endif()
endif()

# Keep translator link dependencies separate from runtime-only changes.
option(PSPRECOMP_USE_CCACHE "Use ccache when available" ON)
if(PSPRECOMP_USE_CCACHE AND NOT CMAKE_CXX_COMPILER_LAUNCHER)
    find_program(PSPRECOMP_CCACHE_EXECUTABLE ccache)
    if(PSPRECOMP_CCACHE_EXECUTABLE)
        set(CMAKE_CXX_COMPILER_LAUNCHER "${PSPRECOMP_CCACHE_EXECUTABLE}")
    endif()
endif()
set(PSPRECOMP_COMPILE_JOBS "0" CACHE STRING "Ninja compile pool limit (0 = unrestricted)")
if(NOT PSPRECOMP_COMPILE_JOBS MATCHES "^[0-9]+$")
    message(FATAL_ERROR "PSPRECOMP_COMPILE_JOBS must be a non-negative integer")
endif()
if(PSPRECOMP_COMPILE_JOBS GREATER 0 AND CMAKE_GENERATOR MATCHES "Ninja")
    set_property(GLOBAL APPEND PROPERTY JOB_POOLS psprecomp_compile=${PSPRECOMP_COMPILE_JOBS})
    set(CMAKE_JOB_POOL_COMPILE psprecomp_compile)
endif()

function(psprecomp_core_options target)
    target_include_directories(${target} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_compile_definitions(${target} PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /EHsc ${PSPRECOMP_MSVC_MP_FLAG}
            $<$<CONFIG:Release>:/Ob3> $<$<CONFIG:RelWithDebInfo>:/Ob3>)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
    endif()
endfunction()

add_library(psprecomp_analysis_objects OBJECT
    src/decoder.cpp
    src/deflate.cpp
    src/elf32.cpp
    src/guest_memory.cpp
    src/nid_registry.cpp
    src/program_analysis.cpp
    src/runtime_diagnostics_state.cpp
    src/sha256.cpp
)
psprecomp_core_options(psprecomp_analysis_objects)
add_library(psprecomp_analysis STATIC $<TARGET_OBJECTS:psprecomp_analysis_objects>)
target_include_directories(psprecomp_analysis PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
# Preserve the existing self-contained static archive for external title links.
add_library(psprecomp_core STATIC
    $<TARGET_OBJECTS:psprecomp_analysis_objects>
    src/runtime.cpp
)
psprecomp_core_options(psprecomp_core)

add_executable(psp_analyze tools/analyzer_main.cpp)
target_link_libraries(psp_analyze PRIVATE psprecomp_analysis)

add_executable(psp_recomp tools/codegen_main.cpp)
target_link_libraries(psp_recomp PRIVATE psprecomp_analysis)

add_executable(dump_function tools/dump_function.cpp)
target_link_libraries(dump_function PRIVATE psprecomp_analysis)

function(psprecomp_enable_host_avx target)
    # /arch:AVX appears after the directory-wide /arch:AVX2 option in MSVC's
    # command line and therefore silently downgrades the whole target. AVX2
    # already includes the AVX scalar instructions this compatibility switch
    # was introduced for, so do not emit the weaker override in an AVX2 build.
    if(PSPRECOMP_HOST_AVX AND MSVC AND NOT PSPRECOMP_NATIVE_AVX2)
        target_compile_options(${target} PRIVATE /arch:AVX)
    endif()
endfunction()

if(PSPRECOMP_BUILD_TESTS)
    enable_testing()
    add_executable(psprecomp_tests tests/test_main.cpp)
    target_link_libraries(psprecomp_tests PRIVATE psprecomp_core)
    add_dependencies(psprecomp_tests psp_recomp)
    target_compile_definitions(psprecomp_tests PRIVATE
        PSPRECOMP_CODEGEN_PATH="$<TARGET_FILE:psp_recomp>")
    add_test(NAME psprecomp_tests COMMAND psprecomp_tests)
endif()


add_library(psp_nativemaker_runtime STATIC src/nativemaker/native_session.cpp src/nativemaker/host_api.cpp src/nativemaker/partition.cpp src/nativemaker/module_loader.cpp src/nativemaker/module_manager.cpp src/nativemaker/clock.cpp src/nativemaker/sync.cpp src/nativemaker/scheduler.cpp src/nativemaker/display.cpp src/nativemaker/controller.cpp src/nativemaker/ge.cpp src/nativemaker/software_ge.cpp src/nativemaker/gl_compute_raster.cpp src/nativemaker/ge_profile.cpp src/nativemaker/audio.cpp src/nativemaker/sas.cpp src/nativemaker/atrac.cpp src/nativemaker/mpeg.cpp src/nativemaker/mpeg_demux.cpp src/nativemaker/video.cpp src/nativemaker/umd.cpp src/nativemaker/firmware.cpp src/nativemaker/rtc.cpp src/nativemaker/utility_dialogs.cpp src/nativemaker/savedata.cpp src/nativemaker/network.cpp src/nativemaker/inet.cpp src/nativemaker/apctl.cpp src/nativemaker/interrupts.cpp)
find_package(Threads REQUIRED)
target_link_libraries(psp_nativemaker_runtime PUBLIC psprecomp_core ${CMAKE_DL_LIBS} Threads::Threads)
target_include_directories(psp_nativemaker_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
option(PSP_NATIVEMAKER_BUILD_BENCHMARKS "Build synthetic GE benchmark tools" OFF)
if(PSP_NATIVEMAKER_BUILD_BENCHMARKS)
    add_executable(ge_palette_bench tools/ge_palette_bench.cpp)
    target_link_libraries(ge_palette_bench PRIVATE psp_nativemaker_runtime)
endif()
add_executable(psp_import_audit tools/import_audit.cpp)
target_link_libraries(psp_import_audit PRIVATE psp_nativemaker_runtime)
if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_ge_profile_tests tests/ge_profile_tests.cpp)
    target_link_libraries(nativemaker_ge_profile_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_profile_tests COMMAND nativemaker_ge_profile_tests)
    add_executable(nativemaker_tests tests/nativemaker_tests.cpp)
    target_link_libraries(nativemaker_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_tests COMMAND nativemaker_tests)
endif()

# Real end-to-end synthetic automatic AOT: create ELF, invoke recompiler,
# compile the generated C++ and execute it using the same independent runtime.
if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_make_fixture tests/fixtures/make_aot_fixture.cpp)
    set(FIXTURE_DIR "${CMAKE_CURRENT_BINARY_DIR}/aot_fixture")
    add_custom_command(OUTPUT "${FIXTURE_DIR}/fixture.elf"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${FIXTURE_DIR}"
        COMMAND $<TARGET_FILE:nativemaker_make_fixture> "${FIXTURE_DIR}/fixture.elf"
        DEPENDS nativemaker_make_fixture VERBATIM)
    add_custom_command(OUTPUT "${FIXTURE_DIR}/generated_unit_0000.cpp" "${FIXTURE_DIR}/generated_registry.cpp"
        BYPRODUCTS "${FIXTURE_DIR}/generated_units.hpp" "${FIXTURE_DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${FIXTURE_DIR}/fixture.elf" --auto "${FIXTURE_DIR}"
        DEPENDS psp_recomp "${FIXTURE_DIR}/fixture.elf" VERBATIM)
    add_executable(nativemaker_aot_fixture tests/fixtures/aot_fixture_host.cpp
        "${FIXTURE_DIR}/generated_unit_0000.cpp" "${FIXTURE_DIR}/generated_registry.cpp")
    target_include_directories(nativemaker_aot_fixture PRIVATE "${FIXTURE_DIR}")
    target_link_libraries(nativemaker_aot_fixture PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_aot_fixture COMMAND nativemaker_aot_fixture "${FIXTURE_DIR}/fixture.elf")

    set(CROSS_DIR "${CMAKE_CURRENT_BINARY_DIR}/vfpu_cross")
    add_custom_command(OUTPUT "${CROSS_DIR}/fixture.elf"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CROSS_DIR}"
        COMMAND $<TARGET_FILE:nativemaker_make_fixture> "${CROSS_DIR}/fixture.elf" --vfpu-cross
        DEPENDS nativemaker_make_fixture VERBATIM)
    add_custom_command(OUTPUT "${CROSS_DIR}/generated_unit_0000.cpp" "${CROSS_DIR}/generated_registry.cpp"
        BYPRODUCTS "${CROSS_DIR}/generated_units.hpp" "${CROSS_DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${CROSS_DIR}/fixture.elf" --auto "${CROSS_DIR}"
        DEPENDS psp_recomp "${CROSS_DIR}/fixture.elf" VERBATIM)
    add_executable(nativemaker_vfpu_cross_tests tests/fixtures/vfpu_cross_host.cpp
        "${CROSS_DIR}/generated_unit_0000.cpp" "${CROSS_DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_vfpu_cross_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_vfpu_cross_tests COMMAND nativemaker_vfpu_cross_tests "${CROSS_DIR}/fixture.elf")
    set(SIGN_DIR "${CMAKE_CURRENT_BINARY_DIR}/vfpu_sign")
    add_custom_command(OUTPUT "${SIGN_DIR}/fixture.elf"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${SIGN_DIR}"
        COMMAND $<TARGET_FILE:nativemaker_make_fixture> "${SIGN_DIR}/fixture.elf" --vfpu-sign
        DEPENDS nativemaker_make_fixture VERBATIM)
    add_custom_command(OUTPUT "${SIGN_DIR}/generated_unit_0000.cpp" "${SIGN_DIR}/generated_registry.cpp"
        BYPRODUCTS "${SIGN_DIR}/generated_units.hpp" "${SIGN_DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${SIGN_DIR}/fixture.elf" --auto "${SIGN_DIR}"
        DEPENDS psp_recomp "${SIGN_DIR}/fixture.elf" VERBATIM)
    add_executable(nativemaker_vfpu_sign_tests tests/fixtures/vfpu_sign_host.cpp
        "${SIGN_DIR}/generated_unit_0000.cpp" "${SIGN_DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_vfpu_sign_tests PRIVATE psprecomp_core)
    add_test(NAME nativemaker_vfpu_sign_tests COMMAND nativemaker_vfpu_sign_tests "${SIGN_DIR}/fixture.elf")


    # Compile and execute the same original fixture at deliberately tiny
    # partitions. 20 bytes splits a straight-line basic block; 8 bytes splits
    # the taken branch from its delay slot and crosses multiple native units.
    foreach(SPAN IN ITEMS 20 8)
        set(SPLIT_DIR "${CMAKE_CURRENT_BINARY_DIR}/aot_split_${SPAN}")
        if(SPAN EQUAL 20)
            set(SPLIT_UNITS generated_unit_0000.cpp generated_unit_0001.cpp)
        else()
            set(SPLIT_UNITS generated_unit_0000.cpp generated_unit_0001.cpp generated_unit_0002.cpp generated_unit_0003.cpp)
        endif()
        list(TRANSFORM SPLIT_UNITS PREPEND "${SPLIT_DIR}/")
        add_custom_command(OUTPUT ${SPLIT_UNITS} "${SPLIT_DIR}/generated_registry.cpp"
            BYPRODUCTS "${SPLIT_DIR}/generated_units.hpp" "${SPLIT_DIR}/auto_codegen_report.json"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${SPLIT_DIR}"
            COMMAND $<TARGET_FILE:psp_recomp> "${FIXTURE_DIR}/fixture.elf" --auto "${SPLIT_DIR}" 0x08804000 ${SPAN}
            DEPENDS psp_recomp "${FIXTURE_DIR}/fixture.elf" VERBATIM)
        add_executable(nativemaker_aot_split_${SPAN} tests/fixtures/aot_fixture_host.cpp
            ${SPLIT_UNITS} "${SPLIT_DIR}/generated_registry.cpp")
        target_include_directories(nativemaker_aot_split_${SPAN} PRIVATE "${SPLIT_DIR}")
        target_link_libraries(nativemaker_aot_split_${SPAN} PRIVATE psp_nativemaker_runtime)
        add_test(NAME nativemaker_aot_split_${SPAN} COMMAND nativemaker_aot_split_${SPAN} "${FIXTURE_DIR}/fixture.elf")
    endforeach()

    # Compare actual compiled native implementations, not just final values.
    set(LOGICAL_DIR "${CMAKE_CURRENT_BINARY_DIR}/aot_logical_split")
    add_custom_command(OUTPUT "${LOGICAL_DIR}/fixture.elf"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${LOGICAL_DIR}"
        COMMAND $<TARGET_FILE:nativemaker_make_fixture> "${LOGICAL_DIR}/fixture.elf" --logical
        DEPENDS nativemaker_make_fixture VERBATIM)
    set(LOGICAL_SOURCES)
    foreach(MODE IN ITEMS ref raw split split4)
        set(DIR "${LOGICAL_DIR}/${MODE}")
        set(EXTRA)
        if(MODE STREQUAL "ref")
            set(SPAN 0x20000)
            set(UNITS generated_unit_0000.cpp)
        elseif(MODE STREQUAL "split4")
            set(SPAN 4)
            set(EXTRA 0x20000)
            set(UNITS generated_unit_0000.cpp generated_unit_0001.cpp generated_unit_0003.cpp generated_unit_0004.cpp generated_unit_0006.cpp)
        else()
            set(SPAN 8)
            set(UNITS generated_unit_0000.cpp generated_unit_0001.cpp generated_unit_0002.cpp generated_unit_0003.cpp)
            if(MODE STREQUAL "split")
                set(EXTRA 0x20000)
            endif()
        endif()
        list(TRANSFORM UNITS PREPEND "${DIR}/")
        add_custom_command(OUTPUT ${UNITS} "${DIR}/generated_registry.cpp"
            BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
            COMMAND $<TARGET_FILE:psp_recomp> "${LOGICAL_DIR}/fixture.elf" --auto "${DIR}" 0x08804000 ${SPAN} logical_${MODE} 32 ${EXTRA}
            DEPENDS psp_recomp "${LOGICAL_DIR}/fixture.elf" VERBATIM)
        list(APPEND LOGICAL_SOURCES ${UNITS} "${DIR}/generated_registry.cpp")
    endforeach()
    add_custom_command(OUTPUT "${LOGICAL_DIR}/jr_loop.elf"
        COMMAND $<TARGET_FILE:nativemaker_make_fixture> "${LOGICAL_DIR}/jr_loop.elf" --jr-loop
        DEPENDS nativemaker_make_fixture VERBATIM)
    foreach(MODE IN ITEMS ref split)
        set(DIR "${LOGICAL_DIR}/jr_${MODE}")
        set(EXTRA)
        if(MODE STREQUAL "ref")
            set(SPAN 0x20000)
            set(UNITS generated_unit_0000.cpp)
        else()
            set(SPAN 8)
            set(EXTRA 0x20000)
            set(UNITS generated_unit_0000.cpp generated_unit_0001.cpp generated_unit_0002.cpp)
        endif()
        list(TRANSFORM UNITS PREPEND "${DIR}/")
        add_custom_command(OUTPUT ${UNITS} "${DIR}/generated_registry.cpp"
            BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
            COMMAND $<TARGET_FILE:psp_recomp> "${LOGICAL_DIR}/jr_loop.elf" --auto "${DIR}" 0x08804000 ${SPAN} jr_${MODE} 32 ${EXTRA}
            DEPENDS psp_recomp "${LOGICAL_DIR}/jr_loop.elf" VERBATIM)
        list(APPEND LOGICAL_SOURCES ${UNITS} "${DIR}/generated_registry.cpp")
    endforeach()
    add_executable(nativemaker_logical_split tests/fixtures/logical_split_host.cpp ${LOGICAL_SOURCES})
    target_link_libraries(nativemaker_logical_split PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_logical_split COMMAND nativemaker_logical_split "${LOGICAL_DIR}/fixture.elf" "${LOGICAL_DIR}/jr_loop.elf")
endif()

if(PSPRECOMP_BUILD_TESTS)
    foreach(MOD IN ITEMS first second)
        if(MOD STREQUAL "first")
            set(BASE 0x08804000)
        else()
            set(BASE 0x08904000)
        endif()
        set(DIR "${CMAKE_CURRENT_BINARY_DIR}/multi_${MOD}")
        add_custom_command(OUTPUT "${DIR}/module.elf"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
            COMMAND $<TARGET_FILE:nativemaker_make_fixture> "${DIR}/module.elf" ${BASE}
            DEPENDS nativemaker_make_fixture VERBATIM)
        add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
            BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
            COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.elf" --auto "${DIR}" 0x08804000 0x20000 ${MOD}
            DEPENDS psp_recomp "${DIR}/module.elf" VERBATIM)
        list(APPEND MULTI_SOURCES "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    endforeach()
    add_executable(nativemaker_multi_module tests/fixtures/multi_module_host.cpp ${MULTI_SOURCES})
    target_link_libraries(nativemaker_multi_module PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_multi_module COMMAND nativemaker_multi_module
        "${CMAKE_CURRENT_BINARY_DIR}/multi_first/module.elf" "${CMAKE_CURRENT_BINARY_DIR}/multi_second/module.elf")
endif()

if(UNIX)
    target_sources(psp_nativemaker_runtime PRIVATE src/nativemaker/io_posix.cpp src/nativemaker/savedata_posix.cpp)
    target_compile_definitions(psp_nativemaker_runtime PUBLIC PSP_NATIVEMAKER_POSIX_IO=1)
    target_sources(psp_nativemaker_runtime PRIVATE src/nativemaker/atrac_ffmpeg_posix.cpp src/nativemaker/video_ffmpeg_posix.cpp)
    target_compile_definitions(psp_nativemaker_runtime PRIVATE _FILE_OFFSET_BITS=64)
endif()
if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_services_tests tests/services_tests.cpp)
    target_link_libraries(nativemaker_services_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_services_tests COMMAND nativemaker_services_tests)
endif()
if(UNIX)
    add_executable(psp_device_probe tools/device_probe.cpp)
    target_link_libraries(psp_device_probe PRIVATE psp_nativemaker_runtime)
endif()
if(NOT MSVC)
    target_compile_options(psp_nativemaker_runtime PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_scheduler_tests tests/scheduler_tests.cpp)
    target_link_libraries(nativemaker_scheduler_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_scheduler_tests COMMAND nativemaker_scheduler_tests)
endif()
if(PSPRECOMP_BUILD_TESTS)
    set(LOOP_DIR "${CMAKE_CURRENT_BINARY_DIR}/scheduled_loop")
    add_custom_command(OUTPUT "${LOOP_DIR}/loop.elf"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${LOOP_DIR}"
        COMMAND $<TARGET_FILE:nativemaker_make_fixture> "${LOOP_DIR}/loop.elf" --loop
        DEPENDS nativemaker_make_fixture VERBATIM)
    add_custom_command(OUTPUT "${LOOP_DIR}/generated_unit_0000.cpp" "${LOOP_DIR}/generated_registry.cpp"
        BYPRODUCTS "${LOOP_DIR}/generated_units.hpp" "${LOOP_DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${LOOP_DIR}/loop.elf" --auto "${LOOP_DIR}" 0x08804000 0x20000 loop
        DEPENDS psp_recomp "${LOOP_DIR}/loop.elf" VERBATIM)
    add_executable(nativemaker_scheduled_loop tests/fixtures/scheduled_loop_host.cpp "${LOOP_DIR}/generated_unit_0000.cpp" "${LOOP_DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_scheduled_loop PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_scheduled_loop COMMAND nativemaker_scheduled_loop "${LOOP_DIR}/loop.elf")
    set_tests_properties(nativemaker_scheduled_loop PROPERTIES TIMEOUT 5)
endif()
if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_thread_lifecycle_tests tests/thread_lifecycle_tests.cpp)
    target_link_libraries(nativemaker_thread_lifecycle_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_thread_lifecycle_tests COMMAND nativemaker_thread_lifecycle_tests)
endif()
if(PSPRECOMP_BUILD_TESTS)
    set(CB_DIR "${CMAKE_CURRENT_BINARY_DIR}/scheduled_callback")
    add_custom_command(OUTPUT "${CB_DIR}/callback.elf"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CB_DIR}"
        COMMAND $<TARGET_FILE:nativemaker_make_fixture> "${CB_DIR}/callback.elf" --callback
        DEPENDS nativemaker_make_fixture VERBATIM)
    add_custom_command(OUTPUT "${CB_DIR}/generated_unit_0000.cpp" "${CB_DIR}/generated_registry.cpp"
        BYPRODUCTS "${CB_DIR}/generated_units.hpp" "${CB_DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${CB_DIR}/callback.elf" --auto "${CB_DIR}" 0x08804000 0x20000 callback
        DEPENDS psp_recomp "${CB_DIR}/callback.elf" VERBATIM)
    add_library(nativemaker_callback_generated STATIC "${CB_DIR}/generated_unit_0000.cpp" "${CB_DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_callback_generated PUBLIC psp_nativemaker_runtime)
    add_executable(nativemaker_callback_tests tests/fixtures/callback_host.cpp)
    target_link_libraries(nativemaker_callback_tests PRIVATE nativemaker_callback_generated)
    add_test(NAME nativemaker_callback_tests COMMAND nativemaker_callback_tests "${CB_DIR}/callback.elf")
endif()
if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_kernel_status_events_tests tests/kernel_status_events_tests.cpp)
    target_link_libraries(nativemaker_kernel_status_events_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_kernel_status_events_tests COMMAND nativemaker_kernel_status_events_tests)
endif()
if(PSPRECOMP_BUILD_TESTS AND UNIX)
    add_executable(nativemaker_async_io_tests tests/fixtures/async_io_host.cpp)
    target_link_libraries(nativemaker_async_io_tests PRIVATE nativemaker_callback_generated)
    add_test(NAME nativemaker_async_io_tests COMMAND nativemaker_async_io_tests "${CB_DIR}/callback.elf")
endif()

if(PSPRECOMP_BUILD_TESTS)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    foreach(MOD IN ITEMS importer provider)
        if(MOD STREQUAL "importer")
            set(BASE 0x08804000)
        else()
            set(BASE 0x08904000)
        endif()
        set(DIR "${CMAKE_CURRENT_BINARY_DIR}/prx_${MOD}")
        add_custom_command(OUTPUT "${DIR}/module.prx"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
            COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" ${MOD}
            DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
        add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
            BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
            COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" ${BASE} 0x20000 prx_${MOD}
            DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
        list(APPEND PRX_LINK_SOURCES "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    endforeach()
    add_executable(nativemaker_prx_link_tests tests/fixtures/prx_link_host.cpp ${PRX_LINK_SOURCES})
    target_link_libraries(nativemaker_prx_link_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_prx_link_tests COMMAND nativemaker_prx_link_tests
        "${CMAKE_CURRENT_BINARY_DIR}/prx_importer/module.prx" "${CMAKE_CURRENT_BINARY_DIR}/prx_provider/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/display_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" display
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 display_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_display_ctrl_tests tests/fixtures/display_ctrl_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_display_ctrl_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_display_ctrl_tests COMMAND nativemaker_display_ctrl_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/ge_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" ge
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 ge_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_library(nativemaker_ge_generated STATIC "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_ge_generated PUBLIC psp_nativemaker_runtime)
    add_executable(nativemaker_ge_tests tests/fixtures/ge_host.cpp)
    target_link_libraries(nativemaker_ge_tests PRIVATE nativemaker_ge_generated)
    add_test(NAME nativemaker_ge_tests COMMAND nativemaker_ge_tests "${DIR}/module.prx")
endif()
if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/ge_fixture")
    add_executable(nativemaker_software_ge_tests tests/fixtures/software_ge_host.cpp)
    target_link_libraries(nativemaker_software_ge_tests PRIVATE nativemaker_ge_generated)
    add_test(NAME nativemaker_software_ge_tests COMMAND nativemaker_software_ge_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/audio_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" audio
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 audio_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_audio_tests tests/fixtures/audio_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_audio_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_audio_tests COMMAND nativemaker_audio_tests "${DIR}/module.prx")
endif()
if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/atrac_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" atrac
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 atrac_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_atrac_tests tests/fixtures/atrac_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_atrac_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_atrac_tests COMMAND nativemaker_atrac_tests "${DIR}/module.prx")
endif()
if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/srcaudio_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" srcaudio
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 srcaudio_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_srcaudio_tests tests/fixtures/srcaudio_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_srcaudio_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_srcaudio_tests COMMAND nativemaker_srcaudio_tests "${DIR}/module.prx")
endif()
if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/umd_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" umd
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 umd_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_umd_tests tests/fixtures/umd_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_umd_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_umd_tests COMMAND nativemaker_umd_tests "${DIR}/module.prx")
endif()
if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/firmware_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" firmware
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 firmware_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_firmware_tests tests/fixtures/firmware_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_firmware_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_firmware_tests COMMAND nativemaker_firmware_tests "${DIR}/module.prx")
endif()
if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/interrupt_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" interrupt
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 interrupt_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_interrupt_tests tests/fixtures/interrupt_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_interrupt_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_interrupt_tests COMMAND nativemaker_interrupt_tests "${DIR}/module.prx")
endif()
if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/sas_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" sas
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 sas_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_sas_tests tests/fixtures/sas_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_sas_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_sas_tests COMMAND nativemaker_sas_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/mpeg_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" mpeg
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 mpeg_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_mpeg_tests tests/fixtures/mpeg_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_mpeg_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_mpeg_tests COMMAND nativemaker_mpeg_tests "${DIR}/module.prx")
endif()
if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_mpeg_demux_tests tests/fixtures/mpeg_demux_host.cpp)
    target_link_libraries(nativemaker_mpeg_demux_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_mpeg_demux_tests COMMAND nativemaker_mpeg_demux_tests)
endif()
if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_video_tests tests/fixtures/video_host.cpp)
    target_link_libraries(nativemaker_video_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_video_tests COMMAND nativemaker_video_tests)
endif()
if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/avc_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" avc
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 avc_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_mpeg_avc_tests tests/fixtures/mpeg_avc_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_mpeg_avc_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_mpeg_avc_tests COMMAND nativemaker_mpeg_avc_tests "${DIR}/module.prx")
endif()
if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/mpeg_audio_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" mpeg_audio
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 mpeg_audio_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_mpeg_audio_tests tests/fixtures/mpeg_audio_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_mpeg_audio_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_mpeg_audio_tests COMMAND nativemaker_mpeg_audio_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/exitgame_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" exitgame
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 exitgame_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_exitgame_tests tests/fixtures/exitgame_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_exitgame_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_exitgame_tests COMMAND nativemaker_exitgame_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/managed_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" managed
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08904000 0x20000 managed_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_module_manager_tests tests/fixtures/module_manager_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_module_manager_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_module_manager_tests COMMAND nativemaker_module_manager_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/osk_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" osk
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 osk_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_osk_tests tests/fixtures/osk_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_osk_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_osk_tests COMMAND nativemaker_osk_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS AND UNIX)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/savedata_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" savedata
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 savedata_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_savedata_tests tests/fixtures/savedata_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_savedata_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_savedata_tests COMMAND nativemaker_savedata_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/network_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" network
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 network_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_network_tests tests/fixtures/network_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_network_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_network_tests COMMAND nativemaker_network_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/resolver_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" resolver
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 resolver_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_resolver_tests tests/fixtures/resolver_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_resolver_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_resolver_tests COMMAND nativemaker_resolver_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/adhocctl_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" adhocctl
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 adhocctl_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_adhocctl_tests tests/fixtures/adhocctl_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_adhocctl_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_adhocctl_tests COMMAND nativemaker_adhocctl_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/inet_udp_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" inet_udp
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 inet_udp_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_inet_udp_tests tests/fixtures/inet_udp_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_inet_udp_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_inet_udp_tests COMMAND nativemaker_inet_udp_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/inet_tcp_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" inet_tcp
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 inet_tcp_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_inet_tcp_tests tests/fixtures/inet_tcp_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_inet_tcp_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_inet_tcp_tests COMMAND nativemaker_inet_tcp_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/apctl_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" apctl
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 apctl_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_apctl_tests tests/fixtures/apctl_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_apctl_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_apctl_tests COMMAND nativemaker_apctl_tests "${DIR}/module.prx")
endif()

# Owner-supplied generated code stays outside the source archive.
set(PSP_NATIVEMAKER_BOOT_GENERATED_DIR "" CACHE PATH "External automatic AOT output directory for optional native boot probe")
set(PSP_NATIVEMAKER_BOOT_MODULE_ID "" CACHE STRING "Module identifier used by psp_recomp --auto")
if(PSP_NATIVEMAKER_BOOT_GENERATED_DIR AND NOT UNIX)
    message(FATAL_ERROR "Headless boot probe currently requires POSIX device support")
endif()
if(PSP_NATIVEMAKER_BOOT_GENERATED_DIR)
    if(NOT PSP_NATIVEMAKER_BOOT_MODULE_ID MATCHES "^[A-Za-z_][A-Za-z0-9_]*$")
        message(FATAL_ERROR "Specify the automatic AOT module identifier")
    endif()
    file(GLOB BOOT_UNITS CONFIGURE_DEPENDS "${PSP_NATIVEMAKER_BOOT_GENERATED_DIR}/generated_unit_*.cpp")
    if(NOT BOOT_UNITS OR NOT EXISTS "${PSP_NATIVEMAKER_BOOT_GENERATED_DIR}/generated_registry.cpp")
        message(FATAL_ERROR "Incomplete generated AOT directory")
    endif()
    add_executable(psp_boot_probe tools/boot_probe.cpp ${BOOT_UNITS} "${PSP_NATIVEMAKER_BOOT_GENERATED_DIR}/generated_registry.cpp")
    target_link_libraries(psp_boot_probe PRIVATE psp_nativemaker_runtime)
    target_compile_definitions(psp_boot_probe PRIVATE PSP_NATIVEMAKER_BOOT_NAMESPACE=psprecomp::module_${PSP_NATIVEMAKER_BOOT_MODULE_ID})
endif()
if(PSPRECOMP_BUILD_TESTS AND UNIX)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/prx_provider")
    add_executable(nativemaker_boot_tests tools/boot_probe.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_compile_definitions(nativemaker_boot_tests PRIVATE PSP_NATIVEMAKER_BOOT_NAMESPACE=psprecomp::module_prx_provider)
    target_link_libraries(nativemaker_boot_tests PRIVATE psp_nativemaker_runtime)
    add_dependencies(nativemaker_boot_tests nativemaker_prx_link_tests)
    add_test(NAME nativemaker_boot_tests COMMAND nativemaker_boot_tests "${DIR}/module.prx" --arg fixture --slices 100)
    set_tests_properties(nativemaker_boot_tests PROPERTIES PASS_REGULAR_EXPRESSION "result=complete.*v0=0x0000000F")
    add_test(NAME nativemaker_boot_sample_tests COMMAND nativemaker_boot_tests "${DIR}/module.prx" --arg fixture --slices 100 --sample-slices 1)
    set_tests_properties(nativemaker_boot_sample_tests PROPERTIES PASS_REGULAR_EXPRESSION "observations=[1-9][0-9]* nonblack_observations=0")
    add_test(NAME nativemaker_boot_capture_tests COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_boot_captures.py" $<TARGET_FILE:nativemaker_boot_tests> "${DIR}/module.prx")
    add_test(NAME nativemaker_boot_control_tests COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_boot_control.py" $<TARGET_FILE:nativemaker_boot_tests> "${DIR}/module.prx")
    add_test(NAME nativemaker_replay_compare_tests COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_compare_boot_replays.py")
    add_test(NAME nativemaker_replay_driver_tests COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_run_boot_replay.py" $<TARGET_FILE:nativemaker_boot_tests> "${DIR}/module.prx")
    add_test(NAME nativemaker_boot_identity_reject COMMAND nativemaker_boot_tests "${CMAKE_CURRENT_BINARY_DIR}/prx_importer/module.prx")
    set_tests_properties(nativemaker_boot_identity_reject PROPERTIES WILL_FAIL TRUE)
endif()

if(PSPRECOMP_BUILD_TESTS AND UNIX)
    add_test(NAME nativemaker_native_title_builder_tests COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_native_title_builder.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/build_native_title.py" "${CMAKE_CURRENT_BINARY_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}/prx_provider/module.prx" "${CMAKE_CXX_COMPILER}")
    set_tests_properties(nativemaker_native_title_builder_tests PROPERTIES RUN_SERIAL TRUE TIMEOUT 240)
    add_test(NAME nativemaker_native_title_range_tests COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_native_title_ranges.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/build_native_title.py")
    add_test(NAME nativemaker_aot_profile_plan_tests COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_aot_profile_plan.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/plan_aot_profile.py")
endif()

if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_ge_clip_parity_tests tests/ge_clip_parity_tests.cpp)
    target_link_libraries(nativemaker_ge_clip_parity_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_clip_parity_tests COMMAND nativemaker_ge_clip_parity_tests)
endif()

if(PSPRECOMP_BUILD_TESTS AND UNIX)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/prx_provider")
    add_executable(nativemaker_host_api_tests tests/fixtures/host_api_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_host_api_tests PRIVATE psp_nativemaker_runtime)
    add_dependencies(nativemaker_host_api_tests nativemaker_prx_link_tests)
    add_test(NAME nativemaker_host_api_tests COMMAND nativemaker_host_api_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    include(CheckLanguage)
    check_language(C)
    if(CMAKE_C_COMPILER)
        enable_language(C)
        add_executable(nativemaker_host_c_consumer_tests tests/host_api_c_consumer.c)
        set_target_properties(nativemaker_host_c_consumer_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO LINKER_LANGUAGE CXX)
        target_link_libraries(nativemaker_host_c_consumer_tests PRIVATE psp_nativemaker_runtime)
        add_test(NAME nativemaker_host_c_consumer_tests COMMAND nativemaker_host_c_consumer_tests)
    endif()
endif()

if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_ge_line_tests tests/ge_line_tests.cpp)
    target_link_libraries(nativemaker_ge_line_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_line_tests COMMAND nativemaker_ge_line_tests)
endif()

# Optional independent host adapter: the core remains display-library-free.
option(PSP_NATIVEMAKER_X11_TESTS "Build optional X11 presentation fixture when dependencies exist" ON)
if(PSPRECOMP_BUILD_TESTS AND UNIX AND PSP_NATIVEMAKER_X11_TESTS)
    find_package(X11 QUIET)
    if(X11_FOUND)
        set(DIR "${CMAKE_CURRENT_BINARY_DIR}/prx_provider")
        add_executable(nativemaker_x11_fixture tools/window_probe.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
        target_compile_definitions(nativemaker_x11_fixture PRIVATE PSP_NATIVEMAKER_BOOT_NAMESPACE=psprecomp::module_prx_provider)
        target_link_libraries(nativemaker_x11_fixture PRIVATE psp_nativemaker_runtime X11::X11)
        add_dependencies(nativemaker_x11_fixture nativemaker_prx_link_tests)
        find_program(XVFB_RUN xvfb-run)
        find_program(XAUTH xauth)
        if(XVFB_RUN AND XAUTH)
            add_executable(nativemaker_x11_icon_tests tests/x11_icon_tests.cpp)
            target_link_libraries(nativemaker_x11_icon_tests PRIVATE X11::X11)
            add_test(NAME nativemaker_x11_icon_tests COMMAND "${XVFB_RUN}" -a $<TARGET_FILE:nativemaker_x11_icon_tests>)
            add_test(NAME nativemaker_x11_fixture_test COMMAND ${Python3_EXECUTABLE}
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_x11_host.py" "${XVFB_RUN}" $<TARGET_FILE:nativemaker_x11_fixture> "${DIR}/module.prx")
            add_test(NAME nativemaker_x11_profile_test COMMAND ${Python3_EXECUTABLE}
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_x11_profile.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/build_native_title.py" "${CMAKE_CURRENT_BINARY_DIR}"
                "${DIR}/module.prx" "${CMAKE_CXX_COMPILER}" "${XVFB_RUN}")
            set_tests_properties(nativemaker_x11_profile_test PROPERTIES RUN_SERIAL TRUE TIMEOUT 240)
        endif()
    endif()
endif()
if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_ge_pixel_ops_tests tests/ge_pixel_ops_tests.cpp)
    target_link_libraries(nativemaker_ge_pixel_ops_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_pixel_ops_tests COMMAND nativemaker_ge_pixel_ops_tests)
endif()
if(PSPRECOMP_BUILD_TESTS AND UNIX)
    add_executable(nativemaker_pcm_player_tests tests/pcm_player_tests.cpp)
    target_compile_features(nativemaker_pcm_player_tests PRIVATE cxx_std_20)
    add_test(NAME nativemaker_pcm_player_tests COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_pcm_player.py" $<TARGET_FILE:nativemaker_pcm_player_tests>)
    # The sink tests intentionally exercise bounded real-time drain deadlines.
    set_tests_properties(nativemaker_pcm_player_tests PROPERTIES RUN_SERIAL TRUE TIMEOUT 120)
endif()
if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_ge_projection_cache_tests tests/ge_projection_cache_tests.cpp)
    target_link_libraries(nativemaker_ge_projection_cache_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_projection_cache_tests COMMAND nativemaker_ge_projection_cache_tests)
    add_executable(nativemaker_ge_compressed_texture_tests tests/ge_compressed_texture_tests.cpp)
    target_link_libraries(nativemaker_ge_compressed_texture_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_compressed_texture_tests COMMAND nativemaker_ge_compressed_texture_tests)
endif()

if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_ge_draw_scratch_tests tests/ge_draw_scratch_tests.cpp)
    target_link_libraries(nativemaker_ge_draw_scratch_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_draw_scratch_tests COMMAND nativemaker_ge_draw_scratch_tests)
    add_executable(nativemaker_ge_geometry_fast_tests tests/ge_geometry_fast_tests.cpp)
    target_link_libraries(nativemaker_ge_geometry_fast_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_geometry_fast_tests COMMAND nativemaker_ge_geometry_fast_tests)
endif()


if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/message_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" message
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 message_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_message_tests tests/fixtures/message_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_message_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_message_tests COMMAND nativemaker_message_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/rtc_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" rtc
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 rtc_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_rtc_tests tests/fixtures/rtc_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_rtc_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_rtc_tests COMMAND nativemaker_rtc_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/sync_cancel_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" sync_cancel
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 sync_cancel_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_sync_cancel_tests tests/fixtures/sync_cancel_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_sync_cancel_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_sync_cancel_tests COMMAND nativemaker_sync_cancel_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/mutex_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" mutex
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 mutex_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_mutex_tests tests/fixtures/mutex_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_mutex_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_mutex_tests COMMAND nativemaker_mutex_tests "${DIR}/module.prx")
endif()

if(PSPRECOMP_BUILD_TESTS)
    set(DIR "${CMAKE_CURRENT_BINARY_DIR}/fpl_fixture")
    add_custom_command(OUTPUT "${DIR}/module.prx"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DIR}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/make_prx_fixture.py" "${DIR}/module.prx" fpl
        DEPENDS tests/fixtures/make_prx_fixture.py VERBATIM)
    add_custom_command(OUTPUT "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp"
        BYPRODUCTS "${DIR}/generated_units.hpp" "${DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${DIR}/module.prx" --auto "${DIR}" 0x08804000 0x20000 fpl_fixture
        DEPENDS psp_recomp "${DIR}/module.prx" VERBATIM)
    add_executable(nativemaker_fpl_tests tests/fixtures/fpl_host.cpp "${DIR}/generated_unit_0000.cpp" "${DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_fpl_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_fpl_tests COMMAND nativemaker_fpl_tests "${DIR}/module.prx")
endif()

add_executable(psp_api_probe tools/psp_api_probe.cpp)
target_link_libraries(psp_api_probe PRIVATE psp_nativemaker_runtime)

if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_x11_scanout_tests tests/x11_scanout_tests.cpp)
    target_compile_features(nativemaker_x11_scanout_tests PRIVATE cxx_std_20)
    add_test(NAME nativemaker_x11_scanout_tests COMMAND nativemaker_x11_scanout_tests)
    add_executable(nativemaker_ge_direct_texture_tests tests/ge_direct_texture_tests.cpp)
    target_link_libraries(nativemaker_ge_direct_texture_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_direct_texture_tests COMMAND nativemaker_ge_direct_texture_tests)
    add_executable(nativemaker_ge_direct_edram_tests tests/ge_direct_edram_tests.cpp)
    target_link_libraries(nativemaker_ge_direct_edram_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_direct_edram_tests COMMAND nativemaker_ge_direct_edram_tests)
endif()

if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_media_firmware_module_tests tests/media_firmware_module_tests.cpp)
    target_link_libraries(nativemaker_media_firmware_module_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_media_firmware_module_tests COMMAND nativemaker_media_firmware_module_tests)
endif()

if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_ge_early_depth_tests tests/ge_early_depth_tests.cpp)
    target_link_libraries(nativemaker_ge_early_depth_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_early_depth_tests COMMAND nativemaker_ge_early_depth_tests)
endif()

if(PSPRECOMP_BUILD_TESTS AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(nativemaker_ge_sprite_tests tests/ge_sprite_tests.cpp)
    target_link_libraries(nativemaker_ge_sprite_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_sprite_tests COMMAND nativemaker_ge_sprite_tests)
    add_test(NAME nativemaker_ge_gl_sprite_tests COMMAND nativemaker_ge_sprite_tests --gl)
    set_tests_properties(nativemaker_ge_gl_sprite_tests PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(nativemaker_gl_attachment_cache_tests tests/gl_attachment_cache_tests.cpp)
    target_include_directories(nativemaker_gl_attachment_cache_tests PRIVATE include)
    add_test(NAME nativemaker_gl_attachment_cache_tests COMMAND nativemaker_gl_attachment_cache_tests)
    add_executable(nativemaker_ge_gl_hardware_tests tests/ge_gl_hardware_tests.cpp)
    target_link_libraries(nativemaker_ge_gl_hardware_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_gl_hardware_tests COMMAND nativemaker_ge_gl_hardware_tests)
    set_tests_properties(nativemaker_ge_gl_hardware_tests PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(nativemaker_ge_gl_compute_tests tests/ge_gl_compute_tests.cpp)
    target_link_libraries(nativemaker_ge_gl_compute_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_gl_compute_tests COMMAND nativemaker_ge_gl_compute_tests)
    set_tests_properties(nativemaker_ge_gl_compute_tests PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(nativemaker_ge_gl_batch_tests tests/ge_gl_batch_tests.cpp)
    target_link_libraries(nativemaker_ge_gl_batch_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_gl_batch_tests COMMAND nativemaker_ge_gl_batch_tests)
    set_tests_properties(nativemaker_ge_gl_batch_tests PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME nativemaker_ge_gl_resident_tests COMMAND nativemaker_ge_gl_batch_tests --resident)
    set_tests_properties(nativemaker_ge_gl_resident_tests PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME nativemaker_ge_gl_multistate_tests COMMAND nativemaker_ge_gl_batch_tests --multistate)
    set_tests_properties(nativemaker_ge_gl_multistate_tests PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(nativemaker_ge_gl_tiles_tests tests/ge_gl_tiles_tests.cpp)
    target_link_libraries(nativemaker_ge_gl_tiles_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_gl_tiles_tests COMMAND nativemaker_ge_gl_tiles_tests)
    set_tests_properties(nativemaker_ge_gl_tiles_tests PROPERTIES SKIP_RETURN_CODE 77)
endif()
if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_ge_texture_cache_tests tests/ge_texture_cache_tests.cpp)
    target_link_libraries(nativemaker_ge_texture_cache_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_texture_cache_tests COMMAND nativemaker_ge_texture_cache_tests)
endif()

if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_ge_gl_canonical_tests tests/ge_gl_canonical_tests.cpp)
    target_link_libraries(nativemaker_ge_gl_canonical_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_gl_canonical_tests COMMAND nativemaker_ge_gl_canonical_tests)
    set_tests_properties(nativemaker_ge_gl_canonical_tests PROPERTIES SKIP_RETURN_CODE 77)

    add_executable(nativemaker_gl_edram_draw_session_tests tests/gl_edram_draw_session_tests.cpp)
    target_link_libraries(nativemaker_gl_edram_draw_session_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_gl_edram_draw_session_tests COMMAND nativemaker_gl_edram_draw_session_tests)
    set_tests_properties(nativemaker_gl_edram_draw_session_tests PROPERTIES SKIP_RETURN_CODE 77)

    add_executable(nativemaker_gl_edram_page_store_tests tests/gl_edram_page_store_tests.cpp)
    target_link_libraries(nativemaker_gl_edram_page_store_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_gl_edram_page_store_tests COMMAND nativemaker_gl_edram_page_store_tests)
    set_tests_properties(nativemaker_gl_edram_page_store_tests PROPERTIES SKIP_RETURN_CODE 77)

    add_executable(nativemaker_edram_submission_tests tests/edram_submission_tests.cpp)
    target_link_libraries(nativemaker_edram_submission_tests PRIVATE psprecomp_core)
    add_test(NAME nativemaker_edram_submission_tests COMMAND nativemaker_edram_submission_tests)

    add_executable(nativemaker_edram_ownership_tests tests/edram_ownership_tests.cpp)
    target_link_libraries(nativemaker_edram_ownership_tests PRIVATE psprecomp_core)
    add_test(NAME nativemaker_edram_ownership_tests COMMAND nativemaker_edram_ownership_tests)
endif()
if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_scheduled_profile_tests tests/scheduled_profile_tests.cpp)
    target_link_libraries(nativemaker_scheduled_profile_tests PRIVATE psprecomp_core)
    add_test(NAME nativemaker_scheduled_profile_tests COMMAND nativemaker_scheduled_profile_tests)
endif()
if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_edram_ownership_integration_tests tests/edram_ownership_integration_tests.cpp)
    target_link_libraries(nativemaker_edram_ownership_integration_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_edram_ownership_integration_tests COMMAND nativemaker_edram_ownership_integration_tests)
endif()

if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_ge_raster_span_tests tests/ge_raster_span_tests.cpp)
    target_link_libraries(nativemaker_ge_raster_span_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_raster_span_tests COMMAND nativemaker_ge_raster_span_tests)
    add_executable(nativemaker_ge_textured_workers_tests tests/ge_textured_workers_tests.cpp)
    target_link_libraries(nativemaker_ge_textured_workers_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_ge_textured_workers_tests COMMAND nativemaker_ge_textured_workers_tests)
    add_executable(nativemaker_raster_row_pool_tests tests/raster_row_pool_tests.cpp)
    target_link_libraries(nativemaker_raster_row_pool_tests PRIVATE Threads::Threads)
    add_test(NAME nativemaker_raster_row_pool_tests COMMAND nativemaker_raster_row_pool_tests)
    add_test(NAME nativemaker_ge_persistent_workers_tests COMMAND nativemaker_ge_textured_workers_tests)
    set_tests_properties(nativemaker_ge_persistent_workers_tests PROPERTIES ENVIRONMENT "NATIVEMAKER_RASTER_PERSISTENT_WORKERS=1")
endif()

if(PSPRECOMP_BUILD_TESTS AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_GENERATOR STREQUAL "Ninja")
    add_test(NAME nativemaker_regression_cache_tests COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_regression_cache.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/regression_cache.py")
    set_tests_properties(nativemaker_regression_cache_tests PROPERTIES TIMEOUT 120)
endif()

# Real AOT execution of fixed-ELF section-derived jump-table targets and
# Allegrex HI:LO multiply-accumulate, including unsigned wrap and signed edges.
if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_make_fixed_table_fixture tests/fixtures/make_fixed_table_fixture.cpp)
    set(TABLE_DIR "${CMAKE_CURRENT_BINARY_DIR}/fixed_table_fixture")
    add_custom_command(OUTPUT "${TABLE_DIR}/fixture.elf"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${TABLE_DIR}"
        COMMAND $<TARGET_FILE:nativemaker_make_fixed_table_fixture> "${TABLE_DIR}/fixture.elf"
        DEPENDS nativemaker_make_fixed_table_fixture VERBATIM)
    add_custom_command(OUTPUT "${TABLE_DIR}/generated_unit_0000.cpp" "${TABLE_DIR}/generated_registry.cpp"
        BYPRODUCTS "${TABLE_DIR}/generated_units.hpp" "${TABLE_DIR}/auto_codegen_report.json"
        COMMAND $<TARGET_FILE:psp_recomp> "${TABLE_DIR}/fixture.elf" --auto "${TABLE_DIR}" 0x08804000 0x20000 fixed_table 32
        DEPENDS psp_recomp "${TABLE_DIR}/fixture.elf" VERBATIM)
    add_executable(nativemaker_fixed_table_tests tests/fixtures/fixed_table_host.cpp
        "${TABLE_DIR}/generated_unit_0000.cpp" "${TABLE_DIR}/generated_registry.cpp")
    target_link_libraries(nativemaker_fixed_table_tests PRIVATE psprecomp_core)
    add_test(NAME nativemaker_fixed_table_tests COMMAND nativemaker_fixed_table_tests "${TABLE_DIR}/fixture.elf")
endif()

if(PSPRECOMP_BUILD_TESTS)
    add_executable(nativemaker_message_pipe_tests tests/message_pipe_tests.cpp)
    target_link_libraries(nativemaker_message_pipe_tests PRIVATE psp_nativemaker_runtime)
    add_test(NAME nativemaker_message_pipe_tests COMMAND nativemaker_message_pipe_tests)
endif()
