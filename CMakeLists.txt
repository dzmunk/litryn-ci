cmake_minimum_required(VERSION 3.31.6)
# Profiles supply defaults before project initializes the compiler/cache.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL "Generate compile_commands.json")
include(cmake/Profiles.cmake)
project(litryn VERSION 0.1.0 LANGUAGES C)

# Every compiler rounds each floating-point operation on its own: a multiply and an add are never
# fused, so a document typesets to the same bytes with GCC and Clang, on x86-64, aarch64 and Wasm
# (DEVELOPMENT "Build profiles"). Clang fuses within an expression by default and GCC across them in
# its GNU modes, which on a target with fused multiply-add changed raster effects' pixels.
add_compile_options("$<$<COMPILE_LANG_AND_ID:C,GNU,Clang,AppleClang>:-ffp-contract=off>"
                    "$<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-ffp-contract=off>")

# The browser engine is one Wasm module: link-time optimization across the engine and its
# providers made a Field Notes render about 6% faster (median of back-to-back replays) and 9% at
# best, for slower links.
option(LITRYN_WASM_LTO "Link-time optimization for Emscripten release builds" ON)
# Link-time optimization generates code at the link, so the link reports a frame past its budget
# (docs/VALIDATION.md "Stack"), and its warnings are errors as the compiler's are.
if(EMSCRIPTEN AND LITRYN_WASM_LTO AND CMAKE_BUILD_TYPE STREQUAL "Release")
    add_compile_options(-flto)
    add_link_options(-flto "LINKER:--fatal-warnings")
endif()

include(cmake/Options.cmake)

# A native Clang Release build of the programs alone (no tests or benchmarks) links with ThinLTO:
# the CLI's cold compile and the native worker's typing took 4 to 6 % less CPU on x86-64 and
# aarch64 (EDITOR_PERFORMANCE "Native builds"). Every test and benchmark program would link the
# whole engine with ThinLTO too, a tenfold longer build, so a build with them links as before.
# GCC's link-time optimization made the same programs slower, so GCC builds without it. Its code is
# generated at the link, whose warnings, a frame past its budget among them, are errors with LLD and
# the GNU linkers. ThinLTO
# needs Clang for the vendored HarfBuzz's C++ too (CXX=clang++) and an archiver that reads LLVM
# bitcode (llvm-ar; on macOS Apple Clang's own ar and libtool); a build without either links as
# before and says so. Configure names the outcome.
option(LITRYN_NATIVE_LTO "ThinLTO for native Clang Release builds without tests or benchmarks" ON)
if(LITRYN_NATIVE_LTO AND NOT EMSCRIPTEN AND CMAKE_BUILD_TYPE STREQUAL "Release" AND
   CMAKE_C_COMPILER_ID MATCHES "^(Apple)?Clang$" AND NOT LITRYN_BUILD_TESTS AND
   NOT LITRYN_BUILD_BENCHMARKS)
    set(litryn_lto_languages C)
    if(LITRYN_BUILD_HARFBUZZ_ADAPTER AND LITRYN_HARFBUZZ_PROVIDER STREQUAL "vendored")
        enable_language(CXX)
        list(APPEND litryn_lto_languages CXX)
    endif()
    if("CXX" IN_LIST litryn_lto_languages AND NOT CMAKE_CXX_COMPILER_ID MATCHES "^(Apple)?Clang$")
        message(STATUS "LITRYN_NATIVE_LTO: no ThinLTO, since C++ is not compiled by Clang")
    else()
        include(CheckIPOSupported)
        check_ipo_supported(RESULT litryn_lto LANGUAGES ${litryn_lto_languages})
        if(litryn_lto)
            set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
            # The link keeps each module's optimized code in the build tree, so after a change to
            # one file it optimizes again only the modules that change reaches.
            set(litryn_lto_cache "${CMAKE_BINARY_DIR}/thinlto-cache")
            if(CMAKE_C_COMPILER_LINKER_ID STREQUAL "AppleClang")
                add_link_options("LINKER:-cache_path_lto,${litryn_lto_cache}")
            elseif(CMAKE_C_COMPILER_LINKER_ID STREQUAL "LLD")
                add_link_options("LINKER:--thinlto-cache-dir=${litryn_lto_cache}"
                                 "LINKER:--fatal-warnings")
            elseif(CMAKE_C_COMPILER_LINKER_ID MATCHES "^GNU(gold)?$")
                add_link_options("LINKER:-plugin-opt,cache-dir=${litryn_lto_cache}"
                                 "LINKER:--fatal-warnings")
            endif()
            message(STATUS "LITRYN_NATIVE_LTO: ThinLTO, linked by ${CMAKE_C_COMPILER_LINKER_ID}")
        else()
            message(STATUS "LITRYN_NATIVE_LTO: no ThinLTO, since this toolchain cannot link it "
                           "(no llvm-ar?)")
        endif()
    endif()
endif()

