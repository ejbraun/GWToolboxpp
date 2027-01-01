cmake_minimum_required(VERSION 3.24)
project(ExtendedSettingsTests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(DEPENDENCY_INCLUDE "${ROOT}/build/vcpkg_installed/x86-windows-mixed/include" CACHE PATH "Toolbox dependency headers")
add_executable(extended-settings-tests
    Migration.cpp
    Batch.cpp
    "${ROOT}/GWToolboxdll/Utils/SettingsDoc.cpp"
    "${ROOT}/GWToolboxdll/Utils/ExtendedSettings.cpp"
    "${ROOT}/GWToolboxdll/ToolboxIni.cpp"
    "${ROOT}/GWToolboxdll/Utils/BackupManager.cpp")
target_include_directories(extended-settings-tests PRIVATE "${ROOT}/GWToolboxdll" "${ROOT}/plugins/Base")
target_include_directories(extended-settings-tests SYSTEM PRIVATE "${DEPENDENCY_INCLUDE}")
target_compile_definitions(extended-settings-tests PRIVATE BUILD_DLL NOMINMAX WIN32_LEAN_AND_MEAN ZMIJ_USE_SIMD=0)
target_compile_options(extended-settings-tests PRIVATE /UNDEBUG /utf-8 /EHsc /bigobj)
enable_testing()
add_test(NAME extended-settings COMMAND extended-settings-tests)
