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

/* Internal paint projection only. A scene never becomes a render_frame or a
 * synthetic semantic/itemization owner. Both callers provide checked native draws. */
static litryn_result render_view(litryn_allocator a, const litryn_text_display_view *input,
                                 litryn_text_svg_limits limits, litryn_vector *out,
                                 litryn_text_svg_work *work, litryn_text_svg_observe_fn observe,
                                 void *observer, size_t staged_bytes,
                                 const litryn_text_svg_graphic *graphics, size_t graphic_count,
                                 const litryn_text_svg_page_extent *bleed, size_t proof_page,
                                 litryn_text_svg_paging *paging, const litryn_text_svg_line *order,
                                 const litryn_text_svg_structure *structure,
                                 const litryn_text_svg_inks *inks)
{
    const litryn_u64 segment_count = limits.segments;
    if (!out || !work || !limits.outlines || !limits.segments || segment_count > INT64_MAX ||
        !limits.output_bytes || !limits.faces || !limits.font_bytes || !limits.storage_bytes ||
        limits.provider_work <= 0)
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
    /* Any number of paint records (DEVELOPMENT "No artificial limits"); PDF object numbering takes
     * four per record. */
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
    size_t faces = litryn_font_resources_count(v.resources);
    if (faces > limits.faces || faces > SIZE_MAX / sizeof(hb_font_t *))
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (v.rule_count && !v.rule_store)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < v.rule_count; ++i)
    {
        const litryn_text_rule rule = litryn_text_display_rule_at(&v, i), *r = &rule;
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
    /* The distinct outlines are at most the pages' glyph lists together (a page's draws where it
     * has none): the table is sized by the glyphs a document uses, not by every glyph it draws
     * (a long word of one letter drew 262,144 glyphs into a 24 MB table for two outlines). */
    size_t used = 0;
    size_t expected = 0;
    bool by_draw = false;
    for (size_t p = 0; p < v.page_count && !by_draw; ++p)
    {
        const litryn_text_display_page_records *r = litryn_text_display_records_at(&v, p);
        by_draw = r->first_draw != expected || r->draw_count > v.draw_count - expected;
        expected += by_draw ? 0 : r->draw_count;
        for (size_t at = 0; !by_draw && at < r->draw_count;)
        {
            const glyph_range range = glyphs_from(r, at);
            used += range.count;
            at += range.draws;
        }
    }
    if (by_draw || expected != v.draw_count || used > v.draw_count)
    {
        used = v.draw_count;
    }
    /* A pending page's paint keeps the retained outlines defined (pending_outlines). */
    const size_t kept_outlines =
        paging && paging->retained_definitions && (v.exact_pages < v.page_count || v.pending)
            ? paging->retained_glyphs_length / (2 * sizeof(litryn_u64))
            : 0;
    if (kept_outlines > SIZE_MAX - used)
    {
        return LITRYN_ERROR_LIMIT;
    }
    used += kept_outlines;
    size_t maximum = used < limits.outlines ? used : limits.outlines;
    size_t slots = 2;
    while (slots / 2 < maximum)
    {
        if (slots > SIZE_MAX / 2)
        {
            return LITRYN_ERROR_LIMIT;
        }
        slots *= 2;
    }
    if (slots > SIZE_MAX / sizeof(entry))
    {
        return LITRYN_ERROR_LIMIT;
    }
    hb_font_t **fonts = NULL;
    entry *entries = NULL;
    hb_draw_funcs_t *draw = NULL;
    if (staged_bytes > limits.storage_bytes ||
        faces * sizeof(*fonts) > limits.storage_bytes - staged_bytes ||
        slots * sizeof(*entries) > limits.storage_bytes - staged_bytes - faces * sizeof(*fonts))
    {
        return LITRYN_ERROR_LIMIT;
    }
    writer w = {.limits = limits,
                .pdf = bleed != NULL && proof_page == SIZE_MAX,
                .proof_page = proof_page,
                .paging = paging,
                .bleed = bleed,
                .order = order,
                .structure = structure,
                .inks = inks,
                .pdfx = pdfx,
                .graphics = graphics,
                .graphic_count = graphic_count,
                .observe = observe,
                .observer = observer,
                .draw_budget = limits.provider_work,
                .temporary_bytes =
                    staged_bytes + faces * sizeof(*fonts) + slots * sizeof(*entries)};
    w.work.peak_bytes = w.temporary_bytes;
    litryn_result s = litryn_vector_init(&w.bytes, a, 1, 1);
    if (s == LITRYN_OK && faces)
    {
        s = litryn_allocate(a, faces * sizeof(*fonts), _Alignof(hb_font_t *), (void **)&fonts);
    }
    if (fonts)
    {
        memset(fonts, 0, faces * sizeof(*fonts));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_allocate(a, slots * sizeof(*entries), _Alignof(entry), (void **)&entries);
    }
    if (entries)
    {
        memset(entries, 0, slots * sizeof(*entries));
    }
    /* Successful nonzero allocation must produce memory. Keep that invariant
     * explicit across this provider/allocator boundary and failure cleanup. */
    if (s == LITRYN_OK && (!entries || (faces && !fonts)))
    {
        s = LITRYN_ERROR_OUT_OF_MEMORY;
    }
    size_t bytes = 0;
    for (size_t i = 0; s == LITRYN_OK && i < faces; ++i)
    {
        litryn_font_resource resource;
        s = litryn_font_resources_get(v.resources, v.resource_namespace, i + 1, &resource);
        if (s == LITRYN_OK && resource.length > limits.font_bytes - bytes)
        {
            s = LITRYN_ERROR_LIMIT;
        }
        if (s == LITRYN_OK)
        {
            bytes += resource.length;
            s = litryn_font_opentype_open(&resource, &fonts[i]);
        }
    }
    if (s == LITRYN_OK)
    {
        draw = hb_draw_funcs_create();
        if (!draw || hb_draw_funcs_is_immutable(draw))
        {
            s = LITRYN_ERROR_OUT_OF_MEMORY;
        }
        else
        {
            hb_draw_funcs_set_move_to_func(draw, move, NULL, NULL);
            hb_draw_funcs_set_line_to_func(draw, line, NULL, NULL);
            hb_draw_funcs_set_quadratic_to_func(draw, quad, NULL, NULL);
            hb_draw_funcs_set_cubic_to_func(draw, cubic, NULL, NULL);
            hb_draw_funcs_set_close_path_func(draw, close_path, NULL, NULL);
            hb_draw_funcs_set_get_budget_remaining_func(draw, budget, NULL, NULL);
            hb_draw_funcs_make_immutable(draw);
            if (observe)
            {
                observe(observer, 1);
            }
            s = w.pdf ? litryn_text_svg_emit_pdf(&w, &v, fonts, draw, entries, slots, bleed)
                      : litryn_text_svg_emit(&w, &v, fonts, draw, entries, slots);
            text_shades_release(&w);
            litryn_deallocate(w.bytes.allocator, w.heads, w.head_capacity * sizeof(*w.heads),
                              _Alignof(struct line_head));
            w.temporary_bytes -= w.head_capacity * sizeof(*w.heads);
            litryn_text_svg_mask_regions_release(&w);
        }
    }
    if (observe)
    {
        observe(observer, 3);
    }
    hb_draw_funcs_destroy(draw);
    if (fonts)
    {
        for (size_t i = 0; i < faces; ++i)
        {
            hb_font_destroy(fonts[i]);
        }
    }
    litryn_deallocate(a, fonts, faces * sizeof(*fonts), _Alignof(hb_font_t *));
    litryn_deallocate(a, entries, slots * sizeof(*entries), _Alignof(entry));
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&w.bytes);
        return s;
    }
    w.work.bytes = w.taken + w.bytes.length;
    w.work.provider_work = limits.provider_work - w.draw_budget;
    *work = w.work;
    *out = w.bytes;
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
                       NULL, NULL, NULL, NULL);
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
    size_t exact_pages;  /* The parts' fewest (litryn_text_display_view). */
    const bool *pending; /* The one part's pending pages before exact_pages, or NULL. */
    litryn_glyph_geometry_page *pages;
    litryn_page_box *boxes;
    litryn_text_display_cluster *clusters;
    litryn_text_draw *draws;
    litryn_text_draw_style *styles; /* Every part's, in part order. */
    /* Every part's gradients, in part order; a copied style's index moved past the earlier
     * parts'. Part 0's own when borrowed. */
    litryn_gradient *gradients;
    size_t gradient_count;
    litryn_stop_table stops; /* The gradients' stops, every part's held again; unused borrowed. */
    litryn_text_rule *rules;
    /* Global, in paint order; like the bytes, a PDF's only, and always the publication's own. Each
     * page's are held as one line chunk, its entry's bases zero (litryn_text_display_view). */
    litryn_glyph_geometry_line *lines;
    litryn_line_compose_view text_view; /* Its bytes, the view's text. */
    litryn_text_display_line_chunk *line_chunks;
    litryn_text_display_page_lines *page_lines;
    unsigned char *seen, *display;
    size_t display_length; /* Only a PDF, which offers text, keeps the parts' bytes. */
    size_t *bases;         /* Per part: its first line, display byte and draw style (three each). */
    size_t parts_count, page_count, cluster_count, draw_count, style_count, rule_count, line_count,
        kept_lines, storage;
    /* Per page: its clusters, draws and the styles, in the arrays above (global numbers, so every
     * base is zero), or part 0's own page records when borrowed. */
    litryn_text_display_page_records *records;
    /* Without the text (paged SVG): each page's records are pieces of the parts' own page records
     * instead of copies, their numbers moved to the publication's; clusters and draws are then
     * not allocated (cluster_room and draw_room zero). */
    litryn_text_display_piece *pieces;
    size_t piece_count, piece_room, cluster_room, draw_room;
    /* One part already in paint order: the view borrows its page records, rules, lines and bytes
     * instead of copying the whole publication into equal arrays. */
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
        litryn_deallocate(p->allocator, p->bases, 3 * p->parts_count * sizeof(size_t),
                          _Alignof(size_t));
    }
    FREE(parts, parts_count, litryn_text_display_view);
    FREE(pages, page_count, litryn_glyph_geometry_page);
    FREE(boxes, page_count, litryn_page_box);
    FREE(records, page_count, litryn_text_display_page_records);
    if (!p->borrowed)
    {
        FREE(clusters, cluster_room, litryn_text_display_cluster);
        FREE(draws, draw_room, litryn_text_draw);
        FREE(pieces, piece_room, litryn_text_display_piece);
        FREE(styles, style_count, litryn_text_draw_style);
        FREE(gradients, gradient_count, litryn_gradient);
        FREE(rules, rule_count, litryn_text_rule);
    }
    FREE(lines, kept_lines, litryn_glyph_geometry_line);
    FREE(line_chunks, page_count, litryn_text_display_line_chunk);
    FREE(page_lines, page_count, litryn_text_display_page_lines);
    FREE(display, display_length, unsigned char);
    FREE(seen, line_count, unsigned char);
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
        /* Its paragraphs' range about its first line's. */
        litryn_text_display_line_chunk *k = &p->line_chunks[i];
        for (size_t j = 0; j < g->line_count; ++j)
        {
            const size_t first = k->lines[0].paragraph;
            const size_t at = k->lines[j].paragraph;
            if (at >= first && at - first > k->paragraph_above)
            {
                k->paragraph_above = at - first;
            }
            if (at < first && first - at > k->paragraph_below)
            {
                k->paragraph_below = first - at;
            }
        }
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

