include_guard()

set(GWCA_FOLDER "${CMAKE_CURRENT_LIST_DIR}/../Dependencies/GWCA")

find_package(minhook CONFIG REQUIRED)

option(GWTOOLBOX_NATIVE_GWCA "Compile the reconstructed x86 GWCA into GWToolboxdll" OFF)
if(GWTOOLBOX_NATIVE_GWCA)
    add_subdirectory("${GWCA_FOLDER}/native" "${CMAKE_BINARY_DIR}/Dependencies/GWCA")
    # Plugins already link GWToolboxdll. Give them the same headers without a second copy of GWCA's state.
    add_library(gwca INTERFACE)
    target_include_directories(gwca INTERFACE "${GWCA_FOLDER}/include")
    target_compile_definitions(gwca INTERFACE GWCA_NATIVE)
    target_link_libraries(gwca INTERFACE minhook::minhook)
    return()
endif()

add_library(gwca SHARED IMPORTED GLOBAL)
set_target_properties(gwca PROPERTIES
    IMPORTED_IMPLIB "${GWCA_FOLDER}/lib/gwca.lib"
    IMPORTED_LOCATION "${GWCA_FOLDER}/bin/gwca.dll"
    INTERFACE_INCLUDE_DIRECTORIES "${GWCA_FOLDER}/include")
target_link_libraries(gwca INTERFACE minhook::minhook)
