#include "native_scene.h"
#include "glyph_geometry.h"
#include "native_scene_internal.h"
#include <string.h>

/* Whether two pages' records of one flow have the same bases (litryn_text_display_page_records) as
 * far as their draws read them. */
static bool same_draw_base(const litryn_run_bases *a, const litryn_run_bases *b)
{
    return a->source_glyph == b->source_glyph && a->source_cluster == b->source_cluster;
}

/* Whether two pages' draws are one chunk's read with the same bases: then every draw is equal
 * without reading it. */
static bool same_page_draws(const litryn_text_display_page_records *a,
                            const litryn_text_display_page_records *b)
{
    return a->chunk && a->chunk == b->chunk && a->pieces == b->pieces &&
           a->piece_count == b->piece_count && a->first_draw == b->first_draw &&
           a->draw_count == b->draw_count && a->page == b->page && a->line == b->line &&
           same_draw_base(&a->from[LITRYN_PAGE_FLOW_TEXT], &b->from[LITRYN_PAGE_FLOW_TEXT]) &&
           same_draw_base(&a->from[LITRYN_PAGE_FLOW_NOTES], &b->from[LITRYN_PAGE_FLOW_NOTES]) &&
           a->first_cluster == b->first_cluster && a->first_style == b->first_style;
}

/* Whether two displays hold the same lines and text. */
static bool lines_same(const litryn_text_display_view *a, const litryn_text_display_view *b)
{
    for (size_t i = 0; i < a->line_count; ++i)
    {
        const litryn_glyph_geometry_line x = litryn_text_display_line_at(a, i);
        const litryn_glyph_geometry_line y = litryn_text_display_line_at(b, i);
        if (!litryn_glyph_geometry_line_equal(&x, &y))
        {
            return false;
        }
    }
    for (size_t at = 0; at < a->display_length;)
    {
        size_t n = 0;
        const unsigned char *bytes = litryn_text_display_text(a, at, &n);
        if (!litryn_text_display_text_is(b, at, bytes, n))
        {
            return false;
        }
        at += n;
    }
    return true;
}

/* Whether two displays draw the same glyphs: every draw's every field, read by value, but for
 * pages whose draws are one chunk's read alike. */
static bool draws_same(const litryn_text_display_view *a, const litryn_text_display_view *b)
{
    size_t pa = 0;
    size_t pb = 0;
    for (size_t i = 0; i < a->draw_count; ++i)
    {
        const litryn_text_display_page_records *ra = litryn_text_display_seek(a, &pa, i, 1);
        const litryn_text_display_page_records *rb = litryn_text_display_seek(b, &pb, i, 1);
        if (i == ra->first_draw && ra->draw_count && ra->draw_count <= a->draw_count - i &&
            same_page_draws(ra, rb))
        {
            i += ra->draw_count - 1;
            continue;
        }
        const litryn_text_draw x = litryn_text_display_page_draw(ra, i - ra->first_draw);
        const litryn_text_draw y = litryn_text_display_page_draw(rb, i - rb->first_draw);
        const litryn_glyph_geometry_glyph *p = &x.geometry;
        const litryn_glyph_geometry_glyph *q = &y.geometry;
        if (x.style != y.style || p->face.value != q->face.value ||
            p->inline_origin != q->inline_origin || p->block_origin != q->block_origin ||
            p->inline_advance != q->inline_advance || p->block_advance != q->block_advance ||
            p->horizontal_scale_numerator != q->horizontal_scale_numerator ||
            p->horizontal_scale_denominator != q->horizontal_scale_denominator ||
            p->source_glyph != q->source_glyph || p->source_cluster != q->source_cluster ||
            p->page != q->page || p->line != q->line || p->cluster != q->cluster ||
            p->glyph != q->glyph)
        {
            return false;
        }
    }
    return true;
}

/* Takes a child's editing index: of what its inspection shows, of the same revision, and with the
 * targets of its text, `body` in this one. */
