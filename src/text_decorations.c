#include "text_decorations.h"
#include "quantity.h"
#include "typesetting_digits.h"

/* By litryn_text_rule_kind. */
static const litryn_u32 kinds[LITRYN_RUN_DECORATIONS] = {
    LITRYN_TYPOGRAPHY_STRIKE, LITRYN_TYPOGRAPHY_UNDERLINE, LITRYN_TYPOGRAPHY_OVERLINE};

litryn_result litryn_text_decorations_init(litryn_text_decorations *d, litryn_allocator a,
                                           const litryn_text_itemization_view *items,
                                           const litryn_typesetting_result *shaped)
{
    *d = (litryn_text_decorations){.text = items, .paragraph = SIZE_MAX, .shifted = SIZE_MAX};
    litryn_result s = litryn_typesetting_get(shaped, &d->shaped);
    const litryn_typography_summary all = litryn_typography_summary_of(items->typography);
    d->drawn = (all.decorations & (kinds[0] | kinds[1] | kinds[2])) || all.colored || all.stroked ||
               d->shaped.has_caps || d->shaped.has_first_lines;
    s = s == LITRYN_OK ? litryn_vector_init(&d->colors, a, sizeof(litryn_text_display_color),
                                            _Alignof(litryn_text_display_color))
                       : s;
    s = s == LITRYN_OK ? litryn_vector_init(&d->strokes, a, sizeof(litryn_text_display_line),
                                            _Alignof(litryn_text_display_line))
                       : s;
    s = s == LITRYN_OK ? litryn_vector_init(&d->digits, a, sizeof(litryn_run_digit),
                                            _Alignof(litryn_run_digit))
                       : s;
    s = s == LITRYN_OK ? litryn_vector_init(&d->shifts, a, sizeof(litryn_run_shift),
                                            _Alignof(litryn_run_shift))
                       : s;
    s = s == LITRYN_OK ? litryn_vector_init(&d->marked, a, sizeof(litryn_run_digit),
                                            _Alignof(litryn_run_digit))
                       : s;
    s = s == LITRYN_OK ? litryn_vector_init(&d->held, a, 1, 1) : s;
    for (size_t k = 0; s == LITRYN_OK && k < LITRYN_RUN_DECORATIONS; ++k)
    {
        s = litryn_vector_init(&d->pieces[k], a, sizeof(litryn_text_span),
                               _Alignof(litryn_text_span));
        s = s == LITRYN_OK ? litryn_vector_init(&d->lines[k], a, sizeof(litryn_text_display_line),
                                                _Alignof(litryn_text_display_line))
                           : s;
    }
    return s;
}

void litryn_text_decorations_destroy(litryn_text_decorations *d)
{
    litryn_vector_destroy(&d->colors);
    litryn_vector_destroy(&d->strokes);
    litryn_vector_destroy(&d->digits);
    litryn_vector_destroy(&d->shifts);
    litryn_vector_destroy(&d->marked);
    litryn_vector_destroy(&d->held);
    for (size_t k = 0; k < LITRYN_RUN_DECORATIONS; ++k)
    {
        litryn_vector_destroy(&d->pieces[k]);
        litryn_vector_destroy(&d->lines[k]);
    }
    *d = (litryn_text_decorations){.paragraph = SIZE_MAX, .shifted = SIZE_MAX};
}

litryn_run_spans_fn litryn_text_decorations_reader(const litryn_text_decorations *d)
{
    return d->drawn || (litryn_text_sequence_flags(d->text->chunks) & LITRYN_TEXT_PART_DIGITS)
               ? litryn_text_decorations_spans
               : NULL;
}

/* The last span of a list, and where it ends: NULL and zero of an empty one. */
static void *last_of(const litryn_vector *spans, size_t *end)
{
    if (!spans->length)
    {
        *end = 0;
        return NULL;
    }
    const size_t last = spans->length - 1;
    const litryn_text_span bytes = litryn_text_span_at(spans->data, spans->element_size, last);
    *end = bytes.logical_start + bytes.logical_length;
    return (unsigned char *)spans->data + last * spans->element_size;
}

/* Decorated bytes: one piece as long as they go on. A space written on both sides of a comment
 * line is mapped twice. */
static litryn_result put_piece(litryn_vector *to, litryn_text_span piece)
{
    size_t end;
    litryn_text_span *last = last_of(to, &end);
    if (!last || piece.logical_start > end)
    {
        return litryn_vector_append(to, &piece, 1);
    }
    const size_t stop = piece.logical_start + piece.logical_length;
    last->logical_length += stop > end ? stop - end : 0;
    return LITRYN_OK;
}

