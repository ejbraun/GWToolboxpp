cmake_minimum_required(VERSION 3.29)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(GWCANative LANGUAGES CXX)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Native GWCA requires Win32 x86")
endif()

find_package(minhook CONFIG REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(gwca_sdk "${CMAKE_CURRENT_SOURCE_DIR}/../sdk")
file(GLOB gwca_manager_headers CONFIGURE_DEPENDS "${gwca_sdk}/include/GWCA/Managers/*.h")
set(gwca_bindings "${CMAKE_CURRENT_BINARY_DIR}/Bindings.cpp")
add_custom_command(OUTPUT "${gwca_bindings}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/GenerateBindings.py" "${gwca_bindings}"
    DEPENDS GenerateBindings.py "${gwca_sdk}/exports.json" ${gwca_manager_headers}
    VERBATIM)

# Link every export into the host, including APIs used only by plugins.
add_library(gwca_native OBJECT
    "${gwca_bindings}"
    AgentMgr.cpp
    CameraMgr.cpp
    ChatMgr.cpp
    Context.cpp
    Debug.cpp
    EffectMgr.cpp
    EventMgr.cpp
    FileScanner.cpp
    FriendListMgr.cpp
    GameContainers.cpp
    GameThread.cpp
    GuildMgr.cpp
    GWCA.cpp
    Hash.cpp
    Hook.cpp
    ItemMgr.cpp
    MapMgr.cpp
    MemoryMgr.cpp
    MemoryPatcher.cpp
    MerchantMgr.cpp
    Modules.cpp
    PartyMgr.cpp
    PlayerMgr.cpp
    QuestMgr.cpp
    RenderMgr.cpp
    Scanner.cpp
    SkillbarMgr.cpp
    SkillEntities.cpp
    StoC.cpp
    TradeMgr.cpp
    UI.cpp)
target_compile_features(gwca_native PUBLIC cxx_std_20)
target_compile_definitions(gwca_native PUBLIC GWCA_NATIVE PRIVATE GWCA_BUILD_EXPORTS NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(gwca_native PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../include")
target_include_directories(gwca_native PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${gwca_sdk}/include")
target_link_libraries(gwca_native PUBLIC minhook::minhook dbghelp)
target_precompile_headers(gwca_native PRIVATE <GWCA/stdafx.h>)
set_target_properties(gwca_native PROPERTIES FOLDER "Dependencies")

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    enable_testing()
    enable_language(RC)
    include(Forwarder.cmake)
    set(toolbox "${CMAKE_CURRENT_SOURCE_DIR}/../../../GWToolboxdll")
    add_library(gwca_test_host SHARED)
    target_link_libraries(gwca_test_host PRIVATE gwca_native)
    set_target_properties(gwca_test_host PROPERTIES OUTPUT_NAME GWToolboxdll)
    embed_gwca_forwarder(gwca_test_host)
    add_library(gwca_test_plugin SHARED tests/PluginFixture.cpp)
    target_compile_features(gwca_test_plugin PRIVATE cxx_std_20)
    target_include_directories(gwca_test_plugin PRIVATE "${toolbox}" "${gwca_sdk}/include")
    add_library(gwca_legacy_plugin SHARED tests/LegacyPluginFixture.cpp)
    target_include_directories(gwca_legacy_plugin PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../include")
    target_compile_definitions(gwca_legacy_plugin PRIVATE GWCA_IMPORT)
    target_link_libraries(gwca_legacy_plugin PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../lib/gwca.lib")
    add_executable(gwca_plugin_tests tests/PluginRuntime.cpp "${toolbox}/Utils/GWCAForwarder.cpp")
    target_compile_features(gwca_plugin_tests PRIVATE cxx_std_20)
    target_include_directories(gwca_plugin_tests PRIVATE "${toolbox}" "${gwca_sdk}/include")
    target_compile_definitions(gwca_plugin_tests PRIVATE GWCA_NATIVE NOMINMAX WIN32_LEAN_AND_MEAN)
    add_dependencies(gwca_plugin_tests gwca_test_host gwca_test_plugin gwca_legacy_plugin)
    add_test(NAME gwca_plugins COMMAND gwca_plugin_tests "$<TARGET_FILE:gwca_test_host>" "$<TARGET_FILE:gwca_test_plugin>"
        "$<TARGET_FILE:gwca_legacy_plugin>")

    set(GWCA_EXAMPLE_PLUGIN "" CACHE FILEPATH "Optional ExamplePlugin built from the official 8.36 sources")
    if(GWCA_EXAMPLE_PLUGIN)
        add_test(NAME gwca_official_plugin COMMAND gwca_plugin_tests "$<TARGET_FILE:gwca_test_host>"
            "$<TARGET_FILE:gwca_test_plugin>" "$<TARGET_FILE:gwca_legacy_plugin>" "${GWCA_EXAMPLE_PLUGIN}")
    endif()

    add_executable(gwca_tests tests/OfflineTests.cpp)
    target_include_directories(gwca_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(gwca_tests PRIVATE gwca_native)
    add_test(NAME gwca_offline COMMAND gwca_tests)

    set(GWCA_CLIENT_EXE "" CACHE FILEPATH "Guild Wars client for offline manager resolution tests")
    add_executable(gwca_client_check tests/ClientCheck.cpp)
    target_include_directories(gwca_client_check PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(gwca_client_check PRIVATE gwca_native)
    if(GWCA_CLIENT_EXE)
        add_test(NAME gwca_client COMMAND gwca_client_check "${GWCA_CLIENT_EXE}")
    endif()

    set(GWCA_REPLAY_DIR "" CACHE PATH "Optional directory containing 4.8.5.0 calls.inc and toolbox_calls.inc")
    set(GWCA_SDK_DLL "" CACHE FILEPATH "Optional official SDK binary for differential scanner tests")
    if(GWCA_REPLAY_DIR)
        set(reference "${CMAKE_CURRENT_SOURCE_DIR}/../bin/gwca.dll")
        file(SHA256 "${reference}" reference_hash)
        if(NOT reference_hash STREQUAL "b33375229bcb06e415b71246ba317966c0ec6c76f71f284bc49f1783685e1975")
            message(FATAL_ERROR "The replay literals require the pinned GWCA 4.8.5.0 image")
        endif()
        configure_file("${GWCA_REPLAY_DIR}/calls.inc" calls.inc COPYONLY)
        # The historical extractor collapsed two spaces inside CrashHandler's format string.
        file(READ "${GWCA_REPLAY_DIR}/toolbox_calls.inc" toolbox_calls)
        string(REPLACE "%p %08x %08x %08x %08x " "%p  %08x %08x %08x %08x " toolbox_calls "${toolbox_calls}")
        file(CONFIGURE OUTPUT toolbox_calls.inc CONTENT "${toolbox_calls}" @ONLY)
        foreach(target IN ITEMS gwca_reference_scans gwca_native_scans)
            add_executable(${target} tests/ScanReplay.cpp)
            target_compile_features(${target} PRIVATE cxx_std_20)
            target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/../include")
        endforeach()
        target_compile_definitions(gwca_reference_scans PRIVATE GWCA_IMPORT)
        target_link_libraries(gwca_reference_scans PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../lib/gwca.lib")
        target_link_libraries(gwca_native_scans PRIVATE gwca_native)
        add_custom_command(TARGET gwca_reference_scans POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${reference}" "$<TARGET_FILE_DIR:gwca_reference_scans>/gwca.dll" VERBATIM)
        if(GWCA_SDK_DLL AND GWCA_CLIENT_EXE)
            file(READ "${gwca_sdk}/gwca.json" release)
            string(JSON expected_hash GET "${release}" assets gwca.dll sha256)
            file(SHA256 "${GWCA_SDK_DLL}" sdk_hash)
            if(NOT sdk_hash STREQUAL expected_hash)
                message(FATAL_ERROR "The reference DLL must match sdk/gwca.json")
            endif()
            add_executable(gwca_sdk_scans tests/ScanReplay.cpp)
            target_compile_features(gwca_sdk_scans PRIVATE cxx_std_20)
            target_compile_definitions(gwca_sdk_scans PRIVATE GWCA_SDK_REPLAY=L\"${GWCA_SDK_DLL}\")
            target_include_directories(gwca_sdk_scans PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${gwca_sdk}/include")
            configure_file("${reference}" replay_literals.dll COPYONLY)
            add_test(NAME gwca_sdk_replay COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/compare_scans.py"
                "$<TARGET_FILE:gwca_sdk_scans>" "$<TARGET_FILE:gwca_native_scans>" "${GWCA_CLIENT_EXE}")
        endif()
        if(GWCA_CLIENT_EXE)
            add_test(NAME gwca_replay COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/compare_scans.py"
                "$<TARGET_FILE:gwca_reference_scans>" "$<TARGET_FILE:gwca_native_scans>" "${GWCA_CLIENT_EXE}")
        endif()
    endif()
endif()
