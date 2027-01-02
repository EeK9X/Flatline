cmake_minimum_required(VERSION 3.24)
# Version: MAJOR.MINOR here; the third number is the CI build number, so every
# build handed out has its own name (Flatline-1.4.17-portable).
project(Flatline VERSION 2.26 LANGUAGES C CXX)
set(SPIKEBUSTER_BUILD_NUMBER 0)
if(DEFINED ENV{SPIKEBUSTER_BUILD_NUMBER})
    set(SPIKEBUSTER_BUILD_NUMBER "$ENV{SPIKEBUSTER_BUILD_NUMBER}")
endif()
set(SPIKEBUSTER_VERSION "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${SPIKEBUSTER_BUILD_NUMBER}")
# The minor version as a number for C++ and resource files, where 08 is an invalid octal number.
math(EXPR FLATLINE_VERSION_MINOR_NUMBER "${PROJECT_VERSION_MINOR}")

# Builds must not reveal the build machine: trim the source folder from __FILE__
# (PresentMon's asserts and logs use it), in both slash styles.
if(MSVC)
    file(TO_NATIVE_PATH "${CMAKE_SOURCE_DIR}/" FLATLINE_SOURCE_NATIVE)
    add_compile_options("/d1trimfile:${FLATLINE_SOURCE_NATIVE}" "/d1trimfile:${CMAKE_SOURCE_DIR}/")
endif()

# The C++ runtime is built in (/MT), so Flatline needs no Visual C++ Redistributable. With the shared msvcp140.dll,
# a PC with an older one (or Wine's) locks std::mutex wrongly: the window froze in the random-click run (1.86).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(SPIKEBUSTER_BUILD_TESTS "Build the Flatline unit tests" ON)
# CI builds the 32-bit FlatlinePacer32.dll in a second, pacer-only configure (-A Win32).
option(FLATLINE_PACER_ONLY "Build only the in-game limiter DLL" OFF)
# 1.48: the Experimental build (EXPERIMENTAL.md). Same code; experimental features show only here.
option(FLATLINE_EXPERIMENTAL "Build the Experimental edition" OFF)
# README pictures: `--screenshot-demo <tab>` opens a tab filled with sample data. Never in a release (CI checks).
option(FLATLINE_SCREENSHOTS "Build the screenshot build" OFF)
if(FLATLINE_PACER_ONLY)
    set(SPIKEBUSTER_BUILD_TESTS OFF)
endif()

# ---------------------------------------------------------------------------
# Portable core logic (no Windows headers). Shared by the app and the tests.
# ---------------------------------------------------------------------------
if(NOT FLATLINE_PACER_ONLY)
add_library(spikebuster_core STATIC
    src/core/adapter_telemetry.cpp
    src/core/anticheat.cpp
    src/core/frame_analysis.cpp
    src/core/frame_gen.cpp
    src/core/frame_pacer.cpp
    src/core/game_filter.cpp
    src/core/game_join.cpp
    src/core/ingame_keys.cpp
    src/core/gsync.cpp
    src/core/other_gpu.cpp
    src/core/gpu_apis.cpp
    src/core/latency.cpp
    src/core/limiter_store.cpp
    src/core/low_latency.cpp
    src/core/load_cap.cpp
    src/core/auto_pacing.cpp
    src/core/tear_hide.cpp
    src/core/driver_pacing.cpp
    src/core/motion.cpp
    src/core/moved_settings.cpp
    src/core/cpu_temp.cpp
    src/core/osd.cpp
    src/core/overlays.cpp
    src/core/overlay_block.cpp
    src/core/background_apps.cpp
    src/core/session_compare.cpp
    src/core/presentation.cpp
    src/core/reflex.cpp
    src/core/refresh_pacing.cpp
    src/core/display_strobe.cpp
    src/core/motion_list.cpp
    src/core/strobe_guard.cpp
    src/core/steady_motion.cpp
    src/core/motion_capture_check.cpp
    src/core/hdr.cpp
    src/core/color_management.cpp
    src/core/hdr_fix.cpp
    src/core/sdr_hdr.cpp
    src/core/windows_hdr.cpp
    src/core/reshade_preset.cpp
    src/core/text.cpp
    src/core/trace_loss.cpp
    src/core/update.cpp
    src/core/test_switches.cpp
    src/core/own_files.cpp
    src/core/settings_file.cpp
    src/core/safe_paths.cpp
    src/core/feedback.cpp
    src/core/upscaler.cpp
)
target_include_directories(spikebuster_core PUBLIC src)
target_compile_features(spikebuster_core PUBLIC cxx_std_20)
if(MSVC)
    target_compile_options(spikebuster_core PRIVATE /W4 /WX /EHsc /utf-8)