/* Bytes in one colour, none where it is zero: one span as long as it goes on. */
static litryn_result put_color(litryn_vector *to, litryn_text_display_color x)
{
    size_t end;
    litryn_text_display_color *last = last_of(to, &end);
    if (!x.color || x.logical_start < end)
    {
        return LITRYN_OK;
    }
    if (last && x.logical_start == end && last->color == x.color && last->gradient == x.gradient &&
        litryn_ink_equal(&last->ink, &x.ink))
    {
        last->logical_length += x.logical_length;
        return LITRYN_OK;
    }
    return litryn_vector_append(to, &x, 1);
}

/* Bytes [start, end) in the colour text in `values` paints, its overprint folded in, and its
 * gradient. */
static litryn_result put_printed(litryn_vector *to, size_t start, size_t end,
                                 const litryn_typography_values *values)
{
    litryn_text_display_color x = {
        .logical_start = start, .logical_length = end - start, .gradient = values->gradient};
    litryn_typography_printed(values, &x.color, &x.ink);
    return put_color(to, x);
}

static bool same_line(const litryn_text_display_line *a, const litryn_text_display_line *b)
{
    return a->color == b->color && litryn_ink_equal(&a->ink, &b->ink) && a->set == b->set &&
           litryn_quantity_length_same(a->width, b->width) &&
           litryn_quantity_length_same(a->offset, b->offset) && a->dash_count == b->dash_count &&
           a->dash == b->dash && a->join == b->join && a->gradient == b->gradient;
}

/* Bytes with one line drawn, or stroked alike: one span as long as they go on. */
static litryn_result put_line(litryn_vector *to, litryn_text_display_line x)
{
    size_t end;
    litryn_text_display_line *last = last_of(to, &end);
    if (x.logical_start < end)
    {
        return LITRYN_OK;
    }
    if (last && x.logical_start == end && same_line(last, &x))
    {
        last->logical_length += x.logical_length;
        return LITRYN_OK;
    }
    return litryn_vector_append(to, &x, 1);
}

/* The bytes of a paragraph whose text takes another colour than its own: a drop cap's letters
 * their style's (LANGUAGE §4), and a first line's styled text, each piece its context's twin's. */
typedef struct cap_color
{
    size_t start, end;
    const litryn_typography_values *values; /* NULL for a first line's. */
} cap_color;

enum
{
    CAP_COLORS = 3 /* A first line before its cap, the cap, and the line after it. */
};

/* Those of paragraph `own`, `n` of them, in order. */
static litryn_result cap_colors(const litryn_text_decorations *d, const litryn_text_paragraph *own,
                                size_t paragraph, cap_color out[CAP_COLORS], size_t *n)
{
    const litryn_typesetting_view *text = &d->shaped;
    *n = 0;
    if (paragraph >= text->paragraph_count || !(text->has_caps || text->has_first_lines))
    {
        return LITRYN_OK;
    }
    const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(text, paragraph);
    if (!p.has_cap && p.first_line == LITRYN_TYPESETTING_FIRST_LINE_NONE)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_paragraph *block = own->record->paragraph_defaults;
    const size_t line_end =
        p.logical_start + (p.first_line == LITRYN_TYPESETTING_FIRST_LINE_NONE ? 0 : p.first_line);
    size_t start = line_end;
    size_t end = line_end;
    size_t first;
    size_t past;
    litryn_typesetting_cap_runs(text, &p, &first, &past);
    if (block->cap_from_scope && first < past)
    {
        const litryn_typesetting_run_view last = litryn_typesetting_run_at(text, past - 1);
        start = litryn_typesetting_run_at(text, first).logical_start;
        end = last.logical_start + last.logical_length;
    }
    const size_t before = start < line_end ? start : line_end;
    if (p.logical_start < before)
    {
        out[(*n)++] = (cap_color){.start = p.logical_start, .end = before};
    }
    if (start < end)
    {
        const litryn_typography_context *style =
            litryn_typography_cap_context(d->text->typography, block, own->context);
        if (!style)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        out[(*n)++] = (cap_color){.start = start, .end = end, .values = style->values};
    }
    if (end < line_end)
    {
        out[(*n)++] =
            (cap_color){.start = end > p.logical_start ? end : p.logical_start, .end = line_end};
    }
    return LITRYN_OK;
}

/* The colours of a mapping's bytes [at, end), its text in context `number`: before a cap, the cap,
 * then after it, each piece its own. */