/* Where line l of part v keeps its records: [*cluster, + its clusters) and [*draw, + its draws)
 * of its page's records, and the piece of them holding both (NULL: the page's own arrays). False
 * when they are not one range of one piece, or the line names its own number not throughout. */
static bool line_records(const litryn_text_display_view *v, size_t l, size_t *cluster, size_t *draw,
                         const litryn_text_display_piece **piece)
{
    const litryn_glyph_geometry_line line_value = litryn_text_display_line_at(v, l);
    const litryn_glyph_geometry_line *line = &line_value;
    if (line->page >= v->page_count)
    {
        return false;
    }
    const litryn_text_display_page_records *r = litryn_text_display_records_at(v, line->page);
    const size_t clusters = line->cluster_count;
    const size_t draws = line->glyph_count;
    if (line->first_cluster < r->first_cluster || line->first_glyph < r->first_draw ||
        clusters > r->cluster_count || draws > r->draw_count ||
        line->first_cluster - r->first_cluster > r->cluster_count - clusters ||
        line->first_glyph - r->first_draw > r->draw_count - draws)
    {
        return false;
    }
    *cluster = line->first_cluster - r->first_cluster;
    *draw = line->first_glyph - r->first_draw;
    *piece = NULL;
    if (r->piece_count)
    {
        const litryn_text_display_piece *a =
            clusters ? litryn_text_display_piece_of(r, *cluster, false) : NULL;
        const litryn_text_display_piece *b =
            draws ? litryn_text_display_piece_of(r, *draw, true) : NULL;
        *piece = a ? a : b;
        if ((a && b && a != b) ||
            (clusters &&
             (*cluster < a->first_cluster || *cluster - a->first_cluster > a->cluster_count ||
              a->cluster_count - (*cluster - a->first_cluster) < clusters)) ||
            (draws && (*draw < b->first_draw || *draw - b->first_draw > b->draw_count ||
                       b->draw_count - (*draw - b->first_draw) < draws)))
        {
            return false;
        }
    }
    else if (!r->chunk || (clusters && !r->clusters) || (draws && !r->draws))
    {
        return false;
    }
    /* Each record names the line, as the copy would make it: in a chunk whose lines ascend, its
     * first and last record of each kind decide it. A piece's records are read through it. */
    const bool ascending = litryn_text_display_lines_ascending(r);
    const litryn_text_display_piece *in = r->piece_count ? *piece : NULL;
    for (size_t k = 0; k < clusters; ++k)
    {
        if (ascending && k && k + 1 < clusters)
        {
            k = clusters - 2;
            continue;
        }
        const litryn_text_display_cluster c =
            in ? litryn_text_display_piece_cluster(r, in, *cluster + k)
               : litryn_text_display_raw_cluster(r, *cluster + k);
        if ((litryn_u32)(r->line + c.geometry.line) != l)
        {
            return false;
        }
    }
    for (size_t k = 0; k < draws; ++k)
    {
        if (ascending && k && k + 1 < draws)
        {
            k = draws - 2;
            continue;
        }
        const litryn_text_draw d = in ? litryn_text_display_piece_draw(r, in, *draw + k)
                                      : litryn_text_display_raw_draw(r, *draw + k);
        if ((litryn_u32)(r->line + d.geometry.line) != l)
        {
            return false;
        }
    }
    return true;
}

