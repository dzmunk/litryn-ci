/* The native scene's paint and HTML, and the publication producer's packets and outputs. */
#ifndef LITRYN_NATIVE_SCENE_PUBLICATION_CHECKS_H
#define LITRYN_NATIVE_SCENE_PUBLICATION_CHECKS_H

/* A publication's pages as the editor's document shows them, each in its section, and how many
 * glyphs they list to be defined. */
typedef struct painted_sections
{
    litryn_vector bytes;
    litryn_u64 resources;
    size_t listed;
} painted_sections;

static litryn_result section_painted(void *user, const litryn_text_svg_painted_page *painted)
{
    painted_sections *out = user;
    out->listed += painted->glyph_count;
    litryn_result r = litryn_text_svg_page_open(&out->bytes, painted->page, out->resources, NULL,
                                                painted->frames, painted->frames_length);
    r = r == LITRYN_OK ? litryn_vector_append(&out->bytes, painted->paint, painted->paint_length)
                       : r;
    return r == LITRYN_OK ? litryn_text_svg_page_close(&out->bytes, false) : r;
}

/* Paints them; a failure leaves *out and *work as they were. */
static litryn_result sections_paint(litryn_allocator a, const litryn_text_svg_publication *given,
                                    painted_sections *out, litryn_text_svg_work *work)
{
    static const size_t numbers[] = {0, 1};
    litryn_text_display_view shown;
    painted_sections made = {0};
    litryn_result r = given->page_count == 2 ? litryn_text_display_get(given->texts[0], &shown)
                                             : LITRYN_ERROR_INVALID_ARGUMENT;
    r = r == LITRYN_OK ? litryn_vector_init(&made.bytes, a, 1, 1) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    made.resources = shown.resource_namespace;
    litryn_text_svg_paging paging = {.numbers = numbers, .page = section_painted, .user = &made};
    r = litryn_text_svg_publication_pages(a, given, svg_limits(), work, &paging);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&made.bytes);
        return r;
    }
    *out = made;
    return LITRYN_OK;
}

