#include "glyph_inputs.h"

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)
#define REQUIRE(test) \
    do \
    { \
        if (!(test)) \
            return LITRYN_ERROR_INVALID_ARGUMENT; \
    } while (0)

static bool range(size_t first, size_t count, size_t total)
{
    return first <= total && count <= total - first;
}

static void read_line(litryn_glyph_inputs *inputs, size_t line, litryn_glyph_line_input *out)
{
    out->line = litryn_line_compose_read_line(&inputs->composition, line);
    out->fit = litryn_justification_line_at(&inputs->spacing, line);
    out->margin = litryn_margin_protrusion_line_at(&inputs->protrusion, line);
}

/* Line line's ranges, starting at `at`, and where the next line's start (next): its runs are its
 * own and hold its clusters in order. With `all`, what the lines before it have is counted. */
static litryn_result check_line(litryn_glyph_inputs *inputs, size_t line,
                                const litryn_glyph_starts *at, bool all, litryn_glyph_starts *next,
                                litryn_glyph_line_input *out)
{
    const litryn_line_compose_view *c = inputs->composition.view;
    read_line(inputs, line, out);
    const litryn_line_compose_line *l = &out->line;
    litryn_glyph_starts n = *at;
    REQUIRE(l->first_run == n.runs && range(n.runs, l->run_count, c->run_count));
    REQUIRE(l->first_visual_cluster == n.clusters &&
            range(n.clusters, l->visual_cluster_count, c->visual_cluster_count));
    for (size_t ri = n.runs; ri < n.runs + l->run_count; ++ri)
    {
        const litryn_line_compose_run_ref r_ref = litryn_line_compose_run_at(c, ri);
        const litryn_line_compose_run *r = r_ref.record;
        REQUIRE(r_ref.line == line && r_ref.first_cluster == n.clusters &&
                range(n.clusters, r->cluster_count, c->cluster_count));
        REQUIRE(range(r_ref.first_glyph, r->glyph_count, c->glyph_count) && r->units_per_em);
        REQUIRE(!all || n.glyphs <= c->glyph_count - r->glyph_count);
        n.glyphs += all ? r->glyph_count : 0;
        n.clusters += r->cluster_count;
    }
    REQUIRE(l->visual_cluster_count == n.clusters - at->clusters);
    n.runs += l->run_count;
    const litryn_justification_line *j = &out->fit;
    const litryn_font_expansion_line e_line =
        litryn_font_expansion_line_at(&inputs->expansion, line);
    const litryn_font_expansion_line *e = &e_line;
    const litryn_tracking_line t_read = litryn_tracking_read_line(&inputs->tracking, line, e);
    const litryn_tracking_line *t = &t_read;
    REQUIRE(j->input_line == line && e->input_line == line && t->input_line == line &&
            out->margin.input_line == line);
    REQUIRE(!all || range(n.spacing, j->adjustment_count, inputs->spacing.view->adjustment_count));
    REQUIRE(!all ||
            range(n.expansion, e->adjustment_count, inputs->expansion.view->adjustment_count));
    REQUIRE(!all ||
            range(n.tracking, t->adjustment_count, inputs->tracking.view->adjustment_count));
    n.spacing += j->adjustment_count;
    n.expansion += e->adjustment_count;
    n.tracking += t->adjustment_count;
    *next = n;
    return LITRYN_OK;
}

/* Where line line's ranges start, from the line before it (none: zero). */
static litryn_result line_start(litryn_glyph_inputs *inputs, size_t line, litryn_glyph_starts *at)
{
    *at = (litryn_glyph_starts){0};
    if (!line)
    {
        return LITRYN_OK;
    }
    const litryn_line_compose_line l_at =
        litryn_line_compose_read_line(&inputs->composition, line - 1);
    const litryn_line_compose_line *l = &l_at;
    REQUIRE(range(l->first_run, l->run_count, inputs->composition.view->run_count) &&
            range(l->first_visual_cluster, l->visual_cluster_count,
                  inputs->composition.view->visual_cluster_count));
    *at = (litryn_glyph_starts){.runs = l->first_run + l->run_count,
                                .clusters = l->first_visual_cluster + l->visual_cluster_count};
    return LITRYN_OK;
}

litryn_result litryn_glyph_inputs_read(litryn_glyph_inputs *inputs, size_t line,
                                       litryn_glyph_line_input *out)
{
    REQUIRE(line < inputs->composition.view->line_count);
    if (inputs->checked)
    {
        if (out)
        {
            read_line(inputs, line, out);
        }
        return LITRYN_OK;
    }
    litryn_glyph_line_input ignored;
    litryn_glyph_starts at = inputs->at;
    if (line != inputs->next)
    {
        TRY(line_start(inputs, line, &at));
    }
    TRY(check_line(inputs, line, &at, false, &inputs->at, out ? out : &ignored));
    inputs->next = line + 1;
    return LITRYN_OK;
}

litryn_result litryn_glyph_inputs_check(litryn_glyph_inputs *inputs, bool all)
{
    const litryn_line_compose_view *c = inputs->composition.view;
    litryn_glyph_starts at = {0};
    if (all)
    {
        litryn_glyph_line_input current;
        for (size_t line = 0; line < c->line_count; ++line)
        {
            TRY(check_line(inputs, line, &at, true, &at, &current));
        }
        REQUIRE(at.glyphs == c->glyph_count &&
                at.spacing == inputs->spacing.view->adjustment_count &&
                at.expansion == inputs->expansion.view->adjustment_count &&
                at.tracking == inputs->tracking.view->adjustment_count);
    }
    else
    {
        TRY(line_start(inputs, c->line_count, &at));
    }
    REQUIRE(at.runs == c->run_count && at.clusters == c->cluster_count &&
            at.clusters == c->visual_cluster_count);
    inputs->checked = all;
    return LITRYN_OK;
}
