#include "editor_response.h"
#include "editor_protocol.h"

#include <string.h>

static void encode(unsigned char *p, size_t n, litryn_u64 value)
{
    for (size_t i = n; i > 0; --i)
    {
        p[i - 1] = (unsigned char)(value & 255);
        value >>= 8;
    }
}

/* A wrap's gap for the shape inspector (protocol 92): one length on every side, in hundredths of
 * a point, rounded to the nearest (zero: none), or bit 31 for a gap written otherwise (by edge,
 * inside or outside, in em, or past 2^31 - 1). */
static litryn_u64 wrap_gap_word(const litryn_publishing_edges *gap)
{
    if (!gap->set)
    {
        return 0;
    }
    const litryn_quantity_rational *first = &gap->v[0].absolute;
    for (size_t e = 0; e < 4; ++e)
    {
        const litryn_quantity_rational *q = &gap->v[e].absolute;
        if ((gap->set & 0x3fu) != 0xfu || q->negative || gap->v[e].em.numerator ||
            !q->denominator || q->numerator != first->numerator ||
            q->denominator != first->denominator)
        {
            return UINT64_C(1) << 31;
        }
    }
    if (first->numerator > (UINT64_MAX - first->denominator) / 7200)
    {
        return UINT64_C(1) << 31;
    }
    const litryn_u64 hundredths =
        (first->numerator * 7200 + first->denominator / 2) / first->denominator;
    return hundredths < (UINT64_C(1) << 31) ? hundredths : UINT64_C(1) << 31;
}

/* Fixed-size records carry exact native rationals and graph indices. No source
 * handles, allocation addresses, editing capabilities or C padding cross the wire. */
static void identifier(unsigned char *out, const char *id)
{
    memset(out, 0, LITRYN_PUBLISHING_ID_BYTES);
    memcpy(out, id, strlen(id));
}

static void quantity(unsigned char *out, litryn_quantity_length length)
{
    encode(out, 8, length.absolute.numerator);
    encode(out + 8, 8, length.absolute.denominator);
    encode(out + 16, 8, length.absolute.negative);
}

/* Generated flow body frames follow the source frames in graph order. */
static size_t generated_frames(const litryn_publishing_view *view)
{
    size_t generated = 0;
    while (view->source_frame_count + generated < view->frame_count &&
           view->frames[view->source_frame_count + generated].generated)
    {
        ++generated;
    }
    return generated;
}

/* Graphic or image rows on the wire: every paged one. */
static size_t placed_rows(const litryn_publishing_view *view, bool graphics)
{
    size_t rows = 0;
    const size_t count = graphics ? view->graphic_count : view->image_count;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t page = graphics ? view->graphics[i].page : view->images[i].page;
        /* An artwork's rows paint only through its uses. */
        rows += page != SIZE_MAX;
    }
    return rows;
}

/* Declared outlines, the ones a clip can name. A geometry call written in place has no id. */
static size_t named_shapes(const litryn_publishing_view *view)
{
    size_t count = 0;
    for (size_t i = 0; i < view->shape_count; ++i)
    {
        count += view->shapes[i].id[0] != 0;
    }
    return count;
}

/* A graphic's or image's row on the wire: its place among the paged objects of its kind,
 * counted, so no table bounds how many a publication has. */
static size_t object_row(const litryn_publishing_view *view, bool graphic, size_t object)
{
    size_t row = 0;
    const size_t count = graphic ? view->graphic_count : view->image_count;
    /* An object without a row of its own: an artwork's. */
    if (object >= count ||
        (graphic ? view->graphics[object].page == SIZE_MAX : view->images[object].page == SIZE_MAX))
    {
        return 0;
    }
    for (size_t i = 0; i < object && i < count; ++i)
    {
        const size_t page = graphic ? view->graphics[i].page : view->images[i].page;
        row += page != SIZE_MAX;
    }
    return row;
}

/* The identity section's fields: title, author, description, keywords, then the CMYK profile. */
static void identity_fields(const litryn_publishing_view *view, const char *fields[5],
                            size_t length[5])
{
    for (size_t i = 0; i < 4; ++i)
    {
        fields[i] = view->identity[i];
        length[i] = view->identity_length[i];
    }
    fields[4] = view->cmyk_profile;
    length[4] = strlen(view->cmyk_profile);
}

/* A graph origin as this source's bytes: one in a file the document includes (LANGUAGE_12 §7)
 * has no range here, so it goes out empty; the problem list locates it at its \\include. */
static litryn_u64 own_start(litryn_authored_origin o)
{
    return o.source_entry ? 0 : o.start;
}

static litryn_u64 own_length(litryn_authored_origin o)
{
    return o.source_entry ? 0 : o.length;
}

