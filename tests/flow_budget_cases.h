#include "native_publication.h"

/* The whole document's painted bytes for equality with the reference search. */
static bool flow_budget_svg(const litryn_native_publication *publication, litryn_vector *out)
{
    litryn_text_svg_work work;
    litryn_text_svg_limits limits = svg_limits();
    limits.faces = 5; /* Tinos and the maths face. */
    CHECK(litryn_native_scene_svg(litryn_native_publication_scene(publication),
                                  litryn_allocator_system(), limits, out, &work) == LITRYN_OK);
    return true;
}

/* The complete traversal, without allowance, must paint identical bytes. Sizing
 * resolves counts with the same control so both stages are independently checked. */
static bool flow_budget_reference(const litryn_native_publication_request *base,
                                  const litryn_native_flow_report *sized, const fixture *f,
                                  const litryn_publishing *graph,
                                  const litryn_native_publication *publication, bool *equal,
                                  size_t used[4])
{
    litryn_native_publication_request request = *base;
    request.reference_search = true;
    request.document.document.publishing = graph;
    litryn_native_flow_report flow = {0};
    CHECK(litryn_native_publication_flow(litryn_allocator_system(), &request, &flow) == LITRYN_OK &&
          flow.outcome == LITRYN_NATIVE_FLOW_READY && flow.count == sized->count &&
          (!flow.count || !memcmp(flow.counts, sized->counts, flow.count * sizeof(unsigned))));
    const litryn_publishing_occurrences counts = {.counts = flow.counts, .count = flow.count};
    litryn_publishing_report resolved = {0};
    CHECK(litryn_publishing_build_resolved(litryn_allocator_system(), f->source, source_id,
                                           f->authored, &counts, &resolved) == LITRYN_OK &&
          resolved.result);
    request.document.document.publishing = resolved.result;
    litryn_native_publication *reference = NULL;
    litryn_native_publication_report report = {0};
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &request, &reference,
                                           &report) == LITRYN_OK);
    litryn_vector a;
    litryn_vector z;
    CHECK(flow_budget_svg(publication, &a) && flow_budget_svg(reference, &z));
    *equal = a.length == z.length && !memcmp(a.data, z.data, a.length);
    memcpy(used, report.search_used, sizeof(report.search_used));
    litryn_vector_destroy(&a);
    litryn_vector_destroy(&z);
    litryn_native_publication_destroy(reference);
    litryn_publishing_destroy(resolved.result);
    litryn_native_flow_report_release(&flow);
    return true;
}

/* Explicitly evaluate a trusted fixture through the two independent bounded
 * producer stages, and compare a composed result with the reference search. This
 * is an operational capacity witness, not an editor mode. */
static bool flow_budget_file(const char *path)
{
    FILE *file = fopen(path, "rb");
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
    CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                  &graph) == LITRYN_OK &&
          graph.result);
    test_allocator_state font_memory = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&font_memory, &fonts, 0));
    if (strstr(text, "\\(") || strstr(text, "\\equation"))
    {
        /* As the compiler adds the release's maths face to a document holding maths. */
        litryn_vector math;
        CHECK(read_fixture(LITRYN_TEST_ROOT "/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                           &math));
        litryn_font_opentype *with = NULL;
        CHECK(litryn_font_opentype_with_math(
                  test_allocator_make(&font_memory),
                  litryn_font_resources_namespace(litryn_font_opentype_resources(fonts)), fonts,
                  (litryn_font_resource){.bytes = math.data, .length = math.length},
                  &with) == LITRYN_OK);
        litryn_vector_destroy(&math);
        litryn_font_opentype_destroy(fonts);
        fonts = with;
    }
    const litryn_live_policy policy = litryn_live_default_policy();
    const litryn_native_capture_limits capture = litryn_native_capture_default_limits();
    litryn_native_publication_request request = {.document = document_request(&f),
                                                 .syntax = f.syntax,
                                                 .publication = 1,
                                                 .fonts = fonts,
                                                 .projection = policy.projection,
                                                 .capture = capture,
                                                 .scene = {.records = 2000000,
                                                           .visits = 64000000,
                                                           .storage_bytes = 96000000,
                                                           .inspection = capture.inspection,
                                                           .edit = capture.edit},
                                                 .storage_bytes = policy.storage_bytes};
    request.document.limits = policy.document.limits;
    request.document.baseline = policy.document.baseline;
    request.document.baseline.font_family = "Tinos";
    request.document.baseline.font_family_length = 5;
    request.document.document.publishing = graph.result;
    litryn_native_flow_report flow = {0};
    const litryn_result sizing =
        litryn_native_publication_flow(litryn_allocator_system(), &request, &flow);
    litryn_result final = LITRYN_OK;
    litryn_publishing_report resolved = {0};
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report = {0};
    size_t pages = 0;
    const bool attempted = sizing == LITRYN_OK && flow.outcome == LITRYN_NATIVE_FLOW_READY;
    if (attempted)
    {
        const litryn_publishing_occurrences counts = {.counts = flow.counts, .count = flow.count};
        CHECK(litryn_publishing_build_resolved(litryn_allocator_system(), f.source, source_id,
                                               f.authored, &counts, &resolved) == LITRYN_OK &&
              resolved.result);
        litryn_publishing_view view;
        CHECK(litryn_publishing_get(resolved.result, &view) == LITRYN_OK);
        pages = view.page_count;
        request.document.document.publishing = resolved.result;
        final = litryn_native_publication_create(litryn_allocator_system(), &request, &publication,
                                                 &report);
    }
    bool reference_equal = false;
    size_t reference_used[4] = {0};
    if (attempted && final == LITRYN_OK)
    {
        CHECK(flow_budget_reference(&request, &flow, &f, graph.result, publication,
                                    &reference_equal, reference_used));
    }
    printf("{\"bytes\":%zu,\"sizing\":{\"status\":%u,\"outcome\":%u,\"passes\":%zu,\"used\":[%zu,%"
           "zu,%zu,%zu],\"exhausted\":%u},"
           "\"final\":{\"attempted\":%s,\"status\":%u,\"used\":[%zu,%zu,%zu,%zu],\"exhausted\":%u},"
           "\"pages\":%zu,\"lines\":%zu,\"reference\":{\"equal\":%s,\"used\":[%zu,%zu,%zu,%zu]}}\n",
           length, (unsigned)sizing, (unsigned)flow.outcome, flow.passes, flow.search_used[0],
           flow.search_used[1], flow.search_used[2], flow.search_used[3], flow.search_exhausted,
           attempted ? "true" : "false", (unsigned) final, report.search_used[0],
           report.search_used[1], report.search_used[2], report.search_used[3],
           report.search_exhausted, pages, report.total.layout.selected_lines,
           reference_equal ? "true" : "false", reference_used[0], reference_used[1],
           reference_used[2], reference_used[3]);
    litryn_native_flow_report_release(&flow);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(resolved.result);
    litryn_publishing_destroy(graph.result);
    litryn_font_opentype_destroy(fonts);
    destroy(&f);
    litryn_deallocate(litryn_allocator_system(), text, capacity, 1);
    CHECK(!font_memory.live_count && !font_memory.metadata_error);
    return true;
}
