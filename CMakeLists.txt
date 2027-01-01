cmake_minimum_required(VERSION 3.25)
project(Jmark VERSION 2.4.15.0 LANGUAGES C CXX)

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

# MicroTeX (cLaTeXMath) typesets LaTeX math. Its platform interfaces (Font,
# TextLayout, Graphics2D) are implemented on GDI+ in src/md/MicroTexWin32.cpp,
# which also rasterizes a formula into a wui::Bitmap. Only the core library is
# built here: MicroTeX's own platform backends and samples are not vendored.
set(MICROTEX_SRC
    third_party/microtex/src/latex.cpp
    third_party/microtex/src/render.cpp
    third_party/microtex/src/atom/atom_basic.cpp
    third_party/microtex/src/atom/atom_char.cpp
    third_party/microtex/src/atom/atom_impl.cpp
    third_party/microtex/src/atom/atom_matrix.cpp
    third_party/microtex/src/atom/atom_row.cpp
    third_party/microtex/src/atom/atom_space.cpp
    third_party/microtex/src/atom/colors_def.cpp
    third_party/microtex/src/atom/unit_conversion.cpp
    third_party/microtex/src/box/box.cpp
    third_party/microtex/src/box/box_factory.cpp
    third_party/microtex/src/box/box_group.cpp
    third_party/microtex/src/box/box_single.cpp
    third_party/microtex/src/core/core.cpp
    third_party/microtex/src/core/formula.cpp
    third_party/microtex/src/core/formula_def.cpp
    third_party/microtex/src/core/glue.cpp
    third_party/microtex/src/core/localized_num.cpp
    third_party/microtex/src/core/macro.cpp
    third_party/microtex/src/core/macro_def.cpp
    third_party/microtex/src/core/macro_impl.cpp
    third_party/microtex/src/core/parser.cpp
    third_party/microtex/src/fonts/alphabet.cpp
    third_party/microtex/src/fonts/font_basic.cpp
    third_party/microtex/src/fonts/font_info.cpp
    third_party/microtex/src/fonts/fonts.cpp
    third_party/microtex/src/utils/string_utils.cpp
    third_party/microtex/src/utils/utf.cpp
    third_party/microtex/src/utils/utils.cpp
    third_party/microtex/src/res/builtin/formula_mappings.res.cpp
    third_party/microtex/src/res/builtin/symbol_mapping.res.cpp
    third_party/microtex/src/res/builtin/tex_param.res.cpp
    third_party/microtex/src/res/builtin/tex_symbols.res.cpp
    third_party/microtex/src/res/parser/font_parser.cpp
    third_party/microtex/src/res/parser/formula_parser.cpp
    third_party/microtex/src/res/reg/builtin_font_reg.cpp
    third_party/microtex/src/res/reg/builtin_syms_reg.cpp
    third_party/microtex/src/res/font/bi10.def.cpp
    third_party/microtex/src/res/font/bx10.def.cpp
    third_party/microtex/src/res/font/cmbsy10.def.cpp
    third_party/microtex/src/res/font/cmbx10.def.cpp
    third_party/microtex/src/res/font/cmbxti10.def.cpp
    third_party/microtex/src/res/font/cmex10.def.cpp
    third_party/microtex/src/res/font/cmmi10.def.cpp
    third_party/microtex/src/res/font/cmmi10_unchanged.def.cpp
    third_party/microtex/src/res/font/cmmib10.def.cpp
    third_party/microtex/src/res/font/cmmib10_unchanged.def.cpp
    third_party/microtex/src/res/font/cmr10.def.cpp
    third_party/microtex/src/res/font/cmss10.def.cpp
    third_party/microtex/src/res/font/cmssbx10.def.cpp
    third_party/microtex/src/res/font/cmssi10.def.cpp
    third_party/microtex/src/res/font/cmsy10.def.cpp
    third_party/microtex/src/res/font/cmti10.def.cpp
    third_party/microtex/src/res/font/cmti10_unchanged.def.cpp
    third_party/microtex/src/res/font/cmtt10.def.cpp
    third_party/microtex/src/res/font/dsrom10.def.cpp
    third_party/microtex/src/res/font/eufb10.def.cpp
    third_party/microtex/src/res/font/eufm10.def.cpp
    third_party/microtex/src/res/font/i10.def.cpp
    third_party/microtex/src/res/font/moustache.def.cpp
    third_party/microtex/src/res/font/msam10.def.cpp
    third_party/microtex/src/res/font/msbm10.def.cpp
    third_party/microtex/src/res/font/r10.def.cpp
    third_party/microtex/src/res/font/r10_unchanged.def.cpp
    third_party/microtex/src/res/font/rsfs10.def.cpp
    third_party/microtex/src/res/font/sb10.def.cpp
    third_party/microtex/src/res/font/sbi10.def.cpp
    third_party/microtex/src/res/font/si10.def.cpp
    third_party/microtex/src/res/font/special.def.cpp
    third_party/microtex/src/res/font/ss10.def.cpp
    third_party/microtex/src/res/font/stmary10.def.cpp
    third_party/microtex/src/res/font/tt10.def.cpp
    third_party/microtex/src/res/sym/amsfonts.def.cpp
    third_party/microtex/src/res/sym/amssymb.def.cpp
    third_party/microtex/src/res/sym/base.def.cpp
    third_party/microtex/src/res/sym/stmaryrd.def.cpp
    third_party/microtex/src/res/sym/symspecial.def.cpp
    third_party/tinyxml2/tinyxml2.cpp)
