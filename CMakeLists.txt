cmake_minimum_required(VERSION 3.31.6)
# Profiles supply defaults before project initializes the compiler/cache.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL "Generate compile_commands.json")
include(cmake/Profiles.cmake)
project(litryn VERSION 0.1.0 LANGUAGES C)

# The browser engine is one Wasm module: link-time optimization across the engine and its
# providers made a Field Notes render about 6% faster (median of back-to-back replays) and 9% at
# best, for slower links.
option(LITRYN_WASM_LTO "Link-time optimization for Emscripten release builds" ON)
if(EMSCRIPTEN AND LITRYN_WASM_LTO AND CMAKE_BUILD_TYPE STREQUAL "Release")
    add_compile_options(-flto)
    add_link_options(-flto)
endif()

include(cmake/Options.cmake)
include(cmake/Warnings.cmake)
include(cmake/Providers.cmake)
include(cmake/EngineTargets.cmake)
if(LITRYN_BUILD_TESTS)
    enable_testing()
endif()
include(cmake/HostTools.cmake)
include(cmake/Tests.cmake)
include(cmake/Benchmarks.cmake)
if(LITRYN_BUILD_UNICODE_PROBE)
    enable_testing()
    add_subdirectory(tests/unicode)
endif()
include(cmake/NativeHosts.cmake)

# Runtime tests load the same bounded fixtures inside Emscripten's filesystem.
if(EMSCRIPTEN AND LITRYN_BUILD_LUAJIT AND LITRYN_BUILD_TESTS)
    get_property(litryn_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
    foreach(t IN LISTS litryn_targets)
        get_target_property(kind ${t} TYPE)
        if(kind STREQUAL "EXECUTABLE" AND (t MATCHES "_tests$" OR t STREQUAL "litryn"))
            target_link_options(${t} PRIVATE
                "--embed-file=${CMAKE_CURRENT_SOURCE_DIR}/tests/fonts@${CMAKE_CURRENT_SOURCE_DIR}/tests/fonts"
                "--embed-file=${CMAKE_CURRENT_SOURCE_DIR}/examples@${CMAKE_CURRENT_SOURCE_DIR}/examples")
        endif()
    endforeach()
    if(TARGET litryn_native_paint_tests)
        foreach(font SourceSerifVariable-Roman.ttf BungeeColor-Regular.ttf NotoColorEmoji.subset.ttf)
            set(fixture "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/harfbuzz/test/subset/data/fonts/${font}")
            target_link_options(litryn_native_paint_tests PRIVATE "--embed-file=${fixture}@${fixture}")
        endforeach()
    endif()
    if(TARGET litryn_editor_session_tests)
        # Image outline wraps read two PNG fixtures (G6d).
        foreach(png rgba8.png grey-alpha8.png)
            set(fixture "${CMAKE_CURRENT_SOURCE_DIR}/tests/png/${png}")
            target_link_options(litryn_editor_session_tests PRIVATE "--embed-file=${fixture}@${fixture}")
        endforeach()
    endif()
endif()

# Sanitizer builds run several times slower than the builds the tests' own TIMEOUT properties
# were measured on: scale each written limit rather than let the slowest tests time out there.
if(LITRYN_ENABLE_SANITIZERS)
    get_property(sanitized_tests DIRECTORY PROPERTY TESTS)
    foreach(t IN LISTS sanitized_tests)
        get_test_property(${t} TIMEOUT limit)
        if(limit)
            math(EXPR limit "${limit} * 8")
            set_tests_properties(${t} PROPERTIES TIMEOUT ${limit})
        endif()
    endforeach()
endif()
