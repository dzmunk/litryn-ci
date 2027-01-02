if(LITRYN_BUILD_EDITOR)
    include(cmake/EditorHost.cmake)
endif()

# The release fallback's faces (LANGUAGE "Selection"), the separately pinned font bundle that
# tools/font_catalogue.py fetch puts in a local directory; the build reads it offline from there.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/fonts/fallback.json")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/fonts/fallback.json" litryn_fallback_json)
string(JSON litryn_fallback_bundle GET "${litryn_fallback_json}" bundle)
# LITRYN_FONT_BUNDLE in the environment names it as for apps/editor/build.mjs and the fetch.
if(DEFINED ENV{LITRYN_FONT_BUNDLE})
    set(litryn_font_bundle "$ENV{LITRYN_FONT_BUNDLE}")
else()
    set(litryn_font_bundle "$ENV{HOME}/.cache/litryn/font-bundle-${litryn_fallback_bundle}")
endif()
set(LITRYN_FONT_BUNDLE "${litryn_font_bundle}"
    CACHE PATH "The font bundle's directory (tools/font_catalogue.py fetch)")

include(cmake/TextDisplay.cmake)

if(LITRYN_BUILD_EDITOR)
    if(NOT LITRYN_BUILD_NATIVE_PUBLICATION)
        message(FATAL_ERROR "EDITOR requires NATIVE_PUBLICATION")
    endif()
    if(NOT TARGET litryn_editing)
        message(FATAL_ERROR "EDITOR requires LITRYN_BUILD_EDITING")
    endif()
    target_link_libraries(litryn_live_session PRIVATE litryn::editing)
    # Private application wire service; the executable owns stdio/process policy.
    add_library(litryn_editor_transport STATIC app/editor_request.c app/editor_response.c)
    target_include_directories(litryn_editor_transport PRIVATE src)
    target_link_libraries(litryn_editor_transport PUBLIC litryn_editor_session)
    litryn_configure_target(litryn_editor_transport)
    add_executable(litryn_editor_worker app/editor_worker.c)
    target_include_directories(litryn_editor_worker PRIVATE src)
    target_link_libraries(litryn_editor_worker PRIVATE litryn_editor_transport)
    target_compile_definitions(litryn_editor_worker PRIVATE _POSIX_C_SOURCE=200809L)
    litryn_configure_target(litryn_editor_worker)
    if(EMSCRIPTEN)
        if(NOT LITRYN_LUA_PROVIDER STREQUAL "lua51")
            message(FATAL_ERROR "The browser engine requires the portable lua51 provider")
        endif()
        set_target_properties(litryn_editor_worker PROPERTIES SUFFIX ".mjs")
        target_link_options(litryn_editor_worker PRIVATE
            "-sMODULARIZE=1" "-sEXPORT_ES6=1"
            "-sENVIRONMENT=worker" "-sDYNAMIC_EXECUTION=0"
            "-sALLOW_MEMORY_GROWTH=1" "-sMAXIMUM_MEMORY=4GB"
            "-sSTACK_SIZE=2097152" "-sABORTING_MALLOC=0"
            # The faces and hyphenation packs are served files the engine's host writes into the
            # module's file system (apps/editor/browser/engine.mjs): the base family before main,
            # the maths face and each pack when a document first needs it.
            "-sFORCE_FILESYSTEM=1" "-sEXPORTED_RUNTIME_METHODS=FS")
    endif()

    if(NOT LITRYN_BUILD_CLI)
        message(FATAL_ERROR "EDITOR requires LITRYN_BUILD_CLI for litryn compile")
    endif()
    # The standalone publisher and document tools share the native route. Neither opens
    # an editor session.
    target_sources(litryn PRIVATE cli/compile_command.c cli/compatibility.c cli/project_files.c cli/project_reader.c cli/host_publication.c
        cli/source_excerpt.c cli/watch.c cli/new_command.c cli/lookup.c cli/mcp.c cli/document_tools.c
        cli/review_pages.c cli/document_review.c
        cli/language_server.c cli/language_workspace.c cli/language_project.c
        cli/language_evaluations.c cli/language_notes.c cli/language_files.c cli/language_document.c)
    target_include_directories(litryn PRIVATE src app "${CMAKE_CURRENT_BINARY_DIR}")
    # Keep one copy of the card. Its bytes travel with the executable, including in an offline
    # installation with no source tree. Byte literals avoid C's string literal length limit.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/docs/AI_CARD.md")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/docs/AI_CARD.md" card_hex HEX)
    string(REGEX REPLACE "(..)" "0x\\1," card_bytes "${card_hex}")
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ai_card.inc" CONTENT "@card_bytes@\n" @ONLY)
    target_compile_definitions(litryn PRIVATE LITRYN_COMPILE_COMMAND _POSIX_C_SOURCE=200809L)
    # A problem's source line is shown with its marks under it at each character's display width.
    target_link_libraries(litryn PRIVATE litryn_live_session litryn_utf8proc)

    # Conservative layout compatibility: exact first-party engine/host sources,
    # provider pins and generated Unicode/hyphenation data. Runtime/backend and
    # compiler identities remain separate; they are qualified by conformance.
    file(GLOB_RECURSE litryn_layout_inputs CONFIGURE_DEPENDS
        RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
        "src/*.c" "src/*.h" "src/*.inc" "include/*.h" "app/*.c" "app/*.h" "cli/*.c" "cli/*.h"
        "dependencies/*manifest*.json" "dependencies/*MANIFEST*.json"
        "dependencies/*.inc" "dependencies/*.c" "dependencies/*.h" "dependencies/*.hyph"
        "dependencies/*.cc" "dependencies/*.hh")
    list(SORT litryn_layout_inputs)
    set(litryn_layout_material "litryn-layout-inputs-v1\n")
    foreach(litryn_input IN LISTS litryn_layout_inputs)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${litryn_input}")
        file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/${litryn_input}" litryn_input_hash)
        string(APPEND litryn_layout_material "${litryn_input}:${litryn_input_hash}\n")
    endforeach()
    string(SHA256 LITRYN_LAYOUT_INPUT_SHA256 "${litryn_layout_material}")
    # Only the reporting file sees it, so a source edit rebuilds nothing else.
    set_source_files_properties(cli/compile_command.c PROPERTIES COMPILE_DEFINITIONS
        "LITRYN_BUILD_INPUTS=\"${LITRYN_LAYOUT_INPUT_SHA256}\"")
    # The fonts, packs and starters the programs read when no option names others
    # (app/program_files.h): in `litryn-data` beside them, made here from this checkout and the font
    # bundle, else where those are.
    set_source_files_properties(app/program_files.c PROPERTIES COMPILE_DEFINITIONS
        "LITRYN_CHECKOUT=\"${CMAKE_CURRENT_SOURCE_DIR}\";LITRYN_FONT_BUNDLE=\"${LITRYN_FONT_BUNDLE}\"")
    if(NOT EMSCRIPTEN)
        file(GLOB_RECURSE litryn_data_inputs CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/fonts/*"
            "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/hyphenation/*"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/starters/*" "${LITRYN_FONT_BUNDLE}/*")
        set(litryn_data_made "${CMAKE_CURRENT_BINARY_DIR}/litryn-data.stamp")
        add_custom_command(OUTPUT "${litryn_data_made}"
            COMMAND "${CMAKE_COMMAND}" "-DDATA=${CMAKE_CURRENT_BINARY_DIR}/litryn-data"
                "-DCHECKOUT=${CMAKE_CURRENT_SOURCE_DIR}" "-DFONT_BUNDLE=${LITRYN_FONT_BUNDLE}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ProgramData.cmake"
            COMMAND "${CMAKE_COMMAND}" -E touch "${litryn_data_made}"
            DEPENDS ${litryn_data_inputs} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ProgramData.cmake"
            COMMENT "Putting the programs' fonts, packs and starters beside them"
            VERBATIM)
        add_custom_target(litryn_program_data DEPENDS "${litryn_data_made}")
        add_dependencies(litryn litryn_program_data)
        add_dependencies(litryn_editor_worker litryn_program_data)
    endif()
    configure_file(cmake/editor-build.json.in editor-build.json.in @ONLY)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/editor-build-$<CONFIG>.json"
        INPUT "${CMAKE_CURRENT_BINARY_DIR}/editor-build.json.in")
    set_property(TARGET litryn_editor_worker APPEND PROPERTY LINK_DEPENDS
        "${CMAKE_CURRENT_BINARY_DIR}/editor-build-$<CONFIG>.json")
    add_custom_command(TARGET litryn_editor_worker POST_BUILD
        COMMAND "${CMAKE_COMMAND}" "-DWORKER=$<TARGET_FILE:litryn_editor_worker>"
            "-DCONFIG=${CMAKE_CURRENT_BINARY_DIR}/editor-build-$<CONFIG>.json"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/WorkerIdentity.cmake"
        VERBATIM)
    if(LITRYN_BUILD_TESTS)
        add_executable(litryn_editor_response_tests tests/test_editor_response.c tests/test_allocator.c)
        litryn_test_hyphenation_packs(litryn_editor_response_tests)
        target_include_directories(litryn_editor_response_tests PRIVATE src app)
        target_link_libraries(litryn_editor_response_tests PRIVATE litryn_editor_transport)
        target_compile_definitions(litryn_editor_response_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
        litryn_configure_target(litryn_editor_response_tests)
        add_test(NAME litryn.editor_response COMMAND litryn_editor_response_tests)
        set_tests_properties(litryn.editor_response PROPERTIES LABELS "editor;runtime;integration")
        if(NOT EMSCRIPTEN)
        add_test(NAME litryn.flow_capacity COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/flow_capacity.mjs"
            "$<TARGET_FILE:litryn_native_paint_tests>")
        set_tests_properties(litryn.flow_capacity PROPERTIES LABELS "editor;runtime;integration;paragraph_optimizer"
            TIMEOUT 300 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME litryn.editor_flow_plan_reuse COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_flow_plan_reuse.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_flow_plan_reuse PROPERTIES LABELS "editor;runtime;integration;paragraph_optimizer"
            TIMEOUT 300 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        # Plan reuse against reuse off across every dependency the plans read (frame size,
        # profile, language, size, format, split, merge, forwarded and generated text), on the
        # fixture that has every variant.
        add_test(NAME litryn.editor_plan_reuse COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_plan_reuse.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_plan_reuse PROPERTIES
            LABELS "editor;runtime;integration;paragraph_optimizer"
            ENVIRONMENT "LITRYN_PROSE_CASE=varied-prose-100-tracking"
            TIMEOUT 600 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME litryn.flow_sizing_capture COMMAND litryn_native_paint_tests --sizing-capture)
        set_tests_properties(litryn.flow_sizing_capture PROPERTIES LABELS "editor;runtime;integration;paragraph_optimizer"
            TIMEOUT 120)
        add_test(NAME litryn.editor_protocol COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_protocol.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_protocol PROPERTIES LABELS "editor;runtime;integration"
            TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME litryn.editor_scoring COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_scoring.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_scoring PROPERTIES LABELS "editor;runtime;integration"
            TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME litryn.editor_paragraph_mutation COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_paragraph_mutation.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_paragraph_mutation PROPERTIES LABELS "editor;runtime;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME litryn.editor_paragraph_composition COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_paragraph_composition.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_paragraph_composition PROPERTIES LABELS "editor;runtime;integration"
            TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME litryn.editor_frame_fit COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_fit_host.mjs"
            "$<TARGET_FILE:litryn_editor_worker>" "$<TARGET_FILE:litryn>")
        set_tests_properties(litryn.editor_frame_fit PROPERTIES LABELS "editor;runtime;integration"
            TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME litryn.editor_flow COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_flow_host.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_flow PROPERTIES LABELS "editor;runtime;integration"
            TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME litryn.editor_authoring COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_authoring.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_authoring PROPERTIES LABELS "editor;runtime;integration"
            TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME litryn.editor_publishing_host COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_publishing_host.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_publishing_host PROPERTIES LABELS "editor;runtime;integration"
            TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME litryn.editor_object_edits COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_object_edits.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_object_edits PROPERTIES LABELS "editor;runtime;integration"
            TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME litryn.editor_reuse_oracle COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_reuse_oracle.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_reuse_oracle PROPERTIES LABELS "editor;runtime;integration"
            TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME litryn.editor_paragraph_edits COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_paragraph_edits.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_paragraph_edits PROPERTIES
            LABELS "editor;runtime;integration"
            TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME litryn.editor_page_foot_edits COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_page_foot_edits.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_page_foot_edits PROPERTIES
            LABELS "editor;runtime;integration"
            TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        endif()
    endif()
    if(LITRYN_BUILD_TESTS AND LITRYN_BUILD_HYPHENATION_LIANG AND LITRYN_BUILD_PARAGRAPH_OPTIMIZER AND NOT EMSCRIPTEN)
        # Each part of the sections checks apart, so they run in parallel; the parts check proves
        # they are the parts the script names.
        set(litryn_sections_parts identity pending letters-on letters-text-verify
            letters-frames-verify letters-notes-verify)
        add_test(NAME litryn.editor_sections.parts COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_sections_native.mjs"
            "$<TARGET_FILE:litryn_editor_worker>" --parts ${litryn_sections_parts})
        set_tests_properties(litryn.editor_sections.parts PROPERTIES
            LABELS "text_display;editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
        foreach(part IN LISTS litryn_sections_parts)
            add_test(NAME litryn.editor_sections.${part} COMMAND "${LITRYN_NODE_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_sections_native.mjs"
                "$<TARGET_FILE:litryn_editor_worker>" ${part})
            set_tests_properties(litryn.editor_sections.${part} PROPERTIES
                LABELS "text_display;editor;integration"
                WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
        endforeach()
        add_test(NAME litryn.editor_pending_examples COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_pending_examples.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_pending_examples PROPERTIES
            LABELS "text_display;editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 600)
        add_test(NAME litryn.editor_retained_bytes COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_retained_bytes.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_retained_bytes PROPERTIES LABELS "text_display;editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
        add_test(NAME litryn.editor_path_sections COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_path_sections.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_path_sections PROPERTIES
            LABELS "text_display;editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
        add_test(NAME litryn.editor_serialization COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_serialization.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_serialization PROPERTIES
            LABELS "text_display;editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
        add_test(NAME litryn.explicit_ownership COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/explicit_ownership.mjs"
            "$<TARGET_FILE:litryn>" "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.explicit_ownership PROPERTIES LABELS "text_display;editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 300)
        add_test(NAME litryn.adjustment_capacity COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/adjustment_capacity.mjs" "$<TARGET_FILE:litryn>"
            "${CMAKE_CURRENT_BINARY_DIR}/adjustment-capacity")
        set_tests_properties(litryn.adjustment_capacity PROPERTIES LABELS "integration;paragraph_optimizer"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 300)
        add_test(NAME litryn.direction_capacity COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/direction_capacity.mjs" "$<TARGET_FILE:litryn>"
            "${CMAKE_CURRENT_BINARY_DIR}/direction-capacity")
        set_tests_properties(litryn.direction_capacity PROPERTIES LABELS "integration;paragraph_optimizer"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 300)
        add_test(NAME litryn.unequal_capacity COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unequal_capacity.mjs" "$<TARGET_FILE:litryn>"
            "${CMAKE_CURRENT_BINARY_DIR}/unequal-capacity")
        set_tests_properties(litryn.unequal_capacity PROPERTIES LABELS "integration;paragraph_optimizer"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 300)
        add_test(NAME litryn.kerned_space_capacity COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/kerned_space_capacity.mjs" "$<TARGET_FILE:litryn>"
            "${CMAKE_CURRENT_BINARY_DIR}/kerned-space-capacity")
        set_tests_properties(litryn.kerned_space_capacity PROPERTIES LABELS "integration;paragraph_optimizer"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 300)
        add_test(NAME litryn.optical_capacity COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/optical_capacity.mjs" "$<TARGET_FILE:litryn>"
            "${CMAKE_CURRENT_BINARY_DIR}/optical-capacity")
        set_tests_properties(litryn.optical_capacity PROPERTIES LABELS "integration;paragraph_optimizer"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 300)
        add_test(NAME litryn.reshaping_memory COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/reshaping_memory.mjs" "$<TARGET_FILE:litryn>"
            "${CMAKE_CURRENT_BINARY_DIR}/reshaping-memory")
        set_tests_properties(litryn.reshaping_memory PROPERTIES LABELS "integration;paragraph_optimizer"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 300)
        add_test(NAME litryn.report_capacity COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/report_capacity.mjs" "$<TARGET_FILE:litryn>")
        set_tests_properties(litryn.report_capacity PROPERTIES LABELS "editor;integration" WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
        add_test(NAME litryn.wrap_capacity COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/wrap_capacity.mjs" "$<TARGET_FILE:litryn>")
        set_tests_properties(litryn.wrap_capacity PROPERTIES LABELS "editor;integration;paragraph_optimizer" WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 300)
        add_test(NAME litryn.compile_refusals COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/compile_refusals.mjs"
            "$<TARGET_FILE:litryn>")
        set_tests_properties(litryn.compile_refusals PROPERTIES LABELS "text_display;editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
        add_test(NAME litryn.language_claims COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/language_claims.mjs" "$<TARGET_FILE:litryn>")
        set_tests_properties(litryn.language_claims PROPERTIES LABELS "integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
        add_test(NAME litryn.litryn_cli COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/litryn_cli.mjs" "$<TARGET_FILE:litryn>")
        set_tests_properties(litryn.litryn_cli PROPERTIES LABELS "editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
        add_test(NAME litryn.lookup COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/lookup.mjs" "$<TARGET_FILE:litryn>")
        set_tests_properties(litryn.lookup PROPERTIES LABELS "editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
        add_test(NAME litryn.mcp COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/mcp.mjs" "$<TARGET_FILE:litryn>")
        set_tests_properties(litryn.mcp PROPERTIES LABELS "editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
        add_test(NAME litryn.program_files COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/program_files.mjs" "$<TARGET_FILE:litryn>"
            "${CMAKE_CURRENT_SOURCE_DIR}" "${LITRYN_FONT_BUNDLE}")
        set_tests_properties(litryn.program_files PROPERTIES LABELS "editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
        add_test(NAME litryn.litryn_lsp COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/litryn_lsp.mjs" "$<TARGET_FILE:litryn>")
        set_tests_properties(litryn.litryn_lsp PROPERTIES LABELS "editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 180)
        add_test(NAME litryn.library_hosts COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/library_hosts.mjs"
            "$<TARGET_FILE:litryn>" "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.library_hosts PROPERTIES LABELS "text_display;editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
        add_test(NAME litryn.project_closure COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/project_closure.mjs"
            "$<TARGET_FILE:litryn>" "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.project_closure PROPERTIES LABELS "text_display;editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 180)
        add_test(NAME litryn.editor_image_list_host COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_image_list_host.mjs"
            "$<TARGET_FILE:litryn>" "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_image_list_host PROPERTIES LABELS "editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 180)
        add_test(NAME litryn.editor_values_host COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_values_host.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_values_host PROPERTIES LABELS "editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
        add_test(NAME litryn.editor_kept_source_host COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_kept_source_host.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_kept_source_host PROPERTIES LABELS "editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
        add_test(NAME litryn.editor_library_host COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_library_host.mjs"
            "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.editor_library_host PROPERTIES LABELS "editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
        add_test(NAME litryn.acceptance_documents COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/acceptance_documents.mjs"
            "$<TARGET_FILE:litryn_editor_worker>" "$<TARGET_FILE:litryn>")
        set_tests_properties(litryn.acceptance_documents PROPERTIES LABELS "text_display;editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 300)
        add_test(NAME litryn.composition_hosts COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/composition_hosts.mjs"
            "$<TARGET_FILE:litryn>" "$<TARGET_FILE:litryn_editor_worker>")
        set_tests_properties(litryn.composition_hosts PROPERTIES LABELS "text_display;editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
    endif()
    if(LITRYN_BUILD_TESTS AND LITRYN_INSPECTION_ASSETS)
        if(TARGET litryn_native_paint_tests)
            add_test(NAME litryn.native_packet_replay_wasm COMMAND "${LITRYN_NODE_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/native_packet_replay_wasm.mjs"
                "$<TARGET_FILE:litryn_native_paint_tests>" "${LITRYN_INSPECTION_ASSETS}")
            set_tests_properties(litryn.native_packet_replay_wasm PROPERTIES LABELS "reader;editor;runtime;text_display;integration"
                TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        endif()
    endif()
endif()
