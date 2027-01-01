#include "paragraph_key.h"
#include "hyphenation.h"
#include "typesetting_rows.h"

#include <string.h>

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

/* A bounded table remembers the first distinct values of a text's pieces. Beyond it more values may
 * be written in full, still named by offset. One occurrence and an exact byte comparison suffice to
 * name any repeat, including an inline object. */
enum
{
    NAMES = 64
};

typedef struct value_names
{
    litryn_vector values, pattern, style;
    size_t run; /* That of `style`. */
    size_t offsets[NAMES], starts[NAMES], lengths[NAMES], count;
} value_names;

/* The keys of one text being made, a row at a time and then a paragraph at a time: the text and its
 * readers' places, the row's numbers or the texts the paragraph holds, and its record before it
 * becomes its result. */
typedef struct key_maker
{
    litryn_typesetting_view text;
    litryn_text_itemization_view items;
    litryn_text_cursor bytes_at, item_at, mapping_at;
    litryn_vector numbers, held, record;
    litryn_vector gathered; /* A row's text that lies in more than one chunk. */
    value_names names;
    size_t made; /* The bytes of the results. */
} key_maker;

static litryn_result run_style(key_writer *w, value_names *names, const litryn_typography_result *t,
                               const litryn_typesetting_run_view *run)
{
    if (run->index != names->run)
    {
        litryn_vector_clear(&names->style);
        key_writer own;
        own.v = &names->style;
        own.base = own.n = 0;
        TRY(style(&own, t, run->record->key));
        TRY(flush(&own));
        names->run = run->index;
    }
    return put_bytes(w, names->style.data, names->style.length);
}

