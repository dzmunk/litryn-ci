#include "native_publication.h"
#include "page_body_bytes.h"

/* The whole document's painted bytes for equality with the reference search. */
static bool flow_capacity_svg(const litryn_native_publication *publication, litryn_vector *out)
{
    litryn_text_svg_work work;
    litryn_text_svg_limits limits = svg_limits();
    limits.faces = 5; /* Tinos and the maths face. */
    CHECK(scene_svg(litryn_native_publication_scene(publication), litryn_allocator_system(), limits,
                    out, &work) == LITRYN_OK);
    return true;
}

/* The complete traversal must paint identical bytes. Sizing resolves counts with the same
 * control so both stages are independently checked. */
static bool flow_capacity_reference(const litryn_native_publication_request *base,
                                    const litryn_native_flow_report *sized, const fixture *f,
                                    const litryn_publishing *graph,
                                    const litryn_native_publication *publication, bool *equal,
                                    size_t *edges)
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
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f->source, source_id,
                                            f->authored, &counts, NULL, &resolved) == LITRYN_OK &&
          resolved.result);
    request.document.document.publishing = resolved.result;
    litryn_native_publication *reference = NULL;
    litryn_native_publication_report report = {0};
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &request, &reference,
                                           &report) == LITRYN_OK);
    litryn_vector a;
    litryn_vector z;
    CHECK(flow_capacity_svg(publication, &a) && flow_capacity_svg(reference, &z));
    *equal = a.length == z.length && !memcmp(a.data, z.data, a.length);
    *edges = report.total.layout.optimizer_edges;
    litryn_vector_destroy(&a);
    litryn_vector_destroy(&z);
    litryn_native_publication_destroy(reference);
    litryn_publishing_report_destroy(&resolved);
    litryn_native_flow_report_release(&flow);
    return true;
}

/* The request that sizes a fixture's flows on its minimum graph. */
static litryn_native_publication_request flow_request(const fixture *f,
                                                      const litryn_publishing *graph,
                                                      litryn_font_opentype *fonts,
                                                      litryn_u64 identity)
{
    const litryn_live_policy policy = litryn_live_default_policy();
    const litryn_native_capture_limits capture = litryn_native_capture_default_limits();
    static litryn_record_ids ids; /* One session's. */
    litryn_native_publication_request request = {.document = document_request(f),
                                                 .syntax = f->syntax,
                                                 .publication = identity,
                                                 .fonts = fonts,
                                                 .hyphenation = TEST_HYPHENATION,
                                                 .projection = policy.projection,
                                                 .capture = capture,
                                                 .scene = {.records = 2000000,
                                                           .visits = 64000000,
                                                           .storage_bytes = 96000000,
                                                           .inspection = capture.inspection,
                                                           .edit = capture.edit},
                                                 .storage_bytes = policy.storage_bytes,
                                                 .ids = &ids};
    request.document.limits = policy.document.limits;
    request.document.baseline = policy.document.baseline;
    request.document.baseline.font_family = "Tinos";
    request.document.baseline.font_family_length = 5;
    request.document.document.publishing = graph;
    return request;
}

/* A paginated publication of trusted text, its pages counted by the flow, as the compiler makes it.
 */
typedef struct paged_publication
{
    fixture f;
    litryn_publishing_report graph, resolved;
    litryn_native_flow_report flow;
    litryn_native_publication *publication;
} paged_publication;

static bool paged_publication_create(const char *text, litryn_font_opentype *fonts,
                                     litryn_u64 identity, paged_publication *out)
{
    *out = (paged_publication){0};
    CHECK(create(&out->f, text, 0));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), out->f.source, source_id,
                                            out->f.authored, NULL, NULL,
                                            &out->graph) == LITRYN_OK &&
          out->graph.result);
    litryn_native_publication_request request =
        flow_request(&out->f, out->graph.result, fonts, identity);
    CHECK(litryn_native_publication_flow(litryn_allocator_system(), &request, &out->flow) ==
              LITRYN_OK &&
          out->flow.outcome == LITRYN_NATIVE_FLOW_READY);
    const litryn_publishing_occurrences counts = {.counts = out->flow.counts,
                                                  .count = out->flow.count,
                                                  .after = out->flow.after,
                                                  .after_count = out->flow.after_count,
                                                  .marks = out->flow.marks.marks,
                                                  .mark_count = out->flow.marks.count};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), out->f.source, source_id,
                                            out->f.authored, &counts, NULL,
                                            &out->resolved) == LITRYN_OK &&
          out->resolved.result);
    request.document.document.publishing = out->resolved.result;
    litryn_native_publication_report report = {0};
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &request, &out->publication,
                                           &report) == LITRYN_OK);
    return true;
}

