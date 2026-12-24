cmake_minimum_required(VERSION 3.29)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(GWCANative LANGUAGES CXX)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Native GWCA requires Win32 x86")
endif()

find_package(minhook CONFIG REQUIRED)

# Link every export into the host, including APIs used only by plugins.
add_library(gwca_native OBJECT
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
target_link_libraries(gwca_native PUBLIC minhook::minhook dbghelp)
target_precompile_headers(gwca_native PRIVATE <GWCA/stdafx.h>)
set_target_properties(gwca_native PROPERTIES FOLDER "Dependencies")

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    enable_testing()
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
    if(GWCA_REPLAY_DIR)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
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
        if(GWCA_CLIENT_EXE)
            add_test(NAME gwca_replay COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/compare_scans.py"
                "$<TARGET_FILE:gwca_reference_scans>" "$<TARGET_FILE:gwca_native_scans>" "${GWCA_CLIENT_EXE}")
        endif()
    endif()
endif()