static litryn_result name_value(key_writer *w, value_names *names, key_writer *value)
{
    const unsigned char *pattern = value->buffer;
    size_t length = value->n;
    if (names->pattern.length)
    {
        TRY(flush(value));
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

/* The row's bytes, each number's digits as zeros. */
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

/* The row's breaks and then its hyphens, each from the one before in the order it is read, and a
 * zero past the last: a break's boundary and kind, a hyphen's boundary and, where it is not the
 * last one's, its word. */
static litryn_result put_breaks(key_writer *w, const litryn_shape_row *row)
{
    const litryn_paragraph_result *breaks = row->results[LITRYN_PARAGRAPH_BREAKS];
    const litryn_paragraph_result *hyphens = row->results[LITRYN_PARAGRAPH_HYPHENS];
    litryn_u32 last = 0;
    for (size_t i = 0; breaks && i < breaks->count; ++i)
    {
        const litryn_linebreak_record o =
            ((const litryn_linebreak_record *)litryn_paragraph_records(breaks))[i];
        N(1 + ((litryn_u64)(o.boundary - last) << 4 | (litryn_u64)o.kind << 3 |
               (litryn_u64)o.safety << 2 | (o.hard_break ? 2u : 0u) | (o.terminal ? 1u : 0u)));
        last = o.boundary;
    }
    N(0);
    last = 0;
    litryn_hyphenation_record word = {0};
    for (size_t i = 0; hyphens && i < hyphens->count; ++i)
    {
        const litryn_hyphenation_record h =
            ((const litryn_hyphenation_record *)litryn_paragraph_records(hyphens))[i];
        const bool same = h.word_start == word.word_start && h.word_length == word.word_length;
        N(1 + ((litryn_u64)(h.boundary - last) << 1 | same));
        if (!same)
        {
            word = h;
            N(h.boundary - h.word_start);
            N(h.word_start + h.word_length - h.boundary);
        }
        last = h.boundary;
    }
    N(0);
    return LITRYN_OK;
}

/* How many bytes are written of the record's. */
static litryn_u32 written(const key_writer *w)
{
    return (litryn_u32)(w->v->length + w->n - w->base);
}

/* How a paragraph is set. */
static litryn_result put_policy(key_writer *w, const litryn_text_itemization_view *items,
                                const litryn_typesetting_paragraph *p, litryn_paragraph_key *k)
{
    const litryn_text_paragraph ip_at = litryn_text_paragraph_get(items, p->input_paragraph);
    const litryn_text_paragraph *ip = &ip_at;
    N(p->policy);
    N(p->base_level);
    /* Its kind, a caption's placement of its one line (litryn_text_paragraph), which its lines'
     * places read, and whether it is a list's marker, which hangs at no edge. */
    N((litryn_u64)ip->record->kind | (litryn_u64)ip->record->lone_placement << 16 |
      (litryn_u64)ip->record->list_marker << 24);
    /* A paragraph without a composition of its own has the request's. */
    const litryn_composition_spec *composition = &ip->record->paragraph_composition;
    N(composition->present);
    if (composition->present)
    {
        N(composition->optimized);
        N(composition->justify);
        N((litryn_u64)composition->placement | (composition->left_page ? 16u : 0u));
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
    if (!litryn_tab_table_stops(litryn_typography_tab_lists(items->typography),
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
            litryn_typography_cap_context(items->typography, d, ip->context);
        if (d->cap_from_scope && !cap)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        N(cap != NULL);
        if (cap)
        {
            TRY(style(w, items->typography,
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
    /* Its first line's style (LANGUAGE §4) is that of the runs up to the break shaping styled it
     * to. */
    const bool lined = p->first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE;
    N(lined);
    if (lined)
    {
        N(p->first_line);
        N(p->first_line_probe);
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

/* Whether run i stands alone: no object, tab, drop cap or maths, and shaped with no neighbour. */
static bool alone(const litryn_typesetting_view *text, size_t i)
{
    const litryn_typesetting_run *r = litryn_typesetting_run_at(text, i).record;
    return !r->joined && !litryn_typesetting_joins_next(text, i) && !r->object && !r->math &&
           !r->drop_cap && !r->tab_space;
}

/* Whether [start, start + length) is one generated item, read forward from *item. */
static bool generated(key_maker *m, size_t *item, size_t start, size_t length)
{
    litryn_text_item it = {0};
    for (; *item < m->items.item_count; ++*item)
    {
        it = litryn_text_item_at(&m->items, &m->item_at, *item);
        if (it.logical_start + it.logical_length > start)
        {
            break;
        }
    }
    return it.kind == LITRYN_TEXT_ITEM_TEXT && it.logical_start == start &&
           it.logical_length == length && it.mapping_count &&
           litryn_text_mapping_at(&m->items, &m->mapping_at, it.first_mapping).owner.domain ==
               LITRYN_FLOW_GENERATED;
}

/* The numbers among the runs that start in the row, `run` the first of them. */
static litryn_result find_numbers(key_maker *m, const litryn_shape_row *row,
                                  const litryn_shape_row_text *t, size_t run,
                                  const unsigned char *bytes)
{
    litryn_vector_clear(&m->numbers);
    /* A run of digits is rare: the row's items are read only once one is found. */
    size_t item = SIZE_MAX;
    for (size_t i = 0; i < row->run_count; ++i)
    {
        const litryn_typesetting_run_view r = litryn_typesetting_run_at(&m->text, run + i);
        const size_t start = r.logical_start - t->logical_start;
        if (r.logical_length > t->logical_length - start ||
            !digits(bytes + start, r.logical_length) || !alone(&m->text, run + i))
        {
            continue;
        }
        item =
            item == SIZE_MAX ? litryn_typesetting_scalar_at(&m->text, t->first_scalar).item : item;
        if (generated(m, &item, r.logical_start, r.logical_length))
        {
            const litryn_paragraph_number n = {(litryn_u32)start, (litryn_u32)r.logical_length,
                                               (litryn_u32)i};
            TRY(litryn_vector_append(&m->numbers, &n, 1));
        }
    }
    return LITRYN_OK;
}

/* What a search reads of a piece but its text: of the item, its kind, its object's box and what is
 * drawn with it, and how its run was shaped, which a hard break has not. */
static litryn_result put_value(key_writer *w, key_maker *m, const litryn_text_item *it,
                               const litryn_typesetting_run_view *run)
{
    N(it->kind);
    if (it->kind == LITRYN_TEXT_ITEM_OBJECT)
    {
        /* An inline object's box (LANGUAGE §5), as it was shaped, a share of its text's measure
         * already a length: its advance and its line's height. */
        const litryn_text_object *o = litryn_text_object_at(&m->items, it->logical_start);
        if (!o || !run)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(rational(w, run->record->object_width.absolute));
        TRY(rational(w, run->record->object_width.em));
        TRY(rational(w, run->record->object_height.absolute));
        TRY(rational(w, run->record->object_height.em));
        N(o->margin); /* A margin note's box in its line is empty. */
        N(o->math ? 1u + o->display : 0);
        if (o->math)
        {
            /* Maths (LANGUAGE §12): its style, exact notation and face's family decide its box. */
            N(o->math_length);
            N(o->math_family_length);
            TRY(put_bytes(w, o->notation, o->math_length + o->math_family_length));
        }
    }
    TRY(run ? run_style(w, &m->names, m->items.typography, run) : LITRYN_OK);
    N(it->mapping_count);
    for (size_t j = 0; j < it->mapping_count; ++j)
    {
        const litryn_text_mapping of =
            litryn_text_mapping_at(&m->items, &m->mapping_at, it->first_mapping + j);
        const litryn_typography_context *c = litryn_text_context_at(&m->items, of.context);
        /* Every mapping contributes its whole item, including multiple suppliers of the same
         * collapsed space. Its extent is the item's. */
        if (!c || of.logical_start != it->logical_start || of.logical_length != it->logical_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        N(c->values->decoration);
    }
    return LITRYN_OK;
}

/* The names of the row's pieces: the text of one item in one run, `run` its first cluster's, or a
 * hard break, which is in no run. Items partition the logical bytes, and runs those between the
 * hard breaks; a suppressed item has none. */
static litryn_result put_pieces(key_writer *w, key_maker *m, const litryn_shape_row_text *t,
                                size_t run)
{
    size_t at = t->logical_start;
    const size_t end = at + t->logical_length;
    size_t item = at < end ? litryn_typesetting_scalar_at(&m->text, t->first_scalar).item : 0;
    litryn_text_item it = {0};
    litryn_typesetting_run_view r = {0};
    key_writer value;
    value.v = &m->names.pattern;
    value.base = 0;
    while (at < end)
    {
        while (it.logical_start + it.logical_length <= at)
        {
            if (item >= m->items.item_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            it = litryn_text_item_at(&m->items, &m->item_at, item++);
        }
        const bool shaped = it.kind != LITRYN_TEXT_ITEM_HARD_BREAK;
        while (shaped && r.logical_start + r.logical_length <= at)
        {
            if (run >= m->text.run_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            r = litryn_typesetting_run_at(&m->text, run++);
        }
        if (it.logical_start > at || (shaped && r.logical_start > at))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t run_end = shaped ? r.logical_start + r.logical_length : end;
        size_t past = it.logical_start + it.logical_length;
        past = past < run_end ? past : run_end;
        past = past < end ? past : end;
        N(past - at);
        value.n = 0;
        litryn_vector_clear(&m->names.pattern);
        TRY(put_value(&value, m, &it, shaped ? &r : NULL));
        TRY(name_value(w, &m->names, &value));
        at = past;
    }
    return LITRYN_OK;
}

static litryn_result make_text(void *user, size_t row, litryn_allocator allocator,
                               litryn_paragraph_result **out)
{
    key_maker *m = user;
    const litryn_shape_row *held = litryn_blocks_get(m->text.rows, row);
    const litryn_shape_row_text t = litryn_shape_row_text_at(&m->text, row);
    const unsigned char *bytes;
    TRY(litryn_text_sequence_read(m->items.chunks, &m->bytes_at, t.logical_start, t.logical_length,
                                  &m->gathered, &bytes));
    if (!bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The run of its first cluster, which may have started before it. Hard breaks have none. */
    const bool shaped = held->count[LITRYN_TYPESETTING_CLUSTERS] != 0;
    const size_t run = shaped ? litryn_typesetting_cluster_at(&m->text, t.first_cluster).run : 0;
    const bool on =
        shaped && litryn_typesetting_run_at(&m->text, run).logical_start < t.logical_start;
    TRY(find_numbers(m, held, &t, run + on, bytes));
    const litryn_paragraph_number *ns = m->numbers.data;
    litryn_key_text k = {.text = (litryn_u32)t.logical_length,
                         .runs = held->run_count,
                         .number_count = (litryn_u32)m->numbers.length};
    litryn_vector *v = &m->record;
    litryn_vector_clear(v);
    TRY(litryn_vector_append(v, &k, sizeof(k))); /* Again below, once the rest says it. */
    TRY(litryn_vector_append(v, ns, k.number_count * sizeof(*ns)));
    key_writer w_at;
    key_writer *w = &w_at;
    w->v = v;
    w->n = 0;
    w->base = v->length;
    m->names.count = 0;
    m->names.run = SIZE_MAX;
    litryn_vector_clear(&m->names.values);
    TRY(put_text(w, bytes, t.logical_length, &m->numbers));
    k.first = written(w);
    TRY(put_pieces(w, m, &t, run));
    k.dictionary = written(w);
    TRY(put_bytes(w, m->names.values.data, m->names.values.length));
    k.end = written(w);
    /* The shaping follows from what is written above, the paragraph's policy and its other rows,
     * and the fonts, whose identity a request has (a paragraph is its runs' whole shaping context):
     * keying it as well would key every glyph again. A number's run is its glyphs instead. */
    for (size_t i = 0; i < m->numbers.length; ++i)
    {
        TRY(put_run(w, &m->text, run + on + ns[i].run));
    }
    TRY(put_breaks(w, held));
    TRY(flush(w));
    k.length = written(w);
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

static litryn_result make_key(void *user, size_t pi, litryn_allocator allocator,
                              litryn_paragraph_result **out)
{
    key_maker *m = user;
    const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(&m->text, pi);
    litryn_paragraph_key k = {0};
    litryn_vector *v = &m->record;
    litryn_vector_clear(v);
    litryn_vector_clear(&m->held);
    TRY(litryn_vector_append(v, &k, sizeof(k))); /* Again below, once the rest says it. */
    key_writer w;
    w.v = v;
    w.n = 0;
    w.base = v->length;
    TRY(put_policy(&w, &m->items, &p, &k));
    TRY(flush(&w));
    k.length = written(&w);
    k.hash = litryn_paragraph_key_hash(LITRYN_PARAGRAPH_KEY_HASH,
                                       (const unsigned char *)v->data + sizeof(k), k.length);
    const size_t past = litryn_shape_rows_paragraph(m->text.rows, pi + 1);
    for (size_t row = litryn_shape_rows_paragraph(m->text.rows, pi); row < past; ++row)
    {
        const litryn_paragraph_result *text =
            ((const litryn_shape_row *)litryn_blocks_get(m->text.rows, row))
                ->results[LITRYN_PARAGRAPH_TEXT];
        if (!text)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_vector_append(&m->held, &text, 1));
        const litryn_key_text *t = litryn_paragraph_records(text);
        k.hash = litryn_paragraph_key_hash(k.hash, &t->hash, sizeof(t->hash));
        k.number_count += t->number_count;
        k.digits += t->digits;
    }
    memcpy(v->data, &k, sizeof(k));
    m->made += v->length + m->held.length * m->held.element_size;
    return litryn_paragraph_result_make_on(allocator, v, &m->held, out);
}

/* Fills one slot, and where `verified` is given says there whether it is filled as it is made now,
 * unless a slot before was not. The bytes made are the fill's alone. */
static litryn_result fill(litryn_typesetting_result *text, const litryn_typesetting_report *told,
                          const litryn_paragraph_result_stage *stage, key_maker *m, bool *verified)
{
    litryn_stage_count work = {0};
    TRY(litryn_typesetting_get(text, &m->text));
    TRY(litryn_paragraphs_fill(text, told, stage, NULL, &work));
    if (verified)
    {
        const size_t made = m->made;
        bool filled;
        TRY(litryn_typesetting_get(text, &m->text));
        TRY(litryn_paragraphs_filled(text, stage, &filled));
        *verified = *verified && filled;
        m->made = made;
    }
    return LITRYN_OK;
}

litryn_result litryn_paragraph_keys_fill(litryn_typesetting_result *text,
                                         const litryn_typesetting_report *shaped, size_t *bytes,
                                         bool *verified)
{
    key_maker m = {.names.run = SIZE_MAX};
    TRY(litryn_typesetting_get(text, &m.text));
    TRY(litryn_text_itemization_get(m.text.itemization, &m.items));

    const litryn_allocator allocator = m.text.rows->allocator;
    litryn_vector *buffers[] = {&m.record, &m.gathered, &m.names.values, &m.names.pattern,
                                &m.names.style};
    litryn_result r = litryn_vector_init(&m.numbers, allocator, sizeof(litryn_paragraph_number),
                                         _Alignof(litryn_paragraph_number));
    r = r == LITRYN_OK
            ? litryn_vector_init(&m.held, allocator, sizeof(const litryn_paragraph_result *),
                                 _Alignof(const litryn_paragraph_result *))
            : r;
    for (size_t i = 0; r == LITRYN_OK && i < sizeof(buffers) / sizeof(*buffers); ++i)
    {
        r = litryn_vector_init(buffers[i], allocator, 1, 1);
    }
    litryn_typesetting_report told =
        shaped && shaped->result == text ? *shaped : (litryn_typesetting_report){0};
    const litryn_paragraph_result_stage texts = {
        .slot = LITRYN_PARAGRAPH_TEXT, .make = make_text, .maker = &m};
    /* Its settings are the breaks and the hyphens the stages before it left. */
    const litryn_paragraph_result_stage keys = {
        .slot = LITRYN_PARAGRAPH_KEY, .settings = true, .make = make_key, .maker = &m};
    if (verified)
    {
        *verified = true;
    }
    r = r == LITRYN_OK ? fill(text, &told, &texts, &m, verified) : r;
    told.texts = told.changes;
    told.text_count = told.change_count;
    told.told = told.work.kept_paragraphs != 0;
    r = r == LITRYN_OK ? fill(text, &told, &keys, &m, verified) : r;
    *bytes += m.made;
    litryn_vector_destroy(&m.numbers);
    litryn_vector_destroy(&m.held);
    for (size_t i = 0; i < sizeof(buffers) / sizeof(*buffers); ++i)
    {
        litryn_vector_destroy(buffers[i]);
    }
    return r;
}

/* ---- Keys compared. ---- */

/* Whether two rows' texts are the same but for their numbers' digits. */
static bool same_text(const litryn_paragraph_result *a, const litryn_paragraph_result *b)
{
    const litryn_key_text *x = litryn_paragraph_records(a);
    const litryn_key_text *y = litryn_paragraph_records(b);
    return a == b ||
           (x->length == y->length && x->number_count == y->number_count &&
            !memcmp(x, y, (size_t)(litryn_key_text_digits(x) - (const unsigned char *)x)));
}

bool litryn_paragraph_key_equal(const litryn_paragraph_result *a, const litryn_paragraph_result *b)
{
    const litryn_paragraph_key *x = litryn_paragraph_key_in(a);
    const litryn_paragraph_key *y = litryn_paragraph_key_in(b);
    bool same = a == b || (x->length == y->length && a->held == b->held &&
                           !memcmp(x, y, sizeof(*x) + x->length));
    for (size_t i = 0; same && a != b && i < a->held; ++i)
    {
        same = same_text(litryn_paragraph_held(a)[i], litryn_paragraph_held(b)[i]);
    }
    return same;
}

bool litryn_paragraph_key_same_digits(const litryn_paragraph_result *a,
                                      const litryn_paragraph_result *b)
{
    bool same = a->held == b->held;
    for (size_t i = 0; same && a != b && litryn_paragraph_key_in(a)->digits && i < a->held; ++i)
    {
        const litryn_key_text *x = litryn_paragraph_key_text(a, i);
        const litryn_key_text *y = litryn_paragraph_key_text(b, i);
        same = x == y || (x->digits == y->digits &&
                          !memcmp(litryn_key_text_digits(x), litryn_key_text_digits(y), x->digits));
    }
    return same;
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

/* A paragraph's pieces, one after another from its start or back from its end. */
typedef struct piece_reader
{
    const litryn_blocks *rows;
    size_t read; /* How many rows, from its side, */
    bool tail;
    const unsigned char *at, *end; /* and what is left of the names of the last one's pieces, */
    const unsigned char *values;   /* whose values are here. */
    size_t length;                 /* What is left of the last piece, */
    const unsigned char *value;    /* and its value. */
    size_t size;
} piece_reader;

/* The next number of a name, from its start or its end. */
static size_t field(piece_reader *r)
{
    if (!r->tail)
    {
        return read_size(&r->at);
    }
    --r->end;
    while (r->end > r->at && (r->end[-1] & 128u))
    {
        --r->end;
    }
    const unsigned char *at = r->end;
    return read_size(&at);
}

/* Whether there is a piece it has not read to its end, which it then stands in. */
static bool piece(piece_reader *r)
{
    while (!r->length && r->at == r->end)
    {
        if (r->read == r->rows->count)
        {
            return false;
        }
        const litryn_shape_row *row =
            litryn_blocks_get(r->rows, r->tail ? r->rows->count - 1 - r->read : r->read);
        const litryn_key_text *t = litryn_paragraph_records(row->results[LITRYN_PARAGRAPH_TEXT]);
        const unsigned char *bytes = litryn_key_text_bytes(t);
        r->at = bytes + t->first;
        r->end = r->values = bytes + t->dictionary;
        ++r->read;
    }
    if (!r->length)
    {
        /* A name is a length and an offset. */
        const size_t first = field(r);
        const size_t second = field(r);
        r->length = r->tail ? second : first;
        r->value = r->values + (r->tail ? first : second);
        r->size = read_size(&r->value);
    }
    return true;
}

size_t litryn_paragraph_key_common(const litryn_blocks *was, const litryn_blocks *now,
                                   size_t shared, bool tail, size_t limit, size_t *compared)
{
    size_t before[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(now, tail ? now->count - shared : shared, before);
    size_t bytes = tail ? now->total[LITRYN_SHAPE_BYTES] - before[LITRYN_SHAPE_BYTES]
                        : before[LITRYN_SHAPE_BYTES];
    piece_reader x = {.rows = was, .read = shared, .tail = tail};
    piece_reader y = {.rows = now, .read = shared, .tail = tail};
    while (bytes < limit && piece(&x) && piece(&y))
    {
        *compared += x.size;
        if (x.size != y.size || memcmp(x.value, y.value, x.size) != 0)
        {
            break;
        }
        /* A row may end inside a piece, and in the other text elsewhere. */
        const size_t length = x.length < y.length ? x.length : y.length;
        x.length -= length;
        y.length -= length;
        bytes += length;
    }
    return bytes < limit ? bytes : limit;
}