static bool write_publishing(const litryn_publishing_report *graph,
                             const litryn_publishing_view *view, litryn_editor_write_fn write,
                             void *user)
{
    unsigned char record[LITRYN_APP_RECORD_PUBLISHING_NODE] = {0};
    const size_t generated = generated_frames(view);
    const litryn_u64 header[] = {LITRYN_PUBLISHING_VERSION, graph->outcome,
                                 own_start(graph->origin),  own_length(graph->origin),
                                 view->page_count,          view->source_story_count,
                                 view->source_frame_count,  view->style_count,
                                 view->furniture_count,     view->instance_count,
                                 placed_rows(view, true),   placed_rows(view, false),
                                 view->sequence_count,      generated,
                                 view->owner_count,         view->node_count,
                                 view->layer_count,         named_shapes(view),
                                 view->value_count,         view->value_binding_count,
                                 view->font_count};
    for (size_t i = 0; i < sizeof(header) / sizeof(header[0]); ++i)
    {
        encode(record + i * 8, 8, header[i]);
    }
    if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_HEADER))
    {
        return false;
    }
    for (size_t i = 0; i < view->page_count; ++i)
    {
        const litryn_publishing_page *page = &view->pages[i];
        identifier(record, page->id);
        quantity(record + 64, page->width);
        quantity(record + 88, page->height);
        /* A page written in a paginate's text: 1 + that paginate, and whether it paints the
         * paginate's decorations for want of its own. */
        encode(record + 112, 8, page->inserted);
        encode(record + 120, 8, page->decorated != SIZE_MAX);
        /* With a binding: 1 left, 2 right; bits 8 and 9 what a break made of it (protocol 116):
         * opened by a `break-before` page break, or a blank page a side break or a spread
         * inserted. */
        /* Its side, what a break made of it, and (bits 16 and 17) whether it is a page of a
         * spread and the first one (LANGUAGE_12 §7). */
        encode(record + 128, 8,
               (litryn_u64)page->side | (litryn_u64)page->opening << 8 |
                   (page->in_spread ? 1u << 16 : 0u) |
                   (page->in_spread && page->spread.length ? 1u << 17 : 0u));
        quantity(record + 136, page->bleed[0]);
        encode(record + 160, 8, page->sequence == SIZE_MAX ? UINT64_MAX : page->sequence);
        encode(record + 168, 8, page->occurrence);
        /* Its label, then its producer's numbering as written: style (plus 8 for a format),
         * start (zero for none) and a format's prefix (LANGUAGE_12 §7). */
        memset(record + 176, 0, LITRYN_APP_RECORD_PUBLISHING_PAGE - 176);
        memcpy(record + 176, page->label, strlen(page->label));
        const litryn_publishing_numbering *numbering =
            page->sequence == SIZE_MAX ? &page->numbering
                                       : &view->sequences[page->sequence].numbering;
        encode(record + 240, 8, numbering->style + (numbering->format ? 8u : 0u));
        encode(record + 248, 8, numbering->start);
        memcpy(record + 256, numbering->prefix, numbering->prefix_length);
        /* Its other bleed edges, right, bottom, left, and its slug, top to left (protocol 116:
         * LANGUAGE_12 §7, each edge from the trim). */
        for (size_t k = 1; k < 4; ++k)
        {
            quantity(record + 304 + (k - 1) * 24, page->bleed[k]);
        }
        for (size_t k = 0; k < 4; ++k)
        {
            quantity(record + 376 + k * 24, page->slug[k]);
        }
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_PAGE))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->source_story_count; ++i)
    {
        const litryn_publishing_story *story = &view->stories[i];
        identifier(record, story->id);
        encode(record + 64, 8, story->first_frame == SIZE_MAX ? UINT64_MAX : story->first_frame);
        /* Its text's starting style and composer: the \block wrapping all of it (§6). */
        size_t style = SIZE_MAX;
        for (size_t k = 0; story->text_style[0] && k < view->style_count; ++k)
        {
            if (!strcmp(view->styles[k].id, story->text_style))
            {
                style = k;
            }
        }
        encode(record + 72, 8, story->text_block.length ? story->text_line : story->line_oriented);
        encode(record + 80, 8, style == SIZE_MAX ? UINT64_MAX : style);
        encode(record + 88, 8, story->sequence == SIZE_MAX ? UINT64_MAX : story->sequence);
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_STORY))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->source_frame_count + generated; ++i)
    {
        const litryn_publishing_frame *frame = &view->frames[i];
        identifier(record, frame->id);
        encode(record + 64, 8, frame->page);
        encode(record + 72, 8, frame->story);
        encode(record + 80, 8, frame->next == SIZE_MAX ? UINT64_MAX : frame->next);
        encode(record + 88, 8, frame->columns);
        encode(record + 96, 8, frame->paint);
        for (size_t j = 0; j < LITRYN_PUBLISHING_FRAME_LENGTHS; ++j)
        {
            quantity(record + 104 + j * 24, frame->lengths[j]);
        }
        encode(record + 248, 8, frame->generated);
        encode(record + 256, 8, frame->sequence == SIZE_MAX ? UINT64_MAX : frame->sequence);
        encode(record + 264, 8, frame->occurrence);
        encode(record + 272, 8, frame->node == SIZE_MAX ? UINT64_MAX : frame->node);
        /* Bit 0 its column balance; bits 8 to 15 its shape (0 none, 1 an ellipse call, 2 a
         * rectangle call, 3 a declared outline, 4 another call; text on a path, T1: 5 along a
         * declared outline, 6 along another call) and, for a declared one, bits 16 to 47 its
         * place among the declared outlines; bit 48 a path read backwards (path-side: bottom),
         * bits 49 and 50 its path-align and 51 to 53 its path-effect (protocol 93:
         * litryn_publishing_path_align, _effect); bits 54 and 55 its vertical-align and 56 to
         * 58 its first-baseline (protocol 113: litryn_publishing_vertical_align, _first_baseline);
         * bits 59 and 60 its `grow` (protocol 124: litryn_publishing_grow, 0 for a frame with its
         * height written), whose height (and with up its y) here are derived from its text. */
        litryn_u64 shape = 0, named = 0;
        if (frame->shaped && frame->shape < view->shape_count)
        {
            const litryn_publishing_shape *outline = &view->shapes[frame->shape];
            shape = frame->along && frame->shape_id[0]                   ? 5u
                    : frame->along                                       ? 6u
                    : frame->shape_id[0]                                 ? 3u
                    : outline->kind == LITRYN_PUBLISHING_SHAPE_ELLIPSE   ? 1u
                    : outline->kind == LITRYN_PUBLISHING_SHAPE_RECTANGLE ? 2u
                                                                         : 4u;
            for (size_t k = 0; (shape == 3u || shape == 5u) && k < frame->shape; ++k)
            {
                named += view->shapes[k].id[0] != 0;
            }
        }
        encode(record + 280, 8,
               (litryn_u64)frame->column_balance | shape << 8 | named << 16 |
                   (litryn_u64)frame->path_bottom << 48 | (litryn_u64)frame->path_align << 49 |
                   (litryn_u64)frame->path_effect << 51 | (litryn_u64)frame->vertical_align << 54 |
                   (litryn_u64)frame->first_baseline << 56 | (litryn_u64)frame->grow << 59);
        /* A shaped frame's or a path frame's bounds from its origin (left, top), Q31.32: its box
         * stands there, not at x and y (protocol 89). */
        encode(record + 288, 8, frame->shaped ? (litryn_u64)frame->shape_box[0] : 0);
        encode(record + 296, 8, frame->shaped ? (litryn_u64)frame->shape_box[1] : 0);
        /* Its first-baseline length, zero for a word (protocol 113). */
        quantity(record + 304,
                 frame->first_baseline == LITRYN_PUBLISHING_BASELINE_LENGTH
                     ? frame->first_baseline_length
                     : (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}});
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_FRAME))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->sequence_count; ++i)
    {
        const litryn_publishing_sequence *t = &view->sequences[i];
        identifier(record, t->id);
        for (size_t j = 0; j < LITRYN_PUBLISHING_SEQUENCE_LENGTHS; ++j)
        {
            quantity(record + 64 + j * 24, t->lengths[j]);
        }
        const litryn_u64 tail[] = {t->columns,
                                   t->story == SIZE_MAX ? UINT64_MAX : t->story,
                                   t->minimum,
                                   t->occurrences,
                                   t->first_page == SIZE_MAX ? UINT64_MAX : t->first_page,
                                   t->column_balance};
        for (size_t j = 0; j < sizeof(tail) / sizeof(*tail); ++j)
        {
            encode(record + 232 + j * 8, 8, tail[j]);
        }
        /* Its generated pages' bleed, top to left, as on a right page (protocol 116). */
        for (size_t k = 0; k < 4; ++k)
        {
            quantity(record + 280 + k * 24, t->bleed[k]);
        }
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_FLOW))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->style_count; ++i)
    {
        identifier(record, view->styles[i].id);
        encode(record + 64, 8,
               view->styles[i].base == SIZE_MAX ? UINT64_MAX : view->styles[i].base);
        const litryn_publishing_paragraph *paragraph = &view->styles[i].paragraph;
        encode(record + 72, 8, paragraph->specified);
        for (size_t field = 0; field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS; ++field)
        {
            const litryn_quantity_length value =
                (paragraph->specified & (1u << field))
                    ? paragraph->lengths[field]
                    : (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
            quantity(record + 80 + field * 24, value);
        }
        encode(record + 152, 8, paragraph->line_oriented);
        encode(record + 160, 8, paragraph->break_before);
        encode(record + 168, 8, paragraph->keep_with_next);
        encode(record + 176, 8, paragraph->orphans);
        encode(record + 184, 8, paragraph->widows);
        /* Its `for:` selector: command (empty without one), level (0 none), kind ("" none). */
        memset(record + 192, 0, 16);
        memcpy(record + 192, view->styles[i].for_command, strlen(view->styles[i].for_command));
        encode(record + 208, 8, view->styles[i].for_level);
        identifier(record + 216, view->styles[i].for_kind);
        /* Its paragraph box (LANGUAGE_12 §6): bit k when it sets property k, fill, stroke,
         * corner, inset and box-width. */
        encode(record + 280, 8, view->styles[i].box_specified);
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_STYLE))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->furniture_count; ++i)
    {
        identifier(record, view->furniture[i].id);
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_FURNITURE))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->instance_count; ++i)
    {
        const litryn_publishing_instance *instance = view->instances + i;
        encode(record, 8, instance->page);
        encode(record + 8, 8, instance->item);
        for (size_t field = 0; field < 4; ++field)
        {
            quantity(record + 16 + 24 * field, instance->resolved.lengths[field]);
        }
        encode(record + 112, 8, view->frames[instance->frame].paint);
        encode(record + 120, 8, instance->style == SIZE_MAX ? UINT64_MAX : instance->style);
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_INSTANCE))
        {
            return false;
        }
    }
    /* An artwork's rows have no page; its uses paint them. Layer rows use the index each object
     * has on the wire. */
    for (size_t i = 0; i < view->graphic_count; ++i)
    {
        const litryn_publishing_graphic *g = view->graphics + i;
        if (g->page == SIZE_MAX)
        {
            continue;
        }
        memset(record, 0, sizeof(record));
        identifier(record, g->id);
        encode(record + 64, 8, g->page);
        encode(record + 72, 8, g->kind);
        /* x and y, then a box's width and height or a line's run, its `to:`, then a line's
         * stroke width. */
        const bool line = g->kind == LITRYN_PUBLISHING_LINE;
        for (size_t j = 0; j < 5; ++j)
        {
            litryn_quantity_length q = g->lengths[j];
            if (j == 4 && !line)
            {
                q = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
            }
            quantity(record + 80 + 24 * j, q);
        }
        for (size_t j = 0; j < 3; ++j)
        {
            encode(record + 200 + 8 * j, 8, g->rgb[j]);
        }
        encode(record + 224, 8, g->paint);
        encode(record + 232, 8, g->node);
        /* Its extent is its outline's, derived: a path's segments or a drawn outline's. */
        encode(record + 240, 8, g->shape != SIZE_MAX || g->kind == LITRYN_PUBLISHING_PATH);
        /* Which outline it draws: 1 a declared one, its name after; 2, 3 and 4 a union, an
         * intersection or a subtraction written where it is drawn; 0 none. */
        if (g->shape != SIZE_MAX)
        {
            const litryn_publishing_shape *outline = view->shapes + g->shape;
            encode(record + 248, 8,
                   outline->id[0] ? 1u
                   : outline->kind != LITRYN_PUBLISHING_SHAPE_COMBINE
                       ? 0u
                       : 2u + (unsigned)outline->combine);
            identifier(record + 256, outline->id);
        }
        /* Its stroke (LANGUAGE_12 §5): whether it paints one; how it is written (0 not, 1 a
         * paint, 2 a record, 3 a line's name, 4 by edge); its width, for every shape; then cap,
         * join, align, start and end, a byte each from the low one, and the dash pattern (0 solid,
         * 1 the editor's dashed [3pt, 2pt], 2 its dotted [1pt, 1pt], 3 any other). */
        const litryn_line_value *l = &g->line;
        bool parts = false;
        for (size_t k = 0; k < LITRYN_LINE_PARTS; ++k)
        {
            parts |= g->stroke_bindings[k].length != 0;
        }
        encode(record + 320, 8, (g->paints & LITRYN_PUBLISHING_STROKED) != 0);
        encode(record + 328, 8,
               g->edges                 ? 4u
               : g->stroke_named        ? 3u
               : parts                  ? 2u
               : g->stroke_value.length ? 1u
                                        : 0u);
        quantity(record + 336, g->lengths[4]);
        /* A dash in points, exactly: its length times 72 is that many inches. */
        const bool pair =
            l->dash_count == 2 && !l->dash[0].em.numerator && !l->dash[1].em.numerator &&
            l->dash[0].absolute.numerator <= 72 && l->dash[1].absolute.numerator <= 72 &&
            l->dash[0].absolute.denominator <= 72 && l->dash[1].absolute.denominator <= 72;
        const litryn_u64 on = pair ? l->dash[0].absolute.numerator * 72 : 0;
        const litryn_u64 off = pair ? l->dash[1].absolute.numerator * 72 : 0;
        const litryn_u64 on_at = l->dash[0].absolute.denominator;
        const litryn_u64 off_at = l->dash[1].absolute.denominator;
        const unsigned dash = !l->dash_count                                 ? 0u
                              : pair && on == 3 * on_at && off == 2 * off_at ? 1u
                              : pair && on == on_at && off == off_at         ? 2u
                                                                             : 3u;
        encode(record + 360, 8,
               (litryn_u64)l->cap | (litryn_u64)l->join << 8 | (litryn_u64)l->align << 16 |
                   (litryn_u64)l->start << 24 | (litryn_u64)l->end << 32 | (litryn_u64)dash << 40);
        /* Print colour (LANGUAGE_12 §5): its overprint (bit 0 fill, bit 1 stroke) and its fill's
         * ink space (its stroke's for a line), then that ink's four channels, a share in
         * hundredths of a percent each for CMYK. Its text wrap's kind (protocol 84), bits 16 to
         * 23: none, bounds, jump, jump-column, outline (protocol 105); its side (protocol 92), bits
         * 24 to 31: largest, left, right, towards-spine, away-from-spine, both; its gap (protocol
         * 92), bits 32 to 63 (wrap_gap_word). */
        encode(record + 368, 8,
               (litryn_u64)g->overprint | (litryn_u64)g->ink.space << 8 |
                   (litryn_u64)g->wrap.kind << 16 | (litryn_u64)g->wrap.side << 24 |
                   wrap_gap_word(&g->wrap.gap) << 32);
        encode(record + 376, 8,
               (litryn_u64)g->ink.value[0] << 48 | (litryn_u64)g->ink.value[1] << 32 |
                   (litryn_u64)g->ink.value[2] << 16 | g->ink.value[3]);
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_GRAPHIC))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->image_count; ++i)
    {
        const litryn_publishing_image *image = view->images + i;
        if (image->page == SIZE_MAX)
        {
            continue;
        }
        memset(record, 0, sizeof(record));
        identifier(record, image->id);
        encode(record + 64, 8, image->page);
        memcpy(record + 72, image->digest, 32);
        for (size_t j = 0; j < 4; ++j)
        {
            const bool written = j < 2 || (image->specified & (j == 2 ? 1u : 2u));
            if (written)
            {
                quantity(record + 104 + 24 * j, image->lengths[j]);
            }
        }
        /* Where the image tools act (litryn_publishing_image_frame), exactly. */
        litryn_publishing_image_frame frame = {.parent = SIZE_MAX, .group = SIZE_MAX};
        if (litryn_publishing_image_frame_get(graph->result, i, &frame) != LITRYN_OK)
        {
            /* A copy a flow repeats: no tool acts on it. */
            for (size_t j = 0; j < 4; ++j)
            {
                frame.window[j] = frame.placed[j] =
                    (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
            }
        }
        encode(record + 200, 8, frame.group == SIZE_MAX ? UINT64_MAX : frame.group);
        encode(record + 208, 8, image->specified);
        encode(record + 216, 8, frame.parent == SIZE_MAX ? UINT64_MAX : frame.parent);
        encode(record + 224, 8, image->paint);
        encode(record + 232, 8, image->node);
        for (size_t j = 0; j < 4; ++j)
        {
            quantity(record + 240 + 24 * j, frame.window[j]);
            quantity(record + 336 + 24 * j, frame.placed[j]);
        }
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_IMAGE))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->owner_count; ++i)
    {
        const litryn_publishing_owner *owner = view->owners + i;
        identifier(record, owner->id);
        const litryn_u64 words[] = {owner->kind,
                                    owner->sequence == SIZE_MAX ? UINT64_MAX : owner->sequence,
                                    owner->first,
                                    owner->end,
                                    own_start(owner->declaration),
                                    own_length(owner->declaration)};
        for (size_t j = 0; j < sizeof(words) / sizeof(*words); ++j)
        {
            encode(record + 64 + j * 8, 8, words[j]);
        }
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_OWNER))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->node_count; ++i)
    {
        const litryn_publishing_node *node = view->nodes + i;
        memset(record, 0, sizeof(record));
        identifier(record, node->id);
        const litryn_u64 words[] = {node->kind,
                                    node->owner,
                                    node->parent == SIZE_MAX ? UINT64_MAX : node->parent,
                                    node->end,
                                    node->depth,
                                    node->leaves,
                                    own_start(node->declaration),
                                    own_length(node->declaration)};
        for (size_t j = 0; j < sizeof(words) / sizeof(*words); ++j)
        {
            encode(record + 64 + j * 8, 8, words[j]);
        }
        /* What Layers says about it, and the map editing geometry needs. Nothing here grants an
         * edit: planners decide from the source. */
        const litryn_publishing_effect *e = &node->effect;
        const unsigned flags =
            (e->has_translate ? 1u : 0u) | (e->has_rotate ? 2u : 0u) | (e->has_scale ? 4u : 0u) |
            (e->clip != SIZE_MAX ? 8u : 0u) | (e->mask != SIZE_MAX ? 16u : 0u) |
            (e->has_opacity ? 32u : 0u) | (e->has_matrix ? 64u : 0u) |
            /* A use of an artwork rather than a decoration. */
            (node->kind == LITRYN_PUBLISHING_NODE_INSTANCE && view->placements[node->object].use
                 ? 128u
                 : 0u) |
            /* Bits 8 to 12: its blend mode, zero for normal. */
            (e->blend & 31u) << 8 |
            /* Bits 13 and 14: a shadow, a glow (LANGUAGE_12 §5). */
            (e->shade[LITRYN_PUBLISHING_SHADOW].present ? 1u << 13 : 0u) |
            (e->shade[LITRYN_PUBLISHING_GLOW].present ? 1u << 14 : 0u) |
            /* Bit 15: a feather, its length at 1032 (numerator, denominator; positive). */
            (e->has_feather ? 1u << 15 : 0u);
        encode(record + 128, 8, flags);
        /* On a non-printing document layer, its own or its parent's: shown here, never output
         * (LANGUAGE_12 §12). */
        const size_t layer =
            node->layer == LITRYN_PUBLISHING_LAYER_DEFAULT ? view->default_layer : node->layer;
        encode(record + 136, 8,
               view->document_layer_count && (view->non_printing & (1u << layer)) ? 1u : 0u);
        const int64_t world[] = {node->world.a, node->world.b, node->world.c,
                                 node->world.d, node->world.e, node->world.f};
        for (size_t j = 0; j < 6; ++j)
        {
            encode(record + 144 + j * 8, 8, (litryn_u64)world[j]);
        }
        /* A group's authored values, for its inspector. Absent ones are zero. */
        if (e->has_translate)
        {
            quantity(record + 192, e->translate[0]);
            quantity(record + 216, e->translate[1]);
        }
        if (e->has_origin)
        {
            quantity(record + 240, e->origin[0]);
            quantity(record + 264, e->origin[1]);
        }
        /* The inspector shows the source's turn, counter-clockwise; the row keeps clockwise. */
        litryn_quantity_rational rotation = e->rotate;
        rotation.negative = !rotation.negative && rotation.numerator != 0;
        const litryn_quantity_rational *ratios[] = {
            e->has_rotate ? &rotation : NULL, e->has_scale ? &e->scale[0] : NULL,
            e->has_scale ? &e->scale[1] : NULL, e->has_opacity ? &e->opacity : NULL};
        for (size_t j = 0; j < 4; ++j)
        {
            if (ratios[j])
            {
                encode(record + 288 + j * 24, 8, ratios[j]->numerator);
                encode(record + 296 + j * 24, 8, ratios[j]->denominator);
                encode(record + 304 + j * 24, 8, ratios[j]->negative);
            }
        }
        identifier(record + 384, e->clip_id);
        identifier(record + 448, e->mask_id);
        if (e->clip != SIZE_MAX && !e->clip_id[0] && !e->clip_bounds &&
            view->shapes[e->clip].kind == LITRYN_PUBLISHING_SHAPE_RECTANGLE &&
            !view->shapes[e->clip].corner.form)
        {
            for (size_t j = 0; j < 4; ++j)
            {
                quantity(record + 512 + 24 * j, view->shapes[e->clip].lengths[j]);
            }
        }
        /* The artwork an instance places, as an owner row. */
        encode(record + 608, 8,
               node->kind == LITRYN_PUBLISHING_NODE_INSTANCE
                   ? view->placements[node->object].artwork
                   : UINT64_MAX);
        /* The pages it is on: a decoration's `first`/`rest` key, else every one. */
        encode(record + 616, 8,
               node->on == LITRYN_PUBLISHING_PAGES_ALL     ? 0u
               : node->on == LITRYN_PUBLISHING_PAGES_FIRST ? 1u
               : node->on == LITRYN_PUBLISHING_PAGES_REST  ? 2u
                                                           : 3u); /* By side. */
        /* Its document layer's name, on a top-level row when the document declares layers. */
        if (view->document_layer_count && !node->depth)
        {
            identifier(record + 624,
                       view->document_layers[node->layer == LITRYN_PUBLISHING_LAYER_DEFAULT
                                                 ? view->default_layer
                                                 : node->layer]);
        }
        /* Page from its children's coordinates: world, then a group's fit. */
        const int64_t content[] = {node->content.a, node->content.b, node->content.c,
                                   node->content.d, node->content.e, node->content.f};
        for (size_t j = 0; j < 6; ++j)
        {
            encode(record + 688 + j * 8, 8, (litryn_u64)content[j]);
        }
        /* A group's box, its fit, content-align and whether it clips to the box. */
        if (e->has_box)
        {
            quantity(record + 736, e->box[0]);
            quantity(record + 760, e->box[1]);
        }
        encode(record + 784, 8, e->fit);
        encode(record + 792, 8,
               e->fit != LITRYN_PUBLISHING_FIT_NONE || e->arrange ? e->content_align : 4u);
        /* 1 `clip: bounds`, 2 (protocol 117) `clip: outline`. */
        encode(record + 800, 8, e->clip_bounds ? 1u : e->clip_outline ? 2u : 0u);
        /* A group's shadow, then its glow, 112 bytes each from 808 (a group has no box paint):
         * its paint as 0xRRGGBB, offset x and y, blur, and opacity as a Ratio, as the graph
         * merged them over the defaults; all zero where it has none. */
        for (unsigned which = 0;
             node->kind == LITRYN_PUBLISHING_NODE_GROUP && which < LITRYN_PUBLISHING_SHADES;
             ++which)
        {
            const litryn_publishing_shade *shade = &e->shade[which];
            if (!shade->present)
            {
                continue;
            }
            unsigned char *at = record + 808 + 112 * which;
            encode(at, 8, (litryn_u64)shade->rgb[0] << 16 | shade->rgb[1] << 8 | shade->rgb[2]);
            quantity(at + 8, shade->offset[0]);
            quantity(at + 32, shade->offset[1]);
            quantity(at + 56, shade->blur);
            encode(at + 80, 8, shade->opacity.numerator);
            encode(at + 88, 8, shade->opacity.denominator);
            encode(at + 96, 8, shade->opacity.negative);
        }
        if (node->kind == LITRYN_PUBLISHING_NODE_GROUP && e->has_feather)
        {
            encode(record + 1032, 8, e->feather.absolute.numerator);
            encode(record + 1040, 8, e->feather.absolute.denominator);
        }
        /* A group's, a use's or (protocol 125) an image's text wrap (W2c, W2d, protocol 96), as
         * a graphic's word at 368 holds one: its kind in bits 16 to 23, its side in bits 24 to
         * 31, its gap in bits 32 to 63; zero for any other node. */
        const litryn_publishing_wrap *wrap =
            node->kind == LITRYN_PUBLISHING_NODE_GROUP ||
                    node->kind == LITRYN_PUBLISHING_NODE_INSTANCE
                ? &node->wrap
            : node->kind == LITRYN_PUBLISHING_NODE_IMAGE && node->object < view->image_count
                ? &view->images[node->object].wrap
                : NULL;
        if (wrap)
        {
            encode(record + 1048, 8,
                   (litryn_u64)wrap->kind << 16 | (litryn_u64)wrap->side << 24 |
                       wrap_gap_word(&wrap->gap) << 32);
        }
        /* A frame's own paint and a frame's or rectangle's corner (LANGUAGE_12 §5), for their
         * inspectors: each paint 0 none, 1 written but not as a name, 2 to 5 black, white,
         * paper and registration, 6 + k shared value k; the stroke's form (0 not written, 1 a
         * paint, 2 a record, 3 a line's name, 4 by edge) and width; the corner's form (0 not
         * written, 1 one length, 2 a record) and that length. */
        const litryn_publishing_graphic *box = NULL;
        bool frame = false;
        if (node->kind == LITRYN_PUBLISHING_NODE_FRAME && node->object < view->frame_count &&
            view->frames[node->object].paint_box)
        {
            box = view->frame_paints + view->frames[node->object].paint_box - 1;
            frame = true;
        }
        else if (node->kind == LITRYN_PUBLISHING_NODE_GRAPHIC &&
                 node->object < view->graphic_count &&
                 view->graphics[node->object].kind == LITRYN_PUBLISHING_RECTANGLE &&
                 view->graphics[node->object].shape == SIZE_MAX)
        {
            box = view->graphics + node->object;
        }
        if (box && frame)
        {
            bool parts = false;
            for (size_t k = 0; k < LITRYN_LINE_PARTS; ++k)
            {
                parts |= box->stroke_bindings[k].length != 0;
            }
            encode(record + 808, 8,
                   !(box->paints & LITRYN_PUBLISHING_FILLED) ? 0u : box->fill_name + 1);
            encode(record + 816, 8,
                   !(box->paints & LITRYN_PUBLISHING_STROKED) ? 0u : box->stroke_name + 1);
            encode(record + 824, 8,
                   box->edges                 ? 4u
                   : box->stroke_named        ? 3u
                   : parts                    ? 2u
                   : box->stroke_value.length ? 1u
                                              : 0u);
            quantity(record + 832, box->lengths[4]);
        }
        if (box)
        {
            /* Its corners (protocol 126): top-left at 864, then top-right, bottom-right and
             * bottom-left from 1088, 24 bytes each, when a corner is written; at 1160, what it
             * takes from its object style: bit 0 its fill, 1 its stroke, 2 its corner. */
            encode(record + 856, 8, box->corner.form);
            if (box->corner.form)
            {
                quantity(record + 864, box->corner.radius[0]);
                for (size_t k = 1; k < 4; ++k)
                {
                    quantity(record + 1088 + 24 * (k - 1), box->corner.radius[k]);
                }
            }
            encode(record + 1160, 8, box->styled_options);
        }
        if (box && box->edges && box->edges <= view->box_edge_count)
        {
            /* Its stroke by edge (LANGUAGE_12 §12), top, right, bottom, left, 40 bytes each: how
             * the edge is written (0 not, 1 a paint, 2 a record, 3 a line's name), its paint as
             * above, and its width when it paints. */
            const litryn_publishing_stroke_edges *row = view->box_edges + box->edges - 1;
            for (size_t k = 0; k < 4; ++k)
            {
                const litryn_publishing_stroke_edge *edge = &row->edge[k];
                if (!(row->written >> k & 1u))
                {
                    continue;
                }
                bool parted = false;
                for (size_t part = 0; part < LITRYN_LINE_PARTS; ++part)
                {
                    parted |= edge->bindings[part].length != 0;
                }
                unsigned char *at = record + 888 + 40 * k;
                encode(at, 8, edge->named ? 3u : parted ? 2u : 1u);
                encode(at + 8, 8, edge->line.painted ? edge->paint_name + 1 : 0u);
                if (edge->line.painted)
                {
                    quantity(at + 16, edge->line.width);
                }
            }
        }
        /* How a group arranges its children (LANGUAGE_12 §5, protocol 117): at 1056 its kind in
         * bits 0 and 1 (none, row, column, grid), bit 2 a grid counted by rows, bit 3 set on a
         * node an arrangement moves, a grid's count from bit 16; its gap at 1064 when it
         * arranges. */
        encode(record + 1056, 8,
               (litryn_u64)(e->arrange & 3u) | (e->arrange_rows ? 4u : 0u) |
                   (e->arranged ? 8u : 0u) | (litryn_u64)e->arrange_count << 16);
        if (e->arrange)
        {
            quantity(record + 1064, e->gap);
        }
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_NODE))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->layer_count; ++i)
    {
        const litryn_publishing_layer *layer = view->layers + i;
        const size_t object =
            layer->kind == LITRYN_PUBLISHING_LAYER_GRAPHIC ? object_row(view, true, layer->object)
            : layer->kind == LITRYN_PUBLISHING_LAYER_IMAGE ? object_row(view, false, layer->object)
                                                           : layer->object;
        const litryn_u64 words[] = {
            layer->page, layer->owner, layer->node == SIZE_MAX ? UINT64_MAX : layer->node,
            object == SIZE_MAX || layer->kind == LITRYN_PUBLISHING_LAYER_INSTANCE ? UINT64_MAX
                                                                                  : object,
            /* Bits 8 up: one more than the document layer of an artwork's part, zero for all. */
            (litryn_u64)layer->kind | (layer->part == LITRYN_PUBLISHING_LAYER_DEFAULT
                                           ? 0u
                                           : (litryn_u64)(layer->part + 1) << 8),
            layer->depth, layer->paint,
            /* The paint's own source index, as the page writes it. */
            layer->kind == LITRYN_PUBLISHING_LAYER_GRAPHIC ? layer->object
            : layer->kind == LITRYN_PUBLISHING_LAYER_IMAGE ? view->graphic_count + layer->object
                                                           : UINT64_MAX};
        for (size_t j = 0; j < sizeof(words) / sizeof(*words); ++j)
        {
            encode(record + j * 8, 8, words[j]);
        }
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_LAYER))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->shape_count; ++i)
    {
        if (view->shapes[i].id[0])
        {
            memset(record, 0, LITRYN_APP_RECORD_PUBLISHING_SHAPE);
            identifier(record, view->shapes[i].id);
            if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_SHAPE))
            {
                return false;
            }
        }
    }
    /* Declared faces: a family's name and which face. */
    for (size_t i = 0; i < view->font_count; ++i)
    {
        memset(record, 0, LITRYN_APP_RECORD_PUBLISHING_FONT);
        memcpy(record, view->fonts[i].family, view->fonts[i].family_length);
        encode(record + 128, 8, view->fonts[i].bold + 2u * view->fonts[i].italic);
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_FONT))
        {
            return false;
        }
    }
    /* Shared values with their readers, and each relationship a field holds. */
    for (size_t i = 0; i < view->value_count; ++i)
    {
        const litryn_publishing_value *v = view->values + i;
        size_t readers = 0;
        for (size_t u = 0; u < view->value_use_count; ++u)
        {
            readers += view->value_uses[u].value == i;
        }
        memset(record, 0, LITRYN_APP_RECORD_PUBLISHING_VALUE);
        identifier(record, v->id);
        encode(record + 64, 8, own_start(v->spelled));
        encode(record + 72, 8, own_length(v->spelled));
        encode(record + 80, 8, readers);
        (void)litryn_publishing_value_text(v, (char *)record + 88, 64);
        record[151] = 0;
        memcpy(record + 152, v->text, strlen(v->text));
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_VALUE))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->value_binding_count; ++i)
    {
        const litryn_publishing_value_binding *b = view->value_bindings + i;
        memset(record, 0, LITRYN_APP_RECORD_PUBLISHING_BINDING);
        memcpy(record, b->owner, strlen(b->owner));
        memcpy(record + 64, b->field, strlen(b->field));
        encode(record + 96, 8, own_start(b->origin));
        encode(record + 104, 8, own_length(b->origin));
        /* A field reading only calls has no first value: all ones on every word size. */
        encode(record + 112, 8, b->first_value == SIZE_MAX ? UINT64_MAX : b->first_value);
        (void)litryn_publishing_value_spell(&b->value, (char *)record + 120, 64);
        record[183] = 0;
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_BINDING))
        {
            return false;
        }
    }
    /* A ready graph ends with the document's identity and its CMYK profile's path (LANGUAGE_12
     * §5): five lengths, then each value's UTF-8 bytes, each padded to eight bytes; then its
     * layers: their count and the non-printing ones' bits, then each name, bottom first. A
     * refused graph is its header alone. */
    if (graph->outcome != LITRYN_PUBLISHING_READY)
    {
        return true;
    }
    const char *fields[5];
    size_t field_length[5];
    identity_fields(view, fields, field_length);
    memset(record, 0, 40);
    for (size_t i = 0; i < 5; ++i)
    {
        encode(record + i * 8, 8, field_length[i]);
    }
    if (!write(user, record, 40))
    {
        return false;
    }
    for (size_t i = 0; i < 5; ++i)
    {
        static const unsigned char zero[8] = {0};
        const size_t pad = (8 - field_length[i] % 8) % 8;
        if ((field_length[i] && !write(user, (const unsigned char *)fields[i], field_length[i])) ||
            (pad && !write(user, zero, pad)))
        {
            return false;
        }
    }
    encode(record, 8, view->document_layer_count);
    encode(record + 8, 8, view->non_printing);
    if (!write(user, record, 16))
    {
        return false;
    }
    for (size_t i = 0; i < view->document_layer_count; ++i)
    {
        identifier(record, view->document_layers[i]);
        if (!write(user, record, LITRYN_PUBLISHING_ID_BYTES))
        {
            return false;
        }
    }
    /* The baseline grid (LANGUAGE_12 §4): its increment and start in inches, each a numerator and
     * a denominator (zero increment: none). */
    const litryn_quantity_length grid[2] = {view->baseline_grid, view->baseline_grid_start};
    for (size_t i = 0; i < 2; ++i)
    {
        const bool set = grid[i].absolute.numerator != 0;
        encode(record + 16 * i, 8, set ? grid[i].absolute.numerator : 0);
        encode(record + 16 * i + 8, 8, set ? grid[i].absolute.denominator : 1);
    }
    if (!write(user, record, 32))
    {
        return false;
    }
    /* The paper's colour (LANGUAGE_12 §5, protocol 116): whether it is set, its 0xRRGGBB, and
     * its name when it is one. */
    memset(record, 0, 80);
    encode(record, 8, view->paper_set);
    encode(record + 8, 8, view->paper_set ? view->paper_rgb : 0);
    memcpy(record + 16, view->paper_name, strlen(view->paper_name));
    if (!write(user, record, 80))
    {
        return false;
    }
    /* Then (protocol 123) the count of artworks' inputs and of the values uses give them, and
     * each record. */
    encode(record, 8, view->input_count);
    encode(record + 8, 8, view->use_argument_count);
    if (!write(user, record, 16))
    {
        return false;
    }
    /* Artworks' inputs (LANGUAGE_12 §3): the artwork's owner row, the name, its
     * kind (0 length, 1 colour, 2 paint) with bit 8 for a required one, and its default as
     * written (the type a required one names), empty when it does not fit. */
    for (size_t i = 0; i < view->input_count; ++i)
    {
        const litryn_publishing_input *input = view->inputs + i;
        memset(record, 0, LITRYN_APP_RECORD_PUBLISHING_INPUT);
        encode(record, 8, input->owner);
        identifier(record + 8, input->id);
        encode(record + 72, 8, (litryn_u64)input->kind | (input->required ? 256u : 0u));
        memcpy(record + 80, input->text, strlen(input->text));
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_INPUT))
        {
            return false;
        }
    }
    /* What each use gives its artwork's inputs: the use's node, the input's row, the value's
     * bytes in source and those bytes for the use inspector, empty when they do not fit. */
    for (size_t i = 0; i < view->use_argument_count; ++i)
    {
        const litryn_publishing_use_argument *a = view->use_arguments + i;
        memset(record, 0, LITRYN_APP_RECORD_PUBLISHING_ARGUMENT);
        encode(record, 8, view->placements[a->placement].node);
        encode(record + 8, 8, a->input);
        encode(record + 16, 8, own_start(a->value));
        encode(record + 24, 8, own_length(a->value));
        if (!a->value.source_entry)
        {
            memcpy(record + 32, a->text, strlen(a->text));
        }
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_ARGUMENT))
        {
            return false;
        }
    }
    return true;
}

