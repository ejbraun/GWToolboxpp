include_guard()

set(GWCA_FOLDER "${CMAKE_CURRENT_LIST_DIR}/../Dependencies/GWCA")

find_package(minhook CONFIG REQUIRED)

add_subdirectory("${GWCA_FOLDER}/native" "${CMAKE_BINARY_DIR}/Dependencies/GWCA")
# Plugins already link GWToolboxdll. Give them the same headers without a second copy of GWCA's state.
add_library(gwca INTERFACE)
target_include_directories(gwca INTERFACE "${GWCA_FOLDER}/include")
target_link_libraries(gwca INTERFACE minhook::minhook)
