if(NOT LITRYN_BUILD_LUAJIT)
    message(FATAL_ERROR "LITRYN_BUILD_EDITOR=ON requires LITRYN_BUILD_LUAJIT=ON")
endif()
# Fixed host assets, embedded offline. Each line is a separate C string to keep
# translation-unit string lengths within portable implementation guarantees.
set(asset_header "${CMAKE_CURRENT_BINARY_DIR}/evaluated_assets.h")
file(WRITE "${asset_header}" "/* Generated fixed host assets. */\n")
function(litryn_embed_asset name content)
    # Its bytes, for a publication's sections, which count what they leave out.
    string(LENGTH "${content}" length)
    # C17 trigraphs are read even in string literals. Escape every question
    # mark so JavaScript operators such as ??= survive translation intact.
    string(REPLACE "\\" "\\\\" content "${content}")
    string(REPLACE "?" "\\?" content "${content}")
    string(REPLACE "\"" "\\\"" content "${content}")
    string(REPLACE "\n" "\\n\",\n\"" content "${content}")
    file(APPEND "${asset_header}" "static const char *const ${name}[] = {\n\"${content}\"\n};\nenum { ${name}_length = ${length} };\n")
endfunction()
foreach(kind css js)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/app/evaluated_preview.${kind}")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/app/evaluated_preview.${kind}" content)
    litryn_embed_asset(litryn_preview_${kind} "${content}")
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/app/native_packet.js")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/app/native_packet.js" content)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/app/native_geometry.js")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/app/native_geometry.js" geometry_content)
string(APPEND content "\n${geometry_content}")
# The geometry adapter names the inspection reader's interface version as LITRYN_INSPECTION_ABI,
# taken from its one source.
include(cmake/InspectionAbi.cmake)
string(REPLACE "LITRYN_INSPECTION_ABI" "${litryn_inspection_abi}" content "${content}")
foreach(script IN ITEMS native_same_ends native_snapshot native_snapshot_parts native_input
                        native_keyboard native_presentation_reuse native_glyph_canvas native_caret native_touch native_viewport)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/app/${script}.js")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/app/${script}.js" script_content)
    string(APPEND content "\n${script_content}")