include(cmake/Warnings.cmake)
# Every native test program of an optimized build runs in the stack of the smallest supported host,
# Windows' 1 MiB main thread (docs/VALIDATION.md "Stack"); unoptimized and sanitizer frames, which
# are not shipped, are larger and get 4 MiB. 0 runs tests in the stack the shell gives.
if(LITRYN_BUILD_TESTS AND NOT WIN32 AND NOT EMSCRIPTEN)
    if(LITRYN_ENABLE_SANITIZERS OR
       NOT CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo|MinSizeRel)$")
        set(litryn_test_stack_default 4194304)
    else()
        set(litryn_test_stack_default 1048576)
    endif()
    set(LITRYN_TEST_STACK ${litryn_test_stack_default} CACHE STRING
        "Bytes of stack each native test program runs in (0: the shell's)")
    if(NOT LITRYN_TEST_STACK MATCHES "^[0-9]+$")
        message(FATAL_ERROR "LITRYN_TEST_STACK=${LITRYN_TEST_STACK}: a number of bytes, or 0")
    endif()
    if(LITRYN_TEST_STACK GREATER 0)
        add_executable(litryn_stack_limit tests/stack_limit.c)
        target_compile_definitions(litryn_stack_limit PRIVATE _POSIX_C_SOURCE=200809L)
        litryn_configure_target(litryn_stack_limit)
        set(CMAKE_TEST_LAUNCHER "$<TARGET_FILE:litryn_stack_limit>;${LITRYN_TEST_STACK}")
    endif()
endif()
include(cmake/HyphenationPacks.cmake)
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
            # The release's default family and maths face, which the tests compose with.
            if(NOT t STREQUAL "litryn")
                foreach(release_face tinos stix-two-math)
                    set(release_dir "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/fonts/${release_face}")
                    target_link_options(${t} PRIVATE "--embed-file=${release_dir}@${release_dir}")
                endforeach()
            endif()
        endif()
    endforeach()
    # litryn compile reads the release's font catalogue and hyphenation packs where a native build
    # does.
    if(TARGET litryn)
        set(catalogue "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/fonts")
        target_link_options(litryn PRIVATE "--embed-file=${catalogue}@${catalogue}")
        if(LITRYN_BUILD_HYPHENATION_LIANG)
            set(packs "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/hyphenation/packs")
            target_link_options(litryn PRIVATE "--embed-file=${packs}@${packs}")
        endif()
        # And the release fallback's font bundle, where tools/font_catalogue.py fetch put it.
        if(EXISTS "${LITRYN_FONT_BUNDLE}")
            target_link_options(litryn PRIVATE
                "--embed-file=${LITRYN_FONT_BUNDLE}@${LITRYN_FONT_BUNDLE}")
        endif()
    endif()
    if(TARGET litryn_native_paint_tests)
        foreach(font SourceSerifVariable-Roman.ttf BungeeColor-Regular.ttf NotoColorEmoji.subset.ttf)
            set(fixture "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/harfbuzz/test/subset/data/fonts/${font}")
            target_link_options(litryn_native_paint_tests PRIVATE "--embed-file=${fixture}@${fixture}")
        endforeach()
    endif()
    if(TARGET litryn_editor_session_frames_tests)
        # Image outline wraps read two PNG fixtures.
        foreach(png rgba8.png grey-alpha8.png)
            set(fixture "${CMAKE_CURRENT_SOURCE_DIR}/tests/png/${png}")
            target_link_options(litryn_editor_session_frames_tests PRIVATE "--embed-file=${fixture}@${fixture}")
        endforeach()
    endif()
    if(TARGET litryn_editor_session_paste_tests)
        # A copied picture's file.
        set(fixture "${CMAKE_CURRENT_SOURCE_DIR}/tests/png/rgba8.png")
        target_link_options(litryn_editor_session_paste_tests PRIVATE "--embed-file=${fixture}@${fixture}")
    endif()
    if(TARGET litryn_selection_matrix_tests)
        # What the matrix lists as refused.
        set(fixture "${CMAKE_CURRENT_SOURCE_DIR}/tests/selection_matrix_refusals.txt")
        target_link_options(litryn_selection_matrix_tests PRIVATE "--embed-file=${fixture}@${fixture}")
    endif()
    if(TARGET litryn_object_option_tests)
        # What a change to an object in text brings along, and what it is refused for.
        set(fixture "${CMAKE_CURRENT_SOURCE_DIR}/tests/object_option_effects.txt")
        target_link_options(litryn_object_option_tests PRIVATE "--embed-file=${fixture}@${fixture}")
    endif()
    if(TARGET litryn_editor_session_formats_tests)
        # What each change of selected text writes.
        set(fixture "${CMAKE_CURRENT_SOURCE_DIR}/tests/selected_formats.txt")
        target_link_options(litryn_editor_session_formats_tests PRIVATE "--embed-file=${fixture}@${fixture}")
    endif()
    if(TARGET litryn_editor_session_spaces_tests)
        # What deleted words leave of the spaces beside them, and edits of lists, blocks and tables.
        foreach(texts deleted_spaces edited_texts)
            set(fixture "${CMAKE_CURRENT_SOURCE_DIR}/tests/${texts}.txt")
            target_link_options(litryn_editor_session_spaces_tests PRIVATE "--embed-file=${fixture}@${fixture}")
        endforeach()
    endif()
    # A test that opens the usual families (tests/test_session_families.h) reads EB Garamond's faces,
    # and the code family's.
    foreach(t IN LISTS litryn_targets)
        if(NOT t MATCHES "_tests$")
            continue()
        endif()
        get_target_property(sources ${t} SOURCES)
        list(FILTER sources INCLUDE REGEX "^tests/test_[a-z0-9_]+\\.c$")
        set(opened "")
        foreach(source IN LISTS sources)
            file(STRINGS "${source}" included REGEX "^#include \"test_session_families\\.h\"$")
            string(APPEND opened "${included}")
        endforeach()
        if(opened STREQUAL "")
            continue()
        endif()
        foreach(face eb-garamond/EBGaramond-Variable.ttf eb-garamond/EBGaramond-Italic-Variable.ttf
                     jetbrains-mono/JetBrainsMono-Variable.ttf
                     jetbrains-mono/JetBrainsMono-Italic-Variable.ttf)
            set(fixture "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/fonts/${face}")
            target_link_options(${t} PRIVATE "--embed-file=${fixture}@${fixture}")
        endforeach()
    endforeach()
    if(TARGET litryn_publication_locality_tests)
        # A family that sets "ffi" as one glyph and as three letters alike, one whose slanted digits
        # are of two widths, and two a text changes to while its later pages are pending.
        foreach(face source-serif-4/SourceSerif4-Variable.ttf
                     source-serif-4/SourceSerif4-Italic-Variable.ttf
                     source-sans-3/SourceSans3-Variable.ttf
                     source-sans-3/SourceSans3-Italic-Variable.ttf
                     crimson-pro/CrimsonPro-Variable.ttf
                     crimson-pro/CrimsonPro-Italic-Variable.ttf
                     ibm-plex-mono/IBMPlexMono-Regular.ttf ibm-plex-mono/IBMPlexMono-Italic.ttf
                     ibm-plex-mono/IBMPlexMono-Bold.ttf ibm-plex-mono/IBMPlexMono-BoldItalic.ttf)
            set(fixture "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/fonts/${face}")
            target_link_options(litryn_publication_locality_tests PRIVATE "--embed-file=${fixture}@${fixture}")
        endforeach()
    endif()
    if(TARGET litryn_editor_session_keys_tests)
        # A right-to-left ligature.
        set(fixture "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/harfbuzz/test/api/fonts/Estedad-VF.ttf")
        target_link_options(litryn_editor_session_keys_tests PRIVATE "--embed-file=${fixture}@${fixture}")
    endif()
    if(TARGET litryn_editor_session_typography_tests)
        # Tracking between character units reads a Devanagari and an Arabic face.
        foreach(font NotoSansDevanagari-Regular.ttf Amiri-Regular.ttf)
            set(fixture "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/harfbuzz/test/subset/data/fonts/${font}")
            target_link_options(litryn_editor_session_typography_tests PRIVATE "--embed-file=${fixture}@${fixture}")
        endforeach()
        # The family a library of its document names.
        foreach(face CrimsonPro-Variable.ttf CrimsonPro-Italic-Variable.ttf)
            set(fixture "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/fonts/crimson-pro/${face}")
            target_link_options(litryn_editor_session_typography_tests PRIVATE "--embed-file=${fixture}@${fixture}")
        endforeach()
    endif()
