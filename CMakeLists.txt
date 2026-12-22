cmake_minimum_required(VERSION 3.25)
project(Jmark VERSION 2.3.10.0 LANGUAGES C CXX)

# The project version also feeds the executable's VERSIONINFO, so the file
# properties of Jmark.exe report the same number as the docs.
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/src/app_version.rc.in"
               "${CMAKE_CURRENT_BINARY_DIR}/app_version.rc" @ONLY)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/W4 /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8 /MP)
    add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

    # ccache cannot cache MSVC compiles that write PDB debug info per object (/Zi).
    # Embedded (/Z7) puts the debug info in the .obj instead; it is cacheable and the
    # linker still merges it into the final PDB, so Debug builds hit the cache too.
    if(CMAKE_CXX_COMPILER_LAUNCHER MATCHES "ccache")
        set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
        string(REPLACE "/Zi" "/Z7" CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG}")
        string(REPLACE "/Zi" "/Z7" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
    endif()
endif()

# Werfs framework is consumed as source; local framework fixes live in the sibling tree.
# Default to the sibling ../Werfs directory, resolved from this source tree.
get_filename_component(_werfs_default_root "${CMAKE_CURRENT_SOURCE_DIR}/../Werfs" ABSOLUTE)
set(WERFS_ROOT "${_werfs_default_root}" CACHE PATH "Path to Werfs framework root")
if(NOT EXISTS "${WERFS_ROOT}/framework/src/core/Core.h")
    message(FATAL_ERROR "WERFS_ROOT does not look like Werfs: ${WERFS_ROOT}")
endif()
set(WERFS_SRC "${WERFS_ROOT}/framework/src")

# lunasvg is needed by Werfs Controls.cpp (SvgImage). Build it from Werfs' bundled copy.
set(LUNASVG_DISABLE_LOAD_SYSTEM_FONTS ON CACHE BOOL "" FORCE)
set(PLUTOVG_DISABLE_FONT_FACE_CACHE_LOAD ON CACHE BOOL "" FORCE)
set(LUNASVG_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(PLUTOVG_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(PLUTOVG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${WERFS_ROOT}/third_party/lunasvg" "${CMAKE_BINARY_DIR}/lunasvg" EXCLUDE_FROM_ALL)

file(GLOB WUI_FRAMEWORK_SRC CONFIGURE_DEPENDS
    "${WERFS_SRC}/core/*.cpp"
    "${WERFS_SRC}/mvvm/*.cpp"
    "${WERFS_SRC}/waml/*.cpp"
    "${WERFS_SRC}/render/*.cpp"
    "${WERFS_SRC}/platform/*.cpp")

add_library(wui_framework STATIC ${WUI_FRAMEWORK_SRC})
target_include_directories(wui_framework PUBLIC
    "${WERFS_SRC}"
    "${WERFS_SRC}/core"
    "${WERFS_SRC}/mvvm"
    "${WERFS_SRC}/waml"
    "${WERFS_SRC}/render"
    "${WERFS_SRC}/platform")
target_compile_definitions(wui_framework PUBLIC
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN LUNASVG_BUILD_STATIC PLUTOVG_BUILD_STATIC)
target_link_libraries(wui_framework PUBLIC
    lunasvg d2d1 dwrite dwmapi windowscodecs ole32 shell32 comctl32 version uuid)

add_executable(Jmark WIN32
    src/main.cpp
    src/app.rc
    "${CMAKE_CURRENT_BINARY_DIR}/app_version.rc"
    src/app/Persist.cpp
    src/app/Shortcuts.cpp
    src/app/UpdateCheck.cpp
    src/host/JmarkHost.cpp
    src/md/Buffer.cpp
    src/md/Parser.cpp
    src/md/Highlight.cpp
    src/md/Inline.cpp
    src/md/MathRender.cpp
    src/md/Mermaid.cpp
    src/md/Table.cpp
    src/md/Layout.cpp
    src/ui/AppState.cpp
    src/ui/Theme.cpp
    src/ui/Widgets.cpp)

# The .rc embeds the title mark as bytes, and neither the compiler nor Ninja sees
# that relationship: editing the PNG alone would leave a stale icon in the exe.
set_source_files_properties(src/app.rc PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/resources/jmark-title.png")

# 标题栏图标已编译进资源（见 src/app.rc），exe 不再依赖同目录的图片文件。
# 示例文档改为内置：文件存在时复制到输出目录供直接查看，缺失时不应阻断构建。
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/JmarkSample.md")
    add_custom_command(TARGET Jmark POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/JmarkSample.md"
                "$<TARGET_FILE_DIR:Jmark>/JmarkSample.md")
endif()

target_include_directories(Jmark PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/app"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/host"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/md"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ui")
target_link_libraries(Jmark PRIVATE wui_framework winhttp)

# Headless unit tests: the document kernel, the widgets that own user input, and a
# preview paint into Werfs' RecordingPaintContext. No window, no DWrite, no message
# loop, so the suite runs in CI and on a machine with no interactive session.
# main.cpp (wWinMain) and the Win32 host are deliberately not linked.
add_executable(JmarkTests
    tests/Tests.cpp
    src/app/Persist.cpp
    src/app/Shortcuts.cpp
    src/app/UpdateCheck.cpp
    src/md/Buffer.cpp
    src/md/Parser.cpp
    src/md/Highlight.cpp
    src/md/Inline.cpp
    src/md/MathRender.cpp
    src/md/Mermaid.cpp
    src/md/Table.cpp
    src/md/Layout.cpp
    src/ui/AppState.cpp
    src/ui/Theme.cpp
    src/ui/Widgets.cpp)
target_include_directories(JmarkTests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/app"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/host"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/md"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ui")
target_link_libraries(JmarkTests PRIVATE wui_framework winhttp)

# Spec probe: a tiny headless bridge for tools/spec_report.py. It uses the same
# buffer, block parser, inline parser and table reader as the preview, but no UI
# framework, so the Python report can check real Jmark text without a window.
add_executable(JmarkSpecProbe
    tools/SpecProbe.cpp
    src/md/Buffer.cpp
    src/md/Parser.cpp
    src/md/Inline.cpp
    src/md/MathRender.cpp
    src/md/Table.cpp)
target_include_directories(JmarkSpecProbe PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/md"
    "${WERFS_SRC}"
    "${WERFS_SRC}/core"
    "${WERFS_SRC}/render")
target_link_libraries(JmarkSpecProbe PRIVATE wui_framework)

