function(embed_gwca_forwarder target)
    set(native "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    set(forwarder "${CMAKE_CURRENT_BINARY_DIR}/compatibility/gwca.dll")
    set(resource "${CMAKE_CURRENT_BINARY_DIR}/compatibility/gwca.rc")
    add_custom_command(OUTPUT "${forwarder}"
        COMMAND "${Python3_EXECUTABLE}" "${native}/GenerateForwarder.py" "${CMAKE_LINKER}" "${forwarder}"
        DEPENDS "${native}/GenerateForwarder.py" "${native}/../sdk/exports.json" "${native}/LegacyExports.txt"
        BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/compatibility/gwca.def"
        VERBATIM)
    file(CONFIGURE OUTPUT "${resource}" CONTENT
        "#include \"@native@/../../../GWToolboxdll/resource.h\"\nIDR_GWCA_DLL RCDATA \"@forwarder@\"\n" @ONLY)
    add_custom_target(gwca_forwarder DEPENDS "${forwarder}")
    add_dependencies(${target} gwca_forwarder)
    target_sources(${target} PRIVATE "${resource}")
    set_source_files_properties("${resource}" PROPERTIES OBJECT_DEPENDS "${forwarder}")
endfunction()
