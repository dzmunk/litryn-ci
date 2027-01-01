/* Checks and fixtures the native scene check headers share: limits, PDF, composed scenes. */
#ifndef LITRYN_NATIVE_SCENE_SHARED_CHECKS_H
#define LITRYN_NATIVE_SCENE_SHARED_CHECKS_H
#include "page_body_bytes.h"

static litryn_native_scene_limits scene_limits(void)
{
    return (litryn_native_scene_limits){
        .records = 2000000,
        .visits = 64000000,
        .storage_bytes = 96000000,
        .inspection = {2000000, 96000000, 2000000, 1000, 200000, false, false, 0},
        .edit = {10000, 400000, 200000, 64000000, 2000000, 64000000, 10000, 10000, 10000, false,
                 false}};
}

/* The scene's run holding line `line`. */
static const litryn_native_scene_run *scene_run(const litryn_native_scene_view *v, size_t line)
{
    size_t hint = 0;
    return litryn_native_scene_run_at(v->runs, v->run_count, line, &hint);
}

static size_t scene_occurrences(const litryn_vector *svg, const char *needle)
{
    const size_t length = strlen(needle);
    size_t count = 0;
    for (size_t i = 0; i + length <= svg->length; ++i)
    {
        count += !memcmp((const unsigned char *)svg->data + i, needle, length);
    }
    return count;
}

/* A scene's PDF as its checks read it: made compressed (the default), its streams inflated by
 * core's inflater (pdf_streams.h), and held to the same scene made uncompressed, object by
 * object. Failure leaves *out and *work as they were. */
static litryn_result scene_pdf(const litryn_native_scene *scene, litryn_allocator allocator,
                               litryn_text_svg_limits limits, litryn_vector *out,
                               litryn_text_svg_work *work)
{
    litryn_vector packed;
    litryn_text_svg_work done;
    const litryn_result r = litryn_native_scene_pdf(scene, allocator, limits, &packed, &done);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_vector plain, expanded;
    litryn_text_svg_work plain_work;
    limits.uncompressed = true;
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), limits, &plain, &plain_work) ==
          LITRYN_OK);
    CHECK(pdf_streams_same(&packed, &plain));
    CHECK(pdf_streams_expand(packed.data, packed.length, &expanded));
    CHECK(packed.length <= plain.length);
    litryn_vector_destroy(&plain);
    litryn_vector_destroy(&packed);
    *out = expanded;
    *work = done;
    return LITRYN_OK;
}

