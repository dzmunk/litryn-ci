#include "paragraph_key.h"
#include "litryn/vector.h"
#include <string.h>
#define TRY(call) \
    do \
    { \
        litryn_result s_ = (call); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

static litryn_result bytes(litryn_vector *v, size_t cap, const void *data, size_t n)
{
    if (v->length > cap || n > cap - v->length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return litryn_vector_append(v, data, n);
}

/* Unsigned LEB128: each field is self-delimiting, so the fixed field sequence stays
 * an injective encoding of the exact values. Private, never persisted or transmitted. */
litryn_result litryn_paragraph_key_number(litryn_vector *v, size_t cap, litryn_u64 n)
{
    unsigned char out[10];
    size_t length = 0;
    /* Most keys are written number by number: straight into the vector when it has room. */
    unsigned char *at = v->element_size == 1 && v->data && v->length <= cap &&
                                cap - v->length >= sizeof(out) &&
                                v->capacity - v->length >= sizeof(out)
                            ? (unsigned char *)v->data + v->length
                            : out;
    do
    {
        at[length] = (unsigned char)(n & 0x7FU);
        n >>= 7;
        at[length++] |= n ? 0x80U : 0U;
    } while (n);
    if (at != out)
    {
        v->length += length;
        return LITRYN_OK;
    }
    return bytes(v, cap, out, length);
}

/* The input key is written field by field, tens of thousands of fields per paragraph, so it
 * fills a local buffer and appends it in chunks: the same bytes as appending each field. */
typedef struct key_writer
{
    litryn_vector *v;
    size_t cap, n;
    unsigned char buffer[4096];
} key_writer;

static litryn_result flush(key_writer *w)
{
    const litryn_result r = bytes(w->v, w->cap, w->buffer, w->n);
    w->n = 0;
    return r;
}

static litryn_result put_bytes(key_writer *w, const void *data, size_t n)
{
    if (n > sizeof(w->buffer) - w->n)
    {
        TRY(flush(w));
        if (n > sizeof(w->buffer))
        {
            return bytes(w->v, w->cap, data, n);
        }
    }
    if (n)
    {
        memcpy(w->buffer + w->n, data, n);
        w->n += n;
    }
    return LITRYN_OK;
}

static litryn_result put_number(key_writer *w, litryn_u64 n)
{
    if (sizeof(w->buffer) - w->n < 10)
    {
        TRY(flush(w));
    }
    unsigned char *out = w->buffer + w->n;
    size_t length = 0;
    do
    {
        out[length] = (unsigned char)(n & 0x7FU);
        n >>= 7;
        out[length++] |= n ? 0x80U : 0U;
    } while (n);
    w->n += length;
    return LITRYN_OK;
}

#define N(value) TRY(put_number(w, (litryn_u64)(value)))

static litryn_result rational(key_writer *w, litryn_quantity_rational q)
{
    N(q.numerator);
    N(q.denominator);
    N(q.negative);
    return LITRYN_OK;
}

static litryn_result style(key_writer *w, const litryn_typography_result *t,
                           litryn_typesetting_key k)
{
    const char *p;
    TRY(litryn_typography_get_text(t, k.family, &p));
    N(k.family.length);
    TRY(put_bytes(w, p, k.family.length));
    TRY(litryn_typography_get_text(t, k.language, &p));
    N(k.language.length);
    TRY(put_bytes(w, p, k.language.length));
    TRY(rational(w, k.size.absolute));
    TRY(rational(w, k.size.em));
    N(k.weight);
    N(k.width);
    N(k.style);
    N(k.features_on);
    N(k.features_off);
    TRY(rational(w, k.tracking));
    N(k.position);
    TRY(rational(w, k.shift));
    TRY(rational(w, k.baseline_shift.absolute));
    TRY(rational(w, k.baseline_shift.em));
    TRY(rational(w, k.horizontal_scale));
    TRY(rational(w, k.vertical_scale));
    TRY(rational(w, k.slant));
    /* The other OpenType features (`features`), signed only where set. */
    if (k.features.length)
    {
        TRY(litryn_typography_get_text(t, k.features, &p));
        N(UINT64_C(0x66656174));
        N(k.features.length);
        TRY(put_bytes(w, p, k.features.length));
    }
    return LITRYN_OK;
}

/* A context's text as a key signs it (style): every field but a script's shift. */
static litryn_typesetting_key context_key(const litryn_typography_values *v)
{
    return (litryn_typesetting_key){.family = v->font_family,
                                    .language = v->language,
                                    .size = v->font_size,
                                    .weight = v->weight,
                                    .width = v->width,
                                    .style = v->style,
                                    .features_on = v->features_on,
                                    .features_off = v->features_off,
                                    .features = v->features,
                                    .tracking = v->tracking,
                                    .position = v->position,
                                    .baseline_shift = v->baseline_shift,
                                    .horizontal_scale = v->horizontal_scale,
                                    .vertical_scale = v->vertical_scale,
                                    .slant = v->slant,
                                    .slant_tangent = v->slant_tangent};
}

/* With spans (litryn_paragraph_resume_key) an item or styled range is written without its place,
 * which its span holds, with where its bytes begin and end. */
static litryn_result open_span(key_writer *w, litryn_vector *spans, size_t start, size_t length)
{
    TRY(flush(w));
    const litryn_paragraph_key_span span = {
        .start = start, .end = start + length, .bytes = w->v->length, .bytes_end = w->v->length};
    return litryn_vector_append(spans, &span, 1);
}

static litryn_result close_span(key_writer *w, litryn_vector *spans)
{
    TRY(flush(w));
    ((litryn_paragraph_key_span *)spans->data)[spans->length - 1].bytes_end = w->v->length;
    return LITRYN_OK;
}

/* A paragraph's styled ranges in its input key: the first of each distinct style is written whole
 * after a zero, and each later equal one as its number plus one. The numbers follow from the bytes
 * alone (a context is one style), so equal inputs still have equal keys and different inputs
 * different ones. Most of a paragraph's ranges share a few styles, which were most of a store's
 * key bytes. */
#define STYLE_NAMES 64

typedef struct style_names
{
    litryn_vector bytes; /* The styles numbered so far, end to end. */
    size_t ends[STYLE_NAMES];
    size_t count;
    size_t context, number; /* The context last written and its style's number; SIZE_MAX none. */
} style_names;

static litryn_result named_style(key_writer *w, style_names *names,
                                 const litryn_typography_result *t, size_t context,
                                 litryn_typesetting_key k)
{
    if (!names)
    {
        return style(w, t, k);
    }
    if (context == names->context)
    {
        N(names->number + 1);
        return LITRYN_OK;
    }
    const size_t at = names->bytes.length;
    key_writer own; /* Not cleared: its buffer is written before it is read. */
    own.v = &names->bytes;
    own.cap = SIZE_MAX;
    own.n = 0;
    TRY(style(&own, t, k));
    TRY(flush(&own));
    const unsigned char *bytes = names->bytes.data;
    const size_t length = names->bytes.length - at;
    size_t start = 0;
    for (size_t i = 0; i < names->count; ++i)
    {
        if (names->ends[i] - start == length && !memcmp(bytes + start, bytes + at, length))
        {
            names->bytes.length = at;
            names->context = context;
            names->number = i;
            N(i + 1);
            return LITRYN_OK;
        }
        start = names->ends[i];
    }
    N(0);
    TRY(put_bytes(w, bytes + at, length));
    if (names->count < STYLE_NAMES)
    {
        names->ends[names->count] = names->bytes.length;
        names->number = names->count++;
        names->context = context;
    }
    else
    {
        names->bytes.length = at;
        names->context = SIZE_MAX;
    }
    return LITRYN_OK;
}

/* Its bytes, each number's digits as zeros (litryn_paragraph_input_key). */
static litryn_result put_text(key_writer *w, const litryn_text_itemization_view *items,
                              size_t start, size_t length, const litryn_vector *numbers)
{
    static const unsigned char zeros[] = "0000000000000000";
    const litryn_paragraph_number *ns = numbers ? numbers->data : NULL;
    litryn_text_cursor held = {0};
    const unsigned char *text = litryn_text_bytes_at(items, &held, start, length);
    if (!text)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t at = start;
    for (size_t i = 0; numbers && i < numbers->length; ++i)
    {
        if (ns[i].logical_start < at || ns[i].logical_start + ns[i].logical_length > start + length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(put_bytes(w, text + (at - start), ns[i].logical_start - at));
        for (size_t n = ns[i].logical_length; n;)
        {
            const size_t part = n < sizeof(zeros) - 1 ? n : sizeof(zeros) - 1;
            TRY(put_bytes(w, zeros, part));
            n -= part;
        }
        at = ns[i].logical_start + ns[i].logical_length;
    }
    return put_bytes(w, text + (at - start), start + length - at);
}

/* A number's run as composition reads it: its face, units, script, direction, level and
 * capabilities, and each cluster's place, length, flags and glyphs, each glyph's advances,
 * offsets and flags but not which glyph it is. */
static litryn_result put_run(key_writer *w, const litryn_typesetting_view *text,
                             const litryn_paragraph_number *n)
{
    const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(text, n->run);
    const litryn_typesetting_run_view *r = &r_at;
    N(n->logical_length);
    N(r->record->face.value);
    N(r->record->units_per_em);
    N((litryn_u64)r->record->script.tag[0] | (litryn_u64)r->record->script.tag[1] << 8 |
      (litryn_u64)r->record->script.tag[2] << 16 | (litryn_u64)r->record->script.tag[3] << 24);
    N(r->record->direction);
    N(r->record->level);
    N(r->record->capabilities);
    N(r->record->cluster_count);
    N(r->record->glyph_count);
    for (size_t c = r->first_cluster; c < r->first_cluster + r->record->cluster_count; ++c)
    {
        const litryn_typesetting_cluster k = litryn_typesetting_cluster_at(text, c);
        if (k.logical_start < r->logical_start || k.first_glyph < r->first_glyph)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        N(k.logical_start - r->logical_start);
        N(k.logical_length);
        N(k.first_glyph - r->first_glyph);
        N(k.glyph_count);
        N(k.flags);
    }
    for (size_t g = r->first_glyph; g < r->first_glyph + r->record->glyph_count; ++g)
    {
        const litryn_typesetting_glyph y = litryn_typesetting_glyph_at(text, g);
        N((litryn_u32)y.x_advance);
        N((litryn_u32)y.y_advance);
        N((litryn_u32)y.x_offset);
        N((litryn_u32)y.y_offset);
        N(y.flags);
    }
    return LITRYN_OK;
}

static litryn_result input_key(key_writer *w, const litryn_linebreak_result *input, size_t pi,
                               const litryn_composition_spec *defaults,
                               const litryn_protrusion_tables *tables, litryn_vector *spans,
                               style_names *names, const litryn_vector *numbers)
{
    litryn_linebreak_view breaks;
    litryn_typesetting_view text;
    litryn_text_itemization_view items;
    TRY(litryn_linebreak_get(input, &breaks));
    TRY(litryn_typesetting_get(breaks.typesetting, &text));
    TRY(litryn_text_itemization_get(text.itemization, &items));
    if (pi >= text.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_typesetting_paragraph p_shaped = litryn_typesetting_paragraph_at(&text, pi);
    const litryn_typesetting_paragraph *p = &p_shaped;
    const litryn_text_paragraph ip_at = litryn_text_paragraph_get(&items, pi);
    const litryn_text_paragraph *ip = &ip_at;
    const size_t start = p->logical_start;
    if (!spans)
    {
        N(p->logical_length);
    }
    N(p->policy);
    N(p->base_level);
    /* Its kind, and a caption's placement of its one line (litryn_text_paragraph), which its
     * lines' places read. */
    N((litryn_u64)ip->record->kind | (litryn_u64)ip->record->lone_placement << 16);
    const litryn_composition_spec *composition =
        ip->record->paragraph_composition.present ? &ip->record->paragraph_composition : defaults;
    N(composition != NULL);
    if (composition)
    {
        N(composition->optimized);
        N(composition->justify);
        N((litryn_u64)composition->placement | (composition->left_page ? 8u : 0u));
        N(composition->hyphenation);
        N(composition->direction);
        /* Its `protrusion-amounts` table, whole, where it has one; a key without one is as it
         * always was. */
        N((litryn_u64)composition->protrusion | (composition->protrusion_amounts ? 2u : 0u));
        if (composition->protrusion_amounts)
        {
            const litryn_protrusion_amount *amounts = NULL;
            size_t count = 0;
            if (!litryn_protrusion_find(litryn_typography_protrusion_tables(items.typography),
                                        composition->protrusion_amounts, &amounts, &count) &&
                !litryn_protrusion_find(tables, composition->protrusion_amounts, &amounts, &count))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            N(count);
            for (size_t i = 0; i < count; ++i)
            {
                N(amounts[i].scalar);
                N(amounts[i].left);
                N(amounts[i].right);
            }
        }
        N(LITRYN_RANGE_STRETCH(composition->word_spacing));
        N(LITRYN_RANGE_SHRINK(composition->word_spacing));
        N(LITRYN_RANGE_STRETCH(composition->glyph_scaling));
        N(LITRYN_RANGE_SHRINK(composition->glyph_scaling));
        N(LITRYN_RANGE_STRETCH(composition->letter_spacing));
        N(LITRYN_RANGE_SHRINK(composition->letter_spacing));
        /* Desired values other than the defaults; a key without them is as it always was. */
        if (litryn_composition_desired(composition))
        {
            N(composition->word_spacing[LITRYN_RANGE_DESIRED]);
            N(composition->glyph_scaling[LITRYN_RANGE_DESIRED]);
            N(composition->letter_spacing[LITRYN_RANGE_DESIRED]);
        }
        for (size_t i = 0; i < sizeof(composition->scoring) / sizeof(*composition->scoring); ++i)
        {
            N(composition->scoring[i]);
        }
    }
    /* Its drop cap (LANGUAGE §4): its letters' run is shaped at a size its lines, letters and
     * style set (its strut and the flow's cap width and lines are the flow identity's). */
    const litryn_publishing_paragraph *d = ip->record->paragraph_defaults;
    const bool capped = (d->specified & (1u << LITRYN_PUBLISHING_DROP_CAP)) && d->drop_cap;
    N(capped);
    if (capped)
    {
        N(d->drop_cap);
        N(d->specified & (1u << LITRYN_PUBLISHING_DROP_CAP_LETTERS) ? d->drop_cap_letters : 1);
        const litryn_typography_context *cap =
            d->drop_cap_context
                ? litryn_typography_context_at(items.typography, d->drop_cap_context - 1)
                : NULL;
        if (d->drop_cap_context && !cap)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        N(cap != NULL);
        if (cap)
        {
            TRY(style(w, items.typography,
                      (litryn_typesetting_key){.family = cap->values->font_family,
                                               .language = cap->values->language,
                                               .size = cap->values->font_size,
                                               .weight = cap->values->weight,
                                               .width = cap->values->width,
                                               .style = cap->values->style,
                                               .features_on = cap->values->features_on,
                                               .features_off = cap->values->features_off,
                                               .features = cap->values->features,
                                               .position = LITRYN_TYPOGRAPHY_POSITION_NORMAL}));
        }
    }
    /* Its first line's style (LANGUAGE §4): the break shaping styled its first line to, and
     * below each of its contexts' twins, which that line's text takes. */
    const bool lined = p->first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE;
    N(lined);
    if (lined)
    {
        N(p->first_line);
        N(p->first_line_probe);
    }
    if (p->logical_length && !spans)
    {
        TRY(put_text(w, &items, start, p->logical_length, numbers));
    }
    if (!spans)
    {
        N(ip->item_count); /* With spans, their count. */
    }
    litryn_text_cursor item_at = {0};
    litryn_text_cursor mapping_at = {0};
    size_t scope = SIZE_MAX;
    size_t previous = SIZE_MAX;
    for (size_t i = 0; i < ip->item_count; ++i)
    {
        const litryn_text_item it_value = litryn_text_item_at(&items, &item_at, ip->first_item + i);
        const litryn_text_item *it = &it_value;
        if (spans)
        {
            TRY(open_span(w, spans, it->logical_start, it->logical_length));
        }
        N(it->kind);
        N(it->suppression);
        /* Whether it is in the \\nobreak body of the item before: bodies side by side keep the
         * break between them (LANGUAGE "its edges stay as they are"). */
        N(previous != SIZE_MAX &&
          litryn_typography_nobreak_joins(items.typography, previous, it->context));
        previous = it->context;
        if (!spans)
        {
            N(it->logical_start - start);
            N(it->logical_length);
        }
        N(it->mapping_count);
        if (it->kind == LITRYN_TEXT_ITEM_OBJECT)
        {
            /* An inline object's box (LANGUAGE §5): its advance and its line's height. */
            const litryn_text_object *o = litryn_text_object_at(&items, it->logical_start);
            if (!o)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(rational(w, o->width.absolute));
            TRY(rational(w, o->width.em));
            TRY(rational(w, o->height.absolute));
            TRY(rational(w, o->height.em));
            N(o->margin); /* A margin note's box in its line is empty. */
            if (o->math)
            {
                /* Maths (LANGUAGE §12): its style, exact notation and face's family decide its
                 * box. */
                N(1u + o->display);
                N(o->math_length);
                N(o->math_family_length);
                TRY(put_bytes(w, o->notation, o->math_length + o->math_family_length));
            }
        }
        if (spans)
        {
            TRY(close_span(w, spans));
        }
        for (size_t j = 0; j < it->mapping_count; ++j)
        {
            const litryn_text_mapping m_value =
                litryn_text_mapping_at(&items, &mapping_at, it->first_mapping + j);
            const litryn_text_mapping *m = &m_value;
            const litryn_typography_context *c =
                litryn_typography_context_at(items.typography, m->context);
            if (!c)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (spans)
            {
                TRY(open_span(w, spans, m->logical_start, m->logical_length));
            }
            else
            {
                N(m->logical_start - start);
                N(m->logical_length);
            }
            N(m->role);
            TRY(named_style(w, names, items.typography, m->context, context_key(c->values)));
            const litryn_typography_context *twin =
                lined && c->first_line
                    ? litryn_typography_context_at(items.typography, c->first_line - 1)
                    : NULL;
            if (lined)
            {
                N(twin != NULL);
            }
            if (twin)
            {
                TRY(named_style(w, names, items.typography, c->first_line - 1,
                                context_key(twin->values)));
            }
            N(c->values->decoration);
            N(c->nobreak); /* \\nobreak removes break opportunities. */
            /* Its paragraph's tab stops, which its tabs carry, leaders included: once per scope. */
            N(c->paragraph_scope != scope);
            if (c->paragraph_scope != scope)
            {
                scope = c->paragraph_scope;
                const litryn_typography_context *owner =
                    litryn_typography_context_at(items.typography, scope);
                litryn_tab_stops stops = {0};
                if (owner && !litryn_tab_table_stops(
                                 litryn_typography_tab_lists(items.typography),
                                 litryn_publishing_tab_stops(owner->paragraph_defaults), &stops))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                N(owner != NULL);
                litryn_tab_words words = {0};
                for (litryn_u64 word = 0; litryn_tab_stops_word(&stops, &words, &word);)
                {
                    N(word);
                }
            }
            if (spans)
            {
                TRY(close_span(w, spans));
            }
        }
    }
    /* Shaping, break opportunities and discovery follow from what is written above, the
     * policy and the fonts, whose identity callers add (a paragraph is its runs' whole shaping
     * context): keying them as well would key every glyph again. The candidates the caller adds
     * record the breaks the discovery produced. A number's run is its glyphs instead. */
    N(numbers ? numbers->length : 0);
    for (size_t i = 0; numbers && i < numbers->length; ++i)
    {
        TRY(put_run(w, &text, &((const litryn_paragraph_number *)numbers->data)[i]));
    }
    return LITRYN_OK;
}

static bool digits(const unsigned char *utf8, size_t length)
{
    for (size_t i = 0; i < length; ++i)
    {
        if (utf8[i] < '0' || utf8[i] > '9')
        {
            return false;
        }
    }
    return length != 0;
}

/* Whether run i of paragraph p stands alone: no object, tab, drop cap or maths, and shaped with no
 * neighbour. */
static bool alone(const litryn_typesetting_view *text, const litryn_typesetting_paragraph *p,
                  size_t i)
{
    const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(text, i);
    const litryn_typesetting_run_view *r = &r_at;
    const bool joined =
        r->record->joins_next ||
        (i > p->first_run && litryn_typesetting_run_at(text, i - 1).record->joins_next);
    return !joined && !r->record->object && !r->record->math && !r->record->drop_cap &&
           !r->record->tab_space;
}

/* Whether a generated mapping of paragraph ip is exactly [start, start + length), read forward
 * from the item and mapping *item and *mapping, each at its cursor. */
static bool generated(const litryn_text_itemization_view *items, size_t pi, litryn_text_cursor *at,
                      size_t *item, size_t *mapping, size_t start, size_t length)
{
    const litryn_text_paragraph ip_at = litryn_text_paragraph_get(items, pi);
    const litryn_text_paragraph *ip = &ip_at;
    (void)litryn_text_place_at(at, items->chunks, pi); /* Its items and mappings are chunk pi's. */
    for (; *item < ip->item_count; ++*item, *mapping = 0)
    {
        const litryn_text_item it = litryn_text_item_at(items, at, ip->first_item + *item);
        if (it.logical_start >= start + length)
        {
            return false;
        }
        if (it.kind != LITRYN_TEXT_ITEM_TEXT || it.logical_start + it.logical_length <= start)
        {
            continue;
        }
        for (; *mapping < it.mapping_count; ++*mapping)
        {
            const litryn_text_mapping m =
                litryn_text_mapping_at(items, at, it.first_mapping + *mapping);
            if (m.logical_start >= start)
            {
                return m.logical_start == start && m.logical_length == length &&
                       m.owner.domain == LITRYN_FLOW_GENERATED;
            }
        }
    }
    return false;
}

litryn_result litryn_paragraph_numbers(const litryn_linebreak_result *input, size_t pi,
                                       litryn_text_cursor *at, litryn_vector *out)
{
    litryn_linebreak_view breaks;
    litryn_typesetting_view text;
    litryn_text_itemization_view items;
    TRY(litryn_linebreak_get(input, &breaks));
    TRY(litryn_typesetting_get(breaks.typesetting, &text));
    TRY(litryn_text_itemization_get(text.itemization, &items));
    if (pi >= text.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_typesetting_paragraph p_shaped = litryn_typesetting_paragraph_at(&text, pi);
    const litryn_typesetting_paragraph *p = &p_shaped;
    if (p->first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE)
    {
        return LITRYN_OK;
    }
    const unsigned char *text_bytes =
        litryn_text_bytes_at(&items, at, p->logical_start, p->logical_length);
    if (!text_bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A run of digits is rare: its paragraph's items are read only once one is found. */
    size_t item = 0;
    size_t mapping = 0;
    for (size_t i = p->first_run; i < p->first_run + p->run_count; ++i)
    {
        const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&text, i);
        const litryn_typesetting_run_view *r = &r_at;
        if (digits(text_bytes + (r->logical_start - p->logical_start), r->record->logical_length) &&
            alone(&text, p, i) &&
            generated(&items, pi, at, &item, &mapping, r->logical_start, r->record->logical_length))
        {
            const litryn_paragraph_number n = {r->logical_start, r->record->logical_length, i};
            TRY(litryn_vector_append(out, &n, 1));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_paragraph_input_key(litryn_vector *v, size_t cap,
                                         const litryn_linebreak_result *input, size_t pi,
                                         const litryn_composition_spec *defaults,
                                         const litryn_protrusion_tables *tables,
                                         const litryn_vector *numbers)
{
    key_writer w = {.v = v, .cap = cap};
    style_names names = {.context = SIZE_MAX, .number = SIZE_MAX};
    TRY(litryn_vector_init(&names.bytes, v->allocator, 1, 1));
    litryn_result r = input_key(&w, input, pi, defaults, tables, NULL, &names, numbers);
    litryn_vector_destroy(&names.bytes);
    return r == LITRYN_OK ? flush(&w) : r;
}

litryn_result litryn_paragraph_resume_key(litryn_vector *v, litryn_vector *spans,
                                          const litryn_linebreak_result *input, size_t pi,
                                          const litryn_composition_spec *defaults,
                                          const litryn_protrusion_tables *tables)
{
    key_writer w = {.v = v, .cap = SIZE_MAX};
    TRY(input_key(&w, input, pi, defaults, tables, spans, NULL, NULL));
    return flush(&w);
}
