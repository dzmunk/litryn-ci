# Optional, offline dependency evaluation. No target below is linked into litryn_core.
add_library(litryn_probe_allocation_trap OBJECT allocator_trap.c)
litryn_configure_target(litryn_probe_allocation_trap)
add_library(litryn_probe_utf8proc STATIC ${PROJECT_SOURCE_DIR}/dependencies/utf8proc/utf8proc.c
    $<TARGET_OBJECTS:litryn_probe_allocation_trap>)
target_include_directories(litryn_probe_utf8proc SYSTEM PUBLIC "${PROJECT_SOURCE_DIR}/dependencies/utf8proc")
target_compile_definitions(litryn_probe_utf8proc PUBLIC UTF8PROC_STATIC)
target_compile_definitions(litryn_probe_utf8proc PRIVATE
    "malloc=litryn_probe_malloc;calloc=litryn_probe_calloc;realloc=litryn_probe_realloc;free=litryn_probe_free")
set_target_properties(litryn_probe_utf8proc PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(LITRYN_ENABLE_SANITIZERS)
    target_compile_options(litryn_probe_utf8proc PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(litryn_probe_utf8proc PUBLIC -fsanitize=address,undefined)
endif()
add_executable(litryn_grapheme_probe conformance.c)
target_include_directories(litryn_grapheme_probe PRIVATE "${PROJECT_SOURCE_DIR}/tests" "${PROJECT_SOURCE_DIR}/include" "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(litryn_grapheme_probe PRIVATE litryn_probe_utf8proc litryn::core)
litryn_configure_target(litryn_grapheme_probe)
if(EMSCRIPTEN)
    target_link_options(litryn_grapheme_probe PRIVATE
        "--embed-file=${CMAKE_CURRENT_SOURCE_DIR}/data/GraphemeBreakTest.txt@/GraphemeBreakTest.txt"
        "-sENVIRONMENT=node" "-sEXIT_RUNTIME=1")
else()
    add_test(NAME litryn.unicode_conformance COMMAND litryn_grapheme_probe
        "${CMAKE_CURRENT_SOURCE_DIR}/data/GraphemeBreakTest.txt")
endif()

add_executable(litryn_unicode_editing_probe ../test_editing.c ../test_syntax_check.c)
target_include_directories(litryn_unicode_editing_probe PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_compile_definitions(litryn_unicode_editing_probe PRIVATE LITRYN_UNICODE_PROBE)
target_link_libraries(litryn_unicode_editing_probe PRIVATE litryn::core litryn_probe_utf8proc)
litryn_configure_target(litryn_unicode_editing_probe)
if(EMSCRIPTEN)
    target_link_options(litryn_unicode_editing_probe PRIVATE "-sENVIRONMENT=node" "-sEXIT_RUNTIME=1"
        "-sSTACK_SIZE=4194304" "-sALLOW_MEMORY_GROWTH=1")
else()
    add_test(NAME litryn.unicode_mapping COMMAND litryn_unicode_editing_probe --unicode-witness)
endif()

if(EMSCRIPTEN AND LITRYN_BUILD_EDITING)
    add_executable(litryn_unicode_action_tests ../test_editor_action.c ../test_allocator.c ../test_syntax_check.c)
    target_include_directories(litryn_unicode_action_tests PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(litryn_unicode_action_tests PRIVATE litryn::editing)
    litryn_configure_target(litryn_unicode_action_tests)
    target_link_options(litryn_unicode_action_tests PRIVATE "-sENVIRONMENT=node" "-sEXIT_RUNTIME=1"
        "-sSTACK_SIZE=4194304" "-sALLOW_MEMORY_GROWTH=1")
endif()

# The generator reuses Makefiles link.txt and the GNU-compatible native linker
# wrap/map interfaces. Keep heavy corpus comparisons and mutation matrices opt-in.
if(LITRYN_BUILD_EDITING AND LITRYN_BUILD_TESTS AND UNIX AND NOT APPLE AND
   CMAKE_GENERATOR STREQUAL "Unix Makefiles" AND NOT EMSCRIPTEN)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME litryn.unicode_reference_smoke
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/work_sharing.py
            ${PROJECT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR}/reference-smoke
            --backend-trap --smoke)
    set_tests_properties(litryn.unicode_reference_smoke PROPERTIES
        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} LABELS "unicode;editor")
endif()