static bool scene_pdf_checks(const litryn_native_scene *scene, const char *prefix,
                             const char *label, size_t pages, size_t images, size_t masks)
{
    test_allocator_state memory = {0};
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_pdf(scene, test_allocator_make(&memory), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    const size_t sites = memory.attempts;
    CHECK(pdf.length > 100 && !memcmp(pdf.data, "%PDF-1.7\n", 9));
    litryn_vector objects;
    CHECK(pdf_streams_expand(pdf.data, pdf.length, &objects));
    CHECK(scene_occurrences(&objects, "/Type /Page ") == pages);
    CHECK(scene_occurrences(&objects, "/SMask ") == masks);
    CHECK(scene_occurrences(&objects, "/Subtype /Image ") == images + masks);
    CHECK(scene_occurrences(&objects, "/TrimBox [") == pages &&
          scene_occurrences(&objects, "/BleedBox [") == pages);
    pdf_streams_file structure;
    CHECK(scene_occurrences(&pdf, "startxref\n") == 1 && scene_occurrences(&pdf, "%%EOF\n") == 1 &&
          pdf_streams_structure(pdf.data, pdf.length, &structure));
    CHECK(!scene_occurrences(&objects, "/JavaScript") &&
          !scene_occurrences(&objects, "/CreationDate"));
    litryn_vector_destroy(&objects);
    litryn_vector repeat;
    litryn_text_svg_work repeated;
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &repeat,
                                  &repeated) == LITRYN_OK);
    CHECK(repeat.length == pdf.length && !memcmp(repeat.data, pdf.data, pdf.length));
    litryn_vector_destroy(&repeat);
    const size_t live = memory.live_count;
    for (size_t i = 1; i <= sites; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_vector sentinel = pdf;
        litryn_text_svg_work observed = {.glyphs = 937};
        CHECK(litryn_native_scene_pdf(scene, test_allocator_make(&memory), svg_limits(), &sentinel,
                                      &observed) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(sentinel.data == pdf.data && sentinel.length == pdf.length &&
              observed.glyphs == 937 && memory.live_count == live && !memory.metadata_error);
        memory.fail_on_attempt = 0;
    }
    litryn_text_svg_limits tight = svg_limits();
    tight.output_bytes = pdf.length - 1;
    litryn_vector sentinel = pdf;
    litryn_text_svg_work observed = {.glyphs = 937};
    CHECK(litryn_native_scene_pdf(scene, test_allocator_make(&memory), tight, &sentinel,
                                  &observed) == LITRYN_ERROR_LIMIT);
    CHECK(sentinel.data == pdf.data && observed.glyphs == 937 && memory.live_count == live);
    /* Storage one byte short of the writer's peak (its plans, fonts and order among it) refuses
     * as a limit, with nothing written. */
    tight = svg_limits();
    tight.storage_bytes = work.peak_bytes - 1;
    CHECK(litryn_native_scene_pdf(scene, test_allocator_make(&memory), tight, &sentinel,
                                  &observed) == LITRYN_ERROR_LIMIT);
    CHECK(sentinel.data == pdf.data && observed.glyphs == 937 && memory.live_count == live);
    for (size_t page = 0; page < pages; ++page)
    {
        litryn_vector svg = {0};
        size_t before = memory.attempts;
        CHECK(litryn_native_scene_svg_page(scene, test_allocator_make(&memory), page, svg_limits(),
                                           &svg, &observed) == LITRYN_OK);
        size_t svg_sites = memory.attempts - before;
        CHECK(svg.length > 80 && !memcmp(svg.data, "<svg xmlns=", 11));
        CHECK(scene_occurrences(&svg, "<defs>") == 1 && !scene_occurrences(&svg, "<section"));
        const size_t svg_live = memory.live_count;
        for (size_t i = 1; i <= svg_sites; ++i)
        {
            memory.fail_on_attempt = memory.attempts + i;
            sentinel = svg;
            observed.glyphs = 937;
            CHECK(litryn_native_scene_svg_page(scene, test_allocator_make(&memory), page,
                                               svg_limits(), &sentinel,
                                               &observed) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(sentinel.data == svg.data && observed.glyphs == 937 &&
                  memory.live_count == svg_live && !memory.metadata_error);
            memory.fail_on_attempt = 0;
        }
        tight = svg_limits();
        tight.output_bytes = svg.length - 1;
        CHECK(litryn_native_scene_svg_page(scene, test_allocator_make(&memory), page, tight,
                                           &sentinel, &observed) == LITRYN_ERROR_LIMIT);
        CHECK(sentinel.data == svg.data && observed.glyphs == 937 && memory.live_count == svg_live);
        if (prefix)
        {
            char name[2048];
            int n = snprintf(name, sizeof(name), "%s-%s-%zu.svg", prefix, label, page + 1);
            CHECK(n > 0 && (size_t)n < sizeof(name));
            FILE *file = fopen(name, "wb");
            CHECK(file);
            CHECK(fwrite(svg.data, 1, svg.length, file) == svg.length && fclose(file) == 0);
        }
        litryn_vector_destroy(&svg);
    }
    CHECK(litryn_native_scene_svg_page(scene, test_allocator_make(&memory), pages, svg_limits(),
                                       &sentinel, &observed) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_native_scene_svg_page(scene, test_allocator_make(&memory), SIZE_MAX, svg_limits(),
                                       &sentinel, &observed) == LITRYN_ERROR_INVALID_ARGUMENT);
    if (prefix)
    {
        char name[2048];
        int n = snprintf(name, sizeof(name), "%s-%s.pdf", prefix, label);
        CHECK(n > 0 && (size_t)n < sizeof(name));
        FILE *file = fopen(name, "wb");
        CHECK(file);
        CHECK(fwrite(pdf.data, 1, pdf.length, file) == pdf.length && fclose(file) == 0);
        litryn_vector svg;
        CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &observed) ==
              LITRYN_OK);
        n = snprintf(name, sizeof(name), "%s-%s.html", prefix, label);
        CHECK(n > 0 && (size_t)n < sizeof(name));
        file = fopen(name, "wb");
        CHECK(file);
        CHECK(fwrite(svg.data, 1, svg.length, file) == svg.length && fclose(file) == 0);
        litryn_vector_destroy(&svg);
    }
    litryn_vector_destroy(&pdf);
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("native PDF %s: %zu pages, %zu images, deterministic bytes, %zu allocation refusals\n",
           label, pages, images, sites);
    return true;
}

