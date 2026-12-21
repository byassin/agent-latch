cmake_minimum_required(VERSION 3.24)

project(AgentLatch VERSION 0.7.2 LANGUAGES CXX RC)

set(AGENTLATCH_VERSION_LABEL_OVERRIDE "" CACHE STRING "Optional user-visible AgentLatch version label override")
if(AGENTLATCH_VERSION_LABEL_OVERRIDE)
    set(AGENTLATCH_VERSION_LABEL "${AGENTLATCH_VERSION_LABEL_OVERRIDE}")
else()
    set(AGENTLATCH_VERSION_LABEL "${PROJECT_VERSION}")
endif()

configure_file(
    resources/version.rc.in
    "${CMAKE_CURRENT_BINARY_DIR}/generated/version.rc"
    @ONLY
)
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/generated/version.rc" PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/resources/app.manifest;${CMAKE_CURRENT_SOURCE_DIR}/resources/app.ico;${CMAKE_CURRENT_SOURCE_DIR}/resources/resource.h"
)

add_executable(AgentLatch WIN32
    src/main.cpp
    src/app.cpp
    src/ui.cpp
    src/ui_theme.cpp
    src/types.cpp
    src/win_util.cpp
    src/settings.cpp
    src/startup_context.cpp
    tests/startup_context_tests.cpp
    src/power_request.cpp
    src/latch_registry.cpp
    src/agent_detector.cpp
    src/openai_ui_activity.cpp
    src/ipc.cpp
    src/hook_bridge.cpp
    src/claude_lifecycle.cpp
    tests/claude_lifecycle_tests.cpp
    tests/native_ui_tests.cpp
    src/diagnostics.cpp
    src/sleep_history.cpp
    src/integration_health.cpp
    src/codex_trust.cpp
    src/status_report.cpp
    tests/status_report_tests.cpp
    tests/power_request_tests.cpp
    src/watchdog.cpp
    src/wake_sessions.cpp
    src/dashboard_capture.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/generated/version.rc"
)

target_compile_features(AgentLatch PRIVATE cxx_std_20)
target_include_directories(AgentLatch PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/resources"
)
target_compile_definitions(AgentLatch PRIVATE
    AGENTLATCH_VERSION="${AGENTLATCH_VERSION_LABEL}"
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00
)
target_link_libraries(AgentLatch PRIVATE
    advapi32
    comctl32
    comdlg32
    dwmapi
    gdi32
    kernel32
    ole32
    oleaut32
    oleacc
    shell32
    uiautomationcore
    user32
    uxtheme
    uuid
    windowscodecs
    wevtapi
)

if(MINGW)
    # Some portable MinGW distributions omit the implicit C++ runtime when
    # CMake archives a large WIN32 target before linking it. Keep the runtime
    # explicit and static so the release remains a single executable.
    target_link_libraries(AgentLatch PRIVATE stdc++)
endif()

if(MSVC)
    target_compile_options(AgentLatch PRIVATE
        /O1
        /GL
        /GS
        /guard:cf
        /sdl
        /W4
        /WX
        /permissive-
        /EHsc
        /utf-8
    )
    target_link_options(AgentLatch PRIVATE
        /LTCG
        /OPT:REF
        /OPT:ICF
        /DYNAMICBASE
        /NXCOMPAT
        /HIGHENTROPYVA
        /guard:cf
        /MANIFEST:NO
    )
else()
    target_compile_options(AgentLatch PRIVATE
        -Os
        -fabi-version=19
        -Wall
        -Wextra
        -Wpedantic
        -Werror
        -ffunction-sections
        -fdata-sections
    )
    target_link_options(AgentLatch PRIVATE
        -municode
        -mwindows
        -static-libgcc
        -static-libstdc++
        -Wl,--gc-sections
        -Wl,--dynamicbase
        -Wl,--nxcompat
        -Wl,--high-entropy-va
    )
endif()

set_target_properties(AgentLatch PROPERTIES
    OUTPUT_NAME "AgentLatch"
)
