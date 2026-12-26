#ifndef LITRYN_TEST_PAGE_LAYOUT_H
#define LITRYN_TEST_PAGE_LAYOUT_H
#include "page_geometry.h"
#include "test_inspection_read.h"

/* Whether two displays' texts are equal, byte for byte. */
static bool text_same(const litryn_text_display_view *a, const litryn_text_display_view *b)
{
    for (size_t at = 0; at < a->display_length;)
    {
        size_t n = 0;
        const unsigned char *text = litryn_text_display_text(a, at, &n);
        if (!litryn_text_display_text_is(b, at, text, n))
        {
            return false;
        }
        at += n;
    }
    return true;
}

/* Independently run ordinary lower layout with explicit body dimensions. Compare
 * every copied position and scalar, without deriving expectations from page boxes. */
static bool page_translation(const litryn_text_display_view *a, const litryn_text_display_view *b,
                             litryn_layout_unit x, litryn_layout_unit y)
{
    CHECK(a->page_count == b->page_count && a->line_count == b->line_count &&
          a->cluster_count == b->cluster_count && a->draw_count == b->draw_count &&
          a->mapping_count == b->mapping_count && a->inline_measure == b->inline_measure);
    CHECK(a->display_length == b->display_length && text_same(a, b));
    for (size_t i = 0; i < a->page_count; ++i)
    {
        const litryn_glyph_geometry_page pa = litryn_text_display_page_at(a, i),
                                         pb = litryn_text_display_page_at(b, i);
        CHECK(pa.input_page == pb.input_page && pa.first_line == pb.first_line &&
              pa.line_count == pb.line_count && pa.first_cluster == pb.first_cluster &&
              pa.cluster_count == pb.cluster_count && pa.first_glyph == pb.first_glyph &&
              pa.glyph_count == pb.glyph_count && pa.block_extent == pb.block_extent &&
              pa.blank == pb.blank && pa.overfull == pb.overfull);
        CHECK(b->page_boxes[i].consumed_flow_extent == pa.block_extent);
    }
    for (size_t i = 0; i < a->line_count; ++i)
    {
        litryn_glyph_geometry_line expected = litryn_text_display_line_at(a, i);
        expected.inline_origin += x;
        expected.block_start += y;
        expected.baseline += y;
        expected.block_end += y;
        const litryn_glyph_geometry_line got = litryn_text_display_line_at(b, i);
        CHECK(litryn_glyph_geometry_line_equal(&expected, &got));
    }
    for (size_t i = 0; i < a->cluster_count; ++i)
    {
        litryn_text_display_cluster expected = litryn_text_display_cluster_at(a, i);
        expected.geometry.inline_start += x;
        expected.geometry.inline_end += x;
        const litryn_text_display_cluster got = litryn_text_display_cluster_at(b, i);
        CHECK(test_clusters_equal(&expected, &got));
    }
    for (size_t i = 0; i < a->draw_count; ++i)
    {
        litryn_text_draw expected = litryn_text_display_draw_at(a, i);
        expected.geometry.inline_origin += x;
        expected.geometry.block_origin += y;
        const litryn_text_draw got = litryn_text_display_draw_at(b, i);
        CHECK(test_draws_equal(&expected, &got));
    }
    return true;
}