/* The identity and layer sections' bytes on the wire. */
static size_t identity_bytes(const litryn_publishing_view *view)
{
    const char *fields[5];
    size_t field_length[5];
    identity_fields(view, fields, field_length);
    size_t total = 40 + 16 + view->document_layer_count * LITRYN_PUBLISHING_ID_BYTES + 32 + 80 +
                   16 + view->input_count * LITRYN_APP_RECORD_PUBLISHING_INPUT +
                   view->use_argument_count * LITRYN_APP_RECORD_PUBLISHING_ARGUMENT;
    for (size_t i = 0; i < 5; ++i)
    {
        total += field_length[i] + (8 - field_length[i] % 8) % 8;
    }
    return total;
}

litryn_result litryn_editor_section_transport_init(litryn_editor_section_transport *t,
                                                   litryn_allocator allocator)
{
    if (!t)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *t = (litryn_editor_section_transport){.allocator = allocator};
    return LITRYN_OK;
}

static void wire_free(litryn_editor_section_transport *t)
{
    litryn_deallocate(t->allocator, t->wire, t->wire_capacity, 1);
    litryn_deallocate(t->allocator, t->matches,
                      t->match_count ? t->match_count * sizeof(size_t) : 1, _Alignof(size_t));
    t->wire = NULL;
    t->matches = NULL;
    t->wire_capacity = t->wire_length = t->match_count = 0;
}