else()
    target_compile_options(spikebuster_core PRIVATE -Wall -Wextra -Werror)
endif()
endif()

# ---------------------------------------------------------------------------
# In-game limiter DLL (64-bit, or 32-bit with FLATLINE_PACER_ONLY)
# ---------------------------------------------------------------------------
if(WIN32)
    # FlatlinePacer.dll / FlatlinePacer32.dll: the in-game limiter that Flatline
    # loads into single-player games (opt-in). Static C runtime, so it loads in any game, and only
    # kernel32/user32 imports; Direct3D is loaded at run time. MinHook (BSD-2)
    # provides the function hooks; vendored unmodified, see third_party/README.md.
    set(MINHOOK_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/third_party/minhook)
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        set(FLATLINE_HDE hde32)
    else()
        set(FLATLINE_HDE hde64)
    endif()
    add_library(FlatlinePacer SHARED
        src/pacer/pacer_dll.cpp
        src/pacer/motion_loop.cpp
        src/pacer/motion_dxgi.cpp
        src/pacer/motion_presenter.cpp
        src/core/refresh_pacing.cpp
        src/core/strobe_guard.cpp
        src/core/steady_motion.cpp
        src/pacer/steady_drawing.cpp
        src/pacer/split_marks.cpp
        src/pacer/motion_vulkan.cpp
        src/pacer/motion_grab_vulkan.cpp
        src/pacer/motion_d3d9.cpp
        src/core/frame_pacer.cpp
        src/core/low_latency.cpp
        src/core/load_cap.cpp
        src/core/tear_hide.cpp
        src/pacer/display_clock.cpp
        src/pacer/present_mode.cpp
        src/pacer/whole_frames.cpp
        src/core/driver_pacing.cpp
        src/pacer/nv_sleep.cpp
        src/pacer/nv_sleep_nvapi.cpp
        src/pacer/nv_sleep_vulkan.cpp
        src/core/motion.cpp
        src/pacer/gpu_fence.cpp
        src/pacer/color_space.cpp
        src/pacer/sdr_hdr.cpp
        src/pacer/sdr_hdr_vulkan.cpp
        src/pacer/sdr_hdr_screen.cpp
        src/pacer/dxgi_join.cpp
        src/core/hdr.cpp
        src/core/hdr_fix.cpp
        ${MINHOOK_ROOT}/src/buffer.c
        ${MINHOOK_ROOT}/src/hook.c
        ${MINHOOK_ROOT}/src/trampoline.c
        ${MINHOOK_ROOT}/src/hde/${FLATLINE_HDE}.c
        src/pacer/pacer.rc
    )
    set(FLATLINE_PACER_FILE FlatlinePacer.dll)
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        set(FLATLINE_PACER_FILE FlatlinePacer32.dll)
    endif()
    configure_file(src/pacer/pacer_version.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/pacer_version.h @ONLY)
    target_include_directories(FlatlinePacer PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated ${MINHOOK_ROOT}/include ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vulkan/include)
    target_compile_features(FlatlinePacer PRIVATE cxx_std_20)
    target_compile_definitions(FlatlinePacer PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00
        FLATLINE_VERSION_MAJOR=${PROJECT_VERSION_MAJOR} FLATLINE_VERSION_MINOR=${FLATLINE_VERSION_MINOR_NUMBER})
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        set_target_properties(FlatlinePacer PROPERTIES OUTPUT_NAME FlatlinePacer32)
    endif()
    target_compile_options(FlatlinePacer PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4 /EHsc /utf-8 /permissive->)
    set_source_files_properties(${MINHOOK_ROOT}/src/buffer.c ${MINHOOK_ROOT}/src/hook.c ${MINHOOK_ROOT}/src/trampoline.c
        ${MINHOOK_ROOT}/src/hde/${FLATLINE_HDE}.c PROPERTIES COMPILE_OPTIONS "/W0")
    target_link_libraries(FlatlinePacer PRIVATE user32 uuid)
    # 1.57: NVIDIA driver low latency (src/pacer/nv_sleep_nvapi.cpp), NVAPI (MIT).
    target_include_directories(FlatlinePacer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nvapi)
    set_source_files_properties(src/pacer/nv_sleep_nvapi.cpp PROPERTIES COMPILE_OPTIONS "/W0")
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        target_link_libraries(FlatlinePacer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nvapi/amd64/nvapi64.lib)
    else()
        target_link_libraries(FlatlinePacer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nvapi/x86/nvapi.lib)
    endif()
    install(TARGETS FlatlinePacer RUNTIME DESTINATION .)
