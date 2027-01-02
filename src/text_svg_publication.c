/* A publication's paint gathered from its parts and rendered as SVG or PDF pages. */
#include "font_opentype_internal.h"
#include "pdf.h"
#include "text_svg_internal.h"
#include <hb.h>
#include <string.h>

static void segment(writer *w, const char *op, const float *coords, size_t n)
{
    if (w->status != LITRYN_OK)
    {
        return;
    }
    if (w->work.segments == w->limits.segments)
    {
        w->status = LITRYN_ERROR_LIMIT;
        w->draw_budget = 0;
        return;
    }
    ++w->work.segments;
    if (!w->pdf)
    {
        (void)literal(w, op);
    }
    for (size_t i = 0; i < n && w->status == LITRYN_OK; ++i)
    {
        const double *m = w->outline_matrix;
        /* Through the glyph's transform where a stroke's outline is written in page space. */
        (void)number(w, !m             ? coords[i]
                        : (i & 1) == 0 ? m[0] * coords[i] + m[2] * coords[i + 1] + m[4]
                                       : m[1] * coords[i - 1] + m[3] * coords[i] + m[5]);
        (void)literal(w, " ");
    }
    for (size_t i = 0; !w->outline_matrix && i + 1 < n; i += 2)
    {
        bound(w, coords[i], coords[i + 1]);
    }
    if (w->pdf)
    {
        const char *operator_name = *op == 'M'   ? "m\n"
                                    : *op == 'L' ? "l\n"
                                    : *op == 'C' ? "c\n"
                                                 : "h\n";
        (void)literal(w, operator_name);
    }
    if (w->status != LITRYN_OK)
    {
        w->draw_budget = 0;
    }
}

static void move(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    float c[] = {x, y};
    segment(d, "M", c, 2);
}

static void line(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    float c[] = {x, y};
    segment(d, "L", c, 2);
}

static void quad(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, float a,
                 float b, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    writer *w = d;
    if (w->pdf)
    {
        if (w->status != LITRYN_OK)
        {
            return;
        }
        if (w->work.segments == w->limits.segments)
        {
            w->status = LITRYN_ERROR_LIMIT;
            w->draw_budget = 0;
            return;
        }
        ++w->work.segments;
        /* Exact quadratic-to-cubic algebra in binary64; no intermediate float
         * truncation. This changes only downstream proof path serialization. */
        const double c[] = {s->current_x + 2.0 / 3.0 * ((double)x - s->current_x),
                            s->current_y + 2.0 / 3.0 * ((double)y - s->current_y),
                            a + 2.0 / 3.0 * ((double)x - a),
                            b + 2.0 / 3.0 * ((double)y - b),
                            a,
                            b};
        const double *m = w->outline_matrix;
        for (size_t i = 0; i < 6 && w->status == LITRYN_OK; ++i)
        {
            (void)number(w, !m             ? c[i]
                            : (i & 1) == 0 ? m[0] * c[i] + m[2] * c[i + 1] + m[4]
                                           : m[1] * c[i - 1] + m[3] * c[i] + m[5]);
            (void)literal(w, " ");
        }
        for (size_t i = 0; !m && i < 6; i += 2)
        {
            bound(w, c[i], c[i + 1]);
        }
        (void)literal(w, "c\n");
        if (w->status != LITRYN_OK)
        {
            w->draw_budget = 0;
        }
        return;
    }
    float c[] = {x, y, a, b};
    segment(d, "Q", c, 4);
}

static void cubic(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, float a,
                  float b, float c, float e, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    float v[] = {x, y, a, b, c, e};
    segment(d, "C", v, 6);
}

static void close_path(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    segment(d, "Z", NULL, 0);
}

static int64_t *budget(hb_draw_funcs_t *f, void *d, void *u)
{
    (void)f;
    (void)u;
    return &((writer *)d)->draw_budget;
}

static void text_shades_release(writer *w)
{
    litryn_deallocate(w->bytes.allocator, w->text_shades,
                      w->text_shade_capacity * sizeof(text_shade), _Alignof(text_shade));
    w->temporary_bytes -= w->text_shade_capacity * sizeof(text_shade);
    w->text_shades = NULL;
    w->text_shade_count = w->text_shade_capacity = 0;
}

/* An ink in range: a known space, shares at most one, Lab's a and b from -128 to 127. */
static bool ink_valid(const litryn_ink *ink)
{
    const litryn_u32 limit =
        ink->space == LITRYN_INK_LAB ? 2u * LITRYN_INK_LAB_OFFSET - 100u : LITRYN_INK_ONE;
    return ink->space <= LITRYN_INK_REGISTRATION && !ink->reserved[0] && !ink->reserved[1] &&
           !ink->reserved[2] && ink->value[0] <= LITRYN_INK_ONE && ink->value[1] <= limit &&
           ink->value[2] <= limit && ink->value[3] <= LITRYN_INK_ONE &&
           (ink->space == LITRYN_INK_SPOT) == (ink->spot != 0);
}

/* The fonts of a view's resources opened, and what draws their glyphs into a writer. */
typedef struct outliner
{
    hb_font_t **fonts;
    size_t faces;
    hb_draw_funcs_t *draw;
} outliner;

static void outliner_close(litryn_allocator a, outliner *o)
{
    hb_draw_funcs_destroy(o->draw);
    for (size_t i = 0; o->fonts && i < o->faces; ++i)
    {
        hb_font_destroy(o->fonts[i]);
    }
    litryn_deallocate(a, o->fonts, o->faces * sizeof(*o->fonts), _Alignof(hb_font_t *));
    *o = (outliner){0};
}

/* Room for so many fonts, none of them open yet, and what draws their outlines. */
static litryn_result outliner_make(litryn_allocator a, size_t faces, outliner *o)
{
    *o = (outliner){0};
    if (faces)
    {
        TRY(faces > SIZE_MAX / sizeof(*o->fonts)
                ? LITRYN_ERROR_OVERFLOW
                : litryn_allocate(a, faces * sizeof(*o->fonts), _Alignof(hb_font_t *),
                                  (void **)&o->fonts));
        /* Successful nonzero allocation must produce memory. Keep that invariant
         * explicit across this provider/allocator boundary and failure cleanup. */
        TRY(o->fonts ? LITRYN_OK : LITRYN_ERROR_OUT_OF_MEMORY);
        memset(o->fonts, 0, faces * sizeof(*o->fonts));
        o->faces = faces;
    }
    o->draw = hb_draw_funcs_create();
    TRY(!o->draw || hb_draw_funcs_is_immutable(o->draw) ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_OK);
    hb_draw_funcs_set_move_to_func(o->draw, move, NULL, NULL);
    hb_draw_funcs_set_line_to_func(o->draw, line, NULL, NULL);
    hb_draw_funcs_set_quadratic_to_func(o->draw, quad, NULL, NULL);
    hb_draw_funcs_set_cubic_to_func(o->draw, cubic, NULL, NULL);
    hb_draw_funcs_set_close_path_func(o->draw, close_path, NULL, NULL);
    hb_draw_funcs_set_get_budget_remaining_func(o->draw, budget, NULL, NULL);
    hb_draw_funcs_make_immutable(o->draw);
    return LITRYN_OK;
}

/* A publication's fonts opened, each at its face's place. */
static litryn_result fonts_open(const litryn_font_resources *resources,
                                litryn_u64 resource_namespace, size_t font_bytes, outliner *o)
{
    size_t bytes = 0;
    for (size_t i = 0; i < o->faces; ++i)
    {
        litryn_font_resource resource;
        TRY(litryn_font_resources_get(resources, resource_namespace, i + 1, &resource));
        if (resource.length > font_bytes - bytes)
        {
            return LITRYN_ERROR_LIMIT;
        }
        bytes += resource.length;
        TRY(litryn_font_opentype_open(&resource, &o->fonts[i]));
    }
    return LITRYN_OK;
}

