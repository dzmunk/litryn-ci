if(LITRYN_BUILD_TEXT_DISPLAY)
    add_library(litryn_native_inspection STATIC src/native_inspection.c src/native_inspection_packet.c src/native_packet_numbers.c src/native_packet_pages.c src/native_packet_reader.c src/native_edit.c src/native_edit_order.c src/native_pointer.c src/page_line_boxes.c)
    add_library(litryn::native_inspection ALIAS litryn_native_inspection)
    target_link_libraries(litryn_native_inspection PUBLIC litryn::core)
    litryn_configure_target(litryn_native_inspection)
    if(NOT LITRYN_BUILD_GLYPH_GEOMETRY)
        message(FATAL_ERROR "TEXT_DISPLAY requires GLYPH_GEOMETRY")
    endif()
    add_library(litryn_text_display STATIC
        src/text_display.c src/text_display_pages.c src/text_layout.c src/text_layout_diagnostics.c src/text_layout_faces.c src/text_layout_features.c src/text_layout_notes.c src/text_object_place.c src/text_decorations.c src/composition_policy.c src/render_frame.c src/inspection_capture.c src/inspection_segments.c src/cluster_parts.c src/native_edit_regions.c src/native_edit_capture.c src/page_moves.c src/item_moves.c src/native_edit_sources.c src/native_gap.c)
    add_library(litryn::text_display ALIAS litryn_text_display)
    target_link_libraries(litryn_text_display PUBLIC litryn::glyph_geometry litryn::native_inspection PRIVATE litryn_utf8proc)
    litryn_configure_target(litryn_text_display)
    if(LITRYN_BUILD_PARAGRAPH_OPTIMIZER)
        target_sources(litryn_text_display PRIVATE src/text_layout_display.c src/text_layout_flow.c src/text_frame_setup.c src/text_frame_columns.c src/text_frame_rooms.c src/text_frame_objects.c src/text_paragraph_setup.c)
        target_link_libraries(litryn_text_display PUBLIC litryn::paragraph_optimizer)
        target_compile_definitions(litryn_text_display PUBLIC LITRYN_TEXT_OPTIMIZER=1)
        if(LITRYN_BUILD_HYPHENATION_LIANG)
            target_link_libraries(litryn_text_display PUBLIC litryn::hyphenation_liang)
            target_compile_definitions(litryn_text_display PUBLIC LITRYN_TEXT_LIANG=1)
        endif()
    endif()
    if(LITRYN_BUILD_TESTS)
        if(LITRYN_BUILD_PARAGRAPH_OPTIMIZER)
            add_executable(litryn_prose_fitting_tests tests/test_paragraph_optimizer.c tests/test_allocator.c)
            target_include_directories(litryn_prose_fitting_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
            target_link_libraries(litryn_prose_fitting_tests PRIVATE litryn::text_display)
            target_compile_definitions(litryn_prose_fitting_tests PRIVATE LITRYN_TEST_PROSE_FITTING=1)
            litryn_configure_target(litryn_prose_fitting_tests)
            add_test(NAME litryn.composition_fitting_certificates COMMAND litryn_prose_fitting_tests --fitting)
            set_tests_properties(litryn.composition_fitting_certificates PROPERTIES LABELS "text_display;paragraph_optimizer;witness")
        endif()
        add_executable(litryn_composition_policy_tests tests/test_composition_policy.c)
        target_include_directories(litryn_composition_policy_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(litryn_composition_policy_tests PRIVATE litryn::text_display)
        litryn_configure_target(litryn_composition_policy_tests)
        add_test(NAME litryn.composition_policy COMMAND litryn_composition_policy_tests)
        set_tests_properties(litryn.composition_policy PROPERTIES LABELS "text_display;paragraph_optimizer;witness")
        add_executable(litryn_native_navigation_tests tests/test_native_navigation.c tests/test_allocator.c)
        target_include_directories(litryn_native_navigation_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(litryn_native_navigation_tests PRIVATE litryn::native_inspection)
        litryn_configure_target(litryn_native_navigation_tests)
        add_test(NAME litryn.native_navigation COMMAND litryn_native_navigation_tests)
        set_tests_properties(litryn.native_navigation PROPERTIES LABELS "text_display;editor" TIMEOUT 60)
        add_executable(litryn_native_edit_tests tests/test_native_edit.c tests/test_allocator.c)
        target_include_directories(litryn_native_edit_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(litryn_native_edit_tests PRIVATE litryn::native_inspection)
        litryn_configure_target(litryn_native_edit_tests)
        add_test(NAME litryn.native_edit COMMAND litryn_native_edit_tests)
        set_tests_properties(litryn.native_edit PROPERTIES LABELS "text_display;editor" TIMEOUT 60)
        add_executable(litryn_edit_order_tests tests/test_edit_order.c tests/test_allocator.c)
        target_include_directories(litryn_edit_order_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(litryn_edit_order_tests PRIVATE litryn::native_inspection)
        litryn_configure_target(litryn_edit_order_tests)
        add_test(NAME litryn.edit_order COMMAND litryn_edit_order_tests)
        set_tests_properties(litryn.edit_order PROPERTIES LABELS "text_display;editor" TIMEOUT 60)
        add_executable(litryn_native_pointer_tests tests/test_native_pointer.c tests/test_allocator.c)
        target_include_directories(litryn_native_pointer_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(litryn_native_pointer_tests PRIVATE litryn::native_inspection)
        litryn_configure_target(litryn_native_pointer_tests)
        add_test(NAME litryn.native_pointer COMMAND litryn_native_pointer_tests)
        set_tests_properties(litryn.native_pointer PROPERTIES LABELS "text_display;editor" TIMEOUT 60)
        add_executable(litryn_native_inspection_tests tests/test_native_inspection.c tests/test_allocator.c)
        target_include_directories(litryn_native_inspection_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(litryn_native_inspection_tests PRIVATE litryn::native_inspection)
        litryn_configure_target(litryn_native_inspection_tests)
        add_test(NAME litryn.native_inspection COMMAND litryn_native_inspection_tests)
        set_tests_properties(litryn.native_inspection PROPERTIES LABELS "text_display" TIMEOUT 60)
        set(LITRYN_INSPECTION_ASSETS "" CACHE PATH "Optional compiled read-only Wasm assets for parity CTest")
        if(LITRYN_INSPECTION_ASSETS AND NOT EMSCRIPTEN)
            find_program(LITRYN_NODE_EXECUTABLE node REQUIRED)
            if(NOT EXISTS "${LITRYN_INSPECTION_ASSETS}/litryn_inspection.json")
                message(FATAL_ERROR "Build the inspection asset pair before selecting parity tests")
            endif()
            # `ctest -L reader`, its programs built by litryn_reader_tests: what a tree without the
            # reader's assets cannot run (tools/validate.py editor-app, the CI mirror's assets lane).
            add_custom_target(litryn_reader_tests DEPENDS litryn_native_edit_tests
                litryn_native_navigation_tests litryn_native_inspection_tests litryn_native_paint_tests)
            add_test(NAME litryn.native_input COMMAND "${LITRYN_NODE_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/native_input.mjs")
            set_tests_properties(litryn.native_input PROPERTIES LABELS "reader;editor;integration"
                WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 60)
            add_test(NAME litryn.native_caret COMMAND "${LITRYN_NODE_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/native_caret.mjs")
            set_tests_properties(litryn.native_caret PROPERTIES LABELS "reader;editor;integration"
                WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 60)
            add_test(NAME litryn.native_edit_wasm COMMAND "${LITRYN_NODE_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/native_edit_wasm.mjs"
                "$<TARGET_FILE:litryn_native_edit_tests>" "${LITRYN_INSPECTION_ASSETS}" "$<TARGET_FILE:litryn_native_navigation_tests>")
            set_tests_properties(litryn.native_edit_wasm PROPERTIES LABELS "reader;text_display;editor;integration" TIMEOUT 60)
            add_test(NAME litryn.native_inspection_wasm COMMAND "${LITRYN_NODE_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/native_inspection_wasm.mjs"
                "$<TARGET_FILE:litryn_native_inspection_tests>" "${LITRYN_INSPECTION_ASSETS}")
            set_tests_properties(litryn.native_inspection_wasm PROPERTIES LABELS "reader;text_display;integration" TIMEOUT 60)
        endif()
        add_executable(litryn_text_display_tests tests/test_glyph_geometry.c tests/test_allocator.c)
        target_compile_definitions(litryn_text_display_tests PRIVATE LITRYN_TEST_TEXT_DISPLAY)
        target_include_directories(litryn_text_display_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(litryn_text_display_tests PRIVATE litryn::text_display)
        litryn_configure_target(litryn_text_display_tests)
        add_test(NAME litryn.text_display COMMAND litryn_text_display_tests)
        set_tests_properties(litryn.text_display PROPERTIES LABELS "text_display;glyph_geometry" TIMEOUT 120)
    endif()
    if(LITRYN_BUILD_HARFBUZZ_ADAPTER)
        add_library(litryn_text_svg STATIC src/font_opentype.c src/font_outline.c src/text_svg.c
            src/text_svg_pdf.c src/text_svg_pdf_fonts.c src/text_svg_pdf_lists.c
            src/text_svg_pdf_order.c
            src/text_svg_lines.c src/text_svg_publication.c src/text_svg_web_fonts.c)
        add_library(litryn::text_svg ALIAS litryn_text_svg)
        target_link_libraries(litryn_text_svg PUBLIC litryn::text_display litryn::typesetting_harfbuzz
                              PRIVATE litryn_harfbuzz_dependency litryn_harfbuzz_subset_dependency)
        litryn_configure_target(litryn_text_svg)
    endif()
endif()
if(LITRYN_BUILD_NATIVE_PUBLICATION)
    if(NOT LITRYN_BUILD_TEXT_DISPLAY OR NOT LITRYN_BUILD_HARFBUZZ_ADAPTER OR NOT LITRYN_BUILD_LUAJIT)
        message(FATAL_ERROR "NATIVE_PUBLICATION requires TEXT_DISPLAY, HARFBUZZ_ADAPTER and LUAJIT")
    endif()
endif()
if(LITRYN_BUILD_NATIVE_PUBLICATION AND LITRYN_BUILD_EDITOR)
    target_sources(litryn_live_session PRIVATE app/native_presentation.c app/native_figures.c app/native_relocation.c app/native_layout_inputs.c app/native_semantics.c
        app/native_page_targets.c app/native_table_grid.c app/native_column_paint.c app/native_scene.c
        app/native_scene_drawing.c app/native_scene_tree.c app/native_scene_spreads.c app/native_scene_effects.c
        app/native_scene_build.c app/native_scene_output.c app/native_scene_structure.c app/native_scene_html.c app/native_scene_fonts.c app/native_scene_facts.c app/native_policy.c
        app/font_catalogue.c)
    if(LITRYN_BUILD_PARAGRAPH_OPTIMIZER)
        target_sources(litryn_live_session PRIVATE app/native_publication.c
            app/native_publication_geometry.c
            app/native_publication_counts.c app/native_publication_flow.c
            app/native_publication_marks.c
            app/native_publication_output.c app/native_pages.c app/page_paint.c app/page_packet.c app/native_story_store.c app/native_copies.c app/publication_compile.c
            app/publication_unset.c)
    endif()
    target_compile_definitions(litryn_live_session PRIVATE _POSIX_C_SOURCE=200809L)
    target_link_libraries(litryn_live_session PUBLIC litryn::text_svg)
    if(LITRYN_BUILD_RASTER_PNG)
        target_link_libraries(litryn_live_session PUBLIC litryn_raster_image)
        target_compile_definitions(litryn_live_session PUBLIC LITRYN_NATIVE_RASTER=1)
    else()
        target_compile_definitions(litryn_live_session PUBLIC LITRYN_NATIVE_RASTER=0)
    endif()
endif()
if(LITRYN_BUILD_NATIVE_PUBLICATION AND LITRYN_BUILD_TESTS)
    add_executable(litryn_native_paint_tests tests/test_native_paint.c tests/test_allocator.c)
    target_include_directories(litryn_native_paint_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(litryn_native_paint_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(litryn_native_paint_tests PRIVATE litryn::text_svg litryn::luajit)
    if(LITRYN_BUILD_HYPHENATION_LIANG AND LITRYN_BUILD_PARAGRAPH_OPTIMIZER)
        litryn_test_hyphenation_packs(litryn_native_paint_tests)
    endif()
    if(LITRYN_BUILD_EDITOR)
        target_compile_definitions(litryn_native_paint_tests PRIVATE LITRYN_TEST_EDITOR)
        target_link_libraries(litryn_native_paint_tests PRIVATE litryn_live_session)
        target_include_directories(litryn_native_paint_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/app")
    endif()
    if(LITRYN_BUILD_RASTER_PNG)
        # PNG fixtures as seeds and the TIFF fixtures (Tests.cmake), whose PDF samples are read
        # back.
        target_include_directories(litryn_native_paint_tests PRIVATE
            "${CMAKE_CURRENT_BINARY_DIR}/png-seeds" "${CMAKE_CURRENT_BINARY_DIR}/tiff-fixtures")
    endif()
    litryn_configure_target(litryn_native_paint_tests)
    add_test(NAME litryn.native_paint COMMAND litryn_native_paint_tests)
    if(LITRYN_BUILD_EDITOR)
        add_test(NAME litryn.native_edit_retries COMMAND litryn_native_paint_tests --edit-retries)
        add_test(NAME litryn.native_deep_edit COMMAND litryn_native_paint_tests --deep-edit)
        set_tests_properties(litryn.native_deep_edit PROPERTIES LABELS "stack;editor")
    endif()
    # Which faces set a generated number's digits alike, in the release's own families.
    add_executable(litryn_typesetting_digits_tests tests/test_typesetting_digits.c tests/test_allocator.c)
    target_include_directories(litryn_typesetting_digits_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(litryn_typesetting_digits_tests PRIVATE LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(litryn_typesetting_digits_tests PRIVATE litryn::text_svg litryn::luajit)
    litryn_configure_target(litryn_typesetting_digits_tests)
    add_test(NAME litryn.typesetting_digits COMMAND litryn_typesetting_digits_tests)
    set_tests_properties(litryn.typesetting_digits PROPERTIES LABELS "typesetting;harfbuzz;integration")
    # White-box boundary checks compile the actual file-local writer, without a
    # production test API or a second decimal implementation.
    add_executable(litryn_svg_integer_tests tests/test_svg_integer.c tests/test_allocator.c)
    target_include_directories(litryn_svg_integer_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(litryn_svg_integer_tests PRIVATE litryn::text_svg litryn_harfbuzz_dependency)
    litryn_configure_target(litryn_svg_integer_tests)
    add_test(NAME litryn.svg_integer COMMAND litryn_svg_integer_tests)
    set_tests_properties(litryn.svg_integer PROPERTIES LABELS "text_display;harfbuzz;integration")
    if(LITRYN_BUILD_PARAGRAPH_OPTIMIZER AND LITRYN_BUILD_HYPHENATION_LIANG)
        add_test(NAME litryn.composition_reconstructed_space COMMAND litryn_native_paint_tests --reconstruction-space)
        set_tests_properties(litryn.composition_reconstructed_space PROPERTIES LABELS "text_display;paragraph_optimizer;integration")
        add_test(NAME litryn.composition_profiles_auto COMMAND litryn_native_paint_tests --profiles-auto)
        set_tests_properties(litryn.composition_profiles_auto PROPERTIES LABELS "text_display;editor;paragraph_optimizer;integration" TIMEOUT 180)
        add_test(NAME litryn.composition_profiles COMMAND litryn_native_paint_tests --profiles)
        set_tests_properties(litryn.composition_profiles PROPERTIES LABELS "text_display;editor;paragraph_optimizer;integration" TIMEOUT 180)
        if(LITRYN_BUILD_EDITOR)
            add_test(NAME litryn.composition_publication COMMAND litryn_native_paint_tests --composition-publication)
            set_tests_properties(litryn.composition_publication PROPERTIES LABELS "text_display;editor;runtime;integration" TIMEOUT 180)
        endif()
        add_test(NAME litryn.automatic_hyphenation_pipeline COMMAND litryn_native_paint_tests --hyphenation)
        set_tests_properties(litryn.automatic_hyphenation_pipeline PROPERTIES LABELS "text_display;editor;hyphenation;integration" TIMEOUT 180)
        add_test(NAME litryn.protrusion_font_margins COMMAND litryn_native_paint_tests --font-margins)
        set_tests_properties(litryn.protrusion_font_margins PROPERTIES LABELS "text_display;paragraph_optimizer;harfbuzz;integration" TIMEOUT 180)
    endif()
    if(LITRYN_BUILD_PARAGRAPH_OPTIMIZER)
        if(LITRYN_BUILD_EDITOR)
            # Each subject's publication session cases in shards, as its session cases (each well
            # under its timeout in the Wasm tree), as subject:shards; each subject's check proves
            # its shards take every case once.
            foreach(entry typography:1 paragraphs:2 scopes:2 tables:1 publication:1 blocks:3
                    objects:1 frames:1)
                string(REPLACE ":" ";" entry "${entry}")
                list(GET entry 0 subject)
                list(GET entry 1 shards)
                foreach(shard RANGE 1 ${shards})
                    add_test(NAME litryn.publication_session.${subject}.${shard}
                        COMMAND litryn_editor_session_${subject}_tests --publication
                            --shard ${shard}/${shards})
                    set_tests_properties(litryn.publication_session.${subject}.${shard} PROPERTIES LABELS "editor;runtime;integration;harfbuzz;text_display" TIMEOUT 180)
                endforeach()
                add_test(NAME litryn.publication_session.${subject}.shards
                    COMMAND litryn_editor_session_${subject}_tests --publication
                        --check-shards ${shards})
                set_tests_properties(litryn.publication_session.${subject}.shards PROPERTIES LABELS "editor;runtime;integration;harfbuzz;text_display")
            endforeach()
            # A warm sections publication with every allocation failing in turn: apart from
            # publication_session, whose time it would double under sanitizers.
            add_test(NAME litryn.sections_allocation_failures COMMAND litryn_editor_session_publication_tests --sections-allocation-failures)
            set_tests_properties(litryn.sections_allocation_failures PROPERTIES LABELS "editor;runtime;integration;harfbuzz;text_display" TIMEOUT 600)
            add_test(NAME litryn.native_scene COMMAND litryn_native_paint_tests --scene)
            set_tests_properties(litryn.native_scene PROPERTIES LABELS "text_display;runtime;harfbuzz;integration" TIMEOUT 180)
        endif()
        add_test(NAME litryn.frame_composition COMMAND litryn_native_paint_tests --frames)
        set_tests_properties(litryn.frame_composition PROPERTIES LABELS "text_display;runtime;harfbuzz;integration" TIMEOUT 180)
        add_test(NAME litryn.paragraph_plan_reuse COMMAND litryn_native_paint_tests --plan-reuse)
        set_tests_properties(litryn.paragraph_plan_reuse PROPERTIES LABELS "text_display;runtime;paragraph_optimizer;integration" TIMEOUT 180)
    endif()
    add_test(NAME litryn.composition_pipeline COMMAND litryn_native_paint_tests --composition)
    set_tests_properties(litryn.composition_pipeline PROPERTIES LABELS "text_display;runtime;paragraph_optimizer;integration" TIMEOUT 180)
    if(LITRYN_BUILD_EDITOR AND LITRYN_INSPECTION_ASSETS AND NOT EMSCRIPTEN)
        add_test(NAME litryn.native_packet_wrapping COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/native_packet.mjs" "$<TARGET_FILE:litryn_native_paint_tests>")
        set_tests_properties(litryn.native_packet_wrapping PROPERTIES LABELS "reader;text_display;editor;integration"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 60)
        add_test(NAME litryn.native_word_capture_wasm COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/native_word_capture_wasm.mjs"
            "$<TARGET_FILE:litryn_native_paint_tests>" "${LITRYN_INSPECTION_ASSETS}")
        add_test(NAME litryn.profiles_wasm COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/native_packet_replay_wasm.mjs"
            "$<TARGET_FILE:litryn_native_paint_tests>" "${LITRYN_INSPECTION_ASSETS}" --profiles-packet)
        set_tests_properties(litryn.profiles_wasm PROPERTIES LABELS "reader;text_display;editor;integration" TIMEOUT 60)
        if(TARGET litryn_hyphenation_liang AND TARGET litryn_paragraph_optimizer)
            add_test(NAME litryn.hyphenation_wasm COMMAND "${LITRYN_NODE_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/native_packet_replay_wasm.mjs"
                "$<TARGET_FILE:litryn_native_paint_tests>" "${LITRYN_INSPECTION_ASSETS}" --hyphenation-packet)
            set_tests_properties(litryn.hyphenation_wasm PROPERTIES LABELS "reader;text_display;editor;hyphenation;integration" TIMEOUT 60)
        endif()
        add_test(NAME litryn.composition_wasm COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/native_packet_replay_wasm.mjs"
            "$<TARGET_FILE:litryn_native_paint_tests>" "${LITRYN_INSPECTION_ASSETS}" --composition-packet)
        set_tests_properties(litryn.composition_wasm PROPERTIES LABELS "reader;text_display;editor;integration" TIMEOUT 60)
        if(LITRYN_BUILD_PARAGRAPH_OPTIMIZER)
            add_test(NAME litryn.optimized_wasm COMMAND "${LITRYN_NODE_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/native_packet_replay_wasm.mjs"
                "$<TARGET_FILE:litryn_native_paint_tests>" "${LITRYN_INSPECTION_ASSETS}" --optimized-packet)
            set_tests_properties(litryn.optimized_wasm PROPERTIES LABELS "reader;text_display;editor;paragraph_optimizer;integration" TIMEOUT 60)
        endif()
        add_test(NAME litryn.native_page_wasm COMMAND "${LITRYN_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/native_word_capture_wasm.mjs"
            "$<TARGET_FILE:litryn_native_paint_tests>" "${LITRYN_INSPECTION_ASSETS}" --page-packet)
        set_tests_properties(litryn.native_page_wasm PROPERTIES LABELS "reader;text_display;integration" TIMEOUT 60)
        set_tests_properties(litryn.native_word_capture_wasm PROPERTIES
            LABELS "reader;text_display;editor;integration" TIMEOUT 60)
    endif()
    # The PDF writer under structured inputs (tests/test_pdf_writer_fuzz.c): every bundled example
    # replayed as a seed under every header, here and in every tree; with Clang's libFuzzer in a
    # sanitizer tree, the same harness is the fuzz target litryn_pdf_writer_fuzzer.
    if(LITRYN_BUILD_EDITOR AND LITRYN_BUILD_PARAGRAPH_OPTIMIZER AND LITRYN_BUILD_RASTER_PNG
       AND NOT EMSCRIPTEN)
        file(GLOB litryn_pdf_writer_seeds CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/*.litryn")
        list(SORT litryn_pdf_writer_seeds)
        add_executable(litryn_pdf_writer_fuzz_tests tests/test_pdf_writer_fuzz.c tests/test_allocator.c)
        target_compile_definitions(litryn_pdf_writer_fuzz_tests PRIVATE
            LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}" _POSIX_C_SOURCE=200809L)
        target_include_directories(litryn_pdf_writer_fuzz_tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/app"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests")
        target_link_libraries(litryn_pdf_writer_fuzz_tests PRIVATE litryn_live_session litryn::luajit)
        litryn_configure_target(litryn_pdf_writer_fuzz_tests)
        add_test(NAME litryn.pdf_writer_fuzz COMMAND litryn_pdf_writer_fuzz_tests ${litryn_pdf_writer_seeds})
        set_tests_properties(litryn.pdf_writer_fuzz PROPERTIES
            LABELS "fuzz;text_display;publishing;integration" TIMEOUT 900)
        # The target links through the C++ driver (HarfBuzz is C++), which must be Clang's too.
        if(LITRYN_ENABLE_SANITIZERS AND CMAKE_C_COMPILER_ID MATCHES "Clang"
           AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            include(CheckCSourceCompiles)
            set(CMAKE_REQUIRED_FLAGS -fsanitize=fuzzer)
            set(CMAKE_REQUIRED_LINK_OPTIONS -fsanitize=fuzzer)
            check_c_source_compiles(
                "#include <stddef.h>
                #include <stdint.h>
                int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);
                int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) { return d && n ? 0 : 0; }"
                LITRYN_HAVE_LIBFUZZER)
            unset(CMAKE_REQUIRED_FLAGS)
            unset(CMAKE_REQUIRED_LINK_OPTIONS)
            if(LITRYN_HAVE_LIBFUZZER)
                add_executable(litryn_pdf_writer_fuzzer tests/test_pdf_writer_fuzz.c tests/test_allocator.c)
                target_compile_definitions(litryn_pdf_writer_fuzzer PRIVATE LITRYN_PDF_WRITER_LIBFUZZER
                    LITRYN_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}" _POSIX_C_SOURCE=200809L)
                target_include_directories(litryn_pdf_writer_fuzzer PRIVATE
                    "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/app"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests")
                target_link_libraries(litryn_pdf_writer_fuzzer PRIVATE litryn_live_session litryn::luajit)
                litryn_configure_target(litryn_pdf_writer_fuzzer)
                target_compile_options(litryn_pdf_writer_fuzzer PRIVATE -fsanitize=fuzzer)
                target_link_options(litryn_pdf_writer_fuzzer PRIVATE -fsanitize=fuzzer)
                # The writer's own code guides the fuzzer: its coverage, without libFuzzer's main
                # (the sanitizer runtime every program of this tree links answers its hooks).
                target_compile_options(litryn_text_svg PRIVATE -fsanitize=fuzzer-no-link)
            endif()
        endif()
    endif()
    # Bundled examples compose and export through the public command.
    if(LITRYN_BUILD_EDITOR AND TARGET litryn)
        foreach(example generated-report native-text-preview headings bell-street literal-text technical-article exact-decimals declared-commands layers extension-authority command-attachment non-printing shapes lines flow-chart boxes callouts print-colour print-ready running-heads styles counters font-catalogue font-margins multilingual thai-line-breaking dates)
            set(evaluate "")
            if(example MATCHES "^(native-text-preview|exact-decimals|declared-commands|extension-authority|generated-report)$")
                set(evaluate --evaluate)
            endif()
            set(example_output "${CMAKE_CURRENT_BINARY_DIR}/compile-example-${example}.pdf")
            if(EMSCRIPTEN)
                # The test executable owns a virtual filesystem, not the host build tree.
                set(example_output "/compile-example-${example}.pdf")
            endif()
            add_test(NAME litryn.compile_example_${example} COMMAND litryn compile
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/${example}.litryn"
                -o "${example_output}" --date 2026-12-14
                --font-dir "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/fonts/tinos" ${evaluate})
            set_tests_properties(litryn.compile_example_${example} PROPERTIES
                LABELS "text_display;runtime;harfbuzz;integration" TIMEOUT 60)
        endforeach()
        if(NOT EMSCRIPTEN)
            # Independent evidence: reads what `litryn compile` writes, with no engine code but
            # core's inflater (pdf.h, held to zlib by its own test) for image samples.
            add_executable(litryn_composition_output_tests tests/test_composition_output.c)
            target_compile_definitions(litryn_composition_output_tests PRIVATE _POSIX_C_SOURCE=200809L)
            target_include_directories(litryn_composition_output_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
            # sqrt: a call, not a folded constant, where nothing optimizes (Clang Debug).
            target_link_libraries(litryn_composition_output_tests PRIVATE litryn::core litryn_platform m)
            litryn_configure_target(litryn_composition_output_tests)
            # In shards, each its own process and folder: the three slowest cases one a shard, the
            # rest round-robin over the others (test_composition_output.c's case table).
            set(LITRYN_COMPOSITION_OUTPUT_SHARDS 10)
            foreach(shard RANGE 1 ${LITRYN_COMPOSITION_OUTPUT_SHARDS})
                add_test(NAME litryn.composition_output.${shard} COMMAND litryn_composition_output_tests
                    "$<TARGET_FILE:litryn>" "${CMAKE_CURRENT_SOURCE_DIR}"
                    "${CMAKE_CURRENT_BINARY_DIR}/composition-output"
                    --shard ${shard}/${LITRYN_COMPOSITION_OUTPUT_SHARDS})
                set_tests_properties(litryn.composition_output.${shard} PROPERTIES
                    LABELS "text_display;runtime;harfbuzz;integration" TIMEOUT 120)
            endforeach()
            # Reflowable output (OUTPUT "HTML and EPUB"): the HTML's elements are the tagged PDF's,
            # every XHTML file well-formed, the EPUB's archive exact; and EPUBCheck's verdict
            # where java and its jar are there (skipped otherwise).
            add_executable(litryn_reflowable_evidence_tests tests/test_reflowable_evidence.c)
            target_compile_definitions(litryn_reflowable_evidence_tests PRIVATE _POSIX_C_SOURCE=200809L)
            target_include_directories(litryn_reflowable_evidence_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
            target_link_libraries(litryn_reflowable_evidence_tests PRIVATE litryn::core litryn_platform)
            litryn_configure_target(litryn_reflowable_evidence_tests)
            add_test(NAME litryn.reflowable_evidence COMMAND litryn_reflowable_evidence_tests
                "$<TARGET_FILE:litryn>" "${CMAKE_CURRENT_SOURCE_DIR}"
                "${CMAKE_CURRENT_BINARY_DIR}/reflowable-evidence")
            set_tests_properties(litryn.reflowable_evidence PROPERTIES
                LABELS "text_display;runtime;harfbuzz;integration" TIMEOUT 300)
            set(LITRYN_EPUBCHECK_JAR "/usr/share/java/epubcheck.jar" CACHE FILEPATH
                "EPUBCheck's jar, which litryn.epubcheck runs when java is there")
            add_test(NAME litryn.epubcheck COMMAND litryn_reflowable_evidence_tests
                "$<TARGET_FILE:litryn>" "${CMAKE_CURRENT_SOURCE_DIR}"
                "${CMAKE_CURRENT_BINARY_DIR}/reflowable-epubcheck" --epubcheck "${LITRYN_EPUBCHECK_JAR}")
            set_tests_properties(litryn.epubcheck PROPERTIES
                LABELS "text_display;runtime;harfbuzz;integration" TIMEOUT 600 SKIP_RETURN_CODE 77)
            # PDF/X-4 output holds each rule its writer claims, each with a negative control,
            # and refuses what X-4 cannot take, located (OUTPUT "PDF/X-4").
            add_executable(litryn_pdfx_output_tests tests/test_pdfx_output.c)
            target_compile_definitions(litryn_pdfx_output_tests PRIVATE _POSIX_C_SOURCE=200809L)
            target_include_directories(litryn_pdfx_output_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
            target_link_libraries(litryn_pdfx_output_tests PRIVATE litryn::core litryn_platform)
            litryn_configure_target(litryn_pdfx_output_tests)
            add_test(NAME litryn.pdfx_output COMMAND litryn_pdfx_output_tests
                "$<TARGET_FILE:litryn>" "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/pdfx-output")
            set_tests_properties(litryn.pdfx_output PROPERTIES
                LABELS "text_display;runtime;harfbuzz;integration" TIMEOUT 120)
            # A table built in Lua is the same table written in source, PDF and facts alike.
            add_executable(litryn_generated_tables_tests tests/test_generated_tables.c)
            target_compile_definitions(litryn_generated_tables_tests PRIVATE _POSIX_C_SOURCE=200809L)
            target_link_libraries(litryn_generated_tables_tests PRIVATE litryn_platform)
            litryn_configure_target(litryn_generated_tables_tests)
            # In shards, each its own process and folder.
            set(LITRYN_GENERATED_TABLES_SHARDS 4)
            foreach(shard RANGE 1 ${LITRYN_GENERATED_TABLES_SHARDS})
                add_test(NAME litryn.generated_tables.${shard} COMMAND litryn_generated_tables_tests
                    "$<TARGET_FILE:litryn>" "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}"
                    --shard ${shard}/${LITRYN_GENERATED_TABLES_SHARDS})
                set_tests_properties(litryn.generated_tables.${shard} PROPERTIES
                    LABELS "text_display;runtime;luajit;integration" TIMEOUT 300)
            endforeach()
        endif()
        # Maths compiles with the release's maths face, the build's own, added to its faces
        # (LANGUAGE §7).
        set(maths_output "${CMAKE_CURRENT_BINARY_DIR}/compile-example-maths.pdf")
        if(EMSCRIPTEN)
            set(maths_output "/compile-example-maths.pdf")
        endif()
        add_test(NAME litryn.compile_example_maths COMMAND litryn compile
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/maths.litryn" -o "${maths_output}"
            --font-dir "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/fonts/tinos")
        set_tests_properties(litryn.compile_example_maths PROPERTIES
            LABELS "text_display;runtime;harfbuzz;integration" TIMEOUT 60)
        # The editorial publication compiles from its own directory, with its declared images.
        set(editorial_output "${CMAKE_CURRENT_BINARY_DIR}/compile-example-editorial-publication.pdf")
        if(EMSCRIPTEN)
            set(editorial_output "/compile-example-editorial-publication.pdf")
        endif()
        add_test(NAME litryn.compile_example_editorial_publication COMMAND litryn compile
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/editorial-publication/publication.litryn"
            -o "${editorial_output}"
            --font-dir "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/fonts/tinos")
        set_tests_properties(litryn.compile_example_editorial_publication PROPERTIES
            LABELS "text_display;runtime;harfbuzz;integration" TIMEOUT 60)
        # Starter files are ordinary documents: they compile with nothing but the files their
        # images name, beside them, in a build tree or virtual filesystem alike, and with no
        # warning: a new document opens clean. Each starter starters.json lists.
        set(starters_json "${CMAKE_CURRENT_SOURCE_DIR}/examples/starters/starters.json")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${starters_json}")
        file(READ "${starters_json}" starters_json)
        string(JSON starters_last LENGTH "${starters_json}")
        math(EXPR starters_last "${starters_last} - 1")
        foreach(starter_index RANGE ${starters_last})
            string(JSON starter GET "${starters_json}" ${starter_index} id)
            set(starter_output "${CMAKE_CURRENT_BINARY_DIR}/compile-starter-${starter}.pdf")
            if(EMSCRIPTEN)
                set(starter_output "/compile-starter-${starter}.pdf")
            endif()
            add_test(NAME litryn.compile_starter_${starter} COMMAND litryn compile
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/starters/${starter}.litryn"
                -o "${starter_output}"
                --font-dir "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/fonts/tinos")
            set_tests_properties(litryn.compile_starter_${starter} PROPERTIES
                LABELS "text_display;runtime;harfbuzz;integration" TIMEOUT 60
                FAIL_REGULAR_EXPRESSION "warning:")
        endforeach()
    endif()
    set_tests_properties(litryn.native_paint PROPERTIES LABELS "text_display;runtime;harfbuzz;integration" TIMEOUT 180)
    if(LITRYN_BUILD_EDITOR)
        set_tests_properties(litryn.native_edit_retries PROPERTIES LABELS "text_display;runtime;harfbuzz;integration" TIMEOUT 180)
    endif()
endif()
if(LITRYN_BUILD_TEXT_DISPLAY AND LITRYN_BUILD_TESTS)
    add_executable(litryn_font_resource_tests tests/test_font_resources.c tests/test_allocator.c)
    target_include_directories(litryn_font_resource_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(litryn_font_resource_tests PRIVATE litryn::text_display)
    litryn_configure_target(litryn_font_resource_tests)
    add_test(NAME litryn.font_resources COMMAND litryn_font_resource_tests)
    set_tests_properties(litryn.font_resources PROPERTIES LABELS "text_display" TIMEOUT 30)
endif()