static void held_free(litryn_editor_section_transport *t)
{
    litryn_deallocate(t->allocator, t->directory, t->directory_length, 1);
    litryn_deallocate(t->allocator, t->snapshots, t->snapshots_length, 1);
    litryn_deallocate(t->allocator, t->last, t->last_length, 1);
    t->directory = t->snapshots = t->last = NULL;
    t->directory_length = t->snapshots_length = t->last_length = 0;
    t->generation = 0;
    t->held = false;
}

void litryn_editor_section_transport_destroy(litryn_editor_section_transport *t)
{
    if (t)
    {
        wire_free(t);
        held_free(t);
    }
}

#define SECTION_HEADER 48u

static litryn_u64 be64(const unsigned char *p)
{
    litryn_u64 value = 0;
    for (unsigned i = 0; i < 8; ++i)
    {
        value = (value << 8) | p[i];
    }
    return value;
}

/* Producer sections as written: a buffer, with pieces held elsewhere standing between its bytes
 * at their logical offsets. A unit never straddles a piece. */
typedef struct sections_view
{
    const unsigned char *buffer;
    size_t buffer_length, length;
    const litryn_live_piece *pieces;
    size_t piece_count;
} sections_view;

/* Where the last sections_at stopped: its piece, and the bytes of the pieces before it. A caller
 * reading in increasing order passes the pieces once; an earlier offset starts again. */
typedef struct sections_cursor
{
    size_t piece, before;
} sections_cursor;

/* The bytes of [at, at + n), which lie in one piece or in the buffer between two; NULL when they
 * do not. */