endforeach()
litryn_embed_asset(litryn_native_js "${content}")
if(LITRYN_BUILD_TESTS)
    add_executable(litryn_evaluated_html_tests tests/test_evaluated_html.c tests/test_allocator.c app/evaluated_html.c app/snapshot_units.c app/section_units.c)
    target_include_directories(litryn_evaluated_html_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/app" "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(litryn_evaluated_html_tests PRIVATE litryn::luajit)
    litryn_configure_target(litryn_evaluated_html_tests)
    add_test(NAME litryn.evaluated_html COMMAND litryn_evaluated_html_tests)
    set_tests_properties(litryn.evaluated_html PROPERTIES LABELS "luajit;runtime;integration" TIMEOUT 60)
endif()

if(LITRYN_BUILD_EDITOR)
    # The programs' one view of the operating system (app/platform.h): what both sides share, and
    # this system's side.
    if(WIN32)
        add_library(litryn_platform STATIC app/platform.c app/platform_windows.c app/program_files.c)
        target_link_libraries(litryn_platform PUBLIC litryn::core shell32)
    else()
        add_library(litryn_platform STATIC app/platform.c app/platform_posix.c app/program_files.c)
        target_link_libraries(litryn_platform PUBLIC litryn::core)
        target_compile_definitions(litryn_platform PRIVATE _POSIX_C_SOURCE=200809L)
        # macOS declares mkdtemp and O_NOFOLLOW, which POSIX has, among its own names alone.
        if(APPLE)
            target_compile_definitions(litryn_platform PRIVATE _DARWIN_C_SOURCE)
        endif()
    endif()
    target_include_directories(litryn_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/app"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    litryn_configure_target(litryn_platform)
    # What is wrong with a document (app/document_problems.h, app/composed_problems.h) and what a
    # problem says (app/problem_words.h) `litryn compile`, `litryn lsp` and the editor share.
    add_library(litryn_live_session STATIC app/live_session.c app/live_session_book.c
        app/live_session_breaks.c
        app/live_session_calls.c app/live_session_composed.c app/live_session_results.c
        app/live_session_snapshot.c app/live_session_format.c app/live_session_images.c app/live_session_inputs.c
        app/live_session_insert.c app/live_session_links.c app/live_session_local.c app/live_session_objects.c
        app/live_session_reveal.c app/live_session_joins.c app/live_session_keys.c app/live_session_landing.c
        app/live_session_opened.c app/live_session_paragraphs.c app/live_session_paste.c
        app/live_session_selection.c app/live_session_space.c app/live_session_tables.c
        app/live_session_text_formats.c app/live_session_text_shown.c app/live_session_text_values.c
        app/live_session_typed_formats.c app/live_session_typing.c
        app/source_trial.c
        app/preview_policy.c app/evaluated_html.c app/snapshot_units.c app/section_units.c
        app/document_problems.c app/composed_problems.c app/problem_words.c app/problems_told.c
        app/story_inputs.c
        app/language_service.c app/language_outline.c app/language_syntax.c
        app/language_place.c app/language_names.c app/language_meaning.c app/language_offers.c
        app/language_complete.c app/language_help.c app/language_find.c app/language_define.c
        app/language_fix.c)
    target_include_directories(litryn_live_session PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(litryn_live_session PUBLIC litryn::luajit litryn_platform)
    litryn_configure_target(litryn_live_session)
    add_library(litryn_editor_session STATIC app/editor_session.c
        app/editor_session_source.c app/editor_session_publishing.c
        app/editor_session_objects.c app/editor_session_styles.c app/editor_session_queries.c
        app/editor_session_library.c app/editor_session_language.c app/frame_fit.c)
    target_include_directories(litryn_editor_session PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(litryn_editor_session PUBLIC litryn_live_session)
    litryn_configure_target(litryn_editor_session)
endif()
if(LITRYN_BUILD_EDITOR AND LITRYN_BUILD_TESTS)
    add_executable(litryn_library_commands_tests tests/test_library_commands.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_library_commands_tests)
    target_include_directories(litryn_library_commands_tests PRIVATE src app)
    target_link_libraries(litryn_library_commands_tests PRIVATE litryn_editor_session)
    target_compile_definitions(litryn_library_commands_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_library_commands_tests)
    add_test(NAME litryn.library_commands COMMAND litryn_library_commands_tests)
    set_tests_properties(litryn.library_commands PROPERTIES LABELS "authored;editor;runtime;witness")
    add_executable(litryn_includes_tests tests/test_includes.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_includes_tests)
    target_include_directories(litryn_includes_tests PRIVATE src app)
    target_link_libraries(litryn_includes_tests PRIVATE litryn_editor_session)
    target_compile_definitions(litryn_includes_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_includes_tests)
    add_test(NAME litryn.includes COMMAND litryn_includes_tests)
    set_tests_properties(litryn.includes PROPERTIES LABELS "authored;editor;integration")
    add_executable(litryn_semantic_vocabulary_tests tests/test_semantic_vocabulary.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_semantic_vocabulary_tests)
    target_include_directories(litryn_semantic_vocabulary_tests PRIVATE src app)
    target_link_libraries(litryn_semantic_vocabulary_tests PRIVATE litryn_editor_session)
    target_compile_definitions(litryn_semantic_vocabulary_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_semantic_vocabulary_tests)
    add_test(NAME litryn.semantic_vocabulary COMMAND litryn_semantic_vocabulary_tests)
    set_tests_properties(litryn.semantic_vocabulary PROPERTIES LABELS "authored;editor;runtime;witness")
    # The editor session's cases, one executable a subject (tests/test_editor_session_<subject>.c,
    # the checks they share in tests/test_editor_session.h).
    set(LITRYN_EDITOR_SESSION_SUBJECTS journal generated inputs typography paragraphs scopes tables
        publication blocks structure inline formats objects frames maths general spaces keys groups)
    foreach(subject IN LISTS LITRYN_EDITOR_SESSION_SUBJECTS)
        set(target litryn_editor_session_${subject}_tests)
        add_executable(${target} tests/test_editor_session_${subject}.c tests/test_allocator.c)
        litryn_test_hyphenation_packs(${target})
        target_include_directories(${target} PRIVATE src app)
        target_link_libraries(${target} PRIVATE litryn_editor_session)
        target_compile_definitions(${target} PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
        litryn_configure_target(${target})
    endforeach()
    # Each subject's session cases in shards that run in parallel (a sanitizer tree takes them all
    # in about 25 minutes), as subject:shards; each subject's check proves its shards take every
    # case exactly once.
    foreach(entry journal:3 generated:1 inputs:1 typography:1 publication:1 blocks:1 structure:1
            inline:2 formats:3 objects:1 frames:2 maths:2 general:1 spaces:2 keys:2 groups:2)
        string(REPLACE ":" ";" entry "${entry}")
        list(GET entry 0 subject)
        list(GET entry 1 shards)
        foreach(shard RANGE 1 ${shards})
            add_test(NAME litryn.editor_session.${subject}.${shard}
                COMMAND litryn_editor_session_${subject}_tests --shard ${shard}/${shards})
            set_tests_properties(litryn.editor_session.${subject}.${shard} PROPERTIES LABELS "editor;runtime;integration")
        endforeach()
        add_test(NAME litryn.editor_session.${subject}.shards
            COMMAND litryn_editor_session_${subject}_tests --check-shards ${shards})
        set_tests_properties(litryn.editor_session.${subject}.shards PROPERTIES LABELS "editor;runtime;integration")
    endforeach()
    # Editing a single word of more than a million bytes needs about 3.5 GB.
    # Named apart from editor_session so its regex does not take it; one such test at a time.
    if(CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT EMSCRIPTEN)
        add_test(NAME litryn.long_word_editing COMMAND litryn_editor_session_structure_tests --long-word)
        set_tests_properties(litryn.long_word_editing PROPERTIES LABELS "editor;runtime;integration;capacity"
            RESOURCE_LOCK litryn_capacity_memory)
    endif()
    add_executable(litryn_session_text_edits_tests tests/test_session_text_edits.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_session_text_edits_tests)
    target_include_directories(litryn_session_text_edits_tests PRIVATE src app)
    target_link_libraries(litryn_session_text_edits_tests PRIVATE litryn_editor_session)
    target_compile_definitions(litryn_session_text_edits_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_session_text_edits_tests)
    add_test(NAME litryn.session_text_edits COMMAND litryn_session_text_edits_tests)
    set_tests_properties(litryn.session_text_edits PROPERTIES LABELS "editor;runtime;integration")
    set_tests_properties(litryn.session_text_edits PROPERTIES TIMEOUT 900)
    if(NOT EMSCRIPTEN)
        # The former size sweeps' sources (to 128 KiB), in two halves: about 1.2 GB and a minute
        # each natively.
        foreach(shard 1 2)
            add_test(NAME litryn.session_text_edits_large.${shard}
                COMMAND litryn_session_text_edits_tests --large ${shard}/2)
            set_tests_properties(litryn.session_text_edits_large.${shard} PROPERTIES
                LABELS "editor;runtime;integration" TIMEOUT 1500)
        endforeach()
    endif()
    # Every boundary between two texts of every bundled example, deleted, typed over, replaced by
    # Enter and joined by Backspace (EDITING "The general edit"): no missing edit, no internal
    # error, no new problem, what evaluated still evaluating, Undo exact; every paragraph's whole
    # text deleted, with a caret left where it stood; and Backspace at every paragraph's first
    # stop: nothing at a text's start, else a join that keeps every character and picture.
    add_executable(litryn_edit_sweep_tests tests/test_edit_sweep.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_edit_sweep_tests)
    target_include_directories(litryn_edit_sweep_tests PRIVATE src app)
    target_link_libraries(litryn_edit_sweep_tests PRIVATE litryn_editor_session)
    target_compile_definitions(litryn_edit_sweep_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_edit_sweep_tests)
    add_executable(litryn_editor_session_paste_tests tests/test_editor_session_paste.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_editor_session_paste_tests)
    target_include_directories(litryn_editor_session_paste_tests PRIVATE src app)
    target_link_libraries(litryn_editor_session_paste_tests PRIVATE litryn_editor_session)
    target_compile_definitions(litryn_editor_session_paste_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_editor_session_paste_tests)
    add_test(NAME litryn.editor_session_paste COMMAND litryn_editor_session_paste_tests)
    set_tests_properties(litryn.editor_session_paste PROPERTIES LABELS "editor;runtime;integration")
    add_executable(litryn_editor_session_inserts_tests tests/test_editor_session_inserts.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_editor_session_inserts_tests)
    target_include_directories(litryn_editor_session_inserts_tests PRIVATE src app)
    target_link_libraries(litryn_editor_session_inserts_tests PRIVATE litryn_editor_session)
    target_compile_definitions(litryn_editor_session_inserts_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_editor_session_inserts_tests)
    add_test(NAME litryn.editor_session.inserts COMMAND litryn_editor_session_inserts_tests)
    set_tests_properties(litryn.editor_session.inserts PROPERTIES LABELS "editor;runtime;integration")
    add_executable(litryn_editor_session_elements_tests tests/test_editor_session_elements.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_editor_session_elements_tests)
    target_include_directories(litryn_editor_session_elements_tests PRIVATE src app)
    target_link_libraries(litryn_editor_session_elements_tests PRIVATE litryn_editor_session)
    target_compile_definitions(litryn_editor_session_elements_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_editor_session_elements_tests)
    add_test(NAME litryn.editor_session.elements COMMAND litryn_editor_session_elements_tests)
    set_tests_properties(litryn.editor_session.elements PROPERTIES LABELS "editor;runtime;integration")
    # Every ordinary command over every ordinary selection, and each Shift key from each place.
    add_executable(litryn_selection_matrix_tests tests/test_selection_matrix.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_selection_matrix_tests)
    target_include_directories(litryn_selection_matrix_tests PRIVATE src app)
    target_link_libraries(litryn_selection_matrix_tests PRIVATE litryn_editor_session)
    target_compile_definitions(litryn_selection_matrix_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_selection_matrix_tests)
    foreach(shard RANGE 1 8)
        add_test(NAME litryn.selection_matrix.${shard} COMMAND litryn_selection_matrix_tests --shard ${shard}/8)
        add_test(NAME litryn.selection_matrix_ligatures.${shard} COMMAND litryn_selection_matrix_tests --ligatures --shard ${shard}/8)
        set_tests_properties(litryn.selection_matrix.${shard} litryn.selection_matrix_ligatures.${shard} PROPERTIES
            LABELS "editor;runtime;integration" TIMEOUT 600)
    endforeach()
    # Every option Properties writes on each kind of object in text, at every place it can stand.
    add_executable(litryn_object_option_tests tests/test_object_options.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_object_option_tests)
    target_include_directories(litryn_object_option_tests PRIVATE src app)
    target_link_libraries(litryn_object_option_tests PRIVATE litryn_editor_session)
    target_compile_definitions(litryn_object_option_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_object_option_tests)
    add_test(NAME litryn.object_options COMMAND litryn_object_option_tests)
    set_tests_properties(litryn.object_options PROPERTIES LABELS "editor;runtime;integration")
    # What the editor writes, byte for byte, key after key, and Undo to the bytes before.
    add_executable(litryn_written_source_tests tests/test_written_source.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_written_source_tests)
    target_include_directories(litryn_written_source_tests PRIVATE src app)
    target_link_libraries(litryn_written_source_tests PRIVATE litryn_editor_session)
    target_compile_definitions(litryn_written_source_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_written_source_tests)
    add_test(NAME litryn.written_source COMMAND litryn_written_source_tests)
    set_tests_properties(litryn.written_source PROPERTIES LABELS "editor;runtime;integration")
    # A drag, a resize and an arrow key in every unit, in text and on a page.
    add_executable(litryn_gesture_lengths_tests tests/test_gesture_lengths.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_gesture_lengths_tests)
    target_include_directories(litryn_gesture_lengths_tests PRIVATE src app)
    target_link_libraries(litryn_gesture_lengths_tests PRIVATE litryn_editor_session)
    target_compile_definitions(litryn_gesture_lengths_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_gesture_lengths_tests)
    add_test(NAME litryn.gesture_lengths COMMAND litryn_gesture_lengths_tests)
    set_tests_properties(litryn.gesture_lengths PROPERTIES LABELS "editor;runtime;integration")
    # The arrows and the changes of a whole text, note or argument, which are texts of their own.
    add_executable(litryn_caret_text_tests tests/test_caret_texts.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_caret_text_tests)
    target_include_directories(litryn_caret_text_tests PRIVATE src app)
    target_link_libraries(litryn_caret_text_tests PRIVATE litryn_editor_session)
    target_compile_definitions(litryn_caret_text_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_caret_text_tests)
    add_test(NAME litryn.caret_texts COMMAND litryn_caret_text_tests)
    set_tests_properties(litryn.caret_texts PROPERTIES LABELS "editor;runtime;integration" TIMEOUT 600)
    # Every setting at every paragraph with nothing typed in it, before the text and left without.
    add_executable(litryn_empty_paragraph_tests tests/test_empty_paragraph.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_empty_paragraph_tests)
    target_include_directories(litryn_empty_paragraph_tests PRIVATE src app)
    target_link_libraries(litryn_empty_paragraph_tests PRIVATE litryn_editor_session)
    target_compile_definitions(litryn_empty_paragraph_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_empty_paragraph_tests)
    foreach(shard RANGE 1 4)
        add_test(NAME litryn.empty_paragraph.${shard} COMMAND litryn_empty_paragraph_tests --shard ${shard}/4)
        set_tests_properties(litryn.empty_paragraph.${shard} PROPERTIES LABELS "editor;runtime;integration" TIMEOUT 600)
    endforeach()
    # Every edit at the bundled examples' boundaries and paragraphs, dealt out to the parts in turn.
    file(GLOB litryn_sweep_examples "${CMAKE_CURRENT_SOURCE_DIR}/examples/*.litryn")
    list(SORT litryn_sweep_examples)
    set(litryn_sweep_parts 20)
    foreach(part RANGE 1 ${litryn_sweep_parts})
        add_test(NAME litryn.edit_sweep.${part}
            COMMAND litryn_edit_sweep_tests --share ${part}/${litryn_sweep_parts} ${litryn_sweep_examples})
        set_tests_properties(litryn.edit_sweep.${part} PROPERTIES
            LABELS "editor;runtime;integration" TIMEOUT 900)
    endforeach()
    add_test(NAME litryn.session_stops COMMAND litryn_session_text_edits_tests --stops)
    set_tests_properties(litryn.session_stops PROPERTIES LABELS "editor;runtime;integration")
    add_test(NAME litryn.session_text_edit_histories
        COMMAND litryn_session_text_edits_tests --histories)
    set_tests_properties(litryn.session_text_edit_histories PROPERTIES
        LABELS "editor;runtime;integration" TIMEOUT 900)
    add_test(NAME litryn.session_text_edit_allocation
        COMMAND litryn_session_text_edits_tests --allocation)
    set_tests_properties(litryn.session_text_edit_allocation PROPERTIES
        LABELS "editor;runtime;integration" TIMEOUT 900)
    add_test(NAME litryn.session_text_edits_negative_control
        COMMAND litryn_session_text_edits_tests --negative-control)
    set_tests_properties(litryn.session_text_edits_negative_control PROPERTIES
        WILL_FAIL TRUE LABELS "editor;negative")
    add_executable(litryn_publication_locality_tests tests/test_publication_locality.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_publication_locality_tests)
    target_include_directories(litryn_publication_locality_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/app")
    target_link_libraries(litryn_publication_locality_tests PRIVATE litryn_editor_transport)
    target_compile_definitions(litryn_publication_locality_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_publication_locality_tests)
    # Its cases in shards that run in parallel (a sanitizer tree takes them all in about 95
    # minutes); the check proves the shards take every case exactly once.
    set(litryn_locality_shards 8)
    foreach(shard RANGE 1 ${litryn_locality_shards})
        add_test(NAME litryn.publication_locality.${shard}
            COMMAND litryn_publication_locality_tests --shard ${shard}/${litryn_locality_shards})
        set_tests_properties(litryn.publication_locality.${shard} PROPERTIES
            LABELS "editor;runtime;integration" TIMEOUT 900)
    endforeach()
    add_test(NAME litryn.publication_locality.shards
        COMMAND litryn_publication_locality_tests --check-shards ${litryn_locality_shards})
    set_tests_properties(litryn.publication_locality.shards PROPERTIES
        LABELS "editor;runtime;integration")
    add_test(NAME litryn.publication_text_wraps
        COMMAND litryn_publication_locality_tests --text-wraps)
    set_tests_properties(litryn.publication_text_wraps PROPERTIES
        LABELS "editor;runtime;integration;paragraph_optimizer" TIMEOUT 900)
    add_test(NAME litryn.publication_references
        COMMAND litryn_publication_locality_tests --references)
    set_tests_properties(litryn.publication_references PROPERTIES
        LABELS "editor;runtime;integration" TIMEOUT 900)
    add_test(NAME litryn.publication_kept_texts
        COMMAND litryn_publication_locality_tests --kept-texts)
    set_tests_properties(litryn.publication_kept_texts PROPERTIES
        LABELS "editor;runtime;integration" TIMEOUT 900)
    add_test(NAME litryn.publication_output_pages
        COMMAND litryn_publication_locality_tests --output-pages)
    set_tests_properties(litryn.publication_output_pages PROPERTIES
        LABELS "editor;runtime;integration" TIMEOUT 300)
    # Edits that change a text at places apart, those alone composed and placed.
    add_test(NAME litryn.publication_places_apart
        COMMAND litryn_publication_locality_tests --places-apart)
    set_tests_properties(litryn.publication_places_apart PROPERTIES
        LABELS "editor;runtime;integration" TIMEOUT 900)
    # What each composition of a compile sets out from.
    add_test(NAME litryn.publication_page_passes
        COMMAND litryn_publication_locality_tests --page-passes)
    set_tests_properties(litryn.publication_page_passes PROPERTIES
        LABELS "editor;runtime;integration" TIMEOUT 900)
    # Which texts pages that come, go or change make again, each text on its own pages.
    add_test(NAME litryn.publication_text_pages
        COMMAND litryn_publication_locality_tests --text-pages)
    set_tests_properties(litryn.publication_text_pages PROPERTIES
        LABELS "editor;runtime;integration" TIMEOUT 900)
    # Which units of the editor's packet an edit sends, what tells them apart, and how they are read.
    add_test(NAME litryn.publication_packet_units
        COMMAND litryn_publication_locality_tests --packet-units)
    set_tests_properties(litryn.publication_packet_units PROPERTIES
        LABELS "editor;runtime;integration" TIMEOUT 900)
    # The chunks an edit makes where a list, a \block, a quotation, notes or a contents is open.
    add_test(NAME litryn.publication_open_scopes
        COMMAND litryn_publication_locality_tests --open-scopes)
    set_tests_properties(litryn.publication_open_scopes PROPERTIES
        LABELS "editor;runtime;integration" TIMEOUT 900)
    # The same where the text holds calls in error, which stand in as their bytes.
    add_test(NAME litryn.publication_problems
        COMMAND litryn_publication_locality_tests --problems)
    set_tests_properties(litryn.publication_problems PROPERTIES
        LABELS "editor;runtime;integration" TIMEOUT 900)
    # Trusted calls taken with their text: what their Lua reads, their files, limits and pages.
    add_test(NAME litryn.publication_trusted_calls
        COMMAND litryn_publication_locality_tests --trusted-calls)
    set_tests_properties(litryn.publication_trusted_calls PROPERTIES
        LABELS "editor;runtime;integration" TIMEOUT 900)
    # Every allocation of an edit of a header, and of its copies made afterwards, failed in turn;
    # and every one of a paragraph's splices, each checked against a cold open: about as long as the
    # rest of the suite, so in parts, those where the edit runs a call apart.
    add_test(NAME litryn.publication_copies_allocation
        COMMAND litryn_publication_locality_tests --copies-allocation)
    set_tests_properties(litryn.publication_copies_allocation PROPERTIES
        LABELS "editor;runtime;integration" TIMEOUT 900)
    foreach(entry allocation:4 allocation_calls:2)
        string(REPLACE ":" ";" entry "${entry}")
        list(GET entry 0 sweep)
        list(GET entry 1 parts)
        string(REPLACE "_" "-" option "${sweep}")
        foreach(part RANGE 1 ${parts})
            add_test(NAME litryn.publication_splice_${sweep}.${part}
                COMMAND litryn_publication_locality_tests --splice-${option} ${part}/${parts})
            set_tests_properties(litryn.publication_splice_${sweep}.${part} PROPERTIES
                LABELS "editor;runtime;integration" TIMEOUT 900)
        endforeach()
    endforeach()
    # A burst of keys over 400 pages, then its completion, against a whole session and cold ones:
    # about 5 GB and 90 s; one such test at a time.
    if(CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT EMSCRIPTEN)
        add_test(NAME litryn.publication_burst_capacity
            COMMAND litryn_publication_locality_tests --burst-capacity)
        set_tests_properties(litryn.publication_burst_capacity PROPERTIES
            LABELS "editor;runtime;integration;capacity" RESOURCE_LOCK litryn_capacity_memory)
        # Each stage's work for a keystroke near the start, near the end, or in the middle of a list
        # or a \block, and for a changed style or an added footnote near the start, at 17, 103 and 264
        # pages, equal at every length but for the known exceptions of tests/counted_work.txt, its
        # documents in four tests of 1.1 GB.
        set(litryn_counted_work_tests)
        foreach(part RANGE 1 4)
            add_test(NAME litryn.publication_counted_work.${part}
                COMMAND litryn_publication_locality_tests --counted-work ${part}/4)
            list(APPEND litryn_counted_work_tests litryn.publication_counted_work.${part})
        endforeach()
        # The same where every page has a header, or a contents is a text of its own.
        add_test(NAME litryn.publication_counted_work_texts
            COMMAND litryn_publication_locality_tests --counted-work-texts)
        # And after a letter was typed into every second paragraph, 2,875 of them.
        add_test(NAME litryn.publication_counted_work_worn
            COMMAND litryn_publication_locality_tests --counted-work-worn)
        # What can hold itself grows evenly with its levels, 2 to 16 of them: every command of the
        # catalogue whose body can, and groups, artworks, styles, shared values and maths.
        add_test(NAME litryn.publication_counted_depth
            COMMAND litryn_publication_locality_tests --counted-depth)
        set_tests_properties(litryn.publication_counted_depth PROPERTIES
            LABELS "editor;runtime;integration" TIMEOUT 900)
        set_tests_properties(${litryn_counted_work_tests} litryn.publication_counted_work_texts
            litryn.publication_counted_work_worn PROPERTIES
            LABELS "editor;runtime;integration" TIMEOUT 900 RESOURCE_LOCK litryn_capacity_memory)
    endif()
    # Random edits of random documents, each publication compared with a new session's;
    # --cost makes the same edits at three lengths (VALIDATION.md).
    add_executable(litryn_random_edits_tests tests/test_random_edits.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_random_edits_tests)
    target_include_directories(litryn_random_edits_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/app")
    target_link_libraries(litryn_random_edits_tests PRIVATE litryn_editor_transport)
    target_compile_definitions(litryn_random_edits_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_random_edits_tests)
    # One test for each kind of document: some take minutes.
    foreach(kind seeds noted wrapped scoped problems calls ligatures texts settings edged pictured
            styled tabled lined marked coded drawn)
        add_test(NAME litryn.random_edits_${kind} COMMAND litryn_random_edits_tests --${kind})
        set_tests_properties(litryn.random_edits_${kind} PROPERTIES
            LABELS "editor;runtime;integration;fuzz" TIMEOUT 900)
    endforeach()
    # Each document cut into the files of a book, one of which is edited.
    foreach(kind seeds noted scoped calls texts settings pictured styled tabled coded)
        add_test(NAME litryn.random_edits_book_${kind}
            COMMAND litryn_random_edits_tests --book --${kind})
        set_tests_properties(litryn.random_edits_book_${kind} PROPERTIES
            LABELS "editor;runtime;integration;fuzz" TIMEOUT 900)
    endforeach()
    # With every body a sequence, however few nodes it holds (src/authored_reuse_import.h).
    add_executable(litryn_random_edits_sequences_tests tests/test_random_edits.c
        tests/test_allocator.c src/authored_reuse_import.c)
    litryn_test_hyphenation_packs(litryn_random_edits_sequences_tests)
    target_include_directories(litryn_random_edits_sequences_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/app")
    target_link_libraries(litryn_random_edits_sequences_tests PRIVATE litryn_editor_transport)
    target_compile_definitions(litryn_random_edits_sequences_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}" LITRYN_REUSE_ITEM_NODES=1)
    litryn_configure_target(litryn_random_edits_sequences_tests)
    foreach(kind seeds noted wrapped scoped settings tabled marked coded)
        add_test(NAME litryn.random_edits_sequences_${kind}
            COMMAND litryn_random_edits_sequences_tests --${kind})
        set_tests_properties(litryn.random_edits_sequences_${kind} PROPERTIES
            LABELS "editor;runtime;integration;fuzz" TIMEOUT 900)
    endforeach()
    add_executable(litryn_live_session_tests tests/test_live_session.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_live_session_tests)
    target_include_directories(litryn_live_session_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/app")
    target_link_libraries(litryn_live_session_tests PRIVATE litryn_live_session)
    target_compile_definitions(litryn_live_session_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_live_session_tests)
    add_test(NAME litryn.live_session COMMAND litryn_live_session_tests)
    set_tests_properties(litryn.live_session PROPERTIES LABELS "luajit;runtime;integration" TIMEOUT 180)
    add_executable(litryn_document_problems_tests tests/test_document_problems.c tests/test_allocator.c)
    target_include_directories(litryn_document_problems_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/app")
    target_link_libraries(litryn_document_problems_tests PRIVATE litryn_live_session)
    litryn_configure_target(litryn_document_problems_tests)
    add_test(NAME litryn.document_problems COMMAND litryn_document_problems_tests)
    set_tests_properties(litryn.document_problems PROPERTIES LABELS "luajit;runtime;integration" TIMEOUT 60)
    find_program(LITRYN_NODE_EXECUTABLE node)
    if(NOT LITRYN_NODE_EXECUTABLE)
        message(FATAL_ERROR "Editor protocol tests require Node.js")
    endif()
endif()
if(LITRYN_BUILD_EDITOR AND LITRYN_BUILD_TESTS)
    add_executable(litryn_live_limits_tests tests/test_live_limits.c tests/test_allocator.c)
    litryn_test_hyphenation_packs(litryn_live_limits_tests)
    target_include_directories(litryn_live_limits_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/app")
    target_link_libraries(litryn_live_limits_tests PRIVATE litryn_live_session)
    target_compile_definitions(litryn_live_limits_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_live_limits_tests)
    add_test(NAME litryn.live_limits COMMAND litryn_live_limits_tests)
    set_tests_properties(litryn.live_limits PROPERTIES LABELS "luajit;runtime;integration" TIMEOUT 60)

    # `litryn lsp` without its process: messages in, messages out.
    add_executable(litryn_language_server_tests tests/test_language_server.c tests/test_allocator.c
        cli/language_server.c cli/language_workspace.c cli/language_project.c
        cli/language_evaluations.c cli/language_notes.c cli/language_files.c
        cli/language_document.c cli/project_files.c)
    target_include_directories(litryn_language_server_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/app" "${CMAKE_CURRENT_SOURCE_DIR}/cli")
    target_link_libraries(litryn_language_server_tests PRIVATE litryn_live_session)
    target_compile_definitions(litryn_language_server_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_language_server_tests)
    add_test(NAME litryn.language_server COMMAND litryn_language_server_tests)
    set_tests_properties(litryn.language_server PROPERTIES LABELS "authored;integration" TIMEOUT 120)

    # What stands at a caret, and what the service answers there.
    foreach(name IN ITEMS language_place language_service)
        add_executable(litryn_${name}_tests tests/test_${name}.c cli/language_workspace.c
            cli/language_project.c cli/language_evaluations.c cli/language_notes.c
            cli/language_files.c cli/language_document.c cli/project_files.c)
        target_include_directories(litryn_${name}_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/app" "${CMAKE_CURRENT_SOURCE_DIR}/cli")
        target_link_libraries(litryn_${name}_tests PRIVATE litryn_live_session)
        target_compile_definitions(litryn_${name}_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
        litryn_configure_target(litryn_${name}_tests)
        add_test(NAME litryn.${name} COMMAND litryn_${name}_tests)
        set_tests_properties(litryn.${name} PROPERTIES LABELS "authored;integration" TIMEOUT 120)
    endforeach()

    # The same service over the editor's session.
    add_executable(litryn_editor_language_tests tests/test_editor_language.c tests/test_allocator.c
        cli/language_workspace.c cli/language_project.c cli/language_evaluations.c
        cli/language_notes.c cli/language_files.c cli/language_document.c cli/project_files.c)
    litryn_test_hyphenation_packs(litryn_editor_language_tests)
    target_include_directories(litryn_editor_language_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/app" "${CMAKE_CURRENT_SOURCE_DIR}/cli")
    target_link_libraries(litryn_editor_language_tests PRIVATE litryn_editor_session)
    target_compile_definitions(litryn_editor_language_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_editor_language_tests)
    add_test(NAME litryn.editor_language COMMAND litryn_editor_language_tests)
    set_tests_properties(litryn.editor_language PROPERTIES LABELS "authored;editor;integration" TIMEOUT 120)

    # The files a document names, as `litryn` finds and reads them.
    add_executable(litryn_project_files_tests tests/test_project_files.c cli/project_files.c tests/test_allocator.c)
    target_include_directories(litryn_project_files_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/app" "${CMAKE_CURRENT_SOURCE_DIR}/cli")
    target_link_libraries(litryn_project_files_tests PRIVATE litryn_live_session)
    target_compile_definitions(litryn_project_files_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    litryn_configure_target(litryn_project_files_tests)
    add_test(NAME litryn.project_files COMMAND litryn_project_files_tests)
    set_tests_properties(litryn.project_files PROPERTIES LABELS "authored;integration" TIMEOUT 60)
    # What an edit's plan finds and what it reads for it. Their files that include one of the
    # library's own take its place in the link.
    add_executable(litryn_live_lookups_tests tests/test_live_lookups.c tests/test_paragraph_ends.c tests/test_allocator.c)
    add_executable(litryn_planning_reads_tests tests/test_planning_reads.c tests/counted_syntax.c tests/counted_authored.c tests/counted_native_edit.c tests/counted_source.c tests/test_allocator.c)
    target_link_libraries(litryn_live_lookups_tests PRIVATE litryn_live_session)
    target_link_libraries(litryn_planning_reads_tests PRIVATE litryn_editor_transport)
    foreach(test IN ITEMS live_lookups planning_reads)
        litryn_test_hyphenation_packs(litryn_${test}_tests)
        target_include_directories(litryn_${test}_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/app")
        target_compile_definitions(litryn_${test}_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
        litryn_configure_target(litryn_${test}_tests)
        add_test(NAME litryn.${test} COMMAND litryn_${test}_tests)
        set_tests_properties(litryn.${test} PROPERTIES LABELS "editor;runtime;integration" TIMEOUT 600)
    endforeach()
endif()