static litryn_result put_colors(litryn_text_decorations *d, size_t at, size_t end,
                                const litryn_typography_context *context, size_t number,
                                const cap_color *caps, size_t cap_count)
{
    for (size_t k = 0; k < cap_count && at < end; ++k)
    {
        const cap_color *cap = &caps[k];
        if (cap->end <= at || cap->start >= end)
        {
            continue;
        }
        litryn_result s = LITRYN_OK;
        if (at < cap->start)
        {
            s = put_printed(&d->colors, at, cap->start, context->values);
            at = cap->start;
        }
        const litryn_typography_values *values = cap->values;
        if (!values)
        {
            const size_t twin = litryn_typography_twin(d->text->contexts, context, number);
            const litryn_typography_context *line =
                twin ? litryn_text_context_at(d->text, twin - 1) : context;
            if (!line)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            values = line->values;
        }
        const size_t stop = cap->end < end ? cap->end : end;
        s = s == LITRYN_OK ? put_printed(&d->colors, at, stop, values) : s;
        if (s != LITRYN_OK)
        {
            return s;
        }
        at = stop;
    }
    return at < end ? put_printed(&d->colors, at, end, context->values) : LITRYN_OK;
}

/* The lines over `length` bytes from `start` in `values`: each kind's piece, and where the line is
 * other than the face's in the text's colour (LANGUAGE §5), how it is drawn. */
static litryn_result put_decorations(litryn_text_decorations *d, size_t start, size_t length,
                                     const litryn_typography_values *values)
{
    const litryn_typography_line *const drawn[LITRYN_RUN_DECORATIONS] = {
        &values->strike, &values->underline, &values->overline};
    litryn_result s = LITRYN_OK;
    for (size_t k = 0; s == LITRYN_OK && k < LITRYN_RUN_DECORATIONS; ++k)
    {
        if (!(values->decoration & kinds[k]))
        {
            continue;
        }
        s = put_piece(&d->pieces[k], (litryn_text_span){start, length});
        const litryn_typography_line *line = drawn[k];
        if (s == LITRYN_OK && (line->color || line->set))
        {
            s = put_line(&d->lines[k], (litryn_text_display_line){.logical_start = start,
                                                                  .logical_length = length,
                                                                  .color = line->color,
                                                                  .ink = line->ink,
                                                                  .set = line->set,
                                                                  .width = line->width,
                                                                  .offset = line->offset,
                                                                  .dash_count = line->dash_count,
                                                                  .dash = line->dash,
                                                                  .gradient = line->gradient});
        }
    }
    return s;
}

/* The text-stroke of `length` bytes from `start` in `values`, where they have one: its paint the
 * colour it strokes in, the text's where it has none, and its ink how it prints
 * (litryn_typography_stroke_printed); `set` & 1 its width (else 1pt), and its join where `set` &
 * 8. */
static litryn_result put_stroke(litryn_text_decorations *d, size_t start, size_t length,
                                const litryn_typography_values *values)
{
    const litryn_typography_line *stroke = &values->text_stroke;
    litryn_text_display_line x = {
        .logical_start = start,
        .logical_length = length,
        .set = stroke->set & (LITRYN_TYPOGRAPHY_LINE_WIDTH | LITRYN_TYPOGRAPHY_LINE_JOIN),
        .width = stroke->width,
        .join = stroke->join};
    return litryn_typography_stroke_printed(values, &x.color, &x.ink) ? put_line(&d->strokes, x)
                                                                      : LITRYN_OK;
}

static bool draws(const litryn_typography_values *v)
{
    return (v->decoration & (kinds[0] | kinds[1] | kinds[2])) || v->color || v->overprint ||
           v->stroked;
}

/* The digits of the chunk at `p` that are read where they are shown, each by the glyph that shows
 * it as its text is set there, appended to `digits`. */
