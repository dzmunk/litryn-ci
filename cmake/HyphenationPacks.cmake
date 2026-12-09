# The release's hyphenation packs as C arrays for tests (cmake/EmbedHyphenationPacks.cmake), made at
# build time: en-us, da and the Thai word list for tests that compose, every pack and word list for
# the pattern oracle and the dictionary tests.
set(litryn_packs_dir "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/hyphenation/packs")
file(GLOB litryn_all_packs CONFIGURE_DEPENDS "${litryn_packs_dir}/*.hyph")
set(litryn_all_pack_tags "")
foreach(litryn_pack_file IN LISTS litryn_all_packs)
    get_filename_component(litryn_pack_tag "${litryn_pack_file}" NAME_WE)
    list(APPEND litryn_all_pack_tags "${litryn_pack_tag}")
endforeach()
list(SORT litryn_all_pack_tags)
foreach(litryn_pack_set IN ITEMS some all words)
    if(litryn_pack_set STREQUAL "words")
        set(litryn_pack_tags "")
        set(litryn_word_stems khmr laoo mymr thai)
        set(litryn_pack_inc "${CMAKE_CURRENT_BINARY_DIR}/generated/words/test_hyphenation_packs.inc")
    elseif(litryn_pack_set STREQUAL "all")
        set(litryn_pack_tags ${litryn_all_pack_tags})
        set(litryn_word_stems khmr laoo mymr thai)
        set(litryn_pack_inc "${CMAKE_CURRENT_BINARY_DIR}/generated/all-packs/test_hyphenation_packs.inc")
    else()
        set(litryn_pack_tags da en-us)
        set(litryn_word_stems thai)
        set(litryn_pack_inc "${CMAKE_CURRENT_BINARY_DIR}/generated/test_hyphenation_packs.inc")
    endif()
    list(TRANSFORM litryn_pack_tags PREPEND "${litryn_packs_dir}/" OUTPUT_VARIABLE litryn_pack_files)
    list(TRANSFORM litryn_pack_files APPEND ".hyph")
    list(TRANSFORM litryn_word_stems PREPEND "${litryn_packs_dir}/" OUTPUT_VARIABLE litryn_word_files)
    list(TRANSFORM litryn_word_files APPEND ".words")
    string(REPLACE ";" "," litryn_pack_arg "${litryn_pack_tags}")
    string(REPLACE ";" "," litryn_word_arg "${litryn_word_stems}")
    add_custom_command(OUTPUT "${litryn_pack_inc}"
        COMMAND "${CMAKE_COMMAND}" "-DDIR=${litryn_packs_dir}" "-DOUTPUT=${litryn_pack_inc}"
            "-DPACKS=${litryn_pack_arg}" "-DWORDS=${litryn_word_arg}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedHyphenationPacks.cmake"
        DEPENDS ${litryn_pack_files} ${litryn_word_files}
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedHyphenationPacks.cmake"
        VERBATIM)
    set(litryn_test_packs_${litryn_pack_set} "${litryn_pack_inc}")
endforeach()

# A test composing with the release's en-us and da packs, or with ALL of them, where the pattern
# provider is built (NULL, no pack for any language, without it: tests/hyphenation_packs.h).
function(litryn_test_hyphenation_packs target)
    if(NOT LITRYN_BUILD_HYPHENATION_LIANG)
        return()
    endif()
    set(set some)
    set(dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
    if(ARGV1 STREQUAL "ALL")
        set(set all)
        set(dir "${CMAKE_CURRENT_BINARY_DIR}/generated/all-packs")
    endif()
    target_sources(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests/hyphenation_packs.c"
        "${litryn_test_packs_${set}}")
    target_compile_definitions(${target} PRIVATE LITRYN_TEST_PACKS=1)
    target_include_directories(${target} PRIVATE "${dir}" "${CMAKE_CURRENT_SOURCE_DIR}/tests")
endfunction()
