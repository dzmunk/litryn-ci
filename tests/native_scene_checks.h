#ifndef LITRYN_NATIVE_SCENE_CHECKS_H
#define LITRYN_NATIVE_SCENE_CHECKS_H
#include "library.h"
#include "native_inspection_packet.h"
#include "native_publication.h"
#include "native_scene.h"
#include "test_inspection_read.h"
#include "test_native_hit_answers.h"
#include "test_pdf_samples.h"
#include "test_png_fixture.h"
#if LITRYN_NATIVE_RASTER
#include "png_seeds.h"
#include "tiff_fixtures.h"
#endif

static litryn_native_scene_limits scene_limits(void)
{
    return (litryn_native_scene_limits){
        .records = 2000000,
        .visits = 64000000,
        .storage_bytes = 96000000,
        .inspection = {2000000, 96000000, 1000, 2000000, 1000, 200000, false, false},
        .edit = {10000, 400000, 200000, 64000000, 2000000, 200000, 64000000, 10000, 10000, 10000,
                 false, false}};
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
    CHECK(scene_occurrences(&pdf, "/Type /Page ") == pages);
    CHECK(scene_occurrences(&pdf, "/SMask ") == masks);
    CHECK(scene_occurrences(&pdf, "/Subtype /Image ") == images + masks);
    CHECK(scene_occurrences(&pdf, "/TrimBox [") == pages &&
          scene_occurrences(&pdf, "/BleedBox [") == pages);
    CHECK(scene_occurrences(&pdf, "startxref\n") == 1 && scene_occurrences(&pdf, "%%EOF\n") == 1);
    CHECK(!scene_occurrences(&pdf, "/JavaScript") && !scene_occurrences(&pdf, "/CreationDate"));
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
        CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg,
                                      &observed) == LITRYN_OK);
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
        const litryn_native_scene_line ref = scene_view.lines[i];
        litryn_text_display_view child;
        CHECK(litryn_text_display_get(litryn_render_frame_display(children[ref.owner.story].frame),
                                      &child) == LITRYN_OK);
        const litryn_glyph_geometry_line *line = &child.lines[ref.owner.local];
        for (size_t k = 0; k < line->glyph_count; ++k)
        {
            const litryn_text_draw d_record =
                litryn_text_display_draw_at(&child, line->first_glyph + k);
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
            expected_draws[glyphs].paint = ref.paint;
            expected_draws[glyphs].cluster = ref.first_cluster + g->cluster - line->first_cluster;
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
        order[i] = (litryn_text_svg_line){.display = scene_view.lines[i].owner.story,
                                          .line = scene_view.lines[i].owner.local,
                                          .paint = scene_view.lines[i].paint,
                                          .omitted = scene_view.lines[i].non_printing};
    }
    for (unsigned i = 0; i < 9; ++i)
    {
        litryn_vector output = svg;
        litryn_text_svg_work observed = {.glyphs = 937};
        litryn_text_svg_line bad[4];
        memcpy(bad, order, sizeof(bad));
        size_t n = 4, records = 2000000;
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
            n = 3;
        }
        if (i == 4)
        {
            records = 4;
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
        if (i == 8)
        {
            parts[3] = parts[0];
        }
        CHECK(litryn_text_svg_publication_fragment(test_allocator_make(&memory), parts, 4, bad, n,
                                                   NULL, 0, records, limits, &output, &observed) ==
                  (i >= 4 && i <= 6 ? LITRYN_ERROR_LIMIT : LITRYN_ERROR_INVALID_ARGUMENT) &&
              output.data == svg.data && observed.glyphs == 937 && memory.live_count == live &&
              !memory.metadata_error);
    }
    parts[3] = litryn_render_frame_display(children[3].frame);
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
        const litryn_result result = litryn_text_svg_publication_fragment(
            test_allocator_make(&memory), parts, 4, order, 4, &tiny, 1, 2000000, svg_limits(),
            &output, &observed);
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
    CHECK(litryn_text_svg_publication_fragment(test_allocator_make(&memory), parts, 4, order, 4,
                                               &smallest, 1, 2000000, svg_limits(), &tiny_svg,
                                               &tiny_work) == LITRYN_OK);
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
        litryn_vector listed;
        litryn_text_svg_work listed_work;
        CHECK(litryn_text_svg_publication_fragment(test_allocator_make(&memory), parts, 4, order, 4,
                                                   owned, 3, 2000000, svg_limits(), &listed,
                                                   &listed_work) == LITRYN_OK);
        static const char pairs[] = " data-frame-paints=\"7:3 1:4\"";
        CHECK(scene_occurrences(&listed, pairs) == 1 &&
              scene_occurrences(&listed, "data-frame-paints") == 1);
        for (size_t k = 0; k < 3; ++k)
        {
            owned[k].frame = 0;
        }
        litryn_vector plain;
        CHECK(litryn_text_svg_publication_fragment(test_allocator_make(&memory), parts, 4, order, 4,
                                                   owned, 3, 2000000, svg_limits(), &plain,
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
    const litryn_text_svg_line single_order[] = {{.line = 0, .paint = 7}, {.line = 1, .paint = 7}};
    CHECK(litryn_text_svg_fragment(test_allocator_make(&memory), parts[0], svg_limits(), &single,
                                   &single_work) == LITRYN_OK);
    CHECK(litryn_text_svg_publication_fragment(test_allocator_make(&memory), parts, 1, single_order,
                                               2, NULL, 0, 2000000, svg_limits(), &collected,
                                               &collected_work) == LITRYN_OK &&
          single_work.outlines == collected_work.outlines);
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

/* Each page's first unit after the bindings and components, from the packet's bindings table:
 * page i's head and line units end where its head and lines bytes do (packet v17). */
static bool packet_page_units(const unsigned char *wire, const size_t *ends, size_t count,
                              size_t pages, size_t *first)
{
    size_t unit = 2;
    size_t at = ends[1];
    size_t t = 160;
    for (size_t i = 0; i < pages; ++i)
    {
        size_t head = 0;
        size_t lines = 0;
        size_t runs = 0;
        for (size_t k = 8; k; --k)
        {
            head = (head << 8) | wire[t + k - 1];
            lines = (lines << 8) | wire[t + 8 + k - 1];
            runs = (runs << 8) | wire[t + 16 + k - 1];
        }
        t += 24 + runs * 48;
        if (unit >= count || ends[unit] != at + head)
        {
            return false;
        }
        first[i] = unit;
        at += head + lines;
        while (unit < count && ends[unit] <= at)
        {
            ++unit;
        }
        if (ends[unit - 1] != at)
        {
            return false;
        }
    }
    first[pages] = unit;
    return unit == count;
}

/* Packet v17 rebinds to exactly the flat v15 bytes of the same owners, in a multi-story,
 * multi-page publication; anything else in the line-unit form refuses or fails to import. */
static bool packet_segment_checks(const litryn_native_scene *scene)
{
    litryn_native_scene_view view;
    CHECK(litryn_native_scene_get(scene, &view) == LITRYN_OK);
    const litryn_allocator system = litryn_allocator_system();
    litryn_vector flat = {0}, wire = {0}, ends = {0}, rebuilt = {0};
    CHECK(litryn_native_inspection_encode(system, view.inspection, view.interaction, 16000000,
                                          &flat) == LITRYN_OK);
    CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, NULL, NULL,
                                            16000000, &wire, &ends) == LITRYN_OK);
    CHECK(ends.length >= 2 && ((const size_t *)ends.data)[ends.length - 1] == wire.length);
    CHECK(litryn_native_inspection_is_segmented(wire.data, wire.length) &&
          !litryn_native_inspection_is_segmented(flat.data, flat.length));
    CHECK(litryn_native_inspection_flatten(system, wire.data, wire.length, 16000000, &rebuilt) ==
          LITRYN_OK);
    CHECK(rebuilt.length == flat.length && !memcmp(rebuilt.data, flat.data, flat.length));
    litryn_vector_destroy(&rebuilt);
    /* A kept page: the same bindings, units and ends, its own units left out of the bytes. */
    {
        litryn_inspection_view pages;
        litryn_inspection_work pages_work;
        CHECK(litryn_native_inspection_get(view.inspection, &pages, &pages_work) == LITRYN_OK &&
              pages.pages && pages.pages <= 64 && ends.length == pages.pages + pages.lines + 2);
        size_t first[65];
        const size_t *unit = ends.data;
        CHECK(packet_page_units(wire.data, unit, ends.length, pages.pages, first));
        size_t lengths[256];
        const size_t count = first[1] - first[0];
        CHECK(count >= 1 && count <= 256);
        for (size_t k = 0; k < count; ++k)
        {
            lengths[k] = unit[first[0] + k] - unit[first[0] + k - 1];
        }
        litryn_packet_kept kept[64] = {{0}};
        kept[0] = (litryn_packet_kept){lengths, count};
        litryn_vector partial = {0}, partial_ends = {0};
        CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, kept,
                                                NULL, 16000000, &partial,
                                                &partial_ends) == LITRYN_OK &&
              partial_ends.length == ends.length &&
              !memcmp(partial_ends.data, ends.data, ends.length * sizeof(size_t)));
        const unsigned char *a = wire.data;
        const unsigned char *b = partial.data;
        const size_t from = unit[1];
        const size_t to = unit[first[1] - 1];
        CHECK(to > from && partial.length == wire.length - (to - from) && !memcmp(a, b, from) &&
              !memcmp(a + to, b + from, wire.length - to));
        litryn_vector_destroy(&partial);
        litryn_vector_destroy(&partial_ends);
        /* Lengths that are not the page's refuse. */
        lengths[0] += 1;
        CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, kept,
                                                NULL, 16000000, &partial,
                                                &partial_ends) == LITRYN_ERROR_INVALID_ARGUMENT);
        lengths[0] -= 1;
        kept[0].count = count + 1;
        CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, kept,
                                                NULL, 16000000, &partial,
                                                &partial_ends) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    /* Atomic allocation failure in both directions; admission uses the flat length. */
    test_allocator_state memory = {0};
    size_t sites = 0;
    for (size_t i = 1;; ++i)
    {
        litryn_vector sentinel = {.data = &memory}, sentinel_ends = {.data = &memory};
        memory.fail_on_attempt = memory.attempts + i;
        const litryn_result r = litryn_native_inspection_segments(
            test_allocator_make(&memory), view.inspection, view.interaction, NULL, NULL, 16000000,
            &sentinel, &sentinel_ends);
        memory.fail_on_attempt = 0;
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
    CHECK(sites > 0);
    litryn_vector small = {.data = &memory}, small_ends = {.data = &memory};
    CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, NULL, NULL,
                                            flat.length - 1, &small,
                                            &small_ends) == LITRYN_ERROR_LIMIT &&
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
    const litryn_inspection_limits lim = {SIZE_MAX, SIZE_MAX, 1000, 8000000,
                                          1000,     SIZE_MAX, true, true};
    litryn_vector flat = {0}, wire = {0}, ends = {0};
    CHECK(litryn_native_inspection_encode(system, view.inspection, view.interaction, 16000000,
                                          &flat) == LITRYN_OK);
    CHECK(litryn_native_inspection_segments(system, view.inspection, view.interaction, NULL, NULL,
                                            16000000, &wire, &ends) == LITRYN_OK);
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
    /* The bytes for lines marked in reused: bindings and components, every page's head, then the
     * units of its other lines. */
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
    CHECK(litryn_native_publication_serialize(publication, false, 16000000, &post, &report, NULL) ==
              LITRYN_OK &&
          report.phase == LITRYN_NATIVE_READY && report.packet_bytes && report.svg_bytes);
    const size_t sites = memory->attempts - before;
    const unsigned char *html;
    size_t length;
    CHECK(litryn_native_publication_html(publication, &html, &length) == LITRYN_OK);
    litryn_vector borrowed = {.data = (void *)html, .length = length};
    char relocation[96];
    CHECK(snprintf(relocation, sizeof(relocation), "\"relocation\":[%zu,%zu]", target, selected) >
          0);
    CHECK(scene_occurrences(&borrowed, relocation) == 1 &&
          scene_occurrences(&borrowed, "\"version\":4") == 1);
    unsigned char *copy = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&copy) == LITRYN_OK);
    memcpy(copy, html, length);
    const size_t saved_length = length;
    const size_t live = memory->live_count;
    CHECK(litryn_native_publication_serialize(publication, false, length - 1, &post, &report,
                                              NULL) == LITRYN_ERROR_LIMIT);
    for (size_t i = 1; i <= sites; ++i)
    {
        memory->fail_on_attempt = memory->attempts + i;
        const litryn_result status =
            litryn_native_publication_serialize(publication, false, 16000000, &post, &report, NULL);
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && memory->live_count == live &&
              !memory->metadata_error);
        const unsigned char *retained;
        size_t retained_length;
        CHECK(litryn_native_publication_html(publication, &retained, &retained_length) ==
                  LITRYN_OK &&
              retained == html && retained_length == length && !memcmp(retained, copy, length));
        memory->fail_on_attempt = 0;
    }
    CHECK(litryn_native_publication_serialize(publication, false, 16000000, &post, &report, NULL) ==
          LITRYN_OK);
    CHECK(litryn_native_publication_html(publication, &html, &length) == LITRYN_OK &&
          length == saved_length && !memcmp(html, copy, saved_length));
    litryn_deallocate(litryn_allocator_system(), copy, saved_length, 1);
    ++post.revision;
    CHECK(litryn_native_publication_serialize(publication, true, 16000000, &post, &report, NULL) ==
          LITRYN_OK);
    CHECK(litryn_native_publication_html(publication, &html, &length) == LITRYN_OK && length > 48 &&
          !memcmp(html, "LITRYNU2", 8));
    borrowed = (litryn_vector){.data = (void *)html, .length = length};
    CHECK(scene_occurrences(&borrowed, "\"relocation\":null") == 1);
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

/* Neither movement nor points: the scene's editing index and inspection are assembled from the
 * stories' page chunks (by_page), cell for cell and region for region the ones read and
 * renumbered whole for `publication`, made from q. */
static bool paged_equals_flat(const litryn_native_publication_request *q,
                              const litryn_native_publication *publication, size_t stories)
{
    {
        litryn_native_publication_request bare = *q;
        bare.capture.edit.without_movement = bare.capture.edit.without_points = true;
        bare.scene.edit.without_movement = bare.scene.edit.without_points = true;
        litryn_native_publication *paged = NULL;
        litryn_native_publication_report paged_report;
        CHECK(litryn_native_publication_create(litryn_allocator_system(), &bare, &paged,
                                               &paged_report) == LITRYN_OK);
        litryn_native_scene_view x, y;
        CHECK(litryn_native_scene_get(litryn_native_publication_scene(paged), &x) == LITRYN_OK &&
              litryn_native_scene_get(litryn_native_publication_scene(publication), &y) ==
                  LITRYN_OK &&
              x.story_count == stories);
        litryn_native_edit_view xv, yv;
        CHECK(litryn_native_edit_get(x.interaction, &xv) == LITRYN_OK &&
              litryn_native_edit_get(y.interaction, &yv) == LITRYN_OK && xv.count == yv.count &&
              xv.count && xv.segment_count && xv.targets == yv.targets);
        for (size_t i = 0; i < xv.count; ++i)
        {
            litryn_native_edit_cell a, b;
            CHECK(litryn_native_edit_read_cell(x.interaction, i, &a) == LITRYN_OK &&
                  litryn_native_edit_read_cell(y.interaction, i, &b) == LITRYN_OK);
            CHECK(a.target == b.target && a.cluster == b.cluster && a.start == b.start &&
                  a.navigation_group == b.navigation_group && a.left == b.left && a.top == b.top &&
                  a.right == b.right && a.bottom == b.bottom && a.page == b.page &&
                  a.line == b.line && a.length == b.length && a.kind == b.kind &&
                  a.logical_before_word == b.logical_before_word &&
                  a.logical_after_word == b.logical_after_word && a.rtl == b.rtl &&
                  a.suppressed == b.suppressed && a.singleton_right == b.singleton_right);
        }
        litryn_inspection_view xi, yi;
        litryn_inspection_work xw, yw;
        CHECK(litryn_native_inspection_get(x.inspection, &xi, &xw) == LITRYN_OK &&
              litryn_native_inspection_get(y.inspection, &yi, &yw) == LITRYN_OK &&
              xi.region_count == yi.region_count && xi.region_count &&
              xi.contributor_count == yi.contributor_count);
        for (size_t i = 0; i < xi.region_count; ++i)
        {
            litryn_inspection_region a, b;
            CHECK(litryn_native_inspection_region(x.inspection, i, &a) == LITRYN_OK &&
                  litryn_native_inspection_region(y.inspection, i, &b) == LITRYN_OK);
            CHECK(a.left == b.left && a.top == b.top && a.right == b.right &&
                  a.bottom == b.bottom && a.cluster == b.cluster && a.page == b.page &&
                  a.line == b.line && a.first_contributor == b.first_contributor &&
                  a.contributor_count == b.contributor_count && a.kind == b.kind &&
                  a.ordinary == b.ordinary && a.layout_generated == b.layout_generated &&
                  a.direct_source == b.direct_source && a.edit_state == b.edit_state &&
                  a.edit_target == b.edit_target);
        }
        for (size_t i = 0; i < xi.contributor_count; ++i)
        {
            size_t a, b;
            CHECK(litryn_native_inspection_contributor(x.inspection, i, &a) == LITRYN_OK &&
                  litryn_native_inspection_contributor(y.inspection, i, &b) == LITRYN_OK && a == b);
        }
        litryn_native_publication_destroy(paged);
    }
    return true;
}

/* Pages of one story each, the second story's regions holding command components numbered after
 * the first story's: the placed chunks take the story's component, target, line and cluster
 * bases. */
static bool paged_story_bases(litryn_font_opentype *fonts)
{
    const char *source =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\page(p1,width:6in,height:8in){\n"
        "  \\frame(fa,x:1in,y:1in,width:3in,height:2in)\n"
        "}\n"
        "\\page(p2,width:6in,height:8in){\n"
        "  \\frame(fb,x:1in,y:1in,width:3in,height:2in)\n"
        "}\n"
        "\\story(a,through:[fa]){A \\letter and \\echo{forwarded} words}\n"
        "\\story(b,through:[fb]){B \\echo{more} \\letter and \\repeat{twice} words}\n"
        "\\command(letter){ return doc.text('C') }\n"
        "\\command(echo, takes: inline){ return doc.forward(body) }\n"
        "\\command(repeat, takes: inline){ return "
        "doc.content({doc.forward(body),doc.forward(body)}) }\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                  &graph) == LITRYN_OK &&
          graph.result);
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .publication = 91,
        .fonts = fonts,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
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
          inspection.component_count > 2 && inspection.contributor_count && inspection.pages == 2);
    CHECK(paged_equals_flat(&q, publication, 2));
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    return true;
}

static bool publication_producer_checks(const fixture *f, const litryn_publishing *graph,
                                        litryn_font_opentype *fonts,
                                        const litryn_native_scene *independent)
{
    test_allocation tracking[1024] = {0};
    test_allocator_state memory = {.tracking = tracking, .tracking_capacity = 1024};
    litryn_native_publication_request q = {
        .document = document_request(f),
        .syntax = f->syntax,
        .publication = 91,
        .fonts = fonts,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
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
    CHECK(paged_equals_flat(&q, publication, 4));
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
    CHECK(litryn_publishing_build(litryn_allocator_system(), foreign.source, source_id,
                                  foreign.authored, &foreign_graph) == LITRYN_OK &&
          foreign_graph.result);
    litryn_vector untouched = {0};
    CHECK(litryn_native_scene_facts(litryn_native_publication_scene(publication), foreign.source,
                                    foreign.authored, foreign_graph.result,
                                    litryn_allocator_system(), 16000000, &untouched) != LITRYN_OK);
    CHECK(!untouched.data && !untouched.length);
    litryn_publishing_destroy(foreign_graph.result);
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
    litryn_paragraph_reuse *stores[4] = {0};
    for (size_t i = 0; i < 4; ++i)
    {
        CHECK(litryn_text_layout_reuse_create(litryn_allocator_system(), &stores[i]) == LITRYN_OK);
    }
    q.reuse = stores;
    q.reuse_count = 4;
    for (unsigned warm = 0; warm < 2; ++warm)
    {
        litryn_native_publication *reused = NULL;
        litryn_native_publication_report observed;
        CHECK(litryn_native_publication_create(test_allocator_make(&memory), &q, &reused,
                                               &observed) == LITRYN_OK);
        CHECK(!memcmp(observed.search_used, report.search_used, sizeof(report.search_used)));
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
    q.reuse = NULL;
    q.reuse_count = 0;
    q.publication = 93;
    new_identity = NULL;
    CHECK(litryn_native_publication_create(test_allocator_make(&memory), &q, &new_identity,
                                           &new_report) == LITRYN_OK);
    CHECK(scene_facts_checks(litryn_native_publication_scene(new_identity), independent, graph, f));
    litryn_native_publication_destroy(new_identity);
    litryn_font_opentype_destroy(other_fonts);
    CHECK(other_font_memory.allocations == other_font_memory.deallocations);
    for (size_t i = 0; i < 4; ++i)
    {
        litryn_text_layout_reuse_destroy(stores[i]);
    }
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
    const char *bodies[] = {"A\\newline{}B\\newline{}C", "\\blankline{}", "\\gap{}", "\\newline{}"};
    for (size_t kind = 0; kind < 4; ++kind)
    {
        char source[2048];
        const int n = snprintf(
            source, sizeof(source),
            "\\style(basic, font-family:\"Tinos\",font-size:12pt, "
            "objective:fit-first,align:justify,composer:line)\n"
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
        CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                      &graph) == LITRYN_OK &&
              graph.result);
        litryn_native_publication_request q = {
            .document = document_request(&f),
            .syntax = f.syntax,
            .fonts = fonts,
            .publication = 109,
            .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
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
        litryn_publishing_destroy(graph.result);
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
        stories[i] = (litryn_native_html_story){model.stories[i].id,
                                                litryn_render_frame_semantics(children[i].frame),
                                                &children[i].edits,
                                                children[i].layout.overset,
                                                false,
                                                0,
                                                NULL,
                                                NULL,
                                                NULL,
                                                0,
                                                NULL};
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
                                      .resource_namespace = view.identity.resources,
                                      .measure = LITRYN_LAYOUT_ONE_INCH * 6,
                                      .page_extent = LITRYN_LAYOUT_ONE_INCH * 8};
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
    CHECK(scene_occurrences(&html, "{\"version\":4,") == 1 &&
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
          sections.length > 48 && !memcmp(sections.data, "LITRYNU2", 8));
    size_t lengths[5] = {0};
    for (size_t i = 0; i < 5; ++i)
    {
        for (size_t k = 0; k < 8; ++k)
        {
            lengths[i] = lengths[i] * 256 + ((const unsigned char *)sections.data)[8 + i * 8 + k];
        }
    }
    CHECK(lengths[0] + lengths[1] + lengths[2] + lengths[4] == sections.length - 48 &&
          lengths[3] == html.length);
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

/* A named composition resolves through the normal document validator and
 * must paint exactly like the same independently authored root configuration. */
static bool native_named_composition(litryn_font_opentype *fonts)
{
    fixture f[2];
    litryn_publishing_report graph[2];
    litryn_document_report document[2];
    litryn_native_presentation p[2] = {0};
    litryn_text_display_view display[2];
    for (unsigned named = 0; named < 2; ++named)
    {
        char text[2048];
        const char settings[] = "hyphenate:true,word-spacing:(min:90%,max:120%)";
        const int length = snprintf(
            text, sizeof(text),
            "\\style(basic, "
            "font-family:\"Tinos\",font-size:12pt,language:\"en-US\",objective:fit-first,align:"
            "justify%s%s)\n"
            "\\document(style: basic)\n"
            "\\style(body,font-weight:400%s%s%s)\n"
            "\\page(p,width:6in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:2in,height:5in,inset:0in,gutter:0in,columns:1)\n"
            "}\n"
            "\\story(s,through:[f]){\\block(body,composer:line){Extraordinary "
            "typography preserves reproducible paragraph composition across native frames.}}\n"
            "\n",
            named ? "" : ",", named ? "" : settings, named ? "," : "", named ? settings : "", "");
        CHECK(length > 0 && (size_t)length < sizeof(text));
        CHECK(create(&f[named], text, 0));
        CHECK(litryn_publishing_build(litryn_allocator_system(), f[named].source, source_id,
                                      f[named].authored, &graph[named]) == LITRYN_OK &&
              graph[named].result);
        litryn_document_request request = document_request(&f[named]);
        request.document.publishing = graph[named].result;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &document[named]) ==
                  LITRYN_OK &&
              document[named].result);
        /* The document's settings are the story's; a named block's are its paragraphs'. */
        litryn_composition_spec policy;
        CHECK(litryn_document_composition(document[named].result, &policy) == LITRYN_OK &&
              (named || (policy.hyphenation && policy.optimized && policy.justify &&
                         LITRYN_RANGE_STRETCH(policy.word_spacing) == 20 &&
                         LITRYN_RANGE_SHRINK(policy.word_spacing) == 10)));
        const litryn_live_native_policy native = {
            .fonts = fonts, .publishing = graph[named].result, .direct_story = true};
        litryn_native_report report;
        CHECK(
            litryn_native_presentation_capture(
                litryn_allocator_system(), document[named].result, f[named].source, f[named].syntax,
                f[named].authored, 91, &native,
                (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
                &p[named], &report) == LITRYN_OK &&
            !p[named].layout.overset);
        CHECK(litryn_text_display_get(litryn_render_frame_display(p[named].frame),
                                      &display[named]) == LITRYN_OK);
    }
    CHECK(display[0].line_count > 1 && display[0].line_count == display[1].line_count &&
          display[0].draw_count == display[1].draw_count);
    for (size_t i = 0; i < display[0].line_count; ++i)
    {
        const litryn_glyph_geometry_line a = display[0].lines[i], b = display[1].lines[i];
        CHECK(a.logical_start == b.logical_start && a.logical_length == b.logical_length &&
              a.baseline == b.baseline && a.logical_inline_advance == b.logical_inline_advance);
    }
    for (size_t i = 0; i < display[0].draw_count; ++i)
    {
        const litryn_glyph_geometry_glyph a = litryn_text_display_draw_at(&display[0], i).geometry,
                                          b = litryn_text_display_draw_at(&display[1], i).geometry;
        CHECK(a.glyph == b.glyph && a.face.value == b.face.value &&
              a.inline_origin == b.inline_origin && a.block_origin == b.block_origin &&
              a.horizontal_scale_numerator == b.horizontal_scale_numerator &&
              a.horizontal_scale_denominator == b.horizontal_scale_denominator);
    }
    for (unsigned i = 0; i < 2; ++i)
    {
        litryn_native_presentation_destroy(&p[i]);
        litryn_document_destroy(document[i].result);
        litryn_publishing_destroy(graph[i].result);
        destroy(&f[i]);
    }
    return true;
}

/* Exact independently specified Q31.32 leading/spacing, with cold and warm
 * native composition. The style reference changes real frame placement. */
static bool native_paragraph_styles(litryn_font_opentype *fonts)
{
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_text_layout_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
    for (unsigned variant = 0; variant < 6; ++variant)
    {
        char text[2048];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic, "
            "font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:justify)\n"
            "\\document(style: basic)\n"
            "\\style(base,font-weight:400,leading:%s,space-before:3pt,space-after:7pt,composer:"
            "line)\n"
            "\\style(child,base:base,font-weight:400,space-before:0pt,space-after:0pt)\n"
            "\\page(p,width:6in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:3in,height:5in,inset:0in,gutter:0in,columns:1)\n"
            "}\n"
            "\\story(s,through:[f]){\\block(%s){%s}}\n"
            "\n",
            variant == 3   ? "0.000000000001pt"
            : variant == 2 ? "1pt"
                           : "26pt",
            variant == 1 || variant == 4 ? "child" : "base",
            variant == 4   ? "A\\newline{}B\\block(base){C\\newline{}D}"
            : variant == 5 ? "\\block(child){A\\newline{}B}C\\newline{}D"
                           : "A\\newline{}B\n\nC\\newline{}D");
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        CHECK(create(&f, text, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                      &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        litryn_document_report document;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &document) ==
                  LITRYN_OK &&
              document.result);
        for (unsigned pass = 0; pass < (variant == 3 ? 1u : 3u); ++pass)
        {
            const litryn_live_native_policy policy = {.fonts = fonts,
                                                      .publishing = graph.result,
                                                      .direct_story = true,
                                                      .reuse = pass ? reuse : NULL};
            litryn_native_presentation p = {0};
            litryn_native_report report;
            const litryn_result result = litryn_native_presentation_capture(
                litryn_allocator_system(), document.result, f.source, f.syntax, f.authored, 91,
                &policy,
                (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
                &p, &report);
            if (variant == 3)
            {
                CHECK(result == LITRYN_ERROR_LIMIT && !p.frame);
                continue;
            }
            if (result != LITRYN_OK || p.layout.overset)
            {
                fprintf(
                    stderr,
                    "paragraph style variant %u pass %u result %d phase %u layout %u overset %d\n",
                    variant, pass, result, report.phase, report.layout.phase, p.layout.overset);
            }
            CHECK(result == LITRYN_OK && !p.layout.overset);
            litryn_text_display_view d;
            CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
                  d.line_count == 4);
            /* 26pt rounds to 1550960412. Its 10:3 minimum baseline split is
             * 1193046471 above + 357913941 below. 3pt/7pt round independently. */
            const litryn_layout_unit before = variant == 1 ? 0 : 178956971;
            const litryn_layout_unit after = variant == 1 ? 0 : 417566265;
            /* The first paragraph stands at its frame's top, which drops its before-space
             * (LANGUAGE_12 §7); the second keeps it. */
            for (size_t i = 0; i < 4; ++i)
            {
                litryn_layout_unit top = LITRYN_LAYOUT_ONE_INCH +
                                         (litryn_layout_unit)i * 1550960412 +
                                         (litryn_layout_unit)(i / 2) * (before + after);
                if (variant >= 4)
                    top = LITRYN_LAYOUT_ONE_INCH + (litryn_layout_unit)i * 1550960412 +
                          (i >= 2 ? 178956971 : 0);
                if (variant == 2)
                {
                    CHECK(d.lines[i].block_end - d.lines[i].block_start > 59652324);
                }
                else
                {
                    CHECK(d.lines[i].block_start == top &&
                          d.lines[i].baseline == top + 1193046471 &&
                          d.lines[i].block_end == top + 1550960412);
                }
            }
            /* Variants4/5 have identical resolved text/metrics/flow despite
             * different source scopes. Reuse must compare values, not wrappers. */
            CHECK(pass != 1 || p.layout.reuse_hits == (variant == 5 ? 2u : 0u));
            CHECK(pass != 2 || p.layout.reuse_hits == 2);
            litryn_native_presentation_destroy(&p);
        }
        litryn_document_destroy(document.result);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    litryn_text_layout_reuse_destroy(reuse);
    return true;
}

/* A rejected early frame must recompose at the actual wider destination,
 * with fresh native cells and exact cold/warm paint, under either composer. */
/* LANGUAGE_12 §7 from source: a frame's top drops a paragraph's space-before, keeps it after
 * `break-before: page` and keeps a box's top inset; a boxed list whose item's space reaches its
 * column's end starts the next column, its marker with its item (a marker keeps with its item),
 * so its box opens there with its top inset and nothing else before it, as the independent
 * placement check agrees. 3pt rounds to 178956971 and 6pt to 357913941. */
static bool native_region_tops(litryn_font_opentype *fonts)
{
    static const char listed[] = "\\block(base){A\\newline{}B\\newline{}C\\newline{}D}"
                                 "\n\n\\block(boxed){\\list{\\item{E}}}";
    static const char *const bodies[] = {"\\block(base){A}", "\\block(boxed){A}",
                                         "\\block(opener){A}", listed};
    static const litryn_layout_unit tops[] = {0, 357913941, 178956971, 357913941};
    for (size_t variant = 0; variant < sizeof(bodies) / sizeof(*bodies); ++variant)
    {
        char text[2048];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic, "
            "font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:justify)\n"
            "\\document(style: basic)\n"
            "\\style(base,font-weight:400,leading:26pt,space-before:3pt,space-after:0pt,"
            "composer:line)\n"
            "\\style(boxed,base:base,fill:black,inset:(top:6pt))\n"
            "\\style(opener,base:base,break-before:page)\n"
            "\\page(p,width:8in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:6in,height:1.5in,inset:0in,gutter:0.5in,columns:2)\n"
            "}\n"
            "\\story(s,through:[f]){%s}\n"
            "\n",
            bodies[variant]);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        CHECK(create(&f, text, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                      &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        litryn_document_report document;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &document) ==
                  LITRYN_OK &&
              document.result);
        const litryn_live_native_policy policy = {
            .fonts = fonts, .publishing = graph.result, .direct_story = true};
        litryn_native_presentation p = {0};
        litryn_native_report report;
        const litryn_result result = litryn_native_presentation_capture(
            litryn_allocator_system(), document.result, f.source, f.syntax, f.authored, 91, &policy,
            (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000}, &p,
            &report);
        if (result != LITRYN_OK || p.layout.overset)
            fprintf(stderr, "region top variant %zu result %d phase %u layout %u\n", variant,
                    result, report.phase, report.layout.phase);
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
              d.line_count >= 1);
        const size_t last = d.line_count - 1;
        if (d.lines[last].block_start != LITRYN_LAYOUT_ONE_INCH + tops[variant])
            fprintf(stderr, "region top variant %zu line %zu at %lld\n", variant, last,
                    (long long)d.lines[last].block_start);
        CHECK(d.lines[last].block_start == LITRYN_LAYOUT_ONE_INCH + tops[variant]);
        if (variant == 3)
        {
            /* A, B, C and D fill the first column; the item stands in the second. */
            CHECK(d.lines[0].block_start == LITRYN_LAYOUT_ONE_INCH && d.line_boxes &&
                  d.line_boxes[last].left > d.line_boxes[0].left);
        }
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    return true;
}

/* `column-balance` (LANGUAGE_12 §5) from source: six 18pt lines in a two-column frame 2in high
 * all stand in its first column, and with `column-balance:true` three in each, the second
 * column's first at the frame's top; without the frame holding the last line, nothing moves.
 * The independent placement check accepts the balanced plan. */
static bool native_column_balance(litryn_font_opentype *fonts)
{
    for (unsigned variant = 0; variant < 3; ++variant)
    {
        char text[2048];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic, "
            "font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
            "\\document(style: basic)\n"
            "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line)\n"
            "\\page(p,width:8in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in,gutter:0.5in,columns:2%s)\n"
            "%s"
            "}\n"
            "\\story(s,through:[f%s]){\\block(base){A\\newline{}B\\newline{}C\\newline{}"
            "D\\newline{}E\\newline{}F%s}}\n"
            "\n",
            variant ? ",column-balance:true" : "",
            variant == 2 ? "  \\frame(g,x:1in,y:4in,width:6in,height:2in,columns:2)\n" : "",
            variant == 2 ? ",g" : "",
            variant == 2 ? "\\newline{}G\\newline{}H\\newline{}I\\newline{}J\\newline{}K\\newline{}"
                           "L\\newline{}M\\newline{}N\\newline{}O\\newline{}P\\newline{}"
                           "Q\\newline{}R\\newline{}S\\newline{}T\\newline{}U\\newline{}V"
                         : "");
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        CHECK(create(&f, text, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                      &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        litryn_document_report document;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &document) ==
                  LITRYN_OK &&
              document.result);
        const litryn_live_native_policy policy = {
            .fonts = fonts, .publishing = graph.result, .direct_story = true};
        litryn_native_presentation p = {0};
        litryn_native_report report;
        const litryn_result result = litryn_native_presentation_capture(
            litryn_allocator_system(), document.result, f.source, f.syntax, f.authored, 91, &policy,
            (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000}, &p,
            &report);
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
              d.line_boxes && d.line_count == (variant == 2 ? 22u : 6u));
        /* Each column's lines stand one pitch apart from the frame's top. */
        const litryn_layout_unit pitch = d.lines[1].block_start - d.lines[0].block_start;
        CHECK(d.lines[0].block_start == LITRYN_LAYOUT_ONE_INCH && pitch > 0);
        for (size_t i = 0; i < 6; ++i)
        {
            const size_t row = variant == 1 ? i % 3 : i;
            if (d.lines[i].block_start != d.lines[0].block_start + (litryn_layout_unit)row * pitch)
                fprintf(stderr, "column balance variant %u line %zu at %lld\n", variant, i,
                        (long long)d.lines[i].block_start);
            CHECK(d.lines[i].block_start ==
                  d.lines[0].block_start + (litryn_layout_unit)row * pitch);
            CHECK((d.line_boxes[i].left > d.line_boxes[0].left) == (variant == 1 && i >= 3));
        }
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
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
    CHECK(litryn_publishing_build(litryn_allocator_system(), f->source, source_id, f->authored,
                                  graph) == LITRYN_OK &&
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
    const litryn_live_native_policy policy = {
        .fonts = fonts, .publishing = graph->result, .direct_story = true};
    *p = (litryn_native_presentation){0};
    *result = litryn_native_presentation_capture(
        litryn_allocator_system(), document->result, f->source, f->syntax, f->authored, 91, &policy,
        (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000}, p,
        report);
    return true;
}

/* `split: n` (LANGUAGE_12 §4) from source: six 18pt lines split in two lanes of a 6in column,
 * half an inch apart, are 2.75in wide each, three lines in each lane from the frame's top; a
 * right-to-left paragraph's first lane is at the column's right. Line boxes are the lanes, as high
 * as the band, and each line's column box is the frame's; each line starts at its lane's edge. The
 * paragraph's box paints across the column, as high as the band. Located refusals: a thread of
 * frames whose columns differ in width, lanes wider than the column, a drop cap, a list item, and
 * lanes out of range (at the value). */
static bool native_split_lanes(litryn_font_opentype *fonts)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    for (unsigned variant = 0; variant < 7; ++variant)
    {
        const bool rtl = variant == 1;
        char text[2048];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic, "
            "font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
            "\\document(style: basic)\n"
            "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line,"
            "split:%s,split-gutter:0.5in%s)\n"
            "\\style(for: \\list, split: 2)\n"
            "\\page(p,width:8in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in)\n"
            "%s"
            "}\n"
            "\\story(s,through:[f%s]){\\block(base){%s%s}%s}\n"
            "\n",
            variant == 3   ? "16"
            : variant == 6 ? "17"
                           : "2",
            variant == 4 ? ",drop-cap:2" : "",
            variant == 2 ? "  \\frame(g,x:1in,y:4in,width:5in,height:2in,inset:0in)\n" : "",
            variant == 2 ? ",g" : "", variant == 5 ? "\\list{\\item{" : "",
            rtl ? "\xd7\x90\\newline{}\xd7\x91\\newline{}\xd7\x92\\newline{}\xd7\x93\\newline{}"
                  "\xd7\x94\\newline{}\xd7\x95"
                : "Alpha\\newline{}B\\newline{}C\\newline{}D\\newline{}E\\newline{}F",
            variant == 5 ? "}}" : "");
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        if (variant == 6)
        {
            /* Seventeen lanes: refused at the value. */
            CHECK(create(&f, text, 0));
            litryn_publishing_report graph;
            CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id,
                                          f.authored, &graph) == LITRYN_OK &&
                  !graph.result && graph.hint == LITRYN_PUBLISHING_HINT_SPLIT &&
                  !memcmp(text + graph.origin.start, "17", 2) && graph.origin.length == 2);
            destroy(&f);
            continue;
        }
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        if (variant >= 2)
        {
            /* Located at the paragraph, with the hint naming why. */
            const char *at = strstr(text, "\\block(base){") + strlen("\\block(base){");
            if (result != LITRYN_ERROR_INVALID_ARGUMENT || !report.has_origin)
                fprintf(stderr, "split refusal %u: %d %d\n", variant, (int)result,
                        (int)report.has_origin);
            CHECK(result == LITRYN_ERROR_INVALID_ARGUMENT && report.has_origin &&
                  report.hint == (variant <= 3 ? LITRYN_PUBLISHING_HINT_SPLIT_COLUMNS
                                               : LITRYN_PUBLISHING_HINT_SPLIT_PARAGRAPH) &&
                  report.layout.refusal == (variant <= 3
                                                ? LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_COLUMNS
                                                : LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_PARAGRAPH));
            CHECK(variant == 5 ||
                  (report.origin.start <= (size_t)(at - text) &&
                   (size_t)(at - text) < report.origin.start + report.origin.length + 1));
            litryn_native_presentation_destroy(&p);
            litryn_document_destroy(document.result);
            litryn_publishing_destroy(graph.result);
            destroy(&f);
            continue;
        }
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
              d.line_boxes && d.line_columns && d.line_count == 6);
        const litryn_layout_unit pitch = inch / 4; /* 18pt. */
        const litryn_layout_unit lane = inch * 11 / 4;
        for (size_t i = 0; i < 6; ++i)
        {
            const size_t row = i % 3, which = i / 3;
            const litryn_layout_unit left =
                inch + (rtl ? 1 - (litryn_layout_unit)which : (litryn_layout_unit)which) *
                           (lane + inch / 2);
            if (d.lines[i].block_start != inch + (litryn_layout_unit)row * pitch ||
                d.line_boxes[i].left != left)
                fprintf(stderr, "split lanes variant %u line %zu at %lld, %lld\n", variant, i,
                        (long long)d.lines[i].block_start, (long long)d.line_boxes[i].left);
            CHECK(d.lines[i].block_start == inch + (litryn_layout_unit)row * pitch);
            CHECK(d.line_boxes[i].left == left && d.line_boxes[i].right == left + lane &&
                  d.line_boxes[i].top == inch && d.line_boxes[i].bottom == inch + 3 * pitch);
            CHECK(d.line_columns[i].left == inch && d.line_columns[i].right == 7 * inch &&
                  d.line_columns[i].top == inch && d.line_columns[i].bottom == 3 * inch);
            /* Start-aligned: each line at its lane's start edge. */
            CHECK(rtl ? d.lines[i].inline_origin >= left &&
                            d.lines[i].inline_origin + d.lines[i].logical_inline_advance <=
                                left + lane
                      : d.lines[i].inline_origin == left);
        }
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    /* The paragraph's box across the column, from the band's top to its bottom. */
    static const char boxed[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line,split:2,"
        "split-gutter:0.5in,fill:(r:222,g:203,b:164))\n"
        "\\page(p,width:8in,height:8in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(base){A\\newline{}B\\newline{}C\\newline{}D\\newline{}E}}"
        "\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, boxed, &svg, &publication, &graph, &f));
    if (scene_occurrences(&svg, "\" d=\"M 1.000000000 1.000000000 L 7.000000000 1.000000000 L "
                                "7.000000000 1.750000000 L 1.000000000 1.750000000 Z\"") != 1)
        fprintf(stderr, "%.*s\n", (int)svg.length, (const char *)svg.data);
    CHECK(scene_occurrences(&svg, "data-graphic=") == 1 &&
          scene_occurrences(&svg, "\" d=\"M 1.000000000 1.000000000 L 7.000000000 1.000000000 L "
                                  "7.000000000 1.750000000 L 1.000000000 1.750000000 Z\"") == 1);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    printf("PASS split lanes from source: lane boxes and origins, right to left, the box across "
           "the column, located refusals\n");
    return true;
}

/* A table's cell is never split (LANGUAGE_12 §8): a cell whose style sets `split` is refused at
 * its paragraph, as a split list item is. */
static bool native_split_in_table(litryn_font_opentype *fonts)
{
    static const char text[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\style(two,split:2,split-gutter:0.25in)\n"
        "\\page(p,width:8in,height:8in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[f]){\\table{\\row{\\cell(style:two){Alpha\\newline{}Beta} | B}}}\n";
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report document;
    litryn_native_presentation p;
    litryn_native_report report;
    litryn_result result;
    CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
    const size_t at = (size_t)(strstr(text, "Alpha") - text);
    CHECK(result == LITRYN_ERROR_INVALID_ARGUMENT && report.has_origin &&
          report.hint == LITRYN_PUBLISHING_HINT_SPLIT_PARAGRAPH &&
          report.layout.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_PARAGRAPH &&
          report.origin.start <= at && at < report.origin.start + report.origin.length + 1);
    litryn_native_presentation_destroy(&p);
    litryn_document_destroy(document.result);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    /* A band at its column's top, then a line in no lane: it starts below the band. */
    static const char after[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\style(two,split:2,split-gutter:0.25in)\n"
        "\\page(p,width:8in,height:8in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(two){A\\newline{}B\\newline{}C\\newline{}D}\n\n"
        "After.}\n";
    CHECK(split_capture(fonts, after, &f, &graph, &document, &p, &report, &result));
    CHECK(result == LITRYN_OK && !p.layout.overset);
    litryn_text_display_view d;
    CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
          d.line_count == 5);
    const litryn_layout_unit quarter = LITRYN_LAYOUT_ONE_INCH / 4;
    static const int tops[] = {0, 1, 0, 1, 2};
    for (size_t i = 0; i < 5; ++i)
    {
        CHECK(d.lines[i].block_start == LITRYN_LAYOUT_ONE_INCH + tops[i] * quarter);
    }
    litryn_native_presentation_destroy(&p);
    litryn_document_destroy(document.result);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    printf("PASS a split table cell is refused at its paragraph; a line after a band at its "
           "column's top starts below it\n");
    return true;
}

/* Lane widths that do not divide (`split`, LANGUAGE_12 §4): the omitted gutter is 1 em of the
 * paragraph's own font size, 12pt or 24pt, and each lane is the column less it, over two, rounded
 * down. A three-column frame whose width does not divide puts its columns up to a unit apart: a
 * split paragraph running through all three keeps one lane width, its lanes inside each column,
 * from its left, or right to left from its right. */
static bool native_split_rounding(litryn_font_opentype *fonts)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    for (unsigned variant = 0; variant < 5; ++variant)
    {
        const bool columns = variant == 2 || variant == 3, rtl = variant == 3,
                   indented = variant == 4;
        char lines[1024] = "";
        for (size_t i = 0; i < (columns ? 24u : 6u); ++i)
        {
            strcat(lines, i ? "\\newline{}" : "");
            strcat(lines, rtl ? "\xd7\x90" : "A");
        }
        char text[2048];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
            "\\document(style: basic)\n"
            "\\style(base,leading:%s,space-before:0pt,space-after:0pt,composer:line,split:2%s)\n"
            "\\page(p,width:8in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:6in,height:%s,inset:0in%s)\n"
            "}\n"
            "\\story(s,through:[f]){\\block(base){%s}}\n",
            variant == 1 ? "30pt" : "18pt",
            columns        ? ",split-gutter:0.1in"
            : variant == 1 ? ",font-size:24pt"
            : indented     ? ",split-gutter:0.5in,first-indent:0.25in,end-indent:0.25in"
                           : "",
            columns ? "1in" : "2in", columns ? ",gutter:0.25in,columns:3" : "", lines);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
              d.line_columns && d.line_count == (columns ? 24u : 6u));
        if (indented)
        {
            /* Each lane is a column of 2.75in: its lines end a quarter inch short of it, and the
             * first line alone, in the first lane, starts a quarter inch in. */
            const litryn_layout_unit lane = inch * 11 / 4;
            for (size_t i = 0; i < 6; ++i)
            {
                const litryn_layout_unit left = inch + (i < 3 ? 0 : lane + inch / 2);
                CHECK(d.line_boxes[i].left == left && d.line_boxes[i].right == left + lane &&
                      d.lines[i].inline_origin == left + (i ? 0 : inch / 4));
            }
        }
        else if (!columns)
        {
            /* 12pt and 24pt are a sixth and a third of an inch, rounded to the nearest unit. */
            const litryn_layout_unit gutter = variant ? 1431655765 : 715827883;
            const litryn_layout_unit lane = (6 * inch - gutter) / 2;
            CHECK((6 * inch - gutter) % 2 != 0); /* It does not divide. */
            for (size_t i = 0; i < 6; ++i)
            {
                const litryn_layout_unit left = inch + (i < 3 ? 0 : lane + gutter);
                if (d.line_boxes[i].left != left || d.line_boxes[i].right != left + lane)
                    fprintf(stderr, "split rounding %u line %zu: %lld to %lld\n", variant, i,
                            (long long)d.line_boxes[i].left, (long long)d.line_boxes[i].right);
                CHECK(d.line_boxes[i].left == left && d.line_boxes[i].right == left + lane &&
                      d.lines[i].block_start == d.lines[i % 3].block_start);
            }
        }
        else
        {
            const litryn_layout_unit lane = d.line_boxes[0].right - d.line_boxes[0].left;
            for (size_t i = 0; i < 24; ++i)
            {
                const litryn_line_box box = d.line_boxes[i], column = d.line_columns[i];
                const bool first = (i % 8) < 4;
                CHECK(box.right - box.left == lane && box.left >= column.left &&
                      box.right <= column.right && column.frame == box.frame);
                const litryn_layout_unit gutter = 429496730; /* 0.1in, rounded. */
                CHECK(rtl ? box.right == column.right - (first ? 0 : lane + gutter)
                          : box.left == column.left + (first ? 0 : lane + gutter));
                if (i % 8)
                    CHECK(column.left == d.line_columns[i - 1].left);
                else if (i)
                    CHECK(column.left > d.line_columns[i - 1].right);
            }
        }
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    printf("PASS split lane rounding: a 1em gutter of the paragraph's own size, lanes rounded "
           "down, one lane width through columns a unit apart, left and right to left, a first "
           "indent on the first line in the first lane\n");
    return true;
}

/* `span` (LANGUAGE_12 §4) from source: in a two-column frame 6in wide, its columns 2.75in half an
 * inch apart, a spanning title is one line across both columns at the frame's top, and the six
 * 18pt lines below it, the frame's last band, balance three and three (column-balance). Line boxes
 * are the regions: the span's the frame's width and the title's height, the columns' from its foot
 * to the frame's. The title's box paints across the span. In one-column frames, even of two
 * widths, a span is its column. Located refusals: span: 17 at the value, frames of another column
 * count, a split span and a spanning list item at the paragraph. */
static bool native_span_bands(litryn_font_opentype *fonts)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    for (unsigned variant = 0; variant < 6; ++variant)
    {
        char text[2048];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
            "\\document(style: basic)\n"
            "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line)\n"
            "\\style(wide,base:base,span:%s%s)\n"
            "\\style(for: \\list, span: all)\n"
            "\\page(p,width:8in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in,gutter:0.5in,columns:%s,"
            "column-balance:true)\n"
            "%s"
            "}\n"
            "\\story(s,through:[f%s]){%s\\block(wide){Title}\n\n\\block(base){A\\newline{}"
            "B\\newline{}"
            "C\\newline{}D\\newline{}E\\newline{}F}%s}\n",
            variant == 2 ? "17" : "all", variant == 4 ? ",split:2" : "", variant == 1 ? "1" : "2",
            variant == 3   ? "  \\frame(g,x:1in,y:4in,width:6in,height:2in,inset:0in,columns:3)\n"
            : variant == 1 ? "  \\frame(g,x:1in,y:4in,width:4in,height:2in,inset:0in)\n"
                           : "",
            variant == 1 || variant == 3 ? ",g" : "",
            variant == 5 ? "\\list{\\item{Item}}\n\n" : "", "");
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        if (variant == 2)
        {
            CHECK(create(&f, text, 0));
            litryn_publishing_report graph;
            CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id,
                                          f.authored, &graph) == LITRYN_OK &&
                  !graph.result && graph.hint == LITRYN_PUBLISHING_HINT_SPAN &&
                  !memcmp(text + graph.origin.start, "17", 2) && graph.origin.length == 2);
            destroy(&f);
            continue;
        }
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        if (variant >= 3)
        {
            if (result != LITRYN_ERROR_INVALID_ARGUMENT || !report.has_origin)
                fprintf(stderr, "span refusal %u: %d %d\n", variant, (int)result,
                        (int)report.has_origin);
            CHECK(result == LITRYN_ERROR_INVALID_ARGUMENT && report.has_origin &&
                  report.hint == (variant == 3 ? LITRYN_PUBLISHING_HINT_SPAN_COLUMNS
                                               : LITRYN_PUBLISHING_HINT_SPAN_PARAGRAPH));
            litryn_native_presentation_destroy(&p);
            litryn_document_destroy(document.result);
            litryn_publishing_destroy(graph.result);
            destroy(&f);
            continue;
        }
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
              d.line_boxes && d.line_count == 7);
        const litryn_layout_unit pitch = inch / 4;
        if (variant == 1)
        {
            /* One column: the title is its first line, the rest under it. */
            for (size_t i = 0; i < 7; ++i)
                CHECK(d.lines[i].block_start == inch + (litryn_layout_unit)i * pitch &&
                      d.line_boxes[i].left == inch && d.line_boxes[i].right == 7 * inch);
        }
        else
        {
            CHECK(d.line_boxes[0].left == inch && d.line_boxes[0].right == 7 * inch &&
                  d.line_boxes[0].top == inch && d.line_boxes[0].bottom == inch + pitch &&
                  d.lines[0].block_start == inch);
            for (size_t i = 1; i < 7; ++i)
            {
                const size_t row = (i - 1) % 3, column = (i - 1) / 3;
                const litryn_layout_unit left = inch + (litryn_layout_unit)column * inch * 13 / 4;
                if (d.lines[i].block_start != inch + pitch + (litryn_layout_unit)row * pitch ||
                    d.line_boxes[i].left != left)
                    fprintf(stderr, "span line %zu at %lld, %lld\n", i,
                            (long long)d.lines[i].block_start, (long long)d.line_boxes[i].left);
                CHECK(d.lines[i].block_start == inch + pitch + (litryn_layout_unit)row * pitch &&
                      d.line_boxes[i].left == left &&
                      d.line_boxes[i].right == left + inch * 11 / 4 &&
                      d.line_boxes[i].top == inch + pitch && d.line_boxes[i].bottom == 3 * inch);
            }
        }
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    static const char boxed[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line)\n"
        "\\style(wide,base:base,span:all,fill:(r:222,g:203,b:164))\n"
        "\\page(p,width:8in,height:8in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in,gutter:0.5in,columns:2)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(wide){Title}\n\n\\block(base){A\\newline{}B}}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, boxed, &svg, &publication, &graph, &f));
    const char *rect = "\" d=\"M 1.000000000 1.000000000 L 7.000000000 1.000000000 L "
                       "7.000000000 1.250000000 L 1.000000000 1.250000000 Z\"";
    if (scene_occurrences(&svg, rect) != 1)
        fprintf(stderr, "%.*s\n", (int)svg.length, (const char *)svg.data);
    CHECK(scene_occurrences(&svg, "data-graphic=") == 1 && scene_occurrences(&svg, rect) == 1);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    printf("PASS span bands from source: a title across the columns, the band below balanced, "
           "region boxes, the box across the span, one-column frames, located refusals\n");
    return true;
}

/* `span` in a three-column frame whose width does not divide, its columns up to a unit apart: a
 * spanning title is one line from the first column's left to the last column's right; a right-to-
 * left `span: 2` stands across the last two columns; a heading spans as any paragraph. A spanning
 * paragraph with a drop cap is refused at the paragraph. */
static bool native_span_edges(litryn_font_opentype *fonts)
{
    for (unsigned variant = 0; variant < 4; ++variant)
    {
        const bool rtl = variant == 1, heading = variant == 2, cap = variant == 3;
        char lines[1024] = "";
        for (size_t i = 0; i < 18; ++i)
        {
            strcat(lines, i ? "\\newline{}" : "");
            strcat(lines, rtl ? "\xd7\x90" : "A");
        }
        const char *title =
            rtl ? "\xd7\x90\xd7\x91\xd7\x92 \xd7\x93\xd7\x94\xd7\x95 \xd7\x96\xd7\x97\xd7\x98 "
                  "\xd7\x99\xd7\x9b\xd7\x9c \xd7\x9e\xd7\xa0\xd7\xa1 \xd7\xa2\xd7\xa4\xd7\xa6 "
                  "\xd7\xa7\xd7\xa8\xd7\xa9 \xd7\x90\xd7\x91\xd7\x92 \xd7\x93\xd7\x94\xd7\x95"
                : "A spanning title of some words";
        char text[4096];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
            "\\document(style: basic)\n"
            "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line)\n"
            "\\style(wide,base:base,span:%s)\n"
            "\\style(for: \\heading, span: all, font-size: 12pt, leading: 18pt, space-before: 0pt, "
            "space-after: 0pt)\n"
            "\\page(p,width:8in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in,gutter:0.25in,columns:3)\n"
            "}\n"
            "\\story(s,through:[f]){%s%s%s\n\n\\block(base){%s}}\n",
            rtl   ? "2"
            : cap ? "all,drop-cap:2"
                  : "all",
            heading ? "\\heading{" : "\\block(wide){", title, "}", lines);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        if (cap)
        {
            CHECK(result == LITRYN_ERROR_INVALID_ARGUMENT && report.has_origin &&
                  report.hint == LITRYN_PUBLISHING_HINT_SPAN_PARAGRAPH);
        }
        else
        {
            CHECK(result == LITRYN_OK && !p.layout.overset);
            litryn_text_display_view d;
            CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
                  d.line_boxes);
            if (d.line_count != 19)
                fprintf(stderr, "span edges %u: %zu lines\n", variant, d.line_count);
            CHECK(d.line_count == 19);
            /* The columns, from the body's lines: seven, seven and four. */
            litryn_layout_unit lefts[3] = {0}, rights[3] = {0};
            size_t found = 0;
            for (size_t i = 1; i < 19; ++i)
            {
                size_t c = 0;
                while (c < found && lefts[c] != d.line_boxes[i].left)
                    ++c;
                if (c == found)
                {
                    CHECK(found < 3);
                    lefts[found] = d.line_boxes[i].left;
                    rights[found++] = d.line_boxes[i].right;
                }
                CHECK(d.line_boxes[i].top == d.line_boxes[0].bottom);
            }
            CHECK(found == 3 && lefts[0] < lefts[1] && lefts[1] < lefts[2]);
            const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
            CHECK(lefts[0] == inch && rights[2] <= 7 * inch && rights[2] >= 7 * inch - 2);
            const litryn_line_box box = d.line_boxes[0];
            if (box.left != lefts[rtl ? 1 : 0] || box.right != rights[2])
                fprintf(stderr, "span edges %u: title %lld to %lld\n", variant, (long long)box.left,
                        (long long)box.right);
            CHECK(box.left == lefts[rtl ? 1 : 0] && box.right == rights[2] && box.top == inch &&
                  d.lines[0].block_start == inch);
        }
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    printf("PASS span edges: a title over columns a unit apart, right to left across the last two "
           "columns, a spanning heading, a drop cap refused\n");
    return true;
}

/* `span` and tables (LANGUAGE_12 §4, §8): a cell's paragraph whose style spans and whose table does
 * not, its first, is refused at the cell's paragraph; a table not spanning stands in a band of
 * columns, one above a spanning title closing the band at the table's height (a band holding a
 * table is not balanced) and one below it starting the next band of columns at the title's foot. */
static bool native_span_tables(litryn_font_opentype *fonts)
{
    static const char refused[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\style(wide,span:all)\n"
        "\\page(p,width:8in,height:8in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in,gutter:0.5in,columns:2)\n"
        "}\n"
        "\\story(s,through:[f]){\\table{\\row{\\cell(style:wide){Alpha} | B}}}\n";
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report document;
    litryn_native_presentation p;
    litryn_native_report report;
    litryn_result result;
    CHECK(split_capture(fonts, refused, &f, &graph, &document, &p, &report, &result));
    const size_t at = (size_t)(strstr(refused, "Alpha") - refused);
    CHECK(result == LITRYN_ERROR_INVALID_ARGUMENT && report.has_origin &&
          report.hint == LITRYN_PUBLISHING_HINT_SPAN_PARAGRAPH && report.origin.start <= at &&
          at < report.origin.start + report.origin.length + 1);
    litryn_native_presentation_destroy(&p);
    litryn_document_destroy(document.result);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    static const char around[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\style(wide,span:all)\n"
        "\\page(p,width:8in,height:8in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:6in,height:2in,inset:0in,gutter:0.5in,columns:2,"
        "column-balance:true)\n"
        "}\n"
        "\\story(s,through:[f]){\\table{\\row{A | B}}\n\n\\block(wide){Title}\n\n"
        "\\table{\\row{C | D}}}\n";
    CHECK(split_capture(fonts, around, &f, &graph, &document, &p, &report, &result));
    CHECK(result == LITRYN_OK && !p.layout.overset);
    litryn_text_display_view d;
    CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
          d.line_boxes && d.line_count == 5);
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH, column = inch + inch * 11 / 4;
    for (size_t i = 0; i < 5; ++i)
        if (i != 2)
            CHECK(d.line_boxes[i].left >= inch && d.line_boxes[i].right <= column);
    /* A cell's text stands below its inset: both cells' lines level, at or below the top. */
    CHECK(d.lines[0].block_start >= inch && d.lines[1].block_start == d.lines[0].block_start);
    CHECK(d.line_boxes[2].left == inch && d.line_boxes[2].right == 7 * inch &&
          d.line_boxes[2].top == d.lines[2].block_start && d.lines[2].block_start > inch &&
          d.lines[3].block_start >= d.line_boxes[2].bottom &&
          d.lines[3].block_start - d.line_boxes[2].bottom == d.lines[0].block_start - inch &&
          d.lines[4].block_start == d.lines[3].block_start);
    litryn_native_presentation_destroy(&p);
    litryn_document_destroy(document.result);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    printf("PASS span and tables: a spanning cell refused at its paragraph; tables in the bands "
           "above and below a span\n");
    return true;
}

/* The baseline grid (`baseline-grid`, LANGUAGE_12 §4) from source: a quarter-inch grid (18pt) in a
 * two-column frame from its top at 1in, lines of 15pt leading. Aligned lines' baselines stand on
 * grid lines, 18pt apart, an unaligned paragraph's at its own 15pt from where it starts; a grid
 * start of 6pt moves every grid line down by it; a spanning title and the band of columns below
 * it, a split paragraph's lanes, a drop cap's first line and the line after its cap on the grid,
 * the lines beside the cap at the cap's pitch; a table's cells keep their leading and the
 * paragraph after the table returns to the grid. Located refusals: a grid of 0pt and an alignment
 * of 1, at the value. */
/* An item whose body opens with a nested list (LANGUAGE_12 §12: an item's body is blocks, and a
 * list may stand at a paragraph's start): each item's marker hangs at its own item's indent, a
 * quarter inch a level whatever its width, and all share the first line of the innermost item, one
 * baseline; the next items' markers stand where those of items opening with text do. Also two and
 * three deep, and with the item at the top of the next frame of its thread. */
static bool native_nested_list_first(litryn_font_opentype *fonts)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    static const char *const stories[] = {
        "\\list(kind: numbered){\\item{\\list(kind: numbered){\\item{inner}\\item{second}}}"
        "\\item{outer}}",
        "\\list(kind: numbered){\\item{\\list(kind: numbered){\\item{\\list(kind: numbered){"
        "\\item{deep}}}}}}",
        "Lead.\n\n\\list{\\item{\\list(kind: numbered){\\item{inner}\\item{second}}}\\item{outer}}",
        "Lead.\n\n\\list(kind: numbered, style: out){\\item{\\list(kind: numbered, style: inn){"
        "\\item{inner}\\item{second}}}\\item{outer}}",
        "Lead.\n\n\\list(kind: numbered, style: inn){\\item{inner}}",
    };
    litryn_layout_unit spaced = 0; /* Variant 3's inner first line, below `Lead.`. */
    for (size_t variant = 0; variant < 5; ++variant)
    {
        char text[1024];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
            "\\style(out,space-before:30pt)\n\\style(inn,space-before:5pt)\n"
            "\\document(style: basic)\n"
            "\\page(p,width:6in,height:6in,bleed:0in){\n"
            "  \\frame(a,x:1in,y:1in,width:3in,height:%s,inset:0in)\n"
            "  \\frame(b,x:1in,y:3in,width:3in,height:2in,inset:0in)\n"
            "}\n"
            "\\story(s,through:[a,b]){%s}\n",
            variant == 2 ? "0.25in" : "1.5in", stories[variant]);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        if (result != LITRYN_OK)
            fprintf(stderr, "nested list variant %zu: %d hint %u\n", variant, (int)result,
                    (unsigned)report.hint);
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK);
        const size_t first = variant >= 2; /* After `Lead.`, alone in frame a in variant 2. */
        const size_t depth = variant == 1 ? 3 : variant == 4 ? 1 : 2;
        CHECK(d.line_count == (variant == 1 ? 4u : variant == 4 ? 3u : first + 7u));
        if (variant == 4)
        {
            /* Spaced lists: the item opening with a list, its markers with it, stands as an item
             * of the inner list's own would, its before-space the innermost item's alone. */
            CHECK(d.lines[1].baseline == d.lines[2].baseline &&
                  d.lines[2].baseline - d.lines[0].baseline == spaced);
        }
        if (variant == 3)
        {
            spaced = d.lines[3].baseline - d.lines[0].baseline;
        }
        /* The markers and the innermost item's first line: one baseline, a level a quarter
         * inch further in. */
        for (size_t k = 1; k <= depth; ++k)
        {
            CHECK(d.lines[first + k].baseline == d.lines[first].baseline);
        }
        for (size_t k = 1; k < depth; ++k)
        {
            /* A marker ends its gap before its item's indent, whatever its width. */
            const litryn_glyph_geometry_line *m = d.lines + first + k;
            CHECK(m[0].inline_origin + m[0].logical_inline_advance -
                      (m[-1].inline_origin + m[-1].logical_inline_advance) ==
                  inch / 4);
        }
        if (variant != 1 && variant != 4)
        {
            /* The inner list's second marker and text, then the outer list's second item. */
            const litryn_glyph_geometry_line *l = d.lines + first;
            CHECK(l[3].baseline > l[2].baseline && l[3].baseline == l[4].baseline &&
                  l[5].baseline > l[4].baseline && l[5].baseline == l[6].baseline);
            CHECK(l[3].inline_origin == l[1].inline_origin &&
                  l[4].inline_origin == l[2].inline_origin &&
                  l[5].inline_origin + l[5].logical_inline_advance ==
                      l[0].inline_origin + l[0].logical_inline_advance);
            CHECK(l[6].inline_origin == inch + inch / 4);
        }
        if (variant == 2)
        {
            /* `Lead.` fills frame a: the item stands at frame b's top. */
            CHECK(d.lines[1].baseline > 3 * inch && d.lines[1].baseline < 3 * inch + inch / 4 &&
                  d.lines[0].baseline < inch + inch / 4);
        }
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    printf("PASS an item opening with a nested list: each marker at its own item's indent, all "
           "on the inner item's first line, two and three deep, at a frame's top and spaced\n");
    return true;
}

static bool native_baseline_grid(litryn_font_opentype *fonts)
{
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH, step = inch / 4;
    for (unsigned variant = 0; variant < 8; ++variant)
    {
        static const char *const stories[] = {
            "\\block(base){A\\newline{}B\\newline{}C}\n\n\\block(plain){D\\newline{}E}\n\n"
            "\\block(base){F\\newline{}G}",
            "\\block(base){A\\newline{}B\\newline{}C}\n\n\\block(plain){D\\newline{}E}\n\n"
            "\\block(base){F\\newline{}G}",
            "\\block(wide){Title}\n\n\\block(base){A\\newline{}B\\newline{}C\\newline{}D}",
            "\\block(plain){Lead}\n\n\\block(two){A\\newline{}B\\newline{}C\\newline{}D}",
            "\\block(plain){Lead}\n\n\\block(cap){Water and wind\\newline{}and weed\\newline{}and "
            "mud\\newline{}and more}",
            "\\block(plain){Lead}\n\n\\table{\\row{A | B}}\n\n\\block(base){After}",
            "\\block(base){A}",
            "\\block(base){A}"};
        char text[2048];
        const int n = snprintf(
            text, sizeof(text),
            "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
            "\\document(style: basic, baseline-grid: %s%s)\n"
            "\\style(plain,leading:15pt,space-before:0pt,space-after:0pt,composer:line)\n"
            "\\style(base,base:plain,baseline-grid-align:%s)\n"
            "\\style(wide,base:base,span:all,leading:15pt)\n"
            "\\style(two,base:base,split:2)\n"
            "\\style(cap,base:base,drop-cap:2)\n"
            "\\page(p,width:8in,height:8in,bleed:0in){\n"
            "  \\frame(f,x:1in,y:1in,width:6in,height:3in,inset:0in,gutter:0.5in,columns:2)\n"
            "}\n"
            "\\story(s,through:[f]){%s}\n",
            variant == 6 ? "0pt" : "18pt", variant == 1 ? ", baseline-grid-start: 6pt" : "",
            variant == 7 ? "1" : "true", stories[variant]);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        fixture f;
        if (variant >= 6)
        {
            CHECK(create(&f, text, 0));
            litryn_publishing_report graph;
            const char *value = variant == 6 ? "0pt" : "baseline-grid-align:1";
            const size_t at =
                (size_t)(strstr(text, value) - text) + (variant == 7 ? strlen(value) - 1 : 0);
            CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id,
                                          f.authored, &graph) == LITRYN_OK &&
                  !graph.result && graph.hint == LITRYN_PUBLISHING_HINT_BASELINE_GRID &&
                  graph.origin.start == at);
            destroy(&f);
            continue;
        }
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
        if (result != LITRYN_OK)
            fprintf(stderr, "grid variant %u: %d hint %u\n", variant, (int)result,
                    (unsigned)report.hint);
        CHECK(result == LITRYN_OK && !p.layout.overset);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK);
        const litryn_layout_unit start = variant == 1 ? inch / 12 : 0;
        /* Whether line i's baseline is on the grid. */
#define ON_GRID(i) ((d.lines[i].baseline - inch - start) % step == 0)
        const litryn_layout_unit pitch = (inch * 15 + 36) / 72; /* 15pt, rounded once. */
        if (variant <= 1)
        {
            CHECK(d.line_count == 7);
            for (size_t i = 0; i < 7; ++i)
            {
                if (i == 3 || i == 4)
                    continue;
                if (!ON_GRID(i))
                    fprintf(stderr, "grid variant %u line %zu: baseline %lld\n", variant, i,
                            (long long)d.lines[i].baseline);
                CHECK(ON_GRID(i));
            }
            CHECK(d.lines[1].baseline - d.lines[0].baseline == step &&
                  d.lines[2].baseline - d.lines[1].baseline == step &&
                  d.lines[4].baseline - d.lines[3].baseline == pitch &&
                  d.lines[6].baseline - d.lines[5].baseline == step);
            CHECK(d.lines[3].baseline - d.lines[2].baseline == pitch);
        }
        else if (variant == 2)
        {
            /* The title across both columns, then four lines in the first column. */
            CHECK(d.line_count == 5);
            for (size_t i = 0; i < 5; ++i)
                CHECK(ON_GRID(i) && d.line_boxes[i].left == inch);
            CHECK(d.line_boxes[0].right == 7 * inch);
        }
        else if (variant == 3)
        {
            /* Lanes two and two, each lane's first line on the grid, the next at the leading. */
            CHECK(d.line_count == 5);
            CHECK(ON_GRID(1) && ON_GRID(3) && d.lines[1].baseline == d.lines[3].baseline &&
                  d.lines[2].baseline - d.lines[1].baseline == pitch);
        }
        else if (variant == 4)
        {
            /* The cap's first line on the grid, the second at the pitch, the third on it again. */
            CHECK(d.line_count == 5);
            CHECK(ON_GRID(1) && ON_GRID(3) && ON_GRID(4) &&
                  d.lines[2].baseline - d.lines[1].baseline == pitch &&
                  d.lines[3].baseline > d.lines[2].baseline);
        }
        else
        {
            /* The cells' lines level; the paragraph after the table on the grid. */
            CHECK(d.line_count == 4 && d.lines[1].baseline == d.lines[2].baseline && ON_GRID(3));
        }
#undef ON_GRID
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    printf("PASS baseline grid from source: aligned lines on the grid and unaligned ones at their "
           "leading, a grid start, a span band, lanes, a drop cap, a table, located refusals\n");
    return true;
}

/* Paragraph properties inherit (LANGUAGE_12 §6, resolution step 4): the document style's
 * first-indent reaches a plain paragraph and a heading; a block's leading reaches a heading inside
 * it, whose `for: \heading` style sets none, while a heading's own leading wins; a paragraph's own
 * style still overrides the document's. */
static bool native_paragraph_inheritance(litryn_font_opentype *fonts)
{
    static const char text[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start,"
        "first-indent:0.5in,space-before:0pt,space-after:0pt,composer:line)\n"
        "\\document(style: basic)\n"
        "\\style(for: \\heading(level: 2), leading: 20pt)\n"
        "\\style(roomy,leading:40pt)\n"
        "\\style(flush,first-indent:0in)\n"
        "\\page(p,width:8in,height:8in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:6in,height:6in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[f]){Plain\n\n\\block(roomy){\\heading{Head}\n\nBody}\n\n"
        "\\block(flush){Flush}\n\n\\heading(level: 2){Second}}\n";
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report document;
    litryn_native_presentation p;
    litryn_native_report report;
    litryn_result result;
    CHECK(split_capture(fonts, text, &f, &graph, &document, &p, &report, &result));
    CHECK(result == LITRYN_OK && !p.layout.overset);
    litryn_text_display_view d;
    CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) == LITRYN_OK &&
          d.line_count == 5);
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH, half = inch / 2;
    /* Plain, Head, Body and Second take the document's first indent; Flush its own none. */
    for (size_t i = 0; i < 5; ++i)
    {
        if (d.lines[i].inline_origin != inch + (i == 3 ? 0 : half))
            fprintf(stderr, "inheritance line %zu: origin %lld\n", i,
                    (long long)d.lines[i].inline_origin);
        CHECK(d.lines[i].inline_origin == inch + (i == 3 ? 0 : half));
    }
    /* The heading inside the block stands 40pt high, the block's leading; the level-2 heading
     * outside it takes its own 20pt (a strut under the heading's own font height takes that). */
    const litryn_layout_unit forty = inch * 40 / 72;
    CHECK(d.lines[2].block_start - d.lines[1].block_start == forty);
    CHECK(d.lines[4].block_end - d.lines[4].block_start < forty);
    litryn_native_presentation_destroy(&p);
    litryn_document_destroy(document.result);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    printf("PASS paragraph inheritance: the document style's first indent in every paragraph, a "
           "block's leading in a heading inside it, own styles first\n");
    return true;
}

static bool native_paragraph_keeps(litryn_font_opentype *fonts)
{
    for (unsigned composer = 0; composer < 2; ++composer)
        for (unsigned kind = 0; kind < 3; ++kind)
            for (unsigned scoped = 0; scoped < 2; ++scoped)
            {
                char source[2048];
                const int length = snprintf(
                    source, sizeof(source),
                    "\\style(basic, "
                    "font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
                    "\\document(style: basic)\n"
                    "\\style(base,leading:16pt,space-before:0pt,space-after:0pt,%s)\n"
                    "\\style(child,base:base)\n"
                    "\\page(p,width:8in,height:10in,bleed:0in){\n"
                    "  "
                    "\\frame(early,x:1in,y:1in,width:1in,height:0.5in,inset:0in,gutter:0in,"
                    "columns:1)\n"
                    "  "
                    "\\frame(later,x:2in,y:2in,width:4in,height:2in,inset:0in,gutter:0in,"
                    "columns:1)\n"
                    "}\n"
                    "\\story(s,through:[early,later]){\\block(%scomposer:%s){%s%s\\newline{}"
                    "B%sC%s}}\n"
                    "\n"
                    "\n",
                    kind == 0   ? "orphans:8"
                    : kind == 1 ? "widows:8"
                                : "keep-with-next:true",
                    scoped ? "" : "child,", composer ? "line" : "paragraph",
                    scoped ? "\\block(child){" : "",
                    kind == 2 ? "A" : "One two three four five six seven eight.",
                    kind == 2 ? "\n\n" : "\\newline{}", scoped ? "}" : "");
                CHECK(length > 0 && (size_t)length < sizeof(source));
                fixture f;
                CHECK(create(&f, source, 0));
                litryn_publishing_report graph;
                CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id,
                                              f.authored, &graph) == LITRYN_OK &&
                      graph.result);
                litryn_document_request request = document_request(&f);
                request.document.publishing = graph.result;
                litryn_document_report document;
                CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &document) ==
                          LITRYN_OK &&
                      document.result);
                litryn_paragraph_reuse *reuse;
                CHECK(litryn_text_layout_reuse_create(litryn_allocator_system(), &reuse) ==
                      LITRYN_OK);
                litryn_vector cold = {0};
                for (unsigned pass = 0; pass < 3; ++pass)
                {
                    const litryn_live_native_policy policy = {.fonts = fonts,
                                                              .publishing = graph.result,
                                                              .direct_story = true,
                                                              .reuse = pass ? reuse : NULL};
                    litryn_native_presentation p = {0};
                    litryn_native_report report;
                    CHECK(litryn_native_presentation_capture(
                              litryn_allocator_system(), document.result, f.source, f.syntax,
                              f.authored, 91, &policy,
                              (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000,
                                                        1000000, 1000},
                              &p, &report) == LITRYN_OK &&
                          !p.layout.overset && p.layout.placed_lines == 3);
                    litryn_text_display_view d;
                    CHECK(litryn_text_display_get(litryn_render_frame_display(p.frame), &d) ==
                              LITRYN_OK &&
                          d.line_count == 3);
                    for (size_t i = 0; i < 3; ++i)
                    {
                        CHECK(d.lines[i].page == 0 &&
                              d.lines[i].inline_origin == 2 * LITRYN_LAYOUT_ONE_INCH &&
                              d.lines[i].block_start ==
                                  2 * LITRYN_LAYOUT_ONE_INCH + (litryn_layout_unit)i * 954437177 &&
                              p.layout.line_usage[i].body == 4 * LITRYN_LAYOUT_ONE_INCH);
                    }
                    litryn_native_edit_view edits;
                    CHECK(litryn_native_edit_get(p.interaction.geometry, &edits) == LITRYN_OK &&
                          edits.count > 0);
                    litryn_native_edit_stop stop;
                    CHECK(litryn_native_edit_stop_get(p.interaction.geometry, edits.identity, 0,
                                                      &stop) == LITRYN_OK &&
                          stop.logical == 0 && !stop.after);
                    litryn_vector svg;
                    litryn_text_svg_work work;
                    CHECK(litryn_text_svg_fragment(litryn_allocator_system(),
                                                   litryn_render_frame_display(p.frame),
                                                   svg_limits(), &svg, &work) == LITRYN_OK &&
                          svg_metadata(&svg, &d));
                    if (!pass)
                        cold = svg;
                    else
                    {
                        CHECK(svg.length == cold.length &&
                              !memcmp(svg.data, cold.data, svg.length));
                        litryn_vector_destroy(&svg);
                    }
                    litryn_native_presentation_destroy(&p);
                }
                litryn_vector_destroy(&cold);
                litryn_text_layout_reuse_destroy(reuse);
                litryn_document_destroy(document.result);
                litryn_publishing_destroy(graph.result);
                destroy(&f);
            }
    return true;
}

static bool native_decorations(litryn_font_opentype *fonts)
{
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, objective:fit-first,align:justify)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:6in,height:8in,bleed:0in,decorations:[base]){\n"
        "  \\frame(text,x:1in,y:2in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\page(q,width:6in,height:8in,bleed:0in,decorations:[base])\n"
        "\\story(body,through:[text]){\\block(composer:line){Editable}}\n"
        "\n"
        "\\artwork(base){\\frame(head,x:1in,y:0.5in,width:3in,height:1in){Parent "
        "\\echo{forwarded}}\\frame(blank,x:1in,y:6in,width:3in,height:1in){\\blankline{}}"
        "\\frame(gap,x:1in,y:5in,width:3in,height:1in){\\echo{}}\\frame(folio,x:1in,"
        "y:7in,width:2in,height:0.5in){Page \\folio}}\n"
        "\\command(echo, takes: inline){ return doc.forward(body) }\n"
        "\\command(folio){ return doc.page_number() }\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    const litryn_result collected =
        litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored, &graph);
    if (collected != LITRYN_OK || !graph.result)
    {
        fprintf(stderr, "decorations graph status %d outcome %d origin %zu+%zu: %.*s\n", collected,
                graph.outcome, graph.origin.start, graph.origin.length, (int)graph.origin.length,
                source + graph.origin.start);
    }
    CHECK(collected == LITRYN_OK && graph.result);
    litryn_publishing_view model;
    CHECK(litryn_publishing_get(graph.result, &model) == LITRYN_OK && model.instance_count == 8 &&
          model.story_count == 9 && model.frame_count == 9);
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 91,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    const litryn_result status =
        litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report);
    if (status != LITRYN_OK)
    {
        fprintf(stderr, "decorations publication status %d completed %zu document %d native %d\n",
                status, report.completed, report.document.outcome, report.native.phase);
    }
    CHECK(status == LITRYN_OK && report.completed == 9);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    for (size_t i = 0; i < model.story_count; ++i)
    {
        const litryn_native_presentation *child;
        CHECK(litryn_native_scene_child(scene, i, &child) == LITRYN_OK);
        litryn_native_edit_view edits;
        CHECK(litryn_native_edit_get(child->interaction.geometry, &edits) == LITRYN_OK);
        if (!i)
        {
            CHECK(edits.targets > 0 && child->edits.authorities.length == 1);
            continue;
        }
        CHECK(!edits.targets && !child->edits.targets.length && !child->edits.authorities.length);
        for (size_t k = 0; k < child->edits.mappings.length; ++k)
        {
            CHECK(((const size_t *)child->edits.mappings.data)[k] == SIZE_MAX);
        }
        for (size_t k = 0; k < edits.count * 2; ++k)
        {
            litryn_native_edit_stop stop;
            CHECK(litryn_native_edit_stop_get(child->interaction.geometry, edits.identity, k,
                                              &stop) != LITRYN_OK);
        }
        litryn_text_display_view display;
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &display) ==
              LITRYN_OK);
        if (i == 1 || i == 5 || i == 4 || i == 8)
        {
            CHECK(display.line_count == 1 && display.draw_count > 0 &&
                  display.lines[0].page == (i <= 4 ? 0 : 1));
        }
        /* Even an explicit request cannot turn an instance into DIRECT_STORY. */
        litryn_forward_targets refused = {0};
        CHECK(litryn_visual_targets_create(
                  litryn_allocator_system(), litryn_render_frame_semantics(child->frame), f.source,
                  f.syntax, f.authored, q.capture.targets,
                  (litryn_visual_admission){
                      .kind = LITRYN_VISUAL_ADMIT_STORY, .publishing = graph.result, .story = i},
                  &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !refused.targets.data);
    }
    litryn_vector svg;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) ==
              LITRYN_OK &&
          scene_occurrences(&svg, "<section data-page=") == 2);

    /* Full reconstruction is independent of populated plan stores; repeated
     * instance Content still gets fresh read-only mappings and page context. */
    litryn_paragraph_reuse *stores[9] = {0};
    for (size_t i = 0; i < 9; ++i)
    {
        CHECK(litryn_text_layout_reuse_create(litryn_allocator_system(), stores + i) == LITRYN_OK);
    }
    q.reuse = stores;
    q.reuse_count = 9;
    for (unsigned warm = 0; warm < 2; ++warm)
    {
        litryn_native_publication *reused = NULL;
        litryn_native_publication_report observed;
        CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &reused, &observed) ==
              LITRYN_OK);
        litryn_vector actual;
        litryn_text_svg_work actual_work;
        const litryn_native_scene *fresh = litryn_native_publication_scene(reused);
        CHECK(litryn_native_scene_svg(fresh, litryn_allocator_system(), svg_limits(), &actual,
                                      &actual_work) == LITRYN_OK &&
              actual.length == svg.length && !memcmp(actual.data, svg.data, svg.length));
        size_t hits = 0;
        for (size_t i = 0; i < 9; ++i)
        {
            const litryn_native_presentation *child;
            CHECK(litryn_native_scene_child(fresh, i, &child) == LITRYN_OK);
            if (i)
            {
                hits += child->layout.reuse_hits;
            }
            CHECK(!i || (!child->edits.targets.length && !child->edits.authorities.length));
        }
        CHECK(!warm || hits > 0);
        litryn_vector_destroy(&actual);
        litryn_native_publication_destroy(reused);
    }
    for (size_t i = 0; i < 9; ++i)
    {
        litryn_text_layout_reuse_destroy(stores[i]);
    }
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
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

static bool native_image_resources(litryn_font_opentype *fonts, const char *proof_path)
{
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:8in,height:10in,bleed:0in){\n"
        "  "
        "\\group(x:2in,y:2in,width:2in,height:2in,clip:bounds){\\image(\"images/"
        "one.png\",x:-1in,y:-0.5in,width:4in)}\n"
        "  \\frame(text,x:1in,y:2in,width:4in,height:2in,inset:0in,gutter:0in,columns:1)\n"
        "  "
        "\\group(x:1in,y:2in,width:4in,height:2in,clip:bounds){\\image(\"images/"
        "one.png\",x:-2in,y:-2in,width:8in)}\n"
        "}\n"
        "\\story(story,through:[text]){\\block(composer:line){Current native text}}\n"
        "\n"
        "\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(image_graph(&f, "images/one.png", test_png_bytes, sizeof(test_png_bytes), &graph));
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 91,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !publication && report.native.phase == LITRYN_NATIVE_INSPECTION);
#if !LITRYN_NATIVE_RASTER
    (void)proof_path;
    (void)test_png_bytes;
    (void)test_png_digest;
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    puts("PASS explicit unavailable PNG provider refusal with source retained");
    return true;
#else
    test_allocator_state image_memory = {0};
    litryn_raster_image *image = NULL;
    CHECK(litryn_raster_image_create(
              test_allocator_make(&image_memory), test_png_bytes, sizeof(test_png_bytes),
              (litryn_raster_limits){
                  .encoded_bytes = 4096, .pixels = 64, .memory_bytes = 1048576, .dimension = 8},
              test_png_digest, &image, NULL) == LITRYN_OK);
    litryn_raster_image *resources[] = {image, image};
    q.resources = resources;
    q.resource_count = 2;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !publication);
    q.resource_count = 1;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    const litryn_native_scene *original = litryn_native_publication_scene(publication);
    const litryn_native_presentation *child;
    CHECK(litryn_native_scene_child(original, 0, &child) == LITRYN_OK);
    const litryn_native_presentation *children[] = {child};
    test_allocator_state memory = {0};
    litryn_native_scene *scene = NULL;
    CHECK(litryn_native_scene_create(test_allocator_make(&memory), f.source, f.authored,
                                     graph.result, 91, children, 1, resources, 1, scene_limits(),
                                     &scene) == LITRYN_OK);
    const size_t attempts = memory.attempts;
    const size_t live = memory.live_count;
    for (size_t i = 1; i <= attempts; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_native_scene *sentinel = scene;
        CHECK(litryn_native_scene_create(test_allocator_make(&memory), f.source, f.authored,
                                         graph.result, 91, children, 1, resources, 1,
                                         scene_limits(), &sentinel) == LITRYN_ERROR_OUT_OF_MEMORY &&
              sentinel == scene);
        CHECK(memory.live_count == live && !memory.metadata_error && image_memory.live_count == 3);
        memory.fail_on_attempt = 0;
    }
    litryn_native_scene_view view;
    CHECK(litryn_native_scene_get(scene, &view) == LITRYN_OK);
    litryn_native_edit_view edits;
    litryn_native_edit_view child_edits;
    CHECK(litryn_native_edit_get(view.interaction, &edits) == LITRYN_OK);
    CHECK(litryn_native_edit_get(child->interaction.geometry, &child_edits) == LITRYN_OK);
    CHECK(edits.targets == child_edits.targets && edits.count == child_edits.count &&
          edits.targets > 0);
    litryn_raster_image_destroy(image); /* Both scene owners retain the exact byte resource. */
    CHECK(image_memory.live_count == 3);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    litryn_vector svg;
    CHECK(litryn_vector_init(&svg, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) ==
          LITRYN_OK);
    CHECK(scene_pdf_checks(scene, proof_path, "images", 1, 1, 0));
    CHECK(work.graphics == 2 && scene_occurrences(&svg, "data-image=") == 2);
    CHECK(scene_occurrences(
              &svg,
              "href=\"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAgAAAAGCAYAAAD+Bd/"
              "7AAAA0UlEQVR4AQHGADn/AAAAWv8eAFr/PABa/1oAWv94AFr/lgBa/7QAWv/SAFr/AAAoWv8eKFr/PCha/"
              "1ooWv94KFr/liha/7QoWv/SKFr/AABQWv8eUFr/PFBa/1pQWv94UFr/llBa/7RQWv/SUFr/AAB4Wv8eeFr/"
              "PHha/1p4Wv94eFr/lnha/7R4Wv/SeFr/AACgWv8eoFr/PKBa/1qgWv94oFr/lqBa/7SgWv/SoFr/"
              "AADIWv8eyFr/PMha/1rIWv94yFr/lsha/7TIWv/SyFr/cwJnIS4P5xQAAAAASUVORK5CYII=\"") == 2);
    /* Each image is whole in its own coordinates; what shows is its group's box. */
    CHECK(scene_occurrences(&svg, "clip-path=\"url(#litryn-clip-") == 2);
    CHECK(scene_occurrences(&svg, "viewBox=\"-1.000000000 -0.500000000 4.000000000 3.000000000\" "
                                  "overflow=\"hidden\"") == 1);
    CHECK(scene_occurrences(&svg, "<image x=\"-2.000000000\" y=\"-2.000000000\" "
                                  "width=\"8.000000000\" height=\"6.000000000\"") == 1);
    CHECK(scene_occurrences(
              &svg,
              "data-image=\"1 0 27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019 "
              "-4294967296 -2147483648 12884901888 10737418240 -4294967296 -2147483648 "
              "12884901888 10737418240 -4294967296 -2147483648 12884901888 10737418240\"") == 1);
    size_t first_image = SIZE_MAX, first_text = SIZE_MAX, second_image = SIZE_MAX;
    for (size_t at = 0; at + 12 <= svg.length; ++at)
    {
        const char *p = (const char *)svg.data + at;
        if (!memcmp(p, "data-image=", 11))
        {
            if (first_image == SIZE_MAX)
                first_image = at;
            else
                second_image = at;
        }
        if (!memcmp(p, "<use href=", 10) && first_text == SIZE_MAX)
            first_text = at;
    }
    CHECK(first_image < first_text && first_text < second_image && second_image < svg.length);
    const size_t original_length = svg.length;
    const litryn_text_svg_work original_work = work;
    litryn_text_svg_limits tight = svg_limits();
    tight.output_bytes = svg.length - 1;
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), tight, &svg, &work) ==
          LITRYN_ERROR_LIMIT);
    CHECK(svg.length == original_length && !memcmp(&work, &original_work, sizeof(work)));
    litryn_vector_destroy(&svg);
    litryn_native_scene_destroy(scene);
    CHECK(!memory.live_count && !memory.metadata_error && image_memory.live_count == 3);
    litryn_native_publication_destroy(publication);
    CHECK(!image_memory.live_count && !image_memory.metadata_error);
    puts("PASS native PNG identity resolution, exact mixed paint, no image caret, detached "
         "lifetime and allocation failures");
    return true;
#endif
}

#if LITRYN_NATIVE_RASTER
/* EXIF's orientations in output (LIVE_PUBLISHING, Immutable image paint): the 8x8 grey JPEG of
 * native_jpeg_paint with an Exif APP1 stating orientation o, placed 2in wide at (1in, 1in). PDF
 * composes the orientation with the placing matrix and SVG draws the stored picture under its
 * matrix with image-orientation:none; each takes the stored picture's corners where EXIF shows
 * them (an oracle written from EXIF's table, not the writers' tables). Orientation 1 writes as
 * an image with no orientation always has. A grey ICC profile in APP2 is carried as /ICCBased. */
static bool native_jpeg_orientation(litryn_font_opentype *fonts, const unsigned char *grey,
                                    size_t grey_size)
{
    /* Displayed (X, Y), Y down, of stored (s, t), t down, both in the unit square. */
    static const signed char shown[9][6] = {{0},
                                            {1, 0, 0, 0, 1, 0},
                                            {-1, 0, 1, 0, 1, 0},
                                            {-1, 0, 1, 0, -1, 1},
                                            {1, 0, 0, 0, -1, 1},
                                            {0, 1, 0, 1, 0, 0},
                                            {0, -1, 1, 1, 0, 0},
                                            {0, -1, 1, -1, 0, 1},
                                            {0, 1, 0, -1, 0, 1}};
    unsigned char profile[160] = {0, 0, 0, 160};
    memcpy(profile + 8, "\x02\x10\0\0mntrGRAYXYZ ", 16);
    memcpy(profile + 36, "acsp", 4);
    for (unsigned o = 1; o <= 8; ++o)
    {
        /* SOI and APP0, the Exif APP1 (big-endian TIFF, one IFD0 entry), the profile at 8,
         * then the rest. */
        unsigned char file[1024];
        size_t n = 20;
        memcpy(file, grey, n);
        static const unsigned char exif[] = {
            0xFF, 0xE1, 0,    34,   'E', 'x', 'i', 'f', 0, 0, 'M', 'M', 0, 42, 0, 0, 0, 8,
            0,    1,    0x01, 0x12, 0,   3,   0,   0,   0, 1, 0,   0,   0, 0,  0, 0, 0, 0};
        memcpy(file + n, exif, sizeof(exif));
        file[n + 29] = (unsigned char)o;
        n += sizeof(exif);
        if (o == 8)
        {
            static const unsigned char app2[] = {0xFF, 0xE2, 0,   2 + 14 + 160, 'I', 'C', 'C', '_',
                                                 'P',  'R',  'O', 'F',          'I', 'L', 'E', 0,
                                                 1,    1};
            memcpy(file + n, app2, sizeof(app2));
            memcpy(file + n + sizeof(app2), profile, sizeof(profile));
            n += sizeof(app2) + sizeof(profile);
        }
        memcpy(file + n, grey + 20, grey_size - 20);
        n += grey_size - 20;
        const char *source =
            "\\style(basic, font-family:\"Tinos\",font-size:12pt, "
            "objective:fit-first,align:start)\n"
            "\\document(style: basic)\n"
            "\\page(p,width:6in,height:8in,bleed:0in){\n"
            "  \\image(\"images/turned.jpg\",x:1in,y:1in,width:2in)\n"
            "  \\frame(f,x:1in,y:4in,width:4in,height:2in,inset:0in,gutter:0in,columns:1)\n"
            "}\n"
            "\\story(s,through:[f]){\\block(composer:line){Turned}}\n";
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_library_bank *bank = NULL;
        CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
        CHECK(litryn_library_bank_supply_asset(bank, "images/turned.jpg", file, n) == LITRYN_OK);
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, bank, &graph) == LITRYN_OK &&
              graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
        litryn_library_bank_destroy(bank);
        const litryn_raster_limits limits = {
            .encoded_bytes = 4096, .pixels = 64, .memory_bytes = 1048576, .dimension = 8};
        litryn_raster_image *image = NULL;
        CHECK(litryn_raster_image_create(litryn_allocator_system(), file, n, limits, NULL, &image,
                                         NULL) == LITRYN_OK);
        CHECK(litryn_raster_image_view(image).image_colour.orientation == o);
        litryn_native_publication_request q = {
            .document = document_request(&f),
            .syntax = f.syntax,
            .fonts = fonts,
            .publication = 113,
            .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
            .capture = litryn_native_capture_default_limits(),
            .scene = scene_limits(),
            .storage_bytes = 256 * 1024 * 1024,
            .resources = &image,
            .resource_count = 1};
        q.document.document.publishing = graph.result;
        litryn_native_publication *publication = NULL;
        litryn_native_publication_report report;
        CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication,
                                               &report) == LITRYN_OK);
        litryn_raster_image_destroy(image);
        const litryn_native_scene *scene = litryn_native_publication_scene(publication);
        litryn_vector pdf;
        litryn_text_svg_work work;
        CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf,
                                      &work) == LITRYN_OK);
        /* The image's matrix: the last cm before its Do. */
        const char *draw = NULL;
        for (size_t at = 0; at + 6 <= pdf.length && !draw; ++at)
        {
            draw = !memcmp((const char *)pdf.data + at, "cm /im", 6) ? (const char *)pdf.data + at
                                                                     : NULL;
        }
        CHECK(draw);
        const char *start = draw;
        while (start > (const char *)pdf.data && start[-1] != '\n' && start[-1] != 'q')
        {
            --start;
        }
        double m[6];
        CHECK(sscanf(start, " %lf %lf %lf %lf %lf %lf", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) ==
              6);
        /* Image space (u, v), v up, holds stored (u, 1 - v); the page is in inches, y down. */
        for (unsigned corner = 0; corner < 4; ++corner)
        {
            const double s = corner & 1, t = corner >> 1;
            const signed char *e = shown[o];
            const double x = e[0] * s + e[1] * t + e[2], y = e[3] * s + e[4] * t + e[5];
            const double u = s, v = 1 - t;
            const double px = m[0] * u + m[2] * v + m[4], py = m[1] * u + m[3] * v + m[5];
            CHECK(px > 1 + 2 * x - 1e-6 && px < 1 + 2 * x + 1e-6 && py > 1 + 2 * y - 1e-6 &&
                  py < 1 + 2 * y + 1e-6);
        }
        CHECK(!scene_occurrences(&pdf, "-0.000000000"));
        size_t carried = 0;
        for (size_t at = 0; at + 7 + sizeof(profile) <= pdf.length; ++at)
        {
            carried +=
                !memcmp((const char *)pdf.data + at, "stream\n", 7) &&
                !memcmp((const char *)pdf.data + at + 7, profile, sizeof(profile)) &&
                !memcmp((const char *)pdf.data + at + 7 + sizeof(profile), "\nendstream", 10);
        }
        CHECK(scene_occurrences(&pdf, "/ColorSpace [/ICCBased ") == (o == 8 ? 1u : 0u) &&
              scene_occurrences(&pdf, "<< /N 1 /Length ") == (o == 8 ? 1u : 0u) &&
              carried == (o == 8 ? 1u : 0u));
        litryn_vector_destroy(&pdf);
        litryn_vector svg;
        CHECK(litryn_vector_init(&svg, litryn_allocator_system(), 1, 1) == LITRYN_OK);
        CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg,
                                      &work) == LITRYN_OK);
        CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
        const char *tag = strstr(svg.data, "href=\"data:image/jpeg");
        CHECK(tag);
        while (tag > (const char *)svg.data && strncmp(tag, "<image", 6))
        {
            --tag;
        }
        CHECK(strstr(tag, "style=\"image-orientation:none\"") &&
              strstr(tag, "style=\"image-orientation:none\"") < strchr(tag, '>'));
        const char *matrix = strstr(tag, "transform=\"matrix(");
        if (o == 1)
        {
            CHECK(!matrix || matrix > strchr(tag, '>'));
        }
        else
        {
            double box[2];
            const char *at = strstr(tag, "width=\"");
            CHECK(at && sscanf(at, "width=\"%lf\" height=\"%lf\"", &box[0], &box[1]) == 2 &&
                  matrix &&
                  sscanf(matrix, "transform=\"matrix(%lf %lf %lf %lf %lf %lf)", &m[0], &m[1], &m[2],
                         &m[3], &m[4], &m[5]) == 6);
            /* The SVG's user units are the page's: the same corners where the PDF's are, in
             * whatever unit width 2in became (its displayed width is box's across). */
            const double unit = (o >= 5 ? box[1] : box[0]) / 2;
            for (unsigned corner = 0; corner < 4; ++corner)
            {
                const double s = corner & 1, t = corner >> 1;
                const signed char *e = shown[o];
                const double x = e[0] * s + e[1] * t + e[2], y = e[3] * s + e[4] * t + e[5];
                const double ls = s * box[0], lt = t * box[1];
                const double px = m[0] * ls + m[2] * lt + m[4], py = m[1] * ls + m[3] * lt + m[5];
                CHECK(px > unit * (1 + 2 * x) - 1e-3 && px < unit * (1 + 2 * x) + 1e-3 &&
                      py > unit * (1 + 2 * y) - 1e-3 && py < unit * (1 + 2 * y) + 1e-3);
            }
        }
        litryn_vector_destroy(&svg);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    puts("PASS JPEG orientation: EXIF's eight in PDF and SVG, the stored corners where EXIF shows "
         "them, image-orientation:none; a grey profile as /ICCBased");
    return true;
}
#endif

/* JPEG images paint as their files: PDF embeds each image's exact bytes with DCTDecode, in
 * DeviceGray or DeviceCMYK inverted by its Decode array (Adobe's convention), with no soft mask;
 * SVG embeds them as image/jpeg. Original 8x8 fixtures: a progressive grey and an Adobe CMYK. The
 * grey file ends in bytes after its EOI (a camera's trailer), which are the file's, not the
 * image's: output embeds the bytes through EOI. */
static bool native_jpeg_paint(litryn_font_opentype *fonts)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    return true;
#else
    static const unsigned char grey[] = {
        255, 216, 255, 224, 0,   16,  74,  70,  73,  70,  0,   1,   1,   0,   0,   1,   0,   1,
        0,   0,   255, 219, 0,   67,  0,   16,  11,  12,  14,  12,  10,  16,  14,  13,  14,  18,
        17,  16,  19,  24,  40,  26,  24,  22,  22,  24,  49,  35,  37,  29,  40,  58,  51,  61,
        60,  57,  51,  56,  55,  64,  72,  92,  78,  64,  68,  87,  69,  55,  56,  80,  109, 81,
        87,  95,  98,  103, 104, 103, 62,  77,  113, 121, 112, 100, 120, 92,  101, 103, 99,  255,
        194, 0,   11,  8,   0,   8,   0,   8,   1,   1,   17,  0,   255, 196, 0,   20,  0,   1,
        0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   3,   255, 218,
        0,   8,   1,   1,   0,   0,   0,   1,   63,  255, 196, 0,   21,  16,  1,   1,   0,   0,
        0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   3,   0,   255, 218, 0,   8,
        1,   1,   0,   1,   5,   2,   48,  191, 255, 196, 0,   20,  16,  1,   0,   0,   0,   0,
        0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   255, 218, 0,   8,   1,   1,
        0,   6,   63,  2,   127, 255, 196, 0,   21,  16,  1,   1,   0,   0,   0,   0,   0,   0,
        0,   0,   0,   0,   0,   0,   0,   0,   0,   97,  255, 218, 0,   8,   1,   1,   0,   1,
        63,  33,  131, 255, 218, 0,   8,   1,   1,   0,   0,   0,   16,  255, 0,   255, 196, 0,
        21,  16,  1,   1,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
        0,   49,  255, 218, 0,   8,   1,   1,   0,   1,   63,  16,  139, 255, 217};
    static const unsigned char cmyk[] = {
        255, 216, 255, 238, 0,   14,  65,  100, 111, 98,  101, 0,   100, 0,   0,   0,   0,   0,
        255, 219, 0,   67,  0,   16,  11,  12,  14,  12,  10,  16,  14,  13,  14,  18,  17,  16,
        19,  24,  40,  26,  24,  22,  22,  24,  49,  35,  37,  29,  40,  58,  51,  61,  60,  57,
        51,  56,  55,  64,  72,  92,  78,  64,  68,  87,  69,  55,  56,  80,  109, 81,  87,  95,
        98,  103, 104, 103, 62,  77,  113, 121, 112, 100, 120, 92,  101, 103, 99,  255, 192, 0,
        20,  8,   0,   8,   0,   8,   4,   67,  17,  0,   77,  17,  0,   89,  17,  0,   75,  17,
        0,   255, 196, 0,   31,  0,   0,   1,   5,   1,   1,   1,   1,   1,   1,   0,   0,   0,
        0,   0,   0,   0,   0,   1,   2,   3,   4,   5,   6,   7,   8,   9,   10,  11,  255, 196,
        0,   181, 16,  0,   2,   1,   3,   3,   2,   4,   3,   5,   5,   4,   4,   0,   0,   1,
        125, 1,   2,   3,   0,   4,   17,  5,   18,  33,  49,  65,  6,   19,  81,  97,  7,   34,
        113, 20,  50,  129, 145, 161, 8,   35,  66,  177, 193, 21,  82,  209, 240, 36,  51,  98,
        114, 130, 9,   10,  22,  23,  24,  25,  26,  37,  38,  39,  40,  41,  42,  52,  53,  54,
        55,  56,  57,  58,  67,  68,  69,  70,  71,  72,  73,  74,  83,  84,  85,  86,  87,  88,
        89,  90,  99,  100, 101, 102, 103, 104, 105, 106, 115, 116, 117, 118, 119, 120, 121, 122,
        131, 132, 133, 134, 135, 136, 137, 138, 146, 147, 148, 149, 150, 151, 152, 153, 154, 162,
        163, 164, 165, 166, 167, 168, 169, 170, 178, 179, 180, 181, 182, 183, 184, 185, 186, 194,
        195, 196, 197, 198, 199, 200, 201, 202, 210, 211, 212, 213, 214, 215, 216, 217, 218, 225,
        226, 227, 228, 229, 230, 231, 232, 233, 234, 241, 242, 243, 244, 245, 246, 247, 248, 249,
        250, 255, 218, 0,   14,  4,   67,  0,   77,  0,   89,  0,   75,  0,   0,   63,  0,   175,
        224, 175, 249, 103, 85,  255, 0,   225, 14,  255, 0,   166, 127, 165, 21,  232, 21,  255,
        217};
    unsigned char grey_file[sizeof(grey) + 8];
    memcpy(grey_file, grey, sizeof(grey));
    memcpy(grey_file + sizeof(grey), "trailer!", 8);
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:6in,height:8in,bleed:0in){\n"
        "  \\group(shadow:(paint:(r:200,g:30,b:30),blur:0mm,opacity:100%)){"
        "\\image(\"images/grey.jpg\",x:1in,y:1in,width:2in)}\n"
        "  \\image(\"images/cmyk.jpeg\",x:3in,y:1in,width:2in)\n"
        "  \\frame(f,x:1in,y:4in,width:4in,height:2in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(composer:line){JPEG paint}}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "images/grey.jpg", grey_file, sizeof(grey_file)) ==
              LITRYN_OK &&
          litryn_library_bank_supply_asset(bank, "images/cmyk.jpeg", cmyk, sizeof(cmyk)) ==
              LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, bank, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_library_bank_destroy(bank);
    const litryn_raster_limits limits = {
        .encoded_bytes = 4096, .pixels = 64, .memory_bytes = 1048576, .dimension = 8};
    litryn_raster_image *images[2] = {NULL, NULL};
    CHECK(litryn_raster_image_create(litryn_allocator_system(), grey_file, sizeof(grey_file),
                                     limits, NULL, &images[0], NULL) == LITRYN_OK &&
          litryn_raster_image_create(litryn_allocator_system(), cmyk, sizeof(cmyk), limits, NULL,
                                     &images[1], NULL) == LITRYN_OK);
    const litryn_raster_view gv = litryn_raster_image_view(images[0]);
    const litryn_raster_view cv = litryn_raster_image_view(images[1]);
    CHECK(gv.encoded_bytes == sizeof(grey_file) && gv.image_bytes == sizeof(grey) &&
          cv.encoded_bytes == sizeof(cmyk) && cv.image_bytes == sizeof(cmyk));
    CHECK(gv.format == LITRYN_RASTER_JPEG && gv.components == 1 && !gv.inverted &&
          cv.components == 4 && cv.inverted && cv.colour == LITRYN_JPEG_CMYK);
    /* In digest order, as every owner hands resources on. */
    if (memcmp(gv.digest, cv.digest, 32) > 0)
    {
        litryn_raster_image *t = images[0];
        images[0] = images[1];
        images[1] = t;
    }
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 113,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024,
        .resources = images,
        .resource_count = 2};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    litryn_raster_image_destroy(images[0]);
    litryn_raster_image_destroy(images[1]);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    CHECK(scene_occurrences(&pdf, "/Subtype /Image ") == 2 && !scene_occurrences(&pdf, "/SMask "));
    /* The grey JPEG's hard shadow: a rectangle of what shows of it, in the shadow's paint. */
    CHECK(scene_occurrences(&pdf, "0.784313725 0.117647059 0.117647059 rg\n") == 1);
    CHECK(scene_occurrences(&pdf, "/Filter /DCTDecode ") == 2);
    CHECK(scene_occurrences(&pdf, " /ColorSpace /DeviceGray /BitsPerComponent 8 /Filter "
                                  "/DCTDecode") == 1);
    CHECK(scene_occurrences(&pdf, " /ColorSpace /DeviceCMYK /Decode [1 0 1 0 1 0 1 0] "
                                  "/BitsPerComponent 8 /Filter /DCTDecode") == 1);
    /* Each image's exact bytes, as one stream; the grey file's trailer is not embedded. */
    const unsigned char *files[2] = {grey, cmyk};
    const size_t sizes[2] = {sizeof(grey), sizeof(cmyk)};
    for (size_t k = 0; k < 2; ++k)
    {
        size_t found = 0;
        for (size_t i = 0; i + sizes[k] <= pdf.length; ++i)
        {
            found += !memcmp((const unsigned char *)pdf.data + i, files[k], sizes[k]) &&
                     !memcmp((const unsigned char *)pdf.data + i - 7, "stream\n", 7) &&
                     !memcmp((const unsigned char *)pdf.data + i + sizes[k], "\nendstream", 10);
        }
        CHECK(found == 1);
    }
    CHECK(!scene_occurrences(&pdf, "trailer!"));
    litryn_vector_destroy(&pdf);
    litryn_vector svg;
    CHECK(litryn_vector_init(&svg, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) ==
          LITRYN_OK);
    CHECK(scene_occurrences(&svg, "href=\"data:image/jpeg;base64,/9j/") == 2 &&
          !scene_occurrences(&svg, "data:image/png"));
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    puts("PASS JPEG paint: exact bytes in PDF by DCTDecode, grey and inverted CMYK, image/jpeg "
         "in SVG");
    return native_jpeg_orientation(fonts, grey, sizeof(grey));
#endif
}

/* Placed PDF pages: a page of a two-page PDF becomes a form XObject, its box and rotation the
 * form's box and matrix, its content stream's exact bytes and filter the form's, and every object
 * its resources reach copied and renumbered, a reference to a free object written null. SVG, which
 * renders no PDF, draws the page's box with the file's name, the page and the notice. */
static bool native_pdf_paint(litryn_font_opentype *fonts)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    return true;
#else
    static const char *const objects[] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 /MediaBox [0 0 144 72] >>",
        "<< /Type /Page /Parent 2 0 R /Contents 5 0 R /Resources << /Font << /F 6 0 R >> "
        "/XObject << /X 7 0 R >> /Gone 40 0 R >> >>",
        "<< /Type /Page /Parent 2 0 R /Rotate 90 /CropBox [10 0 154 72] /MediaBox [0 0 216 72] "
        "/Contents 5 0 R /Resources 8 0 R /Group << /S /Transparency /CS /DeviceRGB >> >>",
        "<< /Length 23 >>\nstream\n0 0 1 rg 0 0 50 50 re f\nendstream",
        "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 1 1] /FontMatrix [1 0 0 1 0 0] "
        "/CharProcs << >> /Encoding << /Differences [] >> /FirstChar 0 /LastChar 0 /Widths [0] "
        ">>",
        "<< /Type /XObject /Subtype /Form /BBox [0 0 1 1] /Length 4 >>\nstream\nn n \nendstream",
        "<< /XObject << /X 7 0 R >> >>"};
    char file[4096];
    size_t offsets[9] = {0};
    int n = snprintf(file, sizeof(file), "%%PDF-1.4\n");
    for (size_t k = 0; k < 8; ++k)
    {
        offsets[k + 1] = (size_t)n;
        n += snprintf(file + n, sizeof(file) - (size_t)n, "%zu 0 obj\n%s\nendobj\n", k + 1,
                      objects[k]);
    }
    const int xref = n;
    n += snprintf(file + n, sizeof(file) - (size_t)n, "xref\n0 9\n0000000000 65535 f \n");
    for (size_t k = 1; k <= 8; ++k)
    {
        n += snprintf(file + n, sizeof(file) - (size_t)n, "%010zu 00000 n \n", offsets[k]);
    }
    n += snprintf(file + n, sizeof(file) - (size_t)n,
                  "trailer\n<< /Size 9 /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n", xref);
    CHECK(n > 0 && (size_t)n < sizeof(file));
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:6in,height:8in,bleed:0in){\n"
        "  \\image(\"art/leaflet.pdf\",x:1in,y:1in)\n"
        "  \\image(\"art/leaflet.pdf\",x:1in,y:3in,pdf-page:2,width:2in)\n"
        "  \\frame(f,x:1in,y:6in,width:4in,height:1in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(composer:line){Placed pages}}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "art/leaflet.pdf", file, (size_t)n) == LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, bank, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_library_bank_destroy(bank);
    const litryn_raster_limits limits = {
        .encoded_bytes = 4096, .pixels = 64, .memory_bytes = 1048576, .dimension = 8};
    litryn_raster_image *image = NULL;
    CHECK(litryn_raster_image_create(litryn_allocator_system(), (const unsigned char *)file,
                                     (size_t)n, limits, NULL, &image, NULL) == LITRYN_OK);
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 114,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024,
        .resources = &image,
        .resource_count = 1};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    litryn_raster_image_destroy(image);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    /* Two forms: page 1 upright from its inherited media box, page 2 turned a quarter clockwise
     * from its crop box, with its transparency group. Each copies what its resources reach. */
    CHECK(scene_occurrences(&pdf, "/Subtype /Form /BBox [0 0 144 72] /Matrix [1 0 0 1 0 0] "
                                  "/Resources << /Font << /F ") == 1);
    CHECK(scene_occurrences(&pdf, "/Subtype /Form /BBox [10 0 154 72] /Matrix [0 -1 1 0 0 154] "
                                  "/Resources ") == 1);
    CHECK(scene_occurrences(&pdf, "/Group << /S /Transparency /CS /DeviceRGB >> /Length ") == 1);
    CHECK(scene_occurrences(&pdf, "/Gone null >>") == 1);
    CHECK(scene_occurrences(&pdf, "stream\n0 0 1 rg 0 0 50 50 re f\nendstream") == 2);
    CHECK(scene_occurrences(&pdf, "/Type3 /FontBBox [0 0 1 1] /FontMatrix [1 0 0 1 0 0] ") == 1);
    CHECK(scene_occurrences(&pdf, "/Subtype /Form /BBox [0 0 1 1] /Length 4 >>\nstream\nn n "
                                  "\nendstream") == 2);
    /* Neither the page dictionaries nor the page tree are copied. */
    CHECK(!scene_occurrences(&pdf, "/Rotate 90") && !scene_occurrences(&pdf, "/CropBox [10 0") &&
          !scene_occurrences(&pdf, "/Kids [3 0 R 4 0 R]"));
    /* Each form scaled from its box in points to the placed size, drawn from a page's first
     * graphics state whatever the page around it has set (its CMYK black). */
    CHECK(scene_occurrences(&pdf, "cm 0 g 0 G 1 w 0 J 0 j 10 M [] 0 d /im") == 2);
    litryn_vector_destroy(&pdf);
    litryn_vector svg;
    CHECK(litryn_vector_init(&svg, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) ==
          LITRYN_OK);
    CHECK(scene_occurrences(&svg, "href=\"data:image/svg+xml;base64,") == 2 &&
          !scene_occurrences(&svg, "%PDF"));
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    puts("PASS placed PDF paint: pages as form XObjects with box, rotation, group and their "
         "objects copied and renumbered; SVG draws each page's box");
    return true;
#endif
}

/* A placed SVG paints as native records, alike in PDF and SVG: its window's clip and viewport map
 * as scopes, its shapes as filled and stroked paths of the image's source, an even-odd fill and
 * clip, a miter limit, a gradient with its own geometry and a translucent group. */
static bool native_svg_paint(litryn_font_opentype *fonts)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    return true;
#else
    static const char drawing[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" viewBox=\"0 0 200 "
        "100\"><defs><linearGradient id=\"g\"><stop stop-color=\"#102030\"/><stop offset=\"1\" "
        "stop-color=\"#f0e0d0\"/></linearGradient><clipPath id=\"c\" clip-rule=\"evenodd\"><path "
        "d=\"M0 0h200v100H0z M50 25h100v50H50z\"/></clipPath></defs><rect width=\"200\" "
        "height=\"100\" fill=\"url(#g)\"/><g opacity=\"0.5\" clip-path=\"url(#c)\"><path d=\"M10 "
        "10h80v80h-80z M30 30h40v40h-40z\" fill=\"#c03\" fill-rule=\"evenodd\"/></g><path d=\"M110 "
        "90l40-80l40 80\" fill=\"none\" stroke=\"#036\" stroke-width=\"6\" "
        "stroke-miterlimit=\"8\"/></svg>";
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:6in,height:8in,bleed:0in){\n"
        "  \\image(\"art/mark.svg\",x:1in,y:1in)\n"
        "  \\frame(f,x:1in,y:6in,width:4in,height:1in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(composer:line){Placed drawing}}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "art/mark.svg", drawing, sizeof(drawing) - 1) ==
          LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, bank, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_library_bank_destroy(bank);
    const litryn_raster_limits limits = {
        .encoded_bytes = 4096, .pixels = 64, .memory_bytes = 1048576, .dimension = 8};
    litryn_raster_image *image = NULL;
    CHECK(litryn_raster_image_create(litryn_allocator_system(), (const unsigned char *)drawing,
                                     sizeof(drawing) - 1, limits, NULL, &image, NULL) == LITRYN_OK);
    CHECK(litryn_raster_image_view(image).format == LITRYN_RASTER_SVG &&
          litryn_raster_image_view(image).drawing->item_count == 5);
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 115,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024,
        .resources = &image,
        .resource_count = 1};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    litryn_raster_image_destroy(image);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    CHECK(!scene_occurrences(&pdf, "/Subtype /Image") && !scene_occurrences(&pdf, "<svg"));
    CHECK(scene_occurrences(&pdf, "/ShadingType 2 ") == 1);
    CHECK(scene_occurrences(&pdf, "f*\n") == 1 && scene_occurrences(&pdf, "W* n\n") >= 1);
    CHECK(scene_occurrences(&pdf, " j 8.000000000 M S") == 1);
    litryn_vector_destroy(&pdf);
    litryn_vector svg;
    CHECK(litryn_vector_init(&svg, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) ==
          LITRYN_OK);
    CHECK(scene_occurrences(&svg, "data-image=") == 1 &&
          scene_occurrences(&svg, "data-graphic=") == 3);
    CHECK(scene_occurrences(&svg, " fill-rule=\"evenodd\"") == 1 &&
          scene_occurrences(&svg, " stroke-miterlimit=\"8.000000000\"") == 1 &&
          scene_occurrences(&svg, "\" clip-rule=\"evenodd\"/></clipPath>") == 1 &&
          scene_occurrences(&svg, " opacity=\"0.500000000\"") == 1);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    puts("PASS placed SVG paint: native records in PDF and SVG alike, its window and viewport as "
         "scopes, even-odd fills and clips, a miter limit, a gradient and a translucent group");
    return true;
#endif
}

/* A placed SVG painted many times: an artwork's, used three times on two pages, then a figure's
 * picture, each painting with its own window (one image painted more often than images exist). */
static bool native_svg_repeated(litryn_font_opentype *fonts)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    return true;
#else
    static const char drawing[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" viewBox=\"0 0 200 "
        "100\"><path d=\"M110 90l40-80l40 80\" fill=\"none\" stroke=\"#036\" stroke-width=\"6\" "
        "stroke-miterlimit=\"8\"/></svg>";
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\artwork(mark){\\image(\"art/mark.svg\",x:0in,y:0in,width:0.5in)}\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\mark(x:0.25in,y:0.25in)\n"
        "  \\mark(x:2in,y:0.25in)\n"
        "  \\frame(f,x:0.5in,y:1in,width:3in,height:1.8in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\page(q,width:4in,height:3in,bleed:0in){\\mark(x:1in,y:1in)}\n"
        "\\story(s,through:[f]){Before.\n\n"
        "\\figure(m){\n"
        "\\group(width:1in,height:0.5in,fit:contain,alt:\"A mark\"){\\image(\"art/mark.svg\")}\n"
        "\\caption{A mark.}\n"
        "}\n\nAfter.}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "art/mark.svg", drawing, sizeof(drawing) - 1) ==
          LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, bank, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_library_bank_destroy(bank);
    const litryn_raster_limits limits = {
        .encoded_bytes = 4096, .pixels = 64, .memory_bytes = 1048576, .dimension = 8};
    litryn_raster_image *image = NULL;
    CHECK(litryn_raster_image_create(litryn_allocator_system(), (const unsigned char *)drawing,
                                     sizeof(drawing) - 1, limits, NULL, &image, NULL) == LITRYN_OK);
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 115,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024,
        .resources = &image,
        .resource_count = 1};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    litryn_raster_image_destroy(image);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    /* Three uses of the artwork and the figure, each in its window. */
    CHECK(scene_occurrences(&pdf, "/Type /Page ") == 2 &&
          scene_occurrences(&pdf, " j 8.000000000 M S") == 4);
    litryn_vector_destroy(&pdf);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    puts("PASS placed SVG painted many times: an artwork's three uses on two pages and a figure's, "
         "each in its own window");
    return true;
#endif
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

static bool native_proof_alpha(litryn_font_opentype *fonts, const char *proof_path)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    (void)proof_path;
    return true;
#else
    const unsigned char *png = alpha_png;
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:6in,height:8in,bleed:1in/8){\n"
        "  "
        "\\rectangle(x:1in,y:1in,width:4in,height:4in,fill:(r:255,g:128,b:0))"
        "\n"
        "  "
        "\\rectangle(x:1in,y:6in,width:1in/48,height:1in/"
        "48,fill:(r:0,g:0,b:0))\n"
        "  "
        "\\rectangle(x:0.5in,y:6in,width:1in/48,height:1in/"
        "48,fill:(r:255,g:255,b:255))\n"
        "  \\image(\"images/alpha.png\",x:1in,y:1in,width:4in)\n"
        "  "
        "\\image(\"images/alpha.png\",x:1in,y:6in,width:1in/48)\n"
        "  "
        "\\image(\"images/alpha.png\",x:0.5in,y:6in,width:1in/48)\n"
        "  \\frame(f,x:1in,y:1in,width:4in,height:5in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(composer:line){Alpha proof}}\n"
        "\n"
        "\n"
        "\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(image_graph(&f, "images/alpha.png", png, sizeof(alpha_png), &graph));
    litryn_raster_image *image = NULL;
    CHECK(litryn_raster_image_create(
              litryn_allocator_system(), png, sizeof(alpha_png),
              (litryn_raster_limits){
                  .encoded_bytes = 4096, .pixels = 4, .memory_bytes = 1048576, .dimension = 2},
              NULL, &image, NULL) == LITRYN_OK);
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 109,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024,
        .resources = &image,
        .resource_count = 1};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    litryn_raster_image_destroy(image);
    CHECK(scene_pdf_checks(litryn_native_publication_scene(publication), proof_path, "alpha", 1, 1,
                           1));
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    return true;
#endif
}

/* A graph allocator that overwrites what it frees, so nothing can go on reading it unnoticed. */
static void *scribble_allocate(void *user, size_t size, size_t alignment)
{
    (void)user;
    void *memory = NULL;
    return litryn_allocate(litryn_allocator_system(), size, alignment, &memory) == LITRYN_OK
               ? memory
               : NULL;
}

static void scribble_release(void *user, void *memory, size_t size, size_t alignment)
{
    (void)user;
    if (memory)
    {
        memset(memory, 0xcd, size);
        litryn_deallocate(litryn_allocator_system(), memory, size, alignment);
    }
}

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
} composed;

static bool composed_build(composed *c, const char *source, litryn_font_opentype *fonts,
                           litryn_allocator graph_allocator, bool required)
{
    CHECK(create(&c->f, source, 0));
    CHECK(litryn_publishing_build(graph_allocator, c->f.source, source_id, c->f.authored,
                                  &c->graph) == LITRYN_OK &&
          c->graph.result);
    litryn_native_publication_request q = {
        .document = document_request(&c->f),
        .syntax = c->f.syntax,
        .fonts = fonts,
        .publication = 113,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024,
        .effects = c->effects};
    q.document.document.publishing = c->graph.result;
    litryn_native_publication_report report;
    const litryn_result r =
        litryn_native_publication_create(litryn_allocator_system(), &q, &c->publication, &report);
    CHECK(r == LITRYN_OK || (!required && r == LITRYN_ERROR_OUT_OF_MEMORY));
    if (r != LITRYN_OK)
    {
        litryn_publishing_destroy(c->graph.result);
        destroy(&c->f);
    }
    return r == LITRYN_OK;
}

static bool composed_create(composed *c, const char *source, litryn_font_opentype *fonts,
                            litryn_allocator graph_allocator)
{
    return composed_build(c, source, fonts, graph_allocator, true);
}

/* The same, refused only by memory (the kept effects' allocator failing). */
static bool composed_try(composed *c, const char *source, litryn_font_opentype *fonts)
{
    return composed_build(c, source, fonts, litryn_allocator_system(), false);
}

static void composed_destroy(composed *c)
{
    litryn_native_publication_destroy(c->publication);
    litryn_publishing_destroy(c->graph.result);
    destroy(&c->f);
}

#define COMPOSED_HEAD \
    "\\style(basic, font-family:\"Tinos\",font-size:12pt, objective:fit-first," \
    "align:start)\n\\document(style: basic)\n"

/* Paint needs no graph once the scene exists: clips and painted shapes are the scene's own. */
static bool composed_paint_outlives_graph(litryn_font_opentype *fonts)
{
    static const char source[] = COMPOSED_HEAD "\\let(lens:\\ellipse(width:2in,height:2in))\n"
                                               "\\story(s,through:[f]){Words behind a lens.}\n"
                                               "\\page(p,width:6in,height:9in){\n"
                                               "  \\group(clip:lens,opacity:50%){\n"
                                               "    \\frame(f,x:0in,y:0in,width:2in,height:2in)\n"
                                               "    \\lens(x:1in,y:1in,fill:(r:1,g:2,b:3))\n"
                                               "  }\n"
                                               "}\n";
    composed c = {0};
    const litryn_allocator scribbling = {NULL, scribble_allocate, scribble_release};
    CHECK(composed_create(&c, source, fonts, scribbling));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_vector before[2], after[2];
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &before[0],
                                  &work) == LITRYN_OK);
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &before[1],
                                  &work) == LITRYN_OK);
    litryn_publishing_destroy(c.graph.result);
    c.graph.result = NULL;
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &after[0],
                                  &work) == LITRYN_OK);
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &after[1],
                                  &work) == LITRYN_OK);
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(before[i].length == after[i].length &&
              !memcmp(before[i].data, after[i].data, before[i].length));
        litryn_vector_destroy(&before[i]);
        litryn_vector_destroy(&after[i]);
    }
    composed_destroy(&c);
    puts("PASS a scene's paint holds its own geometry: bytes equal after the graph is gone");
    return true;
}

/* A group's blend (LANGUAGE_12 §5) composites it last: SVG says mix-blend-mode, PDF a transparency
 * group drawn through a graphics state with /BM, on a page that is an RGB transparency group with
 * the white paper SVG paints. SVG isolates a clipped group, so PDF makes the nearest clipped scope
 * a transparency group too, unless an opacity, mask or blend between them already is one; normal
 * blends nothing. */
static bool composed_blend(litryn_font_opentype *fonts)
{
    static const char source[] = COMPOSED_HEAD
        "\\let(lens:\\ellipse(width:2in,height:2in))\n"
        "\\story(s,through:[f]){Blended words.}\n"
        "\\page(p,width:6in,height:9in){\n"
        "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n"
        "  \\group(blend:multiply){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black)}\n"
        "  \\group(blend:normal){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black)}\n"
        "  \\group(clip:lens){\\group(blend:screen){\\lens(x:0in,y:0in,fill:black)}}\n"
        "  \\group(clip:lens,opacity:50%){\\group(blend:darken){\\lens(x:0in,y:0in,fill:black)}}\n"
        "  \\group(clip:lens){\\group(x:1in){\\group(blend:color-dodge){\n"
        "    \\lens(x:0in,y:0in,fill:black)}}}\n"
        "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_vector svg, pdf;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) ==
          LITRYN_OK);
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    CHECK(scene_occurrences(&svg, " style=\"mix-blend-mode:") == 4 &&
          scene_occurrences(&svg, "mix-blend-mode:multiply\"") == 1 &&
          scene_occurrences(&svg, "mix-blend-mode:color-dodge\"") == 1 &&
          !scene_occurrences(&svg, "mix-blend-mode:normal"));
    /* Four blends; the first clipped group isolates, the third too through a translation; the
     * opacity's group already is one. */
    CHECK(scene_occurrences(&pdf, "/BM /") == 4 && scene_occurrences(&pdf, "/BM /Multiply") == 1 &&
          scene_occurrences(&pdf, "/BM /ColorDodge") == 1 &&
          scene_occurrences(&pdf, "/BM /Darken") == 1);
    CHECK(scene_occurrences(&pdf, "<< /Type /ExtGState /ca ") == 7);
    CHECK(scene_occurrences(&pdf, " /Group << /S /Transparency /CS /DeviceRGB >>") == 1 &&
          scene_occurrences(&pdf, "1 1 1 rg 0 0 6") == 1);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    /* With no blend nothing changes: no page group, no paper. */
    static const char plain[] =
        COMPOSED_HEAD "\\story(s,through:[f]){Words.}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n"
                      "  \\group(clip:bounds,width:1in,height:1in){\n"
                      "    \\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black)}\n"
                      "}\n";
    c = (composed){0};
    CHECK(composed_create(&c, plain, fonts, litryn_allocator_system()));
    CHECK(litryn_native_scene_pdf(litryn_native_publication_scene(c.publication),
                                  litryn_allocator_system(), svg_limits(), &pdf,
                                  &work) == LITRYN_OK);
    CHECK(!scene_occurrences(&pdf, "/Transparency /CS /DeviceRGB >> /Resources 3") &&
          !scene_occurrences(&pdf, " /Group << /S /Transparency /CS /DeviceRGB >>") &&
          !scene_occurrences(&pdf, "<< /Type /ExtGState /ca ") &&
          !scene_occurrences(&pdf, "1 1 1 rg 0 0 "));
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    puts("PASS a group's blend: mix-blend-mode in SVG, /BM in PDF on an RGB page with paper, "
         "a clipped group isolating as SVG's does");
    return true;
}

/* Text `overprint` (LANGUAGE_12 §5): `fill` puts any colour's glyphs under /ov, a nested colour
 * keeping it; `none` knocks out even the built-in black, which uncoloured text then names
 * (#000000, K100); `both` overprints; text lines knock out whatever their text does. Unset, the
 * built-in black overprints as before. The standalone SVG marks an explicit overprint alone. */
static bool composed_text_overprint(litryn_font_opentype *fonts)
{
    static const char source[] =
        COMPOSED_HEAD "\\style(over,color:(c:0%,m:100%,y:0%,k:0%),overprint:fill)\n"
                      "\\style(knock,overprint:none)\n"
                      "\\story(s,through:[f]){Black\n\n\\block(over){Mag "
                      "\\format(color:(c:100%,m:0%,y:0%,k:0%)){Cy}}\n\n"
                      "\\block(knock){Kn \\format(overprint:both){Bo}}\n\n"
                      "\\format(underline:true,overprint:fill){Un}}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:1in,y:1in,width:4in,height:4in)\n"
                      "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_vector svg, pdf;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) ==
          LITRYN_OK);
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    /* Lines `Black`, `Mag Cy`, `Kn Bo` and `Un`, spaces drawn: each but the third opens an
     * overprinting state at its start, the third at `Bo`; `Kn `'s glyphs name K100. */
    CHECK(scene_occurrences(&pdf, "q /ov gs\n") == 4 &&
          scene_occurrences(&pdf, "q /ov gs\nq 0 1 0 0 k\n") == 1 &&
          scene_occurrences(&pdf, "q 0 1 0 0 k\n") == 4 &&
          scene_occurrences(&pdf, "q 1 0 0 0 k\n") == 2 &&
          scene_occurrences(&pdf, "q 0 0 0 1 k\n") == 7 &&
          scene_occurrences(&pdf, "/Artifact BMC\nq 0 0 0 1 k\n") == 1 &&
          scene_occurrences(&pdf, "/Artifact BMC\nq /ov gs\nq 0 0 0 1 k\n") == 1);
    /* The underline knocks out: drawn after the line's state closes. */
    CHECK(scene_occurrences(&pdf, " Do Q\nQ\nq\n0 0 0 1 k\n") == 1);
    /* Marked: `Mag Cy` and `Bo` and `Un`; K100 by name and knocked out: `Kn ` and the underline. */
    CHECK(scene_occurrences(&svg, " data-overprint=\"1\"") == 10 &&
          scene_occurrences(&svg, "fill=\"#000000\" data-ink=\"cmyk 0 0 0 1 black\"/>") == 4);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    puts("PASS text overprint: fill and both overprint any colour, none knocks out the built-in "
         "black, text lines knock out");
    return true;
}

/* What follows the `n`th `key` in `bytes` up to `stop`, as written: geometry to compare. */
static bool scene_text_after(const litryn_vector *bytes, const char *key, size_t n,
                             const char *stop, char *out, size_t size)
{
    const char *at = bytes->data, *end = at + bytes->length;
    const size_t k = strlen(key), m = strlen(stop);
    for (size_t seen = 0; at + k <= end; ++at)
    {
        if (memcmp(at, key, k) || seen++ != n)
        {
            continue;
        }
        for (const char *close = at + k; close + m <= end; ++close)
        {
            if (!memcmp(close, stop, m))
            {
                const size_t length = (size_t)(close - (at + k));
                if (length >= size)
                {
                    return false;
                }
                memcpy(out, at + k, length);
                out[length] = 0;
                return true;
            }
        }
        return false;
    }
    return false;
}

/* The numbers of an SVG path's data, `d`, in order, at most `capacity`; false past it. */
static bool scene_path_numbers(const char *d, double *out, size_t capacity, size_t *count)
{
    *count = 0;
    for (const char *at = d; *at;)
    {
        if (strchr("MLQCZ ", *at))
        {
            ++at;
            continue;
        }
        char *end = NULL;
        const double v = strtod(at, &end);
        if (end == at || *count == capacity)
        {
            return false;
        }
        out[(*count)++] = v;
        at = end;
    }
    return true;
}

/* `text-stroke` (LANGUAGE_12 §5): each stroked glyph's outline stroked over its fill, in PDF after
 * its form and in SVG after its use, in page coordinates, so the pen is the page-space width
 * whatever the glyph's horizontal scale: the oracle beside each SVG stroke is the glyph's own
 * outline (its definition) through its use's matrix, point for point. A paint left out is the
 * text's colour, a part merges with the stroke it overrides, `none` removes it, a space strokes
 * nothing; `overprint: stroke` overprints the stroke alone (the fill then knocks out, K100 by
 * name). */
static bool composed_text_stroke(litryn_font_opentype *fonts)
{
    static const char source[] =
        COMPOSED_HEAD "\\let(rust:(r:180,g:80,b:40))\n"
                      "\\style(edge,text-stroke:(paint:rust,width:1pt,join:round))\n"
                      "\\story(s,through:[f]){Ab \\format(edge){Cd \\format(text-stroke:none){E} "
                      "\\format(color:(c:0%,m:100%,y:0%,k:0%),text-stroke:(width:2pt)){F}} "
                      "\\format(text-stroke:black,overprint:stroke){G} "
                      "\\format(text-stroke:(width:0.5pt)){H}}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:1in,y:1in,width:4in,height:4in)\n"
                      "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_vector svg, pdf;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) ==
          LITRYN_OK);
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    /* C, d and F in rust (F's width 2pt, its join merged), G in black, H in the text's black. */
    CHECK(scene_occurrences(&pdf, " S Q\n") == 5 &&
          scene_occurrences(&pdf, "0.013888889 w 1 j 4 M S Q\n") == 2 &&
          scene_occurrences(&pdf, "0.027777778 w 1 j 4 M S Q\n") == 1 &&
          scene_occurrences(&pdf, "0.013888889 w 0 j 4 M S Q\n") == 1 &&
          scene_occurrences(&pdf, "0.006944444 w 0 j 4 M S Q\n") == 1 &&
          scene_occurrences(&pdf, "q 0.705882353 0.313725490 0.156862745 RG\n") == 3 &&
          scene_occurrences(&pdf, "q 0 0 0 1 K\n") == 2);
    /* G's stroke overprints, its fill (no colour, overprint: stroke) knocks out in K100 by name;
     * H's stroke knocks out, its fill in the built-in black overprints. */
    CHECK(scene_occurrences(&pdf, "q /ov gs\nq 0 0 0 1 K\n") == 1);
    /* Page coordinates: a stroke's first point is inside the frame, in inches. */
    char text[64];
    CHECK(scene_text_after(&pdf, "RG\n", 0, " ", text, sizeof(text)));
    const double first = strtod(text, NULL);
    CHECK(first > 1 && first < 5);
    CHECK(scene_occurrences(&svg, "<path data-text-stroke=\"\" d=\"") == 5 &&
          scene_occurrences(&svg, "stroke=\"#b45028\" stroke-width=\"0.013888889\" "
                                  "stroke-linejoin=\"round\" pointer-events") == 2 &&
          scene_occurrences(&svg, "stroke=\"#000000\" stroke-width=\"0.013888889\" "
                                  "data-ink=\"cmyk 0 0 0 1 black\" data-overprint=\"1\"") == 1);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);

    /* Under a horizontal scale (glyph scaling in a justified line) the outline is the glyph's
     * through its matrix and the pen the same page-space width. */
    static const char scaled[] = COMPOSED_HEAD
        "\\style(tight,align:justify,word-spacing:(min:100%,max:100%),"
        "glyph-scaling:(min:98%,max:102%),text-stroke:(width:0.5pt))\n"
        "\\story(s,through:[f]){\\block(tight){Wide words make a line whose glyphs stretch "
        "to its measure; wide words make a line whose glyphs stretch again. End}}\n"
        "\\page(p,width:6in,height:9in){\n"
        "  \\frame(f,x:1in,y:1in,width:2.2in,height:4in)\n"
        "}\n";
    c = (composed){0};
    CHECK(composed_create(&c, scaled, fonts, litryn_allocator_system()));
    CHECK(litryn_native_scene_svg(litryn_native_publication_scene(c.publication),
                                  litryn_allocator_system(), svg_limits(), &svg,
                                  &work) == LITRYN_OK);
    const char *at = svg.data, *end = at + svg.length;
    size_t checked = 0, uneven = 0;
    static double outline[4096], stroke[4096];
    for (;;)
    {
        const char *use = NULL;
        for (const char *k = at; k + 10 <= end; ++k)
        {
            if (!memcmp(k, "<use href=", 10))
            {
                use = k;
                break;
            }
        }
        if (!use)
        {
            break;
        }
        const char *close = memchr(use, '>', (size_t)(end - use));
        CHECK(close);
        at = close + 1;
        if ((size_t)(end - at) < 30 || memcmp(at, "<path data-text-stroke=\"\" d=\"", 29))
        {
            continue; /* A space: nothing stroked. */
        }
        /* Its glyph's definition and matrix. */
        char id[64] = "<path id=\"";
        const char *name = use + 12; /* After `<use href="#`. */
        const char *quote = memchr(name, '"', (size_t)(close - name));
        CHECK(quote && (size_t)(quote - name) < 40);
        memcpy(id + 10, name, (size_t)(quote - name));
        memcpy(id + 10 + (quote - name), "\" d=\"", 6);
        const char *def = strstr(svg.data, id);
        CHECK(def);
        const char *matrix = strstr(use, "transform=\"matrix(");
        CHECK(matrix && matrix < close);
        double m[6];
        CHECK(sscanf(matrix + 18, "%lf %lf %lf %lf %lf %lf", &m[0], &m[1], &m[2], &m[3], &m[4],
                     &m[5]) == 6);
        static char data[65536];
        size_t n_outline = 0, n_stroke = 0;
        {
            const char *from = def + strlen(id);
            const char *to = strchr(from, '"');
            CHECK(to && (size_t)(to - from) < sizeof(data));
            memcpy(data, from, (size_t)(to - from));
            data[to - from] = 0;
            CHECK(scene_path_numbers(data, outline, 4096, &n_outline));
        }
        {
            const char *from = at + 29;
            const char *to = memchr(from, '"', (size_t)(end - from));
            CHECK(to && (size_t)(to - from) < sizeof(data));
            memcpy(data, from, (size_t)(to - from));
            data[to - from] = 0;
            CHECK(scene_path_numbers(data, stroke, 4096, &n_stroke));
            CHECK(!memcmp(to, "\" fill=\"none\" stroke=\"#000000\" stroke-width=\"0.006944444\"",
                          57));
        }
        CHECK(n_outline == n_stroke && n_outline % 2 == 0 && n_outline);
        for (size_t i = 0; i < n_outline; i += 2)
        {
            const double x = m[0] * outline[i] + m[2] * outline[i + 1] + m[4];
            const double y = m[1] * outline[i] + m[3] * outline[i + 1] + m[5];
            /* Each written number is within half a nanounit: the matrix's error times the
             * outline's coordinates, the outline's times the scale, and the stroke's own. */
            const double bound = 1e-9 * (2 + fabs(outline[i]) + fabs(outline[i + 1]));
            CHECK(fabs(x - stroke[i]) < bound && fabs(y - stroke[i + 1]) < bound);
        }
        uneven += fabs(fabs(m[0]) - fabs(m[3])) > 1e-9;
        ++checked;
    }
    CHECK(checked > 40 && uneven > 0);
    litryn_vector_destroy(&svg);
    composed_destroy(&c);
    puts("PASS text-stroke: page-space pens over the fill, merged parts, none, overprint: stroke, "
         "and each outline the glyph's through its matrix under a horizontal scale");
    return true;
}

/* Gradient text (LANGUAGE_12 §12 "a gradient spans its object's bounding box"; the text's object is
 * the frame it stands in): each inked glyph's outline, in page coordinates, clips a shading that
 * spans its frame's box exactly as that frame's own gradient fill does, upright and in a rotated
 * group; a space paints nothing. SVG writes the glyph's place unfilled, then its outline filled
 * with its page's definition; the editor's run names a table of each frame's shade. */
static bool composed_text_gradient(litryn_font_opentype *fonts)
{
    static const char source[] = COMPOSED_HEAD
        "\\let(dusk:\\linear-gradient([(r:255,g:150,b:60),(r:150,g:70,b:230)],angle:60deg))\n"
        "\\style(glow,color:dusk)\n"
        "\\story(s,through:[f,g]){\\format(glow){Sunset over the harbour, slow and long, the "
        "water turning from rust to violet while the last boats come in. Sunset over the "
        "harbour, slow and long, the water turning from rust to violet while the last boats "
        "come in. Sunset over the harbour, slow and long.} Plain words end it.}\n"
        "\\page(p,width:6in,height:9in){\n"
        "  \\frame(f,x:1in,y:1in,width:2in,height:0.75in,fill:dusk)\n"
        "  \\group(x:1in,y:4in,rotation:20deg){\\frame(g,x:0in,y:0in,width:2.5in,height:2in,"
        "fill:dusk)}\n"
        "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_vector svg, pdf, runs;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) ==
          LITRYN_OK);
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    litryn_text_svg_limits editor = svg_limits();
    editor.glyph_runs = true;
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), editor, &runs, &work) ==
          LITRYN_OK);
    /* Two frame fills and two text shades: each text shade's span is its frame's fill's. */
    char coords[4][160];
    for (size_t k = 0; k < 4; ++k)
    {
        CHECK(scene_text_after(&pdf, "/Coords [", k, "]", coords[k], sizeof(coords[k])));
    }
    CHECK(!scene_text_after(&pdf, "/Coords [", 4, "]", coords[0], sizeof(coords[0])));
    for (size_t k = 0; k < 4; ++k)
    {
        size_t equal = 0;
        for (size_t j = 0; j < 4; ++j)
        {
            equal += !strcmp(coords[k], coords[j]);
        }
        CHECK(equal == 2);
    }
    CHECK(strcmp(coords[0], coords[1]) || strcmp(coords[0], coords[2]));
    const size_t shaded = scene_occurrences(&pdf, "\nW n /tg");
    CHECK(shaded > 100 && scene_occurrences(&pdf, "\nW n /tg0 sh Q\n") &&
          scene_occurrences(&pdf, "\nW n /tg1 sh Q\n") &&
          scene_occurrences(&pdf, "/Shading << ") == 1 && scene_occurrences(&pdf, "/tg2") == 0);
    /* The plain words keep their forms. */
    CHECK(scene_occurrences(&pdf, " Do Q\n") >= 10);
    /* SVG: as many outlines, each after its unfilled use, filled with a gradient defined before
     * its first use on the page (the frames' fills name theirs too). */
    CHECK(scene_occurrences(&svg, "<path data-text-gradient=\"\" d=\"") == shaded &&
          scene_occurrences(&svg, " fill=\"none\"/><path data-text-gradient") +
                  scene_occurrences(&svg, " fill=\"none\"/><defs><linearGradient") ==
              shaded &&
          scene_occurrences(&svg, " fill=\"none\"/><defs><linearGradient") == 2 &&
          scene_occurrences(&svg, "\" fill=\"url(#litryn-gradient-0_") == shaded + 2);
    /* The editor's runs: one table per frame's run, field 22 naming its one shade. */
    CHECK(scene_occurrences(&runs, " data-gradients=\"0 ") == 2 &&
          scene_occurrences(&runs, " #ff963c 1.000000000 #9646e6\" data-glyphs=\"") == 2 &&
          scene_occurrences(&runs, "data-text-gradient") == 0);
    litryn_vector_destroy(&runs);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    puts("PASS gradient text: each glyph clips its frame's span of the gradient, upright and "
         "rotated, in PDF, SVG and the editor's runs");
    return true;
}

/* A gradient stroke (LANGUAGE_12 §5) paints as a gradient fill of the box its line paints would:
 * the oracle beside each stroke is that box filled. A level butt-capped line spans its ends and
 * half its width either side; a centred outline its bounds grown by half its width; an arrowhead
 * takes its line's geometry; inside an opacity group the stroke's form draws in the group's
 * space as the fill's shading does. PDF strokes through a shading pattern in a form of its own,
 * SVG through the same definition a fill takes. */
static bool composed_gradient_stroke(litryn_font_opentype *fonts)
{
    static const char source[] = COMPOSED_HEAD
        "\\let(sky:\\linear-gradient([(r:255,g:0,b:0),(r:0,g:0,b:255)],angle:30deg))\n"
        "\\page(p,width:4in,height:6in){\n"
        "  \\line(x:0.5in,y:1.75in,to:(x:3in,y:0in),stroke:(paint:sky,width:1in))\n"
        "  \\rectangle(x:0.5in,y:1.25in,width:3in,height:1in,fill:sky)\n"
        "  \\rectangle(x:0.5in,y:3in,width:1in,height:1in,stroke:(paint:sky,width:0.2in))\n"
        "  \\rectangle(x:0.4in,y:2.9in,width:1.2in,height:1.2in,fill:sky)\n"
        "  \\group(x:2in,y:3in,opacity:50%){\n"
        "    \\line(x:0in,y:0.25in,to:(x:1.5in,y:0in),stroke:(paint:sky,width:0.5in,end:arrow))\n"
        "    \\rectangle(x:0in,y:0in,width:1.5in,height:0.5in,fill:sky)\n"
        "  }\n"
        "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_vector svg, pdf;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) ==
          LITRYN_OK);
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    /* Three strokes, each its own form; the arrowhead a filled shading like the fills. */
    CHECK(scene_occurrences(&pdf, "/Pattern CS /p SCN\n") == 3 &&
          scene_occurrences(&pdf, "/PatternType 2 /Shading << /ShadingType 2 ") == 3 &&
          scene_occurrences(&pdf, " Do\nQ\nEMC\n") >= 3 && scene_occurrences(&pdf, " sh\n") == 4);
    /* Resources name each fill's shading first; the forms follow, in record order: the line,
     * the outline, the grouped line. Each stroke's geometry is its oracle's. */
    char shading[4][256], pattern[3][256];
    for (size_t k = 0; k < 4; ++k)
    {
        CHECK(scene_text_after(&pdf, "/Coords [", k, "]", shading[k], sizeof(shading[k])));
    }
    for (size_t k = 0; k < 3; ++k)
    {
        CHECK(scene_text_after(&pdf, "/Coords [", 4 + k, "]", pattern[k], sizeof(pattern[k])));
    }
    CHECK(!strcmp(pattern[0], shading[0]) && !strcmp(pattern[1], shading[1]) &&
          !strcmp(pattern[2], shading[3]) && !strcmp(shading[2], shading[3]));
    /* SVG: seven definitions in paint order (the line, its oracle, the outline, its oracle, the
     * grouped line, its arrowhead, their oracle), each stroke's its oracle's. */
    char defs[7][256];
    for (size_t k = 0; k < 7; ++k)
    {
        CHECK(scene_text_after(&svg, "gradientUnits=\"userSpaceOnUse\"", k, ">", defs[k],
                               sizeof(defs[k])));
    }
    CHECK(!strcmp(defs[0], defs[1]) && !strcmp(defs[2], defs[3]) && !strcmp(defs[4], defs[5]) &&
          !strcmp(defs[4], defs[6]) && strcmp(defs[0], defs[2]));
    CHECK(scene_occurrences(&svg, "stroke=\"url(#litryn-gradient-") == 3 &&
          scene_occurrences(&svg, "fill=\"url(#litryn-gradient-") == 4);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    /* A frame's stroke and a frame's and a paginate's column rules take one too: each its form. */
    static const char boxes[] = COMPOSED_HEAD
        "\\let(sky:\\linear-gradient([(r:255,g:0,b:0),(r:0,g:0,b:255)]))\n"
        "\\paginate(t,width:4in,height:4in,margin:0.5in,columns:2,column-rule:(paint:sky,"
        "width:2pt)){Words words words words words words words words words words words words words "
        "words words words words words words words words words words words words words words.}\n"
        "\\page(p,width:4in,height:4in){\\frame(f,x:1in,y:1in,width:2in,height:1in,columns:2,"
        "stroke:(paint:sky,width:4pt),column-rule:sky){Words words words words words words words "
        "words words words words words words words words words words.}}\n";
    composed d = {0};
    CHECK(composed_create(&d, boxes, fonts, litryn_allocator_system()));
    CHECK(litryn_native_scene_pdf(litryn_native_publication_scene(d.publication),
                                  litryn_allocator_system(), svg_limits(), &pdf,
                                  &work) == LITRYN_OK);
    CHECK(scene_occurrences(&pdf, "/Pattern CS /p SCN\n") == 3);
    litryn_vector_destroy(&pdf);
    composed_destroy(&d);
    puts("PASS gradient strokes: lines, outlines and arrowheads paint as fills of their painted "
         "boxes, in PDF and SVG, inside groups too; frames and column rules take them");
    return true;
}

/* Base64 decoding of `n` characters, into `out` (its bytes returned). */
static size_t shade_base64(const char *in, size_t n, unsigned char *out)
{
    static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t used = 0;
    unsigned bits = 0, held = 0;
    for (size_t i = 0; i < n && in[i] != '='; ++i)
    {
        const char *at = strchr(table, in[i]);
        CHECK(at && *at);
        held = held << 6 | (unsigned)(at - table);
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            out[used++] = (unsigned char)(held >> bits);
            held &= (1u << bits) - 1;
        }
    }
    return used;
}

static uint32_t shade_be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* A stored-deflate RGBA PNG's alpha, row by row, into `alpha`; its size in w, h. */
static void shade_png_alpha(const unsigned char *png, size_t n, unsigned char *alpha, uint32_t *w,
                            uint32_t *h)
{
    CHECK(n > 33 && !memcmp(png + 12, "IHDR", 4));
    *w = shade_be32(png + 16);
    *h = shade_be32(png + 20);
    size_t at = 33;
    CHECK(!memcmp(png + at + 4, "IDAT", 4));
    const unsigned char *z = png + at + 10;
    size_t k = 0, row = 0, column = 0;
    const size_t line = (size_t)*w * 4 + 1;
    for (bool last = false; !last;)
    {
        last = z[k] & 1;
        const size_t length = (size_t)(z[k + 1] | z[k + 2] << 8);
        for (size_t b = 0; b < length; ++b)
        {
            if (column && column % 4 == 0)
            {
                alpha[row * *w + column / 4 - 1] = z[k + 5 + b];
            }
            if (++column == line)
            {
                column = 0;
                ++row;
            }
        }
        k += 5 + length;
    }
    CHECK(row == *h);
}

/* Shadows and glows (LANGUAGE_12 §5): an outer scope with the group's opacity, the effects' images,
 * then its own scope; the PDF's soft masks equal the preview's PNG alpha byte for byte, smoothed;
 * a document without one is unchanged. */
static bool composed_shadow(litryn_font_opentype *fonts)
{
    static const char source[] =
        COMPOSED_HEAD "\\story(s,through:[f]){Shadowed.}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n"
                      "  \\group(x:1in,y:1in,rotation:20deg,opacity:80%,blend:multiply,"
                      "shadow:(offset:(x:2mm,y:3mm),blur:2mm),glow:(paint:(r:255,g:200,b:0))){\n"
                      "    \\rectangle(x:0in,y:0in,width:2in,height:1in,fill:(r:30,g:80,b:200))\n"
                      "    \\group(opacity:50%){\\ellipse(x:1.5in,y:0.5in,width:1in,height:1in,"
                      "fill:black)}}\n"
                      "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_vector svg, pdf;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) ==
          LITRYN_OK);
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    /* Two images, in the outer scope (opacity and blend) before the rotated inner one. */
    CHECK(scene_occurrences(&svg, "<svg data-image=") == 2 &&
          scene_occurrences(&svg, "data:image/png;base64,") == 2);
    CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
    const char *text = svg.data;
    const char *outer = strstr(text, "<g data-scope=\"1\" opacity=\"0.800000000\" "
                                     "style=\"mix-blend-mode:multiply\"><svg data-image=");
    const char *first = strstr(text, "<svg data-image=");
    CHECK(outer && first && outer < first);
    const char *second = strstr(first + 1, "<svg data-image=");
    CHECK(second && strstr(second, "</svg><g data-scope=\"1\" transform=\"matrix(") ==
                        strstr(second, "</svg>"));
    /* Each image's soft mask in the PDF, smoothed, equals its PNG's alpha. */
    CHECK(scene_occurrences(&pdf, "/Interpolate true") == 4);
    const char *png_at = text;
    const char *pdf_at = pdf.data;
    const char *pdf_end = (const char *)pdf.data + pdf.length;
    for (int image = 0; image < 2; ++image)
    {
        png_at = strstr(png_at, "data:image/png;base64,") + 22;
        const size_t n = strcspn(png_at, "\"");
        unsigned char *png = malloc(n);
        CHECK(png);
        const size_t bytes = shade_base64(png_at, n, png);
        uint32_t w, h;
        unsigned char *alpha = malloc((size_t)shade_be32(png + 16) * shade_be32(png + 20));
        CHECK(alpha);
        shade_png_alpha(png, bytes, alpha, &w, &h);
        static const char mask[] = "/ColorSpace /DeviceGray /BitsPerComponent 8 /Filter "
                                   "/FlateDecode /DecodeParms << /Predictor 15 /Colors 1 ";
        const char *found = NULL;
        for (const char *p = pdf_at; p + sizeof(mask) < pdf_end; ++p)
        {
            if (!memcmp(p, mask, sizeof(mask) - 1))
            {
                found = p;
                break;
            }
        }
        CHECK(found && !memcmp(strstr(found, ">> /Interpolate "), ">> /Interpolate true", 20));
        /* Its width and height before it; its samples read back (test_pdf_samples.h). */
        const char *head = found;
        while (memcmp(head, "/Width ", 7))
        {
            --head;
        }
        unsigned char *shown = NULL;
        uint32_t width = 0, height = 0;
        CHECK(pdf_samples_rgba(pdf.data, pdf.length, (const unsigned char *)head, &shown, &width,
                               &height) &&
              width == w && height == h);
        for (size_t k = 0; k < (size_t)w * h; ++k)
        {
            CHECK(shown[k * 4] == alpha[k]);
        }
        free(shown);
        bool soft = false;
        for (size_t k = 0; k < (size_t)w * h; ++k)
        {
            soft = soft || (alpha[k] && alpha[k] < 191);
        }
        CHECK(soft);
        pdf_at = found + sizeof(mask);
        free(alpha);
        free(png);
    }
    litryn_vector facts;
    CHECK(litryn_native_scene_facts(scene, c.f.source, c.f.authored, c.graph.result,
                                    litryn_allocator_system(), 64000000, &facts) == LITRYN_OK);
    CHECK(scene_occurrences(&facts, "<effect>") == 2);
    litryn_vector_destroy(&facts);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    /* Without one: no image, no smoothing, no effect in the facts. */
    static const char plain[] =
        COMPOSED_HEAD "\\story(s,through:[f]){Words.}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n"
                      "  \\group(x:1in,opacity:80%){\\rectangle(x:0in,y:0in,width:1in,height:1in,"
                      "fill:black)}\n"
                      "}\n";
    c = (composed){0};
    CHECK(composed_create(&c, plain, fonts, litryn_allocator_system()));
    scene = litryn_native_publication_scene(c.publication);
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    CHECK(!scene_occurrences(&pdf, "/Interpolate true") && !scene_occurrences(&pdf, "/Image"));
    CHECK(litryn_native_scene_facts(scene, c.f.source, c.f.authored, c.graph.result,
                                    litryn_allocator_system(), 64000000, &facts) == LITRYN_OK);
    CHECK(!scene_occurrences(&facts, "<effect>"));
    litryn_vector_destroy(&facts);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    /* A feather: a mask of its own holding its soft image, named by a scope in the parent's
     * coordinates around the group's own; in PDF an alpha soft mask over that smoothed image. */
    static const char feathered[] = COMPOSED_HEAD
        "\\story(s,through:[f]){Words.}\n"
        "\\page(p,width:6in,height:9in){\n"
        "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n"
        "  \\group(x:1in,rotation:10deg,feather:3mm){\\rectangle(x:0in,y:0in,width:1in,"
        "height:1in,fill:black)}\n"
        "}\n";
    c = (composed){0};
    CHECK(composed_create(&c, feathered, fonts, litryn_allocator_system()));
    scene = litryn_native_publication_scene(c.publication);
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) ==
          LITRYN_OK);
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
    const char *mask = strstr(svg.data, "<mask id=");
    CHECK(mask && scene_occurrences(&svg, "<mask id=") == 1 &&
          strstr(mask, "<svg data-image=") < strstr(mask, "</mask>") &&
          strstr(mask, "</mask><g data-scope=\"1\" mask=\"url(#") == strstr(mask, "</mask>"));
    CHECK(scene_occurrences(&pdf, "/S /Alpha") == 1 &&
          scene_occurrences(&pdf, "/Interpolate true") == 2);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    /* A hard shadow (blur 0) is vector: a scope moved by its offset at its opacity, holding the
     * content again in its paint, a blend inside dropped and the clip kept, before a blurred glow's
     * image and the group's own scope; no pixels of its own, nothing selectable as the object. */
    static const char hard[] = COMPOSED_HEAD
        "\\story(s,through:[f]){Words.}\n"
        "\\page(p,width:6in,height:9in){\n"
        "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n"
        "  \\group(x:1in,y:1in,shadow:(paint:(r:200,g:30,b:30),offset:(x:2mm,y:3mm),"
        "blur:0mm,opacity:50%),glow:(blur:2mm),feather:1mm){"
        "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:30,g:80,b:200))"
        "\\group(blend:screen,clip:\\ellipse(width:1in,height:1in)){"
        "\\rectangle(x:0.5in,y:0in,width:1in,height:1in,fill:black)}"
        "\\line(x:0in,y:1.5in,to:(x:1in,y:0in),stroke:(paint:black,width:2pt,end:arrow))"
        "\\ellipse(x:0in,y:2in,width:1in,height:0.5in,stroke:(paint:black,width:2pt,"
        "dash:[2pt,1pt]))}\n"
        "}\n";
    c = (composed){0};
    CHECK(composed_create(&c, hard, fonts, litryn_allocator_system()));
    scene = litryn_native_publication_scene(c.publication);
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) ==
          LITRYN_OK);
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    CHECK(scene_occurrences(&svg, "<svg data-image=") == 2); /* The glow's and the feather's. */
    CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
    text = svg.data;
    const char *moved = strstr(text, "<g data-scope=\"1\" transform=\"matrix(1.000000000 "
                                     "0.000000000 0.000000000 1.000000000 0.078740157 "
                                     "0.118110236)\" opacity=\"0.500000000\">");
    const char *glow_image = strstr(text, "<svg data-image=");
    CHECK(moved && glow_image && moved < glow_image);
    /* Two copies in the shade's paint, then the content itself; one blend, the content's. */
    /* The fills, then the line, its arrowhead and the dashed outline, as strokes and a fill. */
    CHECK(scene_occurrences(&svg, " 200 30 30\"") == 5 &&
          scene_occurrences(&svg, "stroke-dasharray") == 2 &&
          scene_occurrences(&svg, " 30 80 200\"") == 1);
    CHECK(scene_occurrences(&svg, "mix-blend-mode:screen") == 1 &&
          strstr(text, "mix-blend-mode:screen") > glow_image);
    CHECK(scene_occurrences(&svg, "clip-path=") == 2);
    CHECK(scene_occurrences(&pdf, "/Interpolate true") == 4 &&
          scene_occurrences(&pdf, "/ca 0.5") >= 1);
    CHECK(litryn_native_scene_facts(scene, c.f.source, c.f.authored, c.graph.result,
                                    litryn_allocator_system(), 64000000, &facts) == LITRYN_OK);
    CHECK(scene_occurrences(&facts, "<effect>") == 2);
    litryn_vector_destroy(&facts);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    /* A hard shadow takes any ink: CMYK here, which the PDF paints and SVG previews. */
    static const char inked[] =
        COMPOSED_HEAD "\\story(s,through:[f]){Words.}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n"
                      "  \\group(x:1in,y:1in,shadow:(paint:(c:0%,m:0%,y:0%,k:50%),blur:0mm)){"
                      "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:30,g:80,b:200))}\n"
                      "}\n";
    c = (composed){0};
    CHECK(composed_create(&c, inked, fonts, litryn_allocator_system()));
    scene = litryn_native_publication_scene(c.publication);
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) ==
          LITRYN_OK);
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    CHECK(scene_occurrences(&pdf, "0 0 0 0.5 k\n") == 1 &&
          scene_occurrences(&svg, " 128 128 128\"") == 1 &&
          !scene_occurrences(&svg, "<svg data-image="));
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    /* A stroke in the raster: a square stroked outside with mitred corners covers what a fill of
     * its outer square covers, so the two shadows' pixels are the same bytes (two dots fix the
     * grid, beyond the stroke's reach). */
    char *pngs[2] = {NULL, NULL};
    for (int k = 0; k < 2; ++k)
    {
#define STROKE_DOC(content) \
    COMPOSED_HEAD "\\story(s,through:[f]){Words.}\n\\page(p,width:6in,height:9in){\n" \
                  "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n" \
                  "  \\group(x:2in,y:2in,shadow:(blur:2mm)){" content \
                  "\\rectangle(x:-1.5in,y:-1.5in,width:0.0625in,height:0.0625in,fill:black)" \
                  "\\rectangle(x:2.5in,y:2.5in,width:0.0625in,height:0.0625in,fill:black)}\n}\n"
        static const char stroked[] =
            STROKE_DOC("\\rectangle(x:0.25in,y:0.25in,width:0.5in,height:0.5in,fill:black,"
                       "stroke:(paint:black,width:0.25in,align:outside))");
        static const char filled[] =
            STROKE_DOC("\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black)");
#undef STROKE_DOC
        const char *doc = k ? filled : stroked;
        c = (composed){0};
        CHECK(composed_create(&c, doc, fonts, litryn_allocator_system()));
        scene = litryn_native_publication_scene(c.publication);
        CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg,
                                      &work) == LITRYN_OK);
        CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
        const char *png = strstr(svg.data, "data:image/png;base64,");
        CHECK(png);
        pngs[k] = malloc(strcspn(png, "\"") + 1);
        CHECK(pngs[k]);
        memcpy(pngs[k], png, strcspn(png, "\""));
        pngs[k][strcspn(png, "\"")] = 0;
        litryn_vector_destroy(&svg);
        composed_destroy(&c);
    }
    CHECK(!strcmp(pngs[0], pngs[1]));
    free(pngs[0]);
    free(pngs[1]);
    puts("PASS shadows and glows: outer scope, images, then the group; PDF soft masks equal the "
         "preview's PNG alpha, smoothed; a hard shadow as vector; a stroke's pixels; nothing "
         "without one");
    return true;
}

/* A PNG that can be transparent in a shadow's content covers by its alpha: unblurred (a tenth of a
 * millimetre is a box of one pixel) and opaque, each quadrant of the 2 by 2 fixture shows its
 * corner's alpha, 255, 128, 64 and 0, in the effect's PNG, whose PDF soft mask is the same bytes.
 */
/* The sum of the alpha of the first effect PNG in a scene's SVG. */
static litryn_u64 shade_ink(const char *svg)
{
    const char *at = strstr(svg, "data:image/png;base64,");
    if (!at)
    {
        return 0;
    }
    at += 22;
    const size_t n = strcspn(at, "\"");
    unsigned char *png = malloc(n);
    const size_t bytes = shade_base64(at, n, png);
    uint32_t w, h;
    unsigned char *alpha = malloc((size_t)shade_be32(png + 16) * shade_be32(png + 20));
    shade_png_alpha(png, bytes, alpha, &w, &h);
    litryn_u64 sum = 0;
    for (size_t k = 0; k < (size_t)w * h; ++k)
    {
        sum += alpha[k];
    }
    free(alpha);
    free(png);
    return sum;
}

static bool composed_shadow_alpha(litryn_font_opentype *fonts)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    return true;
#else
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:6in,height:8in){\n"
        "  \\group(x:1in,y:1in,shadow:(offset:(x:0in,y:0in),blur:0.1mm,opacity:100%)){"
        "\\image(\"images/alpha.png\",x:0in,y:0in,width:2in)}\n"
        "  \\frame(f,x:1in,y:6in,width:4in,height:1in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[f]){Alpha shadow}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(image_graph(&f, "images/alpha.png", alpha_png, sizeof(alpha_png), &graph));
    litryn_raster_image *image = NULL;
    CHECK(litryn_raster_image_create(
              litryn_allocator_system(), alpha_png, sizeof(alpha_png),
              (litryn_raster_limits){
                  .encoded_bytes = 4096, .pixels = 4, .memory_bytes = 1048576, .dimension = 2},
              NULL, &image, NULL) == LITRYN_OK);
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 110,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024,
        .resources = &image,
        .resource_count = 1};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    litryn_raster_image_destroy(image);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector svg;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) ==
          LITRYN_OK);
    CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
    const char *at = strstr(svg.data, "data:image/png;base64,");
    CHECK(at && strstr(svg.data, "<svg data-image=") < at);
    at += 22;
    const size_t n = strcspn(at, "\"");
    unsigned char *bytes = malloc(n);
    CHECK(bytes);
    const size_t length = shade_base64(at, n, bytes);
    const uint32_t w = shade_be32(bytes + 16), h = shade_be32(bytes + 20);
    unsigned char *alpha = malloc((size_t)w * h);
    CHECK(alpha);
    uint32_t w2, h2;
    shade_png_alpha(bytes, length, alpha, &w2, &h2);
    /* Its pixels are 1/300 inch, the image 600 of them square, the grid's margin around it: find
     * the image's corner as the first opaque pixel, then read each quadrant's middle. */
    size_t first = 0;
    while (first < (size_t)w * h && alpha[first] != 255)
    {
        ++first;
    }
    CHECK(first < (size_t)w * h);
    const size_t x0 = first % w, y0 = first / w;
    CHECK(x0 + 600 <= w && y0 + 600 <= h);
    CHECK(alpha[(y0 + 150) * w + x0 + 150] == 255 && alpha[(y0 + 150) * w + x0 + 450] == 128 &&
          alpha[(y0 + 450) * w + x0 + 150] == 64 && alpha[(y0 + 450) * w + x0 + 450] == 0);
    free(alpha);
    free(bytes);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    /* The same PNG set in a frame's text as an object: a blurred shadow covers it by its alpha; a
     * hard one refuses it at the option, as it refuses one in the group's own content (an alpha is
     * no outline to copy). */
    for (int hard = 0; hard < 2; ++hard)
    {
        char text[640];
        snprintf(text, sizeof(text),
                 "\\style(basic, font-family:\"Tinos\",font-size:12pt, objective:fit-first,"
                 "align:start)\n\\document(style: basic)\n"
                 "\\story(s,through:[f]){Alpha \\group(width:0.5in,height:0.5in,fit:stretch){"
                 "\\image(\"images/alpha.png\")} shadow}\n"
                 "\\page(p,width:6in,height:8in){\\group(x:1in,y:1in,shadow:(blur:%s)){"
                 "\\frame(f,x:0in,y:0in,width:4in,height:1in)}}\n",
                 hard ? "0mm" : "0.5mm");
        CHECK(create(&f, text, 0));
        CHECK(image_graph(&f, "images/alpha.png", alpha_png, sizeof(alpha_png), &graph));
        CHECK(litryn_raster_image_create(
                  litryn_allocator_system(), alpha_png, sizeof(alpha_png),
                  (litryn_raster_limits){
                      .encoded_bytes = 4096, .pixels = 4, .memory_bytes = 1048576, .dimension = 2},
                  NULL, &image, NULL) == LITRYN_OK);
        q.document = document_request(&f);
        q.syntax = f.syntax;
        q.resources = &image;
        q.document.document.publishing = graph.result;
        publication = NULL;
        const litryn_result made =
            litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report);
        litryn_raster_image_destroy(image);
        if (hard)
        {
            CHECK(made == LITRYN_ERROR_INVALID_ARGUMENT && !publication &&
                  report.native.hint == LITRYN_PUBLISHING_HINT_EFFECT_CONTENT &&
                  report.native.has_origin &&
                  !strncmp(text + report.native.origin.start, "shadow:", 7));
        }
        else
        {
            CHECK(made == LITRYN_OK);
            CHECK(litryn_native_scene_svg(litryn_native_publication_scene(publication),
                                          litryn_allocator_system(), svg_limits(), &svg,
                                          &work) == LITRYN_OK);
            CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
            CHECK(shade_ink(svg.data) > 255 * 1000);
            litryn_vector_destroy(&svg);
            litryn_native_publication_destroy(publication);
        }
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    puts("PASS shadow from a PNG's alpha: each quadrant its corner's alpha, exactly; the PNG in "
         "text covered by it, and refused by a hard shadow at the option");
    return true;
#endif
}

/* One composed document's SVG, PDF and facts, for comparing builds byte for byte. */
static void shade_outputs(const composed *c, litryn_vector out[3])
{
    const litryn_native_scene *scene = litryn_native_publication_scene(c->publication);
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &out[0], &work) ==
          LITRYN_OK);
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &out[1], &work) ==
          LITRYN_OK);
    CHECK(litryn_native_scene_facts(scene, c->f.source, c->f.authored, c->graph.result,
                                    litryn_allocator_system(), 64000000, &out[2]) == LITRYN_OK);
}

static bool shade_outputs_equal(litryn_vector a[3], litryn_vector b[3])
{
    bool same = true;
    for (size_t k = 0; k < 3; ++k)
    {
        same = same && a[k].length == b[k].length && !memcmp(a[k].data, b[k].data, a[k].length);
        litryn_vector_destroy(&a[k]);
        litryn_vector_destroy(&b[k]);
    }
    return same;
}

/* Refused while paint builds the scene, located: the publication fails at `at` with `hint`. */
static bool composed_refused(const char *source, litryn_font_opentype *fonts,
                             litryn_publishing_hint hint, const char *at)
{
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                  &graph) == LITRYN_OK &&
          graph.result);
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 114,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !publication);
    if (report.native.hint != hint || !report.native.has_origin)
    {
        fprintf(stderr, "refused with hint %d at %zu+%zu\n", (int)report.native.hint,
                report.native.origin.start, report.native.origin.length);
    }
    CHECK(report.native.hint == hint && report.native.has_origin &&
          !strncmp(source + report.native.origin.start, at, strlen(at)));
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    return true;
}

/* Text in a shaded group (STATUS "Effects E4"): a frame's lines, where the writers paint them
 * inside the group's inner scope, give the shadow and glow their glyphs' outlines and rules; an
 * accent above the frame is inside the pixels (paint bounds the ink); warm equals cold; a hard
 * shade copies the outlines; an object in the text is covered too; a frame's stroke through a map
 * that scales its pen unevenly is drawn; a nested effect in that object and pixels past the limit
 * once text is set are refused at the option. */
static bool composed_shadow_text(litryn_font_opentype *fonts)
{
#define TEXT_SHADED(options) \
    COMPOSED_HEAD "\\style(big, font-size:36pt, leading:20pt)\n" \
                  "\\story(s,through:[f]){\\block(big){\\underline{\u00c5g} words}}\n" \
                  "\\page(p,width:6in,height:9in){\n" \
                  "  \\group(x:1in,y:1in,rotation:10deg,opacity:80%," options "){\n" \
                  "    \\frame(f,x:0in,y:0in,width:4in,height:1in)}\n" \
                  "}\n"
    static const char source[] =
        TEXT_SHADED("shadow:(offset:(x:2mm,y:3mm),blur:2mm),glow:(paint:(r:255,g:200,b:0))");
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    litryn_vector out[3];
    shade_outputs(&c, out);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    const char *svg = out[0].data;
    CHECK(scene_occurrences(&out[0], "data:image/png;base64,") == 2 &&
          scene_occurrences(&out[1], "/Interpolate true") == 4);
    /* The glow's pixels pinned: HarfBuzz's outlines read alike on every host (native and Wasm). */
    {
        const char *tuple = strstr(strstr(svg, "<svg data-image=\"") + 1, "<svg data-image=\"");
        CHECK(tuple);
        tuple += strlen("<svg data-image=\"");
        const char *digest = strchr(strchr(tuple, ' ') + 1, ' ') + 1;
        static const char pinned[] =
            "bd0cbcc6f9fa1a849210dc6fcd428bb6af4d8accac03c5811f7bd6dd62395d4b";
        if (strncmp(digest, pinned, 64))
        {
            fprintf(stderr, "text glow digest %.64s\n", digest);
            CHECK(!strncmp(digest, pinned, 64));
        }
    }
    /* The glyphs inside the inner scope, after both images. */
    const char *second = strstr(strstr(svg, "<svg data-image=") + 1, "<svg data-image=");
    const char *inner = second ? strstr(second, "<g data-scope=\"1\" transform=\"matrix(") : NULL;
    const char *glyph = strstr(svg, "<use href=");
    CHECK(inner && glyph && inner < glyph && strstr(glyph, "</g>"));
    /* Each image's pixels: ink inside, none on the grid's edge (the blur's room holds it all),
     * the shadow's alpha the PDF's soft mask's. */
    const char *at = svg;
    for (int image = 0; image < 2; ++image)
    {
        at = strstr(at, "data:image/png;base64,") + 22;
        const size_t n = strcspn(at, "\"");
        unsigned char *png = malloc(n);
        CHECK(png);
        const size_t bytes = shade_base64(at, n, png);
        uint32_t w, h;
        unsigned char *alpha = malloc((size_t)shade_be32(png + 16) * shade_be32(png + 20));
        CHECK(alpha);
        shade_png_alpha(png, bytes, alpha, &w, &h);
        size_t inked = 0, edge = 0;
        for (uint32_t y = 0; y < h; ++y)
        {
            for (uint32_t x = 0; x < w; ++x)
            {
                inked += alpha[(size_t)y * w + x] != 0;
                edge += (x == 0 || y == 0 || x + 1 == w || y + 1 == h) && alpha[(size_t)y * w + x];
            }
        }
        CHECK(inked > 1000 && !edge);
        free(alpha);
        free(png);
    }
    /* Hard: each glyph's outline and the rule again, filled in the shade's paint before the
     * inner scope, with no pixels; the text itself is written once. */
    {
        static const char hard[] =
            TEXT_SHADED("shadow:(paint:(c:0%,m:0%,y:0%,k:100%),offset:(x:2mm,y:3mm),blur:0mm),"
                        "glow:(paint:(r:255,g:200,b:0),blur:0mm)");
        composed h = {0};
        CHECK(composed_create(&h, hard, fonts, litryn_allocator_system()));
        litryn_vector copied[3];
        shade_outputs(&h, copied);
        CHECK(litryn_vector_append(&copied[0], "", 1) == LITRYN_OK);
        const char *vector = copied[0].data;
        /* Seven inked glyphs (the space has no outline) and the underline, twice. */
        CHECK(!scene_occurrences(&copied[0], "data:image/png;base64,") &&
              scene_occurrences(&copied[0], "<path data-graphic=") == 16 &&
              scene_occurrences(&copied[0], " 255 200 0\" d=\"M ") == 8 &&
              scene_occurrences(&copied[0], " 0 0 0\" d=\"M ") == 8 &&
              scene_occurrences(&copied[1], "0 0 0 1 k") ==
                  8 + scene_occurrences(&out[1], "0 0 0 1 k") &&
              scene_occurrences(&copied[1], "Tj") == scene_occurrences(&out[1], "Tj"));
        /* The shadow's copy moved by its offset beneath the glow's, both before the glyphs. */
        const char *glow = strstr(vector, " 255 200 0\" d=\"M ");
        const char *moved = strstr(vector, "<g data-scope=\"1\" transform=\"matrix(1.000000000 "
                                           "0.000000000 0.000000000 1.000000000 0.078740157 "
                                           "0.118110236)\" opacity=\"0.750000000\">");
        const char *letters = strstr(vector, "<use href=");
        CHECK(glow && moved && letters && moved < glow && glow < letters &&
              !strstr(letters, "<path data-graphic="));
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&copied[k]);
        }
        composed_destroy(&h);
    }
    /* Kept: a warm build takes both and writes the same bytes. */
    litryn_effect_cache *cache = NULL;
    CHECK(litryn_effect_cache_create(litryn_allocator_system(), SIZE_MAX, &cache) == LITRYN_OK);
    composed warm = {.effects = {.cache = cache}};
    CHECK(composed_create(&warm, source, fonts, litryn_allocator_system()));
    composed_destroy(&warm);
    warm = (composed){.effects = {.cache = cache, .verify = true}};
    CHECK(composed_create(&warm, source, fonts, litryn_allocator_system()));
    size_t hits, misses, entries;
    litryn_effect_cache_counts(cache, &hits, &misses, &entries);
    CHECK(hits == 2 && misses == 2 && entries == 2);
    litryn_vector again[3];
    shade_outputs(&warm, again);
    CHECK(litryn_vector_append(&again[0], "", 1) == LITRYN_OK);
    CHECK(shade_outputs_equal(out, again));
    composed_destroy(&warm);
    litryn_effect_cache_destroy(cache);
    composed_destroy(&c);
    /* A feather over text alone, and a frame with no text: a mask, and an empty scope. */
    static const char feathered[] = TEXT_SHADED("feather:2mm");
    CHECK(composed_create(&c, feathered, fonts, litryn_allocator_system()));
    composed_destroy(&c);
    static const char empty[] = COMPOSED_HEAD "\\story(s,through:[f]){}\n"
                                              "\\page(p,width:6in,height:9in){\\group(glow:black){"
                                              "\\frame(f,x:0in,y:0in,width:4in,height:1in)}}\n";
    CHECK(composed_create(&c, empty, fonts, litryn_allocator_system()));
    shade_outputs(&c, out);
    CHECK(!scene_occurrences(&out[0], "data:image/png;base64,"));
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    composed_destroy(&c);
    /* An object in the text, painted inside the group before its effects: they cover it as they
     * cover the letters (more ink than with the same object painting nothing), its records after
     * the effect's image and before the letters of its line; a hard shadow copies it in its paint.
     */
#define OBJECTED(dot, options) \
    COMPOSED_HEAD "\\artwork(dot){" dot "}\n" \
                  "\\story(s,through:[f]){Words \\group(width:0.2in,height:0.2in){\\dot} " \
                  "after.}\n" \
                  "\\page(p,width:6in,height:9in){\\group(" options "){" \
                  "\\frame(f,x:0in,y:0in,width:4in,height:1in)}}\n"
#define RED_DOT "\\rectangle(x:0in,y:0in,width:0.2in,height:0.2in,fill:(r:200,g:40,b:40))"
#define NO_DOT "\\rectangle(x:0in,y:0in,width:0.2in,height:0.2in)"
    {
        litryn_vector with[3], without[3];
        CHECK(composed_create(&c, OBJECTED(RED_DOT, "glow:(paint:black,blur:1mm)"), fonts,
                              litryn_allocator_system()));
        shade_outputs(&c, with);
        composed_destroy(&c);
        CHECK(composed_create(&c, OBJECTED(NO_DOT, "glow:(paint:black,blur:1mm)"), fonts,
                              litryn_allocator_system()));
        shade_outputs(&c, without);
        composed_destroy(&c);
        CHECK(litryn_vector_append(&with[0], "", 1) == LITRYN_OK &&
              litryn_vector_append(&without[0], "", 1) == LITRYN_OK);
        const char *page = with[0].data;
        const char *image = strstr(page, "<svg data-image=");
        const char *dot = strstr(page, " 200 40 40\" d=\"M ");
        CHECK(image && dot && image < dot && dot < strstr(page, "<use href="));
        CHECK(shade_ink(page) > shade_ink(without[0].data) + 255 * 200);
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&with[k]);
            litryn_vector_destroy(&without[k]);
        }
        CHECK(composed_create(&c, OBJECTED(RED_DOT, "shadow:(paint:(r:0,g:0,b:255),blur:0mm)"),
                              fonts, litryn_allocator_system()));
        shade_outputs(&c, with);
        composed_destroy(&c);
        CHECK(composed_create(&c, OBJECTED(NO_DOT, "shadow:(paint:(r:0,g:0,b:255),blur:0mm)"),
                              fonts, litryn_allocator_system()));
        shade_outputs(&c, without);
        composed_destroy(&c);
        CHECK(scene_occurrences(&with[0], " 0 0 255\" d=\"M ") ==
                  scene_occurrences(&without[0], " 0 0 255\" d=\"M ") + 1 &&
              scene_occurrences(&with[0], " 200 40 40\" d=\"M ") == 1);
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&with[k]);
            litryn_vector_destroy(&without[k]);
        }
    }
    /* Refused at the option, where only paint sees why: an effect of the object's own. */
    CHECK(composed_refused(OBJECTED("\\group(shadow:black){" RED_DOT "}", "glow:black"), fonts,
                           LITRYN_PUBLISHING_HINT_EFFECT_CONTENT, "glow:"));
#undef NO_DOT
#undef RED_DOT
#undef OBJECTED
    /* A frame's stroke through a map that scales its pen unevenly: the raster maps the pen, and
     * the shadow holds more ink than the same frame unstroked. */
    {
        composed k = {0};
        litryn_vector stroked[3], bare[3];
#define SQUASHED(stroke) \
    COMPOSED_HEAD "\\story(s,through:[f]){Words}\n" \
                  "\\page(p,width:6in,height:9in){\\group(scale:(x:200%,y:50%),shadow:black){" \
                  "\\frame(f,x:0in,y:0in,width:2in,height:1in" stroke ")}}\n"
        CHECK(composed_create(&k, SQUASHED(",stroke:(paint:black,width:4pt)"), fonts,
                              litryn_allocator_system()));
        shade_outputs(&k, stroked);
        composed_destroy(&k);
        CHECK(composed_create(&k, SQUASHED(""), fonts, litryn_allocator_system()));
        shade_outputs(&k, bare);
        composed_destroy(&k);
#undef SQUASHED
        CHECK(scene_occurrences(&stroked[0], "data:image/png;base64,") == 1 &&
              scene_occurrences(&bare[0], "data:image/png;base64,") == 1);
        CHECK(stroked[0].length != bare[0].length ||
              memcmp(stroked[0].data, bare[0].data, bare[0].length));
        for (size_t k2 = 0; k2 < 3; ++k2)
        {
            litryn_vector_destroy(&stroked[k2]);
            litryn_vector_destroy(&bare[k2]);
        }
    }
    CHECK(composed_refused(
        COMPOSED_HEAD "\\story(s,through:[f,g]){Farther apart than pixels go}\n"
                      "\\page(p,width:30in,height:30in){\\group(glow:(paint:black,blur:0.1mm)){"
                      "\\frame(f,x:0in,y:0in,width:0.8in,height:0.25in)"
                      "\\frame(g,x:25in,y:25in,width:3in,height:1in)}}\n",
        fonts, LITRYN_PUBLISHING_HINT_EFFECT_SIZE, "glow:"));
    puts("PASS text in a shaded group: glyphs and rules where the writers paint them, the ink "
         "bounded, a hard copy of the outlines, warm equals cold, an object in the text covered "
         "and copied, a stroke through a skewing map drawn, its own effects and pixels refused at "
         "the "
         "option");
    return true;
#undef TEXT_SHADED
}

/* The n-th effect image's data-image tuple fields (left, top, right, bottom in page units, Q31.32)
 * and its PNG's alpha, from a scene's SVG. */
static unsigned char *shade_nth(const char *svg, int n, int64_t box[4], char digest[65],
                                uint32_t *w, uint32_t *h)
{
    const char *at = svg;
    for (int k = 0; k <= n; ++k)
    {
        at = strstr(at, "<svg data-image=\"");
        if (!at)
        {
            return NULL;
        }
        at += 17;
    }
    long long v[4];
    if (sscanf(at, "%*u %*u %64s %lld %lld %lld %lld", digest, &v[0], &v[1], &v[2], &v[3]) != 5)
    {
        return NULL;
    }
    for (int k = 0; k < 4; ++k)
    {
        box[k] = v[k];
    }
    const char *png64 = strstr(at, "data:image/png;base64,") + 22;
    const size_t n64 = strcspn(png64, "\"");
    unsigned char *png = malloc(n64);
    const size_t bytes = shade_base64(png64, n64, png);
    unsigned char *alpha = malloc((size_t)shade_be32(png + 16) * shade_be32(png + 20));
    shade_png_alpha(png, bytes, alpha, w, h);
    free(png);
    return alpha;
}

/* The centre of the n-th effect image's ink on the page, in inches. */
static bool shade_centre(const char *svg, int n, double *cx, double *cy)
{
    int64_t box[4];
    char digest[65];
    uint32_t w, h;
    unsigned char *alpha = shade_nth(svg, n, box, digest, &w, &h);
    if (!alpha)
    {
        return false;
    }
    double sx = 0, sy = 0, sum = 0;
    for (uint32_t y = 0; y < h; ++y)
    {
        for (uint32_t x = 0; x < w; ++x)
        {
            const double a = alpha[(size_t)y * w + x];
            sx += a * (x + 0.5);
            sy += a * (y + 0.5);
            sum += a;
        }
    }
    free(alpha);
    const double unit = 4294967296.0;
    *cx = ((double)box[0] + (double)(box[2] - box[0]) * (sx / sum) / w) / unit;
    *cy = ((double)box[1] + (double)(box[3] - box[1]) * (sy / sum) / h) / unit;
    return sum > 0;
}

/* Effects drawn per occurrence in page space (STATUS "Effects E4"): under a turned parent the
 * shadow's ink centres where the turned shape's centre stands on the page, its image through a
 * scope back to the parent's coordinates; an artwork's use at a translation gives the very pixels a
 * page's own group gives there, a turned use others; a hard shadow's offset stays in page space; a
 * mask's body, an object set in text, a use too large and a stroke's pen made uneven by its use are
 * refused at the option. */
static bool composed_shadow_device(litryn_font_opentype *fonts)
{
    static const char source[] = COMPOSED_HEAD
        "\\artwork(a){\\group(shadow:(offset:(x:0in,y:0in),blur:0.5mm,opacity:100%)){"
        "\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:black)}}\n"
        "\\page(p,width:8in,height:8in){\n"
        "  \\group(x:1in,y:1in,rotation:30deg){\\group(shadow:(offset:(x:0in,y:0in),blur:0.5mm,"
        "opacity:100%)){\\rectangle(x:0.5in,y:0in,width:1in,height:0.5in,fill:black)}}\n"
        "  \\group(x:4in,y:1in,shadow:(offset:(x:0in,y:0in),blur:0.5mm,opacity:100%)){"
        "\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:black)}\n"
        "  \\a(x:4in,y:3in)\n"
        "  \\group(x:4in,y:5in,rotation:-20deg,scale:150%){\\a(x:0in,y:0in)}\n"
        "  \\group(x:1in,y:5in,scale:200%){\\group(shadow:(paint:black,offset:(x:2mm,y:0mm),"
        "blur:0mm)){\\rectangle(x:0in,y:0in,width:0.5in,height:0.5in,fill:black)}}\n"
        "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    litryn_vector out[3];
    shade_outputs(&c, out);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    const char *svg = out[0].data;
    /* Four rasters, each with its soft mask; the artwork's use at a translation has the very
     * pixels of the page's own group, so PDF writes that image once. */
    CHECK(scene_occurrences(&out[0], "data:image/png;base64,") == 4 &&
          scene_occurrences(&out[1], "/Interpolate true") == 6);
    int64_t box[4];
    char digest[4][65];
    uint32_t w, h;
    /* The turned one: the centre of its ink is the rectangle's, (1, 1) + R(30)(1, 0.25) inches. */
    unsigned char *alpha = shade_nth(svg, 0, box, digest[0], &w, &h);
    CHECK(alpha);
    double sx = 0, sy = 0, sum = 0;
    for (uint32_t y = 0; y < h; ++y)
    {
        for (uint32_t x = 0; x < w; ++x)
        {
            const double a = alpha[(size_t)y * w + x];
            sx += a * (x + 0.5);
            sy += a * (y + 0.5);
            sum += a;
        }
    }
    free(alpha);
    const double unit = 4294967296.0;
    const double cx = ((double)box[0] + (double)(box[2] - box[0]) * (sx / sum) / w) / unit;
    const double cy = ((double)box[1] + (double)(box[3] - box[1]) * (sy / sum) / h) / unit;
    const double c30 = cos(30 * 3.14159265358979323846 / 180),
                 s30 = sin(30 * 3.14159265358979323846 / 180);
    /* rotation: 30deg maps (x, y) to (cos x + sin y, -sin x + cos y), y down. */
    const double want_x = 1 + c30 * 1 + s30 * 0.25, want_y = 1 - s30 * 1 + c30 * 0.25;
    if (fabs(cx - want_x) > 0.003 || fabs(cy - want_y) > 0.003)
    {
        fprintf(stderr, "turned shadow centre %f %f, want %f %f\n", cx, cy, want_x, want_y);
        CHECK(false);
    }
    /* Its image in page space inside a scope back to the turned parent's coordinates. */
    const char *first = strstr(svg, "<svg data-image=");
    const char *scope = first;
    while (scope > svg && strncmp(scope, "<g data-scope=\"1\" transform=\"matrix(", 36))
    {
        --scope;
    }
    CHECK(scope > svg && !strncmp(scope, "<g data-scope=\"1\" transform=\"matrix(0.866", 40) &&
          strstr(scope, ">") + 1 == first);
    /* The page's own group, then the use at a translation: the very same pixels. */
    for (int k = 1; k < 4; ++k)
    {
        free(shade_nth(svg, k, box, digest[k], &w, &h));
    }
    CHECK(!strcmp(digest[1], digest[2]) && strcmp(digest[2], digest[3]) &&
          strcmp(digest[0], digest[1]));
    /* The hard shadow under a 200% scale moves 1 mm in its parent's coordinates: 2 mm on the page.
     */
    CHECK(strstr(svg, "<g data-scope=\"1\" transform=\"matrix(1.000000000 0.000000000 "
                      "0.000000000 1.000000000 0.039370079 0.000000000)\""));
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    composed_destroy(&c);
    /* A mask's body paints in the coordinates of the scope it masks: its shadow, under a parent
     * turned 30 degrees, centres where the turned shape's centre stands, its image inside the
     * mask's definition. */
    {
        static const char masked[] = COMPOSED_HEAD
            "\\artwork(m){\\group(shadow:(paint:black,offset:(x:0in,y:0in),"
            "blur:0.5mm,opacity:100%)){\\rectangle(x:0in,y:0in,width:1in,"
            "height:0.5in,fill:white)}}\n"
            "\\page(p,width:8in,height:8in){\\group(x:1in,y:1in,rotation:30deg,mask:m){"
            "\\rectangle(x:0in,y:0in,width:2in,height:1in,fill:black)}}\n";
        CHECK(composed_create(&c, masked, fonts, litryn_allocator_system()));
        shade_outputs(&c, out);
        composed_destroy(&c);
        CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
        double mx, my;
        CHECK(shade_centre(out[0].data, 0, &mx, &my));
        const double want_mx = 1 + c30 * 0.5 + s30 * 0.25, want_my = 1 - s30 * 0.5 + c30 * 0.25;
        if (fabs(mx - want_mx) > 0.003 || fabs(my - want_my) > 0.003)
        {
            fprintf(stderr, "masked shadow centre %f %f, want %f %f\n", mx, my, want_mx, want_my);
            CHECK(false);
        }
        const char *mask = strstr(out[0].data, "<mask id=");
        const char *image = strstr(out[0].data, "<svg data-image=");
        CHECK(mask && image && mask < image && strstr(mask, "</mask>") > image &&
              scene_occurrences(&out[1], "/S /Alpha") == 1);
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&out[k]);
        }
    }
    /* An artwork set in text: its shadow is drawn where the object stands on the page, through
     * the scopes its line paints in, which the stream has closed when the object paints. Under a
     * parent turned 30 degrees its ink centres where the unturned one's turns to. */
    {
#define SET_IN_TEXT(parent) \
    COMPOSED_HEAD "\\artwork(dot){\\group(shadow:(paint:black,offset:(x:0in,y:0in),blur:0.5mm," \
                  "opacity:100%)){\\rectangle(x:0in,y:0in,width:0.5in,height:0.5in," \
                  "fill:black)}}\n" \
                  "\\story(s,through:[f]){Words \\group(width:0.5in,height:0.5in){\\dot} " \
                  "after.}\n" \
                  "\\page(p,width:8in,height:8in){\\group(x:1in,y:1in" parent "){" \
                  "\\frame(f,x:0in,y:0in,width:4in,height:2in)}}\n"
        double ux, uy, tx, ty;
        CHECK(composed_create(&c, SET_IN_TEXT(""), fonts, litryn_allocator_system()));
        shade_outputs(&c, out);
        composed_destroy(&c);
        CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
        CHECK(shade_centre(out[0].data, 0, &ux, &uy));
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&out[k]);
        }
        CHECK(
            composed_create(&c, SET_IN_TEXT(",rotation:30deg"), fonts, litryn_allocator_system()));
        shade_outputs(&c, out);
        composed_destroy(&c);
        CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
        CHECK(shade_centre(out[0].data, 0, &tx, &ty));
        const double want_tx = 1 + c30 * (ux - 1) + s30 * (uy - 1),
                     want_ty = 1 - s30 * (ux - 1) + c30 * (uy - 1);
        if (fabs(tx - want_tx) > 0.003 || fabs(ty - want_ty) > 0.003)
        {
            fprintf(stderr, "set in text shadow centre %f %f, want %f %f\n", tx, ty, want_tx,
                    want_ty);
            CHECK(false);
        }
        CHECK(ux > 1.2 && uy > 1);
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&out[k]);
        }
#undef SET_IN_TEXT
    }
    /* Refused where paint sees it, at the option. */
    CHECK(composed_refused(COMPOSED_HEAD
                           "\\artwork(a){\\group(glow:(paint:black,blur:0.1mm)){\\rectangle(x:0in,"
                           "y:0in,width:1in,height:1in,fill:black)}}\n"
                           "\\page(p,width:6in,height:9in){\\a(x:0in,y:0in)"
                           "\\group(scale:2000%){\\a(x:0in,y:0in)}}\n",
                           fonts, LITRYN_PUBLISHING_HINT_EFFECT_SIZE, "glow:"));
    /* A use under a parent that scales it unevenly: its stroke's pen is the raster's to map, and
     * the shadow stands around the stretched square, centred on it. */
    {
        composed st = {0};
        litryn_vector so[3];
        CHECK(composed_create(&st,
                              COMPOSED_HEAD
                              "\\artwork(a){\\group(shadow:(paint:black,offset:(x:0in,y:0in))){"
                              "\\rectangle(x:0in,y:0in,width:1in,height:1in,stroke:(paint:black,"
                              "width:6pt))}}\n"
                              "\\page(p,width:6in,height:9in){\\group(x:1in,y:1in,scale:(x:200%,"
                              "y:100%)){\\a(x:0in,y:0in)}}\n",
                              fonts, litryn_allocator_system()));
        shade_outputs(&st, so);
        composed_destroy(&st);
        CHECK(litryn_vector_append(&so[0], "", 1) == LITRYN_OK);
        CHECK(scene_occurrences(&so[0], "data:image/png;base64,") == 1);
        double stretched_x = 0, stretched_y = 0;
        CHECK(shade_centre(so[0].data, 0, &stretched_x, &stretched_y));
        if (fabs(stretched_x - 2) > 0.003 || fabs(stretched_y - 1.5) > 0.003)
        {
            fprintf(stderr, "stretched stroke's shadow centre %f %f, want 2 1.5\n", stretched_x,
                    stretched_y);
            CHECK(false);
        }
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&so[k]);
        }
    }
    puts("PASS effects in page space: a turned parent's shadow centred on its shape, a use at a "
         "translation the page's own pixels, a hard offset in page space, a mask's body and an "
         "artwork set in text each where it stands, a stroke stretched unevenly centred on its "
         "shape, refusals at the option");
    return true;
}

/* Blurred shades in CMYK, Lab and spot inks (STATUS "Effects E4"): each image becomes an alpha
 * mask over a rectangle of the ink, so the PDF fills the ink (CMYK `k`, the spot's Separation)
 * through a soft mask of the effect's pixels and SVG shows the ink's preview through the same
 * alpha; those pixels are exactly the RGB effect of the preview colour's. In page space the mask
 * and its rectangle stand inside the scope back to the parent's coordinates. */
static bool composed_shadow_ink(litryn_font_opentype *fonts)
{
#define INKED(shadow, glow, parent) \
    COMPOSED_HEAD "\\page(p,width:6in,height:4in){\\group(" parent "){\\group(x:1in,y:1in," \
                  "shadow:(paint:" shadow ",blur:1mm,opacity:60%),glow:(paint:" glow \
                  ",blur:2mm)){\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:white)}}}\n"
    static const char source[] = INKED("(c:10%,m:20%,y:30%,k:40%)",
                                       "(spot:\"Gold\",fallback:(c:0%,m:20%,y:90%,k:0%))", "x:0in");
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    litryn_vector out[3];
    shade_outputs(&c, out);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    const char *svg = out[0].data;
    CHECK(scene_occurrences(&out[0], "<mask id=") == 2 &&
          scene_occurrences(&out[0], "data:image/png;base64,") == 2);
    /* Each: a mask holding the image, then a scope through it holding one rectangle of the ink's
     * preview. */
    unsigned preview[2][3];
    char digest[2][65];
    const char *at = svg;
    for (int k = 0; k < 2; ++k)
    {
        at = strstr(at, "<mask id=");
        CHECK(at);
        const char *image = strstr(at, "<svg data-image=\"");
        const char *closed = strstr(at, "</mask><g data-scope=\"1\" mask=\"url(#");
        CHECK(image && closed && image < closed);
        CHECK(sscanf(image + 17, "%*u %*u %64s", digest[k]) == 1);
        const char *rect = strstr(closed, "<path data-graphic=\"");
        CHECK(rect && rect < strstr(closed, "</g>"));
        const char *end = strchr(rect + 20, '"');
        const char *last = end;
        for (int n = 0; n < 3; ++n)
        {
            do
            {
                --last;
            } while (*last != ' ');
        }
        CHECK(sscanf(last, " %u %u %u", &preview[k][0], &preview[k][1], &preview[k][2]) == 3);
        at = closed + 1;
    }
    /* The PDF fills the inks through the masks. */
    CHECK(scene_occurrences(&out[1], "0.1 0.2 0.3 0.4 k\n") == 1 &&
          scene_occurrences(&out[1], "/sp0 cs 1 scn\n") == 1 &&
          scene_occurrences(&out[1], "/S /Alpha") >= 2 &&
          scene_occurrences(&out[1], "/Separation /Gold") == 1);
    /* Each ink's rectangle in a transparency group of no colour space of its own, so the ink is
     * not converted to RGB (a DeviceRGB group would make process black rich, a spot process). */
    CHECK(scene_occurrences(&out[1], "/Group << /S /Transparency /I true >>") == 2);
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    composed_destroy(&c);
    /* The same pixels as the preview colours' own effects. */
    char rgb[2][40];
    for (int k = 0; k < 2; ++k)
    {
        snprintf(rgb[k], sizeof(rgb[k]), "(r:%u,g:%u,b:%u)", preview[k][0], preview[k][1],
                 preview[k][2]);
    }
    char plain[1024];
    snprintf(plain, sizeof(plain),
             COMPOSED_HEAD "\\page(p,width:6in,height:4in){\\group(x:0in){\\group(x:1in,y:1in,"
                           "shadow:(paint:%s,blur:1mm,opacity:60%%),glow:(paint:%s,blur:2mm)){"
                           "\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:white)}}}\n",
             rgb[0], rgb[1]);
    CHECK(composed_create(&c, plain, fonts, litryn_allocator_system()));
    shade_outputs(&c, out);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    CHECK(strstr(out[0].data, digest[0]) && strstr(out[0].data, digest[1]) &&
          !scene_occurrences(&out[0], "<mask id="));
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    composed_destroy(&c);
    /* In page space, under a turned parent: the mask and its rectangle inside the scope back. */
    static const char turned[] =
        INKED("(l:40,a:20,b:-30)", "(c:100%,m:0%,y:0%,k:0%)", "rotation:15deg");
    CHECK(composed_create(&c, turned, fonts, litryn_allocator_system()));
    shade_outputs(&c, out);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    CHECK(scene_occurrences(&out[0], "<mask id=") == 2 &&
          scene_occurrences(&out[0], "transform=\"matrix(0.965925826 0.258819045 -0.258819045 "
                                     "0.965925826 ") == 2);
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    composed_destroy(&c);
    /* Gradients: a CMYK linear one and an RGB radial one, each filling the effect's pixels' box
     * through the mask of its pixels (an axial and a radial shading in the PDF, an SVG gradient
     * spanning the rectangle), the pixels those of the first stop's colour. */
    static const char graded[] =
        INKED("\\linear-gradient([(c:100%,m:0%,y:0%,k:0%),(c:0%,m:100%,y:0%,k:0%)],angle:90deg)",
              "\\radial-gradient([(r:255,g:0,b:0),(r:0,g:0,b:255)])", "x:0in");
    CHECK(composed_create(&c, graded, fonts, litryn_allocator_system()));
    shade_outputs(&c, out);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    char graded_digest[2][65];
    {
        const char *g = out[0].data;
        for (int k = 0; k < 2; ++k)
        {
            g = strstr(g, "<mask id=");
            CHECK(g);
            const char *image = strstr(g, "<svg data-image=\"");
            CHECK(image && sscanf(image + 17, "%*u %*u %64s", graded_digest[k]) == 1);
            g = image;
        }
    }
    CHECK(scene_occurrences(&out[0], "<mask id=") == 2 &&
          scene_occurrences(&out[0], "<linearGradient") == 1 &&
          scene_occurrences(&out[0], "<radialGradient") == 1);
    CHECK(scene_occurrences(&out[1], "/ShadingType 2") == 1 &&
          scene_occurrences(&out[1], "/ShadingType 3") == 1 &&
          scene_occurrences(&out[1], "/S /Alpha") >= 2 &&
          scene_occurrences(&out[1], "/Group << /S /Transparency /I true >>") == 2);
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    composed_destroy(&c);
    static const char first_stops[] = INKED("(c:100%,m:0%,y:0%,k:0%)", "(r:255,g:0,b:0)", "x:0in");
    CHECK(composed_create(&c, first_stops, fonts, litryn_allocator_system()));
    shade_outputs(&c, out);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    CHECK(strstr(out[0].data, graded_digest[0]) && strstr(out[0].data, graded_digest[1]));
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    composed_destroy(&c);
    puts("PASS blurred inks: the PDF fills CMYK, Lab and spot inks and gradients through an alpha "
         "mask of the effect, SVG their previews through it, the preview colours' own pixels");
    return true;
#undef INKED
}

/* Text lines as lines (LANGUAGE_12 §5): a dashed strike is one rule per dash, each 4pt long and
 * 2pt apart from the run's left edge, the last cut at its end, all 1pt thick in rust; an overline
 * drawn 10pt above the baseline; the same in the PDF, one rectangle each. */
static bool composed_text_lines(litryn_font_opentype *fonts)
{
    static const char source[] =
        COMPOSED_HEAD "\\story(s,through:[f]){Some "
                      "\\format(strike:(paint:(r:180,g:70,b:40),width:1pt,dash:[4pt,2pt])){struck "
                      "words} and \\format(overline:(paint:(r:0,g:0,b:255),offset:-10pt)){over}.}\n"
                      "\\page(p,width:6in,height:3in){\\frame(f,x:0.5in,y:0.5in,width:5in,"
                      "height:1in)}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    litryn_vector out[3];
    shade_outputs(&c, out);
    composed_destroy(&c);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    const int64_t pt = (INT64_C(1) << 32) / 72;
    size_t dashes = 0, overlines = 0;
    int64_t last_end = 0, first_start = 0, run_end = 0;
    for (const char *at = strstr(out[0].data, "data-rule=\""); at;
         at = strstr(at + 1, "data-rule=\""))
    {
        unsigned long long line, face;
        long long start, top, end, bottom;
        CHECK(sscanf(at + 11, "1 %llu %llu %lld %lld %lld %lld", &line, &face, &start, &top, &end,
                     &bottom) == 6);
        (void)line;
        (void)face;
        const char *fill = strstr(at, "fill=\"");
        CHECK(fill);
        if (!strncmp(fill + 6, "#b44628", 7))
        {
            CHECK(bottom - top == 4294967296LL / 72 || bottom - top == 4294967296LL / 72 + 1);
            if (dashes)
            {
                /* A gap of 2pt after the dash before it, which was 4pt long. */
                CHECK(llabs((long long)(start - last_end) - 2 * pt) <= 2);
            }
            else
            {
                first_start = start;
            }
            CHECK(end - start <= 4 * pt + 2);
            last_end = end;
            run_end = end > run_end ? end : run_end;
            ++dashes;
        }
        else if (!strncmp(fill + 6, "#0000ff", 7))
        {
            ++overlines;
        }
    }
    CHECK(dashes > 3 && run_end > first_start + 3 * (6 * pt));
    CHECK(overlines == 1);
    CHECK(scene_occurrences(&out[1], "re f\n") >= dashes + overlines);
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    puts("PASS text lines as lines: a dashed strike one rule per dash, an overline, each in its "
         "paint");
    return true;
}

/* A frame's own box inside an artwork paints among the artwork's leaves, before its text: each
 * use's is listed on its page's section with the paint position of the text row that shows it
 * (`data-frame-paints`), so Layers' Hide takes one use's box with that use's text and leaves the
 * other use's, and the artwork's own graphic, alone. A `\body` frame of a use without a body has
 * no text row, so its box is listed with none. */
static bool composed_artwork_frame_paints(litryn_font_opentype *fonts)
{
    static const char source[] =
        COMPOSED_HEAD "\\artwork(card){\\rectangle(x:0in,y:0in,width:0.2in,height:0.2in,"
                      "fill:(r:200,g:0,b:0))\\frame(t,x:0in,y:0.5in,width:1.5in,height:1in,"
                      "fill:(r:0,g:0,b:90)){Card words}\\frame(b,x:0in,y:1.6in,width:1.5in,"
                      "height:0.5in,fill:(r:0,g:90,b:0)){\\body}}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\card(x:0.5in,y:0.5in)\n"
                      "  \\card(x:3in,y:4in){Held}\n"
                      "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    litryn_publishing_view model;
    CHECK(litryn_publishing_get(c.graph.result, &model) == LITRYN_OK);
    /* The text rows: the first use's `t`, the second's `t` and `b` (the first has no body). */
    unsigned items[3];
    size_t item_count = 0;
    for (size_t k = 0; k < model.layer_count; ++k)
    {
        if (model.layers[k].kind == LITRYN_PUBLISHING_LAYER_ITEM)
        {
            CHECK(item_count < 3);
            items[item_count++] = model.layers[k].paint;
        }
    }
    CHECK(item_count == 3);
    litryn_vector svg;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg(litryn_native_publication_scene(c.publication),
                                  litryn_allocator_system(), svg_limits(), &svg,
                                  &work) == LITRYN_OK);
    CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
    /* Each use paints the rectangle, `t`'s box and `b`'s box, sources 1 to 3 and 4 to 6: the
     * first use's `b` shows no body, so no row takes its box. */
    char pairs[96];
    snprintf(pairs, sizeof(pairs), " data-frame-paints=\"%u:2 %u:5 %u:6\"", items[0], items[1],
             items[2]);
    CHECK(scene_occurrences(&svg, pairs) == 1 && scene_occurrences(&svg, "data-frame-paints") == 1);
    static const char *const boxes[] = {"1 2 ",    "#00005a", "1 5 ",    "#00005a", "1 6 ",
                                        "#005a00", "1 3 ",    "#005a00", "1 1 ",    "#c80000"};
    for (size_t k = 0; k < sizeof(boxes) / sizeof(*boxes); k += 2)
    {
        char graphic[32];
        snprintf(graphic, sizeof(graphic), "data-graphic=\"%s", boxes[k]);
        const char *at = strstr(svg.data, graphic);
        const char *end = at ? strchr(at, '>') : NULL;
        const char *fill = at ? strstr(at, boxes[k + 1]) : NULL;
        CHECK(end && fill && fill < end);
    }
    litryn_vector_destroy(&svg);
    composed_destroy(&c);
    puts("PASS a frame's box in an artwork is listed with the text row of its use");
    return true;
}

/* Column rules (LANGUAGE_12 §5): a frame's, a line in the middle of each gutter from its inset
 * box's top to its bottom, dashed as written; a paginate's on each page its text area takes. */
static bool composed_column_rules(litryn_font_opentype *fonts)
{
    static const char source[] = COMPOSED_HEAD
        "\\paginate(p,width:5in,height:3in,margin:0.5in,columns:2,gutter:0.4in,"
        "column-rule:(paint:(r:180,g:70,b:40),width:0.5pt)){Words}\n"
        "\\page(q,width:5in,height:3in){\\frame(f,x:0.5in,y:0.5in,width:4in,height:2in,"
        "columns:3,gutter:0.3in,inset:0.1in,column-rule:(paint:(r:0,g:0,b:255),dash:[3pt,2pt])){"
        "Three columns.}}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    litryn_vector out[3];
    shade_outputs(&c, out);
    composed_destroy(&c);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    /* The paginate's page, one gutter; the frame's two gutters, dashed. */
    CHECK(scene_occurrences(&out[1], "0.705882353 0.274509804 0.156862745 RG") == 1 &&
          scene_occurrences(&out[0], "stroke=\"#b44628\"") == 1);
    CHECK(scene_occurrences(&out[0], "stroke=\"#0000ff\"") == 2 &&
          scene_occurrences(&out[0], "stroke-dasharray=\"0.041666667 0.027777778\"") == 2);
    /* The frame's gutters' middles: 0.6in plus one and two columns of 3.2in / 3 and half and one
     * and a half gutters, from 0.6in down 1.8in. */
    const double want[2] = {0.6 + 3.2 / 3 + 0.15, 0.6 + 6.4 / 3 + 0.45};
    const char *at = out[0].data;
    for (int k = 0; k < 2; ++k)
    {
        at = strstr(at, "stroke=\"#0000ff\"");
        CHECK(at);
        const char *d = at;
        while (d > (const char *)out[0].data && strncmp(d, " d=\"M ", 6))
        {
            --d;
        }
        double x0, y0, x1, y1;
        CHECK(sscanf(d + 6, "%lf %lf L %lf %lf", &x0, &y0, &x1, &y1) == 4);
        CHECK(fabs(x0 - want[k]) < 1e-6 && fabs(x1 - want[k]) < 1e-6 && fabs(y0 - 0.6) < 1e-9 &&
              fabs(y1 - 2.4) < 1e-9);
        ++at;
    }
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    puts("PASS column rules: a frame's in the middle of each gutter, dashed, and a paginate's in "
         "its page's text area");
    return true;
}

/* The centroid of an effect image's alpha in page inches. */
static void shade_centroid(const unsigned char *alpha, uint32_t w, uint32_t h, const int64_t box[4],
                           double out[2])
{
    double sx = 0, sy = 0, sum = 0;
    for (uint32_t y = 0; y < h; ++y)
    {
        for (uint32_t x = 0; x < w; ++x)
        {
            const double a = alpha[(size_t)y * w + x];
            sx += a * (x + 0.5);
            sy += a * (y + 0.5);
            sum += a;
        }
    }
    const double unit = 4294967296.0;
    out[0] = ((double)box[0] + (double)(box[2] - box[0]) * (sx / sum) / w) / unit;
    out[1] = ((double)box[1] + (double)(box[3] - box[1]) * (sy / sum) / h) / unit;
}

/* Places paint draws per occurrence (STATUS "Effects E4"): a frame's glowing text under a turned
 * parent stands where the same text glows unturned, turned (centroids within a hundredth of an
 * inch); a feather under a turned parent is a mask holding its image in a scope back; a fitted
 * parent's group; a decoration's glow on a paginate's page, the same pixels on each. */
static bool composed_shadow_places(litryn_font_opentype *fonts)
{
#define PLACED(parent) \
    COMPOSED_HEAD "\\style(big, font-size:24pt, leading:28pt)\n" \
                  "\\story(s,through:[f]){\\block(big){HIH}}\n" \
                  "\\page(p,width:6in,height:6in){\n" \
                  "  \\group(x:2in,y:2in" parent "){\\group(glow:(paint:black,blur:1mm," \
                  "opacity:100%)){\\frame(f,x:0in,y:0in,width:2in,height:0.5in)}}\n" \
                  "  \\group(x:1in,y:4in,rotation:20deg){\\group(feather:2mm){" \
                  "\\ellipse(x:0in,y:0in,width:1in,height:0.5in,fill:black)}}\n" \
                  "  \\group(x:3in,y:4in,width:1in,height:1in,fit:contain){\\group(shadow:black){" \
                  "\\rectangle(x:0in,y:0in,width:3in,height:1in,fill:black)}}\n" \
                  "}\n"
    static const char flat[] = PLACED(""), turned[] = PLACED(",rotation:25deg");
    double centre[2][2];
    for (int k = 0; k < 2; ++k)
    {
        composed c = {0};
        CHECK(composed_create(&c, k ? turned : flat, fonts, litryn_allocator_system()));
        litryn_vector out[3];
        shade_outputs(&c, out);
        CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
        const char *svg = out[0].data;
        int64_t box[4];
        char digest[65];
        uint32_t w, h;
        unsigned char *alpha = shade_nth(svg, 0, box, digest, &w, &h);
        CHECK(alpha);
        shade_centroid(alpha, w, h, box, centre[k]);
        free(alpha);
        /* The feather's mask holds its image in a scope back to the turned parent. */
        const char *mask = strstr(svg, "<mask id=");
        CHECK(mask &&
              strstr(mask, "<g data-scope=\"1\" transform=\"matrix(0.939") <
                  strstr(mask, "<svg data-image=") &&
              strstr(mask, "<svg data-image=") < strstr(mask, "</mask>"));
        /* Glow, feather, the fitted group's shadow. */
        CHECK(scene_occurrences(&out[0], "data:image/png;base64,") == 3);
        for (size_t n = 0; n < 3; ++n)
        {
            litryn_vector_destroy(&out[n]);
        }
        composed_destroy(&c);
    }
    /* Unturned, the glow is in its parent's coordinates (the page moved by (2, 2)), centred at v;
     * turned 25 degrees, in page space at (2, 2) + R v. */
    const double t = 25 * 3.14159265358979323846 / 180;
    const double vx = centre[0][0], vy = centre[0][1];
    const double want[2] = {2 + cos(t) * vx + sin(t) * vy, 2 - sin(t) * vx + cos(t) * vy};
    if (fabs(centre[1][0] - want[0]) > 0.01 || fabs(centre[1][1] - want[1]) > 0.01)
    {
        fprintf(stderr, "turned text glow centre %f %f, want %f %f\n", centre[1][0], centre[1][1],
                want[0], want[1]);
        CHECK(false);
    }
    /* A decoration on every page of a paginate: one glow per page, the same pixels. */
    char decorated[4096];
    int n = snprintf(decorated, sizeof(decorated), "%s",
                     COMPOSED_HEAD "\\artwork(mark){\\group(glow:(paint:black,blur:1mm)){"
                                   "\\rectangle(x:0.2in,y:0.2in,width:0.3in,height:0.3in,"
                                   "fill:black)}}\n"
                                   "\\paginate(t,width:4in,height:3in,margin:0.75in,"
                                   "decorations:[mark]){");
    for (int k = 0; k < 120; ++k)
    {
        n += snprintf(decorated + n, sizeof(decorated) - (size_t)n, "words ");
    }
    snprintf(decorated + n, sizeof(decorated) - (size_t)n, "end.}\n");
    composed c = {0};
    CHECK(composed_create(&c, decorated, fonts, litryn_allocator_system()));
    litryn_vector out[3];
    shade_outputs(&c, out);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    const size_t pages = scene_occurrences(&out[1], "/Type /Page /Parent");
    /* This harness sets the paginate's first page (continuations need the flow's passes); the CLI
     * sets all four of it, a glow on each (STATUS). */
    CHECK(pages >= 1 && scene_occurrences(&out[0], "data:image/png;base64,") == pages);
    int64_t box[4];
    char d0[65], d1[65];
    uint32_t w, h;
    free(shade_nth(out[0].data, 0, box, d0, &w, &h));
    if (pages > 1)
    {
        free(shade_nth(out[0].data, 1, box, d1, &w, &h));
        CHECK(!strcmp(d0, d1));
    }
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    composed_destroy(&c);
    puts("PASS effects per occurrence: text glowing under a turned parent where its unturned glow "
         "turns to, a feather's mask in page space, a fitted parent, a decoration's glow");
    return true;
#undef PLACED
}

/* Kept shadows and glows: a warm build takes every effect from the cache and writes exactly the
 * bytes of a cold build (no cache); verify rasterizes them again and agrees; text changed
 * elsewhere rasterizes nothing; an effect changed is computed again, and what no build uses goes.
 * Every allocation failing in turn while it fills leaves no allocation and no entry behind. */
static bool composed_shadow_cache(litryn_font_opentype *fonts)
{
#define SHADED(words) \
    COMPOSED_HEAD "\\story(s,through:[f]){" words "}\n" \
                  "\\page(p,width:6in,height:9in){\n" \
                  "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n" \
                  "  \\group(x:1in,y:1in,rotation:20deg,shadow:(blur:2mm),glow:white){\n" \
                  "    \\rectangle(x:0in,y:0in,width:2in,height:1in,fill:black)}\n" \
                  "  \\group(shadow:black){\\ellipse(x:3in,y:3in,width:1in,height:1in," \
                  "fill:black)}\n" \
                  "}\n"
    static const char first[] = SHADED("Shadowed words."),
                      typed[] = SHADED("Shadowed words, typed.");
    litryn_effect_cache *cache = NULL;
    CHECK(litryn_effect_cache_create(litryn_allocator_system(), SIZE_MAX, &cache) == LITRYN_OK);
    size_t hits, misses, entries;
    composed cold = {0}, warm = {.effects = {.cache = cache}};
    CHECK(composed_create(&cold, first, fonts, litryn_allocator_system()));
    CHECK(composed_create(&warm, first, fonts, litryn_allocator_system()));
    litryn_effect_cache_counts(cache, &hits, &misses, &entries);
    CHECK(!hits && misses == 3 && entries == 3);
    composed_destroy(&warm);
    warm = (composed){.effects = {.cache = cache}};
    CHECK(composed_create(&warm, first, fonts, litryn_allocator_system()));
    litryn_effect_cache_counts(cache, &hits, &misses, &entries);
    CHECK(hits == 3 && misses == 3 && entries == 3);
    litryn_vector a[3], b[3];
    shade_outputs(&cold, a);
    shade_outputs(&warm, b);
    CHECK(shade_outputs_equal(a, b));
    /* Verify: each kept effect rasterized cold too, equal. */
    composed verified = {.effects = {.cache = cache, .verify = true}};
    CHECK(composed_create(&verified, first, fonts, litryn_allocator_system()));
    litryn_effect_cache_counts(cache, &hits, &misses, &entries);
    CHECK(hits == 6 && misses == 3);
    composed_destroy(&verified);
    /* The cache gone, the scenes keep the pixels they share. */
    composed_destroy(&cold);
    /* Typing elsewhere rasterizes nothing. */
    composed again = {.effects = {.cache = cache}};
    CHECK(composed_create(&again, typed, fonts, litryn_allocator_system()));
    litryn_effect_cache_counts(cache, &hits, &misses, &entries);
    CHECK(hits == 9 && misses == 3 && entries == 3);
    composed_destroy(&again);
    /* A changed effect is computed again; the one no build uses is dropped. */
    static const char moved[] =
        COMPOSED_HEAD "\\story(s,through:[f]){Shadowed words.}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n"
                      "  \\group(x:1in,y:1in,rotation:20deg,shadow:(blur:3mm),glow:white){\n"
                      "    \\rectangle(x:0in,y:0in,width:2in,height:1in,fill:black)}\n"
                      "}\n";
    again = (composed){.effects = {.cache = cache}};
    CHECK(composed_create(&again, moved, fonts, litryn_allocator_system()));
    litryn_effect_cache_counts(cache, &hits, &misses, &entries);
    CHECK(hits == 10 && misses == 4 && entries == 2);
    litryn_effect_cache_destroy(cache);
    litryn_vector c3[3];
    shade_outputs(&warm, c3); /* Its pixels outlive the cache. */
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&c3[k]);
    }
    composed_destroy(&warm);
    composed_destroy(&again);
    /* Allocation failures in the cache's own memory while it fills. */
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state failing = {.fail_on_attempt = fail};
        cache = NULL;
        if (litryn_effect_cache_create(test_allocator_make(&failing), SIZE_MAX, &cache) !=
            LITRYN_OK)
        {
            CHECK(!cache && !failing.live_count);
            continue;
        }
        composed attempt = {.effects = {.cache = cache}};
        const bool made = composed_try(&attempt, first, fonts);
        litryn_effect_cache_counts(cache, &hits, &misses, &entries);
        if (made)
        {
            composed_destroy(&attempt);
        }
        litryn_effect_cache_destroy(cache);
        cache = NULL;
        CHECK(!failing.live_count && !failing.metadata_error);
        if (made && entries == 3)
        {
            break;
        }
    }
#undef SHADED
    puts("PASS kept shadows and glows: warm equals cold byte for byte, verify agrees, typing "
         "elsewhere rasterizes nothing, a changed effect is computed again, failures leave "
         "nothing");
    return true;
}

typedef struct paged
{
    litryn_vector out, keys;
    size_t spans[4], key_ends[2], reused, taken;
} paged;

static bool paged_paint_same(const composed *c, const litryn_text_svg_page_retained *retained,
                             const bool *same, paged *p)
{
    CHECK(litryn_vector_init(&p->keys, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    litryn_text_svg_paging paging = {.spans = p->spans,
                                     .keys = &p->keys,
                                     .key_ends = p->key_ends,
                                     .retained = retained,
                                     .same = same};
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg_paged(litryn_native_publication_scene(c->publication),
                                        litryn_allocator_system(), svg_limits(), &p->out, &work,
                                        &paging) == LITRYN_OK);
    p->reused = paging.reused_pages;
    p->taken = paging.keys_taken;
    return true;
}

static bool paged_paint(const composed *c, const litryn_text_svg_page_retained *retained, paged *p)
{
    return paged_paint_same(c, retained, NULL, p);
}

static void paged_destroy(paged *p)
{
    litryn_vector_destroy(&p->out);
    litryn_vector_destroy(&p->keys);
}

static litryn_text_svg_page_retained paged_retained(const paged *p, size_t page)
{
    const size_t key_start = page ? p->key_ends[page - 1] : 0;
    return (litryn_text_svg_page_retained){
        .paint = (const unsigned char *)p->out.data + p->spans[2 * page],
        .paint_length = p->spans[2 * page + 1] - p->spans[2 * page],
        .key = (const unsigned char *)p->keys.data + key_start,
        .key_length = p->key_ends[page] - key_start};
}

/* A page key is every paint input by value: independent builds agree on it, a change to one
 * page's clip or mask misses that page only, and a retained page next to a repainted one leaves
 * the same bytes a cold paint writes, every per-page ordinal included. */
static bool composed_page_keys(litryn_font_opentype *fonts)
{
#define KEYED_DOCUMENT(clip_width) \
    COMPOSED_HEAD \
    "\\let(cut:\\subtract{\n" \
    "  \\rectangle(width:2in,height:2in)\n" \
    "  \\ellipse(x:1in,y:1in,width:2in,height:2in)\n" \
    "})\n" \
    "\\artwork(art){\\rectangle(x:0in,y:0in,width:1in,height:1in," \
    "fill:(r:0,g:0,b:0))}\n" \
    "\\story(s,through:[f]){One.}\n" \
    "\\story(t,through:[e]){Two.}\n" \
    "\\page(p,width:6in,height:9in){\n" \
    "  \\group(clip:cut,mask:art){\\frame(f,x:0in,y:0in,width:2in,height:2in)}\n" \
    "}\n" \
    "\\page(q,width:6in,height:9in){\n" \
    "  \\group(mask:art,clip:\\ellipse(width:" clip_width ",height:2in)){" \
    "\\frame(e,x:0in,y:0in,width:2in,height:2in)}\n" \
    "}\n"
    static const char same[] = KEYED_DOCUMENT("2in");
    static const char changed[] = KEYED_DOCUMENT("3in");
    composed first = {0}, again = {0}, other = {0};
    CHECK(composed_create(&first, same, fonts, litryn_allocator_system()));
    /* A heap in another state: padding and freed bytes differ, values do not. */
    void *noise = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), 65536, 1, &noise) == LITRYN_OK);
    memset(noise, 0xa5, 65536);
    litryn_deallocate(litryn_allocator_system(), noise, 65536, 1);
    CHECK(composed_create(&again, same, fonts, litryn_allocator_system()));
    CHECK(composed_create(&other, changed, fonts, litryn_allocator_system()));
    paged a = {0}, b = {0}, cold = {0}, mixed = {0};
    CHECK(paged_paint(&first, NULL, &a) && !a.reused);
    CHECK(paged_paint(&again, NULL, &b));
    CHECK(a.keys.length == b.keys.length && !memcmp(a.keys.data, b.keys.data, a.keys.length));
    CHECK(a.out.length == b.out.length && !memcmp(a.out.data, b.out.data, a.out.length));
    const litryn_text_svg_page_retained same_pages[2] = {paged_retained(&a, 0),
                                                         paged_retained(&a, 1)};
    paged reused = {0};
    CHECK(paged_paint(&again, same_pages, &reused) && reused.reused == 2);
    CHECK(reused.out.length == a.out.length && !memcmp(reused.out.data, a.out.data, a.out.length));
    paged_destroy(&reused);
    /* The change on the second page: the first's bytes reuse, the second repaints. */
    CHECK(paged_paint(&other, NULL, &cold));
    CHECK(paged_paint(&other, same_pages, &mixed) && mixed.reused == 1);
    CHECK(cold.key_ends[0] == a.key_ends[0] && !memcmp(cold.keys.data, a.keys.data, a.key_ends[0]));
    CHECK(mixed.out.length == cold.out.length &&
          !memcmp(mixed.out.data, cold.out.data, cold.out.length));
    /* Pages whose glyph records are the retained ones take their keys, and the bytes are a cold
     * paint's; a page whose clip changed beside equal glyphs computes its key again. */
    const bool both[2] = {true, true};
    paged taken = {0}, taken_other = {0};
    CHECK(paged_paint_same(&again, same_pages, both, &taken) && taken.taken == 2 &&
          taken.reused == 2);
    CHECK(taken.keys.length == a.keys.length &&
          !memcmp(taken.keys.data, a.keys.data, a.keys.length));
    CHECK(taken.out.length == a.out.length && !memcmp(taken.out.data, a.out.data, a.out.length));
    CHECK(paged_paint_same(&other, same_pages, both, &taken_other) && taken_other.taken == 1 &&
          taken_other.reused == 1);
    CHECK(taken_other.keys.length == cold.keys.length &&
          !memcmp(taken_other.keys.data, cold.keys.data, cold.keys.length));
    CHECK(taken_other.out.length == cold.out.length &&
          !memcmp(taken_other.out.data, cold.out.data, cold.out.length));
    paged_destroy(&taken);
    paged_destroy(&taken_other);
    /* Its ordinals restart on each page, so each page's bytes are its own. */
    CHECK(scene_occurrences(&cold.out, "litryn-mask-0_1\"") == 1);
    CHECK(scene_occurrences(&cold.out, "litryn-mask-1_1\"") == 1);
    CHECK(scene_occurrences(&cold.out, "id=\"litryn-clip-1_1\"") == 1);
    CHECK(!scene_occurrences(&cold.out, "litryn-mask-1_2"));
    paged_destroy(&a);
    paged_destroy(&b);
    paged_destroy(&cold);
    paged_destroy(&mixed);
    composed_destroy(&first);
    composed_destroy(&again);
    composed_destroy(&other);
    puts("PASS page keys: by value across builds, one page's change misses only it, ordinals "
         "restart");
    return true;
}

/* The editor's paint of one page through paging, with its line outputs and optional copies. */
static litryn_result line_paint(const litryn_native_scene *scene, litryn_allocator a,
                                const litryn_text_svg_line_text *copies, bool verify,
                                litryn_vector *out, litryn_vector *keys, size_t *texts,
                                size_t *line_keys, size_t lines, size_t *copied)
{
    size_t spans[2], key_ends[1];
    for (size_t l = 0; l < 2 * lines; ++l)
    {
        texts[l] = line_keys[l] = SIZE_MAX;
    }
    litryn_result r = litryn_vector_init(keys, a, 1, 1);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_text_svg_paging paging = {.spans = spans,
                                     .keys = keys,
                                     .key_ends = key_ends,
                                     .copies = copies,
                                     .verify_copies = verify,
                                     .line_texts = texts,
                                     .line_keys = line_keys};
    litryn_text_svg_limits limits = svg_limits();
    limits.glyph_runs = true;
    litryn_text_svg_work work;
    r = litryn_native_scene_svg_paged(scene, a, limits, out, &work, &paging);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(keys);
    }
    *copied = paging.copied_lines;
    return r;
}

/* A line's glyph run text and key part do not depend on where the line stands, so a copy of
 * them is written as they are: the same bytes and key as formatting them. Verify formats them
 * all the same and refuses a copy of another line's text or key. One run holds both frames'
 * lines, each line's header relative to its own frame's run. */
static bool composed_line_copies(litryn_font_opentype *fonts)
{
    static const char source[] =
        COMPOSED_HEAD "\\story(s,through:[f]){One two three four five six seven eight nine ten "
                      "eleven twelve thirteen.}\n"
                      "\\story(t,through:[g]){Alpha beta gamma delta epsilon zeta eta theta "
                      "iota kappa lambda mu.}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:0in,y:0in,width:1.5in,height:3in)\n"
                      "  \\frame(g,x:3in,y:0in,width:1.5in,height:3in)\n"
                      "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_native_scene_view view;
    CHECK(litryn_native_scene_get(scene, &view) == LITRYN_OK && view.line_count >= 4 &&
          view.line_count <= 64 && view.story_count == 2);
    const size_t lines = view.line_count;
    const litryn_allocator system = litryn_allocator_system();
    size_t texts[128], line_keys[128], copied = 0;
    litryn_vector cold, cold_keys;
    CHECK(line_paint(scene, system, NULL, false, &cold, &cold_keys, texts, line_keys, lines,
                     &copied) == LITRYN_OK &&
          !copied);
    CHECK(scene_occurrences(&cold, "<g data-lines=\"") == 1);
    litryn_text_svg_line_text copies[64];
    for (size_t l = 0; l < lines; ++l)
    {
        CHECK(texts[2 * l] != SIZE_MAX && line_keys[2 * l] != SIZE_MAX);
        copies[l] = (litryn_text_svg_line_text){
            (const unsigned char *)cold.data + texts[2 * l],
            (const unsigned char *)cold_keys.data + line_keys[2 * l],
            texts[2 * l + 1] - texts[2 * l], line_keys[2 * l + 1] - line_keys[2 * l]};
    }
    /* Both frames' first lines are line 0 of their runs, so the run restarts its bases. */
    CHECK(scene_occurrences(&cold, ";0,") >= 1);
    for (int verify = 0; verify < 2; ++verify)
    {
        litryn_vector out, keys;
        size_t t[128], k[128];
        CHECK(line_paint(scene, system, copies, verify, &out, &keys, t, k, lines, &copied) ==
              LITRYN_OK);
        CHECK(copied == (verify ? 0 : lines));
        CHECK(out.length == cold.length && !memcmp(out.data, cold.data, cold.length));
        CHECK(keys.length == cold_keys.length &&
              !memcmp(keys.data, cold_keys.data, cold_keys.length));
        CHECK(!memcmp(t, texts, 2 * lines * sizeof(size_t)) &&
              !memcmp(k, line_keys, 2 * lines * sizeof(size_t)));
        litryn_vector_destroy(&out);
        litryn_vector_destroy(&keys);
    }
    /* Another line's text, or its key alone, refuses under verify. */
    for (int part = 0; part < 2; ++part)
    {
        litryn_text_svg_line_text wrong[64];
        memcpy(wrong, copies, lines * sizeof(*copies));
        if (part)
        {
            wrong[1].key = copies[0].key;
            wrong[1].key_length = copies[0].key_length;
        }
        else
        {
            wrong[1].bytes = copies[0].bytes;
            wrong[1].length = copies[0].length;
        }
        litryn_vector out, keys;
        size_t t[128], k[128];
        CHECK(line_paint(scene, system, wrong, true, &out, &keys, t, k, lines, &copied) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
    }
    /* Every allocation failure refuses and leaves nothing behind. */
    for (size_t attempt = 1;; ++attempt)
    {
        test_allocator_state memory = {0};
        memory.fail_on_attempt = attempt;
        litryn_vector out, keys;
        size_t t[128], k[128];
        const litryn_result r = line_paint(scene, test_allocator_make(&memory), copies, false, &out,
                                           &keys, t, k, lines, &copied);
        if (r == LITRYN_OK)
        {
            CHECK(out.length == cold.length && !memcmp(out.data, cold.data, cold.length));
            litryn_vector_destroy(&out);
            litryn_vector_destroy(&keys);
            CHECK(memory.live_count == 0);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && memory.live_count == 0 && attempt < 4096);
    }
    litryn_vector_destroy(&cold);
    litryn_vector_destroy(&cold_keys);
    composed_destroy(&c);
    puts("PASS line copies: the same paint and key as formatting, refused when wrong under "
         "verify, one run across frames");
    return true;
}

/* A standalone page after an earlier page with rules keeps its own. */
static bool composed_standalone_rules(litryn_font_opentype *fonts)
{
    static const char source[] = COMPOSED_HEAD
        "\\story(s,through:[f]){\\strike{First page}}\n"
        "\\story(t,through:[g]){\\strike{Second page}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:1in)}\n"
        "\\page(q,width:6in,height:9in){\\frame(g,x:1in,y:1in,width:4in,height:1in)}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    for (size_t page = 0; page < 2; ++page)
    {
        litryn_vector svg;
        litryn_text_svg_work work;
        CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), page, svg_limits(),
                                           &svg, &work) == LITRYN_OK);
        CHECK(work.rules == 1 && scene_occurrences(&svg, "<path data-rule=") == 1);
        litryn_vector_destroy(&svg);
    }
    composed_destroy(&c);
    puts("PASS a standalone page paints its own rules, whatever came before it");
    return true;
}

/* Brackets repeat with a flow body: past the paint record limit a publication refuses whole,
 * and just under it paints. Each effect group is an OPEN and a CLOSE on every occurrence. */
static litryn_result composed_flow_records(litryn_font_opentype *fonts, unsigned groups)
{
    char source[65536];
    /* The groups repeat on every page as a decoration does. */
    size_t used = (size_t)snprintf(source, sizeof(source),
                                   COMPOSED_HEAD "\\style(next,break-before:page)\n"
                                                 "\\artwork(band){\n");
    for (unsigned i = 0; i < groups; ++i)
    {
        used += (size_t)snprintf(source + used, sizeof(source) - used, "%s",
                                 "\\group(x:1in,y:0in){}\n");
    }
    /* Thirty-two pages: each paragraph after the first starts one. */
    used += (size_t)snprintf(source + used, sizeof(source) - used,
                             "}\n"
                             "\\paginate(f,decorations:[band]){x");
    for (unsigned i = 1; i < 32; ++i)
    {
        used += (size_t)snprintf(source + used, sizeof(source) - used, "\n\n\\block(next){x}");
    }
    snprintf(source + used, sizeof(source) - used, "}\n");
    composed c = {0};
    const unsigned counts[] = {32};
    const litryn_publishing_occurrences sized = {.counts = counts, .count = 1};
    if (!create(&c.f, source, 0) ||
        litryn_publishing_build_resolved(litryn_allocator_system(), c.f.source, source_id,
                                         c.f.authored, &sized, &c.graph) != LITRYN_OK ||
        !c.graph.result)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_native_publication_request q = {
        .document = document_request(&c.f),
        .syntax = c.f.syntax,
        .fonts = fonts,
        .publication = 113,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = c.graph.result;
    litryn_native_publication_report report;
    const litryn_result r =
        litryn_native_publication_create(litryn_allocator_system(), &q, &c.publication, &report);
    composed_destroy(&c);
    return r;
}

static bool composed_records_have_no_ceiling(litryn_font_opentype *fonts)
{
    /* 32 occurrences of 2 records per group: 300 groups are 19,200 records, past the former
     * 16,384 (ROADMAP D11). */
    CHECK(composed_flow_records(fonts, 255) == LITRYN_OK);
    CHECK(composed_flow_records(fonts, 300) == LITRYN_OK);
    puts("PASS paint records: a publication of any number of records composes");
    return true;
}

/* The storage budget sees every form a PDF holds, not only the stream being written: the reported
 * peak covers what was really live, and is enough, and one byte less is not. */
/* Every allocation a tagged PDF makes fails cleanly and leaves its outputs as they were. */
static bool composed_tagged_failures(litryn_font_opentype *fonts)
{
    static const char source[] =
        COMPOSED_HEAD "\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,"
                      "height:1in,fill:(r:1,g:2,b:3))}\n"
                      "\\story(s,through:[f]){\\heading(level: 1){A heading}\n\n"
                      "Words\\footnote{A note.} with \\link(\"https://example.org/a b\"){a "
                      "link that goes on long enough to wrap around the end of this narrow frame} "
                      "and \\link(mark-figure){one \\format(language: de){inside}}, then "
                      "\\ref(mark-figure).\n"
                      "\n"
                      "\\list(kind: numbered){\\item{One.\n"
                      "\\list{\\item{Nested.}}}\\item{Two.}}\n"
                      "\n"
                      "\\figure(mark-figure){\\group(width:1in,height:1in,alt:\"A "
                      "square\"){\\mark}\\caption{Its caption.}}}\n"
                      "\\page(p,width:6in,height:9in){\\group(opacity:50%){"
                      "\\frame(f,x:1in,y:1in,width:2in,height:7in)}}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    test_allocator_state memory = {0};
    litryn_vector held;
    litryn_text_svg_work done;
    CHECK(litryn_native_scene_pdf(scene, test_allocator_make(&memory), svg_limits(), &held,
                                  &done) == LITRYN_OK);
    const size_t sites = memory.attempts;
    const size_t live = memory.live_count;
    for (size_t i = 1; i <= sites; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_vector sentinel = held;
        litryn_text_svg_work observed = {.glyphs = 937};
        CHECK(litryn_native_scene_pdf(scene, test_allocator_make(&memory), svg_limits(), &sentinel,
                                      &observed) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(sentinel.data == held.data && observed.glyphs == 937 && memory.live_count == live &&
              !memory.metadata_error);
        memory.fail_on_attempt = 0;
    }
    litryn_vector_destroy(&held);
    /* The budget it reports is exact, with all of the structure in it. */
    counting_allocator counted = {0};
    const litryn_allocator counting = {&counted, counting_allocate, counting_release};
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_pdf(scene, counting, svg_limits(), &pdf, &work) == LITRYN_OK);
    CHECK(scene_occurrences(&pdf, "/S /Link") >= 3 && scene_occurrences(&pdf, "/S /Figure") == 1);
    /* A bookmark, a footnote's Note and a Span are in it too. */
    CHECK(scene_occurrences(&pdf, "/Type /Outlines ") == 1 &&
          scene_occurrences(&pdf, "/S /Note ") == 1 && scene_occurrences(&pdf, "/S /Span ") == 1);
    CHECK(counted.peak <= work.peak_bytes);
    litryn_text_svg_limits exact = svg_limits();
    exact.storage_bytes = work.peak_bytes - 1;
    litryn_vector again;
    litryn_text_svg_work observed;
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), exact, &again, &observed) ==
          LITRYN_ERROR_LIMIT);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    puts("PASS a tagged PDF fails cleanly at every allocation and within its budget");
    return true;
}

static bool composed_form_budget(litryn_font_opentype *fonts)
{
    char source[65536];
    size_t used = (size_t)snprintf(source, sizeof(source), COMPOSED_HEAD);
    used += (size_t)snprintf(source + used, sizeof(source) - used,
                             "\\let(lens:\\ellipse(width:2in,height:2in))\n"
                             "\\page(p,width:6in,height:9in){\n");
    for (unsigned i = 0; i < 20; ++i)
    {
        used +=
            (size_t)snprintf(source + used, sizeof(source) - used, "%s", "  \\group(opacity:50%){");
        for (unsigned k = 0; k < 20; ++k)
        {
            used += (size_t)snprintf(source + used, sizeof(source) - used,
                                     "\\lens(x:%uin,y:%uin,fill:(r:1,g:2,b:3))", i % 5, k % 7);
        }
        used += (size_t)snprintf(source + used, sizeof(source) - used, "}\n");
    }
    CHECK(used + 4 < sizeof(source));
    strcpy(source + used, "}\n");
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    counting_allocator counted = {0};
    const litryn_allocator counting = {&counted, counting_allocate, counting_release};
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_pdf(scene, counting, svg_limits(), &pdf, &work) == LITRYN_OK);
    CHECK(scene_occurrences(&pdf, "/S /Transparency") == 20);
    if (counted.peak > work.peak_bytes)
    {
        fprintf(stderr, "held %zu bytes, reported %zu\n", counted.peak, work.peak_bytes);
        return false;
    }
    litryn_text_svg_limits exact = svg_limits();
    exact.storage_bytes = work.peak_bytes;
    litryn_vector again;
    litryn_text_svg_work observed;
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), exact, &again, &observed) ==
          LITRYN_OK);
    CHECK(again.length == pdf.length && !memcmp(again.data, pdf.data, pdf.length));
    litryn_vector_destroy(&again);
    exact.storage_bytes = work.peak_bytes - 1;
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), exact, &again, &observed) ==
          LITRYN_ERROR_LIMIT);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    puts("PASS a PDF's transparency forms count against its storage budget");
    return true;
}

/* Drawn shapes (LANGUAGE_12 §3, §5): an ellipse filled and stroked, a rectangle filled and
 * stroked, a rectangle stroked alone, a thin line, paths with curves and open outlines, and a
 * boolean outline with a hole. A
 * stroke is one more record of its shape's source after its fill; the tuples and their order are
 * literal, and the PDF is checked against them by tests/native_proof.py. */
static bool native_proof_shapes(litryn_font_opentype *fonts, const char *proof_path)
{
    static const char source[] =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\ellipse(x:0.5in,y:0.5in,width:1.5in,height:1in,fill:(r:180,g:80,b:40),"
        "stroke:(paint:(r:0,g:0,b:0),width:2pt))\n"
        "  \\rectangle(x:2.25in,y:0.5in,width:1in,height:1in,fill:(r:220,g:235,b:250),"
        "stroke:(r:30,g:60,b:90))\n"
        "  \\rectangle(x:0.5in,y:1.75in,width:1in,height:0.5in,stroke:(r:30,g:60,b:90))\n"
        "  \\line(x:0.5in,y:2.5in,to:(x:3in,y:-0.25in),stroke:(paint:(r:180,g:80,b:40),"
        "width:0.5pt))\n"
        /* A closed outline with a curve and an open one, filled and stroked; an open curve
         * stroked, reaching above its origin. */
        "  \\path(x:0.5in,y:0.125in,fill:(r:30,g:60,b:90),stroke:(paint:(r:180,g:80,b:40),"
        "width:1pt)){\\to(x:0.5in,y:0in)\\to(x:0.5in,y:0.25in,via:(x:0.75in,y:0.125in))"
        "\\close\\move(x:1in,y:0in)\\to(x:1.25in,y:0.25in)}\n"
        "  \\path(x:2.5in,y:0.25in,stroke:(r:0,g:0,b:0)){\\move(x:0in,y:-0.125in)"
        "\\to(x:0.5in,y:0in,via:(x:0.25in,y:0.125in))}\n"
        "  \\rectangle(x:3in,y:2.5in,width:0.25in,height:0.25in,fill:none)\n"
        "  \\frame(f,x:2in,y:1.75in,width:1.5in,height:0.5in,inset:0in,gutter:0in,columns:1)\n"
        /* A boolean outline drawn: a square with a square hole cut by \\subtract, joined with a
         * bar along its top by \\union, filled and stroked at its x and y. */
        "  \\union(x:3.25in,y:0.625in,fill:(r:90,g:60,b:120),stroke:(r:0,g:0,b:0)){\\subtract{"
        "\\rectangle(width:0.5in,height:0.5in)"
        "\\rectangle(x:0.125in,y:0.125in,width:0.25in,height:0.25in)}"
        "\\rectangle(x:0.25in,width:0.5in,height:0.0625in)}\n"
        "}\n"
        "\\story(s,through:[f]){\\block(composer:line){Shapes drawn.}}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                  &graph) == LITRYN_OK &&
          graph.result);
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 112,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector svg;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), 0, svg_limits(), &svg,
                                       &work) == LITRYN_OK);
    /* Eleven records: the unpainted rectangle paints none. */
    CHECK(work.graphics == 11 && scene_occurrences(&svg, "data-graphic=") == 11);
    static const char *const records[] = {
        ("data-graphic=\"1 0 2 2147483648 2147483648 8589934592 6442450944 0 180 80 40\" "
         "d=\"M 2.000000000 1.000000000 C "),
        ("data-graphic=\"1 0 3 2147483648 2147483648 8589934592 6442450944 119304647 0 0 0\" "
         "d=\"M 2.000000000 1.000000000 C "),
        ("data-graphic=\"1 1 0 9663676416 2147483648 13958643712 6442450944 0 220 235 250\" "
         "d=\"M 2.250000000 0.500000000 L 3.250000000 0.500000000 L 3.250000000 1.500000000 L "
         "2.250000000 1.500000000 Z\" fill=\"#dcebfa\""),
        ("data-graphic=\"1 1 3 9663676416 2147483648 13958643712 6442450944 59652324 30 60 90\" "
         "d=\"M 2.250000000 0.500000000 L 3.250000000 0.500000000 L 3.250000000 1.500000000 L "
         "2.250000000 1.500000000 Z\" fill=\"none\" stroke=\"#1e3c5a\" "
         "stroke-width=\"0.013888889\""),
        ("data-graphic=\"1 2 3 2147483648 7516192768 6442450944 9663676416 59652324 30 60 90\" "
         "d=\"M 0.500000000 1.750000000 L 1.500000000 1.750000000 L 1.500000000 2.250000000 L "
         "0.500000000 2.250000000 Z\" fill=\"none\" stroke=\"#1e3c5a\""),
        ("data-graphic=\"1 3 1 2147483648 10737418240 15032385536 9663676416 29826162 180 80 40\" "
         "d=\"M 0.500000000 2.500000000 L 3.500000000 2.250000000\" fill=\"none\" "
         "stroke=\"#b45028\" stroke-width=\"0.006944444\""),
        /* A path translated by its origin, its extent the origin plus its points' furthest
         * corner; the curve through (0.75in, 0.125in) is the quadratic whose control point is
         * (1in, 0.125in). Its stroke strokes the same outlines, the second left open. */
        ("data-graphic=\"1 4 2 2147483648 536870912 7516192768 1610612736 0 30 60 90\" "
         "d=\"M 0.500000000 0.125000000 L 1.000000000 0.125000000 Q 1.500000000 0.250000000 "
         "1.000000000 0.375000000 Z M 1.500000000 0.125000000 L 1.750000000 0.375000000\" "
         "fill=\"#1e3c5a\""),
        ("data-graphic=\"1 4 3 2147483648 536870912 7516192768 1610612736 59652324 180 80 40\" "
         "d=\"M 0.500000000 0.125000000 L 1.000000000 0.125000000 Q 1.500000000 0.250000000 "
         "1.000000000 0.375000000 Z M 1.500000000 0.125000000 L 1.750000000 0.375000000\" "
         "fill=\"none\" stroke=\"#b45028\" stroke-width=\"0.013888889\""),
        /* An open curve above its origin: its lowest point 25/192in below it, where its
         * derivative is zero (559240533.33 units, rounded up), not its control point's 0.3125in. */
        ("data-graphic=\"1 5 3 10737418240 1073741824 12884901888 1632982358 59652324 0 0 0\" "
         "d=\"M 2.500000000 0.125000000 Q 2.750000000 0.562500000 3.000000000 0.250000000\" "
         "fill=\"none\" stroke=\"#000000\" stroke-width=\"0.013888889\""),
        /* The boolean's rings at its x and y: the outline with the bar joined, clockwise, then
         * the hole the other way round, so the non-zero fill leaves it empty; its stroke strokes
         * both. */
        ("data-graphic=\"1 7 2 13958643712 2684354560 17179869184 4831838208 0 90 60 120\" "
         "d=\"M 3.250000000 0.625000000 L 4.000000000 0.625000000 L 4.000000000 0.687500000 L "
         "3.750000000 0.687500000 L 3.750000000 1.125000000 L 3.250000000 1.125000000 Z M "
         "3.375000000 0.750000000 L 3.375000000 1.000000000 L 3.625000000 1.000000000 L "
         "3.625000000 0.750000000 Z\" fill=\"#5a3c78\""),
        ("data-graphic=\"1 7 3 13958643712 2684354560 17179869184 4831838208 59652324 0 0 0\" "
         "d=\"M 3.250000000 0.625000000 L 4.000000000 0.625000000 L 4.000000000 0.687500000 L "
         "3.750000000 0.687500000 L 3.750000000 1.125000000 L 3.250000000 1.125000000 Z M "
         "3.375000000 0.750000000 L 3.375000000 1.000000000 L 3.625000000 1.000000000 L "
         "3.625000000 0.750000000 Z\" fill=\"none\" stroke=\"#000000\" "
         "stroke-width=\"0.013888889\"")};
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); ++i)
    {
        const size_t length = strlen(records[i]);
        size_t at = SIZE_MAX;
        for (size_t k = 0; k + length <= svg.length; ++k)
        {
            if (!memcmp((const char *)svg.data + k, records[i], length))
            {
                CHECK(at == SIZE_MAX);
                at = k;
            }
        }
        /* In paint order, a shape's stroke right after its fill. */
        CHECK(at != SIZE_MAX && (!i || at > previous));
        previous = at;
    }
    CHECK(scene_occurrences(&svg, "fill=\"#b45028\"") == 1 &&
          scene_occurrences(&svg, "stroke=\"#000000\" stroke-width=\"0.027777778\"") == 1);
    litryn_vector_destroy(&svg);
    litryn_vector pdf;
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    /* Each stroke strokes its own path: three closed outlines, two paths and the boolean,
     * mitred to SVG's limit, and the line. */
    CHECK(scene_occurrences(&pdf, " w 0 J 0 j 4 M S\n") == 6 &&
          scene_occurrences(&pdf, " w 0 J 0 j S\n") == 1 && scene_occurrences(&pdf, "re f\n") == 1);
    litryn_vector_destroy(&pdf);
    CHECK(scene_pdf_checks(scene, proof_path, "shapes", 1, 0, 0));
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    puts("PASS drawn shapes: an ellipse's cubics, paths open and closed, a boolean with a hole, "
         "strokes after fills, a thin line, no paint");
    return true;
}

/* Lines (LANGUAGE_12 §5): dashes, caps, joins, alignment and arrowheads, and a named line. An
 * aligned stroke is drawn twice as wide in a clip, after a fill inside and before it outside; a
 * head is one more filled record of its stroke's source. tests/native_proof.py predicts the PDF
 * from these records. */
static bool native_proof_lines(litryn_font_opentype *fonts, const char *proof_path)
{
    static const char source[] =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\let(hairline:(paint:(r:30,g:60,b:90),width:0.25pt))\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\line(x:0.5in,y:0.5in,to:(x:1.5in,y:0in),stroke:(width:2pt,dash:[6pt,3pt],cap:round,"
        "end:arrow))\n"
        "  \\line(x:0.5in,y:0.75in,to:(x:1.5in,y:0.25in),stroke:(paint:(r:180,g:80,b:40),"
        "dash:[2pt],start:circle,end:triangle))\n"
        "  \\line(x:0.5in,y:1.25in,to:(x:0in,y:0.5in),stroke:(cap:square,start:bar))\n"
        "  \\line(x:0.75in,y:1.25in,to:(x:1in,y:0in),stroke:hairline)\n"
        "  \\rectangle(x:2.25in,y:0.5in,width:1in,height:0.75in,fill:(r:220,g:235,b:250),"
        "stroke:(paint:(r:30,g:60,b:90),width:4pt,join:round,align:inside,"
        "dash:[3pt,1pt,1pt,1pt]))\n"
        "  \\ellipse(x:2.25in,y:1.5in,width:1in,height:0.5in,fill:(r:180,g:80,b:40),"
        "stroke:(paint:(r:0,g:0,b:0),width:3pt,align:outside))\n"
        "  \\rectangle(x:0.5in,y:2in,width:0.75in,height:0.5in,stroke:(paint:(r:30,g:60,b:90),"
        "width:2pt,align:outside,join:bevel))\n"
        "  \\path(x:1.5in,y:2in,fill:(r:30,g:60,b:90),stroke:(paint:(r:0,g:0,b:0),width:2pt,"
        "align:outside)){\\to(x:0.5in,y:0in)\\to(x:0.25in,y:0.5in)\\close}\n"
        "  \\path(x:2.5in,y:2.75in,stroke:(paint:(r:180,g:80,b:40),start:arrow,end:arrow,"
        "join:bevel)){\\to(x:0.5in,y:0in)\\to(x:0.75in,y:-0.25in,via:(x:0.75in,y:0in))}\n"
        "  \\frame(f,x:0.5in,y:2.6in,width:1.9in,height:0.4in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        /* Text lines: an underline drawn as a line, two points wide and three below the
         * baseline in rust, and the face's own. */
        "\\story(s,through:[f]){\\block(composer:line){Lines "
        "\\format(underline:(paint:(r:180,g:80,b:40),width:2pt,offset:3pt)){under} "
        "\\underline{plain}.}}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                  &graph) == LITRYN_OK &&
          graph.result);
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 113,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector svg;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), 0, svg_limits(), &svg,
                                       &work) == LITRYN_OK);
    /* Eighteen records: nine strokes, three fills and six heads (kind 4). */
    CHECK(work.graphics == 18 && scene_occurrences(&svg, "data-graphic=") == 18);
    static const char *const records[] = {
        /* A round-capped dashed line, then its barbed head: the notch at the end (2in, 0.5in),
         * the tip three widths beyond, the back corners one behind and two to each side. */
        ("data-graphic=\"1 0 1 2147483648 2147483648 8589934592 2147483648 119304647 0 0 0\" "
         "d=\"M 0.500000000 0.500000000 L 2.000000000 0.500000000\" fill=\"none\" "
         "stroke=\"#000000\" stroke-width=\"0.027777778\" stroke-linecap=\"round\" "
         "stroke-dasharray=\"0.083333333 0.041666667\" data-ink=\"cmyk 0 0 0 1 black\" "
         "pointer-events=\"none\"/>"),
        ("data-graphic=\"1 0 4 8470629945 1908874354 8947848533 2386092942 0 0 0 0\" "
         "d=\"M 2.083333333 0.500000000 L 1.972222222 0.555555556 L 2.000000000 0.500000000 L "
         "1.972222222 0.444444444 Z\" fill=\"#000000\""),
        /* An odd dash pattern written twice; a circle at the start, a triangle at the end. */
        "stroke-dasharray=\"0.027777778 0.027777778\"",
        "data-graphic=\"1 1 4 2028179000 3101920824 2266788296 3340530120 0 180 80 40\"",
        "data-graphic=\"1 1 4 8570321029 4177285917 8825297351 4412648675 0 180 80 40\"",
        "stroke-linecap=\"square\"",
        /* The named hairline, 0.25pt in its paint. */
        ("data-graphic=\"1 3 1 3221225472 5368709120 7516192768 5368709120 14913081 30 60 90\""),
        /* Inside: the fill, the clip, then the stroke twice as wide. */
        "data-graphic=\"1 4 0 ",
        ("<clipPath id=\"litryn-clip-0_1\"><path d=\"M 2.250000000 0.500000000 L 3.250000000 "
         "0.500000000 L 3.250000000 1.250000000 L 2.250000000 1.250000000 Z\"/></clipPath>"),
        ("stroke-width=\"0.111111111\" stroke-linejoin=\"round\" "
         "stroke-dasharray=\"0.041666667 0.013888889 0.013888889 0.013888889\" "
         "clip-path=\"url(#litryn-clip-0_1)\""),
        /* Outside: the clip and the stroke, then the fill over it. */
        "<clipPath id=\"litryn-clip-0_2\"><path d=\"M 2.083333333 1.333333333 L ",
        "clip-rule=\"evenodd\"/></clipPath><path data-graphic=\"1 5 3 ", "data-graphic=\"1 5 2 ",
        "stroke-linejoin=\"bevel\" clip-path=\"url(#litryn-clip-0_3)\"", "data-graphic=\"1 7 3 ",
        "data-graphic=\"1 7 2 ",
        /* An open path's two heads after its stroke. */
        "data-graphic=\"1 8 3 ", "data-graphic=\"1 8 4 10558461268 ",
        "data-graphic=\"1 8 4 13864325106 ",
        /* The underline drawn as a line: exactly its 2pt width (119304647 units) about a centre
         * 3pt below the baseline, in its paint; the face's own after it, in the text's black. */
        ("data-rule=\"1 0 1 3916780886 11924103351 5546617516 12043407998\" d=\"M 0.911946615 "
         "2.776296658 L 1.291422526 2.776296658 L 1.291422526 2.804074436 L 0.911946615 "
         "2.804074436 Z\" pointer-events=\"none\" fill=\"#b45028\"/>"),
        ("data-rule=\"1 0 1 5725574487 11865266587 7156880728 11900219121\" d=\"M 1.333089193 "
         "2.762597657 L 1.666341146 2.762597657 L 1.666341146 2.770735678 L 1.333089193 "
         "2.770735678 Z\" pointer-events=\"none\"/>")};
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); ++i)
    {
        const size_t length = strlen(records[i]);
        size_t at = SIZE_MAX;
        for (size_t k = 0; k + length <= svg.length; ++k)
        {
            if (!memcmp((const char *)svg.data + k, records[i], length))
            {
                CHECK(at == SIZE_MAX);
                at = k;
            }
        }
        CHECK(at != SIZE_MAX && (!i || at > previous));
        previous = at;
    }
    litryn_vector_destroy(&svg);
    litryn_vector pdf;
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    /* Dashes at phase 0, caps and joins as PDF numbers them, one non-zero clip inside and three
     * even-odd clips outside. */
    CHECK(scene_occurrences(&pdf, " w 1 J 0 j [0.083333333 0.041666667] 0 d S\n") == 1 &&
          scene_occurrences(&pdf, " w 0 J 0 j [0.027777778 0.027777778] 0 d S\n") == 1 &&
          scene_occurrences(&pdf, " w 2 J 0 j S\n") == 1 &&
          scene_occurrences(&pdf, "0.111111111 w 0 J 1 j 4 M [") == 1 &&
          scene_occurrences(&pdf, " h W n\n") == 1 && scene_occurrences(&pdf, " h W* n\n") == 3 &&
          scene_occurrences(&pdf, " w 0 J 2 j 4 M S\n") == 2);
    litryn_vector_destroy(&pdf);
    CHECK(scene_pdf_checks(scene, proof_path, "lines", 1, 0, 0));
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    puts("PASS lines: dashes, caps, joins, inside and outside strokes, arrowheads, a named line, "
         "an underline drawn as a line");
    return true;
}

/* Corners and a frame's own paint (LANGUAGE_12 §5): rounded rectangles filled and stroked
 * (centred, inside and outside), one rounded by a record whose too-large corner is limited to half
 * the shorter side, a frame's fill and stroke behind its text, and a rounded clip.
 * tests/native_proof.py predicts the PDF from these records and rebuilds every rounded outline
 * from its box and radii. */
static bool native_proof_boxes(litryn_font_opentype *fonts, const char *proof_path)
{
    static const char source[] =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\rectangle(x:0.25in,y:0.25in,width:1.5in,height:1in,corner:0.25in,"
        "fill:(r:230,g:200,b:150),stroke:(paint:(r:180,g:80,b:40),width:2pt))\n"
        "  \\rectangle(x:2in,y:0.25in,width:1.5in,height:1in,corner:(top-left:0.5in,"
        "bottom-right:9in),fill:(r:220,g:235,b:250),stroke:(paint:(r:30,g:60,b:90),width:4pt,"
        "align:inside))\n"
        "  \\rectangle(x:0.25in,y:1.5in,width:0.75in,height:0.5in,corner:4pt,"
        "stroke:(paint:(r:180,g:80,b:40),width:2pt,align:outside))\n"
        "  \\frame(f,x:1.25in,y:1.5in,width:2.5in,height:1in,inset:6pt,fill:(r:240,g:235,b:220),"
        "stroke:(paint:(r:30,g:60,b:90),width:1.5pt),corner:8pt){Boxed text in a rounded "
        "frame.}\n"
        "  \\group(x:0.25in,y:2.2in,clip:\\rectangle(width:0.75in,height:0.6in,corner:0.2in)){\n"
        "    \\rectangle(x:0in,y:0in,width:2in,height:2in,fill:(r:30,g:60,b:90))\n"
        "  }\n"
        "}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                  &graph) == LITRYN_OK &&
          graph.result);
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 114,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector svg;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), 0, svg_limits(), &svg,
                                       &work) == LITRYN_OK);
    /* Eight records: two shapes' fills and strokes, the unfilled one's stroke, the frame's fill
     * and stroke, and the clipped rectangle. */
    CHECK(work.graphics == 8 && scene_occurrences(&svg, "data-graphic=") == 8);
    static const char *const records[] = {
        /* A centred stroke over its fill, both the same rounded outline. */
        ("data-graphic=\"1 0 2 1073741824 1073741824 7516192768 5368709120 0 230 200 150\" "
         "d=\"M 0.500000000 0.250000000 L 1.500000000 0.250000000 C "),
        "data-graphic=\"1 0 3 1073741824 1073741824 7516192768 5368709120 119304647 180 80 40\"",
        /* Inside: the fill, its clip, the stroke twice as wide; the bottom-right corner limited to
         * half the shorter side, 0.5in, so the right and bottom edges are its arc and the top-left
         * one's. */
        ("data-graphic=\"1 1 2 8589934592 1073741824 15032385536 5368709120 0 220 235 250\" "
         "d=\"M 2.500000000 0.250000000 L 3.500000000 0.250000000 L 3.500000000 0.750000000 C "),
        "<clipPath id=\"litryn-clip-0_1\"><path d=\"M 2.500000000 0.250000000 L 3.500000000 ",
        "stroke-width=\"0.111111111\" clip-path=\"url(#litryn-clip-0_1)\"",
        /* Outside, unfilled: its even-odd clip, then the stroke. */
        "clip-rule=\"evenodd\"/></clipPath><path data-graphic=\"1 2 3 ",
        /* The frame's own paint, a source of its own after the page's shapes: fill, then stroke,
         * then its text. */
        ("data-graphic=\"1 4 2 5368709120 6442450944 16106127360 10737418240 0 240 235 220\" "
         "d=\"M 1.361111111 1.500000000 L 3.638888889 1.500000000 C "),
        "data-graphic=\"1 4 3 5368709120 6442450944 16106127360 10737418240 89478485 30 60 90\"",
        /* The clip of a group: its rounded outline in the group's coordinates. */
        "<clipPath id=\"litryn-clip-0_3\"><path d=\"M 0.200000000 0.000000000 L 0.550000000 ",
        "data-graphic=\"1 3 0 "};
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); ++i)
    {
        const size_t length = strlen(records[i]);
        size_t at = SIZE_MAX;
        for (size_t k = 0; k + length <= svg.length; ++k)
        {
            if (!memcmp((const char *)svg.data + k, records[i], length))
            {
                CHECK(at == SIZE_MAX);
                at = k;
            }
        }
        if (at == SIZE_MAX || (i && at <= previous))
        {
            fprintf(stderr, "boxes record %zu: %s\n%.*s\n", i, records[i], (int)svg.length,
                    (const char *)svg.data);
        }
        CHECK(at != SIZE_MAX && (!i || at > previous));
        previous = at;
    }
    /* The frame's text paints after its stroke. */
    const char *bytes = svg.data;
    const char *stroke = strstr(bytes, "data-graphic=\"1 4 3 ");
    const char *glyphs = strstr(bytes, "data-draw=\"");
    CHECK(stroke && glyphs && glyphs > stroke);
    litryn_vector_destroy(&svg);
    litryn_vector pdf;
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    /* Every rounded outline is cubics, never `re`; one inside clip, two even-odd outside (the
     * stroke's room), and the group's rounded clip, non-zero. */
    CHECK(scene_occurrences(&pdf, " re f\n") == 1 && scene_occurrences(&pdf, " h W n\n") == 2 &&
          scene_occurrences(&pdf, " h W* n\n") == 1);
    litryn_vector_destroy(&pdf);
    CHECK(scene_pdf_checks(scene, proof_path, "boxes", 1, 0, 0));
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    puts("PASS boxes: rounded rectangles filled and stroked, a frame's own fill and stroke behind "
         "its text, a rounded clip");
    return true;
}

/* The first page's SVG of a source, painted through a native publication. */
static bool edges_page_svg(litryn_font_opentype *fonts, const char *source, litryn_vector *svg,
                           litryn_native_publication **kept, litryn_publishing **graph_out,
                           fixture *f)
{
    CHECK(create(f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build(litryn_allocator_system(), f->source, source_id, f->authored,
                                  &graph) == LITRYN_OK &&
          graph.result);
    litryn_native_publication_request q = {
        .document = document_request(f),
        .syntax = f->syntax,
        .fonts = fonts,
        .publication = 115,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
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
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg_page(litryn_native_publication_scene(publication),
                                       litryn_allocator_system(), 0, svg_limits(), svg,
                                       &work) == LITRYN_OK);
    *kept = publication;
    *graph_out = graph.result;
    return true;
}

/* A box's stroke by edge (LANGUAGE_12 §5, §12): runs of neighbouring edges that paint alike drawn
 * as one open outline each along the edges' own lines (moved half a width when aligned), a run
 * wrapping past the left edge to the top, a dashed edge on its own, four alike painted exactly as
 * the box stroked by that line, and a frame ruled above and below its text. tests/native_proof.py
 * rebuilds every edge's run from its box and lines. */
static bool native_proof_edges(litryn_font_opentype *fonts, const char *proof_path)
{
#define EDGE_RUST "(paint:(r:180,g:80,b:40),width:4pt,align:inside)"
#define EDGE_ROUND "(paint:(r:180,g:80,b:40),width:2pt,align:outside,join:round)"
#define EDGE_FOUR "(paint:(r:30,g:60,b:90),width:1.5pt,align:inside)"
    static const char source[] =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\rectangle(x:0.25in,y:0.25in,width:1.5in,height:1in,fill:(r:230,g:200,b:150),"
        "stroke:(top:(paint:(r:30,g:60,b:90),width:2pt),bottom:(paint:(r:30,g:60,b:90),"
        "width:0.5pt)))\n"
        "  \\rectangle(x:2in,y:0.25in,width:1.5in,height:1in,stroke:(top:" EDGE_RUST
        ",right:" EDGE_RUST ",bottom:" EDGE_RUST ",left:(paint:(r:30,g:60,b:90),dash:[3pt,2pt])))\n"
        "  \\rectangle(x:0.25in,y:1.5in,width:0.75in,height:0.5in,fill:(r:220,g:235,b:250),"
        "stroke:(left:" EDGE_ROUND ",top:" EDGE_ROUND
        ",right:(paint:(r:30,g:60,b:90),cap:square)))\n"
        "  \\rectangle(x:1.25in,y:1.5in,width:0.5in,height:0.5in,stroke:(top:" EDGE_FOUR
        ",right:" EDGE_FOUR ",bottom:" EDGE_FOUR ",left:" EDGE_FOUR "))\n"
        "  \\frame(f,x:2in,y:1.5in,width:1.75in,height:1in,inset:6pt,stroke:(top:"
        "(paint:(r:30,g:60,b:90),width:1.5pt),bottom:(paint:(r:30,g:60,b:90),width:1.5pt))){"
        "A pull quote, ruled above and below.}\n"
        "}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    /* Eleven records: the first box's fill and two rules; the second's run of three edges and its
     * dashed left; the third's fill, its right, then the run from its left round to its top; the
     * fourth's stroke as one line, with its clip; the frame's two rules. */
    CHECK(scene_occurrences(&svg, "data-graphic=") == 11);
    static const char *const records[] = {
        "data-graphic=\"1 0 0 1073741824 1073741824 7516192768 5368709120 0 230 200 150\"",
        /* The top, centred on the box's edge; then the bottom. */
        ("data-graphic=\"1 0 3 1073741824 1073741824 7516192768 5368709120 119304647 30 60 90\" "
         "d=\"M 0.250000000 0.250000000 L 1.750000000 0.250000000\""),
        ("data-graphic=\"1 0 3 1073741824 1073741824 7516192768 5368709120 29826162 30 60 90\" "
         "d=\"M 1.750000000 1.250000000 L 0.250000000 1.250000000\""),
        /* Inside, 4pt: each line 2pt into the box, meeting at the right's corners. */
        ("data-graphic=\"1 1 3 8589934592 1073741824 15032385536 5368709120 238609294 180 80 40\" "
         "d=\"M 2.000000000 0.277777778 L 3.472222222 0.277777778 L 3.472222222 1.222222222 L "
         "2.000000000 1.222222222\" fill=\"none\" stroke=\"#b45028\" stroke-width=\"0.055555556\" "
         "pointer-events"),
        ("d=\"M 2.000000000 1.250000000 L 2.000000000 0.250000000\" fill=\"none\" "
         "stroke=\"#1e3c5a\" stroke-width=\"0.013888889\" stroke-dasharray=\"0.041666667 "
         "0.027777778\""),
        "data-graphic=\"1 2 0 ",
        ("d=\"M 1.000000000 1.500000000 L 1.000000000 2.000000000\" fill=\"none\" "
         "stroke=\"#1e3c5a\" stroke-width=\"0.013888889\" stroke-linecap=\"square\""),
        /* Outside, 2pt, round joins: from the left's bottom up to its corner, along the top. */
        ("d=\"M 0.236111111 2.000000000 L 0.236111111 1.486111111 L 1.000000000 1.486111111\" "
         "fill=\"none\" stroke=\"#b45028\" stroke-width=\"0.027777778\" "
         "stroke-linejoin=\"round\""),
        /* Four alike: the box's own stroke, twice as wide and clipped inside. */
        "<clipPath id=\"litryn-clip-0_1\"><path d=\"M 1.250000000 1.500000000 L 1.750000000 ",
        "stroke-width=\"0.041666667\" clip-path=\"url(#litryn-clip-0_1)\"",
        "d=\"M 2.000000000 1.500000000 L 3.750000000 1.500000000\"",
        "d=\"M 3.750000000 2.500000000 L 2.000000000 2.500000000\""};
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); ++i)
    {
        const size_t length = strlen(records[i]);
        size_t at = SIZE_MAX;
        for (size_t k = 0; k + length <= svg.length; ++k)
        {
            if (!memcmp((const char *)svg.data + k, records[i], length))
            {
                CHECK(at == SIZE_MAX);
                at = k;
            }
        }
        if (at == SIZE_MAX || (i && at <= previous))
        {
            fprintf(stderr, "edges record %zu: %s\n%.*s\n", i, records[i], (int)svg.length,
                    (const char *)svg.data);
        }
        CHECK(at != SIZE_MAX && (!i || at > previous));
        previous = at;
    }
    /* The frame's rules paint before its text. */
    const char *bytes = svg.data;
    const char *rule = strstr(bytes, "d=\"M 3.750000000 2.500000000");
    const char *glyphs = strstr(bytes, "data-draw=\"");
    CHECK(rule && glyphs && glyphs > rule);
    litryn_vector_destroy(&svg);
    CHECK(scene_pdf_checks(scene, proof_path, "edges", 1, 0, 0));
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);

    /* Four edges alike paint exactly what the box stroked by that line paints. */
    static const char *const pair[] = {
        "\\page(p,width:2in,height:2in,bleed:0in){\\rectangle(x:0.5in,y:0.5in,width:1in,"
        "height:1in,fill:(r:1,g:2,b:3),stroke:(top:" EDGE_FOUR ",right:" EDGE_FOUR
        ",bottom:" EDGE_FOUR ",left:" EDGE_FOUR "))}\n",
        "\\page(p,width:2in,height:2in,bleed:0in){\\rectangle(x:0.5in,y:0.5in,width:1in,"
        "height:1in,fill:(r:1,g:2,b:3),stroke:" EDGE_FOUR ")}\n"};
    litryn_vector painted[2];
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(edges_page_svg(fonts, pair[i], &painted[i], &publication, &graph, &f));
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
    CHECK(painted[0].length == painted[1].length &&
          !memcmp(painted[0].data, painted[1].data, painted[0].length) &&
          scene_occurrences(&painted[0], "data-graphic=") == 2);
    litryn_vector_destroy(&painted[0]);
    litryn_vector_destroy(&painted[1]);
#undef EDGE_RUST
#undef EDGE_ROUND
#undef EDGE_FOUR
    puts("PASS edges: runs of alike edges along their own lines, a wrapping run, a dashed edge, "
         "four alike as one stroke, a frame ruled above and below");
    return true;
}

/* Edges on rounded boxes (LANGUAGE_12 §5, §12): an edge's line runs along each rounded corner's
 * arc, about the corner's centre, its radius less the line's shift into the box; a run turns whole
 * arcs and ends at an arc's middle, on the corner's diagonal, where a run of another edge starts;
 * a line shifted past its corner's radius meets the diagonal instead. Four alike are the rounded
 * box's own stroke. tests/native_proof.py rebuilds every run from its box, radii and lines. */
static bool native_proof_rounded_edges(litryn_font_opentype *fonts, const char *proof_path)
{
#define EDGE_RUST "(paint:(r:180,g:80,b:40),width:4pt,align:inside)"
#define EDGE_ROUND "(paint:(r:180,g:80,b:40),width:2pt,align:outside,join:round)"
#define EDGE_FOUR "(paint:(r:30,g:60,b:90),width:1.5pt,align:inside)"
    static const char source[] =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\rectangle(x:0.25in,y:0.25in,width:1.5in,height:1in,corner:18pt,"
        "fill:(r:230,g:200,b:150),stroke:(top:(paint:(r:30,g:60,b:90),width:2pt),"
        "bottom:(paint:(r:30,g:60,b:90),width:0.5pt)))\n"
        "  \\rectangle(x:2in,y:0.25in,width:1.5in,height:1in,corner:(top-left:12pt,"
        "bottom-right:18pt,bottom-left:6pt),stroke:(top:" EDGE_RUST ",right:" EDGE_RUST
        ",bottom:" EDGE_RUST ",left:(paint:(r:30,g:60,b:90),dash:[3pt,2pt])))\n"
        "  \\rectangle(x:0.25in,y:1.5in,width:0.75in,height:0.5in,corner:3pt,"
        "fill:(r:220,g:235,b:250),stroke:(left:" EDGE_ROUND ",top:" EDGE_ROUND
        ",right:(paint:(r:30,g:60,b:90),width:8pt,align:inside,cap:square)))\n"
        "  \\rectangle(x:1.25in,y:1.5in,width:0.5in,height:0.5in,corner:6pt,stroke:(top:" EDGE_FOUR
        ",right:" EDGE_FOUR ",bottom:" EDGE_FOUR ",left:" EDGE_FOUR "))\n"
        "  \\frame(f,x:2in,y:1.5in,width:1.75in,height:1in,inset:6pt,corner:9pt,stroke:(top:"
        "(paint:(r:30,g:60,b:90),width:1.5pt),bottom:(paint:(r:30,g:60,b:90),width:1.5pt))){"
        "A pull quote, ruled above and below.}\n"
        "}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    /* Eleven records, as on square boxes: the first box's fill and two rules; the second's run of
     * three edges and its dashed left; the third's fill, its right, then the run from its left
     * round to its top; the fourth's stroke as one rounded line; the frame's two rules. */
    CHECK(scene_occurrences(&svg, "data-graphic=") == 11);
    static const char *const records[] = {
        /* The top, centred: from the top-left arc's middle, its second half, along, and the
         * top-right arc's first half; 18pt is a quarter inch. */
        "d=\"M 0.323223304 0.323223304 C ",
        /* Inside, 4pt, 2pt in: the top-left arc's second half on a 10pt radius; the top-right
         * corner square; the bottom-right arc whole on 16pt; the bottom-left's first half on 4pt.
         */
        "stroke=\"#b45028\" stroke-width=\"0.055555556\"",
        /* The dashed left, centred: the bottom-left arc's second half on 6pt, up, the top-left's
         * first half on 12pt. */
        "stroke-dasharray=\"0.041666667 0.027777778\"",
        /* Inside, 8pt on a 3pt corner: its line meets the diagonals, 4pt in, square caps. */
        ("d=\"M 0.944444444 1.555555556 L 0.944444444 1.944444444\" fill=\"none\" "
         "stroke=\"#1e3c5a\" stroke-width=\"0.111111111\" stroke-linecap=\"square\""),
        /* The rounded box's own stroke, twice as wide and clipped inside. */
        "stroke-width=\"0.041666667\" clip-path=\"url(#litryn-clip-0_"};
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); ++i)
    {
        const char *found = strstr((const char *)svg.data + (i ? previous : 0), records[i]);
        if (!found)
        {
            fprintf(stderr, "rounded edges record %zu: %s\n%.*s\n", i, records[i], (int)svg.length,
                    (const char *)svg.data);
        }
        CHECK(found);
        previous = (size_t)(found - (const char *)svg.data);
    }
    litryn_vector_destroy(&svg);
    CHECK(scene_pdf_checks(scene, proof_path, "rounded-edges", 1, 0, 0));
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);

    /* Four edges alike on a rounded box paint exactly what the box stroked by that line paints. */
    static const char *const pair[] = {
        "\\page(p,width:2in,height:2in,bleed:0in){\\rectangle(x:0.5in,y:0.5in,width:1in,"
        "height:1in,corner:(top-left:6pt,bottom-right:30pt),fill:(r:1,g:2,b:3),stroke:("
        "top:" EDGE_FOUR ",right:" EDGE_FOUR ",bottom:" EDGE_FOUR ",left:" EDGE_FOUR "))}\n",
        "\\page(p,width:2in,height:2in,bleed:0in){\\rectangle(x:0.5in,y:0.5in,width:1in,"
        "height:1in,corner:(top-left:6pt,bottom-right:30pt),fill:(r:1,g:2,b:3),stroke:" EDGE_FOUR
        ")}\n"};
    litryn_vector painted[2];
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(edges_page_svg(fonts, pair[i], &painted[i], &publication, &graph, &f));
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
    CHECK(painted[0].length == painted[1].length &&
          !memcmp(painted[0].data, painted[1].data, painted[0].length) &&
          scene_occurrences(&painted[0], "data-graphic=") == 2);
    litryn_vector_destroy(&painted[0]);
    litryn_vector_destroy(&painted[1]);
#undef EDGE_RUST
#undef EDGE_ROUND
#undef EDGE_FOUR
    puts("PASS rounded edges: edges along their corners' arcs, runs meeting at an arc's middle, a "
         "line past its radius at the diagonal, four alike as the rounded box's stroke");
    return true;
}

/* A paragraph box stroked by edge beside rounded corners (LANGUAGE_12 §6), broken between two
 * frames: its first part's top edge turns its rounded corners to their middles, its second part's
 * bottom edge likewise; neither draws the edge where it breaks, and its corners there are square.
 * Lines are exactly 18pt. */
static bool native_rounded_paragraph_edges(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,objective:fit-first,align:start)\n"
        "\\document(style:basic)\n"
        "\\style(boxed,stroke:(top:(paint:(r:180,g:80,b:40),width:2pt),bottom:(paint:(r:180,g:80,"
        "b:40),width:2pt)),corner:0.125in)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.25in,y:0.25in,width:1.75in,height:0.5in,inset:0in)\n"
        "  \\frame(b,x:2.25in,y:0.25in,width:1.5in,height:1in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a,b]){\\block(boxed){One\n\nTwo\n\nThree}}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    static const char *const records[] = {
        /* Frame a: the top edge from the top-left arc's middle round to the top-right's. */
        "d=\"M 0.286611652 0.286611652 C 0.309232203 0.263991101 0.340482203 0.250000000 ",
        /* Frame b, one line deep: the bottom edge from the bottom-right arc's middle. */
        "d=\"M 3.713388348 0.463388348 C "};
    const bool counted = scene_occurrences(&svg, "data-graphic=") == 2;
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); ++i)
    {
        const char *found = strstr((const char *)svg.data + previous, records[i]);
        if (!found || !counted)
        {
            fprintf(stderr, "rounded paragraph edges %zu: %s\n%.*s\n", i, records[i],
                    (int)svg.length, (const char *)svg.data);
        }
        CHECK(found && counted);
        previous = (size_t)(found - (const char *)svg.data);
    }
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    puts("PASS rounded paragraph edges: a box broken between frames, each part's edge round its "
         "closed corners");
    return true;
}

/* A frame's own paint in an artwork (LANGUAGE_12 §5): painted where the frame stands among the
 * artwork's leaves, in the box each use resolves (an input's width, a decoration's `area:`), its
 * text after the artwork's leaves; a `\body` frame of a use without a body paints its box. */
static bool native_artwork_boxes(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
        "\\document(style: basic)\n"
        "\\artwork(tag, inputs: (w: 1in)){\n"
        "  \\rectangle(x:0in,y:0in,width:0.25in,height:0.25in,fill:(r:200,g:0,b:0))\n"
        "  \\frame(x:0.25in,y:0.25in,width:w,height:0.5in,fill:(r:0,g:200,b:0),corner:4pt){"
        "\\body}\n"
        "  \\rectangle(x:0in,y:0.5in,width:0.25in,height:0.25in,fill:(r:0,g:0,b:200))\n"
        "}\n"
        "\\artwork(band){\\frame(area: margins, stroke:(paint:(r:9,g:9,b:9),width:2pt)){Folio}}\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\tag(x:0.5in,y:0.25in){First}\n"
        "  \\tag(x:2in,y:1.5in,w:1.5in)\n"
        "}\n"
        "\\paginate(report,width:4in,height:3in,margin:0.5in,decorations:[band]){Body text.}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                  &graph) == LITRYN_OK &&
          graph.result);
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 115,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    /* Page 1: each use in its own translation; the frame's fill (green) between the leaves, in
     * the artwork's coordinates, 1in wide by default and 1.5in where the use gives `w`; the
     * first use's text after its leaves; the second has no body and no text, yet its box paints.
     * Page 2: the decoration's frame on the paginate's margins, its stroke before its text. */
    static const char *const pages[2][10] = {
        {"<g data-scope=\"1\" transform=\"matrix(1.000000000 0.000000000 0.000000000 1.000000000 "
         "0.500000000 0.250000000)\">",
         "data-graphic=\"1 2 0 0 0 1073741824 1073741824 0 200 0 0\"",
         "data-graphic=\"1 3 2 1073741824 1073741824 5368709120 3221225472 0 0 200 0\" d=\"M ",
         "data-graphic=\"1 4 0 0 2147483648 1073741824 3221225472 0 0 0 200\"", "data-draw=\"",
         "</g><g data-scope=\"1\" transform=\"matrix(1.000000000 0.000000000 0.000000000 "
         "1.000000000 2.000000000 1.500000000)\">",
         "data-graphic=\"1 5 0 ",
         "data-graphic=\"1 6 2 1073741824 1073741824 7516192768 3221225472 0 0 200 0\"",
         "data-graphic=\"1 7 0 ", "</g>"},
        {"data-graphic=\"1 8 3 2147483648 2147483648 15032385536 10737418240 119304647 9 9 9\"",
         "data-draw=\""}};
    for (size_t page = 0; page < 2; ++page)
    {
        litryn_vector svg;
        litryn_text_svg_work work;
        CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), page, svg_limits(),
                                           &svg, &work) == LITRYN_OK);
        CHECK(work.graphics == (page ? 1u : 6u));
        const char *bytes = svg.data;
        size_t from = 0;
        for (size_t i = 0; i < 10 && pages[page][i]; ++i)
        {
            const size_t length = strlen(pages[page][i]);
            size_t at = from;
            while (at + length <= svg.length && memcmp(bytes + at, pages[page][i], length))
            {
                ++at;
            }
            if (at + length > svg.length)
            {
                fprintf(stderr, "artwork boxes page %zu record %zu: %s\n%.*s\n", page, i,
                        pages[page][i], (int)svg.length, bytes);
            }
            CHECK(at + length <= svg.length);
            from = at + length;
        }
        /* The second use draws no text. */
        CHECK(page || scene_occurrences(&svg, "data-draw=") == 5);
        litryn_vector_destroy(&svg);
    }
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    puts("PASS artwork boxes: a frame's own paint among an artwork's leaves, in each use's box");
    return true;
}

/* Concatenated data-draw tuples in paint order; equal sequences mean equal glyphs. */
static bool scene_draws(const litryn_vector *svg, litryn_vector *out)
{
    static const char marker[] = "data-draw=\"";
    const char *bytes = svg->data;
    for (size_t i = 0; i + sizeof(marker) - 1 <= svg->length; ++i)
    {
        if (memcmp(bytes + i, marker, sizeof(marker) - 1))
            continue;
        size_t end = i + sizeof(marker) - 1;
        while (end < svg->length && bytes[end] != '"')
            ++end;
        CHECK(end < svg->length);
        CHECK(litryn_vector_append(out, bytes + i, end - i + 1) == LITRYN_OK);
        i = end;
    }
    return out->length != 0;
}

/* A strike that wraps across two lines paints one stroke per line. Glyph draws
 * equal the unstruck text, and PDF fills follow the SVG strokes. */
static bool native_proof_strike(litryn_font_opentype *fonts, const char *proof_path)
{
    litryn_vector draws[2] = {{0}, {0}};
    litryn_vector svgs[2] = {{0}, {0}};
    for (size_t i = 0; i < 2; ++i)
        CHECK(litryn_vector_init(&draws[i], litryn_allocator_system(), 1, 1) == LITRYN_OK);
    size_t fills[2] = {0, 0};
    for (size_t struck = 0; struck < 2; ++struck)
    {
        char source[1024];
        const int n = snprintf(
            source, sizeof(source),
            "\\style(basic, font-family:\"Tinos\",font-size:12pt, "
            "objective:fit-first,align:start)\n"
            "\\document(style: basic)\n"
            "\\page(p,width:4in,height:3in,bleed:0in){\n"
            "  "
            "\\frame(f,x:0.5in,y:0.5in,width:1.5in,height:2in,inset:0in,gutter:0in,columns:1)\n"
            "}\n"
            "\\story(s,through:[f]){\\block(composer:line){Keep %sstruck words across the "
            "line%s end.}}\n"
            "\n",
            struck ? "\\strike{" : "", struck ? "}" : "");
        CHECK(n > 0 && (size_t)n < sizeof(source));
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                      &graph) == LITRYN_OK &&
              graph.result);
        litryn_native_publication_request q = {
            .document = document_request(&f),
            .syntax = f.syntax,
            .fonts = fonts,
            .publication = 111,
            .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
            .capture = litryn_native_capture_default_limits(),
            .scene = scene_limits(),
            .storage_bytes = 256 * 1024 * 1024};
        q.document.document.publishing = graph.result;
        litryn_native_publication *publication = NULL;
        litryn_native_publication_report report;
        CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication,
                                               &report) == LITRYN_OK);
        const litryn_native_scene *scene = litryn_native_publication_scene(publication);
        litryn_text_svg_work work;
        CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), 0, svg_limits(),
                                           &svgs[struck], &work) == LITRYN_OK);
        CHECK(work.rules == (struck ? 2u : 0u) &&
              scene_occurrences(&svgs[struck], "<path data-rule=\"1 ") == work.rules);
        CHECK(scene_draws(&svgs[struck], &draws[struck]));
        litryn_vector pdf;
        CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf,
                                      &work) == LITRYN_OK);
        fills[struck] = scene_occurrences(&pdf, "re f\n");
        CHECK(work.rules == fills[struck]);
        litryn_vector_destroy(&pdf);
        if (struck)
            CHECK(scene_pdf_checks(scene, proof_path, "strike", 1, 0, 0));
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    CHECK(fills[0] == 0 && fills[1] == 2);
    CHECK(draws[0].length == draws[1].length &&
          !memcmp(draws[0].data, draws[1].data, draws[0].length));
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_vector_destroy(&draws[i]);
        litryn_vector_destroy(&svgs[i]);
    }
    puts("PASS strike: wrapped stroke per line, unchanged glyph draws, SVG/PDF parity");
    return true;
}

/* The page box by edge (LANGUAGE_12 §7): bleed per edge, the document's slug beyond it (the
 * media reaching the farther of the two on each edge) and the paper's colour, which only the
 * editor's fragment paints (§5). */
static bool native_page_box(litryn_font_opentype *fonts)
{
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
        "\\let(cream: (r: 250, g: 244, b: 230))\n"
        "\\document(style: basic, paper: cream, slug: (top: 1in/4, bottom: 1in/16))\n"
        "\\page(p,width:6in,height:8in,bleed:(top:1in/8,right:1in/4,bottom:1in/8,left:0in)){\n"
        "  \\rectangle(area: bleed, fill: paper)\n"
        "  \\frame(f,x:1in,y:1in,width:4in,height:5in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(composer:line){Box}}\n"
        "\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                  &graph) == LITRYN_OK &&
          graph.result);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK && view.paper_set &&
          view.paper_rgb == 0xfaf4e6u);
    /* The rectangle is the bleed box, exactly: x = -left, width = trim + left + right. */
    CHECK(view.graphic_count == 1 && view.graphics[0].lengths[0].absolute.numerator == 0 &&
          view.graphics[0].lengths[1].absolute.numerator == 1 &&
          view.graphics[0].lengths[1].absolute.negative &&
          view.graphics[0].lengths[1].absolute.denominator == 8 &&
          view.graphics[0].lengths[2].absolute.numerator == 25 &&
          view.graphics[0].lengths[2].absolute.denominator == 4 &&
          view.graphics[0].lengths[3].absolute.numerator == 33 &&
          view.graphics[0].lengths[3].absolute.denominator == 4 && view.graphics[0].rgb[0] == 250 &&
          view.graphics[0].rgb[2] == 230);
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 110,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector svg, page = {0}, pdf = {0};
    litryn_text_svg_work work = {0};
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) ==
          LITRYN_OK);
    /* The preview's paper, and the paint `paper` previewed in its colour. */
    CHECK(scene_occurrences(&svg, "<rect class=\"paper\"") == 1);
    CHECK(scene_occurrences(&svg, "fill=\"#faf4e6\" pointer-events") == 1);
    CHECK(scene_occurrences(&svg, "fill=\"white\"") == 0);
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    /* Media and crop: the farther of bleed and slug by edge; bleed alone; trim. y up. */
    CHECK(scene_occurrences(
              &pdf, "/MediaBox [0.000000000 -9.000000000 450.000000000 594.000000000 ] /CropBox "
                    "[0.000000000 -9.000000000 450.000000000 594.000000000 ] /BleedBox "
                    "[0.000000000 -9.000000000 450.000000000 585.000000000 ] /TrimBox [0.000000000 "
                    "0.000000000 432.000000000 576.000000000 ]") == 1);
    /* Output never paints the paper: no page backdrop in its colour. */
    CHECK(scene_occurrences(&pdf, "0.980392157 0.956862745 0.901960784 rg") == 0);
    CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), 0, svg_limits(), &page,
                                       &work) == LITRYN_OK);
    CHECK(scene_occurrences(&page,
                            "viewBox=\"0.000000000 -0.250000000 6.250000000 8.375000000\"") == 1);
    CHECK(scene_occurrences(&page, "#faf4e6\" pointer-events") == 0);
    litryn_vector_destroy(&page);
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    puts("native page box: bleed and slug by edge, the paper previewed and never output");
    return true;
}

/* A source's PDF as a compilation makes it: sized when a frame grows or a paginate continues,
 * then composed on its resolved graph; *frame is that graph's frame `id`, *sized whether it was. */
static bool grown_pdf(litryn_font_opentype *fonts, const char *source, const char *id,
                      litryn_vector *pdf, litryn_publishing_frame *frame, bool *sized)
{
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report minimum = {0};
    CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                  &minimum) == LITRYN_OK &&
          minimum.outcome == LITRYN_PUBLISHING_READY);
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 124,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = minimum.result;
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(minimum.result, &view) == LITRYN_OK);
    litryn_publishing *graph = minimum.result;
    litryn_native_flow_report flow = {.failed = SIZE_MAX};
    *sized = view.grown_count || view.sequence_count;
    if (*sized)
    {
        CHECK(litryn_native_publication_flow(litryn_allocator_system(), &q, &flow) == LITRYN_OK &&
              flow.outcome == LITRYN_NATIVE_FLOW_READY && flow.grown_count == view.grown_count);
        const litryn_publishing_occurrences at = {.counts = flow.counts,
                                                  .count = flow.count,
                                                  .after = flow.after,
                                                  .after_count = flow.after_count,
                                                  .marks = flow.marks.marks,
                                                  .mark_count = flow.marks.count,
                                                  .grown = flow.grown,
                                                  .grown_count = flow.grown_count};
        litryn_publishing_report resolved = {0};
        CHECK(litryn_publishing_build_resolved(litryn_allocator_system(), f.source, source_id,
                                               f.authored, &at, &resolved) == LITRYN_OK &&
              resolved.outcome == LITRYN_PUBLISHING_READY);
        graph = resolved.result;
        q.document.document.publishing = graph;
    }
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    CHECK(litryn_publishing_get(graph, &view) == LITRYN_OK);
    if (*sized)
    {
        CHECK(litryn_native_publication_flow_check(publication, &view, &flow) == LITRYN_OK &&
              litryn_native_publication_flow_exact(publication, &view, &flow));
    }
    bool found = false;
    for (size_t i = 0; i < view.frame_count; ++i)
    {
        if (!strcmp(view.frames[i].id, id))
        {
            *frame = view.frames[i];
            found = true;
        }
    }
    CHECK(found);
    litryn_text_svg_work work = {0};
    *pdf = (litryn_vector){0};
    CHECK(litryn_native_scene_pdf(litryn_native_publication_scene(publication),
                                  litryn_allocator_system(), svg_limits(), pdf,
                                  &work) == LITRYN_OK);
    litryn_native_publication_destroy(publication);
    if (graph != minimum.result)
    {
        litryn_publishing_destroy(graph);
    }
    litryn_publishing_destroy(minimum.result);
    litryn_native_flow_report_release(&flow);
    destroy(&f);
    return true;
}

static litryn_quantity_length grown_sum(litryn_quantity_length a, litryn_quantity_length b,
                                        bool *ok)
{
    litryn_quantity out = {0};
    litryn_quantity_outcome outcome = LITRYN_QUANTITY_INVALID_VALUE;
    *ok = litryn_quantity_binary((litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = a},
                                 (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = b},
                                 LITRYN_AUTHORED_OPERATOR_ADD, &outcome, &out) == LITRYN_OK &&
          outcome == LITRYN_QUANTITY_EVALUATED;
    return out.as.length;
}

/* An exact length as source writes it: `Nin / D`. */
static void grown_length(char *out, size_t size, litryn_quantity_length length)
{
    snprintf(out, size, "%s%lluin / %llu", length.absolute.negative ? "-" : "",
             (unsigned long long)length.absolute.numerator,
             (unsigned long long)length.absolute.denominator);
}

/* Auto-size (`grow`, LANGUAGE_12 §5; STATUS "Frame alignment and growth"): an omitted height fits
 * its frame to its text. The oracle: the derived height (and with `grow: up` the derived top)
 * written as the frame's own `height:` (and `y:`) composes the same PDF, byte for byte, and a
 * hundredth of an inch more does not; `up` keeps its bottom edge where `y` puts it. */
static bool native_grown_frames(litryn_font_opentype *fonts)
{
#define GROWN_TEXT \
    "The harbour office posts the week's tides on its door every Monday, and the boats that " \
    "leave before dawn read them by lamplight."
    /* Where the frame stands: on a page, in a turned group, in a spread, on a page written in a
     * paginate's text. */
    static const char *const places[][2] = {
        {"\\page(p,width:6in,height:8in){\n", "\n}\n"},
        {"\\page(p,width:6in,height:8in){\\group(x:1in,y:1in,rotation:90deg){", "}}\n"},
        {"\\spread{\\page(p,width:6in,height:8in){", "}\n\\page(q,width:6in,height:8in)}\n"},
        {"\\paginate(t,width:6in,height:8in){Before.\n\n\\page(p,width:6in,height:8in){",
         "}\n\nAfter.}\n"},
    };

    static const struct
    {
        const char *options, *text;
        size_t place;
        int bottom; /* grow: up's y in hundredths of an inch, or 0 */
    } cases[] = {
        /* Down from y, with insets in millimetres, a fill, a second paragraph. */
        {"x:18mm,y:20mm,width:60mm,inset:3mm,fill:(r:200,g:220,b:240)",
         "{" GROWN_TEXT "\n\nA second paragraph.}", 0, 0},
        /* Up from y as its bottom edge. */
        {"x:1in,y:5.9in,width:60mm,inset:2mm,grow:up,stroke:(r:0,g:0,b:0)", "{" GROWN_TEXT "}", 0,
         590},
        /* Aligned to the bottom, its first baseline at its capitals: no room to move. */
        {"x:1in,y:1in,width:2in,inset:0.1in,vertical-align:bottom,first-baseline:cap-height",
         "{" GROWN_TEXT "}", 0, 0},
        /* A footnote: its area and gap at the foot of the grown text. */
        {"x:1in,y:1in,width:3in,inset:0.125in",
         "{Tides\\footnote{Read at the bar.} " GROWN_TEXT "}", 0, 0},
        /* Up from y on the baseline grid: its lines on the grid from its derived top. */
        {"x:1in,y:7in,width:2in,inset:0.1in,grow:up",
         "{\\block(g){" GROWN_TEXT "}\n\n\\block(g){On the grid.}}", 0, 700},
        /* In a turned group, in a spread, on a page in a paginate's text; up in a group. */
        {"x:0in,y:0in,width:2in,inset:0.1in,fill:(r:200,g:220,b:240)", "{" GROWN_TEXT "}", 1, 0},
        {"x:0in,y:3in,width:2in,inset:0.1in,grow:up", "{" GROWN_TEXT "}", 1, 300},
        {"x:1in,y:1in,width:2in,inset:0.1in,fill:(r:200,g:220,b:240)", "{" GROWN_TEXT "}", 2, 0},
        {"x:1in,y:1in,width:2in,inset:0.1in,fill:(r:200,g:220,b:240)", "{" GROWN_TEXT "}", 3, 0},
    };

    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k)
    {
        const char *grid = k == 4 ? ",baseline-grid:12pt" : "";
        /* The document holding `\frame(a,OPTIONS)TEXT` where its case places it. */
#define GROWN_SOURCE(out, ...) \
    do \
    { \
        char frame[1024], body[1536]; \
        CHECK(snprintf(frame, sizeof(frame), __VA_ARGS__) > 0); \
        CHECK(snprintf(body, sizeof(body), "%s%s%s", places[cases[k].place][0], frame, \
                       places[cases[k].place][1]) > 0); \
        CHECK(snprintf(out, sizeof(out), \
                       "\\style(b,font-family:\"Tinos\",font-size:10pt,leading:13pt)\n" \
                       "\\style(g,baseline-grid-align:true)\n\\document(style:b%s)\n%s", \
                       grid, body) > 0); \
    } while (0)
        char grown[2048], written[2048];
        GROWN_SOURCE(grown, "\\frame(a,%s)%s", cases[k].options, cases[k].text);
        litryn_vector a, b;
        litryn_publishing_frame fa, fb;
        bool sized = false;
        if (!grown_pdf(fonts, grown, "a", &a, &fa, &sized))
        {
            fprintf(stderr, "grown case %zu:\n%s\n", k, grown);
        }
        CHECK(sized && fa.grow && fa.grow_measured && fa.grown == 0);
        /* The same frame with its derived box written: no growing, and no sizing but a
         * paginate's. */
        char height[128], top[128], options[1024];
        grown_length(height, sizeof(height), fa.lengths[LITRYN_PUBLISHING_HEIGHT]);
        grown_length(top, sizeof(top), fa.lengths[LITRYN_PUBLISHING_Y]);
        const bool up = fa.grow == LITRYN_PUBLISHING_GROW_UP;
        CHECK(up == (cases[k].bottom != 0));
        CHECK(snprintf(options, sizeof(options), "%s", cases[k].options) > 0);
        char *grow = strstr(options, ",grow:up");
        if (grow)
        {
            memmove(grow, grow + strlen(",grow:up"), strlen(grow + strlen(",grow:up")) + 1);
        }
        char *y = strstr(options, "y:");
        CHECK(y);
        char *after = strchr(y, ',');
        CHECK(after);
        if (up)
        {
            /* y is the derived top, then the rest of the options. */
            GROWN_SOURCE(written, "\\frame(a,%.*sy:%s,height:%s%s)%s", (int)(y - options), options,
                         top, height, after, cases[k].text);
        }
        else
        {
            GROWN_SOURCE(written, "\\frame(a,%s,height:%s)%s", options, height, cases[k].text);
        }
        CHECK(grown_pdf(fonts, written, "a", &b, &fb, &sized) && (!sized || cases[k].place == 3) &&
              !fb.grow);
        if (a.length != b.length || memcmp(a.data, b.data, a.length))
        {
            fprintf(stderr, "grown case %zu differs from its written height:\n%s\n", k, written);
        }
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&b);
        if (!up)
        {
            /* The negative control: a taller box is another PDF. */
            GROWN_SOURCE(written, "\\frame(a,%s,height:%s + 0.01in)%s", options, height,
                         cases[k].text);
            CHECK(grown_pdf(fonts, written, "a", &b, &fb, &sized) &&
                  (!sized || cases[k].place == 3));
            CHECK(a.length != b.length || memcmp(a.data, b.data, a.length));
            litryn_vector_destroy(&b);
        }
        else
        {
            /* Its bottom edge stays where y puts it: the derived top and height add up to it. */
            bool ok = false;
            const litryn_quantity_length bottom = grown_sum(
                fa.lengths[LITRYN_PUBLISHING_Y], fa.lengths[LITRYN_PUBLISHING_HEIGHT], &ok);
            CHECK(ok && !bottom.absolute.negative &&
                  bottom.absolute.numerator * 100 ==
                      (uint64_t)cases[k].bottom * bottom.absolute.denominator);
        }
        litryn_vector_destroy(&a);
#undef GROWN_SOURCE
    }
#undef GROWN_TEXT
    puts("native grown frames: an omitted height fits the text, down and up, aligned, with a "
         "footnote, up on the baseline grid, in a turned group, a spread and a page in a "
         "paginate's text; the derived box written as source composes byte-identical PDF");
    return true;
}

/* An artwork painting on several document layers paints each layer's top-level children in that
 * layer (LANGUAGE_12 §7): a decoration's background part under the page's own content, its notes
 * part over it; a spread's own children after each page's content of their layer. */
static bool native_layer_parts(litryn_font_opentype *fonts)
{
    const char *source =
        "\\document(layers:[background,text,notes],default-layer:text,bleed:1in/8)\n"
        "\\artwork(mix){\\group(layer:background){\\rectangle(x:0in,y:0in,width:1in,height:1in,"
        "fill:(r:17,g:0,b:0))}\n"
        "\\group(layer:notes){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:68,g:0,b:0))}}"
        "\n"
        "\\spread{\n"
        "\\page(l,width:4in,height:4in,decorations:[mix]){\\rectangle(x:1in,y:1in,width:1in,"
        "height:1in,fill:(r:51,g:0,b:0))}\n"
        "\\page(r,width:4in,height:4in)\n"
        "\\group(layer:background){\\rectangle(x:0in,y:2in,width:8in,height:1in,"
        "fill:(r:34,g:0,b:0))}\n"
        "\\group(layer:notes){\\rectangle(x:0in,y:3in,width:8in,height:1in,"
        "fill:(r:85,g:0,b:0))}\n"
        "}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                  &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 111,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector page = {0};
    litryn_text_svg_work work = {0};
    /* Bottom to top: the decoration's background, the spread's background, the page's own, the
     * decoration's notes, the spread's notes. */
    CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), 0, svg_limits(), &page,
                                       &work) == LITRYN_OK);
    CHECK(litryn_vector_append(&page, "", 1) == LITRYN_OK);
    const char *text = page.data;
    const char *order[] = {"#110000", "#220000", "#330000", "#440000", "#550000"};
    const char *before = text;
    for (size_t k = 0; k < sizeof(order) / sizeof(order[0]); ++k)
    {
        const char *at = strstr(text, order[k]);
        CHECK(at && at >= before && strstr(at + 1, order[k]) == NULL);
        before = at;
    }
    /* The editor's fragment shows the spread's pages side by side; output writes each alone. */
    litryn_vector fragment = {0};
    CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &fragment,
                                  &work) == LITRYN_OK);
    CHECK(scene_occurrences(&fragment,
                            "data-spread=\"first\" style=\"--spread-left:0.000000000px;--spread-"
                            "half:384.000000000px;--spread-rise:0.000000000px;--spread-tail:0."
                            "000000000px\"") == 1);
    CHECK(scene_occurrences(&fragment, "data-spread=\"last\" style=\"--spread-left:384.000000000px;"
                                       "--spread-half:384.000000000px;--spread-rise:-384."
                                       "000000000px;--spread-tail:0.000000000px\"") == 1);
    CHECK(scene_occurrences(&page, "data-spread") == 0);
    litryn_vector_destroy(&fragment);
    /* Bleed only on the spread's outer edges: none at the spine, left page right, right page
     * left (LANGUAGE_12 §7). */
    litryn_vector pdf = {0};
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    CHECK(scene_occurrences(&pdf, "/BleedBox [-9.000000000 -9.000000000 288.000000000 "
                                  "297.000000000 ]") == 1);
    CHECK(scene_occurrences(&pdf, "/BleedBox [0.000000000 -9.000000000 297.000000000 "
                                  "297.000000000 ]") == 1);
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&page);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    puts("native spread paint: an artwork on several layers paints each part in its layer, and "
         "a spread bleeds only on its outer edges");
    return true;
}

static bool native_proof_bleed(litryn_font_opentype *fonts)
{
    const char *values[] = {"1in/8", "2147483648in"};
    for (size_t i = 0; i < 2; ++i)
    {
        char source[1024];
        const int n = snprintf(
            source, sizeof(source),
            "\\style(basic, font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
            "\\document(style: basic)\n"
            "\\page(p,width:6in,height:8in,bleed:%s){\n"
            "  \\frame(f,x:1in,y:1in,width:4in,height:5in,inset:0in,gutter:0in,columns:1)\n"
            "}\n"
            "\\story(s,through:[f]){\\block(composer:line){Bleed}}\n"
            "\n",
            values[i]);
        CHECK(n > 0 && (size_t)n < sizeof(source));
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                      &graph) == LITRYN_OK &&
              graph.result);
        litryn_native_publication_request q = {
            .document = document_request(&f),
            .syntax = f.syntax,
            .fonts = fonts,
            .publication = 109,
            .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
            .capture = litryn_native_capture_default_limits(),
            .scene = scene_limits(),
            .storage_bytes = 256 * 1024 * 1024};
        q.document.document.publishing = graph.result;
        litryn_native_publication *publication = NULL;
        litryn_native_publication_report report;
        CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication,
                                               &report) == LITRYN_OK);
        const litryn_native_scene *scene = litryn_native_publication_scene(publication);
        litryn_vector svg, pdf = {0};
        litryn_text_svg_work work = {0};
        CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg,
                                      &work) == LITRYN_OK);
        const litryn_result result =
            litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work);
        if (i)
        {
            CHECK(result == LITRYN_ERROR_LIMIT && !pdf.data);
        }
        else
        {
            CHECK(result == LITRYN_OK);
            CHECK(scene_occurrences(
                      &pdf, "/MediaBox [-9.000000000 -9.000000000 441.000000000 585.000000000 ]") ==
                  1);
            CHECK(scene_occurrences(
                      &pdf, "/TrimBox [0.000000000 0.000000000 432.000000000 576.000000000 ]") ==
                  1);
            litryn_vector_destroy(&pdf);
        }
        litryn_vector_destroy(&svg);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    puts(
        "native proof bleed: exact boxes; PDF-only range refusal preserves ordinary SVG admission");
    return true;
}

/* Paragraph boxes (LANGUAGE_12 §6): a rule above a paragraph is its box's top edge, the box
 * reaching from its column's top (its top inset above the line) to its line's bottom; a rounded,
 * filled callout stroked inside by one line breaks across two frames, each part open where it
 * breaks (square corners there and no edge, the stroke an open outline clipped to its part); a
 * box one inch wide from its column's left edge. Lines are exactly 18pt, so every box follows from
 * the source's numbers, which tests/native_proof.py rebuilds. Boxes paint after the frame's own
 * paint and before its text. */
/* Print colour (LANGUAGE_12 §5): CMYK, a spot ink and a tint of it, Lab, grey, registration and
 * the built-in black, overprinting where asked and in text in the built-in black. Each record
 * previews in sRGB and says its ink; the PDF paints the ink. tests/native_proof.py derives every
 * PDF colour operator from the SVG's data-ink and checks each preview by its own conversion. */
static bool native_proof_colours(litryn_font_opentype *fonts, const char *proof_path)
{
    static const char source[] =
        "\\let(brand:(spot:\"Harbour Blue\",fallback:(c:100%,m:45%,y:0%,k:10%)),"
        "sea:(c:80%,m:10%,y:0%,k:20%),clay:(l:60,a:30,b:-40))\n"
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\rectangle(x:0.25in,y:0.25in,width:1in,height:0.75in,fill:sea,"
        "stroke:(paint:brand,width:2pt),overprint:stroke)\n"
        "  \\rectangle(x:1.5in,y:0.25in,width:1in,height:0.75in,fill:\\tint(brand,amount:40%),"
        "overprint:fill)\n"
        "  \\ellipse(x:2.75in,y:0.25in,width:1in,height:0.75in,fill:clay,stroke:(gray:30%))\n"
        "  \\line(x:0.25in,y:1.25in,to:(x:3.5in,y:0in),stroke:registration)\n"
        "  \\line(x:0.25in,y:1.375in,to:(x:3.5in,y:0in),stroke:(paint:black,width:2pt),"
        "overprint:stroke)\n"
        "  \\frame(a,x:0.25in,y:1.5in,width:3.5in,height:1.25in){Black \\color(brand){spot} "
        "\\color(black){named} \\color((r:0,g:0,b:0)){rgb} \\color((gray:50%)){grey} "
        "\\underline{under}}\n"
        "}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    static const char *const inks[] = {
        "fill=\"#29b8cc\" data-ink=\"cmyk 0.8 0.1 0 0.2\"",
        "data-ink=\"spot 0 1\" data-overprint=\"1\"",
        "fill=\"#93c9f5\" data-ink=\"spot 0 0.4\" data-overprint=\"1\"",
        "data-ink=\"lab 60 30 -40\"",
        "stroke=\"#b3b3b3\" stroke-width=\"0.013888889\" data-ink=\"gray 0.3\"",
        "stroke=\"#000000\" stroke-width=\"0.013888889\" data-ink=\"registration 1\"",
        ("stroke=\"#000000\" stroke-width=\"0.027777778\" data-ink=\"cmyk 0 0 0 1 black\" "
         "data-overprint=\"1\"")};
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(inks) / sizeof(inks[0]); ++i)
    {
        const char *at = strstr((const char *)svg.data, inks[i]);
        if (!at || (size_t)(at - (const char *)svg.data) < previous)
            fprintf(stderr, "colour record %zu: %s\n%.*s\n", i, inks[i], (int)svg.length,
                    (const char *)svg.data);
        CHECK(at && (size_t)(at - (const char *)svg.data) >= previous);
        previous = (size_t)(at - (const char *)svg.data);
    }
    /* Text: the spot ink, the built-in black by name, sRGB black (no ink) and grey. */
    CHECK(scene_occurrences(&svg, "fill=\"#000000\" data-ink=\"cmyk 0 0 0 1 black\"/>") == 5 &&
          scene_occurrences(&svg, "data-ink=\"spot 0 1\"/>") == 4 &&
          scene_occurrences(&svg, "fill=\"#808080\" data-ink=\"gray 0.5\"/>") == 4);
    litryn_vector_destroy(&svg);
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    CHECK(scene_occurrences(&pdf, "/ExtGState << /ov << /Type /ExtGState /OP true /op true "
                                  "/OPM 1 >> >> ") == 1 &&
          scene_occurrences(&pdf, "/sp0 [/Separation /Harbour#20Blue /DeviceCMYK << "
                                  "/FunctionType 2 /Domain [0 1] /C0 [0 0 0 0] /C1 "
                                  "[1 0.45 0 0.1 ] /N 1 >>] ") == 1 &&
          scene_occurrences(&pdf, "\n0.8 0.1 0 0.2 k\n") == 1 &&
          scene_occurrences(&pdf, "q\n/ov gs\n/sp0 CS 1 SCN\n") == 1 &&
          scene_occurrences(&pdf, "q\n/ov gs\n/sp0 cs 0.4 scn\n") == 1 &&
          scene_occurrences(&pdf, "\n/lab cs 60 30 -40 scn\n") == 1 &&
          scene_occurrences(&pdf, "\n0.7 G\n") == 1 &&
          scene_occurrences(&pdf, "\n/all CS 1 SCN\n") == 1 &&
          scene_occurrences(&pdf, "q\n/ov gs\n0 0 0 1 K\n") == 1 &&
          scene_occurrences(&pdf, " cm\n0 0 0 1 k\n") == 1);
    /* Text in the built-in black, by default or by name, overprints; in sRGB black it does not.
     */
    CHECK(scene_occurrences(&pdf, "q /ov gs\n") >= 2 &&
          scene_occurrences(&pdf, "q 0 0 0 1 k\n") == 5 &&
          scene_occurrences(&pdf, "q 0.5 g\n") == 4 &&
          scene_occurrences(&pdf, "q 0.000000000 0.000000000 0.000000000 rg\n") == 3);
    litryn_vector_destroy(&pdf);
    CHECK(scene_pdf_checks(scene, proof_path, "colours", 1, 0, 0));
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    printf("PASS print colour: CMYK, spot and tint, Lab, grey, registration, black, overprint\n");
    return true;
}

/* A CMYK profile (LANGUAGE_12 §5): the PDF embeds its bytes unchanged as an ICC stream of four
 * components, its last object, named by the catalog's output intent; the SVG previews as ever. */
static bool native_print_profile(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
        "\\document(style:basic,cmyk-profile:\"press.icc\")\n"
        "\\let(brand:(spot:\"Rust\",fallback:(c:0%,m:60%,y:80%,k:20%)))\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\rectangle(x:0.25in,y:0.25in,width:1in,height:1in,fill:(c:80%,m:10%,y:0%,k:20%),"
        "stroke:brand)\n"
        "  \\frame(a,x:0.25in,y:1.5in,width:3.5in,height:1in){Black}\n"
        "}\n";
    unsigned char profile[160] = {0, 0, 0, 160};
    memcpy(profile + 16, "CMYK", 4);
    memcpy(profile + 36, "acsp", 4);
    for (size_t i = 128; i < sizeof(profile); ++i)
    {
        profile[i] = (unsigned char)i;
    }
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "press.icc", profile, sizeof(profile)) ==
          LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, bank, &graph) == LITRYN_OK &&
          graph.result);
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 117,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    /* The scene holds its own copy: the bank may go. */
    litryn_library_bank_destroy(bank);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    const char *bytes = pdf.data;
    const char *embedded = NULL;
    for (size_t i = 0; i + sizeof(profile) <= pdf.length && !embedded; ++i)
    {
        embedded = !memcmp(bytes + i, profile, sizeof(profile)) ? bytes + i : NULL;
    }
    char intent[160];
    const char *stream = strstr(bytes, "<< /N 4 /Alternate /DeviceCMYK /Length ");
    unsigned object = 0, length = 0;
    CHECK(stream && embedded && embedded > stream &&
          sscanf(stream - 16, "%*[^\n]\n%u 0 obj", &object) == 1 &&
          sscanf(stream, "<< /N 4 /Alternate /DeviceCMYK /Length %u 0 R", &length) == 1 &&
          length == object + 1);
    /* The profile characterises DeviceCMYK as the output intent, so CMYK paint, the page's black
     * and spot fallbacks stay DeviceCMYK, where overprint mode 1 applies. */
    snprintf(intent, sizeof(intent),
             "/OutputIntents [<< /Type /OutputIntent /S /GTS_PDFX /OutputConditionIdentifier "
             "(Custom) /DestOutputProfile %u 0 R >>] ",
             object);
    CHECK(scene_occurrences(&pdf, intent) == 1 && !scene_occurrences(&pdf, "/ICCBased"));
    CHECK(scene_occurrences(&pdf,
                            "/sp0 [/Separation /Rust /DeviceCMYK << /FunctionType 2 "
                            "/Domain [0 1] /C0 [0 0 0 0] /C1 [0 0.6 0.8 0.2 ] /N 1 >>] ") == 1 &&
          scene_occurrences(&pdf, " cm\n0 0 0 1 k\n") == 1 &&
          scene_occurrences(&pdf, "\n0.8 0.1 0 0.2 k\n") == 1 &&
          scene_occurrences(&pdf, "\n/sp0 CS 1 SCN\n") == 1);
    char trailer[64];
    snprintf(trailer, sizeof(trailer), "trailer\n<< /Size %u ", object + 2);
    CHECK(scene_occurrences(&pdf, trailer) == 1);
    litryn_vector_destroy(&pdf);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    printf("PASS CMYK profile: embedded as the output intent, CMYK paint in DeviceCMYK\n");
    return true;
}

/* The PDF of `source` with "press.icc", a small stand-in CMYK profile, supplied to its bank, and
 * `drawing` as "art/mark.svg" when not NULL; `pdf` the caller's to destroy. */
static bool profiled_pdf(litryn_font_opentype *fonts, const char *source, const char *drawing,
                         litryn_vector *pdf)
{
    unsigned char profile[160] = {0, 0, 0, 160};
    memcpy(profile + 16, "CMYK", 4);
    memcpy(profile + 36, "acsp", 4);
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "press.icc", profile, sizeof(profile)) ==
          LITRYN_OK);
    CHECK(!drawing || litryn_library_bank_supply_asset(bank, "art/mark.svg", drawing,
                                                       strlen(drawing)) == LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, bank, &graph) == LITRYN_OK &&
          graph.result);
    litryn_raster_image *image = NULL;
#if LITRYN_NATIVE_RASTER
    const litryn_raster_limits limits = {
        .encoded_bytes = 4096, .pixels = 64, .memory_bytes = 1048576, .dimension = 8};
    CHECK(!drawing ||
          litryn_raster_image_create(litryn_allocator_system(), (const unsigned char *)drawing,
                                     strlen(drawing), limits, NULL, &image, NULL) == LITRYN_OK);
#endif
    litryn_native_publication_request q = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 117,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024,
        .resources = image ? &image : NULL,
        .resource_count = image != NULL};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    litryn_library_bank_destroy(bank);
#if LITRYN_NATIVE_RASTER
    litryn_raster_image_destroy(image);
#endif
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_pdf(litryn_native_publication_scene(publication),
                                  litryn_allocator_system(), svg_limits(), pdf,
                                  &work) == LITRYN_OK);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    return true;
}

/* The blend space (LIVE_PUBLISHING, Print colour): with a CMYK profile a page that blends is a
 * transparency group in DeviceCMYK, its paper no ink, and so is every isolated group the PDF
 * makes for a clip, an opacity or a blend, so K100 text there separates to the black plate
 * alone (the text takes the page's K100 and overprints); without one the same page blends in
 * DeviceRGB, as SVG does (composed_blend). */
static bool native_print_blend_space(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
        "\\document(style:basic,cmyk-profile:\"press.icc\")\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\group(blend:multiply){\\rectangle(x:0.25in,y:0.25in,width:1in,height:1in,"
        "fill:(c:0%,m:0%,y:100%,k:0%))}\n"
        "  \\group(opacity:50%){\\rectangle(x:2in,y:0.25in,width:1in,height:1in,"
        "fill:(c:100%,m:0%,y:0%,k:0%))}\n"
        "  \\frame(a,x:0.25in,y:1.5in,width:3.5in,height:1in){Black}\n"
        "}\n";
    litryn_vector pdf;
    CHECK(profiled_pdf(fonts, source, NULL, &pdf));
    CHECK(scene_occurrences(&pdf, " /Group << /S /Transparency /CS /DeviceCMYK >>") == 1 &&
          scene_occurrences(&pdf, "/Group << /S /Transparency /I true /CS /DeviceCMYK >> ") == 2 &&
          !scene_occurrences(&pdf, "/DeviceRGB") && !scene_occurrences(&pdf, "1 1 1 rg") &&
          scene_occurrences(&pdf, "\n0 0 0 0 k 0 0 4.000000000 3.000000000 re f\n0 0 0 1 k\n") ==
              1 &&
          scene_occurrences(&pdf, "q /ov gs\n") == 1 &&
          scene_occurrences(&pdf, " cm /g4 Do Q\n") == 1);
    litryn_vector_destroy(&pdf);
    printf("PASS blend space: a CMYK profile's page and isolated groups blend in DeviceCMYK\n");
    return true;
}

static litryn_result deflate_collect(void *context, const unsigned char *bytes, size_t count)
{
    return litryn_vector_append(context, bytes, count);
}

/* One compressor's stream of `in`, written `piece` bytes a call. */
static bool deflate_pieces(const litryn_text_svg_deflate *d, litryn_allocator a,
                           const unsigned char *in, size_t count, size_t piece, litryn_vector *out)
{
    CHECK(litryn_vector_init(out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    void *stream = NULL;
    litryn_result r = d->begin(d->context, a, &stream);
    for (size_t at = 0; r == LITRYN_OK && (at < count || !at); at += piece)
    {
        const size_t take = count - at < piece ? count - at : piece;
        r = d->write(stream, in + at, take, at + take == count, deflate_collect, out);
        if (!count)
        {
            break;
        }
    }
    if (stream)
    {
        d->end(stream);
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(out);
    }
    return r == LITRYN_OK;
}

/* PDF output's compressors (G10 I6): the stored one every build has and, with the raster
 * provider, zlib's at fixed settings. Each stream inflates by core's inflater (pdf.h) to exactly
 * its input, is the same however the input is split into writes, and a failed allocation in it
 * refuses cleanly, leaving nothing allocated. */
static bool native_deflate_round_trip(void)
{
    const litryn_text_svg_deflate *compressors[2] = {&litryn_text_svg_stored, NULL};
#if LITRYN_NATIVE_RASTER
    static const litryn_text_svg_deflate zlib_deflate = {
        litryn_raster_deflate_begin, litryn_raster_deflate_write, litryn_raster_deflate_end, NULL};
    compressors[1] = &zlib_deflate;
#endif
    static const size_t lengths[] = {0, 1, 65534, 65535, 65536, 131071, 200003};
    unsigned char *input = malloc(200003);
    unsigned char *back = malloc(200004);
    CHECK(input && back);
    uint32_t seed = 12345;
    for (size_t i = 0; i < 200003; ++i)
    {
        seed = seed * 1103515245u + 12345u;
        /* Runs and noise, so a compressor finds matches and literals. */
        input[i] = (i / 300) % 2 ? (unsigned char)(seed >> 24) : (unsigned char)(i / 1000);
    }
    size_t streams = 0;
    for (size_t c = 0; c < 2 && compressors[c]; ++c)
    {
        for (size_t l = 0; l < sizeof(lengths) / sizeof(lengths[0]); ++l)
        {
            const size_t n = lengths[l];
            litryn_vector whole;
            CHECK(deflate_pieces(compressors[c], litryn_allocator_system(), input, n, n ? n : 1,
                                 &whole));
            size_t written = 0;
            CHECK(litryn_pdf_inflate(whole.data, whole.length, back, n + 1, &written) ==
                      LITRYN_OK &&
                  written == n && !memcmp(back, input, n));
            static const size_t pieces[] = {1, 7, 4096, 65536};
            for (size_t k = 0; k < sizeof(pieces) / sizeof(pieces[0]); ++k)
            {
                if (pieces[k] == 1 && n > 70000)
                {
                    continue;
                }
                litryn_vector split;
                CHECK(deflate_pieces(compressors[c], litryn_allocator_system(), input, n, pieces[k],
                                     &split));
                CHECK(split.length == whole.length &&
                      !memcmp(split.data, whole.data, whole.length));
                litryn_vector_destroy(&split);
            }
            if (c == 0)
            {
                /* Stored: 65,535 bytes a block, five header bytes each, the zlib frame. */
                CHECK(whole.length == 2 + n + 5 * (n ? (n + 65534) / 65535 : 1) + 4);
            }
            litryn_vector_destroy(&whole);
            ++streams;
        }
        test_allocator_state memory = {0};
        litryn_vector made;
        CHECK(deflate_pieces(compressors[c], test_allocator_make(&memory), input, 70000, 4096,
                             &made));
        litryn_vector_destroy(&made);
        const size_t sites = memory.attempts;
        CHECK(sites && memory.live_count == 0);
        for (size_t i = 1; i <= sites; ++i)
        {
            memory.fail_on_attempt = memory.attempts + i;
            CHECK(!deflate_pieces(compressors[c], test_allocator_make(&memory), input, 70000, 4096,
                                  &made));
            CHECK(memory.live_count == 0 && !memory.metadata_error);
            memory.fail_on_attempt = 0;
        }
    }
    free(input);
    free(back);
    printf("PASS PDF compressors: %zu streams inflate to their input, alike however split\n",
           streams);
    return true;
}

/* PDF output's PNG samples (G10 I6), read back by core's inflater and PNG's predictors
 * (test_pdf_samples.h), equal the provider's decode of every PNG form fixture and example seed, two
 * uses writing one image XObject: an opaque, non-interlaced file's own IDAT stream (no soft mask,
 * a palette /Indexed), the others' decoded samples compressed, a soft mask only where some
 * pixel is not opaque. */
static bool native_png_pdf_samples(litryn_font_opentype *fonts)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    return true;
#else
    size_t direct = 0, masked = 0;
    for (size_t k = 0; k < sizeof(png_seeds) / sizeof(png_seeds[0]); ++k)
    {
        const png_seed *seed = &png_seeds[k];
        const char *source =
            "\\style(basic, font-family:\"Tinos\",font-size:12pt, "
            "objective:fit-first,align:start)\n"
            "\\document(style: basic)\n"
            "\\page(p,width:6in,height:8in,bleed:0in){\n"
            "  \\image(\"images/seed.png\",x:1in,y:1in,width:2in)\n"
            "  \\image(\"images/seed.png\",x:3in,y:4in,width:1in)\n"
            "  \\frame(f,x:1in,y:6in,width:4in,height:1in,inset:0in,gutter:0in,columns:1)\n"
            "}\n"
            "\\story(s,through:[f]){\\block(composer:line){Samples}}\n";
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_library_bank *bank = NULL;
        CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
        CHECK(litryn_library_bank_supply_asset(bank, "images/seed.png", seed->bytes, seed->size) ==
              LITRYN_OK);
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, bank, &graph) == LITRYN_OK &&
              graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
        litryn_library_bank_destroy(bank);
        const litryn_raster_limits limits = {.encoded_bytes = SIZE_MAX,
                                             .pixels = SIZE_MAX,
                                             .memory_bytes = SIZE_MAX,
                                             .dimension = UINT32_MAX};
        litryn_raster_image *image = NULL;
        CHECK(litryn_raster_image_create(litryn_allocator_system(), seed->bytes, seed->size, limits,
                                         NULL, &image, NULL) == LITRYN_OK);
        litryn_native_publication_request q = {
            .document = document_request(&f),
            .syntax = f.syntax,
            .fonts = fonts,
            .publication = 113,
            .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
            .capture = litryn_native_capture_default_limits(),
            .scene = scene_limits(),
            .storage_bytes = 256 * 1024 * 1024,
            .resources = &image,
            .resource_count = 1};
        q.document.document.publishing = graph.result;
        litryn_native_publication *publication = NULL;
        litryn_native_publication_report report;
        CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication,
                                               &report) == LITRYN_OK);
        const litryn_native_scene *scene = litryn_native_publication_scene(publication);
        litryn_vector pdf;
        litryn_text_svg_work work;
        CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf,
                                      &work) == LITRYN_OK);
        const unsigned char *bytes = pdf.data;
        const unsigned char *dictionary = NULL;
        for (size_t at = 0; at + 16 <= pdf.length && !dictionary; ++at)
        {
            dictionary = !memcmp(bytes + at, "/Subtype /Image ", 16) ? bytes + at : NULL;
        }
        CHECK(dictionary);
        unsigned char *shown = NULL;
        uint32_t width = 0, height = 0;
        CHECK(pdf_samples_rgba(bytes, pdf.length, dictionary, &shown, &width, &height));
        const unsigned char *rgba = NULL;
        CHECK(litryn_raster_image_pixels(image, &rgba) == LITRYN_OK);
        const litryn_raster_view view = litryn_raster_image_view(image);
        CHECK(width == view.width && height == view.height);
        bool opaque = true;
        for (size_t i = 3; i < view.bytes; i += 4)
        {
            opaque = opaque && rgba[i] == 255;
        }
        if (memcmp(shown, rgba, view.bytes))
        {
            fprintf(stderr, "%s: PDF samples differ from the decode\n", seed->name);
            CHECK(false);
        }
        litryn_raster_image_pixels_release(image, false);
        free(shown);
        litryn_png_look look;
        CHECK(litryn_png_look_read(seed->bytes, seed->size, &look) == LITRYN_OK);
        direct += look.direct;
        masked += !opaque;
        /* One image however often placed; its soft mask only where a pixel is not opaque. */
        CHECK(scene_occurrences(&pdf, "/Subtype /Image ") == (opaque ? 1u : 2u) &&
              scene_occurrences(&pdf, "/SMask ") == (opaque ? 0u : 1u) &&
              scene_occurrences(&pdf, " Do\n") == 2);
        CHECK(scene_occurrences(&pdf, "[/Indexed /DeviceRGB ") ==
              (look.direct && look.colour_type == 3 ? 1u : 0u));
        if (look.direct)
        {
            /* The file's own zlib stream: its first IDAT's bytes begin the image's stream. */
            const size_t first = look.data;
            const uint32_t idat = (uint32_t)seed->bytes[first] << 24 |
                                  (uint32_t)seed->bytes[first + 1] << 16 |
                                  (uint32_t)seed->bytes[first + 2] << 8 | seed->bytes[first + 3];
            const unsigned char *stream = NULL;
            for (const unsigned char *p = dictionary; p + 10 <= bytes + pdf.length && !stream; ++p)
            {
                stream = !memcmp(p, ">>\nstream\n", 10) ? p + 10 : NULL;
            }
            CHECK(stream && !memcmp(stream, seed->bytes + first + 8, idat < 16 ? idat : 16));
        }
        litryn_vector_destroy(&pdf);
        litryn_raster_image_destroy(image);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    CHECK(direct >= 8 && masked >= 8);
    printf("PASS PNG samples in PDF: %zu seeds read back equal to their decode, %zu passed "
           "through, %zu with a soft mask\n",
           sizeof(png_seeds) / sizeof(png_seeds[0]), direct, masked);
    return true;
#endif
}

/* A TIFF in PDF and SVG (LIVE_PUBLISHING, Immutable image paint): every fixture the TIFF profile
 * admits, placed twice, is one image whose samples, read back by core's inflater and PNG's
 * predictors, are the core decoder's at their own depth, in DeviceGray, DeviceRGB or DeviceCMYK
 * (or its profile's /ICCBased), its soft mask the alpha where a pixel is not opaque; the preview's
 * SVG embeds the owner's PNG, turned by its orientation, never the TIFF. */
typedef struct tiff_samples
{
    const litryn_tiff_header *h;
    unsigned char *colour, *alpha;
} tiff_samples;

static litryn_result tiff_samples_row(void *user, uint32_t y, const unsigned char *samples)
{
    tiff_samples *t = user;
    const size_t size = t->h->depth / 8, shown = t->h->colours + t->h->alpha;
    for (size_t x = 0; x < t->h->width; ++x)
    {
        const size_t at = (size_t)y * t->h->width + x;
        memcpy(t->colour + at * t->h->colours * size, samples + x * shown * size,
               t->h->colours * size);
        if (t->h->alpha)
        {
            memcpy(t->alpha + at * size, samples + (x * shown + t->h->colours) * size, size);
        }
    }
    return LITRYN_OK;
}

static bool native_tiff_output(litryn_font_opentype *fonts)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    return true;
#else
    size_t written = 0, masked = 0;
    for (size_t k = 0; k < sizeof(tiff_fixtures) / sizeof(tiff_fixtures[0]); ++k)
    {
        const tiff_fixture *seed = &tiff_fixtures[k];
        litryn_tiff_header h;
        if (litryn_tiff_header_read(seed->bytes, seed->size, &h) != LITRYN_OK)
        {
            continue;
        }
        const char *source =
            "\\style(basic, font-family:\"Tinos\",font-size:12pt, "
            "objective:fit-first,align:start)\n"
            "\\document(style: basic)\n"
            "\\page(p,width:6in,height:8in,bleed:0in){\n"
            "  \\image(\"images/seed.tif\",x:1in,y:1in,width:2in)\n"
            "  \\image(\"images/seed.tif\",x:3in,y:4in,width:1in)\n"
            "  \\frame(f,x:1in,y:6in,width:4in,height:1in,inset:0in,gutter:0in,columns:1)\n"
            "}\n"
            "\\story(s,through:[f]){\\block(composer:line){Samples}}\n";
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_library_bank *bank = NULL;
        CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
        CHECK(litryn_library_bank_supply_asset(bank, "images/seed.tif", seed->bytes, seed->size) ==
              LITRYN_OK);
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, bank, &graph) == LITRYN_OK &&
              graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
        litryn_library_bank_destroy(bank);
        const litryn_raster_limits limits = {.encoded_bytes = SIZE_MAX,
                                             .pixels = SIZE_MAX,
                                             .memory_bytes = SIZE_MAX,
                                             .dimension = UINT32_MAX};
        litryn_raster_image *image = NULL;
        CHECK(litryn_raster_image_create(litryn_allocator_system(), seed->bytes, seed->size, limits,
                                         NULL, &image, NULL) == LITRYN_OK);
        const litryn_raster_view view = litryn_raster_image_view(image);
        litryn_native_publication_request q = {
            .document = document_request(&f),
            .syntax = f.syntax,
            .fonts = fonts,
            .publication = 113,
            .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
            .capture = litryn_native_capture_default_limits(),
            .scene = scene_limits(),
            .storage_bytes = 256 * 1024 * 1024,
            .resources = &image,
            .resource_count = 1};
        q.document.document.publishing = graph.result;
        litryn_native_publication *publication = NULL;
        litryn_native_publication_report report;
        CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication,
                                               &report) == LITRYN_OK);
        const litryn_native_scene *scene = litryn_native_publication_scene(publication);
        litryn_vector pdf;
        litryn_text_svg_work work;
        CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf,
                                      &work) == LITRYN_OK);
        const unsigned char *bytes = pdf.data;
        const unsigned char *dictionary =
            pdf_samples_find(bytes, bytes + pdf.length, "/Subtype /Image ");
        CHECK(dictionary);
        /* The core decoder's samples: colours, and alpha apart. */
        const size_t size = h.depth / 8, pixels = (size_t)h.width * h.height;
        tiff_samples t = {&h, malloc(pixels * h.colours * size), malloc(pixels * size)};
        size_t peak = 0;
        CHECK(t.colour && t.alpha &&
              litryn_tiff_decode(litryn_allocator_system(), seed->bytes, seed->size, &h, SIZE_MAX,
                                 tiff_samples_row, &t, &peak, NULL) == LITRYN_OK);
        unsigned char *rows = NULL;
        size_t row_bytes = 0;
        const unsigned char *end = NULL;
        CHECK(pdf_samples_rows(bytes, pdf.length, dictionary, &rows, &row_bytes, &end));
        CHECK(row_bytes == (size_t)h.width * h.colours * size &&
              !memcmp(rows, t.colour, pixels * h.colours * size));
        free(rows);
        static const char *const spaces[] = {"", "/ColorSpace /DeviceGray ", "",
                                             "/ColorSpace /DeviceRGB ", "/ColorSpace /DeviceCMYK "};
        char depth[40];
        snprintf(depth, sizeof(depth), "/BitsPerComponent %u ", h.depth);
        CHECK(pdf_samples_find(dictionary, end, depth) &&
              (view.image_colour.space == LITRYN_IMAGE_ICC
                   ? pdf_samples_find(dictionary, end, "/ColorSpace [/ICCBased ") != NULL
                   : pdf_samples_find(dictionary, end, spaces[h.colours]) != NULL));
        /* One image however often placed; its soft mask only where a pixel is not opaque. */
        CHECK(scene_occurrences(&pdf, "/Subtype /Image ") == (view.opaque ? 1u : 2u) &&
              scene_occurrences(&pdf, "/SMask ") == (view.opaque ? 0u : 1u) &&
              scene_occurrences(&pdf, " Do\n") == 2);
        if (!view.opaque)
        {
            const unsigned char *mask =
                pdf_samples_find(end, bytes + pdf.length, "/Subtype /Image ");
            CHECK(mask && pdf_samples_rows(bytes, pdf.length, mask, &rows, &row_bytes, &end));
            CHECK(row_bytes == (size_t)h.width * size && !memcmp(rows, t.alpha, pixels * size));
            free(rows);
            ++masked;
        }
        free(t.colour);
        free(t.alpha);
        /* The preview's SVG: the owner's PNG, by its digest once, never the TIFF's bytes. */
        litryn_vector svg;
        CHECK(litryn_native_scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg,
                                      &work) == LITRYN_OK);
        /* The whole preview in base64, as the SVG carries it. */
        static const char alphabet[] =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        const size_t prefix = sizeof("data:image/png;base64,") - 1;
        char *href = malloc(prefix + (view.preview_bytes + 2) / 3 * 4 + 1);
        CHECK(href);
        memcpy(href, "data:image/png;base64,", prefix);
        char *at = href + prefix;
        for (size_t i = 0; i < view.preview_bytes; i += 3)
        {
            const size_t left = view.preview_bytes - i;
            const unsigned v = (unsigned)view.preview[i] << 16 |
                               (left > 1 ? (unsigned)view.preview[i + 1] << 8 : 0) |
                               (left > 2 ? view.preview[i + 2] : 0);
            for (size_t c = 0; c < 4; ++c)
            {
                *at++ = c <= left ? alphabet[(v >> (18 - 6 * c)) & 63] : '=';
            }
        }
        *at = 0;
        CHECK(scene_occurrences(&svg, href) == 2 && scene_occurrences(&svg, "image/tiff") == 0 &&
              scene_occurrences(&svg, "image-orientation:none") == 2);
        free(href);
        litryn_vector_destroy(&svg);
        ++written;
        litryn_vector_destroy(&pdf);
        litryn_raster_image_destroy(image);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    CHECK(written >= 16 && masked >= 4);
    printf("PASS TIFF in PDF and SVG: %zu files' samples read back equal to their decode at their "
           "own depth, %zu with a soft mask, each previewed as its PNG\n",
           written, masked);
    return true;
#endif
}

/* A placed SVG's black (LIVE_PUBLISHING, Immutable image paint): with a CMYK profile, a fill or
 * stroke in exactly #000, an unset fill among them, prints as the page's K100; a near black, a
 * named black of another spelling's value and a gradient through black stay as they were. */
static bool native_svg_black(litryn_font_opentype *fonts)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    return true;
#else
    static const char drawing[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1in\" height=\"1in\" viewBox=\"0 0 100 "
        "100\"><rect width=\"10\" height=\"10\"/><rect x=\"20\" width=\"10\" height=\"10\" "
        "fill=\"black\"/><path d=\"M0 50h100\" stroke=\"#000\" stroke-width=\"2\"/>"
        "<rect x=\"40\" width=\"10\" height=\"10\" fill=\"#010000\"/></svg>";
    for (unsigned profiled = 0; profiled < 2; ++profiled)
    {
        char source[512];
        snprintf(source, sizeof(source),
                 "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,"
                 "align:start)\n"
                 "\\document(style:basic%s)\n"
                 "\\page(p,width:4in,height:3in,bleed:0in){\\image(\"art/mark.svg\",x:1in,"
                 "y:1in)\\frame(a,x:0.25in,y:2.2in,width:3in,height:0.5in){Black}}\n",
                 profiled ? ",cmyk-profile:\"press.icc\"" : "");
        litryn_vector pdf;
        CHECK(profiled_pdf(fonts, source, drawing, &pdf));
        /* Three black fills (the line's unset fill is SVG's black too) and one black stroke;
         * the near black is RGB in both. */
        const size_t fills = scene_occurrences(&pdf, "q\n0 0 0 1 k\n");
        const size_t strokes = scene_occurrences(&pdf, "q\n0 0 0 1 K\n");
        const size_t rgb = scene_occurrences(&pdf, "q\n0.000000000 0.000000000 0.000000000 rg\n");
        const size_t rgb_strokes =
            scene_occurrences(&pdf, "q\n0.000000000 0.000000000 0.000000000 RG\n");
        CHECK(fills == (profiled ? 3u : 0u) && strokes == (profiled ? 1u : 0u) &&
              rgb == (profiled ? 0u : 3u) && rgb_strokes == (profiled ? 0u : 1u) &&
              scene_occurrences(&pdf, "q\n0.003921569 0.000000000 0.000000000 rg\n") == 1);
        litryn_vector_destroy(&pdf);
    }
    printf("PASS placed SVG black: exactly #000 prints as K100 with a CMYK profile\n");
    return true;
#endif
}

/* Gradients in print colour (LANGUAGE_12 §5): each shading is in its stops' one space, its
 * functions' ends that space's components exactly: CMYK, a spot's tints, Lab and grey. */
static bool native_print_gradients(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n"
        "\\document(style:basic)\n"
        "\\let(brand:(spot:\"Rust\",fallback:(c:0%,m:60%,y:80%,k:20%)))\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\rectangle(x:0in,y:0in,width:1in,height:1in,fill:\\linear-gradient([(c:80%,m:10%,"
        "y:0%,k:20%),white]))\n"
        "  \\rectangle(x:1in,y:0in,width:1in,height:1in,fill:\\linear-gradient([brand,"
        "\\tint(brand,amount:40%),paper]))\n"
        "  \\rectangle(x:2in,y:0in,width:1in,height:1in,fill:\\radial-gradient([(l:60,a:30,"
        "b:-40),black]))\n"
        "  \\rectangle(x:0in,y:1in,width:1in,height:1in,fill:\\linear-gradient([(gray:40%),"
        "(gray:10%)]))\n"
        "  \\frame(a,x:0.25in,y:2in,width:3.5in,height:0.75in){Black}\n"
        "}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    CHECK(scene_occurrences(&svg, "stop-color=\"#29b8cc\" data-ink=\"cmyk 0.8 0.1 0 0.2\"/>") ==
              1 &&
          scene_occurrences(&svg, "data-ink=\"spot 0 0.4\"/>") == 1 &&
          scene_occurrences(&svg, "stop-color=\"#ffffff\" data-ink=\"spot 0 0\"/>") == 1 &&
          scene_occurrences(&svg, "data-ink=\"lab 0 0 0\"/>") == 1 &&
          scene_occurrences(&svg, "data-ink=\"gray 0.1\"/>") == 1);
    litryn_vector_destroy(&svg);
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_pdf(litryn_native_publication_scene(publication),
                                  litryn_allocator_system(), svg_limits(), &pdf,
                                  &work) == LITRYN_OK);
    CHECK(scene_occurrences(&pdf, "<< /ShadingType 2 /ColorSpace /DeviceCMYK /Coords [") == 1 &&
          scene_occurrences(&pdf, "/C0 [0.8 0.1 0 0.2 ] /C1 [0 0 0 0 ] /N 1 >>") == 1);
    CHECK(scene_occurrences(&pdf, "<< /ShadingType 2 /ColorSpace [/Separation /Rust /DeviceCMYK "
                                  "<< /FunctionType 2 /Domain [0 1] /C0 [0 0 0 0] /C1 "
                                  "[0 0.6 0.8 0.2 ] /N 1 >>] /Coords [") == 1 &&
          scene_occurrences(&pdf, "/C0 [1 ] /C1 [0.4 ] /N 1 >> ") == 1 &&
          scene_occurrences(&pdf, "/C0 [0.4 ] /C1 [0 ] /N 1 >> ") == 1);
    CHECK(scene_occurrences(&pdf, "<< /ShadingType 3 /ColorSpace [/Lab << /WhitePoint [0.9642 1 "
                                  "0.8249] /Range [-128 127 -128 127] >>] /Coords [") == 1 &&
          scene_occurrences(&pdf, "/C0 [60 30 -40 ] /C1 [0 0 0 ] /N 1 >>") == 1);
    CHECK(scene_occurrences(&pdf, "<< /ShadingType 2 /ColorSpace /DeviceGray /Coords [") == 1 &&
          scene_occurrences(&pdf, "/C0 [0.6 ] /C1 [0.9 ] /N 1 >>") == 1);
    litryn_vector_destroy(&pdf);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    printf("PASS print colour gradients: CMYK, a spot's tints, Lab and grey shadings\n");
    return true;
}

static bool native_proof_paragraphs(litryn_font_opentype *fonts, const char *proof_path)
{
    static const char source[] =
        "\\let(sand:(r:222,g:203,b:164),rust:(r:180,g:80,b:40),ink:(r:30,g:60,b:90))\n"
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,objective:fit-first,align:start)\n"
        "\\document(style:basic)\n"
        "\\style(ruled,stroke:(top:(paint:rust,width:2pt)),inset:(top:0.125in))\n"
        "\\style(callout,fill:sand,stroke:(paint:ink,width:1pt,align:inside),corner:0.125in,"
        "inset:0.125in)\n"
        "\\style(side,fill:rust,box-width:1in)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.25in,y:0.25in,width:1.75in,height:1in,inset:0in)\n"
        "  \\frame(b,x:2.25in,y:0.25in,width:1.5in,height:1in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a,b]){\\block(ruled){Ruled}\n"
        "\n"
        "\\block(callout){One\n"
        "\n"
        "Two\\newline{}Three}\n"
        "\n"
        "\\block(side){Side}}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    /* Six records: the rule; the callout's first part, fill and stroke; its second; the side. */
    if (scene_occurrences(&svg, "data-graphic=") != 6)
        fprintf(stderr, "%.*s\n", (int)svg.length, (const char *)svg.data);
    CHECK(scene_occurrences(&svg, "data-graphic=") == 6);
    static const char *const records[] = {
        /* The rule: the box's top edge, 2pt, centred on it. */
        ("\" d=\"M 0.250000000 0.250000000 L 2.000000000 0.250000000\" fill=\"none\" "
         "stroke=\"#b45028\" stroke-width=\"0.027777778\""),
        /* The callout in frame a, open at its bottom: rounded above, square below. */
        "\" d=\"M 0.375000000 0.625000000 L 1.875000000 0.625000000 C ",
        "\" d=\"M 0.250000000 1.250000000 L 0.250000000 0.750000000 C ",
        /* In frame b, open at its top. */
        "\" d=\"M 2.250000000 0.250000000 L 3.750000000 0.250000000 L 3.750000000 0.500000000 C ",
        "\" d=\"M 3.750000000 0.250000000 L 3.750000000 0.500000000 C ",
        /* The side box: one inch from its column's left edge, its line's height. */
        ("\" d=\"M 2.250000000 0.625000000 L 3.250000000 0.625000000 L 3.250000000 0.875000000 "
         "L 2.250000000 0.875000000 Z\" fill=\"#b45028\"")};
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); ++i)
    {
        const size_t length = strlen(records[i]);
        size_t at = SIZE_MAX;
        for (size_t k = 0; k + length <= svg.length; ++k)
        {
            if (!memcmp((const char *)svg.data + k, records[i], length))
            {
                CHECK(at == SIZE_MAX);
                at = k;
            }
        }
        if (at == SIZE_MAX || (i && at <= previous))
            fprintf(stderr, "paragraph box record %zu: %s\n%.*s\n", i, records[i], (int)svg.length,
                    (const char *)svg.data);
        CHECK(at != SIZE_MAX && (!i || at > previous));
        previous = at;
    }
    /* Each part's stroke is clipped to that part, inside. */
    CHECK(scene_occurrences(&svg, "<clipPath ") == 2 && scene_occurrences(&svg, "clip-path=") == 2);
    /* Frame a's boxes paint before its text, frame b's after frame a's text. */
    const char *bytes = svg.data;
    const char *first_box = strstr(bytes, "data-graphic=");
    const char *glyphs = strstr(bytes, "data-draw=\"");
    const char *second = strstr(bytes, "\" d=\"M 2.250000000 0.250000000");
    CHECK(first_box && glyphs && second && first_box < glyphs && glyphs < second);
    litryn_vector_destroy(&svg);
    CHECK(scene_pdf_checks(scene, proof_path, "paragraphs", 1, 0, 0));
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);

    /* `box-width: text`: as far as the run's lines reach, widened by its left and right insets;
     * the lines of a centred paragraph sit in the middle, and so does its box. */
    static const char snug[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,objective:fit-first,align:center)\n"
        "\\document(style:basic)\n"
        "\\style(snug,fill:black,box-width:text,inset:(left:2pt,right:3pt))\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\\frame(a,x:0.5in,y:0.5in,width:3in,height:1in)}"
        "\n"
        "\\story(s,through:[a]){\\block(snug){Snug\\newline{}Wider line}}\n";
    CHECK(edges_page_svg(fonts, snug, &svg, &publication, &graph, &f));
    scene = litryn_native_publication_scene(publication);
    const litryn_native_presentation *child = NULL;
    CHECK(litryn_native_scene_child(scene, 0, &child) == LITRYN_OK && child);
    litryn_text_display_view lines;
    CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &lines) == LITRYN_OK &&
          lines.line_count == 2);
    litryn_layout_unit left = INT64_MAX, right = INT64_MIN;
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_glyph_geometry_line *l = &lines.lines[i];
        left = l->inline_origin < left ? l->inline_origin : left;
        right = l->inline_origin + l->logical_inline_advance > right
                    ? l->inline_origin + l->logical_inline_advance
                    : right;
    }
    /* 2pt and 3pt, each rounded once to the nearest unit as a length is. */
    const litryn_layout_unit two = (2 * LITRYN_LAYOUT_ONE_INCH + 36) / 72;
    const litryn_layout_unit three = (3 * LITRYN_LAYOUT_ONE_INCH + 36) / 72;
    char box[160];
    snprintf(box, sizeof(box), "%lld %lld %lld %lld", (long long)(left - two),
             (long long)(LITRYN_LAYOUT_ONE_INCH / 2), (long long)(right + three),
             (long long)(LITRYN_LAYOUT_ONE_INCH / 2 + LITRYN_LAYOUT_ONE_INCH / 2));
    if (!scene_occurrences(&svg, box))
        fprintf(stderr, "text-wide box %s:\n%.*s\n", box, (int)svg.length, (const char *)svg.data);
    CHECK(scene_occurrences(&svg, "data-graphic=") == 1 && scene_occurrences(&svg, box) == 1);
    CHECK(left > LITRYN_LAYOUT_ONE_INCH / 2 && right < LITRYN_LAYOUT_ONE_INCH * 7 / 2);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    return true;
}

/* The lines of a story laid out through a native publication: each line's inline origin and end. */
static bool box_lines(litryn_font_opentype *fonts, const char *source, litryn_layout_unit *starts,
                      litryn_layout_unit *ends, size_t capacity, size_t *count)
{
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    const litryn_native_presentation *child = NULL;
    CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication), 0, &child) ==
              LITRYN_OK &&
          child);
    litryn_text_display_view v;
    CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK &&
          v.line_count <= capacity);
    for (size_t i = 0; i < v.line_count; ++i)
    {
        starts[i] = v.lines[i].inline_origin;
        ends[i] = v.lines[i].inline_origin + v.lines[i].logical_inline_advance;
    }
    *count = v.line_count;
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    return true;
}

/* Tables (LANGUAGE_12 §8), every place from the source's numbers: a 3in column holds columns of
 * 1in, 25% of the table (0.75in) and 1fr (the 1.25in left); lines are exactly 18pt (0.25in) with no
 * cell inset, so the first row is one line deep and the second its least height, 0.5in, where a
 * bottom-aligned cell's line sits at the row's foot. Each cell's line starts at its cell's left
 * edge, in the frame from 0.5in: A at 0.5in, B at 1.5in, C at 2.25in. Paint, behind the text: the
 * table's fill, the row rule under its first row, then its outer stroke. Text after the table
 * starts below it. */
static bool native_table_geometry(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\let(ink:(r:30,g:60,b:90),sand:(r:222,g:203,b:164))\n"
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,objective:fit-first,align:start)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:2.5in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a]){\\table(column-widths:[1in,25%,1fr],cell-inset:0in,fill:sand,"
        "stroke:ink,row-rule:(paint:ink,width:0.5pt)){\\row{A | B | C}\n"
        "\\row(min-height:0.5in){D | \\cell(vertical-align:bottom){E} | F}}\n\nAfter.}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    const litryn_native_presentation *child = NULL;
    CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication), 0, &child) ==
              LITRYN_OK &&
          child);
    litryn_text_display_view v;
    CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK);
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    /* A B C, D E F, After: block start (quarters of an inch) and inline start (in quarters). */
    static const long long expected[7][2] = {{1, 2}, {1, 6}, {1, 9}, {2, 2},
                                             {3, 6}, {2, 9}, {4, 2}};
    if (v.line_count != 7)
        fprintf(stderr, "table lines %zu\n", v.line_count);
    CHECK(v.line_count == 7);
    for (size_t i = 0; i < 7; ++i)
    {
        if (v.lines[i].block_start != expected[i][0] * in / 4 ||
            v.lines[i].inline_origin != expected[i][1] * in / 4)
            fprintf(stderr, "table line %zu: block %lld inline %lld\n", i,
                    (long long)v.lines[i].block_start, (long long)v.lines[i].inline_origin);
        CHECK(v.lines[i].block_start == expected[i][0] * in / 4 &&
              v.lines[i].inline_origin == expected[i][1] * in / 4 &&
              v.lines[i].block_end - v.lines[i].block_start == in / 4);
    }
    static const char *const records[] = {
        /* The table's fill: its columns' width, from its first row's top to its last's foot. */
        ("\" d=\"M 0.500000000 0.250000000 L 3.500000000 0.250000000 L 3.500000000 1.000000000 "
         "L 0.500000000 1.000000000 Z\" fill=\"#decba4\""),
        /* The row rule: its first row's bottom edge. */
        "0.500000000\" fill=\"none\" stroke=\"#1e3c5a\" stroke-width=\"0.006944444\"",
        /* The outer stroke last. */
        ("\" d=\"M 0.500000000 0.250000000 L 3.500000000 0.250000000 L 3.500000000 1.000000000 "
         "L 0.500000000 1.000000000 Z\" fill=\"none\" stroke=\"#1e3c5a\"")};
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); ++i)
    {
        const char *at = strstr((const char *)svg.data + previous, records[i]);
        if (!at)
            fprintf(stderr, "table record %zu: %s\n%.*s\n", i, records[i], (int)svg.length,
                    (const char *)svg.data);
        CHECK(at);
        previous = (size_t)(at - (const char *)svg.data) + 1;
    }
    CHECK(scene_occurrences(&svg, "data-graphic=") == 3);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    puts("PASS a table's columns, rows, aligned cell and paint follow its source's numbers");
    return true;
}

/* A turned cell (`rotation`, LANGUAGE_12 §8), half a turn: re-derived from the same table set with
 * `rotation: 0deg`, every line stays where it was, and each glyph of the turned cell's lines stands
 * at (start + end - x, top + bottom - y), turned to (-1, 0), where start and end are the cell's
 * content edges from the source's numbers (its column, 1.5in to 3.5in on the page, no inset) and
 * top and bottom its lines' extent; every other glyph is untouched and upright. `rotation: 0deg`
 * paints byte for byte as no rotation, and the half-turned cell's lines are turned. */
static bool native_table_turned(litryn_font_opentype *fonts)
{
#define TURNED_SOURCE(turn) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,objective:fit-first,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:2.5in,inset:0in)\n" \
    "}\n" \
    "\\story(s,through:[a]){\\table(column-widths:[1in,1fr],cell-inset:0in){" \
    "\\row{Name | \\cell(" turn "){Turned over and over in its cell until it breaks}}\n" \
    "\\row{Under | Upright}}\n\nAfter.}\n"
    static const char *const sources[3] = {TURNED_SOURCE("fill:none"),
                                           TURNED_SOURCE("rotation:0deg,fill:none"),
                                           TURNED_SOURCE("rotation:180deg,fill:none")};
#undef TURNED_SOURCE
    fixture f[3];
    litryn_vector svg[3];
    litryn_native_publication *publication[3] = {0};
    litryn_publishing *graph[3] = {0};
    litryn_text_display_view v[3];
    const litryn_native_presentation *child = NULL;
    for (size_t k = 0; k < 3; ++k)
    {
        CHECK(edges_page_svg(fonts, sources[k], &svg[k], &publication[k], &graph[k], &f[k]));
        CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication[k]), 0,
                                        &child) == LITRYN_OK &&
              child);
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v[k]) ==
              LITRYN_OK);
    }
    CHECK(svg[0].length == svg[1].length && !memcmp(svg[0].data, svg[1].data, svg[0].length));
    const litryn_text_display_view *flat = &v[1], *turned = &v[2];
    CHECK(flat->line_count == turned->line_count && flat->draw_count == turned->draw_count &&
          flat->line_count > 4);
    /* The turned cell's lines: those starting at its column's left, 1.5in, above the second row,
     * whose first cell's line is the second line starting at the first column's, 0.5in. */
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    litryn_layout_unit top = INT64_MAX, bottom = INT64_MIN, second_row = 0;
    bool in_cell[64] = {0};
    CHECK(flat->line_count <= 64);
    for (size_t i = 0, firsts = 0; i < flat->line_count && firsts < 2; ++i)
    {
        firsts += flat->lines[i].inline_origin == in / 2;
        second_row = flat->lines[i].block_start;
    }
    for (size_t i = 0; i < flat->line_count; ++i)
    {
        const litryn_glyph_geometry_line *a = &flat->lines[i], *b = &turned->lines[i];
        CHECK(a->block_start == b->block_start && a->block_end == b->block_end &&
              a->baseline == b->baseline && a->inline_origin == b->inline_origin && !a->turned);
        in_cell[i] = a->inline_origin == 3 * in / 2 && a->block_start < second_row;
        CHECK(b->turned == in_cell[i]);
        if (in_cell[i])
        {
            top = a->block_start < top ? a->block_start : top;
            bottom = a->block_end > bottom ? a->block_end : bottom;
        }
    }
    CHECK(top == in / 4 && bottom > top + in / 4); /* Two lines or more, from the frame's top. */
    size_t moved = 0;
    for (size_t i = 0; i < flat->draw_count; ++i)
    {
        const litryn_text_draw a = litryn_text_display_draw_at(flat, i);
        const litryn_text_draw b = litryn_text_display_draw_at(turned, i);
        const litryn_text_draw_style as = litryn_text_display_style_at(flat, a.style);
        const litryn_text_draw_style bs = litryn_text_display_style_at(turned, b.style);
        CHECK(a.geometry.line == b.geometry.line && a.geometry.line < flat->line_count &&
              !as.axes[0] && !as.axes[1]);
        if (!in_cell[a.geometry.line])
        {
            CHECK(b.geometry.inline_origin == a.geometry.inline_origin &&
                  b.geometry.block_origin == a.geometry.block_origin && !bs.axes[0] && !bs.axes[1]);
            continue;
        }
        ++moved;
        CHECK(b.geometry.inline_origin == 3 * in / 2 + 7 * in / 2 - a.geometry.inline_origin &&
              b.geometry.block_origin == top + bottom - a.geometry.block_origin &&
              bs.axes[0] == -(INT64_C(1) << 32) && !bs.axes[1]);
    }
    CHECK(moved > 20);
    /* Its caret stands turned with its glyphs (STATUS "Text on a path", turned cells): its regions
     * are outlines carrying the edit target an upright cell's would, which a point inside it finds,
     * and a turned cell's caret ends are its unturned ends turned half over (top below bottom). */
    litryn_inspection_view iv;
    litryn_inspection_work iw;
    CHECK(child->inspection &&
          litryn_native_inspection_get(child->inspection, &iv, &iw) == LITRYN_OK);
    size_t targets = 0, turned_regions = 0;
    for (size_t i = 0; i < iv.region_count; ++i)
    {
        litryn_inspection_region region;
        CHECK(litryn_native_inspection_region(child->inspection, i, &region) == LITRYN_OK);
        CHECK(region.line < turned->line_count);
        if (in_cell[region.line] && region.cluster != SIZE_MAX)
        {
            ++turned_regions;
            CHECK(region.kind == LITRYN_INSPECTION_OUTLINE &&
                  region.edit_state == LITRYN_INSPECTION_EDIT_TARGET);
        }
        targets += region.edit_state == LITRYN_INSPECTION_EDIT_TARGET;
    }
    CHECK(turned_regions && targets);
    size_t ids[8];
    size_t scratch[64];
    litryn_inspection_hit hit;
    const litryn_i64 px = 5 * in / 2, py = (top + bottom) / 2;
    CHECK(litryn_native_inspection_hit(child->inspection, iv.identity, 0, px, py,
                                       (litryn_inspection_scratch){scratch, 64}, ids, 8,
                                       &hit) == LITRYN_OK &&
          hit.edit_state == LITRYN_INSPECTION_EDIT_TARGET);
    const litryn_native_edit *geometry = child->interaction.geometry;
    litryn_native_edit_view ev;
    CHECK(litryn_native_edit_get(geometry, &ev) == LITRYN_OK && ev.bent);
    size_t bent = SIZE_MAX;
    for (size_t i = 0; i < ev.count && bent == SIZE_MAX; ++i)
    {
        litryn_native_edit_cell cell;
        CHECK(litryn_native_edit_read_cell(geometry, i, &cell) == LITRYN_OK);
        bent = cell.bent ? i : SIZE_MAX;
    }
    CHECK(bent != SIZE_MAX);
    litryn_native_edit_stop stop;
    litryn_i64 ends[4];
    litryn_native_edit_bend bend;
    CHECK(litryn_native_edit_stop_get(geometry, ev.identity, 2 * bent, &stop) == LITRYN_OK &&
          litryn_native_edit_stop_ends(geometry, ev.identity, 2 * bent, ends) == LITRYN_OK &&
          litryn_native_edit_bend_get(geometry, bent, &bend) == LITRYN_OK);
    CHECK(bend.axes[0] == -(INT64_C(1) << 32) && !bend.axes[1] && !bend.axes[2] &&
          bend.axes[3] == -(INT64_C(1) << 32) && ends[0] == ends[2] && ends[1] > ends[3] &&
          ends[0] == bend.place[0] - (stop.x - bend.anchor[0]) &&
          ends[1] == bend.place[1] - (stop.top - bend.anchor[1]));
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&svg[k]);
        litryn_native_publication_destroy(publication[k]);
        litryn_publishing_destroy(graph[k]);
        destroy(&f[k]);
    }
    puts("PASS a half-turned cell's glyphs and caret stand turned about its lines' block, all else "
         "in place");
    return true;
}

/* Turned cells with no ink on a line (an empty written cell turned half over, a quarter-turned
 * cell ending in a hard line break) and a turned cell of two paragraphs: the upright text in their
 * column above and below them keeps its edit target where a point lands on it. */
static bool native_table_turned_blank(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,objective:fit-first,align:start)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:4in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:3.5in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a]){\\table(column-widths:[1in,1fr],cell-inset:0in){"
        "\\row{A | Upright above}\n"
        "\\row{B | \\cell(rotation:180deg){}}\n"
        "\\row(min-height:1in){C | \\cell(rotation:90deg){x\\newline{}}}\n"
        "\\row{D | \\cell(rotation:180deg){One.\n\nTwo.}}\n"
        "\\row(min-height:1in){E | \\cell(rotation:270deg){Three.\n\nFour.}}\n"
        "\\row{F | Upright below}}\n\nAfter.}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    const litryn_native_presentation *child = NULL;
    CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication), 0, &child) ==
              LITRYN_OK &&
          child);
    litryn_text_display_view v;
    CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK);
    litryn_inspection_view iv;
    litryn_inspection_work iw;
    CHECK(child->inspection &&
          litryn_native_inspection_get(child->inspection, &iv, &iw) == LITRYN_OK);
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    size_t checked = 0, turned = 0;
    for (size_t i = 0; i < v.line_count; ++i)
    {
        turned += v.lines[i].turned;
        /* The upright lines in the second column: a point on each finds its edit target. */
        if (v.lines[i].turned || v.lines[i].inline_origin != 3 * in / 2 || !v.lines[i].glyph_count)
            continue;
        size_t ids[8];
        size_t scratch[64];
        litryn_inspection_hit hit;
        CHECK(litryn_native_inspection_hit(
                  child->inspection, iv.identity, 0, v.lines[i].inline_origin + in / 20,
                  (v.lines[i].block_start + v.lines[i].block_end) / 2,
                  (litryn_inspection_scratch){scratch, 64}, ids, 8, &hit) == LITRYN_OK);
        if (hit.edit_state != LITRYN_INSPECTION_EDIT_TARGET)
            fprintf(stderr, "turned blank: line %zu hit state %d\n", i, (int)hit.edit_state);
        CHECK(hit.edit_state == LITRYN_INSPECTION_EDIT_TARGET);
        ++checked;
    }
    CHECK(checked == 2 && turned >= 6);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    puts("PASS turned cells with blank lines and of two paragraphs leave upright text its target");
    return true;
}

/* Every `<path data-rule="1 line face left top right bottom"` of a page's SVG, in order. */
static size_t rule_boxes(const litryn_vector *svg, long long boxes[][4], size_t room)
{
    static const char marker[] = "<path data-rule=\"1 ";
    const char *bytes = svg->data;
    size_t n = 0;
    for (size_t i = 0; i + sizeof(marker) - 1 <= svg->length; ++i)
    {
        long long line, face;
        if (memcmp(bytes + i, marker, sizeof(marker) - 1) || n == room ||
            sscanf(bytes + i + sizeof(marker) - 1, "%lld %lld %lld %lld %lld %lld", &line, &face,
                   &boxes[n][0], &boxes[n][1], &boxes[n][2], &boxes[n][3]) != 6)
            continue;
        ++n;
    }
    return n;
}

/* Strike, underline and overline in a turned cell (`rotation`, LANGUAGE_12 §8) are drawn turned
 * with its text, re-derived from the same text set upright in a cell 2in wide: each rule keeps its
 * unturned extent and baseline, and its box in the page's SVG is the upright one's turned as the
 * cell's glyphs are: half a turn about the lines' block, (3.5in + 1.5in - x, top + bottom - y); a
 * quarter, (1.5in + y - t, t + M - (x - 1.5in)), and three quarters, (3in - (y - t), t + x -
 * 1.5in), M the widest line's advance and t the row's top. */
static bool native_table_turned_rules(litryn_font_opentype *fonts)
{
#define RULED_SOURCE(widths, cell) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,objective:fit-first,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:2.5in,inset:0in)\n" \
    "}\n" \
    "\\story(s,through:[a]){\\table(column-widths:" widths ",cell-inset:0in){" \
    "\\row{Name | \\cell(" cell "){Struck \\strike{out}\\newline{}\\underline{under} and " \
    "\\format(overline:true){over}}}}\n\nAfter.}\n"
    static const char *const sources[4] = {RULED_SOURCE("[1in,2in]", "fill:none"),
                                           RULED_SOURCE("[1in,2in]", "rotation:180deg"),
                                           RULED_SOURCE("[1in,1.5in]", "rotation:90deg"),
                                           RULED_SOURCE("[1in,1.5in]", "rotation:270deg")};
#undef RULED_SOURCE
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    fixture f[4];
    litryn_vector svg[4];
    litryn_native_publication *publication[4] = {0};
    litryn_publishing *graph[4] = {0};
    litryn_text_display_view v[4];
    long long boxes[4][8][4];
    size_t counts[4];
    for (size_t k = 0; k < 4; ++k)
    {
        CHECK(edges_page_svg(fonts, sources[k], &svg[k], &publication[k], &graph[k], &f[k]));
        const litryn_native_presentation *child = NULL;
        CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication[k]), 0,
                                        &child) == LITRYN_OK &&
              child);
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v[k]) ==
              LITRYN_OK);
        counts[k] = rule_boxes(&svg[k], boxes[k], 8);
    }
    const litryn_text_display_view *flat = &v[0];
    litryn_layout_unit widest = 0;
    for (size_t i = 0; i < flat->line_count; ++i)
    {
        if (flat->lines[i].inline_origin == 3 * in / 2 && flat->lines[i].block_start < in)
        {
            widest = flat->lines[i].logical_inline_advance > widest
                         ? flat->lines[i].logical_inline_advance
                         : widest;
        }
    }
    CHECK(flat->rule_count == 3 && counts[0] == 3 && widest > in / 2 && widest < 3 * in / 2);
    for (size_t k = 1; k < 4; ++k)
    {
        const litryn_text_display_view *turned = &v[k];
        CHECK(turned->rule_count == 3 && counts[k] == 3);
        litryn_layout_unit top = INT64_MAX, bottom = INT64_MIN;
        for (size_t i = 0; i < turned->line_count; ++i)
        {
            if (turned->lines[i].turned)
            {
                top = turned->lines[i].block_start < top ? turned->lines[i].block_start : top;
                bottom = turned->lines[i].block_end > bottom ? turned->lines[i].block_end : bottom;
            }
        }
        CHECK(top == in / 4);
        for (size_t r = 0; r < 3; ++r)
        {
            const litryn_text_rule *a = &flat->rules[r], *b = &turned->rules[r];
            CHECK(a->kind == b->kind && a->inline_start == b->inline_start &&
                  a->inline_end == b->inline_end && a->baseline == b->baseline && !a->axes[0] &&
                  !a->axes[1] && turned->lines[b->line].turned && (b->axes[0] || b->axes[1]));
            const long long *u = boxes[0][r], *w = boxes[k][r];
            long long want[4];
            if (k == 1)
            {
                want[0] = 5 * in - u[2];
                want[1] = top + bottom - u[3];
                want[2] = 5 * in - u[0];
                want[3] = top + bottom - u[1];
            }
            else if (k == 2)
            {
                want[0] = 3 * in / 2 + u[1] - top;
                want[1] = top + widest - (u[2] - 3 * in / 2);
                want[2] = 3 * in / 2 + u[3] - top;
                want[3] = top + widest - (u[0] - 3 * in / 2);
            }
            else
            {
                want[0] = 3 * in - (u[3] - top);
                want[1] = top + u[0] - 3 * in / 2;
                want[2] = 3 * in - (u[1] - top);
                want[3] = top + u[2] - 3 * in / 2;
            }
            if (memcmp(want, w, sizeof(want)))
                fprintf(stderr,
                        "turned rule %zu/%zu: %lld %lld %lld %lld want %lld %lld %lld %lld\n", k, r,
                        w[0], w[1], w[2], w[3], want[0], want[1], want[2], want[3]);
            CHECK(!memcmp(want, w, sizeof(want)));
        }
    }
    for (size_t k = 0; k < 4; ++k)
    {
        litryn_vector_destroy(&svg[k]);
        litryn_native_publication_destroy(publication[k]);
        litryn_publishing_destroy(graph[k]);
        destroy(&f[k]);
    }
    puts("PASS a strike, an underline and an overline in a cell turned 90, 180 and 270 degrees "
         "stand "
         "turned with its glyphs, each the upright rule's box turned exactly");
    return true;
}

#include "turn_map.h"

/* An inline picture in a turned cell (`rotation`, LANGUAGE_12 §8) turns with its text, re-derived
 * from the same text set upright in a cell 2in wide: its box, placed unturned on its line as an
 * upright cell places it (the same start and baseline), stands turned exactly as the cell's
 * glyphs: half a turn about the lines' block, a quarter at (1.5in + y - t, t + M - (x - 1.5in)),
 * three quarters at (3in - (y - t), t + x - 1.5in), M the widest line's advance (the picture's
 * width counted) and t the row's top; its scope's matrix in the page's SVG is that turn. */
static bool native_table_turned_pictures(litryn_font_opentype *fonts)
{
#define PICTURED_SOURCE(widths, cell) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,objective:fit-first,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\artwork(sq){\\rectangle(x:0in,y:0in,width:0.25in,height:0.3in)}\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:2.5in,inset:0in)\n" \
    "}\n" \
    "\\story(s,through:[a]){\\table(column-widths:" widths ",cell-inset:0in){" \
    "\\row{Name | \\cell(" cell "){Turned \\group(width:0.25in,height:0.3in){\\sq} on\\newline{}" \
    "its side}}}\n\nAfter.}\n"
    static const char *const sources[4] = {PICTURED_SOURCE("[1in,2in]", "fill:none"),
                                           PICTURED_SOURCE("[1in,2in]", "rotation:180deg"),
                                           PICTURED_SOURCE("[1in,1.5in]", "rotation:90deg"),
                                           PICTURED_SOURCE("[1in,1.5in]", "rotation:270deg")};
#undef PICTURED_SOURCE
    static const char *const matrices[4] = {
        NULL, "transform=\"matrix(-1.000000000 0.000000000 0.000000000 -1.000000000 ",
        "transform=\"matrix(0.000000000 -1.000000000 1.000000000 0.000000000 ",
        "transform=\"matrix(0.000000000 1.000000000 -1.000000000 0.000000000 "};
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    fixture f[4];
    litryn_vector svg[4];
    litryn_native_publication *publication[4] = {0};
    litryn_publishing *graph[4] = {0};
    litryn_text_display_view v[4];
    litryn_native_figure figure[4];
    for (size_t k = 0; k < 4; ++k)
    {
        CHECK(edges_page_svg(fonts, sources[k], &svg[k], &publication[k], &graph[k], &f[k]));
        const litryn_native_presentation *child = NULL;
        CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication[k]), 0,
                                        &child) == LITRYN_OK &&
              child);
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v[k]) ==
              LITRYN_OK);
        CHECK(child->figures.length == 1);
        figure[k] = ((const litryn_native_figure *)child->figures.data)[0];
        CHECK(figure[k].in_line && (k ? figure[k].axes[0] || figure[k].axes[1]
                                      : !figure[k].axes[0] && !figure[k].axes[1]));
        CHECK(!matrices[k] || scene_occurrences(&svg[k], matrices[k]) == 1);
    }
    const litryn_text_display_view *flat = &v[0];
    litryn_layout_unit widest = 0;
    for (size_t i = 0; i < flat->line_count; ++i)
    {
        if (flat->lines[i].inline_origin == 3 * in / 2 && flat->lines[i].block_start < in)
        {
            widest = flat->lines[i].logical_inline_advance > widest
                         ? flat->lines[i].logical_inline_advance
                         : widest;
        }
    }
    /* The upright box: from its start on its line, its bottom on the baseline. */
    const litryn_layout_unit w = in / 4, h = 3 * in / 10;
    const litryn_layout_unit x0 = figure[0].inline_start, y1 = flat->lines[figure[0].line].baseline;
    const litryn_layout_unit x1 = x0 + w, y0 = y1 - h;
    CHECK(widest > in / 2 && widest < 3 * in / 2);
    for (size_t k = 1; k < 4; ++k)
    {
        const litryn_text_display_view *turned = &v[k];
        const litryn_native_figure *g = &figure[k];
        const litryn_layout_unit base = turned->lines[g->line].baseline;
        CHECK(turned->lines[g->line].turned && g->inline_start == x0 && base == y1);
        litryn_layout_unit top = INT64_MAX, bottom = INT64_MIN;
        for (size_t i = 0; i < turned->line_count; ++i)
        {
            if (turned->lines[i].turned)
            {
                top = turned->lines[i].block_start < top ? turned->lines[i].block_start : top;
                bottom = turned->lines[i].block_end > bottom ? turned->lines[i].block_end : bottom;
            }
        }
        const litryn_layout_unit t = in / 4;
        /* A quarter turn's row is its widest line deep: "After." starts there. */
        CHECK(top == t &&
              (k == 1 || turned->lines[turned->line_count - 1].block_start == t + widest));
        int64_t a[2], b[2];
        CHECK(litryn_turn_point(g->axes, g->place, g->anchor, x0, y0, a) == LITRYN_OK &&
              litryn_turn_point(g->axes, g->place, g->anchor, x1, y1, b) == LITRYN_OK);
        const int64_t box[4] = {a[0] < b[0] ? a[0] : b[0], a[1] < b[1] ? a[1] : b[1],
                                a[0] < b[0] ? b[0] : a[0], a[1] < b[1] ? b[1] : a[1]};
        int64_t want[4];
        if (k == 1)
        {
            want[0] = 5 * in - x1;
            want[1] = top + bottom - y1;
            want[2] = 5 * in - x0;
            want[3] = top + bottom - y0;
        }
        else if (k == 2)
        {
            want[0] = 3 * in / 2 + y0 - t;
            want[1] = t + widest - (x1 - 3 * in / 2);
            want[2] = 3 * in / 2 + y1 - t;
            want[3] = t + widest - (x0 - 3 * in / 2);
        }
        else
        {
            want[0] = 3 * in - (y1 - t);
            want[1] = t + x0 - 3 * in / 2;
            want[2] = 3 * in - (y0 - t);
            want[3] = t + x1 - 3 * in / 2;
        }
        if (memcmp(box, want, sizeof(want)))
            fprintf(stderr, "turned picture %zu: %lld %lld %lld %lld want %lld %lld %lld %lld\n", k,
                    (long long)box[0], (long long)box[1], (long long)box[2], (long long)box[3],
                    (long long)want[0], (long long)want[1], (long long)want[2], (long long)want[3]);
        CHECK(!memcmp(box, want, sizeof(want)));
    }
    for (size_t k = 0; k < 4; ++k)
    {
        litryn_vector_destroy(&svg[k]);
        litryn_native_publication_destroy(publication[k]);
        litryn_publishing_destroy(graph[k]);
        destroy(&f[k]);
    }
    puts("PASS an inline picture in a cell turned 90, 180 and 270 degrees stands turned with its "
         "glyphs, its box the upright one's turned exactly, its row the widest line deep");
    return true;
}

/* Quarter turns (`rotation: 90deg | 270deg`, LANGUAGE_12 §8), re-derived from the same text set
 * upright in a cell wide enough to hold each of its lines unbroken (2in, no inset): the turned
 * cell's measure M is the widest of those lines (their advance), on every turned line; each glyph
 * at (u, v) from the upright cell's first line's start and top stands, a quarter turned, at
 * (1.5in + v, t + M - u) turned to (0, -1), three quarters at (3in - v, t + u) turned to (0, 1),
 * where 1.5in and 3in are the turned cell's content edges and t its first line's top, the row's
 * top; the row is M deep, with no `min-height`, so the text after the table starts M below the
 * frame's top. In a row whose `min-height` (2in) is deeper, a cell turned a quarter and aligned to
 * the bottom moves down by what the row leaves below M, and the row is 2in deep. */
static bool native_table_quarter(litryn_font_opentype *fonts)
{
#define QUARTER_SOURCE(widths, row, cell) \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,objective:fit-first,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:2.5in,inset:0in)\n" \
    "}\n" \
    "\\story(s,through:[a]){\\table(column-widths:" widths ",cell-inset:0in){" \
    "\\row" row "{Name | \\cell(" cell "){Turned on\\newline{}its side to read}}}\n\nAfter.}\n"
    static const char *const sources[4] = {
        QUARTER_SOURCE("[1in,2in]", "", "fill:none"),
        QUARTER_SOURCE("[1in,1.5in]", "", "rotation:90deg"),
        QUARTER_SOURCE("[1in,1.5in]", "", "rotation:270deg"),
        QUARTER_SOURCE("[1in,1.5in]", "(min-height:2in)", "rotation:90deg,vertical-align:bottom")};
#undef QUARTER_SOURCE
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    fixture f[4];
    litryn_vector svg[4];
    litryn_native_publication *publication[4] = {0};
    litryn_publishing *graph[4] = {0};
    litryn_text_display_view v[4];
    for (size_t k = 0; k < 4; ++k)
    {
        CHECK(edges_page_svg(fonts, sources[k], &svg[k], &publication[k], &graph[k], &f[k]));
        const litryn_native_presentation *child = NULL;
        CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication[k]), 0,
                                        &child) == LITRYN_OK &&
              child);
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v[k]) ==
              LITRYN_OK);
    }
    /* The upright cell's lines (those at 1.5in), their first line's top and widest advance. */
    const litryn_text_display_view *flat = &v[0];
    litryn_layout_unit flat_top = INT64_MAX, widest = 0;
    size_t flat_lines = 0;
    for (size_t i = 0; i < flat->line_count; ++i)
    {
        if (flat->lines[i].inline_origin == 3 * in / 2 && flat->lines[i].block_start < in)
        {
            flat_top =
                flat->lines[i].block_start < flat_top ? flat->lines[i].block_start : flat_top;
            widest = flat->lines[i].logical_inline_advance > widest
                         ? flat->lines[i].logical_inline_advance
                         : widest;
            ++flat_lines;
        }
    }
    CHECK(flat_lines == 2 && flat_top == in / 4 && widest > in / 2 && widest < 3 * in / 2);
    for (size_t k = 1; k < 4; ++k)
    {
        const litryn_text_display_view *turned = &v[k];
        size_t turned_lines = 0;
        for (size_t i = 0; i < turned->line_count; ++i)
        {
            turned_lines += turned->lines[i].turned;
            CHECK(turned->lines[i].turn_measure == (turned->lines[i].turned ? widest : 0));
        }
        CHECK(turned_lines == flat_lines);
        /* After the table: the row's depth below the frame's top, the measure or 2in. */
        const litryn_layout_unit depth = k == 3 ? 2 * in : widest;
        CHECK(turned->lines[turned->line_count - 1].block_start == in / 4 + depth);
        size_t a = 0, moved = 0;
        for (size_t i = 0; i < turned->draw_count; ++i)
        {
            const litryn_text_draw d = litryn_text_display_draw_at(turned, i);
            if (!turned->lines[d.geometry.line].turned)
                continue;
            /* The flat cell's draws in order. */
            litryn_text_draw e;
            do
            {
                CHECK(a < flat->draw_count);
                e = litryn_text_display_draw_at(flat, a++);
            } while (flat->lines[e.geometry.line].inline_origin != 3 * in / 2 ||
                     flat->lines[e.geometry.line].block_start >= in);
            const litryn_text_draw_style st = litryn_text_display_style_at(turned, d.style);
            const litryn_layout_unit u = e.geometry.inline_origin - 3 * in / 2;
            const litryn_layout_unit w = e.geometry.block_origin - flat_top;
            const litryn_layout_unit top = in / 4 + (k == 3 ? 2 * in - widest : 0);
            const litryn_layout_unit x = k != 2 ? 3 * in / 2 + w : 3 * in - w;
            const litryn_layout_unit y = k != 2 ? top + widest - u : top + u;
            if (d.geometry.inline_origin != x || d.geometry.block_origin != y)
                fprintf(stderr, "quarter %zu draw %zu: (%lld, %lld) want (%lld, %lld)\n", k, i,
                        (long long)d.geometry.inline_origin, (long long)d.geometry.block_origin,
                        (long long)x, (long long)y);
            CHECK(d.geometry.inline_origin == x && d.geometry.block_origin == y &&
                  st.axes[0] == 0 && st.axes[1] == (k != 2 ? -1 : 1) * (INT64_C(1) << 32));
            ++moved;
        }
        CHECK(moved > 15);
    }
    for (size_t k = 0; k < 4; ++k)
    {
        litryn_vector_destroy(&svg[k]);
        litryn_native_publication_destroy(publication[k]);
        litryn_publishing_destroy(graph[k]);
        destroy(&f[k]);
    }
    puts(
        "PASS a quarter- and a three-quarter-turned cell's glyphs stand turned along the widest of "
        "its lines, its row that deep, from the same text set upright; in a deeper row, aligned "
        "to its foot");
    return true;
}

/* A quarter-turned cell's measure under the terms the search measures a line by: justified, with
 * protrusion and a first indent (the cell's style's), of two paragraphs and a hard break. No turned
 * line ends but at a hard break or its paragraph's end, every turned line carries the cell's
 * measure, and the widest line needs exactly that measure: its advance (a line ending at a break
 * is neither stretched nor optically fitted) plus the first indent on its paragraph's first line.
 */
static bool native_table_quarter_terms(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,align:justify,protrusion:true)\n"
        "\\style(indented,first-indent:0.25in)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:5in,height:5in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:4in,height:4.5in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a]){\\table(column-widths:[1in,1.5in],cell-inset:0in){"
        "\\row{Name | \\cell(rotation:90deg,style:indented){\"Turned, on its side.\"\\newline{}to "
        "be read.\n\n"
        "A second paragraph, longer.}}}\n\nAfter.}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    const litryn_native_presentation *child = NULL;
    CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication), 0, &child) ==
              LITRYN_OK &&
          child);
    litryn_text_display_view v;
    CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK);
    const litryn_layout_unit indent = LITRYN_LAYOUT_ONE_INCH / 4;
    litryn_layout_unit measure = 0, widest = 0;
    size_t turned = 0;
    for (size_t i = 0; i < v.line_count; ++i)
    {
        const litryn_glyph_geometry_line *l = &v.lines[i];
        if (!l->turned)
        {
            continue;
        }
        ++turned;
        CHECK(l->turn_measure > 0 && (!measure || l->turn_measure == measure));
        measure = l->turn_measure;
        const bool first = !i || v.lines[i - 1].paragraph != l->paragraph;
        const litryn_layout_unit needs = l->logical_inline_advance + (first ? indent : 0);
        if (needs > l->turn_measure)
            fprintf(stderr, "quarter terms: line %zu needs %lld of %lld\n", i, (long long)needs,
                    (long long)l->turn_measure);
        CHECK(needs <= l->turn_measure);
        widest = needs > widest ? needs : widest;
    }
    /* Two lines (the hard break), then the second paragraph's one. */
    CHECK(turned == 3);
    if (widest != measure)
        fprintf(stderr, "quarter terms: widest %lld, measure %lld\n", (long long)widest,
                (long long)measure);
    CHECK(widest == measure);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    puts("PASS a justified, protruding, first-indented quarter-turned cell's widest line needs "
         "exactly its measure, and none breaks but where written");
    return true;
}

/* A table in columns (LANGUAGE_12 §8): in a two- and a three-column paginate and frame, the
 * three-column frame's columns rounding a unit apart, between and below span bands, and in a
 * balanced frame, its cells stand side by side, each a half of the column's measure wide from the
 * column's left (both cells' insets zero), the second cell's line no more than a unit from where
 * the narrowest column puts it. */
static bool native_table_columns(litryn_font_opentype *fonts)
{
#define COLUMNS_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:10pt,leading:13pt,space-before:0pt," \
    "space-after:0pt,objective:fit-first,align:start)\n" \
    "\\style(wide,span:all)\n"
#define COLUMNS_TABLE "\\table(cell-inset:0in){\\row{Alpha | Beta}}"
    static const char *const sources[] = {
        COLUMNS_HEAD "\\document(style:basic,size:a5,margin:18mm)\n"
                     "\\paginate(story,columns:2,gutter:6mm){Before.\n\n" COLUMNS_TABLE
                     "\n\nAfter.}\n",
        COLUMNS_HEAD "\\document(style:basic,size:a5,margin:17mm)\n"
                     "\\paginate(story,columns:3,gutter:0.1in){Before.\n\n" COLUMNS_TABLE
                     "\n\nAfter.}\n",
        COLUMNS_HEAD "\\document(style:basic)\n"
                     "\\page(p,width:5in,height:4in,bleed:0in){\n"
                     "  \\frame(a,x:0.5in,y:0.5in,width:3in,height:2in,inset:0in,columns:2,"
                     "gutter:0.25in)\n}\n"
                     "\\story(s,through:[a]){Before.\n\n" COLUMNS_TABLE "\n\nAfter.}\n",
        COLUMNS_HEAD "\\document(style:basic)\n"
                     "\\page(p,width:5in,height:4in,bleed:0in){\n"
                     "  \\frame(a,x:0.5in,y:0.5in,width:3in,height:2in,inset:0in,columns:3,"
                     "gutter:0.1in)\n}\n"
                     "\\story(s,through:[a]){Before.\n\n" COLUMNS_TABLE "\n\nAfter.}\n",
        COLUMNS_HEAD "\\document(style:basic)\n"
                     "\\page(p,width:5in,height:4in,bleed:0in){\n"
                     "  \\frame(a,x:0.5in,y:0.5in,width:3in,height:2in,inset:0in,columns:2,"
                     "gutter:0.25in)\n}\n"
                     "\\story(s,through:[a]){\\block(wide){Title.}\n\nBefore.\n\n" COLUMNS_TABLE
                     "\n\n\\block(wide){Between.}\n\n" COLUMNS_TABLE "\n\nAfter.}\n",
        COLUMNS_HEAD "\\document(style:basic)\n"
                     "\\page(p,width:5in,height:4in,bleed:0in){\n"
                     "  \\frame(a,x:0.5in,y:0.5in,width:3in,height:2in,inset:0in,columns:3,"
                     "gutter:0.1in,column-balance:true)\n}\n"
                     "\\story(s,through:[a]){One.\n\nTwo.\n\nThree.\n\n" COLUMNS_TABLE
                     "\n\nAfter.}\n",
    };
#undef COLUMNS_HEAD
#undef COLUMNS_TABLE
    for (size_t k = 0; k < sizeof(sources) / sizeof(sources[0]); ++k)
    {
        fixture f;
        litryn_vector svg;
        litryn_native_publication *publication = NULL;
        litryn_publishing *graph = NULL;
        if (!edges_page_svg(fonts, sources[k], &svg, &publication, &graph, &f))
            fprintf(stderr, "table in columns, case %zu: refused\n", k);
        CHECK(publication);
        const litryn_native_presentation *child = NULL;
        CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication), 0, &child) ==
                  LITRYN_OK &&
              child);
        litryn_text_display_view v;
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK &&
              v.line_boxes);
        size_t rows = 0;
        for (size_t i = 0; i + 1 < v.line_count; ++i)
        {
            const litryn_line_box *box = &v.line_boxes[i];
            if (v.lines[i].block_start != v.lines[i + 1].block_start ||
                box->left != v.line_boxes[i + 1].left)
            {
                continue;
            }
            /* Alpha at its column's left, Beta half the table's width on. */
            const litryn_layout_unit half = child->table_measure / 2;
            const litryn_layout_unit step = v.lines[i + 1].inline_origin - v.lines[i].inline_origin;
            CHECK(v.lines[i].inline_origin == box->left && step >= half - 1 && step <= half + 1 &&
                  child->table_measure <= box->right - box->left &&
                  box->right - box->left - child->table_measure <= 1);
            ++rows;
            ++i;
        }
        if (rows != (k == 4 ? 2u : 1u))
            fprintf(stderr, "table in columns, case %zu: %zu rows side by side\n", k, rows);
        CHECK(rows == (k == 4 ? 2u : 1u));
        litryn_vector_destroy(&svg);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
    puts("PASS a table in two and three columns of paginates and frames, columns a unit apart, "
         "between span bands and in a balanced frame");
    return true;
}

/* A table's rows move (LANGUAGE_12 §8): a row that does not fit what is left of frame a moves to
 * frame b's top, the rest of the table with it, its first row kept with a caption before it, or
 * when only its row's least height overflows; one taller than every frame is overset, and so is
 * what follows it. Lines are 18pt (0.25in); frame a holds four, from 0.25in, frame b from 1.5in. */
static bool native_table_moves(litryn_font_opentype *fonts)
{
#define MOVES_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,objective:fit-first,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n" \
    "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n" \
    "}\n" \
    "\\story(s,through:[a,b]){One.\n\nTwo.\n\nThree.\n\n"
#define BALANCE_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,objective:fit-first,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:2in,inset:0in,columns:2,gutter:0.5in," \
    "column-balance:true)\n" \
    "}\n" \
    "\\story(s,through:[a]){One.\n\nTwo.\n\n"
#define SPLIT_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,objective:fit-first,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\style(two,split:2,split-gutter:0.25in)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:2in,inset:0in,columns:2,gutter:0.5in," \
    "column-balance:true)\n" \
    "}\n" \
    "\\story(s,through:[a]){"

    static const struct
    {
        const char *source;
        size_t lines;
        long long tops[9]; /* Each placed line's top, in quarters of an inch. */
    } cases[] = {
        /* The table breaks between its rows: the first fits in frame a, the second does not. */
        {MOVES_HEAD "\\table(cell-inset:0in){\\row{A | B}\n\\row{C | D}}\n\nAfter.}\n",
         8,
         {1, 2, 3, 4, 4, 6, 6, 7}},
        {MOVES_HEAD "\\table(cell-inset:0in){\\caption{Cap.}\n\\row{A | B}\n\\row{C | D}}\n\n"
                    "After.}\n",
         9,
         {1, 2, 3, 6, 7, 7, 8, 8, 9}},
        {MOVES_HEAD "\\table(cell-inset:0in){\\row(min-height:0.5in){A | B}}\n\nAfter.}\n",
         6,
         {1, 2, 3, 6, 6, 8}},
        {MOVES_HEAD "\\table(cell-inset:0in){\\row(min-height:1.5in){A | B}}\n\nAfter.}\n",
         3,
         {1, 2, 3}},
        /* Balanced columns (column-balance): plain lines balance, a table's stay as placed. */
        {BALANCE_HEAD "A.\n\nB.\n\nAfter.}\n", 5, {1, 2, 3, 1, 2}},
        {BALANCE_HEAD "\\table(cell-inset:0in){\\row{A | B}}\n\nAfter.}\n", 5, {1, 2, 3, 3, 4}},
        /* A split paragraph's lanes, then a table's cells, each side by side, unbalanced. */
        {SPLIT_HEAD "\\block(two){A\\newline{}B\\newline{}C\\newline{}D}\n\n"
                    "\\table(cell-inset:0in){\\row{E | F}}\n\nAfter.}\n",
         7,
         {1, 2, 1, 2, 3, 3, 4}},
    };

#undef MOVES_HEAD
#undef BALANCE_HEAD
#undef SPLIT_HEAD
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k)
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
            same = v.lines[i].block_start == cases[k].tops[i] * in / 4;
        }
        if (!same)
        {
            fprintf(stderr, "table move case %zu: %zu lines\n", k, v.line_count);
            for (size_t i = 0; i < v.line_count; ++i)
                fprintf(stderr, "  line %zu top %lld\n", i, (long long)v.lines[i].block_start);
        }
        CHECK(same);
        litryn_vector_destroy(&svg);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
    puts("PASS a table's row that does not fit moves to the next frame, with its caption; one "
         "taller than every frame is overset");
    return true;
}

/* Where a story's lines go by the rule of LANGUAGE_12 §8, worked out apart from layout: regions
 * a (1in), b (1in) on page 1 and c (1.5in) on page 2, in quarters of an inch (one 18pt line); a
 * group (a paragraph's line, or rows kept together: header rows with the first body row, the last
 * body row with the footer rows) stands where the last one ended when it fits there, else at the
 * top of the first region it fits from its top, else it and all that follows are overset. A body
 * row group opening another region than the row before continues the table: it stands below the
 * header rows' extent, repeated there (refused when that leaves no room). Once the table has
 * broken, every body row ends the footer rows' extent above its region's end, where they are
 * repeated: the table is placed again holding that back. Each row's first cell holds its
 * `heights[k]` lines, its second cell one. */
typedef struct table_break_line
{
    long long top;
    size_t page;
} table_break_line;

static size_t table_break_place(size_t prefix, const unsigned *heights, size_t rows,
                                unsigned header, unsigned footer, long long reserve,
                                table_break_line *out, size_t *parts, bool *continued,
                                bool *refused)
{
    static const long long tops[] = {1, 6, 1}, extents[] = {4, 4, 6};
    static const size_t pages[] = {0, 0, 1};
    size_t region = 0, n = 0, last_region = SIZE_MAX, row_region = SIZE_MAX;
    long long used = 0, repeated = 0;
    bool overset = false;
    *parts = 0;
    *continued = *refused = false;
    for (size_t k = 0; k < header; ++k)
    {
        repeated += heights[k];
    }
    /* Groups: prefix paragraphs, then rows [from, to), then After. */
    size_t group_rows[16][2];
    size_t groups = 0;
    for (size_t k = 0; k < rows;)
    {
        size_t to = k + 1;
        if (k < header)
        {
            to = header < rows ? header + 1 : rows; /* Header rows and the first body row. */
        }
        if (footer && to < rows && to + footer >= rows)
        {
            to = rows; /* The last body row and the footer rows. */
        }
        group_rows[groups][0] = k;
        group_rows[groups++][1] = to;
        k = to;
    }
    for (size_t g = 0; g < prefix + groups + 1 && !overset; ++g)
    {
        const bool table = g >= prefix && g < prefix + groups;
        const size_t from = table ? group_rows[g - prefix][0] : 0;
        const size_t to = table ? group_rows[g - prefix][1] : 0;
        for (;;)
        {
            if (used == extents[region])
            {
                used = 0;
                overset = ++region == 3;
            }
            if (overset)
            {
                break;
            }
            if (table && !from && header && reserve && reserve >= extents[region] - repeated)
            {
                *refused = true; /* No room beside the header rows and the footer rows. */
                return 0;
            }
            long long at = used;
            const bool continues = table && from >= header && from > 0 && region != row_region;
            if (continues)
            {
                if (repeated >= extents[region] || reserve >= extents[region] - repeated)
                {
                    *refused = true;
                    return 0;
                }
                at = repeated;
            }
            long long end = at;
            bool fits = true;
            for (size_t k = from; table && k < to; ++k)
            {
                end += heights[k];
                fits &= end <= extents[region] - (k >= header && k + footer < rows ? reserve : 0);
            }
            fits &= table || used + 1 <= extents[region];
            if (fits)
            {
                *continued |= continues;
                used = at;
                break;
            }
            used = 0;
            overset = ++region == 3;
            if (overset)
            {
                break;
            }
        }
        if (overset)
        {
            break;
        }
        if (!table)
        {
            out[n++] = (table_break_line){tops[region] + used, pages[region]};
            ++used;
            continue;
        }
        *parts += region != last_region;
        last_region = row_region = region;
        for (size_t k = from; k < to; ++k)
        {
            for (unsigned l = 0; l < heights[k]; ++l)
            {
                out[n++] = (table_break_line){tops[region] + used + l, pages[region]};
            }
            out[n++] = (table_break_line){tops[region] + used, pages[region]};
            used += heights[k];
        }
    }
    return n;
}

static size_t table_break_oracle(size_t prefix, const unsigned *heights, size_t rows,
                                 unsigned header, unsigned footer, table_break_line *out,
                                 size_t *parts, bool *refused)
{
    long long footers = 0;
    for (size_t k = rows - footer; k < rows; ++k)
    {
        footers += heights[k];
    }
    bool continued = false;
    size_t n = table_break_place(prefix, heights, rows, header, footer, 0, out, parts, &continued,
                                 refused);
    if (!*refused && continued && footers)
    {
        n = table_break_place(prefix, heights, rows, header, footer, footers, out, parts,
                              &continued, refused);
    }
    return n;
}

/* A table breaks between rows across frames and pages (LANGUAGE_12 §8): every placement of nine
 * rows of one and two lines, after zero to five paragraphs, with and without a header and a
 * footer row, against table_break_oracle; each part is painted as a table of its own. */
static bool native_table_breaks(litryn_font_opentype *fonts)
{
    static const unsigned shape[] = {1, 1, 2, 1, 1, 2, 1, 1, 1};
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    size_t split = 0, overset = 0; /* Cases of three parts, and of rows overset. */
    for (unsigned header = 0; header < 2; ++header)
    {
        for (unsigned footer = 0; footer < 2; ++footer)
        {
            for (size_t prefix = 0; prefix < 6; ++prefix)
            {
                char source[2048];
                int at =
                    snprintf(source, sizeof(source),
                             "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,"
                             "space-before:0pt,space-after:0pt,objective:fit-first,align:start)\n"
                             "\\document(style:basic)\n"
                             "\\page(p,width:4in,height:3in,bleed:0in){\n"
                             "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n"
                             "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n"
                             "}\n"
                             "\\page(q,width:4in,height:3in,bleed:0in){\n"
                             "  \\frame(c,x:0.5in,y:0.25in,width:3in,height:1.5in,inset:0in)\n"
                             "}\n"
                             "\\story(s,through:[a,b,c]){");
                for (size_t k = 0; k < prefix; ++k)
                {
                    at += snprintf(source + at, sizeof(source) - (size_t)at, "P%zu.\n\n", k);
                }
                at += snprintf(source + at, sizeof(source) - (size_t)at,
                               "\\table(cell-inset:0in,stroke:black,header-rows:%u,"
                               "footer-rows:%u){",
                               header, footer);
                for (size_t k = 0; k < sizeof(shape) / sizeof(shape[0]); ++k)
                {
                    at += snprintf(source + at, sizeof(source) - (size_t)at,
                                   shape[k] == 2 ? "\\row{R%zu\\newline{}more | x}\n"
                                                 : "\\row{R%zu | x}\n",
                                   k);
                }
                snprintf(source + at, sizeof(source) - (size_t)at, "}\n\nAfter.}\n");
                table_break_line want[64];
                size_t parts = 0;
                bool refused = false;
                const size_t count =
                    table_break_oracle(prefix, shape, sizeof(shape) / sizeof(shape[0]), header,
                                       footer, want, &parts, &refused);
                CHECK(!refused);
                fixture f;
                litryn_vector svg;
                litryn_native_publication *publication = NULL;
                litryn_publishing *graph = NULL;
                CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
                const litryn_native_presentation *child = NULL;
                CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication), 0,
                                                &child) == LITRYN_OK &&
                      child);
                litryn_text_display_view v;
                CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) ==
                      LITRYN_OK);
                bool same = v.line_count == count;
                for (size_t i = 0; same && i < count; ++i)
                {
                    same = v.lines[i].block_start == want[i].top * in / 4 &&
                           v.lines[i].page == want[i].page;
                }
                if (!same)
                {
                    fprintf(stderr, "table break header %u footer %u prefix %zu: %zu lines, %zu\n",
                            header, footer, prefix, v.line_count, count);
                    for (size_t i = 0; i < v.line_count || i < count; ++i)
                        fprintf(
                            stderr, "  line %zu: page %zu top %lld, want page %zu top %lld\n", i,
                            i < v.line_count ? v.lines[i].page : SIZE_MAX,
                            i < v.line_count ? (long long)(v.lines[i].block_start * 4 / in) : -1LL,
                            i < count ? want[i].page : SIZE_MAX, i < count ? want[i].top : -1LL);
                }
                CHECK(same);
                /* One part a column its placed rows stand in, each painted from its first line. */
                size_t anchors = 0;
                for (size_t i = 0; i < child->line_tables.length; ++i)
                {
                    anchors += ((const size_t *)child->line_tables.data)[i] != 0;
                }
                if (anchors != parts)
                    fprintf(stderr, "table break header %u footer %u prefix %zu: %zu parts, %zu\n",
                            header, footer, prefix, anchors, parts);
                CHECK(anchors == parts);
                split += parts == 3;
                overset += count < prefix + 21;
                litryn_vector_destroy(&svg);
                litryn_native_publication_destroy(publication);
                litryn_publishing_destroy(graph);
                destroy(&f);
            }
        }
    }
    CHECK(split && overset);
    puts("PASS a table breaks between rows across frames and pages, header rows with the first "
         "body row and the last with footer rows, as first fit over its rows");
    return true;
}

/* Repeated rows' limits (LANGUAGE_12 §8). Refused at the table's first row (problem
 * TABLE_ROWS): header rows taller than the 1in frame at whose top they stand, and header and
 * footer rows that leave no room for a row in the frames the table continues in. A row whose
 * cells' top inset fits what is left of frame a but not its line opens at frame b's top (its
 * floor), as placement requires. */
static bool native_table_repeat_limits(litryn_font_opentype *fonts)
{
#define LIMITS_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,objective:fit-first,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n" \
    "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n" \
    "}\n"
    static const char *const refused[] = {
        LIMITS_HEAD "\\story(s,through:[a,b]){\\table(cell-inset:0in,header-rows:1){"
                    "\\row{H0\\newline{}1\\newline{}2\\newline{}3\\newline{}4 | h}\n"
                    "\\row{A | B}}}\n",
        LIMITS_HEAD "\\story(s,through:[a,b]){\\table(cell-inset:0in,header-rows:1,"
                    "footer-rows:1){\\row{H0\\newline{}1 | h}\n\\row{A | B}\n\\row{C | D}\n"
                    "\\row{E | F}\n\\row{G\\newline{}g | f}}}\n",
    };
    for (size_t k = 0; k < sizeof(refused) / sizeof(refused[0]); ++k)
    {
        fixture f;
        litryn_publishing_report graph;
        litryn_document_report document;
        litryn_native_presentation p;
        litryn_native_report report;
        litryn_result result;
        CHECK(split_capture(fonts, refused[k], &f, &graph, &document, &p, &report, &result));
        const size_t at = (size_t)(strstr(refused[k], "H0") - refused[k]);
        if (result != LITRYN_ERROR_INVALID_ARGUMENT ||
            report.hint != LITRYN_PUBLISHING_HINT_TABLE_ROWS)
            fprintf(stderr, "repeated rows case %zu: result %d hint %d refusal %d\n", k,
                    (int)result, (int)report.hint, (int)report.layout.refusal);
        CHECK(result == LITRYN_ERROR_INVALID_ARGUMENT && report.has_origin &&
              report.hint == LITRYN_PUBLISHING_HINT_TABLE_ROWS &&
              report.layout.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_ROWS &&
              report.origin.start <= at && at < report.origin.start + report.origin.length + 1);
        litryn_native_presentation_destroy(&p);
        litryn_document_destroy(document.result);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    const litryn_layout_unit two = (2 * in + 36) / 72;
    {
        static const char moved[] =
            LIMITS_HEAD "\\story(s,through:[a,b]){One.\n\nTwo.\n\nThree.\n\n"
                        "\\table(cell-inset:(top:2pt,right:0pt,bottom:0pt,left:0pt)){"
                        "\\row{A | B}\n\\row{C | D}}}\n";
        fixture f;
        litryn_vector svg;
        litryn_native_publication *publication = NULL;
        litryn_publishing *graph = NULL;
        CHECK(edges_page_svg(fonts, moved, &svg, &publication, &graph, &f));
        const litryn_native_presentation *child = NULL;
        CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication), 0, &child) ==
                  LITRYN_OK &&
              child);
        litryn_text_display_view v;
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK &&
              v.line_count == 7);
        if (v.lines[3].block_start != 6 * in / 4 + two)
            fprintf(stderr, "a row on from its inset: %lld\n", (long long)v.lines[3].block_start);
        CHECK(v.lines[3].block_start == 6 * in / 4 + two &&
              v.lines[4].block_start == 6 * in / 4 + two &&
              v.lines[5].block_start == 7 * in / 4 + 2 * two);
        litryn_vector_destroy(&svg);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
#undef LIMITS_HEAD
    puts("PASS repeated rows: a header taller than its column and header and footer rows leaving "
         "no room refused at the table; a row on from its inset");
    return true;
}

/* Header and footer rows repeated after every break (LANGUAGE_12 §8): with a footer row held back,
 * frame a holds the header and two body rows, b and c on the next page two and one, each part
 * after a break below the header's line repeated at its top and each part before one above the
 * footer's line repeated below its last row. Their lines are painted again there (the records
 * the scene orders among the lines: which line, its page and offset), as paint only, and each
 * part's table fill covers them; the PDF is deterministic and its repeated text untagged. */
static bool native_table_repeated(litryn_font_opentype *fonts, const char *proof_path)
{
    static const char source[] =
        "\\let(sand:(r:222,g:203,b:164))\n"
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,objective:fit-first,align:start)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n"
        "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n"
        "}\n"
        "\\page(q,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(c,x:0.5in,y:0.25in,width:3in,height:1.5in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a,b,c]){\\table(cell-inset:0in,fill:sand,header-rows:1,"
        "footer-rows:1){\\row{Head | Note}\n\\row{A | 1}\n\\row{B | 2}\n\\row{C | 3}\n"
        "\\row{D | 4}\n\\row{E | 5}\n\\row{Foot | End}}}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    const litryn_native_presentation *child = NULL;
    CHECK(litryn_native_scene_child(scene, 0, &child) == LITRYN_OK && child);
    litryn_text_display_view v;
    CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK);
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH, q = in / 4;
    /* Head, Note, A, 1, B, 2 in a; C, 3, D, 4 in b below a line left for Head; E, 5, Foot, End
     * in c, likewise. */
    static const long long tops[14] = {1, 1, 2, 2, 3, 3, 7, 7, 8, 8, 2, 2, 3, 3};
    CHECK(v.line_count == 14);
    for (size_t i = 0; i < 14; ++i)
    {
        if (v.lines[i].block_start != tops[i] * q)
            fprintf(stderr, "repeated rows line %zu at %lld\n", i,
                    (long long)(v.lines[i].block_start / (q / 4)));
        CHECK(v.lines[i].block_start == tops[i] * q && v.lines[i].page == (i < 10 ? 0u : 1u));
    }

    /* Head and Note before C (line 6) and before E (line 10); Foot and End after 2 (line 5) and
     * after 4 (line 9). */
    static const struct
    {
        size_t line, anchor, page;
        long long offset; /* In quarters of an inch. */
        bool after;
    } want[8] = {{12, 5, 0, 1, true},  {13, 5, 0, 1, true}, {0, 6, 0, 5, false},
                 {1, 6, 0, 5, false},  {12, 9, 0, 6, true}, {13, 9, 0, 6, true},
                 {0, 10, 1, 0, false}, {1, 10, 1, 0, false}};

    const litryn_native_table_repeat *r = child->table_repeats.data;
    CHECK(child->table_repeats.length == 8);
    size_t glyphs = 0, repeated = 0;
    for (size_t i = 0; i < 10; ++i)
    {
        glyphs += v.lines[i].glyph_count; /* The first page's: the SVG is that page's. */
    }
    for (size_t k = 0; k < 8; ++k)
    {
        bool found = false;
        for (size_t j = 0; j < 8 && !found; ++j)
        {
            found = r[j].line == want[k].line && r[j].anchor == want[k].anchor &&
                    r[j].page == want[k].page && r[j].block_offset == want[k].offset * q &&
                    r[j].inline_offset == 0 && r[j].after == want[k].after;
        }
        if (!found)
            fprintf(stderr, "repeated rows: no record %zu\n", k);
        CHECK(found);
        repeated += want[k].page ? 0 : v.lines[want[k].line].glyph_count;
    }
    /* Each repetition stands in a band of its column the inspection finds read-only, generated
     * paint with no edit target: frame b's header band from b's top, a line high. */
    litryn_inspection_view iv;
    litryn_inspection_work iw;
    CHECK(child->inspection &&
          litryn_native_inspection_get(child->inspection, &iv, &iw) == LITRYN_OK);
    size_t bands = 0;
    litryn_inspection_region band = {0};
    for (size_t i = 0; i < iv.region_count; ++i)
    {
        litryn_inspection_region region;
        CHECK(litryn_native_inspection_region(child->inspection, i, &region) == LITRYN_OK);
        if (region.edit_state == LITRYN_INSPECTION_EDIT_REPEATED)
        {
            CHECK(region.kind == LITRYN_INSPECTION_BLANK && !region.edit_target);
            band = region.line == 6 ? region : band;
            ++bands;
        }
    }
    CHECK(bands == 4 && band.page == 0 && band.top == 6 * q && band.bottom == 7 * q);
    size_t ids[8];
    size_t scratch[64];
    litryn_inspection_hit hit;
    CHECK(litryn_native_inspection_hit(child->inspection, iv.identity, 0, band.left + q,
                                       band.top + q / 2, (litryn_inspection_scratch){scratch, 64},
                                       ids, 8, &hit) == LITRYN_OK &&
          hit.region_count && hit.edit_state == LITRYN_INSPECTION_EDIT_REPEATED);
    /* Every glyph of the first page once, and the lines repeated there once more. */
    if (scene_occurrences(&svg, "<use ") != glyphs + repeated)
        fprintf(stderr, "repeated rows: %zu glyphs drawn, %zu + %zu\n",
                scene_occurrences(&svg, "<use "), glyphs, repeated);
    CHECK(scene_occurrences(&svg, "<use ") == glyphs + repeated);
    /* Frame b's part filled from b's top, where the header row is repeated. */
    CHECK(scene_occurrences(&svg, "\" d=\"M 0.500000000 1.500000000 L 3.500000000 1.500000000 ") ==
          1);
    /* Every glyph the page draws, repeated ones included, has its outline defined there (the
     * bytes end with a NUL for the search, which reads to it). */
    CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
    for (const char *at = strstr((const char *)svg.data, "href=\"#"); at;
         at = strstr(at + 1, "href=\"#"))
    {
        char id[64];
        const char *from = at + 7, *end = strchr(from, '"');
        CHECK(end && (size_t)(end - from) < sizeof(id) - 8);
        snprintf(id, sizeof(id), "id=\"%.*s\"", (int)(end - from), from);
        if (!scene_occurrences(&svg, id))
            fprintf(stderr, "repeated rows: no definition %s\n", id);
        CHECK(scene_occurrences(&svg, id) == 1);
    }
    litryn_vector_destroy(&svg);
    CHECK(scene_pdf_checks(scene, proof_path, "repeated-rows", 2, 0, 0));
    /* Its repeated lines are untagged pagination artifacts, each its own sequence; the lines
     * written are tagged. */
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    if (scene_occurrences(&pdf, "/Artifact << /Type /Pagination >> BDC") != 8)
        fprintf(stderr, "repeated rows: %zu artifacts\n",
                scene_occurrences(&pdf, "/Artifact << /Type /Pagination >> BDC"));
    CHECK(scene_occurrences(&pdf, "/Artifact << /Type /Pagination >> BDC") == 8);
    litryn_vector_destroy(&pdf);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    puts("PASS header and footer rows repeated after every break: their lines painted again at "
         "each part's top and foot, inside its fill, in SVG and PDF");
    return true;
}

/* Repeated rows with the default cell insets, a header row of a least height and a bottom-aligned
 * header cell, in two-column frames on two pages, with and without a baseline grid (whose rule
 * leaves a table's rows, written or repeated, at their leading), in the band of columns below a
 * spanning paragraph, and in frames that balance their columns (holding a table, they do not): each
 * repeated header stands at its part's column's top, and the part's first body row stands below it
 * exactly as the first body row stands below the header written; each repeated footer stands right
 * below its part's last row. */
static bool native_table_repeat_columns(litryn_font_opentype *fonts)
{
    /* Plain, with a baseline grid, below a spanning paragraph (a band of columns under a span
     * band) and in balanced frames. */
    for (unsigned variant = 0; variant < 4; ++variant)
    {
        const bool grid = variant == 1;
        const char *balance = variant == 3 ? ",column-balance:true" : "";
        char source[4096];
        int at = snprintf(
            source, sizeof(source),
            "\\style(basic,font-family:\"Tinos\",font-size:10pt,leading:13pt,"
            "space-before:0pt,space-after:0pt,objective:fit-first,align:start%s)\n"
            "\\style(wide,span:all)\n"
            "\\document(style:basic%s)\n"
            "\\page(p,width:4in,height:3in,bleed:0in){\\frame(a,x:0.25in,y:0.25in,"
            "width:3.5in,height:2.5in,inset:0in,columns:2,gutter:0.25in%s)}\n"
            "\\page(q,width:4in,height:3in,bleed:0in){\\frame(b,x:0.25in,y:0.25in,"
            "width:3.5in,height:2.5in,inset:0in,columns:2,gutter:0.25in%s)}\n"
            "\\story(s,through:[a,b]){%s\n\n\\table(header-rows:1,footer-rows:1,stroke:black){"
            "\\row(min-height:0.4in){Head | \\cell(vertical-align:bottom){Low}}\n",
            grid ? ",baseline-grid-align:true" : "", grid ? ",baseline-grid:18pt" : "", balance,
            balance, variant == 2 ? "\\block(wide){Before.}" : "Before.");
        for (int k = 0; k < 24; ++k)
        {
            at += snprintf(source + at, sizeof(source) - (size_t)at, "\\row{Row %d | %d}\n", k, k);
        }
        snprintf(source + at, sizeof(source) - (size_t)at, "\\row{Foot | End}}\n\nAfter.}\n");
        fixture f;
        litryn_vector svg;
        litryn_native_publication *publication = NULL;
        litryn_publishing *graph = NULL;
        CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
        const litryn_native_presentation *child = NULL;
        CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication), 0, &child) ==
                  LITRYN_OK &&
              child);
        litryn_text_display_view v;
        CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK &&
              v.line_boxes);
        /* Lines: Before, Head, Low, Row 0, 0, ...: the header's first line is 1, the first body
         * row's 3, the footer's first the last but two. */
        if (v.line_count != 1 + 2 + 48 + 2 + 1)
            fprintf(stderr, "repeated rows in columns, variant %u: %zu lines on %zu pages\n",
                    variant, v.line_count, v.page_count);
        CHECK(v.line_count == 1 + 2 + 48 + 2 + 1);
        const size_t head = 1, body = 3, foot = v.line_count - 3;
        const litryn_layout_unit below = v.lines[body].block_start - v.lines[head].block_start;
        const litryn_native_table_repeat *r = child->table_repeats.data;
        size_t heads = 0, feet = 0, pages = 0;
        for (size_t k = 0; k < child->table_repeats.length; ++k)
        {
            const litryn_line_box column = v.line_boxes[r[k].anchor];
            pages = r[k].page > pages ? r[k].page : pages;
            CHECK(r[k].page == v.lines[r[k].anchor].page &&
                  r[k].inline_offset == column.left - v.line_boxes[r[k].line].left);
            if (r[k].line == head)
            {
                /* At its column's top less the header's inset, the body row below as written. */
                const litryn_layout_unit copy = v.lines[head].block_start + r[k].block_offset;
                if (v.lines[r[k].anchor].block_start - copy != below || copy < column.top)
                    fprintf(stderr, "repeated header at %lld, anchor %lld, column %lld\n",
                            (long long)copy, (long long)v.lines[r[k].anchor].block_start,
                            (long long)column.top);
                CHECK(!r[k].after && v.lines[r[k].anchor].block_start - copy == below &&
                      copy >= column.top &&
                      copy - column.top == v.lines[head].block_start - v.lines[head - 1].block_end);
                ++heads;
            }
            if (r[k].line == foot)
            {
                /* Right below its part's last row: as far below the anchor's line as the footer
                 * written is below the row before it. */
                const litryn_layout_unit copy = v.lines[foot].block_start + r[k].block_offset;
                CHECK(r[k].after && copy > v.lines[r[k].anchor].block_end &&
                      copy - v.lines[r[k].anchor].block_end ==
                          v.lines[foot].block_start - v.lines[foot - 1].block_end);
                ++feet;
            }
        }
        if (!heads || heads != feet || pages != 1)
            fprintf(stderr,
                    "repeated rows in columns, variant %u: %zu headers, %zu footers, last page "
                    "%zu\n",
                    variant, heads, feet, pages);
        CHECK(heads && heads == feet && pages == 1);
        if (grid)
        {
            /* With a baseline grid the rows keep their leading and the paragraph after the table
             * stands on the grid: its baseline a whole number of 18pt steps below its column's top,
             * within the grid's tolerance. */
            const size_t after = v.line_count - 1;
            const litryn_layout_unit step = (18 * LITRYN_LAYOUT_ONE_INCH + 36) / 72;
            const litryn_layout_unit down = v.lines[after].baseline - v.line_boxes[after].top;
            const litryn_layout_unit off = down % step;
            if (off > (litryn_layout_unit)1 << 16 && step - off > (litryn_layout_unit)1 << 16)
                fprintf(stderr, "after the table, off the grid by %lld\n", (long long)off);
            CHECK(off <= (litryn_layout_unit)1 << 16 || step - off <= (litryn_layout_unit)1 << 16);
        }
        litryn_vector_destroy(&svg);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
    puts("PASS repeated rows in two-column frames with insets, a least height and a bottom "
         "cell, on a baseline grid, below a span and in balanced frames: each header at its "
         "column's top, each body row below it and each footer below its part as written");
    return true;
}

/* `alternate-fill` (LANGUAGE_12 §8): the second, fourth and sixth body rows take it, counted from
 * the first body row across the break into frame b, the repeated header row not counted and not
 * filled; a row's own fill is painted over it. Lines are 18pt (0.25in): frame a holds the header
 * and three body rows from 0.25in, frame b the repeated header and three more from 1.5in. */
static bool native_table_alternate(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\let(sand:(r:222,g:203,b:164))\n"
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,objective:fit-first,align:start)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n"
        "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a,b]){\\table(cell-inset:0in,alternate-fill:sand,header-rows:1){"
        "\\row{Head | h}\n\\row{A | 0}\n\\row{B | 1}\n\\row{C | 2}\n"
        "\\row(fill:black){D | 3}\n\\row{E | 4}\n\\row{F | 5}}}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    /* B (0.75in), D (1.75in, under its own black fill) and F (2.25in). */
    static const char *const rows[3] = {
        "\" d=\"M 0.500000000 0.750000000 L 3.500000000 0.750000000 L 3.500000000 1.000000000 "
        "L 0.500000000 1.000000000 Z\" fill=\"#decba4\"",
        "\" d=\"M 0.500000000 1.750000000 L 3.500000000 1.750000000 L 3.500000000 2.000000000 "
        "L 0.500000000 2.000000000 Z\" fill=\"#decba4\"",
        "\" d=\"M 0.500000000 2.250000000 L 3.500000000 2.250000000 L 3.500000000 2.500000000 "
        "L 0.500000000 2.500000000 Z\" fill=\"#decba4\""};
    for (size_t k = 0; k < 3; ++k)
    {
        if (scene_occurrences(&svg, rows[k]) != 1)
            fprintf(stderr, "alternate fill %zu missing:\n%.*s\n", k, (int)svg.length,
                    (const char *)svg.data);
        CHECK(scene_occurrences(&svg, rows[k]) == 1);
    }
    CHECK(scene_occurrences(&svg, "fill=\"#decba4\"") == 3);
    const char *sand = strstr((const char *)svg.data, rows[1]);
    const char *black =
        strstr((const char *)svg.data,
               "\" d=\"M 0.500000000 1.750000000 L 3.500000000 1.750000000 L 3.500000000 "
               "2.000000000 L 0.500000000 2.000000000 Z\" fill=\"#000000\"");
    CHECK(sand && black && sand < black);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    puts("PASS alternate fills: every other body row counted across a break, header rows apart, "
         "under a row's own fill");
    return true;
}

/* `row-span` (LANGUAGE_12 §8), every place from the source: 18pt lines, no inset, two columns of
 * 1.5in from 0.5in. The first row's first cell spans two rows and holds three lines; the second row
 * has its one cell in the second column, from the first row's foot; the second row ends at the
 * spanning cell's foot, so the third row starts there. The spanning cell's fill covers both rows;
 * the row rule under the first row stops at it. In frames a (four lines) and b, two paragraphs
 * before the table leave a line too few for the two rows spanned, which move together. */
static bool native_table_row_span(litryn_font_opentype *fonts)
{
#define ROW_SPAN_HEAD \
    "\\let(sand:(r:222,g:203,b:164))\n" \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt," \
    "space-after:0pt,objective:fit-first,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:4in,height:3in,bleed:0in){\n" \
    "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n" \
    "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n" \
    "}\n"
#define ROW_SPAN_TABLE \
    "\\table(cell-inset:0in,row-rule:black){" \
    "\\row{\\cell(row-span:2,fill:sand){A\\newline{}B\\newline{}C} | x}\n\\row{y}\n" \
    "\\row{p | q}}"

    static const struct
    {
        const char *source;
        size_t skip, count;
        long long tops[11], lefts[11]; /* Quarters of an inch, from the table's first line. */
    } cases[] = {
        /* A, B, C, x, y, p, q. */
        {ROW_SPAN_HEAD "\\story(s,through:[a,b]){" ROW_SPAN_TABLE "}\n",
         0,
         7,
         {1, 2, 3, 1, 2, 4, 4},
         {2, 2, 2, 8, 8, 2, 8}},
        {ROW_SPAN_HEAD "\\story(s,through:[a,b]){One.\n\nTwo.\n\n" ROW_SPAN_TABLE "}\n",
         2,
         7,
         {6, 7, 8, 6, 7, 9, 9},
         {2, 2, 2, 8, 8, 2, 8}},
        /* Centred in the two rows it spans, the first two lines deep: A, x, x, y, p, q. */
        {ROW_SPAN_HEAD "\\story(s,through:[a,b]){\\table(cell-inset:0in){"
                       "\\row{\\cell(row-span:2,vertical-align:center){A} | x\\newline{}x}\n"
                       "\\row{y}\n\\row{p | q}}}\n",
         0,
         6,
         {2, 1, 2, 3, 4, 4},
         {2, 8, 8, 8, 2, 8}},
        /* Two header rows, a cell spanning both, then four body rows: H, h, g, then r and its
         * number four times; frame b holds the last two below the header rows repeated. */
        {ROW_SPAN_HEAD "\\story(s,through:[a,b]){\\table(cell-inset:0in,header-rows:2){"
                       "\\row{\\cell(row-span:2,fill:sand){H} | h}\n\\row{g}\n"
                       "\\row{r | 0}\n\\row{r | 1}\n\\row{r | 2}\n\\row{r | 3}}}\n",
         0,
         11,
         {1, 1, 2, 3, 3, 4, 4, 8, 8, 9, 9},
         {2, 8, 8, 2, 8, 2, 8, 2, 8, 2, 8}},
        /* After three paragraphs the first row, a one-line span beside x, would fit frame a's
         * last line and the second row would not: they move to frame b together. A, x, y, p, q. */
        {ROW_SPAN_HEAD "\\story(s,through:[a,b]){One.\n\nTwo.\n\nThree.\n\n"
                       "\\table(cell-inset:0in){\\row{\\cell(row-span:2){A} | x}\n\\row{y}\n"
                       "\\row{p | q}}}\n",
         3,
         5,
         {6, 6, 7, 8, 8},
         {2, 8, 8, 2, 8}},
    };

#undef ROW_SPAN_HEAD
#undef ROW_SPAN_TABLE
    const litryn_layout_unit q = LITRYN_LAYOUT_ONE_INCH / 4;
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k)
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
        const size_t skip = cases[k].skip;
        bool same = v.line_count == cases[k].count + skip;
        for (size_t i = 0; same && i < cases[k].count; ++i)
        {
            same = v.lines[skip + i].block_start == cases[k].tops[i] * q &&
                   v.lines[skip + i].inline_origin == cases[k].lefts[i] * q;
        }
        if (k == 3)
        {
            /* The header rows repeated in frame b, five quarters down: H, h and g. */
            const litryn_native_table_repeat *r = child->table_repeats.data;
            size_t repeated = 0;
            for (size_t j = 0; j < child->table_repeats.length; ++j)
            {
                repeated += !r[j].after && r[j].line < 3 && r[j].block_offset == 5 * q;
            }
            if (repeated != 3 || child->table_repeats.length != 3)
                fprintf(stderr, "row span repeats: %zu of %zu\n", repeated,
                        child->table_repeats.length);
            same = same && repeated == 3 && child->table_repeats.length == 3;
            /* H's fill over both header rows, in frame a and repeated in frame b. */
            static const char *const fills[2] = {
                "\" d=\"M 0.500000000 0.250000000 L 2.000000000 0.250000000 L 2.000000000 "
                "0.750000000 L 0.500000000 0.750000000 Z\" fill=\"#decba4\"",
                "\" d=\"M 0.500000000 1.500000000 L 2.000000000 1.500000000 L 2.000000000 "
                "2.000000000 L 0.500000000 2.000000000 Z\" fill=\"#decba4\""};
            for (size_t j = 0; j < 2; ++j)
            {
                if (scene_occurrences(&svg, fills[j]) != 1)
                    fprintf(stderr, "row span header fill %zu:\n%.*s\n", j, (int)svg.length,
                            (const char *)svg.data);
                same = same && scene_occurrences(&svg, fills[j]) == 1;
            }
        }
        if (!same)
        {
            fprintf(stderr, "row span case %zu: %zu lines\n", k, v.line_count);
            for (size_t i = 0; i < v.line_count; ++i)
                fprintf(stderr, "  line %zu top %lld left %lld\n", i,
                        (long long)(v.lines[i].block_start * 4 / LITRYN_LAYOUT_ONE_INCH),
                        (long long)(v.lines[i].inline_origin * 4 / LITRYN_LAYOUT_ONE_INCH));
        }
        CHECK(same);
        if (!k)
        {
            /* The spanning cell's fill: column one, from the first row's top to the second's
             * foot. The rule under the first row, in the second column only. */
            static const char fill[] =
                "\" d=\"M 0.500000000 0.250000000 L 2.000000000 0.250000000 L 2.000000000 "
                "1.000000000 L 0.500000000 1.000000000 Z\" fill=\"#decba4\"";
            if (scene_occurrences(&svg, fill) != 1)
                fprintf(stderr, "row span fill:\n%.*s\n", (int)svg.length, (const char *)svg.data);
            CHECK(scene_occurrences(&svg, fill) == 1);
            CHECK(scene_occurrences(
                      &svg, "d=\"M 3.500000000 0.500000000 L 2.000000000 0.500000000\"") == 1 &&
                  !scene_occurrences(&svg,
                                     "d=\"M 3.500000000 0.500000000 L 0.500000000 0.500000000\"") &&
                  scene_occurrences(
                      &svg, "d=\"M 3.500000000 1.000000000 L 0.500000000 1.000000000\"") == 1);
        }
        litryn_vector_destroy(&svg);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
    puts("PASS row spans: a cell over two rows, the row beside it from the first's foot, the next "
         "below it, its fill over both rows and no rule across it; the rows spanned move together");
    return true;
}

/* `span` on a table (LANGUAGE_12 §8): in two-column frames 3.5in wide, a table spanning all their
 * columns resolves against the span's measure, its cells set in span bands across the frame; it
 * breaks into the next frame still spanning, its header row repeated there; the paragraph after it
 * goes back to a column. */
static bool native_table_spanning(litryn_font_opentype *fonts)
{
    char source[4096];
    int at = snprintf(source, sizeof(source),
                      "\\style(basic,font-family:\"Tinos\",font-size:10pt,leading:13pt,"
                      "space-before:0pt,space-after:0pt,objective:fit-first,align:start)\n"
                      "\\document(style:basic)\n"
                      "\\page(p,width:4in,height:3in,bleed:0in){\\frame(a,x:0.25in,y:0.25in,"
                      "width:3.5in,height:2.5in,inset:0in,columns:2,gutter:0.25in)}\n"
                      "\\page(q,width:4in,height:3in,bleed:0in){\\frame(b,x:0.25in,y:0.25in,"
                      "width:3.5in,height:2.5in,inset:0in,columns:2,gutter:0.25in)}\n"
                      "\\story(s,through:[a,b]){Before.\n\n"
                      "\\table(span:all,header-rows:1,stroke:black){\\row{Head | Note}\n");
    for (int k = 0; k < 16; ++k)
    {
        at += snprintf(source + at, sizeof(source) - (size_t)at, "\\row{Row %d | %d}\n", k, k);
    }
    snprintf(source + at, sizeof(source) - (size_t)at, "}\n\nAfter.}\n");
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    const litryn_native_presentation *child = NULL;
    CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication), 0, &child) ==
              LITRYN_OK &&
          child);
    litryn_text_display_view v;
    CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &v) == LITRYN_OK &&
          v.line_boxes);
    const litryn_layout_unit in = LITRYN_LAYOUT_ONE_INCH;
    if (v.line_count != 1 + 34 + 1)
        fprintf(stderr, "spanning table: %zu lines\n", v.line_count);
    CHECK(v.line_count == 1 + 34 + 1);
    /* Before and After in a column; every cell in a band across the frame. */
    const litryn_layout_unit column = v.line_boxes[0].right - v.line_boxes[0].left;
    CHECK(column < 2 * in &&
          v.line_boxes[v.line_count - 1].right - v.line_boxes[v.line_count - 1].left == column);
    size_t pages = 0;
    for (size_t i = 1; i + 1 < v.line_count; ++i)
    {
        if (v.line_boxes[i].right - v.line_boxes[i].left != 7 * in / 2 ||
            v.line_boxes[i].left != in / 4)
            fprintf(stderr, "spanning table line %zu box %lld..%lld\n", i,
                    (long long)v.line_boxes[i].left, (long long)v.line_boxes[i].right);
        CHECK(v.line_boxes[i].right - v.line_boxes[i].left == 7 * in / 2 &&
              v.line_boxes[i].left == in / 4);
        pages |= (size_t)1 << v.lines[i].page;
    }
    /* Two columns of 1.75in, half the span's measure: each row's second cell that far right of its
     * first. */
    for (size_t i = 1; i + 1 < v.line_count; i += 2)
    {
        CHECK(v.lines[i + 1].inline_origin - v.lines[i].inline_origin == 7 * in / 4);
    }
    /* Broken onto the next page, the header row repeated there. */
    const litryn_native_table_repeat *r = child->table_repeats.data;
    size_t repeated = 0;
    for (size_t k = 0; k < child->table_repeats.length; ++k)
    {
        repeated += r[k].page == 1 && !r[k].after;
    }
    CHECK(pages == 3 && repeated == 2 && child->table_spans[17] == 7 * in / 2);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    puts("PASS a table spanning its frames' columns: resolved at the span's measure, broken onto "
         "the next page still spanning, its header row repeated there");
    return true;
}

/* A box's insets (LANGUAGE_12 §6) move every line inside its block, a heading's and a list item's
 * with its hanging marker included, by the left inset; a right-to-left paragraph's lines end its
 * right inset short of the column, wherever their start. */
static bool native_box_insets(litryn_font_opentype *fonts)
{
#define BOX_PAGE \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,objective:fit-first,align:start)\n" \
    "\\document(style:basic)\n" \
    "\\page(p,width:5in,height:4in,bleed:0in){\\frame(a,x:1in,y:0.5in,width:3in,height:3in)}\n"
    static const char *const sources[] = {
        BOX_PAGE "\\story(s,through:[a]){\\block(fill:black){Intro.\n\n\\heading{Title}\n\n"
                 "\\list{\\item{Item.}}}}\n",
        BOX_PAGE "\\story(s,through:[a]){\\block(fill:black,inset:(left:0.5in,right:0.25in)){"
                 "Intro.\n\n\\heading{Title}\n\n\\list{\\item{Item.}}}}\n",
        BOX_PAGE "\\story(s,through:[a]){\\block(fill:black){אבג דהו}}\n",
        BOX_PAGE "\\story(s,through:[a]){\\block(fill:black,inset:(left:0.5in,right:0.25in)){"
                 "אבג דהו}}\n"};
#undef BOX_PAGE
    litryn_layout_unit starts[4][8], ends[4][8];
    size_t counts[4] = {0};
    for (size_t i = 0; i < 4; ++i)
    {
        CHECK(box_lines(fonts, sources[i], starts[i], ends[i], 8, &counts[i]));
    }
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    /* Intro, the heading, the marker and the item: each moved half an inch, none broken again. */
    CHECK(counts[0] == 4 && counts[1] == 4);
    for (size_t l = 0; l < 4; ++l)
    {
        CHECK(starts[1][l] == starts[0][l] + inch / 2 &&
              ends[1][l] - starts[1][l] == ends[0][l] - starts[0][l]);
    }
    /* Right to left: ending at the column's right edge, then its right inset short of it. */
    CHECK(counts[2] == 1 && counts[3] == 1 && ends[2][0] == 4 * inch &&
          ends[3][0] == 4 * inch - inch / 4 && starts[3][0] > inch + inch / 2);
    puts("PASS box insets move a block's lines, its heading and hanging marker; right to left too");
    return true;
}

static bool native_scene_checks(const char *html_path, const char *proof_path)
{
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, objective:fit-first,align:justify)\n"
        "\\document(style: basic)\n"
        "\\page(p1,width:6in,height:8in,bleed:0in){\n"
        "  "
        "\\rectangle(x:0.5in,y:0.5in,width:4in,height:1in,fill:(r:255,g:128,"
        "b:0))\n"
        "  \\frame(last,x:1in,y:1in,width:3in,height:1in/4,inset:0in,gutter:0in,columns:1)\n"
        "  "
        "\\line(x:4in,y:2in,to:(x:-2in,y:-1in),stroke:(paint:(r:0,g:64,b:255),width:1in/"
        "16))\n"
        "  \\frame(other,x:1in,y:1in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\page(p2,width:7in,height:9in,bleed:0in){\n"
        "  "
        "\\line(x:1in,y:3in,to:(x:2in,y:0in),stroke:(paint:(r:20,g:20,b:20),width:1in/"
        "32))\n"
        "  \\frame(blank,x:1in,y:4in,width:2in,height:1in,inset:0in,gutter:0in,columns:1)\n"
        "  \\frame(first,x:1in,y:1in,width:2in,height:1in/4,inset:0in,gutter:0in,columns:1)\n"
        "  "
        "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:(r:0,g:255,b:0))"
        "\n"
        "}\n"
        "\\story(a,through:[first,last]){\\block(composer:line){A\\newline{}B}}\n"
        "\\story(b,through:[other]){\\block(composer:line){D \\echo{forwarded} \\letter "
        "\\repeat{read only}}}\n"
        "\\story(c,through:[blank]){\\blankline{}}\n"
        "\\story(d,through:[]){Unplaced \\letter source\n"
        "\n"
        "Second paragraph.}\n"
        "\n"
        "\n"
        "\n"
        "\n"
        "\n"
        "\n"
        "\n"
        "\n"
        "\\command(letter){ return doc.text('C') }\n"
        "\\command(echo, takes: inline){ return doc.forward(body) }\n"
        "\\command(repeat, takes: inline){ return "
        "doc.content({doc.forward(body),doc.forward(body)}) }\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build(litryn_allocator_system(), f.source, source_id, f.authored,
                                  &graph) == LITRYN_OK &&
          graph.result);
    test_allocator_state fm = {0};
    test_allocator_state producer = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts;
    CHECK(open_fonts(&fm, &fonts, 0));
    CHECK(native_proof_alpha(fonts, proof_path));
    CHECK(native_jpeg_paint(fonts));
    CHECK(native_pdf_paint(fonts));
    CHECK(native_svg_paint(fonts));
    CHECK(native_svg_repeated(fonts));
    CHECK(native_proof_strike(fonts, proof_path));
    CHECK(native_proof_shapes(fonts, proof_path));
    CHECK(native_proof_lines(fonts, proof_path));
    CHECK(native_proof_boxes(fonts, proof_path));
    CHECK(native_proof_edges(fonts, proof_path));
    CHECK(native_proof_rounded_edges(fonts, proof_path));
    CHECK(native_rounded_paragraph_edges(fonts));
    CHECK(native_proof_paragraphs(fonts, proof_path));
    CHECK(native_proof_colours(fonts, proof_path));
    CHECK(native_print_profile(fonts));
    CHECK(native_print_blend_space(fonts));
    CHECK(native_svg_black(fonts));
    CHECK(native_png_pdf_samples(fonts));
    CHECK(native_tiff_output(fonts));
    CHECK(native_deflate_round_trip());
    CHECK(native_print_gradients(fonts));
    CHECK(native_box_insets(fonts));
    CHECK(native_table_geometry(fonts));
    CHECK(native_table_turned(fonts));
    CHECK(native_table_quarter(fonts));
    CHECK(native_table_quarter_terms(fonts));
    CHECK(native_table_turned_blank(fonts));
    CHECK(native_table_turned_rules(fonts));
    CHECK(native_table_turned_pictures(fonts));
    CHECK(native_table_moves(fonts));
    CHECK(native_table_breaks(fonts));
    CHECK(native_table_repeat_limits(fonts));
    CHECK(native_table_repeated(fonts, proof_path));
    CHECK(native_table_repeat_columns(fonts));
    CHECK(native_table_alternate(fonts));
    CHECK(native_table_row_span(fonts));
    CHECK(native_table_spanning(fonts));
    CHECK(native_table_columns(fonts));
    CHECK(native_artwork_boxes(fonts));
    CHECK(native_proof_bleed(fonts));
    CHECK(native_page_box(fonts));
    CHECK(native_grown_frames(fonts));
    CHECK(native_layer_parts(fonts));
    CHECK(native_image_resources(fonts, proof_path));
    CHECK(composed_paint_outlives_graph(fonts) && composed_blend(fonts) &&
          composed_text_overprint(fonts) && composed_text_stroke(fonts) &&
          composed_text_gradient(fonts) && composed_gradient_stroke(fonts) &&
          composed_shadow(fonts) && composed_shadow_cache(fonts) && composed_shadow_alpha(fonts) &&
          composed_shadow_text(fonts) && composed_shadow_device(fonts) &&
          composed_shadow_ink(fonts) && composed_shadow_places(fonts) &&
          composed_text_lines(fonts) && composed_column_rules(fonts) &&
          composed_artwork_frame_paints(fonts) && composed_page_keys(fonts) &&
          composed_line_copies(fonts) && composed_standalone_rules(fonts) &&
          composed_form_budget(fonts) && composed_tagged_failures(fonts) &&
          composed_records_have_no_ceiling(fonts));
    CHECK(native_paragraph_styles(fonts) && native_region_tops(fonts) &&
          native_column_balance(fonts) && native_named_composition(fonts) &&
          native_split_lanes(fonts) && native_split_in_table(fonts) &&
          native_split_rounding(fonts) && native_span_bands(fonts) && native_span_edges(fonts) &&
          native_span_tables(fonts) && native_baseline_grid(fonts) &&
          native_nested_list_first(fonts) && native_paragraph_inheritance(fonts) &&
          native_paragraph_keeps(fonts) && native_decorations(fonts) && paged_story_bases(fonts));
    litryn_native_presentation children[4] = {0};
    const litryn_native_presentation *owners[4];
    litryn_inspection_view old[4];
    litryn_native_edit_view edits[4];
    size_t expected_lines = 0, expected_clusters = 0, expected_regions = 0;
    size_t expected_components = 0, expected_targets = 0, expected_cells = 0;
    for (size_t i = 0; i < 4; ++i)
    {
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        request.document.story = i;
        litryn_document_report document;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &document) ==
                  LITRYN_OK &&
              document.result);
        const litryn_live_native_policy policy = {
            .fonts = fonts, .publishing = graph.result, .story = i, .direct_story = true};
        litryn_native_report report;
        CHECK(
            litryn_native_presentation_capture(
                test_allocator_make(&producer), document.result, f.source, f.syntax, f.authored, 91,
                &policy,
                (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
                &children[i], &report) == LITRYN_OK);
        CHECK(!children[i].source.data && !children[i].html.data && !report.svg_bytes &&
              !report.packet_bytes);
        litryn_document_destroy(document.result);
        owners[i] = &children[i];
        litryn_inspection_work work;
        CHECK(litryn_native_inspection_get(children[i].inspection, &old[i], &work) == LITRYN_OK);
        CHECK(litryn_native_edit_get(children[i].interaction.geometry, &edits[i]) == LITRYN_OK);
        expected_lines += old[i].lines;
        expected_clusters += old[i].clusters;
        expected_regions += old[i].region_count;
        expected_components += old[i].component_count;
        expected_targets += old[i].edit_target_count;
        expected_cells += edits[i].count;
    }
    CHECK(children[3].layout.overset && !old[3].lines && !old[3].region_count);
    litryn_native_scene *scene = NULL;
    const size_t start = memory.attempts;
    CHECK(litryn_native_scene_create(test_allocator_make(&memory), f.source, f.authored,
                                     graph.result, 91, owners, 4, NULL, 0, scene_limits(),
                                     &scene) == LITRYN_OK);
    const size_t sites = memory.attempts - start;
    litryn_native_preflight preflight;
    CHECK(litryn_native_scene_preflight(scene, f.source, f.authored, graph.result, &preflight) ==
              LITRYN_OK &&
          preflight.pages == 2 && preflight.stories == 4 && preflight.blocked >= 1 &&
          (preflight.flags[3] & LITRYN_NATIVE_PROOF_UNPLACED) &&
          (preflight.flags[3] & LITRYN_NATIVE_PROOF_OVERSET));
    litryn_native_preflight_release(&preflight);
    CHECK(publication_producer_checks(&f, graph.result, fonts, scene));
    CHECK(publication_cardinality_checks(fonts));
    CHECK(scene_html_checks(&f, graph.result, scene, children, html_path));
    litryn_native_scene_view view;
    CHECK(litryn_native_scene_get(scene, &view) == LITRYN_OK && view.story_count == 4 &&
          view.line_count == expected_lines && view.peak_bytes >= view.storage_bytes);
    litryn_inspection_view combined;
    litryn_inspection_work work;
    litryn_native_edit_view edit;
    CHECK(litryn_native_inspection_get(view.inspection, &combined, &work) == LITRYN_OK &&
          litryn_native_edit_get(view.interaction, &edit) == LITRYN_OK && combined.pages == 2 &&
          combined.lines == expected_lines && combined.clusters == expected_clusters &&
          combined.region_count == expected_regions &&
          combined.component_count == expected_components &&
          combined.edit_target_count == expected_targets && edit.count == expected_cells &&
          !combined.page_boxes[0].blank && !combined.page_boxes[1].blank);
    /* Actual paint order differs from authored story and thread order. Same-z
     * frames use stable ID order: last, other; page 2 uses blank(z1), first(z5). */
    CHECK(expected_lines == 4 && view.lines[0].owner.story == 0 && view.lines[0].owner.local == 0 &&
          view.lines[1].owner.story == 1 && view.lines[2].owner.story == 2 &&
          view.lines[3].owner.story == 0 && view.lines[3].owner.local == 1 &&
          combined.line_boxes[0].order == 1 && combined.line_boxes[3].order == 0);
    size_t first[4] = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    size_t last[4] = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    size_t bridges = 0;
    for (size_t i = 0; i < edit.count * 2; ++i)
    {
        litryn_native_scene_ref ref = {97, 98};
        litryn_native_edit_stop global;
        const litryn_result valid =
            litryn_native_edit_stop_get(view.interaction, view.identity, i, &global);
        if (valid != LITRYN_OK)
        {
            CHECK(litryn_native_scene_stop(scene, view.identity, i, &ref) == valid &&
                  ref.story == 97 && ref.local == 98);
            bridges += test_cell(view.interaction, i / 2).kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK;
            continue;
        }
        CHECK(litryn_native_scene_stop(scene, view.identity, i, &ref) == LITRYN_OK &&
              ref.story < 4);
        litryn_native_edit_stop local;
        CHECK(litryn_native_edit_stop_get(children[ref.story].interaction.geometry,
                                          edits[ref.story].identity, ref.local,
                                          &local) == LITRYN_OK);
        CHECK(local.page == global.page && local.logical == global.logical &&
              local.after == global.after && local.x == global.x && local.top == global.top &&
              local.bottom == global.bottom);
        litryn_native_scene_ref target;
        CHECK(litryn_native_scene_target(scene, view.identity, global.target, &target) ==
                  LITRYN_OK &&
              target.story == ref.story && target.local == local.target);
        if (first[ref.story] == SIZE_MAX || global.logical == 0)
        {
            first[ref.story] = i;
        }
        if (last[ref.story] == SIZE_MAX || global.logical == 3)
        {
            last[ref.story] = i;
        }
    }
    CHECK(bridges == 2 && first[0] != SIZE_MAX && first[1] != SIZE_MAX && first[2] != SIZE_MAX &&
          first[3] == SIZE_MAX);
    size_t range_count = 99, visits = 99;
    CHECK(litryn_native_edit_range(view.interaction, view.identity, first[0], first[1],
                                   (litryn_inspection_scratch){0}, NULL, 0, &range_count,
                                   &visits) == LITRYN_ERROR_INVALID_ARGUMENT &&
          range_count == 99);
    CHECK(litryn_native_edit_range(view.interaction, view.identity, first[0], last[0],
                                   (litryn_inspection_scratch){0}, NULL, 0, &range_count,
                                   &visits) == LITRYN_OK &&
          range_count == 2);
    size_t component_base = 0;
    for (size_t story = 0; story < 4; ++story)
    {
        const litryn_native_presentation *owner = NULL;
        CHECK(litryn_native_scene_child(scene, story, &owner) == LITRYN_OK &&
              owner == owners[story]);
        for (size_t i = 0; i < old[story].component_count; ++i)
        {
            litryn_native_scene_ref ref;
            CHECK(litryn_native_scene_component(scene, view.identity, component_base + i, &ref) ==
                      LITRYN_OK &&
                  ref.story == story && ref.local == i);
        }
        component_base += old[story].component_count;
    }
    /* Real overlapping native cells remain mixed, not authority inferred from z. */
    const litryn_native_edit_cell overlap_value = test_cell(children[0].interaction.geometry, 1);
    const litryn_native_edit_cell *overlap = &overlap_value;
    size_t scratch[32], components[32];
    litryn_inspection_hit hit;
    CHECK(litryn_native_inspection_hit(view.inspection, view.identity, 0,
                                       overlap->left + (overlap->right - overlap->left) / 4,
                                       overlap->top + (overlap->bottom - overlap->top) / 2,
                                       (litryn_inspection_scratch){scratch, 32}, components, 32,
                                       &hit) == LITRYN_OK &&
          hit.edit_state == LITRYN_INSPECTION_EDIT_MIXED);
    bool generated = false, repeated = false;
    for (size_t i = 0; i < combined.region_count; ++i)
    {
        const litryn_inspection_region r = test_region(view.inspection, i);
        generated |= r.edit_state == LITRYN_INSPECTION_EDIT_NONE && r.contributor_count != 0;
        repeated |= r.edit_state == LITRYN_INSPECTION_EDIT_REPEATED;
    }
    CHECK(generated && repeated);
    /* Independent record oracle: preserve every original region fact and translate
     * only its explicit dense namespaces, using the observed paint-line permutation. */
    size_t region_at = 0, cluster_at = 0;
    size_t region_cursor[4] = {0};
    for (size_t line = 0; line < view.line_count; ++line)
    {
        const litryn_native_scene_ref ref = view.lines[line].owner;
        litryn_text_display_view display;
        CHECK(litryn_text_display_get(litryn_render_frame_display(children[ref.story].frame),
                                      &display) == LITRYN_OK);
        size_t target_base = 0, origin_base = 0;
        for (size_t i = 0; i < ref.story; ++i)
        {
            target_base += old[i].edit_target_count;
            origin_base += old[i].component_count;
        }
        CHECK(view.lines[line].first_cluster == cluster_at);
        const litryn_glyph_geometry_line *physical = &display.lines[ref.local];
        while (region_cursor[ref.story] < old[ref.story].region_count &&
               test_region(children[ref.story].inspection, region_cursor[ref.story]).line ==
                   ref.local)
        {
            const litryn_inspection_region a_value =
                test_region(children[ref.story].inspection, region_cursor[ref.story]++);
            const litryn_inspection_region *a = &a_value;
            const litryn_inspection_region b_value = test_region(view.inspection, region_at++);
            const litryn_inspection_region *b = &b_value;
            CHECK(a->left == b->left && a->top == b->top && a->right == b->right &&
                  a->bottom == b->bottom && a->page == b->page && b->line == line &&
                  a->kind == b->kind && a->ordinary == b->ordinary &&
                  a->layout_generated == b->layout_generated &&
                  a->direct_source == b->direct_source && a->edit_state == b->edit_state &&
                  a->contributor_count == b->contributor_count);
            CHECK(b->cluster == (a->cluster == SIZE_MAX
                                     ? SIZE_MAX
                                     : cluster_at + a->cluster - physical->first_cluster));
            CHECK(b->edit_target == (a->edit_state == LITRYN_INSPECTION_EDIT_TARGET
                                         ? target_base + a->edit_target
                                         : 0));
            for (size_t k = 0; k < a->contributor_count; ++k)
            {
                CHECK(test_contributor(view.inspection, b->first_contributor + k) ==
                      origin_base + test_contributor(children[ref.story].inspection,
                                                     a->first_contributor + k));
            }
        }
        cluster_at += physical->cluster_count;
    }
    CHECK(region_at == combined.region_count && cluster_at == combined.clusters);
    litryn_vector packet;
    CHECK(litryn_native_inspection_encode(test_allocator_make(&memory), view.inspection,
                                          view.interaction, 16000000, &packet) == LITRYN_OK);
    litryn_native_inspection *roundtrip = NULL;
    litryn_native_edit *interaction = NULL;
    CHECK(litryn_native_inspection_decode(test_allocator_make(&memory), packet.data, packet.length,
                                          16000000, scene_limits().inspection, &roundtrip,
                                          &interaction) == LITRYN_OK);
    litryn_native_edit_view decoded;
    CHECK(litryn_native_edit_get(interaction, &decoded) == LITRYN_OK &&
          decoded.count == edit.count);
    for (size_t i = 0; i < edit.count * 2; ++i)
    {
        litryn_native_edit_stop a, b;
        const litryn_result result =
            litryn_native_edit_stop_get(view.interaction, view.identity, i, &a);
        CHECK(litryn_native_edit_stop_get(interaction, decoded.identity, i, &b) == result);
        if (result == LITRYN_OK)
        {
            CHECK(a.target == b.target && a.page == b.page && a.line == b.line &&
                  a.cluster == b.cluster && a.logical == b.logical && a.x == b.x &&
                  a.top == b.top && a.bottom == b.bottom && a.after == b.after);
        }
    }
    litryn_native_edit_destroy(interaction);
    litryn_native_inspection_destroy(roundtrip);
    litryn_vector_destroy(&packet);
    litryn_native_scene_ref sentinel = {97, 98};
    litryn_inspection_identity stale = view.identity;
    ++stale.frame;
    CHECK(litryn_native_scene_stop(scene, stale, first[0], &sentinel) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel.story == 97);
    CHECK(litryn_native_scene_target(scene, view.identity, expected_targets, &sentinel) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel.local == 98);
    CHECK(litryn_native_scene_component(scene, view.identity, expected_components, &sentinel) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    const size_t live = memory.live_count;
    for (size_t i = 1; i <= sites; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_native_scene *out = scene;
        CHECK(litryn_native_scene_create(test_allocator_make(&memory), f.source, f.authored,
                                         graph.result, 91, owners, 4, NULL, 0, scene_limits(),
                                         &out) == LITRYN_ERROR_OUT_OF_MEMORY &&
              out == scene && memory.live_count == live && !memory.metadata_error);
        memory.fail_on_attempt = 0;
    }
    litryn_native_scene *out = scene;
    CHECK(litryn_native_scene_create(test_allocator_make(&memory), f.source, f.authored,
                                     graph.result, 92, owners, 4, NULL, 0, scene_limits(),
                                     &out) == LITRYN_ERROR_REVISION_MISMATCH &&
          out == scene);
    owners[0] = &children[1];
    CHECK(litryn_native_scene_create(test_allocator_make(&memory), f.source, f.authored,
                                     graph.result, 91, owners, 4, NULL, 0, scene_limits(),
                                     &out) == LITRYN_ERROR_REVISION_MISMATCH &&
          out == scene);
    owners[0] = &children[0];
    for (unsigned i = 0; i < 3; ++i)
    {
        litryn_native_scene_limits limits = scene_limits();
        if (i == 0)
        {
            limits.records = 4;
        }
        if (i == 1)
        {
            limits.visits = 4;
        }
        if (i == 2)
        {
            limits.storage_bytes = view.storage_bytes;
        }
        CHECK(litryn_native_scene_create(test_allocator_make(&memory), f.source, f.authored,
                                         graph.result, 91, owners, 4, NULL, 0, limits,
                                         &out) == LITRYN_ERROR_LIMIT &&
              out == scene && memory.live_count == live);
    }
    CHECK(scene_paint_checks(scene, children));
    CHECK(scene_pdf_checks(scene, proof_path, "text", 2, 0, 0));
    /* Complete output also owns stable IDs and source bytes; original graph and
     * frontend owners may retire without dangling serialization inputs. */
    litryn_native_publication_request detached_request = {
        .document = document_request(&f),
        .syntax = f.syntax,
        .fonts = fonts,
        .publication = 91,
        .projection = {4000000, 200000, 2000000, 1000, 64000000, 1000000, 1000},
        .capture = litryn_native_capture_default_limits(),
        .scene = scene_limits(),
        .storage_bytes = 256 * 1024 * 1024};
    detached_request.document.document.publishing = graph.result;
    litryn_native_publication *detached = NULL;
    litryn_native_publication_report detached_report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &detached_request, &detached,
                                           &detached_report) == LITRYN_OK);
    /* Detached queries keep working after original graph/source owners retire;
     * this does not make an old child's source authority current. */
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    litryn_native_report serialized = {0};
    CHECK(litryn_native_publication_serialize(detached, false, 16000000, NULL, &serialized, NULL) ==
          LITRYN_OK);
    litryn_native_publication_destroy(detached);
    CHECK(litryn_native_scene_stop(scene, view.identity, first[0], &sentinel) == LITRYN_OK);
    litryn_native_scene_destroy(scene);
    for (size_t i = 0; i < 4; ++i)
    {
        litryn_native_presentation_destroy(&children[i]);
    }
    litryn_font_opentype_destroy(fonts);
    CHECK(!memory.live_count && !memory.metadata_error && !producer.live_count &&
          !producer.metadata_error && !fm.live_count && !fm.metadata_error);
    printf("native scene: four real stories, page/z order, exact child authority maps, "
           "generated/repeated refusal, hard-break range, %zu allocation failures\n",
           sites);
    return true;
}
#endif