static const unsigned char *sections_at(const sections_view *v, sections_cursor *c, size_t at,
                                        size_t n)
{
    if (c->piece && at < v->pieces[c->piece - 1].at + v->pieces[c->piece - 1].length)
    {
        *c = (sections_cursor){0};
    }
    for (; c->piece < v->piece_count; ++c->piece)
    {
        const litryn_live_piece *p = &v->pieces[c->piece];
        if (at >= p->at && at < p->at + p->length)
        {
            return n <= p->length - (at - p->at) ? p->bytes + (at - p->at) : NULL;
        }
        if (p->at >= at)
        {
            if (n > p->at - at)
            {
                return NULL;
            }
            break;
        }
        c->before += p->length;
    }
    const size_t offset = at - c->before;
    return offset <= v->buffer_length && n <= v->buffer_length - offset ? v->buffer + offset : NULL;
}

/* The whole sections in one buffer, for a reader that needs them contiguous. */
static void sections_copy(const sections_view *v, unsigned char *out)
{
    size_t logical = 0;
    size_t buffer = 0;
    for (size_t k = 0; k <= v->piece_count; ++k)
    {
        const size_t end = k < v->piece_count ? v->pieces[k].at : v->length;
        memcpy(out + logical, v->buffer + buffer, end - logical);
        buffer += end - logical;
        logical = end;
        if (k < v->piece_count)
        {
            memcpy(out + logical, v->pieces[k].bytes, v->pieces[k].length);
            logical += v->pieces[k].length;
        }
    }
}

/* The whole sections written in order from the buffer and the pieces, never joined. */
static bool sections_stream(const sections_view *v, litryn_editor_write_fn write, void *user)
{
    size_t logical = 0;
    size_t buffer = 0;
    for (size_t k = 0; k <= v->piece_count; ++k)
    {
        const size_t end = k < v->piece_count ? v->pieces[k].at : v->length;
        if (end > logical && !write(user, v->buffer + buffer, end - logical))
        {
            return false;
        }
        buffer += end - logical;
        logical = end;
        if (k < v->piece_count)
        {
            if (v->pieces[k].length && !write(user, v->pieces[k].bytes, v->pieces[k].length))
            {
                return false;
            }
            logical += v->pieces[k].length;
        }
    }
    return true;
}

/* Bytes before the directory and the directory, of checked producer sections. The directory is
 * the buffer's end. */
static void section_parts(const sections_view *v, size_t *content, const unsigned char **directory,
                          size_t *entries)
{
    const size_t directory_bytes = (size_t)be64(v->buffer + 40);
    *content = v->length - directory_bytes;
    *directory = v->buffer + v->buffer_length - directory_bytes;
    *entries = directory_bytes / 16;
}

#define SECTION_KINDS 4u

typedef struct section_unit
{
    const unsigned char *bytes;
    size_t length, index;
} section_unit;

static bool section_equal(const section_unit *a, const section_unit *b)
{
    return a->length == b->length && (!a->length || !memcmp(a->bytes, b->bytes, a->length));
}

/* A unit's key for matching: its length and its first and last 64 bytes (FNV-1a), equal units
 * having equal keys; candidates are compared whole. */
static uint64_t section_key(const section_unit *u)
{
    uint64_t h = 1469598103934665603u ^ (uint64_t)u->length;
    const size_t head = u->length < 64 ? u->length : 64;
    const size_t tail = u->length - head < 64 ? u->length - head : 64;
    for (size_t i = 0; i < head; ++i)
    {
        h = (h ^ u->bytes[i]) * 1099511628211u;
    }
    for (size_t i = u->length - tail; i < u->length; ++i)
    {
        h = (h ^ u->bytes[i]) * 1099511628211u;
    }
    return h;
}

/* matches[i] is 1 + the index of the last unit equal to unit i, or zero. After the common prefix
 * and suffix, each unit is matched to an equal old one between them by content, the one after the
 * last matched first: inserted or removed units shift the rest, and a unit changed near the end
 * would otherwise end the suffix (a paragraph inserted at 550 pages resent 9,600 equal snapshot
 * units). Without room for the table, by place. */
static void section_align(litryn_allocator a, const section_unit *now, size_t n,
                          const section_unit *old, size_t m, size_t *matches)
{
    const size_t common = n < m ? n : m;
    size_t prefix = 0;
    while (prefix < common && section_equal(&now[prefix], &old[prefix]))
    {
        matches[now[prefix].index] = old[prefix].index + 1;
        ++prefix;
    }
    size_t suffix = 0;
    while (suffix < common - prefix && section_equal(&now[n - 1 - suffix], &old[m - 1 - suffix]))
    {
        matches[now[n - 1 - suffix].index] = old[m - 1 - suffix].index + 1;
        ++suffix;
    }
    const size_t first = prefix;
    const size_t end = m - suffix; /* Old units [first, end) are unmatched. */
    size_t slots = 16;
    while (slots < 2 * (end - first) && slots <= SIZE_MAX / 4)
    {
        slots *= 2;
    }
    size_t *table = NULL; /* 1 + an old unit's position, or zero. */
    if (end > first &&
        litryn_allocate(a, slots * sizeof(size_t), _Alignof(size_t), (void **)&table) != LITRYN_OK)
    {
        table = NULL;
    }
    if (!table)
    {
        for (size_t i = prefix; i + suffix < common; ++i)
        {
            if (section_equal(&now[i], &old[i]))
            {
                matches[now[i].index] = old[i].index + 1;
            }
        }
        return;
    }
    memset(table, 0, slots * sizeof(size_t));
    for (size_t j = first; j < end; ++j)
    {
        size_t at = (size_t)section_key(&old[j]) & (slots - 1);
        while (table[at])
        {
            at = (at + 1) & (slots - 1);
        }
        table[at] = j + 1;
    }
    size_t next = first; /* The old unit after the last matched. */
    for (size_t i = prefix; i + suffix < n; ++i)
    {
        size_t found = SIZE_MAX;
        if (next < end && section_equal(&now[i], &old[next]))
        {
            found = next;
        }
        else
        {
            /* At most 64 probes: units alike at both ends cluster, and one not found is sent. */
            size_t at = (size_t)section_key(&now[i]) & (slots - 1);
            for (size_t probes = 0; table[at] && found == SIZE_MAX && probes < 64;
                 at = (at + 1) & (slots - 1), ++probes)
            {
                if (section_equal(&now[i], &old[table[at] - 1]))
                {
                    found = table[at] - 1;
                }
            }
        }
        if (found != SIZE_MAX)
        {
            matches[now[i].index] = old[found].index + 1;
            next = found + 1;
        }
    }
    litryn_deallocate(a, table, slots * sizeof(size_t), _Alignof(size_t));
}

/* Each unit's index and length, in directory order, for the units of one kind. */
static size_t directory_units(const unsigned char *directory, size_t entries, unsigned kind,
                              size_t *index, size_t *offset, size_t *length)
{
    size_t count = 0;
    size_t at = SECTION_HEADER;
    for (size_t i = 0; i < entries; ++i)
    {
        const size_t size = (size_t)be64(directory + i * 16 + 8);
        if (directory[i * 16 + 7] == kind)
        {
            index[count] = i;
            offset[count] = at;
            length[count] = size;
            ++count;
        }
        at += size;
    }
    return count;
}

/* The wire's header and directory, and which units it refers to: every literal unit is found
 * here, so wire_write cannot fail on the sections. Failure leaves the transport unused and the
 * response is sent whole. */
static bool section_wire(litryn_editor_section_transport *t, const sections_view *v,
                         const litryn_live_snapshot *snapshot)
{
    if (!t->held || v->buffer_length < SECTION_HEADER || memcmp(v->buffer, "LITRYNU2", 8))
    {
        return false;
    }
    size_t content;
    size_t entries;
    const unsigned char *directory;
    section_parts(v, &content, &directory, &entries);
    void *memory = NULL;
    if (entries > (SIZE_MAX - SECTION_HEADER) / 16 ||
        litryn_allocate(t->allocator, SECTION_HEADER + entries * 16, 1, &memory) != LITRYN_OK)
    {
        return false;
    }
    wire_free(t);
    t->wire = memory;
    t->wire_capacity = SECTION_HEADER + entries * 16;
    const size_t old_entries = t->directory_length / 16;
    const bool mapped = snapshot->unit_reuse && snapshot->unit_reuse_count == entries &&
                        t->generation && snapshot->reuse_base == t->generation;
    /* Scratch: units of one kind, new then old (index, offset, length each), and the matches. */
    const size_t slots = entries + old_entries;
    const size_t scratch = 3 * slots * sizeof(size_t) + slots * sizeof(section_unit);
    const size_t match_bytes = entries * sizeof(size_t);
    unsigned char *work = NULL;
    size_t *matches = NULL;
    if (litryn_allocate(t->allocator, scratch ? scratch : 1, _Alignof(section_unit),
                        (void **)&work) != LITRYN_OK)
    {
        wire_free(t);
        return false;
    }
    if (litryn_allocate(t->allocator, match_bytes ? match_bytes : 1, _Alignof(size_t),
                        (void **)&matches) != LITRYN_OK)
    {
        litryn_deallocate(t->allocator, work, scratch ? scratch : 1, _Alignof(section_unit));
        wire_free(t);
        return false;
    }
    memset(matches, 0, match_bytes);
    section_unit *units = (section_unit *)(void *)work;
    size_t *index = (size_t *)(void *)(work + slots * sizeof(section_unit));
    size_t *offset = index + slots;
    size_t *lengths = offset + slots;
    bool failed = false;
    sections_cursor cursor = {0};
    for (unsigned kind = 1; kind < SECTION_KINDS && !failed; ++kind)
    {
        const size_t n = directory_units(directory, entries, kind, index, offset, lengths);
        const size_t m = directory_units(t->directory, old_entries, kind, index + entries,
                                         offset + entries, lengths + entries);
        if (kind == 3)
        {
            /* Snapshot units: compared with the kept ones. */
            size_t at = 0;
            for (size_t i = 0; i < n; ++i)
            {
                const unsigned char *unit = sections_at(v, &cursor, offset[i], lengths[i]);
                if (!unit)
                {
                    failed = true;
                    break;
                }
                units[i] = (section_unit){unit, lengths[i], index[i]};
            }
            if (failed)
            {
                break;
            }
            for (size_t i = 0; i < m; ++i)
            {
                units[entries + i] =
                    (section_unit){t->snapshots + at, lengths[entries + i], index[entries + i]};
                at += lengths[entries + i];
            }
            section_align(t->allocator, units, n, units + entries, m, matches);
            continue;
        }
        /* Paint and packed packet units: what the publication proved equal, by the previous
         * unit's ordinal within its kind. */
        for (size_t i = 0; mapped && i < n; ++i)
        {
            const size_t o = snapshot->unit_reuse[index[i]];
            if (!o || o > m || lengths[i] != lengths[entries + o - 1])
            {
                continue;
            }
            const size_t old = entries + o - 1;
            const unsigned char *unit = sections_at(v, &cursor, offset[i], lengths[i]);
            if (!unit || (t->verify && (!t->last || offset[old] > t->last_length ||
                                        lengths[i] > t->last_length - offset[old] ||
                                        memcmp(unit, t->last + offset[old], lengths[i]))))
            {
                ++t->verify_failures;
                failed = true;
                break;
            }
            matches[index[i]] = index[old] + 1;
        }
    }
    size_t written = SECTION_HEADER;
    if (!failed)
    {
        unsigned char *out = t->wire;
        cursor = (sections_cursor){0};
        memcpy(out, "LITRYNR1", 8);
        memcpy(out + 8, v->buffer + 8, SECTION_HEADER - 8);
        size_t at = SECTION_HEADER;
        for (size_t i = 0; i < entries; ++i)
        {
            const size_t size = (size_t)be64(directory + i * 16 + 8);
            if (!matches[i])
            {
                if (!sections_at(v, &cursor, at, size))
                {
                    failed = true;
                    break;
                }
                written += size;
            }
            at += size;
        }
        for (size_t i = 0; !failed && i < entries; ++i)
        {
            unsigned char *entry = out + SECTION_HEADER + i * 16;
            memcpy(entry, directory + i * 16, 16);
            litryn_u64 reference = matches[i];
            for (unsigned k = 6; k > 0; --k)
            {
                entry[k - 1] = (unsigned char)(reference & 255u);
                reference >>= 8;
            }
        }
    }
    litryn_deallocate(t->allocator, work, scratch ? scratch : 1, _Alignof(section_unit));
    if (failed)
    {
        litryn_deallocate(t->allocator, matches, match_bytes ? match_bytes : 1, _Alignof(size_t));
        wire_free(t);
        return false;
    }
    t->matches = matches;
    t->match_count = entries;
    t->wire_length = written + entries * 16;
    return true;
}

