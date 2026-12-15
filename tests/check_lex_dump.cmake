if(NOT DEFINED LITRYN_LEX_DUMP OR NOT DEFINED LITRYN_TEST_DIRECTORY)
    message(FATAL_ERROR "Token dump test requires an executable and test directory")
endif()

string(ASCII 1 control_byte)
set(input "${LITRYN_TEST_DIRECTORY}/lex_dump_fixture.bin")
file(WRITE "${input}" "\\figure(\r\n\"a\\\"b\"\n-- note\n${control_byte}")
execute_process(COMMAND "${LITRYN_LEX_DUMP}" "${input}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "Token dump failed: ${errors}")
endif()
foreach(expected IN ITEMS "0..1  PUNCTUATION" "IDENTIFIER" "STRING_CANDIDATE"
                          "LINE_COMMENT_CANDIDATE" "\\r\\n" "\\x01")
    string(FIND "${output}" "${expected}" location)
    if(location EQUAL -1)
        message(FATAL_ERROR "Missing '${expected}' in token dump: ${output}")
    endif()
endforeach()

file(WRITE "${input}" "\"unterminated")
execute_process(COMMAND "${LITRYN_LEX_DUMP}" "${input}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT status EQUAL 0 OR NOT output MATCHES "UNTERMINATED_STRING")
    message(FATAL_ERROR "Malformed input must dump successfully: ${output} ${errors}")
endif()

file(WRITE "${input}" "")
execute_process(COMMAND "${LITRYN_LEX_DUMP}" "${input}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT status EQUAL 0 OR NOT output STREQUAL "")
    message(FATAL_ERROR "Empty input must produce an empty dump: ${output} ${errors}")
endif()

execute_process(COMMAND "${LITRYN_LEX_DUMP}"
    RESULT_VARIABLE status OUTPUT_QUIET ERROR_VARIABLE errors)
if(status EQUAL 0 OR NOT errors MATCHES "Usage:")
    message(FATAL_ERROR "Missing filename must report usage")
endif()