static void paged_publication_destroy(paged_publication *p)
{
    litryn_native_publication_destroy(p->publication);
    litryn_native_flow_report_release(&p->flow);
    litryn_publishing_report_destroy(&p->resolved);
    litryn_publishing_report_destroy(&p->graph);
    destroy(&p->f);
}

/* The occurrence holding the last line before each insertion, across two flows.
 * A collected note follows its collection site, even when its mark precedes a page. */
static bool written_page_positions(litryn_font_opentype *fonts)
{
    const char text[] =
        "\\paginate(one){\\page(front){}\n\nFirst.\\endnote{Note.}\n\n\\break(page)\n"
        "Second.\n\n\\page(a){}\n\n\\spread{\\page(l)\n\\page(r)}\n\n"
        "\\break(page)\n\\endnotes\n\n\\page(b){}}\n"
        "\\paginate(two){Start.\n\n\\page(c){}\n\n\\break(page)\nEnd.\n\n\\page(d){}}\n";
    const unsigned after[] = {1, 2, 2, 2, 3, 1, 2};
    paged_publication p;
    CHECK(paged_publication_create(text, fonts, 1, &p));
    CHECK(p.flow.count == 2 && p.flow.counts[0] == 3 && p.flow.counts[1] == 2);
    CHECK(p.flow.after_count == sizeof(after) / sizeof(*after));
    for (size_t i = 0; i < p.flow.after_count; ++i)
    {
        CHECK(p.flow.after[i] == after[i]);
    }
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(p.resolved.result, &view) == LITRYN_OK);
    CHECK(litryn_native_publication_flow_exact(p.publication, &view, &p.flow));
    paged_publication_destroy(&p);
    return true;
}

#define KEPT(line) "\\block(kept){" line "}\n\n"
#define NINE_KEPT \
    KEPT("1") KEPT("2") KEPT("3") KEPT("4") KEPT("5") KEPT("6") KEPT("7") KEPT("8") "9"

/* A flow has the pages its text needs wherever a sizing pass left off. The first pass here has
 * seventeen pages, eight lines and a half high, of which `before` hold a line and end in a break.
 */
