cmake_minimum_required(VERSION 3.21)

# Called by Injector's POST_BUILD step for both Ninja and Visual Studio.
# Debug intentionally keeps the loose DLL and build tools for development.
if(NOT KYRILLOS_CONFIG MATCHES "^(Release|RelWithDebInfo|MinSizeRel)$")
    message(STATUS "[package] ${KYRILLOS_CONFIG}: keeping development outputs")
    return()
endif()

foreach(KYRILLOS_REQUIRED IN ITEMS
        KYRILLOS_BIN_DIR KYRILLOS_SOURCE_DIR KYRILLOS_DLL
        KYRILLOS_PACKER)
    if(NOT DEFINED ${KYRILLOS_REQUIRED} OR "${${KYRILLOS_REQUIRED}}" STREQUAL "")
        message(FATAL_ERROR "[package] Missing ${KYRILLOS_REQUIRED}")
    endif()
endforeach()

function(kyrillos_run_step KYRILLOS_STEP)
    execute_process(
            COMMAND ${ARGN}
            WORKING_DIRECTORY "${KYRILLOS_SOURCE_DIR}"
            RESULT_VARIABLE KYRILLOS_STEP_RESULT
            COMMAND_ECHO STDOUT
    )
    if(NOT "${KYRILLOS_STEP_RESULT}" STREQUAL "0")
        message(FATAL_ERROR "[package] ${KYRILLOS_STEP} failed: ${KYRILLOS_STEP_RESULT}")
    endif()
endfunction()

kyrillos_run_step("DLL packing"
        "${KYRILLOS_PACKER}"
        "${KYRILLOS_BIN_DIR}"
)

# Preserve the existing release cleanup; private symbols remain outside bin/.
file(REMOVE
        "${KYRILLOS_DLL}"
        "${KYRILLOS_PACKER}"
)

message(STATUS "[package] ${KYRILLOS_CONFIG}: completed")