/* A piece of the publication's page standing for a line's records: the part's records where
 * they are, each number moved by what the copy would add (litryn_text_display_piece). Joined to
 * the page's last piece when it continues it. */
static void piece_add(publication_paint *p, litryn_text_display_page_records *page,
                      const litryn_text_display_view *v, size_t l, size_t line_at,
                      size_t cluster_at, size_t glyph_at, size_t style_base, size_t page_cluster,
                      size_t page_glyph, litryn_layout_unit dx, litryn_layout_unit dy)
{
    const litryn_glyph_geometry_line line_value = litryn_text_display_line_at(v, l);
    const litryn_glyph_geometry_line *line = &line_value;
    if (!line->cluster_count && !line->glyph_count)
    {
        return;
    }
    const litryn_text_display_page_records *r = litryn_text_display_records_at(v, line->page);
    size_t kc = 0;
    size_t kd = 0;
    const litryn_text_display_piece *sp = NULL;
    (void)line_records(v, l, &kc, &kd, &sp); /* Checked for every line before. */
    static const litryn_text_display_piece none;
    const litryn_text_display_piece *o = sp ? sp : &none;
    const litryn_text_display_piece q = {
        .source = sp ? litryn_text_display_piece_chunk(r, sp) : r->chunk,
        .clusters = !line->cluster_count ? NULL
                    : sp                 ? sp->clusters + (kc - sp->first_cluster)
                                         : r->clusters + kc,
        .draws = !line->glyph_count ? NULL
                 : sp               ? sp->draws + (kd - sp->first_draw)
                                    : r->draws + kd,
        .first_cluster = cluster_at - page_cluster,
        .cluster_count = line->cluster_count,
        .first_draw = glyph_at - page_glyph,
        .draw_count = line->glyph_count,
        .line = (litryn_u32)(o->line + r->line + line_at - l),
        .source_cluster = (litryn_u32)(o->source_cluster + r->source_cluster),
        .source_glyph = (litryn_u32)(o->source_glyph + r->source_glyph),
        .glyph = (litryn_u32)(o->glyph + r->draw_base + glyph_at - line->first_glyph),
        .mapping = (litryn_u32)(o->mapping + r->mapping),
        .cluster = (litryn_u32)(o->cluster + r->cluster_base + cluster_at - line->first_cluster),
        .style = (litryn_u32)(o->style + r->style_base + style_base),
        .text = o->text + r->text,
        .logical = o->logical + r->logical,
        .x = o->x + dx,
        .y = o->y + dy};
    litryn_text_display_piece *last = page->piece_count ? &p->pieces[p->piece_count - 1] : NULL;
    if (last && last->source == q.source && last->line == q.line &&
        last->source_cluster == q.source_cluster && last->source_glyph == q.source_glyph &&
        last->glyph == q.glyph && last->mapping == q.mapping && last->cluster == q.cluster &&
        last->style == q.style && last->text == q.text && last->logical == q.logical &&
        last->x == q.x && last->y == q.y &&
        (last->cluster_count && q.cluster_count &&
         last->clusters + last->cluster_count == q.clusters) &&
        (last->draw_count && q.draw_count && last->draws + last->draw_count == q.draws))
    {
        last->cluster_count += q.cluster_count;
        last->draw_count += q.draw_count;
        return;
    }
    if (!page->piece_count)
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

/* A publication page holding one page's lines whole and in order holds its draws in their order
 * (its records' lines ascending): its glyph uses are that page's, which a page made of pieces has
 * no chunk to give (litryn_text_display_page_glyphs). */
static void source_uses(publication_paint *p, const whole_source *source, size_t page)
{
    if (source->page == SIZE_MAX)
    {
        return;
    }
    const litryn_text_display_view *v = &p->parts[source->display];
    const litryn_text_display_page_records *r = litryn_text_display_records_at(v, source->page);
    const litryn_glyph_geometry_page held = litryn_text_display_page_at(v, source->page),
                                     *g = &held;
    const litryn_u64 *uses = NULL;
    size_t use_count = 0;
    if (source->next == g->first_line + g->line_count &&
        p->pages[page].glyph_count == r->draw_count && litryn_text_display_lines_ascending(r) &&
        litryn_text_display_page_glyphs(r, &uses, &use_count))
    {
        p->records[page].uses = uses;
        p->records[page].use_count = use_count;
    }
}

/* Blank pages, when given, stand in for displays: a publication with no story has
 * pages and no text. */
/* Whether display line i is where the copy below would put it (in_paint_order): its place in
 * `order`, its clusters and glyphs at *cluster and *glyph, which it advances, on a page not before
 * *page, and each of its records naming it. */
static bool line_in_paint_order(const litryn_text_display_view *v,
                                const litryn_text_svg_line *order, size_t i, size_t *cluster,
                                size_t *glyph, size_t *page)
{
    const litryn_glyph_geometry_line line = litryn_text_display_line_at(v, i);
    if (order[i].display != 0 || order[i].line != i || line.first_cluster != *cluster ||
        line.first_glyph != *glyph || line.page < *page ||
        line.cluster_count > v->cluster_count - *cluster ||
        line.glyph_count > v->draw_count - *glyph || line.page >= v->page_count)
    {
        return false;
    }
    *page = line.page;
    const litryn_text_display_page_records *r = litryn_text_display_records_at(v, line.page);
    const size_t at = *cluster;
    const size_t from = *glyph;
    if (at < r->first_cluster || from < r->first_draw || line.cluster_count > r->cluster_count ||
        at - r->first_cluster > r->cluster_count - line.cluster_count ||
        line.glyph_count > r->draw_count || from - r->first_draw > r->draw_count - line.glyph_count)
    {
        return false;
    }
    /* In a chunk whose lines ascend, the first and last record of each run decide it. */
    const bool ascending = litryn_text_display_lines_ascending(r);
    for (size_t k = 0; k < line.cluster_count; ++k)
    {
        if (ascending && k && k + 1 < line.cluster_count)
        {
            k = line.cluster_count - 2;
            continue;
        }
        if (litryn_text_display_page_cluster(r, at + k - r->first_cluster).geometry.line != i)
        {
            return false;
        }
    }
    for (size_t k = 0; k < line.glyph_count; ++k)
    {
        if (ascending && k && k + 1 < line.glyph_count)
        {
            k = line.glyph_count - 2;
            continue;
        }
        if (litryn_text_display_page_draw(r, from + k - r->first_draw).geometry.line != i)
        {
            return false;
        }
    }
    *cluster += line.cluster_count;
    *glyph += line.glyph_count;
    return true;
}

/* Whether one part's arrays are already exactly what the copy below would build (*out): lines in
 * their own order, each line's clusters and glyphs contiguous where the previous line's end, and
 * each record naming its own line, glyph and cluster. Reads only; any difference takes the copy.
 * A page whose records were proved against its lines (litryn_text_display_page_proved) is taken
 * whole, none of its records read; under verify its lines are walked all the same, and a proved
 * page they refute refuses. */
static litryn_result in_paint_order(const litryn_text_display_view *v,
                                    const litryn_text_svg_line *order, size_t line_count, bool omit,
                                    bool verify, bool *out)
{
    *out = false;
    if (line_count != v->line_count)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; omit && i < line_count; ++i)
    {
        if (order[i].omitted)
        {
            return LITRYN_OK; /* Its lines are copied, an omitted one empty. */
        }
    }
    size_t cluster = 0;
    size_t glyph = 0;
    size_t rule = 0;
    size_t previous_page = 0;
    for (size_t i = 0; i < line_count;)
    {
        const size_t page = litryn_text_display_line_page(v, i);
        const litryn_text_display_page_lines *e =
            page < v->page_count && v->page_lines ? &v->page_lines[page] : NULL;
        const litryn_text_display_page_records *r =
            e && v->record_store ? litryn_text_display_records_at(v, page) : NULL;
        const size_t n = e && e->chunk ? e->chunk->count : 0;
        if (r && n && e->first_line == i && n <= line_count - i && page >= previous_page &&
            e->cluster == cluster && e->glyph == glyph &&
            r->cluster_count <= v->cluster_count - cluster &&
            r->draw_count <= v->draw_count - glyph && litryn_text_display_page_proved(v, page))
        {
            for (size_t j = i; j < i + n; ++j)
            {
                if (order[j].display != 0 || order[j].line != j)
                {
                    return LITRYN_OK;
                }
                for (; rule < v->rule_count && litryn_text_display_rule_at(v, rule).line == j;
                     ++rule)
                {
                }
            }
            size_t walked_cluster = cluster;
            size_t walked_glyph = glyph;
            size_t walked_page = previous_page;
            for (size_t j = i; verify && j < i + n; ++j)
            {
                if (!line_in_paint_order(v, order, j, &walked_cluster, &walked_glyph, &walked_page))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            if (verify && (walked_cluster != cluster + r->cluster_count ||
                           walked_glyph != glyph + r->draw_count || walked_page != page))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            cluster += r->cluster_count;
            glyph += r->draw_count;
            previous_page = page;
            i += n;
            continue;
        }
        if (!line_in_paint_order(v, order, i, &cluster, &glyph, &previous_page))
        {
            return LITRYN_OK;
        }
        for (; rule < v->rule_count && litryn_text_display_rule_at(v, rule).line == i; ++rule)
        {
        }
        ++i;
    }
    *out = cluster == v->cluster_count && glyph == v->draw_count && rule == v->rule_count;
    return LITRYN_OK;
}

static litryn_result text_copy(const litryn_text_display_view *v, unsigned char *out)
{
    for (size_t at = 0; at < v->display_length;)
    {
        size_t n = 0;
        const unsigned char *text = litryn_text_display_text(v, at, &n);
        if (!n || n > v->display_length - at)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        memcpy(out + at, text, n);
        at += n;
    }
    return LITRYN_OK;
}

/* The borrowed view: only pages and boxes are built; everything else is part 0's. */
static litryn_result publication_borrow(publication_paint *p, litryn_text_svg_limits limits,
                                        bool keep_text, litryn_text_display_view *out)
{
    const litryn_text_display_view *v = &p->parts[0];
    TRY(reserve_paint(p, p->page_count, sizeof(*p->pages), _Alignof(litryn_glyph_geometry_page),
                      limits.storage_bytes, (void **)&p->pages));
    TRY(reserve_paint(p, p->page_count, sizeof(*p->boxes), _Alignof(litryn_page_box),
                      limits.storage_bytes, (void **)&p->boxes));
    p->borrowed = true;
    p->rules = (litryn_text_rule *)v->rule_store;
    /* Like the copy, only a PDF keeps the lines and the bytes, read into arrays of its own. */
    p->kept_lines = keep_text ? v->line_count : 0;
    p->display_length = keep_text ? v->display_length : 0;
    TRY(reserve_paint(p, p->kept_lines, sizeof(*p->lines), _Alignof(litryn_glyph_geometry_line),
                      limits.storage_bytes, (void **)&p->lines));
    TRY(reserve_paint(p, p->display_length, 1, 1, limits.storage_bytes, (void **)&p->display));
    for (size_t i = 0; i < p->kept_lines; ++i)
    {
        p->lines[i] = litryn_text_display_line_at(v, i);
    }
    if (keep_text)
    {
        TRY(text_copy(v, p->display));
    }
    p->cluster_count = v->cluster_count;
    p->draw_count = v->draw_count;
    p->style_count = v->draw_style_count;
    p->rule_count = v->rule_count;
    for (size_t page = 0; page < p->page_count; ++page)
    {
        p->boxes[page] = v->page_boxes[page];
        p->pages[page] =
            (litryn_glyph_geometry_page){.input_page = page,
                                         .block_extent = p->boxes[page].consumed_flow_extent,
                                         .blank = p->boxes[page].blank,
                                         .overfull = p->boxes[page].overfull};
    }
    for (size_t i = 0; i < v->line_count;)
    {
        const size_t at = litryn_text_display_line_page(v, i);
        if (at >= p->page_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_glyph_geometry_page *page = &p->pages[at];
        /* A proved page's counts are its chunks' (in_paint_order took it whole). */
        const litryn_text_display_page_lines *e = v->page_lines ? &v->page_lines[at] : NULL;
        const size_t n = e && e->chunk ? e->chunk->count : 0;
        if (n && e->first_line == i && n <= v->line_count - i &&
            litryn_text_display_page_proved(v, at))
        {
            page->line_count += n;
            page->cluster_count += litryn_text_display_records_at(v, at)->cluster_count;
            page->glyph_count += litryn_text_display_records_at(v, at)->draw_count;
            i += n;
            continue;
        }
        ++page->line_count;
        const litryn_glyph_geometry_line line = litryn_text_display_page_line(v, at, i);
        page->cluster_count += line.cluster_count;
        page->glyph_count += line.glyph_count;
        ++i;
    }
    size_t lines = 0;
    size_t cluster = 0;
    size_t glyph = 0;
    for (size_t i = 0; i < p->page_count; ++i)
    {
        p->pages[i].first_line = lines;
        p->pages[i].first_cluster = cluster;
        p->pages[i].first_glyph = glyph;
        lines += p->pages[i].line_count;
        cluster += p->pages[i].cluster_count;
        glyph += p->pages[i].glyph_count;
        /* The part's own pages are these: its records are borrowed as they are. */
        if (p->page_count != v->page_count ||
            litryn_text_display_records_at(v, i)->first_cluster != p->pages[i].first_cluster ||
            litryn_text_display_records_at(v, i)->cluster_count != p->pages[i].cluster_count ||
            litryn_text_display_records_at(v, i)->first_draw != p->pages[i].first_glyph ||
            litryn_text_display_records_at(v, i)->draw_count != p->pages[i].glyph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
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
                                      .rule_store = p->rules,
                                      .rule_count = p->rule_count,
                                      .cluster_count = p->cluster_count,
                                      .composition = &p->text_view,
                                      .display_length = p->display_length,
                                      .page_lines = p->page_lines,
                                      .line_count = v->line_count,
                                      .exact_pages = v->exact_pages,
                                      .exact_lines = v->exact_lines,
                                      .exact_clusters = v->exact_clusters,
                                      .exact_draws = v->exact_draws,
                                      .pending = v->pending,
                                      .framed = true};
    return LITRYN_OK;
}

/* A 32-bit record index of the merged view (litryn_glyph_geometry_cluster), refused rather
 * than truncated when several stories together pass it. */
static litryn_result fit(size_t value, litryn_u32 *out)
{
    if (value >= UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (litryn_u32)value;
    return LITRYN_OK;
}

/* How many lines from order[i] on are lines of one pending page of their part, its next ones in
 * order and none repeated: they hold no records or rules and are painted by none, so they are
 * counted together, unread. 0 when order[i] is no such line. */
static size_t pending_run(const publication_paint *p, const litryn_text_svg_line *order, size_t i,
                          size_t line_count, size_t count)
{
    const litryn_text_svg_line ref = order[i];
    if (ref.repeated || ref.display >= count)
    {
        return 0;
    }
    const litryn_text_display_view *v = &p->parts[ref.display];
    if (ref.line >= v->exact_lines)
    {
        return 0;
    }
    const size_t page = litryn_text_display_line_page(v, ref.line);
    if (litryn_text_display_page_exact(v, page))
    {
        return 0;
    }
    const size_t end = litryn_text_display_page_at(v, page).first_line +
                       litryn_text_display_page_at(v, page).line_count;
    size_t n = 1;
    while (i + n < line_count && ref.line + n < end && order[i + n].display == ref.display &&
           order[i + n].line == ref.line + n && !order[i + n].repeated)
    {
        ++n;
    }
    return n;
}

static litryn_result publication_collect(publication_paint *p,
                                         const litryn_text_display *const *parts, size_t count,
                                         const litryn_page_box *blank, size_t blank_count,
                                         const litryn_text_svg_line *order, size_t line_count,
                                         size_t records, litryn_text_svg_limits limits,
                                         bool keep_text, bool verify, litryn_text_display_view *out)
{
    if ((blank ? count || line_count : !parts || !count) || (line_count && !order) || !records ||
        !limits.storage_bytes || !litryn_allocator_is_valid(p->allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(paint_count(count, &records, &p->parts_count));
    TRY(reserve_paint(p, count, sizeof(*p->parts), _Alignof(litryn_text_display_view),
                      limits.storage_bytes, (void **)&p->parts));
    /* Sized to the parts (DEVELOPMENT "No artificial limits"): no part table. */
    if (count > SIZE_MAX / (3 * sizeof(size_t)))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(reserve_paint(p, 3 * count, sizeof(size_t), _Alignof(size_t), limits.storage_bytes,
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
    for (size_t i = 0; i < count; ++i)
    {
        for (size_t k = 0; k < i; ++k)
        {
            if (parts[i] == parts[k])
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        litryn_text_display_view *v = &p->parts[i];
        TRY(litryn_text_display_get(parts[i], v));
        if (!v->framed || (i && (v->resources != p->parts[0].resources ||
                                 v->resource_namespace != p->parts[0].resource_namespace ||

                                 v->page_count != p->parts[0].page_count)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        line_base[i] = p->line_count;
        /* A pending page's lines hold no records and are not painted. */
        TRY(paint_count(v->exact_lines, &records, &p->line_count));
        TRY(paint_count(v->exact_clusters, &records, &p->cluster_count));
        TRY(paint_count(v->exact_draws, &records, &p->draw_count));
        p->exact_pages = i && p->exact_pages < v->exact_pages ? p->exact_pages : v->exact_pages;
        /* Pending pages between exact ones are one story's alone (a publication of one). */
        if (v->pending && count != 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        p->pending = v->pending;
        style_base[i] = p->style_count;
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
        TRY(paint_count(v->rule_count, &records, &p->rule_count));
        if (keep_text)
        {
            if (v->display_length > SIZE_MAX - p->display_length)
            {
                return LITRYN_ERROR_LIMIT;
            }
            display_base[i] = p->display_length;
            p->display_length += v->display_length;
        }
    }
    /* A repeated line's records count again (litryn_text_svg_line.repeated). */
    size_t repeated = 0;
    for (size_t i = 0; i < line_count; ++i)
    {
        if (!order[i].repeated)
        {
            continue;
        }
        if (order[i].display >= count || repeated == limits.repeat_count ||
            order[i].line >= p->parts[order[i].display].exact_lines ||
            limits.repeats[repeated].page >= p->parts[order[i].display].page_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_text_display_view *v = &p->parts[order[i].display];
        const litryn_glyph_geometry_line line = litryn_text_display_line_at(v, order[i].line);
        size_t lo = 0, hi = v->rule_count, rules = 0;
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (litryn_text_display_rule_at(v, mid).line < order[i].line)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        for (; lo < v->rule_count && litryn_text_display_rule_at(v, lo).line == order[i].line; ++lo)
        {
            ++rules;
        }
        ++repeated;
        TRY(paint_count(1, &records, &p->line_count));
        TRY(paint_count(line.cluster_count, &records, &p->cluster_count));
        TRY(paint_count(line.glyph_count, &records, &p->draw_count));
        TRY(paint_count(rules, &records, &p->rule_count));
    }
    if (p->line_count != line_count || repeated != limits.repeat_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(paint_count(blank ? blank_count : p->parts[0].page_count, &records, &p->page_count));
    bool ordered = false;
    if (!blank && count == 1)
    {
        TRY(in_paint_order(&p->parts[0], order, line_count, keep_text, verify, &ordered));
    }
    if (ordered)
    {
        return publication_borrow(p, limits, keep_text, out);
    }
    /* Without the text, each line's records stay where they are, a piece of its page standing
     * for them, when every line's are one range of one piece and name their line throughout;
     * otherwise, and when a number could pass 32 bits, they are copied. */
    bool by_pieces = !keep_text && !limits.copy_records && line_count < UINT32_MAX - 1 &&
                     p->cluster_count < UINT32_MAX - 1 && p->draw_count < UINT32_MAX - 1 &&
                     p->page_count < UINT32_MAX - 1;
    size_t with_records = 0;
    for (size_t i = 0; by_pieces && i < line_count; ++i)
    {
        const size_t run = pending_run(p, order, i, line_count, count);
        if (run)
        {
            i += run - 1;
            continue;
        }
        size_t kc = 0;
        size_t kd = 0;
        const litryn_text_display_piece *sp = NULL;
        const bool hole =
            order[i].display < count && order[i].line < p->parts[order[i].display].exact_lines &&
            !litryn_text_display_line_exact(&p->parts[order[i].display], order[i].line);
        by_pieces =
            order[i].display < count && order[i].line < p->parts[order[i].display].exact_lines &&
            (hole || line_records(&p->parts[order[i].display], order[i].line, &kc, &kd, &sp));
        if (by_pieces && !hole)
        {
            const litryn_glyph_geometry_line line =
                litryn_text_display_line_at(&p->parts[order[i].display], order[i].line);
            with_records += line.cluster_count || line.glyph_count;
        }
    }
    p->cluster_room = by_pieces ? 0 : p->cluster_count;
    p->draw_room = by_pieces ? 0 : p->draw_count;
    p->piece_room = by_pieces ? with_records : 0;
#define ALLOC(field, n, T) \
    TRY(reserve_paint(p, p->n, sizeof(T), _Alignof(T), limits.storage_bytes, (void **)&p->field))
#define WRITTEN(field, n, T) \
    TRY(reserve_written(p, p->n, sizeof(T), _Alignof(T), limits.storage_bytes, (void **)&p->field))
    ALLOC(pages, page_count, litryn_glyph_geometry_page);
    ALLOC(boxes, page_count, litryn_page_box);
    WRITTEN(clusters, cluster_room, litryn_text_display_cluster);
    WRITTEN(draws, draw_room, litryn_text_draw);
    WRITTEN(pieces, piece_room, litryn_text_display_piece);
    WRITTEN(styles, style_count, litryn_text_draw_style);
    WRITTEN(gradients, gradient_count, litryn_gradient);
    WRITTEN(rules, rule_count, litryn_text_rule);
    p->kept_lines = keep_text ? line_count : 0;
    ALLOC(lines, kept_lines, litryn_glyph_geometry_line);
    ALLOC(seen, line_count, unsigned char);
    ALLOC(display, display_length, unsigned char);
    if (by_pieces)
    {
        ALLOC(records, page_count, litryn_text_display_page_records);
    }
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
    for (size_t i = 0; keep_text && i < count; ++i)
    {
        TRY(text_copy(&p->parts[i], p->display + display_base[i]));
    }
    for (size_t page = 0; page < p->page_count; ++page)
    {
        p->boxes[page] = blank ? blank[page] : p->parts[0].page_boxes[page];
        for (size_t i = 1; i < count; ++i)
        {
            const litryn_page_box box = p->parts[i].page_boxes[page];
            if (!litryn_page_box_same_layout(p->boxes[page], box))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            p->boxes[page].blank &= box.blank;
            p->boxes[page].overfull |= box.overfull;
            if (box.consumed_flow_extent > p->boxes[page].consumed_flow_extent)
            {
                p->boxes[page].consumed_flow_extent = box.consumed_flow_extent;
            }
        }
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
    size_t page_cluster = 0; /* Where the line's page's records begin. */
    size_t page_glyph = 0;
    size_t records_page = SIZE_MAX;
    /* The one source page whose lines, all in order, a page holds so far (its glyph uses). */
    whole_source source = {.page = SIZE_MAX};
    repeated = 0;
    for (size_t i = 0; i < line_count; ++i)
    {
        /* A pending page's lines, together: each counted on its page, its clusters left out. */
        const size_t run = keep_text ? 0 : pending_run(p, order, i, line_count, count);
        if (run)
        {
            const litryn_text_svg_line ref = order[i];
            const litryn_text_display_view *v = &p->parts[ref.display];
            const size_t at = litryn_text_display_line_page(v, ref.line);
            unsigned char *seen = &p->seen[line_base[ref.display] + ref.line];
            if (at < previous_page || memchr(seen, 1, run))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            memset(seen, 1, run);
            previous_page = at;
            p->pages[at].line_count += run;
            for (size_t k = 0; k < run; ++k)
            {
                const litryn_glyph_geometry_line line =
                    litryn_text_display_page_line(v, at, ref.line + k);
                omitted[0] += line.cluster_count;
                omitted[1] += line.glyph_count;
            }
            if (at != records_page)
            {
                if (by_pieces && records_page != SIZE_MAX)
                {
                    source_uses(p, &source, records_page);
                }
                records_page = at;
                page_cluster = cluster;
                page_glyph = glyph;
                source = (whole_source){.display = ref.display,
                                        .page = at,
                                        .next = litryn_text_display_page_at(v, at).first_line};
            }
            if (source.page != SIZE_MAX &&
                (ref.display != source.display || at != source.page || ref.line != source.next))
            {
                source.page = SIZE_MAX;
            }
            source.next += run;
            /* A pending page holds no rules; any its lines named are left out as theirs. */
            size_t lo = 0;
            size_t hi = v->rule_count;
            while (lo < hi)
            {
                const size_t mid = lo + (hi - lo) / 2;
                if (litryn_text_display_rule_at(v, mid).line < ref.line)
                {
                    lo = mid + 1;
                }
                else
                {
                    hi = mid;
                }
            }
            for (; lo < v->rule_count && litryn_text_display_rule_at(v, lo).line < ref.line + run;
                 ++lo)
            {
                if (rule + omitted[2] == p->rule_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                ++omitted[2];
            }
            i += run - 1;
            continue;
        }
        const litryn_text_svg_line ref = order[i];
        if (ref.display >= count || ref.line >= p->parts[ref.display].exact_lines ||
            (!ref.repeated && p->seen[line_base[ref.display] + ref.line]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* A repeated line takes its own page, and its records move there by its offsets. */
        const litryn_text_svg_repeat *moved = ref.repeated ? &limits.repeats[repeated++] : NULL;
        p->seen[line_base[ref.display] + ref.line] |= !ref.repeated;
        const litryn_text_display_view *v = &p->parts[ref.display];
        const litryn_glyph_geometry_line line_value = litryn_text_display_line_at(v, ref.line);
        const litryn_glyph_geometry_line *line = &line_value;
        const size_t at = moved ? moved->page : line->page;
        const litryn_layout_unit dx = moved ? moved->inline_offset : 0;
        const litryn_layout_unit dy = moved ? moved->block_offset : 0;
        if (at < previous_page)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        previous_page = at;
        if (keep_text)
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
        /* A line of a pending page between exact ones holds no records, as an omitted one. */
        const bool hole = !litryn_text_display_line_exact(v, ref.line);
        const bool omit = (keep_text && ref.omitted) || hole;
        const size_t clusters = omit ? 0 : line->cluster_count;
        const size_t glyphs = omit ? 0 : line->glyph_count;
        if (omit)
        {
            if (keep_text)
            {
                p->lines[i].cluster_count = p->lines[i].glyph_count = 0;
            }
            omitted[0] += line->cluster_count;
            omitted[1] += line->glyph_count;
        }
        page->cluster_count += clusters;
        page->glyph_count += glyphs;
        if (at != records_page)
        {
            if (by_pieces && records_page != SIZE_MAX)
            {
                source_uses(p, &source, records_page);
            }
            records_page = at;
            page_cluster = cluster;
            page_glyph = glyph;
            source = (whole_source){.display = ref.display,
                                    .page = moved ? SIZE_MAX : line->page,
                                    .next = litryn_text_display_page_at(v, line->page).first_line};
        }
        if (source.page != SIZE_MAX && (moved || ref.display != source.display ||
                                        line->page != source.page || ref.line != source.next))
        {
            source.page = SIZE_MAX;
        }
        ++source.next;
        const litryn_text_display_page_records *from =
            litryn_text_display_records_at(v, line->page);
        if (by_pieces && !hole)
        {
            piece_add(p, &p->records[at], v, ref.line, i, cluster, glyph, style_base[ref.display],
                      page_cluster, page_glyph, dx, dy);
        }
        for (size_t k = 0; !by_pieces && k < clusters; ++k)
        {
            litryn_text_display_cluster c = litryn_text_display_page_cluster(
                from, line->first_cluster + k - from->first_cluster);
            TRY(fit(i, &c.geometry.line));
            TRY(fit(glyph + c.geometry.first_glyph - line->first_glyph, &c.geometry.first_glyph));
            c.text_start += display_base[ref.display];
            if (moved)
            {
                TRY(fit(at, &c.geometry.page));
                c.geometry.inline_start += dx;
                c.geometry.inline_end += dx;
            }
            p->clusters[cluster + k] = c;
        }
        for (size_t k = 0; !by_pieces && k < glyphs; ++k)
        {
            litryn_text_draw draw =
                litryn_text_display_page_draw(from, line->first_glyph + k - from->first_draw);
            TRY(fit(i, &draw.geometry.line));
            TRY(fit(cluster + draw.geometry.cluster - line->first_cluster, &draw.geometry.cluster));
            draw.style += (litryn_u32)style_base[ref.display];
            if (moved)
            {
                TRY(fit(at, &draw.geometry.page));
                draw.geometry.inline_origin += dx;
                draw.geometry.block_origin += dy;
            }
            p->draws[glyph + k] = draw;
        }
        size_t lo = 0;
        size_t hi = v->rule_count;
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (litryn_text_display_rule_at(v, mid).line < ref.line)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        for (; lo < v->rule_count && litryn_text_display_rule_at(v, lo).line == ref.line; ++lo)
        {
            if (rule + omitted[2] == p->rule_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (omit)
            {
                ++omitted[2];
                continue;
            }
            p->rules[rule] = litryn_text_display_rule_at(v, lo);
            if (p->rules[rule].gradient)
            {
                /* Its gradient's index moved past the earlier parts', as a style's is. */
                if (p->rules[rule].gradient > v->gradient_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                for (size_t k = 0; k < ref.display; ++k)
                {
                    p->rules[rule].gradient += (litryn_u32)p->parts[k].gradient_count;
                }
            }
            if (moved)
            {
                p->rules[rule].page = at;
                p->rules[rule].inline_start += dx;
                p->rules[rule].inline_end += dx;
                p->rules[rule].baseline += dy;
                if (p->rules[rule].axes[0] || p->rules[rule].axes[1])
                {
                    /* A turned rule's turn moves with its line, as its glyphs' origins do. */
                    p->rules[rule].place[0] += dx;
                    p->rules[rule].place[1] += dy;
                    p->rules[rule].anchor[0] += dx;
                    p->rules[rule].anchor[1] += dy;
                }
            }
            p->rules[rule++].line = i;
        }
        cluster += clusters;
        glyph += glyphs;
    }
    if (by_pieces && records_page != SIZE_MAX)
    {
        source_uses(p, &source, records_page);
    }
    if (cluster + omitted[0] != p->cluster_count || glyph + omitted[1] != p->draw_count ||
        rule + omitted[2] != p->rule_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t lines = 0;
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
    if (!by_pieces)
    {
        TRY(reserve_written(p, p->page_count, sizeof(*p->records),
                            _Alignof(litryn_text_display_page_records), limits.storage_bytes,
                            (void **)&p->records));
    }
    for (size_t i = 0; i < p->page_count; ++i)
    {
        const litryn_glyph_geometry_page *g = &p->pages[i];
        p->records[i] = (litryn_text_display_page_records){
            .wide_clusters = !by_pieces && g->cluster_count ? p->clusters + g->first_cluster : NULL,
            .wide_draws = !by_pieces && g->glyph_count ? p->draws + g->first_glyph : NULL,
            .pieces = by_pieces ? p->records[i].pieces : NULL,
            .piece_count = by_pieces ? p->records[i].piece_count : 0,
            .uses = by_pieces ? p->records[i].uses : NULL,
            .use_count = by_pieces ? p->records[i].use_count : 0,
            .styles = p->styles,
            .cluster_count = g->cluster_count,
            .draw_count = g->glyph_count,
            .style_count = p->style_count,
            .page = i,
            .first_cluster = g->first_cluster,
            .first_draw = g->first_glyph};
    }
    /* No story holds no face: the publication names its pages' resources
     * (litryn_text_svg_publication_blank). */
    const litryn_u64 publication =
        blank || limits.publication ? limits.publication : p->parts[0].publication;
    const litryn_u64 resources = blank ? publication : p->parts[0].resource_namespace;
    /* Only fields used by the paint backend are projected. This view never
     * escapes as a text display, and has no semantic or editable-source owner. */
    TRY(page_lines(p, limits));
    p->text_view =
        (litryn_line_compose_view){.display_utf8 = p->display, .display_length = p->display_length};
    *out = (litryn_text_display_view){.publication = publication,
                                      .resource_namespace = resources,
                                      .resources = blank ? NULL : p->parts[0].resources,
                                      .page_store = p->pages,
                                      .page_boxes = p->boxes,
                                      .page_count = p->page_count,
                                      .record_store = p->records,
                                      .draw_count = glyph,
                                      .draw_style_count = p->style_count,
                                      .gradients = p->gradients,
                                      .gradient_count = p->gradient_count,
                                      .stops = &p->stops,
                                      .rule_store = p->rules,
                                      .rule_count = rule,
                                      .cluster_count = cluster,
                                      .composition = &p->text_view,
                                      .display_length = p->display_length,
                                      .page_lines = p->page_lines,
                                      .line_count = line_count,
                                      .exact_pages = blank ? p->page_count : p->exact_pages,
                                      .exact_lines = line_count,
                                      .exact_clusters = cluster,
                                      .exact_draws = glyph,
                                      .pending = blank ? NULL : p->pending,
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
    size_t seen = 0, written = 0;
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
            r = written < (unsigned)-1 ? LITRYN_OK : LITRYN_ERROR_LIMIT;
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

static litryn_result publication_output(
    litryn_allocator a, const litryn_text_display *const *parts, size_t count,
    const litryn_page_box *blank, size_t blank_count, const litryn_text_svg_line *order,
    size_t line_count, const litryn_text_svg_graphic *graphics, size_t graphic_count,
    size_t records, litryn_text_svg_limits limits, litryn_vector *out, litryn_text_svg_work *work,
    const litryn_text_svg_page_extent *bleed, size_t proof_page, litryn_text_svg_paging *paging,
    const litryn_text_svg_structure *structure, const litryn_text_svg_inks *inks)
{
    if (!out || !work || graphic_count > records)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    records -= graphic_count;
    publication_paint p = {.allocator = a};
    litryn_text_display_view v;
    litryn_result status =
        publication_collect(&p, parts, count, blank, blank_count, order, line_count, records,
                            limits, bleed != NULL, paging && paging->verify_copies, &v);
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
                             p.storage, graphics, graphic_count, bleed, proof_page, paging, order,
                             structure, inks);
    }
    publication_destroy(&p);
    return status;
}

litryn_result litryn_text_svg_publication_fragment(
    litryn_allocator a, const litryn_text_display *const *parts, size_t count,
    const litryn_text_svg_line *order, size_t line_count, const litryn_text_svg_graphic *graphics,
    size_t graphic_count, const litryn_text_svg_inks *inks, size_t records,
    litryn_text_svg_limits limits, litryn_vector *out, litryn_text_svg_work *work)
{
    return publication_output(a, parts, count, NULL, 0, order, line_count, graphics, graphic_count,
                              records, limits, out, work, NULL, SIZE_MAX, NULL, NULL, inks);
}

litryn_result
litryn_text_svg_publication_blank(litryn_allocator a, const litryn_page_box *pages,
                                  size_t page_count, const litryn_text_svg_graphic *graphics,
                                  size_t graphic_count, const litryn_text_svg_page_extent *bleed,
                                  size_t proof_page, const litryn_text_svg_structure *structure,
                                  const litryn_text_svg_inks *inks, size_t records,
                                  litryn_text_svg_limits limits, litryn_vector *out,
                                  litryn_text_svg_work *work, litryn_text_svg_paging *paging)
{
    static const litryn_page_box none;
    return publication_output(a, NULL, 0, pages ? pages : &none, page_count, NULL, 0, graphics,
                              graphic_count, records, limits, out, work, bleed, proof_page, paging,
                              structure, inks);
}

litryn_result
litryn_text_svg_publication_pages(litryn_allocator a, const litryn_text_display *const *parts,
                                  size_t count, const litryn_text_svg_line *order,
                                  size_t line_count, const litryn_text_svg_graphic *graphics,
                                  size_t graphic_count, const litryn_text_svg_inks *inks,
                                  size_t records, litryn_text_svg_limits limits, litryn_vector *out,
                                  litryn_text_svg_work *work, litryn_text_svg_paging *paging)
{
    if (!paging || !paging->spans || !paging->keys || !paging->key_ends)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return publication_output(a, parts, count, NULL, 0, order, line_count, graphics, graphic_count,
                              records, limits, out, work, NULL, SIZE_MAX, paging, NULL, inks);
}

litryn_result litryn_text_svg_publication_pdf(
    litryn_allocator a, const litryn_text_display *const *parts, size_t count,
    const litryn_text_svg_line *order, size_t line_count, const litryn_text_svg_graphic *graphics,
    size_t graphic_count, const litryn_text_svg_page_extent *bleed,
    const litryn_text_svg_structure *structure, const litryn_text_svg_inks *inks, size_t records,
    litryn_text_svg_limits limits, litryn_vector *out, litryn_text_svg_work *work)
{
    if (!bleed)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return publication_output(a, parts, count, NULL, 0, order, line_count, graphics, graphic_count,
                              records, limits, out, work, bleed, SIZE_MAX, NULL, structure, inks);
}

litryn_result litryn_text_svg_publication_page(
    litryn_allocator a, const litryn_text_display *const *parts, size_t count,
    const litryn_text_svg_line *order, size_t line_count, const litryn_text_svg_graphic *graphics,
    size_t graphic_count, const litryn_text_svg_page_extent *bleed, size_t page,
    const litryn_text_svg_inks *inks, size_t records, litryn_text_svg_limits limits,
    litryn_vector *out, litryn_text_svg_work *work)
{
    if (!bleed || page == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return publication_output(a, parts, count, NULL, 0, order, line_count, graphics, graphic_count,
                              records, limits, out, work, bleed, page, NULL, NULL, inks);
}
