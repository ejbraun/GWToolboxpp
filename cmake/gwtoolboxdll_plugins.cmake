add_library(plugin_base INTERFACE)
target_sources(plugin_base INTERFACE
    "plugins/Base/dllmain.cpp"
    "plugins/Base/PluginApi.cpp"
    "GWToolboxdll/PluginApi.h"
    "plugins/Base/stl.h"
    "plugins/Base/ToolboxPlugin.h"
    "plugins/Base/ToolboxPlugin.cpp"
    "plugins/Base/PluginUtils.h"
    "plugins/Base/PluginUtils.cpp"
    "plugins/Base/ToolboxUIPlugin.h"
    "plugins/Base/ToolboxUIPlugin.cpp"
    "GWToolboxdll/RectF.h"
    "GWToolboxdll/MinimapPlugin.h"
    # Compiled into each plugin DLL: plugins get their own SettingsDoc/ToolboxIni (not exported by GWToolboxdll).
    "GWToolboxdll/ToolboxIni.cpp"
    "GWToolboxdll/Utils/SettingsDoc.cpp")
target_include_directories(plugin_base INTERFACE
    "plugins/Base"
    "GWToolboxdll" # careful here, we only get access to exported and header functions!
    )
target_link_libraries(plugin_base INTERFACE
    imgui
    glaze::glaze
    gwca
    IconFontCppHeaders
    GWToolboxdll # for GetFont
    )
target_compile_definitions(plugin_base INTERFACE BUILD_DLL)

macro(add_tb_plugin PLUGIN)
    add_library(${PLUGIN} SHARED)
    file(GLOB SOURCES CONFIGURE_DEPENDS
        "${PROJECT_SOURCE_DIR}/plugins/${PLUGIN}/*.h"
        "${PROJECT_SOURCE_DIR}/plugins/${PLUGIN}/*.cpp")
    target_sources(${PLUGIN} PRIVATE ${SOURCES})
    target_include_directories(${PLUGIN} PRIVATE "${PROJECT_SOURCE_DIR}/plugins/${PLUGIN}")
    target_link_libraries(${PLUGIN} PRIVATE plugin_base)
    target_compile_options(${PLUGIN} PRIVATE /wd4201 /wd4505)
    target_compile_options(${PLUGIN} PRIVATE /Gy)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        # See note in GWToolboxdll/CMakeLists.txt — /W4 (=-Wall -Wextra)
        target_compile_options(${PLUGIN} PRIVATE $<$<CONFIG:Debug>:/Z7 /Od>)
        target_link_options(${PLUGIN} PRIVATE /OPT:REF /OPT:ICF /SAFESEH:NO)
        target_link_options(${PLUGIN} PRIVATE $<$<NOT:$<CONFIG:Debug>>:/INCREMENTAL:NO>)
    else()
        target_compile_options(${PLUGIN} PRIVATE /W4 /WX)
        target_compile_options(${PLUGIN} PRIVATE $<$<NOT:$<CONFIG:Debug>>:/GL>)
        target_compile_options(${PLUGIN} PRIVATE $<$<CONFIG:Debug>:/ZI /Od>)
        target_link_options(${PLUGIN} PRIVATE /WX /OPT:REF /OPT:ICF /SAFESEH:NO)
        target_link_options(${PLUGIN} PRIVATE $<$<NOT:$<CONFIG:Debug>>:/LTCG /INCREMENTAL:NO>)
    endif()
    target_link_options(${PLUGIN} PRIVATE $<$<CONFIG:Debug>:/IGNORE:4098 /OPT:NOREF /OPT:NOICF>)
    target_link_options(${PLUGIN} PRIVATE $<$<CONFIG:RelWithDebInfo>:/OPT:NOICF>)
    set_target_properties(${PLUGIN} PROPERTIES FOLDER "plugins/")

    # Standard build manifest next to every plugin dll: name, UTC compile time and
    # the dll's SHA-256 always; version only when the caller passes one as the
    # second argument (add_tb_plugin(<Name> <Version>)). POST_BUILD, not
    # configure_file, so compiled_at / sha256 refresh on every build. See
    # plugins/Base/write-plugin-manifest.cmake for the schema.
    set(_tb_plugin_version "")
    if(${ARGC} GREATER 1)
        set(_tb_plugin_version "${ARGV1}")
    endif()
    add_custom_command(TARGET ${PLUGIN} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
                -DNAME=${PLUGIN}
                -DDLL=$<TARGET_FILE:${PLUGIN}>
                -DOUTPUT=$<TARGET_FILE_DIR:${PLUGIN}>/${PLUGIN}.version.json
                -DVERSION=${_tb_plugin_version}
                -P "${PROJECT_SOURCE_DIR}/plugins/Base/write-plugin-manifest.cmake"
        COMMENT "Writing ${PLUGIN}.version.json"
        VERBATIM)
endmacro()

option(GWTOOLBOX_BUILD_EXAMPLE_PLUGIN "Build the ExamplePlugin sample (plugin-author reference; skipped in CI to save build time and keep it out of release artifacts)" ON)
if(GWTOOLBOX_BUILD_EXAMPLE_PLUGIN)
    add_tb_plugin(ExamplePlugin)
endif()