/* The fonts of these glyphs opened, each at its place (litryn_text_svg_font_place). */
static litryn_result glyph_fonts_open(const writer *w, const litryn_text_svg_glyph *glyphs,
                                      size_t count, outliner *o)
{
    for (size_t k = 0; k < count; ++k)
    {
        if (k && glyphs[k].face == glyphs[k - 1].face)
        {
            continue;
        }
        const litryn_font_resources *in;
        litryn_u32 id;
        const size_t place = litryn_text_svg_font_place(w, glyphs[k].face, &in, &id);
        TRY(in && o->fonts ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT);
        litryn_font_resource resource;
        TRY(litryn_font_resources_get(in, litryn_font_resources_namespace(in), id, &resource));
        /* All a page was painted with were held to the limit together there. */
        TRY(o->fonts[place] ? LITRYN_OK
            : resource.length > w->limits.font_bytes
                ? LITRYN_ERROR_LIMIT
                : litryn_font_opentype_open(&resource, &o->fonts[place]));
    }
    return LITRYN_OK;
}

/* Whether what is to be painted keeps the writers' conditions: the limits, the pages' graphics and
 * rules in order and in range, every scope closed on its page, and for PDF/X-4 what it can write.
 */
static litryn_result paint_check(const litryn_text_display_view *input,
                                 const litryn_text_svg_limits *limits,
                                 const litryn_text_svg_graphic *graphics, size_t graphic_count,
                                 const litryn_text_svg_page_extent *bleed, size_t proof_page,
                                 const litryn_text_svg_inks *inks)
{
    const litryn_u64 segment_count = limits->segments;
    if (!limits->outlines || !limits->segments || segment_count > INT64_MAX ||
        !limits->output_bytes || !limits->faces || !limits->font_bytes || !limits->storage_bytes ||
        limits->provider_work <= 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_display_view v = *input;
    if (proof_page != SIZE_MAX &&
        (!bleed || proof_page >= v.page_count || bleed[proof_page].media[0] < 0 ||
         bleed[proof_page].media[1] < 0 || bleed[proof_page].media[2] < 0 ||
         bleed[proof_page].media[3] < 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* PDF/X-4 writes only what it can (litryn_text_svg_pdfx): the host's check said why first. */
    const litryn_text_svg_pdfx *pdfx = inks && bleed && proof_page == SIZE_MAX ? inks->pdfx : NULL;
    if (pdfx)
    {
        bool writable =
            litryn_text_svg_pdfx_profile(inks->cmyk_profile, inks->cmyk_profile_length) &&
            pdfx->identity_length[0] && pdfx->time >= 0 && pdfx->time <= INT64_C(253402300799);
        for (size_t i = 0; i < 4; ++i)
        {
            writable = writable && (!pdfx->identity_length[i] || pdfx->identity[i]) &&
                       litryn_text_svg_pdfx_text(pdfx->identity[i], pdfx->identity_length[i]);
        }
        for (size_t i = 0; writable && i < graphic_count; ++i)
        {
            writable = graphics[i].op != LITRYN_TEXT_SVG_PAINT || graphics[i].omitted ||
                       !graphics[i].image.encoded || litryn_text_svg_pdfx_image(&graphics[i].image);
        }
        /* PDF's page size limit, 14,400 units (200 inches) a side, bleed and slug included. */
        const litryn_layout_unit most = (litryn_layout_unit)200 << 32;
        for (size_t p = 0; writable && p < v.page_count; ++p)
        {
            writable =
                v.page_boxes[p].paper_width + bleed[p].media[1] + bleed[p].media[3] <= most &&
                v.page_boxes[p].paper_height + bleed[p].media[0] + bleed[p].media[2] <= most;
        }
        if (!writable)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* Any number of paint records (DEVELOPMENT "No artificial limits"). */
    if (graphic_count && !graphics)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (graphic_count > SIZE_MAX / 16)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    size_t open_scopes = 0;
    size_t open_masks = 0;
    for (size_t i = 0; i < graphic_count; ++i)
    {
        const litryn_text_svg_graphic *g = &graphics[i];
        if (g->page >= v.page_count ||
            g->before_line < litryn_text_display_page_at(&v, g->page).first_line ||
            g->before_line > litryn_text_display_page_at(&v, g->page).first_line +
                                 litryn_text_display_page_at(&v, g->page).line_count ||
            (i &&
             (g->page < graphics[i - 1].page ||
              (g->page == graphics[i - 1].page && g->before_line < graphics[i - 1].before_line))))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (i && g->page != graphics[i - 1].page && (open_scopes || open_masks))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (g->figure && g->figure_line != SIZE_MAX && g->figure_line >= v.line_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (g->op != LITRYN_TEXT_SVG_PAINT)
        {
            open_scopes += g->op == LITRYN_TEXT_SVG_OPEN;
            open_masks += g->op == LITRYN_TEXT_SVG_MASK_OPEN;
            if ((g->op == LITRYN_TEXT_SVG_CLOSE && !open_scopes) ||
                (g->op == LITRYN_TEXT_SVG_MASK_CLOSE && !open_masks))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            open_scopes -= g->op == LITRYN_TEXT_SVG_CLOSE;
            open_masks -= g->op == LITRYN_TEXT_SVG_MASK_CLOSE;
            if (g->op == LITRYN_TEXT_SVG_OPEN &&
                (g->scope.opacity < 0 || g->scope.opacity > LITRYN_AFFINE_ONE ||
                 g->scope.blend >= BLEND_MODES || (g->scope.isolated && !g->scope.clipped) ||
                 (g->scope.clip_count && !g->scope.clip) ||
                 (g->scope.clip_even_odd && !g->scope.clip_count)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            continue;
        }
        /* A gradient fills a shape or paints a stroke or its arrowhead: two or more stops, each in
         * range and never going back. */
        const litryn_text_svg_gradient *gr = &g->gradient;
        bool gradient_valid = !gr->count || (gr->count >= 2 && gr->stops && !g->image.encoded &&
                                             gr->angle_denominator);
        /* An outline held here is a whole closed one; a stroked outline is a shape's or a path's,
         * stroked. */
        if (g->outline_count > LITRYN_TEXT_SVG_OUTLINE ||
            (g->outline_count &&
             (g->path || g->line || g->image.encoded || g->outline[0].verb != LITRYN_PATH_MOVE)) ||
            (g->outline_count &&
             (g->left >= g->right || g->top >= g->bottom || (!g->outlined && g->stroke))) ||
            (g->outlined && (!(g->path || g->outline_count) || g->stroke <= 0)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* A stroke's line: a line's or a stroked outline's, aligned only on an outline, an even
         * number of positive dashes, and an aligned stroke's room within range. */
        bool line_valid =
            (!g->head || (g->outline_count && !g->outlined)) && g->cap <= 2 && g->join <= 2 &&
            g->align <= 2 && (!g->dash_count || g->dash) && !(g->dash_count & 1u) &&
            (g->line || g->outlined || (!g->cap && !g->join && !g->dash_count)) &&
            (g->outlined || !g->align) &&
            (!g->miter ||
             (g->outlined && g->miter >= LITRYN_AFFINE_ONE && g->miter <= INT64_C(1000) << 32)) &&
            !(g->even_odd && (g->outlined || g->line));
        for (size_t k = 0; line_valid && k < g->dash_count; ++k)
        {
            line_valid = g->dash[k] > 0;
        }
        if (line_valid && g->align)
        {
            const int64_t room = g->stroke <= INT64_MAX / 4 ? 4 * g->stroke : -1;
            line_valid = room > 0 && g->left >= INT64_MIN + room && g->top >= INT64_MIN + room &&
                         g->right <= INT64_MAX - room && g->bottom <= INT64_MAX - room;
        }
        if (!line_valid)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t k = 0; gradient_valid && k < gr->count; ++k)
        {
            /* One colour space for every stop, as a shading has. */
            const litryn_gradient_stop *stop = &gr->stops[k];
            gradient_valid = ink_valid(&stop->ink) && stop->ink.space == gr->stops[0].ink.space &&
                             stop->ink.spot == gr->stops[0].ink.spot && stop->at.denominator &&
                             !stop->at.negative && stop->at.numerator <= stop->at.denominator &&
                             stop->rgb <= 0xffffffu &&
                             (!k || gradient_at(gr, k - 1) <= gradient_at(gr, k));
        }
        if (!gradient_valid || !ink_valid(&g->ink) || g->rgb[0] > 255 || g->rgb[1] > 255 ||
            g->rgb[2] > 255 ||
            (g->path && (!g->path_count || g->line || (g->stroke && !g->outlined))) ||
            (!g->path && !g->outline_count && !g->image.encoded &&
             (g->line ? (g->stroke <= 0 || (g->left == g->right && g->top == g->bottom))
                      : (g->left >= g->right || g->top >= g->bottom || g->stroke != 0))))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_text_svg_image *im = &g->image;
        if (im->encoded)
        {
            if (g->line || !im->bytes || g->rgb[0] || g->rgb[1] || g->rgb[2] || g->path ||
                im->format > LITRYN_TEXT_SVG_DRAWING ||
                (im->format == LITRYN_TEXT_SVG_PDF) != (im->pdf_page != 0))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            /* A PDF's name is a project path's last segment: no byte the preview escapes. */
            const char *end = memchr(im->name, 0, sizeof(im->name));
            const size_t named = end ? (size_t)(end - im->name) : sizeof(im->name);
            for (size_t k = 0; im->format == LITRYN_TEXT_SVG_PDF && k <= named; ++k)
            {
                const char c = k < named ? im->name[k] : 0;
                if (named == sizeof(im->name) || !named || im->pdf_box > LITRYN_PDF_MEDIA ||
                    (k < named && !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                    (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            for (size_t axis = 0; axis < 2; ++axis)
            {
                if (im->clip[axis] >= im->clip[axis + 2] || im->image[axis] > im->clip[axis] ||
                    im->image[axis + 2] < im->clip[axis + 2] ||
                    (im->image[axis] < 0 && im->image[axis + 2] > INT64_MAX + im->image[axis]))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
        }
        else if (im->bytes)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (open_scopes || open_masks)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t faces = litryn_font_resources_count(v.resources);
    if (faces > limits->faces || faces > SIZE_MAX / sizeof(hb_font_t *))
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (v.rule_count && (!v.record_store || !v.page_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < v.rule_count; ++i)
    {
        const litryn_text_rule rule = litryn_text_display_rule_at(&v, i);
        const litryn_text_rule *r = &rule;
        if (r->page >= v.page_count ||
            r->line < litryn_text_display_page_at(&v, r->page).first_line ||
            r->line - litryn_text_display_page_at(&v, r->page).first_line >=
                litryn_text_display_page_at(&v, r->page).line_count ||
            !litryn_font_face_id(r->face.value) || litryn_font_face_id(r->face.value) > faces ||
            r->inline_start >= r->inline_end || r->materialized_size <= 0 || !r->units_per_em ||
            r->gradient > v.gradient_count ||
            (i && (r->page < litryn_text_display_rule_at(&v, i - 1).page ||
                   r->line < litryn_text_display_rule_at(&v, i - 1).line)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

/* Internal paint projection only. A scene never becomes a render_frame or a
 * synthetic semantic/itemization owner. Both callers provide checked native draws. */
static litryn_result render_view(litryn_allocator a, const litryn_text_display_view *input,
                                 litryn_text_svg_limits limits, litryn_vector *out,
                                 litryn_text_svg_work *work, litryn_text_svg_observe_fn observe,
                                 void *observer, size_t staged_bytes,
                                 const litryn_text_svg_graphic *graphics, size_t graphic_count,
                                 const litryn_text_svg_page_extent *bleed, size_t proof_page,
                                 litryn_text_svg_paging *paging, const litryn_text_svg_line *order,
                                 const litryn_text_svg_inks *inks)
{
    if ((!out && !paging) || !work)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(paint_check(input, &limits, graphics, graphic_count, bleed, proof_page, inks));
    const litryn_text_display_view v = *input;
    const size_t faces = litryn_font_resources_count(v.resources);
    if (staged_bytes > limits.storage_bytes ||
        faces * sizeof(hb_font_t *) > limits.storage_bytes - staged_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    writer w = {.limits = limits,
                .proof_page = proof_page,
                .paging = paging,
                .numbered = paging ? v.resources : NULL,
                .bleed = bleed,
                .order = order,
                .inks = inks,
                .graphics = graphics,
                .graphic_count = graphic_count,
                .observe = observe,
                .observer = observer,
                .draw_budget = limits.provider_work,
                .temporary_bytes = staged_bytes + faces * sizeof(hb_font_t *)};
    w.work.peak_bytes = w.temporary_bytes;
    outliner o = {0};
    litryn_result s = litryn_vector_init(&w.bytes, a, 1, 1);
    s = s == LITRYN_OK ? outliner_make(a, faces, &o) : s;
    s = s == LITRYN_OK ? fonts_open(v.resources, v.resource_namespace, limits.font_bytes, &o) : s;
    if (s == LITRYN_OK)
    {
        if (observe)
        {
            observe(observer, 1);
        }
        s = litryn_text_svg_emit(&w, &v, o.fonts, o.draw);
        text_shades_release(&w);
        litryn_text_svg_heads_release(&w);
        litryn_text_svg_glyphs_release(&w);
        litryn_text_svg_crossings_release(&w.crossings, a);
        litryn_text_svg_mask_regions_release(&w);
    }
    if (observe)
    {
        observe(observer, 3);
    }
    outliner_close(a, &o);
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&w.bytes);
        return s;
    }
    w.work.bytes = w.handed + w.bytes.length;
    w.work.provider_work = limits.provider_work - w.draw_budget;
    *work = w.work;
    if (paging)
    {
        litryn_vector_destroy(&w.bytes); /* Each page was handed over. */
        return LITRYN_OK;
    }
    *out = w.bytes;
    return LITRYN_OK;
}

litryn_result litryn_text_svg_outline_definitions(litryn_vector *out,
                                                  const litryn_font_resources *const *resources,
                                                  size_t resource_count,
                                                  const litryn_text_svg_glyph *glyphs, size_t count,
                                                  litryn_text_svg_limits limits,
                                                  litryn_text_svg_work *work)
{
    if (!out || !work || (count && !glyphs) || (resource_count && !resources) ||
        limits.provider_work <= 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t faces = 0;
    for (size_t k = 0; k < resource_count; ++k)
    {
        const size_t more = litryn_font_resources_count(resources[k]);
        TRY(more > SIZE_MAX - faces ? LITRYN_ERROR_OVERFLOW : LITRYN_OK);
        faces += more;
    }
    const size_t before = out->length;
    writer w = {.bytes = *out,
                .limits = limits,
                .proof_page = SIZE_MAX,
                .among = resources,
                .among_count = resource_count,
                .draw_budget = limits.provider_work};
    outliner o = {0};
    litryn_result s = outliner_make(out->allocator, faces, &o);
    s = s == LITRYN_OK ? glyph_fonts_open(&w, glyphs, count, &o) : s;
    s = s == LITRYN_OK ? litryn_text_svg_outlines_element(&w, o.fonts, o.draw, glyphs, count) : s;
    litryn_text_svg_glyphs_release(&w);
    outliner_close(out->allocator, &o);
    *out = w.bytes;
    if (s != LITRYN_OK)
    {
        out->length = before;
        return s;
    }
    w.work.bytes = out->length - before;
    w.work.provider_work = limits.provider_work - w.draw_budget;
    *work = w.work;
    return LITRYN_OK;
}

static litryn_result render(litryn_allocator a, const litryn_text_display *input,
                            litryn_text_svg_limits limits, litryn_vector *out,
                            litryn_text_svg_work *work, litryn_text_svg_observe_fn observe,
                            void *observer)
{
    if (observe)
    {
        observe(observer, 0);
    }
    litryn_text_display_view view;
    TRY(litryn_text_display_get(input, &view));
    return render_view(a, &view, limits, out, work, observe, observer, 0, NULL, 0, NULL, SIZE_MAX,
                       NULL, NULL, NULL);
}

litryn_result litryn_text_svg_fragment_observe(litryn_allocator a, const litryn_text_display *d,
                                               litryn_text_svg_limits limits, litryn_vector *out,
                                               litryn_text_svg_work *work,
                                               litryn_text_svg_observe_fn observe, void *observer)
{
    return render(a, d, limits, out, work, observe, observer);
}

typedef struct publication_paint
{
    litryn_allocator allocator;
    litryn_text_display_view *parts;
    litryn_glyph_geometry_page *pages;
    litryn_page_box *boxes;
    litryn_text_draw_style *styles; /* Every part's, in part order. */
    /* Every part's gradients, in part order; a copied style's index moved past the earlier
     * parts'. Part 0's own when borrowed. */
    litryn_gradient *gradients;
    size_t gradient_count;
    litryn_stop_table stops; /* The gradients' stops, every part's held again; unused borrowed. */
    /* Global, in paint order; like the bytes, a PDF's only, and always the publication's own. Each
     * page's are held as one line chunk, its entry's bases zero (litryn_text_display_view). */
    litryn_glyph_geometry_line *lines;
    litryn_line_compose_view text_view; /* Its bytes, the view's text. */
    litryn_text_display_line_chunk *line_chunks;
    litryn_text_display_page_lines *page_lines;
    unsigned char *seen, *display;
    size_t display_length; /* Only a PDF, which offers text, keeps the parts' bytes. */
    size_t *bases;         /* Each part's first line, display byte, draw style and gradient. */
    size_t parts_count, page_count, cluster_count, draw_count, style_count, rule_count, line_count,
        kept_lines, seen_count, storage; /* seen: one per line of its parts. */
    /* The publication's lines refer to the displays' run records in paint order, even for
     * output. A repeated line takes another place and an omitted line takes no piece. */
    litryn_text_display_page_records *records;
    litryn_text_display_piece *pieces;
    size_t piece_count, piece_room;
    /* With one part already in paint order the view borrows its pages of records and rules. */
    bool borrowed;
    /* Output's records when some are omitted: the rest, masks numbered again. */
    litryn_text_svg_graphic *kept;
    size_t kept_count;
} publication_paint;

static void publication_destroy(publication_paint *p)
{
#define FREE(field, n, T) litryn_deallocate(p->allocator, p->field, p->n * sizeof(T), _Alignof(T))
    if (p->bases)
    {
        litryn_deallocate(p->allocator, p->bases, 4 * p->parts_count * sizeof(size_t),
                          _Alignof(size_t));
    }
    FREE(parts, parts_count, litryn_text_display_view);
    FREE(pages, page_count, litryn_glyph_geometry_page);
    FREE(boxes, page_count, litryn_page_box);
    FREE(records, page_count, litryn_text_display_page_records);
    if (!p->borrowed)
    {
        FREE(pieces, piece_room, litryn_text_display_piece);
        FREE(styles, style_count, litryn_text_draw_style);
        FREE(gradients, gradient_count, litryn_gradient);
    }
    FREE(lines, kept_lines, litryn_glyph_geometry_line);
    FREE(line_chunks, page_count, litryn_text_display_line_chunk);
    FREE(page_lines, page_count, litryn_text_display_page_lines);
    FREE(display, display_length, unsigned char);
    FREE(seen, seen_count, unsigned char);
    FREE(kept, kept_count, litryn_text_svg_graphic);
    litryn_stop_table_destroy(&p->stops);
#undef FREE
}

static litryn_result reserve_paint(publication_paint *p, size_t count, size_t width,
                                   size_t alignment, size_t storage_cap, void **out)
{
    if (count > (storage_cap - p->storage) / width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (count)
    {
        TRY(litryn_allocate(p->allocator, count * width, alignment, out));
        memset(*out, 0, count * width);
        p->storage += count * width;
    }
    return LITRYN_OK;
}

/* As reserve_paint, for arrays written whole before they are read: not cleared. */
static litryn_result reserve_written(publication_paint *p, size_t count, size_t width,
                                     size_t alignment, size_t storage_cap, void **out)
{
    if (count > (storage_cap - p->storage) / width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (count)
    {
        TRY(litryn_allocate(p->allocator, count * width, alignment, out));
        p->storage += count * width;
    }
    return LITRYN_OK;
}

/* The publication's lines, when it keeps them, held per page as a display holds them: a chunk of
 * each page's lines, every number global. */
static litryn_result page_lines(publication_paint *p, litryn_text_svg_limits limits)
{
    if (!p->kept_lines)
    {
        return LITRYN_OK;
    }
    TRY(reserve_paint(p, p->page_count, sizeof(*p->line_chunks),
                      _Alignof(litryn_text_display_line_chunk), limits.storage_bytes,
                      (void **)&p->line_chunks));
    TRY(reserve_paint(p, p->page_count, sizeof(*p->page_lines),
                      _Alignof(litryn_text_display_page_lines), limits.storage_bytes,
                      (void **)&p->page_lines));
    for (size_t i = 0; i < p->page_count; ++i)
    {
        const litryn_glyph_geometry_page *g = &p->pages[i];
        if (g->first_line > p->kept_lines || g->line_count > p->kept_lines - g->first_line)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        p->line_chunks[i] = (litryn_text_display_line_chunk){
            .allocator = p->allocator,
            .references = 1,
            .count = g->line_count,
            .counted = true,
            .lines = g->line_count ? p->lines + g->first_line : NULL};
        litryn_text_display_line_chunk_flows(&p->line_chunks[i]);
        p->page_lines[i] = (litryn_text_display_page_lines){
            .chunk = g->line_count ? &p->line_chunks[i] : NULL, .first_line = g->first_line};
    }
    return LITRYN_OK;
}

static litryn_result paint_count(size_t n, size_t *remaining, size_t *total)
{
    if (n > *remaining || n > SIZE_MAX - *total)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *remaining -= n;
    *total += n;
    return LITRYN_OK;
}

/* Refer to a line with clusters, in the place it takes in the publication. Its records
 * already occupy one piece. The publication's piece carries the source flow's bases and
 * the part's offset in the published text. The page need not know which part it came from. */
static void piece_add(publication_paint *p, litryn_text_display_page_records *page,
                      const litryn_text_display_page_records *source,
                      const litryn_glyph_geometry_line *line, size_t in, size_t out, size_t cluster,
                      size_t glyph, size_t style, size_t text, size_t paint, litryn_layout_unit dx,
                      litryn_layout_unit dy)
{
    const litryn_text_display_piece *part =
        litryn_text_display_piece_of(source, line->first_cluster - source->first_cluster, false);
    const size_t offset = in - (source->line + part->line);
    litryn_text_display_piece q = {
        .run = part->run,
        .placed = part->placed + offset,
        .first_cluster = cluster - page->first_cluster,
        .cluster_count = line->cluster_count,
        .first_draw = glyph - page->first_draw,
        .draw_count = line->glyph_count,
        .first = (litryn_u32)(part->first + offset),
        .line_count = 1,
        .line = (litryn_u32)(out - page->line),
        .style = (litryn_u32)(style + source->first_style + part->style),
        .first_rule = page->rule_count,
        .gradient = (litryn_u32)paint + part->gradient,
        .bases = litryn_run_bases_add(&source->from[part->flow], &part->bases),
        .x = part->x + dx,
        .y = part->y + dy};
    q.bases.text += text;
    if (page->piece_count)
    {
        litryn_text_display_piece *last = &p->pieces[p->piece_count - 1];
        if (last->run == q.run && last->first + last->line_count == q.first &&
            last->line + last->line_count == q.line &&
            last->placed + last->line_count == q.placed && last->style == q.style &&
            last->gradient == q.gradient && last->x == q.x && last->y == q.y &&
            litryn_run_bases_equal(&last->bases, &q.bases))
        {
            ++last->line_count;
            last->cluster_count += q.cluster_count;
            last->draw_count += q.draw_count;
            return;
        }
    }
    else
    {
        page->pieces = &p->pieces[p->piece_count];
    }
    p->pieces[p->piece_count++] = q;
    ++page->piece_count;
}

/* The one page of a part whose lines a publication page holds, every one in order so far: `next`
 * is the line after the last; `page` SIZE_MAX when it holds anything else. */
typedef struct whole_source
{
    size_t display, page, next;
} whole_source;

/* When all the lines are one page's in order its glyph list is the publication page's. */
static void source_uses(publication_paint *p, const whole_source *source, size_t page)
{
    if (source->page == SIZE_MAX)
    {
        return;
    }
    const litryn_text_display_view *v = &p->parts[source->display];
    const litryn_text_display_page_records *r = litryn_text_display_records_at(v, source->page);
    const litryn_glyph_geometry_page held = litryn_text_display_page_at(v, source->page);
    const litryn_glyph_geometry_page *g = &held;
    if (source->next == g->first_line + g->line_count &&
        p->pages[page].glyph_count == r->draw_count && r->listed)
    {
        p->records[page].listed = true;
        p->records[page].uses = r->uses;
        p->records[page].use_count = r->use_count;
    }
}

/* A single display in publication order lends all its page records. Its pieces already
 * give each line's range. Only the order and the page counts and bases need checking. */
static bool in_paint_order(const litryn_text_display_view *v, const litryn_text_svg_line *order,
                           size_t count, bool output)
{
    if (count != v->line_count)
    {
        return false;
    }
    size_t line = 0;
    size_t cluster = 0;
    size_t draw = 0;
    for (size_t i = 0; i < v->page_count; ++i)
    {
        const litryn_glyph_geometry_page page = litryn_text_display_page_at(v, i);
        const litryn_text_display_page_records *r = litryn_text_display_records_at(v, i);
        if (page.first_line != line || page.line_count > count - line ||
            r->first_cluster != cluster || r->first_draw != draw ||
            r->cluster_count != page.cluster_count || r->draw_count != page.glyph_count ||
            r->cluster_count > v->cluster_count - cluster || r->draw_count > v->draw_count - draw ||
            (page.line_count && (r->line != line || r->page != i)))
        {
            return false;
        }
        cluster += r->cluster_count;
        draw += r->draw_count;
        for (size_t j = 0; j < page.line_count; ++j, ++line)
        {
            if (order[line].display || order[line].line != line || order[line].page != i ||
                order[line].repeated || (output && order[line].omitted))
            {
                return false;
            }
        }
    }
    return line == count && cluster == v->cluster_count && draw == v->draw_count;
}

/* The page boxes are the publication's. A PDF also needs the lines and text in its own arrays. */
static litryn_result publication_borrow(publication_paint *p,
                                        const litryn_text_svg_publication *given,
                                        litryn_text_svg_limits limits, bool output,
                                        litryn_text_display_view *out)
{
    const litryn_text_display_view *v = &p->parts[0];
    TRY(reserve_paint(p, p->page_count, sizeof(*p->pages), _Alignof(litryn_glyph_geometry_page),
                      limits.storage_bytes, (void **)&p->pages));
    TRY(reserve_paint(p, p->page_count, sizeof(*p->boxes), _Alignof(litryn_page_box),
                      limits.storage_bytes, (void **)&p->boxes));
    p->borrowed = true;
    p->kept_lines = output ? v->line_count : 0;
    p->display_length = output ? v->display_length : 0;
    TRY(reserve_paint(p, p->kept_lines, sizeof(*p->lines), _Alignof(litryn_glyph_geometry_line),
                      limits.storage_bytes, (void **)&p->lines));
    TRY(reserve_paint(p, p->display_length, 1, 1, limits.storage_bytes, (void **)&p->display));
    for (size_t i = 0; i < p->kept_lines; ++i)
    {
        p->lines[i] = litryn_text_display_line_at(v, i);
    }
    if (output)
    {
        TRY(litryn_text_display_copy_text(v, p->display));
    }
    p->cluster_count = v->cluster_count;
    p->draw_count = v->draw_count;
    p->style_count = v->draw_style_count;
    p->rule_count = v->rule_count;
    for (size_t i = 0; i < p->page_count; ++i)
    {
        p->boxes[i] = given->pages[i];
        p->pages[i] = litryn_text_display_page_at(v, i);
        p->pages[i].input_page = i;
        p->pages[i].block_extent = p->boxes[i].consumed_flow_extent;
        p->pages[i].blank = p->boxes[i].blank;
        p->pages[i].overfull = p->boxes[i].overfull;
    }
    TRY(page_lines(p, limits));
    p->text_view =
        (litryn_line_compose_view){.display_utf8 = p->display, .display_length = p->display_length};
    *out = (litryn_text_display_view){.publication =
                                          limits.publication ? limits.publication : v->publication,
                                      .resource_namespace = v->resource_namespace,
                                      .resources = v->resources,
                                      .page_store = p->pages,
                                      .page_boxes = p->boxes,
                                      .page_count = p->page_count,
                                      .record_store = v->record_store,
                                      .draw_count = p->draw_count,
                                      .draw_style_count = p->style_count,
                                      .gradients = v->gradients,
                                      .gradient_count = v->gradient_count,
                                      .stops = v->stops,
                                      .rule_count = p->rule_count,
                                      .cluster_count = p->cluster_count,
                                      .composition = &p->text_view,
                                      .display_length = p->display_length,
                                      .page_lines = p->page_lines,
                                      .line_count = v->line_count,
                                      .exact_pages = p->page_count,
                                      .exact_lines = v->exact_lines,
                                      .exact_clusters = v->exact_clusters,
                                      .exact_draws = v->exact_draws,
                                      .framed = true};
    return LITRYN_OK;
}

/* Count a repeated line again. A line with clusters takes at most one piece. What is painted is any
 * selection of exact pages. */
static litryn_result count_lines(publication_paint *p, const litryn_text_svg_line *order,
                                 size_t line_count, size_t repeat_count, bool output,
                                 size_t *records, size_t *pieces)
{
    size_t repeated = 0;
    size_t with_records = 0;
    for (size_t i = 0; i < line_count; ++i)
    {
        const litryn_text_svg_line ref = order[i];
        const litryn_text_display_view *v =
            ref.display < p->parts_count ? &p->parts[ref.display] : NULL;
        if (!v || ref.line >= v->line_count || !litryn_text_display_line_exact(v, ref.line) ||
            (ref.repeated && repeated == repeat_count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_glyph_geometry_line line = litryn_text_display_line_at(v, ref.line);
        const size_t rules = litryn_text_display_rules_from(v, ref.line + 1) -
                             litryn_text_display_rules_from(v, ref.line);
        TRY(paint_count(1, records, &p->line_count));
        TRY(paint_count(line.cluster_count, records, &p->cluster_count));
        TRY(paint_count(line.glyph_count, records, &p->draw_count));
        TRY(paint_count(rules, records, &p->rule_count));
        repeated += ref.repeated;
        with_records += line.cluster_count && !(output && ref.omitted);
    }
    *pieces = with_records;
    return repeated == repeat_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* `records` is what the publication's bound leaves beside its graphics. `output` (count_lines)
 * keeps its texts' bytes and lines with their paint. */
static litryn_result publication_collect(publication_paint *p,
                                         const litryn_text_svg_publication *given, size_t records,
                                         litryn_text_svg_limits limits, bool output,
                                         litryn_text_display_view *out)
{
    const litryn_text_display *const *parts = given->texts;
    const size_t count = given->text_count;
    const litryn_text_svg_line *order = given->lines;
    const size_t line_count = given->line_count;
    if ((count ? !parts : line_count != 0) || (line_count && !order) ||
        (given->page_count && !given->pages) || (limits.repeat_count && !limits.repeats) ||
        !records || !limits.storage_bytes || !litryn_allocator_is_valid(p->allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(paint_count(count, &records, &p->parts_count));
    TRY(reserve_paint(p, count, sizeof(*p->parts), _Alignof(litryn_text_display_view),
                      limits.storage_bytes, (void **)&p->parts));
    /* Sized to the parts (DEVELOPMENT "No artificial limits"): no part table. */
    if (count > SIZE_MAX / (4 * sizeof(size_t)))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(reserve_paint(p, 4 * count, sizeof(size_t), _Alignof(size_t), limits.storage_bytes,
                      (void **)&p->bases));
    /* Reserved above for every part; with no part there is no table and no loop below. */
    size_t *bases = p->bases;
    if (count && !bases)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t *line_base = bases;
    size_t *display_base = count ? bases + count : NULL;
    size_t *style_base = count ? bases + 2 * count : NULL;
    size_t *paint_base = count ? bases + 3 * count : NULL;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_text_display_view *v = &p->parts[i];
        TRY(litryn_text_display_get(parts[i], v));
        if (!v->framed || (i && (v->resources != p->parts[0].resources ||
                                 v->resource_namespace != p->parts[0].resource_namespace)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        line_base[i] = p->seen_count;
        if (v->line_count > SIZE_MAX - p->seen_count)
        {
            return LITRYN_ERROR_LIMIT;
        }
        p->seen_count += v->line_count;
        style_base[i] = p->style_count;
        paint_base[i] = p->gradient_count;
        TRY(paint_count(v->draw_style_count, &records, &p->style_count));
        TRY(paint_count(v->gradient_count, &records, &p->gradient_count));
        if (p->gradient_count >= UINT32_MAX)
        {
            return LITRYN_ERROR_LIMIT;
        }
        if (p->style_count > UINT32_MAX)
        {
            return LITRYN_ERROR_LIMIT;
        }
        if (output)
        {
            if (v->display_length > SIZE_MAX - p->display_length)
            {
                return LITRYN_ERROR_LIMIT;
            }
            display_base[i] = p->display_length;
            p->display_length += v->display_length;
        }
    }
    TRY(paint_count(given->page_count, &records, &p->page_count));
    if (count == 1 && p->parts[0].page_count == p->page_count &&
        !litryn_text_display_stopped(&p->parts[0]) &&
        in_paint_order(&p->parts[0], order, line_count, output))
    {
        if (limits.repeat_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(paint_count(p->parts[0].line_count, &records, &p->line_count));
        TRY(paint_count(p->parts[0].cluster_count, &records, &p->cluster_count));
        TRY(paint_count(p->parts[0].draw_count, &records, &p->draw_count));
        TRY(paint_count(p->parts[0].rule_count, &records, &p->rule_count));
        return publication_borrow(p, given, limits, output, out);
    }
    TRY(count_lines(p, order, line_count, limits.repeat_count, output, &records, &p->piece_room));
    /* A placed record's page, line, cluster and draw numbers share the geometry's width. */
    if (line_count >= UINT32_MAX - 1 || p->cluster_count >= UINT32_MAX - 1 ||
        p->draw_count >= UINT32_MAX - 1 || p->page_count >= UINT32_MAX - 1)
    {
        return LITRYN_ERROR_LIMIT;
    }
#define ALLOC(field, n, T) \
    TRY(reserve_paint(p, p->n, sizeof(T), _Alignof(T), limits.storage_bytes, (void **)&p->field))
#define WRITTEN(field, n, T) \
    TRY(reserve_written(p, p->n, sizeof(T), _Alignof(T), limits.storage_bytes, (void **)&p->field))
    ALLOC(pages, page_count, litryn_glyph_geometry_page);
    ALLOC(boxes, page_count, litryn_page_box);
    WRITTEN(pieces, piece_room, litryn_text_display_piece);
    WRITTEN(styles, style_count, litryn_text_draw_style);
    WRITTEN(gradients, gradient_count, litryn_gradient);
    p->kept_lines = output ? line_count : 0;
    ALLOC(lines, kept_lines, litryn_glyph_geometry_line);
    ALLOC(seen, seen_count, unsigned char);
    ALLOC(display, display_length, unsigned char);
    ALLOC(records, page_count, litryn_text_display_page_records);
#undef WRITTEN
#undef ALLOC
    for (size_t i = 0, gradient_base = 0; i < count; ++i)
    {
        size_t style_page = 0;
        for (size_t k = 0; k < p->parts[i].draw_style_count; ++k)
        {
            const litryn_text_display_page_records *r =
                litryn_text_display_seek(&p->parts[i], &style_page, k, 2);
            litryn_text_draw_style *st = &p->styles[style_base[i] + k];
            *st = r->styles[k - r->first_style];
            if (st->gradient > p->parts[i].gradient_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            st->gradient += st->gradient ? (litryn_u32)gradient_base : 0;
        }
        if (p->parts[i].gradient_count)
        {
            memcpy(p->gradients + gradient_base, p->parts[i].gradients,
                   p->parts[i].gradient_count * sizeof(*p->gradients));
        }
        /* Each part's stops held again in the publication's own lists. */
        if (!i)
        {
            TRY(litryn_stop_table_init(&p->stops, p->allocator));
        }
        for (size_t k = 0; k < p->parts[i].gradient_count; ++k)
        {
            litryn_gradient *g = &p->gradients[gradient_base + k];
            TRY(litryn_stop_table_translate_gradient(&p->stops, p->parts[i].stops, g->stops,
                                                     &g->stops));
        }
        gradient_base += p->parts[i].gradient_count;
    }
    const size_t held = litryn_stop_table_bytes(&p->stops);
    if (held > limits.storage_bytes - p->storage)
    {
        return LITRYN_ERROR_LIMIT;
    }
    p->storage += held;
    for (size_t i = 0; output && i < count; ++i)
    {
        if (p->parts[i].display_length)
        {
            TRY(litryn_text_display_copy_text(&p->parts[i], p->display + display_base[i]));
        }
    }
    for (size_t page = 0; page < p->page_count; ++page)
    {
        p->boxes[page] = given->pages[page];
        p->pages[page] =
            (litryn_glyph_geometry_page){.input_page = page,
                                         .block_extent = p->boxes[page].consumed_flow_extent,
                                         .blank = p->boxes[page].blank,
                                         .overfull = p->boxes[page].overfull};
    }
    /* What output writes of the lines: a PDF or a standalone page (which keep the text) leaves an
     * omitted line in its place with no cluster, glyph or rule. */
    size_t cluster = 0;
    size_t glyph = 0;
    size_t rule = 0;
    size_t omitted[3] = {0}; /* Clusters, glyphs and rules left out. */
    size_t previous_page = 0;
    size_t records_page = SIZE_MAX;
    /* The one source page whose lines, all in order, a page holds so far (its glyph uses). */
    whole_source source = {.page = SIZE_MAX};
    size_t repeated = 0;
    for (size_t i = 0; i < line_count; ++i)
    {
        const litryn_text_svg_line ref = order[i];
        if (!ref.repeated && p->seen[line_base[ref.display] + ref.line])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* A repeated line's records move to its place by its offsets. */
        const litryn_text_svg_repeat *moved = ref.repeated ? &limits.repeats[repeated++] : NULL;
        p->seen[line_base[ref.display] + ref.line] |= !ref.repeated;
        const litryn_text_display_view *v = &p->parts[ref.display];
        const litryn_glyph_geometry_line line_value = litryn_text_display_line_at(v, ref.line);
        const litryn_glyph_geometry_line *line = &line_value;
        const size_t at = ref.page;
        const litryn_layout_unit dx = moved ? moved->inline_offset : 0;
        const litryn_layout_unit dy = moved ? moved->block_offset : 0;
        if (at < previous_page || at >= p->page_count ||
            !litryn_page_box_same_layout(p->boxes[at], v->page_boxes[line->page]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        previous_page = at;
        if (output)
        {
            p->lines[i] = *line;
            p->lines[i].first_cluster = cluster;
            p->lines[i].first_glyph = glyph;
            p->lines[i].page = at;
            p->lines[i].block_start += dy;
            p->lines[i].baseline += dy;
            p->lines[i].block_end += dy;
            p->lines[i].inline_origin += dx;
        }
        litryn_glyph_geometry_page *page = &p->pages[at];
        ++page->line_count;
        const bool omit = output && ref.omitted;
        const size_t clusters = omit ? 0 : line->cluster_count;
        const size_t glyphs = omit ? 0 : line->glyph_count;
        if (omit)
        {
            p->lines[i].cluster_count = p->lines[i].glyph_count = 0;
            omitted[0] += line->cluster_count;
            omitted[1] += line->glyph_count;
        }
        page->cluster_count += clusters;
        page->glyph_count += glyphs;
        if (at != records_page)
        {
            if (records_page != SIZE_MAX)
            {
                source_uses(p, &source, records_page);
            }
            records_page = at;
            p->records[at].line = i;
            p->records[at].first_cluster = cluster;
            p->records[at].first_draw = glyph;
            source = (whole_source){.display = ref.display,
                                    .page = moved || omit ? SIZE_MAX : line->page,
                                    .next = litryn_text_display_page_at(v, line->page).first_line};
        }
        if (source.page != SIZE_MAX && (moved || omit || ref.display != source.display ||
                                        line->page != source.page || ref.line != source.next))
        {
            source.page = SIZE_MAX;
        }
        ++source.next;
        if (clusters)
        {
            piece_add(p, &p->records[at], litryn_text_display_records_at(v, line->page), line,
                      ref.line, i, cluster, glyph, style_base[ref.display],
                      display_base[ref.display], paint_base[ref.display], dx, dy);
        }
        const size_t rules = litryn_text_display_rules_from(v, ref.line + 1) -
                             litryn_text_display_rules_from(v, ref.line);
        if (rules > p->rule_count - (rule + omitted[2]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (omit)
        {
            omitted[2] += rules;
        }
        else
        {
            p->records[at].rule_count += rules;
            rule += rules;
        }
        cluster += clusters;
        glyph += glyphs;
    }
    if (records_page != SIZE_MAX)
    {
        source_uses(p, &source, records_page);
    }
    if (cluster + omitted[0] != p->cluster_count || glyph + omitted[1] != p->draw_count ||
        rule + omitted[2] != p->rule_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t lines = 0;
    size_t first_rule = 0;
    cluster = 0;
    glyph = 0;
    for (size_t i = 0; i < p->page_count; ++i)
    {
        p->pages[i].first_line = lines;
        p->pages[i].first_cluster = cluster;
        p->pages[i].first_glyph = glyph;
        lines += p->pages[i].line_count;
        cluster += p->pages[i].cluster_count;
        glyph += p->pages[i].glyph_count;
    }
    for (size_t i = 0; i < p->page_count; ++i)
    {
        const litryn_glyph_geometry_page *g = &p->pages[i];
        litryn_text_display_page_records *r = &p->records[i];
        r->page = i;
        r->line = g->first_line;
        r->first_rule = first_rule;
        first_rule += r->rule_count;
        r->styles = p->styles;
        r->style_count = p->style_count;
        r->first_cluster = g->first_cluster;
        r->first_draw = g->first_glyph;
        r->cluster_count = g->cluster_count;
        r->draw_count = g->glyph_count;
    }
    /* No text holds no face: the publication names its pages' resources
     * (litryn_text_svg_publication). */
    const litryn_u64 publication =
        !count || limits.publication ? limits.publication : p->parts[0].publication;
    const litryn_u64 resources = !count ? publication : p->parts[0].resource_namespace;
    /* Only fields used by the paint backend are projected. This view never
     * escapes as a text display, and has no semantic or editable-source owner. */
    TRY(page_lines(p, limits));
    p->text_view =
        (litryn_line_compose_view){.display_utf8 = p->display, .display_length = p->display_length};
    *out = (litryn_text_display_view){.publication = publication,
                                      .resource_namespace = resources,
                                      .resources = !count ? NULL : p->parts[0].resources,
                                      .page_store = p->pages,
                                      .page_boxes = p->boxes,
                                      .page_count = p->page_count,
                                      .record_store = p->records,
                                      .draw_count = glyph,
                                      .draw_style_count = p->style_count,
                                      .gradients = p->gradients,
                                      .gradient_count = p->gradient_count,
                                      .stops = &p->stops,
                                      .rule_count = rule,
                                      .cluster_count = cluster,
                                      .composition = &p->text_view,
                                      .display_length = p->display_length,
                                      .page_lines = p->page_lines,
                                      .line_count = line_count,
                                      .exact_pages = p->page_count,
                                      .exact_lines = line_count,
                                      .exact_clusters = cluster,
                                      .exact_draws = glyph,
                                      .framed = true};
    return LITRYN_OK;
}

/* Output leaves omitted records out: a mask's ordinal is its place among its page's kept
 * definitions. Nothing is copied when none is omitted. */
static litryn_result publication_keep(publication_paint *p, const litryn_text_svg_graphic *graphics,
                                      size_t count, litryn_text_svg_limits limits, bool *filtered)
{
    size_t kept = 0;
    for (size_t i = 0; i < count; ++i)
    {
        kept += !graphics[i].omitted;
    }
    *filtered = kept != count;
    if (!*filtered)
    {
        return LITRYN_OK;
    }
    if (kept)
    {
        TRY(reserve_paint(p, kept, sizeof(litryn_text_svg_graphic),
                          _Alignof(litryn_text_svg_graphic), limits.storage_bytes,
                          (void **)&p->kept));
    }
    p->kept_count = kept;
    const size_t most = litryn_text_svg_page_masks(graphics, count);
    size_t *renumbered = NULL;
    if (most)
    {
        TRY(reserve_paint(p, most, sizeof(*renumbered), _Alignof(size_t), limits.storage_bytes,
                          (void **)&renumbered));
    }
    litryn_result r = LITRYN_OK;
    size_t seen = 0;
    size_t written = 0;
    size_t page = SIZE_MAX;
    size_t at = 0;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const litryn_text_svg_graphic *g = &graphics[i];
        if (g->page != page)
        {
            page = g->page;
            seen = written = 0;
        }
        if (g->op == LITRYN_TEXT_SVG_MASK_OPEN)
        {
            if (seen >= most || written >= (unsigned)-1)
            {
                r = LITRYN_ERROR_LIMIT;
                break;
            }
            renumbered[seen++] = g->omitted ? 0 : ++written;
        }
        if (g->omitted)
        {
            continue;
        }
        p->kept[at] = *g;
        if (g->op == LITRYN_TEXT_SVG_OPEN && g->scope.mask)
        {
            /* A kept scope names an omitted mask, or none. */
            r = g->scope.mask <= seen && renumbered[g->scope.mask - 1]
                    ? r
                    : LITRYN_ERROR_INVALID_ARGUMENT;
            p->kept[at].scope.mask = r == LITRYN_OK ? (unsigned)renumbered[g->scope.mask - 1] : 0;
        }
        ++at;
    }
    if (renumbered)
    {
        litryn_deallocate(p->allocator, renumbered, most * sizeof(*renumbered), _Alignof(size_t));
        p->storage -= most * sizeof(*renumbered);
    }
    return r;
}

/* With `bleed`, the publication's, page `proof_page` alone as output; else, with `paging`, the
 * editor's pages one by one. */
static litryn_result publication_output(litryn_allocator a,
                                        const litryn_text_svg_publication *given,
                                        const litryn_text_svg_page_extent *bleed, size_t proof_page,
                                        litryn_text_svg_limits limits, litryn_vector *out,
                                        litryn_text_svg_work *work, litryn_text_svg_paging *paging)
{
    if (!given || (bleed ? !out : !paging) || !work || given->graphic_count > given->records)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_svg_graphic *graphics = given->graphics;
    size_t graphic_count = given->graphic_count;
    publication_paint p = {.allocator = a};
    litryn_text_display_view v;
    litryn_result status =
        publication_collect(&p, given, given->records - graphic_count, limits, bleed != NULL, &v);
    if (status == LITRYN_OK && bleed)
    {
        bool filtered = false;
        status = publication_keep(&p, graphics, graphic_count, limits, &filtered);
        if (filtered)
        {
            graphics = p.kept;
            graphic_count = p.kept_count;
        }
    }
    litryn_text_svg_observe_fn observe = paging ? paging->observe : NULL;
    if (status == LITRYN_OK && observe)
    {
        observe(paging->observer, 0);
    }
    if (status == LITRYN_OK)
    {
        status = render_view(a, &v, limits, out, work, observe, observe ? paging->observer : NULL,
                             p.storage, graphics, graphic_count, bleed, proof_page, paging,
                             given->lines, given->inks);
    }
    publication_destroy(&p);
    return status;
}

litryn_result litryn_text_svg_publication_pages(litryn_allocator a,
                                                const litryn_text_svg_publication *given,
                                                litryn_text_svg_limits limits,
                                                litryn_text_svg_work *work,
                                                litryn_text_svg_paging *paging)
{
    if (!given || !paging || !paging->page || (given->page_count && !paging->numbers))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return publication_output(a, given, NULL, SIZE_MAX, limits, NULL, work, paging);
}

/* A PDF being written: its writer, and its faces, opened with the first pages that have text. */
struct litryn_text_svg_pdf
{
    writer w;
    outliner faces;
    const litryn_font_resources *resources;
    bool failed;
};

void litryn_text_svg_pdf_destroy(litryn_text_svg_pdf *pdf)
{
    if (!pdf)
    {
        return;
    }
    const litryn_allocator a = pdf->w.bytes.allocator;
    litryn_text_svg_pdf_close_file(&pdf->w, pdf->faces.fonts);
    text_shades_release(&pdf->w);
    litryn_text_svg_crossings_release(&pdf->w.crossings, a);
    outliner_close(a, &pdf->faces);
    litryn_vector_destroy(&pdf->w.bytes);
    litryn_deallocate(a, pdf, sizeof(*pdf), _Alignof(litryn_text_svg_pdf));
}

litryn_result litryn_text_svg_pdf_begin(litryn_allocator a, size_t pages,
                                        const litryn_text_svg_inks *inks,
                                        litryn_text_svg_limits limits, litryn_text_svg_pdf **out)
{
    if (!out || limits.provider_work <= 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    litryn_text_svg_pdf *pdf = NULL;
    TRY(litryn_allocate(a, sizeof(*pdf), _Alignof(litryn_text_svg_pdf), (void **)&pdf));
    *pdf = (litryn_text_svg_pdf){.w = {.limits = limits,
                                       .pdf = true,
                                       .proof_page = SIZE_MAX,
                                       .inks = inks,
                                       .pdfx = inks ? inks->pdfx : NULL,
                                       .draw_budget = limits.provider_work}};
    litryn_result r = litryn_vector_init(&pdf->w.bytes, a, 1, 1);
    if (r != LITRYN_OK)
    {
        litryn_deallocate(a, pdf, sizeof(*pdf), _Alignof(litryn_text_svg_pdf));
        return r;
    }
    r = litryn_text_svg_pdf_charge(&pdf->w, sizeof(*pdf));
    r = r == LITRYN_OK ? litryn_text_svg_pdf_open_file(&pdf->w, pages) : r;
    if (r != LITRYN_OK)
    {
        litryn_text_svg_pdf_destroy(pdf);
        return r;
    }
    *out = pdf;
    return LITRYN_OK;
}

/* The faces of the first pages that have text, which every later page's are too. */
static litryn_result pdf_faces(litryn_text_svg_pdf *pdf, const litryn_text_display_view *v)
{
    const size_t faces = litryn_font_resources_count(v->resources);
    if (!faces || pdf->resources)
    {
        return !faces || pdf->resources == v->resources ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_allocator a = pdf->w.bytes.allocator;
    TRY(litryn_text_svg_pdf_charge(&pdf->w, faces * sizeof(hb_font_t *)));
    outliner_close(a, &pdf->faces);
    TRY(outliner_make(a, faces, &pdf->faces));
    TRY(fonts_open(v->resources, v->resource_namespace, pdf->w.limits.font_bytes, &pdf->faces));
    pdf->resources = v->resources;
    return LITRYN_OK;
}

litryn_result litryn_text_svg_pdf_add(litryn_text_svg_pdf *pdf,
                                      const litryn_text_svg_publication *given,
                                      const litryn_text_svg_structure *structure,
                                      litryn_text_svg_limits limits)
{
    if (!pdf || pdf->failed || !given || !given->bleed || given->inks != pdf->w.inks ||
        given->graphic_count > given->records)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    writer *w = &pdf->w;
    const litryn_allocator a = w->bytes.allocator;
    publication_paint p = {.allocator = a};
    litryn_text_display_view v;
    bool filtered = false;
    litryn_result r =
        publication_collect(&p, given, given->records - given->graphic_count, limits, true, &v);
    r = r == LITRYN_OK
            ? publication_keep(&p, given->graphics, given->graphic_count, limits, &filtered)
            : r;
    w->limits = limits;
    w->graphics = filtered ? p.kept : given->graphics;
    w->graphic_count = filtered ? p.kept_count : given->graphic_count;
    w->bleed = given->bleed;
    w->order = given->lines;
    w->structure = structure;
    r = r == LITRYN_OK ? paint_check(&v, &limits, w->graphics, w->graphic_count, given->bleed,
                                     SIZE_MAX, given->inks)
                       : r;
    r = r == LITRYN_OK ? litryn_text_svg_pdf_charge(w, p.storage) : r;
    if (r == LITRYN_OK)
    {
        r = pdf_faces(pdf, &v);
        r = r == LITRYN_OK
                ? litryn_text_svg_pdf_write_pages(w, &v, pdf->faces.fonts, pdf->faces.draw)
                : r;
        w->temporary_bytes -= p.storage;
    }
    w->graphics = NULL;
    w->graphic_count = 0;
    w->bleed = NULL;
    w->order = NULL;
    w->structure = NULL;
    publication_destroy(&p);
    pdf->failed = r != LITRYN_OK;
    return r;
}

litryn_result litryn_text_svg_pdf_end(litryn_text_svg_pdf *pdf,
                                      const litryn_text_svg_structure *structure,
                                      litryn_vector *out, litryn_text_svg_work *work)
{
    if (!pdf || pdf->failed || !out || !work)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    writer *w = &pdf->w;
    w->structure = structure;
    const litryn_result r = litryn_text_svg_pdf_write_end(w, pdf->faces.fonts);
    w->structure = NULL;
    pdf->failed = true; /* Ended, whatever came of it. */
    if (r != LITRYN_OK)
    {
        return r;
    }
    w->work.bytes = w->bytes.length;
    w->work.provider_work = w->limits.provider_work - w->draw_budget;
    *work = w->work;
    *out = w->bytes;
    return litryn_vector_init(&w->bytes, out->allocator, 1, 1);
}

litryn_result litryn_text_svg_publication_page(litryn_allocator a,
                                               const litryn_text_svg_publication *given,
                                               size_t page, litryn_text_svg_limits limits,
                                               litryn_vector *out, litryn_text_svg_work *work)
{
    if (!given || !given->bleed || page == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return publication_output(a, given, given->bleed, page, limits, out, work, NULL);
}