static litryn_result child_edit(child *c, const litryn_source *source,
                                const litryn_authored_result *authored, litryn_authored_handle body)
{
    const litryn_native_presentation *p = c->owner;
    TRY(litryn_native_edit_get(p->interaction.geometry, &c->edit));
    if (!identity(c->inspection.identity, c->edit.identity) ||
        (!c->retained && (p->edits.story_source != source || p->edits.story_authored != authored ||
                          !litryn_authored_handle_equal(p->edits.story_content, body) ||
                          p->edits.view != litryn_render_frame_semantics(p->frame))))
    {
        return c->retained ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_ERROR_REVISION_MISMATCH;
    }
    REQUIRE(c->edit.framed && c->edit.rows == c->inspection.rows &&
            c->edit.pages == c->inspection.pages && c->edit.lines == c->inspection.lines &&
            c->edit.clusters == c->inspection.clusters &&
            c->edit.targets == c->inspection.edit_target_count &&
            c->edit.targets == litryn_forward_target_count(&p->edits) &&
            c->edit.count <= SIZE_MAX / 2 && p->interaction.stop_count == 2 * c->edit.count);
    return LITRYN_OK;
}

litryn_result litryn_native_scene_child_check(
    const litryn_source *source, const litryn_authored_result *authored,
    const litryn_publishing *publishing, const litryn_publishing_view *model, size_t story,
    litryn_u64 publication, const litryn_native_presentation *p, const litryn_text_stand *stand,
    bool retained, bool asked, child *out)
{
    REQUIRE(p && stand && p->frame && p->inspection && (p->interaction.geometry != NULL) == asked);
    child c = {.owner = p, .stand = stand};
    litryn_inspection_work work;
    litryn_evaluated_snapshot semantic;
    litryn_authored_handle body = litryn_authored_handle_null();
    TRY(litryn_publishing_bind(publishing, source, model->source_id, authored, story, &body));
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &c.display));
    /* The scene holds a story's exact lines only: a pending page's (PUBLISHING "Pending pages")
     * are placed but hold no records, regions or cells, and nothing paints them. */
    c.placed_lines = c.display.line_count;
    c.display.line_count = c.display.exact_lines;
    c.display.cluster_count = c.display.exact_clusters;
    c.display.draw_count = c.display.exact_draws;
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(p->frame), &semantic));
    TRY(litryn_native_inspection_get(p->inspection, &c.inspection, &work));
    const litryn_inspection_identity expected = {publication,
                                                 c.display.resource_namespace,
                                                 semantic.identity.evaluation,
                                                 model->source_id.value,
                                                 model->revision,
                                                 litryn_source_length(source)};
    /* A retained story was bound to an earlier revision. Its dependencies were proved equal, its
     * geometry serves paint and hit tests, and it grants nothing until it is made current. */
    c.retained = retained;
    if (!retained &&
        (!identity(c.inspection.identity, expected) ||
         semantic.identity.publication != publication || c.display.publication != publication ||
         semantic.identity.source_id.value != model->source_id.value ||
         semantic.identity.revision != model->revision ||
         semantic.identity.source_length != expected.source_length ||
         semantic.story_source != source || semantic.story_authored != authored ||
         !litryn_authored_handle_equal(semantic.story_content, body)))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    REQUIRE(c.display.framed && c.inspection.framed && c.display.page_count == stand->pages.count &&
            c.inspection.pages == stand->pages.count &&
            c.display.line_count == c.inspection.lines &&
            c.display.cluster_count == c.inspection.clusters);
    TRY(asked ? child_edit(&c, source, authored, body) : LITRYN_OK);
    *out = c;
    return LITRYN_OK;
}

/* A blend composites into what lies beneath up to the nearest isolated group. SVG isolates a
 * clipped group, PDF a transparency group only: so the nearest clipped scope within the same
 * transparency group becomes one (litryn_text_svg_scope.isolated). */
static void isolate_blend(paint_stream *t)
{
    litryn_text_svg_graphic *records = t->s->graphics.data;
    for (unsigned k = t->open_count; k-- > 0;)
    {
        litryn_text_svg_scope *outer = &records[t->open[k]].scope;
        if (records[t->open[k]].op == LITRYN_TEXT_SVG_MASK_OPEN || outer->mask || outer->blend ||
            outer->isolated || outer->opacity != LITRYN_AFFINE_ONE)
        {
            return;
        }
        if (outer->clipped)
        {
            outer->isolated = true;
            return;
        }
    }
}