static bool scene_paint_checks(const litryn_native_scene *scene,
                               const litryn_native_presentation children[4])
{
    litryn_native_scene_view scene_view;
    CHECK(litryn_native_scene_get(scene, &scene_view) == LITRYN_OK && scene_view.line_count == 4);
    test_allocator_state memory = {0};
    litryn_vector svg;
    litryn_text_svg_work work;
    const size_t start = memory.attempts;
    CHECK(scene_svg(scene, test_allocator_make(&memory), svg_limits(), &svg, &work) == LITRYN_OK);
    const size_t sites = memory.attempts - start;
    CHECK(scene_occurrences(&svg, "<section data-page=") == 2 &&
          scene_occurrences(&svg, "<defs>") == 1 &&
          scene_occurrences(&svg, "class=\"paper\"") == 2);

    /* Expected absolute fields come from the child displays; the SVG tuple is relative to
     * the smallest line, cluster and logical start of its frame's draws on its page. */
    enum
    {
        EXPECTED_DRAWS = 512
    };

    static struct
    {
        size_t at, page, line, cluster, logical, length;
        unsigned paint;
        char rest[384];
    } expected_draws[EXPECTED_DRAWS];

    size_t at = 0, glyphs = 0;
    const char marker[] = "data-draw=\"";
    const char section[] = "<section data-page=";
    for (size_t i = 0; i < scene_view.line_count; ++i)
    {
        const litryn_native_scene_run *run = scene_run(&scene_view, i);
        const litryn_native_scene_ref owner = litryn_native_scene_run_line(run, i);
        litryn_text_display_view child;
        CHECK(litryn_text_display_get(litryn_render_frame_display(children[owner.story].frame),
                                      &child) == LITRYN_OK);
        const litryn_glyph_geometry_line line = litryn_text_display_line_at(&child, owner.local);
        const size_t run_cluster =
            litryn_text_display_line_at(&child, run->owner.local).first_cluster;
        for (size_t k = 0; k < line.glyph_count; ++k)
        {
            const litryn_text_draw d_record =
                litryn_text_display_draw_at(&child, line.first_glyph + k);
            const litryn_text_draw *d = &d_record;
            const litryn_glyph_geometry_glyph *g = &d->geometry;
            const litryn_text_display_cluster c_record =
                litryn_text_display_cluster_at(&child, g->cluster);
            const litryn_text_display_cluster *c = &c_record;
            while (at + sizeof(marker) - 1 <= svg.length &&
                   memcmp((unsigned char *)svg.data + at, marker, sizeof(marker) - 1))
            {
                ++at;
            }
            CHECK(at + sizeof(marker) - 1 <= svg.length && glyphs < EXPECTED_DRAWS);
            at += sizeof(marker) - 1;
            size_t page = 0;
            for (size_t j = 0; j + sizeof(section) - 1 <= at; ++j)
            {
                page += !memcmp((unsigned char *)svg.data + j, section, sizeof(section) - 1);
            }
            expected_draws[glyphs].at = at;
            expected_draws[glyphs].page = page;
            expected_draws[glyphs].line = i;
            expected_draws[glyphs].paint = run->paint;
            expected_draws[glyphs].cluster = run->first_cluster + g->cluster - run_cluster;
            expected_draws[glyphs].logical = c->logical_start;
            expected_draws[glyphs].length = c->logical_length;
            const int n =
                snprintf(expected_draws[glyphs].rest, sizeof(expected_draws[glyphs].rest),
                         " %" PRIu64 " %" PRIu32 " %" PRId64 " %" PRId64 " %" PRId64 " %" PRIu64
                         " %" PRIu64 " %" PRIu32 " %" PRIu64 " %" PRIu64,
                         g->face.value, g->glyph, g->inline_origin, g->block_origin,
                         litryn_text_display_style_at(&child, d->style).materialized_size,
                         litryn_text_display_style_at(&child, d->style).size.absolute.numerator,
                         litryn_text_display_style_at(&child, d->style).size.absolute.denominator,
                         litryn_text_display_style_at(&child, d->style).units_per_em,
                         g->horizontal_scale_numerator, g->horizontal_scale_denominator);
            CHECK(n > 0 && (size_t)n < sizeof(expected_draws[glyphs].rest));
            ++glyphs;
        }
    }
    for (size_t a = 0; a < glyphs; ++a)
    {
        size_t bases[3] = {SIZE_MAX, SIZE_MAX, SIZE_MAX};
        for (size_t b = 0; b < glyphs; ++b)
        {
            if (expected_draws[b].page != expected_draws[a].page ||
                expected_draws[b].paint != expected_draws[a].paint)
                continue;
            bases[0] = expected_draws[b].line < bases[0] ? expected_draws[b].line : bases[0];
            bases[1] = expected_draws[b].cluster < bases[1] ? expected_draws[b].cluster : bases[1];
            bases[2] = expected_draws[b].logical < bases[2] ? expected_draws[b].logical : bases[2];
        }
        char tuple[512];
        const int m = snprintf(tuple, sizeof(tuple), "3 %zu%s %zu %zu %zu\"",
                               expected_draws[a].line - bases[0], expected_draws[a].rest,
                               expected_draws[a].cluster - bases[1],
                               expected_draws[a].logical - bases[2], expected_draws[a].length);
        CHECK(m > 0 && (size_t)m < sizeof(tuple) &&
              (size_t)m <= svg.length - expected_draws[a].at &&
              !memcmp((unsigned char *)svg.data + expected_draws[a].at, tuple, (size_t)m));
    }
    CHECK(scene_occurrences(&svg, marker) == glyphs && work.glyphs == glyphs);
    /* Independently group the child draws by page and frame. The blank
     * frame on page two supplies neither a draw nor a rule. */
    CHECK(scene_occurrences(&svg, " data-frames=") == 2);
    for (size_t first = 0; first < glyphs;)
    {
        char runs[128] = " data-frames=\"";
        size_t used = strlen(runs);
        const size_t page_number = expected_draws[first].page;
        do
        {
            const unsigned id = expected_draws[first].paint;
            size_t end = first + 1;
            while (end < glyphs && expected_draws[end].page == page_number &&
                   expected_draws[end].paint == id)
            {
                ++end;
            }
            const bool more = end < glyphs && expected_draws[end].page == page_number;
            const int wrote = snprintf(runs + used, sizeof(runs) - used, "%u:%zu:0%c", id,
                                       end - first, more ? ' ' : '"');
            CHECK(wrote > 0 && (size_t)wrote < sizeof(runs) - used);
            used += (size_t)wrote;
            first = end;
        } while (first < glyphs && expected_draws[first].page == page_number);
        CHECK(scene_occurrences(&svg, runs) == 1);
    }
    CHECK(work.graphics == 4 && scene_occurrences(&svg, "data-graphic=") == 4);
    const char *paint = svg.data;
    /* Materialized positions/colors are literal independent expectations, not
     * re-encoded from the model under test. Zero-glyph blank frames do not drop
     * or reorder graphics; descending line endpoints remain descending. */
    CHECK(scene_occurrences(&svg, "data-graphic=\"1 0 0 2147483648 2147483648 19327352832 "
                                  "6442450944 0 255 128 0\" d=\"M 0.500000000 0.500000000 L "
                                  "4.500000000 0.500000000 L 4.500000000 1.500000000 L "
                                  "0.500000000 1.500000000 Z\" fill=\"#ff8000\"") == 1);
    CHECK(scene_occurrences(&svg, "data-graphic=\"1 1 1 17179869184 8589934592 8589934592 "
                                  "4294967296 268435456 0 64 255\" d=\"M 4.000000000 2.000000000 L "
                                  "2.000000000 1.000000000\" fill=\"none\" "
                                  "stroke=\"#0040ff\" stroke-width=\"0.062500000\"") == 1);
    size_t shape_at[4] = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    size_t line_at[4] = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    for (size_t i = 0; i + 22 < svg.length; ++i)
    {
        for (unsigned j = 0; j < 4; ++j)
        {
            char shape[32];
            snprintf(shape, sizeof(shape), "data-graphic=\"1 %u ", j);
            if (!memcmp(paint + i, shape, strlen(shape)))
            {
                shape_at[j] = i;
            }
        }
    }
    /* Each line's first draw is where the tuple check above found it. */
    for (size_t a = glyphs; a-- > 0;)
    {
        if (expected_draws[a].line < 4)
        {
            line_at[expected_draws[a].line] = expected_draws[a].at;
        }
    }
    CHECK(shape_at[0] < line_at[0] && line_at[0] < shape_at[1] && shape_at[1] < line_at[1]);
    CHECK(shape_at[2] < line_at[3] && line_at[3] < shape_at[3]);

    const size_t live = memory.live_count;
    for (size_t i = 1; i <= sites; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_vector output = svg;
        litryn_text_svg_work observed = {.glyphs = 937};
        CHECK(scene_svg(scene, test_allocator_make(&memory), svg_limits(), &output, &observed) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              output.data == svg.data && output.length == svg.length && observed.glyphs == 937 &&
              memory.live_count == live && !memory.metadata_error);
        memory.fail_on_attempt = 0;
    }
    const litryn_text_display *parts[4];
    litryn_text_svg_line order[4];
    for (size_t i = 0; i < 4; ++i)
    {
        parts[i] = litryn_render_frame_display(children[i].frame);
        const litryn_native_scene_run *run = scene_run(&scene_view, i);
        const litryn_native_scene_ref owner = litryn_native_scene_run_line(run, i);
        order[i] = (litryn_text_svg_line){.display = owner.story,
                                          .line = owner.local,
                                          .page = run->page,
                                          .paint = run->paint,
                                          .omitted = run->non_printing};
    }
    litryn_inspection_view inspected;
    litryn_inspection_work inspection_work;
    CHECK(litryn_native_inspection_get(scene_view.inspection, &inspected, &inspection_work) ==
              LITRYN_OK &&
          inspected.pages == 2);
    static const litryn_text_svg_page_extent trimmed[2];
    const litryn_text_svg_publication publication = {.pages = inspected.page_boxes,
                                                     .page_count = inspected.pages,
                                                     .texts = parts,
                                                     .text_count = 4,
                                                     .lines = order,
                                                     .line_count = 4,
                                                     .bleed = trimmed,
                                                     .records = 2000000};
    /* Output holds every line of its texts once, on its own page and in its page's order. */
    for (unsigned i = 0; i < 10; ++i)
    {
        litryn_vector output = svg;
        litryn_text_svg_work observed = {.glyphs = 937};
        litryn_text_svg_line bad[4];
        memcpy(bad, order, sizeof(bad));
        litryn_text_svg_publication wrong = publication;
        wrong.lines = bad;
        litryn_text_svg_limits limits = svg_limits();
        if (i == 0)
        {
            bad[3] = bad[0];
        }
        if (i == 1)
        {
            bad[0].display = 4;
        }
        if (i == 2)
        {
            bad[0].line = SIZE_MAX;
        }
        if (i == 3)
        {
            wrong.line_count = 3;
        }
        if (i == 4)
        {
            wrong.records = 4;
        }
        if (i == 5)
        {
            limits.storage_bytes = 64;
        }
        if (i == 6)
        {
            limits.output_bytes = 64;
        }
        if (i == 7)
        {
            const litryn_text_svg_line swap = bad[0];
            bad[0] = bad[3];
            bad[3] = swap;
        }
        /* A line on a page past the publication's last, and one on a page before its line's. */
        if (i == 8)
        {
            bad[3].page = wrong.page_count;
        }
        if (i == 9)
        {
            bad[3].page = 0;
        }
        CHECK(litryn_text_svg_publication_page(test_allocator_make(&memory), &wrong, 0, limits,
                                               &output, &observed) ==
                  (i >= 4 && i <= 6 ? LITRYN_ERROR_LIMIT : LITRYN_ERROR_INVALID_ARGUMENT) &&
              output.data == svg.data && observed.glyphs == 937 && memory.live_count == live &&
              !memory.metadata_error);
    }
    /* Positive native units can disappear in the backend's fixed nine-place
     * decimal paint. Refuse that derivation instead of emitting a zero stroke
     * that the closed browser consumer rejects later. No formatting change. */
    for (unsigned variant = 0; variant < 3; ++variant)
    {
        litryn_text_svg_graphic tiny = {.source = 0,
                                        .page = 0,
                                        .before_line = 0,
                                        .line = variant == 0,
                                        .left = 0,
                                        .top = 0,
                                        .right = LITRYN_LAYOUT_ONE_INCH,
                                        .bottom = LITRYN_LAYOUT_ONE_INCH,
                                        .stroke = variant == 0 ? 1 : 0,
                                        .rgb = {0, 0, 0}};
        if (variant == 1)
        {
            tiny.right = 1;
        }
        if (variant == 2)
        {
            tiny.bottom = 1;
        }
        painted_sections output = {.listed = 937};
        litryn_text_svg_work observed = {.glyphs = 937};
        litryn_text_svg_publication drawn = publication;
        drawn.graphics = &tiny;
        drawn.graphic_count = 1;
        const litryn_result result =
            sections_paint(test_allocator_make(&memory), &drawn, &output, &observed);
        if (result != LITRYN_ERROR_INVALID_ARGUMENT)
        {
            fprintf(stderr, "graphic decimal collapse variant%u returned%d\n", variant, result);
        }
        CHECK(result == LITRYN_ERROR_INVALID_ARGUMENT && output.listed == 937 &&
              observed.glyphs == 937 && memory.live_count == live && !memory.metadata_error);
    }
    const litryn_text_svg_graphic smallest = {.source = 0,
                                              .page = 0,
                                              .before_line = 0,
                                              .line = true,
                                              .right = LITRYN_LAYOUT_ONE_INCH,
                                              .stroke = 3,
                                              .rgb = {0, 0, 0}};
    painted_sections tiny_svg;
    litryn_text_svg_work tiny_work;
    litryn_text_svg_publication drawn = publication;
    drawn.graphics = &smallest;
    drawn.graphic_count = 1;
    CHECK(sections_paint(test_allocator_make(&memory), &drawn, &tiny_svg, &tiny_work) == LITRYN_OK);
    CHECK(scene_occurrences(&tiny_svg.bytes, "stroke-width=\"0.000000001\"") == 1);
    /* A frame's own paint is listed on its page's section, `paint:source` by the frame's paint
     * position, once for a source painted in several records (a box's edges), so Layers' Hide
     * takes it with the frame's text; nothing else changes. */
    {
        litryn_text_svg_graphic owned[3] = {smallest, smallest, smallest};
        owned[0].frame = owned[1].frame = 8;
        owned[0].source = owned[1].source = 3;
        owned[2].frame = 2;
        owned[2].source = 4;
        drawn.graphics = owned;
        drawn.graphic_count = 3;
        painted_sections listed;
        litryn_text_svg_work listed_work;
        CHECK(sections_paint(test_allocator_make(&memory), &drawn, &listed, &listed_work) ==
              LITRYN_OK);
        static const char pairs[] = " data-frame-paints=\"7:3 1:4\"";
        CHECK(scene_occurrences(&listed.bytes, pairs) == 1 &&
              scene_occurrences(&listed.bytes, "data-frame-paints") == 1);
        for (size_t k = 0; k < 3; ++k)
        {
            owned[k].frame = 0;
        }
        painted_sections plain;
        CHECK(sections_paint(test_allocator_make(&memory), &drawn, &plain, &listed_work) ==
              LITRYN_OK);
        CHECK(listed.bytes.length == plain.bytes.length + sizeof(pairs) - 1 &&
              scene_occurrences(&plain.bytes, "data-frame-paints") == 0);
        litryn_vector_destroy(&plain.bytes);
        litryn_vector_destroy(&listed.bytes);
    }
    litryn_vector_destroy(&tiny_svg.bytes);
    CHECK(memory.live_count == live && !memory.metadata_error);
    /* A publication of one text paints the pages that text is painted on alone, byte for byte,
     * their shells and decimal transforms included. */
    litryn_vector single;
    painted_sections collected;
    litryn_text_svg_work single_work, collected_work;
    const litryn_text_svg_line single_order[] = {{.line = 0, .page = 0, .paint = 7},
                                                 {.line = 1, .page = 1, .paint = 7}};
    litryn_text_svg_publication alone = publication;
    alone.text_count = 1;
    alone.lines = single_order;
    alone.line_count = 2;
    CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&memory), parts[0], svg_limits(),
                                           &single, &single_work, NULL, NULL) == LITRYN_OK);
    CHECK(sections_paint(test_allocator_make(&memory), &alone, &collected, &collected_work) ==
              LITRYN_OK &&
          single_work.glyphs == collected_work.glyphs);
    /* One display may be two texts, as copies of a header are: each paints its own lines. */
    {
        const litryn_text_display *twice[] = {parts[0], parts[0]};
        const litryn_text_svg_line both_order[] = {
            {.line = 0, .page = 0, .paint = 7},
            {.display = 1, .line = 0, .page = 0, .paint = 8},
            {.line = 1, .page = 1, .paint = 7},
            {.display = 1, .line = 1, .page = 1, .paint = 8}};
        litryn_text_svg_publication both = publication;
        both.texts = twice;
        both.text_count = 2;
        both.lines = both_order;
        painted_sections painted_twice;
        litryn_text_svg_work both_work;
        CHECK(sections_paint(test_allocator_make(&memory), &both, &painted_twice, &both_work) ==
                  LITRYN_OK &&
              both_work.glyphs == 2 * collected_work.glyphs &&
              painted_twice.listed == collected.listed);
        litryn_vector_destroy(&painted_twice.bytes);
    }
    /* The one difference is the section's frame runs: one run per page here, owned by the
     * position the caller gave, and together they count every glyph painted. */
    {
        static const char attribute[] = " data-frames=\"7:";
        const char *a = single.data, *b = collected.bytes.data;
        const char *const a_end = a + single.length, *const b_end = b + collected.bytes.length;
        /* Its outlines stand before its first page. */
        while (a < a_end && memcmp(a, section, sizeof(section) - 1))
        {
            ++a;
        }
        size_t runs = 0, painted = 0;
        for (;;)
        {
            /* A vector's bytes have no terminator: the search stays inside them. */
            const char *found = b;
            const size_t needle = sizeof(attribute) - 1;
            while (found + needle <= b_end && memcmp(found, attribute, needle))
            {
                ++found;
            }
            if (found + needle > b_end)
            {
                break;
            }
            const size_t same = (size_t)(found - b);
            CHECK(same <= (size_t)(a_end - a) && !memcmp(a, b, same));
            a += same;
            const char *digit = found + sizeof(attribute) - 1;
            size_t count = 0;
            for (; *digit >= '0' && *digit <= '9'; ++digit)
            {
                count = count * 10 + (size_t)(*digit - '0');
            }
            CHECK(*digit == ':');
            painted += count;
            b = strchr(digit, '"') + 1;
            ++runs;
        }
        CHECK(runs == 2 && painted == collected_work.glyphs);
        CHECK((size_t)(a_end - a) == (size_t)(b_end - b) && !memcmp(a, b, (size_t)(b_end - b)));
    }
    litryn_vector_destroy(&collected.bytes);
    litryn_vector_destroy(&single);
    litryn_vector_destroy(&svg);
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("scene SVG: complete two-page native tuple/resource oracle, a text's pages alone byte "
           "for byte, %zu allocation refusals\n",
           sites);
    return true;
}