/* The wire section_wire prepared: its header, each literal unit's bytes in order (consecutive
 * ones in one write where they lie together) and its directory. */
static bool wire_write(const litryn_editor_section_transport *t, const sections_view *v,
                       litryn_editor_write_fn write, void *user)
{
    const unsigned char *directory = t->wire + SECTION_HEADER;
    if (!write(user, t->wire, SECTION_HEADER))
    {
        return false;
    }
    sections_cursor cursor = {0};
    const unsigned char *run = NULL;
    size_t run_length = 0;
    size_t at = SECTION_HEADER;
    for (size_t i = 0; i < t->match_count; ++i)
    {
        const size_t size = (size_t)be64(directory + i * 16 + 8);
        if (!t->matches[i] && size)
        {
            const unsigned char *unit = sections_at(v, &cursor, at, size);
            if (!unit)
            {
                return false;
            }
            if (run && unit == run + run_length)
            {
                run_length += size;
            }
            else
            {
                if (run_length && !write(user, run, run_length))
                {
                    return false;
                }
                run = unit;
                run_length = size;
            }
        }
        at += size;
    }
    return (!run_length || write(user, run, run_length)) &&
           write(user, directory, t->match_count * 16);
}

/* Keeps what the next response refers to: the directory, the snapshot units and generation of
 * the sections the host now holds, and with verify the whole sections. Failure holds nothing,
 * so the next response is sent whole. */
static void section_hold(litryn_editor_section_transport *t, const sections_view *v,
                         litryn_u64 generation)
{
    held_free(t);
    const size_t length = v->length;
    size_t content;
    size_t entries;
    const unsigned char *directory;
    section_parts(v, &content, &directory, &entries);
    size_t snapshot_bytes = 0;
    size_t at = SECTION_HEADER;
    for (size_t i = 0; i < entries; ++i)
    {
        const size_t size = (size_t)be64(directory + i * 16 + 8);
        snapshot_bytes += directory[i * 16 + 7] == 3 ? size : 0;
        at += size;
    }
    void *d = NULL;
    void *u = NULL;
    void *l = NULL;
    if (litryn_allocate(t->allocator, entries ? entries * 16 : 1, 1, &d) != LITRYN_OK ||
        litryn_allocate(t->allocator, snapshot_bytes ? snapshot_bytes : 1, 1, &u) != LITRYN_OK ||
        (t->verify && litryn_allocate(t->allocator, length, 1, &l) != LITRYN_OK))
    {
        litryn_deallocate(t->allocator, d, entries ? entries * 16 : 1, 1);
        litryn_deallocate(t->allocator, u, snapshot_bytes ? snapshot_bytes : 1, 1);
        return;
    }
    memcpy(d, directory, entries * 16);
    unsigned char *snapshots = u;
    size_t written = 0;
    sections_cursor cursor = {0};
    at = SECTION_HEADER;
    for (size_t i = 0; i < entries; ++i)
    {
        const size_t size = (size_t)be64(directory + i * 16 + 8);
        if (directory[i * 16 + 7] == 3)
        {
            const unsigned char *unit = sections_at(v, &cursor, at, size);
            if (!unit)
            {
                litryn_deallocate(t->allocator, d, entries ? entries * 16 : 1, 1);
                litryn_deallocate(t->allocator, u, snapshot_bytes ? snapshot_bytes : 1, 1);
                litryn_deallocate(t->allocator, l, length, 1);
                return;
            }
            memcpy(snapshots + written, unit, size);
            written += size;
        }
        at += size;
    }
    if (l)
    {
        sections_copy(v, l);
        t->last = l;
        t->last_length = length;
    }
    t->directory = d;
    t->directory_length = entries ? entries * 16 : 1;
    t->snapshots = u;
    t->snapshots_length = snapshot_bytes ? snapshot_bytes : 1;
    t->generation = generation;
    t->held = true;
}

/* The preflight header, then each story's flags in bounded chunks. */
static bool preflight_write(const litryn_native_preflight *preflight, const unsigned char *header,
                            size_t length, litryn_editor_write_fn write, void *user)
{
    if (!length)
    {
        return true;
    }
    if (!write(user, header, LITRYN_APP_RECORD_PREFLIGHT_HEADER))
    {
        return false;
    }
    unsigned char chunk[64 * LITRYN_APP_RECORD_PREFLIGHT_STORY];
    for (size_t i = 0; i < preflight->stories;)
    {
        size_t n = 0;
        for (; i < preflight->stories && n < 64; ++i, ++n)
        {
            encode(chunk + n * LITRYN_APP_RECORD_PREFLIGHT_STORY, 8, preflight->flags[i]);
        }
        if (!write(user, chunk, n * LITRYN_APP_RECORD_PREFLIGHT_STORY))
        {
            return false;
        }
    }
    return true;
}

/* The problem records, 24 bytes each, in windows of the session's list. */
static bool write_problems(const litryn_editor_session *s, const litryn_live_report *report,
                           size_t count, litryn_editor_write_fn write, void *user)
{
    litryn_editor_problem problems[64];
    unsigned char bytes[64 * 24];
    for (size_t at = 0; at < count;)
    {
        const size_t got = litryn_editor_session_problems_from(s, report, at, problems, 64);
        if (!got || got > count - at)
        {
            return false;
        }
        for (size_t i = 0; i < got; ++i)
        {
            encode(bytes + i * 24, 8, problems[i].code);
            encode(bytes + i * 24 + 8, 8, problems[i].from);
            encode(bytes + i * 24 + 16, 8, problems[i].to);
        }
        if (!write(user, bytes, got * 24))
        {
            return false;
        }
        at += got;
    }
    return true;
}