static litryn_result bend_add(paint_stream *t, const litryn_text_svg_graphic *paint);

litryn_result litryn_native_scene_stream_add(paint_stream *t, const litryn_text_svg_graphic *paint)
{
    if (t->bend && paint->op == LITRYN_TEXT_SVG_PAINT)
    {
        return bend_add(t, paint);
    }
    litryn_native_scene *s = t->s;
    size_t counted = 0;
    TRY(records(s, 1, &counted));
    litryn_text_svg_graphic stamped = *paint;
    stamped.figure = t->figure;
    stamped.figure_line = t->figure ? t->figure_line : 0;
    stamped.figure_text = t->figure ? t->figure_text : 0;
    stamped.in_text = t->figure && t->in_text;
    stamped.in_text_logical = stamped.in_text ? t->in_text_logical : 0;
    stamped.omitted = t->non_printing;
    stamped.frame = t->frame;
    if (paint->op == LITRYN_TEXT_SVG_CLOSE || paint->op == LITRYN_TEXT_SVG_MASK_CLOSE)
    {
        REQUIRE(t->open_count);
        --t->open_count;
    }
    else if (paint->op == LITRYN_TEXT_SVG_OPEN || paint->op == LITRYN_TEXT_SVG_MASK_OPEN)
    {
        if (paint->op == LITRYN_TEXT_SVG_OPEN && paint->scope.blend)
        {
            isolate_blend(t);
        }
        REQUIRE(t->open_count < sizeof(t->open) / sizeof(t->open[0]));
        t->open[t->open_count++] = s->graphics.length;
    }
    return litryn_vector_append(&s->graphics, &stamped, 1);
}

#if LITRYN_NATIVE_RASTER
litryn_result litryn_native_scene_bank_image(paint_stream *t, const unsigned char *digest,
                                             litryn_raster_image **selected,
                                             litryn_raster_view *resource)
{
    *selected = NULL;
    for (size_t at = 0; at < t->resource_count; ++at)
    {
        TRY(charge(t->s, 1));
        REQUIRE(t->resources[at]);
        const litryn_raster_view candidate = litryn_raster_image_view(t->resources[at]);
        if (!memcmp(candidate.digest, digest, 32))
        {
            REQUIRE(!*selected); /* Duplicate bank identity is ambiguous, even if equal. */
            *selected = t->resources[at];
            *resource = candidate;
        }
    }
    REQUIRE(*selected);
    return LITRYN_OK;
}
#endif

/* `count` lengths from `dash`, an odd pattern written twice as PDF and SVG both repeat it, held
 * for the scene's life (litryn_native_scene.held), which `paint` borrows. */
litryn_result litryn_native_scene_hold_dash(litryn_native_scene *s, const litryn_layout_unit *dash,
                                            size_t count, litryn_text_svg_graphic *paint)
{
    paint->dash = NULL;
    paint->dash_count = 0;
    if (!count)
    {
        return LITRYN_OK;
    }
    REQUIRE(dash && count <= SIZE_MAX / 2);
    const size_t period = count % 2 ? 2 * count : count;
    litryn_vector held;
    TRY(litryn_vector_init(&held, s->allocator, sizeof(litryn_layout_unit),
                           _Alignof(litryn_layout_unit)));
    litryn_result r = litryn_vector_reserve_exact(&held, period);
    r = r == LITRYN_OK ? litryn_vector_reserve(&s->held, s->held.length + 1) : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&held);
        return r;
    }
    for (size_t k = 0; k < period; ++k)
    {
        (void)litryn_vector_append(&held, &dash[k % count], 1);
    }
    paint->dash = held.data;
    paint->dash_count = period;
    return litryn_vector_append(&s->held, &held, 1); /* Reserved: it owns the lengths now. */
}

/* `count` stops from `stops`, held for the scene's life (litryn_native_scene.held), which
 * `gradient` borrows. */