static bool publication_output_checks(litryn_native_publication *publication,
                                      test_allocator_state *memory)
{
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_native_scene_view view;
    litryn_native_edit_view geometry;
    CHECK(litryn_native_scene_get(scene, &view) == LITRYN_OK &&
          litryn_native_edit_get(view.interaction, &geometry) == LITRYN_OK);
    litryn_authored_edit_post_selection post = {0};
    size_t selected = SIZE_MAX;
    size_t target = SIZE_MAX;
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_scene_ref owner;
        if (litryn_native_scene_stop(scene, view.identity, i, &owner) != LITRYN_OK)
        {
            continue;
        }
        size_t roundtrip = SIZE_MAX;
        CHECK(litryn_native_scene_locate_stop(scene, view.identity, owner, &roundtrip) ==
                  LITRYN_OK &&
              roundtrip == i);
        const litryn_native_presentation *child;
        CHECK(litryn_native_scene_child(scene, owner.story, &child) == LITRYN_OK);
        const litryn_native_edit_source own = test_stop_source(&child->interaction, owner.local);
        if (owner.story == 1 && selected == SIZE_MAX)
        {
            litryn_native_edit_stop stop;
            CHECK(litryn_native_edit_stop_get(view.interaction, view.identity, i, &stop) ==
                  LITRYN_OK);
            selected = i;
            target = stop.target;
            post = (litryn_authored_edit_post_selection){.source_id = {view.identity.source},
                                                         .revision = view.identity.revision,
                                                         .start = own.position,
                                                         .kind = LITRYN_AUTHORED_EDIT_POST_TEXT,
                                                         .start_affinity = own.affinity,
                                                         .end_affinity = own.affinity};
        }
    }
    CHECK(selected != SIZE_MAX);
    size_t unchanged = 123;
    litryn_inspection_identity stale = view.identity;
    ++stale.frame;
    CHECK(litryn_native_scene_locate_stop(scene, stale, (litryn_native_scene_ref){0, 0},
                                          &unchanged) != LITRYN_OK &&
          unchanged == 123);
    CHECK(litryn_native_scene_locate_stop(scene, view.identity, (litryn_native_scene_ref){128, 0},
                                          &unchanged) != LITRYN_OK &&
          unchanged == 123);
    CHECK(litryn_native_scene_locate_stop(scene, view.identity,
                                          (litryn_native_scene_ref){0, SIZE_MAX},
                                          &unchanged) != LITRYN_OK &&
          unchanged == 123);
    litryn_native_report report = {0};
    const size_t before = memory->attempts;
    CHECK(litryn_native_publication_serialize(publication, false, 16000000, &post, SIZE_MAX,
                                              &report, NULL) == LITRYN_OK &&
          report.phase == LITRYN_NATIVE_READY && report.packet_bytes && report.svg_bytes);
    const size_t sites = memory->attempts - before;
    /* The output refers to its svg and packet and to the buffers its writer filled: whole, it is
     * the one-buffer control's bytes. */
    const unsigned char *html;
    size_t length;
    litryn_vector copy;
    CHECK(litryn_native_publication_html(publication, &html, &length) == LITRYN_OK &&
          publication_whole(publication, &copy));
    const litryn_section_piece *pieces;
    size_t piece_count;
    size_t whole_length;
    CHECK(litryn_native_publication_pieces(publication, &pieces, &piece_count, &whole_length) ==
              LITRYN_OK &&
          piece_count >= 3 && whole_length == copy.length);
    char relocation[96];
    CHECK(snprintf(relocation, sizeof(relocation), "\"relocation\":[%zu,%zu]", target, selected) >
          0);
    CHECK(scene_occurrences(&copy, relocation) == 1 &&
          scene_occurrences(&copy, "{\"version\":8,") == 1 &&
          scene_occurrences(&copy, "\"source\":\"") == 1 &&
          scene_occurrences(&copy, "\"contexts\":[") == view.story_count);
    litryn_native_publication_one_buffer(publication, true);
    CHECK(litryn_native_publication_serialize(publication, false, 16000000, &post, SIZE_MAX,
                                              &report, NULL) == LITRYN_OK);
    CHECK(litryn_native_publication_pieces(publication, &pieces, &piece_count, &whole_length) ==
              LITRYN_OK &&
          !piece_count &&
          litryn_native_publication_html(publication, &html, &length) == LITRYN_OK &&
          length == copy.length && !memcmp(html, copy.data, length));
    litryn_native_publication_one_buffer(publication, false);
    CHECK(litryn_native_publication_serialize(publication, false, 16000000, &post, SIZE_MAX,
                                              &report, NULL) == LITRYN_OK &&
          litryn_native_publication_html(publication, &html, &length) == LITRYN_OK);
    const size_t live = memory->live_count;
    CHECK(litryn_native_publication_serialize(publication, false, copy.length - 1, &post, SIZE_MAX,
                                              &report, NULL) == LITRYN_ERROR_LIMIT);
    for (size_t i = 1; i <= sites; ++i)
    {
        memory->fail_on_attempt = memory->attempts + i;
        const litryn_result status = litryn_native_publication_serialize(
            publication, false, 16000000, &post, SIZE_MAX, &report, NULL);
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && memory->live_count == live &&
              !memory->metadata_error);
        const unsigned char *retained;
        size_t retained_length;
        litryn_vector kept;
        CHECK(
            litryn_native_publication_html(publication, &retained, &retained_length) == LITRYN_OK &&
            retained == html && retained_length == length && publication_whole(publication, &kept));
        CHECK(kept.length == copy.length && !memcmp(kept.data, copy.data, copy.length));
        litryn_vector_destroy(&kept);
        memory->fail_on_attempt = 0;
    }
    CHECK(litryn_native_publication_serialize(publication, false, 16000000, &post, SIZE_MAX,
                                              &report, NULL) == LITRYN_OK);
    litryn_vector again;
    CHECK(publication_whole(publication, &again));
    CHECK(again.length == copy.length && !memcmp(again.data, copy.data, copy.length));
    litryn_vector_destroy(&again);
    litryn_vector_destroy(&copy);
    ++post.revision;
    CHECK(litryn_native_publication_serialize(publication, true, 16000000, &post, SIZE_MAX, &report,
                                              NULL) == LITRYN_OK);
    CHECK(litryn_native_publication_html(publication, &html, &length) != LITRYN_OK);
    litryn_vector sections;
    CHECK(publication_whole(publication, &sections) && sections.length > 48 &&
          !memcmp(sections.data, "LITRYNU3", 8));
    CHECK(scene_occurrences(&sections, "\"relocation\":null") == 1 &&
          scene_occurrences(&sections, "{\"version\":8,") == 1 &&
          !scene_occurrences(&sections, "\"source\":\"") &&
          !scene_occurrences(&sections, "\"contexts\":[") &&
          !scene_occurrences(&sections, "\"components\":[") &&
          !scene_occurrences(&sections, "\"calls\":[") &&
          !scene_occurrences(&sections, "\"mappings\":["));
    litryn_vector_destroy(&sections);
    printf("publication output: fresh global relocation, stale refusal, exact full/sections, %zu "
           "allocation refusals\n",
           sites);
    return true;
}