endif()

# ---------------------------------------------------------------------------
# Windows application
# ---------------------------------------------------------------------------
if(WIN32 AND NOT FLATLINE_PACER_ONLY)
    # Intel PresentMon 2.6.1 PresentData (ETW present analysis), its frame-metrics
    # calculator (CommonUtilities/mc) and the subset of CommonUtilities they need. Vendored unmodified; see third_party/README.md.
    set(PRESENTMON_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/third_party/PresentMon)
    set(PRESENTMON_SOURCES
        ${PRESENTMON_ROOT}/PresentData/Debug.cpp
        ${PRESENTMON_ROOT}/PresentData/GpuTrace.cpp
        ${PRESENTMON_ROOT}/PresentData/InterPresentActivity.cpp
        ${PRESENTMON_ROOT}/PresentData/NvidiaTraceConsumer.cpp
        ${PRESENTMON_ROOT}/PresentData/PresentMonTraceConsumer.cpp
        ${PRESENTMON_ROOT}/PresentData/PresentMonTraceSession.cpp
        ${PRESENTMON_ROOT}/PresentData/TraceConsumer.cpp
        ${PRESENTMON_ROOT}/PresentData/TraceLogging.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/Exception.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/Hash.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/Memory.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/PrecisionWaiter.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/Qpc.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/log/Channel.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/log/EntryBuilder.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/log/ErrorCode.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/log/GlobalPolicy.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/log/IdentificationTable.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/log/Level.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/log/LinePolicy.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/log/LineTable.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/log/Log.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/log/MsvcDebugDriver.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/log/PanicLogger.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/log/StackTrace.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/log/Subsystem.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/log/TextFormatter.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/log/TimePoint.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/log/Verbose.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/mc/MetricsCalculator.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/mc/MetricsCalculatorAnimation.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/mc/MetricsCalculatorCpuGpu.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/mc/MetricsCalculatorDisplay.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/mc/MetricsCalculatorInput.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/mc/MetricsCalculatorInstrumented.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/mc/MetricsCalculatorInterFrameEvent.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/mc/MetricsTypes.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/mc/SwapChainState.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/mc/UnifiedSwapChain.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/mt/Thread.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/str/String.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/win/Handle.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/win/HrError.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/win/HrErrorCodeProvider.cpp
        ${PRESENTMON_ROOT}/IntelPresentMon/CommonUtilities/win/Utilities.cpp
    )
    add_library(presentmon_data STATIC ${PRESENTMON_SOURCES})
    target_include_directories(presentmon_data PUBLIC
        ${PRESENTMON_ROOT}
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cereal/include
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/concurrentqueue/include
    )
    # PresentMon's own projects build with /std:c++latest (it uses <stacktrace>).
    target_compile_features(presentmon_data PUBLIC cxx_std_23)
    target_compile_definitions(presentmon_data PUBLIC
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
        PRESENTMON_ENABLE_DEBUG_TRACE=0
    )
    target_compile_options(presentmon_data PRIVATE /W0 /EHsc /utf-8 /permissive- /bigobj)
    target_link_libraries(presentmon_data PUBLIC tdh advapi32 ole32)

    add_executable(Flatline WIN32
        src/app/main.cpp
        src/app/integrations.cpp
        src/app/presentation_etw.cpp
        src/app/reflex_scan.cpp
        src/app/phosphor_status.cpp
        src/app/themed_dialog.cpp
        src/app/presentmon_log.cpp
        src/app/nvidia_drs.cpp
        src/app/nvidia_vrr.cpp
        src/app/other_gpu_driver.cpp
        src/app/updater.cpp
        src/app/overlay_block.cpp
        src/app/background_apps.cpp
        src/app/sensors.cpp
        src/app/cpu_temp_reader.cpp
        src/app/pacer_host.cpp
        src/app/game_start_watch.cpp
        src/app/display_mode.cpp
        src/app/hdr_display.cpp
        src/app/motion_test.cpp
        src/app/motion_test_render.cpp
        src/app/spikebuster.rc
        src/app/spikebuster.manifest
    )
    target_compile_definitions(Flatline PRIVATE _WIN32_WINNT=0x0A00 FLATLINE_SCREENSHOTS=$<BOOL:${FLATLINE_SCREENSHOTS}>)
    # Version and commit, shown in the title bar, the report and the file properties.
    set(SPIKEBUSTER_BUILD_ID "local")
    if(DEFINED ENV{SPIKEBUSTER_COMMIT})
        string(SUBSTRING "$ENV{SPIKEBUSTER_COMMIT}" 0 7 SPIKEBUSTER_BUILD_ID)
    endif()
    if(FLATLINE_EXPERIMENTAL)
        set(FLATLINE_EXPERIMENTAL_VALUE 1)
        set(FLATLINE_EDITION " Experimental")
    else()
        set(FLATLINE_EXPERIMENTAL_VALUE 0)
        set(FLATLINE_EDITION "")
    endif()
    configure_file(src/app/version.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/version.h @ONLY)
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/version.txt "${SPIKEBUSTER_VERSION}")
    target_include_directories(Flatline PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
    # The UAC level comes from spikebuster.manifest, not the linker's asInvoker default.
    target_link_options(Flatline PRIVATE /MANIFESTUAC:NO)
    # Windows' own DLLs come from System32 only, never from Flatline's folder (1.94; CI checks the flag). The flag doesn't
    # reach the DLLs those DLLs load, so the ones outside Windows' KnownDLLs list load on first use, after wWinMain has set
    # the same rule for the whole process (1.96; CI checks that every DLL loaded at start is on that list).
    target_link_options(Flatline PRIVATE /DEPENDENTLOADFLAG:0x800)
    foreach(dll dwmapi api-ms-win-shcore-scaling-l1-1-1 version comctl32 uxtheme pdh winhttp bcrypt rstrtmgr tdh)
        target_link_options(Flatline PRIVATE /DELAYLOAD:${dll}.dll)
    endforeach()
    target_compile_options(Flatline PRIVATE /W4 /EHsc /utf-8 /permissive-)
    # These files include PresentMon or NVAPI headers, which are not /W4 clean.
    set_source_files_properties(src/app/presentation_etw.cpp src/app/presentmon_log.cpp src/app/nvidia_drs.cpp src/app/sensors.cpp PROPERTIES COMPILE_OPTIONS "/W0")
    # NVIDIA NVAPI (MIT): driver settings for the frame-rate cap. Vendored unmodified; see third_party/README.md.
    target_include_directories(Flatline PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nvapi)
    # Vulkan headers (Apache-2.0 or MIT) for the motion test pattern; vulkan-1.dll is loaded at run time.
    target_include_directories(Flatline PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vulkan/include)
    target_link_libraries(Flatline PRIVATE
        spikebuster_core presentmon_data
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nvapi/amd64/nvapi64.lib
        dwmapi shcore version comctl32 uxtheme shell32 comdlg32 ole32 oleaut32 uuid pdh setupapi winhttp crypt32 bcrypt rstrtmgr delayimp
    )
    set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT Flatline)
    install(TARGETS Flatline RUNTIME DESTINATION .)
    add_dependencies(Flatline FlatlinePacer)

    # UI test (tests/ui): drives the real Flatline.exe from a fresh portable folder. Not shipped.
    add_executable(flatline_ui_test tests/ui/flatline_ui_test.cpp)
    target_include_directories(flatline_ui_test PRIVATE third_party/vulkan/include)
    target_compile_definitions(flatline_ui_test PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00)
    target_compile_options(flatline_ui_test PRIVATE /W4 /WX /EHsc /utf-8 /permissive-)
    target_link_libraries(flatline_ui_test PRIVATE dwmapi shell32 ole32 oleaut32 oleacc user32 gdi32)
    target_compile_features(flatline_ui_test PRIVATE cxx_std_20)
    # Stand-in AMD and Intel driver for the UI test's --other-gpu run. Not shipped.
    add_library(fake_gpu_driver SHARED tests/ui/fake_gpu_driver.cpp)
    target_include_directories(fake_gpu_driver PRIVATE src)
    target_compile_definitions(fake_gpu_driver PRIVATE UNICODE _UNICODE)
    target_compile_options(fake_gpu_driver PRIVATE /W4 /WX /EHsc /utf-8 /permissive-)
    target_compile_features(fake_gpu_driver PRIVATE cxx_std_20)

