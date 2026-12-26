/* The native scene's paint and HTML, and the publication producer's packets and outputs. */
#ifndef LITRYN_NATIVE_SCENE_PUBLICATION_CHECKS_H
#define LITRYN_NATIVE_SCENE_PUBLICATION_CHECKS_H

static bool scene_paint_checks(const litryn_native_scene *scene,
                               const litryn_native_presentation children[4])
{
    litryn_native_scene_view scene_view;
    CHECK(litryn_native_scene_get(scene, &scene_view) == LITRYN_OK && scene_view.line_count == 4);
    test_allocator_state memory = {0};
    litryn_vector svg;
    litryn_text_svg_work work;
    const size_t start = memory.attempts;
    CHECK(litryn_native_scene_svg(scene, test_allocator_make(&memory), svg_limits(), &svg, &work) ==
          LITRYN_OK);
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
        CHECK(litryn_native_scene_svg(scene, test_allocator_make(&memory), svg_limits(), &output,
                                      &observed) == LITRYN_ERROR_OUT_OF_MEMORY &&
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
    const litryn_text_svg_publication publication = {.pages = inspected.page_boxes,
                                                     .page_count = inspected.pages,
                                                     .texts = parts,
                                                     .text_count = 4,
                                                     .lines = order,
                                                     .line_count = 4,
                                                     .records = 2000000};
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
        CHECK(litryn_text_svg_publication_fragment(test_allocator_make(&memory), &wrong, limits,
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
        litryn_vector output = svg;
        litryn_text_svg_work observed = {.glyphs = 937};
        litryn_text_svg_publication drawn = publication;
        drawn.graphics = &tiny;
        drawn.graphic_count = 1;
        const litryn_result result = litryn_text_svg_publication_fragment(
            test_allocator_make(&memory), &drawn, svg_limits(), &output, &observed);
        if (result != LITRYN_ERROR_INVALID_ARGUMENT)
        {
            fprintf(stderr, "graphic decimal collapse variant%u returned%d\n", variant, result);
            if (result == LITRYN_OK)
            {
                litryn_vector_destroy(&output);
            }
        }
        CHECK(result == LITRYN_ERROR_INVALID_ARGUMENT && output.data == svg.data &&
              observed.glyphs == 937 && memory.live_count == live && !memory.metadata_error);
    }
    const litryn_text_svg_graphic smallest = {.source = 0,
                                              .page = 0,
                                              .before_line = 0,
                                              .line = true,
                                              .right = LITRYN_LAYOUT_ONE_INCH,
                                              .stroke = 3,
                                              .rgb = {0, 0, 0}};
    litryn_vector tiny_svg;
    litryn_text_svg_work tiny_work;
    litryn_text_svg_publication drawn = publication;
    drawn.graphics = &smallest;
    drawn.graphic_count = 1;
    CHECK(litryn_text_svg_publication_fragment(test_allocator_make(&memory), &drawn, svg_limits(),
                                               &tiny_svg, &tiny_work) == LITRYN_OK);
    CHECK(scene_occurrences(&tiny_svg, "stroke-width=\"0.000000001\"") == 1);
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
        litryn_vector listed;
        litryn_text_svg_work listed_work;
        CHECK(litryn_text_svg_publication_fragment(test_allocator_make(&memory), &drawn,
                                                   svg_limits(), &listed,
                                                   &listed_work) == LITRYN_OK);
        static const char pairs[] = " data-frame-paints=\"7:3 1:4\"";
        CHECK(scene_occurrences(&listed, pairs) == 1 &&
              scene_occurrences(&listed, "data-frame-paints") == 1);
        for (size_t k = 0; k < 3; ++k)
        {
            owned[k].frame = 0;
        }
        litryn_vector plain;
        CHECK(litryn_text_svg_publication_fragment(test_allocator_make(&memory), &drawn,
                                                   svg_limits(), &plain,
                                                   &listed_work) == LITRYN_OK);
        CHECK(listed.length == plain.length + sizeof(pairs) - 1 &&
              scene_occurrences(&plain, "data-frame-paints") == 0);
        litryn_vector_destroy(&plain);
        litryn_vector_destroy(&listed);
    }
    litryn_vector_destroy(&tiny_svg);
    CHECK(memory.live_count == live && !memory.metadata_error);
    /* One-child collection is byte-identical to the unchanged complete native
     * painter, including outline resources, page shells and decimal transforms. */
    litryn_vector single, collected;
    litryn_text_svg_work single_work, collected_work;
    const litryn_text_svg_line single_order[] = {{.line = 0, .page = 0, .paint = 7},
                                                 {.line = 1, .page = 1, .paint = 7}};
    litryn_text_svg_publication alone = publication;
    alone.text_count = 1;
    alone.lines = single_order;
    alone.line_count = 2;
    CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&memory), parts[0], svg_limits(),
                                           &single, &single_work, NULL, NULL) == LITRYN_OK);
    CHECK(litryn_text_svg_publication_fragment(test_allocator_make(&memory), &alone, svg_limits(),
                                               &collected, &collected_work) == LITRYN_OK &&
          single_work.outlines == collected_work.outlines);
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
        litryn_vector painted_twice;
        litryn_text_svg_work both_work;
        CHECK(litryn_text_svg_publication_fragment(test_allocator_make(&memory), &both,
                                                   svg_limits(), &painted_twice,
                                                   &both_work) == LITRYN_OK &&
              both_work.glyphs == 2 * collected_work.glyphs &&
              both_work.outlines == collected_work.outlines);
        litryn_vector_destroy(&painted_twice);
    }
    /* The one difference is the section's frame runs: one run per page here, owned by the
     * position the caller gave, and together they count every glyph painted. */
    {
        static const char attribute[] = " data-frames=\"7:";
        const char *a = single.data, *b = collected.data;
        const char *const a_end = a + single.length, *const b_end = b + collected.length;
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
    litryn_vector_destroy(&collected);
    litryn_vector_destroy(&single);
    litryn_vector_destroy(&svg);
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("scene SVG: complete two-page native tuple/resource oracle, byte-identical one-child "
           "control, %zu allocation refusals\n",
           sites);
    return true;
}

