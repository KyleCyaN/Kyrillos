function(generate_language_header JSON_FILE HEADER_FILE VAR_NAME)
    if (NOT EXISTS "${JSON_FILE}")
        message(FATAL_ERROR "Language JSON not found: ${JSON_FILE}")
    endif ()

    # JSON edits must regenerate the embedded language headers on the next build.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${JSON_FILE}")

    file(READ "${JSON_FILE}" JSON_CONTENT)

    string(REPLACE "\\" "\\\\" JSON_CONTENT "${JSON_CONTENT}")
    string(REPLACE "\"" "\\\"" JSON_CONTENT "${JSON_CONTENT}")
    string(REPLACE "\n" "\\n\"\n\"" JSON_CONTENT "${JSON_CONTENT}")

    file(WRITE "${HEADER_FILE}"
            "#pragma once
        #include <stddef.h>
        static constexpr char ${VAR_NAME}[] =
        \"${JSON_CONTENT}\";
        "
    )
endfunction()