configure_file(src/build_config.h.in generated/litryn_build_config.h @ONLY)

add_library(litryn_core STATIC
    src/result.c src/allocator.c src/arena.c src/handle.c src/vector.c src/json.c src/version.c
    src/source_id.c src/change.c src/blocks.c src/chunk_driver.c src/chunk_driver_match.c src/chunk_driver_index.c src/driver_rows.c src/chunk_key_index.c src/edit_map.c src/source_tree.c src/source_text.c src/source.c src/line_index.c
    src/source_projection.c src/source_history.c
    # Lossless frontend and publication evidence.
    src/token_store.c src/lexer.c src/syntax.c src/syntax_evidence.c src/syntax_surroundings.c src/parser_cursor.c
    src/parser_restart.c src/parser.c
    # Authored storage, semantic planning, and owned atomic source transactions.
    src/authored.c src/authored_table.c src/authored_reuse.c src/authored_reuse_sequence.c
    src/authored_reuse_store.c src/authored_reuse_book.c src/authored_reuse_import.c src/authored_reuse_changes.c
    src/authored_reads.c src/authored_reuse_query.c src/authored_reuse_check.c src/authored_lower.c
    src/command_names.c src/close_name.c src/command_binding.c src/command_manifest.c src/command_value.c src/library.c src/resource_digest.c src/exif.c src/icc.c src/png_header.c src/jpeg.c src/tiff.c src/pdf.c src/deflate.c src/image_colour.c src/svg.c src/value_matrix.c src/authored_value.c src/quantity.c src/color_value.c src/ink.c src/counter_format.c src/date_text.c src/date_names.c src/tab_table.c src/protrusion_table.c src/stop_table.c src/held_text.c src/math_parse.c src/math_layout.c src/math_mathml.c src/xhtml.c src/zip_store.c src/epub_package.c src/sfnt_names.c src/integer_ratio.c src/layout_unit.c src/affine.c src/path_geometry.c src/effect_raster.c src/document_config.c src/object_options.c src/list_level.c src/table_edit.c src/table_read.c src/publishing.c src/publishing_values.c src/publishing_styles.c src/publishing_objects.c src/publishing_tree.c src/publishing_anchors.c src/publishing_place.c src/publishing_instances.c src/publishing_layers.c src/publishing_expand.c src/publishing_pages.c src/publishing_page_order.c src/publishing_frames.c src/publishing_text.c src/publishing_paper.c src/publishing_columns.c src/publishing_page_layout.c src/publishing_page_text.c src/publishing_warnings.c src/publishing_off_page.c src/publishing_names.c src/publishing_asked.c src/publishing_chunks.c src/publishing_carry.c src/publishing_tables.c src/publishing_left_out.c src/publishing_plans.c src/publishing_page_plans.c src/publishing_box_plans.c src/publishing_tree_plans.c src/problem_text.c src/semantic_index.c src/semantic_facts.c src/semantic_options.c src/semantic_numbers.c src/semantic_counters.c src/semantic_problems.c src/semantic_lookup.c src/semantic_showing.c src/page_box.c src/page_answers.c src/content_realize.c src/content_reads.c src/content_page_reads.c src/content_storage.c src/content_occurrences.c src/content_calls.c src/content_range.c src/content_assembly.c src/evaluated_view.c src/evaluated_ranges.c src/forward_targets.c src/forward_gaps.c src/forward_paragraph.c src/forward_rows.c src/forward_scope.c src/forward_target_plan.c src/content_value.c src/presentation_value.c src/typography.c src/typography_contexts.c src/typography_strings.c src/typography_native.c src/typography_styles.c src/typography_blocks.c src/typography_generated.c src/typography_figure.c src/typography_table.c src/text_itemize.c src/text_sequence.c src/text_notes.c
    src/authored_update.c src/planned_revision.c src/authored_edit_context.c
    src/authored_edit_text.c src/authored_edit_places.c
    src/edit_fragment.c src/listing_indent.c src/prose_group.c src/source_change.c src/source_edits.c src/edit_general.c src/edit_general_blocks.c src/edit_general_break.c src/edit_general_code.c src/edit_general_keys.c src/edit_general_copy.c src/edit_general_paragraphs.c src/edit_general_scopes.c src/edit_general_write.c src/edit_general_places.c src/edit_format.c src/edit_format_read.c src/edit_format_write.c src/source_form.c src/source_length.c
    src/utf8.c src/unicode_word.c src/unicode_word_data.c)