/* Each page's first unit after the packet's head and components, from the page heads: a head
 * unit's line count (u32 at 64) says how many line units follow it (packet v19). */
static bool packet_page_units(const unsigned char *wire, const size_t *ends, size_t count,
                              size_t pages, size_t *first)
{
    size_t unit = 2;
    for (size_t i = 0; i < pages; ++i)
    {
        if (unit >= count || ends[unit] - ends[unit - 1] < 72)
        {
            return false;
        }
        const unsigned char *h = wire + ends[unit - 1];
        const size_t lines =
            (size_t)h[64] | (size_t)h[65] << 8 | (size_t)h[66] << 16 | (size_t)h[67] << 24;
        if (lines >= count - unit)
        {
            return false;
        }
        first[i] = unit;
        unit += 1 + lines;
    }
    first[pages] = unit;
    return unit == count;
}

/* Restore a window from the current records. Compare every requested byte and every
 * offset, including omitted units, with the independent whole output. No packet head
 * or component bytes belong to this window. */
static bool restored_units(const litryn_native_scene_view *view, const litryn_vector *wire,
                           const litryn_vector *ends, const size_t *first, size_t pages)
{
    litryn_packet_kept kept[64] = {{0}};
    size_t lengths[512];
    const size_t *unit = ends->data;
    CHECK(pages && pages <= 64 && ends->length <= sizeof(lengths) / sizeof(*lengths));
    for (size_t i = 2; i < ends->length; ++i)
    {
        lengths[i] = unit[i] - unit[i - 1];
    }
    const litryn_allocator system = litryn_allocator_system();
    size_t lines[512];
    const size_t line_count = ends->length - 2 - pages;
    for (unsigned mode = 0; mode < 8; ++mode)
    {
        for (size_t i = 0; i < pages; ++i)
        {
            for (size_t j = first[i] + 1; j < first[i + 1]; ++j)
            {
                lines[j - i - 3] = (mode & 4u) && (j - first[i]) % 2 ? lengths[j] : SIZE_MAX;
            }
            kept[i] = (mode & (1u << (i % 2)))
                          ? (litryn_packet_kept){.lengths = lengths + first[i],
                                                 .count = first[i + 1] - first[i]}
                          : (litryn_packet_kept){0};
        }
        litryn_vector bytes = {0};
        litryn_vector offsets = {0};
        CHECK(litryn_native_inspection_restore_units(
                  system, view->inspection, view->interaction, kept, pages,
                  (litryn_packet_kept){.lengths = lines, .count = line_count}, 16000000, &bytes,
                  &offsets) == LITRYN_OK);
        CHECK(offsets.length == ends->length &&
              !memcmp(offsets.data, unit, offsets.length * sizeof(*unit)));
        size_t used = 0;
        for (size_t i = 0; i < pages; ++i)
        {
            for (size_t j = first[i]; !kept[i].count && j < first[i + 1]; ++j)
            {
                if (j != first[i] && lines[j - i - 3] != SIZE_MAX)
                {
                    continue;
                }
                const size_t start = unit[j - 1];
                const size_t length = lengths[j];
                CHECK(used <= bytes.length && length <= bytes.length - used &&
                      !memcmp((const unsigned char *)bytes.data + used,
                              (const unsigned char *)wire->data + start, length));
                used += length;
            }
        }
        CHECK(used == bytes.length);
        litryn_vector_destroy(&bytes);
        litryn_vector_destroy(&offsets);
    }
    litryn_vector bytes = {.data = kept};
    litryn_vector offsets = {.data = kept};
    CHECK(litryn_native_inspection_restore_units(
              system, view->inspection, view->interaction, kept, pages + 1, (litryn_packet_kept){0},
              16000000, &bytes, &offsets) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_native_inspection_restore_units(system, view->inspection, view->interaction, kept,
                                                 pages, (litryn_packet_kept){0}, wire->length - 1,
                                                 &bytes, &offsets) == LITRYN_ERROR_LIMIT);
    CHECK(litryn_native_inspection_restore_units(
              system, view->inspection, view->interaction, kept, pages,
              (litryn_packet_kept){.lengths = lines, .count = line_count + 1}, 16000000, &bytes,
              &offsets) == LITRYN_ERROR_INVALID_ARGUMENT);
    ++lengths[first[0]];
    CHECK(litryn_native_inspection_restore_units(system, view->inspection, view->interaction, kept,
                                                 pages, (litryn_packet_kept){0}, 16000000, &bytes,
                                                 &offsets) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(bytes.data == kept && offsets.data == kept);
    return true;
}

/* Packet v19 rebinds to exactly the flat v16 bytes of the same owners, in a multi-story,
 * multi-page publication; anything else in the line-unit form refuses or fails to import. */
static bool packet_segment_checks(const litryn_native_scene *scene)
{
    litryn_native_scene_view view;
    CHECK(litryn_native_scene_get(scene, &view) == LITRYN_OK);
    const litryn_allocator system = litryn_allocator_system();
    litryn_vector flat = {0}, wire = {0}, ends = {0}, rebuilt = {0};
    CHECK(litryn_native_inspection_encode(system, view.inspection, view.interaction, 16000000,
                                          &flat) == LITRYN_OK);
    size_t placed_first[65];
    bool placed_written[64];
    litryn_packet_pages placed = {.first = placed_first, .written = placed_written};
    CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, NULL, NULL,
                                            16000000, &wire, &ends, &placed) == LITRYN_OK);
    CHECK(ends.length >= 2 && ((const size_t *)ends.data)[ends.length - 1] == wire.length);
    CHECK(litryn_native_inspection_is_segmented(wire.data, wire.length) &&
          !litryn_native_inspection_is_segmented(flat.data, flat.length));
    CHECK(litryn_native_inspection_flatten(system, wire.data, wire.length, 16000000, &rebuilt) ==
          LITRYN_OK);
    CHECK(rebuilt.length == flat.length && !memcmp(rebuilt.data, flat.data, flat.length));
    litryn_vector_destroy(&rebuilt);
    /* A page's bindings are differences from the previous page's: one that takes a binding below
     * zero, or sums past 2^64 over the pages, refuses rather than wraps. */
    {
        litryn_inspection_view pages;
        litryn_inspection_work pages_work;
        size_t heads[65];
        CHECK(litryn_native_inspection_get(view.inspection, &pages, &pages_work) == LITRYN_OK &&
              pages.pages >= 2 && pages.pages <= 64 &&
              packet_page_units(wire.data, ends.data, ends.length, pages.pages, heads));
        unsigned char *w = wire.data;
        const size_t *unit = ends.data;
        unsigned char saved[64][8];
        for (size_t i = 0; i < pages.pages; ++i)
        {
            memcpy(saved[i], w + unit[heads[i] - 1] + 80, 8); /* Its cluster difference. */
        }
        for (unsigned trial = 0; trial < (pages.pages >= 3 ? 2u : 1u); ++trial)
        {
            for (size_t i = 0; i < pages.pages; ++i)
            {
                /* Below zero at once: -2^63; or 2^63 - 1 a page, past 2^64 by the third. */
                unsigned char *d = w + unit[heads[i] - 1] + 80;
                for (size_t k = 0; k < 8; ++k)
                {
                    d[k] = trial ? (k == 7 ? 0x7fu : 0xffu) : (k == 7 ? 0x80u : 0u);
                }
            }
            litryn_vector sentinel = {.data = &saved};
            CHECK(litryn_native_inspection_flatten(system, wire.data, wire.length, 16000000,
                                                   &sentinel) == LITRYN_ERROR_INVALID_ARGUMENT &&
                  sentinel.data == &saved);
            for (size_t i = 0; i < pages.pages; ++i)
            {
                memcpy(w + unit[heads[i] - 1] + 80, saved[i], 8);
            }
        }
    }
    /* A kept page: the same bindings, units and ends, its own units left out of the bytes. */
    {
        litryn_inspection_view pages;
        litryn_inspection_work pages_work;
        CHECK(litryn_native_inspection_get(view.inspection, &pages, &pages_work) == LITRYN_OK &&
              pages.pages && pages.pages <= 64 && ends.length == pages.pages + pages.lines + 2);
        size_t first[65];
        const size_t *unit = ends.data;
        CHECK(packet_page_units(wire.data, unit, ends.length, pages.pages, first));
        for (size_t i = 0; i <= pages.pages; ++i)
        {
            CHECK(placed_first[i] + 2 == first[i] && (i == pages.pages || !placed_written[i]));
        }
        CHECK(restored_units(&view, &wire, &ends, first, pages.pages));
        size_t lengths[256];
        const size_t count = first[1] - first[0];
        CHECK(count >= 1 && count <= 256);
        for (size_t k = 0; k < count; ++k)
        {
            lengths[k] = unit[first[0] + k] - unit[first[0] + k - 1];
        }
        const unsigned char *a = wire.data;
        litryn_packet_kept kept[64] = {{0}};
        kept[0] = (litryn_packet_kept){
            .lengths = lengths, .count = count, .head = a + unit[first[0] - 1]};
        litryn_vector partial = {0}, partial_ends = {0};
        CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, kept,
                                                NULL, 16000000, &partial, &partial_ends,
                                                &placed) == LITRYN_OK &&
              partial_ends.length == ends.length && !placed_written[0] &&
              !memcmp(partial_ends.data, ends.data, ends.length * sizeof(size_t)));
        const unsigned char *b = partial.data;
        const size_t from = unit[1];
        const size_t to = unit[first[1] - 1];
        CHECK(to > from && partial.length == wire.length - (to - from) && !memcmp(a, b, from) &&
              !memcmp(a + to, b + from, wire.length - to));
        litryn_vector_destroy(&partial);
        litryn_vector_destroy(&partial_ends);
        /* Without its head, or given one bound otherwise, the kept page's head is made again: from
         * its records, or that head with this page's bindings; its lines stay left out. */
        unsigned char stale[4096];
        CHECK(lengths[0] <= sizeof(stale) && lengths[0] >= 120);
        memcpy(stale, kept[0].head, lengths[0]);
        stale[72] ^= 1u;
        for (unsigned given = 0; given < 2; ++given)
        {
            kept[0].head = given ? stale : NULL;
            CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, kept,
                                                    NULL, 16000000, &partial, &partial_ends,
                                                    &placed) == LITRYN_OK &&
                  placed_written[0] && partial_ends.length == ends.length &&
                  !memcmp(partial_ends.data, ends.data, ends.length * sizeof(size_t)));
            const size_t head_end = unit[first[0]];
            CHECK(
                partial.length == wire.length - (to - head_end) &&
                !memcmp(a, partial.data, head_end) &&
                !memcmp(a + to, (const unsigned char *)partial.data + head_end, wire.length - to));
            litryn_vector_destroy(&partial);
            litryn_vector_destroy(&partial_ends);
        }
        /* Its head's bytes released, the bindings it held stand for them: the same bindings leave
         * it out, others make it again. Every page's bindings are given as its head holds them. */
        litryn_vector bound = {0};
        size_t bound_ends[64];
        CHECK(litryn_vector_init(&bound, system, 1, 1) == LITRYN_OK);
        litryn_packet_pages with_bindings = {placed_first, placed_written, &bound, bound_ends,
                                             NULL};
        CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, NULL,
                                                NULL, 16000000, &partial, &partial_ends,
                                                &with_bindings) == LITRYN_OK &&
              partial.length == wire.length && !memcmp(partial.data, a, wire.length));
        litryn_vector_destroy(&partial);
        litryn_vector_destroy(&partial_ends);
        for (size_t i = 0; i < pages.pages; ++i)
        {
            const size_t from_i = i ? bound_ends[i - 1] : 0;
            const unsigned char *head_i = a + unit[first[i] - 1];
            CHECK(bound_ends[i] - from_i == 48u + 48u * pages.rows->pages[i].run_count &&
                  !memcmp((const unsigned char *)bound.data + from_i, head_i + 72,
                          bound_ends[i] - from_i));
        }
        kept[0].head = NULL;
        kept[0].bindings = bound.data;
        kept[0].bindings_length = bound_ends[0];
        for (unsigned moved = 0; moved < 2; ++moved)
        {
            ((unsigned char *)bound.data)[0] ^= (unsigned char)moved;
            CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, kept,
                                                    NULL, 16000000, &partial, &partial_ends,
                                                    &placed) == LITRYN_OK &&
                  placed_written[0] == (moved == 1) &&
                  !memcmp(partial_ends.data, ends.data, ends.length * sizeof(size_t)));
            const size_t left = moved ? unit[first[0]] : from;
            CHECK(partial.length == wire.length - (to - left) && !memcmp(a, partial.data, left) &&
                  !memcmp(a + to, (const unsigned char *)partial.data + left, wire.length - to));
            litryn_vector_destroy(&partial);
            litryn_vector_destroy(&partial_ends);
        }
        ((unsigned char *)bound.data)[0] ^= 1u;
        kept[0].bindings = NULL;
        kept[0].bindings_length = 0;
        litryn_vector_destroy(&bound);
        kept[0].head = a + unit[first[0] - 1];
        /* Lengths that are not the page's refuse. */
        lengths[0] += 1;
        CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, kept,
                                                NULL, 16000000, &partial, &partial_ends,
                                                NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        lengths[0] -= 1;
        kept[0].count = count + 1;
        CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, kept,
                                                NULL, 16000000, &partial, &partial_ends,
                                                NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    /* Both the whole encoder and a restore publish both vectors atomically. */
    test_allocator_state memory = {0};
    size_t sites = 0;
    size_t first_units[65];
    size_t unit_lengths[512];
    {
        litryn_inspection_view packet;
        litryn_inspection_work work;
        CHECK(litryn_native_inspection_get(view.inspection, &packet, &work) == LITRYN_OK &&
              packet.pages <= 64 && ends.length <= 512 &&
              packet_page_units(wire.data, ends.data, ends.length, packet.pages, first_units));
        for (size_t i = 2; i < ends.length; ++i)
        {
            unit_lengths[i] = ((const size_t *)ends.data)[i] - ((const size_t *)ends.data)[i - 1];
        }
    }
    for (unsigned mode = 0; mode < 4; ++mode)
    {
        const bool restoring = mode == 1;
        litryn_packet_kept include[64] = {{0}};
        litryn_inspection_view packet;
        litryn_inspection_work work;
        CHECK(litryn_native_inspection_get(view.inspection, &packet, &work) == LITRYN_OK &&
              packet.pages <= 64);
        /* A kept first page without its head: the head made again is the one allocation more.
         * With every page's bindings asked for, their reservation is another. */
        if (mode >= 2)
        {
            include[0] = (litryn_packet_kept){.lengths = unit_lengths + first_units[0],
                                              .count = first_units[1] - first_units[0]};
        }
        size_t bound_ends[64];
        const size_t before = sites;
        for (size_t i = 1;; ++i)
        {
            litryn_vector sentinel = {.data = &memory};
            litryn_vector sentinel_ends = {.data = &memory};
            memory.fail_on_attempt = memory.attempts + i;
            const litryn_allocator failing = test_allocator_make(&memory);
            litryn_vector bound = {0};
            CHECK(litryn_vector_init(&bound, failing, 1, 1) == LITRYN_OK);
            litryn_packet_pages asked = {NULL, NULL, &bound, bound_ends, NULL};
            const litryn_result r =
                restoring
                    ? litryn_native_inspection_restore_units(
                          failing, view.inspection, view.interaction, include, packet.pages,
                          (litryn_packet_kept){0}, 16000000, &sentinel, &sentinel_ends)
                    : litryn_native_inspection_segments(
                          failing, view.inspection, view.interaction, mode >= 2 ? include : NULL,
                          NULL, 16000000, &sentinel, &sentinel_ends, mode == 3 ? &asked : NULL);
            memory.fail_on_attempt = 0;
            CHECK(mode != 3 || r != LITRYN_OK || bound.length >= 48u * packet.pages);
            litryn_vector_destroy(&bound);
            if (r == LITRYN_OK)
            {
                litryn_vector_destroy(&sentinel);
                litryn_vector_destroy(&sentinel_ends);
                break;
            }
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && sentinel.data == &memory &&
                  sentinel_ends.data == &memory && !memory.live_count);
            ++sites;
        }
        CHECK(sites > before && !memory.live_count && !memory.metadata_error);
    }
    litryn_vector small = {.data = &memory}, small_ends = {.data = &memory};
    CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, NULL, NULL,
                                            flat.length - 1, &small, &small_ends,
                                            NULL) == LITRYN_ERROR_LIMIT &&
          small.data == &memory && small_ends.data == &memory);
    /* Truncation refuses; a mutated byte refuses or imports only what passes the decoder. */
    for (size_t n = 0; n < wire.length; n += 1 + n / 8)
    {
        litryn_vector sentinel = {.data = &memory};
        CHECK(litryn_native_inspection_flatten(system, wire.data, n, 16000000, &sentinel) !=
                  LITRYN_OK &&
              sentinel.data == &memory);
    }
    unsigned char *bytes = wire.data;
    size_t refused = 0, accepted = 0;
    for (size_t at = 8; at < wire.length; at += 1 + at / 32)
    {
        const unsigned char saved = bytes[at];
        bytes[at] = (unsigned char)(saved ^ 0xa5u);
        litryn_vector out = {0};
        if (litryn_native_inspection_flatten(system, wire.data, wire.length, 16000000, &out) ==
            LITRYN_OK)
        {
            CHECK(out.length == flat.length);
            ++accepted;
            litryn_vector_destroy(&out);
        }
        else
        {
            ++refused;
        }
        bytes[at] = saved;
    }
    CHECK(refused > 0 && accepted > 0);
    printf("packet segments: exact flat rebinding, %zu units, %zu allocation sites, %zu/%zu "
           "mutations refused\n",
           ends.length, sites, refused, refused + accepted);
    litryn_vector_destroy(&flat);
    litryn_vector_destroy(&wire);
    litryn_vector_destroy(&ends);
    return true;
}