static litryn_u64 facts_word(const unsigned char *bytes)
{
    litryn_u64 value = 0;
    for (unsigned i = 0; i < 8; ++i)
    {
        value |= (litryn_u64)bytes[i] << (8 * i);
    }
    return value;
}

static bool scene_facts_checks(const litryn_native_scene *scene,
                               const litryn_native_scene *independent,
                               const litryn_publishing *graph, const fixture *f)
{
    litryn_vector actual = {0}, reference = {0};
    test_allocator_state memory = {0};
    CHECK(litryn_native_scene_facts(scene, f->source, f->authored, graph,
                                    test_allocator_make(&memory), 16000000, &actual) == LITRYN_OK);
    CHECK(actual.length > 56 && !memcmp(actual.data, "LTF1LE\0\0", 8));
    /* Independently specified fixture cardinalities, including all four shapes. */
    const unsigned char header[56] = {'L', 'T', 'F', '1', 'L', 'E', 0, 0, 2, 0, 0, 0, 0, 0,
                                      0,   0,   4,   0,   0,   0,   0, 0, 0, 0, 4, 0, 0, 0,
                                      0,   0,   0,   0,   4,   0,   0, 0, 0, 0, 0, 0, 4, 0,
                                      0,   0,   0,   0,   0,   0,   4, 0, 0, 0, 0, 0, 0, 0};
    CHECK(!memcmp(actual.data, header, sizeof(header)));
    /* Independent resource/page witness, skipping the length-prefixed font
     * bytes only after checking them against the actual detached font owner. */
    const litryn_native_presentation *first_child;
    litryn_text_display_view first_display;
    CHECK(litryn_native_scene_child(scene, 0, &first_child) == LITRYN_OK);
    CHECK(litryn_text_display_get(litryn_render_frame_display(first_child->frame),
                                  &first_display) == LITRYN_OK);
    const unsigned char *encoded = actual.data;
    size_t offset = 56;
    for (size_t face = 1; face <= 4; ++face)
    {
        litryn_font_resource font;
        CHECK(litryn_font_resources_get(first_display.resources, first_display.resource_namespace,
                                        face, &font) == LITRYN_OK);
        CHECK(offset + 32 <= actual.length && facts_word(encoded + offset) == font.length);
        CHECK(facts_word(encoded + offset + 8) == 0 &&
              facts_word(encoded + offset + 16) == font.units_per_em);
        offset += 32;
        CHECK(font.length <= actual.length - offset &&
              !memcmp(encoded + offset, font.bytes, font.length));
        offset += font.length;
    }
    CHECK(offset + 10 + 144 + 80 <= actual.length);
    /* The page's id, then its width, height and bleed. */
    CHECK(facts_word(encoded + offset) == 2 && !memcmp(encoded + offset + 8, "p1", 2));
    offset += 10;
    CHECK(facts_word(encoded + offset) == 6 && facts_word(encoded + offset + 8) == 1);
    offset += 144;
    CHECK(facts_word(encoded + offset) == 6u * (litryn_u64)LITRYN_LAYOUT_ONE_INCH);
    CHECK(facts_word(encoded + offset + 8) == 8u * (litryn_u64)LITRYN_LAYOUT_ONE_INCH);
    CHECK(facts_word(encoded + offset + 16) == 0);

    CHECK(litryn_native_scene_facts(independent, f->source, f->authored, graph,
                                    litryn_allocator_system(), actual.length,
                                    &reference) == LITRYN_OK);
    CHECK(reference.length == actual.length && !memcmp(reference.data, actual.data, actual.length));
    const size_t sites = memory.attempts;
    for (size_t n = 0; n < sites; ++n)
    {
        test_allocator_state failing = {.fail_on_attempt = n + 1};
        litryn_vector retained = actual;
        CHECK(litryn_native_scene_facts(scene, f->source, f->authored, graph,
                                        test_allocator_make(&failing), actual.length,
                                        &retained) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(retained.data == actual.data && retained.length == actual.length);
        CHECK(failing.allocations == failing.deallocations);
    }
    litryn_vector retained = actual;
    CHECK(litryn_native_scene_facts(scene, f->source, f->authored, graph, litryn_allocator_system(),
                                    actual.length - 1, &retained) == LITRYN_ERROR_LIMIT);
    CHECK(retained.data == actual.data && retained.length == actual.length);
    CHECK(litryn_native_scene_facts(NULL, f->source, f->authored, graph, litryn_allocator_system(),
                                    16000000, &retained) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_vector_destroy(&reference);
    litryn_vector_destroy(&actual);
    CHECK(memory.allocations == memory.deallocations);
    puts("canonical facts: literal header, independent full scene, output quota and allocation "
         "atomicity");
    return true;
}

/* Cell `a` is `b`, its text's own, on the line, page and cluster where the scene shows it. */
static bool same_cell(const litryn_native_edit_cell *a, const litryn_native_edit_cell *b)
{
    return a->target == b->target && a->cluster == b->cluster && a->start == b->start &&
           a->navigation_group == b->navigation_group && a->left == b->left && a->top == b->top &&
           a->right == b->right && a->bottom == b->bottom && a->page == b->page &&
           a->line == b->line && a->length == b->length && a->kind == b->kind &&
           a->logical_before_word == b->logical_before_word &&
           a->logical_after_word == b->logical_after_word && a->units == b->units &&
           a->rtl == b->rtl && a->suppressed == b->suppressed &&
           a->singleton_right == b->singleton_right && a->bent == b->bent &&
           a->continuation == b->continuation && a->continued == b->continued &&
           a->opening == b->opening && a->joined_before == b->joined_before &&
           a->joined_after == b->joined_after;
}

static bool same_region(const litryn_inspection_region *a, const litryn_inspection_region *b)
{
    return a->left == b->left && a->top == b->top && a->right == b->right &&
           a->bottom == b->bottom && a->cluster == b->cluster && a->page == b->page &&
           a->line == b->line && a->contributor_count == b->contributor_count &&
           a->kind == b->kind && a->ordinary == b->ordinary &&
           a->layout_generated == b->layout_generated && a->direct_source == b->direct_source &&
           a->stands_in == b->stands_in && a->edit_state == b->edit_state &&
           a->edit_target == b->edit_target;
}

/* Cluster `own` of the text a run is of, as the scene numbers it (none: none). */
static size_t placed_cluster(const litryn_native_scene_run *run,
                             const litryn_native_presentation *text, size_t own)
{
    litryn_text_display_view shown;
    if (own == SIZE_MAX ||
        litryn_text_display_get(litryn_render_frame_display(text->frame), &shown) != LITRYN_OK)
    {
        return SIZE_MAX;
    }
    return run->first_cluster + own -
           litryn_text_display_line_at(&shown, run->owner.local).first_cluster;
}

/* What the scene's editing index and inspection hold where a host builds neither movement nor
 * points: its texts' own cells and regions, each once, line by line where their runs stand, a
 * text's targets, navigation groups and components numbered after those of the texts before it,
 * and each cell's stops found from the text and from the scene. `ordered`: the scene's cells stand
 * in target order, so none was read to make the index. */
static bool scene_holds_texts(const litryn_native_publication_request *q, size_t stories,
                              bool ordered)
{
    litryn_native_publication_request bare = *q;
    bare.capture.edit.without_movement = bare.capture.edit.without_points = true;
    bare.scene.edit.without_movement = bare.scene.edit.without_points = true;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &bare, &publication,
                                           &report) == LITRYN_OK);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_native_scene_view view;
    litryn_native_edit_view cells;
    litryn_inspection_view regions;
    litryn_inspection_work work;
    size_t targets[4], groups[4], components[4];
    CHECK(litryn_native_scene_get(scene, &view) == LITRYN_OK && view.story_count == stories &&
          stories <= sizeof(targets) / sizeof(*targets) &&
          litryn_native_edit_get(view.interaction, &cells) == LITRYN_OK && cells.count &&
          litryn_native_inspection_get(view.inspection, &regions, &work) == LITRYN_OK &&
          regions.region_count);
    CHECK((!ordered || !cells.checked_cells) && (stories != 2 || !regions.checked_regions));
    size_t cell_count = 0, region_count = 0;
    for (size_t i = 0, target = 0, group = 0, component = 0; i < stories; ++i)
    {
        const litryn_native_presentation *text;
        litryn_native_edit_view own_cells;
        litryn_inspection_view own;
        CHECK(litryn_native_scene_child(scene, i, &text) == LITRYN_OK &&
              litryn_native_edit_get(text->interaction.geometry, &own_cells) == LITRYN_OK &&
              litryn_native_inspection_get(text->inspection, &own, &work) == LITRYN_OK);
        targets[i] = target;
        groups[i] = group;
        components[i] = component;
        target += own.edit_target_count;
        group += litryn_forward_group_count(&text->edits);
        component += own.component_count;
        cell_count += own_cells.count;
        region_count += own.region_count;
    }
    CHECK(cells.count == cell_count && regions.region_count == region_count);
    size_t blanks = 0, gaps = 0;
    for (size_t i = 0, at = 0, line = SIZE_MAX; i < cells.count; ++i)
    {
        litryn_native_edit_cell a, b = {.line = UINT32_MAX};
        CHECK(litryn_native_edit_read_cell(view.interaction, i, &a) == LITRYN_OK &&
              (line == SIZE_MAX || a.line >= line));
        const litryn_native_scene_run *run = scene_run(&view, a.line);
        const litryn_native_scene_ref owner = litryn_native_scene_run_line(run, a.line);
        const litryn_native_presentation *text;
        CHECK(litryn_native_scene_child(scene, owner.story, &text) == LITRYN_OK);
        const litryn_native_edit *own = text->interaction.geometry;
        /* The text's cells of the line, its first found once. */
        for (at = a.line == line ? at + 1 : 0; b.line != owner.local; ++at)
        {
            CHECK(litryn_native_edit_read_cell(own, at, &b) == LITRYN_OK);
        }
        --at;
        line = a.line;
        b.target += targets[owner.story];
        b.navigation_group += groups[owner.story];
        b.cluster = placed_cluster(run, text, b.cluster);
        b.page = (litryn_u32)run->page;
        b.line = a.line;
        CHECK(same_cell(&a, &b));
        blanks +=
            a.kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH || a.kind == LITRYN_NATIVE_EDIT_HARDLINE;
        gaps += a.kind == LITRYN_NATIVE_EDIT_VACANT_GAP;
        for (size_t edge = 0; edge < 2; ++edge)
        {
            litryn_native_edit_stop stop;
            litryn_native_scene_ref ref;
            size_t back;
            if (litryn_native_edit_stop_get(view.interaction, view.identity, 2 * i + edge, &stop) ==
                LITRYN_OK)
            {
                CHECK(litryn_native_scene_stop(scene, view.identity, 2 * i + edge, &ref) ==
                          LITRYN_OK &&
                      ref.story == owner.story && ref.local == 2 * at + edge &&
                      litryn_native_scene_locate_stop(scene, view.identity, ref, &back) ==
                          LITRYN_OK &&
                      back == 2 * i + edge);
            }
        }
    }
    CHECK(cells.blanks == blanks && cells.gaps == gaps);
    for (size_t i = 0, at = 0, line = SIZE_MAX; i < regions.region_count; ++i)
    {
        litryn_inspection_region a, b = {.line = UINT32_MAX};
        CHECK(litryn_native_inspection_region(view.inspection, i, &a) == LITRYN_OK &&
              (line == SIZE_MAX || a.line >= line));
        const litryn_native_scene_run *run = scene_run(&view, a.line);
        const litryn_native_scene_ref owner = litryn_native_scene_run_line(run, a.line);
        const litryn_native_presentation *text;
        CHECK(litryn_native_scene_child(scene, owner.story, &text) == LITRYN_OK);
        for (at = a.line == line ? at + 1 : 0; b.line != owner.local; ++at)
        {
            CHECK(litryn_native_inspection_region(text->inspection, at, &b) == LITRYN_OK);
        }
        --at;
        line = a.line;
        for (size_t k = 0; k < a.contributor_count && k < b.contributor_count; ++k)
        {
            size_t x, y;
            CHECK(litryn_native_inspection_contributor(view.inspection, a.first_contributor + k,
                                                       &x) == LITRYN_OK &&
                  litryn_native_inspection_contributor(text->inspection, b.first_contributor + k,
                                                       &y) == LITRYN_OK &&
                  x == y + components[owner.story]);
        }
        b.edit_target += b.edit_state == LITRYN_INSPECTION_EDIT_TARGET ? targets[owner.story] : 0;
        b.cluster = placed_cluster(run, text, b.cluster);
        b.page = (litryn_u32)run->page;
        b.line = a.line;
        CHECK(same_region(&a, &b));
    }
    litryn_native_publication_destroy(publication);
    return true;
}