static litryn_result put_digits(litryn_text_decorations *d, const litryn_text_place *p,
                                litryn_vector *digits)
{
    const litryn_text_chunk *k = p->chunk;
    const size_t logical = p->logical;
    const litryn_text_sequence *of = p->of;
    litryn_result s = LITRYN_OK;
    d->work.walked += k->digits_count;
    for (size_t i = 0; s == LITRYN_OK && i < k->digits_count; ++i)
    {
        const size_t start = logical + k->digits[i].start;
        const size_t first = litryn_typesetting_scalar_lower(&d->shaped, start);
        const unsigned char *shown = NULL;
        s = litryn_text_sequence_shown(of, &d->at, start, k->digits[i].length, &d->held, &shown);
        for (size_t j = 0; s == LITRYN_OK && j < k->digits[i].length; ++j)
        {
            const litryn_typesetting_digit_glyphs *ten = NULL;
            if (first + j < d->shaped.scalar_count)
            {
                const litryn_typesetting_scalar x =
                    litryn_typesetting_scalar_at(&d->shaped, first + j);
                ten = x.logical_start == start + j ? litryn_typesetting_digits_of(&d->shaped, &x)
                                                   : NULL;
            }
            const unsigned digit = shown ? (unsigned)shown[j] - '0' : LITRYN_TYPESETTING_DIGITS;
            if (!ten || digit >= LITRYN_TYPESETTING_DIGITS)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            s = litryn_vector_append(digits,
                                     &(litryn_run_digit){.logical_start = start + j,
                                                         .glyph = ten->glyph[digit],
                                                         .shown = shown[j]},
                                     1);
        }
    }
    return s;
}

/* Where the characters of the list's marker that is the chunk at `p` stand, shown with its digits
 * (`marked`). A digit its text holds itself says that no other has a place of its own. */
static litryn_result put_shifts(litryn_text_decorations *d, const litryn_text_place *p)
{
    const litryn_run_digit *digits = d->marked.data;
    const size_t digit_count = d->marked.length;
    const size_t from = litryn_typesetting_scalar_lower(&d->shaped, p->logical);
    const size_t to =
        litryn_typesetting_scalar_lower(&d->shaped, p->logical + p->chunk->byte_count);
    litryn_marker_text marker = {.count = (litryn_u32)(to - from)};
    litryn_u32 shown[LITRYN_MARKER_CHARACTERS];
    size_t starts[LITRYN_MARKER_CHARACTERS];
    const litryn_typesetting_digit_glyphs *ten = NULL;
    size_t next = 0;
    if (to - from > LITRYN_MARKER_CHARACTERS)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < marker.count; ++i)
    {
        const litryn_typesetting_scalar x = litryn_typesetting_scalar_at(&d->shaped, from + i);
        const bool digit = next < digit_count && digits[next].logical_start == x.logical_start;
        if (!digit && x.value >= '0' && x.value <= '9')
        {
            return LITRYN_OK;
        }
        ten = digit ? litryn_typesetting_digits_of(&d->shaped, &x) : ten;
        marker.value[i] = x.value;
        marker.digits |= digit ? UINT32_C(1) << i : 0;
        shown[i] = digit ? digits[next].shown : x.value;
        starts[i] = x.logical_start;
        next += digit;
    }
    for (size_t i = 0; ten && i < marker.count; ++i)
    {
        const litryn_run_shift shift = {.logical_start = starts[i],
                                        .more = litryn_typesetting_marker_place(
                                            ten, d->shaped.digit_pairs->data, &marker, shown, i)};
        if (shift.more.advance || shift.more.offset)
        {
            const litryn_result s = litryn_vector_append(&d->shifts, &shift, 1);
            if (s != LITRYN_OK)
            {
                return s;
            }
        }
    }
    return LITRYN_OK;
}

static litryn_result shifts(void *decorations, size_t paragraph, const litryn_run_shift **out,
                            size_t *count)
{
    litryn_text_decorations *d = decorations;
    litryn_result s = LITRYN_OK;
    if (d->shifted != paragraph)
    {
        d->shifted = SIZE_MAX;
        litryn_vector_clear(&d->shifts);
        litryn_vector_clear(&d->marked);
        const litryn_text_place *p =
            litryn_text_place_of_paragraph(&d->at, d->text->chunks, paragraph);
        if (p->paragraph == paragraph && p->chunk->digits_count &&
            litryn_text_place_paragraph(p).record->list_marker)
        {
            ++d->work.made;
            s = put_digits(d, p, &d->marked);
            s = s == LITRYN_OK ? put_shifts(d, p) : s;
        }
        d->shifted = s == LITRYN_OK ? paragraph : SIZE_MAX;
    }
    *out = d->shifts.data;
    *count = s == LITRYN_OK ? d->shifts.length : 0;
    return s;
}

litryn_run_shifts_fn litryn_text_decorations_shifter(const litryn_text_decorations *d)
{
    return litryn_text_sequence_flags(d->text->chunks) & LITRYN_TEXT_PART_DIGITS ? shifts : NULL;
}