endif()

# Sanitizer builds run several times slower than the builds the tests' own TIMEOUT properties
# were measured on: scale each written limit rather than let the slowest tests time out there.
# A UBSan report fails its test, as validate.py's sanitizer profile has it, in every sanitizer
# tree (UBSan otherwise prints the report and lets the test pass). LITRYN_TEST_SIZE=reduced sizes
# the capacity and stress tests for a sanitizer tree: fewer repetitions and a smaller corpus
# reaching the same lines and branches, each boundary at its full magnitude (docs/VALIDATION.md
# "Sanitizer sizes"); other trees run them at full size.
if(LITRYN_ENABLE_SANITIZERS)
    # SHA-256 of each font, image and pack a compile loads takes most of a small compile when
    # unoptimized under ASan; it stays instrumented, optimized.
    set_source_files_properties(src/resource_digest.c PROPERTIES COMPILE_OPTIONS -O2)
    get_property(sanitized_tests DIRECTORY PROPERTY TESTS)
    foreach(t IN LISTS sanitized_tests)
        get_test_property(${t} TIMEOUT limit)
        if(limit)
            math(EXPR limit "${limit} * 8")
            set_tests_properties(${t} PROPERTIES TIMEOUT ${limit})
        endif()
        set_property(TEST ${t} APPEND PROPERTY ENVIRONMENT_MODIFICATION
            "UBSAN_OPTIONS=set:halt_on_error=1:print_stacktrace=1" "LITRYN_TEST_SIZE=set:reduced")
    endforeach()
endif()
