if(LITRYN_BUILD_CLI)
    add_executable(litryn cli/main.c)
    if(EMSCRIPTEN)
        # Composition uses what a native stack gives it, as the worker and test targets state.
        target_link_options(litryn PRIVATE "-sALLOW_MEMORY_GROWTH=1" "-sSTACK_SIZE=2097152")
    endif()
    target_link_libraries(litryn PRIVATE litryn::core)
    litryn_configure_target(litryn)
endif()

if(LITRYN_BUILD_LEX_DUMP)
    add_executable(litryn_lex_dump cli/lex_dump.c)
    target_link_libraries(litryn_lex_dump PRIVATE litryn::core)
    litryn_configure_target(litryn_lex_dump)
    if(LITRYN_BUILD_TESTS)
        add_test(NAME litryn.lex_dump COMMAND ${CMAKE_COMMAND}
            "-DLITRYN_LEX_DUMP=$<TARGET_FILE:litryn_lex_dump>"
            "-DLITRYN_TEST_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_lex_dump.cmake")
    endif()
endif()

if(LITRYN_BUILD_PARSE_DUMP)
    add_executable(litryn_parse_dump cli/parse_dump.c)
    target_link_libraries(litryn_parse_dump PRIVATE litryn::core)
    litryn_configure_target(litryn_parse_dump)
    if(LITRYN_BUILD_TESTS)
        add_test(NAME litryn.parse_dump COMMAND ${CMAKE_COMMAND}
            "-DLITRYN_PARSE_DUMP=$<TARGET_FILE:litryn_parse_dump>"
            "-DLITRYN_TEST_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_parse_dump.cmake")
    endif()
endif()