/* The spans of the chunk at `p`, of a paragraph with these caps. */
static litryn_result read_chunk(litryn_text_decorations *d, const litryn_text_place *p,
                                const cap_color *caps, size_t cap_count)
{
    const litryn_text_chunk *k = p->chunk;
    litryn_result s = LITRYN_OK;
    d->work.walked += k->supplier_count;
    bool drawn = cap_count != 0;
    for (size_t j = 0; !drawn && j < k->supplier_count; ++j)
    {
        const litryn_typography_context *context =
            litryn_text_context_at(d->text, litryn_text_place_context(p, j));
        /* The mappings tell whether one that is missing is read. */
        drawn = !context || draws(context->values);
    }
    for (size_t j = 0; s == LITRYN_OK && drawn && j < k->mapping_count; ++j)
    {
        const litryn_text_mapping_record m = litryn_text_chunk_mapping(k, j);
        ++d->work.walked;
        if (!m.logical_length)
        {
            continue;
        }
        const size_t number = litryn_text_place_context(p, m.supplier);
        const litryn_typography_context *context = litryn_text_context_at(d->text, number);
        if (!context)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t start = p->logical + m.logical_start;
        s = put_colors(d, start, start + m.logical_length, context, number, caps, cap_count);
        s = s == LITRYN_OK ? put_decorations(d, start, m.logical_length, context->values) : s;
        s = s == LITRYN_OK ? put_stroke(d, start, m.logical_length, context->values) : s;
    }
    return s;
}

/* The spans of the chunk at `p` and those after it that hold bytes before `end` of the same
 * paragraph, read behind those held. */
static litryn_result read_chunks(litryn_text_decorations *d, const litryn_text_place *p, size_t end)
{
    cap_color caps[CAP_COLORS];
    size_t cap_count = 0;
    const size_t paragraph = p->paragraph;
    litryn_result s = LITRYN_OK;
    if (d->drawn)
    {
        const litryn_text_paragraph own = litryn_text_place_paragraph(p);
        s = cap_colors(d, &own, paragraph, caps, &cap_count);
    }
    for (bool more = true; s == LITRYN_OK && more;)
    {
        const litryn_text_chunk *k = p->chunk;
        d->to = p->logical + k->byte_count;
        d->next = p->index + 1;
        d->work.made += d->drawn || k->digits_count;
        s = d->drawn ? read_chunk(d, p, caps, cap_count) : LITRYN_OK;
        s = s == LITRYN_OK ? put_digits(d, p, &d->digits) : s;
        more = s == LITRYN_OK && d->to < end;
        if (more && !k->parted)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* The paragraph ends before. */
        }
        p = more ? litryn_text_place_at(&d->at, d->text->chunks, d->next) : p;
    }
    return s;
}

litryn_result litryn_text_decorations_spans(void *decorations, size_t paragraph, size_t start,
                                            size_t end, litryn_run_spans *out)
{
    litryn_text_decorations *d = decorations;
    if (start >= end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool on = d->paragraph == paragraph && start >= d->from && start <= d->to;
    if (!on || end > d->to)
    {
        d->paragraph = SIZE_MAX;
        if (!on)
        {
            litryn_vector_clear(&d->colors);
            litryn_vector_clear(&d->strokes);
            litryn_vector_clear(&d->digits);
            for (size_t k = 0; k < LITRYN_RUN_DECORATIONS; ++k)
            {
                litryn_vector_clear(&d->pieces[k]);
                litryn_vector_clear(&d->lines[k]);
            }
        }
        const litryn_text_place *p =
            on ? litryn_text_place_at(&d->at, d->text->chunks, d->next)
               : litryn_text_cursor_seek_byte(&d->at, d->text->chunks, start, false);
        d->from = on ? d->from : p->logical;
        const litryn_result s = p->paragraph == paragraph && (on || start >= p->logical)
                                    ? read_chunks(d, p, end)
                                    : LITRYN_ERROR_INVALID_ARGUMENT;
        if (s != LITRYN_OK)
        {
            return s;
        }
        d->paragraph = paragraph;
    }
    *out = (litryn_run_spans){.digits = d->digits.data,
                              .digit_count = d->digits.length,
                              .colors = d->colors.data,
                              .color_count = d->colors.length,
                              .strokes = d->strokes.data,
                              .stroke_count = d->strokes.length};
    for (size_t k = 0; k < LITRYN_RUN_DECORATIONS; ++k)
    {
        out->decorations[k] = (litryn_run_decoration){.spans = d->pieces[k].data,
                                                      .count = d->pieces[k].length,
                                                      .lines = d->lines[k].data,
                                                      .line_count = d->lines[k].length};
    }
    return LITRYN_OK;
}