add_library(clatexmath STATIC ${MICROTEX_SRC})
target_include_directories(clatexmath PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/microtex/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tinyxml2")
target_compile_definitions(clatexmath PRIVATE _HAS_STD_BYTE=0)
if(MSVC)
    # Third-party code: keep its warnings out of Jmark's /W4 build, and
    # optimise for size (/O1) since MicroTeX's big compile-in symbol/metric
    # tables dominate Jmark.exe with no runtime benefit from /O2 speed.
    target_compile_options(clatexmath PRIVATE /w $<$<CONFIG:Release>:/O1>)
endif()
target_link_libraries(clatexmath PUBLIC gdiplus)

# Embed every TeX font as a Win32 RCDATA-style resource (type "MTXFONT",
# name = path relative to the res root, e.g. "fonts/base/cmmi10.ttf") so
# Jmark.exe is a single self-contained file with no companion res/ directory.
# MicroTexWin32.cpp resolves Font::create(path, ...) against these resources.
set(_microtex_res "${CMAKE_CURRENT_SOURCE_DIR}/third_party/microtex/res")
file(GLOB_RECURSE _microtex_ttfs LIST_DIRECTORIES false "${_microtex_res}/fonts/*.ttf")
set(_microtex_font_rc "${CMAKE_CURRENT_BINARY_DIR}/microtex_fonts.rc")
set(_rc_lines "")
foreach(_ttf IN LISTS _microtex_ttfs)
    file(RELATIVE_PATH _rel "${_microtex_res}" "${_ttf}")
    string(REPLACE "\\" "/" _rel "${_rel}")
    # Flatten the path to a bare identifier (no quotes or slashes) so the
    # resource compiler stores the exact name and FindResourceW matches it.
    string(REPLACE "/" "_" _rname "${_rel}")
    string(REPLACE "\\" "/" _ttf_fwd "${_ttf}")
    string(APPEND _rc_lines "${_rname} MTXFONT \"${_ttf_fwd}\"\n")
endforeach()
file(GENERATE OUTPUT "${_microtex_font_rc}" CONTENT "${_rc_lines}")
set_source_files_properties("${_microtex_font_rc}" PROPERTIES
    OBJECT_DEPENDS "${_microtex_ttfs}")

add_executable(Jmark WIN32
    src/main.cpp
    src/app.rc
    "${CMAKE_CURRENT_BINARY_DIR}/app_version.rc"
    "${_microtex_font_rc}"
    src/app/FileAssoc.cpp
    src/app/Persist.cpp
    src/app/Shortcuts.cpp
    src/app/UpdateCheck.cpp
    src/export/CommandListPaintContext.cpp
    src/export/DocxExport.cpp
    src/export/PdfExport.cpp
    src/host/JmarkHost.cpp
    src/md/Buffer.cpp
    src/md/Parser.cpp
    src/md/Highlight.cpp
    src/md/Inline.cpp
    src/md/MathRender.cpp
    src/md/MicroTexWin32.cpp
    src/md/Mermaid.cpp
    src/md/Table.cpp
    src/md/Layout.cpp
    src/ui/AppState.cpp
    src/ui/Theme.cpp
    src/ui/SlashMenu.cpp
    src/ui/ThemePicker.cpp
    src/ui/Widgets.cpp)

# The .rc embeds the title mark as bytes, and neither the compiler nor Ninja sees
# that relationship: editing the PNG alone would leave a stale icon in the exe.
set_source_files_properties(src/app.rc PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/resources/jmark-title.png;${CMAKE_CURRENT_SOURCE_DIR}/src/resources/app.ico")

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
    "${CMAKE_CURRENT_SOURCE_DIR}/src/export"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/host"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/md"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ui")
target_link_libraries(Jmark PRIVATE wui_framework clatexmath winhttp d3d11 shlwapi winmm)

# Headless unit tests: the document kernel, the widgets that own user input, and a
# preview paint into Werfs' RecordingPaintContext. No window, no DWrite, no message
# loop, so the suite runs in CI and on a machine with no interactive session.
# main.cpp (wWinMain) and the Win32 host are deliberately not linked.
add_executable(JmarkTests
    tests/Tests.cpp
    "${_microtex_font_rc}"
    src/app/FileAssoc.cpp
    src/app/Persist.cpp
    src/app/Shortcuts.cpp
    src/app/UpdateCheck.cpp
    src/export/DocxExport.cpp
    src/md/Buffer.cpp
    src/md/Parser.cpp
    src/md/Highlight.cpp
    src/md/Inline.cpp
    src/md/MathRender.cpp
    src/md/MicroTexWin32.cpp
    src/md/Mermaid.cpp
    src/md/Table.cpp
    src/md/Layout.cpp
    src/ui/AppState.cpp
    src/ui/Theme.cpp
    src/ui/SlashMenu.cpp
    src/ui/ThemePicker.cpp
    src/ui/Widgets.cpp)
target_include_directories(JmarkTests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/app"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/export"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/host"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/md"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ui")
target_link_libraries(JmarkTests PRIVATE wui_framework clatexmath winhttp)

# Headless load benchmark: times OpenFile / first-screen / streaming parse on a
# large sample (pass the path as the first argument, default perf100mb.md).
add_executable(JmarkPerf
    tools/PerfLoad.cpp
    src/md/Buffer.cpp
    src/md/Parser.cpp
    src/md/Inline.cpp
    src/md/Table.cpp
    src/md/Layout.cpp
    src/ui/AppState.cpp
    src/ui/Theme.cpp)
target_include_directories(JmarkPerf PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/md"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ui")
target_link_libraries(JmarkPerf PRIVATE wui_framework)

# Spec probe: a tiny headless bridge for tools/spec_report.py. It uses the same
# buffer, block parser, inline parser and table reader as the preview, but no UI
# framework, so the Python report can check real Jmark text without a window.
add_executable(JmarkSpecProbe
    tools/SpecProbe.cpp
    "${_microtex_font_rc}"
    src/md/Buffer.cpp
    src/md/Parser.cpp
    src/md/Inline.cpp
    src/md/MathRender.cpp
    src/md/MicroTexWin32.cpp
    src/md/Table.cpp)
target_include_directories(JmarkSpecProbe PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/md"
    "${WERFS_SRC}"
    "${WERFS_SRC}/core"
    "${WERFS_SRC}/render")
target_link_libraries(JmarkSpecProbe PRIVATE wui_framework clatexmath)

# TeX fonts are embedded as Win32 resources in every executable; no res/ copy.