static litryn_result hold_stops(litryn_native_scene *s, const litryn_gradient_stop *stops,
                                size_t count, litryn_text_svg_gradient *gradient)
{
    gradient->stops = NULL;
    gradient->count = 0;
    if (!count)
    {
        return LITRYN_OK;
    }
    litryn_vector held;
    TRY(litryn_vector_init(&held, s->allocator, sizeof(litryn_gradient_stop),
                           _Alignof(litryn_gradient_stop)));
    litryn_result r = litryn_vector_reserve_exact(&held, count);
    r = r == LITRYN_OK ? litryn_vector_reserve(&s->held, s->held.length + 1) : r;
    r = r == LITRYN_OK ? litryn_vector_append(&held, stops, count) : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&held);
        return r;
    }
    gradient->stops = held.data;
    gradient->count = count;
    return litryn_vector_append(&s->held, &held, 1); /* Reserved: it owns the stops now. */
}

/* A gradient (LANGUAGE §5) exact as the graph resolved it, spanning the record's box, its stops
 * read in the stream's lists and held (hold_stops). */
litryn_result litryn_native_scene_record_gradient(paint_stream *t, const litryn_gradient *g,
                                                  litryn_text_svg_gradient *gr)
{
    if (!g->count)
    {
        return LITRYN_OK;
    }
    const litryn_gradient_stop *stops = NULL;
    size_t count = 0;
    REQUIRE(litryn_stop_table_gradient(t->stops, g->stops, &stops, &count) && count == g->count &&
            count >= 2);
    gr->radial = g->radial;
    gr->angle_negative = g->angle.negative;
    gr->angle_numerator = g->angle.numerator;
    gr->angle_denominator = g->angle.denominator;
    return hold_stops(t->s, stops, count, gr);
}

/* Translate a segment into line space or back to the bent box's local coordinates.
 * Only the points carried by the verb are coordinates. */
static litryn_result bend_shift(litryn_path_segment *s, int64_t x, int64_t y, bool relative)
{
    REQUIRE((unsigned)s->verb <= LITRYN_PATH_CLOSE);
    const size_t count = s->verb == LITRYN_PATH_CLOSE   ? 0
                         : s->verb == LITRYN_PATH_CUBIC ? 3
                         : s->verb == LITRYN_PATH_QUAD  ? 2
                                                        : 1;
    for (size_t k = 0; k < count; ++k)
    {
        if (relative)
        {
            if ((x > 0 && s->x[k] < INT64_MIN + x) || (x < 0 && s->x[k] > INT64_MAX + x) ||
                (y > 0 && s->y[k] < INT64_MIN + y) || (y < 0 && s->y[k] > INT64_MAX + y))
            {
                return LITRYN_ERROR_LIMIT;
            }
            s->x[k] -= x;
            s->y[k] -= y;
        }
        else
        {
            if ((x > 0 && s->x[k] > INT64_MAX - x) || (x < 0 && s->x[k] < INT64_MIN - x) ||
                (y > 0 && s->y[k] > INT64_MAX - y) || (y < 0 && s->y[k] < INT64_MIN - y))
            {
                return LITRYN_ERROR_LIMIT;
            }
            s->x[k] += x;
            s->y[k] += y;
        }
    }
    return LITRYN_OK;
}

/* A record of a paragraph box on a path (paint_bent_box), drawn in line space, bent onto the path
 * (litryn_glyph_geometry_path_outline) and kept for the scene's life
 * (litryn_native_scene.outlines): its outline, or its box when it holds none, held relative to the
 * bent outline's bounds, which become its own. A fill's gradient spans those bounds; a closed
 * stroke's spans them grown as its line paints (litryn_text_svg_stroke_span); an edge's run was
 * spanned over the whole box bent (box_bend.bounds, as t->edge_span) and is moved to its new
 * corner. */