static bool edges_page_svg(litryn_font_opentype *fonts, const char *source, litryn_vector *svg,
                           litryn_native_publication **kept, litryn_publishing **graph_out,
                           fixture *f);

/* One story captured from source, or its refusal (report). */
static bool split_capture(litryn_font_opentype *fonts, const char *text, fixture *f,
                          litryn_publishing_report *graph, litryn_document_report *document,
                          litryn_native_presentation *p, litryn_native_report *report,
                          litryn_result *result)
{
    CHECK(create(f, text, 0));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f->source, source_id,
                                            f->authored, NULL, NULL, graph) == LITRYN_OK &&
          graph->result);
    litryn_document_request request = document_request(f);
    request.document.publishing = graph->result;
    const litryn_result evaluated =
        litryn_document_evaluate(litryn_allocator_system(), &request, document);
    if (evaluated != LITRYN_OK)
        fprintf(stderr, "split document %d\n%s\n", (int)evaluated, text);
    CHECK(evaluated == LITRYN_OK);
    if (!document->result)
        fprintf(stderr, "split document outcome %d at %zu\n%s\n", (int)document->outcome,
                document->origin.start, text);
    CHECK(document->result);
    const litryn_live_native_policy policy = {.fonts = fonts,
                                              .hyphenation = TEST_HYPHENATION,
                                              .publishing = graph->result,
                                              .direct_story = true};
    *p = (litryn_native_presentation){0};
    *result = story_capture(
        litryn_allocator_system(), document->result, f->source, f->syntax, f->authored, 91, &policy,
        (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000}, p, report);
    return true;
}

/* A paragraph that cannot take its lanes or span stands in set without them (LANGUAGE "Problems
 * and their stand-ins"): `text` composes, listing one problem `hint` at the paragraph's text
 * (`at`), and its display equals that of `plain`, the source with the option not written, which
 * lists none. With LITRYN_PUBLISHING_HINT_NONE neither does `text`. */
static bool stands_in_plain(litryn_font_opentype *fonts, const char *text, const char *plain,
                            litryn_publishing_hint hint, const char *at)
{
    fixture f[2];
    litryn_publishing_report graph[2];
    litryn_document_report document[2];
    litryn_native_presentation p[2];
    litryn_native_report report[2];
    litryn_result result[2];
    CHECK(
        split_capture(fonts, text, &f[0], &graph[0], &document[0], &p[0], &report[0], &result[0]));
    CHECK(
        split_capture(fonts, plain, &f[1], &graph[1], &document[1], &p[1], &report[1], &result[1]));
    const size_t where = at ? (size_t)(strstr(text, at) - text) : 0;
    const size_t problems = hint == LITRYN_PUBLISHING_HINT_NONE ? 0 : 1;
    const litryn_publishing_problem *problem = p[0].stand_ins.data;
    if (result[0] != LITRYN_OK || p[0].stand_ins.length != problems)
        fprintf(stderr, "stand-in: %d, %zu problems, hint %d refusal %d plain %d\n%s\n",
                (int)result[0], p[0].stand_ins.length, (int)report[0].hint,
                (int)report[0].layout.refusal, (int)result[1], text);
    CHECK(result[0] == LITRYN_OK && result[1] == LITRYN_OK && p[0].stand_ins.length == problems &&
          !p[1].stand_ins.length);
    CHECK(!problems ||
          (problem->hint == hint && problem->outcome == LITRYN_PUBLISHING_UNSUPPORTED &&
           problem->origin.start <= where &&
           where < problem->origin.start + problem->origin.length));
    bool equal = false;
    CHECK(litryn_text_display_equal(litryn_render_frame_display(p[0].frame),
                                    litryn_render_frame_display(p[1].frame), &equal) == LITRYN_OK &&
          equal);
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_native_presentation_destroy(&p[i]);
        litryn_document_destroy(document[i].result);
        litryn_publishing_report_destroy(&graph[i]);
        destroy(&f[i]);
    }
    return true;
}