endif()

# ---------------------------------------------------------------------------
# Flatline for Linux (docs/LINUX.md): the `flatline` command and its Vulkan layer
# ---------------------------------------------------------------------------
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT FLATLINE_PACER_ONLY)
    # The layer loads into games, so it needs nothing but libc: the C++ runtime is built in and no symbol but the
    # Vulkan loader's one is visible.
    option(FLATLINE_LINUX_32 "Build the layer for 32-bit games too (needs g++-multilib)" OFF)
    set(FLATLINE_LAYERS FlatlineLayer)
    if(FLATLINE_LINUX_32)
        list(APPEND FLATLINE_LAYERS FlatlineLayer32)
    endif()
    foreach(layer ${FLATLINE_LAYERS})
        add_library(${layer} MODULE
            src/linux/layer.cpp
            src/linux/limiter.cpp
            src/linux/profile.cpp
            src/core/frame_pacer.cpp
            src/core/limiter_store.cpp
        )
        target_include_directories(${layer} PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vulkan/include)
        target_compile_features(${layer} PRIVATE cxx_std_20)
        target_compile_definitions(${layer} PRIVATE VK_NO_PROTOTYPES _FILE_OFFSET_BITS=64)
        target_compile_options(${layer} PRIVATE -Wall -Wextra -Werror -fvisibility=hidden -fvisibility-inlines-hidden)
        target_link_options(${layer} PRIVATE -static-libstdc++ -static-libgcc -Wl,--exclude-libs,ALL -Wl,--no-undefined -Wl,-z,nodelete)
        set(FLATLINE_LAYER_FILE lib${layer}.so)
        set(FLATLINE_LAYER_ARCH 64)
        if(layer STREQUAL "FlatlineLayer32")
            set(FLATLINE_LAYER_ARCH 32)
            target_compile_options(${layer} PRIVATE -m32 -msse2 -mfpmath=sse)
            target_link_options(${layer} PRIVATE -m32)
        endif()
        set(FLATLINE_LAYER_FOLDER ${CMAKE_BINARY_DIR}/linux/share/vulkan/implicit_layer.d)
        set_target_properties(${layer} PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${FLATLINE_LAYER_FOLDER})
        configure_file(src/linux/layer.json.in ${FLATLINE_LAYER_FOLDER}/${layer}.json @ONLY)
    endforeach()

    add_library(flatline_linux STATIC src/linux/launch.cpp src/linux/limiter.cpp src/linux/profile.cpp src/linux/store.cpp)
    target_link_libraries(flatline_linux PUBLIC spikebuster_core)
    target_compile_options(flatline_linux PRIVATE -Wall -Wextra -Werror)
    add_executable(flatline_command src/linux/main.cpp)
    target_link_libraries(flatline_command PRIVATE flatline_linux)
    target_compile_definitions(flatline_command PRIVATE FLATLINE_LINUX_VERSION="${SPIKEBUSTER_VERSION}")
    target_compile_options(flatline_command PRIVATE -Wall -Wextra -Werror)
    target_link_options(flatline_command PRIVATE -static-libstdc++ -static-libgcc)
    set_target_properties(flatline_command PROPERTIES OUTPUT_NAME flatline RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/linux)

    # The window, with the Qt from tools/linux/build-qt.sh (the approved version, no other).
    set(FLATLINE_QT "" CACHE PATH "Folder with the Qt from tools/linux/build-qt.sh; empty: build without the window")
    if(FLATLINE_QT)
        find_package(Qt6 6.12.1 EXACT REQUIRED COMPONENTS Widgets Network PATHS ${FLATLINE_QT} NO_DEFAULT_PATH)
        add_library(flatline_window STATIC src/linux/window.cpp src/linux/widgets.cpp)
        target_link_libraries(flatline_window PUBLIC flatline_linux Qt6::Widgets)
        target_compile_definitions(flatline_window PUBLIC FLATLINE_LINUX_VERSION="${SPIKEBUSTER_VERSION}" QT_NO_KEYWORDS)
        target_compile_options(flatline_window PRIVATE -Wall -Wextra -Werror)
        add_executable(flatline_window_app src/linux/window_main.cpp)
        target_link_libraries(flatline_window_app PRIVATE flatline_window Qt6::Network)
        target_compile_options(flatline_window_app PRIVATE -Wall -Wextra -Werror)
        set_target_properties(flatline_window_app PROPERTIES OUTPUT_NAME flatline-window RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/linux/window)
    endif()