static litryn_result bend_add(paint_stream *t, const litryn_text_svg_graphic *paint)
{
    litryn_native_scene *s = t->s;
    const box_bend *b = t->bend;
    REQUIRE(!paint->line && !paint->image.encoded && !paint->head);
    litryn_path_segment square[5];
    const litryn_path_segment *in = paint->path ? paint->path : paint->outline;
    size_t count = paint->path ? paint->path_count : paint->outline_count;
    if (!count)
    {
        TRY(litryn_path_rectangle_segments(0, 0, paint->right - paint->left,
                                           paint->bottom - paint->top, square));
        in = square;
        count = 5;
    }
    litryn_vector line = {0};
    litryn_vector kept = {0};
    litryn_result r = litryn_vector_init(&line, s->allocator, sizeof(litryn_path_segment),
                                         _Alignof(litryn_path_segment));
    r = r == LITRYN_OK ? litryn_vector_init(&kept, s->allocator, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_path_segment at = in[i];
        r = bend_shift(&at, paint->left, paint->top, false);
        r = r == LITRYN_OK ? litryn_vector_append(&line, &at, 1) : r;
    }
    r = r == LITRYN_OK
            ? litryn_glyph_geometry_path_outline(&b->path, b->chords, b->chord_count, b->left,
                                                 b->anchor, line.data, line.length, &kept)
            : r;
    int64_t extent[4] = {0};
    r = r == LITRYN_OK && !litryn_path_bounds(kept.data, kept.length, extent)
            ? LITRYN_ERROR_INVALID_ARGUMENT
            : r;
    litryn_text_svg_graphic bent = *paint;
    litryn_path_segment *p = kept.data;
    for (size_t i = 0; r == LITRYN_OK && i < kept.length; ++i)
    {
        r = bend_shift(&p[i], extent[0], extent[1], true);
    }
    if (r == LITRYN_OK)
    {
        bent.path = kept.data;
        bent.path_count = kept.length;
        bent.outline_count = 0;
        bent.left = extent[0];
        bent.top = extent[1];
        bent.right = extent[2];
        bent.bottom = extent[3];
        if (bent.gradient.count && bent.gradient.placed)
        {
            if (paint->outlined && in[count - 1].verb == LITRYN_PATH_CLOSE)
            {
                bent.gradient.placed = false;
                litryn_text_svg_stroke_span(&bent);
            }
            else
            {
                const int64_t dx = paint->left - bent.left;
                const int64_t dy = paint->top - bent.top;
                bent.gradient.geometry[0] += dx;
                bent.gradient.geometry[1] += dy;
                if (!bent.gradient.radial)
                {
                    bent.gradient.geometry[2] += dx;
                    bent.gradient.geometry[3] += dy;
                }
            }
        }
        r = litryn_vector_reserve(&s->outlines, s->outlines.length + 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&s->outlines, &kept, 1);
    }
    if (r == LITRYN_OK)
    {
        /* Only the scene now owns the segments. */
        kept = (litryn_vector){0};
        t->bend = NULL;
        r = litryn_native_scene_stream_add(t, &bent);
        t->bend = b;
    }
    litryn_vector_destroy(&kept);
    litryn_vector_destroy(&line);
    return r;
}

