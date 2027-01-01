cmake_minimum_required(VERSION 3.24)
project(SCToolsTests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(TB "${ROOT}/GWToolboxdll")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/Module.inc"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/ExtractSource.py" "${ROOT}" "${CMAKE_CURRENT_BINARY_DIR}"
    DEPENDS ExtractSource.py "${TB}/Modules/SCTools.cpp" "${TB}/Modules/SCTools.h" "${TB}/Modules/PluginSettingsModule.h" "${ROOT}/plugins/Base/ToolboxPlugin.cpp"
        "${TB}/Modules/BuiltInModule.h" "${TB}/Modules/BuiltInModule.cpp"
        "${TB}/Modules/SCTracker/SCTracker.h" "${TB}/Modules/SCTracker/SCTracker.cpp"
    VERBATIM)
add_executable(sctools-tests ModuleTests.cpp "${CMAKE_CURRENT_BINARY_DIR}/Module.inc" "${TB}/Utils/SettingsDoc.cpp" "${TB}/ToolboxIni.cpp" "${TB}/Utils/ExtendedSettings.cpp")
target_include_directories(sctools-tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${TB}")
target_include_directories(sctools-tests SYSTEM PRIVATE "${ROOT}/build/vcpkg_installed/x86-windows-mixed/include")
target_compile_definitions(sctools-tests PRIVATE BUILD_DLL GWToolboxdll_EXPORTS NOMINMAX WIN32_LEAN_AND_MEAN ZMIJ_USE_SIMD=0)
target_compile_options(sctools-tests PRIVATE /W4 /WX /EHsc /utf-8 /bigobj)
enable_testing()
add_test(NAME sctools COMMAND sctools-tests)

add_executable(party-order-tests PartyOrderTests.cpp)
target_include_directories(party-order-tests PRIVATE "${ROOT}/GWToolboxdll/Modules/SCTools" "${ROOT}/Dependencies/GWCA/include")
target_compile_options(party-order-tests PRIVATE /W4 /WX /EHsc /utf-8)
add_test(NAME party-order COMMAND party-order-tests)

set(SST "${TB}/Modules/SCTools/Scripting")
file(GLOB criteria_sources CONFIGURE_DEPENDS "${SST}/*.cpp" "${SST}/*.h" "${SST}/../SpeedrunScriptingTools.*")
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/Criteria.inc" "${CMAKE_CURRENT_BINARY_DIR}/Scheduler.inc"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/ExtractCriteria.py" "${SST}" "${CMAKE_CURRENT_BINARY_DIR}/Criteria.inc"
    DEPENDS ExtractCriteria.py ${criteria_sources}
    VERBATIM)
add_executable(criteria-tests CriteriaTests.cpp "${CMAKE_CURRENT_BINARY_DIR}/Criteria.inc" "${ROOT}/Dependencies/GWCA/native/GameContainers.cpp")
target_include_directories(criteria-tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${SST}" "${TB}" "${ROOT}/Dependencies/GWCA/include")
target_compile_definitions(criteria-tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(criteria-tests PRIVATE /W3 /EHsc /utf-8 /bigobj)
add_test(NAME criteria COMMAND criteria-tests)

set(FETCHCONTENT_SOURCE_DIR_IMGUI "${ROOT}/build/_deps/imgui-src" CACHE PATH "ImGui sources from the Toolbox build")
if(EXISTS "${FETCHCONTENT_SOURCE_DIR_IMGUI}/imgui.cpp")
    add_executable(hotkey-selector-tests HotkeySelectorTests.cpp "${TB}/Utils/HotkeySelector.cpp"
        "${FETCHCONTENT_SOURCE_DIR_IMGUI}/imgui.cpp" "${FETCHCONTENT_SOURCE_DIR_IMGUI}/imgui_draw.cpp"
        "${FETCHCONTENT_SOURCE_DIR_IMGUI}/imgui_tables.cpp" "${FETCHCONTENT_SOURCE_DIR_IMGUI}/imgui_widgets.cpp")
    target_include_directories(hotkey-selector-tests PRIVATE "${FETCHCONTENT_SOURCE_DIR_IMGUI}" "${TB}")
    target_compile_definitions(hotkey-selector-tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(hotkey-selector-tests PRIVATE /W3 /EHsc /utf-8)
    add_test(NAME hotkey-selector COMMAND hotkey-selector-tests)
else()
    message(STATUS "Set FETCHCONTENT_SOURCE_DIR_IMGUI to enable the hotkey selector UI test.")
endif()