/* A publication packet decoded by its changed lines only, with any set of pages or lines taken from
 * the base, encodes exactly as the complete packet does; so does a chain of such loads, and so
 * does a load whose every line names the first base line with the very same unit bytes (lines
 * that moved). Out of range or contradicting base lines, short bytes and allocation failure
 * refuse and leave every output. */
static bool changed_page_checks(const litryn_native_scene *scene)
{
    litryn_native_scene_view view;
    CHECK(litryn_native_scene_get(scene, &view) == LITRYN_OK);
    const litryn_allocator system = litryn_allocator_system();
    const litryn_inspection_limits lim = {SIZE_MAX, SIZE_MAX, 1000, 8000000, 1000,
                                          SIZE_MAX, true,     true, 0};
    litryn_vector flat = {0}, wire = {0}, ends = {0};
    CHECK(litryn_native_inspection_encode(system, view.inspection, view.interaction, 16000000,
                                          &flat) == LITRYN_OK);
    CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, NULL, NULL,
                                            16000000, &wire, &ends, NULL) == LITRYN_OK);
    const size_t *unit = ends.data;
    litryn_inspection_view iv;
    litryn_inspection_work iw;
    CHECK(litryn_native_inspection_get(view.inspection, &iv, &iw) == LITRYN_OK);
    const size_t pages = iv.pages;
    const size_t lines = iv.lines;
    CHECK(pages >= 2 && pages <= 16 && lines && lines <= 4096);
    size_t first[17];
    CHECK(packet_page_units(wire.data, unit, ends.length, pages, first));
    litryn_native_inspection *base = NULL;
    litryn_native_edit *base_edit = NULL;
    litryn_native_inspection_pages *base_pages = NULL;
    CHECK(litryn_native_inspection_decode_publication(system, wire.data, wire.length, 16000000, lim,
                                                      &base, &base_edit, &base_pages) == LITRYN_OK);
    litryn_vector again = {0};
    CHECK(litryn_native_inspection_encode(system, base, base_edit, 16000000, &again) == LITRYN_OK &&
          again.length == flat.length && !memcmp(again.data, flat.data, flat.length));
    litryn_vector_destroy(&again);
    unsigned char *part = NULL;
    size_t *reused = NULL;
    CHECK(litryn_allocate(system, wire.length, 1, (void **)&part) == LITRYN_OK);
    CHECK(litryn_allocate(system, lines * sizeof(size_t), _Alignof(size_t), (void **)&reused) ==
          LITRYN_OK);
    size_t length = 0;
    /* The bytes for lines marked in reused: the packet's head and components, every page's head,
     * then the units of its other lines. */