/* Paint refused an effect where only paint can see why: the problem at its option. */
litryn_result litryn_native_scene_effect_refused(paint_stream *t, litryn_authored_origin at,
                                                 litryn_publishing_hint hint)
{
    if (t->s->refusal)
    {
        *t->s->refusal = (litryn_native_scene_refusal){.hint = hint, .origin = at};
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

void litryn_native_scene_text_places(const litryn_native_scene *s,
                                     const litryn_publishing_text_place **items, size_t *count)
{
    *items = s ? s->text_places.data : NULL;
    *count = s ? s->text_places.length : 0;
}

bool litryn_native_scene_text_places_held(const litryn_native_scene *s,
                                          const litryn_publishing_text_place *given, size_t count)
{
    const litryn_publishing_text_place *found = NULL;
    size_t left = 0;
    litryn_native_scene_text_places(s, &found, &left);
    for (size_t k = 0; k < count; ++k)
    {
        if (s && litryn_native_scene_page_pending(s, given[k].page))
        {
            continue;
        }
        if (!left || !litryn_publishing_text_places_equal(found, &given[k], 1))
        {
            return false;
        }
        ++found;
        --left;
    }
    return !left;
}

void litryn_native_scene_anchor_wraps(const litryn_native_scene *s,
                                      const litryn_publishing_anchor_wrap **items, size_t *count)
{
    *items = s ? s->anchor_wraps.data : NULL;
    *count = s ? s->anchor_wraps.length : 0;
}

const litryn_native_scene_run *litryn_native_scene_run_at(const litryn_native_scene_run *runs,
                                                          size_t count, size_t line, size_t *hint)
{
    size_t at = *hint < count && runs[*hint].first_line <= line ? *hint : 0;
    if (line - runs[at].first_line >= runs[at].count &&
        (++at == count || line < runs[at].first_line ||
         line - runs[at].first_line >= runs[at].count))
    {
        size_t lo = 0;
        size_t hi = count;
        while (hi - lo > 1)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (runs[mid].first_line <= line)
            {
                lo = mid;
            }
            else
            {
                hi = mid;
            }
        }
        at = lo;
    }
    *hint = at;
    return &runs[at];
}

litryn_result litryn_native_scene_get(const litryn_native_scene *s, litryn_native_scene_view *out)
{
    REQUIRE(s && out);
    *out = (litryn_native_scene_view){.identity = s->identity,
                                      .inspection = s->inspection,
                                      .interaction = s->interaction,
                                      .runs = s->runs.data,
                                      .run_count = s->runs.length,
                                      .line_count = s->line_count,
                                      .story_count = s->children.length,
                                      .visits = s->visits,
                                      .storage_bytes = s->live,
                                      .peak_bytes = s->peak,
                                      .pending = s->pending.length ? s->pending.data : NULL,
                                      .counted = s->counted};
    return LITRYN_OK;
}

litryn_result litryn_native_scene_replace_child(litryn_native_scene *s, const litryn_source *source,
                                                const litryn_authored_result *authored,
                                                const litryn_publishing *publishing, size_t story,
                                                const litryn_native_presentation *p)
{
    REQUIRE(s && p && story < s->children.length);
    litryn_publishing_view model;
    TRY(litryn_publishing_get(publishing, &model));
    child *children = s->children.data;
    const child *old = &children[story];
    child fresh;
    TRY(litryn_native_scene_child_check(source, authored, publishing, &model, story,
                                        s->identity.frame, p, old->stand, false, scene_asked(s),
                                        &fresh));
    /* The scene's stops, cells and paint were built from the retained geometry. */
    if (fresh.display.draw_count != old->display.draw_count ||
        fresh.display.rule_count != old->display.rule_count ||
        fresh.display.line_count != old->display.line_count ||
        fresh.display.cluster_count != old->display.cluster_count ||
        fresh.display.display_length != old->display.display_length ||
        fresh.edit.count != old->edit.count || fresh.edit.targets != old->edit.targets ||
        !draws_same(&fresh.display, &old->display) || !lines_same(&fresh.display, &old->display))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    /* Keep the scene's own running fields of this child; only its source of truth changes. */
    fresh.reading = old->reading;
    fresh.groups = old->groups;
    fresh.targets = old->targets;
    fresh.components = old->components;
    children[story] = fresh;
    return LITRYN_OK;
}

litryn_result litryn_native_scene_child(const litryn_native_scene *s, size_t story,
                                        const litryn_native_presentation **out)
{
    REQUIRE(s && out && story < s->children.length);
    *out = ((const child *)s->children.data)[story].owner;
    return LITRYN_OK;
}

const litryn_text_stand *litryn_native_scene_stand(const litryn_native_scene *s, size_t story)
{
    return s && story < s->children.length ? ((const child *)s->children.data)[story].stand : NULL;
}

litryn_result litryn_native_scene_stop(const litryn_native_scene *s, litryn_inspection_identity id,
                                       size_t global, litryn_native_scene_ref *out)
{
    REQUIRE(s && out && identity(id, s->identity));
    litryn_native_edit_stop checked;
    TRY(litryn_native_edit_stop_get(s->interaction, id, global, &checked));
    const scene_cells *cells = s->cells.data;
    size_t lo = 0;
    size_t hi = s->cells.length;
    REQUIRE(hi);
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (cells[mid].first <= global / 2)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    litryn_native_scene_ref ref = cells[lo].own;
    const child *c = &((const child *)s->children.data)[ref.story];
    ref.local = 2 * (ref.local + (global / 2 - cells[lo].first)) + global % 2;
    TRY(litryn_native_edit_stop_get(c->owner->interaction.geometry, c->edit.identity, ref.local,
                                    &checked));
    *out = ref;
    return LITRYN_OK;
}

litryn_result litryn_native_scene_locate_stop(const litryn_native_scene *s,
                                              litryn_inspection_identity id,
                                              litryn_native_scene_ref ref, size_t *out)
{
    REQUIRE(s && out && identity(id, s->identity) && ref.story < s->children.length);
    const child *c = &((const child *)s->children.data)[ref.story];
    litryn_native_edit_stop checked;
    TRY(litryn_native_edit_stop_get(c->owner->interaction.geometry, c->edit.identity, ref.local,
                                    &checked));
    /* Its page's cells in the scene, the text's among them. */
    size_t first = 0;
    size_t count = 0;
    litryn_native_edit_page_cells(
        s->interaction, litryn_text_stand_page(c->stand, (litryn_text_page){checked.page}), &first,
        &count, NULL);
    const size_t end = first + count;
    const scene_cells *cells = s->cells.data;
    size_t lo = 0;
    size_t hi = s->cells.length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (cells[mid].first < first)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const size_t cell = ref.local / 2;
    for (; lo < s->cells.length && cells[lo].first < end; ++lo)
    {
        const size_t past = lo + 1 < s->cells.length ? cells[lo + 1].first : end;
        if (cells[lo].own.story == ref.story && cell >= cells[lo].own.local &&
            cell - cells[lo].own.local < past - cells[lo].first)
        {
            const size_t global =
                2 * (cells[lo].first + (cell - cells[lo].own.local)) + ref.local % 2;
            TRY(litryn_native_edit_stop_get(s->interaction, id, global, &checked));
            *out = global;
            return LITRYN_OK;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result lookup(const litryn_native_scene *s, litryn_inspection_identity id,
                            size_t global, bool component, litryn_native_scene_ref *out)
{
    REQUIRE(s && out && identity(id, s->identity));
    const child *children = s->children.data;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        const child *c = &children[i];
        const size_t base = component ? c->components : c->targets;
        const size_t count = component ? c->inspection.component_count : c->edit.targets;
        if (global >= base && global - base < count)
        {
            *out = (litryn_native_scene_ref){i, global - base};
            return LITRYN_OK;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_native_scene_target(const litryn_native_scene *s,
                                         litryn_inspection_identity id, size_t global,
                                         litryn_native_scene_ref *out)
{
    return lookup(s, id, global, false, out);
}

litryn_result litryn_native_scene_component(const litryn_native_scene *s,
                                            litryn_inspection_identity id, size_t global,
                                            litryn_native_scene_ref *out)
{
    return lookup(s, id, global, true, out);
}

litryn_result litryn_native_scene_first_target(const litryn_native_scene *s,
                                               const litryn_native_presentation *owner, size_t *out)
{
    REQUIRE(s && owner && out);
    const child *children = s->children.data;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        if (children[i].owner == owner)
        {
            *out = children[i].targets;
            return LITRYN_OK;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

size_t litryn_native_scene_shown_line(const litryn_native_scene *s, size_t story, size_t local)
{
    const child *c = (const child *)s->children.data + story;
    if (!litryn_text_display_line_exact(&c->display, local))
    {
        return SIZE_MAX;
    }
    const litryn_native_scene_run *runs = s->runs.data;
    const size_t page = litryn_native_line_page(&c->display, c->stand, local);
    size_t low = 0;
    size_t high = s->runs.length;
    while (low < high) /* The page's first. */
    {
        const size_t middle = low + (high - low) / 2;
        if (runs[middle].page < page)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    for (; low < s->runs.length && runs[low].page == page; ++low)
    {
        const litryn_native_scene_run *r = &runs[low];
        if (r->owner.story == story && local >= r->owner.local && local - r->owner.local < r->count)
        {
            return r->first_line + (local - r->owner.local);
        }
    }
    return SIZE_MAX;
}

bool litryn_native_scene_stopped(const litryn_native_scene *s)
{
    return s->pending.length != 0;
}
