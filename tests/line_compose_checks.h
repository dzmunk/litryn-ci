#ifndef LITRYN_TEST_LINE_COMPOSE_CHECKS_H
#define LITRYN_TEST_LINE_COMPOSE_CHECKS_H
#include "line_compose.h"
#include "test.h"

/* What a composition tells of an earlier one (litryn_line_compose_patch), read against both: the
 * paragraphs and the lines of each gap between its runs are the earlier one's in their order, a
 * paragraph with all its lines, a line under its origin, every number moved by the gap's shift. */
static inline bool patch_tells(const litryn_line_compose_result *last,
                               const litryn_line_compose_result *now,
                               const litryn_line_compose_patch *p)
{
    litryn_line_compose_view o;
    litryn_line_compose_view v;
    CHECK(litryn_line_compose_get(last, &o) == LITRYN_OK &&
          litryn_line_compose_get(now, &v) == LITRYN_OK);
    const size_t runs = p->made.paragraphs.count;
    CHECK(p->made.lines.count == runs);
    CHECK(o.paragraph_count + litryn_edit_index_moved(&p->made.paragraphs, runs) ==
              v.paragraph_count &&
          o.line_count + litryn_edit_index_moved(&p->made.lines, runs) == v.line_count);
    for (size_t k = 0; k <= runs; ++k)
    {
        const litryn_edit_gap g = litryn_edit_index_gap(&p->made.paragraphs, k, o.paragraph_count);
        const litryn_edit_gap l = litryn_edit_index_gap(&p->made.lines, k, o.line_count);
        const litryn_line_compose_shift *by = &p->shift[k];
        CHECK(g.count <= o.paragraph_count && l.count <= o.line_count);
        CHECK(l.count || (!g.count && (!k || k == runs)));
        for (size_t i = 0; i < g.count; ++i)
        {
            const litryn_lineflow_paragraph a = litryn_line_compose_paragraph_at(&o, g.from + i);
            const litryn_lineflow_paragraph b = litryn_line_compose_paragraph_at(&v, g.to + i);
            CHECK(b.first_line - l.to == a.first_line - l.from && b.line_count == a.line_count &&
                  a.first_line - l.from < l.count &&
                  a.line_count <= l.count - (a.first_line - l.from));
        }
        for (size_t i = 0; i < l.count; ++i)
        {
            const litryn_line_compose_line a = litryn_line_compose_line_at(&o, l.from + i);
            const litryn_line_compose_line b = litryn_line_compose_line_at(&v, l.to + i);
            CHECK(litryn_line_origin_equal(a.origin, b.origin));
            CHECK(b.logical_start == a.logical_start + by->logical &&
                  b.logical_length == a.logical_length &&
                  b.display_start == a.display_start + by->bytes &&
                  b.display_length == a.display_length &&
                  b.first_mapping == a.first_mapping + by->mappings &&
                  b.mapping_count == a.mapping_count && b.natural_advance == a.natural_advance &&
                  b.run_count == a.run_count);
            for (size_t r = 0; r < a.run_count; ++r)
            {
                const litryn_line_compose_run_ref x =
                    litryn_line_compose_run_at(&o, a.first_run + r);
                const litryn_line_compose_run_ref y =
                    litryn_line_compose_run_at(&v, b.first_run + r);
                CHECK(y.first_cluster == x.first_cluster + by->clusters &&
                      y.first_glyph == x.first_glyph + by->glyphs &&
                      y.measurement_fragment == x.measurement_fragment + by->fragments &&
                      y.record->cluster_count == x.record->cluster_count);
            }
        }
    }
    return true;
}
#endif