static bool flows_are_sized_whole(litryn_font_opentype *fonts)
{
    static const struct
    {
        const char *name, *text;
        unsigned note; /* The lines of the footnote whose mark comes before `text`. */
        unsigned before, pages;
    } cases[] = {
        /* Page 16 is a left one: page 17 stays blank, the last the first pass has. */
        {"a break to a left page over the last page tried", "Here.\n\n\\break(left)\n\nAfter.", 0,
         15, 18},
        {"one to a right page after it", "Here.\n\n\\break(right)\n\nAfter.", 0, 16, 19},
        /* A mark's line, a line's space and six of the note's lines, then the space and seven. */
        {"a note that fills the last page tried", ".\n\nAfter.", 13, 15, 18},
        {"one that leaves a line's room there", ".\n\nAfter.", 12, 15, 17},
        /* The second pass has 34 pages, and places the mark's line alone like the first. */
        {"a note that fills every page of two passes", ".\n\nAfter.", 6 + 34 * 7, 0, 36},
        /* Nine lines that keep together fit no page: from the top of the next one their last keep
         * gives way. */
        {"text that fits no page after the first", "Here.\n\n" NINE_KEPT, 0, 0, 3},
        {"the same after the last page tried", "Here.\n\n" NINE_KEPT, 0, 16, 19},
        {"the same past it", "Here.\n\n" NINE_KEPT, 0, 20, 23},
    };

    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        char text[8192];
        size_t used = (size_t)snprintf(
            text, sizeof(text),
            "\\document(binding: left, width: 3in, height: 1.5625in, margin: 0.25in, style: body)\n"
            "\\style(body, font-family: \"Tinos\", font-size: 8pt, leading: 0.125in)\n"
            "\\style(note, for: \\footnote, font-size: 7pt, leading: 0.125in)\n"
            "\\style(kept, keep-with-next: 1)\n"
            "\\paginate(t, footnote-rule: none, footnote-space: 0.125in){\n");
        for (unsigned page = 0; page < cases[k].before; ++page)
        {
            used += (size_t)snprintf(text + used, sizeof(text) - used,
                                     "Page %u.\n\n\\break(page)\n\n", page + 1);
        }
        for (unsigned line = 0; line < cases[k].note; ++line)
        {
            used += (size_t)snprintf(text + used, sizeof(text) - used, "%s%u%s",
                                     line ? "\\newline()" : "Here\\footnote{", line + 1,
                                     line + 1 < cases[k].note ? "" : "}");
        }
        used += (size_t)snprintf(text + used, sizeof(text) - used, "%s\n}\n", cases[k].text);
        CHECK(used < sizeof(text));
        fixture f;
        CHECK(create(&f, text, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        const litryn_native_publication_request request = flow_request(&f, graph.result, fonts, 1);
        litryn_native_flow_report flow = {0};
        CHECK(litryn_native_publication_flow(litryn_allocator_system(), &request, &flow) ==
                  LITRYN_OK &&
              flow.count == 1);
        const bool whole = flow.outcome == LITRYN_NATIVE_FLOW_READY;
        if (!whole || flow.counts[0] != cases[k].pages)
        {
            fprintf(stderr, "%s: %u pages, not %u, outcome %u\n", cases[k].name, flow.counts[0],
                    cases[k].pages, (unsigned)flow.outcome);
        }
        CHECK(whole && flow.counts[0] == cases[k].pages);
        litryn_native_flow_report_release(&flow);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    return true;
}

#undef NINE_KEPT
#undef KEPT

/* Retention memory that is overwritten as it is freed: a read of a unit freed under a live output
 * sees the poison, sanitizer or not. */
static void *poisoned_allocate(void *user, size_t size, size_t alignment)
{
    const litryn_allocator *system = user;
    void *memory = NULL;
    return litryn_allocate(*system, size, alignment, &memory) == LITRYN_OK ? memory : NULL;
}

static void poisoned_deallocate(void *user, void *memory, size_t size, size_t alignment)
{
    const litryn_allocator *system = user;
    memset(memory, 0xdd, size);
    litryn_deallocate(*system, memory, size, alignment);
}

/* A sections output outlives a later update of the retention it was serialized with, as the
 * worker's output its next prepare. Serialized again, it refers to its reused pages' retained
 * units; another publication's pages, none the same, then update the retention, which drops every
 * unit those pages were retained as. The output holds a reference to each, and reads the same,
 * after the retention is gone too. (A complete output attaches no retention.) */
static bool retained_output_outlives(litryn_font_opentype *fonts)
{
    char first[8192] = "\\paginate(article){";
    char other[8192] = "\\paginate(article){";
    for (int k = 0; k < 72; ++k)
    {
        char paragraph[160];
        snprintf(paragraph, sizeof(paragraph),
                 "Paragraph %d tells the tide went out farther than anyone could see.%s", k,
                 k < 71 ? "\n\n" : "}\n");
        strcat(first, paragraph);
        snprintf(paragraph, sizeof(paragraph),
                 "Another %d says the boats waited on the sand until it came back.%s", k,
                 k < 71 ? "\n\n" : "}\n");
        strcat(other, paragraph);
    }
    paged_publication a;
    paged_publication b;
    CHECK(paged_publication_create(first, fonts, 1, &a) &&
          paged_publication_create(other, fonts, 2, &b));
    const litryn_allocator system = litryn_allocator_system();
    const litryn_allocator poisoned = {(void *)&system, poisoned_allocate, poisoned_deallocate};
    litryn_publication_retention *retention = NULL;
    CHECK(litryn_publication_retention_create(poisoned, &retention) == LITRYN_OK);
    litryn_native_report report = {0};
    litryn_native_publication_retain(a.publication, retention, LITRYN_PUBLICATION_REUSE_ON);
    for (unsigned again = 0; again < 2; ++again)
    {
        CHECK(litryn_native_publication_serialize(a.publication, true, 16000000, NULL, SIZE_MAX,
                                                  &report, NULL) == LITRYN_OK);
    }
    size_t paint = 0;
    size_t packet = 0;
    litryn_publication_retention_reused(retention, &paint, &packet);
    CHECK(paint > 1); /* The output refers to its pages' retained paint. */
    const size_t pages = paint;
    litryn_vector before;
    litryn_vector after;
    CHECK(publication_whole(a.publication, &before));
    litryn_native_publication_retain(b.publication, retention, LITRYN_PUBLICATION_REUSE_ON);
    CHECK(litryn_native_publication_serialize(b.publication, true, 16000000, NULL, SIZE_MAX,
                                              &report, NULL) == LITRYN_OK);
    litryn_publication_retention_reused(retention, &paint, &packet);
    CHECK(!paint);
    CHECK(publication_whole(a.publication, &after));
    CHECK(after.length == before.length && !memcmp(after.data, before.data, before.length));
    litryn_vector_destroy(&after);
    litryn_native_publication_retain(a.publication, NULL, LITRYN_PUBLICATION_REUSE_OFF);
    litryn_native_publication_retain(b.publication, NULL, LITRYN_PUBLICATION_REUSE_OFF);
    litryn_publication_retention_destroy(retention);
    CHECK(publication_whole(a.publication, &after));
    CHECK(after.length == before.length && !memcmp(after.data, before.data, before.length));
    litryn_vector_destroy(&after);
    litryn_vector_destroy(&before);
    paged_publication_destroy(&b);
    paged_publication_destroy(&a);
    printf("retained output: %zu pages' retained units outlive the retention's next update and "
           "the retention\n",
           pages);
    return true;
}

/* Explicitly evaluate a trusted fixture through the two independent producer stages, and
 * compare a composed result with the reference search. This is an operational capacity
 * witness, not an editor mode. */
static bool flow_capacity_file(const char *path)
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
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    test_allocator_state font_memory = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&font_memory, &fonts, 0));
    if (strstr(text, "\\(") || strstr(text, "\\equation"))
    {
        /* As the compiler has the release's maths face beside the default family in a document
         * holding maths. */
        litryn_vector math;
        CHECK(read_fixture(
            LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf", &math));
        litryn_font_opentype *with = NULL;
        litryn_font_opentype_face faces[5];
        CHECK(litryn_font_opentype_count(fonts) == 4);
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(litryn_font_opentype_face_at(fonts, i, &faces[i]) == LITRYN_OK);
        }
        faces[4] =
            (litryn_font_opentype_face){.family = LITRYN_MATH_RELEASE_FAMILY,
                                        .family_length = sizeof(LITRYN_MATH_RELEASE_FAMILY) - 1,
                                        .weight = LITRYN_TYPOGRAPHY_NORMAL_WEIGHT,
                                        .style = LITRYN_TYPOGRAPHY_NORMAL_STYLE,
                                        .file = {.bytes = math.data, .length = math.length},
                                        .role = LITRYN_FONT_OPENTYPE_MATHS};
        CHECK(litryn_font_opentype_create_faces(
                  test_allocator_make(&font_memory),
                  litryn_font_resources_namespace(litryn_font_opentype_resources(fonts)), faces, 5,
                  (litryn_font_resource_limits){8, 64000000, 128000000}, &with) == LITRYN_OK);
        litryn_vector_destroy(&math);
        litryn_font_opentype_destroy(fonts);
        fonts = with;
    }
    litryn_native_publication_request request = flow_request(&f, graph.result, fonts, 1);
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
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, &counts, NULL,
                                                &resolved) == LITRYN_OK &&
              resolved.result);
        litryn_publishing_view view;
        CHECK(litryn_publishing_get(resolved.result, &view) == LITRYN_OK);
        pages = view.page_count;
        request.document.document.publishing = resolved.result;
        final = litryn_native_publication_create(litryn_allocator_system(), &request, &publication,
                                                 &report);
    }
    bool reference_equal = false;
    size_t reference_edges = 0;
    if (attempted && final == LITRYN_OK)
    {
        CHECK(flow_capacity_reference(&request, &flow, &f, graph.result, publication,
                                      &reference_equal, &reference_edges));
    }
    printf("{\"bytes\":%zu,\"sizing\":{\"status\":%u,\"outcome\":%u,\"passes\":%zu,"
           "\"edges\":%zu},\"final\":{\"attempted\":%s,\"status\":%u,\"edges\":%zu},"
           "\"pages\":%zu,\"lines\":%zu,\"reference\":{\"equal\":%s,\"edges\":%zu}}\n",
           length, (unsigned)sizing, (unsigned)flow.outcome, flow.passes,
           flow.search.optimizer_edges, attempted ? "true" : "false", (unsigned) final,
           report.total.layout.optimizer_edges, pages, report.total.layout.selected_lines,
           reference_equal ? "true" : "false", reference_edges);
    litryn_native_flow_report_release(&flow);
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&resolved);
    litryn_publishing_report_destroy(&graph);
    litryn_font_opentype_destroy(fonts);
    destroy(&f);
    litryn_deallocate(litryn_allocator_system(), text, capacity, 1);
    CHECK(!font_memory.live_count && !font_memory.metadata_error);
    return true;
}