/* The graph of a source whose images all name one file, which the project holds. */
static bool image_graph(const fixture *f, const char *path, const unsigned char *bytes,
                        size_t length, litryn_publishing_report *graph)
{
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, path, bytes, length) == LITRYN_OK);
    const litryn_result built = litryn_publishing_build_libraries(
        litryn_allocator_system(), f->source, source_id, f->authored, NULL, bank, graph);
    litryn_library_bank_destroy(bank);
    CHECK(built == LITRYN_OK && graph->result);
    return true;
}

#if LITRYN_NATIVE_RASTER
/* Independent 2x2 RGBA corners: red/255, green/128, blue/64, yellow/0.
 * Original generated fixture, not a copy of the provider under test. */
static const unsigned char alpha_png[] = {
    137, 80,  78, 71,  13,  10, 26,  10,  0,   0,   0,   13, 73,  72,  68,  82,  0,
    0,   0,   2,  0,   0,   0,  2,   8,   6,   0,   0,   0,  114, 182, 13,  36,  0,
    0,   0,   25, 73,  68,  65, 84,  120, 156, 5,   193, 1,  1,   0,   0,   8,   195,
    32,  162, 61, 154, 205, 39, 136, 228, 208, 138, 7,   62, 26,  6,   187, 186, 239,
    228, 135, 0,  0,   0,   0,  73,  69,  78,  68,  174, 66, 96,  130};
#endif

/* Live and peak bytes through one allocator: what a paint really held. */
typedef struct counting_allocator
{
    size_t live, peak;
} counting_allocator;

static void *counting_allocate(void *user, size_t size, size_t alignment)
{
    counting_allocator *c = user;
    void *memory = NULL;
    if (litryn_allocate(litryn_allocator_system(), size, alignment, &memory) != LITRYN_OK)
    {
        return NULL;
    }
    c->live += size;
    c->peak = c->live > c->peak ? c->live : c->peak;
    return memory;
}

static void counting_release(void *user, void *memory, size_t size, size_t alignment)
{
    counting_allocator *c = user;
    if (memory)
    {
        c->live -= size;
        litryn_deallocate(litryn_allocator_system(), memory, size, alignment);
    }
}

typedef struct composed
{
    fixture f;
    litryn_publishing_report graph;
    litryn_native_publication *publication;
    litryn_native_scene_effects effects; /* Set before creating: kept shadows and glows. */
    /* Set before creating: who answers its queries; the counter its records are numbered by, one
     * for all that are compared, or NULL; and that its images name images/one.png, which it holds
     * then. */
    litryn_publication_queries queries;
    litryn_record_ids *ids;
    bool pictured;
    litryn_raster_image *picture;
} composed;

static bool composed_build(composed *c, const char *source, litryn_font_opentype *fonts,
                           litryn_allocator graph_allocator, bool required)
{
    CHECK(create(&c->f, source, 0));
    if (c->pictured)
    {
        CHECK(image_graph(&c->f, "images/one.png", test_png_bytes, sizeof(test_png_bytes),
                          &c->graph));
#if LITRYN_NATIVE_RASTER
        CHECK(litryn_raster_image_create(
                  litryn_allocator_system(), test_png_bytes, sizeof(test_png_bytes),
                  (litryn_raster_limits){
                      .encoded_bytes = 4096, .pixels = 64, .memory_bytes = 1048576, .dimension = 8},
                  test_png_digest, &c->picture, NULL) == LITRYN_OK);
#endif
    }
    else
    {
        CHECK(litryn_publishing_build_libraries(graph_allocator, c->f.source, source_id,
                                                c->f.authored, NULL, NULL,
                                                &c->graph) == LITRYN_OK &&
              c->graph.result);
    }
    litryn_native_publication_request q = {.document = document_request(&c->f),
                                           .syntax = c->f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 113,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024,
                                           .effects = c->effects,
                                           .ids = c->ids,
                                           .resources = c->picture ? &c->picture : NULL,
                                           .resource_count = c->picture ? 1 : 0};
    q.document.document.publishing = c->graph.result;
    q.scene.queries = c->queries;
    litryn_native_publication_report report;
    const litryn_result r =
        litryn_native_publication_create(litryn_allocator_system(), &q, &c->publication, &report);
    CHECK(r == LITRYN_OK || (!required && r == LITRYN_ERROR_OUT_OF_MEMORY));
    if (r != LITRYN_OK)
    {
        litryn_publishing_report_destroy(&c->graph);
        destroy(&c->f);
        return false;
    }
    CHECK(!scene_faults(source, litryn_native_publication_scene(c->publication), c->graph.result));
    return true;
}

