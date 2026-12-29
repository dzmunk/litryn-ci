#include "paragraph_key.h"
#include "hyphenation.h"
#define TRY(call) \
    do \
    { \
        litryn_result s_ = (call); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* Unsigned LEB128: each field is self-delimiting, so the fixed field sequence stays
 * an injective encoding of the exact values. Private, never persisted or transmitted. */
litryn_result litryn_paragraph_key_number(litryn_vector *v, litryn_u64 n)
{
    unsigned char out[10];
    size_t length = 0;
    /* Most keys are written number by number: straight into the vector when it has room. */
    unsigned char *at = v->element_size == 1 && v->data && v->capacity - v->length >= sizeof(out)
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
    return litryn_vector_append(v, out, length);
}

/* A key is written field by field, tens of thousands of fields in a long paragraph, so it
 * fills a local buffer and appends it in chunks: the same bytes as appending each field. */
typedef struct key_writer
{
    litryn_vector *v;
    size_t base, n; /* Where the key starts in `v`, and how many bytes are gathered. */
    unsigned char buffer[4096];
} key_writer;

static litryn_result flush(key_writer *w)
{
    const litryn_result r = litryn_vector_append(w->v, w->buffer, w->n);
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
            return litryn_vector_append(w->v, data, n);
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
    N(k.features.length);
    if (k.features.length)
    {
        TRY(litryn_typography_get_text(t, k.features, &p));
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

/* An item's value includes its mappings and their resolved styles. A bounded
 * table remembers the first distinct values. Beyond it more values may be
 * written in full, still named by offset. One occurrence and an exact byte
 * comparison suffice to name any repeat, including an inline object. */
enum
{
    NAMES = 64
};

typedef struct item_names
{
    litryn_vector values, pattern, style;
    size_t context;
    size_t offsets[NAMES], starts[NAMES], lengths[NAMES], count;
} item_names;

/* The keys of one text being made, a paragraph at a time: the text and its readers' places, the
 * paragraph's numbers and its record before it becomes its result. */
typedef struct key_maker
{
    litryn_typesetting_view text;
    litryn_text_itemization_view items;
    litryn_text_near near;
    litryn_text_cursor bytes_at;
    litryn_vector numbers, record;
    item_names names;
    size_t made; /* The bytes of the results. */
} key_maker;

static litryn_result mapped_style(key_writer *w, item_names *names,
                                  const litryn_typography_result *t, size_t context,
                                  const litryn_typography_values *values)
{
    if (context != names->context)
    {
        litryn_vector_clear(&names->style);
        key_writer own;
        own.v = &names->style;
        own.base = own.n = 0;
        TRY(style(&own, t, context_key(values)));
        TRY(flush(&own));
        names->context = context;
    }
    return put_bytes(w, names->style.data, names->style.length);
}

static litryn_result name_item(key_writer *w, item_names *names, key_writer *item)
{
    const unsigned char *pattern = item->buffer;
    size_t length = item->n;
    if (names->pattern.length)
    {
        TRY(flush(item));
        pattern = names->pattern.data;
        length = names->pattern.length;
    }
    litryn_vector *v = &names->values;
    for (size_t i = 0; i < names->count; ++i)
    {
        if (names->lengths[i] == length &&
            !memcmp((const unsigned char *)v->data + names->starts[i], pattern, length))
        {
            N(names->offsets[i]);
            return LITRYN_OK;
        }
    }
    const size_t offset = v->length;
    N(offset);
    TRY(litryn_paragraph_key_number(v, length));
    if (names->count < NAMES)
    {
        const size_t i = names->count++;
        names->offsets[i] = offset;
        names->starts[i] = v->length;
        names->lengths[i] = length;
    }
    return litryn_vector_append(v, pattern, length);
}

/* The paragraph's bytes, each number's digits as zeros. */
static litryn_result put_text(key_writer *w, const unsigned char *text, size_t length,
                              const litryn_vector *numbers)
{
    static const unsigned char zeros[] = "0000000000000000";
    const litryn_paragraph_number *ns = numbers->data;
    size_t at = 0;
    for (size_t i = 0; i < numbers->length; ++i)
    {
        TRY(put_bytes(w, text + at, ns[i].start - at));
        for (size_t n = ns[i].length; n;)
        {
            const size_t part = n < sizeof(zeros) - 1 ? n : sizeof(zeros) - 1;
            TRY(put_bytes(w, zeros, part));
            n -= part;
        }
        at = (size_t)ns[i].start + ns[i].length;
    }
    return put_bytes(w, text + at, length - at);
}

/* A number's run as composition reads it: its face, units, script, direction, level and
 * capabilities, and each cluster's place, length, flags and glyphs, each glyph's advances,
 * offsets and flags but not which glyph it is. */
static litryn_result put_run(key_writer *w, const litryn_typesetting_view *text, size_t run)
{
    const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(text, run);
    const litryn_typesetting_run_view *r = &r_at;
    N(r->record->face.value);
    N(r->record->units_per_em);
    N((litryn_u64)r->record->script.tag[0] | (litryn_u64)r->record->script.tag[1] << 8 |
      (litryn_u64)r->record->script.tag[2] << 16 | (litryn_u64)r->record->script.tag[3] << 24);
    N(r->record->direction);
    N(r->record->level);
    N(r->record->capabilities);
    N(r->cluster_count);
    N(r->glyph_count);
    for (size_t c = r->first_cluster; c < r->first_cluster + r->cluster_count; ++c)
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
    for (size_t g = r->first_glyph; g < r->first_glyph + r->glyph_count; ++g)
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

/* The paragraph's breaks and then its hyphens, each from the one before in the order it is read,
 * and a zero past the last: a break's boundary and kind, a hyphen's boundary and, where it is not
 * the last one's, its word. */
static litryn_result put_breaks(key_writer *w, const litryn_typesetting_view *text, size_t pi,
                                size_t start)
{
    size_t last = start;
    litryn_row_records breaks = litryn_linebreak_from(text, pi, start);
    for (litryn_linebreak_opportunity o; litryn_linebreak_next(&breaks, &o);)
    {
        N(1 + ((litryn_u64)(o.logical_boundary - last) << 4 | (litryn_u64)o.kind << 3 |
               (litryn_u64)o.safety << 2 | (o.hard_break ? 2u : 0u) | (o.terminal ? 1u : 0u)));
        last = o.logical_boundary;
    }
    N(0);
    last = start;
    size_t word = SIZE_MAX;
    size_t length = 0;
    litryn_row_records hyphens = litryn_hyphenation_from(text, pi, start);
    for (litryn_hyphenation_candidate h; litryn_hyphenation_next(&hyphens, &h);)
    {
        const bool same = h.word_start == word && h.word_length == length;
        N(1 + ((litryn_u64)(h.logical_boundary - last) << 1 | same));
        if (!same)
        {
            word = h.word_start;
            length = h.word_length;
            N(h.logical_boundary - word);
            N(word + length - h.logical_boundary);
        }
        last = h.logical_boundary;
    }
    N(0);
    return LITRYN_OK;
}

/* How many bytes of the key are written. */
static litryn_u32 written(const key_writer *w)
{
    return (litryn_u32)(w->v->length + w->n - w->base);
}

static litryn_result put_key(key_writer *w, key_maker *m, size_t pi,
                             const litryn_typesetting_paragraph *p, const unsigned char *bytes,
                             litryn_paragraph_key *k)
{
    const litryn_text_itemization_view items = m->items;
    item_names *names = &m->names;
    const litryn_text_paragraph ip_at = litryn_text_paragraph_get(&items, p->input_paragraph);
    const litryn_text_paragraph *ip = &ip_at;
    const size_t start = p->logical_start;
    N(p->policy);
    N(p->base_level);
    /* Its kind, and a caption's placement of its one line (litryn_text_paragraph), which its
     * lines' places read. */
    N((litryn_u64)ip->record->kind | (litryn_u64)ip->record->lone_placement << 16);
    /* A paragraph without a composition of its own has the request's. */
    const litryn_composition_spec *composition = &ip->record->paragraph_composition;
    N(composition->present);
    if (composition->present)
    {
        N(composition->optimized);
        N(composition->justify);
        N((litryn_u64)composition->placement | (composition->left_page ? 8u : 0u));
        N(composition->hyphenation);
        N(composition->direction);
        N(composition->protrusion);
        N(composition->protrusion_amounts); /* Its table's digest. */
        N(LITRYN_RANGE_STRETCH(composition->word_spacing));
        N(LITRYN_RANGE_SHRINK(composition->word_spacing));
        N(LITRYN_RANGE_STRETCH(composition->glyph_scaling));
        N(LITRYN_RANGE_SHRINK(composition->glyph_scaling));
        N(LITRYN_RANGE_STRETCH(composition->letter_spacing));
        N(LITRYN_RANGE_SHRINK(composition->letter_spacing));
        const bool desired = litryn_composition_desired(composition);
        N(desired);
        if (desired)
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
    /* Its tab stops, which its tabs carry, leaders included. */
    const litryn_publishing_paragraph *d = ip->record->paragraph_defaults;
    litryn_tab_stops stops;
    if (!litryn_tab_table_stops(litryn_typography_tab_lists(items.typography),
                                litryn_publishing_tab_stops(d), &stops))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_tab_words words = {0};
    for (litryn_u64 word = 0; litryn_tab_stops_word(&stops, &words, &word);)
    {
        N(word);
    }
    /* Its drop cap (LANGUAGE §4): its letters' run is shaped at a size its lines, letters and
     * style set (its strut is the flow identity's, its place the plan key's). */
    k->own = written(w);
    const bool capped = (d->specified & (1u << LITRYN_PUBLISHING_DROP_CAP)) && d->drop_cap;
    N(capped);
    if (capped)
    {
        N(d->drop_cap);
        N(d->specified & (1u << LITRYN_PUBLISHING_DROP_CAP_LETTERS) ? d->drop_cap_letters : 1);
        const litryn_typography_context *cap =
            litryn_typography_cap_context(items.typography, d, ip->context);
        if (d->cap_from_scope && !cap)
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
    k->policy = written(w);
    N(p->logical_length);
    TRY(put_text(w, bytes, p->logical_length, &m->numbers));
    N(ip->item_count);
    k->first = written(w);
    key_writer *out = w;
    key_writer item;
    item.v = &names->pattern;
    item.base = 0;
    size_t next = start;
    litryn_text_cursor item_at = {0};
    litryn_text_cursor mapping_at = {0};
    size_t previous = SIZE_MAX;
    size_t script = SIZE_MAX; /* The outermost script holding the mapping before. */
    for (size_t i = 0; i < ip->item_count; ++i)
    {
        const litryn_text_item it_value = litryn_text_item_at(&items, &item_at, ip->first_item + i);
        const litryn_text_item *it = &it_value;
        /* Items partition the logical bytes; a suppressed one consumes none.
         * The length is consequently both its extent and the next start. */
        if (it->logical_start != next || it->logical_length > p->logical_length - (next - start))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        next += it->logical_length;
        TRY(put_number(out, it->logical_length));
        w = &item;
        item.n = 0;
        litryn_vector_clear(&names->pattern);
        N(it->kind);
        N(it->suppression);
        /* Whether it is in the \\nobreak body of the item before: bodies side by side keep the
         * break between them (LANGUAGE "its edges stay as they are"). */
        N(previous != SIZE_MAX && litryn_typography_nobreak_joins(
                                      items.typography, &m->near.contexts, previous, it->context));
        previous = it->context;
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
            N(o->math ? 1u + o->display : 0);
            if (o->math)
            {
                /* Maths (LANGUAGE §12): its style, exact notation and face's family decide its
                 * box. */
                N(o->math_length);
                N(o->math_family_length);
                TRY(put_bytes(w, o->notation, o->math_length + o->math_family_length));
            }
        }
        for (size_t j = 0; j < it->mapping_count; ++j)
        {
            const litryn_text_mapping of =
                litryn_text_mapping_at(&items, &mapping_at, it->first_mapping + j);
            const litryn_typography_context *c = litryn_text_context_at(&items, of.context);
            if (!c)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            /* Every mapping contributes its whole item, including multiple
             * suppliers of the same collapsed space. Its extent is the item's. */
            if (of.logical_start != it->logical_start || of.logical_length != it->logical_length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            N(of.role);
            TRY(mapped_style(w, names, items.typography, of.context, c->values));
            const size_t lines = litryn_typography_twin(items.contexts, c, of.context);
            const litryn_typography_context *twin =
                lined && lines ? litryn_text_context_at(&items, lines - 1) : NULL;
            if (lined)
            {
                N(twin != NULL);
            }
            if (twin)
            {
                TRY(mapped_style(w, names, items.typography, lines - 1, twin->values));
            }
            N(c->values->decoration);
            /* \\nobreak removes break opportunities. */
            N((litryn_u64)c->nobreak | (litryn_u64)c->script_depth << 1);
            /* The scripts holding it decide its sizes, and its whole script's text its glyphs. */
            litryn_u64 raised;
            const size_t body = litryn_typography_script_body(items.typography, &m->near.contexts,
                                                              of.context, &raised);
            N(body != SIZE_MAX);
            if (body != SIZE_MAX)
            {
                N(raised);
                N(body == script);
            }
            script = body;
        }
        TRY(name_item(out, names, &item));
    }
    w = out;
    if (next - start != p->logical_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    k->dictionary = written(w);
    N(names->values.length);
    TRY(put_bytes(w, names->values.data, names->values.length));
    k->end = written(w);
    /* The shaping follows from what is written above, the policy and the fonts, whose identity a
     * request has (a paragraph is its runs' whole shaping context): keying it as well would key
     * every glyph again. A number's run is its glyphs instead. */
    const litryn_paragraph_number *ns = m->numbers.data;
    for (size_t i = 0; i < m->numbers.length; ++i)
    {
        TRY(put_run(w, &m->text, p->first_run + ns[i].run));
    }
    return put_breaks(w, &m->text, pi, start);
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

/* Whether run i stands alone: no object, tab, drop cap or maths, and shaped with no neighbour. */
static bool alone(const litryn_typesetting_view *text, size_t i)
{
    const litryn_typesetting_run *r = litryn_typesetting_run_at(text, i).record;
    return !r->joined && !litryn_typesetting_joins_next(text, i) && !r->object && !r->math &&
           !r->drop_cap && !r->tab_space;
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

/* The paragraph's numbers, whose bytes are `bytes`. */
static litryn_result find_numbers(key_maker *m, const litryn_typesetting_paragraph *p,
                                  const unsigned char *bytes)
{
    litryn_vector_clear(&m->numbers);
    if (p->first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE)
    {
        return LITRYN_OK;
    }
    /* A run of digits is rare: its paragraph's items are read only once one is found. */
    size_t item = 0;
    size_t mapping = 0;
    for (size_t i = 0; i < p->run_count; ++i)
    {
        const size_t run = p->first_run + i;
        const litryn_typesetting_run_view r = litryn_typesetting_run_at(&m->text, run);
        const size_t start = r.logical_start - p->logical_start;
        if (digits(bytes + start, r.logical_length) && alone(&m->text, run) &&
            generated(&m->items, p->input_paragraph, &m->bytes_at, &item, &mapping, r.logical_start,
                      r.logical_length))
        {
            const litryn_paragraph_number n = {(litryn_u32)start, (litryn_u32)r.logical_length,
                                               (litryn_u32)i};
            TRY(litryn_vector_append(&m->numbers, &n, 1));
        }
    }
    return LITRYN_OK;
}

static litryn_result make_key(void *user, size_t pi, litryn_allocator allocator,
                              litryn_paragraph_result **out)
{
    key_maker *m = user;
    const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(&m->text, pi);
    const unsigned char *bytes =
        litryn_text_bytes_at(&m->items, &m->bytes_at, p.logical_start, p.logical_length);
    if (!bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(find_numbers(m, &p, bytes));
    const litryn_paragraph_number *ns = m->numbers.data;
    litryn_paragraph_key k = {.number_count = (litryn_u32)m->numbers.length};
    litryn_vector *v = &m->record;
    litryn_vector_clear(v);
    TRY(litryn_vector_append(v, &k, sizeof(k))); /* Again below, once the rest says it. */
    TRY(litryn_vector_append(v, ns, k.number_count * sizeof(*ns)));
    key_writer w;
    w.v = v;
    w.n = 0;
    w.base = v->length;
    m->names.count = 0;
    litryn_vector_clear(&m->names.values);
    TRY(put_key(&w, m, pi, &p, bytes, &k));
    TRY(flush(&w));
    k.length = written(&w);
    k.hash = litryn_paragraph_key_hash(LITRYN_PARAGRAPH_KEY_HASH,
                                       (const unsigned char *)v->data + sizeof(k),
                                       v->length - sizeof(k));
    for (size_t i = 0; i < k.number_count; ++i)
    {
        TRY(litryn_vector_append(v, bytes + ns[i].start, ns[i].length));
        k.digits += ns[i].length;
    }
    if (v->length > UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    memcpy(v->data, &k, sizeof(k));
    m->made += v->length;
    const litryn_vector none = {0};
    return litryn_paragraph_result_make(allocator, v, &none, out);
}

litryn_result litryn_paragraph_keys_fill(litryn_typesetting_result *text,
                                         const litryn_typesetting_report *shaped, size_t *bytes,
                                         bool *verified)
{
    key_maker m = {.names.context = SIZE_MAX};
    TRY(litryn_typesetting_get(text, &m.text));
    TRY(litryn_text_itemization_get(m.text.itemization, &m.items));
    m.items.near = &m.near;
    const litryn_allocator allocator = m.text.rows->allocator;
    litryn_vector *buffers[] = {&m.record, &m.names.values, &m.names.pattern, &m.names.style};
    litryn_result r = litryn_vector_init(&m.numbers, allocator, sizeof(litryn_paragraph_number),
                                         _Alignof(litryn_paragraph_number));
    for (size_t i = 0; r == LITRYN_OK && i < sizeof(buffers) / sizeof(*buffers); ++i)
    {
        r = litryn_vector_init(buffers[i], allocator, 1, 1);
    }
    /* Its settings are the breaks and the hyphens the stages before it left. */
    litryn_typesetting_report told =
        shaped && shaped->result == text ? *shaped : (litryn_typesetting_report){0};
    told.texts = told.changes;
    told.text_count = told.change_count;
    told.told = told.work.kept_paragraphs != 0;
    const litryn_paragraph_result_stage stage = {
        .slot = LITRYN_PARAGRAPH_KEY, .settings = true, .make = make_key, .maker = &m};
    litryn_stage_count work = {0};
    r = r == LITRYN_OK ? litryn_paragraphs_fill(text, &told, &stage, NULL, &work) : r;
    *bytes += m.made;
    r = r == LITRYN_OK && verified ? litryn_paragraphs_filled(text, &stage, verified) : r;
    litryn_vector_destroy(&m.numbers);
    for (size_t i = 0; i < sizeof(buffers) / sizeof(*buffers); ++i)
    {
        litryn_vector_destroy(buffers[i]);
    }
    return r;
}

litryn_u64 litryn_paragraph_key_hash(litryn_u64 hash, const void *bytes, size_t length)
{
    const unsigned char *data = bytes;
    for (size_t i = 0; i < length; ++i)
    {
        hash = (hash ^ data[i]) * UINT64_C(1099511628211);
    }
    return hash;
}

/* Only reads the immutable private stream above, never external input.
 * The low digit comes first and only the last has its high bit clear. */
static size_t read_size(const unsigned char **p)
{
    size_t n = 0;
    for (unsigned shift = 0;; shift += 7)
    {
        const unsigned byte = *(*p)++;
        n |= (size_t)(byte & 127u) << shift;
        if (!(byte & 128u))
        {
            return n;
        }
    }
}

typedef struct item_cursor
{
    const unsigned char *at, *end, *values;
} item_cursor;

static item_cursor begin(const litryn_paragraph_key *k)
{
    const unsigned char *bytes = litryn_paragraph_key_bytes(k);
    const unsigned char *end = bytes + k->dictionary;
    const unsigned char *values = end;
    (void)read_size(&values);
    return (item_cursor){bytes + k->first, end, values};
}

static size_t field(item_cursor *cursor, bool tail)
{
    if (!tail)
    {
        return read_size(&cursor->at);
    }
    --cursor->end;
    while (cursor->end > cursor->at && (cursor->end[-1] & 128u))
    {
        --cursor->end;
    }
    const unsigned char *at = cursor->end;
    return read_size(&at);
}

/* Each pair is a length and a dictionary offset, reversed from the end. */
static const unsigned char *next_value(item_cursor *c, bool tail, size_t *length)
{
    size_t first = field(c, tail);
    size_t second = field(c, tail);
    *length = tail ? second : first;
    return c->values + (tail ? first : second);
}

size_t litryn_paragraph_key_common(const litryn_paragraph_key *a, const litryn_paragraph_key *b,
                                   bool tail, size_t limit)
{
    item_cursor x = begin(a);
    item_cursor y = begin(b);
    size_t bytes = 0;
    while (bytes < limit && x.at < x.end && y.at < y.end)
    {
        size_t left;
        size_t right;
        const unsigned char *u = next_value(&x, tail, &left);
        const unsigned char *v = next_value(&y, tail, &right);
        const size_t length = read_size(&u);
        if (length != read_size(&v) || memcmp(u, v, length))
        {
            break;
        }
        /* A letter can extend an item. Its common part keeps the same
         * inputs until the nearer edge, on either side of the edit. */
        bytes += left < right ? left : right;
        if (left != right)
        {
            break;
        }
    }
    return bytes < limit ? bytes : limit;
}