add_library(litryn::core ALIAS litryn_core)
target_include_directories(litryn_core PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>")
target_include_directories(litryn_core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(litryn_core PUBLIC c_std_17)
litryn_configure_target(litryn_core)

if(LITRYN_BUILD_RASTER_PNG)
    add_library(litryn_raster_image STATIC src/raster_image.c)
    target_link_libraries(litryn_raster_image PUBLIC litryn::core PRIVATE litryn_png_dependency)
    litryn_configure_target(litryn_raster_image)
endif()

if(LITRYN_BUILD_LUAJIT)
    include(cmake/LuaJIT.cmake)
endif()

if(LITRYN_BUILD_EDITING)
    add_library(litryn_editing STATIC src/deleted_space.c src/text_seam.c)
    add_library(litryn::editing ALIAS litryn_editing)
    target_link_libraries(litryn_editing PUBLIC litryn::core PRIVATE litryn_utf8proc)
    litryn_configure_target(litryn_editing)
endif()

if(LITRYN_BUILD_TYPESETTING)
    add_library(litryn_typesetting STATIC src/typesetting.c src/typesetting_analysis.c src/typesetting_marks.c src/paragraph_results.c src/typesetting_rows.c src/typesetting_window.c src/typesetting_run_text.c src/typesetting_shape.c src/typesetting_digits.c src/optical_kerning.c)
    add_library(litryn::typesetting ALIAS litryn_typesetting)
    target_link_libraries(litryn_typesetting PUBLIC litryn::core PRIVATE litryn_utf8proc litryn_sheenbidi)
    litryn_configure_target(litryn_typesetting)
endif()

if(LITRYN_BUILD_LINEBREAK)
    add_library(litryn_linebreak STATIC src/linebreak.c src/line_dictionary.c)
    add_library(litryn::linebreak ALIAS litryn_linebreak)
    target_link_libraries(litryn_linebreak PUBLIC litryn::typesetting PRIVATE litryn_libunibreak)
    litryn_configure_target(litryn_linebreak)
endif()

if(LITRYN_BUILD_HYPHENATION)
    add_library(litryn_hyphenation STATIC src/hyphenation.c src/paragraph_key.c)
    add_library(litryn::hyphenation ALIAS litryn_hyphenation)
    target_link_libraries(litryn_hyphenation PUBLIC litryn::linebreak)
    litryn_configure_target(litryn_hyphenation)
endif()

if(LITRYN_BUILD_HYPHENATION_LIANG)
    add_library(litryn_hyphenation_liang STATIC src/hyphenation_liang.c)
    add_library(litryn::hyphenation_liang ALIAS litryn_hyphenation_liang)
    target_link_libraries(litryn_hyphenation_liang PUBLIC litryn::hyphenation)
    litryn_configure_target(litryn_hyphenation_liang)
endif()

if(LITRYN_BUILD_LINEFLOW)
    add_library(litryn_lineflow STATIC src/page_geometry.c src/lineflow.c src/lineflow_internal.c)
    add_library(litryn::lineflow ALIAS litryn_lineflow)
    target_link_libraries(litryn_lineflow PUBLIC litryn::linebreak)
    litryn_configure_target(litryn_lineflow)
endif()

if(LITRYN_BUILD_LINE_RECONSTRUCT)
    add_library(litryn_line_reconstruct STATIC src/line_reconstruct.c)
    add_library(litryn::line_reconstruct ALIAS litryn_line_reconstruct)
    target_link_libraries(litryn_line_reconstruct PUBLIC litryn::lineflow)
    litryn_configure_target(litryn_line_reconstruct)
endif()

if(LITRYN_BUILD_LINE_DISCRETIONARY)
    add_library(litryn_line_discretionary STATIC src/line_discretionary.c)
    add_library(litryn::line_discretionary ALIAS litryn_line_discretionary)
    target_link_libraries(litryn_line_discretionary PUBLIC litryn::lineflow PRIVATE litryn_utf8proc)
    litryn_configure_target(litryn_line_discretionary)
endif()

if(LITRYN_BUILD_LINE_COMPOSE)
    add_library(litryn_line_compose STATIC src/line_compose.c src/line_compose_internal.c)
    add_library(litryn::line_compose ALIAS litryn_line_compose)
    target_link_libraries(litryn_line_compose PUBLIC litryn::line_reconstruct litryn::line_discretionary)
    litryn_configure_target(litryn_line_compose)
endif()
if(LITRYN_BUILD_JUSTIFICATION)
    add_library(litryn_justification STATIC src/justification.c src/line_records.c src/justification_internal.c src/fragment_measure.c)
    add_library(litryn::justification ALIAS litryn_justification)
    target_link_libraries(litryn_justification PUBLIC litryn::line_compose)
    litryn_configure_target(litryn_justification)
endif()

if(LITRYN_BUILD_FONT_EXPANSION)
    add_library(litryn_font_expansion STATIC src/font_expansion.c src/font_expansion_internal.c)
    add_library(litryn::font_expansion ALIAS litryn_font_expansion)
    target_link_libraries(litryn_font_expansion PUBLIC litryn::justification)
    litryn_configure_target(litryn_font_expansion)
endif()

if(LITRYN_BUILD_TRACKING)
    add_library(litryn_tracking STATIC src/tracking.c)
    add_library(litryn::tracking ALIAS litryn_tracking)
    target_include_directories(litryn_tracking PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(litryn_tracking PUBLIC litryn::font_expansion)
    litryn_configure_target(litryn_tracking)
endif()

if(LITRYN_BUILD_LINE_GEOMETRY)
    add_library(litryn_line_geometry STATIC src/line_geometry.c)
    add_library(litryn::line_geometry ALIAS litryn_line_geometry)
    target_link_libraries(litryn_line_geometry PUBLIC litryn::margin_protrusion)
    litryn_configure_target(litryn_line_geometry)
endif()
if(LITRYN_BUILD_BLOCK_LAYOUT)
    add_library(litryn_block_layout STATIC src/block_layout.c)
    add_library(litryn::block_layout ALIAS litryn_block_layout)
    target_link_libraries(litryn_block_layout PUBLIC litryn::line_geometry)
    litryn_configure_target(litryn_block_layout)
endif()
if(LITRYN_BUILD_GLYPH_GEOMETRY)
    add_library(litryn_glyph_geometry STATIC src/glyph_geometry.c src/glyph_order.c src/glyph_inputs.c src/glyph_origins.c src/run_record.c src/run_rules.c src/font_resources.c)
    add_library(litryn::glyph_geometry ALIAS litryn_glyph_geometry)
    target_link_libraries(litryn_glyph_geometry PUBLIC litryn::pagination)
    litryn_configure_target(litryn_glyph_geometry)
endif()
if(LITRYN_BUILD_PAGINATION)
    add_library(litryn_pagination STATIC src/pagination.c src/pagination_flow.c)
    add_library(litryn::pagination ALIAS litryn_pagination)
    target_link_libraries(litryn_pagination PUBLIC litryn::block_layout)
    litryn_configure_target(litryn_pagination)
endif()

if(LITRYN_BUILD_MARGIN_PROTRUSION)
    add_library(litryn_margin_protrusion STATIC src/margin_protrusion.c)
    add_library(litryn::margin_protrusion ALIAS litryn_margin_protrusion)
    target_link_libraries(litryn_margin_protrusion PUBLIC litryn::tracking)
    litryn_configure_target(litryn_margin_protrusion)
endif()

if(LITRYN_BUILD_PARAGRAPH_OPTIMIZER)
    add_library(litryn_paragraph_optimizer STATIC src/paragraph_optimizer.c src/paragraph_optimizer_internal.c src/paragraph_candidates.c src/paragraph_balance.c src/paragraph_replay.c src/paragraph_plan_output.c src/paragraph_plan_read.c src/paragraph_plan_stage.c src/paragraph_regions.c src/paragraph_tables.c src/paragraph_region_store.c src/paragraph_bands.c src/paragraph_notes.c src/paragraph_note_measurements.c src/note_areas.c src/paragraph_score.c src/paragraph_search_oracle.c src/paragraph_optimizer_fast.c src/paragraph_spacing.c src/paragraph_reuse.c src/paragraph_starts.c src/paragraph_objects.c src/paragraph_objects_walk.c src/paragraph_walk.c src/paragraph_record.c src/paragraph_resume.c)
    add_library(litryn::paragraph_optimizer ALIAS litryn_paragraph_optimizer)
    target_link_libraries(litryn_paragraph_optimizer PUBLIC litryn::hyphenation litryn::tracking)
    litryn_configure_target(litryn_paragraph_optimizer)
endif()

if(LITRYN_BUILD_HARFBUZZ_ADAPTER)
    add_library(litryn_typesetting_harfbuzz STATIC src/typesetting_harfbuzz.c)
    add_library(litryn::typesetting_harfbuzz ALIAS litryn_typesetting_harfbuzz)
    target_link_libraries(litryn_typesetting_harfbuzz PUBLIC litryn::typesetting PRIVATE litryn_harfbuzz_dependency)
    litryn_configure_target(litryn_typesetting_harfbuzz)
endif()

if(LITRYN_BUILD_TESTS OR LITRYN_BUILD_BENCHMARKS)
    target_compile_definitions(litryn_core PRIVATE LITRYN_ENABLE_SOURCE_METRICS=1)
endif()