/* Two stories, the second one's components numbered after the first one's. */
typedef enum stories_stand
{
    STORIES_ON_PAGES, /* A page each. */
    STORIES_TOGETHER, /* One page. */
    STORIES_BETWEEN,  /* One page, the second one between two frames of the first. */
} stories_stand;

static bool paged_story_bases(litryn_font_opentype *fonts, stories_stand stand, bool plain)
{
    char source[1024];
    const int written = snprintf(
        source, sizeof(source),
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\page(p1,width:6in,height:8in){\n"
        "  \\frame(fa,x:1in,y:1in,width:3in,height:%s)\n"
        "%s"
        "  \\frame(fb,x:1in,y:4in,width:3in,height:2in)\n"
        "%s"
        "}\n"
        "%s"
        "\\command(letter){ return doc.text('C') }\n"
        "\\command(echo, takes: inline){ return doc.forward(body) }\n"
        "\\command(repeat, takes: inline){ return "
        "doc.content({doc.forward(body),doc.forward(body)}) }\n",
        stand == STORIES_BETWEEN ? "0.4in" : "2in",
        stand == STORIES_ON_PAGES ? "}\n"
                                    "\\page(p2,width:6in,height:8in){\n"
                                  : "",
        stand == STORIES_BETWEEN ? "  \\frame(fc,x:1in,y:6.5in,width:3in,height:1in)\n" : "",
        stand == STORIES_BETWEEN
            ? "\\story(a,through:[fa,fc]){Words of the first story, more of them "
              "than the two lines of its first frame hold, so that the rest "
              "of them stands under the other story's}\n"
              "\\story(b,through:[fb]){More words}\n"
        : plain ? "\\story(a,through:[fa]){Some words}\n"
                  "\\story(b,through:[fb]){More words}\n"
                : "\\story(a,through:[fa]){A \\letter and \\echo{forwarded} words}\n"
                  "\\story(b,through:[fb]){B \\echo{more} \\letter and "
                  "\\repeat{twice} words}\n");
    CHECK(written > 0 && (size_t)written < sizeof(source));
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .publication = 91,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    litryn_native_scene_view view;
    litryn_inspection_view inspection;
    litryn_inspection_work work;
    CHECK(litryn_native_scene_get(litryn_native_publication_scene(publication), &view) ==
              LITRYN_OK &&
          litryn_native_inspection_get(view.inspection, &inspection, &work) == LITRYN_OK &&
          (plain || (inspection.component_count > 2 && inspection.contributor_count)) &&
          inspection.pages == (stand == STORIES_ON_PAGES ? 2u : 1u) &&
          view.run_count == (stand == STORIES_BETWEEN ? 3u : 2u));
    CHECK(scene_holds_texts(&q, 2, plain && stand != STORIES_BETWEEN));
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    return true;
}

/* Composes `q` as a compile of one composition does, keeping what it leaves in q->stories. */
static litryn_result publication_kept(litryn_allocator allocator,
                                      const litryn_native_publication_request *q,
                                      litryn_native_publication **out,
                                      litryn_native_publication_report *report)
{
    litryn_story_store_compose(q->stories, 1, 1);
    const litryn_result r = litryn_native_publication_create(allocator, q, out, report);
    if (r == LITRYN_OK)
    {
        litryn_story_store_composed(q->stories);
        litryn_story_store_commit(q->stories, q->document.revision);
    }
    return r;
}

/* A retained story is made current (litryn_native_publication_story_current) from the plans its
 * capture left, which its publication holds: the store they came from may keep other ones since,
 * or be gone. A composition given up leaves what the store kept of the last one as it was. */
static bool retained_story_plans(litryn_font_opentype *fonts)
{
    static const char source[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                 "\\document(style:basic)\n"
                                 "\\page(p1,width:6in,height:8in){\n"
                                 "  \\frame(fa,x:1in,y:1in,width:3in,height:2in)\n"
                                 "  \\frame(fb,x:1in,y:4in,width:3in,height:2in)\n"
                                 "}\n"
                                 "\\story(a,through:[fa]){Some words in the first story}\n"
                                 "\\story(b,through:[fb]){More words in the second story}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK && view.story_count == 2 &&
          !strcmp(view.stories[1].id, "b"));
    test_allocator_state memory = {0};
    litryn_story_store *kept = NULL;
    CHECK(litryn_story_store_create(test_allocator_make(&memory), SIZE_MAX / 4, &kept) ==
          LITRYN_OK);
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .publication = 91,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024,
                                           .stories = kept};
    q.document.document.publishing = graph.result;
    litryn_native_publication *first = NULL, *publication = NULL;
    litryn_native_publication_report report;
    CHECK(publication_kept(test_allocator_make(&memory), &q, &first, &report) == LITRYN_OK);
    /* A composition on a page of another size, given up. */
    char wider[sizeof(source)];
    memcpy(wider, source, sizeof(source));
    char *width = strstr(wider, "6in");
    CHECK(width);
    *width = '7';
    fixture changed;
    CHECK(create(&changed, wider, 0));
    litryn_publishing_report resized;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), changed.source, source_id,
                                            changed.authored, NULL, NULL, &resized) == LITRYN_OK &&
          resized.result);
    litryn_native_publication_request other = q;
    other.publication = 92;
    other.document = document_request(&changed);
    other.document.document.publishing = resized.result;
    other.syntax = changed.syntax;
    litryn_native_publication *discard = NULL;
    litryn_story_store_compose(kept, 1, 1);
    CHECK(litryn_native_publication_create(test_allocator_make(&memory), &other, &discard,
                                           &report) == LITRYN_OK &&
          !litryn_native_publication_story_retained(discard, 1));
    litryn_native_publication_destroy(discard);
    litryn_publishing_report_destroy(&resized);
    destroy(&changed);
    litryn_story_store_abandon(kept);
    q.publication = 93;
    CHECK(publication_kept(test_allocator_make(&memory), &q, &publication, &report) == LITRYN_OK &&
          litryn_native_publication_story_retained(publication, 0) &&
          litryn_native_publication_story_retained(publication, 1));
    litryn_native_publication_destroy(first);
    litryn_story_store_destroy(kept);
    const litryn_native_presentation *child;
    CHECK(litryn_native_publication_story_current(publication, graph.result, 1) == LITRYN_OK &&
          !litryn_native_publication_story_retained(publication, 1) &&
          litryn_native_scene_child(litryn_native_publication_scene(publication), 1, &child) ==
              LITRYN_OK &&
          child->layout.reuse_hits == 1);
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a retained story is made current from the plans its capture left, its store gone");
    return true;
}