endif()

# ---------------------------------------------------------------------------
# Unit tests (pure logic; build and run on any platform)
# ---------------------------------------------------------------------------
if(SPIKEBUSTER_BUILD_TESTS)
    enable_testing()
    add_executable(spikebuster_tests
        tests/test_main.cpp
        tests/presentation_tests.cpp
        tests/trace_loss_tests.cpp
        tests/adapter_and_text_tests.cpp
        tests/frame_analysis_tests.cpp
        tests/frame_gen_tests.cpp
        tests/gsync_tests.cpp
        tests/other_gpu_tests.cpp
        tests/update_tests.cpp
        tests/moved_settings_tests.cpp
        tests/test_switches_tests.cpp
        tests/own_files_tests.cpp
        tests/settings_file_tests.cpp
        tests/safe_paths_tests.cpp
        tests/feedback_tests.cpp
        tests/limiter_tests.cpp
        tests/game_join_tests.cpp
        tests/ingame_keys_tests.cpp
        tests/cpu_temp_tests.cpp
        tests/osd_tests.cpp
        tests/shortcut_tests.cpp
        tests/text_size_tests.cpp
        tests/latency_tests.cpp
        tests/overlay_tests.cpp
        tests/overlay_block_tests.cpp
        tests/experimental_tests.cpp
        tests/pacer_tests.cpp
        tests/game_filter_tests.cpp
        tests/motion_tests.cpp
        tests/motion_list_tests.cpp
        tests/refresh_sim_tests.cpp
        tests/steady_pace_tests.cpp
        tests/standby_queue_tests.cpp
        tests/display_strobe_tests.cpp
        tests/strobe_guard_tests.cpp
        tests/steady_motion_tests.cpp
        tests/reflex_tests.cpp
        tests/hdr_tests.cpp
        tests/color_management_tests.cpp
        tests/hdr_fix_tests.cpp
        tests/sdr_hdr_tests.cpp
        tests/windows_hdr_tests.cpp
        tests/reshade_preset_tests.cpp
        tests/low_latency_tests.cpp
        tests/load_cap_tests.cpp
        tests/driver_pacing_tests.cpp
        tests/auto_pacing_tests.cpp
        tests/tear_hide_tests.cpp
        tests/present_mode_tests.cpp
        src/pacer/present_mode.cpp
        tests/property_tests.cpp
    )
    target_link_libraries(spikebuster_tests PRIVATE spikebuster_core)
    target_include_directories(spikebuster_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vulkan/include)
    if(TARGET flatline_linux)
        target_sources(spikebuster_tests PRIVATE tests/linux/launch_tests.cpp tests/linux/store_tests.cpp)
        target_link_libraries(spikebuster_tests PRIVATE flatline_linux)
        if(FLATLINE_QT)
            add_executable(linux_window_test tests/linux/window_test.cpp)
            target_link_libraries(linux_window_test PRIVATE flatline_window)
            target_compile_options(linux_window_test PRIVATE -Wall -Wextra -Werror)
            add_test(NAME linux_window COMMAND linux_window_test ${CMAKE_BINARY_DIR}/window-pictures)
            set_tests_properties(linux_window PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
        endif()
        # The whole way in a real process: `flatline`, the Vulkan loader, the layer and a small game that draws to no
        # window. Needs the Vulkan loader and any Vulkan driver (Mesa's software one is enough).
        find_library(VULKAN_LOADER NAMES vulkan libvulkan.so.1)
        if(VULKAN_LOADER)
            add_executable(linux_test_game tests/linux/test_game.cpp)
            target_include_directories(linux_test_game PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vulkan/include)
            target_compile_features(linux_test_game PRIVATE cxx_std_20)
            target_compile_options(linux_test_game PRIVATE -Wall -Wextra -Werror -Wno-missing-field-initializers)
            target_link_libraries(linux_test_game PRIVATE ${VULKAN_LOADER})
            add_test(NAME linux_layer COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/linux/layer_test.sh ${CMAKE_BINARY_DIR}/linux $<TARGET_FILE:linux_test_game>)
        endif()
    endif()
    if(MSVC)
        target_compile_options(spikebuster_tests PRIVATE /W4 /WX /EHsc /utf-8)
    else()
        target_compile_options(spikebuster_tests PRIVATE -Wall -Wextra -Werror)
    endif()
    add_test(NAME spikebuster_tests COMMAND spikebuster_tests)
    if(WIN32)
        # Steady motion's shaders on Direct3D 11 (Windows' software device where there is no graphics card).
        add_executable(steady_gpu_test tests/steady_gpu_test.cpp src/pacer/steady_drawing.cpp src/pacer/split_marks.cpp)
        target_include_directories(steady_gpu_test PRIVATE src tests)
        target_compile_features(steady_gpu_test PRIVATE cxx_std_20)
        target_compile_definitions(steady_gpu_test PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00 NOMINMAX)
        if(MSVC)
            target_compile_options(steady_gpu_test PRIVATE /W4 /WX /EHsc /utf-8 /permissive-)
        endif()
        target_link_libraries(steady_gpu_test PRIVATE spikebuster_core d3d11 dxguid)
        add_test(NAME steady_gpu_test COMMAND steady_gpu_test)
        # Which games keep their cap, through the block Flatline shares with a game.
        add_executable(pacer_host_test tests/pacer_host_test.cpp src/app/pacer_host.cpp)
        target_include_directories(pacer_host_test PRIVATE src)
        target_compile_features(pacer_host_test PRIVATE cxx_std_20)
        target_compile_definitions(pacer_host_test PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00 NOMINMAX)
        if(MSVC)
            target_compile_options(pacer_host_test PRIVATE /W4 /WX /EHsc /utf-8 /permissive-)
        endif()
        target_link_libraries(pacer_host_test PRIVATE spikebuster_core)
        add_test(NAME pacer_host_test COMMAND pacer_host_test)
        if(MSVC)
            # Real and generated FPS through a real trace session. Needs administrator rights, as on CI.
            add_executable(frame_gen_etw_test tests/frame_gen_etw_test.cpp src/app/presentation_etw.cpp src/app/presentmon_log.cpp)
            target_compile_definitions(frame_gen_etw_test PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00 NOMINMAX)
            target_compile_options(frame_gen_etw_test PRIVATE /EHsc /utf-8 /permissive-)
            target_link_libraries(frame_gen_etw_test PRIVATE spikebuster_core presentmon_data d3d11 dxgi winmm)
            add_test(NAME frame_gen_etw_test COMMAND frame_gen_etw_test)
        endif()
    endif()
endif()