static bool composed_create(composed *c, const char *source, litryn_font_opentype *fonts,
                            litryn_allocator graph_allocator)
{
    return composed_build(c, source, fonts, graph_allocator, true);
}

static void composed_destroy(composed *c)
{
    litryn_native_publication_destroy(c->publication);
#if LITRYN_NATIVE_RASTER
    litryn_raster_image_destroy(c->picture);
#endif
    litryn_publishing_report_destroy(&c->graph);
    destroy(&c->f);
}

#define COMPOSED_HEAD \
    "\\style(basic, font-family:\"Tinos\",font-size:12pt, " \
    "align:start)\n\\document(style: basic)\n"

/* One composed document's SVG, PDF and facts, for comparing builds byte for byte. */
static void shade_outputs(const composed *c, litryn_vector out[3])
{
    const litryn_native_scene *scene = litryn_native_publication_scene(c->publication);
    litryn_text_svg_work work;
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &out[0], &work) == LITRYN_OK);
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &out[1], &work) == LITRYN_OK);
    CHECK(litryn_native_scene_facts(scene, c->f.source, c->f.authored, c->graph.result,
                                    litryn_allocator_system(), 64000000, &out[2]) == LITRYN_OK);
}

/* The first page's SVG of a source, painted through a native publication. */
static bool edges_page_svg(litryn_font_opentype *fonts, const char *source, litryn_vector *svg,
                           litryn_native_publication **kept, litryn_publishing **graph_out,
                           fixture *f)
{
    CHECK(create(f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f->source, source_id,
                                            f->authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_native_publication_request q = {.document = document_request(f),
                                           .syntax = f->syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 115,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    const litryn_result made =
        litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report);
    if (made != LITRYN_OK)
        fprintf(stderr, "DEBUGPUB r=%d phase=%d hint=%d layout_phase=%d refusal=%d\n", (int)made,
                (int)report.native.phase, (int)report.native.hint, (int)report.native.layout.phase,
                (int)report.native.layout.refusal);
    CHECK(made == LITRYN_OK);
    CHECK(!scene_faults(source, litryn_native_publication_scene(publication), graph.result));
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg_page(litryn_native_publication_scene(publication),
                                       litryn_allocator_system(), 0, svg_limits(), svg,
                                       &work) == LITRYN_OK);
    *kept = publication;
    *graph_out = graph.result;
    return true;
}

typedef struct standing_lines
{
    const char *source;
    size_t lines;
    long long tops[16]; /* Each placed line's, in quarters of an inch; below zero: any. */
} standing_lines;

/* The first story's lines stand where each case says. */
static bool lines_stand(litryn_font_opentype *fonts, const char *name, const standing_lines *cases,
                        size_t count)
{
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    for (size_t k = 0; k < count; ++k)
    {
        fixture f;
        litryn_vector svg;
        litryn_native_publication *publication = NULL;
        litryn_publishing *graph = NULL;
        CHECK(edges_page_svg(fonts, cases[k].source, &svg, &publication, &graph, &f));
        const litryn_native_presentation *child = NULL;
        CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication), 0, &child) ==
                  LITRYN_OK &&
              child);
        litryn_text_display_view v;
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK);
        bool same = v.line_count == cases[k].lines;
        for (size_t i = 0; same && i < v.line_count; ++i)
        {
            same = cases[k].tops[i] < 0 ||
                   litryn_text_display_line_placed(&v, i)->block_start == cases[k].tops[i] * in / 4;
        }
        if (!same)
        {
            fprintf(stderr, "%s, case %zu: %zu lines\n", name, k, v.line_count);
            for (size_t i = 0; i < v.line_count; ++i)
                fprintf(stderr, "  line %zu top %g\n", i,
                        4.0 * (double)litryn_text_display_line_placed(&v, i)->block_start /
                            (double)in);
        }
        CHECK(same);
        litryn_vector_destroy(&svg);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
    return true;
}

#endif