static bool page_layout_case(litryn_font_opentype *fonts, const char *body, unsigned variant,
                             unsigned mode)
{
    /* Asymmetric margins. Variants 0/1 have identical bodies but translated
     * origins; variant 2 independently reduces the width, variant 3 overfills. */
    static const unsigned long long geometry[4][LITRYN_PAGE_PROPERTY_COUNT][2] = {
        {{3, 1}, {2, 1}, {1, 2}, {1, 4}, {3, 4}, {3, 4}},
        {{4, 1}, {3, 1}, {3, 2}, {1, 4}, {3, 4}, {7, 4}},
        {{3, 1}, {2, 1}, {1, 2}, {1, 4}, {3, 4}, {7, 4}},
        {{3, 1}, {2, 1}, {1, 2}, {1, 4}, {149, 100}, {3, 4}}};
    char text[8192];
    int n = snprintf(text, sizeof(text),
                     "\\style(basic,font-family:\"Tinos\")\n\\document(style:basic)\n%s", body);
    CHECK(n > 0 && (size_t)n < sizeof(text));
    fixture f;
    CHECK(create(&f, text, mode == 3 ? 2 : mode));
    if (mode == 3)
    {
        CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
    }
    litryn_document_report document;
    CHECK(document_success(&f, &document));
    litryn_page_spec spec = {.present = true};
    for (size_t i = 0; i < LITRYN_PAGE_PROPERTY_COUNT; ++i)
    {
        spec.values[i] = (litryn_quantity_length){
            .absolute = {geometry[variant][i][0], geometry[variant][i][1], false},
            .em = {0, 1, false}};
    }
    litryn_page_box page;
    CHECK(litryn_page_materialize(&spec, &page) == LITRYN_OK);
    const litryn_layout_unit inch = LITRYN_LAYOUT_ONE_INCH;
    litryn_layout_unit width = variant == 2 ? inch : 2 * inch;
    /* 0.01in rounds to 42949673; native body subtracts the materialized bottom. */
    litryn_layout_unit height = variant == 3 ? INT64_C(42949673) : 3 * inch / 4;
    CHECK(page.body_right - page.body_left == width && page.body_bottom - page.body_top == height);
    litryn_typesetting_harfbuzz_context hb = {.allocator = litryn_allocator_system()};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    q.measure = width;
    q.page_extent = height;
    litryn_text_layout_report lower;
    CHECK(litryn_text_layout(litryn_allocator_system(), NULL, &lower) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_text_layout(litryn_allocator_system(), &q, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_result status = litryn_text_layout(litryn_allocator_system(), &q, &lower);
    if (status != LITRYN_OK || !lower.display)
    {
        fprintf(stderr, "page lower status=%d phase=%d shape=%d\n", status, lower.phase,
                lower.shaping.outcome);
    }
    CHECK(status == LITRYN_OK && lower.display);
    q.page = &page;
    q.measure = inch * 9; /* Deliberately different fallback cannot override source. */
    q.page_extent = inch * 20;
    test_allocator_state memory = {0};
    litryn_text_layout_report paper;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &paper) == LITRYN_OK &&
          paper.display);
    litryn_text_display_view a;
    litryn_text_display_view b;
    CHECK(litryn_text_display_get(lower.display, &a) == LITRYN_OK);
    CHECK(litryn_text_display_get(paper.display, &b) == LITRYN_OK);
    CHECK(page_translation(&a, &b, (variant == 1 || variant == 2 ? 7 : 3) * inch / 4,
                           (variant == 1 ? 3 : 1) * inch / 2));
    for (size_t i = 0; i < b.page_count; ++i)
    {
        CHECK(b.page_boxes[i].paper_width == (variant == 1 ? 4 : 3) * inch &&
              b.page_boxes[i].paper_height == (variant == 1 ? 3 : 2) * inch &&
              b.page_boxes[i].source_page && litryn_page_box_valid(b.page_boxes[i]));
        if (variant == 3)
        {
            CHECK(b.page_boxes[i].overfull);
        }
    }
    if (!*body)
    {
        CHECK(!b.page_count && !b.line_count && !b.draw_count);
    }
    else if (variant != 3)
    {
        CHECK(b.page_count > 1 &&
              litryn_text_display_page_at(&b, b.page_count - 1).block_extent < page.paper_height);
    }
    printf("page layout variant=%u storage=%u pages=%zu lines=%zu clusters=%zu display-bytes=%zu "
           "allocations=%zu\n",
           variant, mode, b.page_count, b.line_count, b.cluster_count, b.storage_bytes,
           memory.attempts);
    litryn_text_display_destroy(paper.display);
    litryn_text_display_destroy(lower.display);
    litryn_document_destroy(document.result);
    destroy(&f);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool page_layout_frames(void)
{
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&memory, &fonts, 0));
    const char *body = "Alpha beta fi é punctuation. More words wrap onto the next line.\n\n"
                       "\\blankline()\n\n\\blankline()\n\nאבג English words.\n\n"
                       "Another paragraph with enough text to make a later page.\n\nFinal.";
    for (unsigned variant = 0; variant < 4; ++variant)
    {
        for (unsigned mode = 0; mode < 4; ++mode)
        {
            CHECK(page_layout_case(fonts, body, variant, mode));
        }
    }
    CHECK(page_layout_case(fonts, "", 0, 0));
    litryn_font_opentype_destroy(fonts);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS real source page configuration, independent body layout and exact single "
         "translation");
    return true;
}
#endif