static bool write_response(litryn_editor_session *s, litryn_u64 operation, litryn_u64 document,
                           litryn_result result, const litryn_editor_receipt *receipt,
                           const litryn_live_report *report, bool paint, size_t live_bytes,
                           size_t peak_bytes, const void *clipboard, size_t clipboard_length,
                           const litryn_live_resource *resource, const litryn_vector *facts,
                           const litryn_native_preflight *preflight, const litryn_vector *proof,
                           const litryn_publishing_report *graph,
                           const litryn_publishing_view *view,
                           litryn_editor_section_transport *transport, litryn_editor_write_fn write,
                           void *user)
{
    const litryn_live_state state = litryn_editor_session_state(s);
    const litryn_editor_checkpoint_info checkpoints = litryn_editor_session_checkpoints(s);
    const litryn_source_history_info history = litryn_editor_session_history(s);
    const litryn_source_projection_info projection = litryn_editor_session_projection(s);
    size_t source_length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &source_length);
    litryn_live_snapshot snapshot = {0};
    if (paint && litryn_editor_session_snapshot(s, &snapshot) != LITRYN_OK)
    {
        snapshot = (litryn_live_snapshot){0};
    }
    const sections_view complete = {.buffer = snapshot.html,
                                    .buffer_length = snapshot.html_length,
                                    .length = snapshot.piece_count ? snapshot.sections_length
                                                                   : snapshot.html_length,
                                    .pieces = snapshot.pieces,
                                    .piece_count = snapshot.piece_count};
    const litryn_u64 sections_generation = snapshot.sections_generation;
    /* Sections go out as the wire's literal units, or whole from the buffer and the retained
     * units it refers to: neither is copied into one buffer first. */
    bool wired = false;
    bool pieced = false;
    if (transport && complete.length && section_wire(transport, &complete, &snapshot))
    {
        wired = true;
        snapshot.html_length = transport->wire_length;
    }
    else if (complete.piece_count)
    {
        if (!transport)
        {
            return false;
        }
        pieced = true;
        snapshot.html_length = complete.length;
    }
    /* The verify control found a reference whose bytes differ: nothing is sent. */
    if (transport && transport->verify_failures)
    {
        return false;
    }
    if (snapshot.revision != state.revision)
    {
        wired = pieced = false;
        snapshot = (litryn_live_snapshot){0};
    }
    /* Every problem, read in windows (ROADMAP D11): counted here, written in order below. */
    litryn_editor_problem problems[64];
    size_t problem_count = 0;
    for (size_t got = 64; got == 64; problem_count += got)
    {
        got = litryn_editor_session_problems_from(s, report, problem_count, problems, 64);
    }
    const size_t diagnostic = report->document.runtime.diagnostic_length;
    if (diagnostic > sizeof(report->document.diagnostic))
    {
        return false;
    }
    litryn_editor_composition_state composition = {0};
    if (result == LITRYN_OK && receipt->composition &&
        (operation == LITRYN_APP_OP_PARAGRAPH_SETTINGS ||
         operation == LITRYN_APP_OP_STYLE_SETTINGS))
    {
        composition = *receipt->composition;
    }
    if (operation == LITRYN_APP_OP_COMPOSITION_STATE && result == LITRYN_OK)
    {
        result = litryn_editor_session_composition(s, state.revision, &composition);
    }
    const size_t graph_length =
        graph ? LITRYN_APP_RECORD_PUBLISHING_HEADER +
                    view->page_count * LITRYN_APP_RECORD_PUBLISHING_PAGE +
                    view->source_story_count * LITRYN_APP_RECORD_PUBLISHING_STORY +
                    (view->source_frame_count + generated_frames(view)) *
                        LITRYN_APP_RECORD_PUBLISHING_FRAME +
                    view->sequence_count * LITRYN_APP_RECORD_PUBLISHING_FLOW +
                    view->style_count * LITRYN_APP_RECORD_PUBLISHING_STYLE +
                    view->furniture_count * LITRYN_APP_RECORD_PUBLISHING_FURNITURE +
                    view->instance_count * LITRYN_APP_RECORD_PUBLISHING_INSTANCE +
                    placed_rows(view, true) * LITRYN_APP_RECORD_PUBLISHING_GRAPHIC +
                    placed_rows(view, false) * LITRYN_APP_RECORD_PUBLISHING_IMAGE +
                    view->owner_count * LITRYN_APP_RECORD_PUBLISHING_OWNER +
                    view->node_count * LITRYN_APP_RECORD_PUBLISHING_NODE +
                    view->layer_count * LITRYN_APP_RECORD_PUBLISHING_LAYER +
                    named_shapes(view) * LITRYN_APP_RECORD_PUBLISHING_SHAPE +
                    view->font_count * LITRYN_APP_RECORD_PUBLISHING_FONT +
                    view->value_count * LITRYN_APP_RECORD_PUBLISHING_VALUE +
                    view->value_binding_count * LITRYN_APP_RECORD_PUBLISHING_BINDING +
                    (graph->outcome == LITRYN_PUBLISHING_READY ? identity_bytes(view) : 0)
              : 0;
    /* Graph queries share the existing artifact budget, never a larger frame. */
    if (graph_length > SIZE_MAX - snapshot.html_length ||
        clipboard_length > SIZE_MAX - snapshot.html_length - graph_length ||
        (!clipboard && clipboard_length) ||
        (clipboard_length && (operation != LITRYN_APP_OP_EXTRACT_TEXT || result != LITRYN_OK)))
    {
        return false;
    }
    const size_t resource_length = resource ? 32 + resource->length : 0;
    if ((resource && (!resource->bytes || !resource->length ||
                      operation != LITRYN_APP_OP_LIBRARY_GET || result != LITRYN_OK)) ||
        resource_length > SIZE_MAX - snapshot.html_length - graph_length - clipboard_length)
    {
        return false;
    }
    /* JSON queries answer through the same query-payload vector, on their own wire field. */
    const bool schema = operation == LITRYN_APP_OP_COMMAND_SCHEMA ||
                        operation == LITRYN_APP_OP_OUTLINE || operation == LITRYN_APP_OP_EXPLAIN ||
                        operation == LITRYN_APP_OP_LIBRARY_STATE;
    const size_t schema_length = schema && facts ? facts->length : 0;
    const size_t facts_length = !schema && facts ? facts->length : 0;
    if ((facts && !schema &&
         (!facts->data || facts_length < 56 || facts->element_size != 1 ||
          operation != LITRYN_APP_OP_LAYOUT_FACTS || result != LITRYN_OK ||
          memcmp(facts->data, "LTF1LE\0", 8))) ||
        (!facts && operation == LITRYN_APP_OP_LAYOUT_FACTS && result == LITRYN_OK) ||
        (schema && result == LITRYN_OK &&
         (!facts || !facts->data || !schema_length || facts->element_size != 1)) ||
        (schema && facts && result != LITRYN_OK) || facts_length > SIZE_MAX - schema_length ||
        facts_length + schema_length >
            SIZE_MAX - snapshot.html_length - graph_length - clipboard_length - resource_length)
    {
        return false;
    }
    /* The header here; each story's record is written as the response is (preflight_write). */
    unsigned char preflight_bytes[LITRYN_APP_RECORD_PREFLIGHT_HEADER] = {0};
    size_t preflight_length = 0;
    if (preflight)
    {
        if (operation != LITRYN_APP_OP_PREFLIGHT || result != LITRYN_OK ||
            preflight->pages > LITRYN_PUBLISHING_PAGE_NUMBERS ||
            (preflight->stories && !preflight->flags) ||
            preflight->stories >
                (SIZE_MAX - LITRYN_APP_RECORD_PREFLIGHT_HEADER) / LITRYN_APP_RECORD_PREFLIGHT_STORY)
        {
            return false;
        }
        size_t blocked = 0;
        for (size_t i = 0; i < preflight->stories; ++i)
        {
            const unsigned flags = preflight->flags[i];
            if (flags & ~15u)
            {
                return false;
            }
            blocked += flags != 0;
        }
        if (blocked != preflight->blocked)
        {
            return false;
        }
        encode(preflight_bytes, 8, 1);
        encode(preflight_bytes + 8, 8, preflight->pages);
        encode(preflight_bytes + 16, 8, preflight->stories);
        encode(preflight_bytes + 24, 8, blocked);
        preflight_length = LITRYN_APP_RECORD_PREFLIGHT_HEADER +
                           preflight->stories * LITRYN_APP_RECORD_PREFLIGHT_STORY;
    }
    else if (operation == LITRYN_APP_OP_PREFLIGHT && result == LITRYN_OK)
    {
        return false;
    }
    const bool proof_operation = operation == LITRYN_APP_OP_PROOF_PDF ||
                                 operation == LITRYN_APP_OP_PROOF_SVG ||
                                 operation == LITRYN_APP_OP_PROOF_PDFX;
    const size_t proof_length = proof ? proof->length : 0;
    /* PDF/X-4 answers with its file, its file after its warnings, or its refusal
     * (litryn_editor_session_proof_pdfx). */
    const unsigned char *head = proof && proof->data ? proof->data : NULL;
    /* The warning count is read only from a PDF/X-4 warnings answer, after its 8-byte tag. */
    const litryn_u64 warned = operation == LITRYN_APP_OP_PROOF_PDFX && head && proof_length >= 16 &&
                                      !memcmp(head, "LTXW1\0\0\0", 8)
                                  ? be64(head + 8)
                                  : 0;
    const bool proof_known =
        head && proof_length >= 8 &&
        (operation == LITRYN_APP_OP_PROOF_PDFX
             ? !memcmp(head, "%PDF-1.6", 8) ||
                   (!memcmp(head, "LTXR1\0\0\0", 8) && (proof_length - 8) % 24 == 0) ||
                   (!memcmp(head, "LTXW1\0\0\0", 8) && warned >= 1 && warned <= 64 &&
                    proof_length >= 24 + warned * 32 &&
                    !memcmp(head + 16 + warned * 32, "%PDF-1.6", 8))
             : !memcmp(head, operation == LITRYN_APP_OP_PROOF_PDF ? "%PDF-1.7" : "<svg xml", 8));
    if ((proof &&
         (!proof_operation || result != LITRYN_OK || proof->element_size != 1 || !proof_known)) ||
        (!proof && proof_operation && result == LITRYN_OK) ||
        preflight_length > SIZE_MAX - snapshot.html_length - graph_length - clipboard_length -
                               resource_length - facts_length ||
        proof_length > SIZE_MAX - snapshot.html_length - graph_length - clipboard_length -
                           resource_length - facts_length - preflight_length)
    {
        return false;
    }
    /* The frame's length is four bytes: a representation width, not a budget (ROADMAP D11). Every
     * part is checked against what remains, so the sum cannot wrap. */
    const size_t parts[] = {preflight_length,
                            proof_length,
                            facts_length,
                            schema_length,
                            resource_length,
                            clipboard_length,
                            graph_length,
                            LITRYN_APP_RESPONSE_HEADER,
                            source_length,
                            projection.text_bytes,
                            snapshot.html_length,
                            diagnostic,
                            problem_count * 24,
                            composition.language.length,
                            report->line_usage_count * 88};
    size_t total = 0;
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); ++i)
    {
        if (parts[i] > UINT32_MAX - total)
        {
            return false;
        }
        total += parts[i];
    }
    unsigned char header[LITRYN_APP_RESPONSE_HEADER + 4] = {0};
    encode(header, 4, total);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_PUBLISHING_LENGTH * 8, 8, graph_length);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_CLIPBOARD_LENGTH * 8, 8, clipboard_length);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_FILES_GENERATION * 8, 8,
           litryn_editor_session_files_generation(s));
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_RESOURCE_LENGTH * 8, 8, resource_length);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_FACTS_LENGTH * 8, 8, facts_length);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_SCHEMA_LENGTH * 8, 8, schema_length);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_PREFLIGHT_LENGTH * 8, 8, preflight_length);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_PROOF_LENGTH * 8, 8, proof_length);
    /* Automatic continuation outcome of the publication this response reports. */
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_FLOW_OUTCOME * 8, 8, report->flow_outcome);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_FLOW_FAILED * 8, 8,
           report->flow_failed == SIZE_MAX ? UINT64_MAX : report->flow_failed);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_FLOW_PASSES * 8, 8, report->flow_passes);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_FLOW_UNPLACED * 8, 8, report->flow_unplaced);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_TREE_REFUSAL * 8, 8, receipt->tree_refusal);
    /* An Open with files names the file it refused, one-based; zero otherwise. */
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_REFUSED_FILE * 8, 8, receipt->refused_file);
    /* A refused visual edit's named reason (protocol 95): 1, across a table cell's edge. */
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_EDIT_REFUSAL * 8, 8, receipt->edit_refusal);
    /* A refused image file's problem (protocol 120): 3000 and its hint, zero otherwise. */
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_IMAGE_REFUSAL * 8, 8, receipt->image_refusal);
    /* Fit and Extend: outcome, added pages and compositions run, one byte each. */
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_FIT_RESULT * 8, 8,
           (litryn_u64)receipt->fit_outcome | (litryn_u64)receipt->fit_added << 8 |
               (litryn_u64)receipt->fit_probes << 16);
    const litryn_u64 scope[] = {composition.paragraphs, composition.mixed, composition.scope_mixed,
                                composition.style, composition.style_mixed};
    for (size_t i = 0; i < 5; ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_SCOPE_PARAGRAPHS + i) * 8, 8, scope[i]);
    }
    for (size_t i = 0; i < LITRYN_COMPOSITION_FIELD_COUNT; ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_SCOPE_FIELD_0 + i) * 8, 8, composition.scopes[i]);
    }
    const litryn_composition_spec *cp = &composition.spec;
    const litryn_u64 fields[] = {
        [LITRYN_APP_FIELD_VERSION] = LITRYN_APP_VERSION,
        [LITRYN_APP_FIELD_OPERATION] = operation,
        [LITRYN_APP_FIELD_DOCUMENT] = document,
        [LITRYN_APP_FIELD_SEQUENCE] = receipt->sequence,
        [LITRYN_APP_FIELD_REVISION] = state.revision,
        [LITRYN_APP_FIELD_STATUS] = result,
        [LITRYN_APP_FIELD_COMMITTED] = receipt->update.committed,
        [LITRYN_APP_FIELD_DERIVED_STATUS] = receipt->update.derived_status,
        [LITRYN_APP_FIELD_CONTENT] = history.content,
        [LITRYN_APP_FIELD_CURSOR] = history.cursor,
        [LITRYN_APP_FIELD_STEPS] = history.steps,
        [LITRYN_APP_FIELD_TRUNCATED] = history.truncated,
        [LITRYN_APP_FIELD_HIGH_WATER] = litryn_editor_session_sequence(s),
        [LITRYN_APP_FIELD_UNITS] = projection.utf16_length,
        [LITRYN_APP_FIELD_EOL] = litryn_editor_session_eol(s),
        [LITRYN_APP_FIELD_BOM] = projection.bom,
        [LITRYN_APP_FIELD_SOURCE_LENGTH] = source_length,
        [LITRYN_APP_FIELD_PROJECTION_LENGTH] = projection.text_bytes,
        [LITRYN_APP_FIELD_PAINT_LENGTH] = snapshot.html_length,
        [LITRYN_APP_FIELD_PHASE] = report->phase,
        [LITRYN_APP_FIELD_RENDER_STATUS] = report->status,
        [LITRYN_APP_FIELD_ATTEMPT] = report->attempt,
        [LITRYN_APP_FIELD_PUBLICATION] = report->publication,
        [LITRYN_APP_FIELD_GENERATION] = report->generation,
        [LITRYN_APP_FIELD_ORIGIN_START] = report->native_origin_start,
        [LITRYN_APP_FIELD_ORIGIN_LENGTH] = report->native_origin_length,
        /* 1 is an explicit grant; 2 means nothing here can execute. */
        [LITRYN_APP_FIELD_TRUSTED] = litryn_editor_session_trusted(s)      ? 1u
                                     : litryn_editor_session_authorized(s) ? 2u
                                                                           : 0u,
        [LITRYN_APP_FIELD_ACK_REVISION] = receipt->update.revision,
        [LITRYN_APP_FIELD_ACK_CONTENT] = receipt->content,
        [LITRYN_APP_FIELD_REPLAYED] = receipt->replayed,
        [LITRYN_APP_FIELD_LIVE_BYTES] = live_bytes,
        [LITRYN_APP_FIELD_PEAK_BYTES] = peak_bytes,
        [LITRYN_APP_FIELD_DIAGNOSTIC_LENGTH] = diagnostic,
        [LITRYN_APP_FIELD_DOCUMENT_OUTCOME] = report->document.outcome,
        [LITRYN_APP_FIELD_FORMAT_STATE] = receipt->format.state,
        [LITRYN_APP_FIELD_FORMAT_FLAGS] =
            (receipt->format.set_on ? 1u : 0u) | (receipt->format.set_off ? 2u : 0u),
        [LITRYN_APP_FIELD_FORMAT_REASON] = receipt->format.reason,
        [LITRYN_APP_FIELD_SELECTION_FROM] = receipt->selection_from,
        [LITRYN_APP_FIELD_SELECTION_TO] = receipt->selection_to,
        [LITRYN_APP_FIELD_HAS_SELECTION] = receipt->has_selection,
        [LITRYN_APP_FIELD_SNAPSHOT] = receipt->snapshot,
        [LITRYN_APP_FIELD_SAVED] = checkpoints.saved,
        [LITRYN_APP_FIELD_EXPORTED] = checkpoints.exported,
        [LITRYN_APP_FIELD_SAVED_REVISION] = checkpoints.saved_revision,
        [LITRYN_APP_FIELD_EXPORTED_REVISION] = checkpoints.exported_revision,
        [LITRYN_APP_FIELD_CHECKPOINT_BYTES] = checkpoints.storage_bytes,
        [LITRYN_APP_FIELD_PROBLEM_COUNT] = problem_count,
        [LITRYN_APP_FIELD_REVEAL_EPOCH] = receipt->reveal.epoch,
        [LITRYN_APP_FIELD_REVEAL_GENERATION] = receipt->reveal.generation,
        [LITRYN_APP_FIELD_REVEAL_REVISION] = receipt->reveal.revision,
        [LITRYN_APP_FIELD_REVEAL_ATTEMPT] = receipt->reveal.attempt,
        [LITRYN_APP_FIELD_REVEAL_PUBLICATION] = receipt->reveal.publication,
        [LITRYN_APP_FIELD_REVEAL_EVALUATION] = receipt->reveal.evaluation,
        [LITRYN_APP_FIELD_REVEAL_RESOURCES] = receipt->reveal.resources,
        [LITRYN_APP_FIELD_REVEAL_TARGET] = receipt->reveal.target,
        [LITRYN_APP_FIELD_REVEAL_ANCHOR] = receipt->reveal.anchor,
        [LITRYN_APP_FIELD_REVEAL_FOCUS] = receipt->reveal.focus,
        [LITRYN_APP_FIELD_PATCH_FROM] = receipt->patch.from,
        [LITRYN_APP_FIELD_PATCH_TO] = receipt->patch.to,
        [LITRYN_APP_FIELD_PATCH_INSERTED] = receipt->patch.inserted,
        [LITRYN_APP_FIELD_PATCH_VISITS] = receipt->patch.visited_bytes};
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i)
    {
        encode(header + 4 + i * 8, 8, fields[i]);
    }
    const litryn_u64 settings[] = {
        cp->present, cp->objective, cp->optimized,
        /* 0 start, 1 justify, 2 center, 3 end. */
        cp->justify     ? 1u
        : cp->placement ? cp->placement + 1u
                        : 0u,
        cp->hyphenation,
        /* Each range's min, desired and max as absolute signed parts, two's complement. */
        (litryn_u64)(litryn_i64)cp->word_spacing[0], (litryn_u64)(litryn_i64)cp->word_spacing[1],
        (litryn_u64)(litryn_i64)cp->word_spacing[2], (litryn_u64)(litryn_i64)cp->glyph_scaling[0],
        (litryn_u64)(litryn_i64)cp->glyph_scaling[1], (litryn_u64)(litryn_i64)cp->glyph_scaling[2],
        (litryn_u64)(litryn_i64)cp->letter_spacing[0],
        (litryn_u64)(litryn_i64)cp->letter_spacing[1],
        (litryn_u64)(litryn_i64)cp->letter_spacing[2], 0u, cp->protrusion, composition.outcome,
        composition.specified, composition.revealable,
#ifdef LITRYN_TEXT_LIANG
        7};