static bool publication_producer_checks(const fixture *f, const litryn_publishing *graph,
                                        litryn_font_opentype *fonts,
                                        const litryn_native_scene *independent)
{
    test_allocator_state memory = {0};
    litryn_native_publication_request q = {.document = document_request(f),
                                           .syntax = f->syntax,
                                           .publication = 91,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    const litryn_result created =
        litryn_native_publication_create(test_allocator_make(&memory), &q, &publication, &report);
    if (created != LITRYN_OK)
    {
        fprintf(stderr,
                "publication create status %d story %zu completed %zu document %d limit %d native "
                "%d layout %d records %zu visits %zu\n",
                created, report.story, report.completed, report.document.outcome,
                report.document.limit, report.native.phase, report.native.layout.phase,
                report.native.inspection.records, report.native.inspection_capture_visits);
    }
    if (created != LITRYN_OK)
    {
        fprintf(stderr, "tracker metadata_error %d live %zu allocations %zu deallocations %zu\n",
                memory.metadata_error, memory.live_count, memory.allocations, memory.deallocations);
    }
    CHECK(created == LITRYN_OK);
    const size_t sites = memory.attempts;
    CHECK(scene_holds_texts(&q, 4, false));
    CHECK(report.completed == 4 && !report.document.result &&
          report.peak_bytes >= report.live_bytes && report.peak_bytes < q.storage_bytes &&
          report.document_remaining.flow.logical_bytes < q.document.limits.flow.logical_bytes &&
          report.projection_remaining.visits < q.projection.visits &&
          report.capture_remaining.targets.visits < q.capture.targets.visits &&
          report.capture_remaining.inspection.records < q.capture.inspection.records &&
          report.capture_remaining.edit.construction_visits < q.capture.edit.construction_visits);
    const unsigned char *bytes;
    size_t length;
    CHECK(litryn_native_publication_source(publication, &bytes, &length) == LITRYN_OK &&
          length == litryn_source_length(f->source));
    unsigned char *copy = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&copy) == LITRYN_OK);
    CHECK(litryn_source_copy(f->source, litryn_source_revision(f->source), 0, length, copy) ==
              LITRYN_OK &&
          !memcmp(bytes, copy, length));
    litryn_deallocate(litryn_allocator_system(), copy, length, 1);
    litryn_native_scene_view actual, reference;
    CHECK(litryn_native_scene_get(litryn_native_publication_scene(publication), &actual) ==
              LITRYN_OK &&
          litryn_native_scene_get(independent, &reference) == LITRYN_OK);
    char identical[4096];
    CHECK(length < sizeof(identical));
    memcpy(identical, bytes, length);
    identical[length] = 0;
    fixture foreign;
    CHECK(create(&foreign, identical, 0));
    litryn_publishing_report foreign_graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), foreign.source, source_id,
                                            foreign.authored, NULL, NULL,
                                            &foreign_graph) == LITRYN_OK &&
          foreign_graph.result);
    litryn_vector untouched = {0};
    CHECK(litryn_native_scene_facts(litryn_native_publication_scene(publication), foreign.source,
                                    foreign.authored, foreign_graph.result,
                                    litryn_allocator_system(), 16000000, &untouched) != LITRYN_OK);
    CHECK(!untouched.data && !untouched.length);
    litryn_publishing_report_destroy(&foreign_graph);
    destroy(&foreign);
    CHECK(scene_facts_checks(litryn_native_publication_scene(publication), independent, graph, f));
    litryn_vector a, b;
    litryn_text_svg_work aw, bw;
    CHECK(scene_svg(litryn_native_publication_scene(publication), litryn_allocator_system(),
                    svg_limits(), &a, &aw) == LITRYN_OK &&
          scene_svg(independent, litryn_allocator_system(), svg_limits(), &b, &bw) == LITRYN_OK &&
          a.length == b.length && !memcmp(a.data, b.data, a.length));
    litryn_vector_destroy(&a);
    litryn_vector_destroy(&b);
    litryn_native_edit_view edits, old;
    CHECK(litryn_native_edit_get(actual.interaction, &edits) == LITRYN_OK &&
          litryn_native_edit_get(reference.interaction, &old) == LITRYN_OK &&
          edits.count == old.count);
    for (size_t i = 0; i < old.count * 2; ++i)
    {
        litryn_native_edit_stop x = {0}, y = {0};
        const litryn_result xs =
            litryn_native_edit_stop_get(actual.interaction, actual.identity, i, &x);
        const litryn_result ys =
            litryn_native_edit_stop_get(reference.interaction, reference.identity, i, &y);
        CHECK(xs == ys);
        if (xs == LITRYN_OK)
        {
            CHECK(x.target == y.target && x.logical == y.logical && x.x == y.x && x.top == y.top &&
                  x.bottom == y.bottom && x.after == y.after);
        }
    }
    /* Each child was admitted independently by the reference construction.
     * Reduce an allowance to strictly below their aggregate actual consumption:
     * a new story must not reset it. The established publication stays intact. */
    const size_t live = memory.live_count;
    for (unsigned i = 0; i < 6; ++i)
    {
        litryn_native_publication_request tight = q;
        if (i == 0)
        {
            tight.document.limits.flow.logical_bytes =
                q.document.limits.flow.logical_bytes -
                report.document_remaining.flow.logical_bytes - 1;
        }
        if (i == 1)
        {
            tight.projection.visits = q.projection.visits - report.projection_remaining.visits - 1;
        }
        if (i == 2)
        {
            tight.capture.targets.visits =
                q.capture.targets.visits - report.capture_remaining.targets.visits - 1;
        }
        if (i == 3)
        {
            tight.capture.inspection.records =
                q.capture.inspection.records - report.capture_remaining.inspection.records - 1;
        }
        if (i == 4)
        {
            tight.capture.edit.construction_visits =
                q.capture.edit.construction_visits -
                report.capture_remaining.edit.construction_visits - 1;
        }
        if (i == 5)
        {
            tight.storage_bytes = report.peak_bytes - 1;
        }
        litryn_native_publication *refused = publication;
        litryn_native_publication_report failure;
        const litryn_result status = litryn_native_publication_create(test_allocator_make(&memory),
                                                                      &tight, &refused, &failure);
        if (status != LITRYN_ERROR_LIMIT)
        {
            fprintf(stderr, "publication budget %u status %d story %zu completed %zu phase %d\n", i,
                    status, failure.story, failure.completed, failure.native.phase);
        }
        CHECK(status == LITRYN_ERROR_LIMIT && refused == publication && memory.live_count == live &&
              !memory.metadata_error);
        CHECK(failure.completed > 0 && failure.completed <= 4);
    }
    for (size_t i = 1; i <= sites; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_native_publication *refused = publication;
        litryn_native_publication_report failure;
        const litryn_result status =
            litryn_native_publication_create(test_allocator_make(&memory), &q, &refused, &failure);
        if (status != LITRYN_ERROR_OUT_OF_MEMORY)
        {
            fprintf(stderr, "publication allocation %zu/%zu status %d\n", i, sites, status);
        }
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && refused == publication &&
              memory.live_count == live && !memory.metadata_error);
        memory.fail_on_attempt = 0;
    }
    CHECK(litryn_story_store_create(litryn_allocator_system(), 0, &q.stories) == LITRYN_OK);
    for (unsigned warm = 0; warm < 2; ++warm)
    {
        litryn_native_publication *reused = NULL;
        litryn_native_publication_report observed;
        CHECK(litryn_native_publication_create(test_allocator_make(&memory), &q, &reused,
                                               &observed) == LITRYN_OK);
        size_t hits = 0;
        for (size_t i = 0; i < 4; ++i)
        {
            const litryn_native_presentation *child;
            CHECK(litryn_native_scene_child(litryn_native_publication_scene(reused), i, &child) ==
                  LITRYN_OK);
            hits += child->layout.reuse_hits;
        }
        if (warm)
        {
            CHECK(hits > 0);
        }
        CHECK(scene_svg(litryn_native_publication_scene(reused), litryn_allocator_system(),
                        svg_limits(), &a, &aw) == LITRYN_OK &&
              scene_svg(independent, litryn_allocator_system(), svg_limits(), &b, &bw) ==
                  LITRYN_OK &&
              a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&a);
        litryn_vector_destroy(&b);
        CHECK(scene_facts_checks(litryn_native_publication_scene(reused), independent, graph, f));
        litryn_native_publication_destroy(reused);
        CHECK(memory.live_count == live && !memory.metadata_error);
    }
    q.publication = 92;
    litryn_native_publication *new_identity = NULL;
    litryn_native_publication_report new_report;
    CHECK(litryn_native_publication_create(test_allocator_make(&memory), &q, &new_identity,
                                           &new_report) == LITRYN_OK);
    CHECK(scene_facts_checks(litryn_native_publication_scene(new_identity), independent, graph, f));
    litryn_native_publication_destroy(new_identity);
    test_allocator_state other_font_memory = {0};
    litryn_font_opentype *other_fonts;
    CHECK(open_fonts_namespace(&other_font_memory, &other_fonts, 0, 123456));
    q.fonts = other_fonts;
    litryn_story_store_destroy(q.stories);
    q.stories = NULL;
    q.publication = 93;
    new_identity = NULL;
    CHECK(litryn_native_publication_create(test_allocator_make(&memory), &q, &new_identity,
                                           &new_report) == LITRYN_OK);
    CHECK(scene_facts_checks(litryn_native_publication_scene(new_identity), independent, graph, f));
    litryn_native_publication_destroy(new_identity);
    litryn_font_opentype_destroy(other_fonts);
    CHECK(other_font_memory.allocations == other_font_memory.deallocations);
    CHECK(packet_segment_checks(litryn_native_publication_scene(publication)));
    CHECK(taken_run_checks(litryn_native_publication_scene(publication)));
    CHECK(publication_output_checks(publication, &memory));
    litryn_native_publication_destroy(publication);
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("publication producer: independent four-story paint/caret parity, six cumulative "
           "budget refusals, %zu allocation refusals\n",
           sites);
    return true;
}

