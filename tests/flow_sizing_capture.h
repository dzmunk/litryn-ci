/* Tells the layout to stop where its lines stand, as a sizing pass does. */
static litryn_result sizing_placed(void *user, const litryn_text_layout_report *layout,
                                   const litryn_text_layout_placed *placement,
                                   struct litryn_native_layout_inputs *inputs, bool *go_on)
{
    size_t *lines = user;
    *lines = placement->flow->placed_lines == layout->placed_lines && inputs
                 ? placement->lines->line_count
                 : 0;
    *go_on = false;
    return LITRYN_OK;
}

/* A sizing pass takes only the layout report, and nothing is drawn for it. Its layout, search work
 * and placement must equal those of the complete capture of the same story. */
static bool sizing_capture_layout(void)
{
    FILE *file = fopen(LITRYN_TEST_ROOT "/tests/fixtures/flow/uniform-report.litryn", "rb");
    CHECK(file);
    char *text = NULL;
    const size_t capacity = 1048577;
    CHECK(litryn_allocate(litryn_allocator_system(), capacity, 1, (void **)&text) == LITRYN_OK);
    const size_t length = fread(text, 1, capacity, file);
    const bool valid = !ferror(file) && length < capacity && !memchr(text, 0, length);
    CHECK(fclose(file) == 0 && valid);
    text[length] = 0;
    fixture f;
    CHECK(create(&f, text, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK);
    CHECK(view.sequence_count == 1);
    const size_t story = view.sequences[0].story;
    test_allocator_state font_memory = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&font_memory, &fonts, 0));
    const litryn_live_policy live = litryn_live_default_policy();
    litryn_document_request request = document_request(&f);
    request.limits = live.document.limits;
    request.baseline = live.document.baseline;
    request.baseline.font_family = "Tinos";
    request.baseline.font_family_length = 5;
    request.document.publishing = graph.result;
    request.document.story = story;
    litryn_document_report document = {0};
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &document) == LITRYN_OK &&
          document.outcome == LITRYN_DOCUMENT_EVALUATED);
    litryn_text_layout_report layouts[2] = {0};
    for (size_t sizing = 0; sizing < 2; ++sizing)
    {
        const litryn_native_capture_limits capture = litryn_native_capture_default_limits();
        size_t lines = 0;
        const litryn_live_native_policy policy = {.fonts = fonts,
                                                  .hyphenation = TEST_HYPHENATION,
                                                  .publishing = graph.result,
                                                  .story = story,
                                                  .direct_story = true,
                                                  .placed = sizing ? sizing_placed : NULL,
                                                  .placed_user = &lines,
                                                  .capture_limits = &capture};
        litryn_native_presentation child = {0};
        litryn_native_report report = {0};
        CHECK(litryn_native_presentation_capture(litryn_allocator_system(), document.result,
                                                 f.source, f.syntax, f.authored, 1, &policy,
                                                 live.projection, &child, &report) ==
              (sizing ? LITRYN_ERROR_LIMIT : LITRYN_OK));
        CHECK(sizing ? !child.frame && !child.inspection && !report.layout.display &&
                           report.layout.placement_stopped && lines == report.layout.selected_lines
                     : child.frame && child.inspection && report.phase == LITRYN_NATIVE_READY);
        layouts[sizing] = sizing ? report.layout : child.layout;
        litryn_native_presentation_destroy(&child);
    }
    const litryn_text_layout_report *a = &layouts[0], *b = &layouts[1];
    CHECK(a->selected_lines > 40 && a->selected_lines == b->selected_lines);
    CHECK(a->placed_lines == b->placed_lines && a->last_frame == b->last_frame &&
          a->overset == b->overset && a->total_overflow == b->total_overflow);
    CHECK(a->adjusted_spaces == b->adjusted_spaces && a->optimized == b->optimized &&
          a->unavailable_policy == b->unavailable_policy);
    CHECK(a->optimizer_states == b->optimizer_states && a->optimizer_edges == b->optimizer_edges);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    litryn_font_opentype_destroy(fonts);
    destroy(&f);
    litryn_deallocate(litryn_allocator_system(), text, capacity, 1);
    CHECK(!font_memory.live_count && !font_memory.metadata_error);
    puts("PASS sizing capture equals complete capture layout and search work");
    return true;
}
