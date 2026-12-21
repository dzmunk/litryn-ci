#ifndef LITRYN_TEST_PERSISTENT_EMPTY_LAYOUT_H
#define LITRYN_TEST_PERSISTENT_EMPTY_LAYOUT_H
#include "text_flow.h"

/* Independent itemized fixtures. Marker semantics/ownership are exercised by
 * realization and native-host tests; these descriptors isolate the lower stack. */
static bool persistent_empty_layout(void)
{
    const char *patterns[] = {"E", "TET", "ET", "TE", "EE", "EEEEEEEEEEEEEEEE"};
    for (size_t variant = 0; variant < sizeof(patterns) / sizeof(patterns[0]); ++variant)
    {
        setup s = {0};
        backend b = {0};
        const char *pattern = patterns[variant];
        size_t texts = 0;
        size_t count = strlen(pattern);
        for (size_t i = 0; i < count; ++i)
            texts += pattern[i] == 'T' ? 1u : 0u;
        CHECK(prepare(&s, texts == 2 ? "A\n\nB" : "A", 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_linebreak_destroy(s.breaks.result);
        s.breaks.result = NULL;
        litryn_typesetting_destroy(s.shaped.result);
        s.shaped.result = NULL;
        litryn_text_paragraph original[2];
        memcpy(original, s.text.paragraphs, s.text.paragraph_count * sizeof(*original));
        litryn_text_itemization *items = s.input.result;
        items->paragraphs.length = 0;
        if (!texts)
            items->bytes.length = items->items.length = items->mappings.length =
                items->boundaries.length = 0;
        size_t next = 0;
        for (size_t i = 0; i < count; ++i)
        {
            litryn_text_paragraph p;
            if (pattern[i] == 'T')
                p = original[next++];
            else
            {
                p = (litryn_text_paragraph){
                    .kind = LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY,
                    .paragraph_defaults = &litryn_typography_no_paragraph,
                    .context = original[0].context,
                    .owner = original[0].owner,
                    .identity = original[0].identity,
                    .logical_start = next,
                    .first_item = next < texts ? original[next].first_item : items->items.length,
                    .first_mapping =
                        next < texts ? original[next].first_mapping : items->mappings.length,
                    .marker_origin = {.role = LITRYN_AUTHORED_ORIGIN_WHOLE, .length = 1}};
            }
            CHECK(litryn_vector_append(&items->paragraphs, &p, 1) == LITRYN_OK);
        }
        CHECK(litryn_text_itemization_get(items, &s.text) == LITRYN_OK);
        b.fonts = b.shapes = 0;
        const litryn_typesetting_request tq = {.itemization = items,
                                               .resolve_font = font,
                                               .font_user = &b,
                                               .shape = shape,
                                               .shape_user = &b,
                                               .direction = LITRYN_TYPESETTING_LTR};
        CHECK(litryn_typesetting_shape(litryn_allocator_system(), &tq, &s.shaped) == LITRYN_OK &&
              s.shaped.result);
        CHECK(litryn_typesetting_get(s.shaped.result, &s.tv) == LITRYN_OK);
        CHECK(s.tv.paragraph_count == count && s.tv.scalar_count == texts &&
              s.tv.run_count == texts && s.tv.cluster_count == texts);
        CHECK(litryn_linebreak_analyze(litryn_allocator_system(), s.shaped.result, NULL,
                                       &s.breaks) == LITRYN_OK);
        CHECK(litryn_linebreak_get(s.breaks.result, &s.bv) == LITRYN_OK &&
              s.bv.opportunity_count == count);
        litryn_line_compose_report cr;
        litryn_line_compose_view cv;
        CHECK(compose(&s, &b, 100, &cr, &cv));
        CHECK(cv.line_count == count && cv.run_count == texts);
        chain c = {0};
        CHECK(derive(cr.result, false, &c));
        CHECK(c.gv.line_count == count && c.gv.fragment_count == texts && c.struts == count &&
              c.metrics == c.g.work.metric_calls &&
              c.g.work.metric_calls + c.g.work.metrics_reused == texts);
        for (size_t i = 0; i < count; ++i)
        {
            if (pattern[i] != 'E')
                continue;
            const litryn_typesetting_paragraph shaped = litryn_typesetting_paragraph_at(&s.tv, i);
            CHECK(!shaped.logical_length && !shaped.run_count && !shaped.scalar_count);
            CHECK(!litryn_line_compose_line_at(&cv, i).run_count &&
                  !litryn_line_compose_line_at(&cv, i).logical_length &&
                  !litryn_line_compose_line_at(&cv, i).display_length);
            const litryn_line_geometry_line *line = &c.gv.lines[i];
            CHECK(!line->content_ascent && !line->content_descent && !line->fragment_count &&
                  line->block_end - line->block_start == line->strut_above + line->strut_below &&
                  line->block_end > line->block_start);
        }
        const litryn_block_layout_request bq = {.geometry = c.g.result};
        litryn_block_layout_report br;
        CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK &&
              br.result);
        const litryn_pagination_request pq = {.layout = br.result, .page_block_extent = 10};
        litryn_pagination_report pr;
        CHECK(litryn_pagination_build(litryn_allocator_system(), &pq, &pr) == LITRYN_OK &&
              pr.result);
        const litryn_glyph_geometry_request gq = {.pagination = pr.result};
        litryn_glyph_geometry_report gr;
        litryn_glyph_geometry_view gv;
        CHECK(litryn_glyph_geometry_build(litryn_allocator_system(), &gq, &gr) == LITRYN_OK &&
              gr.result);
        CHECK(litryn_glyph_geometry_get(gr.result, &gv) == LITRYN_OK && gv.line_count == count &&
              gv.page_count == count && gv.cluster_count == texts && gv.glyph_count == texts);
        if (!texts)
            CHECK(!b.fonts && !b.shapes);
        printf("persistent empty lower fixture %s: paragraphs=%zu scalars=%zu lines=%zu pages=%zu "
               "glyphs=%zu\n",
               pattern, count, texts, cv.line_count, gv.page_count, gv.glyph_count);
        litryn_glyph_geometry_destroy(gr.result);
        litryn_pagination_destroy(pr.result);
        litryn_block_layout_destroy(br.result);
        release(&c);
        litryn_line_compose_destroy(cr.result);
        cleanup(&s);
    }
    return true;
}

#endif