static bool publication_cardinality_checks(litryn_font_opentype *fonts)
{
    const char *bodies[] = {"A\\newline()B\\newline()C", "\\blankline()", "\\gap{}", "\\newline()"};
    for (size_t kind = 0; kind < 4; ++kind)
    {
        char source[2048];
        const int n = snprintf(
            source, sizeof(source),
            "\\style(basic, font-family:\"Tinos\",font-size:12pt, "
            "align:justify,composer:line)\n"
            "\\document(style: basic)\n"
            "\\page(p,width:6in,height:8in,bleed:0in){\n"
            "  \\frame(fa,x:1in,y:1in,width:2in,height:1in/4,inset:0in,gutter:0in,columns:1)\n"
            "  \\frame(fb,x:1in,y:2in,width:2in,height:1in/4,inset:0in,gutter:0in,columns:1)\n"
            "}\n"
            "\\story(a,through:[fa]){%s}\n"
            "\\story(b,through:[fb]){%s}\n"
            "\n"
            "\n"
            "%s",
            bodies[kind], bodies[kind],
            kind == 2 ? "\\command(gap, takes: inline){ return "
                        "doc.content({doc.text('A'),doc.forward(body),doc.text('B')}) }\n"
                      : "");
        CHECK(n > 0 && (size_t)n < sizeof(source));
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_native_publication_request q = {
            .document = document_request(&f),
            .syntax = f.syntax,
            .fonts = fonts,
            .hyphenation = TEST_HYPHENATION,
            .publication = 109,
            .projection = {4000000, 200000, 2000000, 1000, 64000000},
            .capture = litryn_native_capture_default_limits(),
            .scene = scene_limits(),
            .storage_bytes = 256 * 1024 * 1024};
        q.document.document.publishing = graph.result;
        litryn_native_publication *p = NULL;
        litryn_native_publication_report report;
        CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &p, &report) ==
                  LITRYN_OK &&
              report.completed == 2);
        const litryn_native_presentation *child;
        CHECK(litryn_native_scene_child(litryn_native_publication_scene(p), 0, &child) ==
              LITRYN_OK);
        litryn_native_edit_view cells;
        CHECK(litryn_native_edit_get(child->interaction.geometry, &cells) == LITRYN_OK);
        if (!kind)
        {
            CHECK(child->layout.overset && child->layout.selected_lines == 3 &&
                  child->layout.placed_lines == 1);
            q.capture.display.lines = 3;
        }
        else
        {
            size_t singleton = 0;
            for (size_t i = 0; i < cells.count; ++i)
            {
                singleton += test_cell(child->interaction.geometry, i).kind ==
                             (kind == 1   ? LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH
                              : kind == 2 ? LITRYN_NATIVE_EDIT_VACANT_GAP
                                          : LITRYN_NATIVE_EDIT_HARDLINE);
            }
            CHECK(singleton == 1);
            if (kind == 1 || kind == 3)
            {
                q.capture.edit.blank_cells = 1;
            }
            else
            {
                q.capture.edit.gap_cells = 1;
            }
        }
        for (unsigned limit = 0; limit < (kind ? 2u : 1u); ++limit)
        {
            if (limit)
            {
                q.capture.edit = litryn_native_capture_default_limits().edit;
                q.capture.edit.singleton_stops = 1;
            }
            litryn_native_publication *refused = p;
            litryn_native_publication_report failure;
            const litryn_result status =
                litryn_native_publication_create(litryn_allocator_system(), &q, &refused, &failure);
            if (status != LITRYN_ERROR_LIMIT)
            {
                fprintf(stderr, "publication cardinality %zu/%u status %d completed %zu\n", kind,
                        limit, status, failure.completed);
            }
            CHECK(status == LITRYN_ERROR_LIMIT && refused == p && failure.completed == 1);
        }
        litryn_native_publication_destroy(p);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    return true;
}