#define UNIT_AT(u) ((u) ? unit[(u) - 1] : 0)
#define BUILD() \
    do \
    { \
        length = unit[1]; \
        memcpy(part, wire.data, unit[1]); \
        for (size_t m_i = 0, m_line = 0; m_i < pages; ++m_i) \
        { \
            for (size_t m_u = first[m_i]; m_u < first[m_i + 1]; ++m_u) \
            { \
                const bool m_head = m_u == first[m_i]; \
                if (m_head || reused[m_line] == SIZE_MAX) \
                { \
                    memcpy(part + length, (const unsigned char *)wire.data + UNIT_AT(m_u), \
                           unit[m_u] - UNIT_AT(m_u)); \
                    length += unit[m_u] - UNIT_AT(m_u); \
                } \
                m_line += m_head ? 0 : 1; \
            } \
        } \
    } while (0)
#define PAGES(mask) \
    do \
    { \
        for (size_t m_i = 0, m_line = 0; m_i < pages; ++m_i) \
        { \
            for (size_t m_k = first[m_i] + 1; m_k < first[m_i + 1]; ++m_k, ++m_line) \
            { \
                reused[m_line] = ((mask) >> m_i) & 1u ? m_line : SIZE_MAX; \
            } \
        } \
        BUILD(); \
    } while (0)
    size_t loads = 0;
    for (size_t mask = 0; mask < ((size_t)1 << pages); ++mask)
    {
        if (pages > 6 && mask != 0 && mask != ((size_t)1 << pages) - 1 && mask % 7 != 1)
        {
            continue;
        }
        PAGES(mask);
        litryn_native_inspection *v = NULL;
        litryn_native_edit *e = NULL;
        litryn_native_inspection_pages *k = NULL;
        CHECK(litryn_native_inspection_decode_changed(system, part, length, reused, lines,
                                                      base_pages, base, base_edit, 16000000, lim,
                                                      &v, &e, &k) == LITRYN_OK);
        litryn_vector out = {0};
        CHECK(litryn_native_inspection_encode(system, v, e, 16000000, &out) == LITRYN_OK &&
              out.length == flat.length && !memcmp(out.data, flat.data, flat.length));
        litryn_vector_destroy(&out);
        /* Prepared, it answers every move, word move and point as the complete load does: its
         * deferred indexes are built from chunks taken from the base. */
        if (mask % 5 == 1 || mask + 1 == ((size_t)1 << pages))
        {
            CHECK(litryn_native_edit_prepare(base_edit, true, true) == LITRYN_OK &&
                  litryn_native_edit_prepare(e, true, true) == LITRYN_OK);
            CHECK(prepared_answers(base_edit, e, view.identity) == 0);
        }
        /* A load from this one: the chain keeps the same records. */
        litryn_native_inspection *v2 = NULL;
        litryn_native_edit *e2 = NULL;
        litryn_native_inspection_pages *k2 = NULL;
        PAGES(~mask);
        CHECK(litryn_native_inspection_decode_changed(system, part, length, reused, lines, k, v, e,
                                                      16000000, lim, &v2, &e2, &k2) == LITRYN_OK);
        CHECK(litryn_native_inspection_encode(system, v2, e2, 16000000, &out) == LITRYN_OK &&
              out.length == flat.length && !memcmp(out.data, flat.data, flat.length));
        litryn_vector_destroy(&out);
        litryn_native_inspection_destroy(v2);
        litryn_native_edit_destroy(e2);
        litryn_native_inspection_pages_destroy(k2);
        litryn_native_inspection_destroy(v);
        litryn_native_edit_destroy(e);
        litryn_native_inspection_pages_destroy(k);
        ++loads;
    }
    /* Lines taken one by one: every other line from the base (each page then made whole, its
     * taken lines moved from their base records), and every line from the first base line with
     * the very same unit bytes, wherever it stands. */
    for (size_t round = 0; round < 2; ++round)
    {
        size_t moved = 0;
        for (size_t i = 0, line = 0; i < pages; ++i)
        {
            for (size_t u = first[i] + 1; u < first[i + 1]; ++u, ++line)
            {
                reused[line] = round == 0 ? (line % 2 ? line : SIZE_MAX) : SIZE_MAX;
                for (size_t j = 0, other = 0; round == 1 && j < pages && reused[line] == SIZE_MAX;
                     ++j)
                {
                    for (size_t w = first[j] + 1; w < first[j + 1]; ++w, ++other)
                    {
                        if (unit[w] - unit[w - 1] == unit[u] - unit[u - 1] &&
                            !memcmp((const unsigned char *)wire.data + unit[w - 1],
                                    (const unsigned char *)wire.data + unit[u - 1],
                                    unit[u] - unit[u - 1]))
                        {
                            reused[line] = other;
                            moved += other != line;
                            break;
                        }
                    }
                }
            }
        }
        BUILD();
        litryn_native_inspection *v = NULL;
        litryn_native_edit *e = NULL;
        litryn_native_inspection_pages *k = NULL;
        CHECK(litryn_native_inspection_decode_changed(system, part, length, reused, lines,
                                                      base_pages, base, base_edit, 16000000, lim,
                                                      &v, &e, &k) == LITRYN_OK);
        litryn_vector out = {0};
        CHECK(litryn_native_inspection_encode(system, v, e, 16000000, &out) == LITRYN_OK &&
              out.length == flat.length && !memcmp(out.data, flat.data, flat.length));
        litryn_vector_destroy(&out);
        CHECK(litryn_native_edit_prepare(e, true, true) == LITRYN_OK &&
              prepared_answers(base_edit, e, view.identity) == 0);
        litryn_native_inspection_destroy(v);
        litryn_native_edit_destroy(e);
        litryn_native_inspection_pages_destroy(k);
        ++loads;
        if (round == 1)
        {
            printf("changed lines: %zu of %zu lines taken from another base line\n", moved, lines);
        }
    }
    /* Refusals leave the outputs as they were. */
    litryn_native_inspection *sentinel = base;
    litryn_native_edit *sentinel_edit = base_edit;
    litryn_native_inspection_pages *sentinel_pages = base_pages;
    PAGES((size_t)1);
    reused[0] = lines; /* No such base line. */
    CHECK(litryn_native_inspection_decode_changed(system, part, length, reused, lines, base_pages,
                                                  base, base_edit, 16000000, lim, &sentinel,
                                                  &sentinel_edit, &sentinel_pages) != LITRYN_OK &&
          sentinel == base && sentinel_edit == base_edit && sentinel_pages == base_pages);
    /* Another base line with other counts than the head states refuses. */
    {
        litryn_inspection_view bv;
        litryn_inspection_work bw;
        CHECK(litryn_native_inspection_get(base, &bv, &bw) == LITRYN_OK);
        size_t refused = 0;
        for (size_t j = 1; j < lines && !refused; ++j)
        {
            reused[0] = j;
            if (litryn_native_inspection_decode_changed(
                    system, part, length, reused, lines, base_pages, base, base_edit, 16000000, lim,
                    &sentinel, &sentinel_edit, &sentinel_pages) != LITRYN_OK)
            {
                CHECK(sentinel == base);
                ++refused;
            }
            else
            {
                /* Same counts: the caller vouched for equal bytes, which only the reader's verify
                 * route can check; the outputs were replaced, so restore the sentinels. */
                litryn_native_inspection_destroy(sentinel);
                litryn_native_edit_destroy(sentinel_edit);
                litryn_native_inspection_pages_destroy(sentinel_pages);
                sentinel = base;
                sentinel_edit = base_edit;
                sentinel_pages = base_pages;
            }
        }
        CHECK(refused);
        reused[0] = 0;
    }
    PAGES((size_t)0);
    for (size_t cut = unit[1]; cut < length; cut += (length - unit[1]) / 7 + 1)
    {
        CHECK(litryn_native_inspection_decode_changed(
                  system, part, cut, reused, lines, base_pages, base, base_edit, 16000000, lim,
                  &sentinel, &sentinel_edit, &sentinel_pages) != LITRYN_OK &&
              sentinel == base);
    }
    CHECK(litryn_native_inspection_decode_changed(
              system, part, length, reused, lines - 1, base_pages, base, base_edit, 16000000, lim,
              &sentinel, &sentinel_edit, &sentinel_pages) != LITRYN_OK);
    litryn_inspection_limits eager = lim;
    eager.deferred = eager.without_hits = false;
    CHECK(litryn_native_inspection_decode_changed(system, part, length, reused, lines, base_pages,
                                                  base, base_edit, 16000000, eager, &sentinel,
                                                  &sentinel_edit, &sentinel_pages) != LITRYN_OK);
    /* Every allocation refused in turn, half the pages and every third line reused. */
    PAGES((size_t)0x5555);
    for (size_t line = 0; line < lines; line += 3)
    {
        reused[line] = line;
    }
    BUILD();
    size_t sites = 0;
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state m = {.fail_on_attempt = fail};
        litryn_native_inspection *v = sentinel;
        litryn_native_edit *e = sentinel_edit;
        litryn_native_inspection_pages *k = sentinel_pages;
        const litryn_result r = litryn_native_inspection_decode_changed(
            test_allocator_make(&m), part, length, reused, lines, base_pages, base, base_edit,
            16000000, lim, &v, &e, &k);
        if (r == LITRYN_OK)
        {
            litryn_native_inspection_destroy(v);
            litryn_native_edit_destroy(e);
            litryn_native_inspection_pages_destroy(k);
            CHECK(!m.live_count && !m.metadata_error);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && v == sentinel && e == sentinel_edit &&
              k == sentinel_pages && !m.live_count && !m.metadata_error);
        ++sites;
    }