#elif defined(LITRYN_TEXT_OPTIMIZER)
        3};
#else
        1};
#endif
    for (size_t i = 0; i < sizeof(settings) / sizeof(*settings); ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_COMPOSITION_PRESENT + i) * 8, 8, settings[i]);
    }
    for (size_t i = 0; i < LITRYN_COMPOSITION_FIELD_COUNT; ++i)
    {
        /* Origins 16 and later follow the first sixteen's words elsewhere in the header. */
        const size_t field = i < 16 ? LITRYN_APP_FIELD_COMPOSITION_ORIGIN_0_FROM + 2 * i
                                    : LITRYN_APP_FIELD_COMPOSITION_ORIGIN_16_FROM + 2 * (i - 16);
        encode(header + 4 + field * 8, 8, composition.from[i]);
        encode(header + 4 + (field + 1) * 8, 8, composition.to[i]);
    }
    for (size_t i = 0; i < sizeof(cp->scoring) / sizeof(*cp->scoring); ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_COMPOSITION_SCORE_0 + i) * 8, 8, cp->scoring[i]);
    }
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_SELECTED_LINES * 8, 8, report->selected_lines);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_ADJUSTED_SPACES * 8, 8, report->adjusted_spaces);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_COMPOSITION_CONFIGURED * 8, 8,
           report->composition_configured);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_COMPOSITION_UNAVAILABLE * 8, 8,
           report->composition_unavailable);
    const litryn_u64 optimizer[] = {report->optimized, report->optimizer_states,
                                    report->optimizer_edges, report->optimizer_certified,
                                    report->optimizer_exact};
    for (size_t i = 0; i < sizeof(optimizer) / sizeof(*optimizer); ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_OPTIMIZED + i) * 8, 8, optimizer[i]);
    }
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_SEARCH_EXHAUSTED * 8, 8, report->search_exhausted);
    for (size_t i = 0; i < 4; ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_SEARCH_USED_0 + i) * 8, 8, report->search_used[i]);
    }
    const litryn_u64 language_fields[] = {composition.language.present,
                                          composition.language.outcome,
                                          composition.language.length,
                                          composition.language_revealable,
                                          composition.language_from,
                                          composition.language_to,
                                          report->automatic_candidates,
                                          report->automatic_breaks,
                                          report->unavailable_language_spans,
                                          report->expanded_fragments,
                                          report->tracked_pairs,
                                          report->optical_edges,
                                          report->overfull_lines,
                                          report->line_usage_count,
                                          report->total_shaper_calls,
                                          report->outline_calls,
                                          report->provider_calls};
    for (size_t i = 0; i < sizeof(language_fields) / sizeof(*language_fields); ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_LANGUAGE_PRESENT + i) * 8, 8, language_fields[i]);
    }
    for (size_t i = 0; i < 10; ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_CPU_US_0 + i) * 8, 8, report->cpu_us[i]);
    }
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_COMMAND_CPU_US * 8, 8, report->command_cpu_us);
    for (size_t i = 0; i < 22; ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_FITTING_INDEX_CLUSTERS + i) * 8, 8,
               report->search_details[i]);
    }
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_PACKET_BYTES * 8, 8, report->packet_bytes);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_SVG_BYTES * 8, 8, report->svg_bytes);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_TOTAL_OVERFLOW * 8, 8, report->total_overflow);
    unsigned char line_bytes[LITRYN_COMPOSITION_DIAGNOSTIC_LINES * 88];
    if (report->line_usage_count > LITRYN_COMPOSITION_DIAGNOSTIC_LINES)
    {
        return false;
    }
    for (size_t i = 0; i < report->line_usage_count; ++i)
    {
        const litryn_composition_line_usage *line = &report->line_usage[i];
        const litryn_u64 line_words[] = {line->line,
                                         line->page,
                                         (litryn_u64)line->body,
                                         (litryn_u64)line->target,
                                         (litryn_u64)line->logical,
                                         (litryn_u64)line->optical,
                                         (litryn_u64)line->residual,
                                         (litryn_u64)line->origin,
                                         (litryn_u64)line->left,
                                         (litryn_u64)line->right,
                                         line->flags};
        for (size_t j = 0; j < 11; ++j)
        {
            encode(line_bytes + i * 88 + j * 8, 8, line_words[j]);
        }
    }
    const bool sent = write(user, header, sizeof(header)) && write(user, source, source_length) &&
                      write(user, projection.text, projection.text_bytes) &&
                      (wired    ? wire_write(transport, &complete, write, user)
                       : pieced ? sections_stream(&complete, write, user)
                                : write(user, snapshot.html, snapshot.html_length)) &&
                      write(user, report->document.diagnostic, diagnostic) &&
                      write_problems(s, report, problem_count, write, user) &&
                      write(user, composition.language.text, composition.language.length) &&
                      write(user, line_bytes, report->line_usage_count * 88) &&
                      (!graph || write_publishing(graph, view, write, user)) &&
                      write(user, clipboard, clipboard_length) &&
                      (!resource || (write(user, resource->digest, sizeof(resource->digest)) &&
                                     write(user, resource->bytes, resource->length))) &&
                      (!facts || write(user, facts->data, facts_length + schema_length)) &&
                      preflight_write(preflight, preflight_bytes, preflight_length, write, user) &&
                      (!proof || write(user, proof->data, proof_length));
    /* The host now holds exactly these sections. An empty record sends the next one whole. */
    if (transport)
    {
        wire_free(transport);
    }
    if (sent && transport && complete.length)
    {
        section_hold(transport, &complete, sections_generation);
    }
    return sent;
}

bool litryn_editor_write_sections_response(
    litryn_editor_session *session, litryn_u64 operation, litryn_u64 document, litryn_result result,
    const litryn_editor_receipt *receipt, const litryn_live_report *report, bool paint,
    size_t live_bytes, size_t peak_bytes, const void *clipboard, size_t clipboard_length,
    const litryn_live_resource *resource, const litryn_vector *facts,
    const litryn_native_preflight *preflight, const litryn_vector *proof,
    litryn_editor_section_transport *transport, litryn_editor_write_fn write, void *user)
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view view = {0};
    const bool query = operation == LITRYN_APP_OP_PUBLISHING_STATE && result == LITRYN_OK;
    if (query)
    {
        result = litryn_editor_session_publishing(
            session, litryn_editor_session_state(session).revision, &graph);
        if (result == LITRYN_OK && graph.outcome == LITRYN_PUBLISHING_READY)
        {
            result = litryn_publishing_get(graph.result, &view);
        }
    }
    const bool sections = transport && paint && operation == LITRYN_APP_OP_PREPARE_SECTIONS;
    const bool sent =
        write_response(session, operation, document, result, receipt, report, paint, live_bytes,
                       peak_bytes, clipboard, clipboard_length, resource, facts, preflight, proof,
                       query && result == LITRYN_OK ? &graph : NULL, &view,
                       sections ? transport : NULL, write, user);
    litryn_publishing_destroy(graph.result);
    return sent;
}

bool litryn_editor_write_response(litryn_editor_session *session, litryn_u64 operation,
                                  litryn_u64 document, litryn_result result,
                                  const litryn_editor_receipt *receipt,
                                  const litryn_live_report *report, bool paint, size_t live_bytes,
                                  size_t peak_bytes, const void *clipboard, size_t clipboard_length,
                                  const litryn_live_resource *resource, const litryn_vector *facts,
                                  const litryn_native_preflight *preflight,
                                  const litryn_vector *proof, litryn_editor_write_fn write,
                                  void *user)
{
    return litryn_editor_write_sections_response(
        session, operation, document, result, receipt, report, paint, live_bytes, peak_bytes,
        clipboard, clipboard_length, resource, facts, preflight, proof, NULL, write, user);
}