static bool scene_html_checks(const fixture *f, const litryn_publishing *graph,
                              const litryn_native_scene *scene,
                              const litryn_native_presentation children[4], const char *path)
{
    litryn_native_scene_view view;
    litryn_publishing_view model;
    CHECK(litryn_native_scene_get(scene, &view) == LITRYN_OK &&
          litryn_publishing_get(graph, &model) == LITRYN_OK && model.story_count == 4);
    litryn_native_html_story stories[4];
    for (size_t i = 0; i < 4; ++i)
    {
        stories[i] =
            (litryn_native_html_story){.id = model.stories[i].id,
                                       .view = litryn_render_frame_semantics(children[i].frame),
                                       .edits = &children[i].edits,
                                       .overset = children[i].layout.overset};
    }
    test_allocator_state memory = {0};
    litryn_vector svg, packet, source;
    litryn_text_svg_work paint;
    /* The editor's form: this artifact is what the editor's paint preparation reads. */
    litryn_text_svg_limits editor = svg_limits();
    editor.glyph_runs = true;
    CHECK(scene_svg(scene, test_allocator_make(&memory), editor, &svg, &paint) == LITRYN_OK &&
          litryn_native_inspection_encode(test_allocator_make(&memory), view.inspection,
                                          view.interaction, 16000000, &packet) == LITRYN_OK &&
          litryn_vector_init(&source, test_allocator_make(&memory), 1, 1) == LITRYN_OK);
    const size_t source_length = litryn_source_length(f->source);
    CHECK(litryn_vector_reserve(&source, source_length) == LITRYN_OK &&
          litryn_source_copy(f->source, litryn_source_revision(f->source), 0, source_length,
                             source.data) == LITRYN_OK);
    source.length = source_length;
    const litryn_evaluated_identity identity = {view.identity.frame,
                                                view.identity.evaluation,
                                                view.identity.revision,
                                                {view.identity.source},
                                                source_length};
    litryn_native_html_parts parts = {.svg = svg.data,
                                      .svg_length = svg.length,
                                      .packet = packet.data,
                                      .packet_length = packet.length,
                                      .pages = model.page_count,
                                      .resource_namespace = view.identity.resources};
    litryn_vector html;
    const size_t start = memory.attempts;
    CHECK(litryn_evaluated_publication_html(test_allocator_make(&memory), identity, stories, 4,
                                            source.data, source.length, &parts, 16000000,
                                            &html) == LITRYN_OK);
    const size_t sites = memory.attempts - start;
    litryn_vector body = html;
    const char snapshot_marker[] = "<script type=\"application/json\" id=\"snapshot\">";
    for (size_t i = 0; i + sizeof(snapshot_marker) - 1 <= html.length; ++i)
    {
        if (!memcmp((unsigned char *)html.data + i, snapshot_marker, sizeof(snapshot_marker) - 1))
        {
            body.length = i;
            break;
        }
    }
    CHECK(body.length < html.length);
    CHECK(scene_occurrences(&html, "{\"version\":8,") == 1 &&
          scene_occurrences(&html, "\"id\":\"61\"") == 1 &&
          scene_occurrences(&html, "\"id\":\"64\"") == 1 &&
          scene_occurrences(&body, "<section data-page=") == 2);
    const size_t live = memory.live_count;
    for (size_t i = 1; i <= sites; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_vector refused = html;
        CHECK(litryn_evaluated_publication_html(test_allocator_make(&memory), identity, stories, 4,
                                                source.data, source.length, &parts, 16000000,
                                                &refused) == LITRYN_ERROR_OUT_OF_MEMORY &&
              refused.data == html.data && memory.live_count == live && !memory.metadata_error);
        memory.fail_on_attempt = 0;
    }
    for (unsigned i = 0; i < 4; ++i)
    {
        litryn_native_html_story bad[4];
        memcpy(bad, stories, sizeof(bad));
        litryn_evaluated_identity id = identity;
        size_t cap = 16000000;
        if (!i)
            bad[1].id = bad[0].id;
        if (i == 1)
            bad[1].edits = bad[0].edits;
        if (i == 2)
            ++id.revision;
        if (i == 3)
            cap = 32;
        litryn_vector refused = html;
        CHECK(litryn_evaluated_publication_html(
                  test_allocator_make(&memory), id, bad, 4, source.data, source.length, &parts, cap,
                  &refused) == (i < 2    ? LITRYN_ERROR_INVALID_ARGUMENT
                                : i == 2 ? LITRYN_ERROR_REVISION_MISMATCH
                                         : LITRYN_ERROR_LIMIT) &&
              refused.data == html.data && memory.live_count == live && !memory.metadata_error);
    }
    parts.sections = true;
    litryn_vector sections;
    CHECK(litryn_evaluated_publication_html(test_allocator_make(&memory), identity, stories, 4,
                                            source.data, source.length, &parts, 16000000,
                                            &sections) == LITRYN_OK &&
          sections.length > 48 && !memcmp(sections.data, "LITRYNU3", 8));
    size_t lengths[5] = {0};
    for (size_t i = 0; i < 5; ++i)
    {
        for (size_t k = 0; k < 8; ++k)
        {
            lengths[i] = lengths[i] * 256 + ((const unsigned char *)sections.data)[8 + i * 8 + k];
        }
    }
    /* The page table stands between the packet and the directory: its head and 16 bytes a run. */
    const size_t table = sections.length - 48 - lengths[0] - lengths[1] - lengths[2] - lengths[4];
    CHECK(lengths[0] + lengths[1] + lengths[2] + lengths[4] < sections.length - 48 && table >= 16 &&
          (table - 16) % 16 == 0 && lengths[2] == packet.length);
    /* The equivalent document uses the update's head with a quoted base64 packet.
     * The standalone document carries the whole inspection in that same shell. */
    const char after[] = "</script><script>";
    const size_t start_snapshot = body.length + sizeof(snapshot_marker) - 1;
    size_t end_snapshot = start_snapshot;
    while (end_snapshot + sizeof(after) - 1 <= html.length &&
           memcmp((const unsigned char *)html.data + end_snapshot, after, sizeof(after) - 1))
    {
        ++end_snapshot;
    }
    const size_t encoded = 4 * ((packet.length + 2) / 3);
    const char head[] = "{\"version\":8,";
    CHECK(end_snapshot + sizeof(after) - 1 <= html.length && lengths[1] >= sizeof(head) - 1 &&
          !memcmp((const unsigned char *)sections.data + 48 + lengths[0], head, sizeof(head) - 1) &&
          lengths[3] == start_snapshot + lengths[1] - 4 + encoded + 2 + html.length - end_snapshot);
    if (path)
    {
        FILE *file = fopen(path, "wb");
        CHECK(file && fwrite(html.data, 1, html.length, file) == html.length && !fclose(file));
    }
    litryn_vector_destroy(&sections);
    litryn_vector_destroy(&html);
    litryn_vector_destroy(&source);
    litryn_vector_destroy(&packet);
    litryn_vector_destroy(&svg);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

#endif
