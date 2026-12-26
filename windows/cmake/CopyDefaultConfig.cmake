if(NOT DEFINED SOURCE_CONFIG_DIR OR NOT DEFINED DESTINATION_CONFIG_DIR)
    message(FATAL_ERROR "SOURCE_CONFIG_DIR and DESTINATION_CONFIG_DIR must be provided")
endif()

file(MAKE_DIRECTORY "${DESTINATION_CONFIG_DIR}")

foreach(config_file IN ITEMS apps.txt theme.txt behavior.txt icon-theme.txt README.txt)
    set(source_file "${SOURCE_CONFIG_DIR}/${config_file}")
    set(destination_file "${DESTINATION_CONFIG_DIR}/${config_file}")

    # Never overwrite existing user settings during an incremental rebuild.
    if(EXISTS "${source_file}" AND NOT EXISTS "${destination_file}")
        file(COPY_FILE "${source_file}" "${destination_file}")
    endif()
endforeach()