#undef PAGES
#undef BUILD
#undef UNIT_AT
    litryn_deallocate(system, part, wire.length, 1);
    litryn_deallocate(system, reused, lines * sizeof(size_t), _Alignof(size_t));
    litryn_native_inspection_destroy(base);
    litryn_native_edit_destroy(base_edit);
    litryn_native_inspection_pages_destroy(base_pages);
    litryn_vector_destroy(&flat);
    litryn_vector_destroy(&wire);
    litryn_vector_destroy(&ends);
    printf("changed lines: %zu loads and their chains encode as the complete packet, %zu "
           "allocation sites\n",
           loads, sites);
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
    CHECK(litryn_native_publication_serialize(publication, false, NULL, 16000000, &post, SIZE_MAX,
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
          scene_occurrences(&copy, "\"version\":6") == 1);
    litryn_native_publication_one_buffer(publication, true);
    CHECK(litryn_native_publication_serialize(publication, false, NULL, 16000000, &post, SIZE_MAX,
                                              &report, NULL) == LITRYN_OK);
    CHECK(litryn_native_publication_pieces(publication, &pieces, &piece_count, &whole_length) ==
              LITRYN_OK &&
          !piece_count &&
          litryn_native_publication_html(publication, &html, &length) == LITRYN_OK &&
          length == copy.length && !memcmp(html, copy.data, length));
    litryn_native_publication_one_buffer(publication, false);
    CHECK(litryn_native_publication_serialize(publication, false, NULL, 16000000, &post, SIZE_MAX,
                                              &report, NULL) == LITRYN_OK &&
          litryn_native_publication_html(publication, &html, &length) == LITRYN_OK);
    const size_t live = memory->live_count;
    CHECK(litryn_native_publication_serialize(publication, false, NULL, copy.length - 1, &post,
                                              SIZE_MAX, &report, NULL) == LITRYN_ERROR_LIMIT);
    for (size_t i = 1; i <= sites; ++i)
    {
        memory->fail_on_attempt = memory->attempts + i;
        const litryn_result status = litryn_native_publication_serialize(
            publication, false, NULL, 16000000, &post, SIZE_MAX, &report, NULL);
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
    CHECK(litryn_native_publication_serialize(publication, false, NULL, 16000000, &post, SIZE_MAX,
                                              &report, NULL) == LITRYN_OK);
    litryn_vector again;
    CHECK(publication_whole(publication, &again));
    CHECK(again.length == copy.length && !memcmp(again.data, copy.data, copy.length));
    litryn_vector_destroy(&again);
    litryn_vector_destroy(&copy);
    ++post.revision;
    CHECK(litryn_native_publication_serialize(publication, true, NULL, 16000000, &post, SIZE_MAX,
                                              &report, NULL) == LITRYN_OK);
    CHECK(litryn_native_publication_html(publication, &html, &length) != LITRYN_OK);
    litryn_vector sections;
    CHECK(publication_whole(publication, &sections) && sections.length > 48 &&
          !memcmp(sections.data, "LITRYNU3", 8));
    CHECK(scene_occurrences(&sections, "\"relocation\":null") == 1);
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
           a->edit_state == b->edit_state && a->edit_target == b->edit_target;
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
        group += text->edits.authorities.length;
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
    litryn_story_store_compose(q->stories, 1, 1, false);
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
    litryn_story_store_compose(kept, 1, 1, false);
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
    CHECK(litryn_native_scene_svg(litryn_native_publication_scene(publication),
                                  litryn_allocator_system(), svg_limits(), &a, &aw) == LITRYN_OK &&
          litryn_native_scene_svg(independent, litryn_allocator_system(), svg_limits(), &b, &bw) ==
              LITRYN_OK &&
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
        CHECK(litryn_native_scene_svg(litryn_native_publication_scene(reused),
                                      litryn_allocator_system(), svg_limits(), &a,
                                      &aw) == LITRYN_OK &&
              litryn_native_scene_svg(independent, litryn_allocator_system(), svg_limits(), &b,
                                      &bw) == LITRYN_OK &&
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
    CHECK(changed_page_checks(litryn_native_publication_scene(publication)));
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
    CHECK(litryn_native_scene_svg(scene, test_allocator_make(&memory), editor, &svg, &paint) ==
              LITRYN_OK &&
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
    CHECK(scene_occurrences(&html, "{\"version\":6,") == 1 &&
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
          (table - 16) % 16 == 0 && lengths[3] == html.length);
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
