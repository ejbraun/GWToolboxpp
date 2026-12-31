execute_process(COMMAND git -c safe.directory=${PROJECT_SOURCE_DIR} rev-parse --short=12 HEAD
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}" OUTPUT_VARIABLE GWTOOLBOX_FORK_BUILD_ID
    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT GWTOOLBOX_FORK_BUILD_ID)
    set(GWTOOLBOX_FORK_BUILD_ID "local")
endif()
# Keep the launcher revision aligned with the last component of the displayed version.
set(GWTOOLBOX_FORK_VERSION 10)
set(GWTOOLBOX_PLUGIN_ABI 1)
set(GWTOOLBOX_FORK_DISPLAY_VERSION "${GWTOOLBOXDLL_VERSION}.${GWTOOLBOX_FORK_VERSION}")
string(REPLACE "." "," GWTOOLBOX_MODULE_VERSION "${GWTOOLBOX_FORK_DISPLAY_VERSION}.0") # used for Dll module info. See GWToolboxdll/GWToolbox.rc
configure_file("${PROJECT_SOURCE_DIR}/cmake/ForkVersion.h.in"
    "${CMAKE_BINARY_DIR}/generated/ForkVersion.h" @ONLY)
include_directories("${CMAKE_BINARY_DIR}/generated")
